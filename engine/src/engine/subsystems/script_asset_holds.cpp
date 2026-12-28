#include "engine/subsystems/script_asset_holds.h"

#include "conjure/engine/log_category.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/assets_error.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/binary_asset.h"
#include "conjure/core/log.h"
#include "conjure/core/reflect/type_info.h"
#include "conjure/ecs/entity_archive.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scripting/script_runtime.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <string_view>
#include <unordered_set>
#include <utility>

using namespace conjure;
using namespace conjure::engine;

namespace {
    // The registry flattens offsets into nested structs and arrays. Recover the leaf metadata
    // to check the expected asset type even when a query wrote only the id.
    [[nodiscard]] const core::reflect::field_info *asset_at(
      const core::reflect::type_info &type, u32 offset
    ) noexcept {
        using kind = core::reflect::field_kind;
        for (const auto &field : type.fields) {
            if (offset < field.offset || offset - field.offset >= field.size) {
                continue;
            }
            const u32 size = field.is_array() ? field.element_size() : field.size;
            if (field.value_kind() == kind::STRUCT && field.structType != nullptr && size != 0) {
                return asset_at(*field.structType, (offset - field.offset) % size);
            }
            if (field.value_kind() == kind::ASSET_REF && size == sizeof(assets::asset_ref<assets::binary_asset>)) {
                return &field;
            }
        }
        return nullptr;
    }
}

script_asset_holds::script_asset_holds() {}

script_asset_holds::~script_asset_holds() {
    detach();
}

void script_asset_holds::attach(
  assets::asset_manager &assets,
  assets::asset_database *database,
  scripting::script_runtime &runtime,
  std::function<void()> progress
) {
    mAssets = &assets;
    mDatabase = database;
    mRuntime = &runtime;
    mProgress = std::move(progress);
    runtime.before_create_instances = decltype(runtime.before_create_instances)::bind<&script_asset_holds::prepare>(
      this
    );
    runtime.give_up = decltype(runtime.give_up)::bind<&script_asset_holds::give_up>(this);
    runtime.let_go_of = decltype(runtime.let_go_of)::bind<&script_asset_holds::let_go_of>(this);
    runtime.ask_again = decltype(runtime.ask_again)::bind<&script_asset_holds::ask_again>(this);
    mWorld = runtime.world();
    runtime.on_asset_write = core::delegate<void(ecs::entity, ecs::component_id, bool)>::bind(
      [this](ecs::entity owner, ecs::component_id type, bool raw) {
          mWrites.push_back({owner, type, raw});
      }
    );
    runtime.on_late_writes = core::delegate<void()>::bind([this]() { update(); });
    mSubscription = assets.subscribe([this](const assets::asset_event &event) {
        if (mHeld.contains(event.id)) {
            mChanged = true;
        }
    });
    assets.set_load_context([this](const assets::asset_id &id) {
        const auto found = mHeld.find(id);
        if (found == mHeld.end() || found->second.owner.empty()) {
            return std::string();
        }
        return std::format("{}.{}", found->second.owner, found->second.field);
    });
}

void script_asset_holds::detach() {
    if (mAssets != nullptr) {
        mRuntime->before_create_instances = {};
        mRuntime->on_late_writes = {};
        mRuntime->on_asset_write = {};
        mRuntime->give_up = {};
        mRuntime->let_go_of = {};
        mRuntime->ask_again = {};
        mSuspended.clear();
        mFailedAtDetach.clear();
        for (const auto &[type, tracked] : mMirrors) {
            if (tracked.removed.is_valid()) {
                mWorld->unobserve(tracked.removed);
            }
        }
        mMirrors.clear();
        mWorld = nullptr;
        mAssets->set_load_context({});
        mAssets->unsubscribe(mSubscription);
        mAssets = nullptr;
        mDatabase = nullptr;
        mRuntime = nullptr;
        mProgress = {};
        mHeld.clear();
        refresh_after_unload(true);
        mCollectAfterRefresh = false;
    }
}

