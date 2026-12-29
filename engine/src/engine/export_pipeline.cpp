#include "conjure/engine/export.h"

#include "engine/export_commands.h"
#include "engine/export_font_use.h"
#include "engine/export_folder.h"
#include "engine/export_script_assets.h"
#include "engine/export_startup.h"
#include "engine/game_icon.h"
#include "engine/runtime_components.h"

#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/log_category.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_cooker.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/assets_error.h"
#include "conjure/assets/cooked_blob.h"
#include "conjure/core/assert.h"
#include "conjure/core/clock.h"
#include "conjure/core/dynamic_library.h"
#include "conjure/core/error.h"
#include "conjure/core/executable_path.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/jobs/dedicated_thread.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/modules/module_abi.h"
#include "conjure/modules/module_error.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_manifest.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"
#include "conjure/scripting/native_api_hash.h"
#include "conjure/scripting/script_assets.h"
#include "conjure/text/font_document.h"
#include "conjure/ui/register.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/render_settings.h"
#endif
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <format>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::engine;

namespace {

    constexpr std::string_view COOKED_DIRECTORY = "cooked";
    constexpr std::string_view PROGRAM_RECEIPT = "cooked/program.json";
    constexpr std::string_view MANAGED_DIRECTORY = "managed";
    constexpr std::string_view MODULES_DIRECTORY = "modules";
    constexpr std::string_view SHADERS_DIRECTORY = "shaders";
    constexpr std::string_view SHADER_INDEX_NAME = "index.json";
    constexpr std::string_view NETHOST_FILE_NAME = "nethost.dll";
    // The folders steps 2, 3, 4 and 5 write, which an export owns in the chosen folder (code sweep F461).
    constexpr std::array<std::string_view, 4> EXPORT_OWNED_FOLDERS = {
        COOKED_DIRECTORY,
        MANAGED_DIRECTORY,
        MODULES_DIRECTORY,
        SHADERS_DIRECTORY,
    };

    // The Visual C++ runtime libraries an MSVC build of the runtime imports: vcruntime140*.dll and msvcp140*.dll.
    // A Windows Distribution build places the toolchain's redistributable copies next to conjure_runtime
    // (runtime/CMakeLists.txt) and step 5 ships them with the game (06 3.6, code sweep F790).
    constexpr std::array<std::string_view, 2> MSVC_RUNTIME_PREFIXES = {"vcruntime140", "msvcp140"};
    constexpr std::string_view MSVC_RUNTIME_EXTENSION = ".dll";
    // The debug runtime carries the same two prefixes and a 'd' that either follows the "140" (vcruntime140d.dll,
    // msvcp140d_atomic_wait.dll) or ends the name (vcruntime140_1d.dll, msvcp140_2d.dll, vcruntime140_threadsd.dll).
    // Microsoft does not allow it to be redistributed, so step 5 leaves it behind and says so (06 D14).
    constexpr char MSVC_DEBUG_RUNTIME_MARK = 'd';

    // The manifest of a prebuilt SDK (export_pipeline::MANAGED_SDK_MANIFEST_NAME, owner decision OWN-INSTALL) as the
    // build target conjure_managed_sdk_export writes it (managed/CMakeLists.txt): the schema, the kind and the host
    // mode it describes. A self-contained prebuilt SDK would carry the .NET runtime of one platform; none is built.
    constexpr i64 MANAGED_SDK_MANIFEST_SCHEMA = 1;
    constexpr std::string_view MANAGED_SDK_KIND = "conjure_managed_sdk_export";
    constexpr std::string_view MANAGED_SDK_HOST_MODE = "framework_dependent";
    // What the .NET host needs in a managed directory (the anchors of scripting::validate_managed_directory), and
    // Conjure.Ui.dll, which Conjure.Managed references.
    constexpr std::array<std::string_view, 4> MANAGED_SDK_FILES = {
        "Conjure.Bootstrap.dll",
        "Conjure.Bootstrap.runtimeconfig.json",
        "Conjure.Managed.dll",
        "Conjure.Ui.dll",
    };
    constexpr std::string_view DEBUG_SYMBOLS_EXTENSION = ".pdb";
    // How long step 3 waits for `dotnet --version` (find_dotnet_sdk) at most; a smaller process timeout wins.
    constexpr f64 DOTNET_PROBE_TIMEOUT_SECONDS = 120.0;

    // The longest path of a program that Windows starts, measured with conjure_runtime.exe on Windows 11: one of 252
    // characters ends with STATUS_NAME_TOO_LONG before main, whether or not long paths are turned on in Windows.
    constexpr usize LONGEST_PROGRAM_PATH = 251;

    [[nodiscard]] core::error export_error(std::string_view step, std::string_view detail) {
        return core::make_error(engine_error::EXPORT_FAILED, std::format("export step '{}' failed: {}", step, detail));
    }

    [[nodiscard]] core::error export_error(std::string_view step, const core::error &cause) {
        return export_error(step, cause.to_string());
    }

