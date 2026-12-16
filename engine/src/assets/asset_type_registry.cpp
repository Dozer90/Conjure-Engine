#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"

#include <format>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <utility>

using namespace conjure;
using namespace conjure::assets;

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

asset_type_registry::asset_type_registry() {
    mTypes.reserve(MAX_ASSET_TYPES);
    mView.reserve(MAX_ASSET_TYPES);
    mIndexById.reserve(MAX_ASSET_TYPES);
}

asset_type_registry::~asset_type_registry() {}

/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::result<void> asset_type_registry::register_type(asset_type_desc desc) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_type_registry::register_type is main-thread only");

    if (desc.id == asset_type_id::INVALID) {
        return core::error(core::error_code::INVALID_ARGUMENT, "asset type id is INVALID");
    }
    if (desc.name.empty() || make_asset_type_id(desc.name) != desc.id) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          std::format("asset type name '{}' does not hash to the given id", desc.name)
        );
    }
    if (desc.loader != nullptr && desc.loader->type() != desc.id) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          std::format("loader of asset type '{}' reports another type id", desc.name)
        );
    }
    // The cooker never reads a member of a type that is not packed, so its inspector would never run.
    if (desc.exportInspector && has_flag(desc.flags, asset_type_flags::EXCLUDE_FROM_PACK)) {
        return core::error(
          core::error_code::INVALID_ARGUMENT,
          std::format("asset type '{}' is never packed, so its export inspector would never run", desc.name)
        );
    }
    // Each description owns its heap block, so pointers handed out by find() survive every later
    // registration and the removal of any other type; this one is built before the lock is taken.
    std::unique_ptr<asset_type_desc> owned = std::make_unique<asset_type_desc>(std::move(desc));
    const asset_type_desc *registeredPointer = owned.get();
    {
        const std::unique_lock lock(mMutex);
        if (mIndexById.contains(owned->id)) {
            return core::make_error(
              assets_error::TYPE_DUPLICATE,
              std::format("asset type '{}' is already registered", owned->name)
            );
        }
        if (mTypes.size() >= MAX_ASSET_TYPES) {
            return core::error(
              core::error_code::OUT_OF_RANGE,
              std::format("cannot register '{}': MAX_ASSET_TYPES ({}) reached", owned->name, MAX_ASSET_TYPES)
            );
        }
        mTypes.push_back(std::move(owned));
        rebuild_index_locked();
    }

    // Outside the lock: the hook may look types up. Only the main thread changes the registry, so the
    // description is still registered here.
    const asset_type_desc &registered = *registeredPointer;
    CONJURE_LOG_DEBUG(LOG_ASSETS, "registered asset type '{}' (version {})", registered.name, registered.version);
    if (mHooks.onRegistered) {
        mHooks.onRegistered(registered);
    }
    return core::status::success();
}

core::result<void> asset_type_registry::unregister_type(asset_type_id id) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_type_registry::unregister_type is main-thread only");

    const asset_type_desc *existing = find(id);
    if (existing == nullptr) {
        return core::make_error(assets_error::TYPE_UNKNOWN, "asset type is not registered");
    }
    // Outside the lock: the hook may look types up. Loads start on the main thread only, so none can
    // start between this check and the removal.
    if (mHooks.isInUse && mHooks.isInUse(id)) {
        return core::error(
          core::error_code::INVALID_STATE,
          std::format("asset type '{}' has loaded or in-flight assets", existing->name)
        );
    }
    // Payloads that outlive their slot (retired ones) are freed while the description, and the module whose
    // code destroys them, are still there; the module may close its binary right after this call.
    if (mHooks.onUnregistering) {
        mHooks.onUnregistering(id);
    }

    // The description is destroyed after the lock is released: a loader's destructor may be slow, and
    // nothing can reach it once the index no longer names it.
    std::unique_ptr<asset_type_desc> removed = nullptr;
    {
        const std::unique_lock lock(mMutex);
        const auto found = mIndexById.find(id);
        CONJURE_ASSERT(found != mIndexById.end(), "asset type vanished while the main thread unregistered it");
        if (found == mIndexById.end()) {
            return core::make_error(assets_error::TYPE_UNKNOWN, "asset type is not registered");
        }
        const usize index = found->second;
        removed = std::move(mTypes[index]);
        mTypes.erase(mTypes.begin() + static_cast<isize>(index));
        rebuild_index_locked();
    }
    removed.reset();
    if (mHooks.onUnregistered) {
        mHooks.onUnregistered(id);
    }
    return core::status::success();
}

bool asset_type_registry::is_in_use(asset_type_id id) const {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_type_registry::is_in_use is main-thread only");
    return mHooks.isInUse && mHooks.isInUse(id);
}

const asset_type_desc *asset_type_registry::find(asset_type_id id) const noexcept {
    const std::shared_lock lock(mMutex);
    return find_locked(id);
}

const asset_type_desc *asset_type_registry::find(std::string_view name) const noexcept {
    return find(make_asset_type_id(name));
}

const asset_loader *asset_type_registry::find_loader(asset_type_id id) const noexcept {
    return find_loader_and_version(id).loader;
}

asset_loader_lookup asset_type_registry::find_loader_and_version(asset_type_id id) const noexcept {
    const std::shared_lock lock(mMutex);
    const asset_type_desc *desc = find_locked(id);
    if (desc == nullptr) {
        return {};
    }
    return asset_loader_lookup{.loader = desc->loader.get(), .version = desc->version};
}

std::span<const asset_type_desc *const> asset_type_registry::types() const noexcept {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_type_registry::types is main-thread only");
    return mView;
}

usize asset_type_registry::size() const noexcept {
    const std::shared_lock lock(mMutex);
    return mTypes.size();
}

void asset_type_registry::set_hooks(asset_type_registry_hooks hooks) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "asset_type_registry::set_hooks is main-thread only");
    mHooks = std::move(hooks);
}

/*===========================================================================*/
/*===========================================================================*/
// Private methods

void asset_type_registry::rebuild_index_locked() {
    mIndexById.clear();
    mView.clear();
    for (usize position = 0; position < mTypes.size(); ++position) {
        mIndexById.try_emplace(mTypes[position]->id, position);
        mView.push_back(mTypes[position].get());
    }
}

const asset_type_desc *asset_type_registry::find_locked(asset_type_id id) const noexcept {
    const auto found = mIndexById.find(id);
    if (found == mIndexById.end()) {
        return nullptr;
    }
    return mTypes[found->second].get();
}