void script_asset_holds::give_up(assets::asset_id id) {
    const auto found = mHeld.find(id);
    if (found == mHeld.end()) {
        return;
    }
    auto &handle = found->second.handle;
    const auto state = handle.state();
    if (state == assets::asset_state::QUEUED || state == assets::asset_state::LOADING ||
        state == assets::asset_state::FINALISING) {
        handle.reset();
    }
}

void script_asset_holds::let_go_of(
  std::span<const assets::asset_type_id> types, std::vector<assets::asset_id> &taken
) {
    if (types.empty()) {
        return;
    }
    mSuspended.insert(mSuspended.end(), types.begin(), types.end());
    // A held prefab can be the sole owner of a payload decoded by this module.
    mSuspended.push_back(assets::asset_type_traits<scene::prefab_asset>::id());
    for (auto &[id, item] : mHeld) {
        if (item.handle.is_bound() && std::ranges::find(mSuspended, item.handle.type()) != mSuspended.end()) {
            // A suspended prefab can disappear from the next pass. Keep failures independently of
            // its hold, including component dependencies the script pass never holds directly.
            if (item.handle.state() == assets::asset_state::FAILED) {
                mFailedAtDetach.insert(id);
            } else if (item.handle.type() == assets::asset_type_traits<scene::prefab_asset>::id()) {
                if (const auto *prefab = item.handle.get<scene::prefab_asset>()) {
                    for (const auto &dependency : prefab->dependencies) {
                        if (mAssets->state_of(dependency) != assets::asset_state::FAILED) {
                            continue;
                        }
                        const auto type = mAssets->type_of(dependency);
                        if (type && std::ranges::find(types, *type) != types.end()) {
                            mFailedAtDetach.insert(dependency);
                        }
                    }
                }
            }
            item.handle.reset();
            taken.push_back(id);
        }
    }
}

void script_asset_holds::ask_again() {
    mSuspended.clear();
    std::erase_if(mFailedAtDetach, [&](const assets::asset_id &id) {
        // An unload can precede the next load by many frames. Wait for an actual loader before retrying.
        const auto type = mAssets->source_type_of(id);
        if (!type || mAssets->types().find(*type) == nullptr) {
            return false;
        }
        mAssets->retry_failed(id);
        return true;
    });
    mChanged = true;
}

void script_asset_holds::refresh_after_unload(bool noSurvivors) {
    mCollectAfterRefresh = true;
    mChanged = true;
    // OnDestroy may have written to a kept root. Refresh those slots after loading, when
    // check_writes and collect_mirrors can discard dead owners by their full handles.
    if (!noSurvivors) {
        return;
    }
    mWrites.clear();
    mSleeping.clear();
    for (auto &[type, tracked] : mMirrors) {
        tracked.owners.clear();
    }
}

void script_asset_holds::request(
  assets::asset_id id,
  assets::asset_type_id expected,
  std::string_view owner,
  std::string_view field,
  std::vector<assets::asset_id> &queue
) {
    if (id.is_null()) {
        return;
    }
    held &item = mHeld[id];
    item.reached = true;
    if (mDatabase != nullptr && mDatabase->is_import_deferred(id)) {
        // load() can import synchronously. Leave it to the editor queue and revisit on its next revision.
        return;
    }

    const auto fromFile = mDatabase != nullptr ? mDatabase->type_of(id) : std::nullopt;
    const bool loaded = mAssets->state_of(id) == assets::asset_state::LOADED;
    // A slot remembers the type even after deletion. Only a resident payload can stand in for its file.
    const auto type = fromFile ? fromFile : (loaded ? mAssets->type_of(id) : mAssets->source_type_of(id));
    if (type && std::ranges::find(mSuspended, *type) != mSuspended.end()) {
        return;
    }
    const auto status = mDatabase != nullptr ? mDatabase->status_of(id) : std::nullopt;
    const bool lost = status == assets::asset_record_status::MISSING_SOURCE;
    const bool noLoader = !type || mAssets->types().find(*type) == nullptr;
    if (status && !lost && noLoader) {
        return;    // A module is absent. Asking the person to change a valid field would lose its reference.
    }
    const bool missing = noLoader || (lost && !loaded);
    if (missing || (expected != assets::asset_type_id::INVALID && *type != expected)) {
        const auto found = std::ranges::find_if(item.problems, [&](const problem &entry) {
            return entry.owner == owner && entry.field == field;
        });
        if (found != item.problems.end()) {
            found->seen = true;
        } else {
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "{}.{}: asset {} {}. Choose another asset in the Inspector.",
              owner,
              field,
              id,
              missing ? "is missing" : "has the wrong type"
            );
            item.problems.push_back({std::string(owner), std::string(field), true});
        }
        return;
    }

    // A door may name every level. Scene.Load requests the level and its dependencies on demand.
    if (*type == assets::asset_type_traits<scene::scene_asset>::id() || item.queuedPass == mPass) {
        return;
    }
    item.owner = owner;
    item.field = field;
    item.queuedPass = mPass;
    queue.push_back(id);
}

