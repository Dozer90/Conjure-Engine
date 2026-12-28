#pragma once

#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/binary_asset.h"
#include "conjure/core/containers/small_vector.h"
#include "conjure/core/types.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/observer.h"
#include "conjure/ecs/world.h"

#include <chrono>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace conjure::assets {
    class asset_database;
}

namespace conjure::scripting {
    class script_runtime;
    struct script_entry_id;
}

namespace conjure::engine {
    // Keep five seconds of the startup watchdog's 30 s budget for reporting progress.
    inline constexpr std::chrono::seconds SUPERVISED_SCRIPT_ASSET_WAIT{25};

    /// <summary>
    /// Main-thread residency for the assets that live scripts and their prefab graphs name. These holds belong
    /// to the fields, separately from a game's manual Load and Release calls. Rebuild on changes, including the
    /// publication of a prefab, starting at world roots each time so even a cycle loses its last owner.
    /// </summary>
    class script_asset_holds {
        private:
            struct problem {
                std::string owner = {};
                std::string field = {};
                bool seen = false;
            };

            struct held {
                assets::asset_handle handle = {};
                std::string owner = {};
                std::string field = {};
                bool reached = false;
                u64 queuedPass = 0;
                std::vector<problem> problems = {};
                bool timedOut = false;
            };

            struct tracked_owner {
                core::small_vector<assets::asset_ref<assets::binary_asset>, 1> references = {};
                bool raw = false;
            };

            struct mirror {
                ecs::observer_id removed = {};
                std::unordered_map<ecs::entity, tracked_owner> owners = {};
            };

            struct pending_write {
                ecs::entity owner = {};
                ecs::component_id type = {};
                bool raw = false;
            };

            struct sleeping_mirror {
                ecs::entity owner = {};
                ecs::component_id type = {};
            };

            std::unordered_map<u16, mirror> mMirrors = {};
            std::vector<pending_write> mWrites = {};
            std::vector<sleeping_mirror> mSleeping = {};
            ecs::world *mWorld = nullptr;
            assets::asset_manager *mAssets = nullptr;
            assets::asset_database *mDatabase = nullptr;
            scripting::script_runtime *mRuntime = nullptr;
            assets::asset_subscription mSubscription = {};
            std::unordered_map<assets::asset_id, held> mHeld = {};
            u64 mDatabaseRevision = 0;
            u64 mScriptRevision = 0;
            u64 mPass = 0;
            std::chrono::steady_clock::time_point mDeadline = {};
            std::function<void()> mProgress = {};
            bool mChanged = true;
            bool mCollectAfterRefresh = false;
            std::vector<assets::asset_type_id> mSuspended = {};
            std::unordered_set<assets::asset_id> mFailedAtDetach = {};

        public:
            script_asset_holds();
            ~script_asset_holds();

        public:
            void attach(
              assets::asset_manager &assets,
              assets::asset_database *database,
              scripting::script_runtime &runtime,
              std::function<void()> progress = {}
            );
            void detach();
            void update(std::span<const ecs::entity> unloading = {});
            void refresh_after_unload(bool noSurvivors);

        private:
            void give_up(assets::asset_id id);
            void let_go_of(std::span<const assets::asset_type_id> types, std::vector<assets::asset_id> &taken);
            void ask_again();

        private:
            void prepare(std::span<const scripting::script_entry_id> ids, bool firstBatch);
            void drain(std::vector<assets::asset_id> &queue, bool wait);
            void check_writes();
            void collect_mirrors(
              std::vector<assets::asset_id> &queue, const std::unordered_set<ecs::entity> &leaving
            );
            void collect_fields(u32 handle, std::vector<assets::asset_id> &queue, bool creatingOnly = false);
            void expand_prefab(const held &item, std::vector<assets::asset_id> &queue);
            void request(
              assets::asset_id id,
              assets::asset_type_id expected,
              std::string_view owner,
              std::string_view field,
              std::vector<assets::asset_id> &queue
            );
    };
}
