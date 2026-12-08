#pragma once

#include "conjure/core/result.h"

#include <filesystem>
#include <span>
#include <string_view>

// Staging a project for a test (docs/design/08_testing.md 7.2). The samples under samples/ are never opened in place,
// because opening a project writes .meta sidecars, a .conjure/ folder and, through script.compile, a scripts/obj/
// folder into it. A test copies the sample into a scratch folder first and adds what the repository does not hold:
// the pinned downloaded assets the sample lists in downloaded_assets.json, the game assembly the build compiled from
// its scripts, and a game module the build linked. A test of one downloaded asset (tests/downloaded) stages the
// smallest project that asset imports in instead.
//
//   temp_directory scratch("feature_test");
//   sample_stage_options options = {};
//   options.sampleDirectory = CONJURE_DOWNLOADED_FEATURE_TEST_DIR;
//   options.destination = scratch.file("project");
//   options.withDownloaded = true;
//   const core::result<std::filesystem::path> staged = stage_sample_project(options);
//   CONJURE_REQUIRE_OK(staged);
//   headless_engine_options engineOptions = {};
//   engineOptions.projectDirectory = &staged.value();

namespace conjure::testing {

    /// <summary>
    /// The name of the list of downloaded assets a sample keeps beside its project.json: {"schema": 1, "assets":
    /// [{"source", "destination", "meta"}]}. "source" is a path below environment().downloadedAssetRoot (the name
    /// tools/test_assets.lock pins), "destination" is relative to the sample's assets root and "meta" relative to
    /// the sample folder.
    /// </summary>
    inline constexpr std::string_view SAMPLE_DOWNLOADED_ASSETS_FILE = "downloaded_assets.json";

    /// <summary>
    /// The folder below the staged project the game module of sample_stage_options::pluginDirectory is copied to.
    /// </summary>
    inline constexpr std::string_view SAMPLE_PLUGIN_FOLDER = "modules/sample_plugin";

    /// <summary>
    /// The folder below the staged project the game assembly of sample_stage_options::gameAssembly is copied to.
    /// </summary>
    inline constexpr std::string_view SAMPLE_MANAGED_FOLDER = "managed";

    /// <summary>
    /// The assets root of the project stage_downloaded_asset_project makes, as its project.json names it.
    /// </summary>
    inline constexpr std::string_view DOWNLOADED_PROJECT_ASSETS_ROOT = "assets";

    /// <summary>
    /// What stage_sample_project copies and from where.
    /// </summary>
    struct sample_stage_options {
        std::filesystem::path sampleDirectory = {};                 // the sample folder, e.g. samples/feature_test
        std::filesystem::path destination = {};                     // missing or an empty folder
        bool withDownloaded = false;                                // place the assets of downloaded_assets.json
        std::span<const std::string_view> excludeRelative = {};     // sample-relative paths ('/') left out
        std::filesystem::path gameAssembly = {};                    // a built Game.dll; empty copies none
        std::filesystem::path pluginDirectory = {};                 // a built module folder; empty copies none
    };

    /// <summary>
    /// What stage_downloaded_asset_project makes: a project holding one downloaded asset and nothing else.
    /// </summary>
    struct downloaded_asset_project_options {
        std::filesystem::path destination = {};     // missing or an empty folder
        std::string_view name = {};                 // the project's "name"
        std::filesystem::path source = {};          // below environment().downloadedAssetRoot, e.g. "models/X.glb"
        std::filesystem::path assetPath = {};       // below the assets root, e.g. "models/X.glb"
    };

