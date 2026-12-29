#pragma once

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/file_watcher.h"

#include "conjure/core/api.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/types.h"

#include <string>
#include <string_view>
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
            /// <summary>
            /// A file add_file() refused as a copy: its meta carries the uuid of an asset that was there.
            /// </summary>
            struct refused_copy {
                std::string assetPath = {};
                std::string filePath = {};
                asset_id uuid = {};   // what its meta declared when it was refused; null when it could not be read
            };

            asset_database *mDatabase = nullptr;
            asset_manager *mManager = nullptr;
            file_watcher *mWatcher = nullptr;
            core::jobs::job_system *mJobs = nullptr;
            std::vector<file_change> mChanges = {};
            std::vector<asset_id> mDeferred = {};   // first discoveries and same-type changes still in flight
            std::vector<asset_id> mReturned = {};   // owners whose source came back in the running update
            std::vector<asset_id> mTakenUp = {};    // of them: a scan had found the file before it was reported
            std::vector<asset_id> mRacing = {};     // loads that were in flight when their source came back
            std::vector<asset_id> mRepaired = {};      // damaged cached files rebuilt once, until the slot loads
            std::vector<refused_copy> mRefused = {};   // each once
            std::vector<std::string> mLostMetas = {};   // sources whose .meta was removed from beside them; each once
            std::vector<asset_id> mMustImport = {};    // of the running update: owners of a side file that changed
            u64 mRetryAtPass = 0;                      // the watcher pass that asks mRefused again; 0 = none waits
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
            /// importer or settings differ from the record's, or the owner is stale or not OK; a
            /// meta that appears beside a source whose import failed does not count, unless it is
            /// back after it was removed, and for a source without an importer a meta counts only
            /// once the importer it names is registered; an added or changed source is not imported
            /// when no import is owed and the file has the size and write time of its record, which
            /// is so for what the editor wrote and imported itself).
            /// Removed sources are handled first and added ones last, so a source moved or renamed with
            /// its meta outside the editor keeps its identity whichever of its two names sorts first,
            /// and it is not imported again while its cached files are current. Of the added ones, a
            /// file at a path that has a record comes first, then the others in the order a scan asks
            /// them (the shorter path first). Of several that carry the uuid of one asset, the one whose
            /// path differs from the asset's in the fewest names comes first, then one with the size and
            /// write time of its record. An asset that arrives together with a leftover copy mostly keeps
            /// its uuid so; nothing tells the two apart for certain. A
            /// file refused as a copy (its meta carries the uuid of an asset that is still there) is
            /// asked again one watcher pass after a file was removed, so copying first and deleting the
            /// original later is a move too; several are asked in that same order. The copy waits while
            /// the asset's meta is still at its path, and while the uuid has no record (the editor
            /// deleted the asset, and undoing that needs the uuid). An asset that comes back to the path
            /// it had takes its uuid back from such a copy and is imported once, also when it comes back
            /// after a restart (asset_database::remember_taken_uuid); one that comes back to another
            /// path does not, since nothing tells it from a copy then. A changed or removed side file
            /// imports the sources that read it, also one that was moved in the same update.
            /// Then it re-imports dirty sources (plus slots FAILED with CACHE_MISS or CACHE_CORRUPT whose
            /// record is OK: a source whose import failed waits for a change, and a damaged cached
            /// file is rebuilt once until its slot loads) and reloads changed assets and flagged
            /// dependents. Restored sources retry NOT_FOUND loads, including sub-assets; a load that is
            /// still in flight when its source comes back is retried once if it then fails for the
            /// source it missed. A changed UNLOADED slot gets its new type without loading. A type
            /// switch supersedes an in-flight load. First discoveries and same-type changes wait for
            /// LOADED; when the load they wait for fails instead, the slot is loaded once more, from
            /// what is cached by then.
            /// </summary>
            void update();

            /// <summary>
            /// Main thread. For an editor that watches only source files of one kind, e.g. ".cs": update their
            /// records and imports for changes to their sources or sidecars, without reloading live assets or
            /// repairing unrelated caches. Consumes all watcher events, ignoring other paths. An empty
            /// extension does the full update().
            /// </summary>
            void update_sources(std::string_view extension);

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
            void remember_refused(std::string assetPath, std::string_view filePath);
            // Whether a source that no asset has is to be registered: it was added, or it is reported as changed and
            // no scan has seen it, or it is an asset that was moved to the place of a copy.
            [[nodiscard]] bool asks_for_a_record(const file_change &change) const;

            /// <summary>
            /// Asks the refused copies again. One whose asset has gone, source and meta, becomes that asset.
            /// </summary>
            void retry_refused(std::vector<asset_id> &outDirty, std::vector<asset_id> &outCurrent);

            /// <summary>
            /// The file at 'assetPath' was refused for a uuid that a copy took when this path lost it: the
            /// record returns to the path and the copy is a refused copy again. False when that is not the case.
            /// </summary>
            [[nodiscard]] bool give_back(
              std::string_view assetPath,
              std::string_view filePath,
              std::vector<asset_id> &outDirty,
              std::vector<asset_id> &outCurrent
            );
            void reload_or_defer(const asset_id &id);
            void reload_deferred();
            void retry_missed();
    };
}
