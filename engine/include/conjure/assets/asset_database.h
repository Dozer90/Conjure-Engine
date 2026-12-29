#pragma once

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"

#include "conjure/core/api.h"
#include "conjure/core/containers/flat_hash_map.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The editor/dev asset database (docs/design/05_assets.md 2.7, 3.6, 4.6): mounts, scan, .meta
// creation, content-hash staleness, parallel import into the cache, dependency graphs and the
// db.bin snapshot. Every mutating call is main-thread only; lookups take a shared lock and are
// safe from any thread, including importer jobs.

namespace conjure::assets {

    /// <summary>
    /// Why a record may not be loadable.
    /// </summary>
    enum class asset_record_status : u8 {
        OK = 0,
        MISSING_SOURCE,         // the source file disappeared; a loaded payload stays loaded
        META_INVALID,           // the sidecar is corrupt; never overwritten
        DUPLICATE_UUID,         // another source owns this uuid: the asset that had it, else the one asked first
                                // (of two files that both could be the asset moved, a known copy is asked last)
        IMPORT_FAILED,          // the last import failed; the previous blob, if any, is kept
        NO_IMPORTER,            // no importer for the extension; browsable, never loadable
        CYCLIC_DEPENDENCY       // member of a dependency cycle found at import
    };

    /// <summary>
    /// Upper-case name of a status.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(asset_record_status status) noexcept;

    /// <summary>
    /// What a source registration may assume about its sidecar. A source event alone says nothing
    /// about a new uuid in a sidecar that may still be changing.
    /// </summary>
    enum class meta_policy : u8 {
        CREATE_IF_MISSING = 0,   // explicit import or a source the database has never seen
        REQUIRE_EXISTING,        // reimport or a stable sidecar change
        MATCH_REFUSED_UUID       // a source event can take up a copy only under its last refused uuid
    };

    /// <summary>
    /// One asset or sub-asset known to the database.
    /// </summary>
    struct asset_record {
        asset_id id = {};
        asset_id parentId = {};                        // primary asset of a sub-asset; null for primaries
        asset_type_id type = asset_type_id::INVALID;   // known once imported (or from the snapshot)
        u32 mountIndex = 0;
        std::string relativePath = {};                 // forward slashes, relative to the mount root
        std::string subPath = {};                      // "" for the primary
        std::string importerId = {};
        std::string displayName = {};
        u32 importerVersion = 0;
        u64 sourceSize = 0;                            // of the source file when sourceHash was taken
        i64 sourceWriteTime = 0;                       // likewise: a file that still has both is not read again
        u64 sourceHash = 0;                            // source bytes + side files, sorted by path
        u64 settingsHash = 0;
        u64 payloadHash = 0;                           // of the last blob produced; 0 when never imported
        asset_record_status status = asset_record_status::OK;

        /// <summary>
        /// True for a sub-asset.
        /// </summary>
        [[nodiscard]] bool is_sub_asset() const noexcept {
            return !subPath.empty();
        }
    };

    /// <summary>
    /// How the database handles source metadata. A linked plugin can create missing sidecars and finish them
    /// with the first import's part ids. A read-only root supplies all its sidecars and reserves their ids.
    /// </summary>
    enum class meta_access : u8 {
        WRITABLE,
        CREATE_MISSING,
        READ_ONLY
    };

    /// <summary>
    /// A root directory of sources, addressed as "<name>://<relative path>". Its sources, metas and side files are
    /// read through its own file system; the cache and the snapshot stay in the database's. The database never writes
    /// into a read-only mount: its metas are committed, and a missing or invalid one is an error naming the file.
    /// </summary>
    struct asset_mount {
        std::string name = {};                             // "assets", "engine"
        std::string rootPath = {};                         // directory inside fileSystem
        core::vfs::file_system *fileSystem = nullptr;      // the database's own unless add_mount() named another
        bool readOnly = false;
        std::function<meta_access(std::string_view)> pathAccess = {};

        /// <summary>
        /// Access for a source relative to this mount. A read-only mount always reserves its ids.
        /// </summary>
        [[nodiscard]] meta_access access_for(std::string_view relativePath) const {
            if (readOnly) {
                return meta_access::READ_ONLY;
            }
            return pathAccess ? pathAccess(relativePath) : meta_access::WRITABLE;
        }
    };

    /// <summary>
    /// The pieces of "mount://relative/path#sub/path".
    /// </summary>
    struct asset_path_parts {
        std::string_view mount = {};
        std::string_view relativePath = {};
        std::string_view subPath = {};
    };

    /// <summary>
    /// Splits an asset path. nullopt when there is no "://" or the mount or path is empty.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<asset_path_parts> split_asset_path(std::string_view assetPath) noexcept;

    /// <summary>
    /// True for a path relative to a mount's root that no scan lists, whatever lies there: anything in the folder
    /// .conjure at the root, which holds the editor's own files, and a name an atomic write gives its temporary.
    /// </summary>
    [[nodiscard]] CONJURE_API bool is_left_out_of_scan(std::string_view relativePath) noexcept;

    /// <summary>
    /// Builds "mount://relative#sub" (the '#' part only when subPath is not empty).
    /// </summary>
    [[nodiscard]] CONJURE_API std::string make_asset_path(
      std::string_view mount,
      std::string_view relativePath,
      std::string_view subPath = {}
    );

    /// <summary>
    /// What scan() found.
    /// </summary>
    struct scan_report {
        u32 filesScanned = 0;
        u32 recordsAdded = 0;
        u32 recordsRemoved = 0;
        u32 metasCreated = 0;
        u32 duplicateUuids = 0;
        u32 invalidMetas = 0;
        u32 missingImporters = 0;
        u32 hashed = 0;                      // sources whose hash was recomputed
        std::vector<asset_id> stale = {};    // primaries whose blobs must be (re)imported
        std::vector<std::pair<asset_id, std::string>> copyWarnings = {};   // excluded id and warning for export
    };

    /// <summary>
    /// One source that failed to import.
    /// </summary>
    struct import_failure {
        asset_id id = {};
        std::string assetPath = {};
        std::string message = {};
    };

    /// <summary>
    /// Messages from one source's most recent import, without log prefixes. A success has an empty failure.
    /// </summary>
    struct import_diagnostics {
        u64 attempt = 0;   // changes on every completed import of this source, even with an identical payload
        std::string failure = {};
        std::vector<std::string> warnings = {};
    };

