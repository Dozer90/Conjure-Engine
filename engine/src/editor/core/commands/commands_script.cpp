#include "editor/core/asset_move_files.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/commands/script_files.h"
#include "editor/core/component_access.h"
#include "editor/core/script_build.h"
#include "editor/core/script_source.h"
#include "editor/script_templates.h"

#include "conjure/editor/log_category.h"

#include "conjure/core/file_lock.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/application.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"
#include "conjure/platform/platform_error.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "editor/core/document_scripts.h"
    #include "conjure/scripting/managed_build.h"
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_host.h"
    #include "conjure/scripting/script_runtime.h"
    #include "conjure/scripting/scripting_error.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// script.* (docs/design/04_editor.md 4.4, R15): the C# files in the project's assets, the managed build through
// scripting::managed_build_runner, hot reload and the script component.

namespace conjure::editor::support {

    namespace {
        /// <summary>
        /// The whole text of a script. PATH_NOT_FOUND when no file is there, IO_ERROR when something is but cannot
        /// be read as a file (a directory named like a script, a denied access).
        /// </summary>
        core::result<std::string> read_text(const std::filesystem::path &file) {
            std::error_code probe = {};
            if (!std::filesystem::is_regular_file(core::native_path(file), probe)) {
                return unusable_path(file, "not a regular file");
            }
            std::ifstream input(core::native_path(file), std::ios::binary);
            if (!input.is_open()) {
                return unusable_path(file, "the file cannot be opened");
            }
            std::stringstream buffer = {};
            buffer << input.rdbuf();
            return buffer.str();
        }

        /// <summary>
        /// Writes a script after ensure_game_project() ran for the same command. When the write fails and
        /// 'createdProject' is true, the Game.csproj that call wrote is removed again (code sweep
        /// B3-ATOMIC-SAVE-C): the refused command records no undo entry, and a project file left behind would make
        /// the next script.write see it as the user's, so the undo of that write would keep it. Folders made on the
        /// way stay, as they do after an undo. A removal that fails too is told to history alone; the write's error is
        /// returned.
        /// </summary>
        core::result<void> write_script(
          command_invocation &invocation,
          const script_project &project,
          const script_place &place,
          std::string_view text,
          const std::optional<std::string> &previous,
          bool createdProject
        ) {
            // Neither may depend on a record: a file that undo returns, and one with '#' in its path.
            bool unchanged = true;
            core::result<void> written = core::result<void>::success();
            if (place.exists ? !place.problem.empty() : invocation.takingBack) {
                written = put_back_source(invocation.context, *project.database, place.assetPath, text);
            } else {
                const core::result<assets::asset_id> registered = write_asset_source(
                  invocation.context, *project.database, place.assetPath, text, previous, &unchanged
                );
                written = registered.has_value() ? written : core::result<void>(registered.get_error());
            }
            if (!written.has_value()) {
                const bool projectGone = !createdProject || remove_generated_project(project);
                tell_history(invocation, unchanged && projectGone);
                return written.get_error();
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// True when the project has no script left for its project file to compile; false when they cannot all be
        /// listed, so the project file is kept.
        /// </summary>
        bool has_no_scripts(const script_project &project) {
            const core::result<std::vector<std::filesystem::path>> scripts = engine::find_scripts(project.assets);
            return scripts.has_value() && scripts.value().empty();
        }

        /// <summary>
        /// A script a command is about to change.
        /// </summary>
        struct script_target {
            script_project project = {};
            script_place place = {};
        };

        /// <summary>
        /// The file 'path' names for script.write and script.delete. A failure changed nothing, which history is told.
        /// Refuses a file that is there under a name the project's file system can't create: nothing could write it
        /// back.
        /// </summary>
        [[nodiscard]] core::result<script_target> find_target(command_invocation &invocation, std::string_view path) {
            core::result<script_project> project = require_script_project(invocation.context);
            if (!project.has_value()) {
                tell_history(invocation, true);
                return project.get_error();
            }
            core::result<script_place> place = find_script_place(project.value(), path, invocation.takingBack);
            if (!place.has_value()) {
                tell_history(invocation, true);
                return place.get_error();
            }
            if (place.value().exists && !has_portable_names(place.value().assetPath)) {
                tell_history(invocation, true);
                return invalid_args(place.value().problem);
            }
            return script_target{std::move(project).value(), std::move(place).value()};
        }

        /// <summary>
        /// The script.delete inverse of a command that wrote a source file (and perhaps the project file).
        /// </summary>
        command_inverse delete_inverse(const std::string &relative, bool createdProject) {
            core::json::document args = core::json::object({{"path", relative}});
            if (createdProject) {
                args.set("project", true);
            }
            return command_inverse{"script.delete", std::move(args)};
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        /// <summary>
        /// The managed SDK directory dotnet builds the scripts against: the one the engine's script host uses,
        /// absolute. It used to fall back to the relative "managed", which MSBuild resolves against the project's
        /// folder, where no SDK is, so every build in a shipped editor failed (code sweep F084).
        /// </summary>
        std::filesystem::path managed_directory(editor_context &context) {
            const engine::application *app = context.engine_context().app;
            return app != nullptr ? app->managed_directory() : std::filesystem::path();
        }
#endif

        /// <summary>
        /// True for a script class of the assembly that is loaded, false in a build without scripting.
        /// </summary>
        bool is_loaded_script(editor_context &context, std::string_view className) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            return context.scripting() != nullptr && context.scripting()->classes().find(className) != nullptr;
#else
            (void) context;
            (void) className;
            return false;
#endif
        }

        core::json::document script_fields_json(editor_context &context, std::string_view className) {
            core::json::document fields = core::json::document::array();
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            scripting::script_runtime *runtime = context.scripting();
            if (runtime != nullptr) {
                const scripting::script_class_info *info = runtime->classes().find(className);
                if (info != nullptr) {
                    for (const scripting::script_field_info &field : info->fields) {
                        auto description = core::json::object({
                          {"name", std::string_view(field.name)},
                          {"kind", scripting::to_string(field.kind)},
                          {"default", field.defaultValue},
                        });
                        const std::string_view category = field.meta.root()["category"].as_string();
                        if (!category.empty()) {
                            description.set("category", category);
                        }
                        fields.push_back(std::move(description));
                    }
                }
            }
#else
            (void) context;
            (void) className;
#endif
            return fields;
        }

        /// <summary>
        /// The redo of a script that was just written. It carries the .meta, so the script stays the same asset.
        /// </summary>
        [[nodiscard]] command_request write_again(
          editor_context &context,
          std::string_view assetPath,
          std::string_view source
        ) {
            command_request request = {"script.write", core::json::object({{"path", assetPath}, {"source", source}})};
            const core::result<std::string> meta =
              context.filesystem().read_text_file(assets::meta_path_of(assetPath));
            if (meta.has_value()) {
                request.args.set("meta", meta.value());
            }
            return request;
        }

        // Like the UI registry's generated properties, class and namespace names are emitted
        // without an @ escape. Type names have further restrictions in valid_script_class.
        [[nodiscard]] bool script_identifier(std::string_view word) {
            static constexpr std::array<std::string_view, 77> RESERVED = {
              "abstract", "as", "base", "bool", "break", "byte", "case", "catch", "char", "checked", "class", "const",
              "continue", "decimal", "default", "delegate", "do", "double", "else", "enum", "event", "explicit",
              "extern", "false", "finally", "fixed", "float", "for", "foreach", "goto", "if", "implicit", "in", "int",
              "interface", "internal", "is", "lock", "long", "namespace", "new", "null", "object", "operator", "out",
              "override", "params", "private", "protected", "public", "readonly", "ref", "return", "sbyte", "sealed",
              "short", "sizeof", "stackalloc", "static", "string", "struct", "switch", "this", "throw", "true", "try",
              "typeof", "uint", "ulong", "unchecked", "unsafe", "ushort", "using", "virtual", "void",
              "volatile", "while"
            };
            return core::str::is_valid_identifier(word) && !std::ranges::binary_search(RESERVED, word);
        }

        core::result<command_outcome> script_create(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
            if (!valid_script_class(name)) {
                return invalid_args("args.name: expected a C# class name that is not a reserved word");
            }
            const std::string_view templateName = string_or(invocation.args, "template", "Behaviour");
            const std::string_view ns = string_or(invocation.args, "namespace", "Game");
            if (!script_identifier(ns)) {
                return invalid_args("args.namespace: expected a C# identifier that is not a reserved word");
            }
            // The templates are managed/Conjure.Templates/Scripts/<template>.cs.template, byte for byte, embedded at
            // configure time by engine/src/editor/CMakeLists.txt (code sweep B3-DL3-SCRIPT-TEMPLATE-B).
            std::string_view source = detail::BEHAVIOUR_SCRIPT_TEMPLATE;
            if (templateName == "Empty") {
                source = detail::EMPTY_SCRIPT_TEMPLATE;
            } else if (templateName != "Behaviour") {
                return invalid_args("args.template: expected \"Behaviour\" or \"Empty\"");
            }
            if (const auto problem = script_template_problem(name, templateName); !problem.empty()) {
                return invalid_args(std::format("args.name: {}", problem));
            }
            CONJURE_TRY_ASSIGN(const script_project project, require_script_project(context));
            std::string file = std::string(name) + ".cs";
            if (invocation.args["location"].is_string()) {
                std::string_view folder = invocation.args["location"].as_string();
                if (folder.starts_with("assets://")) {
                    folder.remove_prefix(std::string_view("assets://").size());
                }
                if (!folder.empty() && !moving::valid_name(folder)) {
                    return invalid_args("Choose a folder under assets for the new script.");
                }
                file = folder.empty() ? "assets://" + file : std::format("assets://{}/{}", folder, file);
            }
            CONJURE_TRY_ASSIGN(const script_place place, find_script_place(project, file));
            if (place.exists) {
                return invalid_args(std::format("'{}' already exists", place.assetPath));
            }
            std::string text = core::str::replace_all(source, "{NAMESPACE}", ns);
            text = core::str::replace_all(text, "{NAME}", name);
            CONJURE_TRY_ASSIGN(const bool createdProject, ensure_game_project(invocation, project));
            CONJURE_TRY(write_script(invocation, project, place, text, std::nullopt, createdProject));
            command_outcome outcome = {};
            outcome.label = std::format("Create script '{}'", name);
            outcome.result = core::json::object({
              {"path", place.assetPath},
              {"className", std::format("{}.{}", ns, name)},
              {"project", engine::GAME_PROJECT_FILE_NAME},
            });
            outcome.inverse = delete_inverse(place.assetPath, createdProject);
            guard_native_file(*outcome.inverse, place.file, text);
            outcome.replay = write_again(context, place.assetPath, text);
            return outcome;
        }

        core::result<command_outcome> script_read(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(const script_project project, require_script_project(invocation.context));
            CONJURE_TRY_ASSIGN(const script_place place, find_script_place(project, pathText));
            CONJURE_TRY_ASSIGN(const std::string source, read_text(place.file));
            command_outcome outcome = {};
            outcome.result = core::json::object({{"path", place.assetPath}, {"source", source}});
            return outcome;
        }

        core::result<command_outcome> script_write(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(const std::string_view source, require_string(invocation.args, "source"));
            CONJURE_TRY_ASSIGN(const script_target target, find_target(invocation, pathText));
            const script_project &project = target.project;
            const script_place &place = target.place;
            const std::string &assetPath = place.assetPath;
            std::optional<std::string> previous = std::nullopt;
            if (place.exists) {
                core::result<std::string> text = read_text(place.file);
                if (!text.has_value()) {
                    tell_history(invocation, true);
                    return core::error(text.get_error());
                }
                previous = std::move(text).value();
            }
            bool createdProject = false;
            if (restores_script_project(invocation.files)) {
                CONJURE_TRY_ASSIGN(createdProject, ensure_game_project(invocation, project));
            }
            // The undo of script.delete and the redo of a new script bring its .meta back; the record is made from it.
            const std::string_view meta = string_or(invocation.args, "meta", "");
            const std::string metaPath = assets::meta_path_of(assetPath);
            core::vfs::file_system &files = invocation.context.filesystem();
            const bool restoresMeta = !meta.empty() && !place.exists && !files.exists(metaPath);
            if (restoresMeta) {
                const core::result<void> restored = files.write_file_atomic(metaPath, std::as_bytes(std::span(meta)));
                if (!restored.has_value()) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "{} gets a new .meta: {}", assetPath, restored.get_error().message());
                }
            }
            const core::result<void> written =
              write_script(invocation, project, place, source, previous, createdProject);
            if (!written.has_value()) {
                if (restoresMeta && files.exists(metaPath)) {
                    (void) files.remove(metaPath);
                }
                return written.get_error();
            }
            command_outcome outcome = {};
            outcome.label = std::format("Write '{}'", assetPath);
            outcome.result = core::json::object({
              {"path", assetPath},
              {"bytes", source.size()},
              {"created", !place.exists},
            });
            if (previous.has_value()) {
                outcome.inverse = command_inverse{"script.write", core::json::object({
                  {"path", assetPath},
                  {"source", *previous},
                })};
                guard_native_file(*outcome.inverse, place.file, source, *previous);
            } else {
                outcome.inverse = delete_inverse(assetPath, createdProject);
                guard_native_file(*outcome.inverse, place.file, source);
            }
            // A link in the caller's path may point elsewhere by redo. Use the file the guard checked.
            if (!place.exists || assetPath != pathText) {
                outcome.replay = write_again(invocation.context, assetPath, source);
            }
            return outcome;
        }