    [[nodiscard]] std::string trim_output(std::string text) {
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
            text.pop_back();
        }
        if (text.size() > 2000) {
            usize start = text.size() - 2000;
            while (start < text.size() && (static_cast<u8>(text[start]) & 0xC0u) == 0x80u) {
                ++start;        // the cut would leave the end of a character
            }
            text.erase(0, start);
        }
        return text;
    }

    void log_line(const export_settings &settings, core::log_level level, std::string_view line) {
        if (settings.hiddenLine && !core::log::is_enabled(LOG_ENGINE, level)) {
            settings.hiddenLine(level, line);
            return;
        }
        CONJURE_LOG(LOG_ENGINE, level, "export: {}", line);
    }

    /// <summary>
    /// A tool a step started (start_tool) and has not seen the end of yet (poll_tool). Destroying it kills the tool
    /// and waits for it and for whatever holds its output; the other processes the tool started are told to end and
    /// are not waited for.
    /// </summary>
    struct tool_run {
        core::process process = {};
        core::stopwatch started = {};
        std::string step = {};
        std::string executable = {};
        f64 timeoutSeconds = 0.0;
        std::string output = {};        // read so far (log_output)
        usize logged = 0;               // the part of 'output' that is in the log
    };

    /// <summary>
    /// Logs the whole lines 'output' has gained, and with 'ended' also a last one without its line break.
    /// </summary>
    void log_output(tool_run &tool, bool ended, const export_settings &settings) {
        while (tool.logged < tool.output.size()) {
            usize end = tool.output.find('\n', tool.logged);
            if (end == std::string::npos) {
                if (!ended) {
                    return;
                }
                end = tool.output.size();
            }
            std::string line = tool.output.substr(tool.logged, end - tool.logged);
            if (!core::str::is_valid_utf8(line)) {
                // A tool may write in the system's code page. An error quotes 'output', so it is mended there too.
                line = core::str::replace_all(core::str::from_utf32(core::str::to_utf32(line)), "\xEF\xBF\xBD", "?");
                tool.output.replace(tool.logged, end - tool.logged, line);
                end = tool.logged + line.size();
            }
            if (const auto said = core::str::trim(line); !said.empty()) {
                log_line(settings, core::log_level::INFO, said);
            }
            tool.logged = std::min(end + 1, tool.output.size());
        }
    }

    /// <summary>
    /// Starts a tool for 'step', with 'environment' added to the inherited one and its error output merged into its
    /// output. EXPORT_FAILED naming the step when it cannot be started, with 'missing' as the cause when this computer
    /// does not have it.
    /// </summary>
    [[nodiscard]] core::result<tool_run> start_tool(
      std::string_view step,
      std::string executable,
      std::vector<std::string> arguments,
      const std::filesystem::path &workingDirectory,
      f64 timeoutSeconds,
      std::vector<std::pair<std::string, std::string>> environment,
      std::string_view missing = {}
    ) {
        core::process_desc desc = {};
        desc.executable = std::move(executable);
        desc.arguments = std::move(arguments);
        desc.workingDirectory = workingDirectory;
        desc.timeoutSeconds = timeoutSeconds;
        desc.mergeStderr = true;
        desc.environment = std::move(environment);
        core::result<core::process> started = core::process::start(desc);
        if (!started.has_value()) {
            if (!missing.empty() && started.get_error().is(core::error_code::NOT_FOUND)) {
                return export_error(step, missing);
            }
            return export_error(
              step,
              std::format("'{}' could not be started: {}", desc.executable, started.get_error().to_string())
            );
        }
        return tool_run{
          std::move(started).value(),
          core::stopwatch(),
          std::string(step),
          std::move(desc.executable),
          timeoutSeconds,
          {},
          0
        };
    }

    /// <summary>
    /// Looks at a tool start_tool started. With POLL it returns nothing while the tool runs inside its timeout;
    /// with BLOCK it waits for the tool to end. Then: success for exit code 0, else EXPORT_FAILED naming the step
    /// and carrying the end of the tool's output, or saying that it timed out (the tool and what it started are
    /// killed then). The output goes to the log line by line: with POLL as it comes, with BLOCK once the tool has
    /// ended. A tool that has exited while a process it started keeps its output open is waited for with POLL too,
    /// until the output closes or the timeout passes: dotnet runs with MSBuild's node reuse off for that reason, and a
    /// cmake generator that leaves a server behind is not covered.
    /// </summary>
    [[nodiscard]] std::optional<core::result<void>> poll_tool(
      tool_run &tool,
      export_wait wait,
      const export_settings &settings
    ) {
        // A timeout that is not positive is no limit, as core::process reads it.
        const bool limited = tool.timeoutSeconds > 0.0;
        const bool pastLimit = limited && tool.started.elapsed_seconds() >= tool.timeoutSeconds;
        if (wait == export_wait::POLL) {
            (void) tool.process.read_output(tool.output);
            log_output(tool, false, settings);
            if (tool.process.is_running() && !pastLimit) {
                return std::nullopt;
            }
        }
        // Returns at once for a tool that has exited, unless something the tool started still holds its output open:
        // then it waits until that closes, or until the timeout. Past the timeout it kills the tool and what it
        // started: the limit is enforced inside wait() only.
        const core::result<core::process_result> ended = tool.process.wait();
        if (!ended.has_value()) {
            return export_error(
              tool.step,
              std::format("'{}' could not be waited for: {}", tool.executable, ended.get_error().to_string())
            );
        }
        const core::process_result &result = ended.value();
        tool.output += result.standardOutput;
        log_output(tool, true, settings);
        if (result.timedOut) {
            return export_error(
              tool.step,
              std::format("'{}' timed out after {} s", tool.executable, tool.timeoutSeconds)
            );
        }
        if (result.exitCode != 0) {
            return export_error(
              tool.step,
              std::format(
                "'{}' exited with {}: {}",
                tool.executable,
                result.exitCode,
                trim_output(tool.output)
              )
            );
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// The path with '/' separators as UTF-8, for the log and error messages: generic_string() would give the ANSI
    /// code page on Windows.
    /// </summary>
    [[nodiscard]] std::string display_utf8(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    using export_copy_progress = std::function<bool(u64, u64)>;

    [[nodiscard]] core::status copy_staged(
      std::string_view step,
      const std::filesystem::path &source,
      const std::filesystem::path &destination,
      const export_copy_progress &tell
    ) {
        const auto result = core::vfs::copy_native_file_in_pieces(source, destination, tell);
        if (!result) {
            const auto &reason = result.get_error().message();
            return export_error(step, std::format("copying '{}': {}", display_utf8(source), reason));
        }
        return core::status::success();
    }

    [[nodiscard]] core::result<void> copy_into(
      std::string_view step,
      const std::filesystem::path &source,
      const std::filesystem::path &destination,
      std::vector<std::string> &copied,
      const std::filesystem::path &outputDirectory,
      const export_copy_progress &tell
    ) {
        std::error_code error = {};
        std::filesystem::create_directories(core::native_path(destination.parent_path()), error);
        if (error) {
            return export_error(step, core::system_error_message(error));
        }
        CONJURE_TRY(copy_staged(step, source, destination, tell));
        copied.push_back(display_utf8(destination.lexically_relative(outputDirectory)));
        return core::result<void>::success();
    }

    /// <summary>
    /// True when 'name' reads 'prefix', anything, 'suffix' (both ASCII), with ASCII letters compared without case as
    /// a Windows volume does (matches_ascii_ignoring_case, which reads the native characters of the file name and
    /// never converts them).
    /// </summary>
    [[nodiscard]] bool has_affixes_ignoring_case(
      std::basic_string_view<std::filesystem::path::value_type> name,
      std::string_view prefix,
      std::string_view suffix
    ) {
        if (name.size() < prefix.size() + suffix.size()) {
            return false;
        }
        return matches_ascii_ignoring_case(name.substr(0, prefix.size()), prefix)
          && matches_ascii_ignoring_case(name.substr(name.size() - suffix.size()), suffix);
    }

    /// <summary>
    /// What a file name is to step 5: no Visual C++ runtime library, one that ships with the game, or one of
    /// the debug runtime, which does not.
    /// </summary>
    enum class msvc_library_kind : u8 {
        NONE,
        REDISTRIBUTABLE,
        DEBUG_RUNTIME
    };

    [[nodiscard]] msvc_library_kind msvc_library_kind_of(const std::filesystem::path &fileName) {
        using export_pipeline_native_char = std::filesystem::path::value_type;
        const std::basic_string_view<export_pipeline_native_char> name = fileName.native();
        const auto marksDebug = [](export_pipeline_native_char found) {
            const char upperMark = static_cast<char>(MSVC_DEBUG_RUNTIME_MARK - ('a' - 'A'));
            return found == static_cast<export_pipeline_native_char>(MSVC_DEBUG_RUNTIME_MARK)
              || found == static_cast<export_pipeline_native_char>(upperMark);
        };
        for (const std::string_view prefix : MSVC_RUNTIME_PREFIXES) {
            if (!has_affixes_ignoring_case(name, prefix, MSVC_RUNTIME_EXTENSION)) {
                continue;
            }
            // What stands between the prefix and the extension: "" and "_1" ship, "d" and "_1d" do not.
            const std::basic_string_view<export_pipeline_native_char> variant =
              name.substr(prefix.size(), name.size() - prefix.size() - MSVC_RUNTIME_EXTENSION.size());
            const bool debug = !variant.empty() && (marksDebug(variant.front()) || marksDebug(variant.back()));
            return debug ? msvc_library_kind::DEBUG_RUNTIME : msvc_library_kind::REDISTRIBUTABLE;
        }
        return msvc_library_kind::NONE;
    }

    /// <summary>
    /// True for a runtime that imports the Visual C++ runtime DLLs: one built against Microsoft's C++ standard
    /// library and its DLL runtime (/MD, the default). For every other build, one against the static runtime
    /// among them, a distribution directory without the DLLs is complete.
    /// </summary>
    [[nodiscard]] bool runtime_imports_msvc_libraries() {
#if CONJURE_PLATFORM_WINDOWS && CONJURE_STDLIB_MSVC
        return (modules::ABI_SIGNATURE_RUNTIME_FLAGS & modules::ABI_RUNTIME_DYNAMIC_CRT) != 0;
#else
        return false;
#endif
    }

    /// <summary>
    /// What copy_msvc_runtime_libraries did: how many libraries it copied, and the debug runtime libraries it
    /// left behind, in name order.
    /// </summary>
    struct msvc_runtime_copy {
        usize copiedCount = 0;
        std::vector<std::string> debugLibraries = {};
    };

    /// <summary>
    /// Copies every vcruntime140*.dll and msvcp140*.dll that lies directly in 'source' (subfolders are not
    /// searched, and a folder of such a name is not a library) next to the exported runtime, in name order,
    /// except those of the debug runtime, which must not be redistributed and are returned by name instead. A
    /// distribution directory of another platform holds none, which is no error; one that cannot be listed, or
    /// a library that cannot be copied, is EXPORT_FAILED.
    /// </summary>
    [[nodiscard]] core::result<msvc_runtime_copy> copy_msvc_runtime_libraries(
      std::string_view step,
      const std::filesystem::path &source,
      std::vector<std::string> &copied,
      const std::filesystem::path &outputDirectory,
      const export_copy_progress &tell
    ) {
        std::error_code error = {};
        std::vector<std::filesystem::path> names = {};
        std::vector<std::filesystem::path> debugNames = {};
        // The explicit iterator: the range-for increments with the throwing operator++ (CONVENTIONS 3).
        std::filesystem::directory_iterator walker(core::native_walk_root(source), error);
        const std::filesystem::directory_iterator end = {};
        while (!error && walker != end) {
            std::error_code status = {};
            const std::filesystem::path name = walker->path().filename();
            const msvc_library_kind kind = msvc_library_kind_of(name);
            if (kind != msvc_library_kind::NONE && walker->is_regular_file(status)) {
                if (kind == msvc_library_kind::DEBUG_RUNTIME) {
                    debugNames.push_back(name);
                } else {
                    names.push_back(name);
                }
            }
            walker.increment(error);
        }
        if (error) {
            return export_error(
              step,
              std::format("reading '{}': {}", display_utf8(source), core::system_error_message(error))
            );
        }
        // A directory lists its files in the file system's order; in the byte order of their names the report
        // reads the same everywhere.
        const auto byName = [](const std::filesystem::path &left, const std::filesystem::path &right) {
            return left.native() < right.native();
        };
        std::sort(names.begin(), names.end(), byName);
        std::sort(debugNames.begin(), debugNames.end(), byName);
        for (const std::filesystem::path &name : names) {
            CONJURE_TRY(copy_into(step, source / name, outputDirectory / name, copied, outputDirectory, tell));
        }
        msvc_runtime_copy outcome = {};
        outcome.copiedCount = names.size();
        for (const std::filesystem::path &name : debugNames) {
            outcome.debugLibraries.push_back(display_utf8(name));
        }
        return outcome;
    }

    /// <summary>
    /// The names in one line, separated by ", ".
    /// </summary>
    [[nodiscard]] std::string joined_names(const std::vector<std::string> &names) {
        std::string text = {};
        for (const std::string &name : names) {
            if (!text.empty()) {
                text += ", ";
            }
            text += name;
        }
        return text;
    }

    /// <summary>
    /// Copies the shader indexes (index.json) and the DXIL / SPIR-V blobs under 'source' at any depth (a module's
    /// conjure_add_shaders() may write shaders/&lt;module&gt;/), keeping their relative paths; the build's .d
    /// depfiles and anything else stay behind (06 3.6 step 5).
    /// </summary>
    [[nodiscard]] core::result<void> copy_shader_blobs(
      std::string_view step,
      const std::filesystem::path &source,
      const std::filesystem::path &destination,
      std::vector<std::string> &copied,
      const std::filesystem::path &outputDirectory,
      const export_copy_progress &tell
    ) {
        std::error_code error = {};
        std::filesystem::create_directories(core::native_path(destination), error);
        if (error) {
            return export_error(
              step,
              std::format("creating '{}': {}", display_utf8(destination), core::system_error_message(error))
            );
        }
        // The explicit iterator: the range-for increments with the throwing operator++ (CONVENTIONS 3).
        const std::filesystem::path walkRoot = core::native_walk_root(source);
        std::filesystem::recursive_directory_iterator walker(
          walkRoot,
          std::filesystem::directory_options::none,
          error
        );
        const std::filesystem::recursive_directory_iterator end = {};
        while (!error && walker != end) {
            std::error_code status = {};
            const std::filesystem::path &path = walker->path();
            const std::filesystem::path extension = path.extension();
            const bool shipped = path.filename() == SHADER_INDEX_NAME || extension == ".dxil" || extension == ".spv";
            if (shipped && walker->is_regular_file(status)) {
                const std::filesystem::path relative = path.lexically_relative(walkRoot);
                const std::filesystem::path target = destination / relative;
                std::filesystem::create_directories(core::native_path(target.parent_path()), error);
                if (error) {
                    return export_error(
                      step,
                      std::format(
                        "creating '{}': {}",
                        display_utf8(target.parent_path()),
                        core::system_error_message(error)
                      )
                    );
                }
                CONJURE_TRY(copy_staged(step, source / relative, target, tell));
            }
            walker.increment(error);
        }
        if (error) {
            return export_error(
              step,
              std::format("reading '{}': {}", display_utf8(source), core::system_error_message(error))
            );
        }
        copied.push_back(display_utf8(destination.lexically_relative(outputDirectory)));
        return core::result<void>::success();
    }

    /// <summary>
    /// True when 'directory' or one of its ancestors is the existing folder 'folder'. The file system decides
    /// (std::filesystem::equivalent), so a different spelling or case of the same folder still matches.
    /// </summary>
    [[nodiscard]] bool lies_inside(const std::filesystem::path &directory, const std::filesystem::path &folder) {
        std::error_code ignored = {};
        std::filesystem::path candidate = directory;
        while (true) {
            const bool same = std::filesystem::exists(core::native_path(candidate), ignored)
              && std::filesystem::equivalent(core::native_path(candidate), core::native_path(folder), ignored);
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
    /// The folders of 'directory' that do not exist yet, 'directory' first and its outermost missing ancestor last:
    /// what create_directories is about to create.
    /// </summary>
    [[nodiscard]] std::vector<std::filesystem::path> missing_folders(const std::filesystem::path &directory) {
        std::vector<std::filesystem::path> missing = {};
        std::error_code ignored = {};
        std::filesystem::path candidate = directory;
        while (!candidate.empty() && !std::filesystem::exists(core::native_path(candidate), ignored)) {
            missing.push_back(candidate);
            if (!candidate.has_relative_path()) {
                break;
            }
            candidate = candidate.parent_path();
        }
        return missing;
    }

    /// <summary>
    /// Removes again the folders missing_folders() listed, innermost first, for an export refused right after it
    /// created them. std::filesystem::remove deletes only an empty folder, so one another program wrote into in the
    /// meantime stays.
    /// </summary>
    void remove_created_folders(std::span<const std::filesystem::path> created) {
        for (const std::filesystem::path &folder : created) {
            std::error_code ignored = {};
            const auto kind = core::vfs::native_kind_of(folder);
            if (kind.has_value() && *kind == core::vfs::native_entry_kind::DIRECTORY) {
                std::filesystem::remove(core::native_path(folder), ignored);
            }
        }
    }

    // Only the staged copy takes the name of the project.
    [[nodiscard]] std::filesystem::path program_name(const project &game) {
        std::string leaf = game_file_stem(game.game_name());
        if (CONJURE_PLATFORM_WINDOWS != 0) {
            leaf += ".exe";
        }
        return std::filesystem::path(std::u8string(leaf.begin(), leaf.end()));
    }

    [[nodiscard]] core::result<std::string> record_program(
      const std::filesystem::path &output,
      const std::string &file
    ) {
        const std::filesystem::path leaf = std::u8string(file.begin(), file.end());
        CONJURE_TRY_ASSIGN(const auto identity, core::runtime_loading::file_identity(output / leaf));
        const auto receipt = core::json::object({{"file", file}, {"identity", identity}});
        CONJURE_TRY(receipt.write_file(output / PROGRAM_RECEIPT, true));
        return identity;
    }

    /// <summary>
    /// What the project.json directly in a folder says the folder is.
    /// </summary>
    enum class folder_use : u8 {
        OTHER,          // no project.json
        UNREADABLE,     // one that is no JSON object: a project's or an exported game's with a mistake in it
        PROJECT,        // a project somebody works on
        EXPORTED_GAME   // "cooked" is true, which step 6 writes and no project has (code sweep F461)
    };

    /// <summary>
    /// What 'folder' is by its project.json. A file that is there and cannot be read is an error: a folder nobody could
    /// look into is not taken for a free one.
    /// </summary>
    [[nodiscard]] core::result<folder_use> use_of_folder(const std::filesystem::path &folder) {
        const std::filesystem::path file = folder / PROJECT_FILE_NAME;
        const core::result<core::vfs::native_entry_kind> kind = core::vfs::native_kind_of(file);
        if (!kind.has_value()) {
            if (kind.get_error().generic_code() == core::error_code::NOT_FOUND) {
                return folder_use::OTHER;
            }
            return kind.get_error();
        }
        std::error_code ignored = {};
        if (!std::filesystem::is_regular_file(core::native_path(file), ignored) && !ignored) {
            return folder_use::OTHER;
        }
        const core::result<core::json::document> parsed = core::json::document::parse_file(file);
        if (!parsed.has_value()) {
            if (parsed.get_error().generic_code() == core::error_code::PARSE_FAILURE) {
                return folder_use::UNREADABLE;
            }
            return parsed.get_error();
        }
        const core::json::value root = parsed.value().root();
        if (!root.is_object()) {
            return folder_use::UNREADABLE;
        }
        const core::json::value cooked = root["cooked"];
        return cooked.is_bool() && cooked.as_bool() ? folder_use::EXPORTED_GAME : folder_use::PROJECT;
    }

    /// <summary>
    /// What 'folder' is, or why an export must not write into it: BAD_ARGUMENTS for a project's folder, whose
    /// project.json the export would replace, and for one whose project.json nobody can tell anything from, and
    /// ALREADY_EXISTS (core) for an exported game unless 'replaces' says that the person agreed. EXPORT_FAILED naming
    /// 'step' when nobody can tell. Asked before step 1, again once step 2 has the folder for itself and again before
    /// the move: another export, or a person, may have put a game there.
    /// </summary>
    [[nodiscard]] core::result<folder_use> check_folder_use(
      std::string_view step,
      const std::filesystem::path &folder,
      bool replaces
    ) {
        // Run the same check under the lock and immediately before publication. Even an unreadable
        // source, a link, or a source beside the previous game's project.json protects this destination.
        const auto entries = core::vfs::list_native_directory(folder);
        if (entries.has_value()) {
            for (const auto &entry : entries.value()) {
                if (core::str::iends_with(display_utf8(entry.path.filename()), PROJECT_EXTENSION)) {
                    return core::make_error(
                      engine_error::BAD_ARGUMENTS,
                      "'{}' belongs to a project. Choose another folder.",
                      display_utf8(entry.path)
                    );
                }
            }
        } else if (!entries.get_error().is(core::error_code::NOT_FOUND)) {
            return export_error(step, entries.get_error());
        }
        const core::result<folder_use> use = use_of_folder(folder);
        if (!use.has_value()) {
            return export_error(step, use.get_error());
        }
        const std::string file = display_utf8(folder / PROJECT_FILE_NAME);
        if (use.value() == folder_use::UNREADABLE) {
            return core::make_error(
              engine_error::BAD_ARGUMENTS,
              std::format("'{}' can't be read as a project. Repair it, or choose another folder.", file)
            );
        }
        if (use.value() == folder_use::PROJECT) {
            return core::make_error(
              engine_error::BAD_ARGUMENTS,
              std::format("'{}' belongs to a project, and the export would replace it. Choose another folder.", file)
            );
        }
        if (use.value() == folder_use::EXPORTED_GAME && !replaces) {
            return core::error(
              core::error_code::ALREADY_EXISTS,
              std::format(
                "'{}' holds an exported game, which this export was not told to replace",
                display_utf8(folder)
              )
            );
        }
        return use;
    }

    /// <summary>
    /// EXPORT_FAILED naming the first of 'names' that is a link in 'folder'. The export would be moved through it, and
    /// where it leads to another drive that fails once all the work is done.
    /// </summary>
    [[nodiscard]] core::result<void> check_no_links(
      const std::filesystem::path &folder,
      std::span<const std::string_view> names
    ) {
        for (const std::string_view name : names) {
            const std::filesystem::path path = folder / name;
            const core::result<core::vfs::native_entry_kind> kind = core::vfs::native_kind_of(path);
            if (kind.has_value() && kind.value() == core::vfs::native_entry_kind::LINK) {
                return export_error(
                  "prepare",
                  std::format(
                    "'{}' is a link to another folder, and the export needs a folder of its own there; remove the "
                    "link, or choose another folder",
                    display_utf8(path)
                  )
                );
            }
        }
        return core::result<void>::success();
    }

    using entry_kind = core::vfs::native_entry_kind;

    [[nodiscard]] core::result<std::optional<entry_kind>> entry_at(const std::filesystem::path &path) {
        const auto kind = core::vfs::native_kind_of(path);
        if (kind.has_value()) {
            return std::optional(kind.value());
        }
        if (kind.get_error().generic_code() == core::error_code::NOT_FOUND) {
            return std::optional<entry_kind>();
        }
        return kind.get_error();
    }

    struct previous_program {
        std::filesystem::path verified = {};
        bool legacy = true;
    };

    [[nodiscard]] core::error program_conflict(const std::filesystem::path &file) {
        return core::error(
          core::error_code::ALREADY_EXISTS,
          std::format(
            "Cannot verify '{}' as part of the previous export. Move it aside, or choose another export folder.",
            display_utf8(file)
          )
        );
    }

    // Only a known, plain file directly in the export can be replaced. A receipt never supplies a path to follow.
    [[nodiscard]] core::result<previous_program> read_previous_program(const std::filesystem::path &folder) {
        const auto receipt = folder / PROGRAM_RECEIPT;
        CONJURE_TRY_ASSIGN(const auto cooked, entry_at(folder / COOKED_DIRECTORY));
        if (cooked.has_value() && cooked != entry_kind::DIRECTORY) {
            return program_conflict(folder / COOKED_DIRECTORY);
        }
        CONJURE_TRY_ASSIGN(const auto kind, entry_at(receipt));
        CONJURE_TRY_ASSIGN(const auto projectKind, entry_at(folder / PROJECT_FILE_NAME));
        if (projectKind != entry_kind::REGULAR_FILE) {
            return program_conflict(folder / PROJECT_FILE_NAME);
        }
        const auto earlier = project::load(folder / PROJECT_FILE_NAME, project_parse_warnings::QUIET);
        if (!kind.has_value()) {
            // Old exports use the fixed player name. A named program without its receipt is ambiguous.
            if (earlier.has_value()) {
                const auto expected = folder / program_name(earlier.value());
                CONJURE_TRY_ASSIGN(const auto present, entry_at(expected));
                if (present.has_value()) {
                    return program_conflict(expected);
                }
            }
            return previous_program{};
        }
        if (kind != entry_kind::REGULAR_FILE || !earlier.has_value() || !earlier.value().description().cooked) {
            return program_conflict(receipt);
        }
        const auto leaf = program_name(earlier.value());
        CONJURE_TRY_ASSIGN(const auto saved, core::json::document::parse_file(receipt));
        const auto data = saved.root();
        if (data["file"].as_string() != display_utf8(leaf) || data["identity"].as_string().empty()) {
            return program_conflict(receipt);
        }
        const auto file = folder / leaf;
        CONJURE_TRY_ASSIGN(const auto present, entry_at(file));
        if (!present.has_value()) {
            return previous_program{.legacy = false};     // Deleted, or moved elsewhere by its owner.
        }
        if (present != entry_kind::REGULAR_FILE) {
            return program_conflict(file);
        }
        CONJURE_TRY_ASSIGN(const auto identity, core::runtime_loading::file_identity(file));
        if (data["identity"].as_string() != identity) {
            return program_conflict(file);
        }
        return previous_program{.verified = leaf, .legacy = false};
    }

    // A case-only rename may address the same entry. A different directory entry, even a hard link, is not ours.
    [[nodiscard]] core::result<std::filesystem::path> check_program_target(
      const std::filesystem::path &folder,
      const std::filesystem::path &leaf,
      const std::filesystem::path &previous
    ) {
        if (leaf.empty() || leaf == previous) {
            return std::filesystem::path();
        }
        const auto target = folder / leaf;
        CONJURE_TRY_ASSIGN(const auto present, entry_at(target));
        if (!present.has_value()) {
            return std::filesystem::path();
        }
        std::error_code error = {};
        if (!previous.empty() && present == entry_kind::REGULAR_FILE
            && std::filesystem::hard_link_count(core::native_path(target), error) == 1 && !error
            && std::filesystem::equivalent(core::native_path(target), core::native_path(folder / previous), error)
            && !error) {
            return previous;
        }
        return program_conflict(target);
    }

    /// <summary>
    /// The names in 'output' that belong to an export (code sweep F461), in the folder's listing order: the folders
    /// EXPORT_OWNED_FOLDERS, the content notices and the files step 5 copies (the runtime executable, the shared
    /// library, nethost.dll, the licence notices, the redistributable Visual C++ runtime DLLs and the runtime
    /// components' libraries). project.json is not listed: every export replaces it. A name of the list that is of the
    /// other kind (a file named cooked, a folder named after the runtime) is not the export's and is left out, and so
    /// is everything else. A folder that does not exist owns nothing; IO_FAILURE for one that cannot be listed.
    /// </summary>
    [[nodiscard]] core::result<std::vector<std::filesystem::path>> export_owned_entries(
      const std::filesystem::path &output,
      bool legacy
    ) {
        std::vector<std::filesystem::path> owned = {};
        std::error_code error = {};
        if (!std::filesystem::is_directory(core::native_path(output), error)) {
            return owned;
        }
        CONJURE_TRY_ASSIGN(
          const std::vector<core::vfs::native_entry> listed,
          core::vfs::list_native_directory(output)
        );
        // Names compare as the file system spells them (path::operator==, no conversion of the native characters).
        std::vector<std::filesystem::path> ownedFiles = {
            std::filesystem::path(core::dynamic_library::decorate_name("conjure_shared")),
            std::filesystem::path(NETHOST_FILE_NAME),
            std::filesystem::path(export_pipeline::NOTICES_FILE_NAME),
            std::filesystem::path(export_pipeline::CONTENT_NOTICES_FILE_NAME),
        };
        if (legacy) {
            ownedFiles.emplace_back(export_pipeline::runtime_executable_name());
        }
        for (const detail::runtime_component_row &row : detail::RUNTIME_COMPONENT_TABLE) {
            ownedFiles.emplace_back(core::dynamic_library::decorate_name(row.library));
        }
        const auto ownedFile = [&ownedFiles](const std::filesystem::path &name) {
            return std::find(ownedFiles.begin(), ownedFiles.end(), name) != ownedFiles.end()
              || msvc_library_kind_of(name) == msvc_library_kind::REDISTRIBUTABLE;
        };
        const auto ownedFolder = [](const std::filesystem::path &name) {
            const auto same = [&name](std::string_view folder) {
                return name == std::filesystem::path(folder);
            };
            return std::any_of(EXPORT_OWNED_FOLDERS.begin(), EXPORT_OWNED_FOLDERS.end(), same);
        };
        for (const core::vfs::native_entry &entry : listed) {
            const std::filesystem::path name = entry.path.filename();
            // A link is judged as a link, never by what it points at, and moved and removed as one: a link to a folder
            // (a junction on Windows) is no folder here, so a link named like an owned folder stays.
            const bool folder = entry.kind == core::vfs::native_entry_kind::DIRECTORY;
            if (folder ? ownedFolder(name) : ownedFile(name)) {
                owned.push_back(name);
            }
        }
        return owned;
    }

    /// <summary>
    /// The names of 'entries' joined with ", " (UTF-8), for a warning.
    /// </summary>
    [[nodiscard]] std::string joined_names(std::span<const std::filesystem::path> entries) {
        std::string names = {};
        for (const std::filesystem::path &entry : entries) {
            if (!names.empty()) {
                names += ", ";
            }
            names += display_utf8(entry);
        }
        return names;
    }

    /// <summary>
    /// What a new export replaces in the chosen folder: the entries of the earlier one, by name, and what the report
    /// has to say about them (empty for nothing).
    /// </summary>
    struct earlier_export {
        std::vector<std::filesystem::path> entries = {};
        std::filesystem::path programAlias = {};  // Earlier spelling when two names address one program.
        std::string warning = {};
    };

    /// <summary>
    /// What the new export replaces whole in 'folder' (code sweep F461): everything an earlier export wrote there
    /// (export_owned_entries), so that no cooked pack, managed assembly, module or shader of it ships with this one;
    /// everything else in the folder stays. Nothing, with a warning that names the entries, for a folder that holds
    /// such names but is no exported game by 'use', and for one that is or holds a folder the export reads from
    /// ('sources': the distribution directory, the prebuilt SDK, the project, the running executable's folder), whose
    /// runtime or SDK would go with the earlier export. When the runtime of the earlier export goes (step 5's files or
    /// shaders/) and 'program' is empty, the warning says that the folder no longer holds one.
    /// </summary>
    [[nodiscard]] core::result<earlier_export> find_earlier_export(
      const std::filesystem::path &folder,
      std::span<const std::filesystem::path> sources,
      folder_use use,
      const std::filesystem::path &program
    ) {
        earlier_export found = {};
        previous_program previous = {};
        if (use == folder_use::EXPORTED_GAME) {
            CONJURE_TRY_ASSIGN(previous, read_previous_program(folder));
        } else {
            // Neither overwrite somebody else's receipt nor orphan an earlier player if project.json went away.
            CONJURE_TRY_ASSIGN(const auto cooked, entry_at(folder / COOKED_DIRECTORY));
            if (cooked == entry_kind::DIRECTORY) {
                CONJURE_TRY_ASSIGN(const auto receipt, entry_at(folder / PROGRAM_RECEIPT));
                if (receipt.has_value()) {
                    return program_conflict(folder / PROGRAM_RECEIPT);
                }
            } else if (cooked == entry_kind::LINK) {
                return program_conflict(folder / COOKED_DIRECTORY);
            }
        }
        CONJURE_TRY_ASSIGN(found.programAlias, check_program_target(folder, program, previous.verified));
        CONJURE_TRY_ASSIGN(auto owned, export_owned_entries(folder, previous.legacy));
        if (owned.empty() && previous.verified.empty()) {
            return found;
        }
        if (use != folder_use::EXPORTED_GAME) {
            // The warning names what stays; the move's names the files the export replaces.
            found.warning = std::format(
              "the output folder '{}' holds {} but no project.json of an earlier export (\"cooked\": true), so nothing "
              "in it was removed; files this export does not write again stay there and ship with it. The next export "
              "into this folder replaces cooked/, managed/, modules/ and shaders/ with everything in them",
              display_utf8(folder),
              joined_names(owned)
            );
            return found;
        }
        const auto inside = [&folder](const std::filesystem::path &source) {
            return !source.empty() && lies_inside(source, folder);
        };
        const auto source = std::find_if(sources.begin(), sources.end(), inside);
        if (source != sources.end()) {
            // The distribution's fixed name is protected. The verified game program is never a source binary.
            if (!previous.verified.empty()) {
                found.entries.push_back(previous.verified);
            }
            found.warning = std::format(
              "the output folder '{}' holds an earlier export, but this export reads from '{}', which lies in it, so "
              "its source files were kept ({} stay); files this export does not write again ship with it",
              display_utf8(folder),
              display_utf8(*source),
              joined_names(owned)
            );
            return found;
        }
        if (!previous.verified.empty()) {
            owned.push_back(previous.verified);
        }
        std::vector<std::filesystem::path> runtime = {};
        for (const std::filesystem::path &name : owned) {
            const bool content = name == std::filesystem::path(COOKED_DIRECTORY)
              || name == std::filesystem::path(MANAGED_DIRECTORY) || name == std::filesystem::path(MODULES_DIRECTORY);
            if (!content) {
                runtime.push_back(name);
            }
        }
        if (!runtime.empty() && program.empty()) {
            found.warning = std::format(
              "the runtime of the earlier export was removed and is not copied again ({}): the exported game in '{}' "
              "does not start until an export copies the runtime",
              joined_names(runtime),
              display_utf8(folder)
            );
        }
        found.entries = std::move(owned);
        return found;
    }

    /// <summary>
    /// EXPORT_FAILED naming 'step' when a file of 'entries' in 'folder' is held by something, most often the exported
    /// game that still runs: it could not be replaced.
    /// </summary>
    [[nodiscard]] core::error file_in_use_error(
      std::string_view step,
      const std::filesystem::path &folder,
      const std::filesystem::path &file
    ) {
        return export_error(
          step,
          std::format(
            "'{}' is in use, so the game in '{}' cannot be replaced; close the program that uses it and export again",
            display_utf8(file),
            display_utf8(folder)
          )
        );
    }

    /// <summary>
    /// Waits until nothing holds a file of 'entries' in 'folder', but only 'limitSeconds': a virus scanner, an indexer
    /// or a backup holds a file for a moment, and an export is not thrown away for that. The file that is still held
    /// then; empty when there is none. 'first' is the one just found.
    /// </summary>
    [[nodiscard]] std::optional<std::filesystem::path> wait_for_release(
      const std::filesystem::path &folder,
      std::span<const std::filesystem::path> entries,
      std::filesystem::path first,
      f64 limitSeconds
    ) {
        constexpr f64 PAUSE_SECONDS = 0.05;
        CONJURE_LOG_INFO(LOG_ENGINE, "export: '{}' is in use; waiting for a moment", display_utf8(first));
        std::optional<std::filesystem::path> held = std::move(first);
        core::steady_clock clock = {};
        const f64 end = clock.now_seconds() + limitSeconds;
        while (held.has_value() && clock.now_seconds() < end) {
            clock.sleep_until(clock.now_seconds() + PAUSE_SECONDS);
            if (!core::vfs::is_file_in_use(*held).value_or(false)) {
                held = find_file_in_use(folder, entries);
            }
        }
        return held;
    }

    /// <summary>
    /// The warning about files in 'folder', which is no exported game, that the export replaced.
    /// </summary>
    [[nodiscard]] std::string replaced_files_warning(
      const std::filesystem::path &folder,
      std::span<const std::filesystem::path> files
    ) {
        constexpr usize NAMED_COUNT = 10;
        const std::string names = joined_names(files.first(std::min(files.size(), NAMED_COUNT)));
        const std::string more =
          files.size() > NAMED_COUNT ? std::format(" and {} more", files.size() - NAMED_COUNT) : std::string();
        return std::format(
          "the output folder '{}' held no exported game, and files of its own there were replaced: {}{}",
          display_utf8(folder),
          names,
          more
        );
    }

    /// <summary>
    /// True for a module of the registry's load order that the export ships: not an engine module, not editor-only,
    /// and with a root directory (a module linked into the program has none).
    /// </summary>
    [[nodiscard]] bool ships_with_export(const modules::module_registry &registry, modules::module_id id) {
        const modules::module_manifest &manifest = registry.manifest(id);
        return manifest.kind != modules::module_kind::ENGINE && !manifest.editorOnly
          && !registry.root_directory(id).empty();
    }

    /// <summary>
    /// True for the project's own module, whose module.json lies in the project's folder.
    /// </summary>
    [[nodiscard]] bool is_game_module(
      const modules::module_registry &registry,
      modules::module_id id,
      const project &loaded
    ) {
        return registry.root_directory(id).lexically_normal() == loaded.root_directory().lexically_normal();
    }

    /// <summary>
    /// The content folder the engine mounts as modules://<name>/: the first of those the manifest lists.
    /// </summary>
    [[nodiscard]] std::filesystem::path content_folder(
      const modules::module_registry &registry,
      modules::module_id id
    ) {
        const std::string &folder = registry.manifest(id).contentDirectories.front();
        return registry.root_directory(id) / std::u8string(folder.begin(), folder.end());
    }

    /// <summary>
    /// BAD_ARGUMENTS for a folder inside the content folder of a loaded module: the next scan takes every file there as
    /// an asset. A content folder that holds the project or its assets folder is not scanned as content
    /// (assets_module_consumer), so it refuses nothing. 'what' names the folder in the message, 'files' what it gets.
    /// </summary>
    [[nodiscard]] core::result<void> check_outside_module_content(
      const std::filesystem::path &directory,
      const project &loaded,
      const modules::module_manager *manager,
      std::string_view what,
      std::string_view files
    ) {
        if (manager == nullptr) {
            return core::result<void>::success();
        }
        const modules::module_registry &registry = manager->registry();
        for (const modules::module_id id : registry.load_order()) {
            const bool hasContent = registry.state(id) == modules::module_state::LOADED
              && !registry.root_directory(id).empty() && !registry.manifest(id).contentDirectories.empty();
            if (!hasContent) {
                continue;
            }
            const std::filesystem::path content = content_folder(registry, id);
            const bool isScanned =
              !lies_inside(loaded.root_directory(), content) && !lies_inside(loaded.assets_directory(), content);
            if (isScanned && lies_inside(directory, content)) {
                return core::make_error(
                  engine_error::BAD_ARGUMENTS,
                  std::format(
                    "export {} '{}' lies inside the content folder '{}' of module '{}'; {} would be imported as assets",
                    what,
                    display_utf8(directory),
                    display_utf8(content),
                    registry.manifest(id).name,
                    files
                  )
                );
            }
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// The warning about an exported game in 'folder' (absolute) that Windows cannot start from there because the
    /// program's path is longer than LONGEST_PROGRAM_PATH. Empty for a shorter folder and on Linux and macOS, which
    /// have no such limit. The files are complete, so the folder can be moved or zipped.
    /// </summary>
    [[nodiscard]] std::string deep_game_warning(const std::filesystem::path &program) {
        if (CONJURE_PLATFORM_WINDOWS == 0 || program.native().size() <= LONGEST_PROGRAM_PATH) {
            return {};
        }
        return std::format(
          "The game was exported, but Windows can't start it in this folder: the path of '{}' has {} characters. Move "
          "or zip the folder and start the game from a shorter path.",
          display_utf8(program),
          program.native().size()
        );
    }

    /// <summary>
    /// BAD_ARGUMENTS for the project directory itself (step 6 would replace the source project.json with a
    /// cooked one) and for a folder inside the assets root or a module's content folder (the next scan would import the
    /// exported files).
    /// </summary>
    [[nodiscard]] core::result<void> check_output_directory(
      const std::filesystem::path &output,
      const project &loaded,
      const modules::module_manager *manager
    ) {
        std::error_code ignored = {};
        const bool isRoot = std::filesystem::exists(core::native_path(output), ignored)
          && std::filesystem::equivalent(
            core::native_path(output),
            core::native_path(loaded.root_directory()),
            ignored
          );
        if (isRoot) {
            return core::make_error(
              engine_error::BAD_ARGUMENTS,
              std::format(
                "export output '{}' is the project directory; choose a separate folder",
                display_utf8(output)
              )
            );
        }
        if (lies_inside(output, loaded.assets_directory())) {
            return core::make_error(
              engine_error::BAD_ARGUMENTS,
              std::format(
                "export output '{}' lies inside the assets root '{}'; the exported files would be imported as assets",
                display_utf8(output),
                display_utf8(loaded.assets_directory())
              )
            );
        }
        return check_outside_module_content(output, loaded, manager, "output", "the exported files");
    }

    /// <summary>
    /// BAD_ARGUMENTS for an artifacts directory inside the output directory (the intermediates would ship with the
    /// game) or inside the assets root or a module's content folder (the next scan would import them). The output
    /// directory must exist: the file system decides whether two spellings name the same folder.
    /// </summary>
    [[nodiscard]] core::result<void> check_artifacts_directory(
      const std::filesystem::path &artifacts,
      const std::filesystem::path &output,
      const project &loaded,
      const modules::module_manager *manager
    ) {
        if (lies_inside(artifacts, output)) {
            return core::make_error(
              engine_error::BAD_ARGUMENTS,
              std::format(
                "export artifacts directory '{}' lies inside the output '{}'; the intermediates would ship with the "
                "game",
                display_utf8(artifacts),
                display_utf8(output)
              )
            );
        }
        if (lies_inside(artifacts, loaded.assets_directory())) {
            return core::make_error(
              engine_error::BAD_ARGUMENTS,
              std::format(
                "export artifacts directory '{}' lies inside the assets root '{}'; the intermediates would be imported "
                "as assets",
                display_utf8(artifacts),
                display_utf8(loaded.assets_directory())
              )
            );
        }
        return check_outside_module_content(artifacts, loaded, manager, "artifacts directory", "the intermediates");
    }

    /// <summary>
    /// The CMake build preset that "extensions": {"build": ...} of the project names, empty for none.
    /// </summary>
    [[nodiscard]] std::string build_preset_of(const project &loaded) {
        const core::json::value build = loaded.description().extensions.root()["build"];
        if (build.is_string()) {
            return std::string(build.as_string());
        }
        if (build.is_object()) {
            return std::string(build["preset"].as_string());
        }
        return "";
    }

    /// <summary>
    /// EXPORT_FAILED naming step 3 when the settings ask for managed code and the project enables scripting while
    /// this engine's configuration disables it (--no-scripting). Step 3 publishes only while scripting is enabled,
    /// and the exported runtime of such a project starts the .NET host, so the export would ship a game without the
    /// managed code it needs (follow-up FU-NOSCRIPTING). A project that disables scripting needs none, and settings
    /// that ask for none (publishManaged false) want none.
    /// </summary>
    [[nodiscard]] core::result<void> check_managed_publishable(
      const export_settings &settings,
      const scripting_settings &engineScripting,
      const project &loaded
    ) {
        const bool unpublishable =
          settings.publishManaged && !engineScripting.enabled && loaded.description().scripting.enabled;
        if (!unpublishable) {
            return core::result<void>::success();
        }
        const std::string scripts = settings.scriptsProject.empty()
          ? std::string("it names no game scripts, and its runtime still starts the .NET host")
          : std::format("its scripts '{}' would not be built", display_utf8(settings.scriptsProject));
        return export_error(
          export_pipeline::STEP_NAMES[2],
          std::format(
            "project '{}' enables scripting ({}), but this engine runs with scripting disabled (--no-scripting), so "
            "the game's managed code cannot be published; export without --no-scripting, turn scripting off in the "
            "project (\"scripting\": {{\"enabled\": false}}), or set publishManaged false to export without managed "
            "code",
            loaded.description().name,
            scripts
          )
        );
    }

    /// <summary>
    /// Names the project file of the scripts in the project's assets when the settings name none. EXPORT_FAILED naming
    /// step 3 for C# files left in the project's old scripts folder, which no build compiles: the game would miss them
    /// without a word. Also when the project file could not name the assets folder, and for what check_script_places()
    /// refuses. Warns about C# files directly in the project's folder.
    /// </summary>
    [[nodiscard]] core::result<void> find_game_scripts(
      export_settings &settings,
      const project &loaded,
      std::vector<std::string> &warnings
    ) {
        constexpr usize MAX_NAMED = 5;
        const std::filesystem::path root = loaded.root_directory();
        const std::filesystem::path assets = loaded.assets_directory();
        const std::filesystem::path old = old_scripts_folder(root).lexically_normal();
        usize count = 0;
        std::string names = {};
        std::vector<std::filesystem::path> others = {};
        for (const std::filesystem::path &stray : find_stray_scripts(root, assets)) {
            const std::filesystem::path relative = stray.lexically_normal().lexically_relative(old);
            if (relative.empty() || *relative.begin() == std::filesystem::path("..")) {
                others.push_back(stray);
                continue;
            }
            if (count < MAX_NAMED) {
                names += std::format("{}scripts/{}", names.empty() ? "" : ", ", display_utf8(relative));
            }
            ++count;
        }
        if (count > 0) {
            return export_error(
              export_pipeline::STEP_NAMES[2],
              std::format(
                "{} outside assets and would be missing from the game: {}{}. Open the project in the editor and move "
                "{}, or run project.move_scripts.",
                count == 1 ? std::string("1 script is") : std::format("{} scripts are", count),
                names,
                count > MAX_NAMED ? std::format(" and {} more", count - MAX_NAMED) : std::string(),
                count == 1 ? "it" : "them"
              )
            );
        }
        const core::result<std::string> folder = script_assets_folder(root, loaded.description().assetsRoot);
        if (!others.empty()) {
            warnings.push_back(stray_scripts_message(others, folder.has_value() ? folder.value() : "assets"));
        }
        // A project file of another name may compile what it likes.
        const bool usesGameProject = settings.scriptsProject.empty() ||
          settings.scriptsProject == game_project_file(root);
        if (usesGameProject && folder.has_value()) {
            const core::result<void> usable = check_script_places(assets, folder.value());
            if (!usable.has_value()) {
                return export_error(export_pipeline::STEP_NAMES[2], usable.get_error());
            }
        }
        const core::result<std::vector<std::filesystem::path>> scripts =
          find_scripts(assets, unreadable_folders::SKIP);
        if (!settings.scriptsProject.empty() || !scripts.has_value() || scripts.value().empty()) {
            return core::result<void>::success();
        }
        if (!folder.has_value()) {
            return export_error(export_pipeline::STEP_NAMES[2], folder.get_error());
        }
        settings.scriptsProject = game_project_file(root);
        return core::result<void>::success();
    }

    /// <summary>
    /// True when step 3 runs dotnet: to publish the bootstrap project, or to build the game's scripts beside a prebuilt
    /// SDK. A prebuilt SDK alone is only copied.
    /// </summary>
    [[nodiscard]] bool runs_dotnet(const export_settings &settings, const scripting_settings &scripting) {
        const std::filesystem::path &built =
          settings.prebuiltManagedDirectory.empty() ? settings.bootstrapProject : settings.scriptsProject;
        return scripting.enabled && settings.publishManaged && !built.empty();
    }

    /// <summary>
    /// EXPORT_FAILED naming the step whose tool Windows cannot start in the project's folder because the folder is too
    /// long: cmake for a C++ add-on (step 1, 'buildsAddons'), dotnet for managed code (step 3).
    /// </summary>
    [[nodiscard]] core::result<void> check_build_folder(
      const export_settings &settings,
      const scripting_settings &scripting,
      const project &loaded,
      bool buildsAddons
    ) {
        const std::string tooDeep = deep_build_folder_message(loaded.root_directory());
        if (tooDeep.empty()) {
            return core::result<void>::success();
        }
        if (buildsAddons) {
            return export_error(export_pipeline::STEP_NAMES[0], tooDeep);
        }
        if (runs_dotnet(settings, scripting)) {
            return export_error(export_pipeline::STEP_NAMES[2], tooDeep);
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// EXPORT_FAILED naming write_project, with the path and reason of the first problem, when the project's
    /// "rendering.defaults" is not valid (render-settings design 2.4): the exported runtime reads it strictly and
    /// would refuse to start, while the editor that exports only reported it. Unknown keys are not problems. A
    /// build without the renderer has no reader and no renderer to refuse to start, so it checks nothing.
    /// </summary>
    [[nodiscard]] core::result<void> check_rendering_defaults(const project &loaded) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        const core::json::value defaults = loaded.description().renderingSection.root()["defaults"];
        const core::result<renderer::render_settings> parsed = renderer::render_settings_from_json(defaults);
        if (!parsed.has_value()) {
            return export_error(
              export_pipeline::STEP_NAMES[5],
              std::format(
                "project '{}' has invalid rendering defaults, which the exported game would refuse to start with: {}",
                loaded.description().name,
                parsed.get_error().message()
              )
            );
        }
#else
        CONJURE_UNUSED(loaded);
#endif
        return core::result<void>::success();
    }

    /// <summary>
    /// EXPORT_FAILED naming step 3 unless 'directory' holds a prebuilt SDK this engine can ship (owner decision
    /// OWN-INSTALL): the manifest export_pipeline::MANAGED_SDK_MANIFEST_NAME of the kind, schema and host mode the
    /// build target conjure_managed_sdk_export writes, naming this engine's native API hash (Conjure.Managed.dll
    /// carries it, and the exported runtime's handshake refuses any other), and the files the .NET host needs. A
    /// self-contained export is refused as well: the prebuilt SDK is framework-dependent.
    /// </summary>
    [[nodiscard]] core::result<void> check_prebuilt_managed_sdk(
      const std::filesystem::path &directory,
      const scripting_settings &scripting
    ) {
        const std::string_view step = export_pipeline::STEP_NAMES[2];
        if (scripting.exportMode == script_export_mode::SELF_CONTAINED) {
            return export_error(
              step,
              std::format(
                "the prebuilt SDK in '{}' is framework-dependent and cannot make a self-contained export; set the "
                "project's scripting.export_mode to \"{}\", or export with an editor built from the engine's source",
                display_utf8(directory),
                to_string(script_export_mode::FRAMEWORK_DEPENDENT)
              )
            );
        }
        const std::filesystem::path manifestPath = directory / export_pipeline::MANAGED_SDK_MANIFEST_NAME;
        std::error_code probe = {};
        if (!std::filesystem::is_regular_file(core::native_path(manifestPath), probe)) {
            return export_error(
              step,
              std::format(
                "'{}' holds no {}, so it is no prebuilt SDK of an export (the build target conjure_managed_sdk_export "
                "publishes one into <build>/bin/managed_export)",
                display_utf8(directory),
                export_pipeline::MANAGED_SDK_MANIFEST_NAME
              )
            );
        }
        const core::result<core::json::document> parsed = core::json::document::parse_file(manifestPath);
        if (!parsed.has_value()) {
            return export_error(
              step,
              std::format("reading '{}': {}", display_utf8(manifestPath), parsed.get_error().message())
            );
        }
        const core::json::value root = parsed.value().root();
        const core::json::value schema = root["schema_version"];
        const bool known = root["kind"].as_string() == MANAGED_SDK_KIND && schema.is_integer()
          && schema.as_i64() == MANAGED_SDK_MANIFEST_SCHEMA;
        if (!known) {
            return export_error(
              step,
              std::format(
                "'{}' is no manifest of schema {} written by conjure_managed_sdk_export",
                display_utf8(manifestPath),
                MANAGED_SDK_MANIFEST_SCHEMA
              )
            );
        }
        const std::string_view hostMode = root["host_mode"].as_string();
        if (hostMode != MANAGED_SDK_HOST_MODE) {
            return export_error(
              step,
              std::format(
                "'{}' describes a '{}' SDK; an export copies only a {} one",
                display_utf8(manifestPath),
                hostMode,
                MANAGED_SDK_HOST_MODE
              )
            );
        }
        const std::string_view hashText = root["native_api_hash"].as_string();
        const std::optional<u64> hash = core::str::parse_uint(hashText, 16);
        if (!hash.has_value() || *hash != CONJURE_NATIVE_API_HASH) {
            return export_error(
              step,
              std::format(
                "the prebuilt SDK in '{}' was built for the native API hash '{}' and this engine's is 0x{:016X}; the "
                "exported runtime would refuse it, so ship the managed_export folder of the build that produced this "
                "engine",
                display_utf8(directory),
                hashText,
                CONJURE_NATIVE_API_HASH
              )
            );
        }
        for (const std::string_view name : MANAGED_SDK_FILES) {
            if (!std::filesystem::is_regular_file(core::native_path(directory / name), probe)) {
                return export_error(
                  step,
                  std::format("the prebuilt SDK in '{}' has no {}", display_utf8(directory), name)
                );
            }
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// The game assembly the exported project.json names once step 3 published managed code (code sweep F080 (d)):
    /// the file the project's scripting.assembly names, or, when it names none, the one its scripts project builds by
    /// default (the project file's stem, as Game.csproj builds Game.dll), in the managed/ folder, where step 3 puts
    /// both; empty when there is neither. A project's own path (a build folder of the project, a CMake output) lies
    /// outside the export, and an exported runtime would look for it there. Step 6 names the default only when step 3
    /// published that file.
    /// </summary>
    [[nodiscard]] std::filesystem::path shipped_game_assembly(
      const std::filesystem::path &projectAssembly,
      const std::filesystem::path &scriptsProject
    ) {
        std::filesystem::path name = projectAssembly.filename();
        if (name.empty() && !scriptsProject.empty()) {
            name = scriptsProject.stem();
            name += ".dll";
        }
        if (name.empty()) {
            return {};
        }
        return std::filesystem::path(MANAGED_DIRECTORY) / name;
    }

    /// <summary>
    /// What the exported game does at start-up when the exported project.json names a game assembly that is not there,
    /// the end of step 6's warning. The scripting subsystem loads no assembly while scripting is off (the project's
    /// scripting.enabled false, --no-scripting, or a headless run without --scripting). With scripting on, including a
    /// run with --scripting of a project that turns it off, a missing assembly stops the start with
    /// SCRIPT_ASSEMBLY_LOAD_FAILED while scripting.required is true (its default), and only warns and runs without
    /// scripts while it is false. The setting to correct is in 'projectFile', the project's own file: the next export
    /// replaces the exported one.
    /// </summary>
    [[nodiscard]] std::string missing_game_assembly_outcome(
      const scripting_settings &scripting,
      std::string_view projectFile
    ) {
        if (!scripting.enabled) {
            return std::format(
              "the project turns scripting off (scripting.enabled is false), so the exported game starts without its "
              "scripts, and {}; before scripting is turned on, scripting.assembly in {} must name the assembly the "
              "game's scripts project builds",
              scripting.required ? "a run with --scripting stops at start-up with SCRIPT_ASSEMBLY_LOAD_FAILED while "
                                   "scripting.required is true (its default)"
                                 : "as scripting.required is false a run with --scripting starts without them too",
              projectFile
            );
        }
        return std::format(
          "{} until scripting.assembly in {} names the assembly the game's scripts project builds",
          scripting.required ? "while scripting.required is true (its default), every run of the exported game with "
                               "scripting on stops at start-up with SCRIPT_ASSEMBLY_LOAD_FAILED"
                             : "as scripting.required is false, the exported game starts without its scripts",
          projectFile
        );
    }

    /// <summary>
    /// The runtime components the exported game may load (docs/CONVENTIONS.md section 9, doc 19 D64), which step 6
    /// writes into project.json as "runtime_components": each native module binary step 4 shipped ('moduleBinaries',
    /// relative to 'output') with its file_identity(); the C# runtime when step 3 published managed code, as the
    /// hostfxr of a self-contained layout in managed/ with its identity or else as the installed runtime ("system");
    /// the system's Vulkan loader when the project renders with the AUTO or VULKAN backend; the window-system
    /// libraries; and the audio backends when the project plays audio. Each engine component step 5 copied
    /// ('shippedComponents', files relative to 'output') is listed with its file_identity() too. A binary whose
    /// identity cannot be read is EXPORT_FAILED naming step 6.
    /// </summary>
    [[nodiscard]] core::result<std::vector<core::runtime_component_listing>> exported_runtime_components(
      const std::filesystem::path &output,
      const std::vector<std::filesystem::path> &moduleBinaries,
      std::span<const core::runtime_component_listing> shippedComponents,
      bool managedPublished,
      const project_description &description
    ) {
        const std::string systemIdentity(core::runtime_loading::SYSTEM_IDENTITY);
        std::vector<core::runtime_component_listing> listed = {};
        for (const std::filesystem::path &binary : moduleBinaries) {
            const core::result<std::string> identity = core::runtime_loading::file_identity(output / binary);
            if (!identity.has_value()) {
                return export_error(export_pipeline::STEP_NAMES[5], identity.get_error());
            }
            listed.push_back({core::runtime_component::GAME_MODULE, binary, identity.value()});
        }
        for (const core::runtime_component_listing &shipped : shippedComponents) {
            const core::result<std::string> identity = core::runtime_loading::file_identity(output / shipped.file);
            if (!identity.has_value()) {
                return export_error(export_pipeline::STEP_NAMES[5], identity.get_error());
            }
            listed.push_back({shipped.component, shipped.file, identity.value()});
        }
        if (managedPublished) {
            const std::filesystem::path hostfxr =
              std::filesystem::path(MANAGED_DIRECTORY) / core::dynamic_library::decorate_name("hostfxr");
            std::error_code ignored = {};
            if (std::filesystem::is_regular_file(core::native_path(output / hostfxr), ignored)) {
                const core::result<std::string> identity = core::runtime_loading::file_identity(output / hostfxr);
                if (!identity.has_value()) {
                    return export_error(export_pipeline::STEP_NAMES[5], identity.get_error());
                }
                listed.push_back({core::runtime_component::CSHARP_RUNTIME, hostfxr, identity.value()});
            } else {
                listed.push_back({core::runtime_component::CSHARP_RUNTIME, {}, systemIdentity});
            }
        }
        const rhi_backend_choice backend = description.rendering.backend;
        if (description.rendering.enabled
            && (backend == rhi_backend_choice::AUTO || backend == rhi_backend_choice::VULKAN)) {
            listed.push_back({core::runtime_component::GRAPHICS_API_LOADER, {}, systemIdentity});
        }
        listed.push_back({core::runtime_component::WINDOW_SYSTEM, {}, systemIdentity});
        if (description.audio.enabled) {
            listed.push_back({core::runtime_component::AUDIO_BACKEND, {}, systemIdentity});
        }
        return listed;
    }

    /// <summary>
    /// Copies every regular file directly in the prebuilt SDK 'source' into 'destination' (created when missing),
    /// but its manifest, the XML documentation files of its assemblies (managed_documentation_files, from one listing
    /// of 'source': only IDEs read them, code sweep B3-DL1-EXPORT-XML) and, unless 'withDebugSymbols', its .pdb files,
    /// all named without regard to ASCII case. Subfolders are not copied: the SDK conjure_managed_sdk_export publishes
    /// has none. A folder that cannot be created or listed, or a file that cannot be copied, is EXPORT_FAILED naming
    /// step 3; the files copied before it stay. run() prunes the documentation files of 'destination' after step 3's
    /// dotnet commands, but a step that fails before then (a game build without a .NET SDK) leaves the copy as it is,
    /// which then holds no documentation file of the SDK either.
    /// </summary>
    [[nodiscard]] core::result<void> copy_prebuilt_managed_sdk(
      const std::filesystem::path &source,
      const std::filesystem::path &destination,
      bool withDebugSymbols,
      const export_copy_progress &tell
    ) {
        const std::string_view step = export_pipeline::STEP_NAMES[2];
        std::error_code error = {};
        std::filesystem::create_directories(core::native_path(destination), error);
        if (error) {
            return export_error(
              step,
              std::format("creating '{}': {}", display_utf8(destination), core::system_error_message(error))
            );
        }
        const core::result<std::vector<std::filesystem::path>> documentationFiles =
          managed_documentation_files(source);
        if (!documentationFiles.has_value()) {
            return export_error(step, documentationFiles.get_error());
        }
        // The explicit iterator: the range-for increments with the throwing operator++ (CONVENTIONS 3).
        std::filesystem::directory_iterator walker(core::native_walk_root(source), error);
        const std::filesystem::directory_iterator end = {};
        while (!error && walker != end) {
            std::error_code status = {};
            const std::filesystem::path name = walker->path().filename();
            const bool manifest =
              matches_ascii_ignoring_case(name.native(), export_pipeline::MANAGED_SDK_MANIFEST_NAME);
            const bool symbols = has_affixes_ignoring_case(name.native(), "", DEBUG_SYMBOLS_EXTENSION);
            const bool documentation =
              std::find(documentationFiles.value().begin(), documentationFiles.value().end(), name)
              != documentationFiles.value().end();
            const bool shipped = !manifest && !documentation && (withDebugSymbols || !symbols);
            if (shipped && walker->is_regular_file(status)) {
                CONJURE_TRY(copy_staged(step, source / name, destination / name, tell));
            }
            walker.increment(error);
        }
        if (error) {
            return export_error(
              step,
              std::format("reading '{}': {}", display_utf8(source), core::system_error_message(error))
            );
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// What step 3 needs to run its dotnet commands: the staging directory they import from, which goes when the
    /// last of them has ended, and their argument lists in the order they run.
    /// </summary>
    struct managed_build {
        managed_export_staging staging;     // no default: one exists only around a directory it made
        std::vector<std::vector<std::string>> commands = {};
    };

    /// <summary>
    /// Prepares the dotnet commands of step 3 (managed_export_commands): the publish of the bootstrap unless
    /// 'prebuilt' names the SDK the step copied, then the build of the game's scripts, all into 'managed'. The XML
    /// documentation files the commands leave there are removed by the caller, on every route of step 3 (code sweep
    /// B3-DL1-EXPORT-XML). 'artifacts' is the caller's artifacts directory, resolved, or empty for one in the
    /// staging directory. EXPORT_FAILED naming the step when the staging directory cannot be made or no usable .NET
    /// SDK answers (find_dotnet_sdk, which waits for `dotnet --version`); the staging directory is removed again.
    /// 'assetsFolder' is the folder the scripts come from, empty for a project file that is not the project's own.
    /// </summary>
    [[nodiscard]] core::result<managed_build> prepare_managed_build(
      const export_settings &settings,
      const scripting_settings &scripting,
      const project &loaded,
      const std::filesystem::path &managed,
      const std::filesystem::path &artifacts,
      const std::filesystem::path &prebuilt,
      std::string_view assetsFolder
    ) {
        const std::string_view step = export_pipeline::STEP_NAMES[2];
        // The source roots file both commands import (follow-up FU-PDB) lives in a directory of its own below the
        // system's temporary directory, outside the output that ships and outside every project, as do the
        // intermediates when the settings name no artifacts directory. It is written anew by every export, which
        // also makes MSBuild compile again instead of reusing assemblies an export without the mapping left in the
        // same intermediates. 'staging' removes it when the step ends, whether it succeeded or failed; a removal
        // that fails leaves it there with a warning.
        std::error_code temporaryError = {};
        std::filesystem::path temporary = std::filesystem::temp_directory_path(temporaryError);
        // TMPDIR may be relative on POSIX, and managed_export_commands needs an absolute import: MSBuild would
        // resolve a relative one against each project's directory and silently import nothing.
        if (!temporaryError) {
            temporary = std::filesystem::absolute(temporary, temporaryError);
        }
        if (temporaryError) {
            return export_error(
              step,
              std::format("finding the temporary directory: {}", core::system_error_message(temporaryError))
            );
        }
        core::result<managed_export_staging> staged =
          managed_export_staging::create(temporary / std::format("conjure_export_{}", core::uuid::generate()));
        if (!staged.has_value()) {
            return export_error(step, staged.get_error());
        }
        managed_export_staging staging = std::move(staged).value();
        CONJURE_LOG_INFO(
          LOG_ENGINE,
          "export: MSBuild staging directory '{}' (removed when the step ends)",
          display_utf8(staging.directory())
        );
        // Without a folder of the caller's, the intermediates go with the staging directory: an export from a
        // build tree used to compile the bootstrap into build/managed_artifacts of the engine's source tree, the
        // default of managed/Directory.Build.props (follow-up FU-ARTIFACTS).
        const std::filesystem::path artifactsDirectory = artifacts.empty() ? staging.artifacts_directory() : artifacts;
        CONJURE_LOG_INFO(LOG_ENGINE, "export: managed artifacts directory '{}'", display_utf8(artifactsDirectory));
        std::vector<std::vector<std::string>> commands = managed_export_commands(
          settings,
          scripting,
          managed,
          staging.source_roots_targets(),
          artifactsDirectory,
          prebuilt,
          script_check{std::string(assetsFolder), staging.compiled_scripts()}
        );
        // Owner decision OWN-INSTALL: the .NET SDK is an optional download, so a machine without one is told which
        // version global.json asks for and where Microsoft offers it, instead of the exit code of a dotnet that has
        // no SDK to run the command with.
        const f64 probeTimeout = settings.processTimeoutSeconds > 0.0
          ? std::min(settings.processTimeoutSeconds, DOTNET_PROBE_TIMEOUT_SECONDS)
          : DOTNET_PROBE_TIMEOUT_SECONDS;
        const core::result<std::string> sdk =
          find_dotnet_sdk(settings.dotnetExecutable, loaded.root_directory(), probeTimeout);
        if (!sdk.has_value()) {
            return export_error(step, sdk.get_error().message());
        }
        CONJURE_LOG_INFO(LOG_ENGINE, "export: building managed code with the .NET SDK {}", sdk.value());
        return managed_build{std::move(staging), std::move(commands)};
    }

    /// <summary>
    /// Adds 'note' to the report and logs it once at INFO, so the editor's Console and a headless log show it.
    /// </summary>
    void export_note(export_report &report, std::string note) {
        CONJURE_LOG_INFO(LOG_ENGINE, "export: {}", note);
        report.notes.push_back(std::move(note));
    }

    /// <summary>
    /// One script as stamp_scripts() found it: two that are equal were not saved in between.
    /// </summary>
    struct script_stamp {
        std::filesystem::path path = {};
        u64 size = 0;
        u64 written = 0;

        [[nodiscard]] bool operator==(const script_stamp &other) const = default;
    };

    /// <summary>
    /// The scripts in the assets folder (find_scripts), with their size and write time.
    /// </summary>
    [[nodiscard]] std::vector<script_stamp> stamp_scripts(const std::filesystem::path &assetsDirectory) {
        std::vector<script_stamp> scripts = {};
        const core::result<std::vector<std::filesystem::path>> found =
          find_scripts(assetsDirectory, unreadable_folders::SKIP);
        if (!found.has_value()) {
            CONJURE_LOG_DEBUG(LOG_ENGINE, "export: {}", found.get_error().message());
            return scripts;
        }
        for (const std::filesystem::path &script : found.value()) {
            const core::result<core::vfs::native_file_identity> state = core::vfs::identify_native_file(script);
            scripts.push_back({
              script,
              state.has_value() ? state.value().size : 0,
              state.has_value() ? state.value().writeTime : 0
            });
        }
        return scripts;
    }

    /// <summary>
    /// An entry of the content notices: the assets that share a notice's text, each by the notice's heading line.
    /// </summary>
    struct content_notice {
        std::vector<std::string_view> headings = {};
        std::string_view text = {};
    };

    /// <summary>
    /// The text of export_pipeline::CONTENT_NOTICES_FILE_NAME for the cook's notices (assets::cook_report::notices:
    /// a heading line, then the notice's text): notices with the same text are one entry, in the cook's order of its
    /// first heading (docs/design/19_ui_system.md 12.1.10). A numbered list of the entries' headings comes first, then
    /// each entry under its headings framed by rules, as THIRD_PARTY_NOTICES.txt lays out its entries.
    /// </summary>
    [[nodiscard]] std::string content_notices_text(std::span<const std::string> notices) {
        constexpr std::string_view RULE =
          "================================================================================";
        std::string text = "Content notices\n"
                           "===============\n"
                           "\n"
                           "The cooked content of this game (cooked/content.cpak) holds the assets listed below.\n"
                           "Their licences ask that these notices travel with every copy of the game; the export\n"
                           "wrote them from the licences the assets declare.\n"
                           "\n";
        std::vector<content_notice> entries = {};
        for (const std::string_view notice : notices) {
            const usize end = std::min(notice.find('\n'), notice.size());
            const std::string_view noticeText = notice.substr(std::min(end + 1, notice.size()));
            auto entry = std::find_if(entries.begin(), entries.end(), [noticeText](const content_notice &known) {
                return known.text == noticeText;
            });
            if (entry == entries.end()) {
                entry = entries.insert(entries.end(), content_notice{.text = noticeText});
            }
            entry->headings.push_back(notice.substr(0, end));
        }
        // An entry's headings, one a line, under each other after its number.
        const auto add_headings = [&text](const content_notice &entry, const std::string &number) {
            for (usize index = 0; index < entry.headings.size(); ++index) {
                text += index == 0 ? number : std::string(number.size(), ' ');
                text += entry.headings[index];
                text += '\n';
            }
        };
        for (usize index = 0; index < entries.size(); ++index) {
            add_headings(entries[index], std::format("{:>4}. ", index + 1));
        }
        for (usize index = 0; index < entries.size(); ++index) {
            text += std::format("\n{}\n", RULE);
            add_headings(entries[index], std::format("{}. ", index + 1));
            text += std::format("{}\n", RULE);
            if (!entries[index].text.empty()) {
                text += entries[index].text;
                text += '\n';
            }
        }
        return text;
    }

    /// <summary>
    /// Appends a runtime component's notices to the game's THIRD_PARTY_NOTICES.txt text: a blank line, in the line
    /// end 'notices' already uses ("\r\n" or "\n"), then 'fragment' byte for byte; an empty 'notices' (a
    /// distribution directory without the base file) takes the fragment alone.
    /// </summary>
    void append_notices_fragment(std::string &notices, std::string_view fragment) {
        if (!notices.empty()) {
            const std::string_view lineEnd = notices.find("\r\n") != std::string::npos ? "\r\n" : "\n";
            if (notices.back() != '\n') {
                notices += lineEnd;
            }
            notices += lineEnd;
        }
        notices += fragment;
    }

    /// <summary>
    /// The contents of 'name' in 'directory' as text, byte for byte.
    /// </summary>
    [[nodiscard]] core::result<std::string> read_distribution_file(
      const std::filesystem::path &directory,
      std::string_view name
    ) {
        core::vfs::native_file_system files(directory, true);
        CONJURE_TRY_ASSIGN(const std::vector<std::byte> bytes, files.read_file(name));
        std::string text(bytes.size(), '\0');
        std::transform(bytes.begin(), bytes.end(), text.begin(), [](std::byte value) {
            return static_cast<char>(value);
        });
        return text;
    }

    /// <summary>
    /// The file of a runtime component's licence notices the build writes beside the runtime:
    /// THIRD_PARTY_NOTICES.<id>.txt, the id being core::runtime_component_name.
    /// </summary>
    [[nodiscard]] std::string component_notices_file(core::runtime_component component) {
        return std::format("THIRD_PARTY_NOTICES.{}.txt", core::runtime_component_name(component));
    }

    /// <summary>
    /// A runtime component the cook needs, and the first use of the font that needs it (export_font_use::reason_for);
    /// empty when that asset is no font.
    /// </summary>
    struct needed_component {
        assets::cook_runtime_component component = {};
        std::string reason = {};
    };

    /// <summary>
    /// Step 5's runtime components (docs/design/19_ui_system.md 12.1.15): copies from 'source' into 'output' the
    /// library of each component the cook needs ('needed', in id order) and appends its THIRD_PARTY_NOTICES.<id>.txt to
    /// 'notices' (append_notices_fragment). Returns the copied libraries as listings whose file is relative to
    /// 'output' (step 6 reads their identity), and adds a note per component naming the first cooked asset that needs
    /// it, with its reason. A component the engine does not load, or whose library or notices file 'source' lacks, is
    /// EXPORT_FAILED naming copy_runtime, the component and the file; the files copied before it stay.
    /// </summary>
    [[nodiscard]] core::result<std::vector<core::runtime_component_listing>> copy_runtime_components(
      const std::filesystem::path &source,
      const std::filesystem::path &output,
      std::span<const needed_component> needed,
      std::string &notices,
      export_report &report,
      const export_copy_progress &tell
    ) {
        const std::string_view step = export_pipeline::STEP_NAMES[4];
        std::vector<core::runtime_component_listing> shipped = {};
        for (const needed_component &entry : needed) {
            const assets::cook_runtime_component &component = entry.component;
            const auto named = [&component](const detail::runtime_component_row &row) {
                return core::runtime_component_name(row.component) == component.component;
            };
            const auto row =
              std::find_if(detail::RUNTIME_COMPONENT_TABLE.begin(), detail::RUNTIME_COMPONENT_TABLE.end(), named);
            if (row == detail::RUNTIME_COMPONENT_TABLE.end()) {
                return export_error(
                  step,
                  std::format(
                    "'{}' needs the runtime component '{}', which this engine does not ship",
                    component.assetPath,
                    component.component
                  )
                );
            }
            const std::string library = core::dynamic_library::decorate_name(row->library);
            const std::string fragment = component_notices_file(row->component);
            std::error_code probe = {};
            for (const std::string &file : {library, fragment}) {
                if (!std::filesystem::is_regular_file(core::native_path(source / file), probe)) {
                    return export_error(
                      step,
                      std::format(
                        "the runtime component '{}' needs '{}' from the distribution directory '{}', which does not "
                        "hold it; '{}' needs the component, and the game ships it only with its library and its "
                        "licence notices",
                        component.component,
                        file,
                        display_utf8(source),
                        component.assetPath
                      )
                    );
                }
            }
            const core::result<std::string> fragmentText = read_distribution_file(source, fragment);
            if (!fragmentText.has_value()) {
                return export_error(step, fragmentText.get_error());
            }
            CONJURE_TRY(copy_into(step, source / library, output / library, report.copiedFiles, output, tell));
            append_notices_fragment(notices, fragmentText.value());
            shipped.push_back({row->component, std::filesystem::path(library), {}});

            const u64 bytes = std::filesystem::file_size(core::native_path(output / library), probe);
            std::string note = std::format(
              "{} ({} bytes) ships because '{}' needs the runtime component '{}'",
              library,
              probe ? u64{0} : bytes,
              component.assetPath,
              component.component
            );
            if (!entry.reason.empty()) {
                note += std::format(": {}", entry.reason);
            }
            export_note(report, std::move(note));
        }
        return shipped;
    }

    /// <summary>
    /// The warning about the asset 'id' of always_include, listed as 'path', whose type never goes into a pack: a
    /// script, a font file or a licence text, which a font document reads, or a list the editor keeps for itself.
    /// Empty for any other. Its type is known after the cook.
    /// </summary>
    [[nodiscard]] std::string unpacked_type_warning(
      const assets::asset_database &database,
      std::string_view path,
      const assets::asset_id &id
    ) {
        const std::optional<assets::asset_type_id> type = database.type_of(id);
        const assets::asset_type_desc *known = type.has_value() ? database.types().find(*type) : nullptr;
        if (known == nullptr || !has_flag(known->flags, assets::asset_type_flags::EXCLUDE_FROM_PACK)) {
            return {};
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (known->name == scripting::SCRIPT_SOURCE_TYPE_NAME) {
            return std::format(
              "always_include '{}': Scripts can't be packed as files. They are compiled into Game.dll.",
              path
            );
        }
#endif
        if (known->name == ui::UI_CONTRACTS_TYPE_NAME) {
            return std::format("always_include '{}' is a file that is never packed; take it out of the list", path);
        }
        const std::vector<assets::asset_id> users = database.owners_of_side_file(path);
        const std::optional<std::string> user = users.empty() ? std::nullopt : database.asset_path_of(users.front());
        return std::format(
          "always_include '{}' is a file that is never packed by itself; list {} instead",
          path,
          user.has_value() ? std::format("'{}', which uses it,", *user) : std::string("the .font.json that uses it")
        );
    }

    /// <summary>
    /// Takes the content of the modules the export ships into the cook: each has the assets of its first content folder
    /// under modules://<name>/. A folder that does not exist is a warning, and so are the ones after the first. One
    /// that is, holds or lies in the project's assets folder has none there, and the export says nothing: the files of
    /// the assets folder are assets:// assets.
    /// </summary>
    void add_module_content(
      const modules::module_registry &registry,
      assets::cook_settings &cook,
      std::vector<std::string> &warnings
    ) {
        for (const modules::module_id id : registry.load_order()) {
            const modules::module_manifest &manifest = registry.manifest(id);
            if (!ships_with_export(registry, id) || manifest.contentDirectories.empty()) {
                continue;
            }
            cook.rootPrefixes.push_back(std::format("modules://{}/", manifest.name));
            const std::string &folder = manifest.contentDirectories.front();
            if (manifest.contentDirectories.size() > 1) {
                warnings.push_back(std::format(
                  "module '{}' lists {} content folders; only '{}' is cooked",
                  manifest.name,
                  manifest.contentDirectories.size(),
                  folder
                ));
            }
            std::error_code ignored = {};
            if (!std::filesystem::is_directory(core::native_path(content_folder(registry, id)), ignored)) {
                warnings.push_back(std::format(
                  "module '{}' lists the content folder '{}', which does not exist",
                  manifest.name,
                  folder
                ));
            }
        }
    }

    // How many of a refused cook's failures the export's answer names, and how many users and lines of each.
    constexpr usize REFUSAL_FAILURES = 5;
    constexpr usize REFUSAL_USERS = 5;
    constexpr usize REFUSAL_LINES = 3;

    /// <summary>
    /// The first REFUSAL_LINES lines of a failure's message, which has one for each mistake in a document, and how
    /// many more the log has.
    /// </summary>
    [[nodiscard]] std::string refusal_lines(std::string_view message) {
        usize end = message.find('\n');
        for (usize line = 1; line < REFUSAL_LINES && end != std::string_view::npos; ++line) {
            end = message.find('\n', end + 1);
        }
        if (end == std::string_view::npos) {
            return std::string(message);
        }
        const std::string_view rest = message.substr(end + 1);
        const auto more = 1 + std::count(rest.begin(), rest.end(), '\n');
        return std::format("{}\n({} more {} in the log)", message.substr(0, end), more, more == 1 ? "line" : "lines");
    }

    /// <summary>
    /// What the export answers when the cook refused 'failures': the first of them by path, each with what uses the
    /// asset, then the reason and its fix as the cook gives them, and how many more there are. A file is one failure,
    /// whatever it holds: its parts are left out when it failed itself, as a broken model on a fresh checkout does,
    /// and stand together under its path when it is gone, since what names a model names its parts. The cook's log
    /// lines name every one.
    /// </summary>
    [[nodiscard]] std::string cook_refusal_text(
      std::span<const assets::cook_failure> failures,
      const assets::asset_database &database,
      const engine::detail::export_font_use &fontUse
    ) {
        std::vector<assets::asset_id> failed = {};
        for (const assets::cook_failure &failure : failures) {
            failed.push_back(failure.id);
        }
        std::sort(failed.begin(), failed.end());
        std::vector<assets::cook_failure> ordered = {};
        for (const assets::cook_failure &failure : failures) {
            const std::optional<assets::asset_record> record = database.find(failure.id);
            if (!record.has_value() || !record->is_sub_asset()) {
                ordered.push_back(failure);
                continue;
            }
            if (std::binary_search(failed.begin(), failed.end(), record->parentId)) {
                continue;
            }
            const std::optional<assets::asset_record> file = database.find(record->parentId);
            if (!file.has_value() || file->status != assets::asset_record_status::MISSING_SOURCE) {
                ordered.push_back(failure);
                continue;
            }
            const bool isListed = std::any_of(ordered.begin(), ordered.end(), [&file](const auto &listed) {
                return listed.id == file->id;
            });
            if (!isListed) {
                const std::string path = database.asset_path_of(file->id).value_or(std::string());
                ordered.push_back(assets::cook_failure{file->id, path, failure.message});
            }
        }
        std::sort(ordered.begin(), ordered.end(), [](const assets::cook_failure &a, const assets::cook_failure &b) {
            return std::tie(a.assetPath, a.id) < std::tie(b.assetPath, b.id);
        });
        std::string text = std::format(
          "{} cannot be cooked, so nothing was written",
          ordered.size() == 1 ? std::string("1 asset") : std::format("{} assets", ordered.size())
        );
        for (usize index = 0; index < std::min(ordered.size(), REFUSAL_FAILURES); ++index) {
            const assets::cook_failure &failure = ordered[index];
            const std::string name = failure.assetPath.empty() ? failure.id.to_string() : failure.assetPath;
            const std::vector<std::string> users = fontUse.users_of(failure.id);
            std::string usedBy = {};
            for (usize user = 0; user < std::min(users.size(), REFUSAL_USERS); ++user) {
                usedBy += std::format("{}{}", user == 0 ? " (used by " : ", ", users[user]);
            }
            if (users.size() > REFUSAL_USERS) {
                usedBy += std::format(" and {} more", users.size() - REFUSAL_USERS);
            }
            usedBy += users.empty() ? "" : ")";
            text += std::format("\n'{}'{}: {}", name, usedBy, refusal_lines(failure.message));
        }
        if (ordered.size() > REFUSAL_FAILURES) {
            text += std::format("\nand {} more, which the log names", ordered.size() - REFUSAL_FAILURES);
        }
        return text;
    }

    /// <summary>
    /// EXPORT_FAILED when step 5 is to copy shaders and the distribution directory holds no shader index: the
    /// exported game could not draw (code sweep F028).
    /// </summary>
    [[nodiscard]] core::result<void> check_distribution_shaders(const export_settings &settings) {
        if (!settings.copyRuntime || !settings.copyShaders || settings.distributionDirectory.empty()) {
            return core::result<void>::success();
        }
        const std::filesystem::path index = settings.distributionDirectory / SHADERS_DIRECTORY / SHADER_INDEX_NAME;
        std::error_code ignored = {};
        if (std::filesystem::is_regular_file(core::native_path(index), ignored)) {
            return core::result<void>::success();
        }
        return export_error(
          export_pipeline::STEP_NAMES[4],
          std::format(
            "'{}' does not exist, so the exported game could not draw; name the folder of a complete "
            "Distribution build",
            display_utf8(index)
          )
        );
    }

    /// <summary>
    /// The free space on the drive of 'folder'; empty for a drive that does not say, by an error or, as some network
    /// and user-space file systems on Linux do, by a capacity of 0.
    /// </summary>
    [[nodiscard]] std::optional<u64> free_space_at(const std::filesystem::path &folder) {
        std::error_code error = {};
        const std::filesystem::space_info space = std::filesystem::space(core::native_path(folder), error);
        if (error || space.capacity == 0) {
            return std::nullopt;
        }
        return static_cast<u64>(space.available);
    }

    /// <summary>
    /// EXPORT_FAILED naming 'step' when the drive of 'folder' has less than 'needed' bytes free; a drive that does not
    /// say is taken to have them.
    /// </summary>
    [[nodiscard]] core::result<void> check_space_for(
      std::string_view step,
      u64 needed,
      const std::filesystem::path &folder
    ) {
        const std::optional<u64> available = free_space_at(folder);
        if (!available.has_value()) {
            return core::result<void>::success();
        }
        const core::result<void> enough = check_free_space(needed, *available, folder);
        if (!enough.has_value()) {
            return export_error(step, enough.get_error().message());
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// The size of the compiled shaders in 'folder' and the folders below it.
    /// </summary>
    [[nodiscard]] u64 shader_blob_bytes(const std::filesystem::path &folder) {
        const core::result<std::vector<core::vfs::native_entry>> listed = core::vfs::list_native_directory(folder);
        u64 bytes = 0;
        if (listed.has_value()) {
            for (const core::vfs::native_entry &entry : listed.value()) {
                const std::filesystem::path extension = entry.path.extension();
                if (entry.kind == core::vfs::native_entry_kind::DIRECTORY) {
                    bytes += shader_blob_bytes(entry.path);
                } else if (extension == ".dxil" || extension == ".spv") {
                    bytes += size_on_disk(entry.path);
                }
            }
        }
        return bytes;
    }

    /// <summary>
    /// The size of what steps 3 to 5 copy from folders that are there already: the prebuilt SDK, the binaries of the
    /// modules that ship and the runtime with its shaders. An export needs at least that much: the pack, the managed
    /// code that dotnet builds and the runtime components are known only once they are made.
    /// </summary>
    [[nodiscard]] u64 certain_copy_bytes(
      const export_settings &settings,
      const std::filesystem::path &prebuilt,
      bool copiesPrebuilt,
      const modules::module_manager *manager
    ) {
        u64 bytes = 0;
        if (copiesPrebuilt) {
            for (const std::string_view name : MANAGED_SDK_FILES) {
                bytes += size_on_disk(prebuilt / name);
            }
        }
        if (manager != nullptr) {
            const modules::module_registry &registry = manager->registry();
            for (const modules::module_id id : registry.load_order()) {
                if (ships_with_export(registry, id)) {
                    bytes += size_on_disk(modules::module_binary_path(
                      registry.manifest(id),
                      registry.root_directory(id),
                      modules::host_binary_triplet(modules::build_config::DISTRIBUTION)
                    ));
                }
            }
        }
        if (settings.copyRuntime && !settings.distributionDirectory.empty()) {
            const std::filesystem::path &source = settings.distributionDirectory;
            bytes += size_on_disk(source / export_pipeline::runtime_executable_name());
            bytes += size_on_disk(source / core::dynamic_library::decorate_name("conjure_shared"));
            if (settings.copyShaders) {
                bytes += shader_blob_bytes(source / SHADERS_DIRECTORY);
            }
        }
        return bytes;
    }

    /// <summary>
    /// The names of the loaded modules the export ships (ships_with_export), sorted: two calls give the same list
    /// exactly when the same modules ship, whatever order they were loaded in. Empty without a module manager.
    /// </summary>
    [[nodiscard]] std::vector<std::string> shipped_module_names(const modules::module_manager *manager) {
        std::vector<std::string> names = {};
        if (manager == nullptr) {
            return names;
        }
        const modules::module_registry &registry = manager->registry();
        for (const modules::module_id id : registry.load_order()) {
            if (ships_with_export(registry, id)) {
                names.push_back(registry.manifest(id).name);
            }
        }
        std::sort(names.begin(), names.end());
        return names;
    }

    /// <summary>
    /// True when both name one folder, however they spell it; false when either does not exist.
    /// </summary>
    [[nodiscard]] bool is_same_folder(const std::filesystem::path &left, const std::filesystem::path &right) {
        std::error_code missing = {};
        return std::filesystem::equivalent(core::native_path(left), core::native_path(right), missing) && !missing;
    }

    /// <summary>
    /// The sentence that says why the module 'id' of the registry, which is not loaded, stops an export; empty when
    /// it does not. 'required': the project requires it by name or it is the game module. 'projectModules': the
    /// manifests the project loads when it opens (project::module_manifests).
    /// </summary>
    [[nodiscard]] std::string missing_module_reason(
      const modules::module_registry &registry,
      modules::module_id id,
      bool required,
      std::span<const project_module_entry> projectModules
    ) {
        const std::string &name = registry.manifest(id).name;
        if (registry.awaits_reload(id) && registry.state(id) == modules::module_state::UNLOADED) {
            return std::format(
              "module '{}' is not loaded: it went out for the reload of a module it needs, and did not come back",
              name
            );
        }
        switch (registry.state(id)) {
            case modules::module_state::FAILED: {
                return std::format("module '{}' is not loaded: {}", name, registry.last_error(id).message());
            }
            case modules::module_state::FAULTED: {
                return std::format("{}; restart the editor", registry.last_error(id).message());
            }
            case modules::module_state::UNLOADED: {
                if (required) {
                    return std::format("module '{}' is not loaded, and the project requires it", name);
                }
                return {};
            }
            case modules::module_state::DISCOVERED:
            case modules::module_state::RESOLVED: {
                // Somebody looked for modules after the start. Only the project's own load when it opens again.
                const std::filesystem::path &folder = registry.root_directory(id);
                const bool isProjects = std::any_of(
                  projectModules.begin(),
                  projectModules.end(),
                  [&folder](const project_module_entry &entry) {
                      return is_same_folder(entry.manifestPath.parent_path(), folder);
                  }
                );
                if (required || isProjects) {
                    return std::format("module '{}' is not loaded: it came after the project was opened", name);
                }
                return {};
            }
            case modules::module_state::LOADED:
            case modules::module_state::SKIPPED: {
                break;
            }
        }
        return {};
    }

    /// <summary>
    /// The sentence for a manifest the module manager rejected, so that its module is in no registry; empty when the
    /// game misses nothing: the folder is gone or is neither one of 'projectModules' nor a plugin of the engine, a
    /// plugin of the engine has a name the project uses (the project's module stands in for it), or the manifest can
    /// be read and is editor-only or for other platforms.
    /// </summary>
    [[nodiscard]] std::string rejected_module_reason(
      const engine_context &context,
      const modules::discover_rejection &rejection,
      std::span<const project_module_entry> projectModules
    ) {
        const std::filesystem::path folder = rejection.manifest.parent_path();
        const bool isProjects = std::any_of(
          projectModules.begin(),
          projectModules.end(),
          [&folder](const project_module_entry &entry) {
              return is_same_folder(entry.manifestPath.parent_path(), folder);
          }
        );
        const bool isEnginePlugin = context.app != nullptr
          && is_same_folder(folder.parent_path(), context.app->engine_directory() / "plugins")
          && !rejection.reason.is(modules::module_error::DUPLICATE_NAME);
        std::error_code ignored = {};
        const bool isThere = std::filesystem::is_regular_file(core::native_path(rejection.manifest), ignored);
        if ((!isProjects && !isEnginePlugin) || !isThere) {
            return {};
        }
        const core::result<modules::module_manifest> manifest = modules::load_module_manifest(rejection.manifest);
        if (manifest.has_value()) {
            const bool runsHere = has_flag(manifest.value().platforms, modules::host_platform_flag());
            if (manifest.value().editorOnly || !runsHere) {
                return {};
            }
        }
        return std::format(
          "module '{}' is not loaded: its module.json was rejected: {}",
          display_utf8(folder.filename()),
          rejection.reason.to_string()
        );
    }

    /// <summary>
    /// Compares the project's modules with the loaded ones before the export writes anything (code sweep F340): the
    /// export ships what is loaded, so a game would be without the rest. EXPORT_FAILED names each module that failed
    /// to load, did not come back from a reload, is faulted, has a manifest that was rejected, or is not loaded
    /// and required (modules.required, the game module in the project's root), with its reason, and says what helps.
    /// One that was unloaded and is not required was left out by somebody, and is named in 'warnings'. A module for
    /// other platforms, an editor-only one and one that was only found outside the project are not missed. A shipped
    /// module that requires an editor-only one is EXPORT_FAILED too.
    /// </summary>
    [[nodiscard]] core::result<void> check_modules_ship(
      const engine_context &context,
      const project &loaded,
      std::vector<std::string> &warnings
    ) {
        if (context.modules == nullptr) {
            return core::result<void>::success();
        }
        const std::string_view step = export_pipeline::STEP_NAMES[3];
        const std::vector<std::string> &required = loaded.description().modules.required;
        const std::vector<project_module_entry> projectModules = loaded.module_manifests();
        const modules::module_registry &registry = context.modules->registry();
        std::string missing = {};
        for (const modules::module_id id : registry.all()) {
            if (registry.state(id) == modules::module_state::LOADED || !ships_with_export(registry, id)) {
                continue;
            }
            const std::string &name = registry.manifest(id).name;
            const bool isRequired = is_game_module(registry, id, loaded)
              || std::find(required.begin(), required.end(), name) != required.end();
            const std::string reason = missing_module_reason(registry, id, isRequired, projectModules);
            if (!reason.empty()) {
                missing += reason + "; ";
            } else if (registry.state(id) == modules::module_state::UNLOADED) {
                warnings.push_back(std::format(
                  "module '{}' is not loaded, so the export leaves it out; if the game needs it, reopen the project "
                  "and export again",
                  name
                ));
            }
        }
        for (const modules::discover_rejection &rejection : context.modules->rejected_manifests()) {
            const std::string reason = rejected_module_reason(context, rejection, projectModules);
            if (!reason.empty()) {
                missing += reason + "; ";
            }
        }
        if (!missing.empty()) {
            return export_error(
              step,
              missing + "the game would be without what is not loaded: build or repair the module and reopen the "
                "project (an agent can send module.load instead), or take its folder out of the project's module "
                "folders and reopen the project"
            );
        }
        const core::result<void> checked = context.modules->check_export();
        if (!checked.has_value()) {
            return export_error(step, checked.get_error());
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// What ends an export whose modules changed while it ran: names the modules of 'began' that 'now' lacks and
    /// the ones 'now' has on top, so whoever reads it knows which plugin to look at. Both lists are sorted
    /// (shipped_module_names) and differ.
    /// </summary>
    [[nodiscard]] std::string describe_module_change(
      const std::vector<std::string> &began,
      const std::vector<std::string> &now
    ) {
        std::vector<std::string> gone = {};
        std::vector<std::string> added = {};
        std::set_difference(began.begin(), began.end(), now.begin(), now.end(), std::back_inserter(gone));
        std::set_difference(now.begin(), now.end(), began.begin(), began.end(), std::back_inserter(added));
        std::string changes = {};
        if (!gone.empty()) {
            changes = std::format("no longer loaded: {}", core::str::join(gone, ", "));
        }
        if (!added.empty()) {
            const std::string_view separator = gone.empty() ? "" : "; ";
            changes += std::format("{}loaded since it began: {}", separator, core::str::join(added, ", "));
        }
        // A second export ships what is loaded then, so "export again" alone would lead to a game without them.
        const std::string_view advice =
          gone.empty() ? "export again" : "load them again before you export, or the game ships without them";
        return std::format("the project's modules changed while the export ran ({}); {}", changes, advice);
    }

    // The C++ add-ons of a game, which step 1 builds

    /// <summary>
    /// A module of the project that ships with a binary.
    /// </summary>
    struct cpp_addon {
        std::string name = {};
        std::filesystem::path folder = {};
        std::filesystem::path binary = {};      // its Distribution build
        bool hasSources = false;                // false: a finished binary, unless the preset builds it
        bool hasNoBuildType = false;            // distribution_build::UNKNOWN: only a new binary may ship
        bool isAside = false;                   // 'binary' lies at last_build_of() while step 1 builds
        bool marked = false;                    // this step must settle a preset build
        bool interrupted = false;               // the preset must replace an untrusted binary
    };

    /// <summary>
    /// The folder an add-on is built in when the project names no preset.
    /// </summary>
    [[nodiscard]] std::filesystem::path addon_build_folder(const std::filesystem::path &addon) {
        return addon / "build";
    }

    [[nodiscard]] bool has_build_folder(const std::filesystem::path &addon) {
        // The folder alone says nothing: a person may export a game into one of that name.
        std::error_code ignored = {};
        return std::filesystem::is_regular_file(
          core::native_path(addon_build_folder(addon) / "CMakeCache.txt"),
          ignored
        );
    }

    /// <summary>
    /// The C++ add-ons of the project, as their module.json says now: the module in the project's folder, and those in
    /// its module folders that are loaded. Never a plugin of the engine.
    /// </summary>
    [[nodiscard]] core::result<std::vector<cpp_addon>> find_cpp_addons(
      const project &loaded,
      const modules::module_manager *manager
    ) {
        const std::vector<std::string> shipped = shipped_module_names(manager);
        std::vector<cpp_addon> addons = {};
        for (const project_module_entry &entry : loaded.module_manifests()) {
            const core::result<modules::module_manifest> read = modules::load_module_manifest(entry.manifestPath);
            if (!read.has_value()) {
                continue;       // check_modules_ship() says so
            }
            const modules::module_manifest &manifest = read.value();
            const std::filesystem::path folder = entry.manifestPath.parent_path();
            if (manifest.binary.empty() || manifest.editorOnly || manifest.kind == modules::module_kind::ENGINE ||
                !has_flag(manifest.platforms, modules::host_platform_flag())) {
                continue;
            }
            // The builder reads today's files but step 4 can only ship modules known to the open project.
            // A matching name in another folder does not make this add-on one of them.
            if (manager == nullptr || !std::ranges::any_of(manager->registry().all(), [&](modules::module_id id) {
                const auto &registry = manager->registry();
                return registry.manifest(id).name == manifest.name &&
                  is_same_folder(registry.root_directory(id), folder);
            })) {
                return export_error(export_pipeline::STEP_NAMES[0], std::format(
                  "The C++ add-on '{}' was added while the project was open. Open the project again, then export.",
                  manifest.name
                ));
            }
            if (!is_same_folder(folder, loaded.root_directory()) &&
                !std::ranges::binary_search(shipped, manifest.name)) {
                continue;
            }
            std::error_code ignored = {};
            addons.push_back({
              .name = manifest.name,
              .folder = folder,
              .binary = modules::module_binary_path(
                manifest,
                folder,
                modules::host_binary_triplet(modules::build_config::DISTRIBUTION)
              ),
              .hasSources = has_build_folder(folder)
                || std::filesystem::is_regular_file(core::native_path(folder / "CMakeLists.txt"), ignored),
            });
        }
        return addons;
    }

    /// <summary>
    /// What step 1 tells cmake, one command after the other: one for all add-ons when the project names a preset, else
    /// one for each that has sources. EXPORT_FAILED naming the first whose build nobody has set up.
    /// </summary>
    [[nodiscard]] core::result<std::vector<std::vector<std::string>>> addon_builds(
      const project &loaded,
      std::span<const cpp_addon> addons
    ) {
        const bool usesPreset = !build_preset_of(loaded).empty();
        std::vector<std::vector<std::string>> commands = {};
        for (const cpp_addon &addon : addons) {
            if (usesPreset ? !commands.empty() : !addon.hasSources) {
                continue;
            }
            auto arguments = addon_build_arguments(loaded, addon.name, addon.folder, "Distribution");
            if (!arguments.has_value()) {
                return export_error(export_pipeline::STEP_NAMES[0], arguments.get_error().message());
            }
            commands.push_back(std::move(arguments).value());
        }
        return commands;
    }

    /// <summary>
    /// The cause when the CMake build of what 'names' lists has no Distribution configuration. It names both, since the
    /// editor builds in the same folder: a build with Distribution alone would leave the editor with an old add-on.
    /// </summary>
    [[nodiscard]] core::error no_distribution_build(std::string_view names) {
        return export_error(
          export_pipeline::STEP_NAMES[0],
          std::format(
            "CMake made no Distribution build of the C++ add-on '{}'. Its CMake build needs both the Development and "
            "the Distribution configuration. Use the generator Ninja Multi-Config or Visual Studio, then export again.",
            names
          )
        );
    }

    /// <summary>
    /// The cause when cmake ended well and the Distribution build of 'addon' is not there. 'preset' is empty when the
    /// add-on was built in its own folder.
    /// </summary>
    [[nodiscard]] core::error missing_addon_build(std::string_view preset, const cpp_addon &addon) {
        if (addon.hasNoBuildType) {
            return export_error(
              export_pipeline::STEP_NAMES[0],
              std::format(
                "CMake's build of the C++ add-on '{}' ended without a new '{}'. Its build folder was set up without a "
                "configuration, so it may have made no Distribution build. Use the generator Ninja Multi-Config or "
                "Visual Studio, or check \"binary\" in the add-on's module.json, then export again.",
                addon.name,
                display_utf8(addon.binary)
              )
            );
        }
        if (preset.empty()) {
            return export_error(
              export_pipeline::STEP_NAMES[0],
              std::format(
                "CMake's build of the C++ add-on '{}' ended without '{}'. Check \"binary\" in the add-on's "
                "module.json and the folder its CMake build writes to, then export again.",
                addon.name,
                display_utf8(addon.binary)
              )
            );
        }
        // The preset may leave the add-on out, or be one for another configuration: nothing here tells which.
        return export_error(
          export_pipeline::STEP_NAMES[0],
          std::format(
            "The CMake preset '{}' made no Distribution build of the C++ add-on '{}'. Add the add-on to that build, "
            "and check that it offers both the Development and the Distribution configuration, as the generators "
            "Ninja Multi-Config and Visual Studio do.{}",
            preset,
            addon.name,
            addon.isAside
              ? " To ship the finished binary as it is, remove CMakeLists.txt from the add-on's folder."
              : ""
          )
        );
    }

    /// <summary>
    /// The value of an entry of a CMakeCache.txt, whose lines are NAME:TYPE=VALUE. Empty for none.
    /// </summary>
    [[nodiscard]] std::string_view cache_entry(std::string_view cache, std::string_view name) {
        const std::string start = std::format("{}:", name);
        for (const std::string_view line : core::str::split_lines(cache)) {
            const usize equals = line.find('=');
            if (line.starts_with(start) && equals != std::string_view::npos) {
                return core::str::trim(line.substr(equals + 1));
            }
        }
        return "";
    }

    /// <summary>
    /// What an add-on's own build folder does when it is told to build Distribution.
    /// </summary>
    enum class distribution_build : u8 {
        OFFERED,    // builds it, or fails by itself without that configuration
        MISSING,    // ends well with another configuration
        UNKNOWN     // set up without a configuration; the CMakeLists.txt may choose Distribution
    };

    /// <summary>
    /// What the cache of the build that CMake has configured for 'addon' says. EXPORT_FAILED when that was for another
    /// folder, as in a copied project: its files name the other folder, and would build the add-on there.
    /// </summary>
    [[nodiscard]] core::result<distribution_build> may_build_distribution(const cpp_addon &addon) {
        const std::filesystem::path folder = addon_build_folder(addon.folder);
        core::vfs::native_file_system files(folder, true);
        const core::result<std::string> read = files.read_text_file("CMakeCache.txt");
        if (!read.has_value()) {
            return export_error(export_pipeline::STEP_NAMES[0], read.get_error());
        }
        const std::string &cache = read.value();
        const std::string_view configured = cache_entry(cache, "CMAKE_CACHEFILE_DIR");
        const std::u8string setUpFor(configured.begin(), configured.end());
        if (!configured.empty() && (!core::str::is_valid_utf8(configured) || !is_same_folder(setUpFor, folder))) {
            return export_error(
              export_pipeline::STEP_NAMES[0],
              std::format(
                "The build folder of the C++ add-on '{}' was set up for another folder. Configure it again, then "
                "export.",
                addon.name
              )
            );
        }
        const std::string_view generator = cache_entry(cache, "CMAKE_GENERATOR");
        if (generator == "Ninja Multi-Config" || generator.starts_with("Visual Studio")) {
            // They fail by themselves without it (addon_build_error). The cache can't tell: a CMakeLists.txt that sets
            // its configurations as a plain variable leaves CMake's own list there.
            return distribution_build::OFFERED;
        }
        // Ninja and Makefiles build the one configuration they were set up for, whatever they are told.
        const bool isXcode = generator == "Xcode";
        const std::string_view offered =
          cache_entry(cache, isXcode ? "CMAKE_CONFIGURATION_TYPES" : "CMAKE_BUILD_TYPE");
        if (offered.empty() && !isXcode) {
            return distribution_build::UNKNOWN;
        }
        const bool isOffered =
          std::ranges::any_of(core::str::split(offered, ';'), [](std::string_view configuration) {
              return core::str::iequals(configuration, "Distribution");
          });
        return isOffered ? distribution_build::OFFERED : distribution_build::MISSING;
    }

    /// <summary>
    /// EXPORT_FAILED naming the first add-on with sources whose own build folder was set up for another folder or has
    /// no Distribution configuration. The binary of an earlier build would ship as the new one. Notes the add-ons where
    /// that is not known.
    /// </summary>
    [[nodiscard]] core::result<void> check_addon_configurations(std::span<cpp_addon> addons) {
        for (cpp_addon &addon : addons) {
            if (!addon.hasSources) {
                continue;
            }
            CONJURE_TRY_ASSIGN(const distribution_build offered, may_build_distribution(addon));
            if (offered == distribution_build::MISSING) {
                return no_distribution_build(addon.name);
            }
            addon.hasNoBuildType = offered == distribution_build::UNKNOWN;
        }
        return core::result<void>::success();
    }

    /// <summary>
    /// The error of a cmake that failed: 'error', or what is missing when the build is not set up, since CMake's own
    /// words say little to a person. 'command' is what cmake was told and 'output' what it printed.
    /// </summary>
    [[nodiscard]] core::error addon_build_error(
      core::error error,
      std::span<const std::string> command,
      std::string_view output,
      std::span<const cpp_addon> addons
    ) {
        const auto says = [&output](std::string_view text) { return output.find(text) != std::string_view::npos; };
        // Ninja Multi-Config, and Visual Studio. A verbose build prints the name of Ninja's file too.
        if (says("loading 'build-Distribution.ninja'") || says("MSB8013")) {
            const bool usesPreset = command[1] == "--preset";
            std::vector<std::string> names = {};
            for (const cpp_addon &addon : addons) {
                if (addon.hasSources && (usesPreset || command[1] == display_utf8(addon_build_folder(addon.folder)))) {
                    names.push_back(addon.name);
                }
            }
            return no_distribution_build(core::str::join(names, "', '"));
        }
        if (says("No such build preset") || says("Could not read presets")) {
            return export_error(
              export_pipeline::STEP_NAMES[0],
              std::format(
                "CMake can't use the build preset '{}' for the game's C++ add-on. Set it up in CMakePresets.json in "
                "the project's folder, or correct \"extensions\": {{\"build\": ...}} in the project file, then export "
                "again.",
                command.size() > 2 ? command[2] : std::string()
              )
            );
        }
        // A build folder that is not there or empty, in the words of CMake itself.
        if (output.starts_with("Error: ") && (says("is not a directory") || says("CMakeCache.txt"))) {
            return export_error(
              export_pipeline::STEP_NAMES[0],
              "The CMake build of the game's C++ add-on is not set up on this computer. Configure it with CMake once, "
              "then export again."
            );
        }
        if (const auto advice = addon_toolchain_advice(output); !advice.empty()) {
            return export_error(export_pipeline::STEP_NAMES[0], std::string(advice));
        }
        return error;
    }

    /// <summary>
    /// Removes a binary. A linker that is just being killed, or a virus scanner, may hold it for a moment longer.
    /// </summary>
    [[nodiscard]] core::result<void> remove_binary(const std::filesystem::path &binary) {
        constexpr f64 LIMIT_SECONDS = 0.5;
        constexpr f64 PAUSE_SECONDS = 0.05;
        core::steady_clock clock = {};
        const f64 end = clock.now_seconds() + LIMIT_SECONDS;
        core::result<void> removed = core::vfs::remove_native_entry(binary);
        while (!removed.has_value() && clock.now_seconds() < end) {
            clock.sleep_until(clock.now_seconds() + PAUSE_SECONDS);
            removed = core::vfs::remove_native_entry(binary);
        }
        return removed;
    }

    /// <summary>
    /// Where the last Distribution build of an add-on lies while only a new one may ship: outside the folder that
    /// ships.
    /// </summary>
    [[nodiscard]] std::filesystem::path last_build_of(const std::filesystem::path &binary) {
        std::filesystem::path name = "last_";
        name += binary.filename();
        return binary.parent_path().parent_path() / name;
    }

    // Outside the directory copied into the game. An empty file also covers a preset's first build,
    // when there is no last_ binary to tell the next editor that the build never finished.
    [[nodiscard]] std::filesystem::path preset_marker(const cpp_addon &addon) {
        std::filesystem::path name = ".conjure-building-";
        name += addon.binary.filename();
        return addon.binary.parent_path().parent_path() / name;
    }

    [[nodiscard]] std::filesystem::path unfinished_build(const cpp_addon &addon) {
        std::filesystem::path name = ".conjure-unfinished-";
        name += addon.binary.filename();
        return addon.binary.parent_path().parent_path() / name;
    }

    [[nodiscard]] core::error interrupted_build(
      const cpp_addon &addon, bool builds, std::string_view attempted = {}
    ) {
        const auto file = display_utf8(addon.binary);
        const auto marker = display_utf8(preset_marker(addon));
        if (!attempted.empty()) {
            return export_error(export_pipeline::STEP_NAMES[0], std::format(
              "The preset '{}' did not write the C++ add-on '{}' again after its build was interrupted. "
              "Add it to the preset, or put a finished file at '{}' and delete '{}'.",
              attempted, addon.name, file, marker
            ));
        }
        const auto advice = builds ?
          "Name a CMake build preset that builds it in the project file, then export again." :
          "Export again with buildNativeModule set to true and a preset that builds it.";
        return export_error(export_pipeline::STEP_NAMES[0], std::format(
          "The last build of the C++ add-on '{}' was interrupted, so its file may be incomplete. {} "
          "Or build it yourself, put the finished file at '{}', and delete '{}'.",
          addon.name, advice, file, marker
        ));
    }

    [[nodiscard]] core::error marker_error(
      const cpp_addon &addon, std::string_view action, const core::error &reason
    ) {
        return export_error(export_pipeline::STEP_NAMES[0], std::format(
          "Could not {} '{}' for the C++ add-on '{}'. Check access to its bin folder and try again. {}",
          action, display_utf8(preset_marker(addon)), addon.name, reason.message()
        ));
    }

    [[nodiscard]] core::result<bool> preset_interrupted(const cpp_addon &addon) {
        const auto path = preset_marker(addon);
        const auto kind = entry_at(path);
        if (!kind) {
            return marker_error(addon, "check", kind.get_error());
        }
        if (!kind->has_value()) {
            return false;
        }
        if (**kind == entry_kind::REGULAR_FILE) {
            const auto file = core::vfs::identify_native_file(path);
            if (!file) {
                return marker_error(addon, "check", file.get_error());
            }
            if (file->size == 0) {
                return true;
            }
        }
        return export_error(export_pipeline::STEP_NAMES[0], std::format(
          "The C++ add-on '{}' needs '{}' for its build. Move the file or folder at that path away and try again.",
          addon.name, display_utf8(path)
        ));
    }

    [[nodiscard]] bool usable_backup(entry_kind kind) {
        return kind == entry_kind::REGULAR_FILE || kind == entry_kind::LINK;
    }

    // Only under the add-on lock. A running preset also has markers and must not be called interrupted.
    [[nodiscard]] core::result<void> check_interrupted_builds(std::span<const cpp_addon> addons, bool builds) {
        for (const cpp_addon &addon : addons) {
            CONJURE_TRY_ASSIGN(const bool marked, preset_interrupted(addon));
            if (marked) {
                CONJURE_TRY_ASSIGN(const auto backup, entry_at(last_build_of(addon.binary)));
                if (!backup || !usable_backup(*backup)) {
                    return interrupted_build(addon, builds);
                }
            }
        }
        return core::result<void>::success();
    }

    [[nodiscard]] core::result<void> clear_marker(const cpp_addon &addon) {
        const auto cleared = remove_binary(preset_marker(addon));
        if (!cleared) {
            return marker_error(addon, "delete", cleared.get_error());
        }
        return core::result<void>::success();
    }

    // A crash between these operations leaves the backup, with or without its marker. Both recover.
    [[nodiscard]] core::result<void> restore_backup(const cpp_addon &addon, bool marked) {
        CONJURE_TRY(remove_binary(addon.binary));
        if (marked) {
            CONJURE_TRY(clear_marker(addon));
        }
        return core::vfs::move_native_entry(last_build_of(addon.binary), addon.binary);
    }

    // With no trusted backup, keep the latest file under its marker. Never put it in last_.
    [[nodiscard]] core::result<void> recover_unfinished(const cpp_addon &addon) {
        const auto spare = unfinished_build(addon);
        CONJURE_TRY_ASSIGN(const auto left, entry_at(spare));
        if (!left) {
            return core::result<void>::success();
        }
        if (!usable_backup(*left)) {
            return export_error(export_pipeline::STEP_NAMES[0], std::format(
              "Move '{}' out of the bin folder of the C++ add-on '{}' and try again.", display_utf8(spare), addon.name
            ));
        }
        CONJURE_TRY_ASSIGN(const auto current, entry_at(addon.binary));
        if (current) {
            return remove_binary(spare);
        }
        return core::vfs::move_native_entry(spare, addon.binary);
    }
}

/*===========================================================================*/
/*===========================================================================*/
// The person confirms the contents of a particular folder, even if a later frame repeats the
// request. Check again before the swap. The export's own staging folder comes and goes meanwhile.
struct export_review::destination {
    std::filesystem::path path = {};
    core::vfs::native_file_identity root = {};
    startup_files files = {};

    [[nodiscard]] core::status verify(const std::filesystem::path &folder) const {
        const auto now = core::vfs::identify_native_directory(folder);
        if (path != folder || !now.has_value() || now->volume != root.volume || now->file != root.file) {
            return core::make_error(
              core::error_code::IO_FAILURE,
              "The export folder '{}' has changed. Check its contents and export again.",
              display_utf8(folder)
            );
        }
        return files.verify(folder, true);
    }
};

// Work a window can poll. The worker owns its call stack, captured inputs, and the step's output until
// join. Only the progress and the batch a worker hands back to main are shared while it is running.
namespace {
    class export_pieces final {
        private:
            mutable std::mutex mMutex = {};
            std::condition_variable mResume = {};
            std::atomic<bool> mStopping = false;
            std::atomic<bool> mDone = false;
            export_piece mPiece = {};
            std::function<void(usize)> mOperation = {};
            usize mNext = 0;
            usize mCount = 0;
            core::status mResult = core::status::success();
            std::optional<core::jobs::dedicated_thread> mWorker = {};

        public:
            ~export_pieces() {
                stop();
                mWorker.reset();
            }

            void start(std::function<core::status()> work) {
                mWorker.emplace("Export", [this, work = std::move(work)](std::stop_token) {
                    mResult = work();
                    mDone.store(true);
                });
            }

            void stop() {
                const std::lock_guard lock(mMutex);
                mStopping.store(true);
                mResume.notify_one();
            }

            bool stopped() const {
                return mDone.load();
            }

            bool tell(const export_piece &piece) {
                const std::lock_guard lock(mMutex);
                mPiece = piece;
                return !mStopping.load();
            }

            export_piece progress() const {
                const std::lock_guard lock(mMutex);
                return mPiece;
            }

            // The worker suspends here while main inspects the blobs or checks and publishes new sidecars.
            // Nothing waits on a worker while drawing. A stop wakes the producer even on editor shutdown.
            bool on_main(usize count, const std::function<void(usize)> &operation) {
                if (count == 0 || mStopping.load()) {
                    return !mStopping.load();
                }
                std::unique_lock lock(mMutex);
                mOperation = operation;
                mNext = 0;
                mCount = count;
                mResume.wait(lock, [this] { return mNext == mCount || mStopping.load(); });
                mOperation = {};
                return !mStopping.load();
            }

            std::optional<core::status> poll(const std::function<bool()> &more) {
                if (mDone.load()) {
                    mWorker->join();
                    return std::move(mResult);
                }
                std::unique_lock lock(mMutex);
                while (!mStopping.load() && mNext < mCount) {
                    // Only main can call stop or poll. The producer cannot resume until the count advances.
                    lock.unlock();
                    mOperation(mNext);
                    lock.lock();
                    ++mNext;
                    mPiece.done = mNext;
                    if (mNext == mCount) {
                        mResume.notify_one();
                        break;
                    }
                    if (more && !more()) {
                        break;
                    }
                }
                return std::nullopt;
            }

            assets::cook_control control() {
                assets::cook_control hooks = {};
                hooks.progress = [this](assets::cook_part part, u64 done, u64 total) {
                    using part_type = assets::cook_part;
                    switch (part) {
                        case part_type::SCANNING: return tell({"Scanning files", done, total});
                        case part_type::IMPORTING: return tell({"Importing assets", done, total});
                        case part_type::FINDING: return tell({"Finding assets", done, total});
                        case part_type::READING: return tell({"Reading assets", done, total});
                        case part_type::INSPECTING: return tell({"Checking assets", done, total});
                        case part_type::PACKING: return tell({"Packing assets", done, total});
                        case part_type::WRITING: return tell({"Writing the pack", done, total, true});
                        case part_type::METADATA: return tell({"Saving asset details", done, total});
                    }
                    return false;
                };
                hooks.main = [this](usize count, const std::function<void(usize)> &operation) {
                    return on_main(count, operation);
                };
                return hooks;
            }
    };
}

// export_run::state
// What a run keeps between two calls of export_run::advance(): the locals of the one function the six steps used to
// be, the piece of work that is next and the tool that is running. Each piece is a function that returns the error
// that ends the export.
struct export_run::state {
    // The pieces a run is made of, in order, and DONE once it has ended. A step that runs tools has a piece that
    // starts one and is visited again when the tool has ended.
    enum class phase : u8 {
        BUILD_MODULE,       // step 1: starts the next cmake, or has nothing to build
        COOK,               // step 2
        MANAGED_SDK,        // step 3: the prebuilt SDK
        MANAGED_BEGIN,      // the Conjure.Ui reference, the staging directory, the commands
        MANAGED_COMMANDS,   // step 3: starts the next dotnet command
        MANAGED_END,        // step 3: removes the staging directory and the documentation files
        MODULES,            // step 4
        RUNTIME,            // step 5
        PROJECT,            // step 6: writes project.json
        CHECK_STARTUP,      // step 6: may run the staged player before replacing anything
        MOVE,               // step 6: brings the finished export into the chosen folder
        DONE
    };

    core::stopwatch watch = {};
    export_report report = {};
    export_settings settings = {};
    progress_fn progress = {};
    // Copies taken at begin(): a host that advances the run over its frames may change its project and its
    // configuration between two calls.
    project loaded = {};
    engine_config config = {};
    assets::asset_database *assetDatabase = nullptr;
    core::jobs::job_system *jobs = nullptr;
    modules::module_manager *moduleManager = nullptr;       // nullptr: step 4 has nothing to do
    std::filesystem::path folder = {};                      // the one the user chose, untouched until the move
    std::vector<std::filesystem::path> createdFolders = {}; // of 'folder', by begin(): a failed export removes them
    std::vector<std::filesystem::path> sources = {};        // the folders the export reads from
    std::optional<export_folder> work = {};                 // made by step 2
    std::filesystem::path output = {};                      // where the steps write: work->output()
    std::optional<std::filesystem::path> fileInUse = {};    // what the move waits for
    std::string waitingFor = {};                            // export_run::waiting_for()
    std::filesystem::path artifacts = {};                   // empty: step 3 compiles in its staging directory
    std::filesystem::path prebuilt = {};
    // Step 2 sets them: step 5 ships the runtime components the cook needs, and step 6 names the default family and
    // the engine font's fallback only when the pack holds the font for them (19 12.8).
    bool defaultFontCooked = false;
    bool engineFallbackCooked = false;
    std::vector<needed_component> neededComponents = {};
    // The modules that ship, as begin() found them (shipped_module_names): step 2 and step 4 fail when they are no
    // longer these.
    std::vector<std::string> shippingModules = {};
    // What the tools of step 1, and then of step 3, are told. nextCommand is the first that has not ended.
    std::vector<std::vector<std::string>> commands = {};
    usize nextCommand = 0;
    std::vector<cpp_addon> addons = {};                     // also when step 1 builds none
    core::file_lock addonLock = {};                         // lock_addon_builds(), until step 4 has copied them
    // Step 3: where the managed code goes (empty when the step publishes none) and what its dotnet commands import
    // from.
    std::filesystem::path managed = {};
    std::optional<managed_export_staging> staging = {};
    // The scripts as step 2 found them, before it packed the assets: step 3 builds them later.
    std::vector<script_stamp> scriptsAtCook = {};
    std::vector<project_script> scripts = {};
    engine::detail::export_script_types scriptTypes = {};
    std::vector<std::string> warningsAfterScriptBuild = {};
    std::string scriptsFolder = {};                         // the folder step 3's build is checked against, or empty
    // Steps 4 and 5 set them: step 6 lists them as runtime components.
    std::vector<std::filesystem::path> moduleBinaries = {};
    std::vector<core::runtime_component_listing> shippedComponents = {};
    phase current = phase::BUILD_MODULE;
    std::optional<tool_run> tool = {};                      // the tool 'current' started and waits for
    std::string programIdentity = {};
    std::optional<export_startup> startup = {};
    std::shared_ptr<const export_review::destination> confirmed = {};
    bool reviewing = false;
    bool moveTold = false;                                  // that the checked game goes to its place
    std::optional<core::error> endedBy = {};                // what ended the run before its last step
    bool resultTaken = false;
    std::unique_ptr<assets::cook_snapshot> capture = {};
    std::unique_ptr<export_pieces> pieces = {};   // joined before anything its worker borrows goes

    /// <summary>
    /// Tells the progress callback and the log that the step STEP_NAMES[index] is next.
    /// </summary>
    void announce(usize index);

    /// <summary>
    /// The index in STEP_NAMES of the step 'current' belongs to; STEP_NAMES.size() once the run has ended.
    /// </summary>
    [[nodiscard]] usize step_index() const noexcept;

    /// <summary>
    /// Ends the step 'current' belongs to. Code sweep F080 (e): the report lists it as one that did work or as one
    /// that the settings or the project left nothing to do. Then 'next' is current, and the step it belongs to is
    /// announced; after the last step the run ends, with "done" announced and the summary logged.
    /// </summary>
    void end_step(phase next, bool didWork);

    /// <summary>
    /// The warnings that have no step yet came up in this one. They are logged here, and nowhere else.
    /// </summary>
    void name_warnings(std::string_view step);

    /// <summary>
    /// Sets 'waitingFor', and logs a new one.
    /// </summary>
    void tell_waiting(std::string text);

    [[nodiscard]] core::result<void> build_module();        // step 1

    /// <summary>
    /// Puts back each last Distribution build that an editor which died in step 1 left aside. Asked before every
    /// export, as one that builds nothing copies the last build too.
    /// </summary>
    [[nodiscard]] core::result<void> recover_last_builds();

    /// <summary>
    /// Takes the last Distribution build out of the way where nobody knows the configuration: of each add-on with a
    /// preset, whose folder is not known, else of those with cpp_addon::hasNoBuildType. A build of another
    /// configuration ignores the one it is told and succeeds: the old binary would ship as the new one.
    /// </summary>
    [[nodiscard]] core::result<void> set_last_builds_aside(bool usesPreset);

    /// <summary>
    /// Checks that each add-on step 1 built is there, and tells of those that ship as the finished binary they are.
    /// </summary>
    [[nodiscard]] core::result<void> check_addon_builds(std::string_view preset);

    /// <summary>
    /// Afterwards: with 'built' the old binaries go, and without it they are back in their places. A warning names one
    /// that could not be put back.
    /// </summary>
    void settle_last_builds(bool built);

    [[nodiscard]] core::status cook(bool windowed);
    [[nodiscard]] core::status cook_assets(assets::cook_settings cook, std::vector<std::string> warnings);
    [[nodiscard]] core::status finish_cook();
    using copy_operation = std::function<core::status(const export_copy_progress &)>;
    [[nodiscard]] core::status copy_files(bool windowed, std::string_view action, copy_operation operation);
    [[nodiscard]] core::status copy_sdk(bool windowed);
    [[nodiscard]] core::result<void> begin_managed();       // step 3
    [[nodiscard]] core::result<void> start_managed_command();
    [[nodiscard]] core::result<void> end_managed();
    [[nodiscard]] core::result<void> check_compiled_scripts();

    /// <summary>
    /// Warns about the scripts that are not in the game, with the reason of each.
    /// </summary>
    void name_uncompiled_scripts(std::span<const project_script> leftOut);

    [[nodiscard]] core::status export_modules(bool windowed);   // step 4
    [[nodiscard]] core::status finish_modules();
    [[nodiscard]] core::status copy_runtime(const export_copy_progress &tell);   // step 5
    [[nodiscard]] core::status finish_copy();
    [[nodiscard]] core::result<void> write_project();       // step 6

    /// <summary>
    /// The end of step 6: moves the finished export from 'output' into 'folder'. While something holds a file it
    /// replaces, nothing moves: with POLL 'fileInUse' and 'waitingFor' say so and the next visit asks again, with BLOCK
    /// that is the error.
    /// </summary>
    [[nodiscard]] core::result<void> move_into_place(export_wait wait);

    /// <summary>
    /// EXPORT_FAILED naming 'step' and the modules that came or went when the modules that ship are no longer the
    /// ones the export began with. run() takes its steps without a frame between them, so no module request is
    /// applied while it works. A host that advances the run over its frames may have loaded or unloaded a module
    /// meanwhile (a tool of step 1 can run for minutes), and a game must not ship without a module its content
    /// counts on, or with one the export never checked.
    /// </summary>
    [[nodiscard]] core::result<void> check_modules(std::string_view step) const;

    /// <summary>
    /// Looks at the running tool, if there is one, and returns when it has not ended and 'wait' is POLL. Otherwise
    /// runs pieces until one starts a tool, a step ends or the run ends. A tool or a piece that fails ends the run
    /// with its error. Nothing once the run has ended.
    /// </summary>
    void advance(export_wait wait, const std::function<bool()> &more = {});

    /// <summary>
    /// Ends the run with 'error': the running tool is killed with what it started, then step 3's staging directory
    /// is removed if nothing holds it any more, and what the export wrote; no later piece runs.
    /// </summary>
    void fail(core::error error);
};


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

export_pipeline::export_pipeline(engine_context &context) :
    mContext(&context) {}

export_pipeline::~export_pipeline() {}

export_run::export_run(std::unique_ptr<state> initial) :
    mState(std::move(initial)) {
    CONJURE_ASSERT(mState != nullptr, "export_run needs the state export_pipeline::begin() builds");
}

export_run::~export_run() {
    cancel();
}


/*===========================================================================*/
/*===========================================================================*/
// Names

std::string export_pipeline::runtime_executable_name() {
#if CONJURE_PLATFORM_WINDOWS
    return "conjure_runtime.exe";
#else
    return "conjure_runtime";
#endif
}

bool conjure::engine::is_safe_tool_argument(std::string_view text) noexcept {
    if (text.empty() || text.front() == '-') {
        return false;
    }
    return std::ranges::all_of(text, [](char character) {
        return core::str::is_alnum(character) || character == '_' || character == '-' || character == '.';
    });
}

std::string_view conjure::engine::addon_toolchain_advice(std::string_view output) {
    // Ninja inherits the editor's paths to headers and libraries. MSBuild sets them up itself
    // and names the .vcxproj in each error, so leave those diagnostics to the project.
    if (std::getenv("INCLUDE") != nullptr || output.find(".vcxproj") != std::string_view::npos) {
        return {};
    }
    constexpr std::array<std::string_view, 5> SIGNS = {"C1083", "LNK1104", "LNK1158", "LNK1181", "RC Pass 1"};
    for (const auto sign : SIGNS) {
        if (output.find(sign) != std::string_view::npos) {
            return "This C++ add-on needs the Visual Studio build tools. Start the editor from a Developer Command "
              "Prompt or set up the add-on with the Visual Studio generator, then try again.";
        }
    }
    return {};
}

core::result<std::vector<std::string>> conjure::engine::addon_build_arguments(
  const project &loaded,
  std::string_view name,
  const std::filesystem::path &folder,
  std::string_view configuration
) {
    const std::string preset = build_preset_of(loaded);
    if (!preset.empty()) {
        if (!is_safe_tool_argument(preset)) {
            return core::make_error(
              core::error_code::INVALID_STATE,
              "\"extensions\": {{\"build\": ...}} in {} names a CMake build preset with characters other than letters, "
              "digits, '_', '-', and '.'",
              loaded.file_name()
            );
        }
        return std::vector<std::string>{"--build", "--preset", preset, "--config", std::string(configuration)};
    }
    if (has_build_folder(folder)) {
        return std::vector<std::string>{
          "--build",
          display_utf8(addon_build_folder(folder)),
          "--config",
          std::string(configuration)
        };
    }
    return core::make_error(
      core::error_code::INVALID_STATE,
      "The build of the C++ add-on '{}' is not set up. Configure it with CMake into '{}', or name a CMake build preset "
      "in {} with \"extensions\": {{\"build\": \"<preset>\"}}, then try again.",
      name,
      display_utf8(addon_build_folder(folder)),
      loaded.file_name()
    );
}

core::result<core::file_lock> conjure::engine::lock_addon_builds(const project &loaded) {
    const std::filesystem::path folder = loaded.root_directory() / ".conjure";
    const core::result<void> made = core::vfs::create_native_directory(folder);
    if (!made.has_value() && made.get_error().generic_code() != core::error_code::ALREADY_EXISTS) {
        return made.get_error();
    }
    core::result<core::file_lock> lock =
      core::file_lock::try_acquire(folder / "addon_build.lock", core::file_lock_open::CREATE);
    if (!lock.has_value() && lock.get_error().generic_code() == core::error_code::UNSUPPORTED) {
        return core::file_lock();
    }
    if (lock.has_value() && !lock.value().held()) {
        return core::error(
          core::error_code::INVALID_STATE,
          "A C++ add-on of this project is being built. Try again when that is done."
        );
    }
    return lock;
}

std::vector<std::string_view> export_pipeline::steps_with_work(
  const project &loaded,
  const modules::module_manager *manager,
  bool buildsModule
) {
    bool ships = false;
    if (manager != nullptr) {
        const auto &registry = manager->registry();
        ships = std::ranges::any_of(registry.load_order(), [&](modules::module_id id) {
            return ships_with_export(registry, id);
        });
    }
    // An add-on whose build is not set up is there too: the export is refused because of this step.
    const auto addons = find_cpp_addons(loaded, manager);
    bool buildsAddons = buildsModule;
    if (buildsModule && addons.has_value()) {
        const auto builds = addon_builds(loaded, addons.value());
        buildsAddons = !builds.has_value() || !builds.value().empty();
    }
    std::vector<std::string_view> steps = {};
    const std::array<bool, STEP_NAMES.size()> works = {
        buildsAddons, true, loaded.description().scripting.enabled, ships, true, true
    };
    for (usize index = 0; index < works.size(); ++index) {
        if (works[index]) {
            steps.push_back(STEP_NAMES[index]);
        }
    }
    return steps;
}

std::vector<std::string> export_pipeline::runtime_component_files() {
    std::vector<std::string> files = {};
    files.reserve(detail::RUNTIME_COMPONENT_TABLE.size() * 2);
    for (const detail::runtime_component_row &row : detail::RUNTIME_COMPONENT_TABLE) {
        files.push_back(core::dynamic_library::decorate_name(row.library));
        files.push_back(component_notices_file(row.component));
    }
    return files;
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::result<export_report> export_pipeline::run(const export_settings &settings, const progress_fn &progress) {
    CONJURE_TRY_ASSIGN(const std::unique_ptr<export_run> active, begin(settings, progress));
    while (!active->finished()) {
        active->advance(export_wait::BLOCK);
    }
    return active->take_result();
}

bool export_run::finished() const noexcept {
    return mState->current == state::phase::DONE;
}

std::string_view export_run::current_step() const noexcept {
    if (mState->current == state::phase::CHECK_STARTUP) {
        return "check_startup";
    }
    return finished() ? std::string_view("done") : export_pipeline::STEP_NAMES[mState->step_index()];
}

std::string_view export_run::waiting_for() const noexcept {
    return mState->waitingFor;
}

const export_startup_check &export_run::startup_check() const noexcept {
    return mState->report.startupCheck;
}

void export_run::advance(export_wait wait) {
    mState->advance(wait);
}

void export_run::advance_frame(export_wait wait, const std::function<bool()> &more) {
    mState->advance(wait, more);
}

export_piece export_run::piece() const {
    return mState->pieces ? mState->pieces->progress() : export_piece{};
}

void export_run::cancel_frame() {
    if (mState->pieces) {
        mState->pieces->stop();
        if (!mState->pieces->stopped()) {
            return;
        }
    }
    cancel();
}

void export_run::cancel() {
    if (finished()) {
        return;
    }
    mState->fail(
      core::error(core::error_code::CANCELLED, std::format("export cancelled during step '{}'", current_step()))
    );
}

core::result<export_report> export_run::take_result() {
    if (!finished()) {
        return core::error(core::error_code::INVALID_STATE, "the export has not finished");
    }
    if (mState->resultTaken) {
        return core::error(core::error_code::INVALID_STATE, "the export's result was already taken");
    }
    mState->resultTaken = true;
    if (mState->endedBy.has_value()) {
        return std::move(*mState->endedBy);
    }
    return std::move(mState->report);
}

core::result<std::unique_ptr<export_run>> export_pipeline::begin(
  const export_settings &requested,
  const progress_fn &progress
) {
    const core::stopwatch watch = {};
    export_settings settings = requested;

    const project *loaded = mContext->project;
    const bool exportable = loaded != nullptr && mContext->assetDatabase != nullptr && mContext->assets != nullptr
      && mContext->jobs != nullptr;
    if (!exportable) {
        return core::error(
          core::error_code::INVALID_STATE,
          "export needs a development project with an asset database"
        );
    }
    if (settings.outputDirectory.empty()) {
        return core::make_error(engine_error::BAD_ARGUMENTS, "export needs an output directory");
    }
    const engine_config &config = *mContext->config;
    std::error_code fsError = {};
    const std::filesystem::path output =
      std::filesystem::absolute(settings.outputDirectory, fsError).lexically_normal();
    if (fsError) {
        return export_error(
          "prepare",
          std::format(
            "resolving '{}': {}",
            display_utf8(settings.outputDirectory),
            core::system_error_message(fsError)
          )
        );
    }
    CONJURE_TRY(check_output_directory(output, *loaded, mContext->modules));
    std::vector<std::string> warnings = {};
    const bool needsScripts = config.scripting.enabled || loaded->description().scripting.enabled;
    if (settings.publishManaged && needsScripts) {
        CONJURE_TRY(find_game_scripts(settings, *loaded, warnings));
    }
    // Before the output directory is created: an export that cannot publish the managed code it was asked for
    // writes nothing (follow-up FU-NOSCRIPTING).
    CONJURE_TRY(check_managed_publishable(settings, config.scripting, *loaded));
    // Before the output directory is created too: a game the export would ship could not start (step 6 writes
    // rendering.defaults as the project has it).
    CONJURE_TRY(check_rendering_defaults(*loaded));
    CONJURE_TRY(check_distribution_shaders(settings));
    // And before it too: a C++ add-on whose build is not set up, and an add-on or managed code that no tool could build
    // in the project's folder.
    CONJURE_TRY(check_modules_ship(*mContext, *loaded, warnings));
    CONJURE_TRY_ASSIGN(auto addons, find_cpp_addons(*loaded, mContext->modules));
    core::file_lock addonLock = {};
    const bool needsPreset = !settings.buildNativeModule || build_preset_of(*loaded).empty();
    const auto takeLock = [&]() -> core::result<void> {
        auto locked = lock_addon_builds(*loaded);
        if (!locked) {
            return export_error(STEP_NAMES[0], locked.get_error().message());
        }
        addonLock = std::move(locked).value();
        if (needsPreset) {
            CONJURE_TRY(check_interrupted_builds(addons, settings.buildNativeModule));
        }
        return core::result<void>::success();
    };
    // An interrupted build needs specific advice even if the preset or build folder has since gone.
    // Keep ordinary setup refusals free of writes (including creation of the lock file).
    const bool checkEarly = needsPreset && std::any_of(addons.begin(), addons.end(), [](const cpp_addon &addon) {
        const auto kind = entry_at(preset_marker(addon));
        return !kind || kind->has_value();
    });
    if (checkEarly) {
        CONJURE_TRY(takeLock());
    }
    std::vector<std::vector<std::string>> builds = {};
    if (settings.buildNativeModule) {
        CONJURE_TRY_ASSIGN(builds, addon_builds(*loaded, addons));
    }
    CONJURE_TRY(check_build_folder(settings, config.scripting, *loaded, !builds.empty()));
    // The rules of the move, asked here so that a folder it would refuse is refused before any work.
    const bool copiesRuntime = settings.copyRuntime && !settings.distributionDirectory.empty();
    // Empty: step 3 compiles in a folder of its staging directory (follow-up FU-ARTIFACTS).
    std::filesystem::path artifacts = {};
    if (!settings.artifactsDirectory.empty()) {
        artifacts = std::filesystem::absolute(settings.artifactsDirectory, fsError).lexically_normal();
        if (fsError) {
            return export_error(
              "prepare",
              std::format(
                "resolving '{}': {}",
                display_utf8(settings.artifactsDirectory),
                core::system_error_message(fsError)
              )
            );
        }
    }
    // Owner decision OWN-INSTALL: an installed editor names the prebuilt SDK of its install layout instead of a
    // bootstrap project. Its folder is checked before anything is written, when step 3 is going to copy it.
    if (!settings.bootstrapProject.empty() && !settings.prebuiltManagedDirectory.empty()) {
        return core::make_error(
          engine_error::BAD_ARGUMENTS,
          std::format(
            "export settings name both the bootstrap project '{}' and the prebuilt SDK '{}'; step 3 publishes one or "
            "copies the other",
            display_utf8(settings.bootstrapProject),
            display_utf8(settings.prebuiltManagedDirectory)
          )
        );
    }
    std::filesystem::path prebuilt = {};
    if (!settings.prebuiltManagedDirectory.empty()) {
        prebuilt = std::filesystem::absolute(settings.prebuiltManagedDirectory, fsError).lexically_normal();
        if (fsError) {
            return export_error(
              "prepare",
              std::format(
                "resolving '{}': {}",
                display_utf8(settings.prebuiltManagedDirectory),
                core::system_error_message(fsError)
              )
            );
        }
        if (config.scripting.enabled && settings.publishManaged) {
            CONJURE_TRY(check_prebuilt_managed_sdk(prebuilt, config.scripting));
        }
    }
    const auto review = settings.review.lock();
    if (review && review->mDestination) {
        // A Replace answer refers to the earlier refusal, even if the folder is now missing.
        CONJURE_TRY(review->mDestination->verify(output));
    }
    // Without a build too: module.build must not write a binary while step 4 copies it.
    if (!addons.empty() && !checkEarly) {
        CONJURE_TRY(takeLock());
    }
    const auto parent = settings.requireNewDirectory ? output.parent_path() : output;
    auto createdFolders = missing_folders(parent);
    std::filesystem::create_directories(core::native_path(parent), fsError);
    if (fsError) {
        // The folders around the one that cannot be made may be there by now.
        remove_created_folders(createdFolders);
        return export_error(
          "prepare",
          std::format("creating '{}': {}", display_utf8(output), core::system_error_message(fsError))
        );
    }
    if (settings.requireNewDirectory) {
        const auto created = core::vfs::create_native_directory(output);
        if (!created.has_value()) {
            remove_created_folders(createdFolders);
            return export_error("prepare", created.get_error());
        }
        createdFolders.insert(createdFolders.begin(), output);
    }
    if (!artifacts.empty()) {
        // Once the output directory exists, so that the file system decides whether two spellings name the same
        // folder; a refused export takes the folders it just created away again and so writes nothing.
        core::result<void> checked = check_artifacts_directory(artifacts, output, *loaded, mContext->modules);
        if (!checked.has_value()) {
            remove_created_folders(createdFolders);
            return core::error(std::move(checked).get_error());
        }
    }
    // A prebuilt SDK inside the output (an export into the editor's own folder) would be copied onto itself.
    const bool copiesPrebuilt = !prebuilt.empty() && config.scripting.enabled && settings.publishManaged;
    if (copiesPrebuilt && lies_inside(prebuilt, output)) {
        remove_created_folders(createdFolders);
        return core::make_error(
          engine_error::BAD_ARGUMENTS,
          std::format(
            "the prebuilt SDK '{}' lies inside the export output '{}'; export into a folder outside the editor's",
            display_utf8(prebuilt),
            display_utf8(output)
          )
        );
    }

    // What the export reads from: an export into one of these folders, or around it, replaces nothing whole there. A
    // folder that cannot be resolved is compared as given.
    const auto absoluteFolder = [](const std::filesystem::path &folder) {
        std::error_code error = {};
        const std::filesystem::path resolved = std::filesystem::absolute(folder, error);
        return error ? folder : resolved.lexically_normal();
    };
    std::vector<std::filesystem::path> sources = {prebuilt, artifacts, loaded->root_directory()};
    if (!settings.distributionDirectory.empty()) {
        sources.push_back(absoluteFolder(settings.distributionDirectory));
    }
    const std::filesystem::path running = core::executable_directory();
    if (!running.empty()) {
        sources.push_back(absoluteFolder(running));
    }
    const auto checkFolder = [&]() -> core::result<void> {
        const core::result<bool> repaired = repair_interrupted_export(output);
        if (!repaired.has_value()) {
            return export_error("prepare", repaired.get_error());
        }
        const auto warn = [&](const std::filesystem::path &restored) {
            warnings.push_back(std::format(
              "an export into '{}' was interrupted while it was moved into place; the earlier export was put back",
              display_utf8(restored)
            ));
        };
        if (settings.restoredFolders || review) {
            // The first attempt can end here asking to replace the game we just restored.
            auto &folders = settings.restoredFolders ? *settings.restoredFolders : review->restoredFolders;
            if (repaired.value() && std::ranges::find(folders, output) == folders.end()) {
                folders.push_back(output);
            }
            for (const auto &restored : folders) {
                warn(restored);
            }
        } else if (repaired.value()) {
            warn(output);
        }
        if (review && !review->mDestination) {
            auto held = std::make_shared<export_review::destination>();
            held->path = output;
            CONJURE_TRY_ASSIGN(held->root, core::vfs::identify_native_directory(output));
            const auto recorded = held->files.record(output, true);
            if (!recorded.has_value()) {
                return export_error("prepare", recorded.get_error().message());
            }
            review->mDestination = std::move(held);
        }
        CONJURE_TRY_ASSIGN(
          const folder_use use,
          check_folder_use("prepare", output, settings.replaceEarlierExport)
        );
        std::vector<std::string_view> written = {COOKED_DIRECTORY};
        if (config.scripting.enabled && settings.publishManaged) {
            written.push_back(MANAGED_DIRECTORY);
        }
        if (!shipped_module_names(mContext->modules).empty()) {
            written.push_back(MODULES_DIRECTORY);
        }
        if (copiesRuntime && settings.copyShaders) {
            written.push_back(SHADERS_DIRECTORY);
        }
        CONJURE_TRY(check_no_links(output, written));
        const auto program = copiesRuntime ? program_name(*loaded) : std::filesystem::path();
        auto found = find_earlier_export(output, sources, use, program);
        if (!found.has_value()) {
            return export_error("prepare", found.get_error());
        }
        if (use == folder_use::EXPORTED_GAME) {
            std::vector<std::filesystem::path> entries = std::move(found).value().entries;
            u64 earlierBytes = 0;
            for (const std::filesystem::path &entry : entries) {
                earlierBytes += size_on_disk(output / entry);
            }
            entries.emplace_back(PROJECT_FILE_NAME);
            std::optional<std::filesystem::path> used = find_file_in_use(output, entries);
            if (used.has_value()) {
                // Shorter than at the end: the editor's window waits here, and nothing is lost yet.
                constexpr f64 START_LIMIT_SECONDS = 0.5;
                used = wait_for_release(output, entries, *used, START_LIMIT_SECONDS);
            }
            if (used.has_value()) {
                return file_in_use_error("prepare", output, *used);
            }
            const std::optional<u64> available = free_space_at(output);
            if (available.has_value() && earlierBytes > *available) {
                warnings.push_back(std::format(
                  "the drive of '{}' has {} free and the earlier export there takes {}; both are kept until the new "
                  "one is complete, for which the space is probably not enough",
                  display_utf8(output),
                  core::str::format_bytes(*available),
                  core::str::format_bytes(earlierBytes)
                ));
            }
        }
        return check_space_for(
          "prepare",
          certain_copy_bytes(settings, prebuilt, copiesPrebuilt, mContext->modules),
          output
        );
    };
    core::result<void> usable = checkFolder();
    if (!usable.has_value()) {
        remove_created_folders(createdFolders);
        return core::error(std::move(usable).get_error());
    }

    std::unique_ptr<export_run::state> initial = std::make_unique<export_run::state>();
    initial->watch = watch;
    initial->settings = settings;
    if (review) {
        initial->confirmed = review->mDestination;
    }
    initial->progress = progress;
    initial->loaded = *loaded;
    initial->config = config;
    initial->assetDatabase = mContext->assetDatabase;
    initial->jobs = mContext->jobs;
    initial->moduleManager = mContext->modules;
    if (mContext->components != nullptr) {
        for (const auto &component : mContext->components->types()) {
            auto &fields = initial->scriptTypes.components[std::string(component.name.view())];
            if (has_flag(component.flags, ecs::component_flags::DYNAMIC) && component.reflection != nullptr) {
                for (const auto &field : component.reflection->fields) {
                    if (field.kind == core::reflect::field_kind::UUID) {
                        fields.emplace(field.name);
                    }
                }
            }
        }
    }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    if (mContext->scripting != nullptr) {
        for (const scripting::script_class_info &info : mContext->scripting->classes().classes()) {
            auto &loadedClass = initial->scriptTypes.classes[info.hash];
            loadedClass.name = info.fullName;
            loadedClass.fields = info.fields;
            loadedClass.facts.mayBeMissing = false;
        }
    }
#endif
    initial->shippingModules = shipped_module_names(mContext->modules);
    initial->addons = std::move(addons);
    initial->commands = std::move(builds);
    initial->addonLock = std::move(addonLock);
    initial->report.warnings = std::move(warnings);
    initial->name_warnings("");
    initial->folder = output;
    initial->createdFolders = createdFolders;
    initial->sources = std::move(sources);
    initial->artifacts = std::move(artifacts);
    initial->prebuilt = std::move(prebuilt);
    initial->announce(0);
    return std::make_unique<export_run>(std::move(initial));
}


/*===========================================================================*/
/*===========================================================================*/
// The steps of a run

void export_run::state::announce(usize index) {
    const std::string_view step = export_pipeline::STEP_NAMES[index];
    const usize stepCount = export_pipeline::STEP_NAMES.size();
    if (progress) {
        progress(step, static_cast<f32>(index) / static_cast<f32>(stepCount));
    }
    CONJURE_LOG_INFO(LOG_ENGINE, "export: {} ({}/{})", step, index + 1, stepCount);
}

usize export_run::state::step_index() const noexcept {
    switch (current) {
        case phase::BUILD_MODULE: {
            return 0;
        }
        case phase::COOK: {
            return 1;
        }
        case phase::MANAGED_SDK:
        case phase::MANAGED_BEGIN:
        case phase::MANAGED_COMMANDS:
        case phase::MANAGED_END: {
            return 2;
        }
        case phase::MODULES: {
            return 3;
        }
        case phase::RUNTIME: {
            return 4;
        }
        case phase::PROJECT:
        case phase::CHECK_STARTUP:
        case phase::MOVE: {
            return 5;
        }
        case phase::DONE: {
            break;
        }
    }
    return export_pipeline::STEP_NAMES.size();
}

void export_run::state::name_warnings(std::string_view step) {
    for (usize i = report.warningSteps.size(); i < report.warnings.size(); ++i) {
        log_line(settings, core::log_level::WARN, report.warnings[i]);
        report.warningSteps.emplace_back(step);
    }
}

void export_run::state::tell_waiting(std::string text) {
    if (!text.empty() && text != waitingFor) {
        log_line(settings, core::log_level::INFO, text);
    }
    waitingFor = std::move(text);
}

void export_run::state::end_step(phase next, bool didWork) {
    const std::string_view step = export_pipeline::STEP_NAMES[step_index()];
    name_warnings(step);
    if (didWork) {
        report.steps.emplace_back(step);
    } else {
        report.skippedSteps.emplace_back(step);
    }
    // The next step is announced as soon as this one ends, not when its work starts: a host that draws between two
    // calls then shows a step's name before the call that blocks for its work.
    current = next;
    if (current != phase::DONE) {
        announce(step_index());
        return;
    }
    if (progress) {
        progress("done", 1.0f);
    }
    report.elapsedSeconds = watch.elapsed_seconds();
    CONJURE_LOG_INFO(
      LOG_ENGINE,
      "export: {} asset(s), {} byte(s) cooked, {} module(s) into '{}' in {:.2f} s",
      report.assetCount,
      report.packBytes,
      report.modulesExported,
      display_utf8(folder),
      report.elapsedSeconds
    );
}

core::result<void> export_run::state::build_module() {
    // 1. The C++ add-ons. The piece is visited again after each cmake it started.
    const std::string_view step = export_pipeline::STEP_NAMES[0];
    const bool builds = !commands.empty();
    const std::string preset = builds ? build_preset_of(loaded) : std::string();
    if (nextCommand == 0) {
        CONJURE_TRY(recover_last_builds());
    }
    if (nextCommand < commands.size()) {
        if (nextCommand == 0) {
            if (preset.empty()) {
                CONJURE_TRY(check_addon_configurations(addons));
            }
            CONJURE_TRY(set_last_builds_aside(!preset.empty()));
        }
        CONJURE_TRY_ASSIGN(
          tool,
          start_tool(
            step,
            settings.cmakeExecutable,
            commands[nextCommand],
            loaded.root_directory(),
            settings.processTimeoutSeconds,
            {},
            "CMake could not be started. It is needed because this game has a C++ add-on. Install CMake, make sure it "
            "is on the PATH, restart the editor, and export again."
          )
        );
        return core::result<void>::success();
    }
    CONJURE_TRY(check_addon_builds(preset));
    settle_last_builds(true);
    commands.clear();
    nextCommand = 0;
    report.nativeModuleBuilt = builds;
    end_step(phase::COOK, builds);
    return core::result<void>::success();
}

core::result<void> export_run::state::recover_last_builds() {
    // One that is still aside was left by an editor that died in the middle of this step. It is the good one, as what
    // lies in its place may be unfinished. Keep the older rule for unmarked pairs without sources.
    for (cpp_addon &addon : addons) {
        const std::filesystem::path last = last_build_of(addon.binary);
        CONJURE_TRY_ASSIGN(const bool marked, preset_interrupted(addon));
        CONJURE_TRY_ASSIGN(const auto backup, entry_at(last));
        if (!backup.has_value()) {
            if (marked) {
                if (commands.empty() || build_preset_of(loaded).empty()) {
                    return interrupted_build(addon, settings.buildNativeModule);
                }
                addon.interrupted = true;
            }
            continue;
        }
        if (marked && !usable_backup(*backup)) {
            return interrupted_build(addon, settings.buildNativeModule);
        }
        if (!marked && !addon.hasSources && core::vfs::native_kind_of(addon.binary).has_value()) {
            (void) remove_binary(last);
            continue;
        }
        const auto back = restore_backup(addon, marked);
        if (!back.has_value()) {
            return export_error(
              export_pipeline::STEP_NAMES[0],
              std::format(
                "The last build of the C++ add-on '{}' is '{}' and could not be put back: {}",
                addon.name,
                display_utf8(last),
                back.get_error().message()
              )
            );
        }
    }
    return core::result<void>::success();
}

core::result<void> export_run::state::set_last_builds_aside(bool usesPreset) {
    for (cpp_addon &addon : addons) {
        if (!usesPreset && !addon.hasNoBuildType) {
            continue;
        }
        if (addon.interrupted) {
            CONJURE_TRY(recover_unfinished(addon));
        }
        CONJURE_TRY_ASSIGN(const auto kind, entry_at(addon.binary));
        if (addon.interrupted) {
            if (kind) {
                if (!usable_backup(*kind)) {
                    return interrupted_build(addon, true);
                }
                const auto moved = core::vfs::move_native_entry(addon.binary, unfinished_build(addon));
                if (!moved) {
                    return export_error(export_pipeline::STEP_NAMES[0], std::format(
                      "Could not set the unfinished C++ add-on '{}' aside. {}", addon.name, moved.get_error().message()
                    ));
                }
            }
            addon.marked = true;
            continue;
        }
        if (!kind.has_value()) {
            continue;
        }
        const auto moved = core::vfs::move_native_entry(addon.binary, last_build_of(addon.binary));
        if (!moved.has_value()) {
            return export_error(
              export_pipeline::STEP_NAMES[0],
              std::format(
                "The last build of the C++ add-on '{}' could not be moved out of the way: {}",
                addon.name,
                moved.get_error().message()
              )
            );
        }
        addon.isAside = true;
    }
    for (cpp_addon &addon : addons) {
        if (usesPreset && !addon.interrupted) {
            const auto written = core::vfs::write_native_file_atomic(preset_marker(addon), {});
            if (!written) {
                return marker_error(addon, "write", written.get_error());
            }
            addon.marked = true;
        }
    }
    return core::result<void>::success();
}

core::result<void> export_run::state::check_addon_builds(std::string_view preset) {
    if (!commands.empty() && preset.empty()) {
        // Again: a build whose CMakeLists.txt has changed configures itself anew.
        CONJURE_TRY(check_addon_configurations(addons));
    }
    for (cpp_addon &addon : addons) {
        std::error_code ignored = {};
        const bool exists = std::filesystem::exists(core::native_path(addon.binary), ignored);
        if (addon.interrupted && !std::filesystem::is_regular_file(core::native_path(addon.binary), ignored)) {
            return interrupted_build(addon, true, preset);
        }
        if (addon.hasSources) {
            if (!exists && !commands.empty()) {
                return missing_addon_build(preset, addon);
            }
            continue;
        }
        if (exists && preset.empty()) {
            log_line(
              settings,
              core::log_level::INFO,
              std::format(
                "The C++ add-on '{}' has no CMake build of its own. Its finished binary is copied as it is.",
                addon.name
              )
            );
        }
        if (!exists && addon.isAside) {
            const auto back = restore_backup(addon, addon.marked);
            if (!back) {
                return export_error(export_pipeline::STEP_NAMES[0], std::format(
                  "Could not put back the C++ add-on '{}'. {}", addon.name, back.get_error().message()
                ));
            }
            addon.isAside = false;
            addon.marked = false;
            log_line(
              settings,
              core::log_level::INFO,
              std::format(
                "The preset did not build the C++ add-on '{}'. Its finished binary was copied.",
                addon.name
              )
            );
        }
    }
    return core::result<void>::success();
}

void export_run::state::settle_last_builds(bool built) {
    for (cpp_addon &addon : addons) {
        if (!addon.isAside && !addon.marked) {
            continue;
        }
        const auto last = last_build_of(addon.binary);
        if (!built && addon.isAside) {
            const auto back = restore_backup(addon, addon.marked);
            if (!back) {
                report.warnings.push_back(std::format(
                  "The last Distribution build of the C++ add-on '{}' could not be put back. It is '{}': {}",
                  addon.name, display_utf8(last), back.get_error().message()
                ));
                continue;
            }
        } else {
            if (addon.interrupted) {
                const auto settled = built ? remove_binary(unfinished_build(addon)) : recover_unfinished(addon);
                if (!settled) {
                    report.warnings.push_back(std::format(
                      "Check the unfinished build of the C++ add-on '{}'. {}", addon.name, settled.get_error().message()
                    ));
                }
                if (!built) {
                    continue;   // No known good build. A later export must still replace the marked file.
                }
            } else if (!built) {
                const auto removed = remove_binary(addon.binary);
                if (!removed) {
                    report.warnings.push_back(std::format(
                      "Could not delete the unfinished C++ add-on '{}'. {}", addon.name, removed.get_error().message()
                    ));
                    continue;   // Leave the marker over the partial first build.
                }
            }
            bool cleared = true;
            if (addon.marked) {
                const auto result = clear_marker(addon);
                if (!result) {
                    report.warnings.push_back(result.get_error().message());
                    cleared = false;
                }
            }
            // Even when a marker is held, do not leave the old binary for recovery over the new build.
            if (addon.isAside) {
                const auto removed = remove_binary(last);
                if (!removed) {
                    report.warnings.push_back(std::format(
                      "The last build of the C++ add-on '{}' could not be removed. Delete '{}' before the next "
                      "export. {}", addon.name, display_utf8(last), removed.get_error().message()
                    ));
                    continue;
                }
            }
            if (!cleared) {
                continue;
            }
        }
        addon.isAside = false;
        addon.marked = false;
    }
}

core::result<void> export_run::state::check_modules(std::string_view step) const {
    const std::vector<std::string> now = shipped_module_names(moduleManager);
    if (now != shippingModules) {
        return export_error(step, describe_module_change(shippingModules, now));
    }
    return core::result<void>::success();
}

core::status export_run::state::cook(bool windowed) {
    // The modules the cook works for are the ones the export began with, and step 4 asks again before it ships them.
    CONJURE_TRY(check_modules(export_pipeline::STEP_NAMES[1]));
    if (confirmed) {
        CONJURE_TRY(confirmed->verify(folder));
    }
    // 2. Cook. Everything is written into a folder of the export's own and moved into the chosen one at the end, so an
    // export that fails or is cancelled leaves that one as it was.
    {
        core::result<export_folder> created = export_folder::create(folder);
        if (!created.has_value()) {
            return export_error(export_pipeline::STEP_NAMES[1], created.get_error());
        }
        work.emplace(std::move(created).value());
        output = work->output();
    }
    // Step 1 may have taken minutes, and only from here on does the lock keep other exports out.
    CONJURE_TRY(check_folder_use(export_pipeline::STEP_NAMES[1], folder, settings.replaceEarlierExport));
    if (assetDatabase->cache() == nullptr) {
        return export_error(export_pipeline::STEP_NAMES[1], "the asset database is not open");
    }
    assets::cook_settings input = {};
    std::vector<std::string> warnings = {};
    if (moduleManager != nullptr) {
        add_module_content(moduleManager->registry(), input, warnings);
    }
    if (!windowed) {
        CONJURE_TRY(cook_assets(std::move(input), std::move(warnings)));
        return finish_cook();
    }
    pieces = std::make_unique<export_pieces>();
    capture = std::make_unique<assets::cook_snapshot>(*assetDatabase, pieces->control());
    pieces->start([this, input = std::move(input), warnings = std::move(warnings)]() mutable {
        auto result = cook_assets(std::move(input), std::move(warnings));
        capture.reset();   // closing the pinned sources and blobs belongs off the main thread too
        return result;
    });
    return core::status::success();
}

core::status export_run::state::cook_assets(assets::cook_settings cook, std::vector<std::string> warnings) {
    if (settings.publishManaged) {
        scriptsAtCook = stamp_scripts(loaded.assets_directory());
    }
    assets::asset_database &database = capture ? capture->database() : *assetDatabase;
    // Use one scan both to look up roots and to cook. A headless editor may have no file watcher.
    const auto scanned = capture ? capture->scan() : database.scan();
    if (!scanned.has_value()) {
        return export_error(export_pipeline::STEP_NAMES[1], scanned.get_error());
    }
    scripts = find_project_scripts(database, loaded.assets_directory());
    cook.outputDirectory = std::string(COOKED_DIRECTORY);
    cook.platform = std::string(database.platform());
    const std::filesystem::path &startupScene = loaded.description().startupScene;
    if (!startupScene.empty()) {
        // The asset path the application loads the scene from: a scheme-qualified scene keeps its scheme.
        const std::string scenePath = engine::detail::startup_scene_asset_path(startupScene);
        const std::optional<assets::asset_id> scene = database.find_by_path(scenePath);
        if (scene.has_value()) {
            cook.roots.push_back(*scene);
        } else {
            report.warnings.push_back(std::format("startup scene '{}' is not a known asset", scenePath));
        }
    }
    std::vector<std::string> included = loaded.description().alwaysInclude;
    included.insert(included.end(), settings.alwaysInclude.begin(), settings.alwaysInclude.end());
    std::vector<std::pair<std::string, assets::asset_id>> listed = {};
    usize projectListed = 0;   // how many of 'listed' project.json names
    for (usize index = 0; index < included.size(); ++index) {
        const std::string &path = included[index];
        // The record of a file deleted while the project is open stays, marked as missing.
        const std::optional<assets::asset_id> id = database.find_by_path(path);
        const std::optional<assets::asset_record> record = id.has_value() ? database.find(*id) : std::nullopt;
        if (record.has_value() && record->status != assets::asset_record_status::MISSING_SOURCE) {
            cook.alwaysInclude.push_back(*id);
            listed.emplace_back(path, *id);
            if (index < loaded.description().alwaysInclude.size()) {
                ++projectListed;
            }
        } else {
            report.warnings.push_back(std::format("always_include '{}' is not a known asset", path));
        }
    }
    cook.includeAll = cook.roots.empty();
    cook.skipPrefixes.emplace_back("modules://");   // an editor-only module's content is not the game's
    std::ranges::move(warnings, std::back_inserter(report.warnings));

    // The game's UI (docs/design/19_ui_system.md 18.5, 12.8): the registry is always included, never a root, so
    // a project with no startup scene still cooks every asset; the default family joins only when text uses it, and
    // the engine font of ui.engine_font_fallback only beside another font.
    const std::string &sourceName = loaded.file_name();
    const ui_project_settings &uiSettings = loaded.description().ui;
    std::optional<assets::asset_id> registryId = {};
    if (!uiSettings.registry.empty()) {
        registryId = database.find_by_path(uiSettings.registry);
        if (!registryId.has_value()) {
            return export_error(
              export_pipeline::STEP_NAMES[1],
              std::format("{} ui.registry '{}' is not a known asset", sourceName, uiSettings.registry)
            );
        }
        cook.alwaysInclude.push_back(*registryId);
    }
    engine::detail::export_font_settings fontSettings = {};
    fontSettings.projectFile = sourceName;
    if (!uiSettings.defaultFont.empty()) {
        const std::optional<assets::asset_id> found = database.find_by_path(uiSettings.defaultFont);
        if (!found.has_value()) {
            return export_error(
              export_pipeline::STEP_NAMES[1],
              std::format("{} ui.default_font '{}' is not a known asset", sourceName, uiSettings.defaultFont)
            );
        }
        fontSettings.defaultFont = *found;
    }
    if (uiSettings.engineFontFallback) {
        const std::optional<assets::asset_id> found = database.find_by_path(text::ENGINE_FONT_DOCUMENT);
        if (!found.has_value()) {
            return export_error(
              export_pipeline::STEP_NAMES[1],
              std::format(
                "{} ui.engine_font_fallback is true, and the engine font '{}' is not a known asset",
                sourceName,
                text::ENGINE_FONT_DOCUMENT
              )
            );
        }
        fontSettings.engineFont = *found;
    }

    core::vfs::native_file_system destination(output, false);
    engine::detail::export_font_use fontUse(database, *database.cache(), fontSettings);
    // What the project lists comes first, as in 'included'.
    for (usize index = 0; index < listed.size(); ++index) {
        fontUse.add_use(
          listed[index].second,
          index < projectListed ? sourceName + " assets.always_include" : "the export's own always_include"
        );
    }
    if (registryId.has_value()) {
        fontUse.add_use(*registryId, sourceName + " ui.registry");
    }
    // Startup already guarantees the scene reaches the pack. Count that here without changing the cook.
    auto coveredAssets = cook.alwaysInclude;
    coveredAssets.insert(coveredAssets.end(), cook.roots.begin(), cook.roots.end());
    engine::detail::script_asset_use scriptUse(
      database, *database.cache(), std::move(scriptTypes), loaded.root_directory(), scripts,
      coveredAssets, cook.includeAll
    );
    using asset_ids = std::vector<assets::asset_id>;
    cook.extendRoots = [&fontUse, &scriptUse](std::span<const assets::asset_id> closure) -> core::result<asset_ids> {
        CONJURE_TRY_ASSIGN(asset_ids named, scriptUse.extend(closure));
        CONJURE_TRY_ASSIGN(const asset_ids fonts, fontUse.extend(closure));
        named.insert(named.end(), fonts.begin(), fonts.end());
        return named;
    };
    assets::asset_cooker cooker(database, *database.cache(), destination, *jobs);
    core::result<assets::cook_report> cooked = cooker.cook_scanned(cook, *scanned);
    if (capture) {
        const auto changed = capture->changed_input();
        if (!changed.empty()) {
            return core::make_error(engine_error::EXPORT_FAILED, changed);
        }
        if (cooked) {
            CONJURE_TRY(capture->publish_metadata());
        }
    }
    for (const auto &[id, fields] : scriptUse.users()) {
        for (const std::string &field : fields) {
            fontUse.add_use(id, field);
        }
    }
    if (!cooked.has_value()) {
        // They may explain the refusal.
        std::ranges::copy(cooker.last_report().warnings, std::back_inserter(report.warnings));
        if (fontUse.refusal().has_value()) {
            return export_error(export_pipeline::STEP_NAMES[1], *fontUse.refusal());
        }
        // The cook's own error only counts what its report and the log name.
        const std::vector<assets::cook_failure> &failures = cooker.last_report().failures;
        if (cooked.get_error().is(assets::assets_error::IMPORT_FAILED) && !failures.empty()) {
            return export_error(export_pipeline::STEP_NAMES[1], cook_refusal_text(failures, database, fontUse));
        }
        return export_error(export_pipeline::STEP_NAMES[1], cooked.get_error());
    }
    defaultFontCooked = fontUse.default_cooked();
    engineFallbackCooked = fontUse.engine_fallback_cooked();
    report.assetCount = cooked.value().assetCount;
    report.packBytes = cooked.value().packBytes;
    report.contentHash = cooked.value().contentHash;
    for (const assets::cook_failure &failure : cooked.value().failures) {
        report.warnings.push_back(std::format("'{}' did not cook: {}", failure.assetPath, failure.message));
    }
    for (const std::string &warning : cooked.value().warnings) {
        report.warnings.push_back(warning);
    }
    report.warnings.insert(report.warnings.end(), scriptUse.warnings().begin(), scriptUse.warnings().end());
    scriptUse.warn_missing_scripts(report.warnings, warningsAfterScriptBuild);
    for (const auto &[path, id] : listed) {
        std::string warning = unpacked_type_warning(database, path, id);
        if (!warning.empty()) {
            report.warnings.push_back(std::move(warning));
        }
    }
    report.copiedFiles.push_back(std::string(COOKED_DIRECTORY) + "/content.cpak");
    for (const assets::cook_runtime_component &component : cooked.value().runtimeComponents) {
        neededComponents.push_back({component, fontUse.reason_for(component.firstMember)});
    }
    const auto note_font = [this, &database](const assets::asset_id &id, std::string_view path, std::string_view why) {
        const core::result<assets::cooked_blob_header> family = database.cache()->read_header(id);
        export_note(
          report,
          std::format(
            "'{}' ({} bytes cooked) is in the pack because {}",
            path,
            family.has_value() ? family.value().payloadSize : u64{0},
            why
          )
        );
    };
    const bool defaultUsed = defaultFontCooked && !fontUse.default_user().empty();
    if (defaultUsed) {
        // What names the font itself is the reason to give: without a default font the game would hold it all the same.
        const std::string named = fontUse.named_by(fontSettings.defaultFont);
        note_font(
          fontSettings.defaultFont,
          uiSettings.defaultFont,
          named.empty()
            ? std::format("{} has no font and {} ui.default_font names it", fontUse.default_user(), sourceName)
            : named
        );
    }
    for (const assets::asset_id &font : fontUse.cooked_engine_fonts()) {
        if (!defaultUsed || font != fontSettings.defaultFont) {
            note_font(font, database.asset_path_of(font).value_or(std::string()), fontUse.reason_for(font));
        }
    }
    // The licences of the cooked content travel with it (19 12.1.10): OFL 1.1 asks for the copyright notice and
    // the licence with each copy of a font.
    const std::vector<std::string> &notices = cooked.value().notices;
    if (!notices.empty()) {
        const std::string text = content_notices_text(notices);
        const core::result<void> written = destination.write_file(
          export_pipeline::CONTENT_NOTICES_FILE_NAME,
          std::as_bytes(std::span<const char>(text))
        );
        if (!written.has_value()) {
            return export_error(export_pipeline::STEP_NAMES[1], written.get_error());
        }
        report.copiedFiles.emplace_back(export_pipeline::CONTENT_NOTICES_FILE_NAME);
    }
    return core::status::success();
}

core::status export_run::state::finish_cook() {
    // The pack is on the drive now, so what is free has to hold the rest.
    const bool copiesPrebuilt = !prebuilt.empty() && config.scripting.enabled && settings.publishManaged;
    CONJURE_TRY(check_space_for(
      export_pipeline::STEP_NAMES[1],
      certain_copy_bytes(settings, prebuilt, copiesPrebuilt, moduleManager),
      folder
    ));
    CONJURE_LOG_INFO(
      LOG_ENGINE,
      "export: {} {} cooked, {}",
      report.assetCount,
      report.assetCount == 1 ? "asset" : "assets",
      core::str::format_short_bytes(report.packBytes)
    );
    end_step(phase::MANAGED_SDK, true);
    return core::result<void>::success();
}

core::status export_run::state::copy_files(bool windowed, std::string_view action, copy_operation operation) {
    if (!windowed) {
        CONJURE_TRY(operation({}));
        return finish_copy();
    }
    pieces = std::make_unique<export_pieces>();
    auto *worker = pieces.get();
    worker->start([worker, action, operation = std::move(operation)] {
        const auto tell = [worker, action](u64 done, u64 total) {
            return worker->tell({action, done, total, true});
        };
        return operation(tell);
    });
    return core::status::success();
}

core::status export_run::state::finish_copy() {
    if (current == phase::MANAGED_SDK) {
        current = phase::MANAGED_BEGIN;
        return core::status::success();
    }
    if (current == phase::MODULES) {
        return finish_modules();
    }
    CONJURE_ASSERT(current == phase::RUNTIME, "unexpected copy step");
    CONJURE_LOG_INFO(LOG_ENGINE, "export: files in the game's folder: {}", report.copiedFiles.size());
    end_step(phase::PROJECT, settings.copyRuntime && !settings.distributionDirectory.empty());
    return core::status::success();
}

core::status export_run::state::copy_sdk(bool windowed) {
    // Owner decision OWN-INSTALL: the prebuilt SDK replaces the publish of the bootstrap.
    if (prebuilt.empty() || !config.scripting.enabled || !settings.publishManaged) {
        current = phase::MANAGED_BEGIN;
        return core::status::success();
    }
    CONJURE_LOG_INFO(LOG_ENGINE, "export: copying the prebuilt SDK '{}'", display_utf8(prebuilt));
    return copy_files(windowed, "Copying script files", [this](const export_copy_progress &tell) {
        return copy_prebuilt_managed_sdk(
          prebuilt, output / MANAGED_DIRECTORY, config.scripting.exportDebugSymbols, tell
        );
    });
}

core::result<void> export_run::state::begin_managed() {
    // 3. Managed. With scripting disabled in the configuration the step publishes nothing: the check before step 1
    // refused such an export unless the project disables scripting as well or the settings ask for no managed code.
    if (config.scripting.enabled && settings.publishManaged) {
        if (settings.bootstrapProject.empty() && prebuilt.empty()) {
            report.warnings.emplace_back(
              "scripting is enabled but neither a bootstrap project nor a prebuilt SDK was given; managed code not "
              "published"
            );
        } else {
            managed = output / MANAGED_DIRECTORY;
            // A scripts project written before Conjure.Ui existed gains that reference first, as at script.compile
            // (add_ui_reference_to_game_project). One that cannot be updated is built as it is, with a warning: the
            // build's own errors then say what is missing.
            const std::filesystem::path root = loaded.root_directory();
            if (settings.scriptsProject == game_project_file(root)) {
                core::result<std::string> assetsFolder =
                  script_assets_folder(root, loaded.description().assetsRoot);
                if (!assetsFolder.has_value()) {
                    return export_error(export_pipeline::STEP_NAMES[2], assetsFolder.get_error());
                }
                scriptsFolder = std::move(assetsFolder).value();
                const core::result<bool> made = write_missing_game_project(root, scriptsFolder);
                if (!made.has_value()) {
                    return export_error(export_pipeline::STEP_NAMES[2], made.get_error());
                }
                if (made.value()) {
                    export_note(report, std::format("wrote the missing {}", GAME_PROJECT_FILE_NAME));
                }
            }
            if (!settings.scriptsProject.empty()) {
                const core::result<bool> referenced = add_ui_reference_to_game_project(settings.scriptsProject);
                if (!referenced.has_value()) {
                    report.warnings.push_back(std::format(
                      "the Conjure.Ui reference could not be added to the scripts project: {}",
                      referenced.get_error().message()
                    ));
                } else if (referenced.value()) {
                    export_note(
                      report,
                      std::format(
                        "the scripts project '{}' gained the Conjure.Ui reference that this version's scripts need",
                        display_utf8(settings.scriptsProject)
                      )
                    );
                }
            }
            if (runs_dotnet(settings, config.scripting)) {
                CONJURE_TRY_ASSIGN(
                  managed_build build,
                  prepare_managed_build(
                    settings, config.scripting, loaded, managed, artifacts, prebuilt, scriptsFolder
                  )
                );
                staging.emplace(std::move(build.staging));
                commands = std::move(build.commands);
            }
        }
    }
    current = phase::MANAGED_COMMANDS;
    return core::result<void>::success();
}

core::result<void> export_run::state::start_managed_command() {
    // Visited once for each command, and once more when the last has ended.
    if (nextCommand == commands.size()) {
        current = phase::MANAGED_END;
        return core::result<void>::success();
    }
    CONJURE_TRY_ASSIGN(
      tool,
      start_tool(
        export_pipeline::STEP_NAMES[2],
        settings.dotnetExecutable,
        std::move(commands[nextCommand]),
        loaded.root_directory(),
        settings.processTimeoutSeconds,
        managed_export_environment()
      )
    );
    return core::result<void>::success();
}

void export_run::state::name_uncompiled_scripts(std::span<const project_script> leftOut) {
    std::vector<std::filesystem::path> removed = {};
    for (const project_script &script : leftOut) {
        if (script.use == script_use::COMPILED) {
            removed.push_back(script.file);
        } else {
            report.warnings.push_back(
              std::format("Not in the game: {} ({}).", script.assetPath, script_use_reason(script.use))
            );
        }
    }
    if (!removed.empty()) {
        report.warnings.push_back(
          std::format("Not in the game: {} (left out by {}).", name_files(removed), GAME_PROJECT_FILE_NAME)
        );
    }
}

core::result<void> export_run::state::check_compiled_scripts() {
    if (scriptsFolder.empty() || !staging.has_value()) {
        // No build ran for the assets: all scripts there may be of a kind none takes. Another project file has its own
        // rules.
        if (!managed.empty() && settings.scriptsProject.empty()) {
            std::vector<project_script> unusable = {};
            std::ranges::copy_if(scripts, std::back_inserter(unusable), [](const project_script &script) {
                return script.use != script_use::COMPILED;
            });
            name_uncompiled_scripts(unusable);
        }
        return core::result<void>::success();
    }
    const core::result<script_build_list> list = read_script_build_list(staging->compiled_scripts());
    if (!list.has_value()) {
        return export_error(
          export_pipeline::STEP_NAMES[2],
          std::format(
            "the build doesn't say which scripts it compiled, so nobody can tell what is in the game: {}",
            list.get_error().message()
          )
        );
    }
    const std::filesystem::path assets = loaded.assets_directory();
    core::result<script_build_difference> difference =
      compare_compiled_scripts(list.value().scripts, scripts, assets, scriptsFolder);
    if (!difference.has_value()) {
        return export_error(export_pipeline::STEP_NAMES[2], difference.get_error());
    }
    // One that was deleted while the build ran is named by the warning about scripts that changed.
    std::string unlisted = {};
    for (const std::string &assetPath : difference.value().unknown) {
        // The part below the assets folder. Not split_asset_path(): a '#' belongs to the file's name.
        const std::string_view below = std::string_view(assetPath).substr(assetPath.find("://") + 3);
        const std::filesystem::path file = assets / std::filesystem::path(std::u8string(below.begin(), below.end()));
        std::error_code ignored = {};
        // The compiler may have picked up a newly saved script. Check just this path against the scan
        // rules. A new ordinary .cs is covered by the script-change warning, not a second project scan.
        if (core::str::iends_with(below, ".cs") && script_path_problem(below, scriptsFolder).empty() &&
          std::filesystem::is_regular_file(core::native_path(file), ignored)) {
            continue;
        }
        if (std::filesystem::exists(core::native_path(file), ignored)) {
            unlisted += std::format("{}{}", unlisted.empty() ? "" : ", ", assetPath);
        }
    }
    if (!unlisted.empty()) {
        return export_error(
          export_pipeline::STEP_NAMES[2],
          std::format("the build compiled files that the project's assets don't list: {}", unlisted)
        );
    }
    name_uncompiled_scripts(difference.value().leftOut);
    return core::result<void>::success();
}

core::result<void> export_run::state::end_managed() {
    CONJURE_TRY(check_compiled_scripts());
    if (staging.has_value() && !scriptsFolder.empty()) {
        std::ranges::move(warningsAfterScriptBuild, std::back_inserter(report.warnings));
    }
    // The commands have ended, and with them the use of what they imported.
    staging.reset();
    if (!managed.empty()) {
        // Code sweep B3-DL1-EXPORT-XML: only IDEs read the XML documentation files of the assemblies, so they stay
        // in the SDK folders and never ship. The publish copies the one of every assembly the bootstrap references
        // (the SDK's PublishReferencesDocumentationFiles), and a game's own project may add more: a copy-local
        // reference brings its xml along, and GenerateDocumentationFile writes one for the game (the template's
        // Conjure.Managed reference is not copy-local). The commands' arguments do not ask dotnet to leave them
        // out, so they leave here, after every command and on every route.
        const core::result<void> pruned = remove_managed_documentation_files(managed);
        if (!pruned.has_value()) {
            return export_error(export_pipeline::STEP_NAMES[2], pruned.get_error());
        }
        report.managedPublished = true;
        report.copiedFiles.emplace_back(MANAGED_DIRECTORY);
        if (stamp_scripts(loaded.assets_directory()) != scriptsAtCook) {
            // The pack holds the scenes as step 2 found them, so they may name what the scripts no longer have.
            report.warnings.emplace_back("Scripts changed while the export ran. Export again to be sure they match.");
        }
    }
    end_step(phase::MODULES, report.managedPublished);
    return core::result<void>::success();
}

core::status export_run::state::export_modules(bool windowed) {
    if (moduleManager == nullptr) {
        return finish_modules();
    }
    CONJURE_TRY(check_modules(export_pipeline::STEP_NAMES[3]));
    auto layout = moduleManager->capture_export_layout();
    if (!layout) {
        return export_error(export_pipeline::STEP_NAMES[3], layout.get_error());
    }
    return copy_files(windowed && !shippingModules.empty(), "Copying add-ons",
      [this, files = std::move(layout).value()](const export_copy_progress &tell) -> core::status {
          const auto exported = files.write(output, modules::build_config::DISTRIBUTION, tell);
          if (!exported) {
              return export_error(export_pipeline::STEP_NAMES[3], exported.get_error());
          }
          return core::status::success();
      });
}

core::status export_run::state::finish_modules() {
    // 4. Modules. The binaries it ships are runtime components step 6 lists.
    if (moduleManager != nullptr) {
        CONJURE_TRY(check_modules(export_pipeline::STEP_NAMES[3]));
        const modules::module_registry &registry = moduleManager->registry();
        for (const modules::module_id id : registry.load_order()) {
            const modules::module_manifest &manifest = registry.manifest(id);
            if (ships_with_export(registry, id)) {
                ++report.modulesExported;
                report.copiedFiles.push_back(std::format("{}/{}", MODULES_DIRECTORY, manifest.name));
                const std::filesystem::path binary = modules::module_binary_path(
                  manifest,
                  std::filesystem::path(MODULES_DIRECTORY) / manifest.name,
                  modules::host_binary_triplet(modules::build_config::DISTRIBUTION)
                );
                if (!binary.empty()) {
                    moduleBinaries.push_back(binary);
                }
            }
        }
        for (const cpp_addon &addon : addons) {
            if (!settings.buildNativeModule && addon.hasSources) {
                report.warnings.push_back(std::format(
                  "This export did not build the C++ add-on '{}'. Its last Distribution build was copied.",
                  addon.name
                ));
            }
        }
    }
    addonLock.release();
    end_step(phase::RUNTIME, moduleManager != nullptr);
    return core::result<void>::success();
}

core::status export_run::state::copy_runtime(const export_copy_progress &tell) {
    // 5. Runtime.
    std::error_code fsError = {};
    if (!settings.copyRuntime || settings.distributionDirectory.empty()) {
        for (const needed_component &needed : neededComponents) {
            report.warnings.push_back(std::format(
              "'{}' needs the runtime component '{}', which step 5 did not copy; the exported project.json does not "
              "list it, so the game runs without it",
              needed.component.assetPath,
              needed.component.component
            ));
        }
    }
    if (settings.copyRuntime) {
        if (settings.distributionDirectory.empty()) {
            report.warnings.emplace_back(
              "no distribution directory given; the runtime executable, library and shaders were not copied"
            );
        } else {
            const std::filesystem::path source = settings.distributionDirectory;
            const std::string runtimeName = export_pipeline::runtime_executable_name();
            const std::string sharedName = core::dynamic_library::decorate_name("conjure_shared");
            const std::string_view step = export_pipeline::STEP_NAMES[4];
            std::vector<std::string> &copied = report.copiedFiles;
            const auto leaf = program_name(loaded);
            CONJURE_TRY(copy_into(step, source / runtimeName, output / leaf, copied, output, tell));
            report.runtimeFile = display_utf8(leaf);
            // The icon is optional. Leave room for the remaining copies and for a private resource update.
            if constexpr (CONJURE_PLATFORM_WINDOWS != 0 || CONJURE_PLATFORM_LINUX != 0) {
                const auto proceed = [this, &tell] { return (!tell || tell(0, 0)) && work && work->owns_stage(); };
                const auto available = free_space_at(output);
                const u64 reserve = certain_copy_bytes(settings, {}, false, nullptr) + 2 * 1024 * 1024;
                if (available && *available < reserve) {
                    report.warnings.push_back(std::format(
                      "Skipped the game icon for '{}': too little free space.", report.runtimeFile
                    ));
                } else {
                    game_icon::stage(loaded, output, report, proceed);
                }
                if (!proceed()) {
                    return core::make_error(core::error_code::CANCELLED, "stopped while copying the game icon");
                }
            }
            // Record the exact program that will ship, including its resources.
            const auto recorded = record_program(output, report.runtimeFile);
            if (!recorded.has_value()) {
                return export_error(step, recorded.get_error());
            }
            programIdentity = *recorded;
            copied.emplace_back(PROGRAM_RECEIPT);
            CONJURE_TRY(copy_into(step, source / sharedName, output / sharedName, copied, output, tell));
            const std::string nethostName(NETHOST_FILE_NAME);
            if (std::filesystem::is_regular_file(core::native_path(source / nethostName), fsError)) {
                CONJURE_TRY(copy_into(step, source / nethostName, output / nethostName, copied, output, tell));
            }
            CONJURE_TRY_ASSIGN(
              const msvc_runtime_copy runtimeLibraries,
              copy_msvc_runtime_libraries(step, source, copied, output, tell)
            );
            if (!runtimeLibraries.debugLibraries.empty()) {
                report.warnings.push_back(
                  std::format(
                    "the distribution directory holds the debug Visual C++ runtime ({}); Microsoft does not allow "
                    "it to be redistributed, so it was not copied",
                    joined_names(runtimeLibraries.debugLibraries)
                  )
                );
            }
            if (runtimeLibraries.copiedCount == 0 && runtime_imports_msvc_libraries()) {
                report.warnings.emplace_back(
                  "the distribution directory holds no Visual C++ runtime DLL (vcruntime140*.dll, msvcp140*.dll); "
                  "the exported game starts only where the Microsoft Visual C++ Redistributable is installed"
                );
            }
            // The licence notices of the engine and of what is linked into it travel with the binaries (06 D15); a
            // runtime component the game needs ships with its own (19 12.1.15).
            const std::string noticesName(export_pipeline::NOTICES_FILE_NAME);
            const bool baseNotices = std::filesystem::is_regular_file(core::native_path(source / noticesName), fsError);
            std::string notices = {};
            if (baseNotices && !neededComponents.empty()) {
                const core::result<std::string> base = read_distribution_file(source, noticesName);
                if (!base.has_value()) {
                    return export_error(step, base.get_error());
                }
                notices = base.value();
            }
            CONJURE_TRY_ASSIGN(
              shippedComponents,
              copy_runtime_components(
                source,
                output,
                neededComponents,
                notices,
                report,
                tell
              )
            );
            if (!shippedComponents.empty()) {
                core::vfs::native_file_system destination(output, false);
                const core::result<void> written = destination.write_file(
                  noticesName,
                  std::as_bytes(std::span<const char>(notices))
                );
                if (!written.has_value()) {
                    return export_error(step, written.get_error());
                }
                copied.push_back(noticesName);
            } else if (baseNotices) {
                CONJURE_TRY(copy_into(step, source / noticesName, output / noticesName, copied, output, tell));
            }
            if (!baseNotices) {
                report.warnings.push_back(
                  std::format(
                    "the distribution directory holds no {}; the exported game carries the engine and the "
                    "third-party software linked into it without their licence notices (building conjure_runtime "
                    "writes the file next to it)",
                    export_pipeline::NOTICES_FILE_NAME
                  )
                );
            }
            if (settings.copyShaders) {
                // begin() found the index there (check_distribution_shaders).
                const std::filesystem::path shaders(SHADERS_DIRECTORY);
                CONJURE_TRY(copy_shader_blobs(step, source / shaders, output / shaders, copied, output, tell));
            }
        }
    }
    return core::status::success();
}

core::result<void> export_run::state::write_project() {
    // 6. project.json. An export is a Distribution export (04_editor D19), which never enables GPU validation
    // (code sweep F458): the shipped file says "off" whatever the project names, so project::apply_to cannot raise
    // the runtime's OFF default for players. --gpu-validation on the shipped runtime still sets a level for one run.
    // "runtime_components" lists what the game may load at run time; the runtime loads nothing else
    // (docs/CONVENTIONS.md section 9). scripting.assembly names the game assembly where step 3 put it (code sweep
    // F080 (d)).
    project shipped = loaded;
    shipped.description().rendering.gpuValidation = gpu_validation_level::OFF;
    // The picture is no part of the pack, and nothing in the game reads the key.
    shipped.description().icon.clear();
    if (!defaultFontCooked) {
        // The game loads what this key names at startup, and its pack is all it can load (19 12.8).
        shipped.description().ui.defaultFont.clear();
    }
    shipped.description().ui.engineFontFallback = engineFallbackCooked;
    if (moduleManager != nullptr) {
        // Step 4 put every module into modules/, whatever folders the project keeps them in, and left the editor-only
        // ones out: a game that looked elsewhere, or required one of those, would not start (code sweep F340).
        modules_settings &shippedModules = shipped.description().modules;
        shippedModules.searchPaths = {std::filesystem::path(MODULES_DIRECTORY)};
        const modules::module_registry &registry = moduleManager->registry();
        std::erase_if(shippedModules.required, [this, &registry](const std::string &name) {
            const modules::module_id id = registry.find(core::string_id(name));
            if (!id.is_valid() || !registry.manifest(id).editorOnly) {
                return false;
            }
            report.warnings.push_back(std::format(
              "the project requires module '{0}', but '{0}' is editor-only and stays out of the game; the exported "
              "project.json does not require it",
              name
            ));
            return true;
        });
    }
    if (report.managedPublished) {
        const std::filesystem::path &named = loaded.description().scripting.gameAssembly;
        const std::filesystem::path assembly = shipped_game_assembly(named, settings.scriptsProject);
        std::error_code probe = {};
        const bool published =
          !assembly.empty() && std::filesystem::is_regular_file(core::native_path(output / assembly), probe);
        if (!named.empty()) {
            // The project's own path lies outside the export, so the managed/ one is never worse.
            shipped.description().scripting.gameAssembly = assembly;
            if (!published) {
                report.warnings.push_back(std::format(
                  "the exported project.json names the game assembly '{}', which step 3 did not publish; {}",
                  display_utf8(assembly),
                  missing_game_assembly_outcome(shipped.description().scripting, loaded.file_name())
                ));
            }
        } else if (published) {
            shipped.description().scripting.gameAssembly = assembly;
        } else if (!assembly.empty()) {
            // Named but missing, the assembly would fail the game's start when scripting.required is true (its
            // default), where a project naming none starts without scripts.
            report.warnings.push_back(std::format(
              "the project names no scripting.assembly and step 3 did not publish '{}', the assembly its scripts "
              "project builds by default; the exported project.json names none, so the exported game runs "
              "without its scripts until scripting.assembly names the assembly the scripts project builds",
              display_utf8(assembly)
            ));
        }
    }
    CONJURE_TRY_ASSIGN(
      shipped.description().runtimeComponents,
      exported_runtime_components(
        output,
        moduleBinaries,
        shippedComponents,
        report.managedPublished,
        loaded.description()
      )
    );
    core::json::document document = shipped.to_json();
    document.set("cooked", true);
    document.set("cooked_root", std::string_view(COOKED_DIRECTORY));
    const core::result<void> written = document.write_file(output / PROJECT_FILE_NAME, true);
    if (!written.has_value()) {
        return export_error(export_pipeline::STEP_NAMES[5], written.get_error());
    }
    report.copiedFiles.emplace_back(PROJECT_FILE_NAME);
    current = phase::MOVE;
    if (settings.checkStartup && !report.runtimeFile.empty()) {
        const auto program = output / program_name(shipped);
        if (CONJURE_PLATFORM_WINDOWS && program.native().size() > LONGEST_PROGRAM_PATH) {
            report.startupCheck.status = "skipped";
            report.startupCheck.cause =
              "Game startup was not checked because the program path in the staging folder is too long for Windows.";
            report.warnings.push_back(report.startupCheck.cause);
            return core::result<void>::success();
        }
        current = phase::CHECK_STARTUP;
        startup.emplace(startup_game{
          output,
          program,
          programIdentity,
          !shipped.description().startupScene.empty(),
          shipped.description().scripting.enabled
        });
        if (progress) {
            progress("check_startup", 0.95f);
        }
    } else if (settings.checkStartup) {
        report.startupCheck.status = "noPlayer";
    }
    return core::result<void>::success();
}

core::result<void> export_run::state::move_into_place(export_wait wait) {
    const std::string_view step = export_pipeline::STEP_NAMES[5];
    // While the export waits only the file it waits for is asked about: a host visits this once a frame.
    if (fileInUse.has_value() && !core::vfs::is_file_in_use(*fileInUse).value_or(false)) {
        fileInUse.reset();
    }
    export_move move = {};
    std::vector<std::string> warnings = {};
    bool mayWait = wait == export_wait::BLOCK;
    while (!fileInUse.has_value()) {
        // Check ownership again after a blocking wait, just as on a later poll.
        warnings.clear();
        CONJURE_TRY_ASSIGN(const folder_use use, check_folder_use(step, folder, settings.replaceEarlierExport));
        const auto program = report.runtimeFile.empty() ? std::filesystem::path() : program_name(loaded);
        auto earlier = find_earlier_export(folder, sources, use, program);
        if (!earlier.has_value()) {
            return export_error(step, earlier.get_error());
        }
        if (!earlier.value().warning.empty()) {
            warnings.push_back(std::move(earlier.value().warning));
        }
        auto planned = work->plan_move(earlier.value().entries, earlier.value().programAlias, program);
        if (!planned.has_value()) {
            return export_error(step, planned.get_error());
        }
        move = std::move(planned).value();
        if (settings.requireNewDirectory && (!move.aside.empty() || !move.emptied.empty())) {
            return export_error(step, "The new export folder has changed. Choose another folder.");
        }
        if (use != folder_use::EXPORTED_GAME && !move.aside.empty()) {
            warnings.push_back(replaced_files_warning(folder, move.aside));
        }
        fileInUse = find_file_in_use(folder, move.aside);
        if (!fileInUse.has_value() || !mayWait) {
            break;
        }
        mayWait = false;
        constexpr f64 END_LIMIT_SECONDS = 2.0;
        fileInUse = wait_for_release(folder, move.aside, *fileInUse, END_LIMIT_SECONDS);
    }
    if (fileInUse.has_value()) {
        if (wait == export_wait::BLOCK) {
            return file_in_use_error(step, folder, *fileInUse);
        }
        tell_waiting(
          std::format("'{}' is in use: close the program that uses it to finish the export", display_utf8(*fileInUse))
        );
        return core::result<void>::success();
    }
    waitingFor.clear();
    if (confirmed) {
        CONJURE_TRY(confirmed->verify(folder));
    }
    if (startup) {
        // Revalidate even when a file in the previous export held up the swap for several frames.
        const auto verified = startup->verify(report.startupCheck.status != "passed");
        if (!verified.has_value()) {
            report.startupCheck.status = "failed";
            report.startupCheck.cause = verified.get_error().message();
            if (progress) {
                progress("check_startup", 0.95f);
            }
            return export_error("check_startup", report.startupCheck.cause);
        }
    }
    const core::result<void> moved = work->move_into_place(move, report.warnings);
    if (!moved.has_value()) {
        return export_error(step, std::format("moving the export into place: {}", moved.get_error().message()));
    }
    work.reset();
    if (settings.copyRuntime && !settings.distributionDirectory.empty()) {
        std::string deep = deep_game_warning(folder / program_name(loaded));
        if (!deep.empty()) {
            warnings.push_back(std::move(deep));
        }
    }
    std::ranges::move(warnings, std::back_inserter(report.warnings));
    end_step(phase::DONE, true);
    return core::result<void>::success();
}

void export_run::state::advance(export_wait wait, const std::function<bool()> &more) {
    if (current == phase::DONE) {
        return;
    }
    if (work && !work->owns_stage()) {
        fail(export_error("prepare", "The staging folder changed during export."));
        return;
    }
    if (pieces) {
        auto result = pieces->poll(more);
        if (!result) {
            return;
        }
        pieces.reset();
        capture.reset();
        if (result->has_value()) {
            *result = current == phase::COOK ? finish_cook() : finish_copy();
        }
        if (!result->has_value()) {
            fail(std::move(*result).get_error());
        }
        return;
    }
    if (tool.has_value()) {
        std::optional<core::result<void>> ended = poll_tool(*tool, wait, settings);
        if (!ended.has_value()) {
            return;
        }
        const std::string printed = std::move(tool->output);
        tool.reset();
        if (!ended->has_value()) {
            core::error error = std::move(*ended).get_error();
            if (current == phase::BUILD_MODULE) {
                error = addon_build_error(std::move(error), commands[nextCommand], printed, addons);
            }
            fail(std::move(error));
            return;
        }
        // What the piece that started the tool goes by when it is visited again, so that it starts nothing twice.
        ++nextCommand;
    }
    // A piece that neither starts a tool nor ends its step goes on to the next in the same call, so a call returns
    // with a tool running, a step ended, the move waiting for a file or the run ended, and an export without tools
    // takes one call a step.
    const usize step = step_index();
    do {
        core::result<void> worked = core::result<void>::success();
        switch (current) {
            case phase::BUILD_MODULE: {
                worked = build_module();
                break;
            }
            case phase::COOK: {
                worked = cook(static_cast<bool>(more));
                break;
            }
            case phase::MANAGED_SDK: {
                worked = copy_sdk(static_cast<bool>(more));
                break;
            }
            case phase::MANAGED_BEGIN: {
                worked = begin_managed();
                break;
            }
            case phase::MANAGED_COMMANDS: {
                worked = start_managed_command();
                break;
            }
            case phase::MANAGED_END: {
                worked = end_managed();
                break;
            }
            case phase::MODULES: {
                worked = export_modules(static_cast<bool>(more));
                break;
            }
            case phase::RUNTIME: {
                const bool background = more && settings.copyRuntime && !settings.distributionDirectory.empty();
                worked = copy_files(background, "Copying player files", [this](const export_copy_progress &tell) {
                    return copy_runtime(tell);
                });
                break;
            }
            case phase::PROJECT: {
                worked = write_project();
                if (current == phase::CHECK_STARTUP && wait == export_wait::POLL) {
                    return;
                }
                break;
            }
            case phase::CHECK_STARTUP: {
                if (wait == export_wait::POLL && !startup->finished()) {
                    tell_waiting(
                      startup->waiting()
                        ? std::format("Waiting for {}. A security scan may be in progress.", report.runtimeFile)
                        : std::string()
                    );
                    return;
                }
                waitingFor.clear();
                name_warnings(export_pipeline::STEP_NAMES[5]);
                startup->finish(false, report);
                name_warnings("check_startup");
                current = phase::MOVE;
                if (report.startupCheck.status != "passed") {
                    const auto review = settings.review.lock();
                    if (review && wait == export_wait::POLL) {
                        review->failure = report.startupCheck;
                        reviewing = true;
                        return;
                    }
                    worked = export_error("check_startup", report.startupCheck.cause);
                }
                break;
            }
            case phase::MOVE: {
                if (reviewing) {
                    const auto review = settings.review.lock();
                    if (review && !review->keep.has_value() && wait == export_wait::POLL) {
                        return;
                    }
                    if (!review || !review->keep.value_or(false)) {
                        fail(core::error(core::error_code::CANCELLED, "The staged export was discarded."));
                        return;
                    }
                    reviewing = false;
                    report.warnings.push_back(
                      std::format("Kept despite the failed startup check. {}", report.startupCheck.cause)
                    );
                    name_warnings("check_startup");
                }
                if (startup && !std::exchange(moveTold, true) && progress) {
                    // The check is over. What fails or waits from here on is about the files.
                    progress(export_pipeline::STEP_NAMES[5], 0.95f);
                }
                worked = move_into_place(wait);
                break;
            }
            case phase::DONE: {
                return;
            }
        }
        if (!worked.has_value()) {
            fail(std::move(worked).get_error());
            return;
        }
    } while (!pieces && !tool.has_value() && !fileInUse.has_value() && step_index() == step);
}

void export_run::state::fail(core::error error) {
    pieces.reset();
    capture.reset();
    endedBy = std::move(error);
    // In this order: the tool is gone before the directory it works in is removed. Destroying the tool waits for it
    // and for whatever holds its output; other processes it started are told to end and not waited for, so the
    // directory may still be in use, and then it stays with a warning (managed_export_staging).
    tool.reset();
    if (current == phase::BUILD_MODULE) {
        settle_last_builds(false);
    }
    addonLock.release();
    if (current == phase::CHECK_STARTUP) {
        startup->finish(true, report);
    }
    startup.reset();
    staging.reset();
    // The chosen folder is as it was before the export: what the steps wrote goes, and so do the folders begin() made.
    work.reset();
    remove_created_folders(createdFolders);
    waitingFor.clear();
    // The report goes no further, but what it warns of may be why the export failed.
    name_warnings("");
    current = phase::DONE;
}