void script_asset_holds::collect_fields(u32 handle, std::vector<assets::asset_id> &queue, bool creatingOnly) {
    mRuntime->visit_asset_fields(handle, [&](const auto &info, const auto &field, core::uuid id) {
        request(id, field.assetType, info.fullName, field.name, queue);
    }, creatingOnly);
}

void script_asset_holds::expand_prefab(const held &item, std::vector<assets::asset_id> &queue) {
    constexpr auto PREFAB = assets::asset_type_traits<scene::prefab_asset>::id();
    if (item.handle.type() != PREFAB) {
        return;
    }
    const auto *prefab = item.handle.get<scene::prefab_asset>();
    if (prefab == nullptr || prefab->componentValuesStripped || prefab->archive == nullptr) {
        return;
    }
    for (const auto &id : prefab->dependencies) {
        if (mAssets->type_of(id) == PREFAB) {
            request(id, PREFAB, prefab->name, "Prefab", queue);
        }
    }
    for (const ecs::archive_entry &entry : prefab->archive->entries()) {
        for (const ecs::archive_component &component : entry.components) {
            scripting::script_component scripts = {};
            if (component.id == mRuntime->script_component_id() && component.bytes.size() == sizeof(scripts)) {
                std::memcpy(&scripts, component.bytes.data(), sizeof(scripts));
                collect_fields(scripts.setHandle, queue);
            }
        }
    }
}

// Deferred copies and writable spans can overwrite a weak slot as well as the id. Compare only
// touched rows after the flush, restoring the slot locally on a tint, volume or other unrelated edit.
void script_asset_holds::check_writes() {
    for (const auto &write : mWrites) {
        if (!mWorld->registry().is_registered(write.type) || !mWorld->is_alive(write.owner)) {
            continue;
        }
        auto *bytes = static_cast<std::byte *>(mWorld->get_raw(write.owner, write.type, false));
        if (bytes == nullptr) {
            continue;
        }
        const auto &info = mWorld->registry().info(write.type);
        auto &owners = mMirrors[write.type.value].owners;
        auto found = owners.find(write.owner);
        usize index = 0;
        for (const u32 offset : info.assetRefFieldOffsets) {
            // A module can expose a compact uuid without the slot of an engine asset_ref.
            if (info.reflection == nullptr || asset_at(*info.reflection, offset) == nullptr) {
                ++index;
                continue;
            }
            using reference = assets::asset_ref<assets::binary_asset>;
            reference value = {};
            std::memcpy(&value, bytes + offset, sizeof(value));
            const auto prior = found != owners.end() && index < found->second.references.size()
              ? found->second.references[index] : reference();
            if (value.id() != prior.id()) {
                if (found == owners.end()) {
                    found = owners.try_emplace(write.owner).first;
                }
                mChanged = true;
                break;
            }
            if (value.slot() != prior.slot()) {
                std::memcpy(bytes + offset, &prior, sizeof(prior));
            }
            ++index;
        }
        if (found != owners.end()) {
            found->second.raw = write.raw;
        }
    }
    mWrites.clear();
}