        core::result<command_outcome> script_delete(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(const script_target target, find_target(invocation, pathText));
            const script_project &project = target.project;
            const script_place &place = target.place;
            const core::result<std::string> text = read_text(place.file);
            if (!text.has_value()) {
                tell_history(invocation, true);
                return core::error(text.get_error());
            }
            const std::string &previous = text.value();
            const core::result<std::string> meta =
              invocation.context.filesystem().read_text_file(assets::meta_path_of(place.assetPath));
            const core::result<void> removed = remove_script_file(project, place);
            if (!removed.has_value()) {
                tell_history(invocation, true);
                return io_error(std::format(
                  "cannot delete '{}': {}",
                  shown_path(place.file),
                  removed.get_error().message()
                ));
            }
            // args.project: the undo of the command that created the project file removes it again, provided it
            // was the last source (script.write recreates it from the template on redo).
            const bool projectRemoved = bool_or(invocation.args, "project", false) && has_no_scripts(project) &&
              remove_generated_project(project);
            command_outcome outcome = {};
            outcome.label = std::format("Delete '{}'", place.assetPath);
            outcome.result = core::json::object({{"path", place.assetPath}, {"projectRemoved", projectRemoved}});
            core::json::document restore = core::json::object({{"path", place.assetPath}, {"source", previous}});
            if (meta.has_value()) {
                restore.set("meta", std::string_view(meta.value()));
            }
            outcome.inverse = command_inverse{"script.write", std::move(restore)};
            const bool restoreProject = projectRemoved || !bool_or(invocation.args, "project", false);
            guard_native_file(*outcome.inverse, place.file, previous, std::nullopt, true, restoreProject);
            outcome.replay = command_request{"script.delete", core::json::object({
              {"path", place.assetPath},
              {"project", projectRemoved},
            })};
            return outcome;
        }

        struct listed_source {
            csharp::source_file file = {};
            std::string problem = "";   // why the file could not be read; empty when it was
        };

        [[nodiscard]] std::vector<std::filesystem::path> files_of(std::span<const engine::project_script> scripts) {
            std::vector<std::filesystem::path> files = {};
            for (const engine::project_script &script : scripts) {
                files.push_back(script.file);
            }
            return files;
        }

        /// <summary>
        /// What each of 'files' declares. They are read together because a script's base class may stand in another.
        /// </summary>
        std::vector<listed_source> read_sources(std::span<const std::filesystem::path> files) {
            std::vector<csharp::source_file> declared = {};
            std::vector<listed_source> sources(files.size());
            for (usize index = 0; index < files.size(); ++index) {
                const core::result<std::string> text = read_text(files[index]);
                declared.push_back(text.has_value() ? csharp::read_source(text.value()) : csharp::source_file{});
                if (!text.has_value()) {
                    sources[index].problem = text.get_error().message();
                }
            }
            csharp::find_script_classes(declared);
            for (usize index = 0; index < files.size(); ++index) {
                sources[index].file = std::move(declared[index]);
            }
            return sources;
        }

        core::result<command_outcome> script_list(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const script_project project, require_script_project(context));
            core::json::document scripts = core::json::document::array();
            const std::vector<engine::project_script> listed = project.scripts();
            const std::vector<listed_source> sources = read_sources(files_of(listed));
            for (usize index = 0; index < listed.size(); ++index) {
                core::json::document classes = core::json::document::array();
                for (const csharp::class_declaration &declaration : sources[index].file.classes) {
                    // The sources don't show a base class that comes from a library.
                    const bool isScript = declaration.isScript || is_loaded_script(context, declaration.fullName);
                    classes.push_back(core::json::object({
                      {"className", declaration.fullName},
                      {"line", declaration.line},
                      {"partial", declaration.isPartial},
                      {"script", isScript},
                      {"fields", script_fields_json(context, declaration.fullName)},
                    }));
                }
                core::json::document script = core::json::object({
                  {"path", listed[index].assetPath},
                  {"classes", classes},
                });
                if (listed[index].use != engine::script_use::COMPILED) {
                    script.set("notCompiled", engine::script_use_reason(listed[index].use));
                }
                if (!sources[index].problem.empty()) {
                    script.set("error", sources[index].problem);
                }
                scripts.push_back(std::move(script));
            }
            core::json::document classes = core::json::document::array();
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            if (context.scripting() != nullptr) {
                for (const scripting::script_class_info &info : context.scripting()->classes().classes()) {
                    classes.push_back(std::string_view(info.fullName));
                }
            }
#endif
            command_outcome outcome = {};
            outcome.result = core::json::object({
              {"scripts", scripts},
              {"loadedClasses", classes},
              {"project", shown_path(project.project_file())},
            });
            return outcome;
        }