    /// <summary>
    /// What import() did.
    /// </summary>
    struct import_report {
        u32 sourcesImported = 0;
        u32 assetsProduced = 0;
        u32 sourcesFailed = 0;
        u32 sourcesSkipped = 0;                       // unknown ids or records that cannot import
        std::vector<asset_id> changed = {};           // assets whose payload hash changed or that are new
        std::vector<import_failure> failures = {};
        std::vector<std::string> warnings = {};
    };

    /// <summary>
    /// How far the deferred imports are: the sources asset_database::defer_stale_imports() listed, and those of
    /// them that still wait.
    /// </summary>
    struct deferred_import_progress {
        u32 total = 0;
        u32 remaining = 0;
    };

    /// <summary>
    /// How much one batch of deferred imports takes. A batch is imported side by side and each source is held in
    /// memory whole, with what it decodes to, so the bytes keep a batch of large files small. A batch has one
    /// source at least, whatever its size. The side files of a source are not counted.
    /// </summary>
    struct deferred_import_limits {
        usize sources = 1;
        u64 sourceBytes = u64{128} * 1024 * 1024;
    };

    /// <summary>
    /// Takes the source files that asset_database::delete_assets() would remove, so that a caller can move them away
    /// and bring them back later (the editor's undo). The files are staged under other names by then, and nothing has
    /// been removed of the group's sources that come later.
    /// </summary>
    class CONJURE_API deleted_source_keeper {
        public:
            deleted_source_keeper();
            virtual ~deleted_source_keeper();

            deleted_source_keeper(const deleted_source_keeper &) = default;
            deleted_source_keeper &operator=(const deleted_source_keeper &) = default;
            deleted_source_keeper(deleted_source_keeper &&) noexcept = default;
            deleted_source_keeper &operator=(deleted_source_keeper &&) noexcept = default;

        public:
            /// <summary>
            /// The source of 'id' lies at 'path' of 'files'. True when it has been moved away from there; false leaves
            /// it to be removed. An error puts the whole deletion back.
            /// </summary>
            [[nodiscard]] virtual core::result<bool> keep(
              const asset_id &id,
              core::vfs::file_system &files,
              std::string_view path
            ) = 0;

            /// <summary>
            /// Moves a source that keep() moved away back to 'path', because a later file could not be deleted.
            /// </summary>
            [[nodiscard]] virtual core::result<void> give_back(
              const asset_id &id,
              core::vfs::file_system &files,
              std::string_view path
            ) = 0;
    };