void script_asset_holds::collect_mirrors(
  std::vector<assets::asset_id> &queue, const std::unordered_set<ecs::entity> &leaving
) {
    mSleeping.clear();
    for (auto &[type, tracked] : mMirrors) {
        const ecs::component_id component = {type};
        if (!mWorld->registry().is_registered(component)) {
            tracked.owners.clear();
            continue;
        }
        const auto &info = mWorld->registry().info(component);
        if (info.reflection == nullptr || info.assetRefFieldOffsets.empty()) {
            tracked.owners.clear();
            continue;
        }
        if (!tracked.removed.is_valid()) {
            tracked.removed = mWorld->observe(
              component,
              ecs::component_event::REMOVED,
              [this](ecs::world &, ecs::entity owner, ecs::component_id id, ecs::command_buffer &) {
                  if (mMirrors.at(id.value).owners.contains(owner)) {
                      mChanged = true;
                  }
              }
            );
        }

        // This is the same id-plus-slot layout as the scene bind pass. Only refresh the
        // non-owning slot, never replay a stale copy of the component after a deferred edit.
        const auto forget = [&](ecs::entity owner, tracked_owner &trackedOwner) {
            trackedOwner.references.clear();
            if (leaving.contains(owner) || !mWorld->is_alive(owner)) {
                return true;
            }
            auto *bytes = static_cast<std::byte *>(mWorld->get_raw(owner, component, false));
            if (bytes == nullptr) {
                return true;
            }
            bool keep = false;
            for (const u32 offset : info.assetRefFieldOffsets) {
                const auto *field = asset_at(*info.reflection, offset);
                if (field == nullptr) {
                    trackedOwner.references.push_back({});
                    continue;
                }
                using reference = assets::asset_ref<assets::binary_asset>;
                reference value = {};
                std::memcpy(&value, bytes + offset, sizeof(value));
                const auto id = value.id();
                const auto expected = assets::make_asset_type_id(field->assetType);
                const auto actual = id.is_null() ? std::nullopt : mAssets->type_of(id);
                const bool mismatch = expected != assets::asset_type_id::INVALID && actual && expected != *actual;
                const auto *slot = id.is_null() || mismatch ? nullptr : mAssets->bind_slot(id);
                const reference bound(id, slot);
                trackedOwner.references.push_back(bound);
                if (value.slot() != slot) {
                    std::memcpy(bytes + offset, &bound, sizeof(bound));
                }
                if (!id.is_null()) {
                    keep = true;
                    // AssetRefBinder already diagnosed and cleared a rejected typed setter.
                    // Raw spans and bulk copies have not had that check.
                    if (!mismatch || trackedOwner.raw || value.is_bound()) {
                        request(id, expected, info.name.view(), field->name, queue);
                    }
                }
            }
            if (keep && !mWorld->is_component_enabled(owner, component)) {
                mSleeping.push_back({owner, component});
            }
            return !keep;
        };
        for (auto it = tracked.owners.begin(); it != tracked.owners.end();) {
            if (forget(it->first, it->second)) {
                it = tracked.owners.erase(it);
            } else {
                ++it;
            }
        }
    }
}

void script_asset_holds::prepare(std::span<const scripting::script_entry_id> ids, bool firstBatch) {
    if (firstBatch) {
        mDeadline = mAssets->blocking_deadline();
        if (mProgress) {
            const auto supervised = std::chrono::steady_clock::now() + SUPERVISED_SCRIPT_ASSET_WAIT;
            mDeadline = std::min(mDeadline, supervised);
        }
    }
    ++mPass;
    std::vector<assets::asset_id> queue = {};
    std::unordered_set<u32> visited = {};
    for (const auto &id : ids) {
        if (visited.insert(id.setHandle).second) {
            collect_fields(id.setHandle, queue, true);
        }
    }
    drain(queue, true);

    // A live sibling of a new instance may have changed between frame phases. Queue that change
    // without waiting for it. Only the normal update reconciles the whole world and releases holds.
    for (const u32 handle : visited) {
        collect_fields(handle, queue);
    }
    drain(queue, false);
}

