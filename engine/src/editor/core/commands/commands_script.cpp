#include "editor/core/commands/command_support.h"
#include "editor/core/component_access.h"
#include "editor/script_templates.h"

#include "conjure/editor/log_category.h"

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

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/managed_build.h"
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_host.h"
    #include "conjure/scripting/script_runtime.h"
    #include "conjure/scripting/scripting_error.h"
#endif

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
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

// script.* (docs/design/04_editor.md 4.4, R15): C# sources under <project>/scripts, the managed build through
// scripting::managed_build_runner, hot reload and the script component.

namespace conjure::editor::support {

    namespace {
        constexpr std::string_view SCRIPTS_DIRECTORY = "scripts";
        constexpr std::string_view PROJECT_FILE_NAME = "Game.csproj";

        core::result<std::filesystem::path> scripts_root(editor_context &context) {
            if (context.project() == nullptr) {
                return core::make_error(protocol_error_code::PROJECT_NOT_OPEN, "scripts live in a project");
            }
            return context.project()->root_directory() / std::filesystem::path(SCRIPTS_DIRECTORY);
        }

        /// <summary>
        /// A path inside <project>/scripts: relative to it, or absolute and inside it. Anything that escapes
        /// the directory, also through a symbolic link or junction, is INVALID_ARGS. The answer is spelled
        /// under the lexical scripts root so relative_script_path() applies to it.
        /// </summary>
        core::result<std::filesystem::path> script_file(editor_context &context, std::string_view text) {
            CONJURE_TRY_ASSIGN(const std::filesystem::path root, scripts_root(context));
            if (text.empty()) {
                return invalid_args("args.path: a script path is required");
            }
            const std::filesystem::path given = std::filesystem::path(std::string(text));
            const std::filesystem::path full = given.is_absolute() ? given : root / given;
            // canonical_path treats a link to a missing target as a name still to be created and keeps it as
            // written, yet writing through it creates the target, wherever that is.
            std::error_code linkError = {};
            const std::filesystem::path nativeFull = core::native_path(full);
            const std::filesystem::file_status linkStatus = std::filesystem::symlink_status(nativeFull, linkError);
            const bool isLink = !linkError && std::filesystem::is_symlink(linkStatus);
            if (isLink && !std::filesystem::exists(nativeFull, linkError)) {
                return invalid_args(std::format("'{}' is a link to a missing file", text));
            }
            // canonical_path resolves links in the existing part of both paths and answers the on-disk
            // spelling, so a drive letter or directory written in another case still compares equal, and the
            // containment test runs on whole components rather than on a byte prefix.
            std::error_code error = {};
            const std::filesystem::path canonicalRoot = core::canonical_path(root, error);
            if (error) {
                return io_error(std::format("cannot resolve '{}': {}", root.generic_string(), error.message()));
            }
            const std::filesystem::path canonicalFull = core::canonical_path(full, error);
            if (error) {
                return invalid_args(std::format("'{}' is not a usable path: {}", text, error.message()));
            }
            const std::filesystem::path relative = canonicalFull.lexically_relative(canonicalRoot);
            if (relative.empty() || relative == "." || relative.is_absolute() || *relative.begin() == "..") {
                return invalid_args(std::format("'{}' is outside the project's scripts directory", text));
            }
            // The top-level bin/ and obj/ hold MSBuild's output: the compile glob and script.list skip them, so a
            // source written there would never build or show.
            const std::filesystem::path first = *relative.begin();
            if (std::distance(relative.begin(), relative.end()) > 1 && (first == "bin" || first == "obj")) {
                return invalid_args(std::format(
                  "'{}' is inside MSBuild's output directory (scripts/bin or scripts/obj)",
                  text
                ));
            }
            // Lower case only on purpose: script.list and MSBuild's **/*.cs glob (on Linux) match it exactly.
            if (relative.extension() != ".cs") {
                return invalid_args("scripts are .cs files (lower-case extension)");
            }
            return root.lexically_normal() / relative;
        }

