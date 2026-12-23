#pragma once

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/file_watcher.h"

#include "conjure/core/api.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/types.h"

#include <string>
#include <vector>

// Hot reload (docs/design/05_assets.md 3.7): watcher changes -> dirty sources -> re-import ->
// reload dependents through the normal pipeline in dependency-depth order.

namespace conjure::assets {

    /// <summary>
    /// What the last update() did.
    /// </summary>
    struct hot_reload_report {
        u32 changesSeen = 0;
        u32 sourcesReimported = 0;
        u32 reloads = 0;
        std::vector<asset_id> reloaded = {};   // reloads, retries and in-flight type switches in order
        std::vector<asset_id> deferred = {};   // first discoveries and same-type changes waiting for LOADED
    };

    /// <summary>
    /// Drives re-import and reload from file changes. Main thread, after asset_manager::update().
    /// </summary>
    class CONJURE_API hot_reload_controller {
        private:
            asset_database *mDatabase = nullptr;
            asset_manager *mManager = nullptr;
            file_watcher *mWatcher = nullptr;
            core::jobs::job_system *mJobs = nullptr;
            std::vector<file_change> mChanges = {};
            std::vector<asset_id> mDeferred = {};   // first discoveries and same-type changes still in flight
            std::vector<asset_id> mReturned = {};   // owners whose source came back in the running update
            std::vector<asset_id> mRacing = {};     // loads that were in flight when their source came back
            std::vector<std::string> mRefused = {};   // asset paths add_file refused as copies, each once
            hot_reload_report mLastReport = {};

        public:
            hot_reload_controller(
              asset_database &database,
              asset_manager &manager,
              file_watcher &watcher,
              core::jobs::job_system &jobs
            );
            ~hot_reload_controller();

            hot_reload_controller(const hot_reload_controller &) = delete;
            hot_reload_controller &operator=(const hot_reload_controller &) = delete;

        public:
            /// <summary>
            /// Polls the watcher, classifies changes (a removed source marks its record
            /// MISSING_SOURCE, a re-added one restores it; a .meta change counts only when its
            /// importer or settings differ from the record's, or the owner is not OK or stale).
            /// Removed sources are handled before everything else, so a source moved or renamed with
            /// its meta outside the editor keeps its identity whatever its two names are, and it is
            /// not imported again while its cached files are current. A file refused as a copy (its
            /// meta carries the uuid of an asset that is still there) is tried again when a source is
            /// removed, so copying first and deleting the original later is a move too. Then it
            /// re-imports dirty sources (plus slots FAILED with CACHE_MISS whose record is OK: a
            /// source whose import failed waits for a change) and reloads changed assets and flagged
            /// dependents. Restored sources retry NOT_FOUND loads, including sub-assets; a load that is
            /// still in flight when its source comes back is retried once if it then fails for the
            /// source it missed. A changed UNLOADED slot gets its new type without loading. A type
            /// switch supersedes an in-flight load. First discoveries and same-type changes wait for
            /// LOADED; when the load they wait for fails instead, the slot is loaded once more, from
            /// what is cached by then.
            /// </summary>
            void update();

            /// <summary>
            /// Reload requests by the last update(), including retry_failed() and in-flight type switches.
            /// </summary>
            [[nodiscard]] u32 reloads_this_frame() const noexcept {
                return mLastReport.reloads;
            }

            [[nodiscard]] const hot_reload_report &last_report() const noexcept {
                return mLastReport;
            }

            /// <summary>
            /// Changed assets waiting for their in-flight load to finish before they reload.
            /// </summary>
            [[nodiscard]] usize deferred_count() const noexcept {
                return mDeferred.size();
            }

        private:
            /// <summary>
            /// Classifies the polled changes, removed sources first. outDirty gets the sources to look at;
            /// outCurrent those of them that arrived already imported and up to date (moved with their meta),
            /// which need no import.
            /// </summary>
            void collect_dirty(std::vector<asset_id> &outDirty, std::vector<asset_id> &outCurrent);
            void collect_change(
              const file_change &change,
              std::vector<asset_id> &outDirty,
              std::vector<asset_id> &outCurrent
            );
            void retry_refused(std::vector<asset_id> &outDirty, std::vector<asset_id> &outCurrent);
            void reload_or_defer(const asset_id &id);
            void reload_deferred();
            void retry_missed();
    };
}