void script_asset_holds::drain(std::vector<assets::asset_id> &queue, bool wait) {
    // Submit a whole level of the graph before waiting. Dispatch does not publish or call subscribers.
    usize begin = 0;
    while (begin < queue.size()) {
        const usize end = queue.size();
        for (usize index = begin; index < end; ++index) {
            const auto id = queue[index];
            held &item = mHeld.at(id);
            if (!item.handle.is_bound() || item.handle.state() == assets::asset_state::UNLOADED) {
                item.handle = mAssets->load(id);
                item.timedOut = false;
            }
        }
        if (wait) {
            mAssets->dispatch_queued();
        }
        for (usize index = begin; index < end; ++index) {
            const auto id = queue[index];
            held &item = mHeld.at(id);
            if (item.handle.is_terminal()) {
                item.timedOut = false;
            } else if (wait && !item.timedOut && item.handle.state() != assets::asset_state::RELOADING) {
                const auto result = mAssets->finish_load_before(item.handle, mDeadline);
                if (!result.has_value() && result.get_error().is(assets::assets_error::TIMEOUT)) {
                    CONJURE_LOG_WARN(LOG_ENGINE, "{}.{}: asset {} is still loading", item.owner, item.field, id);
                    item.timedOut = true;
                }
                if (mProgress) {
                    mProgress();
                }
                mAssets->dispatch_queued();
            }
            expand_prefab(item, queue);
        }
        begin = end;
    }
    queue.clear();
}

void script_asset_holds::update(std::span<const ecs::entity> unloading) {
    if (mRuntime == nullptr || mRuntime->world() == nullptr) {
        return;
    }
    check_writes();
    // An off component has already sent REMOVED. Only these links need polling for an
    // eventual deletion (or another switch back on) that the removal observer cannot see.
    if (!mChanged) {
        mChanged = std::ranges::any_of(mSleeping, [this](const sleeping_mirror &row) {
            return !mWorld->is_alive(row.owner) || !mWorld->registry().is_registered(row.type) ||
              !mWorld->has_raw(row.owner, row.type) || mWorld->is_component_enabled(row.owner, row.type);
        });
    }
    const u64 databaseRevision = mDatabase != nullptr ? mDatabase->revision() : 0;
    if (!mChanged && unloading.empty() && mDatabaseRevision == databaseRevision &&
        mScriptRevision == mRuntime->asset_revision()) {
        return;
    }
    mChanged = false;
    ++mPass;
    mDatabaseRevision = databaseRevision;
    mScriptRevision = mRuntime->asset_revision();
    for (auto &[id, item] : mHeld) {
        item.reached = false;
        for (auto &entry : item.problems) {
            entry.seen = false;
        }
    }

    const ecs::world &world = *mRuntime->world();
    const std::unordered_set<ecs::entity> leaving(unloading.begin(), unloading.end());
    std::vector<assets::asset_id> queue = {};
    mRuntime->store().for_each_set([&](u32 handle, const scripting::script_set &set) {
        if (set.owner.is_null() || leaving.contains(set.owner) || !world.is_alive(set.owner)) {
            return;
        }
        const auto *component = world.get<scripting::script_component>(set.owner);
        if (component != nullptr && component->setHandle == handle) {
            collect_fields(handle, queue);
        }
    });
    collect_mirrors(queue, leaving);
    drain(queue, false);
    std::erase_if(mHeld, [](const auto &pair) { return !pair.second.reached; });
    for (auto &[id, item] : mHeld) {
        std::erase_if(item.problems, [](const problem &entry) { return !entry.seen; });
        if (item.queuedPass != mPass) {
            item.handle.reset();
        }
    }
    if (mCollectAfterRefresh) {
        mCollectAfterRefresh = false;
        (void) mAssets->collect();
    }
}
