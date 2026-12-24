#include "conjure/editor/scene_assets.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_type_registry.h"

#include <algorithm>
#include <optional>

namespace conjure::editor {

    scene_assets::scene_assets() = default;

    scene_assets::~scene_assets() = default;

    void scene_assets::attach(assets::asset_manager *manager, assets::asset_database *database) {
        mHeld.clear();
        mManager = manager;
        mDatabase = database;
        mRevision = 0;
    }

    void scene_assets::hold(std::span<const assets::asset_id> ids) {
        if (mManager == nullptr) {
            return;
        }
        if (mDatabase != nullptr && mDatabase->deferred_imports().remaining > 0) {
            mDatabase->advance_deferred(ids);
        }
        for (const assets::asset_id &id : ids) {
            if (!id.is_null()) {
                request(id, mHeld[id]);
            }
        }
    }

    void scene_assets::look_again() {
        const u64 revision = mDatabase != nullptr ? mDatabase->revision() : 0;
        if (revision == mRevision) {
            return;
        }
        mRevision = revision;
        for (auto &[id, asset] : mHeld) {
            request(id, asset);
        }
    }

    void scene_assets::give_up(const assets::asset_id &id) {
        const auto found = mHeld.find(id);
        if (found == mHeld.end()) {
            return;
        }
        assets::asset_handle &handle = found->second.handle;
        const assets::asset_state state = handle.state();
        if (state == assets::asset_state::QUEUED || state == assets::asset_state::LOADING ||
            state == assets::asset_state::FINALISING) {
            handle.reset();
        }
    }

    std::vector<assets::asset_id> scene_assets::let_go_of(std::span<const assets::asset_type_id> types) {
        std::vector<assets::asset_id> taken = {};
        for (auto &[id, asset] : mHeld) {
            const std::optional<assets::asset_type_id> type =
              mDatabase != nullptr ? mDatabase->type_of(id) : std::nullopt;
            if (!type.has_value() || std::ranges::find(types, *type) == types.end()) {
                continue;
            }
            asset.waitsForModule = true;
            if (asset.handle.is_bound()) {
                asset.handle.reset();
                taken.push_back(id);
            }
        }
        return taken;
    }

    void scene_assets::ask_again() {
        for (auto &[id, asset] : mHeld) {
            asset.waitsForModule = false;
            const bool held = asset.handle.is_bound();
            request(id, asset);
            // One that failed without the module, or with what was wrong in it, stays failed until it is told to retry.
            if (!held && asset.handle.state() == assets::asset_state::FAILED) {
                mManager->retry_failed(id);
            }
        }
    }

    void scene_assets::keep_only(const std::unordered_set<assets::asset_id> &referenced) {
        std::erase_if(mHeld, [&referenced](const auto &entry) {
            return !referenced.contains(entry.first);
        });
    }

    bool scene_assets::clear() {
        const bool held = !mHeld.empty();
        mHeld.clear();
        return held;
    }

    void scene_assets::request(const assets::asset_id &id, held_asset &asset) {
        if (asset.handle.is_bound() || asset.waitsForModule || mManager == nullptr || mManager->is_shut_down() ||
            mDatabase == nullptr) {
            return;
        }
        // A load of an asset that does not exist, that lost its file or whose module is not loaded would only fail,
        // with an ERROR for what is known already. The manager cannot tell: a slot keeps the type of an asset that was
        // deleted. One whose import waits would be imported inside load(), with the edit standing still for it; the
        // import changes the records, so look_again() comes back to it, whether the import worked or not.
        const std::optional<assets::asset_type_id> type = mDatabase->type_of(id);
        const bool lost = mDatabase->status_of(id) == assets::asset_record_status::MISSING_SOURCE;
        if (!type.has_value() || mManager->types().find(*type) == nullptr || mDatabase->is_import_deferred(id) ||
            (lost && mManager->state_of(id) != assets::asset_state::LOADED)) {
            return;
        }
        asset.handle = mManager->load(id);
    }
}
