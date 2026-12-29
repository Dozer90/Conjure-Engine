#pragma once

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_types.h"

#include "conjure/core/api.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"

#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

// Export cooking (docs/design/05_assets.md 3.8, 4.7): closure over the dependency graph from the
// roots, import of stale members, one deterministic content.cpak plus manifest.json. All or
// nothing: a single failing asset writes no file.
//
// Types flagged COOK_WHEN_REFERENCED (fonts, UI documents; docs/design/19_ui_system.md 12.8, D65) are cooked only
// when the closure reaches them or the settings name them. The export adds what its content uses through
// extendRoots, and each type's export inspector (asset_type_desc::exportInspector) may add notices, refuse a member
// or name the runtime components it needs:
//
//   cook_settings settings = {};
//   settings.outputDirectory = "/export/content";
//   settings.roots = {startupScene};
//   settings.extendRoots = [&](std::span<const asset_id> closure) { return fonts_text_uses(closure); };
//   const core::result<cook_report> report = cooker.cook(settings);   // report->notices, ->runtimeComponents

namespace conjure::assets {

    /// <summary>
    /// Called with a stable closure (nothing left to import, in uuid order); returns more roots, or none. The cook
    /// adds the new ones and computes the closure again until the callback returns nothing new. An error fails the
    /// cook with that error and writes nothing (an export refusing content it cannot ship). Main thread.
    /// </summary>
    using cook_extend_roots =
      std::function<core::result<std::vector<asset_id>>(std::span<const asset_id> closure)>;

    struct cook_settings {
        std::string outputDirectory = {};      // where content.cpak and manifest.json go
        std::string platform = {};             // informational; the database's cache platform is used
        std::vector<asset_id> roots = {};
        std::vector<asset_id> alwaysInclude = {};
        cook_extend_roots extendRoots = {};    // empty: the closure of the roots is the cook

        // Asset path prefixes ("modules://alpha/"). Every record under one is a root, except
        // that a NO_IMPORTER or MISSING_SOURCE one is left out with a warning unless something names or needs it, and
        // so is a file without a .meta that no importer claims by its name (a readme in a folder that takes none). A
        // record of a COOK_WHEN_REFERENCED type that nothing reaches is left out with a warning too.
        std::vector<std::string> rootPrefixes = {};

        // Asset path prefixes ("modules://"). A record under one, and under no rootPrefixes entry, is no root unless
        // roots or alwaysInclude name it, also with includeAll, and is left out without a word. One that a member
        // depends on is cooked all the same.
        std::vector<std::string> skipPrefixes = {};

        // Both modes omit engine://shapes/ and engine://skies/ unless named, under rootPrefixes or reached.
        // includeAll takes every other record instead of the closure, except NO_IMPORTER and MISSING_SOURCE, which
        // are skipped with a warning; they still fail the cook when roots or alwaysInclude name them or a member
        // depends on them. Records of a COOK_WHEN_REFERENCED type are not roots here either, unless named. The files of
        // an importer that is never_packed() (scripts) are left out here and under rootPrefixes without a word,
        // whatever their records say.
        bool includeAll = false;
        bool writeManifest = true;
    };

    /// <summary>
    /// A runtime-loaded component a cooked member needs (its type's export inspector named it), with the first
    /// member, in uuid order, that needed it.
    /// </summary>
    struct cook_runtime_component {
        std::string component = {};            // "freetype"
        asset_id firstMember = {};
        std::string assetPath = {};            // the first member's asset path
    };

    struct cook_failure {
        asset_id id = {};
        std::string assetPath = {};
        std::string message = {};
    };

    struct cook_report {
        u32 assetCount = 0;
        u64 packBytes = 0;
        u32 duplicatesRemoved = 0;
        u64 contentHash = 0;
        std::vector<cook_failure> failures = {};
        std::vector<std::string> warnings = {};                         // nothing logs them: the caller does
        std::vector<std::string> notices = {};                          // the inspectors' notices, sorted, unique
        std::vector<cook_runtime_component> runtimeComponents = {};     // sorted by component, each once
    };