        /// <summary>
        /// The full name of the class in 'files' whose hash is 'hash', "" when there is none.
        /// </summary>
        std::string class_of_hash(std::span<const csharp::source_file> files, u64 hash) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            for (const csharp::source_file &file : files) {
                for (const csharp::class_declaration &declaration : file.classes) {
                    if (!declaration.isFileLocal && scripting::script_name_hash(declaration.fullName) == hash) {
                        return declaration.fullName;
                    }
                }
            }
#else
            (void) files;
            (void) hash;
#endif
            return {};
        }

        /// <summary>
        /// The file that declares 'className', or with an empty one the class whose name has the hash 'classHash' (all
        /// a script component keeps of a class no build has loaded), as an asset path. PATH_NOT_FOUND when none
        /// does, INVALID_ARGS naming the files when several do.
        /// </summary>
        core::result<std::string> file_declaring(
          const script_project &project,
          std::string className,
          u64 classHash
        ) {
            const std::vector<engine::project_script> scripts = project.scripts();
            std::vector<csharp::source_file> declared = {};
            for (listed_source &source : read_sources(files_of(scripts))) {
                declared.push_back(std::move(source.file));
            }
            if (className.empty()) {
                className = class_of_hash(declared, classHash);
            }
            if (className.empty()) {
                return path_not_found("No script file declares this script's class.");
            }
            const std::vector<usize> found = csharp::files_of_class(declared, className);
            if (found.empty()) {
                return path_not_found(std::format("No script file declares the class {}.", className));
            }
            if (found.size() == 1) {
                return scripts[found.front()].assetPath;
            }
            std::string names = {};
            for (usize index = 0; index < found.size(); ++index) {
                const bool last = index + 1 == found.size();
                const std::string_view separator = index == 0 ? "" : (last ? " and " : ", ");
                names += std::format("{}{}", separator, scripts[found[index]].assetPath);
            }
            return invalid_args(std::format(
              "{} is declared in {} files: {}. Open one from the Assets panel.",
              className,
              found.size(),
              names
            ));
        }

        core::result<command_outcome> script_open(command_invocation &invocation) {
            editor_context &context = invocation.context;
            const file_open_fn &opener = context.file_opener();
            if (!opener) {
                return not_available("script.open opens a program on a person's desktop: this session has none");
            }
            CONJURE_TRY_ASSIGN(const script_project project, require_script_project(context));
            const std::string className = std::string(string_or(invocation.args, "class", ""));
            const u64 classHash = invocation.args["hash"].as_u64(0);
            std::string path = std::string(string_or(invocation.args, "path", ""));
            const int named = (path.empty() ? 0 : 1) + (className.empty() ? 0 : 1) + (classHash == 0 ? 0 : 1);
            if (named != 1) {
                return invalid_args("args: one of path, class and hash names the script");
            }
            if (path.empty()) {
                CONJURE_TRY_ASSIGN(path, file_declaring(project, className, classHash));
            }
            CONJURE_TRY_ASSIGN(const script_place place, find_script_place(project, path));
            std::error_code error = {};
            if (!std::filesystem::is_regular_file(core::native_path(place.file), error)) {
                return path_not_found(std::format("There is no script file {}.", place.assetPath));
            }
            const core::result<void> opened = opener(place.file, bool_or(invocation.args, "showInFolder", false));
            if (!opened.has_value()) {
                const core::error &failure = opened.get_error();
                return failure.is(platform::platform_error::FEATURE_UNAVAILABLE) ? not_available(failure.message()) :
                  io_error(failure.message());
            }
            command_outcome outcome = {};
            outcome.result = core::json::object({{"path", place.assetPath}});
            return outcome;
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // How long script.compile waits for `dotnet --version` after a build that failed the way a missing SDK fails.
        constexpr f64 SDK_PROBE_TIMEOUT_SECONDS = 30.0;

        constexpr std::string_view BUILD_LOCK_FILE_NAME = "build.lock";

        /// <summary>
        /// True for a build that failed the way one without a usable .NET SDK fails, so that script.compile asks
        /// dotnet for its SDK before it answers: without any error diagnostic (a dotnet without an SDK prints "No
        /// .NET SDKs were found", which is no diagnostic), or with an error of the SDK itself (NETSDK1045 "does not
        /// support targeting .NET 10.0" from an older SDK, MSB4236 "the SDK 'Microsoft.NET.Sdk' could not be found").
        /// A build that timed out is not.
        /// </summary>
        [[nodiscard]] bool suggests_missing_sdk(const scripting::build_report &report) {
            if (report.succeeded || report.timedOut) {
                return false;
            }
            if (report.error_count() == 0) {
                return true;
            }
            return std::any_of(
              report.diagnostics.begin(),
              report.diagnostics.end(),
              [](const scripting::build_diagnostic &diagnostic) {
                  const std::string_view code = diagnostic.code;
                  return diagnostic.isError && (code.starts_with("NETSDK") || code == "MSB4236");
              }
            );
        }

        /// <summary>
        /// One build of the scripts: what it is made from, taken before it starts, so a file saved while it runs makes
        /// the result outdated.
        /// </summary>
        struct started_build {
            std::string configuration = "";
            std::vector<engine::project_script> scripts = {};
            engine::script_build_inputs inputs = {};
            std::vector<engine::script_build_input> references = {};    // those of the build before
            std::filesystem::path assembly = {};
            std::filesystem::path listFile = {};    // where the build names the files it compiled
            core::file_lock lock = {};              // held until the note is written; not on a volume without locks
        };

        /// <summary>
        /// Takes the lock on 'folder', the project's script_artifacts_folder(), which two builds at once would mix up.
        /// BUSY while another editor has it. Not held on a volume without locks.
        /// </summary>
        [[nodiscard]] core::result<core::file_lock> lock_script_build(const std::filesystem::path &folder) {
            std::error_code error = {};
            std::filesystem::create_directories(core::native_path(folder), error);
            if (error) {
                return io_error(std::format(
                  "cannot make the folder '{}': {}",
                  shown_path(folder),
                  core::system_error_message(error)
                ));
            }
            core::result<core::file_lock> lock =
              core::file_lock::try_acquire(folder / BUILD_LOCK_FILE_NAME, core::file_lock_open::CREATE);
            if (!lock.has_value()) {
                return lock.get_error().generic_code() == core::error_code::UNSUPPORTED
                  ? core::result<core::file_lock>(core::file_lock())
                  : core::result<core::file_lock>(io_error(std::string(lock.get_error().message())));
            }
            if (!lock.value().held()) {
                return core::make_error(
                  protocol_error_code::BUSY,
                  "Another editor is compiling this project. Compile again when it is done."
                );
            }
            return lock;
        }

        /// <summary>
        /// Names the scripts a build left out, one line for each reason.
        /// </summary>
        void warn_about_left_out(std::span<const engine::project_script> scripts) {
            constexpr engine::script_use USES[] = {
                engine::script_use::IN_BUILD_FOLDER,
                engine::script_use::ENDING_NOT_LOWER_CASE,
                engine::script_use::COMPILED,
            };
            for (const engine::script_use use : USES) {
                std::vector<std::filesystem::path> files = {};
                for (const engine::project_script &script : scripts) {
                    if (script.use == use) {
                        files.push_back(script.file);
                    }
                }
                if (!files.empty()) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "Not compiled: {} ({}).",
                      engine::name_files(files),
                      use == engine::script_use::COMPILED
                        ? std::format("left out by {}", engine::GAME_PROJECT_FILE_NAME)
                        : std::string(engine::script_use_reason(use))
                    );
                }
            }
        }

        /// <summary>
        /// Names the classes two files declare, unless every declaration is partial. A warning only: the scan counts
        /// every branch of an #if, so the compiler decides.
        /// </summary>
        void warn_about_duplicate_classes(const script_project &project, std::span<const std::filesystem::path> files) {
            struct declared_class {
                std::vector<std::filesystem::path> files = {};
                bool isPartial = true;
            };
            std::map<std::string, declared_class> classes = {};
            const std::vector<listed_source> sources = read_sources(files);
            for (usize index = 0; index < files.size(); ++index) {
                for (const csharp::class_declaration &declaration : sources[index].file.classes) {
                    declared_class &known = classes[declaration.fullName];
                    known.isPartial = known.isPartial && declaration.isPartial;
                    if (known.files.empty() || known.files.back() != files[index]) {
                        known.files.push_back(files[index]);
                    }
                }
            }
            for (const auto &[name, declared] : classes) {
                if (declared.isPartial || declared.files.size() < 2) {
                    continue;
                }
                const std::filesystem::path &first = declared.files[0];
                const std::filesystem::path &second = declared.files[1];
                // Two files of one name are told apart by their folders.
                const bool sameName = first.filename() == second.filename();
                const auto shown = [&project, sameName](const std::filesystem::path &file) {
                    return shown_path(sameName ? file.lexically_relative(project.root) : file.filename());
                };
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "{} and {} both declare {}. Delete or rename one.",
                  shown(first),
                  shown(second),
                  name
                );
            }
        }

        /// <summary>
        /// The Console line a build starts with. It names what is different since the last one, when that is known.
        /// </summary>
        [[nodiscard]] std::string compiling_message(
          const script_project &project,
          usize count,
          const engine::script_build_changes &changes
        ) {
            std::string message =
              std::format("Compiling {} script{} in {}/.", count, count == 1 ? "" : "s", project.assetsFolder);
            if (!changes.hasNote) {
                return message;
            }
            const auto add = [&message](std::string_view what, std::span<const std::filesystem::path> files) {
                if (!files.empty()) {
                    message += std::format(" {}: {}.", what, engine::name_files(files));
                }
            };
            add("Changed", changes.changed);
            add("New", changes.added);
            add("Removed", changes.removed);
            return message;
        }

        /// <summary>
        /// Compares what a finished build compiled with the project's scripts and writes the note that says what the
        /// build was made from. A script saved since the build began gets its record. Fails, so the build isn't used,
        /// when it doesn't say what it compiled and for a compiled file the Assets panel can't show:
        /// engine::check_script_places() saw the scripts before the build only.
        /// </summary>
        [[nodiscard]] core::result<void> check_finished_build(editor_context &context, started_build &build) {
            const core::result<engine::script_build_list> list = engine::read_script_build_list(build.listFile);
            if (!list.has_value()) {
                return core::error(
                  core::error_code::INVALID_STATE,
                  std::format(
                    "The build isn't used, because it doesn't say which scripts it compiled: {}",
                    list.get_error().message()
                  )
                );
            }
            CONJURE_TRY_ASSIGN(const script_project project, require_script_project(context));
            CONJURE_TRY_ASSIGN(
              const engine::script_build_difference difference,
              engine::compare_compiled_scripts(
                list.value().scripts,
                build.scripts,
                project.assets,
                project.assetsFolder
              )
            );
            CONJURE_TRY(add_script_records(project, difference.unknown));
            warn_about_left_out(difference.leftOut);
            core::result<std::vector<engine::script_build_input>> references =
              engine::hash_used_references(list.value().references, build.references);
            core::result<void> noted = core::result<void>::success();
            if (references.has_value()) {
                build.inputs.references = std::move(references).value();
                if (context.scripts() != nullptr && !context.scripts()->settle_inputs(build.inputs)) {
                    return core::result<void>::success();   // no note, so this build is outdated
                }
                noted = engine::write_script_build_note(project.root, build.assembly, build.inputs);
            } else {
                noted = references.get_error();
            }
            if (!noted.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "Conjure can't tell later whether this build is current: {}",
                  noted.get_error().message()
                );
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Owns the build runner until the report arrived on the main thread, then answers the reply. A build that
        /// failed the way one without a usable SDK fails (suggests_missing_sdk) first asks dotnet for its SDK on a
        /// dedicated thread (find_dotnet_sdk), so the main thread never waits for dotnet and no worker is held by it.
        /// The probe runs where the build ran (the project's folder, build_request::workingDirectory), so both read the
        /// same global.json and name the same SDK; a probe run elsewhere could find a usable SDK the build could not
        /// use. The busy token it holds keeps editor_context::script_compile_pending() true for exactly its lifetime
        /// (the runner's destructor waits for the build and the task's for the probe, so neither outlives the token).
        /// </summary>
        class compile_task final : public frame_task {
            private:
                using probe_slot = std::optional<core::result<std::string>>;

                std::unique_ptr<scripting::managed_build_runner> mRunner = nullptr;
                std::shared_ptr<std::optional<scripting::build_report>> mReport = nullptr;
                std::shared_ptr<void> mBusyToken = nullptr;
                started_build mBuild = {};
                std::filesystem::path mWorkingDirectory = {};    // where dotnet build ran, and where the probe runs
                u32 mClientId = 0;
                async_reply mReply = {};
                core::jobs::job_system *mJobs = nullptr;    // running: the probe gets a thread; else it runs inline
                std::shared_ptr<probe_slot> mProbe = std::make_shared<probe_slot>();
                std::unique_ptr<core::jobs::dedicated_thread> mProbeThread{};
                std::stop_source mProbeStop = {};
                bool mProbeStarted = false;
                bool mIsNoted = false;      // the editor's own state has the report
                bool mReleased = false;

            public:
                compile_task(
                  std::unique_ptr<scripting::managed_build_runner> runner,
                  std::shared_ptr<std::optional<scripting::build_report>> report,
                  std::shared_ptr<void> busyToken,
                  started_build build,
                  std::filesystem::path workingDirectory,
                  core::jobs::job_system *jobs,
                  u32 clientId,
                  async_reply reply
                ) :
                    mRunner(std::move(runner)),
                    mReport(std::move(report)),
                    mBusyToken(std::move(busyToken)),
                    mBuild(std::move(build)),
                    mWorkingDirectory(std::move(workingDirectory)),
                    mClientId(clientId),
                    mReply(reply),
                    mJobs(jobs) {}

                ~compile_task() override {
                    stop_dotnet();
                    if (mReply.is_valid()) {
                        mReply.fail(protocol_error_code::CANCELLED, "script.compile was dropped before it finished");
                    }
                }

            public:
                bool tick(editor_context &context) override {
                    if (mReleased) {
                        return true;
                    }
                    if (!mReport->has_value()) {
                        return false;
                    }
                    scripting::build_report &report = **mReport;
                    if (!mIsNoted) {
                        mIsNoted = true;
                        if (report.succeeded) {
                            const core::result<void> checked = check_finished_build(context, mBuild);
                            if (checked.has_value()) {
                                // script.reload loads the output of this build.
                                context.set_last_script_configuration(mBuild.configuration);
                            } else {
                                scripting::build_diagnostic refusal = {};
                                refusal.isError = true;
                                refusal.message = std::string(checked.get_error().message());
                                report.diagnostics.push_back(std::move(refusal));
                                report.succeeded = false;
                            }
                        }
                        mBuild.lock.release();
                        if (context.scripts() != nullptr) {
                            context.scripts()->build_finished(report);
                        }
                    }
                    if (!mReply.is_valid()) {
                        reply(context, answer_of_build(report));    // nobody waits, but the editor's own state does
                        return true;
                    }
                    const bool ran = report.launch.has_value() ||
                      report.launch.get_error().is(scripting::scripting_error::BUILD_FAILED);
                    // Owner decision OWN-INSTALL: the .NET SDK is an optional download, so a machine without a usable
                    // one is told the version global.json asks for and Microsoft's download page.
                    if (!ran) {
                        if (context.scripts() != nullptr) {
                            context.scripts()->sdk_missing();
                        }
                        reply(context, no_sdk(engine::missing_dotnet_sdk_message(std::format(
                          "'{}' could not be started ({})",
                          mRunner->dotnet_executable(),
                          report.launch.get_error().message()
                        ))));
                        return true;
                    }
                    if (suggests_missing_sdk(report)) {
                        if (!mProbeStarted) {
                            start_probe();
                        }
                        if (!mProbe->has_value()) {
                            return false;
                        }
                        const core::result<std::string> &sdk = **mProbe;
                        if (!sdk.has_value()) {
                            if (context.scripts() != nullptr) {
                                context.scripts()->sdk_missing();
                            }
                            reply(context, no_sdk(std::string(sdk.get_error().message())));
                            return true;
                        }
                    }
                    protocol_response answer = answer_of_build(report);
                    context.events().emit(
                      editor_event::SCRIPT_COMPILED,
                      answer.ok ? answer.result : answer.errorDetails
                    );
                    reply(context, std::move(answer));
                    return true;
                }

                /// <summary>
                /// Ends the build or the SDK probe while the engine's job system still runs, then fails a pending reply
                /// with CANCELLED; the next tick() reports the task finished. The note of the last build stays as it
                /// is, so the scripts are compiled again when the project is opened next.
                /// </summary>
                void release_engine(editor_context &context) override {
                    (void) context;
                    stop_dotnet();
                    mBuild.lock.release();
                    mReleased = true;
                    if (mReply.is_valid()) {
                        mReply.fail(protocol_error_code::CANCELLED, "the engine stopped before script.compile ended");
                    }
                }

            private:
                /// <summary>
                /// Runs find_dotnet_sdk() on a dedicated thread (inline without a running job system): it runs dotnet,
                /// which blocks for up to SDK_PROBE_TIMEOUT_SECONDS and so must not hold a worker (code sweep F134).
                /// Its result reaches mProbe on the main thread at the next drain of the main-thread queue, as the
                /// build report does.
                /// </summary>
                void start_probe() {
                    mProbeStarted = true;
                    const std::shared_ptr<probe_slot> probe = mProbe;
                    const std::string dotnet = mRunner->dotnet_executable();
                    const std::filesystem::path directory = mWorkingDirectory;
                    auto work = [probe, dotnet, directory, stop = mProbeStop.get_token()]() {
                        const core::result<std::string> found =
                          engine::find_dotnet_sdk(dotnet, directory, SDK_PROBE_TIMEOUT_SECONDS, stop);
                        core::jobs::post_to_main_thread([probe, found]() {
                            *probe = found;
                        });
                    };
                    if (mJobs == nullptr || !mJobs->is_running()) {
                        work();
                        return;
                    }
                    mProbeThread = std::make_unique<core::jobs::dedicated_thread>(
                      "dotnet-probe",
                      [work = std::move(work)](std::stop_token) {
                          work();
                      }
                    );
                }

                /// <summary>
                /// Kills the dotnet that runs, if any, and waits until its thread is done.
                /// </summary>
                void stop_dotnet() {
                    mRunner->cancel();
                    mProbeStop.request_stop();
                    mRunner->wait();
                    if (mProbeThread != nullptr) {
                        mProbeThread->join();
                        mProbeThread.reset();
                    }
                }

                [[nodiscard]] static protocol_response no_sdk(std::string message) {
                    protocol_response answer = {};
                    answer.errorCode = protocol_error_code::NOT_AVAILABLE;
                    answer.errorMessage = std::move(message);
                    return answer;
                }

                void reply(editor_context &context, protocol_response answer) {
                    if (context.scripts() != nullptr) {
                        context.scripts()->build_answered(answer, mClientId);
                    }
                    if (!mReply.is_valid()) {
                        return;
                    }
                    if (answer.ok) {
                        mReply.succeed(std::move(answer.result));
                    } else {
                        mReply.fail(answer.errorCode, answer.errorMessage, std::move(answer.errorDetails));
                    }
                }
        };
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        core::result<command_outcome> script_compile(command_invocation &invocation);

        /// <summary>
        /// A script.compile that arrived while the editor compiled by itself: it runs once that build has ended.
        /// </summary>
        class next_compile_task final : public frame_task {
            private:
                std::shared_ptr<void> mPlace = nullptr;
                core::json::document mArgs = {};
                u32 mClientId = 0;
                async_reply mReply = {};

            public:
                next_compile_task(
                  std::shared_ptr<void> place,
                  core::json::document args,
                  u32 clientId,
                  const async_reply &reply
                ) :
                    mPlace(std::move(place)),
                    mArgs(std::move(args)),
                    mClientId(clientId),
                    mReply(reply) {}

                ~next_compile_task() override = default;

            public:
                bool tick(editor_context &context) override {
                    if (!mReply.is_valid()) {
                        return true;
                    }
                    if (context.script_compile_pending()) {
                        return false;
                    }
                    const core::json::value args = mArgs.root();
                    command_invocation invocation = {
                        .context = context,
                        .args = args,
                        .clientId = mClientId,
                        .reply = mReply,
                    };
                    const core::result<command_outcome> started = script_compile(invocation);
                    if (!started.has_value()) {
                        mReply.fail(classify_error(started.get_error()), started.get_error().message());
                    }
                    return true;
                }

                void release_engine(editor_context &context) override {
                    (void) context;
                    if (mReply.is_valid()) {
                        mReply.fail(protocol_error_code::CANCELLED, "the engine stopped before script.compile began");
                    }
                }
        };
#endif

        core::result<command_outcome> script_compile(command_invocation &invocation) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            editor_context &context = invocation.context;
            // The configuration reaches dotnet's command line: like module.build's arguments it may never read
            // as an option ("-p:X=1") or hold a path.
            const std::string_view configuration = string_or(invocation.args, "configuration", "Debug");
            if (!is_safe_tool_argument(configuration)) {
                return invalid_args(
                  "args.configuration: expected a configuration name (letters, digits, '_', '-', '.')"
                );
            }
            if (context.script_compile_pending()) {
                std::shared_ptr<void> place =
                  context.scripts() != nullptr ? context.scripts()->reserve_next_build() : nullptr;
                if (place == nullptr) {
                    return core::make_error(protocol_error_code::BUSY, "a script.compile is still running");
                }
                // The build it waits for has a limit of its own, and so has the one that follows.
                invocation.reply.exempt_from_timeout();
                context.add_frame_task(std::make_unique<next_compile_task>(
                  std::move(place),
                  core::json::document::from_value(invocation.args),
                  invocation.clientId,
                  invocation.reply
                ));
                return command_outcome{};
            }
            CONJURE_TRY_ASSIGN(const script_project project, require_script_project(context));
            const std::filesystem::path artifacts = engine::script_artifacts_folder(project.root);
            std::string tooDeep =
              engine::deep_build_folder_message(artifacts / "obj", "folder .conjure/scripts/obj of this project");
            if (!tooDeep.empty()) {
                return not_available(std::move(tooDeep));
            }
            started_build build = {};
            // First of all: while another editor compiles the project, this one asks every second.
            CONJURE_TRY_ASSIGN(build.lock, lock_script_build(artifacts));
            const std::vector<std::filesystem::path> strays = engine::find_stray_scripts(project.root, project.assets);
            const bool tellsStrays = context.scripts() == nullptr ||
              context.scripts()->tells_strays(strays, invocation.clientId);
            if (!strays.empty() && tellsStrays) {
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", engine::stray_scripts_message(strays, project.assetsFolder));
            }
            // Before the build replaces the one that is there.
            core::result<void> usable = engine::check_script_places(project.assets, project.assetsFolder);
            if (usable.has_value()) {
                usable = add_new_scripts(project);
            }
            if (!usable.has_value()) {
                return core::make_error(protocol_error_code::COMPILE_FAILED, usable.get_error().message());
            }
            build.configuration = std::string(configuration);
            for (engine::project_script &script : project.scripts()) {
                std::error_code ignored = {};
                // A file that was just deleted may still have its record.
                if (std::filesystem::is_regular_file(core::native_path(script.file), ignored)) {
                    build.scripts.push_back(std::move(script));
                }
            }
            const auto compiledCount = std::ranges::count(
              build.scripts,
              engine::script_use::COMPILED,
              &engine::project_script::use
            );
            if (compiledCount == 0) {
                warn_about_left_out(build.scripts);
                return core::make_error(protocol_error_code::PATH_NOT_FOUND, std::format(
                  "There are no scripts {}in {}/.",
                  build.scripts.empty() ? "" : "to compile ",
                  project.assetsFolder
                ));
            }
            const std::filesystem::path projectFile = project.project_file();
            CONJURE_TRY(ensure_game_project(invocation, project));
            // A project file written before Conjure.Ui existed gains its reference, without which a script that names
            // Color or catches an engine exception no longer compiles. A file that cannot be updated is built as it
            // is: the build's own errors then say what is missing.
            const core::result<bool> referenced = engine::add_ui_reference_to_game_project(projectFile);
            if (!referenced.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "script.compile could not add the Conjure.Ui reference to Game.csproj: {}",
                  referenced.get_error().message()
                );
            } else if (referenced.value()) {
                CONJURE_LOG_INFO(
                  LOG_EDITOR,
                  "script.compile added the Conjure.Ui reference to Game.csproj, which this version of Conjure's "
                  "scripts need"
                );
            }
            const std::vector<std::filesystem::path> files = files_of(build.scripts);
            core::result<std::vector<engine::script_build_input>> scripts = engine::hash_script_build_inputs(files);
            core::result<std::vector<engine::script_build_input>> projectFiles =
              engine::hash_script_build_inputs(engine::find_script_project_files(project.root));
            if (!scripts.has_value() || !projectFiles.has_value()) {
                return io_error(std::string(
                  (scripts.has_value() ? projectFiles.get_error() : scripts.get_error()).message()
                ));
            }
            build.inputs.scripts = std::move(scripts).value();
            build.inputs.projectFiles = std::move(projectFiles).value();
            build.assembly = engine::built_game_assembly(project.root, configuration);
            build.references = engine::hash_noted_references(project.root, build.assembly);
            build.listFile = artifacts / "compiled.txt";
            // Only this build may answer: one that ends before its check would leave the list of the last.
            std::error_code notRemoved = {};
            std::filesystem::remove(core::native_path(build.listFile), notRemoved);
            if (notRemoved) {
                return io_error(std::format(
                  "cannot remove '{}': {}",
                  shown_path(build.listFile),
                  core::system_error_message(notRemoved)
                ));
            }
            const std::filesystem::path targets = artifacts / "managed_build.targets";
            const core::result<void> targetsWritten = engine::write_managed_build_targets(targets);
            if (!targetsWritten.has_value()) {
                return io_error(std::format(
                  "cannot write '{}': {}",
                  shown_path(targets),
                  targetsWritten.get_error().message()
                ));
            }
            warn_about_duplicate_classes(project, files);
            const std::filesystem::path managed = managed_directory(context);
            CONJURE_LOG_INFO(LOG_EDITOR, "{}", compiling_message(
              project,
              static_cast<usize>(compiledCount),
              engine::compare_script_build(project.root, build.assembly, build.inputs.scripts, managed)
            ));
            std::unique_ptr<scripting::managed_build_runner> runner =
              std::make_unique<scripting::managed_build_runner>(context.engine_context().jobs);
            runner->set_dotnet_executable(context.dotnet_executable());
            scripting::build_request request = {};
            request.projectPath = projectFile;
            if (const auto *app = context.engine_context().app; app != nullptr) {
                const auto &activity = app->desc().opening;
                if (activity && !activity->drawn) {
                    request.compiling = std::shared_ptr<std::atomic<bool>>(activity, &activity->compiling);
                }
            }
            request.configuration = build.configuration;
            request.artifactsDirectory = artifacts;
            request.targetsFile = targets;
            // Relative, and as the property rather than as -o: dotnet makes -o absolute, and MSBuild then cannot copy
            // into a project folder with an apostrophe in its name.
            request.properties.emplace_back(
              "OutDir",
              shown_path(build.assembly.parent_path().lexically_relative(project.root)) + "/"
            );
            // Older projects may omit or disable the copy of package assemblies beside Game.dll.
            request.properties.emplace_back("EnableDynamicLoading", "true");
            request.properties.emplace_back("ConjureAssetsDir", project.assetsFolder);
            request.properties.emplace_back(
              "ConjureBuildList",
              shown_path(build.listFile.lexically_relative(project.root))
            );
            // Without a directory the property is left out and the project's own check names what is missing.
            if (!managed.empty()) {
                request.properties.emplace_back("ConjureManagedDir", shown_path(managed));
            }
            request.timeoutSeconds = std::max(1.0, context.dispatcher().async_timeout_seconds() * 0.9);
            // In the project's folder, not the editor's current directory: dotnet picks its SDK through the global.json
            // in or above the directory it runs in, and a project's global.json is the one that should decide.
            request.workingDirectory = project.root;
            using report_slot = std::optional<scripting::build_report>;
            std::shared_ptr<report_slot> report = std::make_shared<report_slot>();
            if (context.scripts() != nullptr) {
                context.scripts()->build_started(build.inputs);
            }
            runner->build(request, [report](const scripting::build_report &finished) {
                *report = finished;
            });
            std::shared_ptr<void> busyToken = std::make_shared<int>(0);
            context.set_script_compile_token(busyToken);
            context.add_frame_task(std::make_unique<compile_task>(
              std::move(runner),
              report,
              std::move(busyToken),
              std::move(build),
              request.workingDirectory,
              context.engine_context().jobs,
              invocation.clientId,
              invocation.reply
            ));
            return command_outcome{};
