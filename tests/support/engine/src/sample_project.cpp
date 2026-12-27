#include "conjure/testing/sample_project.h"

#include "conjure/testing/log_category.h"
#include "conjure/testing/test_environment.h"

#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/log.h"
#include "conjure/core/types.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::testing;

/*===========================================================================*/
/*===========================================================================*/
// Helpers

namespace {

    // The folders .gitignore ignores in a sample at any depth: the editor's per-project state and the output of a
    // dotnet build run in the folder itself.
    constexpr std::array<std::string_view, 3> SKIPPED_FOLDER_NAMES = {".conjure", "bin", "obj"};

    // The command files that build a sample's scenes: source of the sample, never part of the project an editor
    // or a test opens.
    constexpr std::string_view SKIPPED_TOP_LEVEL_FOLDER = "commands";

    constexpr i64 DOWNLOADED_ASSETS_SCHEMA = 1;

    /// <summary>
    /// One entry of downloaded_assets.json, each path checked by names_file_below.
    /// </summary>
    struct downloaded_entry {
        std::filesystem::path source = {};
        std::filesystem::path destination = {};
        std::filesystem::path meta = {};
    };

    [[nodiscard]] core::error io_failure(
      std::string_view action,
      const std::filesystem::path &path,
      const std::error_code &code
    ) {
        return core::make_error(
          core::error_code::IO_FAILURE,
          "sample stage: {} '{}': {}",
          action,
          path.generic_string(),
          code.message()
        );
    }

    /// <summary>
    /// True when 'relative' cannot reach outside the folder it is joined to: no root name or root directory ("C:",
    /// "/") and no ".." component in its normal form. The empty path and "." stay inside: they name the folder itself.
    /// </summary>
    [[nodiscard]] bool stays_within(const std::filesystem::path &relative) {
        if (relative.has_root_path()) {
            return false;
        }
        const std::filesystem::path normal = relative.lexically_normal();
        for (const std::filesystem::path &component : normal) {
            if (component == "..") {
                return false;
            }
        }
        return true;
    }

    /// <summary>
    /// True when 'relative' names an entry strictly below the folder it is joined to: stays_within, and its normal
    /// form is neither empty nor "." ("a/.." names the folder itself).
    /// </summary>
    [[nodiscard]] bool names_entry_below(const std::filesystem::path &relative) {
        if (relative.empty() || !stays_within(relative)) {
            return false;
        }
        const std::filesystem::path normal = relative.lexically_normal();
        return !normal.empty() && normal != ".";
    }

    /// <summary>
    /// True when 'relative' names a file strictly below the folder it is joined to: names_entry_below, and its normal
    /// form does not end in a separator ("d/F.glb/" names a folder).
    /// </summary>
    [[nodiscard]] bool names_file_below(const std::filesystem::path &relative) {
        return names_entry_below(relative) && relative.lexically_normal().has_filename();
    }

    /// <summary>
    /// The excludes in their lexically normal generic form without a trailing '/', so "assets/scenes/" and
    /// "assets/./scenes" both match the folder assets/scenes. INVALID_ARGUMENT for an exclude names_entry_below
    /// refuses: empty, absolute, climbing out, or naming the sample itself ("." or "a/..").
    /// </summary>
    [[nodiscard]] core::result<std::vector<std::string>> normalised_excludes(
      std::span<const std::string_view> excludes
    ) {
        std::vector<std::string> normalised = {};
        normalised.reserve(excludes.size());
        for (const std::string_view exclude : excludes) {
            const std::filesystem::path path(exclude);
            if (!names_entry_below(path)) {
                return core::make_error(
                  core::error_code::INVALID_ARGUMENT,
                  "sample stage: exclude '{}' must be a relative path below the sample, not the sample itself",
                  exclude
                );
            }
            std::string text = path.lexically_normal().generic_string();
            while (!text.empty() && text.back() == '/') {
                text.pop_back();
            }
            normalised.push_back(std::move(text));
        }
        return normalised;
    }