        std::string relative_script_path(const std::filesystem::path &root, const std::filesystem::path &file) {
            return file.lexically_relative(root.lexically_normal()).generic_string();
        }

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
        /// Replaces the file at 'file' with 'text' in one step (code sweep B3-ATOMIC-SAVE-C): the text goes into a
        /// temporary beside the file that is flushed to the device and then renamed over it
        /// (core::vfs::write_native_file_atomic), so a write that fails part way, on a full disk say, leaves the old
        /// source whole instead of a truncated one. Missing parent folders are created. 'file' is a native path
        /// whose rules are its caller's alone: script_file's for script.write, a C# identifier plus ".cs" for
        /// script.create, the fixed name Game.csproj for ensure_csproj. It is not normalised again and no
        /// portable-name rule is applied. Replacing is not writing through. POSIX: the file's folder must be
        /// writable (a writable file in a write-protected folder is not saved), and the new file has mode 0666 less
        /// the umask; a read-only file (no write bit for anyone) is not replaced, and otherwise the old file's mode,
        /// access control lists, extended attributes and hard links are not kept; a symbolic link at the path
        /// (script.create's and Game.csproj's paths are not resolved first; a dangling one passes their exists() test)
        /// is replaced by a regular file. Windows: a file with the read-only attribute, or one another program holds
        /// open without sharing deletion, is not replaced; the new file takes the folder's access control list. Every
        /// failure, a directory at the path included, is IO_ERROR naming the file. Should the temporary survive a
        /// failed replace, it stays beside the file as "<name>.tmp-<uuid>", which script.list and the project's **/*.cs
        /// compile glob ignore.
        /// </summary>
        core::result<void> write_text(const std::filesystem::path &file, std::string_view text) {
            const core::result<void> written =
              core::vfs::write_native_file_atomic(file, std::as_bytes(std::span(text)));
            if (!written.has_value()) {
                return io_error(std::format(
                  "cannot write '{}': {}",
                  file.generic_string(),
                  written.get_error().message()
                ));
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Writes the project file when missing; true when this call created it. The text is the game template
        /// managed/Conjure.Templates/Game/Game.csproj, byte for byte: engine/src/editor/CMakeLists.txt embeds that
        /// file as detail::GAME_PROJECT_TEMPLATE at configure time, so nothing is read at run time. It is written
        /// through write_text, so a failed write leaves no partial Game.csproj that the next call would keep. The
        /// callers write their script after this call through write_script, which removes a Game.csproj this call
        /// created when that write fails.
        /// </summary>
        core::result<bool> ensure_csproj(command_invocation &invocation, const std::filesystem::path &root) {
            const std::filesystem::path project = root / std::filesystem::path(PROJECT_FILE_NAME);
            const auto existing = core::vfs::native_kind_of(project);
            if (existing.has_value()) {
                return false;
            }
            tell_history(invocation, true);     // for the two failures below
            if (existing.get_error().generic_code() != core::error_code::NOT_FOUND) {
                return io_error(std::format("cannot check '{}': {}", project.generic_string(),
                  existing.get_error().message()));
            }
            CONJURE_TRY(write_text(project, detail::GAME_PROJECT_TEMPLATE));
            return true;
        }

        /// <summary>
        /// History can take back a generated project only while it still holds the template. The game maker
        /// may have added references since the script was created, or put a link at the same path.
        /// </summary>
        bool remove_generated_project(const std::filesystem::path &project) {
            const auto kind = core::vfs::native_kind_of(project);
            if (!kind.has_value() && kind.get_error().generic_code() == core::error_code::NOT_FOUND) {
                return false;
            }
            std::error_code error = {};
            if (kind.has_value() && kind.value() == core::vfs::native_entry_kind::REGULAR_FILE &&
              std::filesystem::file_size(core::native_path(project), error) == detail::GAME_PROJECT_TEMPLATE.size() &&
              !error) {
                const auto text = read_text(project);
                if (text.has_value() && text.value() == detail::GAME_PROJECT_TEMPLATE) {
                    return std::filesystem::remove(core::native_path(project), error);
                }
            }
            CONJURE_LOG_WARN(LOG_EDITOR, "Kept '{}': could not verify the template.", project.generic_string());
            return false;
        }

        /// <summary>
        /// Writes a script through write_text after ensure_csproj ran for the same command. When the write fails and
        /// 'createdProject' is true, the Game.csproj that ensure_csproj created is removed again (code sweep
        /// B3-ATOMIC-SAVE-C): the refused command records no undo entry, and a project file left behind would make
        /// the next script.write see it as the user's, so the undo of that write would keep it. Folders write_text or
        /// ensure_csproj created stay, as they do after an undo. A removal that fails too is told to history alone; the
        /// write's error is returned.
        /// </summary>
        core::result<void> write_script(
          command_invocation &invocation,
          const std::filesystem::path &root,
          const std::filesystem::path &file,
          std::string_view text,
          bool createdProject
        ) {
            core::result<void> written = write_text(file, text);
            if (!written.has_value()) {
                tell_history(
                  invocation,
                  !createdProject || remove_generated_project(root / std::filesystem::path(PROJECT_FILE_NAME))
                );
            }
            return written;
        }

        /// <summary>
        /// Every .cs source under the scripts root, unsorted. The top-level bin/ and obj/ directories hold
        /// MSBuild's output (generated AssemblyInfo and the like), which the project file leaves out of its
        /// compile glob too, so they are not scripts. IO_ERROR when a directory cannot be listed: a partial list
        /// would hide scripts and could let script.delete remove the project file.
        /// </summary>
        core::result<std::vector<std::filesystem::path>> script_sources(const std::filesystem::path &root) {
            std::vector<std::filesystem::path> files = {};
            std::error_code error = {};
            if (!std::filesystem::is_directory(core::native_path(root), error)) {
                return files;
            }
            const std::filesystem::path walkRoot = core::native_walk_root(root);
            std::filesystem::recursive_directory_iterator iterator(walkRoot, error);
            const std::filesystem::recursive_directory_iterator end = {};
            while (!error && iterator != end) {
                const std::filesystem::directory_entry &entry = *iterator;
                std::error_code ignored = {};
                if (entry.is_directory(ignored)) {
                    const std::filesystem::path name = entry.path().filename();
                    if (iterator.depth() == 0 && (name == "bin" || name == "obj")) {
                        iterator.disable_recursion_pending();
                    }
                } else if (entry.is_regular_file(ignored) && entry.path().extension() == ".cs") {
                    files.push_back(root / entry.path().lexically_relative(walkRoot));
                }
                iterator.increment(error);
            }
            if (error) {
                return io_error(std::format("cannot list '{}': {}", root.generic_string(), error.message()));
            }
            return files;
        }

        /// <summary>
        /// True when no script source (script_sources) is left under the scripts root; false when the scan
        /// fails, so the project file is kept.
        /// </summary>
        bool scripts_root_empty(const std::filesystem::path &root) {
            const core::result<std::vector<std::filesystem::path>> sources = script_sources(root);
            return sources.has_value() && sources.value().empty();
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

        /// <summary>
        /// The identifier that follows a keyword in C# source ("namespace Game;" -> "Game", "class Mover :" ->
        /// "Mover"); "" when the keyword is absent. Dotted namespaces are kept whole.
        /// </summary>
        std::string identifier_after(std::string_view source, std::string_view keyword) {
            usize search = 0;
            while (search < source.size()) {
                const usize found = source.find(keyword, search);
                if (found == std::string_view::npos) {
                    return "";
                }
                search = found + keyword.size();
                // A whole word: not "subclass " or "namespaces".
                const bool wordStart = found == 0 || !core::str::is_alnum(source[found - 1]);
                if (!wordStart || search >= source.size() || !core::str::is_space(source[search])) {
                    continue;
                }
                usize begin = search;
                while (begin < source.size() && core::str::is_space(source[begin])) {
                    ++begin;
                }
                usize end = begin;
                while (
                  end < source.size() && (core::str::is_alnum(source[end]) || source[end] == '_' || source[end] == '.')
                ) {
                    ++end;
                }
                if (end > begin) {
                    return std::string(source.substr(begin, end - begin));
                }
            }
            return "";
        }

        /// <summary>
        /// The source without its // and /* */ comments, so a keyword mentioned in prose is not a declaration.
        /// </summary>
        std::string strip_comments(std::string_view source) {
            std::string out = {};
            out.reserve(source.size());
            usize index = 0;
            while (index < source.size()) {
                if (source.compare(index, 2, "//") == 0) {
                    const usize end = source.find('\n', index);
                    index = end == std::string_view::npos ? source.size() : end;
                    continue;
                }
                if (source.compare(index, 2, "/*") == 0) {
                    const usize end = source.find("*/", index + 2);
                    index = end == std::string_view::npos ? source.size() : end + 2;
                    out.push_back(' ');
                    continue;
                }
                out.push_back(source[index]);
                ++index;
            }
            return out;
        }

        /// <summary>
        /// The full class name a script file declares (namespace.Class), from its text; the file stem in the
        /// Game namespace when the source does not say.
        /// </summary>
        std::string declared_class_name(const std::filesystem::path &file) {
            const core::result<std::string> source = read_text(file);
            std::string className = file.stem().generic_string();
            std::string ns = "Game";
            if (source.has_value()) {
                const std::string code = strip_comments(source.value());
                const std::string declaredClass = identifier_after(code, "class");
                const std::string declaredNamespace = identifier_after(code, "namespace");
                if (!declaredClass.empty()) {
                    className = declaredClass;
                }
                if (!declaredNamespace.empty()) {
                    ns = declaredNamespace;
                }
            }
            return std::format("{}.{}", ns, className);
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        /// <summary>
        /// The managed SDK directory dotnet builds the scripts against: the one the engine's script host uses,
        /// absolute. It used to fall back to the relative "managed", which MSBuild resolves against
        /// <project>/scripts, where no SDK is, so every build in a shipped editor failed (code sweep F084).
        /// </summary>
        std::filesystem::path managed_directory(editor_context &context) {
            const engine::application *app = context.engine_context().app;
            return app != nullptr ? app->managed_directory() : std::filesystem::path();
        }
#endif

        core::json::document script_fields_json(editor_context &context, std::string_view className) {
            core::json::document fields = core::json::document::array();
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            scripting::script_runtime *runtime = context.scripting();
            if (runtime != nullptr) {
                const scripting::script_class_info *info = runtime->classes().find(className);
                if (info != nullptr) {
                    for (const scripting::script_field_info &field : info->fields) {
                        fields.push_back(core::json::object({
                          {"name", std::string_view(field.name)},
                          {"kind", scripting::to_string(field.kind)},
                          {"default", field.defaultValue},
                        }));
                    }
                }
            }
#else
            (void) context;
            (void) className;
#endif
            return fields;
        }

        core::result<command_outcome> script_create(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::string_view name, require_string(invocation.args, "name"));
            if (!core::str::is_valid_identifier(name)) {
                return invalid_args("args.name: expected a C# class name (letters, digits, underscores)");
            }
            const std::string_view templateName = string_or(invocation.args, "template", "Behaviour");
            const std::string_view ns = string_or(invocation.args, "namespace", "Game");
            if (!core::str::is_valid_identifier(ns)) {
                return invalid_args("args.namespace: expected a C# identifier");
            }
            // The templates are managed/Conjure.Templates/Scripts/<template>.cs.template, byte for byte, embedded at
            // configure time by engine/src/editor/CMakeLists.txt (code sweep B3-DL3-SCRIPT-TEMPLATE-B).
            std::string_view source = detail::BEHAVIOUR_SCRIPT_TEMPLATE;
            if (templateName == "Empty") {
                source = detail::EMPTY_SCRIPT_TEMPLATE;
            } else if (templateName != "Behaviour") {
                return invalid_args("args.template: expected \"Behaviour\" or \"Empty\"");
            }
            CONJURE_TRY_ASSIGN(const std::filesystem::path root, scripts_root(context));
            const std::filesystem::path file = root / std::filesystem::path(std::string(name) + ".cs");
            std::error_code ignored = {};
            if (std::filesystem::exists(core::native_path(file), ignored)) {
                return invalid_args(std::format("'{}' already exists", relative_script_path(root, file)));
            }
            std::string text = core::str::replace_all(source, "{NAMESPACE}", ns);
            text = core::str::replace_all(text, "{NAME}", name);
            CONJURE_TRY_ASSIGN(const bool createdProject, ensure_csproj(invocation, root));
            CONJURE_TRY(write_script(invocation, root, file, text, createdProject));
            const std::string relative = relative_script_path(root, file);
            command_outcome outcome = {};
            outcome.label = std::format("Create script '{}'", name);
            outcome.result = core::json::object({
              {"path", relative},
              {"className", std::format("{}.{}", ns, name)},
              {"project", relative_script_path(root, root / std::filesystem::path(PROJECT_FILE_NAME))},
            });
            outcome.inverse = delete_inverse(relative, createdProject);
            guard_native_file(*outcome.inverse, file, text);
            return outcome;
        }

        core::result<command_outcome> script_read(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(const std::filesystem::path file, script_file(invocation.context, pathText));
            CONJURE_TRY_ASSIGN(const std::string source, read_text(file));
            CONJURE_TRY_ASSIGN(const std::filesystem::path root, scripts_root(invocation.context));
            command_outcome outcome = {};
            outcome.result = core::json::object({{"path", relative_script_path(root, file)}, {"source", source}});
            return outcome;
        }

        core::result<command_outcome> script_write(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(const std::string_view source, require_string(invocation.args, "source"));
            CONJURE_TRY_ASSIGN(const std::filesystem::path file, script_file(invocation.context, pathText));
            CONJURE_TRY_ASSIGN(const std::filesystem::path root, scripts_root(invocation.context));
            const std::string relative = relative_script_path(root, file);
            std::error_code ignored = {};
            const bool existed = std::filesystem::exists(core::native_path(file), ignored);
            std::string previous = "";
            if (existed) {
                core::result<std::string> text = read_text(file);
                if (!text.has_value()) {
                    tell_history(invocation, true);
                    return core::error(text.get_error());
                }
                previous = std::move(text).value();
            }
            CONJURE_TRY_ASSIGN(const bool createdProject, ensure_csproj(invocation, root));
            CONJURE_TRY(write_script(invocation, root, file, source, createdProject));
            command_outcome outcome = {};
            outcome.label = std::format("Write '{}'", relative);
            outcome.result = core::json::object({{"path", relative}, {"bytes", source.size()}, {"created", !existed}});
            if (existed) {
                outcome.inverse = command_inverse{"script.write", core::json::object({
                  {"path", relative},
                  {"source", previous},
                })};
                guard_native_file(*outcome.inverse, file, source, previous);
            } else {
                outcome.inverse = delete_inverse(relative, createdProject);
                guard_native_file(*outcome.inverse, file, source);
            }
            // A link in the caller's path may point elsewhere by redo. Use the file the guard checked.
            if (relative != pathText) {
                outcome.replay = command_request{"script.write", core::json::object({
                  {"path", relative},
                  {"source", source},
                })};
            }
            return outcome;
        }

        core::result<command_outcome> script_delete(command_invocation &invocation) {
            CONJURE_TRY_ASSIGN(const std::string_view pathText, require_string(invocation.args, "path"));
            CONJURE_TRY_ASSIGN(const std::filesystem::path file, script_file(invocation.context, pathText));
            CONJURE_TRY_ASSIGN(const std::filesystem::path root, scripts_root(invocation.context));
            const core::result<std::string> text = read_text(file);
            std::error_code error = {};
            if (!text.has_value() || !std::filesystem::remove(core::native_path(file), error)) {
                tell_history(invocation, true);
                return text.has_value() ? io_error(std::format("cannot delete '{}'", file.generic_string())) :
                  core::error(text.get_error());
            }
            const std::string &previous = text.value();
            const std::string relative = relative_script_path(root, file);
            // args.project: the undo of the command that created the project file removes it again, provided it
            // was the last source (script.write recreates it from the template on redo).
            bool projectRemoved = false;
            if (bool_or(invocation.args, "project", false) && scripts_root_empty(root)) {
                const std::filesystem::path project = root / std::filesystem::path(PROJECT_FILE_NAME);
                projectRemoved = invocation.takingBack ? remove_generated_project(project) :
                  std::filesystem::remove(core::native_path(project), error);
            }
            command_outcome outcome = {};
            outcome.label = std::format("Delete '{}'", relative);
            outcome.result = core::json::object({{"path", relative}, {"projectRemoved", projectRemoved}});
            outcome.inverse = command_inverse{"script.write", core::json::object({
              {"path", relative},
              {"source", previous},
            })};
            guard_native_file(*outcome.inverse, file, previous, std::nullopt, true);
            outcome.replay = command_request{"script.delete", core::json::object({
              {"path", relative},
              {"project", projectRemoved},
            })};
            return outcome;
        }

        core::result<command_outcome> script_list(command_invocation &invocation) {
            editor_context &context = invocation.context;
            CONJURE_TRY_ASSIGN(const std::filesystem::path root, scripts_root(context));
            core::json::document scripts = core::json::document::array();
            CONJURE_TRY_ASSIGN(std::vector<std::filesystem::path> files, script_sources(root));
            std::sort(files.begin(), files.end());
            for (const std::filesystem::path &file : files) {
                // The namespace and class come from the source: script.create accepts any namespace.
                const std::string className = declared_class_name(file);
                scripts.push_back(core::json::object({
                  {"className", className},
                  {"path", relative_script_path(root, file)},
                  {"fields", script_fields_json(context, className)},
                }));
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
              {"project", (root / std::filesystem::path(PROJECT_FILE_NAME)).generic_string()},
            });
            return outcome;
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // How long script.compile waits for `dotnet --version` after a build that failed the way a missing SDK fails.
        constexpr f64 SDK_PROBE_TIMEOUT_SECONDS = 30.0;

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
        /// What script.compile adds to a build that failed without naming an error when the path of 'projectFile' is
        /// past the classic limit: MSBuild keeps that limit unless long paths are turned on in Windows, and says so
        /// only in output that is no diagnostic. Empty for a shorter path and on Linux and macOS.
        /// </summary>
        [[nodiscard]] std::string long_project_file_message(const std::filesystem::path &projectFile) {
            constexpr usize LONGEST_PATH = 259;    // MAX_PATH without the terminator
            const usize length = projectFile.native().size();
            if (CONJURE_PLATFORM_WINDOWS == 0 || length <= LONGEST_PATH) {
                return {};
            }
            return std::format(
              ". The path of scripts/Game.csproj is {} characters long. Unless long paths are turned on in Windows, "
              "dotnet builds no project file whose path is longer than {}. Move the project to a shorter path.",
              length,
              LONGEST_PATH
            );
        }

        /// <summary>
        /// Owns the build runner until the report arrived on the main thread, then answers the reply. A build that
        /// failed the way one without a usable SDK fails (suggests_missing_sdk) first asks dotnet for its SDK on a
        /// dedicated thread (find_dotnet_sdk), so the main thread never waits for dotnet and no worker is held by it.
        /// The probe runs where the build ran (the scripts root, build_request::workingDirectory), so both read the
        /// same global.json and name the same SDK; a probe run elsewhere could find a usable SDK the build could not
        /// use. The busy token it holds keeps
        /// editor_context::script_compile_pending() true for exactly its lifetime (the runner's destructor waits for
        /// the build and the task's for the probe, so neither outlives the token).
        /// </summary>
        class compile_task final : public frame_task {
            private:
                using probe_slot = std::optional<core::result<std::string>>;

                std::unique_ptr<scripting::managed_build_runner> mRunner = nullptr;
                std::shared_ptr<std::optional<scripting::build_report>> mReport = nullptr;
                std::shared_ptr<void> mBusyToken = nullptr;
                std::string mConfiguration = "";
                std::filesystem::path mWorkingDirectory = {};    // where dotnet build ran, and where the probe runs
                async_reply mReply = {};
                core::jobs::job_system *mJobs = nullptr;    // running: the probe gets a thread; else it runs inline
                std::shared_ptr<probe_slot> mProbe = std::make_shared<probe_slot>();
                std::unique_ptr<core::jobs::dedicated_thread> mProbeThread{};
                bool mProbeStarted = false;
                bool mReleased = false;

            public:
                compile_task(
                  std::unique_ptr<scripting::managed_build_runner> runner,
                  std::shared_ptr<std::optional<scripting::build_report>> report,
                  std::shared_ptr<void> busyToken,
                  std::string configuration,
                  std::filesystem::path workingDirectory,
                  core::jobs::job_system *jobs,
                  async_reply reply
                ) :
                    mRunner(std::move(runner)),
                    mReport(std::move(report)),
                    mBusyToken(std::move(busyToken)),
                    mConfiguration(std::move(configuration)),
                    mWorkingDirectory(std::move(workingDirectory)),
                    mReply(reply),
                    mJobs(jobs) {}

                ~compile_task() override {
                    wait_for_probe();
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
                    const scripting::build_report &report = **mReport;
                    if (report.succeeded) {
                        // script.reload's default assembly is the output of this build.
                        context.set_last_script_configuration(mConfiguration);
                    }
                    if (!mReply.is_valid()) {
                        return true;
                    }
                    const bool ran = report.launch.has_value() ||
                      report.launch.get_error().is(scripting::scripting_error::BUILD_FAILED);
                    // Owner decision OWN-INSTALL: the .NET SDK is an optional download, so a machine without a usable
                    // one is told the version global.json asks for and Microsoft's download page.
                    if (!ran) {
                        mReply.fail(
                          protocol_error_code::NOT_AVAILABLE,
                          engine::missing_dotnet_sdk_message(std::format(
                            "'{}' could not be started ({})",
                            mRunner->dotnet_executable(),
                            report.launch.get_error().message()
                          ))
                        );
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
                            mReply.fail(protocol_error_code::NOT_AVAILABLE, sdk.get_error().message());
                            return true;
                        }
                    }
                    answer(context, report);
                    return true;
                }

                /// <summary>
                /// Waits for the build and the SDK probe while the engine's job system still runs, then fails a
                /// pending reply with CANCELLED; the next tick() reports the task finished.
                /// </summary>
                void release_engine(editor_context &context) override {
                    (void) context;
                    mRunner->wait();
                    wait_for_probe();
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
                    auto work = [probe, dotnet, directory]() {
                        const core::result<std::string> found =
                          engine::find_dotnet_sdk(dotnet, directory, SDK_PROBE_TIMEOUT_SECONDS);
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

                void wait_for_probe() {
                    if (mProbeThread != nullptr) {
                        mProbeThread->join();
                        mProbeThread.reset();
                    }
                }

                /// <summary>
                /// Emits SCRIPT_COMPILED with the build's verdict and answers with it: the result when it succeeded,
                /// COMPILE_FAILED carrying it when it did not.
                /// </summary>
                void answer(editor_context &context, const scripting::build_report &report) {
                    core::json::document diagnostics = core::json::document::array();
                    for (const scripting::build_diagnostic &diagnostic : report.diagnostics) {
                        diagnostics.push_back(core::json::object({
                          {"file", std::string_view(diagnostic.file)},
                          {"line", diagnostic.line},
                          {"column", diagnostic.column},
                          {"severity", diagnostic.isError ? "error" : "warning"},
                          {"code", std::string_view(diagnostic.code)},
                          {"message", std::string_view(diagnostic.message)},
                        }));
                    }
                    core::json::document result = core::json::object({
                      {"succeeded", report.succeeded},
                      {"timedOut", report.timedOut},
                      {"exitCode", report.exitCode},
                      {"diagnostics", diagnostics},
                      {"errors", report.error_count()},
                      {"warnings", report.warning_count()},
                      {"durationMs", report.elapsedSeconds * 1000.0},
                    });
                    context.events().emit(editor_event::SCRIPT_COMPILED, result);
                    if (!report.succeeded) {
                        const bool isUnexplained = report.error_count() == 0 && !report.timedOut;
                        mReply.fail(
                          protocol_error_code::COMPILE_FAILED,
                          std::format(
                            "dotnet build exited with {} ({} error(s)){}",
                            report.exitCode,
                            report.error_count(),
                            isUnexplained
                              ? long_project_file_message(mWorkingDirectory / std::filesystem::path(PROJECT_FILE_NAME))
                              : std::string()
                          ),
                          std::move(result)
                        );
                        return;
                    }
                    mReply.succeed(std::move(result));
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
                return core::make_error(protocol_error_code::BUSY, "a script.compile is still running");
            }
            CONJURE_TRY_ASSIGN(const std::filesystem::path root, scripts_root(context));
            const std::filesystem::path project = root / std::filesystem::path(PROJECT_FILE_NAME);
            std::error_code ignored = {};
            if (!std::filesystem::exists(core::native_path(project), ignored)) {
                return core::make_error(
                  protocol_error_code::PATH_NOT_FOUND,
                  "no scripts/Game.csproj: create a script first"
                );
            }
            std::string tooDeep = engine::deep_build_folder_message(root, "project's scripts folder");
            if (!tooDeep.empty()) {
                return not_available(std::move(tooDeep));
            }
            // A project file written before Conjure.Ui existed gains its reference, without which a script that names
            // Color or catches an engine exception no longer compiles. A file that cannot be updated is built as it
            // is: the build's own errors then say what is missing.
            const core::result<bool> referenced = engine::add_ui_reference_to_game_project(project);
            if (!referenced.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "script.compile could not add the Conjure.Ui reference to scripts/Game.csproj: {}",
                  referenced.get_error().message()
                );
            } else if (referenced.value()) {
                CONJURE_LOG_INFO(
                  LOG_EDITOR,
                  "script.compile added the Conjure.Ui reference to scripts/Game.csproj, which this version of "
                  "Conjure's scripts need"
                );
            }
            std::unique_ptr<scripting::managed_build_runner> runner =
              std::make_unique<scripting::managed_build_runner>(context.engine_context().jobs);
            runner->set_dotnet_executable(context.dotnet_executable());
            scripting::build_request request = {};
            request.projectPath = project;
            request.configuration = std::string(configuration);
            // script.reload loads bin/<configuration>/Game.dll, so the build is told to put it there. Left to
            // MSBuild the folder depends on the environment: a Platform variable, which every Visual Studio
            // developer prompt sets, turns it into bin/<platform>/<configuration>/.
            request.outputDirectory = root / "bin" / std::filesystem::path(std::string(configuration));
            // Without a directory the property is left out and the project's own check names what is missing.
            const std::filesystem::path managed = managed_directory(context);
            if (!managed.empty()) {
                // As UTF-8, which the runner passes on (and escapes for MSBuild): generic_string() would give the
                // ANSI code page on Windows.
                const std::u8string managedText = managed.generic_u8string();
                request.properties.emplace_back(
                  "ConjureManagedDir",
                  std::string(managedText.begin(), managedText.end())
                );
            }
            request.timeoutSeconds = std::max(1.0, context.dispatcher().async_timeout_seconds() * 0.9);
            // In the scripts root, not the editor's current directory: dotnet picks its SDK through the global.json
            // in or above the directory it runs in, and a project's global.json is the one that should decide.
            request.workingDirectory = root;
            using report_slot = std::optional<scripting::build_report>;
            std::shared_ptr<report_slot> report = std::make_shared<report_slot>();
            runner->build(request, [report](const scripting::build_report &finished) {
                *report = finished;
            });
            std::shared_ptr<void> busyToken = std::make_shared<int>(0);
            context.set_script_compile_token(busyToken);
            context.add_frame_task(std::make_unique<compile_task>(
              std::move(runner),
              report,
              std::move(busyToken),
              std::string(configuration),
              request.workingDirectory,
              context.engine_context().jobs,
              invocation.reply
            ));
            return command_outcome{};
#else
            (void) invocation;
            return not_available("script.compile needs the scripting module, which this build lacks");
#endif
        }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        /// <summary>
        /// After script.reload loaded the last build's output by default: one WARN when project.json's
        /// scripting.assembly names another file. The build never writes that file, so the next start (and its
        /// hot reload watch) loads it, not this build (code sweep L-hands-4). Nothing is copied over it: it is the
        /// project's own file, and a CMake build such as feature_test's may own it.
        /// </summary>
        void warn_if_build_is_not_the_configured_assembly(
          const editor_context &context,
          const std::filesystem::path &loaded
        ) {
            const engine::project *project = context.project();
            if (project == nullptr || project->description().scripting.gameAssembly.empty()) {
                return;
            }
            const std::filesystem::path configured =
              project_relative_path(context, project->description().scripting.gameAssembly);
            std::error_code ignored = {};
            if (configured.lexically_normal() == loaded.lexically_normal() ||
                std::filesystem::equivalent(core::native_path(configured), core::native_path(loaded), ignored)) {
                return;
            }
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "script.reload loaded the last build's output '{}', but project.json's scripting.assembly names '{}', "
              "which script.compile does not write: the next start loads that file, not this build",
              loaded.generic_string(),
              configured.generic_string()
            );
        }
#endif

        core::result<command_outcome> script_reload(command_invocation &invocation) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            editor_context &context = invocation.context;
            scripting::script_runtime *runtime = context.scripting();
            if (runtime == nullptr) {
                return not_available("the scripting runtime is not running");
            }
            // An explicit assembly wins. Otherwise a script.compile that succeeded makes its output the default
            // (code sweep L-hands-4): the loaded assembly is the one project.json named at startup, which the build
            // does not write when scripting.assembly names another file. Before any build, the loaded assembly is
            // reloaded, and the Debug output is the default only when none is loaded.
            const bool buildDefault = !invocation.args.contains("assembly") && context.script_build_succeeded();
            std::filesystem::path assembly = buildDefault ? std::filesystem::path() : runtime->assembly_path();
            if (invocation.args.contains("assembly")) {
                assembly = project_relative_path(context, string_or(invocation.args, "assembly", ""));
            }
            if (assembly.empty()) {
                // The output of the last successful script.compile (bin/<configuration>/Game.dll).
                CONJURE_TRY_ASSIGN(const std::filesystem::path root, scripts_root(context));
                assembly = root / "bin" / std::filesystem::path(context.last_script_configuration()) / "Game.dll";
            }
            std::error_code probe = {};
            if (!std::filesystem::is_regular_file(core::native_path(assembly), probe)) {
                // Nothing there is a build that never ran; something there that is not a file (a directory named
                // like the assembly) is IO_ERROR as in every other command (D20).
                core::error unusable = unusable_path(assembly, "not a regular file");
                if (unusable.is(protocol_error_code::PATH_NOT_FOUND)) {
                    return core::make_error(
                      protocol_error_code::PATH_NOT_FOUND,
                      std::format("no game assembly at '{}': run script.compile first", assembly.generic_string())
                    );
                }
                return unusable;
            }
            const core::result<void> reloaded = runtime->is_assembly_loaded()
              ? runtime->reload_game_assembly(assembly)
              : runtime->load_game_assembly(assembly);
            if (!reloaded.has_value()) {
                // The file exists, so the build did its part: the runtime could not load what it produced.
                return core::make_error(protocol_error_code::IO_ERROR, reloaded.get_error().message());
            }
            if (buildDefault) {
                warn_if_build_is_not_the_configured_assembly(context, assembly);
            }
            const scripting::script_runtime_stats stats = runtime->stats();
            core::json::document result = core::json::object({
              {"assembly", assembly.generic_string()},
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
            if (runtime == nullptr) {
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
#endif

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
            const bool hadComponent = scene.world().has_raw(entity, scriptId);
            core::json::document previous = core::json::document::object();
            if (hadComponent) {
                CONJURE_TRY_ASSIGN(previous, access::read_component(scene, entity, scriptId));
            }
            CONJURE_TRY_ASSIGN(const attach_fields attached, attach_fields_of(invocation, invocation.args["fields"]));
            const scripting::script_entry_id entry = runtime->add_script(
              entity,
              scripting::script_name_hash(className),
              attached.fields.root(),
              attached.entityFields
            );
            if (!entry.is_valid()) {
                return invalid_args("the script could not be attached (dead entity or MAX_SCRIPTS_PER_ENTITY reached)");
            }
            CONJURE_TRY_ASSIGN(const std::string guid, guid_string(scene, entity));
            CONJURE_TRY_ASSIGN(const core::json::document scripts, access::read_component(scene, entity, scriptId));
            command_outcome outcome = {};
            outcome.label = std::format("Attach {}", className);
            outcome.result = core::json::object({
              {"guid", guid},
              {"className", className},
              {"entryIndex", entry.entryIndex},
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

    void register_script_commands(command_registry &registry) {
        const std::string entityRef = std::string(ENTITY_REF_SCHEMA);
        add_command(
          registry,
          make_command(
            "script.create",
            "Creates <project>/scripts/<Name>.cs from a template (Behaviour or Empty) and the Game.csproj when "
            "missing.",
            R"({"type":"object","properties":{"name":{"type":"string"},"template":{"type":"string",)"
            R"("enum":["Behaviour","Empty"]},)"
            R"("namespace":{"type":"string"}},"required":["name"]})",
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
            "Reads a script source (path relative to <project>/scripts).",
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
            "Writes a script source inside <project>/scripts (creating it when new).",
            R"({"type":"object","properties":{"path":{"type":"string"},"source":{"type":"string"}},"required":["path",)"
            R"("source"]})",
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
            "Deletes a script source (undo writes it back); project=true also removes the project file when no source "
            "is left.",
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
            "The script sources of the project (className as namespace.Class read from the source, with the "
            "runtime's reflected fields) and the classes the runtime knows.",
            R"({"type":"object"})",
            R"({"type":"object","properties":{"scripts":{"type":"array"},"loadedClasses":{"type":"array"},)"
            R"("project":{"type":"string"}}})",
            command_flags::REQUIRES_PROJECT | command_flags::READ_ONLY,
            &script_list
          )
        );
        add_command(
          registry,
          make_command(
            "script.compile",
            "Runs dotnet build on <project>/scripts/Game.csproj and answers with the diagnostics. A Game.csproj that "
            "references Conjure.Managed but not Conjure.Ui (one written before Conjure.Ui existed) gains the "
            "Conjure.Ui reference first; that edit is not an undo entry. Without a usable .NET SDK it answers "
            "NOT_AVAILABLE naming the version global.json asks for and Microsoft's download page.",
            R"({"type":"object","properties":{"configuration":{"type":"string"}}})",
            R"({"type":"object","properties":{"succeeded":{"type":"boolean"},"diagnostics":{"type":"array"},)"
            R"("durationMs":{"type":"number"}}})",
            command_flags::ASYNC | command_flags::REQUIRES_PROJECT,
            &script_compile
          )
        );
        add_command(
          registry,
          make_command(
            "script.reload",
            "Reloads the game assembly (hot reload) through the script runtime; a relative assembly path is "
            "relative to the project root. Without one it loads the output of the last script.compile that succeeded "
            "(scripts/bin/<configuration>/Game.dll); before any such build it reloads the assembly already loaded, "
            "or the Debug output when none is.",
            R"({"type":"object","properties":{"assembly":{"type":"string"}}})",
            R"({"type":"object","properties":{"assembly":{"type":"string"},"reloadCount":{"type":"integer"},)"
            R"("classes":{"type":"integer"}}})",
            command_flags::REQUIRES_PROJECT,
            &script_reload
          )
        );
        add_command(
          registry,
          make_command(
            "script.gc",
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
            "script.attach",
            "Attaches a script class to an entity with optional initial fields (sugar over the script component). "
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