#else
            (void) invocation;
            return not_available("script.compile needs the scripting module, which this build lacks");
#endif
        }

        core::result<command_outcome> script_reload(command_invocation &invocation) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            editor_context &context = invocation.context;
            scripting::script_runtime *runtime = context.scripting();
            if (runtime == nullptr || !context.can_run_scripts()) {
                return not_available("the scripting runtime is not running");
            }
            script_build *scripts = context.scripts();
            if (scripts == nullptr) {
                return not_available("the editor does not look after a project's scripts here");
            }
            if (context.project() == nullptr) {
                return core::make_error(protocol_error_code::PROJECT_NOT_OPEN, "scripts live in a project");
            }
            const std::filesystem::path assembly = scripts->assembly();
            std::error_code probe = {};
            if (!std::filesystem::is_regular_file(core::native_path(assembly), probe)) {
                // Nothing there is a build that never ran; something there that is not a file (a directory named
                // like the assembly) is IO_ERROR as in every other command (D20).
                core::error unusable = unusable_path(assembly, "not a regular file");
                if (unusable.is(protocol_error_code::PATH_NOT_FOUND)) {
                    return core::make_error(
                      protocol_error_code::PATH_NOT_FOUND,
                      std::format("no game assembly at '{}': run script.compile first", shown_path(assembly))
                    );
                }
                return unusable;
            }
            CONJURE_TRY(scripts->require_current());
            const core::result<void> reloaded = runtime->is_assembly_loaded()
              ? runtime->reload_game_assembly(assembly)
              : runtime->load_game_assembly(assembly);
            if (!reloaded.has_value()) {
                // The file exists, so the build did its part: the runtime could not load what it produced.
                scripts->load_failed();
                return core::make_error(protocol_error_code::IO_ERROR, reloaded.get_error().message());
            }
            const scripting::script_runtime_stats stats = runtime->stats();
            core::json::document result = core::json::object({
              {"assembly", shown_path(assembly)},
              {"reloadCount", stats.reloadCount},
              {"classes", runtime->classes().size()},
            });
            context.events().emit(editor_event::SCRIPT_RELOADED, result);
            command_outcome outcome = {};
            outcome.result = std::move(result);
            return outcome;