    /// <summary>
    /// True when 'relative' (generic form) is one of the excludes or lies below one.
    /// </summary>
    [[nodiscard]] bool is_excluded(std::string_view relative, std::span<const std::string> excludes) {
        for (const std::string &exclude : excludes) {
            if (relative == exclude) {
                return true;
            }
            const bool below = relative.size() > exclude.size() && relative.starts_with(exclude)
              && relative[exclude.size()] == '/';
            if (below) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// True when the copy of a sample leaves the entry out: a folder named .conjure, bin or obj at any depth, the
    /// top-level commands/ folder, an exclude or anything below one.
    /// </summary>
    [[nodiscard]] bool skipped_by_sample_rules(
      const std::filesystem::path &relative,
      bool isDirectory,
      int depth,
      std::span<const std::string> excludes
    ) {
        if (isDirectory) {
            const std::string name = relative.filename().generic_string();
            const bool ignoredName =
              std::find(SKIPPED_FOLDER_NAMES.begin(), SKIPPED_FOLDER_NAMES.end(), name) != SKIPPED_FOLDER_NAMES.end();
            if (ignoredName) {
                return true;
            }
            if (depth == 0 && name == SKIPPED_TOP_LEVEL_FOLDER) {
                return true;
            }
        }
        return is_excluded(relative.generic_string(), excludes);
    }

    /// <summary>
    /// True when 'path' or one of its ancestors is the existing folder 'folder'. The file system decides
    /// (std::filesystem::equivalent), so another spelling, letter case or link of the same folder still matches.
    /// </summary>
    [[nodiscard]] bool lies_inside(const std::filesystem::path &path, const std::filesystem::path &folder) {
        std::filesystem::path candidate = path;
        while (true) {
            std::error_code ignored = {};
            const bool same = std::filesystem::exists(candidate, ignored)
              && std::filesystem::equivalent(candidate, folder, ignored);
            if (same) {
                return true;
            }
            if (!candidate.has_relative_path()) {
                return false;
            }
            candidate = candidate.parent_path();
        }
    }

    /// <summary>
    /// Copies one file, creating the folders above the target; an existing target is replaced.
    /// </summary>
    [[nodiscard]] core::result<void> copy_one_file(const std::filesystem::path &from, const std::filesystem::path &to) {
        std::error_code error = {};
        std::filesystem::create_directories(to.parent_path(), error);
        if (error) {
            return io_failure("creating", to.parent_path(), error);
        }
        std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, error);
        if (error) {
            return io_failure("copying", from, error);
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// Copies the folders and regular files below 'from' into 'to' (created when missing). With
    /// 'applySampleRules' the entries skipped_by_sample_rules names are left out with everything below them. The walk
    /// does not descend through links: a link to a folder becomes an empty folder, a link to a file is copied as the
    /// file it names, and other kinds of entry (sockets, pipes) are left out. An entry the rules keep whose type
    /// cannot be read (a dangling link included) is IO_FAILURE, so nothing is dropped silently.
    /// </summary>
    [[nodiscard]] core::result<void> copy_tree(
      const std::filesystem::path &from,
      const std::filesystem::path &to,
      bool applySampleRules,
      std::span<const std::string> excludes
    ) {
        std::error_code error = {};
        std::filesystem::create_directories(to, error);
        if (error) {
            return io_failure("creating", to, error);
        }

        // The explicit iterator: the range-for increments with the throwing operator++ (CONVENTIONS 3).
        std::filesystem::recursive_directory_iterator walker(from, std::filesystem::directory_options::none, error);
        const std::filesystem::recursive_directory_iterator end = {};
        while (!error && walker != end) {
            const std::filesystem::path &path = walker->path();
            const std::filesystem::path relative = path.lexically_relative(from);
            // A dangling link is unreadable on every platform: some report it through the error code, some only as
            // file_type::not_found. An unreadable entry the rules leave out is skipped like any other; one they keep
            // fails the stage.
            std::error_code statusError = {};
            const std::filesystem::file_status status = walker->status(statusError);
            const bool unreadable = statusError || status.type() == std::filesystem::file_type::not_found
              || status.type() == std::filesystem::file_type::none;
            const bool isDirectory = !unreadable && std::filesystem::is_directory(status);
            if (applySampleRules && skipped_by_sample_rules(relative, isDirectory, walker.depth(), excludes)) {
                if (isDirectory) {
                    walker.disable_recursion_pending();
                }
                walker.increment(error);
                continue;
            }
            if (unreadable) {
                const std::error_code reported =
                  statusError ? statusError : std::make_error_code(std::errc::no_such_file_or_directory);
                return io_failure("reading", path, reported);
            }

            const std::filesystem::path target = to / relative;
            if (isDirectory) {
                std::filesystem::create_directories(target, error);
                if (error) {
                    return io_failure("creating", target, error);
                }
            } else if (std::filesystem::is_regular_file(status)) {
                CONJURE_TRY(copy_one_file(path, target));
            }
            walker.increment(error);
        }
        if (error) {
            return io_failure("reading", from, error);
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// Reads one path member of an entry of downloaded_assets.json.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> read_entry_path(
      const core::json::value &entry,
      std::string_view key,
      usize index,
      const std::filesystem::path &listPath
    ) {
        const core::json::value member = entry[key];
        const std::filesystem::path path(member.as_string());
        if (!member.is_string() || !names_file_below(path)) {
            return core::make_error(
              core::error_code::PARSE_FAILURE,
              "sample stage: '{}' assets[{}].{} must be a relative path naming a file inside its folder",
              listPath.generic_string(),
              index,
              key
            );
        }
        return path;
    }

    /// <summary>
    /// The entries of &lt;sample&gt;/downloaded_assets.json (SAMPLE_DOWNLOADED_ASSETS_FILE).
    /// </summary>
    [[nodiscard]] core::result<std::vector<downloaded_entry>> read_downloaded_list(
      const std::filesystem::path &sampleDirectory
    ) {
        const std::filesystem::path listPath = sampleDirectory / SAMPLE_DOWNLOADED_ASSETS_FILE;
        std::error_code error = {};
        if (!std::filesystem::is_regular_file(listPath, error)) {
            return core::make_error(
              core::error_code::NOT_FOUND,
              "sample stage: '{}' does not exist",
              listPath.generic_string()
            );
        }

        core::result<core::json::document> parsed = core::json::document::parse_file(listPath);
        if (!parsed.has_value()) {
            return core::make_error(
              core::error_code::PARSE_FAILURE,
              "sample stage: '{}' does not parse: {}",
              listPath.generic_string(),
              parsed.get_error().message()
            );
        }
        const core::json::value root = parsed.value().root();
        const core::json::value schema = root["schema"];
        const core::json::value assets = root["assets"];
        if (!root.is_object() || !schema.is_integer() || !assets.is_array()) {
            return core::make_error(
              core::error_code::PARSE_FAILURE,
              "sample stage: '{}' must be an object with an integer \"schema\" and an array \"assets\"",
              listPath.generic_string()
            );
        }
        if (schema.as_i64() != DOWNLOADED_ASSETS_SCHEMA) {
            return core::make_error(
              core::error_code::UNSUPPORTED,
              "sample stage: '{}' has schema {}; schema {} is supported",
              listPath.generic_string(),
              schema.as_i64(),
              DOWNLOADED_ASSETS_SCHEMA
            );
        }

        std::vector<downloaded_entry> entries = {};
        entries.reserve(assets.size());
        for (usize index = 0; index < assets.size(); ++index) {
            const core::json::value item = assets[index];
            if (!item.is_object()) {
                return core::make_error(
                  core::error_code::PARSE_FAILURE,
                  "sample stage: '{}' assets[{}] must be an object",
                  listPath.generic_string(),
                  index
                );
            }
            downloaded_entry entry = {};
            CONJURE_TRY_ASSIGN(entry.source, read_entry_path(item, "source", index, listPath));
            CONJURE_TRY_ASSIGN(entry.destination, read_entry_path(item, "destination", index, listPath));
            CONJURE_TRY_ASSIGN(entry.meta, read_entry_path(item, "meta", index, listPath));
            entries.push_back(std::move(entry));
        }
        return entries;
    }

    /// <summary>
    /// The path of the downloaded file 'relative' below 'downloadedRoot'. NOT_FOUND naming it, and the tool that
    /// fetches the set, when it is missing or there is no downloaded set at all ('downloadedRoot' empty).
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> downloaded_source(
      const std::filesystem::path &downloadedRoot,
      const std::filesystem::path &relative
    ) {
        if (downloadedRoot.empty()) {
            return core::make_error(
              core::error_code::NOT_FOUND,
              "sample stage: downloaded asset '{}' is missing: there is no downloaded asset folder "
              "(python tools/download_test_assets.py fetches it)",
              relative.generic_string()
            );
        }
        const std::filesystem::path source = downloadedRoot / relative;
        std::error_code error = {};
        if (!std::filesystem::is_regular_file(source, error)) {
            return core::make_error(
              core::error_code::NOT_FOUND,
              "sample stage: downloaded asset '{}' is missing: '{}' does not exist "
              "(python tools/download_test_assets.py fetches it)",
              relative.generic_string(),
              source.generic_string()
            );
        }
        return source;
    }

    /// <summary>
    /// Copies every asset downloaded_assets.json lists, and its meta beside it, into the staged project's assets
    /// root.
    /// </summary>
    [[nodiscard]] core::result<void> place_downloaded_assets(
      const std::filesystem::path &sampleDirectory,
      const std::filesystem::path &root,
      const std::filesystem::path &downloadedRoot
    ) {
        CONJURE_TRY_ASSIGN(const std::vector<downloaded_entry> entries, read_downloaded_list(sampleDirectory));
        const auto chosen = engine::project::locate(sampleDirectory);
        if (!chosen.has_value() && !chosen.get_error().is(engine::engine_error::PROJECT_NOT_FOUND)) {
            return chosen.get_error();
        }
        const auto file = chosen.has_value() ? chosen.value() : sampleDirectory / "project.cnjr";
        const auto stagedFile = root / file.filename();
        std::error_code projectError = {};
        if (!chosen.has_value() || !std::filesystem::is_regular_file(stagedFile, projectError)) {
            return core::make_error(
              core::error_code::NOT_FOUND,
              "sample stage: '{}' {}; the downloaded assets go below its assets root",
              file.generic_string(),
              chosen.has_value() ? "was left out by an exclude" : "does not exist"
            );
        }
        CONJURE_TRY_ASSIGN(const engine::project staged, engine::project::load(stagedFile));
        if (!stays_within(staged.description().assetsRoot)) {
            return core::make_error(
              core::error_code::INVALID_ARGUMENT,
              "sample stage: the assets root '{}' of '{}' does not lie inside the project",
              staged.description().assetsRoot.generic_string(),
              staged.file_path().generic_string()
            );
        }
        const std::filesystem::path assetsDirectory = staged.assets_directory();

        for (const downloaded_entry &entry : entries) {
            CONJURE_TRY_ASSIGN(const std::filesystem::path source, downloaded_source(downloadedRoot, entry.source));
            const std::filesystem::path meta = sampleDirectory / entry.meta;
            std::error_code error = {};
            if (!std::filesystem::is_regular_file(meta, error)) {
                return core::make_error(
                  core::error_code::NOT_FOUND,
                  "sample stage: the meta file '{}' of downloaded asset '{}' does not exist",
                  meta.generic_string(),
                  entry.source.generic_string()
                );
            }

            const std::filesystem::path target = assetsDirectory / entry.destination;
            std::filesystem::path metaTarget = target;
            metaTarget += ".meta";
            CONJURE_TRY(copy_one_file(source, target));
            CONJURE_TRY(copy_one_file(meta, metaTarget));
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// Copies the game assembly into managed/ with the .pdb and .deps.json files dotnet build writes beside it.
    /// </summary>
    [[nodiscard]] core::result<void> copy_game_assembly(
      const std::filesystem::path &assembly,
      const std::filesystem::path &root
    ) {
        std::error_code error = {};
        if (!std::filesystem::is_regular_file(assembly, error)) {
            return core::make_error(
              core::error_code::NOT_FOUND,
              "sample stage: the game assembly '{}' does not exist",
              assembly.generic_string()
            );
        }
        const std::filesystem::path managedDirectory = root / SAMPLE_MANAGED_FOLDER;
        CONJURE_TRY(copy_one_file(assembly, managedDirectory / assembly.filename()));

        std::filesystem::path symbols = assembly;
        symbols.replace_extension(".pdb");
        std::filesystem::path dependencies = assembly;
        dependencies.replace_extension(".deps.json");
        for (const std::filesystem::path &companion : {symbols, dependencies}) {
            if (!std::filesystem::is_regular_file(companion, error)) {
                continue;
            }
            CONJURE_TRY(copy_one_file(companion, managedDirectory / companion.filename()));
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// Steps 1 to 4 of stage_sample_project into 'root', which exists and is empty.
    /// </summary>
    [[nodiscard]] core::result<void> stage_into(
      const sample_stage_options &options,
      const std::filesystem::path &sampleDirectory,
      const std::filesystem::path &root,
      std::span<const std::string> excludes,
      const std::filesystem::path &downloadedRoot
    ) {
        CONJURE_TRY(copy_tree(sampleDirectory, root, true, excludes));
        if (options.withDownloaded) {
            CONJURE_TRY(place_downloaded_assets(sampleDirectory, root, downloadedRoot));
        }
        if (!options.gameAssembly.empty()) {
            CONJURE_TRY(copy_game_assembly(options.gameAssembly, root));
        }
        if (options.pluginDirectory.empty()) {
            return core::result<void>::success();
        }
        std::error_code error = {};
        if (!std::filesystem::is_directory(options.pluginDirectory, error)) {
            return core::make_error(
              core::error_code::NOT_FOUND,
              "sample stage: the plugin folder '{}' does not exist",
              options.pluginDirectory.generic_string()
            );
        }
        return copy_tree(options.pluginDirectory, root / SAMPLE_PLUGIN_FOLDER, false, {});
    }

    /// <summary>
    /// The project.json and the one asset of stage_downloaded_asset_project into 'root', which exists and is empty.
    /// </summary>
    [[nodiscard]] core::result<void> stage_downloaded_into(
      const downloaded_asset_project_options &options,
      const std::filesystem::path &source,
      const std::filesystem::path &root
    ) {
        core::json::document project = core::json::document::object();
        project.set("schema_version", engine::PROJECT_SCHEMA_VERSION);
        project.set("name", options.name);
        project.set("assets_root", DOWNLOADED_PROJECT_ASSETS_ROOT);
        CONJURE_TRY(project.write_file(root / "project.cnjr", true));
        return copy_one_file(source, root / DOWNLOADED_PROJECT_ASSETS_ROOT / options.assetPath);
    }

    /// <summary>
    /// The absolute, lexically normal form of a destination.
    /// </summary>
    [[nodiscard]] core::result<std::filesystem::path> absolute_destination(const std::filesystem::path &destination) {
        std::error_code error = {};
        std::filesystem::path root = std::filesystem::absolute(destination, error);
        if (error) {
            return io_failure("resolving", destination, error);
        }
        return root.lexically_normal();
    }

    /// <summary>
    /// Makes sure the absolute 'root' is an empty folder a stage can fill and returns whether the call created it.
    /// ALREADY_EXISTS for a file or a folder that is not empty, IO_FAILURE when the file system refuses the check or
    /// the folder.
    /// </summary>
    [[nodiscard]] core::result<bool> claim_destination(const std::filesystem::path &root) {
        std::error_code error = {};
        const bool rootExists = std::filesystem::exists(root, error);
        if (error) {
            return io_failure("reading", root, error);
        }
        if (rootExists) {
            const bool emptyFolder =
              std::filesystem::is_directory(root, error) && std::filesystem::is_empty(root, error) && !error;
            if (!emptyFolder) {
                return core::make_error(
                  core::error_code::ALREADY_EXISTS,
                  "sample stage: the destination '{}' is not an empty folder",
                  root.generic_string()
                );
            }
            return false;
        }
        std::filesystem::create_directories(root, error);
        if (error) {
            return io_failure("creating", root, error);
        }
        return true;
    }

    /// <summary>
    /// Returns the destination to the state the call found it in after a failed stage: removes it when the call
    /// created it, otherwise removes everything in it. A removal the file system refuses is logged as a WARN and
    /// leaves behind what it could not remove (the header states this limit).
    /// </summary>
    void undo_stage(const std::filesystem::path &root, bool createdRoot) {
        std::error_code error = {};
        if (createdRoot) {
            std::filesystem::remove_all(root, error);
            if (error) {
                CONJURE_LOG_WARN(
                  LOG_TESTING,
                  "sample stage: removing '{}': {}",
                  root.generic_string(),
                  error.message()
                );
            }
            return;
        }
        std::filesystem::directory_iterator walker(root, error);
        const std::filesystem::directory_iterator end = {};
        std::vector<std::filesystem::path> staged = {};
        while (!error && walker != end) {
            staged.push_back(walker->path());
            walker.increment(error);
        }
        for (const std::filesystem::path &path : staged) {
            std::error_code removal = {};
            std::filesystem::remove_all(path, removal);
            if (removal) {
                error = removal;
            }
        }
        if (error) {
            CONJURE_LOG_WARN(LOG_TESTING, "sample stage: emptying '{}': {}", root.generic_string(), error.message());
        }
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Public functions

core::result<std::filesystem::path> conjure::testing::stage_sample_project(const sample_stage_options &options) {
    return detail::stage_sample_project(options, environment().downloadedAssetRoot);
}

core::result<std::filesystem::path> conjure::testing::stage_downloaded_asset_project(
  const downloaded_asset_project_options &options
) {
    return detail::stage_downloaded_asset_project(options, environment().downloadedAssetRoot);
}

core::result<std::filesystem::path> conjure::testing::detail::stage_sample_project(
  const sample_stage_options &options,
  const std::filesystem::path &downloadedRoot
) {
    if (options.sampleDirectory.empty() || options.destination.empty()) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "sample stage: both the sample folder and the destination must be given"
        );
    }
    CONJURE_TRY_ASSIGN(const std::vector<std::string> excludes, normalised_excludes(options.excludeRelative));

    std::error_code error = {};
    const std::filesystem::path sampleDirectory = std::filesystem::absolute(options.sampleDirectory, error);
    if (error) {
        return io_failure("resolving", options.sampleDirectory, error);
    }
    if (!std::filesystem::is_directory(sampleDirectory, error)) {
        return core::make_error(
          core::error_code::NOT_FOUND,
          "sample stage: the sample folder '{}' does not exist",
          sampleDirectory.generic_string()
        );
    }
    CONJURE_TRY_ASSIGN(const std::filesystem::path root, absolute_destination(options.destination));
    if (lies_inside(root, sampleDirectory)) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "sample stage: the destination '{}' lies inside the sample '{}'",
          root.generic_string(),
          sampleDirectory.generic_string()
        );
    }

    CONJURE_TRY_ASSIGN(const bool createdRoot, claim_destination(root));
    const core::result<void> staged = stage_into(options, sampleDirectory, root, excludes, downloadedRoot);
    if (!staged.has_value()) {
        undo_stage(root, createdRoot);
        return staged.get_error();
    }
    return root;
}

core::result<std::filesystem::path> conjure::testing::detail::stage_downloaded_asset_project(
  const downloaded_asset_project_options &options,
  const std::filesystem::path &downloadedRoot
) {
    if (options.destination.empty() || options.name.empty()) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "sample stage: a downloaded asset project needs a destination and a name"
        );
    }
    if (!names_file_below(options.source) || !names_file_below(options.assetPath)) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "sample stage: the source '{}' and the asset path '{}' must be relative paths naming a file inside their "
          "folders",
          options.source.generic_string(),
          options.assetPath.generic_string()
        );
    }
    // The download is looked for first, so a missing one leaves the destination untouched.
    CONJURE_TRY_ASSIGN(const std::filesystem::path source, downloaded_source(downloadedRoot, options.source));
    CONJURE_TRY_ASSIGN(const std::filesystem::path root, absolute_destination(options.destination));

    CONJURE_TRY_ASSIGN(const bool createdRoot, claim_destination(root));
    const core::result<void> staged = stage_downloaded_into(options, source, root);
    if (!staged.has_value()) {
        undo_stage(root, createdRoot);
        return staged.get_error();
    }
    return root;
}