    /// <summary>
    /// A free name beside the file at 'path' of 'files', for a caller that sets the file aside while it writes another
    /// in its place: the one a deletion stages a file under. No scan takes such a file for a source, and a scan names
    /// one in a WARN, so a file that a crash left there can be found. Creates nothing.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::string> set_aside_name(
      core::vfs::file_system &files,
      std::string_view path
    );

    struct cook_control;

    /// <summary>
    /// The project's sources, their identities and their cooked state.
    /// </summary>
    class CONJURE_API asset_database {
        private:
            friend class cook_snapshot;
            friend class asset_cooker;
            const cook_control *mCook = nullptr;   // only on a private export snapshot
            [[nodiscard]] core::result<scan_report> scan_sources();

            struct entry {
                asset_record record = {};
                std::vector<asset_id> dependencies = {};   // sorted, unique
                std::vector<std::string> sideFiles = {};   // asset paths, primaries only
                u64 importAttempt = 0;
                std::shared_ptr<const import_diagnostics> lastImport = {};   // shared with a scan's copy, never saved
                bool forceReimport = false;                // importer changed, payload damaged or saved import owed
                bool lostSubAsset = false;                 // a scan or a move found it owed an import; stale until then
                bool stale = false;                        // the source needs an import; primaries only
                u32 firstEdge = 0;                         // CSR into mForwardEdges
                u32 edgeCount = 0;
                u32 firstReverseEdge = 0;                  // CSR into mReverseEdges
                u32 reverseEdgeCount = 0;
            };

            /// <summary>
            /// A sub-asset uuid that a meta holds for a sub-asset its source does not produce now, so no record
            /// says whose it is: the primary whose meta the scan read first. Its meta says under which sub path.
            /// </summary>
            struct sub_asset_claim {
                asset_id source = {};
            };

            /// <summary>
            /// The sub-asset that a uuid belongs to, when a meta of another asset names that uuid.
            /// </summary>
            struct sub_asset_owner {
                std::string assetPath = {};   // "mount://path#sub"
                bool recorded = false;        // a record has the uuid; otherwise the owner's meta alone keeps it
            };

            /// <summary>
            /// A uuid that a copy was given after the asset's own source and meta had gone, and the asset path
            /// the asset had. The asset takes it back when it returns there, wherever the copy is by then.
            /// </summary>
            struct taken_uuid {
                asset_id id = {};
                std::string originalPath = {};
                u64 standInHash = 0;   // what the copy held when a scan first saw it with the uuid; 0 = none did
            };

            /// <summary>
            /// Size, write time and declared uuid of a file that a scan or add_file() refused as a copy.
            /// </summary>
            struct left_out_file {
                u64 size = 0;
                i64 writeTime = 0;
                asset_id uuid = {};
            };

            struct source_job;

            core::vfs::file_system *mFileSystem = nullptr;
            importer_registry *mImporters = nullptr;
            const asset_type_registry *mTypes = nullptr;
            core::jobs::job_system *mJobs = nullptr;

            std::vector<asset_mount> mMounts = {};
            std::unique_ptr<asset_cache> mCache = nullptr;
            std::string mCacheRoot = {};
            std::string mPlatform = {};

            mutable std::shared_mutex mMutex = {};
            std::atomic<u64> mRevision = 0;                                        // see revision()
            std::vector<entry> mEntries = {};                                      // guarded by mMutex
            core::flat_hash_map<asset_id, usize> mIndexById = {};                 // guarded by mMutex
            core::flat_hash_map<std::string, usize> mIndexByPath = {};             // "mount://rel#sub"
            core::flat_hash_map<std::string, std::vector<asset_id>> mSideFileOwners = {};
            std::vector<std::vector<usize>> mChildren = {};                        // sub-asset entries per entry
            std::vector<usize> mForwardEdges = {};
            std::vector<usize> mReverseEdges = {};
            core::flat_hash_map<asset_id, sub_asset_claim> mSubAssetClaims = {};   // by sub-asset uuid; main thread
            u64 mStaleFingerprint = 0;   // the importers and types the last full stale pass saw; main thread
            std::vector<taken_uuid> mTaken = {};   // of one uuid in the order it was taken; saved; main thread
            core::flat_hash_map<std::string, left_out_file> mLeftOut = {};   // refused copies, main thread
            // Linked sidecars created here and still awaiting their first import. Main thread, by asset path.
            core::flat_hash_map<std::string, std::string> mNewLinkedMetas = {};
            u32 mSnapshotHolds = 0;      // open hold_snapshot() calls; main thread
            bool mSnapshotDue = false;   // an edit asked for the snapshot while a hold was open; main thread
            core::flat_hash_set<std::string> mSharedPaths = {};   // paths of two records or more; with mMutex
            u32 mCycleHolds = 0;         // open hold_cycle_check() calls; main thread
            bool mCycleCheckDue = false;   // a re-pointed source asked for the check while a hold was open

            // The deferred imports; main thread. A source waits while it is in mDeferred: the queue gives the order
            // and may still name sources that were imported some other way.
            std::vector<asset_id> mDeferredQueue = {};
            core::flat_hash_set<asset_id> mDeferred = {};
            u32 mDeferredTotal = 0;
            // Present during a copy import. Null id for one group, otherwise the first source of the second group.
            std::optional<asset_id> mCopyBoundary = {};
            bool mDeferring = false;            // the log and the snapshot of the deferred imports are still owed
            u32 mDeferredSinceSave = 0;         // sources imported since the snapshot was last saved
            import_report mDeferredReport = {};     // of every import since the deferral began, without 'changed'
            bool mImporting = false;            // inside import_sources()
            bool mCheckFolderRemovals = true;   // finish interrupted permanent removals on the first scan

        public:
            /// <summary>
            /// 'jobs' (optional) parallelises source hashing during scan(); without it hashing runs
            /// inline. Imports take their job system as an argument.
            /// </summary>
            asset_database(
              core::vfs::file_system &fileSystem,
              importer_registry &importers,
              const asset_type_registry &types,
              core::jobs::job_system *jobs = nullptr
            );
            ~asset_database();

            asset_database(const asset_database &) = delete;
            asset_database &operator=(const asset_database &) = delete;

        public:
            /*---------------------------------------------------------------*/
            // Setup

            /// <summary>
            /// Adds a mount over a directory of the database's file system. ALREADY_EXISTS for a repeated
            /// name, INVALID_ARGUMENT for an empty one. Mounts are scanned in the order they were added.
            /// </summary>
            [[nodiscard]] core::result<void> add_mount(std::string_view mountName, std::string_view rootPath);

            /// <summary>
            /// Adds a mount over a directory of another file system, which must outlive the database: the
            /// engine's content is mounted this way, read-only. A read-only mount is never written: a missing
            /// or unreadable meta leaves its record META_INVALID, a meta naming no registered importer leaves
            /// it NO_IMPORTER, each logged as an error naming the meta; add_file of a file without its meta is
            /// META_INVALID; every edit of its assets is refused with PERMISSION_DENIED. Its uuids are claimed
            /// before a writable mount's, so a project copy of one of its files with the meta is the
            /// DUPLICATE_UUID. move_asset between mounts on different file systems is INVALID_ARGUMENT.
            /// A mixed mount can supply pathAccess to apply the policy of each root to its relative paths.
            /// It must outlive the mount and must not call the database. Errors as the other form.
            /// </summary>
            [[nodiscard]] core::result<void> add_mount(
              std::string_view mountName,
              std::string_view rootPath,
              core::vfs::file_system &fileSystem,
              bool readOnly,
              std::function<meta_access(std::string_view)> pathAccess = {}
            );

            [[nodiscard]] std::span<const asset_mount> mounts() const noexcept {
                return mMounts;
            }

            /// <summary>
            /// Opens the cache under cacheRoot for a platform and loads the db.bin snapshot when
            /// it is valid: one written with fewer mounts is, when they are the first ones configured, in the
            /// same order. Must precede scan().
            /// </summary>
            [[nodiscard]] core::result<void> open(std::string_view cacheRoot, std::string_view platform);

            [[nodiscard]] bool is_open() const noexcept {
                return mCache != nullptr;
            }

            /// <summary>
            /// The cache opened by open(), or nullptr.
            /// </summary>
            [[nodiscard]] const asset_cache *cache() const noexcept {
                return mCache.get();
            }

            [[nodiscard]] const asset_type_registry &types() const noexcept {
                return *mTypes;
            }

            /// <summary>
            /// The importers the database imports with, as they are registered now.
            /// </summary>
            [[nodiscard]] const importer_registry &importers() const noexcept {
                return *mImporters;
            }

            /// <summary>
            /// The database's own file system: the cache, the snapshot and the mounts added without one. A
            /// record's source lives in its mount's file system (mounts()[record.mountIndex].fileSystem).
            /// </summary>
            [[nodiscard]] core::vfs::file_system &vfs() const noexcept {
                return *mFileSystem;
            }

            [[nodiscard]] std::string_view platform() const noexcept {
                return mPlatform;
            }

            /*---------------------------------------------------------------*/
            // Scan and import (main thread)

            /// <summary>
            /// Walks every mount, creates missing .meta files, applies the duplicate-uuid policy,
            /// hashes changed sources, marks removed sources MISSING_SOURCE, computes the stale set,
            /// deletes leftover *.tmp blobs and saves the snapshot. A uuid that two sources declare
            /// stays with a read-only mount's source, then with the asset that had it before the
            /// scan while its source is at its path and its meta still declares it or cannot be read
            /// (so a copy made with its meta is the one excluded). A source that lost its uuid to a
            /// copy (remember_taken_uuid) counts as that asset when it is back at its path with its
            /// own .meta, and is owed an import. Then the uuid is with the one asked first: by
            /// mount, then the shorter path, then the path that sorts first (a copy nearly always has
            /// the longer name). When the asset's source has left its path, a file that the last scan left out
            /// as a copy is asked after one it did not know (the snapshot keeps those records). A
            /// path whose asset another file declares now, while its own meta declares another
            /// uuid, holds a new asset that inherits nothing: the asset was moved with its meta.
            /// The records keep their path order. A scan that finds a source owed an import
            /// for a sub-asset it lost leaves the snapshot to that import. A .meta
            /// that cannot be written leaves its record META_INVALID (retried by the next scan)
            /// instead of failing the scan. So does a source without a .meta whose path has a name
            /// that is not portable (path_utils::is_portable_name): it gets no .meta, and a WARN
            /// names the file and says whether to rename it or its folder. INVALID_STATE before open().
            /// </summary>
            [[nodiscard]] core::result<scan_report> scan();

            /// <summary>
            /// The primaries whose source needs an import, in record order. scan() checks every source; an
            /// edit of one asset (an import, add_file, write_meta, a source marked missing or present) checks
            /// that asset's source only, and every source again when the registered importers or asset types
            /// have changed since the last full check. Any thread.
            /// </summary>
            [[nodiscard]] std::vector<asset_id> stale_ids() const;

            /// <summary>
            /// True when the asset's source needs an import (a sub-asset answers for its source). Any thread.
            /// </summary>
            [[nodiscard]] bool is_stale(const asset_id &id) const;

            /// <summary>
            /// Main thread. Marks a source whose cached payload failed validation, including any of its parts.
            /// Saves the request for the next import or start. A failed snapshot write drops the new request.
            /// </summary>
            [[nodiscard]] core::result<void> request_cache_repair(const asset_id &id);

            /// <summary>
            /// Imports every stale primary.
            /// </summary>
            [[nodiscard]] core::result<import_report> import_stale(core::jobs::job_system &jobs);

            /// <summary>
            /// Imports the sources of the given ids (sub-asset ids import their primary), one job
            /// per source, writes blobs into the cache and merges the results. A failing source is
            /// recorded IMPORT_FAILED and keeps its previous blobs; the call itself fails only with
            /// INVALID_STATE before open(). The cached files of a source are replaced only once all of them
            /// are written, so a write that fails replaces none. A source whose meta gives a sub-asset it
            /// produces the uuid of another asset, or one uuid twice, is refused with DUPLICATE_UUID and nothing
            /// of it is written. A call with nothing to import writes no import log and no snapshot.
            /// </summary>
            [[nodiscard]] core::result<import_report> import(
              std::span<const asset_id> ids,
              core::jobs::job_system &jobs
            );

            /*---------------------------------------------------------------*/
            // Deferred imports (main thread): the editor opens before every stale source is imported

            /// <summary>
            /// Lists every stale source for a later import, smallest file first, in place of an import_stale().
            /// They stay stale until import_deferred() reaches them, import_deferred_for() is told that something
            /// needs one now, or any import() names one. A source leaves the list when its import is tried,
            /// also when it fails or cannot run because the file has gone, so the list always ends. A source
            /// that a scan found it lost a sub-asset to another goes first: the snapshot waits for its import.
            /// delete_assets() takes what it deletes off the list, and it counts as done.
            /// A write_meta() that changes the importer or a setting takes the source off the list as well, for its
            /// caller or hot reload to import. A dependency cycle with a listed source in it is not one yet:
            /// CYCLIC_DEPENDENCY waits until the source is imported and its new dependencies are known.
            /// The import log is written once, when the last one is done, with every failure since this call,
            /// and so is the snapshot, which is also saved now and then on the way.
            /// </summary>
            void defer_stale_imports();

            /// <summary>
            /// Starts deferred imports of just these newly registered primary ids in order. No other list may
            /// be active. Unless null, 'boundary' starts a separate batch after the sources it needs. Main thread.
            /// </summary>
            void defer_copies(std::span<const asset_id> sources, asset_id boundary);

            /// <summary>Whether the active list belongs to a newly published copy. Main thread only.</summary>
            [[nodiscard]] bool importing_copies() const noexcept {
                return mCopyBoundary.has_value();
            }

            [[nodiscard]] deferred_import_progress deferred_imports() const noexcept {
                return {mDeferredTotal, static_cast<u32>(mDeferred.size())};
            }

            /// <summary>
            /// True while the import of the asset's source is deferred. A sub-asset answers for its source, also one
            /// that only the source's meta lists, because the last import did not produce it.
            /// </summary>
            [[nodiscard]] bool is_import_deferred(const asset_id &id) const;

            /// <summary>
            /// The sources the next import_deferred() with these limits imports, in order, so that the largest
            /// can be named to the person before the import holds up the frame. Empty when none waits.
            /// </summary>
            [[nodiscard]] std::vector<asset_id> next_deferred(const deferred_import_limits &limits) const;

            /// <summary>
            /// Puts the deferred sources among 'ids' (a sub-asset stands for its source) at the head of the list,
            /// for something that needs them soon and can wait for its turn.
            /// </summary>
            void advance_deferred(std::span<const asset_id> ids);

            /// <summary>
            /// Imports the next batch of the list, all its sources side by side. An empty report when none waits.
            /// Failures are logged as import() logs them, and the warnings are logged too. INVALID_STATE before
            /// open().
            /// </summary>
            [[nodiscard]] core::result<import_report> import_deferred(
              const deferred_import_limits &limits,
              core::jobs::job_system &jobs
            );

            /// <summary>
            /// Imports the deferred sources among 'ids' now, side by side, and nothing else; costs next to nothing
            /// when there are none. The caller waits for it: large files are named in the log first. Otherwise
            /// as import_deferred().
            /// </summary>
            [[nodiscard]] core::result<import_report> import_deferred_for(
              std::span<const asset_id> ids,
              core::jobs::job_system &jobs
            );

            /// <summary>
            /// The deferred sources that an asset and everything it uses need, as far as that is known: what a deferred
            /// source uses shows once it is imported, so ask again after an import. Empty when nothing it uses waits.
            /// </summary>
            [[nodiscard]] std::vector<asset_id> deferred_used_by(const asset_id &root) const;

            /// <summary>
            /// import_deferred_for() for an asset and everything it uses, directly or not: imports what
            /// deferred_used_by() names, round by round, until nothing it uses waits any more.
            /// </summary>
            [[nodiscard]] core::result<import_report> import_deferred_closure(
              const asset_id &root,
              core::jobs::job_system &jobs
            );

            /// <summary>
            /// Ends the deferral early: writes the import log and the snapshot for what was imported. What still
            /// waited stays stale, for the next start to import. Nothing when no deferral is going on.
            /// </summary>
            void stop_deferring_imports();

            /*---------------------------------------------------------------*/
            // Editing (main thread)

            /// <summary>
            /// Registers a source that exists on disk but was not scanned yet, or retries a source that
            /// a scan excluded as META_INVALID or DUPLICATE_UUID. A repair keeps the family whose uuid
            /// the sidecar names. The transient record goes only on success. REQUIRE_EXISTING gives NOT_FOUND
            /// for a missing sidecar. MATCH_REFUSED_UUID gives ALREADY_EXISTS if a scan set the file aside
            /// and its sidecar is unreadable or no longer declares the same uuid.
            /// NOT_FOUND when the file is missing, ALREADY_EXISTS when it is known, INVALID_ARGUMENT
            /// when the path leaves its mount ("assets://../x", an absolute path), is inside the cache, or
            /// has no .meta and a name that is not portable (the answer create_asset and move_asset give).
            /// A sub-asset whose uuid in an existing .meta is already taken gets no record (WARN).
            /// A file whose .meta carries the uuid of an asset whose own source is gone is that asset, moved
            /// or renamed with its meta outside the editor: its record and sub-assets are re-pointed to the
            /// new path and its uuid is returned. Sub-assets the records know and the moved meta lacks are
            /// written into it. A move repairs nothing: a source whose import had failed, or whose meta lists
            /// a sub-asset uuid that another asset has now, is stale and is imported once more. DUPLICATE_UUID
            /// when the uuid's source is still there (a copy), when the uuid is a sub-asset's, or when either
            /// mount is read-only; the message names the asset that has the uuid and what to do. Either
            /// of the two files can be the one to keep, and the message says how to keep each, except that the
            /// file of a read-only mount or of a sub-asset is not for removing: this file's .meta is. When another file
            /// has taken the asset's path, this file may be the asset: the message says to keep both and restart,
            /// since the next scan() tells them apart. A source whose .meta a scan could not read still
            /// keeps its uuid against copies, also once the .meta is repaired.
            /// </summary>
            [[nodiscard]] core::result<asset_id> add_file(
              std::string_view assetPath,
              meta_policy policy = meta_policy::CREATE_IF_MISSING
            );

            /// <summary>
            /// Writes a new source and its .meta with the given importer, then registers it. The
            /// source is removed again when its .meta cannot be written; INVALID_ARGUMENT when the
            /// path leaves its mount or one of its names is not portable
            /// (core::vfs::path_utils::is_portable_name), before anything is written.
            /// </summary>
            [[nodiscard]] core::result<asset_id> create_asset(
              std::string_view assetPath,
              std::string_view importerId,
              std::span<const std::byte> initialBytes
            );

            /// <summary>
            /// Renames the source and its .meta; the uuid and every sub-asset uuid are kept.
            /// INVALID_ARGUMENT when the new path leaves its mount or one of its names is not
            /// portable (core::vfs::path_utils::is_portable_name), before anything is moved.
            /// </summary>
            [[nodiscard]] core::result<void> move_asset(const asset_id &id, std::string_view newAssetPath);

            /// <summary>
            /// Moves project sources and their side files as one editor operation. Names are relative
            /// to assets://. The main-thread callback moves the entries and their metadata on disk,
            /// or restores the old layout on failure. It must not reenter the database. Publishes
            /// all new paths together on success and flags rewritten sources for the next import.
            /// </summary>
            [[nodiscard]] core::result<void> relocate_sources(
              std::span<const std::pair<std::string, std::string>> paths,
              std::span<const std::string> rewritten,
              const std::function<core::result<void>()> &move
            );

            /// <summary>
            /// Remembers that a copy took over the uuid of a primary whose own source, at 'originalPath' (an
            /// asset path), and its .meta had gone. The hot reload controller calls it; a scan() that gives a
            /// uuid to a file it knows for a copy remembers the same. The snapshot saves it, so the source
            /// gets the uuid back when it returns to that path with its own .meta: from the hot reload controller
            /// while the editor is open, else from the next scan(). It ends when the asset is at that path again,
            /// however it came there, when move_asset() moves it, and at the first scan() that finds no record of
            /// the uuid (the asset was deleted, and the delete was not undone). It also ends once the copy is the
            /// file people work on: a scan() notes what the copy holds, and a later one that finds other content
            /// there, and the source still away, ends it. An asset keeps the last 8 such paths.
            /// </summary>
            void remember_taken_uuid(const asset_id &id, std::string_view originalPath);

            /// <summary>
            /// Files at these asset paths are gone. The ones that a scan or add_file() had left out as copies
            /// are forgotten, so that a file which comes to such a path later is not taken for the copy. The
            /// hot reload controller calls it with the sources the watcher reports removed.
            /// </summary>
            void forget_left_out(std::span<const std::string> assetPaths);

            /// <summary>
            /// Whether a copy took the uuid from a source at 'assetPath' that has not come back since.
            /// </summary>
            [[nodiscard]] bool was_uuid_taken_from(const asset_id &id, std::string_view assetPath) const;

            /// <summary>
            /// Deletes the source, its .meta, its blobs and its records. Of a shadowed asset (is_shadowed) only its
            /// records and blobs go: the files at its path belong to the other asset.
            /// </summary>
            [[nodiscard]] core::result<void> delete_asset(const asset_id &id);

            /// <summary>
            /// Deletes distinct primary assets together. An empty list, a repeated or unknown id, a sub-asset
            /// or a read-only mount fails before any removal. A file failure rolls back the group and reports
            /// any failed recovery. Success rebuilds the indexes once and requests a single snapshot. 'keeper'
            /// gets each source file in place of its removal (deleted_source_keeper). 'outUnchanged' is true
            /// only on a refusal before any change or after all staged files were restored.
            /// </summary>
            [[nodiscard]] core::result<void> delete_assets(
              std::span<const asset_id> ids,
              deleted_source_keeper *keeper = nullptr,
              bool *outUnchanged = nullptr
            );

            /// <summary>
            /// One folder's records for a whole-tree move. Owned by local history, including while
            /// the sources are out of the project. No source or cooked file contents are held here.
            /// </summary>
            class folder_records {
                private:
                    friend class asset_database;
                    const asset_database *mOwner = nullptr;
                    u32 mMount = 0;
                    std::string mFolder = {};
                    std::vector<entry> mSaved = {};
                    std::vector<std::pair<asset_id, sub_asset_claim>> mClaims = {};
                    std::vector<std::pair<std::string, left_out_file>> mExcluded = {};
                    std::vector<taken_uuid> mTaken = {};
                    usize mMemory = 0;

                public:
                    /// <summary>Whether the captured folder held this id as a record or a claim in a sidecar.</summary>
                    [[nodiscard]] bool contains(const asset_id &id) const noexcept {
                        for (const auto &item : mSaved) {
                            if (item.record.id == id) {
                                return true;
                            }
                        }
                        for (const auto &claim : mClaims) {
                            if (claim.first == id) {
                                return true;
                            }
                        }
                        return false;
                    }

                    /// <summary>Approximate retained memory for history's limit.</summary>
                    [[nodiscard]] usize memory() const noexcept {
                        return mMemory;
                    }
            };

            /// <summary>
            /// Captures the records under a writable project folder, including parts and claims.
            /// Main thread only. The caller checks the actual folder without following links.
            /// </summary>
            [[nodiscard]] core::result<folder_records> capture_folder(std::string_view assetPath) const;

            /// <summary>
            /// Checks whether another live source holds the folder or one of its saved ids.
            /// Returns ALREADY_EXISTS with that source's path. A missing record does not occupy a place.
            /// Main thread only. The caller checks unregistered files separately.
            /// </summary>
            [[nodiscard]] core::result<void> check_folder_restore(const folder_records &folder) const;

            /// <summary>
            /// Checks ownership before calling 'move' once on the main thread. The callback must only
            /// move the tree, leaving it in place on failure. On success detaches the records, or puts
            /// them back for a restore. The move does not import. A watcher may subsequently reimport a model
            /// whose side files have appeared again. A failed check or move leaves records alone.
            /// </summary>
            [[nodiscard]] core::result<void> move_folder(
              const folder_records &folder,
              bool restore,
              const std::function<core::result<void>()> &move
            );

            /// <summary>
            /// The same for several captured trees at once: either all of their records change or none do,
            /// and the index file is written once. A single file counts as a tree. The trees must
            /// belong to one mount, and none may lie inside another. With 'undoCopies', a successful removal
            /// can also take back a deferred copy list, but only if these trees own every waiting source.
            /// </summary>
            [[nodiscard]] core::result<void> move_folders(
              std::span<const folder_records *const> folders,
              bool restore,
              const std::function<core::result<void>()> &move,
              bool undoCopies = false
            );

            /// <summary>
            /// Permanent deletion. Moves a folder into private staging beside it before removing
            /// anything. After the move it stays deleted. A nonempty success message names a partial
            /// purge for the next project start to finish. A failed move changes no project source.
            /// </summary>
            [[nodiscard]] core::result<std::string> discard_folder(const folder_records &folder);

            /// <summary>
            /// Marks a primary (and its sub-assets) MISSING_SOURCE without a full scan: the hot
            /// reload controller calls it when the watcher reports the source file removed, so
            /// later loads fail with NOT_FOUND while an already loaded payload stays loaded.
            /// NOT_FOUND for an unknown id; a sub-asset id marks its primary.
            /// </summary>
            [[nodiscard]] core::result<void> mark_source_missing(const asset_id &id);

            /// <summary>
            /// Reverses mark_source_missing() once the source file exists again (the file was
            /// moved back or re-created): the status returns to OK (or NO_IMPORTER), the size and
            /// write time are refreshed and the source is stale if its content changed. NOT_FOUND
            /// for an unknown id or when the file is still absent.
            /// </summary>
            [[nodiscard]] core::result<void> mark_source_present(const asset_id &id);

            /// <summary>
            /// Takes the size, the write time and the content hash of a NO_IMPORTER source from its file, as a scan
            /// would. The hot reload controller calls it for a saved file that no importer reads, which has nothing
            /// to import. A file of more than 16 MB gets the hash 0, and the next scan hashes it: this runs inside a
            /// frame. INVALID_STATE for a record in another state, NOT_FOUND without a record or a file.
            /// </summary>
            [[nodiscard]] core::result<void> refresh_source(const asset_id &id);

            /// <summary>
            /// Captures a primary whose file is absent, its children and its optional .meta for undo. The watcher
            /// need not have run. Of a shadowed primary (is_shadowed) only the records are captured. Main thread
            /// only. The result is opaque and valid only within this database.
            /// </summary>
            [[nodiscard]] core::result<std::vector<std::byte>> capture_missing_asset(const asset_id &id) const;

            /// <summary>
            /// Restores the captured family as MISSING_SOURCE and its original .meta if present. Never creates
            /// a source. An older missing record can wait at the same path. Refuses a file, sidecar,
            /// live record or new uuid owner; records captured from a shadowed primary come back beside whatever
            /// is at the path. Main thread only.
            /// </summary>
            [[nodiscard]] core::result<void> restore_missing_asset(
              const asset_id &id,
              std::string_view assetPath,
              std::span<const std::byte> backup
            );

            /// <summary>
            /// Reads the .meta of a primary (or of a sub-asset's primary).
            /// </summary>
            [[nodiscard]] core::result<asset_meta> read_meta(const asset_id &id) const;

            /// <summary>
            /// Writes the .meta of a primary and refreshes the record (settings hash, importer).
            /// A changed uuid is refused with INVALID_ARGUMENT and logged: it would orphan references.
            /// A sub-asset the last import dropped (no blob) gets no record back from the meta. An
            /// imported primary switched to another importer is stale until its next import, even
            /// when both importers share a version and settings.
            /// </summary>
            [[nodiscard]] core::result<void> write_meta(const asset_id &id, const asset_meta &meta);

            /// <summary>
            /// Makes a registered importer the one a primary's .meta names ("import as"): the way to
            /// import a file with an importer that reads its format without claiming its extension, such
            /// as a .glb as collision geometry instead of a render model. The meta takes the importer's
            /// version and default settings, since the previous importer's settings mean nothing to it,
            /// and the asset is stale until its next import; its uuid is kept. Naming the importer the
            /// meta already has changes nothing. NO_IMPORTER for an id that is not registered; otherwise
            /// the errors of read_meta and write_meta.
            /// </summary>
            [[nodiscard]] core::result<void> set_importer(const asset_id &id, std::string_view importerId);

            /// <summary>
            /// Persists the records to <cacheRoot>/db.bin. Purely a cache; rebuilt when missing. Writes now, with
            /// or without a hold_snapshot().
            /// </summary>
            [[nodiscard]] core::result<void> save_snapshot() const;

            /// <summary>
            /// True while importers are running or a caller holds snapshot writes for a batch of edits.
            /// The hold covers the gaps between files when an import spans several frames. Main thread only.
            /// </summary>
            [[nodiscard]] bool has_open_batch() const noexcept {
                return mSnapshotHolds != 0 || mImporters->imports_in_flight() != 0;
            }

            /// <summary>
            /// Postpones the snapshot writes of the edits that follow until the matching release_snapshot(), which
            /// then writes once when any edit asked for one. Nests. Main thread. For a caller that makes many
            /// edits in one go (hot reload after a branch switch): the snapshot holds every record, so one write
            /// per edit costs the whole project each time.
            /// </summary>
            void hold_snapshot() noexcept;

            /// <summary>
            /// Ends one hold_snapshot(). The last one writes the snapshot when an edit asked for it meanwhile,
            /// and returns that write's error; the edits themselves are not undone by it.
            /// </summary>
            [[nodiscard]] core::result<void> release_snapshot();

            /// <summary>
            /// Postpones the check for dependency cycles that add_file() asks for when it finds a source moved,
            /// until the matching release_cycle_check(). Nests. Main thread. For a caller that adds many files
            /// in one go (hot reload after a folder was renamed): the check walks every record, so one per
            /// file costs the whole project each time. Until the release, a moved member of a cycle reads OK.
            /// </summary>
            void hold_cycle_check() noexcept;

            /// <summary>
            /// Ends one hold_cycle_check(). The last one runs the check when a moved source asked for it.
            /// </summary>
            void release_cycle_check();

            /*---------------------------------------------------------------*/
            // Lookups (any thread, shared lock)

            [[nodiscard]] std::vector<asset_record> records() const;
            [[nodiscard]] usize record_count() const;

            /// <summary>
            /// A number that is different after every change to the records: one added or removed,
            /// or a new path, type, status or display name. Whoever keeps a list built from
            /// records() (the Assets panel) reads it first and builds the list again only when it
            /// is not the number the list was built at. Equal numbers mean equal records. A scan,
            /// or an import that ran, gives a new number also when it changed nothing, so a new
            /// number promises no difference. Whether a source is stale is not part of it, and
            /// neither is the type registry: a module that loads or unloads changes what a type is
            /// called and changes no record, so a list that shows that has to notice it itself.
            /// Any thread, no lock.
            /// </summary>
            [[nodiscard]] u64 revision() const noexcept {
                return mRevision.load(std::memory_order_acquire);
            }
            [[nodiscard]] std::optional<asset_record> find(const asset_id &id) const;

            /// <summary>
            /// A copy of the last import messages for this source or a sub-asset's source. Empty for an unknown
            /// asset or until the first import in this database session. A scan preserves them by source uuid.
            /// </summary>
            [[nodiscard]] import_diagnostics last_import(const asset_id &id) const;

            /// <summary>
            /// Appends a warning from a follow-up such as prefab generation to a primary source's
            /// in-memory diagnostics. A later import supersedes that attempt and its warnings.
            /// </summary>
            void add_import_warning(const asset_id &id, u64 attempt, std::string warning);

            /// <summary>
            /// Allocation-free lookups for the load path (cache_asset_source asks on every job):
            /// whether a record exists, its cooked type (nullopt when unknown or never imported)
            /// and its status.
            /// </summary>
            [[nodiscard]] bool contains(const asset_id &id) const;
            [[nodiscard]] std::optional<asset_type_id> type_of(const asset_id &id) const;
            [[nodiscard]] std::optional<asset_record_status> status_of(const asset_id &id) const;

            /// <summary>
            /// Whether the asset is MISSING_SOURCE and another asset has its path now (a new file with a uuid of its
            /// own took the place of the lost one). What is on disk at the path belongs to the other asset.
            /// </summary>
            [[nodiscard]] bool is_shadowed(const asset_id &id) const;

            [[nodiscard]] std::optional<asset_id> find_by_path(std::string_view assetPath) const;

            /// <summary>
            /// The primary whose source is the given path of the database's file system ("assets/a.png");
            /// mounts over another file system are not searched.
            /// </summary>
            [[nodiscard]] std::optional<asset_id> find_by_file_path(std::string_view filePath) const;

            /// <summary>
            /// True when 'filePath', a path of the database's own file system, is the cache root given to
            /// open() or lies inside it. The snapshot, the import log and the cooked blobs live there and are
            /// never sources, also when a mount's root holds the cache (an assets folder outside the project
            /// is mounted as the whole file system, with the cache inside it): scan() and hot reload skip such
            /// a file, and add_file(), create_asset() and move_asset() refuse it with INVALID_ARGUMENT. The
            /// path is compared exactly, letter case included. False before open(), and always for a cache
            /// opened at the root of the file system. Main thread.
            /// </summary>
            [[nodiscard]] bool is_cache_path(std::string_view filePath) const;

            /// <summary>
            /// True when 'filePath', a path of the database's own file system, holds files of the editor's own: it is
            /// a cache path (is_cache_path), or the folder ".conjure" at the root of a mount or something inside it,
            /// where an assets folder that is the project folder has the undo history's files and the rescued ones.
            /// scan(), add_file(), create_asset(), move_asset() and hot reload treat such a file as a cache file. The
            /// rule for ".conjure" holds for every mount, also one over another file system, and ignores letter case.
            /// Main thread.
            /// </summary>
            [[nodiscard]] bool is_editor_path(std::string_view filePath) const;

            /// <summary>
            /// "mount://relative#sub" of a record.
            /// </summary>
            [[nodiscard]] std::optional<std::string> asset_path_of(const asset_id &id) const;

            /// <summary>
            /// Path of a record's source inside its mount's file system.
            /// </summary>
            [[nodiscard]] std::optional<std::string> file_path_of(const asset_id &id) const;

            [[nodiscard]] std::vector<asset_id> dependencies_of(const asset_id &id) const;

            /// <summary>Paths watched by a source, including external resources without asset IDs.</summary>
            [[nodiscard]] std::vector<std::string> side_files_of(const asset_id &id) const;
            [[nodiscard]] std::vector<asset_id> dependents_of(const asset_id &id) const;
            [[nodiscard]] std::vector<asset_id> owners_of_side_file(std::string_view assetPath) const;

            /// <summary>
            /// The roots plus everything they depend on, transitively, in uuid order. NOT_FOUND
            /// (assets) when a root is unknown.
            /// </summary>
            [[nodiscard]] core::result<std::vector<asset_id>> dependency_closure(std::span<const asset_id> roots) const;

            /// <summary>
            /// Transitive dependents including the roots, depth ascending, deduplicated.
            /// </summary>
            void collect_dependents(std::span<const asset_id> roots, std::vector<asset_id> &outOrdered) const;

        private:
            [[nodiscard]] std::string file_path_for(u32 mountIndex, std::string_view relativePath) const;

            /// <summary>
            /// True when that path of a mount names no source but a file of the editor's own (is_editor_path): it
            /// lies in the mount's folder ".conjure", or in the cache, which only a mount on the database's own file
            /// system can hold.
            /// </summary>
            [[nodiscard]] bool is_editor_source(u32 mountIndex, std::string_view relativePath) const;
            [[nodiscard]] core::vfs::file_system &file_system_of(u32 mountIndex) const noexcept;
            [[nodiscard]] core::result<void> ensure_writable(u32 mountIndex, std::string_view relativePath) const;
            [[nodiscard]] std::optional<u32> mount_index(std::string_view mountName) const noexcept;
            [[nodiscard]] const entry *find_entry_locked(const asset_id &id) const noexcept;
            [[nodiscard]] entry *find_entry_locked(const asset_id &id) noexcept;

            /// <summary>
            /// Whether a source is at the record's path whose .meta the last scan could not read (a META_INVALID
            /// record is there). The asset's own records wait as MISSING_SOURCE until a scan reads the .meta
            /// again, also once it is repaired: they are not gone. With mMutex held.
            /// </summary>
            [[nodiscard]] bool meta_unreadable_locked(const asset_record &record) const;

            /// <summary>
            /// Whether the record's asset still has its own files: a source at the record's path, and a .meta
            /// beside it that names the record's uuid. Reads both, and takes no lock.
            /// </summary>
            [[nodiscard]] bool source_declares(const asset_record &record) const;

            /// <summary>
            /// Who else has the uuid 'subAsset' that the meta of 'source' gives to a sub-asset, or nullopt when
            /// 'source' may use it: nothing has it, it is a sub-asset of 'source' already, or it is the record
            /// of a sub-asset whose source is missing (which 'source' takes over). Another asset has it through
            /// a record, or through its meta alone (mSubAssetClaims; the meta is read again, since a claim is as
            /// old as the last scan). Main thread, with mMutex held.
            /// </summary>
            [[nodiscard]] std::optional<sub_asset_owner> sub_asset_owner_locked(
              const asset_id &source,
              const asset_id &subAsset
            ) const;
            [[nodiscard]] core::result<void> ensure_open() const;
            [[nodiscard]] u64 hash_source(
              u32 mountIndex,
              std::string_view relativePath,
              std::span<const std::string> sideFiles
            ) const;
            [[nodiscard]] u64 hash_source_bytes(
              std::span<const std::byte> primaryBytes,
              std::span<const std::string> sideFiles
            ) const;
            void prefer_restored_family_locked(std::optional<usize> waiting, usize firstNew);
            void rebuild_indexes_locked();
            void rebuild_graphs_locked();
            void detect_cycles_locked();
            void recompute_stale();
            void refresh_stale(std::span<const asset_id> primaries);
            void compute_stale(const std::vector<asset_id> *only);
            [[nodiscard]] u64 registration_fingerprint() const;
            [[nodiscard]] core::result<void> persist_snapshot();

            /// <summary>
            /// import(). 'deferred' leaves the import log and the snapshot to the end of the deferral.
            /// </summary>
            [[nodiscard]] core::result<import_report> import_sources(
              std::span<const asset_id> ids,
              core::jobs::job_system &jobs,
              bool deferred
            );
            [[nodiscard]] core::result<import_report> run_import(
              std::span<const asset_id> ids,
              core::jobs::job_system &jobs,
              bool deferred
            );
            // import_sources() for the list's own calls, whose warnings go to the log.
            [[nodiscard]] core::result<import_report> import_listed(
              std::span<const asset_id> ids,
              core::jobs::job_system &jobs
            );
            // Adds an import that ran to the deferral's report, and ends the deferral when none waits any more.
            void note_deferred(const import_report &report);
            // The deferred ones among 'ids', each source once.
            [[nodiscard]] std::vector<asset_id> deferred_among(std::span<const asset_id> ids) const;
            // Takes the ids off the list without an import. The list ends when nothing is left of it.
            void take_off_deferred(std::span<const asset_id> ids);
            void begin_deferred(std::optional<asset_id> boundary);
            // Whether a source has yet to be told, by its import, that it lost a sub-asset. An intervening
            // snapshot saves the need for that import in the same way as a change of importer.
            [[nodiscard]] bool owes_refusal() const;
            // The same of the sources that are still listed, whose import is about to tell them.
            [[nodiscard]] bool listed_source_owes_refusal() const;
            // The source an asset comes from: its parent, or the source whose meta claims an id without a record; else
            // the id itself.
            [[nodiscard]] asset_id source_of_locked(const asset_id &id) const;

            // Finds the captured tree that holds a record. It asks once for each parent of the record's path, however
            // many trees there are. The paths belong to the records that the caller passed in.
            struct folder_lookup {
                core::flat_hash_map<std::string_view, const folder_records *> byPath = {};

                [[nodiscard]] const folder_records *find(std::string_view path) const {
                    for (;;) {
                        if (const auto found = byPath.find(path); found != byPath.end()) {
                            return found->second;
                        }
                        const auto slash = path.rfind('/');
                        if (slash == std::string_view::npos) {
                            return nullptr;
                        }
                        path = path.substr(0, slash);
                    }
                }

                [[nodiscard]] const folder_records *holder_of(const asset_record &record) const {
                    const auto *folder = find(record.relativePath);
                    return folder != nullptr && folder->mMount == record.mountIndex ? folder : nullptr;
                }

                [[nodiscard]] bool holds(const asset_record &record) const {
                    return holder_of(record) != nullptr;
                }
            };

            [[nodiscard]] core::result<folder_lookup> look_up_folders(
              std::span<const folder_records *const> folders
            ) const;

            [[nodiscard]] core::result<void> check_folders_restore(
              std::span<const folder_records *const> folders
            ) const;
            // detect_cycles_locked() after a change of the list, or once the open holds end.
            void judge_cycles();
            // remember_taken_uuid() without saving.
            void note_taken_uuid(const asset_id &id, std::string_view originalPath);
            // What the file that has the uuid holds, 0 when it cannot be read there or does not carry the uuid.
            [[nodiscard]] u64 stand_in_hash(const asset_id &id) const;
            // A scan's look at the copies that have a taken uuid; 'heldAt' is where each had it before the scan.
            void end_taken_uuids(const core::flat_hash_map<asset_id, std::string> &heldAt);
            // The asset is at 'assetPath' again: ends what was remembered of that path and of later ones.
            void forget_taken_uuid(const asset_id &id, std::string_view assetPath);
            [[nodiscard]] core::result<void> set_source_status(const asset_id &id, bool present);
            [[nodiscard]] core::result<asset_id> register_source(
              u32 mountIndex,
              std::string_view relativePath,
              meta_policy policy
            );

            /// <summary>
            /// Retires the transient record at 'assetPath' and gives the new owner its place ahead of
            /// older missing families. The caller rebuilds indexes and graphs when an entry went.
            /// </summary>
            [[nodiscard]] bool erase_transient_locked(const std::string &assetPath, usize owner);

            /// <summary>
            /// Re-points the primary 'id' and its sub-assets to the source that carries its meta at a new
            /// place or restores it after repair. The record keeps its uuid, cached files and place in
            /// the dependency graph. A read failure or a failed write of the importer selected by
            /// extension leaves the old record untouched.
            /// </summary>
            [[nodiscard]] core::result<asset_id> rebind_source(
              const asset_id &id,
              u32 mountIndex,
              std::string_view relativePath,
              const core::vfs::file_stat &stat,
              const asset_meta &meta,
              std::string_view beforePin
            );
            [[nodiscard]] core::result<void> apply_import_results(std::vector<source_job> &jobs, import_report &report);
            [[nodiscard]] core::result<void> write_import_log(const import_report &report) const;
            [[nodiscard]] core::result<void> load_snapshot();
    };
}