#else
            (void) invocation;
            return not_available("script.reload needs the scripting module, which this build lacks");
#endif
        }

        core::result<command_outcome> script_gc(command_invocation &invocation) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            scripting::script_runtime *runtime = invocation.context.scripting();
            if (runtime == nullptr || !invocation.context.can_run_scripts()) {
                return not_available("the scripting runtime is not running");
            }
            const conjure_managed_api &api = runtime->host().managed_api();
            if (api.collect_garbage == nullptr) {
                return not_available("the managed side is not ready");
            }
            const i32 status = api.collect_garbage();
            command_outcome outcome = {};
            outcome.result = core::json::object({{"status", status}, {"zombies", runtime->stats().zombieAssemblies}});
            return outcome;
#else
            (void) invocation;
            return not_available("script.gc needs the scripting module, which this build lacks");
#endif
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        /// <summary>
        /// The initial fields of script.attach and the fields its entityRefs mark as entity references.
        /// </summary>
        struct attach_fields {
            core::json::document fields = core::json::document::object();
            std::vector<std::string> entityFields = {};
        };

        /// <summary>
        /// One pointer of args.entityRefs taken apart: the top-level field it names (JSON pointer escapes undone) and,
        /// for "/<field>/<index>", the array element.
        /// </summary>
        struct entity_ref_target {
            std::string field = {};
            std::optional<usize> element = std::nullopt;
        };

        /// <summary>
        /// Parses a pointer of args.entityRefs: "/<field>" or "/<field>/<index>" (a decimal index without leading
        /// zeros); nullopt for anything else, an empty field name included.
        /// </summary>
        [[nodiscard]] std::optional<entity_ref_target> parse_entity_ref_pointer(std::string_view pointer) {
            if (pointer.size() < 2 || pointer.front() != '/') {
                return std::nullopt;
            }
            const std::string_view rest = pointer.substr(1);
            const usize slash = rest.find('/');
            const std::string_view escaped = rest.substr(0, slash);
            entity_ref_target target = {};
            for (usize index = 0; index < escaped.size(); ++index) {
                if (escaped[index] != '~') {
                    target.field.push_back(escaped[index]);
                    continue;
                }
                if (index + 1 >= escaped.size() || (escaped[index + 1] != '0' && escaped[index + 1] != '1')) {
                    return std::nullopt;
                }
                target.field.push_back(escaped[index + 1] == '0' ? '~' : '/');
                ++index;
            }
            if (target.field.empty()) {
                return std::nullopt;
            }
            if (slash == std::string_view::npos) {
                return target;
            }
            const std::string_view indexText = rest.substr(slash + 1);
            const bool leadingZero = indexText.size() > 1 && indexText.front() == '0';
            if (indexText.empty() || leadingZero) {
                return std::nullopt;
            }
            usize element = 0;
            const char *end = indexText.data() + indexText.size();
            const std::from_chars_result parsed = std::from_chars(indexText.data(), end, element);
            if (parsed.ec != std::errc() || parsed.ptr != end) {
                return std::nullopt;
            }
            target.element = element;
            return target;
        }

        /// <summary>
        /// args.fields (an object, or {}) with every pointer args.entityRefs lists ([{pointer, guid}], pointers
        /// relative to args.fields, as component.set's) replaced by the packed id of the entity that carries the guid
        /// when the command runs (the null entity for a null guid), and the top-level fields those pointers name as
        /// the entry's marked entity fields, so the references are saved and loaded as entity references even while
        /// the class's metadata is not loaded (the null script host). A pointer names a field ("/Link") or an element
        /// of an array field ("/Links/0"); every element of an array field a pointer marks must be named, so no
        /// number is ever taken for an entity id unasked. INVALID_ARGS for another pointer, a pointer args.fields
        /// does not hold, an element of a field that is not an array, an element left unnamed and a malformed guid;
        /// ENTITY_NOT_FOUND for a guid no entity carries. Resolved on every run, so a redo lands on the entities that
        /// exist then.
        /// </summary>
        [[nodiscard]] core::result<attach_fields> attach_fields_of(
          command_invocation &invocation,
          const core::json::value &fields
        ) {
            attach_fields result = {};
            if (fields.is_object()) {
                result.fields = core::json::document::from_value(fields);
            }
            const core::json::value refs = invocation.args["entityRefs"];
            if (!refs.is_valid()) {
                return result;
            }
            if (!refs.is_array()) {
                return invalid_args("args.entityRefs: expected an array of {pointer, guid}");
            }
            const scene::scene &scene = invocation.context.scene();
            std::vector<std::pair<std::string, usize>> namedElements = {};
            usize index = 0;
            for (const core::json::value ref : refs) {
                const std::string_view pointer = ref["pointer"].as_string();
                const std::optional<entity_ref_target> target = parse_entity_ref_pointer(pointer);
                if (!target.has_value()) {
                    return invalid_args(std::format(
                      "args.entityRefs[{}].pointer: '{}' names neither a field ('/<field>') nor an element of one "
                      "('/<field>/<index>')",
                      index,
                      pointer
                    ));
                }
                if (!result.fields.at_pointer(pointer).is_valid()) {
                    return invalid_args(std::format(
                      "args.entityRefs[{}].pointer: '{}' is not a member of args.fields",
                      index,
                      pointer
                    ));
                }
                if (target->element.has_value() && !result.fields.root()[target->field].is_array()) {
                    return invalid_args(std::format(
                      "args.entityRefs[{}].pointer: '{}' names an element of '{}', which is not an array",
                      index,
                      pointer,
                      target->field
                    ));
                }
                ecs::entity entity = ecs::NULL_ENTITY;
                const core::json::value guidText = ref["guid"];
                if (guidText.is_string()) {
                    const std::optional<core::uuid> guid = core::uuid::parse(guidText.as_string());
                    if (!guid.has_value() || guid->is_null()) {
                        return invalid_args(std::format(
                          "args.entityRefs[{}].guid: '{}' is not a guid",
                          index,
                          guidText.as_string()
                        ));
                    }
                    entity = scene.find_guid(*guid);
                    if (entity.is_null()) {
                        return core::make_error(
                          protocol_error_code::ENTITY_NOT_FOUND,
                          std::format("args.entityRefs[{}].guid: no entity has the guid {}", index, *guid)
                        );
                    }
                }
                if (!result.fields.set_pointer(pointer, entity.to_u64())) {
                    return internal(std::format("could not write the entity reference at '{}'", pointer));
                }
                if (target->element.has_value()) {
                    namedElements.emplace_back(target->field, *target->element);
                }
                result.entityFields.push_back(target->field);
                ++index;
            }
            for (const std::string &field : result.entityFields) {
                const core::json::value marked = result.fields.root()[field];
                if (!marked.is_array()) {
                    continue;
                }
                for (usize element = 0; element < marked.size(); ++element) {
                    const std::pair<std::string, usize> wanted(field, element);
                    if (std::find(namedElements.begin(), namedElements.end(), wanted) == namedElements.end()) {
                        return invalid_args(std::format(
                          "args.fields.{}[{}]: every element of an array of entities needs an args.entityRefs entry",
                          field,
                          element
                        ));
                    }
                }
            }
            return result;
        }

        struct script_replacements {
            core::json::document sets = core::json::document::array();
            usize changed = 0;
            usize entities = 0;
            usize matches = 0;
            std::string message = "";
        };

        /// <summary>
        /// Plan the whole change before writing anything. An inverse that just swaps the names would also change
        /// entries that already had the new name. A whole component in history would replay stale entity ids
        /// after an object was destroyed and restored, so write only the matching slots' class names and hashes.
        /// </summary>
        [[nodiscard]] core::result<script_replacements> plan_relink(
          editor_context &context,
          u64 fromHash,
          std::string_view from,
          std::string_view to
        ) {
            const scripting::script_runtime *runtime = context.scripting();
            if (runtime == nullptr || !runtime->script_component_id().is_valid()) {
                return not_available("the script component is not registered");
            }
            if (to.empty() || fromHash == 0) {
                return invalid_args("Two script class names are required.");
            }
            const u64 toHash = scripting::script_name_hash(to);
            const ecs::component_id id = runtime->script_component_id();
            scene::scene &scene = context.scene();
            std::vector<ecs::entity> holders = {};
            // Follow the open scene only. The script store also holds copies for snapshots and prefab assets.
            for (const scene::root_entry &root : scene.roots()) {
                scene.tree().for_each_in_subtree(root.entity, [&](ecs::entity entity) {
                    if (scene.world().has_raw(entity, id)) {
                        holders.push_back(entity);
                    }
                });
            }
            script_replacements plan = {};
            for (const ecs::entity entity : holders) {
                CONJURE_TRY_ASSIGN(const auto current, access::read_component(scene, entity, id));
                const core::json::value entries = current.root()["scripts"];
                std::string guid = {};
                for (usize index = 0; index < entries.size(); ++index) {
                    if (entries[index]["hash"].as_u64() != fromHash) {
                        continue;
                    }
                    ++plan.matches;
                    if (fromHash == toHash) {
                        continue;
                    }
                    if (access::has_script(context, entity, toHash)) {
                        return invalid_args(access::duplicate_script_message(scene, entity, to));
                    }
                    if (guid.empty()) {
                        CONJURE_TRY_ASSIGN(guid, guid_string(scene, entity));
                        ++plan.entities;
                    }
                    const std::string path = std::format("{}.scripts[{}]", scripting::SCRIPT_COMPONENT_NAME, index);
                    // The serializer drops a name while its hash disagrees. End with the matching name in
                    // both directions, including an empty name when Undo restores an old hash-only entry.
                    const auto name = core::json::object({
                      {"entity", guid}, {"path", path + ".class"}, {"value", to},
                    });
                    plan.sets.push_back(name);
                    plan.sets.push_back(core::json::object({
                      {"entity", guid}, {"path", path + ".hash"}, {"value", toHash},
                    }));
                    plan.sets.push_back(name);
                    ++plan.changed;
                }
            }
            const std::string_view oldName = from.empty() ? "unknown class" : from;
            if (fromHash == toHash) {
                plan.message = std::format("Both names are {}. Nothing changed.", to);
            } else if (plan.changed == 0) {
                plan.message = std::format("No object in this scene uses {}. Nothing changed.", oldName);
            } else {
                const usize count = plan.entities;
                plan.message = std::format(
                  "{} is now {} on {} {}.", oldName, to, count, count == 1 ? "object" : "objects"
                );
            }
            return plan;
        }

        /// <summary>
        /// The choice may have waited in a dialog. Check the actual files again, including a new script the asset
        /// watcher has not seen yet. For a copy return the text to compare with what the import put in the project.
        /// </summary>
        [[nodiscard]] core::result<std::string> check_locate_choice(
          editor_context &context,
          const script_project &project,
          const std::filesystem::path &source,
          u64 fromHash,
          std::string_view to
        ) {
            CONJURE_TRY_ASSIGN(const auto files, engine::find_scripts(project.assets));
            std::vector<csharp::source_file> declarations = {};
            for (const auto &file : files) {
                CONJURE_TRY_ASSIGN(const auto text, read_text(file));
                declarations.push_back(csharp::read_source(text));
            }
            if (fromHash != scripting::script_name_hash(to)) {
                const std::string restored = class_of_hash(declarations, fromHash);
                if (!restored.empty()) {
                    return core::make_error(
                      protocol_error_code::STALE_STATE,
                      std::format("{} is back in the project. Nothing changed.", restored)
                    );
                }
            }
            if (source.empty()) {
                return std::string();
            }
            CONJURE_TRY_ASSIGN(std::string text, read_text(source));
            declarations.push_back(csharp::read_source(text));
            // Import brings along every class in the file, including helpers that were never in the picker.
            for (const auto &incoming : declarations.back().classes) {
                if (incoming.isFileLocal) {
                    continue;
                }
                const auto conflicts = [&incoming](const csharp::class_declaration &existing) {
                    return !existing.isFileLocal && existing.fullName == incoming.fullName &&
                      !(existing.isPartial && incoming.isPartial);
                };
                for (usize index = 0; index < files.size(); ++index) {
                    if (std::ranges::any_of(declarations[index].classes, conflicts)) {
                        return invalid_args(std::format(
                          "{} already declares {}. Nothing was copied.",
                          shown_path(files[index].lexically_relative(project.root)),
                          incoming.fullName
                        ));
                    }
                }
            }
            csharp::find_script_classes(declarations);
            const script_build *build = context.scripts();
            const bool known = build != nullptr ? build->class_info(scripting::script_name_hash(to)) != nullptr :
              is_loaded_script(context, to);
            for (const auto &candidate : declarations.back().classes) {
                if (candidate.fullName == to && !candidate.isAbstract && !candidate.isGeneric &&
                    !candidate.isFileLocal && (candidate.isScript || (known && !candidate.baseNames.empty()))) {
                    return text;
                }
            }
            return invalid_args(std::format("{} no longer declares the script {}.", shown_path(source), to));
        }