    /// <summary>
    /// Copies a sample project into options.destination and returns the absolute path of the staged root. In order:
    /// 1. the sample's tree, leaving out every folder named .conjure, bin or obj at any depth (what .gitignore
    ///    ignores there: editor state and build output), the top-level commands/ folder (the command files that
    ///    build the sample's scenes are source, not part of the project) and each path of excludeRelative with
    ///    everything below it; an exclude is compared with the sample's own spelling of the path, letter case
    ///    included, on every platform. Folders and regular files are copied; the walk does not descend through
    ///    links: a link to a folder becomes an empty folder, a link to a file is copied as the file it names, and
    ///    other kinds of entry (sockets, pipes) are left out;
    /// 2. with withDownloaded, each asset downloaded_assets.json lists: the file 'source' below
    ///    environment().downloadedAssetRoot to &lt;assets root&gt;/'destination' (the assets root as the staged
    ///    project.json names it) and the file 'meta' of the sample beside it, named after the destination with
    ///    ".meta" appended;
    /// 3. gameAssembly, when set, into managed/ together with the &lt;name&gt;.pdb and &lt;name&gt;.deps.json beside
    ///    it, each of those two only when it exists (dotnet build writes both);
    /// 4. the contents of pluginDirectory, when set, into modules/sample_plugin/.
    /// Errors: INVALID_ARGUMENT for an empty sampleDirectory or destination, a destination inside the sample, an
    /// exclude that is empty, absolute, climbs out with ".." or names the whole sample ("." or "a/.."), or
    /// (withDownloaded) a project.json whose assets root is absolute or climbs out with ".." (the project folder
    /// itself, "." or "", is an assets root inside the project); NOT_FOUND naming the path for a missing sample
    /// folder, downloaded_assets.json, downloaded source (also when no downloaded set exists at all), meta file,
    /// game assembly or plugin folder, and, when withDownloaded needs its assets root, for a project.json the sample
    /// does not have or an exclude left out; ALREADY_EXISTS when the destination is a file or a folder that is not
    /// empty; PARSE_FAILURE for a list that does not parse or does not have the shape above, or an entry path among
    /// them that is empty, absolute, climbs out with ".." or names a folder rather than a file ("." or a trailing
    /// '/'); UNSUPPORTED for a list whose "schema" is not 1; IO_FAILURE when the file system refuses a read (an
    /// entry the copy keeps whose type cannot be read, a dangling link included), a copy or a folder; the error of
    /// engine::project::load for a project.json it rejects. On any error the call undoes its work: the destination
    /// is removed again when the call created it (folders the call created above it stay) and emptied again when it
    /// was an empty folder. A removal the file system refuses (on Windows, a file another program holds open) is
    /// logged as a WARN and leaves behind what it could not remove; the call still returns the error that stopped
    /// the stage.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> stage_sample_project(const sample_stage_options &options);

    /// <summary>
    /// Makes the smallest project one downloaded asset imports in and returns the absolute path of its root:
    /// options.destination gets a project.json ({"schema_version": 1, "name": options.name, "assets_root":
    /// DOWNLOADED_PROJECT_ASSETS_ROOT}) and the file options.source below environment().downloadedAssetRoot, copied
    /// to &lt;assets root&gt;/options.assetPath. Nothing else is in the project, so every record the engine's startup
    /// scan makes belongs to that asset. Errors: INVALID_ARGUMENT for an empty destination or name, or a source or
    /// assetPath that is empty, absolute, climbs out with ".." or names a folder rather than a file ("." or a
    /// trailing '/'); NOT_FOUND naming the source when it is missing, also when no downloaded set exists at all (the
    /// message names python tools/download_test_assets.py); ALREADY_EXISTS when the destination is a file or a folder
    /// that is not empty; IO_FAILURE when the file system refuses the copy or a folder; the error of
    /// core::json::document::write_file for the project.json. On any error the destination is returned to how the
    /// call found it, with the limit stage_sample_project states.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> stage_downloaded_asset_project(
      const downloaded_asset_project_options &options
    );

    namespace detail {
        /// <summary>
        /// stage_sample_project with 'downloadedRoot' in place of environment().downloadedAssetRoot (empty: no
        /// downloaded set), so the self-tests stage against a scratch folder of fake downloads without changing the
        /// environment test_main installed.
        /// </summary>
        [[nodiscard]] core::result<std::filesystem::path> stage_sample_project(
          const sample_stage_options &options,
          const std::filesystem::path &downloadedRoot
        );

        /// <summary>
        /// stage_downloaded_asset_project with 'downloadedRoot' in place of environment().downloadedAssetRoot
        /// (empty: no downloaded set), for the self-tests.
        /// </summary>
        [[nodiscard]] core::result<std::filesystem::path> stage_downloaded_asset_project(
          const downloaded_asset_project_options &options,
          const std::filesystem::path &downloadedRoot
        );
    }
}