    /// <summary>
    /// The unit of a cook progress count. WRITING counts bytes, the others count files or members.
    /// </summary>
    enum class cook_part : u8 {
        SCANNING,
        IMPORTING,
        FINDING,
        READING,
        INSPECTING,
        PACKING,
        WRITING,
        METADATA
    };

    /// <summary>
    /// A host can drain the cook inline, or run a captured cook on a worker. progress returns false to stop.
    /// On a worker, main runs the indexed operations on the host thread before returning. It may spread them
    /// over frames. False means the host has stopped and no operation is still running.
    /// </summary>
    struct cook_control {
        std::function<bool(cook_part, u64, u64)> progress = {};
        std::function<bool(usize, const std::function<void(usize)> &)> main = {};
        // A host can budget fewer files than the process limit. Retain at most half for large cache blobs.
        u64 openFileLimit = std::numeric_limits<u64>::max();

        [[nodiscard]] bool perform(usize count, const std::function<void(usize)> &operation) const {
            if (main) {
                return main(count, operation);
            }
            for (usize index = 0; index < count; ++index) {
                operation(index);
            }
            return true;
        }

        [[nodiscard]] bool next(cook_part part, u64 done, u64 total) const {
            return !progress || progress(part, done, total);
        }
    };

    /// <summary>
    /// A private database for a windowed export. Construct on main and keep the project open until destruction.
    /// A single worker can scan and cook it while the editor keeps using the live database. Only the
    /// scan's still-current metadata additions reach the source tree, on main.
    /// </summary>
    class CONJURE_API cook_snapshot final {
        private:
            struct state;
            std::unique_ptr<state> mState = {};

        public:
            cook_snapshot(asset_database &live, cook_control control);
            ~cook_snapshot();

            cook_snapshot(const cook_snapshot &) = delete;
            cook_snapshot &operator=(const cook_snapshot &) = delete;

        public:
            [[nodiscard]] core::result<scan_report> scan();
            [[nodiscard]] asset_database &database();
            [[nodiscard]] std::string changed_input() const;
            [[nodiscard]] core::status publish_metadata();
    };

    /// <summary>
    /// Produces the export pack from the database and the cache. Main thread.
    /// </summary>
    class CONJURE_API asset_cooker {
        private:
            asset_database *mDatabase = nullptr;
            const asset_cache *mCache = nullptr;
            core::vfs::file_system *mFileSystem = nullptr;   // destination of the pack
            core::jobs::job_system *mJobs = nullptr;
            cook_report mLastReport = {};

        public:
            asset_cooker(
              asset_database &database,
              const asset_cache &cache,
              core::vfs::file_system &fileSystem,
              core::jobs::job_system &jobs
            );
            ~asset_cooker();

            asset_cooker(const asset_cooker &) = delete;
            asset_cooker &operator=(const asset_cooker &) = delete;

        public:
            /// <summary>
            /// Scans, computes the closure (roots + alwaysInclude + engine assets outside the starting
            /// library of shapes and skies, plus every record
            /// under rootPrefixes, or all records but those under skipPrefixes and the unnamed
            /// NO_IMPORTER and MISSING_SOURCE ones, which become report
            /// warnings unless a member depends on them; in both, a record of a COOK_WHEN_REFERENCED
            /// type is a root only when the settings name it), imports stale members, asks extendRoots
            /// for more roots until it names nothing new, drops EXCLUDE_FROM_PACK types, verifies every
            /// blob (a member whose cached file is missing or damaged has its source imported once
            /// more), runs each member's export inspector and writes the pack. IMPORT_FAILED with every
            /// failure listed in the report when any member cannot be cooked or an inspector refuses one;
            /// extendRoots' own error when it returns one. Nothing is written then.
            /// </summary>
            [[nodiscard]] core::result<cook_report> cook(const cook_settings &settings);

            /// <summary>
            /// Continues a scan the caller already used to choose roots. Only a cook_snapshot can run
            /// off the main thread. Its extendRoots callback must use just that snapshot and owned inputs.
            /// </summary>
            [[nodiscard]] core::result<cook_report> cook_scanned(
              const cook_settings &settings,
              const scan_report &scanned
            );

            /// <summary>
            /// The report of the last cook(), successful or not.
            /// </summary>
            [[nodiscard]] const cook_report &last_report() const noexcept {
                return mLastReport;
            }
    };
}