#endif

        core::result<command_outcome> script_relink(command_invocation &invocation) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            CONJURE_TRY_ASSIGN(const auto from, require_string(invocation.args, "from"));
            CONJURE_TRY_ASSIGN(const auto to, require_string(invocation.args, "to"));
            if (from.empty()) {
                return invalid_args("args.from: a class name is required");
            }
            CONJURE_TRY_ASSIGN(
              const auto plan,
              plan_relink(invocation.context, scripting::script_name_hash(from), from, to)
            );
            command_outcome outcome = {};
            if (plan.changed == 0) {
                outcome.skipRecording = true;
            } else {
                CONJURE_TRY_ASSIGN(outcome, set_component_values(invocation, plan.sets.root()));
            }
            outcome.label = std::format("Relink {} to {}", from, to);
            outcome.result = core::json::object({
              {"changed", plan.changed}, {"entities", plan.entities}, {"message", plan.message},
            });
            return outcome;
#else
            (void) invocation;
            return not_available("script.relink needs the scripting module, which this build lacks");
#endif
        }

        core::result<command_outcome> script_attach(command_invocation &invocation) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            editor_context &context = invocation.context;
            scene::scene &scene = context.scene();
            scripting::script_runtime *runtime = context.scripting();
            if (runtime == nullptr) {
                return not_available("the scripting runtime is not running");
            }
            CONJURE_TRY_ASSIGN(const ecs::entity entity, resolve_entity(invocation, invocation.args["entity"]));
            CONJURE_TRY_ASSIGN(const std::string_view className, require_string(invocation.args, "className"));
            if (className.empty()) {
                return invalid_args("args.className: a class name is required");
            }
            const ecs::component_id scriptId = runtime->script_component_id();
            if (!scriptId.is_valid()) {
                return not_available("the script component is not registered");
            }
            if (access::has_script(context, entity, scripting::script_name_hash(className))) {
                return invalid_args(access::duplicate_script_message(scene, entity, className));
            }
            const bool hadComponent = scene.world().has_raw(entity, scriptId);
            core::json::document previous = core::json::document::object();
            if (hadComponent) {
                CONJURE_TRY_ASSIGN(previous, access::read_component(scene, entity, scriptId));
            }
            CONJURE_TRY_ASSIGN(const attach_fields attached, attach_fields_of(invocation, invocation.args["fields"]));
            u32 place = 0;
            if (context.editing_prefab()) {
                // Editing an archive must not enqueue an instance on the running level.
                auto rows = hadComponent ? core::json::document::from_value(previous.root()["scripts"]) :
                  core::json::document::array();
                if (rows.root().size() >= scripting::MAX_SCRIPTS_PER_ENTITY) {
                    return invalid_args("The object has the maximum number of scripts.");
                }
                place = static_cast<u32>(rows.root().size());
                auto links = core::json::document::array();
                for (const auto &field : attached.entityFields) {
                    links.push_back(field);
                }
                rows.push_back(core::json::object({
                  {"class", className}, {"hash", scripting::script_name_hash(className)},
                  {"fields", attached.fields}, {"entityFields", links},
                }));
                const auto value = core::json::object({{"scripts", rows}});
                if (hadComponent) {
                    CONJURE_TRY(access::write_component(scene, entity, scriptId, value.root()));
                } else {
                    CONJURE_TRY(access::add_component(scene, entity, scriptId, value.root()));
                }
            } else {
                const auto entry = runtime->add_script(
                  entity, className, attached.fields.root(), attached.entityFields
                );
                if (!entry.is_valid()) {
                    return invalid_args(
                      "the script could not be attached (dead entity or MAX_SCRIPTS_PER_ENTITY reached)"
                    );
                }
                place = entry.entryIndex;
            }
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, entity));
            CONJURE_TRY_ASSIGN(const core::json::document scripts, access::read_component(scene, entity, scriptId));
            command_outcome outcome = {};
            outcome.label = std::format("Attach {}", className);
            outcome.result = core::json::object({
              {"guid", guid},
              {"className", className},
              {"entryIndex", place},
              {"scripts", scripts},
            });
            if (hadComponent) {
                outcome.inverse = command_inverse{
                  "component.set",
                  core::json::object({
                    {"entity", guid},
                    {"path", scripting::SCRIPT_COMPONENT_NAME},
                    {"value", previous},
                  }),
                };
            } else {
                outcome.inverse = command_inverse{
                  "component.remove",
                  core::json::object({{"entity", guid}, {"type", scripting::SCRIPT_COMPONENT_NAME}}),
                };
            }
            return outcome;
