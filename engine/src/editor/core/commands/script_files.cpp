#include "editor/core/commands/script_files.h"

#include "editor/core/commands/command_support.h"

#include "conjure/editor/log_category.h"

#include "conjure/assets/asset_meta.h"
#include "conjure/core/error.h"
#include "conjure/core/native_path.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/core/vfs/path_utils.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace conjure::editor::support {

    namespace {
        constexpr std::string_view SCRIPT_ENDING = ".cs";
        constexpr std::string_view PROJECT_ASSETS = "assets";       // the mount of the project's assets
        constexpr std::string_view MOUNT_SEPARATOR = "://";

        [[nodiscard]] std::span<const std::byte> text_bytes(std::string_view text) noexcept {
            return std::as_bytes(std::span(text));
        }

        /// <summary>
        /// The native path 'text' names, by its spelling alone.
        /// </summary>
        [[nodiscard]] core::result<std::filesystem::path> named_file(
          const script_project &project,
          std::string_view text
        ) {
            const usize scheme = text.find(MOUNT_SEPARATOR);
            if (scheme != std::string_view::npos) {
                // Not split_asset_path(): a script has no sub-assets, so a '#' belongs to the name.
                const std::string_view relative = text.substr(scheme + MOUNT_SEPARATOR.size());
                if (text.substr(0, scheme) != PROJECT_ASSETS || relative.empty()) {
                    return invalid_args(std::format("'{}' is outside the project's assets folder", text));
                }
                return project.assets / path_from(relative);
            }
            const std::filesystem::path given = path_from(text);
            if (given.is_absolute()) {
                return given;
            }
            // assets/scripts/assets/enemies/Slime.cs is never what someone meant.
            const std::string normal = shown_path(given.lexically_normal());
            const std::string prefix = project.assetsFolder + "/";
            const std::filesystem::path file =
              (engine::default_scripts_folder(project.assets) / given).lexically_normal();
            std::string meant = "";
            if (core::str::istarts_with(normal, prefix)) {
                meant = normal.substr(prefix.size());
            } else if (normal == ".." || normal.starts_with("../")) {
                meant = shown_path(file.lexically_relative(project.assets));
                if (meant == ".." || meant.starts_with("../")) {
                    return invalid_args(std::format("'{}' is outside the project's assets folder", text));
                }
            }
            if (!meant.empty()) {
                return invalid_args(std::format(
                  "Write {} instead of {}.",
                  assets::make_asset_path(PROJECT_ASSETS, meant),
                  text
                ));
            }
            return file;
        }

        [[nodiscard]] bool lies_in_build_folder(const std::filesystem::path &relative) {
            const std::filesystem::path folder = relative.parent_path();
            return std::any_of(folder.begin(), folder.end(), [](const std::filesystem::path &name) {
                const std::string text = shown_path(name);
                return core::str::iequals(text, "bin") || core::str::iequals(text, "obj");
            });
        }

        /// <summary>
        /// The record of the file at 'assetPath', which is there: its own, the one that has missed it since it was
        /// deleted outside the editor, or a new one. ALREADY_EXISTS (core) for a copy that brought the .meta of an
        /// asset that is still there.
        /// </summary>
        [[nodiscard]] core::result<assets::asset_id> find_or_add_record(
          assets::asset_database &database,
          std::string_view assetPath
        ) {
            const std::optional<assets::asset_id> id = database.find_by_path(assetPath);
            const std::optional<assets::asset_record> known = id.has_value() ? database.find(*id) : std::nullopt;
            if (known.has_value() && known->status != assets::asset_record_status::MISSING_SOURCE) {
                return *id;
            }
            if (known.has_value()) {
                const std::string file = database.file_path_of(*id).value_or(std::string());
                const core::result<assets::asset_meta> meta =
                  assets::read_asset_meta(database.vfs(), assets::meta_path_of(file));
                if (!meta.has_value() || meta.value().id == *id) {
                    CONJURE_TRY(take_up_returned_source(database, *id));
                    return *id;
                }
                // The .meta came with another asset. add_file() would only say that the path is known.
                const std::optional<assets::asset_record> owner = database.find(meta.value().id);
                if (owner.has_value() && owner->status != assets::asset_record_status::MISSING_SOURCE) {
                    return wrap(core::error(
                      core::error_code::ALREADY_EXISTS,
                      std::format(
                        "'{}' is left out: its .meta carries uuid {}, which {} has. If this file is a copy, delete its "
                        ".meta to make it an asset of its own",
                        assetPath,
                        meta.value().id,
                        database.asset_path_of(meta.value().id).value_or(std::string("another asset"))
                      )
                    ));
                }
            }
            const core::result<assets::asset_id> added = database.add_file(assetPath);
            return added.has_value() ? added : core::result<assets::asset_id>(wrap(added.get_error()));
        }

        /// <summary>
        /// Gives a file its record, or its record the file's present contents.
        /// </summary>
        [[nodiscard]] core::result<assets::asset_id> register_written(
          editor_context &context,
          assets::asset_database &database,
          std::string_view assetPath,
          bool refresh
        ) {
            CONJURE_TRY_ASSIGN(const assets::asset_id id, find_or_add_record(database, assetPath));
            const std::optional<assets::asset_record> record = database.find(id);
            if (record.has_value() && !record->importerId.empty()) {
                CONJURE_TRY(import_now(context, database, id));
                if (refresh) {
                    refresh_imported_asset(context, id);
                }
            } else if (record.has_value() && record->status == assets::asset_record_status::NO_IMPORTER) {
                const core::result<void> refreshed = database.refresh_source(id);
                if (!refreshed.has_value()) {
                    return wrap(refreshed.get_error());
                }
            }
            return id;
        }
    }

    core::result<script_project> require_script_project(editor_context &context) {
        script_project project = {};
        project.project = context.project();
        project.database = context.asset_database();
        if (project.project == nullptr) {
            return core::make_error(protocol_error_code::PROJECT_NOT_OPEN, "scripts live in a project");
        }
        if (project.database == nullptr) {
            return not_available("the asset database is not available (cooked project)");
        }
        project.root = project.project->root_directory();
        project.assets = project.project->assets_directory().lexically_normal();
        core::result<std::string> folder =
          engine::script_assets_folder(project.root, project.project->description().assetsRoot);
        if (!folder.has_value()) {
            return not_available(std::string(folder.get_error().message()));
        }
        project.assetsFolder = std::move(folder).value();
        return project;
    }

    core::result<script_place> find_script_place(
      const script_project &project,
      std::string_view text,
      bool isPutBack
    ) {
        if (text.empty()) {
            return invalid_args("args.path: a script path is required");
        }
        CONJURE_TRY_ASSIGN(const std::filesystem::path full, named_file(project, text));
        // canonical_path treats a link to a missing target as a name still to be created and keeps it as
        // written, yet writing through it creates the target, wherever that is.
        std::error_code linkError = {};
        const std::filesystem::path nativeFull = core::native_path(full);
        const std::filesystem::file_status linkStatus = std::filesystem::symlink_status(nativeFull, linkError);
        const bool isLink = !linkError && std::filesystem::is_symlink(linkStatus);
        const bool exists = std::filesystem::exists(nativeFull, linkError);
        if (isLink && !exists) {
            return invalid_args(std::format("'{}' is a link to a missing file", text));
        }
        // canonical_path resolves links in the existing part of both paths and answers the on-disk
        // spelling, so a drive letter or directory written in another case still compares equal, and the
        // containment test runs on whole components rather than on a byte prefix.
        std::error_code error = {};
        const std::filesystem::path canonicalRoot = core::canonical_path(project.assets, error);
        if (error) {
            return io_error(std::format(
              "cannot resolve '{}': {}", shown_path(project.assets), core::system_error_message(error)
            ));
        }
        const std::filesystem::path canonicalFull = core::canonical_path(full, error);
        if (error) {
            return invalid_args(std::format("'{}' is not a usable path: {}", text, core::system_error_message(error)));
        }
        const std::filesystem::path relative = canonicalFull.lexically_relative(canonicalRoot);
        if (relative.empty() || relative == "." || relative.is_absolute() || *relative.begin() == "..") {
            return invalid_args(std::format("'{}' is outside the project's assets folder", text));
        }
        // A new script is one the build takes on every system. One that is there can be read and deleted anyway, and
        // then put back.
        const bool isNew = !exists && !isPutBack;
        const std::string ending = shown_path(relative.extension());
        if (isNew ? ending != SCRIPT_ENDING : !core::str::iequals(ending, SCRIPT_ENDING)) {
            return invalid_args("scripts are .cs files (lower-case extension)");
        }
        if (isNew && lies_in_build_folder(relative)) {
            return invalid_args(std::format(
              "'{}' is in a folder named bin or obj, where builds write their output: it would not be compiled",
              text
            ));
        }
        std::string problem = engine::script_path_problem(shown_path(relative), project.assetsFolder);
        if (isNew && !problem.empty()) {
            return invalid_args(std::move(problem));
        }
        return script_place{
          project.assets / relative,
          assets::make_asset_path(PROJECT_ASSETS, shown_path(relative)),
          exists,
          std::move(problem)
        };
    }

    bool has_portable_names(std::string_view assetPath) {
        const usize scheme = assetPath.find(MOUNT_SEPARATOR);
        usize start = scheme == std::string_view::npos ? 0 : scheme + MOUNT_SEPARATOR.size();
        while (start < assetPath.size()) {
            const usize end = std::min(assetPath.find('/', start), assetPath.size());
            if (!core::vfs::path_utils::is_portable_name(assetPath.substr(start, end - start))) {
                return false;
            }
            start = end + 1;
        }
        return true;
    }

    std::string shown_path(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    std::filesystem::path path_from(std::string_view text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    core::result<std::optional<std::string>> read_file_if_there(const std::filesystem::path &file) {
        std::error_code error = {};
        if (!std::filesystem::exists(core::native_path(file), error)) {
            if (error) {
                return io_error(std::format(
                  "cannot read '{}': {}", shown_path(file), core::system_error_message(error)
                ));
            }
            return std::optional<std::string>();
        }
        std::ifstream input(core::native_path(file), std::ios::binary);
        if (!input.is_open()) {
            return io_error(std::format("cannot read '{}': the file cannot be opened", shown_path(file)));
        }
        std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        if (input.bad()) {
            return io_error(std::format("cannot read '{}'", shown_path(file)));
        }
        return std::optional<std::string>(std::move(text));
    }

    core::result<void> add_script_records(
      const script_project &project,
      std::span<const std::string> assetPaths
    ) {
        const usize prefix = PROJECT_ASSETS.size() + MOUNT_SEPARATOR.size();
        std::string problems = {};
        for (const std::string &assetPath : assetPaths) {
            const std::filesystem::path file = project.assets / path_from(std::string_view(assetPath).substr(prefix));
            std::error_code ignored = {};
            if (!std::filesystem::is_regular_file(core::native_path(file), ignored)) {
                continue;
            }
            const core::result<assets::asset_id> record = find_or_add_record(*project.database, assetPath);
            if (!record.has_value()) {
                problems += std::format(
                  "{}{} can't be compiled, because the Assets panel can't list it: {}.",
                  problems.empty() ? "" : " ",
                  assetPath,
                  record.get_error().message()
                );
            }
        }
        if (!problems.empty()) {
            return core::error(core::error_code::INVALID_STATE, problems);
        }
        return core::result<void>::success();
    }

    core::result<void> add_new_scripts(const script_project &project) {
        const core::result<std::vector<std::filesystem::path>> files =
          engine::find_scripts(project.assets, engine::unreadable_folders::SKIP);
        if (!files.has_value()) {
            return files.get_error();
        }
        std::vector<std::string> assetPaths = {};
        for (const std::filesystem::path &file : files.value()) {
            assetPaths.push_back(
              assets::make_asset_path(PROJECT_ASSETS, shown_path(file.lexically_relative(project.assets)))
            );
        }
        return add_script_records(project, assetPaths);
    }

    core::result<void> remove_script_file(const script_project &project, const script_place &place) {
        const std::optional<assets::asset_id> id = project.database->find_by_path(place.assetPath);
        if (id.has_value()) {
            // The record may still miss a file that came back.
            CONJURE_TRY(take_up_returned_source(*project.database, *id));
            return project.database->delete_asset(*id);
        }
        std::error_code error = {};
        if (!std::filesystem::remove(core::native_path(place.file), error)) {
            return core::error(core::error_code::IO_FAILURE, core::system_error_message(error));
        }
        // A .meta left there would give its uuid to the next script of the name.
        const std::filesystem::path meta = path_from(assets::meta_path_of(shown_path(place.file)));
        std::filesystem::remove(core::native_path(meta), error);
        if (error) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "{} was deleted, but not its .meta: {}",
              place.assetPath,
              core::system_error_message(error)
            );
        }
        return core::result<void>::success();
    }

    core::result<bool> ensure_game_project(command_invocation &invocation, const script_project &project) {
        core::result<bool> written = engine::write_missing_game_project(project.root, project.assetsFolder);
        if (!written.has_value()) {
            tell_history(invocation, true);
            return io_error(std::format(
              "cannot write '{}': {}",
              shown_path(project.project_file()),
              written.get_error().message()
            ));
        }
        return written;
    }

    bool remove_generated_project(const script_project &project) {
        const std::filesystem::path file = project.project_file();
        const auto kind = core::vfs::native_kind_of(file);
        if (!kind.has_value() && kind.get_error().generic_code() == core::error_code::NOT_FOUND) {
            return false;
        }
        if (kind.has_value() && kind.value() == core::vfs::native_entry_kind::REGULAR_FILE) {
            std::ifstream input(core::native_path(file), std::ios::binary);
            const std::string text = std::string(std::istreambuf_iterator<char>(input), {});
            if (input.is_open() && !input.bad() && text == engine::game_project_text(project.assetsFolder)) {
                input.close();
                std::error_code error = {};
                return std::filesystem::remove(core::native_path(file), error);
            }
        }
        CONJURE_LOG_WARN(LOG_EDITOR, "Kept '{}': could not verify the template.", shown_path(file));
        return false;
    }

    core::result<assets::asset_id> write_asset_source(
      editor_context &context,
      assets::asset_database &database,
      std::string_view assetPath,
      std::string_view text,
      const std::optional<std::string> &previous,
      bool *outUnchanged
    ) {
        if (outUnchanged != nullptr) {
            *outUnchanged = true;
        }
        // The project's file system makes the folders a new file needs.
        core::vfs::file_system &files = context.filesystem();
        const core::result<void> written = files.write_file_atomic(assetPath, text_bytes(text));
        if (!written.has_value()) {
            return io_error(std::format("cannot write '{}': {}", assetPath, written.get_error().message()));
        }
        note_asset_write(context, assetPath, text_bytes(text));
        const bool added = !database.find_by_path(assetPath).has_value();
        core::result<assets::asset_id> registered =
          register_written(context, database, assetPath, previous.has_value());
        if (registered.has_value()) {
            return registered;
        }
        // Put back what was there; a record this call added goes with its source and .meta.
        const std::optional<assets::asset_id> id = database.find_by_path(assetPath);
        core::result<void> putBack = core::result<void>::success();
        if (added && id.has_value()) {
            putBack = database.delete_asset(*id);
        } else if (previous.has_value()) {
            putBack = files.write_file_atomic(assetPath, text_bytes(*previous));
            if (putBack.has_value()) {
                note_asset_write(context, assetPath, text_bytes(*previous));
            }
            if (putBack.has_value() && id.has_value()) {
                (void) import_now(context, database, *id);
            }
        } else {
            putBack = files.remove(assetPath);
            if (putBack.has_value() && id.has_value()) {
                putBack = database.mark_source_missing(*id);
            }
        }
        if (!putBack.has_value()) {
            if (outUnchanged != nullptr) {
                *outUnchanged = false;
            }
            return core::make_error(
              classify_error(registered.get_error()),
              std::format(
                "{}; '{}' could not be put back: {}",
                registered.get_error().message(),
                assetPath,
                putBack.get_error().message()
              )
            );
        }
        return registered;
    }

    core::result<void> put_back_source(
      editor_context &context,
      assets::asset_database &database,
      std::string_view assetPath,
      std::string_view text
    ) {
        const core::result<void> written = context.filesystem().write_file_atomic(assetPath, text_bytes(text));
        if (!written.has_value()) {
            return io_error(std::format("cannot write '{}': {}", assetPath, written.get_error().message()));
        }
        note_asset_write(context, assetPath, text_bytes(text));
        const std::string_view relative = assetPath.substr(PROJECT_ASSETS.size() + MOUNT_SEPARATOR.size());
        if (engine::script_path_problem(relative, PROJECT_ASSETS).empty()) {
            follow_source_change(context, database, assetPath);
        }
        return core::result<void>::success();
    }

    void follow_source_change(
      editor_context &context,
      assets::asset_database &database,
      std::string_view assetPath
    ) {
        core::result<void> followed = core::result<void>::success();
        if (context.filesystem().exists(assetPath)) {
            const core::result<assets::asset_id> registered = register_written(context, database, assetPath, true);
            followed = registered.has_value() ? followed : core::result<void>(registered.get_error());
        } else if (const std::optional<assets::asset_id> id = database.find_by_path(assetPath)) {
            followed = database.delete_asset(*id);
        }
        if (!followed.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "The Assets panel may show '{}' wrongly until the editor is restarted: {}",
              assetPath,
              followed.get_error().message()
            );
        }
    }
}