#else
            (void) invocation;
            return not_available("script.attach needs the scripting module, which this build lacks");
#endif
        }
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    bool declares_script(editor_context &context, std::string_view name) {
        const auto project = require_script_project(context);
        if (!project) {
            return false;
        }
        // Resolve bases and partials across files exactly as script.list does, without its assembly fallback.
        const auto listed = project->scripts();
        const auto sources = read_sources(files_of(listed));
        for (usize index = 0; index < listed.size(); ++index) {
            if (listed[index].use != engine::script_use::COMPILED) {
                continue;
            }
            for (const auto &type : sources[index].file.classes) {
                if (type.fullName == name && type.isScript) {
                    return true;
                }
            }
        }
        return false;
    }

    core::result<void> locate_script(
      editor_context &context,
      u64 fromHash,
      std::string_view from,
      std::string_view to,
      const std::filesystem::path &source,
      const std::filesystem::path &target
    ) {
        if (!context.play().is_editing()) {
            return core::make_error(protocol_error_code::WRONG_PLAY_STATE, "Stop the game first.");
        }
        if (!context.has_scene()) {
            return core::make_error(protocol_error_code::SCENE_NOT_OPEN, "Open a scene first.");
        }
        CONJURE_TRY_ASSIGN(const auto plan, plan_relink(context, fromHash, from, to));
        if (plan.matches == 0) {
            return core::make_error(protocol_error_code::STALE_STATE, "The script is no longer in this scene.");
        }
        if (plan.changed == 0 && source.empty()) {
            return core::result<void>::success();
        }
        CONJURE_TRY_ASSIGN(const auto project, require_script_project(context));
        CONJURE_TRY_ASSIGN(const auto text, check_locate_choice(context, project, source, fromHash, to));
        // A batch, like placing a dropped asset, lets a refused edit take back the import as well.
        command_dispatcher &dispatcher = context.dispatcher();
        command_dispatcher::batch_state batch = {};
        batch.entry.label = std::format("Locate {}", to);
        if (!source.empty()) {
            CONJURE_TRY_ASSIGN(const auto place, find_script_place(project, shown_path(target)));
            if (place.exists) {
                return invalid_args(std::format("{} already exists. Nothing was copied.", place.assetPath));
            }
            const auto args = core::json::object({{"source", shown_path(source)}, {"destination", place.assetPath}});
            const scene_moment before = context.moment();
            const u64 edits = context.scene_edits();
            batch.documentFileStep = "asset.import";
            CONJURE_TRY(dispatcher.run_step({"asset.import", args}, batch));
            batch.documentFileStep = {};
            // A listener to asset.imported may have changed the scene while the file was being registered.
            if (before != context.moment() || edits != context.scene_edits()) {
                dispatcher.rollback_steps(batch.entry, 0);
                return core::make_error(protocol_error_code::STALE_STATE, "The scene changed. Try Locate again.");
            }
            const auto copied = read_text(place.file);
            if (!copied.has_value() || copied.value() != text) {
                dispatcher.rollback_steps(batch.entry, 0);
                return io_error(std::format("{} changed while it was copied. Try Locate again.", shown_path(source)));
            }
        }
        const bool wasDirty = context.scene_dirty();
        if (plan.changed != 0) {
            const auto args = core::json::object({{"sets", plan.sets}});
            const auto changed = dispatcher.run_step({"component.set_many", args}, batch);
            if (!changed.has_value()) {
                dispatcher.rollback_steps(batch.entry, 0);
                return changed.get_error();
            }
        }
        // The stack splits an oversized group. A Locate must always be reversible with one Undo.
        if (!context.undo().fits(undo_stack::size_of(batch.entry))) {
            dispatcher.rollback_steps(batch.entry, 0);
            context.set_scene_dirty(wasDirty);
            return core::make_error(protocol_error_code::UNDO_TOO_LARGE, "Locating this script needs more undo space.");
        }
        dispatcher.commit_steps(std::move(batch));
        if (plan.changed != 0) {
            CONJURE_LOG_INFO(LOG_EDITOR, "{}", plan.message);
        }
        return core::result<void>::success();
    }
#endif

    bool valid_script_class(std::string_view name) {
        // C# 14 also reserves these in a type declaration, but allows them in a namespace.
        constexpr std::array<std::string_view, 5> TYPES = {"extension", "file", "record", "required", "scoped"};
        return script_identifier(name) && !std::ranges::binary_search(TYPES, name);
    }

    std::string_view script_template_problem(std::string_view name, std::string_view templateName) {
        // The base type in both templates, then Behaviour's declared members and unqualified type names.
        // Entity and Transform are inherited properties. The two attribute names take the implicit suffix.
        constexpr std::array<std::string_view, 7> BEHAVIOUR = {
          "Speed", "OnCreate", "OnUpdate", "Vector3", "Log", "RangeAttribute", "TooltipAttribute"
        };
        if (name == "ScriptBehaviour" ||
          (templateName == "Behaviour" && std::ranges::find(BEHAVIOUR, name) != BEHAVIOUR.end())) {
            return "The script template already uses this name. Choose another name.";
        }
        return {};
    }

    void register_script_commands(command_registry &registry) {
        const std::string entityRef = std::string(ENTITY_REF_SCHEMA);
        add_command(
          registry,
          make_command(
            "script.create",
            "Create Script",
            "Creates <Name>.cs from a template (Behaviour or Empty) under assets in location (default scripts, "
            "empty for the root) and creates Game.csproj in the project's folder when missing.",
            R"({"type":"object","properties":{"name":{"type":"string"},"template":{"type":"string",)"
            R"("enum":["Behaviour","Empty"]},)"
            R"("namespace":{"type":"string"},"location":{"type":"string"}},"required":["name"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},"className":{"type":"string"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &script_create
          )
        );
        add_command(
          registry,
          make_command(
            "script.read",
            "Read Script",
            "Reads a script: an asset path (assets://enemies/Slime.cs), or a path relative to assets://scripts.",
            R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},"source":{"type":"string"}}})",
            command_flags::REQUIRES_PROJECT | command_flags::READ_ONLY,
            &script_read
          )
        );
        add_command(
          registry,
          make_command(
            "script.write",
            "Write Script",
            "Writes a script anywhere in the project's assets, creating it when new: path is an asset path "
            "(assets://enemies/Slime.cs) or relative to assets://scripts. A new script gets its .meta like any asset; "
            "meta is the text of the .meta to give it, which the undo of script.delete sends.",
            R"({"type":"object","properties":{"path":{"type":"string"},"source":{"type":"string"},)"
            R"("meta":{"type":"string"}},"required":["path","source"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},"bytes":{"type":"integer"},)"
            R"("created":{"type":"boolean"},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK,
            &script_write
          )
        );
        add_command(
          registry,
          make_command(
            "script.delete",
            "Delete Script",
            "Deletes a script with its .meta (undo writes both back). path is an asset path or relative to "
            "assets://scripts; project=true also removes an unchanged Game.csproj when no script is left.",
            R"({"type":"object","properties":{"path":{"type":"string"},"project":{"type":"boolean"}},)"
            R"("required":["path"]})",
            R"({"type":"object","properties":{"path":{"type":"string"},"projectRemoved":{"type":"boolean"},)"
            R"("revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_PROJECT | command_flags::ON_DISK |
              command_flags::DELETES,
            &script_delete
          )
        );
        add_command(
          registry,
          make_command(
            "script.list",
            "List Scripts",
            "The C# files in the project's assets, each with its asset path and the classes it declares, read from the "
            "text: className as the runtime names it (Game.Swing, Game.Board+Cell for a class in a class), its line, "
            "whether it is partial, whether it is a script (a component can name it), and the fields the runtime knows "
            "of it. A script whose base class comes from a library counts once the runtime has loaded it. Constructors "
            "aren't checked: the runtime skips a class without a public one that takes no parameters. Classes in every "
            "branch of an #if are listed. A file that cannot be read has an error and no classes, and one that a build "
            "leaves out says why in notCompiled. loadedClasses are the script classes the runtime has loaded.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"scripts":{"type":"array","items":{"type":"object","properties":{)"
            R"("path":{"type":"string"},"classes":{"type":"array","items":{"type":"object","properties":{)"
            R"("className":{"type":"string"},"line":{"type":"integer"},"partial":{"type":"boolean"},)"
            R"("script":{"type":"boolean"},"fields":{"type":"array"}}}},"error":{"type":"string"},)"
            R"("notCompiled":{"type":"string"}}}},)"
            R"("loadedClasses":{"type":"array"},)"
            R"("project":{"type":"string"}}})",
            command_flags::REQUIRES_PROJECT | command_flags::READ_ONLY,
            &script_list
          )
        );
        add_command(
          registry,
          make_command(
            "script.open",
            "Open Script",
            "Opens a script in the program the person's system uses for .cs files, or with showInFolder shows it in "
            "the file manager. path is an asset path, or relative to assets://scripts; class (Game.Swing), or hash "
            "as a script component's entries give it, finds the file that declares it, of a partial class the file "
            "that names its base. INVALID_ARGS names the files when several declare the class. NOT_AVAILABLE "
            "without a person at the editor's window (--headless, --exec, --export).",
            R"({"type":"object","properties":{"path":{"type":"string"},"class":{"type":"string"},)"
            R"("hash":{"type":"integer"},"showInFolder":{"type":"boolean"}}})",
            R"({"type":"object","properties":{"path":{"type":"string"}}})",
            command_flags::REQUIRES_PROJECT,
            &script_open
          )
        );
        add_command(
          registry,
          make_command(
            "script.compile",
            "Compile Scripts",
            "Compiles the C# files in the project's assets with dotnet build and answers with the diagnostics. It "
            "writes a missing Game.csproj into the project's folder, and the build goes to .conjure/scripts. A C# file "
            "from outside the assets folder stops it. A script the Assets panel can't list is refused by name before "
            "the build starts: one in a linked folder, or with # or another letter in its path that not every system "
            "allows. BUSY while another editor compiles the project. A Game.csproj that references Conjure.Managed but "
            "not Conjure.Ui (one written before Conjure.Ui existed) gains the Conjure.Ui reference first. Neither edit "
            "is an undo entry. Without a usable .NET SDK it answers NOT_AVAILABLE naming the version global.json asks "
            "for and Microsoft's download page.",
            R"({"type":"object","properties":{"configuration":{"type":"string"}}})",
            R"({"type":"object","properties":{"succeeded":{"type":"boolean"},"diagnostics":{"type":"array"},)"
            R"("durationMs":{"type":"number"}}})",
            command_flags::ASYNC | command_flags::REQUIRES_PROJECT | command_flags::RUNS_PROJECT_CODE,
            &script_compile
          )
        );
        add_command(
          registry,
          make_command(
            "script.reload",
            "Reload Scripts",
            "Loads the output of the last script.compile that succeeded into the script runtime (hot reload), or the "
            "Debug output before any. STALE_STATE when a script, the project file or a referenced DLL has changed "
            "since: run script.compile first.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"assembly":{"type":"string"},"reloadCount":{"type":"integer"},)"
            R"("classes":{"type":"integer"}}})",
            command_flags::REQUIRES_PROJECT | command_flags::RUNS_PROJECT_CODE,
            &script_reload
          )
        );
        add_command(
          registry,
          make_command(
            "script.gc",
            "Collect Script Garbage",
            "Asks the managed side to collect garbage and reports zombie assemblies.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"status":{"type":"integer"},"zombies":{"type":"integer"}}})",
            command_flags::REQUIRES_PROJECT,
            &script_gc
          )
        );
        add_command(
          registry,
          make_command(
            "script.relink",
            "Relink Script",
            "Replaces every entry of script class from with to in the open scene, keeping its values. Editing only. "
            "changed counts entries and entities counts objects. Identical names change nothing. If an object "
            "already has both classes the whole change is refused.",
            R"({"type":"object","properties":{"from":{"type":"string"},"to":{"type":"string"}},)"
            R"("required":["from","to"]})",
            R"({"type":"object","properties":{"changed":{"type":"integer"},"entities":{"type":"integer"},)"
            R"("message":{"type":"string"},"revision":{"type":"integer"}}})",
            command_flags::MUTATES | command_flags::REQUIRES_SCENE | command_flags::EDITING_ONLY,
            &script_relink
          )
        );
        add_command(
          registry,
          make_command(
            "script.attach",
            "Attach Script",
            "Attaches a script class with optional initial fields. Each object can have the class only once, "
            "including when its script is off or missing. "
            "entityRefs name the entity fields by guid: each pointer of fields ('/<field>' or '/<field>/<index>') "
            "becomes the packed id of the entity carrying the guid when the command runs (null: the null entity), and "
            "the field is saved and loaded as an entity reference even without the class's metadata; every element "
            "of an array field it marks needs an entry.",
            std::format(
              R"({{"type":"object","properties":{{"entity":{},"className":{{"type":"string"}},)"
              R"("fields":{{"type":"object","additionalProperties":true}},"entityRefs":{{"type":"array",)"
              R"("items":{{"type":"object","properties":{{"pointer":{{"type":"string"}},)"
              R"("guid":{{"type":["string","null"]}}}},"required":["pointer","guid"]}}}}}},)"
              R"("required":["entity","className"]}})",
              entityRef
            ),
            ANY_OBJECT_SCHEMA.data(),
            command_flags::MUTATES | command_flags::REQUIRES_SCENE,
            &script_attach
          )
        );
    }
}
