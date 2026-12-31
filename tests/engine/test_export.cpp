#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"
#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/script_package.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_assets.h"
#include "conjure/testing/test_environment.h"
#include "engine_test_support.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_pack.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/binary_asset.h"
#include "conjure/core/dynamic_library.h"
#include "conjure/core/executable_path.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/string_id.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"
#include "conjure/modules/module_abi.h"
#include "conjure/modules/module_consumer.h"
#include "conjure/modules/module_error.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_manifest.h"
#include "conjure/modules/module_registry.h"
#include "conjure/modules/module_types.h"
#include "conjure/scene/components.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"
#include "conjure/scripting/native_api_hash.h"
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_runtime.h"
#endif
#include "conjure/text/register.h"
#include "conjure/ui/draw_data.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_runtime.h"
#include "engine/export_commands.h"
#include "engine/export_startup.h"
#include "engine/game_icon.h"
#include "conjure/platform/null_backend.h"
#include "engine/script_asset_source.h"
#include "text/freetype/freetype_component.h"

// A write that fails halfway, as on a full drive, needs the operating system's own limit on the size of a file.
#if CONJURE_PLATFORM_LINUX
    #include <sys/resource.h>

    #include <csignal>
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/core/image.h"
    #include "conjure/renderer/texture_asset.h"
    #include "conjure/testing/golden_image.h"
    #include "conjure/testing/raster_draw_list.h"
    #include "conjure/testing/soft_raster.h"
    #include "conjure/testing/ui_golden.h"
    #include "conjure/text/glyph_atlas.h"
    #include "conjure/text/glyph_pool.h"
    #include "conjure/text/text_layout.h"
    #include "engine/subsystems/renderer_subsystem.h"
    #include "engine/subsystems/ui_subsystem.h"
#endif
#if CONJURE_ENGINE_TEST_HAS_DOTNET && defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/bindings/bindings_subsystem.h"
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// export.h (docs/design/06_engine_loop.md 3.6, R21): the six steps over a temp project with null backends,
// then the exported folder booted headless as a cooked project. Step 5 runs over a stand-in distribution folder
// of fake files, the Visual C++ runtime DLLs of a Windows Distribution build (code sweep F790), the debug runtime
// that must stay behind, and the licence notices a build writes next to the runtime (06 D15, code sweep F200)
// among them. Step 1 runs conjure_export_tool_stub (export_tool_stub.cpp) as its cmake, which records the command
// line it was given.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    [[nodiscard]] application_desc project_desc(project loaded, u64 maxFrames) {
        engine_config config = engine_test::inline_config();
        config.projectPath = loaded.root_directory();
        config.maxFrames = maxFrames;
        loaded.apply_to(config);
        application_desc desc = engine_test::make_desc(config);
        desc.project = std::move(loaded);
        return desc;
    }

    // What export_report::warnings says when the distribution directory of an MSVC runtime holds no Visual C++
    // runtime DLL.
    constexpr std::string_view REDISTRIBUTABLE_WARNING = "Microsoft Visual C++ Redistributable";
    // What it says when the distribution directory holds libraries of the debug runtime.
    constexpr std::string_view DEBUG_RUNTIME_WARNING = "debug Visual C++ runtime";
    // What it says when Windows cannot start the exported game in its folder.
    constexpr std::string_view CANNOT_START_WARNING = "Windows can't start it in this folder";
    // What it says when the distribution directory holds no licence notices.
    constexpr std::string_view NOTICES_WARNING = "without their licence notices";

    [[nodiscard]] std::string runtime_name() {
        return CONJURE_PLATFORM_WINDOWS ? "conjure_runtime.exe" : "conjure_runtime";
    }

    [[nodiscard]] std::string game_program(std::string_view name) {
        return std::string(name) + (CONJURE_PLATFORM_WINDOWS ? ".exe" : "");
    }

    /// <summary>
    /// The stand-in distribution folder "dist" of a temp directory, as a Distribution build lays it out: the
    /// runtime executable and the shared library, both empty.
    /// </summary>
    void write_distribution(const temp_directory &directory) {
        CONJURE_REQUIRE_OK(directory.write_text("dist/" + runtime_name(), ""));
        CONJURE_REQUIRE_OK(directory.write_text("dist/" + core::dynamic_library::decorate_name("conjure_shared"), ""));
    }

    /// <summary>
    /// Exports the project into 'outputDir' with step 5 copying from the "dist" folder of 'directory' (no native
    /// module, no managed code) and returns what the pipeline answered.
    /// </summary>
    [[nodiscard]] core::result<export_report> export_with_runtime(
      const project &loaded,
      const temp_directory &directory,
      const std::filesystem::path &outputDir,
      bool copyShaders
    ) {
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.distributionDirectory = directory.path() / "dist";
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = true;
        settings.copyShaders = copyShaders;
        core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();
        return ran;
    }

    // The files conjure_export_tool_stub (export_tool_stub.cpp) keeps in its working directory, the project root
    // for export step 1: the command lines it was given, one per line, and the behaviour a case asks of it.
    constexpr std::string_view STUB_CALLS_FILE = "export_stub_calls.txt";
    constexpr std::string_view STUB_MODE_FILE = "export_stub_mode.txt";
    // The module.json of a native game module, whose binary step 1 builds.
    constexpr std::string_view NATIVE_MODULE_MANIFEST =
      R"({"schema": 1, "name": "native_game", "version": "1.0.0", "engine": "*", "binary": "native_game"})";

    /// <summary>
    /// Makes the project at 'root' one that was opened with a C++ add-on in its own folder: registers and loads the
    /// module without a binary, since one that does not exist fails at boot, then writes the module.json that declares
    /// it. Step 1 reads the file from disk again.
    /// </summary>
    void open_native_module(application &app, const std::filesystem::path &root) {
        const auto write = [&root](std::string_view text) {
            std::ofstream manifest(core::native_path(root / "module.json"), std::ios::binary | std::ios::trunc);
            REQUIRE(manifest.is_open());
            manifest << text;
        };
        write(R"({"schema": 1, "name": "native_game", "version": "1.0.0", "engine": "*"})");
        auto &manager = CONJURE_REQUIRE_NOT_NULL(app.context().modules);
        const auto added = manager.add_manifest(root / "module.json");
        CONJURE_REQUIRE_OK(added);
        CONJURE_REQUIRE_OK(manager.load(added.value()));
        write(NATIVE_MODULE_MANIFEST);
    }

    /// <summary>
    /// Exports 'loaded' into 'outputDir' with step 1 running 'cmake' and no managed code or runtime. The project's own
    /// add-on (open_native_module) is there once the application is up and, when 'mode' is not empty, the stub's mode
    /// file.
    /// </summary>
    [[nodiscard]] core::result<export_report> export_native(
      const project &loaded,
      const std::filesystem::path &outputDir,
      const std::string &cmake,
      f64 timeoutSeconds,
      std::string_view mode
    ) {
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        const std::filesystem::path root = loaded.root_directory();
        open_native_module(app, root);
        if (!mode.empty()) {
            std::ofstream modeFile(root / STUB_MODE_FILE, std::ios::binary | std::ios::trunc);
            REQUIRE(modeFile.is_open());
            modeFile << mode << '\n';
        }
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = true;
        settings.cmakeExecutable = cmake;
        settings.processTimeoutSeconds = timeoutSeconds;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();
        return ran;
    }

    /// <summary>
    /// Exports the project into 'outputDir' with nothing but steps 2, 4 and 6 (no native module, no managed code, no
    /// runtime) and returns what the pipeline answered.
    /// </summary>
    [[nodiscard]] core::result<export_report> export_content(
      const project &loaded,
      const std::filesystem::path &outputDir
    ) {
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.replaceEarlierExport = true;
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();
        return ran;
    }

    /// <summary>
    /// Exports the project into 'outputDir' naming 'distribution' as the distribution directory, copying the runtime
    /// from it when 'copyRuntime' is set (no native module, no managed code, no shaders), and returns what the
    /// pipeline answered.
    /// </summary>
    [[nodiscard]] core::result<export_report> export_from_distribution(
      const project &loaded,
      const std::filesystem::path &outputDir,
      const std::filesystem::path &distribution,
      bool copyRuntime
    ) {
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.replaceEarlierExport = true;
        settings.distributionDirectory = distribution;
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = copyRuntime;
        settings.copyShaders = false;
        core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();
        return ran;
    }

    // What export_report::warnings says when the output folder holds names an export writes but is no earlier export.
    constexpr std::string_view NOT_AN_EXPORT_WARNING = "no project.json of an earlier export";
    // What it says when the output folder holds an earlier export but also a folder the export reads from.
    constexpr std::string_view READS_FROM_OUTPUT_WARNING = "holds an earlier export, but this export reads from";
    // What it says when the runtime of an earlier export went and step 5 copied none.
    constexpr std::string_view RUNTIME_REMOVED_WARNING = "the runtime of the earlier export was removed";

    /// <summary>
    /// True when 'directory' holds the project.json of an export ("cooked": true).
    /// </summary>
    [[nodiscard]] bool holds_cooked_project(const std::filesystem::path &directory) {
        const core::result<core::json::document> parsed = core::json::document::parse_file(directory / "project.json");
        return parsed.has_value() && parsed.value().root()["cooked"].as_bool();
    }

    /// <summary>
    /// How often an export that copies the runtime from a directory without Visual C++ runtime DLLs names the
    /// redistributable: once where the build imports those DLLs, which is a Windows build against Microsoft's
    /// standard library and its DLL runtime (/MD). On Linux and macOS, in a Windows build against another
    /// standard library and in one against the static runtime, such a directory is complete.
    /// </summary>
    [[nodiscard]] usize expected_redistributable_warnings() {
#if CONJURE_PLATFORM_WINDOWS && CONJURE_STDLIB_MSVC
        return (modules::ABI_SIGNATURE_RUNTIME_FLAGS & modules::ABI_RUNTIME_DYNAMIC_CRT) != 0 ? usize{1} : usize{0};
#else
        return usize{0};
#endif
    }

    [[nodiscard]] std::string file_text(const std::filesystem::path &path) {
        std::ifstream stream(extended_length_path(path), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    /// <summary>
    /// Advances 'run' with POLL until the report a stand-in tool writes to 'file' can be read, or until the run
    /// ends, and returns the report (empty when the run ended first). The stand-in renames its report into place
    /// whole, but on Windows the name is visible a moment before the file can be opened (the rename still holds
    /// it), so the report's text is what the calls wait for, not the name.
    /// </summary>
    [[nodiscard]] std::string poll_until_report(export_run &run, const std::filesystem::path &file) {
        std::string report = file_text(file);
        while (!run.finished() && report.empty()) {
            run.advance(export_wait::POLL);
            report = file_text(file);
        }
        return report;
    }

    /// <summary>
    /// Checks that the report accounts for every step of export_pipeline::STEP_NAMES once (code sweep F080 (e)):
    /// 'skipped' in skippedSteps and every other step in steps, both in step order.
    /// </summary>
    void check_steps(const export_report &report, const std::vector<std::string_view> &skipped) {
        std::vector<std::string> expectedSteps = {};
        std::vector<std::string> expectedSkipped = {};
        for (const std::string_view name : export_pipeline::STEP_NAMES) {
            if (std::find(skipped.begin(), skipped.end(), name) != skipped.end()) {
                expectedSkipped.emplace_back(name);
            } else {
                expectedSteps.emplace_back(name);
            }
        }
        REQUIRE(expectedSkipped.size() == skipped.size());
        CHECK(report.steps.size() + report.skippedSteps.size() == export_pipeline::STEP_NAMES.size());
        CHECK(report.steps == expectedSteps);
        CHECK(report.skippedSteps == expectedSkipped);
    }

    [[nodiscard]] usize count_warnings(const export_report &report, std::string_view needle) {
        const auto names = [needle](const std::string &warning) {
            return warning.find(needle) != std::string::npos;
        };
        return static_cast<usize>(std::count_if(report.warnings.begin(), report.warnings.end(), names));
    }

    /// <summary>
    /// How often 'argument' appears in an argument list.
    /// </summary>
    [[nodiscard]] usize count_argument(const std::vector<std::string> &arguments, std::string_view argument) {
        return static_cast<usize>(std::count(arguments.begin(), arguments.end(), argument));
    }

    /// <summary>
    /// The arguments that start with 'prefix', in their order.
    /// </summary>
    [[nodiscard]] std::vector<std::string> arguments_with_prefix(
      const std::vector<std::string> &arguments,
      std::string_view prefix
    ) {
        std::vector<std::string> found = {};
        for (const std::string &argument : arguments) {
            if (argument.starts_with(prefix)) {
                found.push_back(argument);
            }
        }
        return found;
    }

    /// <summary>
    /// The argument that follows the first 'flag'; empty when the flag is missing or comes last.
    /// </summary>
    [[nodiscard]] std::string argument_after(const std::vector<std::string> &arguments, std::string_view flag) {
        const auto found = std::find(arguments.begin(), arguments.end(), flag);
        if (found == arguments.end() || found + 1 == arguments.end()) {
            return {};
        }
        return *(found + 1);
    }

    /// <summary>
    /// The path as UTF-8, the encoding core::process takes; path::string() would give the ANSI code page on
    /// Windows.
    /// </summary>
    [[nodiscard]] std::string utf8(const std::filesystem::path &path) {
        const std::u8string text = path.u8string();
        return std::string(text.begin(), text.end());
    }

    /// <summary>
    /// 'relative' below the root of the working directory's volume (C:\ on Windows, / elsewhere): the absolute path
    /// managed_export_commands requires, for the cases that only build command lines and touch no file.
    /// </summary>
    [[nodiscard]] std::filesystem::path absolute_path(const std::filesystem::path &relative) {
        std::error_code error = {};
        const std::filesystem::path current = std::filesystem::current_path(error);
        REQUIRE_MESSAGE(!error, "reading the working directory: " << error.message());
        return current.root_path() / relative;
    }

    /// <summary>
    /// The application of an export with scripting on the null host, which needs no .NET runtime: step 3 runs
    /// whenever the configuration enables scripting.
    /// </summary>
    [[nodiscard]] application_desc scripted_desc(project loaded, bool exportDebugSymbols) {
        application_desc desc = project_desc(std::move(loaded), 0);
        desc.config.scripting.enabled = true;
        desc.config.scripting.required = false;
        desc.config.scripting.useNullHost = true;
        desc.config.scripting.hotReload = false;
        desc.config.scripting.exportDebugSymbols = exportDebugSymbols;
        return desc;
    }

    /// <summary>
    /// The manifest conjure_managed_sdk_export writes (export_pipeline::MANAGED_SDK_MANIFEST_NAME) with this engine's
    /// native API hash.
    /// </summary>
    [[nodiscard]] std::string prebuilt_manifest() {
        return std::format(
          "{{\n  \"schema_version\": 1,\n  \"kind\": \"conjure_managed_sdk_export\",\n  \"host_mode\": "
          "\"framework_dependent\",\n  \"native_api_hash\": \"0x{:016X}\"\n}}\n",
          CONJURE_NATIVE_API_HASH
        );
    }

    // The stand-in files of a prebuilt SDK, as conjure_managed_sdk_export publishes them; their content is their name.
    constexpr std::array<std::string_view, 9> PREBUILT_FILES = {
        "Conjure.Bootstrap.dll",
        "Conjure.Bootstrap.deps.json",
        "Conjure.Bootstrap.pdb",
        "Conjure.Bootstrap.runtimeconfig.json",
        "Conjure.Managed.dll",
        "Conjure.Managed.deps.json",
        "Conjure.Managed.PDB",
        "Conjure.Managed.xml",
        "Conjure.Ui.dll",
    };

    /// <summary>
    /// Lays out a stand-in prebuilt SDK in the folder 'relative' of 'directory' (PREBUILT_FILES and 'manifest' under
    /// export_pipeline::MANAGED_SDK_MANIFEST_NAME) and returns the folder.
    /// </summary>
    [[nodiscard]] std::filesystem::path write_prebuilt_sdk(
      const temp_directory &directory,
      std::string_view relative,
      std::string_view manifest
    ) {
        for (const std::string_view name : PREBUILT_FILES) {
            CONJURE_REQUIRE_OK(directory.write_text(std::format("{}/{}", relative, name), name));
        }
        CONJURE_REQUIRE_OK(directory.write_text(
          std::format("{}/{}", relative, export_pipeline::MANAGED_SDK_MANIFEST_NAME),
          manifest
        ));
        return directory.file(relative);
    }

    /// <summary>
    /// Exports 'loaded' with scripting on the null host (export mode and debug symbols from 'scripting') and nothing
    /// but the managed step: step 3 copies the prebuilt SDK 'prebuilt' into 'outputDir' and builds 'scriptsProject'
    /// (empty for no game scripts, so no dotnet runs) with 'dotnet'. The log level is INFO, so the staging line of
    /// step 3 (STAGING_LINE) shows whether the step went as far as building.
    /// </summary>
    [[nodiscard]] core::result<export_report> export_prebuilt(
      const project &loaded,
      const scripting_settings &scripting,
      const std::filesystem::path &prebuilt,
      const std::filesystem::path &outputDir,
      const std::filesystem::path &dotnet,
      const std::filesystem::path &scriptsProject
    ) {
        application_desc desc = scripted_desc(loaded, scripting.exportDebugSymbols);
        desc.config.scripting.exportMode = scripting.exportMode;
        desc.config.logLevel = core::log_level::INFO;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.replaceEarlierExport = true;
        settings.buildNativeModule = false;
        settings.copyRuntime = false;
        settings.prebuiltManagedDirectory = prebuilt;
        settings.scriptsProject = scriptsProject;
        const std::u8string dotnetText = dotnet.u8string();
        settings.dotnetExecutable = std::string(dotnetText.begin(), dotnetText.end());
        core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();
        return ran;
    }

    // The INFO lines in which publish_managed names its MSBuild staging directory and the artifacts directory both
    // dotnet commands compile in; each is followed by the path (generic, UTF-8) and a closing quote.
    constexpr std::string_view STAGING_LINE = "export: MSBuild staging directory '";
    constexpr std::string_view ARTIFACTS_LINE = "export: managed artifacts directory '";

    /// <summary>
    /// The paths the captured INFO lines name after 'prefix', in their order.
    /// </summary>
    [[nodiscard]] std::vector<std::filesystem::path> logged_paths(const log_capture &logs, std::string_view prefix) {
        std::vector<std::filesystem::path> paths = {};
        for (const std::string &line : logs.messages(core::log_level::INFO)) {
            const usize start = line.find(prefix);
            if (start == std::string::npos) {
                continue;
            }
            const usize first = start + prefix.size();
            const usize last = line.find('\'', first);
            REQUIRE_MESSAGE(last != std::string::npos, line);
            const std::string text = line.substr(first, last - first);
            paths.emplace_back(std::u8string(text.begin(), text.end()));
        }
        return paths;
    }

    /// <summary>
    /// Writes 'text' to 'path', creating its folders; temp_directory::write_text takes a narrow name, which cannot
    /// spell a non-ASCII folder on Windows. The calls go through extended_length_path() (#281): the case's temp
    /// directory lies in the build tree, and from a deep checkout a fixture passes Windows' MAX_PATH. The messages
    /// name the classic path.
    /// </summary>
    void write_file(const std::filesystem::path &path, std::string_view text) {
        std::error_code error = {};
        std::filesystem::create_directories(extended_length_path(path.parent_path()), error);
        REQUIRE_MESSAGE(!error, "creating the folder of " << utf8(path) << ": " << error.message());
        std::ofstream stream(extended_length_path(path), std::ios::binary | std::ios::trunc);
        REQUIRE_MESSAGE(stream.is_open(), "opening " << utf8(path));
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        stream.close();
        REQUIRE_MESSAGE(static_cast<bool>(stream), "writing " << utf8(path));
    }

#if CONJURE_ENGINE_TEST_HAS_DOTNET
    // The limits of the [dotnet][slow] cases. The export gives up on a dotnet command after
    // DOTNET_COMMAND_SECONDS and the case on a git command or the path check after TOOL_SECONDS, so one SUBCASE
    // (two dotnet commands, at most four git commands and the check) ends within DOTNET_SUBCASE_SECONDS. A case
    // carries that times its number of SUBCASEs as its doctest timeout, and tests/engine/CMakeLists.txt gives the
    // CTest entries of the largest case a minute more, so a slow export fails naming the command that hung
    // instead of being killed by CTest without a word.
    constexpr f64 DOTNET_COMMAND_SECONDS = 360.0;
    constexpr f64 TOOL_SECONDS = 60.0;
    constexpr f64 DOTNET_SUBCASE_SECONDS = 2.0 * DOTNET_COMMAND_SECONDS + 5.0 * TOOL_SECONDS;

    /// <summary>
    /// Copies a file or a folder (with everything in it) of the source tree to 'destination', which may lie past
    /// Windows' MAX_PATH: the calls go through extended_length_path(), as write_file's do (#281). The messages name
    /// the classic paths.
    /// </summary>
    void copy_from_source(std::string_view relative, const std::filesystem::path &destination) {
        const std::filesystem::path source = std::filesystem::path(CONJURE_ENGINE_TEST_SOURCE_DIR) / relative;
        std::error_code error = {};
        std::filesystem::create_directories(extended_length_path(destination.parent_path()), error);
        REQUIRE_MESSAGE(!error, "creating " << destination.parent_path().string() << ": " << error.message());
        std::filesystem::copy(
          extended_length_path(source),
          extended_length_path(destination),
          std::filesystem::copy_options::recursive,
          error
        );
        REQUIRE_MESSAGE(
          !error, "copying " << source.string() << " to " << destination.string() << ": " << error.message()
        );
    }

    /// <summary>
    /// True when 'data' holds 'root' as UTF-8 or as UTF-16LE text, with '/' or a backslash between its components and
    /// ASCII letters compared without case: the spellings a compiler records a folder in. A narrow check of the
    /// assembly bytes; tools/check_distribution_paths.py also reads the documents of a portable .pdb.
    /// </summary>
    [[nodiscard]] bool holds_root(std::string_view data, const std::filesystem::path &root) {
        const std::u8string generic = root.generic_u8string();
        const std::string forward(generic.begin(), generic.end());
        std::string backward = forward;
        std::replace(backward.begin(), backward.end(), '/', '\\');
        const std::string lowered = core::str::to_lower(data);
        for (const std::string &spelling : {forward, backward}) {
            const std::string needle = core::str::to_lower(spelling);
            std::string wide = {};
            for (const char character : needle) {
                wide += character;
                wide += '\0';
            }
            if (lowered.find(needle) != std::string::npos || lowered.find(wide) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// The NUL-terminated string of 'data' that ends with 'suffix', such as the .pdb path of an assembly's CodeView
    /// entry; empty when no string ends so.
    /// </summary>
    [[nodiscard]] std::string string_ending_with(std::string_view data, std::string_view suffix) {
        usize position = data.find(suffix);
        while (position != std::string_view::npos) {
            const usize end = position + suffix.size();
            if (end == data.size() || data[end] == '\0') {
                const usize terminator = data.rfind('\0', position);
                const usize start = terminator == std::string_view::npos ? 0 : terminator + 1;
                return std::string(data.substr(start, end - start));
            }
            position = data.find(suffix, position + 1);
        }
        return {};
    }

    /// <summary>
    /// Lays out in 'directory' what the engine side of a [dotnet] export builds and returns the bootstrap project:
    /// global.json, so that the SDK the repository pins builds it; an empty git repository, which gives no source
    /// root as a folder outside git gives none, so the case behaves the same whether the build tree lies in a
    /// checkout or not; and copies of managed/Directory.Build.props, Conjure.Bootstrap, Conjure.Managed and
    /// Conjure.Ui (which Conjure.Managed references) below engine/managed.
    /// </summary>
    [[nodiscard]] std::filesystem::path stage_engine_managed(const temp_directory &directory) {
        CONJURE_REQUIRE_OK(directory.write_text(".git/HEAD", "ref: refs/heads/main\n"));
        for (const std::string_view folder : {"objects", "refs/heads"}) {
            CAPTURE(folder);
            std::error_code error = {};
            std::filesystem::create_directories(directory.path() / ".git" / std::filesystem::path(folder), error);
            REQUIRE_FALSE(error);
        }
        copy_from_source("global.json", directory.path() / "global.json");
        const std::filesystem::path engineManaged = directory.path() / "engine" / "managed";
        copy_from_source("managed/Directory.Build.props", engineManaged / "Directory.Build.props");
        copy_from_source("managed/Conjure.Bootstrap", engineManaged / "Conjure.Bootstrap");
        copy_from_source("managed/Conjure.Managed", engineManaged / "Conjure.Managed");
        copy_from_source("managed/Conjure.Ui", engineManaged / "Conjure.Ui");
        return engineManaged / "Conjure.Bootstrap" / "Conjure.Bootstrap.csproj";
    }

    /// <summary>
    /// Exports 'loaded' into 'outputDir' with the real dotnet and nothing but the managed step: the publish of
    /// 'bootstrapProject', then the build of 'scriptsProject', both compiling in 'artifactsDirectory' (empty: the
    /// pipeline's default). Step 5 copies from 'distribution' when it is not empty, and copies no runtime otherwise.
    /// The log level is INFO, so a log_capture sees the lines that name the directories.
    /// </summary>
    [[nodiscard]] core::result<export_report> export_managed(
      const project &loaded,
      bool exportDebugSymbols,
      const std::filesystem::path &bootstrapProject,
      const std::filesystem::path &scriptsProject,
      const std::filesystem::path &outputDir,
      const std::filesystem::path &artifactsDirectory,
      const std::filesystem::path &distribution = {}
    ) {
        application_desc desc = scripted_desc(loaded, exportDebugSymbols);
        desc.config.logLevel = core::log_level::INFO;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = false;
        settings.copyRuntime = !distribution.empty();
        settings.distributionDirectory = distribution;
        settings.dotnetExecutable = CONJURE_ENGINE_TEST_DOTNET;
        settings.bootstrapProject = bootstrapProject;
        settings.scriptsProject = scriptsProject;
        settings.artifactsDirectory = artifactsDirectory;
        settings.processTimeoutSeconds = DOTNET_COMMAND_SECONDS;
        core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();
        return ran;
    }

    /// <summary>
    /// Runs the git found at configure time in 'repository' and requires it to succeed. Neither the system's nor the
    /// user's git configuration is read (no hook, signing or line-ending rule of the machine applies) and the
    /// identity of the commit is given on the command line. core.longpaths, which Git for Windows otherwise takes
    /// from the system's configuration, lets it reach a file past MAX_PATH in a fixture of a deep checkout (#281);
    /// git elsewhere ignores the key.
    /// </summary>
    void run_git(const std::filesystem::path &repository, const std::vector<std::string> &arguments) {
        core::process_desc desc = {};
        desc.executable = CONJURE_ENGINE_TEST_GIT;
        desc.arguments = {
            "-c",
            "user.name=Conjure Test",
            "-c",
            "user.email=test@example.invalid",
            "-c",
            "commit.gpgsign=false",
            "-c",
            "core.hooksPath=.git/no_hooks",
            "-c",
            "core.longpaths=true",
        };
        desc.arguments.insert(desc.arguments.end(), arguments.begin(), arguments.end());
        desc.workingDirectory = repository;
        // A global configuration file that does not exist is read as empty.
        desc.environment = {
            {"GIT_CONFIG_NOSYSTEM", "1"},
            {"GIT_CONFIG_GLOBAL", utf8(repository / ".git" / "no_global_config")},
        };
        desc.mergeStderr = true;
        desc.timeoutSeconds = TOOL_SECONDS;
        CAPTURE(arguments.front());
        const core::result<core::process_result> ran = core::process::run(desc);
        CONJURE_REQUIRE_OK(ran);
        REQUIRE_FALSE(ran.value().timedOut);
        REQUIRE_MESSAGE(ran.value().exitCode == 0, ran.value().standardOutput);
    }

    /// <summary>
    /// The owner and name of the GitHub remote commit_everything gives its repository. In a CI build Source Link
    /// would write them into every .pdb, as part of the URL its map derives from the remote (#279), so no binary an
    /// export ships may hold them.
    /// </summary>
    constexpr std::string_view FIXTURE_REMOTE_REPOSITORY = "conjure-engine/export-fixture";

    /// <summary>
    /// Turns the stand-in .git of stage_engine_managed into a real repository holding one commit of everything in
    /// 'directory', with a GitHub remote (never contacted, FIXTURE_REMOTE_REPOSITORY) from which Source Link would
    /// derive its URLs: the layout in which source control gives the SDK a source root of its own.
    /// </summary>
    void commit_everything(const temp_directory &directory) {
        std::error_code error = {};
        std::filesystem::remove_all(directory.path() / ".git", error);
        REQUIRE_MESSAGE(!error, "removing the stand-in .git: " << error.message());
        run_git(directory.path(), {"init", "-q"});
        run_git(directory.path(), {"add", "-A"});
        run_git(directory.path(), {"commit", "-q", "-m", "export fixture"});
        const std::string remote = std::format("https://github.com/{}.git", FIXTURE_REMOTE_REPOSITORY);
        run_git(directory.path(), {"remote", "add", "origin", remote});
    }

    /// <summary>
    /// The folders no managed binary of a [dotnet] export may name: the case's temp directory, the checkout, the build
    /// tree and the system's temporary directory, below which the export's staging directory and its default
    /// artifacts directory lie (the staging directory itself is gone once the export returns, and
    /// tools/check_distribution_paths.py takes existing folders only).
    /// </summary>
    [[nodiscard]] std::vector<std::filesystem::path> machine_roots(const temp_directory &directory) {
        std::error_code error = {};
        const std::filesystem::path temporary = std::filesystem::temp_directory_path(error);
        REQUIRE_MESSAGE(!error, "finding the temporary directory: " << error.message());
        return {
            directory.path(),
            std::filesystem::path(CONJURE_ENGINE_TEST_SOURCE_DIR),
            std::filesystem::path(CONJURE_ENGINE_TEST_BINARY_DIR),
            std::filesystem::absolute(temporary, error),
        };
    }

    /// <summary>
    /// Checks that no binary holds one of 'roots' or a SourceLink map (#279): in the bytes of each file (holds_root,
    /// and the remote of commit_everything, which a map would name), then, when Python was found at configure time,
    /// with tools/check_distribution_paths.py --no-source-link, which also reads the documents of the .pdb files and
    /// finds a SourceLink map by its kind.
    /// </summary>
    void check_no_machine_paths(
      const std::vector<std::filesystem::path> &binaries,
      const std::vector<std::filesystem::path> &roots
    ) {
        for (const std::filesystem::path &binary : binaries) {
            CAPTURE(binary.string());
            const std::string data = file_text(binary);
            for (const std::filesystem::path &root : roots) {
                CAPTURE(root.string());
                CHECK_FALSE(holds_root(data, root));
            }
            CHECK(data.find(FIXTURE_REMOTE_REPOSITORY) == std::string::npos);
        }

        const std::string_view python = CONJURE_ENGINE_TEST_PYTHON;
        if (python.empty()) {
            MESSAGE("no Python interpreter was found at configure time: the documents of the .pdb files are not "
                    "checked by tools/check_distribution_paths.py");
            return;
        }
        core::process_desc check = {};
        check.executable = std::string(python);
        check.arguments = {
            "-I",
            utf8(std::filesystem::path(CONJURE_ENGINE_TEST_SOURCE_DIR) / "tools" / "check_distribution_paths.py"),
        };
        for (const std::filesystem::path &root : roots) {
            check.arguments.emplace_back("--root");
            check.arguments.push_back(utf8(root));
        }
        for (const std::filesystem::path &binary : binaries) {
            check.arguments.emplace_back("--binary");
            check.arguments.push_back(utf8(binary));
        }
        check.arguments.emplace_back("--no-source-link");
        check.mergeStderr = true;
        check.timeoutSeconds = TOOL_SECONDS;
        const core::result<core::process_result> checked = core::process::run(check);
        CONJURE_REQUIRE_OK(checked);
        CHECK_MESSAGE(checked.value().exitCode == 0, checked.value().standardOutput);
    }
#endif
}

TEST_SUITE("engine/export") {

    TEST_CASE("startup_check - only advancing load or frame milestones renew the 30 second deadline") {
        startup_watch watch = {};
        export_startup_check result = {};
        const auto loading = core::json::object({{"progress", 2}, {"frames", 0}});
        const auto frame = core::json::object({{"progress", 5}, {"frames", 1}});
        CHECK_FALSE(watch.expired(29.9));
        CHECK(watch.expired(30.0));
        watch.observe(loading.root(), 20.0, result);
        CHECK_FALSE(watch.expired(49.9));
        watch.observe(frame.root(), 45.0, result);
        CHECK(result.frames == 1);
        CHECK_FALSE(watch.expired(74.9));
        watch.observe(frame.root(), 74.0, result);
        watch.observe(loading.root(), 74.0, result);
        CHECK(watch.expired(75.0));
        CHECK(result.frames == 1);
    }

    TEST_CASE("startup_check - a scanner hold and game inactivity have separate deadlines and explanations") {
        startup_watch watch = {};
        watch.held(4.0);
        watch.held(25.0);
        CHECK_FALSE(watch.expired(33.9));
        CHECK(watch.expired(34.0));
        const auto held = watch.timeout();
        CHECK(held.is(core::error_code::TIMEOUT));
        CHECK(held.message().find("security scan") != std::string::npos);
        CHECK(held.message().find("no progress") == std::string::npos);

        // A successful launch after 25 seconds of waiting still has the full time to boot.
        startup_watch released = {};
        released.held(0.0);
        released.launched(25.0);
        CHECK_FALSE(released.expired(54.9));
        CHECK(released.expired(55.0));
        const auto idle = released.timeout();
        CHECK(idle.is(core::error_code::TIMEOUT));
        CHECK(idle.message().find("no progress") != std::string::npos);
        CHECK(idle.message().find("security scan") == std::string::npos);
    }

    TEST_CASE("startup_check - a crash names the exit code unless the runtime reported a cause") {
        CHECK(startup_failure("warning: missing texture\n", -9) == "The game exited with code -9.");
        const std::string tail(4096, 'x');
        CHECK(startup_failure(tail, 5) == "The game exited with code 5.");
        CHECK(startup_failure("note: conjure_runtime: not the cause\n", 2) == "The game exited with code 2.");
        CHECK(startup_failure("warning\r\nconjure_runtime: scene missing\r\ntrace", 2)
          == "conjure_runtime: scene missing");
        CHECK(startup_failure("conjure_runtime: failed\n", 1) == "conjure_runtime: failed");
        CHECK(startup_failure("conjure_runtime: failed\ntrace conjure_runtime: earlier\n", 1)
          == "conjure_runtime: failed");
    }

    TEST_CASE("startup_check - exit zero still needs a final report for this scene and script setting") {
        startup_watch watch = {};
        export_startup_check result = {};
        const auto receipt = [](int frames, bool complete) {
            return core::json::object({
              {"progress", 64}, {"frames", frames}, {"scene", "loaded"}, {"scripts", "started"}, {"complete", complete}
            });
        };
        CHECK_FALSE(watch.confirms({}, true, true));
        CHECK_FALSE(watch.confirms(receipt(59, true).root(), true, true));
        CHECK_FALSE(watch.confirms(receipt(60, false).root(), true, true));
        const auto finished = receipt(60, true);
        watch.observe(finished.root(), 1.0, result);
        CHECK(watch.confirms(finished.root(), true, true));
        CHECK_FALSE(watch.confirms(finished.root(), false, true));
        CHECK_FALSE(watch.confirms(finished.root(), true, false));
        CHECK(result.scene == "loaded");
        CHECK(result.scripts == "started");
    }

    TEST_CASE("startup_check - a leftover scratch folder warns without replacing the actual outcome") {
        startup_outcome outcome = {};
        const auto path = absolute_path("startup scratch");
        const core::status locked = core::error(core::error_code::IO_FAILURE, "held by a scanner");
        SUBCASE("the game passed") {
            outcome.check.frames = 60;
            outcome.complete(core::status::success(), path, locked);
            CHECK(outcome.check.status == "passed");
            CHECK(outcome.check.frames == 60);
            CHECK(outcome.check.cause.empty());
        }
        SUBCASE("the game timed out") {
            const core::status late = core::error(core::error_code::TIMEOUT, "game stopped responding");
            outcome.complete(late, path, locked);
            CHECK(outcome.check.status == "timedOut");
            CHECK(outcome.check.cause == "game stopped responding");
        }
        CHECK(outcome.warning.find("startup scratch") != std::string::npos);
        CHECK(outcome.warning.find("held by a scanner") != std::string::npos);
    }

    TEST_CASE("startup_check - logs and Conjure saves use only the disposable child profile") {
        const auto projectDir = absolute_path("A Game");
        const auto scratch = absolute_path("scratch");
        startup_game game = {};
        game.project = projectDir;
        game.program = projectDir / "Named Player";
        game.scripting = true;
        const auto launch = startup_command(game, scratch);
        CHECK(launch.superviseTree);
        CHECK(launch.workingDirectory == scratch);
        CHECK(launch.executable == game.program.generic_string());
        const std::vector<std::string> arguments = {
          "--project", projectDir.generic_string(), "--headless", "--audio", "null", "--frames", "60",
          "--log-level", "info", "--log-file", (scratch / "game.log").generic_string(),
          "--startup-report", (scratch / "startup.json").generic_string(), "--scripting"
        };
        CHECK(launch.arguments == arguments);
        for (const std::string_view key : {"APPDATA", "LOCALAPPDATA", "XDG_CONFIG_HOME", "XDG_STATE_HOME", "HOME"}) {
            const auto found = std::find_if(launch.environment.begin(), launch.environment.end(), [key](const auto &v) {
                return v.first == key;
            });
            REQUIRE(found != launch.environment.end());
            CHECK(found->second == scratch.generic_string());
        }
    }

    TEST_CASE("startup_check - name the first added file even inside a newly created folder") {
        temp_directory directory("startup_new_file");
        CONJURE_REQUIRE_OK(directory.write_text("new/project.json", "{}"));
        const auto stage = directory.path() / "new";
        startup_files before = {};
        CONJURE_REQUIRE_OK(before.record(stage));
        SUBCASE("prefer the file to its containing folder") {
            CONJURE_REQUIRE_OK(directory.write_text("new/saves/z.bin", "settings"));
            CONJURE_REQUIRE_OK(directory.write_text("new/saves/a.bin", "cache"));
            const auto verified = before.verify(stage);
            CONJURE_CHECK_ERROR(verified, core::error_code::IO_FAILURE);
            REQUIRE_FALSE(verified.has_value());
            CHECK(verified.get_error().message().find("saves/a.bin") != std::string::npos);
        }
        SUBCASE("a new empty directory also has a name") {
            std::error_code error = {};
            REQUIRE(std::filesystem::create_directory(stage / "cache", error));
            const auto verified = before.verify(stage);
            CONJURE_CHECK_ERROR(verified, core::error_code::IO_FAILURE);
            REQUIRE_FALSE(verified.has_value());
            CHECK(verified.get_error().message().find("cache") != std::string::npos);
        }
    }

    TEST_CASE("startup_check - allow change time alone but still compare identity, size, and last write") {
        temp_directory directory("startup_scan");
        CONJURE_REQUIRE_OK(directory.write_text("new/project.json", "{}"));
        const auto stage = directory.path() / "new";
        startup_files before = {};
        CONJURE_REQUIRE_OK(before.record(stage));
        REQUIRE(before.entries.size() == 1);
        auto &entry = before.entries.begin()->second;
        REQUIRE(entry.has_value());
        entry->changeTime ^= 1;
        CONJURE_REQUIRE_OK(before.verify(stage));
        SUBCASE("different volume") {
            entry->volume ^= 1;
        }
        SUBCASE("different file") {
            entry->file[0] ^= 1;
        }
        SUBCASE("different size") {
            ++entry->size;
        }
        SUBCASE("different last write") {
            entry->writeTime ^= 1;
        }
        CONJURE_CHECK_ERROR(before.verify(stage), core::error_code::IO_FAILURE);
    }

    TEST_CASE("startup_check - a change in staging between the launch and the swap fails the check") {
        temp_directory directory("startup_changed");
        CONJURE_REQUIRE_OK(directory.write_text("new/project.json", "{}"));
        startup_files before = {};
        const auto stage = directory.path() / "new";
        CONJURE_REQUIRE_OK(before.record(stage));
        CONJURE_REQUIRE_OK(before.verify(stage));
        SUBCASE("changed project") {
            CONJURE_REQUIRE_OK(directory.write_text("new/project.json", "replaced"));
        }
        SUBCASE("file added by a script") {
            CONJURE_REQUIRE_OK(directory.write_text("new/saves/data", "x"));
        }
        CHECK_FALSE(before.verify(stage).has_value());
    }

    TEST_CASE("export_pipeline - refuses without a project and without an output directory") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = "somewhere";
        CONJURE_CHECK_ERROR(pipeline.run(settings), core::error_code::INVALID_STATE);
        app.shutdown();
        CHECK(export_pipeline::STEP_NAMES.size() == 6);
        CHECK(export_pipeline::STEP_NAMES[1] == "cook_assets");
        CHECK(export_pipeline::STEP_NAMES[5] == "write_project");
    }

    TEST_CASE("export_pipeline - exports a development project and the result boots as a cooked project") {
        log_capture logs = {};
        temp_directory directory("engine_export");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "exported");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "gold:10;potion:2"));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/more.bytes", "a second blob"));

        export_report report = {};
        {
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            REQUIRE(app.context().assetDatabase != nullptr);
            CHECK(app.context().assetDatabase->record_count() >= 2);

            export_pipeline pipeline(app.context());
            export_settings settings = {};
            settings.outputDirectory = outputDir;
            settings.buildNativeModule = false;
            settings.publishManaged = false;
            settings.copyRuntime = false;
            settings.alwaysInclude = {"assets://data/more.bytes", "assets://data/absent.bytes"};
            std::vector<std::string> announced = {};
            const progress_fn progress = [&announced](std::string_view step, f32 fraction) {
                announced.emplace_back(step);
                CHECK(fraction >= 0.0f);
                CHECK(fraction <= 1.0f);
            };
            const core::result<export_report> ran = pipeline.run(settings, progress);
            CONJURE_REQUIRE_OK(ran);
            report = ran.value();
            CHECK(announced.size() == 7);
            CHECK(announced.front() == "build_game_module");
            CHECK(announced.back() == "done");
            app.shutdown();
        }

        check_steps(report, {"build_game_module", "publish_managed", "copy_runtime"});
        CHECK(report.assetCount >= 2);
        CHECK(report.packBytes > 0);
        CHECK_FALSE(report.nativeModuleBuilt);
        CHECK_FALSE(report.managedPublished);
        CHECK(report.modulesExported == 0);
        const std::vector<std::string> &copied = report.copiedFiles;
        CHECK(std::find(copied.begin(), copied.end(), "cooked/content.cpak") != copied.end());
        CHECK(std::find(copied.begin(), copied.end(), "project.json") != copied.end());
        CHECK(std::any_of(report.warnings.begin(), report.warnings.end(), [](const std::string &warning) {
            return warning.find("absent.bytes") != std::string::npos;
        }));
        CHECK(std::filesystem::is_regular_file(outputDir / "cooked" / "content.cpak"));
        CHECK(std::filesystem::is_regular_file(outputDir / "cooked" / "manifest.json"));
        CHECK(std::filesystem::is_regular_file(outputDir / "project.json"));

        // The exported folder is a cooked project: it mounts the pack and finds the assets by path.
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        CHECK(exported.value().description().cooked);
        CHECK(exported.value().description().cookedRoot.generic_string() == "cooked");
        CHECK(exported.value().description().name == "exported");

        application cooked(project_desc(std::move(exported).value(), 60));
        CONJURE_REQUIRE_OK(cooked.initialise());
        CHECK(cooked.context().assetDatabase == nullptr);
        REQUIRE(cooked.context().assets != nullptr);
        CHECK(cooked.context().assets->find("assets://data/notes.bytes").has_value());
        CHECK(cooked.context().assets->find("assets://data/more.bytes").has_value());
        CHECK(cooked.context().filesystem->exists("cooked://content.cpak"));
        CHECK(cooked.run() == 0);
        CHECK(cooked.time().frameIndex == 60);
    }

    TEST_CASE("regression - code sweep F190 export_pipeline exports a project past MAX_PATH into a folder past it, and "
      "says that Windows can't start the game there") {
        log_capture logs = {};
        temp_directory directory("engine_export_deep");
        const std::filesystem::path deep = directory.deep();
        const std::filesystem::path outputDir = deep / "out";
        project loaded = engine_test::write_project(deep / "project", "deep");
        const std::string relative = deep.lexically_relative(directory.path()).generic_string();
        CONJURE_REQUIRE_OK(directory.write_text(relative + "/project/assets/data/notes.bytes", "gold:10;potion:2"));
        write_distribution(directory);
        CONJURE_REQUIRE_OK(directory.write_text("dist/shaders/index.json", "blob"));
        CONJURE_REQUIRE_OK(directory.write_text("dist/shaders/particles/index.json", "blob"));

        const core::result<export_report> ran = export_with_runtime(loaded, directory, outputDir, true);
        CONJURE_REQUIRE_OK(ran);
        for (const std::string_view file : {"project.json", "cooked/content.cpak", "shaders/particles/index.json"}) {
            CAPTURE(file);
            CHECK(std::filesystem::is_regular_file(extended_length_path(outputDir / std::filesystem::path(file))));
        }
        CHECK(std::filesystem::is_regular_file(extended_length_path(outputDir / game_program("deep"))));
        CHECK(count_warnings(ran.value(), CANNOT_START_WARNING) == (CONJURE_PLATFORM_WINDOWS ? usize{1} : usize{0}));
        // No path a person reads carries the prefix of the extended-length form.
        CHECK(count_warnings(ran.value(), "?") == 0);
        for (const std::string &copied : ran.value().copiedFiles) {
            CAPTURE(copied);
            CHECK(copied.find('?') == std::string::npos);
        }
        CHECK(file_text(outputDir / "project.json").find('?') == std::string::npos);

        // A second export, without the runtime, replaces the first there, and what it left boots.
        const core::result<export_report> again = export_content(loaded, outputDir);
        CONJURE_REQUIRE_OK(again);
        CHECK(count_warnings(again.value(), CANNOT_START_WARNING) == 0);
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        application cooked(project_desc(std::move(exported).value(), 10));
        CONJURE_REQUIRE_OK(cooked.initialise());
        REQUIRE(cooked.context().assets != nullptr);
        CHECK(cooked.context().assets->find("assets://data/notes.bytes").has_value());
        CHECK(cooked.run() == 0);
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("export_pipeline - skip only an overlong staged launch and still warn about the final path") {
        log_capture logs = {};
        temp_directory directory("export_check_deep");
        const project loaded = engine_test::write_project(directory.path() / "project", "long");
        write_distribution(directory);
        const auto base = long_directory(directory, 160);
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.distributionDirectory = directory.path() / "dist";
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = true;
        settings.copyShaders = false;
        settings.checkStartup = true;
        for (const usize length : {usize{231}, usize{232}, usize{251}, usize{252}}) {
            CAPTURE(length);
            const usize folderLength = length - game_program("long").size() - 1;
            REQUIRE(base.native().size() + 2 < folderLength);
            settings.outputDirectory = base / std::string(folderLength - base.native().size() - 1, 'o');
            const auto program = settings.outputDirectory / game_program("long");
            REQUIRE(program.native().size() == length);
            const auto result = pipeline.run(settings);
            if (length == 231) {
                // The empty stand-in cannot run. Its staged path is still within the limit.
                CONJURE_CHECK_ERROR(result, engine_error::EXPORT_FAILED);
                REQUIRE_FALSE(result.has_value());
                CHECK(result.get_error().message().find("check_startup") != std::string_view::npos);
                continue;
            }
            CONJURE_REQUIRE_OK(result);
            CHECK(result->startupCheck.status == "skipped");
            CHECK_FALSE(result->startupCheck.exitCode.has_value());
            REQUIRE_FALSE(result->startupCheck.cause.empty());
            CHECK(count_warnings(*result, result->startupCheck.cause) == 1);
            CHECK(count_warnings(*result, CANNOT_START_WARNING) == (length > 251 ? usize{1} : usize{0}));
            CHECK(std::filesystem::is_regular_file(extended_length_path(program)));
        }
        app.shutdown();
    }
#endif

    TEST_CASE("regression - code sweep F190 export_pipeline warns from the first path Windows starts no program with") {
        log_capture logs = {};
        temp_directory directory("engine_export_long_start");
        const project loaded = engine_test::write_project(directory.path() / "project", "long");
        write_distribution(directory);
        const std::filesystem::path base = long_directory(directory, 160);
        const auto warnings = [&](usize programLength) {
            const usize folderLength = programLength - game_program("long").size() - 1;
            REQUIRE(base.native().size() + 2 < folderLength);
            const std::filesystem::path outputDir = base / std::string(folderLength - base.native().size() - 1, 'o');
            REQUIRE((outputDir / game_program("long")).native().size() == programLength);
            const core::result<export_report> ran = export_with_runtime(loaded, directory, outputDir, false);
            CONJURE_REQUIRE_OK(ran);
            return count_warnings(ran.value(), CANNOT_START_WARNING);
        };
        CHECK(warnings(251) == 0);
        CHECK(warnings(252) == (CONJURE_PLATFORM_WINDOWS ? usize{1} : usize{0}));
    }

    TEST_CASE("regression - code sweep F190 export_pipeline a native module in a folder Windows starts no tool in is "
      "refused before anything is written") {
        log_capture logs = {};
        temp_directory directory("engine_export_deep_module");
        const std::filesystem::path root = directory.deep() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(root, "native", {}, R"("extensions": {"build": "dist"})");
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        open_native_module(app, root);
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.cmakeExecutable = CONJURE_EXPORT_TOOL_STUB_PATH;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
            REQUIRE_FALSE(ran.has_value());
            const std::string message = ran.get_error().message();
            CAPTURE(message);
            CHECK(message.find("build_game_module") != std::string::npos);
            CHECK(message.find(deep_build_folder_message(root)) != std::string::npos);
            CHECK_FALSE(std::filesystem::exists(outputDir));
        } else {
            CONJURE_CHECK_OK(ran);
        }
    }

    TEST_CASE("regression - code sweep F193 export_pipeline managed code in a folder Windows starts no tool in is "
      "refused before anything is written, and names no SDK") {
        log_capture logs = {};
        temp_directory directory("engine_export_deep_managed");
        const std::filesystem::path root = directory.deep() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(root, "managed");
        application app(scripted_desc(loaded, false));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = false;
        settings.copyRuntime = false;
        settings.bootstrapProject = directory.path() / "Boot.csproj";
        settings.dotnetExecutable = directory.file("no_dotnet_here").string();
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("publish_managed") != std::string::npos);
        // Elsewhere there is no such limit, and the dotnet that is not there is the problem.
        const bool namesSdk = message.find(dotnet_sdk_download_page()) != std::string::npos;
        CHECK(namesSdk == (CONJURE_PLATFORM_WINDOWS == 0));
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CHECK(message.find(deep_build_folder_message(root)) != std::string::npos);
            CHECK_FALSE(std::filesystem::exists(outputDir));
        }
    }

    TEST_CASE("deep_build_folder_message - names the length, the limit and what to do, and is empty for a short "
      "folder") {
        const temp_directory directory("engine_deep_message");
        CHECK(deep_build_folder_message(directory.path()).empty());
        const std::filesystem::path deep = directory.deep();
        const std::string message = deep_build_folder_message(deep);
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CHECK(message == std::format(
              "The project's folder is {} characters long. Windows starts no build tool in a folder longer than 258. "
              "Move the project to a shorter path.",
              deep.native().size()
            ));
        } else {
            CHECK(message.empty());
        }
    }

    TEST_CASE("export - a live prefab owner changes no bytes in the exported game pack") {
        const temp_directory directory("engine_export_prefab_owner");
        const auto output = directory.path() / "out";
        const auto game = engine_test::write_project(directory.path() / "project", "lamp", "scenes/start.scene.json");
        std::array<std::string, 2> scenes = {};
        {
            application authoring(engine_test::make_desc(engine_test::inline_config()));
            CONJURE_REQUIRE_OK(authoring.initialise());
            auto &draft = authoring.context().scenes->active();
            const auto root = draft.create_entity(core::string_id("Lamp"));
            CONJURE_REQUIRE_OK(root);
            CONJURE_REQUIRE_OK(draft.world().add<scene::prefab_instance>(*root));
            CONJURE_REQUIRE_OK(draft.world().add<scene::prefab_link>(*root, {core::uuid::generate()}));
            for (auto &text : scenes) {
                core::json::writer out = {};
                CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene(draft, out));
                text = out.finish();
                CONJURE_REQUIRE_NOT_NULL(draft.world().get<scene::prefab_link>(*root)).owner = *root;
            }
            authoring.shutdown();
        }
        const auto pack = [&](std::string_view text) {
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/scenes/start.scene.json", text));
            CONJURE_REQUIRE_OK(export_content(game, output));
            core::vfs::native_file_system files(output / "cooked", true);
            assets::pack_reader reader = {};
            CONJURE_REQUIRE_OK(reader.open(files, "content.cpak"));
            REQUIRE(reader.find_by_name("assets://scenes/start.scene.json") != nullptr);
            const auto bytes = files.read_file("content.cpak");
            CONJURE_REQUIRE_OK(bytes);
            return bytes.value();
        };
        const auto original = pack(scenes[0]);
        CHECK(pack(scenes[1]) == original);
        CHECK(scenes[1] == scenes[0]);
        CHECK(scenes[1].find("owner") == std::string::npos);
    }

    TEST_CASE("regression - linux port 3 the export cooks from a scheme-qualified startup scene") {
        // The cook step put "assets://" in front of the startup scene whatever it held, so
        // "assets://scenes/start.scene.json" was looked up as "assets://assets:/scenes/start.scene.json" (on POSIX
        // the generic form collapses the scheme's "//"): the export warned that the scene was not a known asset and
        // cooked every asset instead of what the scene needs.
        log_capture logs = {};
        temp_directory directory("engine_export_scheme_scene");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "scheme_scene", "assets://scenes/start.scene.json");
        {
            application authoring(engine_test::make_desc(engine_test::inline_config()));
            CONJURE_REQUIRE_OK(authoring.initialise());
            scene::scene &draft = authoring.context().scenes->active();
            draft.set_name("start");
            core::vfs::native_file_system files(loaded.assets_directory(), false);
            CONJURE_REQUIRE_OK(scene::scene_serializer::save_scene_file(draft, files, "scenes/start.scene.json"));
            authoring.shutdown();
        }
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/unused.bytes", "not needed by the scene"));

        export_report report = {};
        {
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            export_pipeline pipeline(app.context());
            export_settings settings = {};
            settings.outputDirectory = outputDir;
            settings.buildNativeModule = false;
            settings.publishManaged = false;
            settings.copyRuntime = false;
            const core::result<export_report> ran = pipeline.run(settings);
            CONJURE_REQUIRE_OK(ran);
            report = ran.value();
            app.shutdown();
        }
        CHECK(count_warnings(report, "startup scene") == 0);

        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        application cooked(project_desc(std::move(exported).value(), 1));
        CONJURE_REQUIRE_OK(cooked.initialise());
        REQUIRE(cooked.context().assets != nullptr);
        CHECK(cooked.context().assets->find("assets://scenes/start.scene.json").has_value());
        CHECK_FALSE(cooked.context().assets->find("assets://data/unused.bytes").has_value());
        cooked.shutdown();
    }

    TEST_CASE("export_pipeline - overwrite protects a source project even beside a cooked game") {
        temp_directory directory("engine_project_output");
        const auto game = engine_test::write_project(directory.path() / "project", "Demo.cnjr");
        const auto output = directory.path() / "out";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(export_content(game, output));
        const std::string before = file_text(output / "project.json");
        CONJURE_REQUIRE_OK(directory.write_text("out/Keep.CNJR", "work in progress"));
        const auto refused = export_content(game, output);
        CONJURE_CHECK_ERROR(refused, engine_error::BAD_ARGUMENTS);
        CHECK(refused.get_error().message().find("Keep.CNJR") != std::string::npos);
        CHECK(file_text(output / "Keep.CNJR") == "work in progress");
        CHECK(file_text(output / "project.json") == before);
    }

    TEST_CASE("regression - code sweep F458 an exported project.json turns GPU validation off") {
        // The exported project.json used to carry the project's level, so project::apply_to raised the OFF default of
        // the shipped Distribution runtime and players ran with the debug layer or GPU-based validation.
        log_capture logs = {};
        temp_directory directory("engine_export_gpu_validation");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        std::string extraJson = {};
        gpu_validation_level named = gpu_validation_level::OFF;
        SUBCASE("gpu_based") {
            extraJson = R"("rendering": {"backend": "null", "gpu_validation": "gpu_based"})";
            named = gpu_validation_level::GPU_BASED;
        }
        SUBCASE("debug_layer") {
            extraJson = R"("rendering": {"backend": "null", "gpu_validation": "debug_layer"})";
            named = gpu_validation_level::DEBUG_LAYER;
        }
        SUBCASE("the boolean of older projects") {
            extraJson = R"("rendering": {"backend": "null", "gpu_validation": true})";
            named = gpu_validation_level::GPU_BASED;
        }
        project loaded = engine_test::write_project(projectDir, "validated", {}, extraJson);
        REQUIRE(loaded.description().rendering.gpuValidation == named);
        {
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            export_pipeline pipeline(app.context());
            export_settings settings = {};
            settings.outputDirectory = outputDir;
            settings.buildNativeModule = false;
            settings.publishManaged = false;
            settings.copyRuntime = false;
            CONJURE_REQUIRE_OK(pipeline.run(settings));
            app.shutdown();
        }

        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        CHECK(exported.value().description().rendering.gpuValidation == gpu_validation_level::OFF);
        // The rest of the rendering section ships as the project has it, and the source project keeps its level.
        CHECK(exported.value().description().rendering.backend == rhi_backend_choice::NULL_DEVICE);
        core::result<project> source = project::load(projectDir);
        CONJURE_REQUIRE_OK(source);
        CHECK(source.value().description().rendering.gpuValidation == named);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("export_pipeline - the exported project.json has the project's backend and no icon") {
        temp_directory directory("engine_export_icon");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = engine_test::write_project(
          projectDir, "pictured", {}, R"("rendering": {"backend": "null"}, "icon": "assets://textures/logo.png")"
        );
        REQUIRE(loaded.description().icon == "assets://textures/logo.png");
        {
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            export_pipeline pipeline(app.context());
            export_settings settings = {};
            settings.outputDirectory = outputDir;
            settings.buildNativeModule = false;
            settings.publishManaged = false;
            settings.copyRuntime = false;
            CONJURE_REQUIRE_OK(pipeline.run(settings));
            app.shutdown();
        }
        const core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        CHECK(exported.value().description().icon.empty());
        CHECK(exported.value().description().rendering.backend == rhi_backend_choice::NULL_DEVICE);
        const core::result<project> source = project::load(projectDir);
        CONJURE_REQUIRE_OK(source);
        CHECK(source.value().description().icon == "assets://textures/logo.png");
    }

    TEST_CASE("export_pipeline - the exported project.json lists the runtime components the game may load") {
        // #222: the runtime loads only what the export lists (docs/CONVENTIONS.md section 9). This project renders
        // on the null device and ships no module or managed code, so only system components are listed.
        temp_directory directory("engine_export_runtime_components");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        std::string extraJson = {};
        std::vector<core::runtime_component> expected = {};
        SUBCASE("a project that plays audio") {
            extraJson = R"("rendering": {"backend": "null"})";
            expected = {core::runtime_component::WINDOW_SYSTEM, core::runtime_component::AUDIO_BACKEND};
        }
        SUBCASE("a silent project") {
            extraJson = R"("rendering": {"backend": "null"}, "audio": {"enabled": false})";
            expected = {core::runtime_component::WINDOW_SYSTEM};
        }
        project loaded = engine_test::write_project(projectDir, "listed", {}, extraJson);
        CHECK_FALSE(loaded.description().runtimeComponents.has_value());
        {
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            export_pipeline pipeline(app.context());
            export_settings settings = {};
            settings.outputDirectory = outputDir;
            settings.buildNativeModule = false;
            settings.publishManaged = false;
            settings.copyRuntime = false;
            CONJURE_REQUIRE_OK(pipeline.run(settings));
            app.shutdown();
        }

        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        const auto &listed = exported.value().description().runtimeComponents;
        REQUIRE(listed.has_value());
        REQUIRE(listed->size() == expected.size());
        for (usize index = 0; index < expected.size(); ++index) {
            CHECK((*listed)[index].component == expected[index]);
            CHECK((*listed)[index].file.empty());
            CHECK((*listed)[index].identity == core::runtime_loading::SYSTEM_IDENTITY);
        }
        // The source project stays a project from sources: it lists nothing, so its runs load every component.
        core::result<project> source = project::load(projectDir);
        CONJURE_REQUIRE_OK(source);
        CHECK_FALSE(source.value().description().runtimeComponents.has_value());
    }

    TEST_CASE("regression - code sweep W3-RS-L2 the exported project.json keeps the rendering defaults") {
        // Step 6 writes project::to_json, which used to drop every rendering key but the engine's three, so a game
        // shipped without the look its project defines. Unknown keys, inside the defaults and beside them, are no
        // reason to refuse the export and ship as they are (a newer engine may read them).
        log_capture logs = {};
        temp_directory directory("engine_export_rendering_defaults");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = engine_test::write_project(
          projectDir,
          "looks",
          {},
          R"("rendering": {"studio_note": "kept", "defaults": {"post_process": {"tonemap": "agx",
             "agx_look": "punchy", "future_key": 1}, "shadows": {"cascade_count": 2}}})"
        );
        const core::json::document defaults =
          core::json::document::from_value(loaded.description().renderingSection.root()["defaults"]);
        REQUIRE(defaults.root().is_object());
        {
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            export_pipeline pipeline(app.context());
            export_settings settings = {};
            settings.outputDirectory = outputDir;
            settings.buildNativeModule = false;
            settings.publishManaged = false;
            settings.copyRuntime = false;
            CONJURE_REQUIRE_OK(pipeline.run(settings));
            app.shutdown();
        }

        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        const core::json::value shippedRendering = exported.value().description().renderingSection.root();
        CHECK(core::json::document::from_value(shippedRendering["defaults"]) == defaults);
        CHECK(shippedRendering["defaults"]["post_process"]["future_key"].as_i64() == 1);
        CHECK(shippedRendering["studio_note"].as_string() == "kept");
        // The renderer subsystem of a build with the renderer reports the unknown leaf of the defaults once; the
        // key beside the defaults is the project's own business.
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "rendering/defaults/post_process/future_key"));
#else
        CHECK(logs.count(core::log_level::WARN) == 0);
#endif
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("export_pipeline - invalid rendering defaults refuse the export before anything is written") {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        // The editor opens such a project leniently (an ERR per problem), but the exported runtime reads the defaults
        // strictly and would not start, so the export refuses with the path of the problem.
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_export_bad_rendering_defaults");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        std::string_view section = {};
        std::string_view path = {};
        SUBCASE("a value out of range") {
            section = R"({"defaults": {"ssao": {"radius": 100.0}}})";
            path = "rendering/defaults/ssao/radius";
        }
        SUBCASE("an unknown enumerator") {
            section = R"({"defaults": {"post_process": {"tonemap": "filmic"}}})";
            path = "rendering/defaults/post_process/tonemap";
        }
        SUBCASE("a defaults member that is not an object") {
            section = R"({"defaults": true})";
            path = "rendering/defaults";
        }
        SUBCASE("a sample count outside its set") {
            section = R"({"defaults": {"anti_aliasing": {"msaa_sample_count": 3}}})";
            path = "rendering/defaults/anti_aliasing/msaa_sample_count";
        }
        SUBCASE("a sample count outside its set under the legacy rendering.anti_aliasing") {
            // project::parse no longer checks the legacy key: it moves it where the renderer and the export read it.
            section = R"({"anti_aliasing": {"msaa": 3}})";
            path = "rendering/defaults/anti_aliasing/msaa_sample_count";
        }
        CAPTURE(section);
        const std::string rendering = std::format(R"("rendering": {})", section);
        const project loaded = engine_test::write_project(projectDir, "broken_look", {}, rendering);
        application_desc desc = project_desc(loaded, 0);
        desc.config.editor = true;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        CHECK(ran.get_error().message().find("write_project") != std::string::npos);
        CHECK(ran.get_error().message().find(path) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir));
        CHECK(logs.contains(core::log_level::ERR, path));
#else
        MESSAGE("this build has no renderer: nothing reads the rendering defaults, so the export checks none");
#endif
    }

    TEST_CASE("export_pipeline - refuses the project directory and a folder inside the assets root as output") {
        log_capture logs = {};
        temp_directory directory("engine_export_into_project");
        const std::filesystem::path projectDir = directory.path() / "project";
        project loaded = engine_test::write_project(projectDir, "inside");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;

        settings.outputDirectory = projectDir;
        CONJURE_CHECK_ERROR(pipeline.run(settings), engine_error::BAD_ARGUMENTS);
        settings.outputDirectory = projectDir / "";
        CONJURE_CHECK_ERROR(pipeline.run(settings), engine_error::BAD_ARGUMENTS);
        settings.outputDirectory = projectDir / "assets";
        CONJURE_CHECK_ERROR(pipeline.run(settings), engine_error::BAD_ARGUMENTS);
        settings.outputDirectory = projectDir / "assets" / "out";
        CONJURE_CHECK_ERROR(pipeline.run(settings), engine_error::BAD_ARGUMENTS);
        CHECK_FALSE(std::filesystem::exists(projectDir / "assets" / "out"));

        // The source project.json is still the development one.
        const core::result<project> reloaded = project::load(projectDir);
        CONJURE_REQUIRE_OK(reloaded);
        CHECK_FALSE(reloaded.value().description().cooked);

        // A folder of its own inside the project is fine.
        settings.outputDirectory = projectDir / "export";
        CONJURE_CHECK_OK(pipeline.run(settings));
        CHECK(std::filesystem::is_regular_file(projectDir / "export" / "project.json"));
        app.shutdown();
    }

    TEST_CASE("export_pipeline - refuses an artifacts directory inside the output directory or the assets root") {
        // The intermediates of step 3 would ship with the game, or be imported as assets by the next scan. The check
        // runs before step 1, so nothing is cooked; the output directory exists by then, so that the file system
        // decides whether two spellings name the same folder, and a refusal removes the folders the export created
        // for it (here 'exports' and 'exports/out') again.
        log_capture logs = {};
        temp_directory directory("engine_export_artifacts_inside");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "exports" / "out";
        project loaded = engine_test::write_project(projectDir, "artifacts_inside");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        bool refused = true;
        bool outputExisted = false;

        SUBCASE("the output directory itself") {
            settings.artifactsDirectory = outputDir;
        }
        SUBCASE("a folder inside the output directory") {
            settings.artifactsDirectory = outputDir / "managed" / "artifacts";
        }
        SUBCASE("a folder inside the output directory, spelt through its parent") {
            settings.artifactsDirectory = outputDir / ".." / "out" / "artifacts";
        }
        SUBCASE("a folder inside an output directory that already exists, which the refusal keeps") {
            CONJURE_REQUIRE_OK(directory.write_text("exports/out/keep.txt", "x"));
            settings.artifactsDirectory = outputDir / "artifacts";
            outputExisted = true;
        }
        SUBCASE("the assets root") {
            settings.artifactsDirectory = projectDir / "assets";
        }
        SUBCASE("a folder inside the assets root") {
            settings.artifactsDirectory = projectDir / "assets" / "artifacts";
        }
        SUBCASE("a folder beside the output directory, which is fine") {
            settings.artifactsDirectory = directory.path() / "artifacts";
            refused = false;
        }
        SUBCASE("a folder inside the project but outside the assets root, which is fine") {
            settings.artifactsDirectory = projectDir / "artifacts";
            refused = false;
        }
        CAPTURE(settings.artifactsDirectory.string());
        CAPTURE(outputExisted);

        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();
        if (!refused) {
            // Without step 3 the folder is never used, and nothing creates it.
            CONJURE_CHECK_OK(ran);
            CHECK(std::filesystem::is_regular_file(outputDir / "project.json"));
            CHECK_FALSE(std::filesystem::exists(settings.artifactsDirectory));
            return;
        }
        CONJURE_CHECK_ERROR(ran, engine_error::BAD_ARGUMENTS);
        REQUIRE_FALSE(ran.has_value());
        CHECK(ran.get_error().message().find("artifacts directory") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "project.json"));
        if (outputExisted) {
            CHECK(std::filesystem::is_regular_file(outputDir / "keep.txt"));
        } else {
            CHECK_FALSE(std::filesystem::exists(directory.path() / "exports"));
        }
    }

    TEST_CASE("regression - code sweep FU-NOSCRIPTING an export that asks for managed code fails while the "
      "configuration disables scripting and the project enables it") {
        // Step 3 skipped the managed build without a word, so conjure_editor --no-scripting --export of a scripted
        // project shipped a game whose runtime starts the .NET host and finds no managed code. The refusal comes
        // before step 1: no step is announced, nothing is cooked and the output directory is not even created.
        log_capture logs = {};
        temp_directory directory("engine_export_no_scripting");
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "no_scripting");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = false;
        settings.copyRuntime = false;
        settings.bootstrapProject = directory.path() / "Boot.csproj";
        settings.dotnetExecutable = directory.file("no_dotnet_here").string();
        std::string scriptsNamed = "names no game scripts";

        SUBCASE("with game scripts, which the message names") {
            settings.scriptsProject = directory.path() / "project" / "scripts" / "Game.csproj";
            const std::u8string text = settings.scriptsProject.generic_u8string();
            scriptsNamed = std::string(text.begin(), text.end());
        }
        SUBCASE("without game scripts") {
        }

        application_desc desc = project_desc(loaded, 0);
        desc.config.scripting.enabled = false;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        usize announced = 0;
        const progress_fn progress = [&announced](std::string_view, f32) {
            ++announced;
        };
        const core::result<export_report> ran = pipeline.run(settings, progress);
        app.shutdown();

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("publish_managed") != std::string::npos);
        CHECK(message.find("--no-scripting") != std::string::npos);
        CHECK(message.find("'no_scripting'") != std::string::npos);
        CHECK(message.find(scriptsNamed) != std::string::npos);
        CHECK(message.find("publishManaged false") != std::string::npos);
        CHECK(announced == 0);
        CHECK_FALSE(std::filesystem::exists(outputDir));
    }

    TEST_CASE("export_pipeline - with scripting disabled in the configuration an export that needs no managed code "
      "succeeds") {
        log_capture logs = {};
        temp_directory directory("engine_export_unscripted");
        const std::filesystem::path outputDir = directory.path() / "out";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = false;
        settings.copyRuntime = false;
        settings.bootstrapProject = directory.path() / "Boot.csproj";
        settings.dotnetExecutable = directory.file("no_dotnet_here").string();
        std::string extraJson = {};

        SUBCASE("the project disables scripting, and publishManaged keeps its default") {
            extraJson = R"("scripting": {"enabled": false})";
        }
        SUBCASE("the project enables scripting and publishManaged is false") {
            settings.publishManaged = false;
        }

        project loaded = engine_test::write_project(directory.path() / "project", "unscripted", {}, extraJson);
        application_desc desc = project_desc(loaded, 0);
        desc.config.scripting.enabled = false;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();

        CONJURE_REQUIRE_OK(ran);
        check_steps(ran.value(), {"build_game_module", "publish_managed", "copy_runtime"});
        CHECK_FALSE(ran.value().managedPublished);
        CHECK(count_warnings(ran.value(), "managed") == 0);
        CHECK(std::filesystem::is_regular_file(outputDir / "project.json"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "managed"));
    }

    TEST_CASE("export_pipeline - a native module is built through the cmake tool and a failing, hanging or missing "
      "tool is EXPORT_FAILED") {
        // Code sweep F081: step 1 runs `<cmake> --build --preset <extensions.build> --config Distribution` in the
        // project root when module.json declares a binary. The stub records the command line there; a tool that
        // exits with an error, outlives the process timeout or cannot be started ends the export naming the step,
        // before step 2 writes anything.
        log_capture logs = {};
        temp_directory directory("engine_export_native_module");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "native", {}, R"("extensions": {"build": "dist"})");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        std::string cmake = CONJURE_EXPORT_TOOL_STUB_PATH;
        f64 timeoutSeconds = 60.0;
        std::string mode = {};
        std::vector<std::string_view> expected = {};
        // The stub records its command line; the hanging stand-in records none, and a missing tool cannot.
        bool toolRuns = true;
        bool toolMissing = false;
        SUBCASE("the tool succeeds") {}
        SUBCASE("the tool exits with 3") {
            mode = "exit 3";
            expected = {"exited with 3", "stub failed"};
        }
        SUBCASE("the tool outlives the process timeout") {
            // conjure_process_child's sleep mode, which records no command line, stands in for a hanging cmake.
            const core::result<std::filesystem::path> hanging = replaying_copy(
              directory,
              std::filesystem::path(CONJURE_ENGINE_TEST_PROCESS_CHILD),
              "hanging_cmake",
              "sleep 30000\n"
            );
            CONJURE_REQUIRE_OK(hanging);
            cmake = utf8(hanging.value());
            timeoutSeconds = 0.5;
            expected = {"timed out"};
            toolRuns = false;
        }
        SUBCASE("the tool does not exist") {
            cmake = "no_such_tool_xyz";
            expected = {"could not be started"};
            toolRuns = false;
            toolMissing = true;
        }
        CAPTURE(mode);
        CAPTURE(cmake);

        const core::result<export_report> ran = export_native(loaded, outputDir, cmake, timeoutSeconds, mode);

        const std::filesystem::path calls = projectDir / STUB_CALLS_FILE;
        if (toolRuns) {
            REQUIRE(std::filesystem::is_regular_file(calls));
            CHECK(file_text(calls) == "--build --preset dist --config Distribution\n");
        } else if (toolMissing) {
            CHECK_FALSE(std::filesystem::exists(calls));
        }
        if (expected.empty()) {
            CONJURE_REQUIRE_OK(ran);
            CHECK(ran.value().nativeModuleBuilt);
            check_steps(ran.value(), {"publish_managed", "copy_runtime"});
            CHECK(count_warnings(ran.value(), "extensions.build") == 0);
            CHECK(std::filesystem::is_regular_file(outputDir / "project.json"));
            return;
        }
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("build_game_module") != std::string::npos);
        for (const std::string_view text : expected) {
            CHECK(message.find(text) != std::string::npos);
        }
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "project.json"));
    }

    TEST_CASE("export_pipeline - a finished binary without sources needs neither a step nor a warning") {
        // A bought or downloaded add-on: its folder holds no CMake build, and the project names no preset for one.
        // Step 1 has nothing to build then, and that is how it should be, so nothing warns of it.
        log_capture logs = {};
        temp_directory directory("engine_export_native_no_preset");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "native_no_preset");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const modules::binary_triplet triplet = modules::host_binary_triplet(modules::build_config::DISTRIBUTION);
        const std::filesystem::path binary = modules::module_binary_directory(projectDir, triplet)
          / core::dynamic_library::decorate_name("native_game");
        write_file(binary, "from the shop");

        const core::result<export_report> ran =
          export_native(loaded, outputDir, CONJURE_EXPORT_TOOL_STUB_PATH, 60.0, {});

        CONJURE_REQUIRE_OK(ran);
        CHECK_FALSE(ran.value().nativeModuleBuilt);
        check_steps(ran.value(), {"build_game_module", "publish_managed", "copy_runtime"});
        for (const std::string &warning : ran.value().warnings) {
            CAPTURE(warning);
            CHECK(warning.find("native_game") == std::string::npos);
        }
        CHECK(file_text(binary) == "from the shop");
        CHECK_FALSE(std::filesystem::exists(projectDir / STUB_CALLS_FILE));
        CHECK(std::filesystem::is_regular_file(outputDir / "project.json"));
    }

    TEST_CASE("export_pipeline - an export that ships the game module without building it says so") {
        // The binary of the last build went into the game without a word, however old it was. Only an add-on with
        // sources has a last build: a finished binary is what a person put there.
        log_capture logs = {};
        const temp_directory directory("engine_export_unbuilt_module");
        const std::filesystem::path projectDir = directory.path() / "project";
        const project loaded = engine_test::write_project(projectDir, "unbuilt");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/module.json",
          R"({"schema": 1, "name": "native_game", "version": "1.0.0", "kind": "game", "engine": "*"})"
        ));
        // A plugin that ships with the game: the warning is about the game module, and is there once.
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/modules/extras/module.json",
          R"({"schema": 1, "name": "extras", "version": "1.0.0", "kind": "plugin", "engine": "*", )"
          R"("content": ["content"]})"
        ));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/content/readme.txt", "extras"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        usize expected = 0;
        SUBCASE("a module with sources") {
            // Written once the module is loaded: the application would try to load the binary (export_native).
            CONJURE_REQUIRE_OK(directory.write_text("project/module.json", NATIVE_MODULE_MANIFEST));
            CONJURE_REQUIRE_OK(directory.write_text("project/CMakeLists.txt", "add_library(native_game)"));
            expected = 1;
        }
        SUBCASE("a module with a finished binary has nothing to build") {
            CONJURE_REQUIRE_OK(directory.write_text("project/module.json", NATIVE_MODULE_MANIFEST));
        }
        SUBCASE("a module without one has nothing to build") {}
        const auto copying = export_pipeline::steps_with_work(loaded, app.context().modules, false);
        const auto building = export_pipeline::steps_with_work(loaded, app.context().modules, true);
        CHECK(copying.front() == "cook_assets");
        CHECK(building.front() == (expected == 1 ? "build_game_module" : "cook_assets"));

        export_settings settings = {};
        settings.outputDirectory = directory.path() / "out";
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        const core::result<export_report> ran = export_pipeline(app.context()).run(settings);
        app.shutdown();
        CONJURE_REQUIRE_OK(ran);
        CHECK(ran.value().modulesExported == 2);
        CHECK(count_warnings(ran.value(), "did not build the C++ add-on 'native_game'") == expected);
    }

    TEST_CASE("export_pipeline - copy_runtime ships the shader indexes and blobs, not depfiles or editor fonts") {
        log_capture logs = {};
        temp_directory directory("engine_export_shaders");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "shaded");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));

        // A distribution folder as the Distribution build lays it out, with a module's shader set in a subfolder.
        const std::string runtimeName = game_program("shaded");
        write_distribution(directory);
        const std::array<std::string_view, 7> shaderFiles = {
            "index.json",
            "a.vs_main.dxil",
            "a.vs_main.dxil.d",
            "a.vs_main.spv.d",
            "particles/index.json",
            "particles/p.ps_main.spv",
            "particles/p.ps_main.spv.d",
        };
        for (const std::string_view file : shaderFiles) {
            CAPTURE(file);
            CONJURE_REQUIRE_OK(directory.write_text("dist/shaders/" + std::string(file), "blob"));
        }
        // An editor build's bin/ also holds the editor's bundled fonts (third_party/CMakeLists.txt): never shipped.
        CONJURE_REQUIRE_OK(directory.write_text("dist/fonts/Inter-Regular.ttf", "font"));
        CONJURE_REQUIRE_OK(directory.write_text("dist/fonts/LICENSE-Inter.txt", "licence"));

        const core::result<export_report> ran = export_with_runtime(loaded, directory, outputDir, true);
        CONJURE_REQUIRE_OK(ran);
        const export_report &report = ran.value();

        const std::filesystem::path shaders = outputDir / "shaders";
        CHECK(std::filesystem::is_regular_file(outputDir / runtimeName));
        CHECK(std::filesystem::is_regular_file(shaders / "index.json"));
        CHECK(std::filesystem::is_regular_file(shaders / "a.vs_main.dxil"));
        CHECK(std::filesystem::is_regular_file(shaders / "particles" / "index.json"));
        CHECK(std::filesystem::is_regular_file(shaders / "particles" / "p.ps_main.spv"));
        CHECK_FALSE(std::filesystem::exists(shaders / "a.vs_main.dxil.d"));
        CHECK_FALSE(std::filesystem::exists(shaders / "a.vs_main.spv.d"));
        CHECK_FALSE(std::filesystem::exists(shaders / "particles" / "p.ps_main.spv.d"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "fonts"));
        const std::vector<std::string> &copied = report.copiedFiles;
        CHECK(std::find(copied.begin(), copied.end(), "shaders") != copied.end());
        CHECK(std::find(copied.begin(), copied.end(), runtimeName) != copied.end());
        CHECK(std::find(copied.begin(), copied.end(), "fonts") == copied.end());
    }

    TEST_CASE("regression - code sweep F028 a distribution directory without shaders/index.json refuses the export "
      "before anything is written") {
        // It used to be a warning, or nothing at all when the folder was there without its index, and the report said
        // that an export of a game that cannot draw had succeeded.
        log_capture logs = {};
        temp_directory directory("engine_export_no_shaders");
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "unshaded");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        SUBCASE("no shaders folder") {}
        SUBCASE("a shaders folder without its index") {
            CONJURE_REQUIRE_OK(directory.write_text("dist/shaders/a.vs_main.dxil", "blob"));
        }

        const core::result<export_report> refused = export_with_runtime(loaded, directory, outputDir, true);
        CONJURE_CHECK_ERROR(refused, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(refused.has_value());
        const std::string message = refused.get_error().message();
        CAPTURE(message);
        CHECK(message.find("copy_runtime") != std::string::npos);
        CHECK(message.find("dist/shaders/index.json") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir));

        // An export that asks for no shaders (a headless server) needs none.
        CONJURE_REQUIRE_OK(export_with_runtime(loaded, directory, outputDir, false));
        CHECK_FALSE(std::filesystem::exists(outputDir / "shaders"));
    }

    TEST_CASE("regression - code sweep F790 copy_runtime ships every Visual C++ runtime DLL of the distribution "
      "directory") {
        log_capture logs = {};
        temp_directory directory("engine_export_crt");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "runtime_libraries");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);

        // Fake libraries, each with its own text, in the byte order of their names, which is the order the
        // report lists them in. The upper-case one is matched without regard to case and keeps its name.
        const std::array<std::string_view, 5> shipped = {
            "VCRUNTIME140_THREADS.DLL",
            "msvcp140.dll",
            "msvcp140_atomic_wait.dll",
            "vcruntime140.dll",
            "vcruntime140_1.dll",
        };
        for (const std::string_view name : shipped) {
            CAPTURE(name);
            CONJURE_REQUIRE_OK(directory.write_text("dist/" + std::string(name), "library " + std::string(name)));
        }
        // Neighbours that are not Visual C++ runtime DLLs: other runtimes, other extensions, a name that only
        // contains the prefix, a library one folder down and a folder that carries a library's name.
        const std::array<std::string_view, 8> left = {
            "concrt140.dll",
            "ucrtbase.dll",
            "vcruntime14.dll",
            "my_msvcp140.dll",
            "msvcp140.lib",
            "vcruntime140.dll.bak",
            "nested/vcruntime140.dll",
            "msvcp140_folder.dll/inner.txt",
        };
        for (const std::string_view name : left) {
            CAPTURE(name);
            CONJURE_REQUIRE_OK(directory.write_text("dist/" + std::string(name), "not shipped"));
        }

        const core::result<export_report> ran = export_with_runtime(loaded, directory, outputDir, false);
        CONJURE_REQUIRE_OK(ran);
        const export_report &report = ran.value();

        for (const std::string_view name : shipped) {
            CAPTURE(name);
            CHECK(std::filesystem::is_regular_file(outputDir / name));
            CHECK(file_text(outputDir / name) == "library " + std::string(name));
        }
        for (const std::string_view name : left) {
            CAPTURE(name);
            CHECK_FALSE(std::filesystem::exists(outputDir / name));
        }
        CHECK_FALSE(std::filesystem::exists(outputDir / "nested"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "msvcp140_folder.dll"));

        // The report names the runtime executable first and the five libraries as one run, in name order.
        const std::vector<std::string> &copied = report.copiedFiles;
        const auto runtime = std::find(copied.begin(), copied.end(), game_program("runtime_libraries"));
        REQUIRE(runtime != copied.end());
        const auto firstLibrary = std::find(copied.begin(), copied.end(), shipped.front());
        REQUIRE(firstLibrary != copied.end());
        CHECK(runtime < firstLibrary);
        REQUIRE(static_cast<usize>(copied.end() - firstLibrary) >= shipped.size());
        CHECK(std::equal(shipped.begin(), shipped.end(), firstLibrary));
        CHECK(std::filesystem::is_regular_file(outputDir / game_program("runtime_libraries")));
        CHECK(std::filesystem::is_regular_file(outputDir / core::dynamic_library::decorate_name("conjure_shared")));
        // With the libraries next to the runtime no platform is told to install the redistributable, and none
        // of them is taken for the debug runtime ("vcruntime140_threads.dll" ends in an 's', not in a 'd').
        CHECK(count_warnings(report, REDISTRIBUTABLE_WARNING) == 0);
        CHECK(count_warnings(report, DEBUG_RUNTIME_WARNING) == 0);
    }

    TEST_CASE("regression - code sweep F790 copy_runtime leaves the debug Visual C++ runtime behind and names it") {
        log_capture logs = {};
        temp_directory directory("engine_export_debug_crt");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "debug_runtime");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);

        // Every library of the debug runtime a toolset ships under the two prefixes, in the byte order of the
        // names: the 'd' follows the "140" or ends the name, in either case of the letter.
        const std::array<std::string_view, 8> debugLibraries = {
            "VCRUNTIME140D.DLL",
            "msvcp140_1d.dll",
            "msvcp140_2d.dll",
            "msvcp140d.dll",
            "msvcp140d_atomic_wait.dll",
            "msvcp140d_codecvt_ids.dll",
            "vcruntime140_1d.dll",
            "vcruntime140_threadsd.dll",
        };
        for (const std::string_view name : debugLibraries) {
            CAPTURE(name);
            CONJURE_REQUIRE_OK(directory.write_text("dist/" + std::string(name), "debug library"));
        }
        // The release libraries whose names come closest: a 'd' inside the name is no mark.
        std::vector<std::string_view> releaseLibraries = {};
        usize expectedRedistributableWarnings = 0;

        SUBCASE("next to the release runtime, which ships") {
            releaseLibraries = {"msvcp140_codecvt_ids.dll", "vcruntime140.dll", "vcruntime140_threads.dll"};
        }
        SUBCASE("alone, which leaves the game without a runtime of its own") {
            expectedRedistributableWarnings = expected_redistributable_warnings();
        }
        for (const std::string_view name : releaseLibraries) {
            CAPTURE(name);
            CONJURE_REQUIRE_OK(directory.write_text("dist/" + std::string(name), "release library"));
        }

        const core::result<export_report> ran = export_with_runtime(loaded, directory, outputDir, false);
        CONJURE_REQUIRE_OK(ran);
        const export_report &report = ran.value();
        const std::vector<std::string> &copied = report.copiedFiles;

        for (const std::string_view name : debugLibraries) {
            CAPTURE(name);
            CHECK_FALSE(std::filesystem::exists(outputDir / name));
            CHECK(std::find(copied.begin(), copied.end(), name) == copied.end());
            // The distribution directory keeps its file: the export copies, it never moves.
            CHECK(std::filesystem::is_regular_file(directory.path() / "dist" / name));
        }
        for (const std::string_view name : releaseLibraries) {
            CAPTURE(name);
            CHECK(file_text(outputDir / name) == "release library");
            CHECK(std::find(copied.begin(), copied.end(), name) != copied.end());
        }

        // One warning names all eight, in name order, and none of the libraries that shipped.
        REQUIRE(count_warnings(report, DEBUG_RUNTIME_WARNING) == 1);
        const auto namesDebugRuntime = [](const std::string &text) {
            return text.find(DEBUG_RUNTIME_WARNING) != std::string::npos;
        };
        const std::string &warning =
          *std::find_if(report.warnings.begin(), report.warnings.end(), namesDebugRuntime);
        usize position = 0;
        for (const std::string_view name : debugLibraries) {
            CAPTURE(name);
            position = warning.find(name, position);
            REQUIRE(position != std::string::npos);
        }
        for (const std::string_view name : releaseLibraries) {
            CAPTURE(name);
            CHECK(warning.find(name) == std::string::npos);
        }
        CHECK(count_warnings(report, REDISTRIBUTABLE_WARNING) == expectedRedistributableWarnings);
    }

    TEST_CASE("regression - code sweep F200 copy_runtime ships the licence notices of the distribution directory") {
        log_capture logs = {};
        temp_directory directory("engine_export_notices");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "notices");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        const std::string noticesName(export_pipeline::NOTICES_FILE_NAME);
        CHECK(noticesName == "THIRD_PARTY_NOTICES.txt");
        // The file is copied byte for byte: either kind of line end and a name outside ASCII (UTF-8) survive.
        const std::string notices = "Third-party notices\r\nGLFW: Camilla L\xC3\xB6wy\nzlib licence text\n";
        CONJURE_REQUIRE_OK(directory.write_text("dist/" + noticesName, notices));
        // A file whose name only resembles the notices stays behind.
        CONJURE_REQUIRE_OK(directory.write_text("dist/THIRD_PARTY_NOTICES.md", "not shipped"));

        SUBCASE("into an empty folder") {}
        SUBCASE("over the notices an earlier export left in the folder") {
            // Longer than the new file, so a copy that did not replace the old one would show.
            const std::string older = "the notices of an older build\n" + std::string(4096, '.');
            CONJURE_REQUIRE_OK(directory.write_text("out/" + noticesName, older));
        }

        const core::result<export_report> ran = export_with_runtime(loaded, directory, outputDir, false);
        CONJURE_REQUIRE_OK(ran);
        const export_report &report = ran.value();

        REQUIRE(std::filesystem::is_regular_file(outputDir / noticesName));
        CHECK(file_text(outputDir / noticesName) == notices);
        CHECK_FALSE(std::filesystem::exists(outputDir / "THIRD_PARTY_NOTICES.md"));
        // The report names the notices once, after the runtime executable they belong to.
        const std::vector<std::string> &copied = report.copiedFiles;
        CHECK(std::count(copied.begin(), copied.end(), noticesName) == 1);
        const auto runtime = std::find(copied.begin(), copied.end(), game_program("notices"));
        const auto shipped = std::find(copied.begin(), copied.end(), noticesName);
        REQUIRE(runtime != copied.end());
        REQUIRE(shipped != copied.end());
        CHECK(runtime < shipped);
        CHECK(count_warnings(report, NOTICES_WARNING) == 0);
    }

    TEST_CASE("export_pipeline - a distribution directory without the licence notices is named in a warning") {
        log_capture logs = {};
        temp_directory directory("engine_export_no_notices");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "no_notices");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        const std::string noticesName(export_pipeline::NOTICES_FILE_NAME);

        SUBCASE("the directory holds no such file") {}
        SUBCASE("the directory holds a folder of that name") {
            // A folder is not the notices, and nothing of it is copied.
            CONJURE_REQUIRE_OK(directory.write_text("dist/" + noticesName + "/inner.txt", "not shipped"));
        }

        const core::result<export_report> ran = export_with_runtime(loaded, directory, outputDir, false);
        // The export itself succeeds: the runtime is there, and the report says what is missing, once.
        CONJURE_REQUIRE_OK(ran);
        CHECK(count_warnings(ran.value(), NOTICES_WARNING) == 1);
        CHECK(count_warnings(ran.value(), noticesName) == 1);
        CHECK(std::filesystem::is_regular_file(outputDir / game_program("no_notices")));
        CHECK_FALSE(std::filesystem::exists(outputDir / noticesName));
        const std::vector<std::string> &copied = ran.value().copiedFiles;
        CHECK(std::find(copied.begin(), copied.end(), noticesName) == copied.end());
    }

    TEST_CASE("export_pipeline - a distribution directory without Visual C++ runtime DLLs is named in a warning "
      "where the runtime imports them") {
        log_capture logs = {};
        temp_directory directory("engine_export_no_crt");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "no_runtime_libraries");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        // The Concurrency Runtime is no substitute: it is not one of the libraries step 5 ships.
        CONJURE_REQUIRE_OK(directory.write_text("dist/concrt140.dll", "not shipped"));
        const usize expectedWarnings = expected_redistributable_warnings();

        SUBCASE("the runtime is copied") {
            const core::result<export_report> ran = export_with_runtime(loaded, directory, outputDir, false);
            CONJURE_REQUIRE_OK(ran);
            CHECK(count_warnings(ran.value(), REDISTRIBUTABLE_WARNING) == expectedWarnings);
            CHECK(count_warnings(ran.value(), "vcruntime140*.dll") == expectedWarnings);
            CHECK(std::filesystem::is_regular_file(outputDir / game_program("no_runtime_libraries")));
            CHECK_FALSE(std::filesystem::exists(outputDir / "concrt140.dll"));
        }

        SUBCASE("an export that does not copy the runtime says nothing about its libraries or its notices") {
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            export_pipeline pipeline(app.context());
            export_settings settings = {};
            settings.outputDirectory = outputDir;
            settings.buildNativeModule = false;
            settings.publishManaged = false;
            SUBCASE("copyRuntime is false") {
                settings.distributionDirectory = directory.path() / "dist";
                settings.copyRuntime = false;
            }
            SUBCASE("no distribution directory is given") {
                settings.copyRuntime = true;
            }
            const core::result<export_report> ran = pipeline.run(settings);
            CONJURE_REQUIRE_OK(ran);
            CHECK(count_warnings(ran.value(), REDISTRIBUTABLE_WARNING) == 0);
            // No engine binary went into the folder, so there is nothing whose notices would be missing.
            CHECK(count_warnings(ran.value(), NOTICES_WARNING) == 0);
            CHECK_FALSE(std::filesystem::exists(outputDir / runtime_name()));
            CHECK_FALSE(std::filesystem::exists(outputDir / game_program("no_runtime_libraries")));
            CHECK_FALSE(std::filesystem::exists(outputDir / export_pipeline::NOTICES_FILE_NAME));
            app.shutdown();
        }
    }

    TEST_CASE("export_pipeline - copy_runtime fails on a file it cannot copy and leaves nothing of the export") {
        log_capture logs = {};
        temp_directory directory("engine_export_copy_failure");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "copy_failure");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        CONJURE_REQUIRE_OK(directory.write_text("dist/vcruntime140.dll", "library"));
        const std::string noticesName(export_pipeline::NOTICES_FILE_NAME);
        CONJURE_REQUIRE_OK(directory.write_text("dist/" + noticesName, "notices"));
        const std::string sharedName = core::dynamic_library::decorate_name("conjure_shared");
        std::error_code error = {};
        std::string failing = {};
        std::string_view step = "write_project";

        // A folder where a file belongs is not replaced by the file, which the move into the output finds, and a folder
        // is not a file to copy, which step 5 finds, on every platform.
        SUBCASE("a folder in the output carries the name of a Visual C++ runtime DLL") {
            failing = "vcruntime140.dll";
            std::filesystem::create_directories(outputDir / failing, error);
            REQUIRE_FALSE(error);
        }
        SUBCASE("a folder in the output carries the name of the licence notices") {
            failing = noticesName;
            std::filesystem::create_directories(outputDir / failing, error);
            REQUIRE_FALSE(error);
        }
        SUBCASE("a folder in the output carries the name of the shared library") {
            failing = sharedName;
            std::filesystem::create_directories(outputDir / failing, error);
            REQUIRE_FALSE(error);
        }
        SUBCASE("the shared library is a folder in the distribution directory") {
            step = "copy_runtime";
            failing = sharedName;
            REQUIRE(std::filesystem::remove(directory.path() / "dist" / failing, error));
            std::filesystem::create_directories(directory.path() / "dist" / failing, error);
            REQUIRE_FALSE(error);
        }
        SUBCASE("the shared library is missing from the distribution directory") {
            step = "copy_runtime";
            failing = sharedName;
            REQUIRE(std::filesystem::remove(directory.path() / "dist" / failing, error));
        }
        CAPTURE(failing);

        const core::result<export_report> ran = export_with_runtime(loaded, directory, outputDir, false);
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().to_string();
        CAPTURE(message);
        CHECK(message.find(step) != std::string::npos);
        CHECK(message.find(failing) != std::string::npos);
        // The output is as it was: the folder that was in the way with nothing in it, or no output at all.
        if (step == "copy_runtime") {
            CHECK_FALSE(std::filesystem::exists(outputDir));
        } else {
            CHECK(std::filesystem::is_empty(outputDir / failing, error));
            REQUIRE(std::filesystem::remove(outputDir / failing, error));
            CHECK(std::filesystem::is_empty(outputDir, error));
        }
    }

    TEST_CASE("export_pipeline - dynamic loading applies only to the game build with either SDK") {
        export_settings settings = {};
        settings.bootstrapProject = "Boot.csproj";
        settings.scriptsProject = "Game.csproj";
        std::filesystem::path prebuilt = {};
        SUBCASE("published") {}
        SUBCASE("installed") {
            prebuilt = absolute_path("sdk");
        }
        const auto commands = managed_export_commands(
          settings, scripting_settings{}, absolute_path("managed"), absolute_path("roots.targets"),
          absolute_path("artifacts"), prebuilt
        );
        REQUIRE(commands.size() == (prebuilt.empty() ? 2u : 1u));
        constexpr std::string_view OPTION = "-p:EnableDynamicLoading=true";
        CHECK(count_argument(commands.back(), OPTION) == 1);
        if (prebuilt.empty()) {
            CHECK(count_argument(commands.front(), OPTION) == 0);
        }
    }

    TEST_CASE("export_pipeline - managed commands strip symbols and the apphost unless asked to keep them") {
        const std::filesystem::path managed = absolute_path(std::filesystem::path("out") / "managed");
        const std::filesystem::path targets = absolute_path(std::filesystem::path("staging") / "roots.targets");
        const std::filesystem::path artifacts = absolute_path(std::filesystem::path("staging") / "artifacts");
        export_settings settings = {};
        settings.bootstrapProject = "Boot.csproj";
        settings.scriptsProject = "Scripts/Game.csproj";

        // The defaults: framework-dependent, no debug symbols.
        const scripting_settings defaults = {};
        const std::vector<std::vector<std::string>> stripped =
          managed_export_commands(settings, defaults, managed, targets, artifacts, {});
        REQUIRE(stripped.size() == 2);
        CHECK(stripped[0].front() == "publish");
        CHECK(count_argument(stripped[0], "Boot.csproj") == 1);
        CHECK(argument_after(stripped[0], "-o") == managed.string());
        CHECK(count_argument(stripped[0], "-p:DebugType=none") == 1);
        CHECK(count_argument(stripped[0], "-p:DebugSymbols=false") == 1);
        CHECK(count_argument(stripped[0], "-p:UseAppHost=false") == 1);
        CHECK(stripped[1].front() == "build");
        CHECK(count_argument(stripped[1], "-p:DebugType=none") == 1);
        CHECK(arguments_with_prefix(stripped[1], "-p:UseAppHost").empty());

        scripting_settings symbols = {};
        symbols.exportDebugSymbols = true;
        const std::vector<std::vector<std::string>> kept =
          managed_export_commands(settings, symbols, managed, targets, artifacts, {});
        REQUIRE(kept.size() == 2);
        CHECK(arguments_with_prefix(kept[0], "-p:DebugType").empty());
        CHECK(arguments_with_prefix(kept[1], "-p:DebugType").empty());

        // A self-contained publish needs its apphost (NETSDK1067).
        scripting_settings selfContained = {};
        selfContained.exportMode = script_export_mode::SELF_CONTAINED;
        const std::vector<std::vector<std::string>> standalone =
          managed_export_commands(settings, selfContained, managed, targets, artifacts, {});
        REQUIRE_FALSE(standalone.empty());
        CHECK(arguments_with_prefix(standalone[0], "-p:UseAppHost").empty());
        CHECK(argument_after(standalone[0], "--self-contained") == "true");

        // Without game scripts only the bootstrap is published.
        settings.scriptsProject.clear();
        CHECK(managed_export_commands(settings, defaults, managed, targets, artifacts, {}).size() == 1);
    }

    TEST_CASE("regression - code sweep F776 every dotnet command of an export is a CI build") {
        // The CMake and editor builds used to pass ContinuousIntegrationBuild and the export did not. Now only the
        // export does, so the folders of the exporting machine stay out of what ships while the engine's and the
        // editor's own builds keep them for the debugger. MSBuild's incremental check does not see the flag, so each
        // command also compiles into intermediates no build without the flag shares: a pivot of the export's own in
        // the artifacts directory (follow-up FU-ARTIFACTS moved the scripts build there too).
        const std::filesystem::path managed = absolute_path(std::filesystem::path("out") / "managed");
        export_settings settings = {};
        settings.bootstrapProject = "Boot.csproj";
        settings.scriptsProject = std::filesystem::path("Scripts") / "Game.csproj";
        scripting_settings scripting = {};
        usize expectedCommands = 2;
        std::string expectedPivot = "-p:ArtifactsPivots=release_export_framework_dependent";

        SUBCASE("framework-dependent without debug symbols") {
            scripting.exportDebugSymbols = false;
        }
        SUBCASE("with debug symbols") {
            scripting.exportDebugSymbols = true;
        }
        SUBCASE("self-contained for a runtime identifier") {
            scripting.exportMode = script_export_mode::SELF_CONTAINED;
            settings.runtimeIdentifier = "linux-x64";
            expectedPivot = "-p:ArtifactsPivots=release_export_self_contained_linux-x64";
        }
        SUBCASE("framework-dependent for a runtime identifier") {
            settings.runtimeIdentifier = "osx-arm64";
            expectedPivot = "-p:ArtifactsPivots=release_export_framework_dependent_osx-arm64";
        }
        SUBCASE("without game scripts") {
            settings.scriptsProject.clear();
            expectedCommands = 1;
        }

        const std::vector<std::vector<std::string>> commands = managed_export_commands(
          settings,
          scripting,
          managed,
          absolute_path("roots.targets"),
          absolute_path("artifacts"),
          {}
        );
        REQUIRE(commands.size() == expectedCommands);
        const std::vector<std::string> expectedPivots = {expectedPivot};
        for (usize index = 0; index < commands.size(); ++index) {
            CAPTURE(index);
            CHECK(count_argument(commands[index], "-p:ContinuousIntegrationBuild=true") == 1);
            // #279: without it the CI build has Source Link write the URL of the repository's remote into every .pdb.
            CHECK(count_argument(commands[index], "-p:EnableSourceLink=false") == 1);
            CHECK(arguments_with_prefix(commands[index], "-p:ArtifactsPivots=") == expectedPivots);
        }
    }

    TEST_CASE(
      "regression - code sweep FU-ARTIFACTS both dotnet commands of an export compile in its artifacts directory"
    ) {
        // The publish passed no artifacts path, so managed/Directory.Build.props sent the intermediates of the
        // bootstrap and Conjure.Managed to build/managed_artifacts of the engine's source tree, outside the export and
        // outside the build tree of the editor that exported; the scripts build compiled into the scripts project's
        // obj/. Both now compile in the one artifacts directory the pipeline hands over, whatever the projects'
        // folders.
        const std::filesystem::path managed = absolute_path(std::filesystem::path("out") / "managed");
        std::filesystem::path artifacts = absolute_path(std::filesystem::path("staging") / "artifacts");
        export_settings settings = {};
        settings.bootstrapProject = std::filesystem::path("engine") / "Boot.csproj";
        settings.scriptsProject = std::filesystem::path("Scripts") / "Game.csproj";
        scripting_settings scripting = {};
        usize expectedCommands = 2;

        SUBCASE("framework-dependent without debug symbols") {
            scripting.exportDebugSymbols = false;
        }
        SUBCASE("self-contained for a runtime identifier with debug symbols") {
            scripting.exportMode = script_export_mode::SELF_CONTAINED;
            scripting.exportDebugSymbols = true;
            settings.runtimeIdentifier = "win-x64";
        }
        SUBCASE("a scripts project in the working directory") {
            settings.scriptsProject = "Game.csproj";
        }
        SUBCASE("an artifacts directory with spaces, which stays one argument without quotes of its own") {
            artifacts = absolute_path(std::filesystem::path("My Build") / "export artifacts");
        }
        SUBCASE("without game scripts") {
            settings.scriptsProject.clear();
            expectedCommands = 1;
        }

        const std::vector<std::vector<std::string>> commands =
          managed_export_commands(settings, scripting, managed, absolute_path("roots.targets"), artifacts, {});
        REQUIRE(commands.size() == expectedCommands);
        for (usize index = 0; index < commands.size(); ++index) {
            CAPTURE(index);
            CHECK(count_argument(commands[index], "--artifacts-path") == 1);
            CHECK(argument_after(commands[index], "--artifacts-path") == artifacts.string());
        }
    }

    TEST_CASE("regression - code sweep FU-PDB every dotnet command of an export imports the source roots file") {
        // A CI build maps the source paths the compiler records only for the source roots MSBuild knows, and source
        // control supplies one only in a git repository with a commit: the managed assemblies of a project outside
        // one shipped the folders of the exporting machine. Every command now imports the file that adds the
        // project's own roots in that case.
        const std::filesystem::path managed = absolute_path(std::filesystem::path("out") / "managed");
        const std::filesystem::path targets =
          absolute_path(std::filesystem::path("staging") / "conjure_export_source_roots.targets");
        export_settings settings = {};
        settings.bootstrapProject = "Boot.csproj";
        settings.scriptsProject = std::filesystem::path("Scripts") / "Game.csproj";
        scripting_settings scripting = {};
        usize expectedCommands = 2;

        SUBCASE("framework-dependent without debug symbols") {
            scripting.exportDebugSymbols = false;
        }
        SUBCASE("self-contained for a runtime identifier with debug symbols") {
            scripting.exportMode = script_export_mode::SELF_CONTAINED;
            scripting.exportDebugSymbols = true;
            settings.runtimeIdentifier = "linux-x64";
        }
        SUBCASE("without game scripts") {
            settings.scriptsProject.clear();
            expectedCommands = 1;
        }

        const std::vector<std::vector<std::string>> commands =
          managed_export_commands(settings, scripting, managed, targets, absolute_path("artifacts"), {});
        REQUIRE(commands.size() == expectedCommands);
        const std::vector<std::string> expected = {"-p:CustomAfterMicrosoftCommonTargets=" + targets.string()};
        for (usize index = 0; index < commands.size(); ++index) {
            CAPTURE(index);
            CHECK(arguments_with_prefix(commands[index], "-p:CustomAfterMicrosoftCommonTargets=") == expected);
        }
    }

    TEST_CASE(
      "export_pipeline - the source roots file adds the project's directory only when source control gave none"
    ) {
        const std::string_view targets = managed_build_targets();
        // Between source control filling SourceRoot and the SDK mapping the roots, and only in a build that maps.
        CHECK(targets.find("BeforeTargets=\"InitializeSourceRootMappedPaths\"") != std::string_view::npos);
        CHECK(targets.find("'$(DeterministicSourcePaths)' == 'true'") != std::string_view::npos);
        CHECK(targets.find("'%(SourceRoot.SourceControl)' != ''") != std::string_view::npos);
        // The project's directory, escaped so that an item Include neither splits it at ';' nor expands a '*', in
        // the group that only a project without a root of source control gets.
        const usize conditional =
          targets.find("<ItemGroup Condition=\"'@(_ConjureExportControlledSourceRoot)' == ''\">");
        REQUIRE(conditional != std::string_view::npos);
        const usize conditionalEnd = targets.find("</ItemGroup>", conditional);
        const usize projectRoot =
          targets.find("$([MSBuild]::Escape($([MSBuild]::NormalizeDirectory('$(MSBuildProjectDirectory)'))))");
        REQUIRE(projectRoot != std::string_view::npos);
        CHECK(projectRoot > conditional);
        CHECK(projectRoot < conditionalEnd);
        CHECK(targets.starts_with("<Project>"));
        CHECK(targets.ends_with("</Project>\n"));
    }

    TEST_CASE(
      "regression - code sweep FU-ARTIFACTS the source roots file adds the intermediate directory for every project"
    ) {
        // The intermediates moved to the export's artifacts directory, by default below the system's temporary
        // directory: in a git repository with a commit, whose root source control gives, the generated sources and
        // the .pdb path would keep that folder unless the intermediate directory is a root of its own there too.
        const std::string_view targets = managed_build_targets();
        const usize conditional =
          targets.find("<ItemGroup Condition=\"'@(_ConjureExportControlledSourceRoot)' == ''\">");
        REQUIRE(conditional != std::string_view::npos);
        const usize conditionalEnd = targets.find("</ItemGroup>", conditional);
        REQUIRE(conditionalEnd != std::string_view::npos);
        const usize intermediateRoot = targets.find(
          "<SourceRoot Include=\"$([MSBuild]::Escape($([MSBuild]::NormalizeDirectory("
          "'$(MSBuildProjectDirectory)', '$(BaseIntermediateOutputPath)'))))\" />"
        );
        REQUIRE(intermediateRoot != std::string_view::npos);
        CHECK(intermediateRoot > conditionalEnd);
        // Its group has no condition, and it lies inside the target, after the roots of source control are known.
        const usize group = targets.rfind("<ItemGroup", intermediateRoot);
        REQUIRE(group != std::string_view::npos);
        CHECK(group > conditionalEnd);
        CHECK(targets.substr(group).starts_with("<ItemGroup>"));
        CHECK(intermediateRoot < targets.find("</Target>"));
    }

    TEST_CASE("regression - code sweep FU-MANAGEDDIR the scripts build names the directory the publish fills") {
        // The game template (managed/Conjure.Templates/Game, and the project file the editor's script.create writes)
        // references Conjure.Managed.dll through ConjureManagedDir and stops its build without it, and the export
        // never passed it: every export of a project with game scripts failed at the scripts build. The publish
        // writes the dll into the managed directory first, so the build is pointed at the very directory of -o.
        std::filesystem::path managed = absolute_path(std::filesystem::path("out") / "managed");
        export_settings settings = {};
        settings.bootstrapProject = "Boot.csproj";
        settings.scriptsProject = std::filesystem::path("Scripts") / "Game.csproj";
        scripting_settings scripting = {};

        SUBCASE("framework-dependent without debug symbols") {
            scripting.exportDebugSymbols = false;
        }
        SUBCASE("self-contained for a runtime identifier with debug symbols") {
            scripting.exportMode = script_export_mode::SELF_CONTAINED;
            scripting.exportDebugSymbols = true;
            settings.runtimeIdentifier = "win-x64";
        }
        SUBCASE("a scripts project in the working directory") {
            settings.scriptsProject = "Game.csproj";
        }
        SUBCASE("a managed directory with spaces, which stays one argument without quotes of its own") {
            managed = absolute_path(std::filesystem::path("My Game") / "export folder" / "managed");
        }

        const std::vector<std::vector<std::string>> commands = managed_export_commands(
          settings,
          scripting,
          managed,
          absolute_path("roots.targets"),
          absolute_path("artifacts"),
          {}
        );
        REQUIRE(commands.size() == 2);
        // Only the scripts build reads it: the bootstrap and Conjure.Managed are the engine's own projects.
        CHECK(arguments_with_prefix(commands[0], "-p:ConjureManagedDir=").empty());
        CHECK(argument_after(commands[0], "-o") == managed.string());
        const std::vector<std::string> expected = {"-p:ConjureManagedDir=" + managed.string()};
        CHECK(arguments_with_prefix(commands[1], "-p:ConjureManagedDir=") == expected);
        CHECK(argument_after(commands[1], "-o") == managed.string());
    }

    TEST_CASE(
      "export_pipeline - managed commands assert on a relative managed directory, source roots file or artifacts "
      "directory"
    ) {
        // MSBuild resolves a relative property value against each project's own directory and dotnet resolves -o
        // against its working directory, so a relative path would name a folder other than the one meant.
        export_settings settings = {};
        settings.bootstrapProject = "Boot.csproj";
        settings.scriptsProject = std::filesystem::path("Scripts") / "Game.csproj";
        std::filesystem::path managed = absolute_path(std::filesystem::path("out") / "managed");
        std::filesystem::path targets = absolute_path("roots.targets");
        std::filesystem::path artifacts = absolute_path("artifacts");

        SUBCASE("the managed directory is relative") {
            managed = std::filesystem::path("out") / "managed";
        }
        SUBCASE("the managed directory is empty") {
            managed.clear();
        }
        SUBCASE("the source roots file is relative") {
            targets = "roots.targets";
        }
        SUBCASE("the source roots file is empty") {
            targets.clear();
        }
        SUBCASE("the artifacts directory is relative") {
            artifacts = "artifacts";
        }
        SUBCASE("the artifacts directory is empty") {
            artifacts.clear();
        }

        CONJURE_CHECK_ASSERTS(
          (void) managed_export_commands(settings, scripting_settings{}, managed, targets, artifacts, {})
        );
    }

    TEST_CASE(
      "regression - code sweep FU-PDB managed commands pass UTF-8 paths and escape what MSBuild reads as properties"
    ) {
        // dotnet hands -o and --artifacts-path to MSBuild as properties, where ';' and ',' separate properties, '"'
        // quotes and '%' escapes; the project paths are positional and reach MSBuild as they are.
        const std::string separator = CONJURE_PLATFORM_WINDOWS ? "\\" : "/";
        // The root of the volume (C:\ or /) holds none of the characters MSBuild needs escaped.
        const std::u8string rootText = absolute_path({}).u8string();
        const std::string root(rootText.begin(), rootText.end());
        const std::filesystem::path managed =
          absolute_path(std::filesystem::path(u8"out,1;x%2\"q") / u8"Spiel\u00e4");
        const std::filesystem::path targets = absolute_path(std::filesystem::path(u8"st;age,%") / "roots.targets");
        const std::filesystem::path artifacts = absolute_path(std::filesystem::path(u8"art,i;fa%cts\"") / u8"\u00e4");
        export_settings settings = {};
        settings.bootstrapProject = std::filesystem::path(u8"Boot,1;\u00e4.csproj");
        settings.scriptsProject = std::filesystem::path(u8"Sc,ripts;\u00e4") / "Game.csproj";
        const std::vector<std::vector<std::string>> commands =
          managed_export_commands(settings, scripting_settings{}, managed, targets, artifacts, {});
        REQUIRE(commands.size() == 2);

        const std::string escapedManaged = root + "out%2C1%3Bx%252%22q" + separator + "Spiel\xC3\xA4";
        const std::string escapedTargets = root + "st%3Bage%2C%25" + separator + "roots.targets";
        const std::string escapedArtifacts = root + "art%2Ci%3Bfa%25cts%22" + separator + "\xC3\xA4";
        const std::vector<std::string> expectedTargets = {"-p:CustomAfterMicrosoftCommonTargets=" + escapedTargets};
        for (usize index = 0; index < commands.size(); ++index) {
            CAPTURE(index);
            CHECK(argument_after(commands[index], "-o") == escapedManaged);
            CHECK(argument_after(commands[index], "--artifacts-path") == escapedArtifacts);
            CHECK(arguments_with_prefix(commands[index], "-p:CustomAfterMicrosoftCommonTargets=") == expectedTargets);
        }
        CHECK(commands[0][1] == "Boot,1;\xC3\xA4.csproj");
        CHECK(commands[1][1] == "Sc,ripts;\xC3\xA4" + separator + "Game.csproj");
        const std::vector<std::string> expectedManagedDir = {"-p:ConjureManagedDir=" + escapedManaged};
        CHECK(arguments_with_prefix(commands[1], "-p:ConjureManagedDir=") == expectedManagedDir);
    }

    TEST_CASE("managed_export_staging - writes the source roots file and removes its directory on destruction") {
        temp_directory directory("engine_export_staging");
        const std::filesystem::path staged = directory.path() / "staging";
        {
            core::result<managed_export_staging> created = managed_export_staging::create(staged);
            CONJURE_REQUIRE_OK(created);
            const managed_export_staging staging = std::move(created).value();
            CHECK(staging.directory() == staged);
            CHECK(staging.source_roots_targets().parent_path() == staged);
            REQUIRE(std::filesystem::is_regular_file(staging.source_roots_targets()));
            CHECK(file_text(staging.source_roots_targets()) == managed_build_targets());
            // The default artifacts directory of step 3 lies inside it and is left for dotnet to create; what dotnet
            // writes there goes with the staging directory.
            CHECK(staging.artifacts_directory().parent_path() == staged);
            CHECK(staging.artifacts_directory() != staging.source_roots_targets());
            CHECK_FALSE(std::filesystem::exists(staging.artifacts_directory()));
            CONJURE_REQUIRE_OK(directory.write_text("staging/artifacts/obj/Game/release_export_x/Game.dll", "x"));
        }
        CHECK_FALSE(std::filesystem::exists(staged));
        CHECK(std::filesystem::is_directory(directory.path()));
    }

    TEST_CASE("managed_export_staging - refuses a directory that exists and leaves it and its files alone") {
        temp_directory directory("engine_export_staging_taken");
        CONJURE_REQUIRE_OK(directory.write_text("taken/keep.txt", "mine"));
        CONJURE_CHECK_ERROR(managed_export_staging::create(directory.file("taken")), core::error_code::ALREADY_EXISTS);
        CHECK(file_text(directory.file("taken/keep.txt")) == "mine");
    }

    TEST_CASE("managed_export_staging - a directory that cannot be created is IO_FAILURE and nothing appears") {
        temp_directory directory("engine_export_staging_uncreatable");
        std::filesystem::path staged = {};
        SUBCASE("the parent is missing") {
            staged = directory.path() / "missing" / "staging";
        }
        SUBCASE("the parent is a file") {
            CONJURE_REQUIRE_OK(directory.write_text("file", "x"));
            staged = directory.path() / "file" / "staging";
        }
        CONJURE_CHECK_ERROR(managed_export_staging::create(staged), core::error_code::IO_FAILURE);
        std::error_code ignored = {};
        CHECK_FALSE(std::filesystem::exists(staged, ignored));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "missing", ignored));
    }

    TEST_CASE("managed_export_staging - a move hands the directory over and the moved-from object removes nothing") {
        temp_directory directory("engine_export_staging_move");
        const std::filesystem::path first = directory.path() / "first";
        const std::filesystem::path second = directory.path() / "second";
        core::result<managed_export_staging> createdFirst = managed_export_staging::create(first);
        CONJURE_REQUIRE_OK(createdFirst);
        core::result<managed_export_staging> createdSecond = managed_export_staging::create(second);
        CONJURE_REQUIRE_OK(createdSecond);
        {
            managed_export_staging target = std::move(createdSecond).value();
            {
                managed_export_staging moved = std::move(createdFirst).value();
                managed_export_staging constructed(std::move(moved));
                CHECK(moved.directory().empty());
                CHECK(constructed.directory() == first);
                // Assigning over 'target' releases the directory it owned before.
                target = std::move(constructed);
                CHECK(constructed.directory().empty());
                CHECK(target.directory() == first);
                CHECK_FALSE(std::filesystem::exists(second));
            }
            // 'moved' and 'constructed' are gone and removed nothing.
            CHECK(std::filesystem::is_regular_file(target.source_roots_targets()));
        }
        CHECK_FALSE(std::filesystem::exists(first));
    }

    TEST_CASE("is_managed_documentation_file - names an xml beside a dll of its stem, ASCII case ignored") {
        // Code sweep B3-DL1-EXPORT-XML. The folder is listed, so the names are compared without regard to ASCII case
        // on a volume that tells cases apart too.
        temp_directory directory("engine_export_documentation_name");
        CONJURE_REQUIRE_OK(directory.write_text("managed/Game.dll", "dll"));
        CONJURE_REQUIRE_OK(directory.write_text("managed/Conjure.Managed.DLL", "dll"));
        // A folder that carries the name of a dll is no assembly.
        CONJURE_REQUIRE_OK(directory.write_text("managed/Folder.dll/inside.txt", "x"));
        const std::filesystem::path managed = directory.file("managed");
        struct expectation {
            std::string_view name = {};
            bool documentation = false;
        };
        constexpr std::array<expectation, 15> EXPECTATIONS = {{
            {"Game.xml", true},
            {"Game.XML", true},
            {"game.xml", true},
            {"Conjure.Managed.xml", true},
            // Only the last component of the name counts.
            {"elsewhere/Game.xml", true},
            {"settings.xml", false},
            {"Folder.xml", false},
            {".xml", false},
            {"xml", false},
            {"Game.xml.bak", false},
            {"Game.dll", false},
            {"Game.pdb", false},
            {"Game.deps.json", false},
            {"Game", false},
            {"", false},
        }};
        for (const expectation &entry : EXPECTATIONS) {
            const std::string_view name = entry.name;
            CAPTURE(name);
            CHECK(is_managed_documentation_file(managed, std::filesystem::path(name)) == entry.documentation);
        }
        // A folder that cannot be listed holds no assembly.
        CHECK_FALSE(is_managed_documentation_file(directory.file("missing"), std::filesystem::path("Game.xml")));
    }

    TEST_CASE("managed_documentation_files - names the xml files beside a dll of their stem, spelled as listed") {
        // Code sweep B3-DL1-EXPORT-XML: export step 3 lists the prebuilt SDK with it once to leave the documentation
        // out of the copy. A data xml, a dll without an xml and a folder named like a documentation file are not named.
        temp_directory directory("engine_export_documentation_listed");
        constexpr std::array<std::string_view, 6> FILES = {
            "Game.dll",
            "Game.xml",
            "Conjure.Managed.DLL",
            "conjure.managed.XML",
            "settings.xml",
            "Tools.dll",
        };
        for (const std::string_view name : FILES) {
            CONJURE_REQUIRE_OK(directory.write_text(std::format("managed/{}", name), name));
        }
        CONJURE_REQUIRE_OK(directory.write_text("managed/Tools.xml/inside.txt", "inside"));

        const core::result<std::vector<std::filesystem::path>> listed =
          managed_documentation_files(directory.file("managed"));

        CONJURE_REQUIRE_OK(listed);
        std::vector<std::string> names = {};
        for (const std::filesystem::path &name : listed.value()) {
            names.push_back(utf8(name));
        }
        std::sort(names.begin(), names.end());
        const std::vector<std::string> expected = {"Game.xml", "conjure.managed.XML"};
        CHECK(names == expected);
    }

    TEST_CASE("remove_managed_documentation_files - removes the xml beside a dll of its stem, ASCII case ignored") {
        temp_directory directory("engine_export_documentation_removed");
        std::string_view assembly = {};
        std::string_view documentation = {};
        SUBCASE("Game.xml beside Game.dll") {
            assembly = "Game.dll";
            documentation = "Game.xml";
        }
        SUBCASE("Conjure.Managed.XML beside Conjure.Managed.dll") {
            assembly = "Conjure.Managed.dll";
            documentation = "Conjure.Managed.XML";
        }
        SUBCASE("conjure.managed.xml beside Conjure.Managed.DLL") {
            assembly = "Conjure.Managed.DLL";
            documentation = "conjure.managed.xml";
        }
        CAPTURE(documentation);
        CONJURE_REQUIRE_OK(directory.write_text(std::format("managed/{}", assembly), assembly));
        CONJURE_REQUIRE_OK(directory.write_text(std::format("managed/{}", documentation), documentation));
        const std::filesystem::path managed = directory.file("managed");

        CONJURE_REQUIRE_OK(remove_managed_documentation_files(managed));
        CHECK_FALSE(std::filesystem::exists(managed / std::filesystem::path(documentation)));
        CHECK(file_text(managed / std::filesystem::path(assembly)) == assembly);
    }

    TEST_CASE("remove_managed_documentation_files - keeps data xml files, the files of an assembly and subfolders") {
        // Only a regular .xml directly in the folder beside a regular dll of its stem goes: a game's data file, the
        // deps.json the runtime reads, the debug symbols, a folder named like a documentation file and whatever lies
        // in a subfolder stay.
        temp_directory directory("engine_export_documentation_kept");
        constexpr std::array<std::string_view, 9> KEPT = {
            "settings.xml",
            "Game.dll",
            "Game.deps.json",
            "Game.pdb",
            "Folder.dll/inside.txt",
            "Folder.xml",
            "Tools.dll",
            "Tools.xml/inside.txt",
            "sub/Inner.xml",
        };
        for (const std::string_view name : KEPT) {
            CONJURE_REQUIRE_OK(directory.write_text(std::format("managed/{}", name), name));
        }
        CONJURE_REQUIRE_OK(directory.write_text("managed/sub/Inner.dll", "dll"));
        CONJURE_REQUIRE_OK(directory.write_text("managed/Game.xml", "documentation"));
        const std::filesystem::path managed = directory.file("managed");

        CONJURE_REQUIRE_OK(remove_managed_documentation_files(managed));
        CHECK_FALSE(std::filesystem::exists(managed / "Game.xml"));
        for (const std::string_view name : KEPT) {
            CAPTURE(name);
            const std::filesystem::path kept = managed / std::filesystem::path(name);
            REQUIRE(std::filesystem::is_regular_file(kept));
            CHECK(file_text(kept) == name);
        }
        CHECK(std::filesystem::is_regular_file(managed / "sub" / "Inner.dll"));
    }

    TEST_CASE("remove_managed_documentation_files - an empty folder is a success and stays") {
        temp_directory directory("engine_export_documentation_empty");
        const std::filesystem::path managed = directory.file("managed");
        std::error_code error = {};
        std::filesystem::create_directories(managed, error);
        REQUIRE_FALSE(error);
        CONJURE_CHECK_OK(remove_managed_documentation_files(managed));
        CHECK(std::filesystem::is_directory(managed));
    }

    TEST_CASE("remove_managed_documentation_files - a folder that cannot be listed is IO_FAILURE naming it") {
        temp_directory directory("engine_export_documentation_unlisted");
        std::filesystem::path folder = {};
        SUBCASE("the folder is missing") {
            folder = directory.file("missing");
        }
        SUBCASE("the folder is a file") {
            CONJURE_REQUIRE_OK(directory.write_text("file.dll", "dll"));
            folder = directory.file("file.dll");
        }
        const core::result<void> removed = remove_managed_documentation_files(folder);
        CONJURE_CHECK_ERROR(removed, core::error_code::IO_FAILURE);
        REQUIRE_FALSE(removed.has_value());
        CHECK(removed.get_error().message().find(utf8(folder.filename())) != std::string::npos);
    }

    TEST_CASE("remove_managed_documentation_files - a file that cannot be removed is IO_FAILURE naming it") {
        temp_directory directory("engine_export_documentation_locked");
        CONJURE_REQUIRE_OK(directory.write_text("managed/Game.dll", "dll"));
        CONJURE_REQUIRE_OK(directory.write_text("managed/Game.xml", "documentation"));
        const std::filesystem::path managed = directory.file("managed");
        std::error_code error = {};
#if CONJURE_PLATFORM_WINDOWS
        // A stream of Microsoft's standard library shares its file for reading and writing, never for deletion.
        std::ifstream held(managed / "Game.xml", std::ios::binary);
        REQUIRE(held.is_open());
        const core::result<void> removed = remove_managed_documentation_files(managed);
        held.close();
#else
        // POSIX removes a name from a folder only with write permission on the folder, which root does not need.
        const std::filesystem::perm_options replace = std::filesystem::perm_options::replace;
        const std::filesystem::perms readOnly = std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec;
        std::filesystem::permissions(managed, readOnly, replace, error);
        REQUIRE_FALSE(error);
        const core::result<void> removed = remove_managed_documentation_files(managed);
        // Restored before anything can stop the case, so the temp directory can be removed again.
        std::filesystem::permissions(managed, std::filesystem::perms::owner_all, replace, error);
        REQUIRE_FALSE(error);
        if (removed.has_value()) {
            MESSAGE("this process removes files from a folder without write permission (root): the failure of a "
                    "removal is not exercised");
            return;
        }
#endif
        CONJURE_CHECK_ERROR(removed, core::error_code::IO_FAILURE);
        REQUIRE_FALSE(removed.has_value());
        CHECK(removed.get_error().message().find("Game.xml") != std::string::npos);
        CHECK(std::filesystem::is_regular_file(managed / "Game.xml", error));
        CHECK(std::filesystem::is_regular_file(managed / "Game.dll", error));
    }

    TEST_CASE("matches_ascii_ignoring_case - compares a file name with ASCII text, folding ASCII letters only") {
        // Export steps 3 and 5 name the files they leave out with it, as a Windows volume compares names.
        struct expectation {
            std::string_view name = {};
            std::string_view expected = {};
            bool matches = false;
        };
        constexpr std::array<expectation, 10> EXPECTATIONS = {{
            {"conjure_managed_sdk.json", "conjure_managed_sdk.json", true},
            {"Conjure_Managed_SDK.JSON", "conjure_managed_sdk.json", true},
            {"game.pdb", "GAME.PDB", true},
            {"", "", true},
            {"Game.pd", "game.pdb", false},
            {"Game.pdbx", "game.pdb", false},
            {"Game_pdb", "game.pdb", false},
            // Characters 0x20 apart that are not letters are not folded.
            {"[", "{", false},
            {"@", "`", false},
            {"Game.pdb", "", false},
        }};
        for (const expectation &entry : EXPECTATIONS) {
            const std::string_view name = entry.name;
            const std::string_view expected = entry.expected;
            CAPTURE(name);
            CAPTURE(expected);
            const std::filesystem::path path(name);
            CHECK(matches_ascii_ignoring_case(path.native(), expected) == entry.matches);
        }
    }

    TEST_CASE("same_ignoring_ascii_case - compares two file names, folding ASCII letters only") {
        struct expectation {
            std::u8string_view left = {};
            std::u8string_view right = {};
            bool same = false;
        };
        constexpr std::array<expectation, 8> EXPECTATIONS = {{
            {u8"Game.dll", u8"Game.dll", true},
            {u8"Game.DLL", u8"game.dll", true},
            {u8"", u8"", true},
            {u8"Game.dll", u8"Game.dl", false},
            {u8"[", u8"{", false},
            // A letter outside ASCII is compared exactly, in either case and on every platform.
            {u8"Ä.dll", u8"Ä.DLL", true},
            {u8"Ä.dll", u8"ä.dll", false},
            {u8"É", u8"é", false},
        }};
        for (const expectation &entry : EXPECTATIONS) {
            const std::filesystem::path left(entry.left);
            const std::filesystem::path right(entry.right);
            CAPTURE(utf8(left));
            CAPTURE(utf8(right));
            CHECK(same_ignoring_ascii_case(left.native(), right.native()) == entry.same);
        }
    }

    TEST_CASE("export_pipeline - every dotnet command runs without telemetry, banner or lingering MSBuild nodes") {
        // An MSBuild node that outlives the build inherits the command's output pipe and keeps it open, so the
        // export waited for its process timeout.
        const std::vector<std::pair<std::string, std::string>> environment = managed_export_environment();
        const std::array<std::pair<std::string_view, std::string_view>, 3> expected = {{
            {"DOTNET_CLI_TELEMETRY_OPTOUT", "1"},
            {"DOTNET_NOLOGO", "1"},
            {"MSBUILDNODEREUSE", "0"},
        }};
        CHECK(environment.size() == expected.size());
        for (const std::pair<std::string_view, std::string_view> &variable : expected) {
            const std::string_view name = variable.first;
            CAPTURE(name);
            const auto named = [name](const std::pair<std::string, std::string> &candidate) {
                return candidate.first == name;
            };
            const auto found = std::find_if(environment.begin(), environment.end(), named);
            REQUIRE(found != environment.end());
            CHECK(found->second == variable.second);
        }
    }

    TEST_CASE(
      "export_pipeline - publish_managed fails naming a dotnet that cannot be started or has no SDK and stops there"
    ) {
        // The step also removes the MSBuild staging directory it made below the system's temporary directory before
        // the first command, on this way out as on success; the pipeline names it in an INFO line.
        log_capture logs = {};
        temp_directory directory("engine_export_no_dotnet");
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "no_dotnet");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        application_desc desc = scripted_desc(loaded, false);
        desc.config.logLevel = core::log_level::INFO;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = false;
        settings.copyRuntime = false;
        settings.bootstrapProject = directory.path() / "Boot.csproj";
        // Owner decision OWN-INSTALL: from the engine source too, the failure names the SDK global.json asks for and
        // Microsoft's download page, for a dotnet that cannot be started and for one without an SDK, which answers
        // --version with an error (conjure_process_child answers every unknown mode with exit code 2).
        std::string found = "no_dotnet_here";
        SUBCASE("a dotnet that cannot be started") {
            settings.dotnetExecutable = directory.file("no_dotnet_here").string();
            found = "no_dotnet_here";
        }
        SUBCASE("a dotnet without an SDK") {
            settings.dotnetExecutable = CONJURE_ENGINE_TEST_PROCESS_CHILD;
            found = "--version' exited with 2";
        }
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();

        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().to_string();
        CAPTURE(message);
        CHECK(message.find("publish_managed") != std::string::npos);
        CHECK(message.find(found) != std::string::npos);
        CHECK(message.find(std::string(required_dotnet_sdk_version())) != std::string::npos);
        CHECK(message.find(dotnet_sdk_download_page()) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir / "managed"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "project.json"));

        const std::vector<std::filesystem::path> staged = logged_paths(logs, STAGING_LINE);
        REQUIRE(staged.size() == 1);
        CAPTURE(staged.front().string());
        CHECK(staged.front().is_absolute());
        CHECK(staged.front().filename().string().starts_with("conjure_export_"));
        std::error_code error = {};
        CHECK_FALSE(std::filesystem::exists(staged.front(), error));
        CHECK_FALSE(error);
    }

    TEST_CASE(
      "export_pipeline - publish_managed compiles in the artifacts directory named, or in its staging directory"
    ) {
        // Follow-up FU-ARTIFACTS: the pipeline names in an INFO line the folder it hands to both dotnet commands as
        // --artifacts-path. A dotnet that cannot be started ends the step before anything is compiled, so no folder
        // is created anywhere, the working directory included.
        log_capture logs = {};
        temp_directory directory("engine_export_artifacts_named");
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "artifacts_named");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = false;
        settings.copyRuntime = false;
        settings.bootstrapProject = directory.path() / "Boot.csproj";
        settings.dotnetExecutable = directory.file("no_dotnet_here").string();
        std::filesystem::path expected = {};
        bool inStaging = false;

        SUBCASE("none named: a folder of the staging directory, removed with it") {
            inStaging = true;
        }
        SUBCASE("an absolute folder, used as it is") {
            settings.artifactsDirectory = directory.path() / "export artifacts";
            expected = settings.artifactsDirectory;
        }
        SUBCASE("a relative folder, resolved against the working directory") {
            settings.artifactsDirectory = std::filesystem::path("conjure_relative") / "artifacts";
            std::error_code error = {};
            expected = std::filesystem::absolute(settings.artifactsDirectory, error);
            REQUIRE_FALSE(error);
        }

        application_desc desc = scripted_desc(loaded, false);
        desc.config.logLevel = core::log_level::INFO;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);

        const std::vector<std::filesystem::path> staged = logged_paths(logs, STAGING_LINE);
        const std::vector<std::filesystem::path> artifacts = logged_paths(logs, ARTIFACTS_LINE);
        REQUIRE(staged.size() == 1);
        REQUIRE(artifacts.size() == 1);
        CAPTURE(artifacts.front().string());
        CHECK(artifacts.front().is_absolute());
        if (inStaging) {
            CHECK(artifacts.front().parent_path() == staged.front());
        } else {
            CHECK(artifacts.front().generic_u8string() == expected.lexically_normal().generic_u8string());
        }
        std::error_code error = {};
        CHECK_FALSE(std::filesystem::exists(artifacts.front(), error));
        CHECK_FALSE(error);
    }

    TEST_CASE("export_pipeline - with a prebuilt SDK the managed commands build only the game's scripts against it") {
        // Owner decision OWN-INSTALL: an installed editor has no bootstrap project to publish; the pipeline copies the
        // prebuilt SDK itself, and the scripts build still writes into the export's managed directory.
        export_settings settings = {};
        settings.scriptsProject = absolute_path(std::filesystem::path("game") / "scripts" / "Game.csproj");
        const std::filesystem::path managed = absolute_path(std::filesystem::path("out") / "managed");
        const std::filesystem::path prebuilt = absolute_path(std::filesystem::path("editor") / "managed");
        const std::filesystem::path targets = absolute_path("roots.targets");
        const std::filesystem::path artifacts = absolute_path("artifacts");

        const std::vector<std::vector<std::string>> commands =
          managed_export_commands(settings, scripting_settings{}, managed, targets, artifacts, prebuilt);
        REQUIRE(commands.size() == 1);
        const std::vector<std::string> &build = commands.front();
        CHECK(build.front() == "build");
        CHECK(count_argument(build, "publish") == 0);
        CHECK(argument_after(build, "-o") == utf8(managed));
        const std::vector<std::string> managedDir = arguments_with_prefix(build, "-p:ConjureManagedDir=");
        REQUIRE(managedDir.size() == 1);
        CHECK(managedDir.front() == "-p:ConjureManagedDir=" + utf8(prebuilt));
        CHECK(count_argument(build, "-p:ContinuousIntegrationBuild=true") == 1);
        CHECK(count_argument(build, "-p:EnableSourceLink=false") == 1);

        settings.scriptsProject.clear();
        CHECK(managed_export_commands(settings, scripting_settings{}, managed, targets, artifacts, prebuilt).empty());
    }

    TEST_CASE("export_pipeline - managed commands assert on a relative prebuilt SDK directory") {
        export_settings settings = {};
        settings.scriptsProject = absolute_path("Game.csproj");
        CONJURE_CHECK_ASSERTS(
          (void) managed_export_commands(
            settings,
            scripting_settings{},
            absolute_path("managed"),
            absolute_path("roots.targets"),
            absolute_path("artifacts"),
            std::filesystem::path("editor") / "managed"
          )
        );
    }

    TEST_CASE("export_run - the prebuilt SDK copy returns to the window before the managed step finishes") {
        log_capture logs = {};
        temp_directory directory("engine_export_sdk_frames");
        const auto prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        project loaded = engine_test::write_project(directory.path() / "project", "scripts");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        application app(scripted_desc(loaded, false));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = directory.path() / "out";
        settings.buildNativeModule = false;
        settings.copyRuntime = false;
        settings.prebuiltManagedDirectory = prebuilt;
        const auto begun = pipeline.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        auto &run = *begun.value();
        const auto tick = [&]() { run.advance_frame(export_wait::POLL, [] { return true; }); };
        while (!run.finished() && run.current_step() != "publish_managed") {
            tick();
        }
        tick();
        REQUIRE(run.current_step() == "publish_managed");
        while (!run.finished()) {
            tick();
        }
        CONJURE_REQUIRE_OK(run.take_result());
        const auto folder = settings.outputDirectory / "managed";
        CHECK(std::filesystem::is_regular_file(folder / "Conjure.Managed.dll"));
        CHECK_FALSE(std::filesystem::exists(folder / export_pipeline::MANAGED_SDK_MANIFEST_NAME));
        CHECK_FALSE(std::filesystem::exists(folder / "Conjure.Managed.xml"));
    }

    TEST_CASE("export_pipeline - publish_managed copies a prebuilt SDK without its manifest and documentation file "
      "and runs no dotnet") {
        // Owner decision OWN-INSTALL: a project without game scripts needs no .NET SDK at all, so the dotnet of this
        // case does not exist and the export still succeeds. The .pdb files travel only with the debug symbols, named
        // without regard to case. The XML documentation file beside Conjure.Managed.dll never travels, with or
        // without the debug symbols: only IDEs read it (code sweep B3-DL1-EXPORT-XML). A folder named relative to the
        // current directory is resolved against it before it is checked and copied (and before
        // managed_export_commands, which asserts on a relative one).
        log_capture logs = {};
        temp_directory directory("engine_export_prebuilt");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        project loaded = engine_test::write_project(directory.path() / "project", "prebuilt");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        scripting_settings scripting = {};
        std::filesystem::path given = prebuilt;
        SUBCASE("without debug symbols") {
            scripting.exportDebugSymbols = false;
        }
        SUBCASE("with debug symbols") {
            scripting.exportDebugSymbols = true;
        }
        SUBCASE("named relative to the current directory") {
            scripting.exportDebugSymbols = false;
            given = std::filesystem::relative(prebuilt);
            REQUIRE_FALSE(given.empty());
            REQUIRE(given.is_relative());
        }
        const std::filesystem::path outputDir = directory.path() / "out";
        const core::result<export_report> ran =
          export_prebuilt(loaded, scripting, given, outputDir, directory.file("no_dotnet_here"), {});

        CONJURE_REQUIRE_OK(ran);
        const std::vector<std::filesystem::path> copied = logged_paths(logs, "export: copying the prebuilt SDK '");
        REQUIRE(copied.size() == 1);
        CAPTURE(copied.front().string());
        CHECK(copied.front().is_absolute());
        std::error_code same = {};
        CHECK(std::filesystem::equivalent(copied.front(), prebuilt, same));
        CHECK_FALSE(same);
        CHECK(ran.value().managedPublished);
        check_steps(ran.value(), {"build_game_module", "copy_runtime"});
        const std::filesystem::path managed = outputDir / "managed";
        for (const std::string_view name : PREBUILT_FILES) {
            CAPTURE(name);
            const bool symbols = core::str::iends_with(name, ".pdb");
            const bool documentation = core::str::iends_with(name, ".xml");
            const bool expected = !documentation && (!symbols || scripting.exportDebugSymbols);
            CHECK(std::filesystem::is_regular_file(managed / std::filesystem::path(name)) == expected);
            if (expected) {
                CHECK(file_text(managed / std::filesystem::path(name)) == name);
            }
        }
        const std::filesystem::path manifest = std::filesystem::path(export_pipeline::MANAGED_SDK_MANIFEST_NAME);
        CHECK_FALSE(std::filesystem::exists(managed / manifest));
        CHECK(std::filesystem::is_regular_file(outputDir / "project.json"));
        // No staging directory: nothing was built.
        CHECK(logged_paths(logs, STAGING_LINE).empty());
    }

    TEST_CASE("regression - code sweep F080 the exported project.json points scripting.assembly at the published "
      "managed folder") {
        // Step 6 shipped scripting.assembly as the project had it, so a project naming its scripts' build output
        // (scripts/bin/Release/Game.dll) exported a game that looked for its scripts outside the export, and one naming
        // none exported a game that never loaded the Game.dll step 3 built. The fake dotnet answers --version with the
        // SDK global.json names, and its build creates an empty Game.dll where the export publishes to (lock-abandon
        // is the mode of the stand-in that leaves a file behind), or no file. It lists no script, since the project
        // has none. A project that names no
        // assembly gets the default name only when that file is there: named and missing, it would fail the game's
        // start (scripting.required is true by default), where naming none starts the game without scripts.
        log_capture logs = {};
        temp_directory directory("engine_export_game_assembly");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        std::string scripting = R"("scripting": {"enabled": true})";
        bool built = true;
        std::string expected = "managed/Game.dll";
        SUBCASE("the project names its scripts' build output, outside the export") {
            scripting = R"("scripting": {"enabled": true, "assembly": "scripts/bin/Release/Game.dll"})";
        }
        SUBCASE("the project names the managed folder already") {
            scripting = R"("scripting": {"enabled": true, "assembly": "managed/Game.dll"})";
        }
        SUBCASE("the project names no assembly, and its scripts project builds Game.dll") {}
        // The warning for a named assembly step 3 did not publish says what the exported game does at start-up, which
        // follows the project's scripting.enabled and scripting.required.
        std::string_view outcome = {};
        SUBCASE("the assembly the project names was not built") {
            scripting = R"("scripting": {"enabled": true, "assembly": "scripts/bin/Release/Game.dll"})";
            built = false;
            outcome = "stops at start-up with SCRIPT_ASSEMBLY_LOAD_FAILED";
        }
        SUBCASE("the assembly the project names was not built, and the project does not require scripts") {
            scripting =
              R"("scripting": {"enabled": true, "required": false, "assembly": "scripts/bin/Release/Game.dll"})";
            built = false;
            outcome = "as scripting.required is false, the exported game starts without its scripts";
        }
        SUBCASE("the assembly the project names was not built, and the project turns scripting off") {
            scripting = R"("scripting": {"enabled": false, "assembly": "scripts/bin/Release/Game.dll"})";
            built = false;
            outcome = "the project turns scripting off (scripting.enabled is false), so the exported game starts "
                      "without its scripts, and a run with --scripting stops at start-up with "
                      "SCRIPT_ASSEMBLY_LOAD_FAILED";
        }
        SUBCASE("the assembly the project names was not built, and the project turns scripting off and does not "
                "require scripts") {
            scripting =
              R"("scripting": {"enabled": false, "required": false, "assembly": "scripts/bin/Release/Game.dll"})";
            built = false;
            outcome = "the project turns scripting off (scripting.enabled is false), so the exported game starts "
                      "without its scripts, and as scripting.required is false a run with --scripting starts without "
                      "them too";
        }
        SUBCASE("the project names no assembly and its scripts project built another one") {
            built = false;
            expected = {};
        }
        CAPTURE(scripting);
        project loaded = engine_test::write_project(directory.path() / "project", "game_assembly", {}, scripting);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("project/Game.csproj", "<Project />\n"));
        const std::filesystem::path outputDir = directory.path() / "out";
        // The stand-in runs in the project's folder.
        CONJURE_REQUIRE_OK(directory.write_text("project/build_list.txt", ""));
        const std::string_view build =
          built ? "lock-abandon ../out/.conjure_export/new/managed/Game.dll build_ran.txt" : "exit 0";
        const core::result<std::filesystem::path> dotnet = replaying_copy(
          directory,
          std::filesystem::path(CONJURE_ENGINE_TEST_PROCESS_CHILD),
          "fake_dotnet",
          std::format("when --version echo {}\nbuild-list build_list.txt {}\n", required_dotnet_sdk_version(), build)
        );
        CONJURE_REQUIRE_OK(dotnet);

        const core::result<export_report> ran = export_prebuilt(
          loaded,
          scripting_settings{},
          prebuilt,
          outputDir,
          dotnet.value(),
          directory.path() / "project" / "Game.csproj"
        );

        CONJURE_REQUIRE_OK(ran);
        CHECK(ran.value().managedPublished);
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        const std::filesystem::path assembly = exported.value().description().scripting.gameAssembly;
        CHECK(assembly.generic_string() == expected);
        CHECK(std::filesystem::is_regular_file(outputDir / "managed" / "Game.dll") == built);
        CHECK(count_warnings(ran.value(), "did not publish") == (built ? 0u : 1u));
        CHECK(count_warnings(ran.value(), "names no scripting.assembly") == (expected.empty() ? 1u : 0u));
        if (!outcome.empty()) {
            CHECK(count_warnings(ran.value(), outcome) == 1);
            // The setting is corrected in the project's own file. The next export replaces the exported one.
            const std::string place = std::format("scripting.assembly in {} ", loaded.file_name());
            CHECK(count_warnings(ran.value(), place) == 1);
        }
        CHECK(count_warnings(ran.value(), "runs without its scripts") == (expected.empty() ? 1u : 0u));
    }

    TEST_CASE("export_pipeline - a build that doesn't say which scripts it compiled refuses the export") {
        // The targets the export gives every build of Game.csproj write the list; without it nobody knows what the
        // game holds.
        temp_directory directory("engine_export_no_build_list");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        const project loaded = engine_test::write_project(directory.path() / "project", "no_build_list");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/scripts/Player.cs", "class Player {}\n"));
        CONJURE_REQUIRE_OK(directory.write_text("project/Game.csproj", "<Project />\n"));
        const std::filesystem::path outputDir = directory.path() / "out";
        std::string build = "exit 0";
        std::string reason = "";
        SUBCASE("no list") {}
        SUBCASE("a list that can't be read") {
            CONJURE_REQUIRE_OK(directory.write_text("project/build_list.txt", "Player.cs\n"));
            build = "build-list build_list.txt exit 0";
            reason = "holds a line that names no script and no reference: 'Player.cs'";
        }
        const core::result<std::filesystem::path> dotnet = replaying_copy(
          directory,
          std::filesystem::path(CONJURE_ENGINE_TEST_PROCESS_CHILD),
          "fake_dotnet",
          std::format("when --version echo {}\n{}\n", required_dotnet_sdk_version(), build)
        );
        CONJURE_REQUIRE_OK(dotnet);

        const core::result<export_report> ran = export_prebuilt(
          loaded,
          scripting_settings{},
          prebuilt,
          outputDir,
          dotnet.value(),
          directory.path() / "project" / "Game.csproj"
        );

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find(
          "publish_managed' failed: the build doesn't say which scripts it compiled, so nobody can tell what is in the "
          "game: "
        ) != std::string::npos);
        CHECK(message.find(reason) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir));
    }

    TEST_CASE("export_pipeline - without managed code the exported project.json keeps the project's "
      "scripting.assembly") {
        // Step 3 published nothing, so there is no managed folder to point at: the assembly the project names ships as
        // it is (an export that leaves the managed code to its caller).
        log_capture logs = {};
        temp_directory directory("engine_export_game_assembly_unpublished");
        project loaded = engine_test::write_project(
          directory.path() / "project",
          "game_assembly_unpublished",
          {},
          R"("scripting": {"enabled": true, "assembly": "scripts/bin/Release/Game.dll"})"
        );
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path outputDir = directory.path() / "out";
        application app(scripted_desc(loaded, false));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();

        CONJURE_REQUIRE_OK(ran);
        CHECK_FALSE(ran.value().managedPublished);
        check_steps(ran.value(), {"build_game_module", "publish_managed", "copy_runtime"});
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        const std::filesystem::path assembly = exported.value().description().scripting.gameAssembly;
        CHECK(assembly.generic_string() == "scripts/bin/Release/Game.dll");
        CHECK(count_warnings(ran.value(), "did not publish") == 0);
    }

    TEST_CASE("regression - code sweep B3-DL1-EXPORT-XML a prebuilt SDK export without game scripts removes the "
      "documentation files an earlier export left in the managed folder") {
        // An export does not empty an output directory that is no earlier export (step 2 clears only one whose
        // project.json says "cooked": true). Step 3 removes the documentation files in <dir>/managed on every route,
        // so those an earlier export into the same folder left (the publish's, a game assembly's) do not ship with this
        // one either, though it runs no dotnet: the earlier managed/ is replaced whole. A data xml of the SDK's folder
        // ships.
        log_capture logs = {};
        temp_directory directory("engine_export_prebuilt_stale_documentation");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        project loaded = engine_test::write_project(directory.path() / "project", "prebuilt_stale");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        constexpr std::array<std::string_view, 3> STALE_DOCUMENTATION = {
            "Conjure.Managed.xml",
            "Conjure.Bootstrap.XML",
            "Game.xml",
        };
        constexpr std::array<std::string_view, 2> KEPT = {"Game.dll", "settings.xml"};
        for (const std::string_view name : STALE_DOCUMENTATION) {
            CONJURE_REQUIRE_OK(directory.write_text(std::format("out/managed/{}", name), name));
        }
        for (const std::string_view name : KEPT) {
            CONJURE_REQUIRE_OK(directory.write_text(std::format("editor/managed/{}", name), name));
        }
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", R"({"cooked": true})"));
        scripting_settings scripting = {};
        scripting.exportDebugSymbols = false;
        const std::filesystem::path outputDir = directory.path() / "out";
        const core::result<export_report> ran =
          export_prebuilt(loaded, scripting, prebuilt, outputDir, directory.file("no_dotnet_here"), {});

        CONJURE_REQUIRE_OK(ran);
        CHECK(ran.value().managedPublished);
        const std::filesystem::path managed = outputDir / "managed";
        for (const std::string_view name : STALE_DOCUMENTATION) {
            CAPTURE(name);
            CHECK_FALSE(std::filesystem::exists(managed / std::filesystem::path(name)));
        }
        for (const std::string_view name : KEPT) {
            CAPTURE(name);
            REQUIRE(std::filesystem::is_regular_file(managed / std::filesystem::path(name)));
            CHECK(file_text(managed / std::filesystem::path(name)) == name);
        }
        CHECK(file_text(managed / "Conjure.Managed.dll") == "Conjure.Managed.dll");
        // No staging directory: nothing was built.
        CHECK(logged_paths(logs, STAGING_LINE).empty());
    }

    TEST_CASE("regression - code sweep B3-DL1-EXPORT-XML a prebuilt SDK export whose game build cannot start leaves "
      "nothing of the SDK in the output") {
        // The step fails after it copied the prebuilt SDK: here no dotnet can build the game's scripts. The copy went
        // into the export's own folder, so neither the SDK nor its documentation file reaches the output.
        log_capture logs = {};
        temp_directory directory("engine_export_prebuilt_failed_documentation");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        project loaded = engine_test::write_project(directory.path() / "project", "prebuilt_failed_documentation");
        CONJURE_REQUIRE_OK(directory.write_text("project/Game.csproj", "<Project />\n"));
        const std::filesystem::path outputDir = directory.path() / "out";
        const core::result<export_report> ran = export_prebuilt(
          loaded,
          scripting_settings{},
          prebuilt,
          outputDir,
          directory.file("no_dotnet_here"),
          directory.path() / "project" / "Game.csproj"
        );

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        CHECK_FALSE(std::filesystem::exists(outputDir));
        // The step went as far as building: it made its staging directory before asking dotnet.
        CHECK(logged_paths(logs, STAGING_LINE).size() == 1);
    }

    TEST_CASE("regression - code sweep B3-DL1-EXPORT-XML an earlier export's documentation file that is in use refuses "
      "the export before any work") {
        // Step 3 used to stop at a file of the earlier managed/ that it could not remove, after the cook and with part
        // of the folder gone. The folder is replaced whole now, and what would stop that is asked for first. Linux and
        // macOS replace a file that is open, and who reads it keeps the old contents.
        log_capture logs = {};
        temp_directory directory("engine_export_prebuilt_documentation_locked");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        project loaded = engine_test::write_project(directory.path() / "project", "prebuilt_documentation_locked");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", R"({"cooked": true})"));
        CONJURE_REQUIRE_OK(directory.write_text("out/managed/Conjure.Managed.dll", "earlier export"));
        CONJURE_REQUIRE_OK(directory.write_text("out/managed/Game.xml", "documentation"));
        const std::filesystem::path outputDir = directory.path() / "out";
        const std::filesystem::path managed = outputDir / "managed";
        std::ifstream held(managed / "Game.xml", std::ios::binary);
        REQUIRE(held.is_open());

        const core::result<export_report> ran =
          export_prebuilt(loaded, scripting_settings{}, prebuilt, outputDir, directory.file("no_dotnet_here"), {});
        held.close();

        if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
            CONJURE_REQUIRE_OK(ran);
            CHECK_FALSE(std::filesystem::exists(managed / "Game.xml"));
            CHECK(file_text(managed / "Conjure.Managed.dll") == "Conjure.Managed.dll");
        } else {
            CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
            REQUIRE_FALSE(ran.has_value());
            const std::string message = ran.get_error().message();
            CAPTURE(message);
            CHECK(message.find("prepare") != std::string::npos);
            CHECK(message.find("Game.xml' is in use") != std::string::npos);
            CHECK(file_text(managed / "Game.xml") == "documentation");
            CHECK(file_text(managed / "Conjure.Managed.dll") == "earlier export");
            CHECK(file_text(outputDir / "project.json") == R"({"cooked": true})");
        }
        CHECK_FALSE(std::filesystem::exists(outputDir / ".conjure_export"));
    }

    TEST_CASE("export_pipeline - a prebuilt SDK the engine cannot ship is refused before anything is written") {
        log_capture logs = {};
        temp_directory directory("engine_export_prebuilt_refused");
        project loaded = engine_test::write_project(directory.path() / "project", "prebuilt_refused");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::string hash = std::format("0x{:016X}", CONJURE_NATIVE_API_HASH);
        std::string manifest = prebuilt_manifest();
        std::string_view missingFile = {};
        std::string expected = {};
        std::string_view alsoExpected = {};
        scripting_settings scripting = {};
        const auto replaced = [&manifest](std::string_view from, std::string_view to) {
            const usize at = manifest.find(from);
            REQUIRE(at != std::string::npos);
            manifest.replace(at, from.size(), to);
        };
        SUBCASE("no manifest") {
            manifest.clear();
            expected = "holds no conjure_managed_sdk.json";
        }
        SUBCASE("a manifest that is no JSON") {
            manifest = "{ not json";
            expected = "reading '";
        }
        SUBCASE("a manifest of another kind") {
            replaced("conjure_managed_sdk_export", "something_else");
            expected = "is no manifest of schema 1";
        }
        SUBCASE("a manifest of another schema") {
            replaced("\"schema_version\": 1", "\"schema_version\": 2");
            expected = "is no manifest of schema 1";
        }
        SUBCASE("a self-contained SDK") {
            replaced("framework_dependent", "self_contained");
            expected = "describes a 'self_contained' SDK";
        }
        SUBCASE("another native API hash") {
            replaced(hash, std::format("0x{:016X}", CONJURE_NATIVE_API_HASH ^ 1ull));
            expected = "was built for the native API hash";
        }
        SUBCASE("no native API hash") {
            replaced(hash, "");
            expected = "was built for the native API hash ''";
        }
        SUBCASE("no Conjure.Managed.dll") {
            missingFile = "Conjure.Managed.dll";
            expected = "has no Conjure.Managed.dll";
        }
        SUBCASE("no runtime configuration of the bootstrap") {
            missingFile = "Conjure.Bootstrap.runtimeconfig.json";
            expected = "has no Conjure.Bootstrap.runtimeconfig.json";
        }
        SUBCASE("no Conjure.Ui.dll") {
            missingFile = "Conjure.Ui.dll";
            expected = "has no Conjure.Ui.dll";
        }
        SUBCASE("a self-contained export") {
            scripting.exportMode = script_export_mode::SELF_CONTAINED;
            expected = "cannot make a self-contained export";
            // The advice names the spelling parse_script_export_mode accepts.
            alsoExpected = "scripting.export_mode to \"framework-dependent\"";
        }
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", manifest);
        std::error_code error = {};
        if (manifest.empty()) {
            const std::filesystem::path manifestName(export_pipeline::MANAGED_SDK_MANIFEST_NAME);
            std::filesystem::remove(prebuilt / manifestName, error);
            REQUIRE_FALSE(error);
        }
        if (!missingFile.empty()) {
            std::filesystem::remove(prebuilt / std::filesystem::path(missingFile), error);
            REQUIRE_FALSE(error);
        }
        const std::filesystem::path outputDir = directory.path() / "out";
        const core::result<export_report> ran =
          export_prebuilt(loaded, scripting, prebuilt, outputDir, directory.file("no_dotnet_here"), {});

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("publish_managed") != std::string::npos);
        CHECK(message.find(expected) != std::string::npos);
        CHECK(message.find(alsoExpected) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir));
    }

    TEST_CASE("export_pipeline - a prebuilt SDK is not checked when no managed code is published") {
        // The prebuilt folder has no manifest; with scripting disabled or publishManaged false step 3 copies nothing,
        // so nothing refuses the export.
        log_capture logs = {};
        temp_directory directory("engine_export_prebuilt_unused");
        CONJURE_REQUIRE_OK(directory.write_text("editor/managed/Conjure.Managed.dll", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        export_settings settings = {};
        settings.outputDirectory = directory.path() / "out";
        settings.buildNativeModule = false;
        settings.copyRuntime = false;
        settings.prebuiltManagedDirectory = directory.path() / "editor" / "managed";
        bool scriptingEnabled = true;
        std::string extraJson = {};
        SUBCASE("publishManaged is false") {
            settings.publishManaged = false;
        }
        SUBCASE("scripting is disabled in the configuration and the project") {
            scriptingEnabled = false;
            extraJson = R"("scripting": {"enabled": false})";
        }
        project loaded = engine_test::write_project(directory.path() / "project", "prebuilt_unused", {}, extraJson);
        application_desc desc = scripted_desc(loaded, false);
        desc.config.scripting.enabled = scriptingEnabled;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();

        CONJURE_REQUIRE_OK(ran);
        CHECK_FALSE(ran.value().managedPublished);
        CHECK_FALSE(std::filesystem::exists(directory.path() / "out" / "managed"));
    }

    TEST_CASE("export_pipeline - a bootstrap project and a prebuilt SDK together are BAD_ARGUMENTS") {
        log_capture logs = {};
        temp_directory directory("engine_export_prebuilt_both");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        project loaded = engine_test::write_project(directory.path() / "project", "prebuilt_both");
        application app(scripted_desc(loaded, false));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = directory.path() / "out";
        settings.buildNativeModule = false;
        settings.copyRuntime = false;
        settings.bootstrapProject = directory.path() / "Boot.csproj";
        settings.prebuiltManagedDirectory = prebuilt;
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();

        CONJURE_CHECK_ERROR(ran, engine_error::BAD_ARGUMENTS);
        CHECK_FALSE(std::filesystem::exists(directory.path() / "out"));
    }

    TEST_CASE("export_pipeline - a prebuilt SDK inside the output is BAD_ARGUMENTS and nothing is written") {
        // An export into the editor's own folder would copy the SDK onto itself.
        log_capture logs = {};
        temp_directory directory("engine_export_prebuilt_inside");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        project loaded = engine_test::write_project(directory.path() / "project", "prebuilt_inside");
        std::filesystem::path outputDir = {};
        SUBCASE("the output is the editor's folder") {
            outputDir = directory.path() / "editor";
        }
        SUBCASE("the output is the prebuilt SDK itself") {
            outputDir = prebuilt;
        }
        const core::result<export_report> ran =
          export_prebuilt(loaded, scripting_settings{}, prebuilt, outputDir, directory.file("no_dotnet_here"), {});

        CONJURE_CHECK_ERROR(ran, engine_error::BAD_ARGUMENTS);
        CHECK(std::filesystem::is_directory(outputDir));
        CHECK_FALSE(std::filesystem::exists(outputDir / "project.json"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked"));
        CHECK(file_text(prebuilt / "Conjure.Managed.dll") == "Conjure.Managed.dll");
    }

    TEST_CASE("export_pipeline - publish_managed names the SDK it needs when no dotnet can build the game's scripts") {
        // Owner decision OWN-INSTALL: the .NET SDK is an optional download. A dotnet that cannot be started, or one
        // that answers --version with an error as a dotnet without an SDK does (conjure_process_child answers every
        // unknown mode with exit code 2), ends the step with the version global.json asks for and Microsoft's
        // download page. The prebuilt SDK was copied before, and nothing of it stays.
        log_capture logs = {};
        temp_directory directory("engine_export_prebuilt_no_sdk");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        project loaded = engine_test::write_project(directory.path() / "project", "prebuilt_no_sdk");
        CONJURE_REQUIRE_OK(directory.write_text("project/Game.csproj", "<Project />\n"));
        std::filesystem::path dotnet = directory.file("no_dotnet_here");
        std::string found = "could not be started";
        SUBCASE("a dotnet that cannot be started") {
            found = "could not be started";
        }
        SUBCASE("a dotnet without an SDK") {
            dotnet = std::filesystem::path(CONJURE_ENGINE_TEST_PROCESS_CHILD);
            found = "--version' exited with 2";
        }
        const std::filesystem::path outputDir = directory.path() / "out";
        const core::result<export_report> ran = export_prebuilt(
          loaded,
          scripting_settings{},
          prebuilt,
          outputDir,
          dotnet,
          directory.path() / "project" / "Game.csproj"
        );

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("publish_managed") != std::string::npos);
        CHECK(message.find(found) != std::string::npos);
        CHECK(message.find(std::string(required_dotnet_sdk_version())) != std::string::npos);
        CHECK(message.find(dotnet_sdk_download_page()) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir));
        // The game's scripts took the step as far as building: it made its staging directory before asking dotnet.
        CHECK(logged_paths(logs, STAGING_LINE).size() == 1);
    }

    TEST_CASE("export_pipeline - publish_managed gives a scripts project made before Conjure.Ui its reference, once") {
        // A Game.csproj that script.create wrote before Conjure.Ui existed references Conjure.Managed.dll alone, and a
        // script that names Color or catches an engine exception no longer compiles against it. Step 3 adds the
        // reference before it asks dotnet for its SDK, so the update is seen even where no dotnet answers; a project
        // that has it keeps its bytes.
        log_capture logs = {};
        temp_directory directory("engine_export_pre_ui_project");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        const project loaded = engine_test::write_project(directory.path() / "project", "pre_ui_project");
        const std::string old = file_text(repo_asset("legacy/pre_ui_scripts/Game.csproj"));
        REQUIRE(old.find("Include=\"Conjure.Managed\"") != std::string::npos);
        REQUIRE(old.find("Conjure.Ui") == std::string::npos);
        CONJURE_REQUIRE_OK(directory.write_text("project/Game.csproj", old));
        const std::filesystem::path scripts = directory.path() / "project" / "Game.csproj";
        const core::result<std::optional<std::string>> expected = game_project_with_ui_reference(old);
        CONJURE_REQUIRE_OK(expected);
        REQUIRE(expected.value().has_value());
        const std::filesystem::path dotnet = std::filesystem::path(CONJURE_ENGINE_TEST_PROCESS_CHILD);
        constexpr std::string_view GAINED = "gained the Conjure.Ui reference";

        const core::result<export_report> first =
          export_prebuilt(loaded, scripting_settings{}, prebuilt, directory.path() / "out", dotnet, scripts);
        CONJURE_CHECK_ERROR(first, engine_error::EXPORT_FAILED);
        CHECK(file_text(scripts) == *expected.value());
        CHECK(logs.contains(core::log_level::INFO, GAINED));

        const core::result<export_report> second =
          export_prebuilt(loaded, scripting_settings{}, prebuilt, directory.path() / "out", dotnet, scripts);
        CONJURE_CHECK_ERROR(second, engine_error::EXPORT_FAILED);
        CHECK(file_text(scripts) == *expected.value());
        usize gained = 0;
        for (const std::string &line : logs.messages(core::log_level::INFO)) {
            if (line.find(GAINED) != std::string::npos) {
                ++gained;
            }
        }
        CHECK(gained == 1);
    }

#if CONJURE_ENGINE_TEST_HAS_DOTNET
    TEST_CASE("regression - #281 the fixtures of the dotnet export cases are copied and written past MAX_PATH") {
        // The [dotnet][slow] cases lay out their fixture below the case's temp directory, which lies in the build
        // tree; from a deep checkout a copied file passed Windows' classic limit and the case failed in its setup,
        // before any export ran. A folder past PAST_MAX_PATH fails without the extended-length form wherever the
        // checkout lies. Elsewhere paths have no such limit and the case checks the copies all the same. It runs no
        // dotnet; it is compiled where the [dotnet] cases are because copy_from_source reads the source tree.
        temp_directory directory("engine_export_long");
        const std::filesystem::path deep = long_directory(directory, PAST_MAX_PATH);
        const std::filesystem::path managedCopy = deep / "engine" / "managed" / "Conjure.Managed";
        copy_from_source("managed/Conjure.Managed", managedCopy);
        copy_from_source("global.json", deep / "global.json");
        write_file(deep / "project" / "assets" / "data" / "notes.bytes", "gold:10");

        const std::filesystem::path source = std::filesystem::path(CONJURE_ENGINE_TEST_SOURCE_DIR);
        const std::filesystem::path managedSource = source / "managed" / "Conjure.Managed";
        usize copied = 0;
        for (const auto &entry : std::filesystem::recursive_directory_iterator(managedSource)) {
            if (!entry.is_regular_file()) {
                continue;
            }
            const std::filesystem::path relative = entry.path().lexically_relative(managedSource);
            CAPTURE(utf8(relative));
            CHECK(file_text(extended_length_path(managedCopy / relative)) == file_text(entry.path()));
            ++copied;
        }
        CHECK(copied > 0);
        CHECK(file_text(extended_length_path(deep / "global.json")) == file_text(source / "global.json"));
        CHECK(file_text(extended_length_path(deep / "project" / "assets" / "data" / "notes.bytes")) == "gold:10");

        // FU-PDB commits such a fixture (commit_everything), from a repository at the temp directory's root (a
        // process cannot start in a folder past MAX_PATH): git has to reach the files below it all the same. Without
        // core.longpaths Git for Windows' add only warns that it cannot open the deep folder and leaves it out, so
        // the commit is what fails: it finds nothing to commit.
        const std::string_view git = CONJURE_ENGINE_TEST_GIT;
        if (git.empty()) {
            MESSAGE("no git was found at configure time: committing a fixture past MAX_PATH is not checked");
            return;
        }
        run_git(directory.path(), {"init", "-q"});
        run_git(directory.path(), {"add", "-A"});
        run_git(directory.path(), {"commit", "-q", "-m", "long fixture"});
    }

    TEST_CASE(
      "regression - code sweep FU-PDB an export ships managed assemblies naming no folder of the machine, outside git "
      "and in a repository with a commit [dotnet][slow]" * doctest::timeout(3.0 * DOTNET_SUBCASE_SECONDS)
    ) {
        // The engine's managed projects, the game template and global.json are copied into a temp directory that
        // holds an empty git repository: source control gives a repository without a commit no source root, as it
        // gives none to a project outside git, and the case behaves the same whether the build tree lies in a
        // checkout or not. Step 3 then runs the real dotnet, and nothing it wrote may name the temp directory, the
        // checkout, the build tree or the system's temporary directory, where the intermediates are compiled
        // (follow-up FU-ARTIFACTS). In a repository with a commit source control gives the root, and the export's
        // source roots file must not add the project's directory: the SDK maps the repository to /_/, the path Source
        // Link's URLs start from, and a root of the project's would take the longer match. It adds the intermediate
        // directory, which lies outside the repository and gets a root of its own. The repository's remote is on
        // GitHub, so a .pdb of the CI build would carry a SourceLink map naming it unless the export turns Source Link
        // off (#279); check_no_machine_paths looks for both.
        log_capture logs = {};
        temp_directory directory("engine_export_managed_paths");
        bool exportDebugSymbols = false;
        bool inRepositoryWithCommit = false;
        SUBCASE("outside git, with debug symbols") {
            exportDebugSymbols = true;
        }
        SUBCASE("outside git, without debug symbols") {
            exportDebugSymbols = false;
        }
        SUBCASE("in a git repository with a commit, with debug symbols") {
            // The CodeView PDB path the check below reads exists only with debug symbols.
            exportDebugSymbols = true;
            inRepositoryWithCommit = true;
        }
        const std::filesystem::path bootstrap = stage_engine_managed(directory);
        const std::filesystem::path projectDir = directory.path() / "project";
        copy_from_source("managed/Conjure.Templates/Game", projectDir);
        const project loaded = engine_test::write_project(projectDir, "managed_paths");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        if (inRepositoryWithCommit) {
            const std::string_view git = CONJURE_ENGINE_TEST_GIT;
            if (git.empty()) {
                MESSAGE("no git was found at configure time: the mapping inside a repository with a commit, which "
                        "Source Link relies on, is not checked");
                return;
            }
            commit_everything(directory);
        }

        const std::filesystem::path outputDir = directory.path() / "out";
        const core::result<export_report> ran =
          export_managed(loaded, exportDebugSymbols, bootstrap, projectDir / "Game.csproj", outputDir, {});
        REQUIRE_MESSAGE(ran.has_value(), ran.get_error().to_string());
        CHECK(ran.value().managedPublished);

        const std::filesystem::path managed = outputDir / "managed";
        std::vector<std::filesystem::path> binaries = {};
        for (const std::string_view name : {"Conjure.Bootstrap", "Conjure.Managed", "Game"}) {
            CAPTURE(name);
            const std::filesystem::path assembly = managed / (std::string(name) + ".dll");
            const std::filesystem::path symbols = managed / (std::string(name) + ".pdb");
            REQUIRE(std::filesystem::is_regular_file(assembly));
            binaries.push_back(assembly);
            CHECK(std::filesystem::is_regular_file(symbols) == exportDebugSymbols);
            // Code sweep B3-DL1-EXPORT-XML: the publish copies the documentation file of every assembly the bootstrap
            // references; only IDEs read them.
            CHECK_FALSE(std::filesystem::exists(managed / (std::string(name) + ".xml")));
            if (exportDebugSymbols) {
                binaries.push_back(symbols);
            }
        }
        if (inRepositoryWithCommit) {
            // The .pdb lies in the scripts build's intermediates below the staging directory, outside the repository,
            // and its CodeView path in Game.dll is mapped against the intermediate directory: /_<n>/, where n counts
            // the roots before it (the repository's, then those the SDK adds for the NuGet package folders of the
            // machine).
            constexpr std::string_view PIVOT_PDB = "/release_export_framework_dependent/Game.pdb";
            const std::string codeView = string_ending_with(file_text(managed / "Game.dll"), PIVOT_PDB);
            CAPTURE(codeView);
            REQUIRE(codeView.size() > PIVOT_PDB.size() + 2);
            CHECK(codeView.starts_with("/_"));
            const std::string_view rootNumber =
              std::string_view(codeView).substr(2, codeView.size() - PIVOT_PDB.size() - 2);
            const auto isDigit = [](char character) {
                return character >= '0' && character <= '9';
            };
            CHECK(std::all_of(rootNumber.begin(), rootNumber.end(), isDigit));
        }
        check_no_machine_paths(binaries, machine_roots(directory));
    }

    TEST_CASE(
      "regression - code sweep FU-MANAGEDDIR an export builds the scripts project the editor's script.create writes "
      "[dotnet][slow]" * doctest::timeout(3.0 * DOTNET_SUBCASE_SECONDS)
    ) {
        // script.create writes Game.csproj from managed/Conjure.Templates/Game/Game.csproj and the script from
        // managed/Conjure.Templates/Scripts/Behaviour.cs.template, which the editor embeds at build time (code sweep
        // B3-DL3-SCRIPT-TEMPLATE-A and -B); the case reads both files, so it builds what the editor writes today.
        // The project file references Conjure.Managed.dll through ConjureManagedDir and stops the build without it,
        // which every export of such a project did.
        log_capture logs = {};
        std::u8string projectFolder = u8"project";
        std::u8string outputFolder = u8"out";
        bool leftovers = false;
        SUBCASE("a project only script.create has touched") {}
        SUBCASE("a project whose bin/ and obj/ hold what a script.compile left") {
            leftovers = true;
        }
        SUBCASE("a project and an output folder whose names hold spaces, separators, a '%' and a non-ASCII letter") {
            // Every path the export hands to MSBuild (-o, --artifacts-path, ConjureManagedDir and the project
            // directory the source roots file reads) reaches the real dotnet: one escaped too little splits a
            // property (MSB1006 on the comma), one escaped twice lands the assemblies in a folder named "out%2C ...".
            projectFolder = u8"projekt ä";
            outputFolder = u8"out, 1;%ä";
        }
        temp_directory directory("engine_export_editor_scripts");
        const std::filesystem::path bootstrap = stage_engine_managed(directory);
        const std::filesystem::path templates =
          std::filesystem::path(CONJURE_ENGINE_TEST_SOURCE_DIR) / "managed" / "Conjure.Templates";
        const std::string csproj = file_text(templates / "Game" / "Game.csproj");
        const std::string behaviour = file_text(templates / "Scripts" / "Behaviour.cs.template");
        REQUIRE(csproj.find("<Project Sdk=\"Microsoft.NET.Sdk\">") == 0);
        REQUIRE(behaviour.find("namespace {NAMESPACE};") != std::string::npos);
        REQUIRE(behaviour.find("public sealed class {NAME} : ScriptBehaviour") != std::string::npos);
        // What script.create writes for {"name": "Mover"}: the Behaviour template, in its default namespace Game.
        const std::string mover = core::str::replace_all(
          core::str::replace_all(behaviour, "{NAMESPACE}", "Game"),
          "{NAME}",
          "Mover"
        );
        const std::filesystem::path projectDir = directory.path() / projectFolder;
        write_file(projectDir / "Game.csproj", csproj);
        write_file(projectDir / "assets" / "scripts" / "Mover.cs", mover);
        if (leftovers) {
            // The project file compiles every .cs in the assets except those below a bin/ or obj/ folder, where a build
            // that isn't the editor's writes: none of this may reach the compiler. The export compiles in its
            // artifacts directory instead.
            const std::filesystem::path scripts = projectDir / "assets" / "scripts";
            write_file(scripts / "obj" / "Debug" / "Game.AssemblyInfo.cs", "not C#");
            write_file(scripts / "bin" / "Debug" / "Stale.cs", "not C#");
        }

        const project loaded = engine_test::write_project(projectDir, "editor_scripts");
        write_file(projectDir / "assets" / "data" / "notes.bytes", "x");
        const std::filesystem::path outputDir = directory.path() / outputFolder;
        const core::result<export_report> ran =
          export_managed(loaded, false, bootstrap, projectDir / "Game.csproj", outputDir, {});
        REQUIRE_MESSAGE(ran.has_value(), ran.get_error().to_string());
        CHECK(ran.value().managedPublished);

        // The scripts compiled against the Conjure.Managed the publish wrote beside them.
        const std::filesystem::path managed = outputDir / "managed";
        REQUIRE(std::filesystem::is_regular_file(managed / "Conjure.Managed.dll"));
        REQUIRE(std::filesystem::is_regular_file(managed / "Game.dll"));
        const std::string game = file_text(managed / "Game.dll");
        CHECK(game.find("Mover") != std::string::npos);
        CHECK(game.find("Conjure.Managed") != std::string::npos);
    }

    TEST_CASE("export_pipeline - an export finds the scripts in the assets itself, writes a missing Game.csproj and "
      "names what it leaves out [dotnet][slow]" * doctest::timeout(DOTNET_SUBCASE_SECONDS)) {
        log_capture logs = {};
        temp_directory directory("engine_export_scripts_in_assets");
        const std::filesystem::path bootstrap = stage_engine_managed(directory);
        const std::filesystem::path projectDir = directory.path() / "project";
        const project loaded = engine_test::write_project(projectDir, "scripts_in_assets");
        write_file(projectDir / "assets" / "enemies" / "Slime.cs", "namespace Game; public class Slime { }\n");
        write_file(projectDir / "assets" / "enemies" / "obj" / "Stale.cs", "not C#");
        write_file(projectDir / "Loose.cs", "not C#");
        const std::filesystem::path outputDir = directory.path() / "out";
        const core::result<export_report> ran = export_managed(loaded, false, bootstrap, {}, outputDir, {});
        REQUIRE_MESSAGE(ran.has_value(), ran.get_error().to_string());
        CHECK(file_text(projectDir / "Game.csproj") == game_project_text("assets"));
        CHECK(std::ranges::count(ran.value().notes, std::string("wrote the missing Game.csproj")) == 1);
        const std::string game = file_text(outputDir / "managed" / "Game.dll");
        CHECK(game.find("Slime") != std::string::npos);
        CHECK(count_warnings(ran.value(), "Loose.cs is outside assets, so it isn't compiled.") == 1);
        CHECK(count_warnings(ran.value(), "Not in the game: assets://enemies/obj/Stale.cs (") == 1);
    }

    TEST_CASE("export_pipeline - scripts left in the old scripts folder refuse the export before it writes anything") {
        // No build compiles them there: the game would miss them without a word.
        log_capture logs = {};
        temp_directory directory("engine_export_old_scripts");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        const std::filesystem::path projectDir = directory.path() / "project";
        const project loaded = engine_test::write_project(projectDir, "old_scripts");
        write_file(projectDir / "scripts" / "Swing.cs", "class Swing { }");
        std::string expected = "1 script is outside assets and would be missing from the game: scripts/Swing.cs. Open "
                               "the project in the editor and move it, or run project.move_scripts.";
        SUBCASE("one") {}
        SUBCASE("several, beside scripts in the assets") {
            write_file(projectDir / "scripts" / "enemies" / "Slime.cs", "class Slime { }");
            write_file(projectDir / "scripts" / "obj" / "Made.cs", "class Made { }");
            write_file(projectDir / "assets" / "scripts" / "Mover.cs", "class Mover { }");
            expected = "2 scripts are outside assets and would be missing from the game: scripts/Swing.cs, "
                       "scripts/enemies/Slime.cs. Open the project in the editor and move them, or run "
                       "project.move_scripts.";
        }
        const std::filesystem::path outputDir = directory.path() / "out";
        const core::result<export_report> ran = export_prebuilt(
          loaded,
          scripting_settings{},
          prebuilt,
          outputDir,
          directory.file("no_dotnet_here"),
          {}
        );
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        CAPTURE(ran.get_error().message());
        CHECK(ran.get_error().message().find(expected) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir));
        CHECK_FALSE(std::filesystem::exists(projectDir / "Game.csproj"));
    }

    TEST_CASE("export_pipeline - scripts the Assets panel can't list refuse the export before it writes anything") {
        log_capture logs = {};
        temp_directory directory("engine_export_script_places");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        const std::filesystem::path projectDir = directory.path() / "project";
        const project loaded = engine_test::write_project(projectDir, "script_places");
        std::string expected = "";
        SUBCASE("a linked folder alone") {
            write_file(directory.path() / "shared" / "Tool.cs", "class Tool { }");
            const std::string failure = link_folder(directory.path() / "shared", projectDir / "assets" / "tools");
            REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
            expected = "assets/tools is a link to another folder. Scripts in it don't compile. Put the files "
                       "themselves into assets/.";
        }
        SUBCASE("a folder with # in its name") {
            write_file(projectDir / "assets" / "scripts" / "Mover.cs", "class Mover { }");
            write_file(projectDir / "assets" / "C#" / "Player.cs", "class Player { }");
            expected = "assets/C#/Player.cs has a name the project can't use: # isn't allowed. Rename the folder C#.";
        }
        const std::filesystem::path outputDir = directory.path() / "out";
        const core::result<export_report> ran = export_prebuilt(
          loaded,
          scripting_settings{},
          prebuilt,
          outputDir,
          directory.file("no_dotnet_here"),
          {}
        );
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        CAPTURE(ran.get_error().message());
        CHECK(ran.get_error().message().find(expected) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir));
        CHECK_FALSE(std::filesystem::exists(projectDir / "Game.csproj"));
    }

    TEST_CASE("export_pipeline - an old scripts folder that is a link to the scripts in the assets holds none") {
        log_capture logs = {};
        temp_directory directory("engine_export_scripts_linked_back");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        const std::filesystem::path projectDir = directory.path() / "project";
        const project loaded = engine_test::write_project(projectDir, "scripts_linked_back");
        write_file(projectDir / "assets" / "scripts" / "Mover.cs", "class Mover { }");
        const std::string failure = link_folder(projectDir / "assets" / "scripts", projectDir / "scripts");
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        const core::result<export_report> ran = export_prebuilt(
          loaded,
          scripting_settings{},
          prebuilt,
          directory.path() / "out",
          directory.file("no_dotnet_here"),
          {}
        );
        // It comes as far as the dotnet that isn't there.
        REQUIRE_FALSE(ran.has_value());
        CAPTURE(ran.get_error().message());
        CHECK(ran.get_error().message().find("outside assets") == std::string::npos);
        CHECK(ran.get_error().message().find(dotnet_sdk_download_page()) != std::string::npos);
    }

    TEST_CASE("export_pipeline - an export whose scripts are all of a kind no build takes says so") {
        log_capture logs = {};
        temp_directory directory("engine_export_scripts_no_build_takes");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        const std::filesystem::path projectDir = directory.path() / "project";
        const project loaded = engine_test::write_project(projectDir, "scripts_no_build_takes");
        std::string expected = "";
        bool isBuilt = false;
        SUBCASE("in a folder named obj") {
            write_file(projectDir / "assets" / "scripts" / "obj" / "Made.cs", "class Made { }");
            expected = "Not in the game: assets://scripts/obj/Made.cs (in a folder named bin or obj";
        }
        SUBCASE("an ending that is not in lower case, which Windows takes") {
            write_file(projectDir / "assets" / "scripts" / "Swing.CS", "class Swing { }");
            expected = "Not in the game: assets://scripts/Swing.CS (the ending is not .cs in lower case).";
            isBuilt = CONJURE_PLATFORM_WINDOWS == 1;
        }
        const core::result<export_report> ran = export_prebuilt(
          loaded,
          scripting_settings{},
          prebuilt,
          directory.path() / "out",
          directory.file("no_dotnet_here"),
          {}
        );
        if (isBuilt) {
            REQUIRE_FALSE(ran.has_value());
            CAPTURE(ran.get_error().message());
            CHECK(ran.get_error().message().find(dotnet_sdk_download_page()) != std::string::npos);
            return;
        }
        CONJURE_REQUIRE_OK(ran);
        CHECK(count_warnings(ran.value(), expected) == 1);
        CHECK_FALSE(std::filesystem::exists(projectDir / "Game.csproj"));
    }

    TEST_CASE("export_pipeline - a compiled file that no record can be made for refuses the export [dotnet][slow]" *
      doctest::timeout(DOTNET_SUBCASE_SECONDS)) {
        log_capture logs = {};
        temp_directory directory("engine_export_unlisted_script");
        const std::filesystem::path bootstrap = stage_engine_managed(directory);
        const std::filesystem::path projectDir = directory.path() / "project";
        const project loaded = engine_test::write_project(projectDir, "unlisted_script");
        write_file(projectDir / "assets" / "scripts" / "Mover.cs", "namespace Game; public class Mover { }\n");
        write_file(projectDir / "assets" / "scripts" / "obj" / "Kept.cs", "namespace Game; public class Kept { }\n");
        std::string compiled = "assets/scripts/obj/Kept.cs";
        bool isListed = true;
        SUBCASE("a listed one that only this Game.csproj takes") {}
        SUBCASE("one in a folder the Assets panel leaves out") {
            write_file(projectDir / "assets" / ".conjure" / "obj" / "Made.cs", "namespace Game; public class Made { }");
            compiled = "assets/.conjure/obj/Made.cs";
            isListed = false;
        }
        const std::string text = core::str::replace_all(
          game_project_text("assets"),
          "</Project>",
          std::format("  <ItemGroup>\n    <Compile Include=\"{}\" />\n  </ItemGroup>\n</Project>", compiled)
        );
        REQUIRE(text.find(compiled) != std::string::npos);
        write_file(projectDir / "Game.csproj", text);
        const core::result<export_report> ran =
          export_managed(loaded, false, bootstrap, {}, directory.path() / "out", {});
        if (isListed) {
            REQUIRE_MESSAGE(ran.has_value(), ran.get_error().to_string());
            CHECK(count_warnings(ran.value(), "Not in the game") == 0);
            return;
        }
        REQUIRE_FALSE(ran.has_value());
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        CAPTURE(ran.get_error().message());
        CHECK(ran.get_error().message().find(
          "the build compiled files that the project's assets don't list: assets://.conjure/obj/Made.cs"
        ) != std::string::npos);
    }

    TEST_CASE("export_pipeline - a game package ships beside the scripts despite an explicit false [dotnet][slow]" *
      doctest::timeout(DOTNET_SUBCASE_SECONDS + 180.0)) {
        log_capture logs = {};
        temp_directory directory("engine_export_game_package");
        const auto bootstrap = stage_engine_managed(directory);
        const auto root = directory.path() / "project";
        const project loaded = engine_test::write_project(root, "package");
        const auto original = testing::game_with_package(
          root, game_project_text("assets"), true, CONJURE_ENGINE_TEST_DOTNET, write_file
        );
        const auto output = directory.path() / "out";
        const auto ran = export_managed(loaded, false, bootstrap, root / "Game.csproj", output, {});
        REQUIRE_MESSAGE(ran.has_value(), ran.get_error().to_string());
        CHECK(file_text(root / "Game.csproj") == original);
        CHECK(std::filesystem::is_regular_file(output / "managed" / "Game.dll"));
        CHECK(std::filesystem::is_regular_file(output / "managed" / "Conjure.Tests.Bell.dll"));
    }

    TEST_CASE(
      "export_pipeline - an export builds the scripts of a project made before Conjure.Ui [dotnet][slow]" *
      doctest::timeout(DOTNET_SUBCASE_SECONDS)
    ) {
        // tests/assets/legacy/pre_ui_scripts holds the Game.csproj script.create wrote before Conjure.Ui
        // existed (Conjure.Managed.dll alone) and a script that holds a Color, draws through Diagnostics.Draw and
        // catches EntityNotAliveException: the compile needs Conjure.Ui, which step 3 adds to the project first.
        log_capture logs = {};
        temp_directory directory("engine_export_pre_ui_scripts");
        const std::filesystem::path bootstrap = stage_engine_managed(directory);
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path legacy =
          std::filesystem::path(CONJURE_ENGINE_TEST_SOURCE_DIR) / "tests" / "assets" / "legacy" / "pre_ui_scripts";
        const std::filesystem::path scripts = projectDir / "Game.csproj";
        // The project file as it is once the scripts lie in the assets.
        write_file(scripts, core::str::replace_all(
          file_text(legacy / "Game.csproj"),
          "Include=\"**/*.cs\" Exclude=\"bin/**;obj/**\"",
          "Include=\"assets/**/*.cs\" Exclude=\"assets/**/bin/**;assets/**/obj/**\""
        ));
        REQUIRE(file_text(scripts).find("Include=\"assets/**/*.cs\"") != std::string::npos);
        write_file(projectDir / "assets" / "scripts" / "PreUiProbe.cs", file_text(legacy / "PreUiProbe.cs"));
        REQUIRE(file_text(scripts).find("Conjure.Ui") == std::string::npos);
        const project loaded = engine_test::write_project(projectDir, "pre_ui_scripts");
        write_file(projectDir / "assets" / "data" / "notes.bytes", "x");

        const std::filesystem::path outputDir = directory.path() / "out";
        const core::result<export_report> ran = export_managed(loaded, false, bootstrap, scripts, outputDir, {});
        REQUIRE_MESSAGE(ran.has_value(), ran.get_error().to_string());
        CHECK(ran.value().managedPublished);
        const std::vector<std::string> &notes = ran.value().notes;
        CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string &note) {
            return note.find("gained the Conjure.Ui reference") != std::string::npos;
        }));
        CHECK(file_text(scripts).find("<Reference Include=\"Conjure.Ui\">") != std::string::npos);
        const std::filesystem::path managed = outputDir / "managed";
        REQUIRE(std::filesystem::is_regular_file(managed / "Conjure.Ui.dll"));
        REQUIRE(std::filesystem::is_regular_file(managed / "Game.dll"));
        CHECK(file_text(managed / "Game.dll").find("PreUiProbe") != std::string::npos);
    }

    TEST_CASE(
      "regression - code sweep FU-ARTIFACTS an export leaves nothing in the engine's build/managed_artifacts or the "
      "game's folder [dotnet][slow]" * doctest::timeout(2.0 * DOTNET_SUBCASE_SECONDS)
    ) {
        // The publish passed no artifacts path, so an export from a build tree compiled the bootstrap and
        // Conjure.Managed into build/managed_artifacts beside the engine's managed/ folder (the default of
        // managed/Directory.Build.props), and the scripts build into the game's own folder. The staged copy of the
        // engine below keeps that layout: its default is <temp>/engine/build/managed_artifacts.
        log_capture logs = {};
        temp_directory directory("engine_export_artifacts");
        std::filesystem::path artifactsDirectory = {};
        SUBCASE("none named: a folder of the staging directory, removed when the step ends") {}
        SUBCASE("a folder the caller names, which the export keeps") {
            artifactsDirectory = directory.path() / "export artifacts";
        }
        const std::filesystem::path bootstrap = stage_engine_managed(directory);
        const std::filesystem::path projectDir = directory.path() / "project";
        copy_from_source("managed/Conjure.Templates/Game", projectDir);
        const project loaded = engine_test::write_project(projectDir, "artifacts");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));

        const std::filesystem::path outputDir = directory.path() / "out";
        const core::result<export_report> ran = export_managed(
          loaded,
          true,
          bootstrap,
          projectDir / "Game.csproj",
          outputDir,
          artifactsDirectory
        );
        REQUIRE_MESSAGE(ran.has_value(), ran.get_error().to_string());
        CHECK(ran.value().managedPublished);

        const std::filesystem::path managed = outputDir / "managed";
        std::vector<std::filesystem::path> binaries = {};
        for (const std::string_view name : {"Conjure.Bootstrap", "Conjure.Managed", "Game"}) {
            CAPTURE(name);
            for (const std::string_view extension : {".dll", ".pdb"}) {
                CAPTURE(extension);
                const std::filesystem::path binary = managed / (std::string(name) + std::string(extension));
                CHECK(std::filesystem::is_regular_file(binary));
                binaries.push_back(binary);
            }
            // Code sweep B3-DL1-EXPORT-XML: the debug symbols ship, the IDE documentation does not.
            CHECK_FALSE(std::filesystem::exists(managed / (std::string(name) + ".xml")));
        }
        std::error_code error = {};
        CHECK_FALSE(std::filesystem::exists(directory.path() / "engine" / "build" / "managed_artifacts", error));
        for (const std::string_view folder : {"obj", "bin", ".conjure/scripts/obj", ".conjure/scripts/bin"}) {
            CAPTURE(folder);
            CHECK_FALSE(std::filesystem::exists(projectDir / std::filesystem::path(folder), error));
        }
        // -o receives the assemblies only.
        CHECK_FALSE(std::filesystem::exists(managed / "obj", error));
        CHECK_FALSE(std::filesystem::exists(managed / "bin", error));

        const std::vector<std::filesystem::path> staged = logged_paths(logs, STAGING_LINE);
        const std::vector<std::filesystem::path> artifacts = logged_paths(logs, ARTIFACTS_LINE);
        REQUIRE(staged.size() == 1);
        REQUIRE(artifacts.size() == 1);
        CAPTURE(artifacts.front().string());
        CHECK_FALSE(std::filesystem::exists(staged.front(), error));
        if (artifactsDirectory.empty()) {
            CHECK(artifacts.front().parent_path() == staged.front());
        } else {
            // Each project compiled into the export's own pivot of the folder, which stays.
            CHECK(artifacts.front().generic_u8string() == artifactsDirectory.generic_u8string());
            for (const std::string_view name : {"Conjure.Bootstrap", "Conjure.Managed", "Game"}) {
                CAPTURE(name);
                const std::filesystem::path pivot =
                  artifactsDirectory / "obj" / std::filesystem::path(name) / "release_export_framework_dependent";
                CHECK(std::filesystem::is_directory(pivot, error));
            }
        }
        check_no_machine_paths(binaries, machine_roots(directory));
    }
#endif

#if CONJURE_PLATFORM_WINDOWS || CONJURE_PLATFORM_LINUX
    TEST_CASE("export_pipeline - missing game picture still ships a window icon and the intact unknown player") {
        log_capture logs = {};
        temp_directory directory("engine_export_game_icon");
        project game = engine_test::write_project(directory.path() / "project", "Light");
        game.description().icon = "assets://lost.png";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        CONJURE_REQUIRE_OK(directory.write_text("dist/" + runtime_name(), "unknown"));
        const auto output = directory.path() / "out";
        const auto ran = export_from_distribution(game, output, directory.path() / "dist", true);
        CONJURE_REQUIRE_OK(ran);
        CHECK(count_warnings(*ran, "assets://lost.png") == 1);
        CHECK(file_text(output / game_program("Light")) == "unknown");
        if constexpr (CONJURE_PLATFORM_WINDOWS != 0) {
            CHECK(count_warnings(*ran, "Light.exe': couldn't check") == 1);
        }
        CHECK(file_text(output / "project.json").find("lost.png") == std::string::npos);
        const auto &copied = ran->copiedFiles;
        CHECK(std::find(copied.begin(), copied.end(), "cooked/icons/256.png") != copied.end());
        const auto icons = game_icon::load(output);
        CONJURE_REQUIRE_OK(icons);
        REQUIRE(icons->size() == 9);
        CHECK(icons->back().pixel(128, 225).a == 255);
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/icons/16.png", "damaged"));
        CHECK_FALSE(game_icon::load(output).has_value());
        platform::null_backend window(platform::window_desc{});
        game_icon::apply(window, output);
        REQUIRE(window.icons().size() == 9);
        CHECK(window.icons().back().pixel(128, 225).a == 255);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("export_pipeline - a new export replaces the whole window icon from the chosen file") {
        log_capture logs = {};
        temp_directory directory("engine_export_game_custom");
        project game = engine_test::write_project(directory.path() / "project", "Player");
        game.description().icon = "assets://logo.png";
        write_distribution(directory);
        const auto output = directory.path() / "out";
        core::image square(256, 256);
        for (const u8 red : {u8{40}, u8{150}}) {
            const core::rgba8 colour = {red, 0, 255, 255};
            square.fill(colour);
            CONJURE_REQUIRE_OK(square.save_png(game.assets_directory() / "logo.png"));
            const auto ran = export_from_distribution(game, output, directory.path() / "dist", true);
            CONJURE_REQUIRE_OK(ran);
            platform::null_backend window(platform::window_desc{});
            game_icon::apply(window, output);
            const auto icons = window.icons();
            REQUIRE(icons.size() == 9);
            for (const auto &image : icons) {
                CHECK(image.pixel(0, 0) == colour);
            }
        }
    }
#endif
#endif

#if CONJURE_PLATFORM_LINUX
    TEST_CASE("export_pipeline - Linux launcher and install directions use a matching portable alias") {
        log_capture logs = {};
        temp_directory directory("engine_export_game_launcher");
        project game = engine_test::write_project(directory.path() / "project", "Player");
        game.description().name = "Star\\Light\nExec=other";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        const auto output = directory.path() / "out";
        const auto ran = export_from_distribution(game, output, directory.path() / "dist", true);
        CONJURE_REQUIRE_OK(ran);
        const auto id = game_icon::launcher_id(game.game_name());
        CHECK(id.starts_with("conjure-game-"));
        const auto folder = output / "cooked/icons";
        const auto launcher = file_text(folder / (id + ".desktop"));
        CHECK(launcher.starts_with("[Desktop Entry]\nType=Application\n"));
        CHECK(launcher.find("Name=Star\\\\Light\\nExec=other\n") != std::string::npos);
        CHECK(launcher.find("\nExec=other") == std::string::npos);
        CHECK(launcher.find("\nExec=" + id + "\n") != std::string::npos);
        CHECK(launcher.find("\nIcon=" + id + "\n") != std::string::npos);
        CHECK(launcher.find("\nStartupWMClass=" + id + "\n") != std::string::npos);
        CHECK(launcher.find(directory.path().string()) == std::string::npos);
        const auto install = file_text(folder / "INSTALL.txt");
        CHECK(install.find(id) != std::string::npos);
        CHECK(install.find("hicolor") != std::string::npos);
        CHECK(install.find("icons/hicolor/NxN/apps/" + id + ".png") != std::string::npos);
        CHECK(install.find(directory.path().string()) == std::string::npos);
    }
#endif

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("export_pipeline - a certificate directory keeps the complete player and names the signed program") {
        log_capture logs = {};
        temp_directory directory("engine_export_game_signed");
        const project game = engine_test::write_project(directory.path() / "project", "Signed");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        auto player = file_text(CONJURE_EXPORT_TOOL_STUB_PATH);
        // PE certificate table stand-in. Presence alone vetoes an edit, irrespective of whether the signature
        // could be validated on this machine. Use the two PE layouts' actual data-directory offsets.
        const auto word = [&player](usize at) {
            return static_cast<usize>(static_cast<u8>(player.at(at))) |
              (static_cast<usize>(static_cast<u8>(player.at(at + 1))) << 8);
        };
        const usize optional = word(60) + (word(62) << 16) + 24;
        const usize certificate = optional + (word(optional) == 0x20b ? 112u : 96u) + 4 * 8;
        REQUIRE(certificate + 8 <= player.size());
        for (usize i = 0; i < 4; ++i) {
            player[certificate + i] = static_cast<char>((player.size() >> (8 * i)) & 255);
        }
        player[certificate + 4] = 8;
        player.append(8, '\0');
        CONJURE_REQUIRE_OK(directory.write_text("dist/" + runtime_name(), player));
        const auto output = directory.path() / "out";
        const auto ran = export_from_distribution(game, output, directory.path() / "dist", true);
        CONJURE_REQUIRE_OK(ran);
        CHECK(count_warnings(*ran, "Signed.exe': the program is signed") == 1);
        CHECK(file_text(output / "Signed.exe") == player);
        CHECK(file_text(directory.path() / "dist" / runtime_name()) == player);
        CONJURE_REQUIRE_OK(game_icon::load(output));
    }

    TEST_CASE("export_pipeline - the resource edit precedes the receipt and startup and survives safe replacement") {
        log_capture logs = {};
        temp_directory directory("engine_export_game_resources");
        const project game = engine_test::write_project(directory.path() / "project", "Flight");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        const auto original = file_text(CONJURE_EXPORT_TOOL_STUB_PATH);
        REQUIRE_FALSE(original.empty());
        CONJURE_REQUIRE_OK(directory.write_text("dist/" + runtime_name(), original));
        const auto output = directory.path() / "out";
        application app(project_desc(game, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = output;
        settings.distributionDirectory = directory.path() / "dist";
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = true;
        settings.copyShaders = false;
        auto review = std::make_shared<export_review>();
        settings.review = review;
        settings.checkStartup = true;
        auto begun = pipeline.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        auto &run = *begun.value();
        while (!run.finished() && !review->failure) {
            run.advance(export_wait::POLL);
        }
        // The tool stub launches and exits zero without producing the player's report. Reaching this particular
        // refusal proves startup saw the edited binary with the matching identity.
        REQUIRE(review->failure.has_value());
        REQUIRE(review->failure->cause == "The game quit without confirming 60 startup frames.");
        const auto stage = output / ".conjure_export/new";
        const auto edited = file_text(stage / "Flight.exe");
        REQUIRE_FALSE(edited.empty());
        REQUIRE(edited != original);
        const auto identity = core::runtime_loading::file_identity(stage / "Flight.exe");
        CONJURE_REQUIRE_OK(identity);
        CHECK(file_text(stage / "cooked/program.json").find(*identity) != std::string::npos);
        review->keep = true;
        while (!run.finished()) {
            run.advance(export_wait::POLL);
        }
        CONJURE_REQUIRE_OK(run.take_result());
        app.shutdown();
        CHECK(file_text(output / "Flight.exe") == edited);
        CHECK(file_text(directory.path() / "dist" / runtime_name()) == original);
        CONJURE_REQUIRE_OK(export_from_distribution(game, output, directory.path() / "dist", true));
        CONJURE_REQUIRE_OK(directory.write_text("out/Flight.exe", "replacement"));
        CHECK_FALSE(export_from_distribution(game, output, directory.path() / "dist", true).has_value());
        CHECK(file_text(output / "Flight.exe") == "replacement");
    }
#endif

    TEST_CASE("export_pipeline - Unicode program names survive export, case changes, and a second rename") {
        log_capture logs = {};
        temp_directory directory("engine_export_game_name");
        project game = engine_test::write_project(directory.path() / "project", "First");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        CONJURE_REQUIRE_OK(directory.write_text("dist/" + runtime_name(), "program"));
        const auto output = directory.path() / "out";
        const auto distribution = directory.path() / "dist";
        std::filesystem::path previous = {};
        for (const std::string_view name : {"Café?Run", "Café*Run", "Café*run", "Last"}) {
            CAPTURE(name);
            game.description().name = name;
            const std::string_view safe = name == "Last" ? "Last" : (name == "Café*run" ? "Café run" : "Café Run");
            const std::string leaf = game_program(safe);
            const std::filesystem::path program = std::u8string(leaf.begin(), leaf.end());
            const auto exported = export_from_distribution(game, output, distribution, true);
            CONJURE_REQUIRE_OK(exported);
            const auto &copied = exported.value().copiedFiles;
            CHECK(std::find(copied.begin(), copied.end(), leaf) != copied.end());
            CHECK(exported.value().runtimeFile == leaf);
            CHECK(file_text(output / program) == "program");
            CHECK_FALSE(std::filesystem::exists(output / runtime_name()));
            usize found = 0;
            for (const auto &entry : std::filesystem::directory_iterator(output)) {
                const auto file = entry.path().filename();
                if (file == program) {
                    ++found;
                } else if (!previous.empty()) {
                    CHECK(file != previous);
                }
            }
            CHECK(found == 1);
            previous = program;
        }
        CONJURE_REQUIRE_OK(export_content(game, output));
        CHECK_FALSE(std::filesystem::exists(output / previous));
    }

    TEST_CASE("export_pipeline - a program name never proves ownership on re-export") {
        log_capture logs = {};
        temp_directory directory("engine_export_game_receipt");
        project game = engine_test::write_project(directory.path() / "project", "A?B");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        CONJURE_REQUIRE_OK(directory.write_text("dist/" + runtime_name(), "program"));
        const auto output = directory.path() / "out";
        const auto distribution = directory.path() / "dist";
        const std::string old = game_program("A B");
        const std::string next = game_program("Next");
        CONJURE_REQUIRE_OK(export_from_distribution(game, output, distribution, true));
        const std::string before = file_text(output / "project.json");
        game.description().name = "Next";
        bool expectOriginalProject = true;
        SUBCASE("a different display name with the same leaf cannot overwrite another file") {
            game.description().name = "A*B";
            CONJURE_REQUIRE_OK(directory.write_text("out/" + old, "mine"));
            CHECK_FALSE(export_from_distribution(game, output, distribution, true).has_value());
            CHECK(file_text(output / old) == "mine");
        }
        SUBCASE("even content alone cannot remove a changed program") {
            CONJURE_REQUIRE_OK(directory.write_text("out/" + old, "changed"));
            CHECK_FALSE(export_content(game, output).has_value());
            CHECK(file_text(output / old) == "changed");
        }
        SUBCASE("an occupied new name") {
            CONJURE_REQUIRE_OK(directory.write_text("out/" + next, "mine"));
            CHECK_FALSE(export_from_distribution(game, output, distribution, true).has_value());
            CHECK(file_text(output / next) == "mine");
            CHECK(file_text(output / old) == "program");
        }
        SUBCASE("losing the receipt is not permission to leave the old program behind") {
            REQUIRE(std::filesystem::remove(output / "cooked/program.json"));
            CHECK_FALSE(export_from_distribution(game, output, distribution, true).has_value());
            CHECK(file_text(output / old) == "program");
        }
        SUBCASE("an orphan receipt protects the folder even when the project file was moved") {
            std::filesystem::rename(output / "project.json", output / "moved");
            CHECK_FALSE(export_from_distribution(game, output, distribution, true).has_value());
            CHECK_FALSE(std::filesystem::exists(output / "project.json"));
            CHECK(file_text(output / old) == "program");
            expectOriginalProject = false;
        }
        SUBCASE("a receipt cannot redirect removal") {
            CONJURE_REQUIRE_OK(directory.write_text("out/keep", "program"));
            auto receipt = core::json::document::parse_file(output / "cooked/program.json");
            CONJURE_REQUIRE_OK(receipt);
            receipt.value().set("file", "keep");
            CONJURE_REQUIRE_OK(receipt.value().write_file(output / "cooked/program.json", true));
            CHECK_FALSE(export_from_distribution(game, output, distribution, true).has_value());
            CHECK(file_text(output / "keep") == "program");
            CHECK(file_text(output / old) == "program");
        }
        SUBCASE("a moved program belongs to the person who moved it") {
            std::filesystem::rename(output / old, output / "moved");
            CONJURE_REQUIRE_OK(export_from_distribution(game, output, distribution, true));
            CHECK(file_text(output / "moved") == "program");
            CHECK(file_text(output / next) == "program");
            expectOriginalProject = false;
        }
        SUBCASE("a missing program may be exported again") {
            REQUIRE(std::filesystem::remove(output / old));
            CONJURE_REQUIRE_OK(export_from_distribution(game, output, distribution, true));
            CHECK(file_text(output / next) == "program");
            expectOriginalProject = false;
        }
        SUBCASE("a link under the earlier name is never followed") {
            REQUIRE(std::filesystem::remove(output / old));
            CONJURE_REQUIRE_OK(directory.write_text("linked/keep", "mine"));
            const auto error = link_folder(directory.file("linked"), output / old);
            REQUIRE_MESSAGE(error.empty(), error);
            CHECK_FALSE(export_from_distribution(game, output, distribution, true).has_value());
            CHECK(file_text(directory.file("linked/keep")) == "mine");
        }
        if (expectOriginalProject) {
            CHECK(file_text(output / "project.json") == before);
        }
    }

    TEST_CASE("export_pipeline - the fixed player name belongs only to a legacy export") {
        log_capture logs = {};
        temp_directory directory("engine_export_legacy_player");
        project game = engine_test::write_project(directory.path() / "project", "Next");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        const auto output = directory.path() / "out";
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", R"({"name":"First","cooked":true})"));
        CONJURE_REQUIRE_OK(directory.write_text("out/" + runtime_name(), "legacy"));
        CONJURE_REQUIRE_OK(export_from_distribution(game, output, directory.path() / "dist", true));
        CHECK_FALSE(std::filesystem::exists(output / runtime_name()));
        CONJURE_REQUIRE_OK(directory.write_text("out/" + runtime_name(), "mine"));
        CONJURE_REQUIRE_OK(export_content(game, output));
        CHECK(file_text(output / runtime_name()) == "mine");
        CHECK_FALSE(std::filesystem::exists(output / game_program("Next")));
    }

    TEST_CASE("export_pipeline - a first export refuses a program already in the folder") {
        log_capture logs = {};
        temp_directory directory("engine_export_occupied_program");
        const project game = engine_test::write_project(directory.path() / "project", "A/B");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        const auto output = directory.path() / "out";
        const std::string leaf = game_program("A B");
        CONJURE_REQUIRE_OK(directory.write_text("out/" + leaf, "mine"));
        CHECK_FALSE(export_with_runtime(game, directory, output, false).has_value());
        CHECK(file_text(output / leaf) == "mine");
        CHECK_FALSE(std::filesystem::exists(output / "project.json"));
    }

    TEST_CASE("regression - code sweep F461 a second export removes the files of the first and nothing else") {
        // Nothing removed cooked/, managed/, modules/<old> or shaders/ an earlier export left, and the exported runtime
        // loads them. Step 2 now removes everything an export writes in a folder whose project.json says "cooked":
        // true, the runtime files of step 5 among them (the second export copies no runtime, which a warning says),
        // and keeps the rest.
        log_capture logs = {};
        temp_directory directory("engine_export_second");
        project loaded = engine_test::write_project(directory.path() / "project", "second");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        CONJURE_REQUIRE_OK(directory.write_text("dist/vcruntime140.dll", "library"));
        CONJURE_REQUIRE_OK(directory.write_text("dist/nethost.dll", "nethost"));
        const std::string noticesName(export_pipeline::NOTICES_FILE_NAME);
        CONJURE_REQUIRE_OK(directory.write_text("dist/" + noticesName, "notices"));
        const std::filesystem::path outputDir = directory.path() / "out";
        CONJURE_REQUIRE_OK(export_with_runtime(loaded, directory, outputDir, false));
        const std::string sharedName = core::dynamic_library::decorate_name("conjure_shared");
        const std::vector<std::string> runtimeFiles = {
            game_program("second"),
            sharedName,
            "vcruntime140.dll",
            "nethost.dll",
            noticesName,
        };
        for (const std::string &name : runtimeFiles) {
            CAPTURE(name);
            REQUIRE(std::filesystem::is_regular_file(outputDir / name));
        }
        // What an earlier export of another version of the game wrote, and what the user put beside it.
        CONJURE_REQUIRE_OK(directory.write_text("out/modules/old/module.json", "{}"));
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/stale.cpak", "stale"));
        CONJURE_REQUIRE_OK(directory.write_text("out/managed/Old.dll", "old"));
        CONJURE_REQUIRE_OK(directory.write_text("out/shaders/index.json", "{}"));
        CONJURE_REQUIRE_OK(directory.write_text("out/readme.txt", "the player's notes"));
        CONJURE_REQUIRE_OK(directory.write_text("out/saves/slot1.sav", "save"));

        const core::result<export_report> ran = export_content(loaded, outputDir);

        CONJURE_REQUIRE_OK(ran);
        CHECK(count_warnings(ran.value(), NOT_AN_EXPORT_WARNING) == 0);
        REQUIRE(count_warnings(ran.value(), RUNTIME_REMOVED_WARNING) == 1);
        const std::vector<std::string> &warnings = ran.value().warnings;
        const auto namesRuntime = [](const std::string &text) {
            return text.find(RUNTIME_REMOVED_WARNING) != std::string::npos;
        };
        const auto warning = std::find_if(warnings.begin(), warnings.end(), namesRuntime);
        REQUIRE(warning != warnings.end());
        CAPTURE(*warning);
        for (const std::string &name : runtimeFiles) {
            CAPTURE(name);
            CHECK_FALSE(std::filesystem::exists(outputDir / name));
            CHECK(warning->find(name) != std::string::npos);
        }
        CHECK(warning->find("shaders") != std::string::npos);
        CHECK(warning->find("cooked") == std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir / "modules" / "old"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked" / "stale.cpak"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "managed"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "shaders"));
        CHECK(std::filesystem::is_regular_file(outputDir / "cooked" / "content.cpak"));
        CHECK(std::filesystem::is_regular_file(outputDir / "project.json"));
        CHECK(file_text(outputDir / "readme.txt") == "the player's notes");
        CHECK(file_text(outputDir / "saves" / "slot1.sav") == "save");
    }

    TEST_CASE("regression - code sweep F461 a folder no export made keeps its files and the report says so") {
        // The export dialog lets the user pick any folder (code sweep F152): one whose project.json is not an exported
        // one, or that has none, loses nothing, and a warning names the names an export would have removed.
        log_capture logs = {};
        temp_directory directory("engine_export_foreign_folder");
        project loaded = engine_test::write_project(directory.path() / "project", "foreign");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        usize replacedCount = 0;
        std::string theirs = {};
        std::string_view refusal = {};
        constexpr std::string_view UNREADABLE =
          "out/project.json' can't be read as a project. Repair it, or choose another folder.";
        SUBCASE("without a project.json") {}
        SUBCASE("with a file the export has too") {
            // It gives way to the exported one, and a warning says so.
            replacedCount = 1;
            CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "theirs"));
        }
        SUBCASE("with the project.json of a development project") {
            // The export would replace that project's file, so the folder is refused like the open project's own.
            theirs = R"({"schema_version": 1, "name": "other"})";
            refusal = "out/project.json' belongs to a project, and the export would replace it. Choose another folder.";
        }
        SUBCASE("with a project.json that is not JSON") {
            // A project with a merge left open, or an exported game somebody edited: the export would delete the file.
            theirs = "\"cooked\": true";
            refusal = UNREADABLE;
        }
        SUBCASE("with an exported game's project.json that has a comma too many") {
            theirs = R"({"cooked": true,})";
            refusal = UNREADABLE;
        }
        SUBCASE("with a project.json that is no JSON object") {
            theirs = "[]";
            refusal = UNREADABLE;
        }
        if (!theirs.empty()) {
            CONJURE_REQUIRE_OK(directory.write_text("out/project.json", theirs));
        }
        CONJURE_REQUIRE_OK(directory.write_text("out/managed/Keep.dll", "keep"));
        CONJURE_REQUIRE_OK(directory.write_text("out/modules/mine/notes.txt", "mine"));
        CONJURE_REQUIRE_OK(directory.write_text("out/readme.txt", "readme"));
        const std::filesystem::path outputDir = directory.path() / "out";

        const core::result<export_report> ran = export_content(loaded, outputDir);

        if (!refusal.empty()) {
            CONJURE_CHECK_ERROR(ran, engine_error::BAD_ARGUMENTS);
            REQUIRE_FALSE(ran.has_value());
            const std::string message = ran.get_error().message();
            CAPTURE(message);
            CHECK(message.find(refusal) != std::string::npos);
            CHECK(file_text(outputDir / "project.json") == theirs);
            CHECK(file_text(outputDir / "managed" / "Keep.dll") == "keep");
            CHECK_FALSE(std::filesystem::exists(outputDir / "cooked"));
            CHECK_FALSE(std::filesystem::exists(outputDir / ".conjure_export"));
            return;
        }
        CONJURE_REQUIRE_OK(ran);
        constexpr std::string_view REPLACED = "files of its own there were replaced: cooked/content.cpak";
        CHECK(count_warnings(ran.value(), REPLACED) == replacedCount);
        REQUIRE(count_warnings(ran.value(), NOT_AN_EXPORT_WARNING) == 1);
        const std::vector<std::string> &warnings = ran.value().warnings;
        const auto namesFolder = [](const std::string &text) {
            return text.find(NOT_AN_EXPORT_WARNING) != std::string::npos;
        };
        const auto warning = std::find_if(warnings.begin(), warnings.end(), namesFolder);
        REQUIRE(warning != warnings.end());
        CAPTURE(*warning);
        CHECK(warning->find("managed") != std::string::npos);
        CHECK(warning->find("modules") != std::string::npos);
        CHECK(warning->find("readme") == std::string::npos);
        // The next export finds an exported game there, and Keep.dll and notes.txt go with it.
        constexpr std::string_view NEXT_EXPORT =
          "The next export into this folder replaces cooked/, managed/, modules/ and shaders/ with everything in them";
        CHECK(warning->find(NEXT_EXPORT) != std::string::npos);
        CHECK(logs.contains(core::log_level::WARN, NOT_AN_EXPORT_WARNING));
        CHECK(file_text(outputDir / "managed" / "Keep.dll") == "keep");
        CHECK(file_text(outputDir / "modules" / "mine" / "notes.txt") == "mine");
        CHECK(file_text(outputDir / "readme.txt") == "readme");
        // Step 6 writes the exported project.json in any case.
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        CHECK(exported.value().description().cooked);
    }

    TEST_CASE("regression - code sweep F461 a file of an earlier export that is in use refuses the export, and one "
      "in a folder without write permission goes") {
        // A running exported game holds its files (on Windows its executable cannot be deleted). Such an export stopped
        // in step 2 with part of the earlier one gone. Windows: a reader holds the file, and the export is refused
        // before any work. POSIX: the folder of the file is read and execute only, so the file can move aside with the
        // folders around it, and is deleted once the folder's owner has the right to.
        log_capture logs = {};
        temp_directory directory("engine_export_locked_earlier");
        project loaded = engine_test::write_project(directory.path() / "project", "locked_earlier");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path outputDir = directory.path() / "out";
        CONJURE_REQUIRE_OK(export_content(loaded, outputDir));
        CONJURE_REQUIRE_OK(directory.write_text("out/modules/old/held.bin", "held"));
        const std::filesystem::path held = outputDir / "modules" / "old" / "held.bin";
        const std::filesystem::path work = outputDir / ".conjure_export";
        std::error_code error = {};
#if CONJURE_PLATFORM_WINDOWS
        const std::string earlierPack = file_text(outputDir / "cooked" / "content.cpak");
        std::ifstream holder(held, std::ios::binary);
        REQUIRE(holder.is_open());
        const core::result<export_report> ran = export_content(loaded, outputDir);
        holder.close();
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("prepare") != std::string::npos);
        CHECK(message.find("held.bin' is in use") != std::string::npos);
        CHECK(message.find("close the program that uses it") != std::string::npos);
        CHECK(file_text(held) == "held");
        CHECK(file_text(outputDir / "cooked" / "content.cpak") == earlierPack);
        CHECK(holds_cooked_project(outputDir));
        CHECK_FALSE(std::filesystem::exists(work));
#else
        // POSIX removes a name from a folder only with write permission on the folder. An export that left it stopped
        // every later one, although its warning said that the next would remove it.
        const std::filesystem::perm_options replace = std::filesystem::perm_options::replace;
        const std::filesystem::perms readOnly = std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec;
        std::filesystem::permissions(held.parent_path(), readOnly, replace, error);
        REQUIRE_FALSE(error);
        const core::result<export_report> ran = export_content(loaded, outputDir);
        CONJURE_CHECK_OK(ran);
        CHECK_FALSE(std::filesystem::exists(held));
        CHECK(holds_cooked_project(outputDir));
        // The next one is not stopped by what this one left.
        CONJURE_CHECK_OK(export_content(loaded, outputDir));
        const bool left = std::filesystem::exists(work);
        if (left) {
            // Given back before anything can stop the case, so the temp directory can be removed.
            const std::filesystem::path aside = work / "previous" / "modules" / "old";
            std::filesystem::permissions(aside, std::filesystem::perms::owner_all, replace, error);
        }
        CHECK_FALSE(left);
#endif

        // Once nothing holds it, the next export replaces the earlier one and leaves nothing of it.
        const core::result<export_report> again = export_content(loaded, outputDir);
        CONJURE_REQUIRE_OK(again);
        CHECK(count_warnings(again.value(), NOT_AN_EXPORT_WARNING) == 0);
        CHECK(count_warnings(again.value(), "could not be removed") == 0);
        CHECK_FALSE(std::filesystem::exists(outputDir / "modules" / "old", error));
        CHECK_FALSE(std::filesystem::exists(work, error));
        CHECK(std::filesystem::is_regular_file(outputDir / "cooked" / "content.cpak"));
    }

    TEST_CASE("export_pipeline - an earlier export with a read-only file is replaced, and so is the next one") {
        // A copied file keeps the read-only mark of a build or a project kept in version control.
        log_capture logs = {};
        temp_directory directory("engine_export_read_only_earlier");
        project loaded = engine_test::write_project(directory.path() / "project", "read_only_earlier");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path outputDir = directory.path() / "out";
        CONJURE_REQUIRE_OK(export_content(loaded, outputDir));
        CONJURE_REQUIRE_OK(directory.write_text("out/modules/old/library.bin", "library"));
        const std::filesystem::perms write = std::filesystem::perms::owner_write | std::filesystem::perms::group_write
          | std::filesystem::perms::others_write;
        std::error_code error = {};
        std::filesystem::permissions(
          outputDir / "modules" / "old" / "library.bin",
          write,
          std::filesystem::perm_options::remove,
          error
        );
        REQUIRE_FALSE(error);
        for (int time = 0; time < 2; ++time) {
            CAPTURE(time);
            const core::result<export_report> ran = export_content(loaded, outputDir);
            CONJURE_REQUIRE_OK(ran);
            CHECK(count_warnings(ran.value(), "could not be removed") == 0);
            CHECK_FALSE(std::filesystem::exists(outputDir / "modules"));
            CHECK_FALSE(std::filesystem::exists(outputDir / ".conjure_export"));
        }
    }

    TEST_CASE("export_pipeline - a folder of the earlier export that a window shows does not stop the new one") {
        // An open listing holds a folder as an Explorer window or a terminal does: Windows then renames none of the
        // folders above it. The files go one by one, and the shown folder may stay, empty.
        log_capture logs = {};
        temp_directory directory("engine_export_shown_folder");
        project loaded = engine_test::write_project(directory.path() / "project", "shown_folder");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path outputDir = directory.path() / "out";
        CONJURE_REQUIRE_OK(export_content(loaded, outputDir));
        CONJURE_REQUIRE_OK(directory.write_text("out/modules/old/deep/library.bin", "library"));
        CONJURE_REQUIRE_OK(directory.write_text("out/modules/old/deep/second.bin", "library"));
        std::error_code error = {};
        std::filesystem::directory_iterator window(outputDir / "modules" / "old" / "deep", error);
        REQUIRE_FALSE(error);

        const core::result<export_report> ran = export_content(loaded, outputDir);
        window = std::filesystem::directory_iterator();

        CONJURE_REQUIRE_OK(ran);
        CHECK_FALSE(std::filesystem::exists(outputDir / "modules" / "old" / "deep" / "library.bin"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "modules" / "old" / "deep" / "second.bin"));
        CHECK(holds_cooked_project(outputDir));
        CHECK_FALSE(std::filesystem::exists(outputDir / ".conjure_export"));
    }

    TEST_CASE("export_pipeline - a link in the place of a folder the export writes is refused before any work") {
        log_capture logs = {};
        temp_directory directory("engine_export_linked_output");
        project loaded = engine_test::write_project(directory.path() / "project", "linked_output");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("elsewhere/content.cpak", "elsewhere"));
        CONJURE_REQUIRE_OK(directory.write_text("out/readme.txt", "readme"));
        const std::filesystem::path outputDir = directory.path() / "out";
        const std::string failure = link_folder(directory.file("elsewhere"), outputDir / "cooked");
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);

        const core::result<export_report> ran = export_content(loaded, outputDir);

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        CHECK(ran.get_error().message().find("out/cooked' is a link") != std::string::npos);
        CHECK(file_text(directory.file("elsewhere") / "content.cpak") == "elsewhere");
        CHECK_FALSE(std::filesystem::exists(outputDir / "project.json"));
    }

    TEST_CASE("regression - code sweep F461 an earlier export in a folder the export reads from is never cleared") {
        // An export with copyRuntime false into the distribution directory (or the editor's own folder) writes a
        // project.json that says "cooked": true there. Step 2 of the next export would then remove the runtime, the
        // shared library and shaders/ it copies from, or the project it exports. A folder that is or holds one the
        // export reads from keeps everything, and a warning names what stays.
        log_capture logs = {};
        temp_directory directory("engine_export_reads_from_output");
        project loaded = engine_test::write_project(directory.path() / "project", "reads_from_output");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        CONJURE_REQUIRE_OK(directory.write_text("dist/shaders/index.json", "{}"));
        const std::filesystem::path distribution = directory.path() / "dist";
        std::filesystem::path outputDir = {};
        SUBCASE("the output is the distribution directory") {
            outputDir = distribution;
        }
        SUBCASE("the output holds the project") {
            outputDir = directory.path();
        }
        CAPTURE(outputDir);
        CONJURE_REQUIRE_OK(export_from_distribution(loaded, outputDir, distribution, false));
        REQUIRE(holds_cooked_project(outputDir));

        const core::result<export_report> ran = export_from_distribution(loaded, outputDir, distribution, false);

        CONJURE_REQUIRE_OK(ran);
        CHECK(count_warnings(ran.value(), READS_FROM_OUTPUT_WARNING) == 1);
        CHECK(count_warnings(ran.value(), RUNTIME_REMOVED_WARNING) == 0);
        CHECK(logs.contains(core::log_level::WARN, READS_FROM_OUTPUT_WARNING));
        CHECK(std::filesystem::is_regular_file(distribution / runtime_name()));
        CHECK(std::filesystem::is_regular_file(distribution / core::dynamic_library::decorate_name("conjure_shared")));
        CHECK(file_text(distribution / "shaders" / "index.json") == "{}");
        CHECK(file_text(directory.path() / "project" / "assets" / "data" / "notes.bytes") == "x");
        CHECK(std::filesystem::is_regular_file(outputDir / "cooked" / "content.cpak"));
    }

    TEST_CASE("regression - code sweep F461 an export that fails after step 2 leaves the earlier one as it was") {
        // An export stopped by a later step left the earlier one partly cleared. Here step 5 copies the runtime
        // executable and then finds no shared library: the folder still holds what it held, and nothing else. The next
        // export replaces that.
        log_capture logs = {};
        temp_directory directory("engine_export_failed_after_clear");
        project loaded = engine_test::write_project(directory.path() / "project", "failed_after_clear");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path outputDir = directory.path() / "out";
        CONJURE_REQUIRE_OK(export_content(loaded, outputDir));
        CONJURE_REQUIRE_OK(directory.write_text("out/modules/old/module.json", "{}"));
        CONJURE_REQUIRE_OK(directory.write_text("dist/" + runtime_name(), ""));

        const core::result<export_report> failed =
          export_from_distribution(loaded, outputDir, directory.path() / "dist", true);

        CONJURE_CHECK_ERROR(failed, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(failed.has_value());
        CAPTURE(failed.get_error().message());
        CHECK(failed.get_error().message().find("copy_runtime") != std::string::npos);
        CHECK(file_text(outputDir / "modules" / "old" / "module.json") == "{}");
        CHECK(std::filesystem::is_regular_file(outputDir / "cooked" / "content.cpak"));
        CHECK_FALSE(std::filesystem::exists(outputDir / runtime_name()));
        CHECK_FALSE(std::filesystem::exists(outputDir / game_program("failed_after_clear")));
        CHECK_FALSE(std::filesystem::exists(outputDir / ".conjure_export"));
        CHECK(holds_cooked_project(outputDir));

        const core::result<export_report> again = export_content(loaded, outputDir);

        CONJURE_REQUIRE_OK(again);
        CHECK(count_warnings(again.value(), NOT_AN_EXPORT_WARNING) == 0);
        CHECK(count_warnings(again.value(), RUNTIME_REMOVED_WARNING) == 0);
        CHECK_FALSE(std::filesystem::exists(outputDir / "modules" / "old"));
        CHECK(std::filesystem::is_regular_file(outputDir / "cooked" / "content.cpak"));
    }

    TEST_CASE("regression - code sweep F461 a link in an earlier export is removed as a link and what it points at "
      "stays") {
        // A link is the one way a removal could reach outside the output folder. Step 2 judges every entry by the
        // link itself: a link inside managed/ goes as a link, and a link named modules is not the export's folder and
        // stays. On Windows the links are junctions, which any account can make.
        log_capture logs = {};
        temp_directory directory("engine_export_links");
        project loaded = engine_test::write_project(directory.path() / "project", "links");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path outputDir = directory.path() / "out";
        CONJURE_REQUIRE_OK(export_content(loaded, outputDir));
        CONJURE_REQUIRE_OK(directory.write_text("linked_managed/keep.txt", "managed target"));
        CONJURE_REQUIRE_OK(directory.write_text("linked_modules/keep.txt", "modules target"));
        CONJURE_REQUIRE_OK(directory.write_text("out/managed/Game.dll", "game"));
        const std::string nested = link_folder(directory.file("linked_managed"), outputDir / "managed" / "linked");
        REQUIRE_MESSAGE(nested.empty(), "cannot link a folder: " << nested);
        const std::string topLevel = link_folder(directory.file("linked_modules"), outputDir / "modules");
        REQUIRE_MESSAGE(topLevel.empty(), "cannot link a folder: " << topLevel);

        const core::result<export_report> ran = export_content(loaded, outputDir);

        CONJURE_REQUIRE_OK(ran);
        std::error_code error = {};
        CHECK_FALSE(std::filesystem::exists(std::filesystem::symlink_status(outputDir / "managed", error)));
        CHECK(file_text(directory.file("linked_managed") / "keep.txt") == "managed target");
        CHECK(std::filesystem::exists(std::filesystem::symlink_status(outputDir / "modules", error)));
        CHECK(file_text(directory.file("linked_modules") / "keep.txt") == "modules target");
        CHECK(file_text(outputDir / "modules" / "keep.txt") == "modules target");
    }

    TEST_CASE("export_pipeline - a cooked project cannot be exported again") {
        log_capture logs = {};
        temp_directory directory("engine_export_twice");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "once");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        {
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            export_pipeline pipeline(app.context());
            export_settings settings = {};
            settings.outputDirectory = outputDir;
            settings.buildNativeModule = false;
            settings.publishManaged = false;
            settings.copyRuntime = false;
            CONJURE_REQUIRE_OK(pipeline.run(settings));
            app.shutdown();
        }
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        application cooked(project_desc(std::move(exported).value(), 0));
        CONJURE_REQUIRE_OK(cooked.initialise());
        export_pipeline again(cooked.context());
        export_settings settings = {};
        settings.outputDirectory = directory.path() / "out2";
        CONJURE_CHECK_ERROR(again.run(settings), core::error_code::INVALID_STATE);
        cooked.shutdown();
    }
}

// The game's UI in an export (docs/design/19_ui_system.md 12.8, 18.5): a test-local project with one screen holding
// one label, a registry that starts it and project.json's ui section. The registry is always cooked; the default
// family only when a label with no font of its own uses it; a label with no font and no default refuses the export.
// A DYNAMIC family needs the conjure_freetype runtime component (12.1.15): step 5 ships the build's own library from
// a stand-in distribution folder with its notices, step 6 lists it, and the exported folder loads it at startup; the
// cooked fonts' licences land in CONTENT_NOTICES.txt (12.1.10), and the report's notes say why each piece ships. A
// listed component of another build stops the cooked game's start, and a later export that no longer needs the
// component or the notices removes them from the folder.

namespace {

    constexpr std::string_view EXPORT_UI_INTER = "engine://fonts/inter/inter.font.json";
    constexpr std::string_view EXPORT_UI_TITLE = "assets://fonts/title.font.json";
    constexpr std::string_view EXPORT_UI_DOCUMENT = "assets://ui/hud.ui.json";

    /// <summary>
    /// Writes the project into "project" of 'directory': the screen whose label names 'labelFont' ("" for none), with
    /// a second label with no font when 'secondLabel' is set, its registry, a project DYNAMIC family (title.font.json,
    /// a copy of the engine font's regular face with the engine font's licence) and the ui section naming 'registry'
    /// and 'defaultFont'.
    /// </summary>
    [[nodiscard]] project export_ui_project(
      const temp_directory &directory,
      std::string_view labelFont,
      std::string_view defaultFont,
      std::string_view registry = "assets://ui/game.uiregistry.json",
      bool secondLabel = false
    ) {
        const std::string font = labelFont.empty() ? std::string() : std::format(R"(, "font": "{}")", labelFont);
        const std::string second =
          secondLabel ? R"(, {"id": 3, "type": "label", "name": "Lives", "text": "Lives 3", "size": 24})" : "";
        const std::string document = std::format(
          R"({{"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 4, "nextMemberId": 1,
          "contract": {{"name": "ScoreHud", "properties": [], "events": []}},
          "root": {{"id": 1, "type": "panel", "name": "Root", "colour": [0, 0, 0, 0], "children": [
            {{"id": 2, "type": "label", "name": "Score", "text": "Score 120", "size": 24{}}}{}]}},
          "bindings": [], "routes": []}})",
          font,
          second
        );
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/ui/hud.ui.json", document));
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/ui/game.uiregistry.json",
          R"({"format": "conjure.ui_registry", "version": 1,
          "instances": [{"name": "Hud", "asset": "assets://ui/hud.ui.json", "create": "STARTUP"}]})"
        ));
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/fonts/title.font.json",
          R"({"format": "conjure.font", "version": 1, "faces": {"regular": "title.ttf"},
          "licence": {"type": "OFL-1.1", "file": "OFL.txt"},
          "render": {"mode": "DYNAMIC"}})"
        ));
        const std::filesystem::path inter = core::executable_directory() / "engine" / "fonts" / "inter";
        const std::filesystem::path fonts = directory.path() / "project" / "assets" / "fonts";
        std::error_code copyError = {};
        std::filesystem::copy_file(inter / "Inter-Regular.ttf", fonts / "title.ttf", copyError);
        REQUIRE_FALSE(copyError);
        std::filesystem::copy_file(inter / "LICENSE.txt", fonts / "OFL.txt", copyError);
        REQUIRE_FALSE(copyError);
        const std::string settings =
          std::format(R"("ui": {{"registry": "{}", "default_font": "{}"}})", registry, defaultFont);
        return engine_test::write_project(directory.path() / "project", "ui_export", {}, settings);
    }

    // The "render" member of a font baked at the size of export_ui_project's labels, and of one in distances.
    constexpr std::string_view EXPORT_UI_RASTER =
      R"("render": {"mode": "RASTER", "raster": {"sizes": [24], "scales": [1]}}, "glyphs": {"sets": ["BASIC_LATIN"]})";
    constexpr std::string_view EXPORT_UI_SDF =
      R"("render": {"mode": "SDF", "sdf": {"bakeEmPx": 32, "spreadPx": 6}}, "glyphs": {"sets": ["BASIC_LATIN"]})";
    constexpr std::string_view EXPORT_UI_DYNAMIC = R"("render": {"mode": "DYNAMIC"})";
    constexpr std::string_view EXPORT_UI_OFL = R"("licence": {"type": "OFL-1.1", "file": "OFL.txt"})";

    /// <summary>
    /// Writes the font document assets://fonts/<name>.font.json into the project export_ui_project() wrote, over the
    /// font file of its title.font.json: 'members' are the document's members after its faces.
    /// </summary>
    void export_ui_font(const temp_directory &directory, std::string_view name, std::string_view members) {
        CONJURE_REQUIRE_OK(directory.write_text(
          std::format("project/assets/fonts/{}.font.json", name),
          std::format(
            R"({{"format": "conjure.font", "version": 1, "faces": {{"regular": "title.ttf"}}, {}}})",
            members
          )
        ));
    }

    /// <summary>
    /// The project export_ui_project() wrote, with ui.engine_font_fallback turned on in its project.json.
    /// </summary>
    [[nodiscard]] project export_ui_with_engine_fallback(const temp_directory &directory) {
        const std::filesystem::path projectDir = directory.path() / "project";
        std::string text = file_text(projectDir / "project.cnjr");
        constexpr std::string_view SECTION = R"("ui": {)";
        const usize at = text.find(SECTION);
        REQUIRE(at != std::string::npos);
        text.insert(at + SECTION.size(), R"("engine_font_fallback": true, )");
        CONJURE_REQUIRE_OK(directory.write_text("project/project.cnjr", text));
        core::result<project> loaded = project::load(projectDir);
        CONJURE_REQUIRE_OK(loaded);
        return std::move(loaded).value();
    }

    // The notices files of the stand-in distribution folder export_ui_distribution() writes.
    constexpr std::string_view EXPORT_UI_BASE_NOTICES = "Engine notices\n";
    constexpr std::string_view EXPORT_UI_FREETYPE_NOTICES = "FreeType notices\n";

    /// <summary>
    /// Writes the stand-in distribution folder "dist" of 'directory' (write_distribution) with the build's own
    /// conjure_freetype library, THIRD_PARTY_NOTICES.txt and THIRD_PARTY_NOTICES.freetype.txt, and returns the folder.
    /// </summary>
    [[nodiscard]] std::filesystem::path export_ui_distribution(const temp_directory &directory) {
        write_distribution(directory);
        const std::string library = core::dynamic_library::decorate_name("conjure_freetype");
        std::error_code copyError = {};
        const std::filesystem::path built = core::executable_directory() / library;
        std::filesystem::copy_file(built, directory.path() / "dist" / library, copyError);
        REQUIRE_FALSE(copyError);
        CONJURE_REQUIRE_OK(
          directory.write_text(std::format("dist/{}", export_pipeline::NOTICES_FILE_NAME), EXPORT_UI_BASE_NOTICES)
        );
        CONJURE_REQUIRE_OK(directory.write_text("dist/THIRD_PARTY_NOTICES.freetype.txt", EXPORT_UI_FREETYPE_NOTICES));
        return directory.path() / "dist";
    }

    /// <summary>
    /// Exports 'loaded' from an editor into 'outputDir' (no module, no managed code); 'interId' receives the engine
    /// font's uuid as the editor's database names it. Step 5 copies from 'distribution' when it is not empty, and
    /// copies no runtime otherwise; the editor logs at INFO then, so a case reads the report's notes in the log.
    /// </summary>
    [[nodiscard]] core::result<export_report> export_ui_run(
      const project &loaded,
      const std::filesystem::path &outputDir,
      std::string &interId,
      const std::filesystem::path &distribution = {}
    ) {
        application_desc desc = project_desc(loaded, 0);
        desc.config.editor = true;
        if (!distribution.empty()) {
            desc.config.logLevel = core::log_level::INFO;
        }
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
        const std::optional<assets::asset_id> inter = database.find_by_path(EXPORT_UI_INTER);
        REQUIRE(inter.has_value());
        interId = inter->to_string();
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.replaceEarlierExport = true;
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = !distribution.empty();
        settings.distributionDirectory = distribution;
        settings.copyShaders = false;
        core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();
        return ran;
    }

    /// <summary>
    /// The freetype entry of the exported project.json's runtime_components, or none.
    /// </summary>
    [[nodiscard]] std::optional<core::runtime_component_listing> export_ui_freetype_listing(const project &exported) {
        const std::optional<std::vector<core::runtime_component_listing>> &listed =
          exported.description().runtimeComponents;
        if (!listed.has_value()) {
            return std::nullopt;
        }
        for (const core::runtime_component_listing &entry : *listed) {
            if (entry.component == core::runtime_component::FREETYPE) {
                return entry;
            }
        }
        return std::nullopt;
    }

    [[nodiscard]] std::string export_ui_manifest(const std::filesystem::path &outputDir) {
        std::ifstream stream(outputDir / "cooked" / "manifest.json", std::ios::binary);
        REQUIRE(stream.is_open());
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    /// <summary>
    /// Shows the registered HUD of an exported folder booted headless and runs one frame.
    /// </summary>
    void export_ui_draw(application &cooked) {
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(cooked.context().ui);
        const ui::instance_handle hud = runtime.find_registered(ui::GAME_CONTEXT, "Hud");
        REQUIRE(hud.is_valid());
        CONJURE_REQUIRE_OK(runtime.show_screen(hud));
        CONJURE_REQUIRE_OK(cooked.step_frame());
    }

    /// <summary>
    /// The interface hash of the conjure_freetype library at 'file', as the engine's refusal writes it ("hash
    /// 0123456789abcdef"). The library is unloaded again before this returns.
    /// </summary>
    [[nodiscard]] std::string export_ui_component_hash(const std::filesystem::path &file) {
        core::result<core::dynamic_library> loaded = core::dynamic_library::load(file);
        CONJURE_REQUIRE_OK(loaded);
        const conjure_freetype_identity_function identity =
          loaded.value().symbol_as<conjure_freetype_identity_function>(CONJURE_FREETYPE_IDENTITY_SYMBOL);
        REQUIRE(identity != nullptr);
        return std::format("hash {:016x}", identity().interface_hash);
    }
}

TEST_SUITE("engine/export") {

    TEST_CASE("export_pipeline - a label with no font cooks the default family and the game holds it resident") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_default");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, "", EXPORT_UI_INTER);
        std::string interId = {};
        CONJURE_REQUIRE_OK(export_ui_run(loaded, outputDir, interId, export_ui_distribution(directory)));

        const std::string manifest = export_ui_manifest(outputDir);
        CHECK(manifest.find(interId) != std::string::npos);
        CHECK(manifest.find(EXPORT_UI_DOCUMENT) != std::string::npos);
        CHECK(manifest.find(EXPORT_UI_TITLE) == std::string::npos);
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        CHECK(exported.value().description().ui.defaultFont == EXPORT_UI_INTER);

        // The family is resident once the game has started, before its first frame, and stays so.
        application cooked(project_desc(std::move(exported).value(), 0));
        CONJURE_REQUIRE_OK(cooked.initialise());
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(cooked.context().assets);
        const std::optional<assets::asset_id> inter = assets.find(EXPORT_UI_INTER);
        REQUIRE(inter.has_value());
        CHECK(assets.state_of(*inter) == assets::asset_state::LOADED);
        export_ui_draw(cooked);
        CHECK(assets.state_of(*inter) == assets::asset_state::LOADED);
        cooked.shutdown();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("export_pipeline - the exported game opens its registered start screen before the first frame") {
        temp_directory directory("engine_export_start_screen");
        const auto output = directory.path() / "out";
        const project loaded = export_ui_project(directory, EXPORT_UI_TITLE, EXPORT_UI_INTER);
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/ui/game.uiregistry.json",
          R"({"format":"conjure.ui_registry","version":1,"startScreen":"Hud",
          "instances":[{"name":"Hud","asset":"assets://ui/hud.ui.json"}]})"
        ));
        std::string interId = {};
        CONJURE_REQUIRE_OK(export_ui_run(loaded, output, interId, export_ui_distribution(directory)));
        auto exported = project::load(output);
        CONJURE_REQUIRE_OK(exported);
        application cooked(project_desc(std::move(exported).value(), 0));
        CONJURE_REQUIRE_OK(cooked.initialise());
        const auto &runtime = CONJURE_REQUIRE_NOT_NULL(cooked.context().ui);
        const auto hud = runtime.find_registered(ui::GAME_CONTEXT, "Hud");
        REQUIRE(hud.is_valid());
        CHECK(runtime.active_screen(ui::GAME_CONTEXT) == hud);
        cooked.shutdown();
    }

    TEST_CASE("export_pipeline - labels that name a project family cook no engine asset and leave the default empty") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_project_font");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, EXPORT_UI_TITLE, EXPORT_UI_INTER);
        std::string interId = {};
        CONJURE_REQUIRE_OK(export_ui_run(loaded, outputDir, interId, export_ui_distribution(directory)));

        const std::string manifest = export_ui_manifest(outputDir);
        CHECK(manifest.find(interId) == std::string::npos);
        CHECK(manifest.find("engine://") == std::string::npos);
        CHECK(manifest.find(EXPORT_UI_TITLE) != std::string::npos);
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        CHECK(exported.value().description().ui.defaultFont.empty());
        CHECK(exported.value().description().ui.registry == loaded.description().ui.registry);

        // The game finds its family in its pack alone: the engine font is not in it, and the label's text draws
        // with no tofu ERROR.
        application cooked(project_desc(std::move(exported).value(), 0));
        CONJURE_REQUIRE_OK(cooked.initialise());
        export_ui_draw(cooked);
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(cooked.context().assets);
        CHECK_FALSE(assets.find(EXPORT_UI_INTER).has_value());
        const std::optional<assets::asset_id> title = assets.find(EXPORT_UI_TITLE);
        REQUIRE(title.has_value());
        CHECK(assets.state_of(*title) == assets::asset_state::LOADED);
        cooked.shutdown();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("export_pipeline - a game exported without the runtime its DYNAMIC family needs starts and draws boxes") {
        log_capture logs = {};
        // The game reports the family it cannot load.
        logs.allow_errors();
        temp_directory directory("engine_export_ui_no_runtime");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, "", EXPORT_UI_INTER);
        std::string interId = {};
        const core::result<export_report> ran = export_ui_run(loaded, outputDir, interId);
        CONJURE_REQUIRE_OK(ran);
        CHECK(logs.count(core::log_level::ERR) == 0);

        // No runtime was copied, so the DYNAMIC family's component is neither shipped nor listed, and the report says
        // the game lacks it.
        const std::vector<std::string> &warnings = ran.value().warnings;
        CHECK(std::ranges::any_of(warnings, [](const std::string &warning) {
            return warning.find("runtime component 'freetype', which step 5 did not copy") != std::string::npos;
        }));
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        CHECK_FALSE(export_ui_freetype_listing(exported.value()).has_value());
        CHECK_FALSE(std::filesystem::exists(outputDir / core::dynamic_library::decorate_name("conjure_freetype")));

        application cooked(project_desc(std::move(exported).value(), 0));
        CONJURE_REQUIRE_OK(cooked.initialise());
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(cooked.context().assets);
        const std::optional<assets::asset_id> inter = assets.find(EXPORT_UI_INTER);
        REQUIRE(inter.has_value());
        CHECK(assets.state_of(*inter) == assets::asset_state::FAILED);
        CHECK(logs.contains(core::log_level::ERR, "FONT_RASTERISER_MISSING"));
        export_ui_draw(cooked);
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(cooked.context().ui);
        const ui::draw_data &drawn = CONJURE_REQUIRE_NOT_NULL(runtime.draw_data_of(ui::GAME_CONTEXT));
        REQUIRE_FALSE(drawn.commands.empty());
        for (const ui::draw_command &command : drawn.commands) {
            CHECK(command.material == ui::draw_material::SOLID);
        }
        cooked.shutdown();
    }

    TEST_CASE("export_pipeline - a font that declares no licence refuses the export, naming the font and the fix") {
        log_capture logs = {};
        // The cook logs what it refuses.
        logs.allow_errors();
        temp_directory directory("engine_export_ui_no_licence");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, EXPORT_UI_TITLE, EXPORT_UI_INTER);
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/fonts/title.font.json",
          R"({"format": "conjure.font", "version": 1, "faces": {"regular": "title.ttf"},
          "render": {"mode": "DYNAMIC"}})"
        ));
        std::string interId = {};
        const core::result<export_report> ran = export_ui_run(loaded, outputDir, interId);
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        // The answer, which project.export and the Export dialog show, says it all; the log names it too.
        const std::string &message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.ends_with(std::format(
          "1 asset cannot be cooked, so nothing was written\n'{}' (used by '{}'): its licence is not declared: set "
          "'licence.type' in the font document",
          EXPORT_UI_TITLE,
          EXPORT_UI_DOCUMENT
        )));
        CHECK(logs.contains(core::log_level::ERR, std::format("{}: its licence is not declared", EXPORT_UI_TITLE)));
        CHECK(logs.contains(core::log_level::ERR, "'licence.type'"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked" / "content.cpak"));
    }

    TEST_CASE("export_pipeline - a refused export names what uses each font, five fonts at most and how many "
              "more there are") {
        log_capture logs = {};
        // The cook logs what it refuses.
        logs.allow_errors();
        temp_directory directory("engine_export_ui_refusals");
        const std::filesystem::path outputDir = directory.path() / "out";
        // Score draws with the title font and Lives with the default; no font declares a licence, and the title
        // font falls back to five more.
        static_cast<void>(export_ui_project(
          directory,
          EXPORT_UI_TITLE,
          "assets://fonts/main.font.json",
          "assets://ui/game.uiregistry.json",
          true
        ));
        std::string fallback = {};
        for (const std::string_view name : {"a", "b", "c", "d", "e"}) {
            export_ui_font(directory, name, EXPORT_UI_DYNAMIC);
            fallback += std::format(R"({}"assets://fonts/{}.font.json")", fallback.empty() ? "" : ", ", name);
        }
        export_ui_font(directory, "main", EXPORT_UI_DYNAMIC);
        export_ui_font(directory, "title", std::format(R"({}, "fallback": [{}])", EXPORT_UI_DYNAMIC, fallback));
        core::result<project> loaded = project::load(directory.path() / "project");
        CONJURE_REQUIRE_OK(loaded);
        const auto refused_text = [&outputDir, &loaded]() {
            std::string interId = {};
            const core::result<export_report> ran = export_ui_run(loaded.value(), outputDir, interId);
            CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
            return ran.has_value() ? std::string() : std::string(ran.get_error().message());
        };

        const std::string all = refused_text();
        CAPTURE(all);
        CHECK(all.find("7 assets cannot be cooked, so nothing was written\n") != std::string::npos);
        for (const std::string_view name : {"a", "b", "c", "d", "e"}) {
            CAPTURE(name);
            const std::string line = std::format(
              "\n'assets://fonts/{}.font.json' (used by '{}' through the fallback of '{}'): its licence is not "
              "declared",
              name,
              EXPORT_UI_DOCUMENT,
              EXPORT_UI_TITLE
            );
            CHECK(all.find(line) != std::string::npos);
        }
        CHECK(all.ends_with("\nand 2 more, which the log names"));
        CHECK(all.find("'assets://fonts/main.font.json'") == std::string::npos);
        CHECK(logs.contains(core::log_level::ERR, "assets://fonts/main.font.json: its licence is not declared"));

        // With the others declared, the default font is what is left: the label that names no font uses it.
        for (const std::string_view name : {"a", "b", "c", "d", "e", "title"}) {
            export_ui_font(directory, name, std::format("{}, {}", EXPORT_UI_OFL, EXPORT_UI_DYNAMIC));
        }
        const std::string rest = refused_text();
        CAPTURE(rest);
        const std::string used = std::format(
          "\n'assets://fonts/main.font.json' (used by '{}' through project.cnjr ui.default_font): ",
          EXPORT_UI_DOCUMENT
        );
        CHECK(rest.find("1 asset cannot be cooked") != std::string::npos);
        CHECK(rest.find(used) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked" / "content.cpak"));
    }

    TEST_CASE("export_pipeline - a refused export names failures of every type by path, five users and three lines "
              "of each at most") {
        log_capture logs = {};
        // The cook logs what it refuses.
        logs.allow_errors();
        temp_directory directory("engine_export_ui_refused_types");
        const std::filesystem::path outputDir = directory.path() / "out";
        // Seven documents draw with a font that declares no licence, one has five mistakes, and a scene is no JSON.
        const project loaded = export_ui_project(directory, EXPORT_UI_TITLE, "");
        export_ui_font(directory, "title", EXPORT_UI_DYNAMIC);
        const std::string hud = file_text(directory.path() / "project" / "assets" / "ui" / "hud.ui.json");
        constexpr std::string_view CONTRACT = "ScoreHud";
        const usize contract = hud.find(CONTRACT);
        REQUIRE(contract != std::string::npos);
        std::string instances = R"({"name": "Hud", "asset": "assets://ui/hud.ui.json", "create": "STARTUP"})";
        for (u32 index = 0; index < 6; ++index) {
            std::string document = hud;
            document.replace(contract, CONTRACT.size(), std::format("More{}", index));
            CONJURE_REQUIRE_OK(directory.write_text(std::format("project/assets/ui/more{}.ui.json", index), document));
            instances += std::format(
              R"(, {{"name": "More{}", "asset": "assets://ui/more{}.ui.json", "create": "STARTUP"}})",
              index,
              index
            );
        }
        // An export cooks a UI document only when something names it.
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/ui/game.uiregistry.json",
          std::format(R"({{"format": "conjure.ui_registry", "version": 1, "instances": [{}]}})", instances)
        ));
        // The registry does not name this one. Its import never worked, so the cook cannot know that it is a document
        // nothing uses.
        std::string mistaken = hud;
        mistaken.replace(contract, CONTRACT.size(), "Mistaken");
        constexpr std::string_view NAME = R"("name": "Score", )";
        const usize name = mistaken.find(NAME);
        REQUIRE(name != std::string::npos);
        mistaken.insert(name, R"("one": 1, "two": 2, "three": 3, "four": 4, "five": 5, )");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/ui/mistaken.ui.json", mistaken));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/scenes/broken.scene.json", "no JSON"));

        std::string interId = {};
        const core::result<export_report> ran = export_ui_run(loaded, outputDir, interId);
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string &message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("3 assets cannot be cooked, so nothing was written\n") != std::string::npos);
        const usize font = message.find(std::format(
          "\n'{}' (used by '{}', 'assets://ui/more0.ui.json', 'assets://ui/more1.ui.json', "
          "'assets://ui/more2.ui.json', 'assets://ui/more3.ui.json' and 2 more): its licence is not declared",
          EXPORT_UI_TITLE,
          EXPORT_UI_DOCUMENT
        ));
        const usize scene = message.find("\n'assets://scenes/broken.scene.json': ");
        const usize document = message.find("\n'assets://ui/mistaken.ui.json': ");
        REQUIRE(font != std::string::npos);
        REQUIRE(scene != std::string::npos);
        REQUIRE(document != std::string::npos);
        CHECK(font < scene);
        CHECK(scene < document);
        // The document is the last one: the line break before it, three lines of its five and how many more.
        const std::string_view last = std::string_view(message).substr(document);
        CHECK(std::count(last.begin(), last.end(), '\n') == 4);
        CHECK(last.ends_with("\n(2 more lines in the log)"));
        CHECK(last.find("'one' is not a member of") != std::string_view::npos);
        CHECK(last.find("'five' is not a member of") == std::string_view::npos);
        CHECK(logs.contains(core::log_level::ERR, "'five' is not a member of"));
    }

    TEST_CASE("export_pipeline - a refused export names the keys of project.json that use the asset") {
        log_capture logs = {};
        // The cook logs what it refuses.
        logs.allow_errors();
        temp_directory directory("engine_export_ui_refused_keys");
        static_cast<void>(export_ui_project(directory, "", EXPORT_UI_INTER));
        export_ui_font(directory, "title", EXPORT_UI_DYNAMIC);
        std::string text = file_text(directory.path() / "project" / "project.cnjr");
        constexpr std::string_view SECTION = R"("ui": {)";
        const usize at = text.find(SECTION);
        REQUIRE(at != std::string::npos);
        text.insert(at, std::format(R"("assets": {{"always_include": ["{}"]}}, )", EXPORT_UI_TITLE));
        CONJURE_REQUIRE_OK(directory.write_text("project/project.cnjr", text));
        const core::result<project> loaded = project::load(directory.path() / "project");
        CONJURE_REQUIRE_OK(loaded);
        application_desc desc = project_desc(loaded.value(), 0);
        desc.config.editor = true;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        // The registry breaks while the project is open.
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/ui/game.uiregistry.json", "no JSON"));
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = directory.path() / "out";
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string &message = ran.get_error().message();
        CAPTURE(message);
        const std::string font = std::format(
          "\n'{}' (used by project.cnjr assets.always_include): its licence is not declared",
          EXPORT_UI_TITLE
        );
        CHECK(message.find(font) != std::string::npos);
        constexpr std::string_view REGISTRY =
          "\n'assets://ui/game.uiregistry.json' (used by project.cnjr ui.registry): ";
        CHECK(message.find(REGISTRY) != std::string::npos);
    }

    TEST_CASE("export_pipeline - an export that the cook refuses leaves the earlier game as it was") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_refused_again");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, EXPORT_UI_TITLE, "");
        std::string interId = {};
        CONJURE_REQUIRE_OK(export_ui_run(loaded, outputDir, interId));
        const std::string pack = file_text(outputDir / "cooked" / "content.cpak");
        const std::string settings = file_text(outputDir / "project.json");
        const std::string notices = file_text(outputDir / export_pipeline::CONTENT_NOTICES_FILE_NAME);
        REQUIRE_FALSE(pack.empty());
        REQUIRE_FALSE(settings.empty());
        REQUIRE_FALSE(notices.empty());

        // The font loses its licence, and another file changes what the pack would hold.
        logs.allow_errors();
        export_ui_font(directory, "title", EXPORT_UI_DYNAMIC);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "gold:10"));
        CONJURE_CHECK_ERROR(export_ui_run(loaded, outputDir, interId), engine_error::EXPORT_FAILED);
        // Compared whole, without printing a pack.
        const bool samePack = file_text(outputDir / "cooked" / "content.cpak") == pack;
        CHECK(samePack);
        CHECK(file_text(outputDir / "project.json") == settings);
        CHECK(file_text(outputDir / export_pipeline::CONTENT_NOTICES_FILE_NAME) == notices);
        CHECK_FALSE(std::filesystem::exists(outputDir / ".conjure_export"));
    }

    TEST_CASE("export_pipeline - a font whose NOTICE file is missing refuses the export, naming the member to "
              "correct") {
        log_capture logs = {};
        // The cook logs what it refuses.
        logs.allow_errors();
        temp_directory directory("engine_export_ui_no_notice");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, EXPORT_UI_TITLE, "");
        export_ui_font(directory, "title", std::format(
          R"("licence": {{"type": "Apache-2.0", "file": "OFL.txt", "noticeFile": "NOTICE"}}, {})",
          EXPORT_UI_DYNAMIC
        ));
        std::string interId = {};
        const core::result<export_report> ran = export_ui_run(loaded, outputDir, interId);
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string &message = ran.get_error().message();
        CAPTURE(message);
        const std::string used = std::format("'{}' (used by '{}'): ", EXPORT_UI_TITLE, EXPORT_UI_DOCUMENT);
        CHECK(message.find(used) != std::string::npos);
        CHECK(message.find("'licence.noticeFile'") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir / export_pipeline::CONTENT_NOTICES_FILE_NAME));
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked" / "content.cpak"));
    }

    TEST_CASE("export_pipeline - a label with no font and no ui.default_font refuses the export with UI_NO_FONT") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_no_font");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, "", "", "assets://ui/game.uiregistry.json", true);
        std::string nodes = {};
        SUBCASE("nodes are named by their names") {
            nodes = std::format("node 'Score' of '{}', node 'Lives' of '{}'", EXPORT_UI_DOCUMENT, EXPORT_UI_DOCUMENT);
        }
        SUBCASE("a node with no name is named by its id") {
            const std::filesystem::path documentFile = directory.path() / "project" / "assets" / "ui" / "hud.ui.json";
            std::string document = file_text(documentFile);
            constexpr std::string_view LIVES_NAME = R"("name": "Lives", )";
            const usize at = document.find(LIVES_NAME);
            REQUIRE(at != std::string::npos);
            document.erase(at, LIVES_NAME.size());
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/ui/hud.ui.json", document));
            nodes = std::format("node 'Score' of '{}', node 3 of '{}'", EXPORT_UI_DOCUMENT, EXPORT_UI_DOCUMENT);
        }
        std::string interId = {};
        const core::result<export_report> ran = export_ui_run(loaded, outputDir, interId);

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string &message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("cook_assets") != std::string::npos);
        CHECK(message.find("UI_NO_FONT") != std::string::npos);
        CHECK(message.find(nodes) != std::string::npos);
        CHECK(message.find("project.cnjr ui.default_font") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked" / "content.cpak"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked" / "manifest.json"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "project.json"));
    }

    TEST_CASE("export_pipeline - a label whose font is bound cooks the default family, and needs none") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_bound_font");
        const std::filesystem::path outputDir = directory.path() / "out";
        std::string_view defaultFont = {};
        SUBCASE("the bound value may name no font, which draws in the default one") {
            defaultFont = EXPORT_UI_INTER;
        }
        SUBCASE("with no default font the export goes through: the value may always name one") {}
        const project loaded = export_ui_project(directory, "", defaultFont);
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/ui/hud.ui.json",
          R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 3, "nextMemberId": 2,
          "contract": {"name": "ScoreHud", "properties": [
            {"id": 1, "name": "Face", "kind": "ASSET", "default": ""}]},
          "root": {"id": 1, "type": "panel", "children": [{"id": 2, "type": "label", "text": "Score 120"}]},
          "bindings": [{"node": 2, "prop": "font", "source": "Face"}]})"
        ));
        std::string interId = {};
        CONJURE_REQUIRE_OK(export_ui_run(loaded, outputDir, interId));
        const bool cooked = export_ui_manifest(outputDir).find(interId) != std::string::npos;
        CHECK(cooked == !defaultFont.empty());
    }

    TEST_CASE("export_pipeline - a UI document whose import fails refuses the export with that failure, not "
              "UI_NO_FONT") {
        log_capture logs = {};
        // The cook logs the document's import failure.
        logs.allow_errors();
        temp_directory directory("engine_export_ui_broken_document");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, "", "");
        application_desc desc = project_desc(loaded, 0);
        desc.config.editor = true;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
        const std::optional<assets::asset_id> document = database.find_by_path(EXPORT_UI_DOCUMENT);
        REQUIRE(document.has_value());
        REQUIRE(database.find(*document)->status == assets::asset_record_status::OK);

        // The document breaks after its last good import, which holds a label with no font.
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/ui/hud.ui.json", R"({"format": "conjure.ui", )"));
        CONJURE_REQUIRE_OK(database.scan());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        const core::result<export_report> ran = pipeline.run(settings);

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string &message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("cook_assets") != std::string::npos);
        CHECK(message.find("UI_NO_FONT") == std::string::npos);
        // An asset of any type is named with what uses it.
        CHECK(
          message.find(std::format("'{}' (used by 'assets://ui/game.uiregistry.json'): ", EXPORT_UI_DOCUMENT))
          != std::string::npos
        );
        CHECK(database.find(*document)->status == assets::asset_record_status::IMPORT_FAILED);
        CHECK(logs.contains(core::log_level::ERR, std::format("{}: ", EXPORT_UI_DOCUMENT)));
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked" / "content.cpak"));
        app.shutdown();
    }

    TEST_CASE("export_pipeline - a ui.registry or ui.default_font that names no asset refuses the export naming the "
              "key") {
        log_capture logs = {};
        // The editor's UI subsystem reports an unknown default font once at startup.
        logs.allow_errors();
        temp_directory directory("engine_export_ui_missing");
        const std::filesystem::path outputDir = directory.path() / "out";
        std::string interId = {};
        std::string key = {};
        project loaded = {};
        SUBCASE("ui.registry") {
            key = "ui.registry 'assets://ui/absent.uiregistry.json'";
            loaded = export_ui_project(directory, "", EXPORT_UI_INTER, "assets://ui/absent.uiregistry.json");
        }
        SUBCASE("ui.default_font") {
            key = "ui.default_font 'assets://fonts/absent.font.json'";
            loaded = export_ui_project(directory, "", "assets://fonts/absent.font.json");
        }
        const core::result<export_report> ran = export_ui_run(loaded, outputDir, interId);
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        CHECK(ran.get_error().message().find(key) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked" / "content.cpak"));
    }

    TEST_CASE("export_pipeline - an export with the engine content and no UI ships no engine asset") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_none");
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "no_ui");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "gold:10"));
        std::string interId = {};
        const core::result<export_report> ran = export_ui_run(loaded, outputDir, interId);
        CONJURE_REQUIRE_OK(ran);
        CHECK(ran.value().assetCount >= 1);
        const std::string manifest = export_ui_manifest(outputDir);
        CHECK(manifest.find("assets://data/notes.bytes") != std::string::npos);
        CHECK(manifest.find("engine://") == std::string::npos);
        CHECK(manifest.find(interId) == std::string::npos);
        // Nothing optional ships, so the report notes nothing and no content notices are written.
        CHECK(ran.value().notes.empty());
        CHECK_FALSE(std::filesystem::exists(outputDir / export_pipeline::CONTENT_NOTICES_FILE_NAME));
    }

    TEST_CASE("export_pipeline - a DYNAMIC default family ships conjure_freetype with its notices, lists it and boots "
              "with it") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_freetype");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, "", EXPORT_UI_INTER);
        const std::filesystem::path distribution = export_ui_distribution(directory);
        std::string interId = {};
        const core::result<export_report> ran = export_ui_run(loaded, outputDir, interId, distribution);
        CONJURE_REQUIRE_OK(ran);
        const export_report &report = ran.value();

        // Step 5 copies the component's library and appends its notices to the engine's after a blank line.
        const std::string library = core::dynamic_library::decorate_name("conjure_freetype");
        CHECK(std::ranges::find(report.copiedFiles, library) != report.copiedFiles.end());
        REQUIRE(std::filesystem::is_regular_file(outputDir / library));
        CHECK(
          file_text(outputDir / export_pipeline::NOTICES_FILE_NAME)
          == std::format("{}\n{}", EXPORT_UI_BASE_NOTICES, EXPORT_UI_FREETYPE_NOTICES)
        );

        // Step 6 lists it with the identity of the copied file.
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        const std::optional<core::runtime_component_listing> listing = export_ui_freetype_listing(exported.value());
        REQUIRE(listing.has_value());
        CHECK(listing->file == std::filesystem::path(library));
        const core::result<std::string> identity = core::runtime_loading::file_identity(outputDir / library);
        CONJURE_REQUIRE_OK(identity);
        CHECK(listing->identity == identity.value());

        // The cooked family's licence travels in CONTENT_NOTICES.txt.
        const std::filesystem::path contentNotices = outputDir / export_pipeline::CONTENT_NOTICES_FILE_NAME;
        REQUIRE(std::filesystem::is_regular_file(contentNotices));
        const std::string_view contentName = export_pipeline::CONTENT_NOTICES_FILE_NAME;
        CHECK(std::ranges::find(report.copiedFiles, contentName) != report.copiedFiles.end());
        const std::string contentText = file_text(contentNotices);
        CAPTURE(contentText);
        CHECK(contentText.find("Inter") != std::string::npos);
        CHECK(contentText.find("Copyright (c) 2016 The Inter Project Authors") != std::string::npos);
        CHECK(contentText.find("SIL OPEN FONT LICENSE") != std::string::npos);

        // Two notes, each logged once: why the default family is in the pack and why FreeType ships, both naming the
        // node by its name.
        REQUIRE(report.notes.size() == 2);
        const std::string node = std::format("node 'Score' of '{}'", EXPORT_UI_DOCUMENT);
        CHECK(report.notes[0].find(EXPORT_UI_INTER) != std::string::npos);
        CHECK(report.notes[0].find(node) != std::string::npos);
        CHECK(report.notes[0].find("project.cnjr ui.default_font") != std::string::npos);
        CHECK(report.notes[1].find(library) != std::string::npos);
        CHECK(report.notes[1].find("'freetype'") != std::string::npos);
        CHECK(report.notes[1].find(std::format("default font of {}", node)) != std::string::npos);
        for (const std::string &note : report.notes) {
            CAPTURE(note);
            CHECK(logs.contains(core::log_level::INFO, std::format("export: {}", note)));
        }

        // The exported folder loads the listed file at startup and draws its DYNAMIC text with it.
        application_desc cookedDesc = project_desc(std::move(exported).value(), 0);
        cookedDesc.config.logLevel = core::log_level::INFO;
        application cooked(std::move(cookedDesc));
        CONJURE_REQUIRE_OK(cooked.initialise());
        const std::string loadedLine =
          std::format("runtime component 'freetype' loaded from '{}'", (outputDir / library).generic_string());
        CHECK(logs.contains(core::log_level::INFO, loadedLine));
        export_ui_draw(cooked);
        cooked.shutdown();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("export_pipeline - CONTENT_NOTICES.txt has one entry for the fonts that share a notice, and each font's "
              "NOTICE file") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_notices");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, EXPORT_UI_TITLE, "");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/fonts/MIT.txt", "The licence of two fonts.\n"));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/fonts/APACHE.txt", "The licence of the third.\n"));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/fonts/NOTICE", "What its author asks to pass on.\n"));
        constexpr std::string_view SHARED = R"("licence": {"type": "MIT", "file": "MIT.txt", "copyright": "(c) A"})";
        constexpr std::string_view APACHE =
          R"("licence": {"type": "Apache-2.0", "file": "APACHE.txt", "copyright": "(c) B", "noticeFile": "NOTICE"})";
        export_ui_font(directory, "title", std::format(
          R"("name": "Title", {}, {}, "fallback": ["assets://fonts/body.font.json", "assets://fonts/names.font.json"])",
          SHARED,
          EXPORT_UI_DYNAMIC
        ));
        export_ui_font(directory, "body", std::format(R"("name": "Body", {}, {})", SHARED, EXPORT_UI_DYNAMIC));
        export_ui_font(directory, "names", std::format(R"("name": "Names", {}, {})", APACHE, EXPORT_UI_DYNAMIC));
        std::string interId = {};
        CONJURE_REQUIRE_OK(export_ui_run(loaded, outputDir, interId));

        const std::string text = file_text(outputDir / export_pipeline::CONTENT_NOTICES_FILE_NAME);
        CAPTURE(text);
        constexpr std::string_view RULE =
          "================================================================================";
        const std::string expected = std::format(
          "   1. Body (assets://fonts/body.font.json)\n"
          "      Title (assets://fonts/title.font.json)\n"
          "   2. Names (assets://fonts/names.font.json)\n"
          "\n{0}\n"
          "1. Body (assets://fonts/body.font.json)\n"
          "   Title (assets://fonts/title.font.json)\n"
          "{0}\n"
          "MIT License\n(c) A\n\nThe licence of two fonts.\n"
          "\n{0}\n"
          "2. Names (assets://fonts/names.font.json)\n"
          "{0}\n"
          "Apache License 2.0\n(c) B\n\nThe licence of the third.\n\nWhat its author asks to pass on.\n",
          RULE
        );
        CHECK(text.ends_with(std::format("\n\n{}", expected)));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("export_pipeline - a game whose families are RASTER and SDF ships no conjure_freetype and no engine "
              "asset") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_baked");
        const std::filesystem::path outputDir = directory.path() / "out";
        constexpr std::string_view SCORE = "assets://fonts/score.font.json";
        // One label names the RASTER family, the other draws with the SDF one, the default.
        const project loaded =
          export_ui_project(directory, EXPORT_UI_TITLE, SCORE, "assets://ui/game.uiregistry.json", true);
        export_ui_font(directory, "title", std::format("{}, {}", EXPORT_UI_OFL, EXPORT_UI_RASTER));
        export_ui_font(directory, "score", std::format("{}, {}", EXPORT_UI_OFL, EXPORT_UI_SDF));
        std::string interId = {};
        const core::result<export_report> ran =
          export_ui_run(loaded, outputDir, interId, export_ui_distribution(directory));
        CONJURE_REQUIRE_OK(ran);

        const std::string library = core::dynamic_library::decorate_name("conjure_freetype");
        CHECK_FALSE(std::filesystem::exists(outputDir / library));
        CHECK(file_text(outputDir / export_pipeline::NOTICES_FILE_NAME) == EXPORT_UI_BASE_NOTICES);
        const std::string manifest = export_ui_manifest(outputDir);
        CHECK(manifest.find(EXPORT_UI_TITLE) != std::string::npos);
        CHECK(manifest.find(SCORE) != std::string::npos);
        CHECK(manifest.find("engine://") == std::string::npos);
        CHECK(manifest.find(interId) == std::string::npos);
        for (const std::string &note : ran.value().notes) {
            CAPTURE(note);
            CHECK(note.find("freetype") == std::string::npos);
        }
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        CHECK_FALSE(export_ui_freetype_listing(exported.value()).has_value());
        CHECK(exported.value().description().ui.defaultFont == SCORE);
        CHECK_FALSE(exported.value().description().ui.engineFontFallback);

        application cooked(project_desc(std::move(exported).value(), 0));
        CONJURE_REQUIRE_OK(cooked.initialise());
        export_ui_draw(cooked);
        cooked.shutdown();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("export_pipeline - a DYNAMIC family reached only as a fallback ships conjure_freetype, and the note "
              "names the family text draws with") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_dynamic_fallback");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, EXPORT_UI_TITLE, "");
        std::string_view next = {};
        SUBCASE("the family itself lists it") {
            next = "names";
        }
        SUBCASE("a fallback of the family lists it") {
            next = "between";
            export_ui_font(directory, "between", std::format(
              R"({}, {}, "fallback": ["assets://fonts/names.font.json"])",
              EXPORT_UI_OFL,
              EXPORT_UI_RASTER
            ));
        }
        export_ui_font(directory, "names", std::format("{}, {}", EXPORT_UI_OFL, EXPORT_UI_DYNAMIC));
        export_ui_font(directory, "title", std::format(
          R"({}, {}, "fallback": ["assets://fonts/{}.font.json"])",
          EXPORT_UI_OFL,
          EXPORT_UI_RASTER,
          next
        ));
        std::string interId = {};
        const core::result<export_report> ran =
          export_ui_run(loaded, outputDir, interId, export_ui_distribution(directory));
        CONJURE_REQUIRE_OK(ran);

        const std::string library = core::dynamic_library::decorate_name("conjure_freetype");
        CHECK(std::filesystem::is_regular_file(outputDir / library));
        CHECK(export_ui_manifest(outputDir).find(interId) == std::string::npos);
        REQUIRE(ran.value().notes.size() == 1);
        const std::string &note = ran.value().notes.front();
        CAPTURE(note);
        constexpr std::string_view NEEDS = "'assets://fonts/names.font.json' needs the runtime component 'freetype'";
        CHECK(note.find(NEEDS) != std::string::npos);
        CHECK(note.ends_with(std::format("it is a fallback of '{}'", EXPORT_UI_TITLE)));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("export_pipeline - the notes name the text node or the font that uses the engine font, before "
              "ui.engine_font_fallback") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_engine_font_named");
        const std::filesystem::path outputDir = directory.path() / "out";
        std::string reason = {};
        usize expectedNotes = 2;
        SUBCASE("a text node") {
            // Another label draws with the title font, the default, which has a note of its own.
            static_cast<void>(export_ui_project(
              directory,
              EXPORT_UI_INTER,
              EXPORT_UI_TITLE,
              "assets://ui/game.uiregistry.json",
              true
            ));
            export_ui_font(directory, "title", std::format("{}, {}", EXPORT_UI_OFL, EXPORT_UI_RASTER));
            reason = std::format("node 'Score' of '{}' names it", EXPORT_UI_DOCUMENT);
            expectedNotes = 3;
        }
        SUBCASE("a text node, beside one that uses it as the default font") {
            static_cast<void>(export_ui_project(
              directory,
              EXPORT_UI_INTER,
              EXPORT_UI_INTER,
              "assets://ui/game.uiregistry.json",
              true
            ));
            export_ui_font(directory, "title", std::format("{}, {}", EXPORT_UI_OFL, EXPORT_UI_RASTER));
            reason = std::format("node 'Score' of '{}' names it", EXPORT_UI_DOCUMENT);
        }
        SUBCASE("a fallback list") {
            static_cast<void>(export_ui_project(directory, EXPORT_UI_TITLE, ""));
            export_ui_font(
              directory,
              "title",
              std::format(R"({}, {}, "fallback": ["{}"])", EXPORT_UI_OFL, EXPORT_UI_RASTER, EXPORT_UI_INTER)
            );
            reason = std::format("it is a fallback of '{}'", EXPORT_UI_TITLE);
        }
        // With the setting on, both games would hold the engine font for it alone; the note names what else uses it.
        const project loaded = export_ui_with_engine_fallback(directory);
        std::string interId = {};
        const core::result<export_report> ran =
          export_ui_run(loaded, outputDir, interId, export_ui_distribution(directory));
        CONJURE_REQUIRE_OK(ran);
        const std::vector<std::string> &notes = ran.value().notes;
        REQUIRE(notes.size() == expectedNotes);
        const std::string &pack = notes[expectedNotes - 2];
        const std::string &component = notes[expectedNotes - 1];
        CAPTURE(pack);
        CAPTURE(component);
        CHECK(pack.starts_with(std::format("'{}' (", EXPORT_UI_INTER)));
        CHECK(pack.ends_with(std::format("is in the pack because {}", reason)));
        CHECK(component.find(std::format("'{}' needs the runtime component 'freetype'", EXPORT_UI_INTER))
          != std::string::npos);
        CHECK(component.ends_with(std::format(": {}", reason)));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("export_pipeline - no note gives a fallback list or ui.engine_font_fallback as the reason for a font "
              "that a label or assets.always_include names") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_named_font");
        const std::filesystem::path outputDir = directory.path() / "out";
        core::result<export_report> ran = export_report();
        std::string interId = {};
        SUBCASE("a fallback that another label names") {
            // Score draws with the main font, whose fallback is the title font; Lives names the title font itself.
            static_cast<void>(export_ui_project(directory, "assets://fonts/main.font.json", ""));
            const std::filesystem::path documentFile = directory.path() / "project" / "assets" / "ui" / "hud.ui.json";
            std::string document = file_text(documentFile);
            constexpr std::string_view CHILDREN = R"("children": [)";
            const usize at = document.find(CHILDREN);
            REQUIRE(at != std::string::npos);
            document.insert(at + CHILDREN.size(), std::format(
              R"({{"id": 3, "type": "label", "name": "Lives", "text": "Lives 3", "size": 24, "font": "{}"}}, )",
              EXPORT_UI_TITLE
            ));
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/ui/hud.ui.json", document));
            export_ui_font(
              directory,
              "main",
              std::format(R"({}, {}, "fallback": ["{}"])", EXPORT_UI_OFL, EXPORT_UI_RASTER, EXPORT_UI_TITLE)
            );
            const core::result<project> loaded = project::load(directory.path() / "project");
            CONJURE_REQUIRE_OK(loaded);
            ran = export_ui_run(loaded.value(), outputDir, interId, export_ui_distribution(directory));
        }
        SUBCASE("a fallback that assets.always_include lists") {
            static_cast<void>(export_ui_project(directory, "assets://fonts/main.font.json", ""));
            export_ui_font(
              directory,
              "main",
              std::format(R"({}, {}, "fallback": ["{}"])", EXPORT_UI_OFL, EXPORT_UI_RASTER, EXPORT_UI_TITLE)
            );
            std::string text = file_text(directory.path() / "project" / "project.cnjr");
            constexpr std::string_view SECTION = R"("ui": {)";
            const usize at = text.find(SECTION);
            REQUIRE(at != std::string::npos);
            text.insert(at, std::format(R"("assets": {{"always_include": ["{}"]}}, )", EXPORT_UI_TITLE));
            CONJURE_REQUIRE_OK(directory.write_text("project/project.cnjr", text));
            const core::result<project> loaded = project::load(directory.path() / "project");
            CONJURE_REQUIRE_OK(loaded);
            ran = export_ui_run(loaded.value(), outputDir, interId, export_ui_distribution(directory));
        }
        SUBCASE("the engine font with the setting on") {
            static_cast<void>(export_ui_project(
              directory,
              EXPORT_UI_INTER,
              EXPORT_UI_TITLE,
              "assets://ui/game.uiregistry.json",
              true
            ));
            export_ui_font(directory, "title", std::format("{}, {}", EXPORT_UI_OFL, EXPORT_UI_RASTER));
            const project loaded = export_ui_with_engine_fallback(directory);
            ran = export_ui_run(loaded, outputDir, interId, export_ui_distribution(directory));
        }
        CONJURE_REQUIRE_OK(ran);
        // The component is needed, and nothing says that a change of the list or the setting would drop it.
        REQUIRE_FALSE(ran.value().notes.empty());
        bool freetype = false;
        for (const std::string &note : ran.value().notes) {
            CAPTURE(note);
            freetype = freetype || note.find("needs the runtime component 'freetype'") != std::string::npos;
            CHECK(note.find("is a fallback of") == std::string::npos);
            CHECK(note.find("engine_font_fallback") == std::string::npos);
        }
        CHECK(freetype);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("export_pipeline - ui.engine_font_fallback ships the engine font and conjure_freetype beside a RASTER "
              "family") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_engine_fallback");
        const std::filesystem::path outputDir = directory.path() / "out";
        static_cast<void>(export_ui_project(directory, EXPORT_UI_TITLE, ""));
        export_ui_font(directory, "title", std::format("{}, {}", EXPORT_UI_OFL, EXPORT_UI_RASTER));
        const project loaded = export_ui_with_engine_fallback(directory);
        std::string interId = {};
        const core::result<export_report> ran =
          export_ui_run(loaded, outputDir, interId, export_ui_distribution(directory));
        CONJURE_REQUIRE_OK(ran);

        CHECK(export_ui_manifest(outputDir).find(interId) != std::string::npos);
        const std::string library = core::dynamic_library::decorate_name("conjure_freetype");
        CHECK(std::filesystem::is_regular_file(outputDir / library));
        CHECK(
          file_text(outputDir / export_pipeline::NOTICES_FILE_NAME)
          == std::format("{}\n{}", EXPORT_UI_BASE_NOTICES, EXPORT_UI_FREETYPE_NOTICES)
        );
        CHECK(
          file_text(outputDir / export_pipeline::CONTENT_NOTICES_FILE_NAME).find(EXPORT_UI_INTER) != std::string::npos
        );
        // One note says why the engine font is in the pack and one why FreeType ships; both name the setting.
        REQUIRE(ran.value().notes.size() == 2);
        CHECK(ran.value().notes[0].starts_with(std::format("'{}' (", EXPORT_UI_INTER)));
        CHECK(ran.value().notes[1].starts_with(library));
        for (const std::string &note : ran.value().notes) {
            CAPTURE(note);
            CHECK(note.ends_with("project.cnjr ui.engine_font_fallback is true"));
        }

        // The game holds the engine font from its start, so the setting it ships finds the font in its pack.
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        CHECK(exported.value().description().ui.engineFontFallback);
        CHECK(exported.value().description().ui.defaultFont.empty());
        application cooked(project_desc(std::move(exported).value(), 0));
        CONJURE_REQUIRE_OK(cooked.initialise());
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(cooked.context().assets);
        const std::optional<assets::asset_id> inter = assets.find(EXPORT_UI_INTER);
        REQUIRE(inter.has_value());
        CHECK(assets.state_of(*inter) == assets::asset_state::LOADED);
        export_ui_draw(cooked);
        cooked.shutdown();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("export_pipeline - ui.engine_font_fallback adds nothing to a game with no other font, whose project.json "
              "leaves it off") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_engine_fallback_unused");
        const std::filesystem::path outputDir = directory.path() / "out";
        std::string interId = {};
        SUBCASE("no font at all") {
            constexpr std::string_view SETTINGS = R"("ui": {"engine_font_fallback": true})";
            const project loaded = engine_test::write_project(directory.path() / "project", "no_font", {}, SETTINGS);
            REQUIRE(loaded.description().ui.engineFontFallback);
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "gold:10"));
            const core::result<export_report> ran =
              export_ui_run(loaded, outputDir, interId, export_ui_distribution(directory));
            CONJURE_REQUIRE_OK(ran);
            CHECK(ran.value().notes.empty());
            CHECK(export_ui_manifest(outputDir).find(interId) == std::string::npos);
            CHECK_FALSE(std::filesystem::exists(outputDir / core::dynamic_library::decorate_name("conjure_freetype")));
        }
        SUBCASE("the engine font alone, as the default") {
            static_cast<void>(export_ui_project(directory, "", EXPORT_UI_INTER));
            const project loaded = export_ui_with_engine_fallback(directory);
            const core::result<export_report> ran = export_ui_run(loaded, outputDir, interId);
            CONJURE_REQUIRE_OK(ran);
            REQUIRE(ran.value().notes.size() == 1);
            CHECK(ran.value().notes.front().find("project.cnjr ui.default_font names it") != std::string::npos);
        }
        const core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        CHECK_FALSE(exported.value().description().ui.engineFontFallback);
    }

    TEST_CASE("export_pipeline - a cooked game whose listed conjure_freetype is of another build does not start, "
              "naming the file and both identities") {
        log_capture logs = {};
        // The refused start is logged.
        logs.allow_errors();
        temp_directory directory("engine_export_ui_freetype_altered");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, "", EXPORT_UI_INTER);
        const std::filesystem::path distribution = export_ui_distribution(directory);
        std::string interId = {};
        CONJURE_REQUIRE_OK(export_ui_run(loaded, outputDir, interId, distribution));

        // The listed file becomes a build of the component with another interface hash. The listing keeps the
        // exported identity: this build does not enforce runtime loading, so the engine's identity check refuses it.
        const std::string library = core::dynamic_library::decorate_name("conjure_freetype");
        std::error_code copyError = {};
        std::filesystem::copy_file(
          CONJURE_TEST_FREETYPE_ALTERED_COMPONENT,
          outputDir / library,
          std::filesystem::copy_options::overwrite_existing,
          copyError
        );
        REQUIRE_FALSE(copyError);
        const std::string expected = export_ui_component_hash(core::executable_directory() / library);
        const std::string found = export_ui_component_hash(outputDir / library);
        REQUIRE(expected != found);

        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        REQUIRE(export_ui_freetype_listing(exported.value()).has_value());
        application cooked(project_desc(std::move(exported).value(), 0));
        const core::result<void> started = cooked.initialise();
        CONJURE_CHECK_ERROR(started, engine_error::RUNTIME_COMPONENT_FAILED);
        REQUIRE_FALSE(started.has_value());
        const std::string &message = started.get_error().message();
        CAPTURE(message);
        const std::string fileLine =
          std::format("runtime component 'freetype' did not load from '{}'", (outputDir / library).generic_string());
        CHECK(message.find(fileLine) != std::string::npos);
        CHECK(message.find("FONT_RASTERISER_MISMATCH") != std::string::npos);
        CHECK(message.find(found) != std::string::npos);
        CHECK(message.find(expected) != std::string::npos);
    }

    TEST_CASE("export_pipeline - a later export into the folder removes the component and the content notices it no "
              "longer ships") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_freetype_stale");
        const std::filesystem::path outputDir = directory.path() / "out";
        const std::filesystem::path distribution = export_ui_distribution(directory);
        const std::string library = core::dynamic_library::decorate_name("conjure_freetype");
        const std::filesystem::path contentNotices = outputDir / export_pipeline::CONTENT_NOTICES_FILE_NAME;
        std::string interId = {};
        const project dynamic = export_ui_project(directory, "", EXPORT_UI_INTER);
        CONJURE_REQUIRE_OK(export_ui_run(dynamic, outputDir, interId, distribution));
        REQUIRE(std::filesystem::is_regular_file(outputDir / library));
        REQUIRE(std::filesystem::is_regular_file(contentNotices));

        // The same folder now receives a game with no UI: nothing optional ships, and step 2 cleared what the first
        // export left.
        const project plain = engine_test::write_project(directory.path() / "plain", "no_ui");
        CONJURE_REQUIRE_OK(directory.write_text("plain/assets/data/notes.bytes", "gold:10"));
        const core::result<export_report> ran = export_ui_run(plain, outputDir, interId, distribution);
        CONJURE_REQUIRE_OK(ran);
        CHECK(ran.value().notes.empty());
        CHECK_FALSE(std::filesystem::exists(outputDir / library));
        CHECK_FALSE(std::filesystem::exists(contentNotices));
        CHECK(file_text(outputDir / export_pipeline::NOTICES_FILE_NAME) == EXPORT_UI_BASE_NOTICES);
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        CHECK_FALSE(export_ui_freetype_listing(exported.value()).has_value());
    }

    TEST_CASE("export_pipeline - a runtime component whose library or notices the distribution lacks fails step 5") {
        log_capture logs = {};
        temp_directory directory("engine_export_ui_freetype_missing");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = export_ui_project(directory, "", EXPORT_UI_INTER);
        const std::filesystem::path distribution = export_ui_distribution(directory);
        std::string missing = {};
        SUBCASE("the library") {
            missing = core::dynamic_library::decorate_name("conjure_freetype");
        }
        SUBCASE("the notices") {
            missing = "THIRD_PARTY_NOTICES.freetype.txt";
        }
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(distribution / missing, error));
        std::string interId = {};
        const core::result<export_report> ran = export_ui_run(loaded, outputDir, interId, distribution);

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string &message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("copy_runtime") != std::string::npos);
        CHECK(message.find("'freetype'") != std::string::npos);
        CHECK(message.find(std::format("'{}'", missing)) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir / "project.json"));
    }

    TEST_CASE("export_pipeline - runtime_component_files names each component's library, then its notices") {
        // The files step 5 needs from a distribution directory for a game that uses each component: the editor holds
        // its player folder to them (command_support.cpp, player_entries).
        const std::vector<std::string> files = export_pipeline::runtime_component_files();
        CHECK(files.size() % 2 == 0);
        const std::vector<std::string> freetype = {
            core::dynamic_library::decorate_name("conjure_freetype"),
            "THIRD_PARTY_NOTICES.freetype.txt",
        };
        const auto at = std::search(files.begin(), files.end(), freetype.begin(), freetype.end());
        CHECK(at != files.end());
    }
}

// The export test of docs/design/19_ui_system.md 21.4 on the HUD fixture tests/assets/projects/ui_hud: its label has
// no font, so project.json's ui.default_font (Inter, DYNAMIC) is cooked into the pack and conjure_freetype ships with
// FreeType's credit. The exported folder boots in process with the renderer on the null device; a cooked game's only
// asset source is its pack, so the label's text can come only from the pack's font programs. It shows the registered
// HUD, the renderer receives the glyph pool's pages, and the frontend's draw data, which a GAME UI list copies,
// rasterised by soft_raster with those pages, match the reference picture of "Score 120"
// (tests/engine/data/ui_export/score_120.jxl). The CLR-free case gives Score the default 120 in its copy of the
// document; the [dotnet][slow] case builds the fixture's scripts, whose ScoreProbe writes Score = 120 in OnCreate
// over the document's 0, and boots the export on the real CLR. The renderer's ui_pass draws the same draw data
// (tests/renderer/test_ui_pass.cpp).

namespace {

    constexpr std::string_view EXPORT_HUD_DOCUMENT = "assets://ui/hud.ui.json";
    constexpr std::string_view EXPORT_HUD_SCORE_DEFAULT =
      R"("name": "Score", "kind": "INT", "direction": "in", "default": 0)";

    /// <summary>
    /// Copies the HUD fixture into "project" of 'directory'; with 'scoreDefault' the copy's document gives Score that
    /// default instead of 0.
    /// </summary>
    [[nodiscard]] std::filesystem::path export_hud_copy(
      const temp_directory &directory,
      std::optional<i32> scoreDefault
    ) {
        const std::filesystem::path projectDir = directory.path() / "project";
        std::error_code copyError = {};
        std::filesystem::copy(
          repo_asset("projects/ui_hud"),
          projectDir,
          std::filesystem::copy_options::recursive,
          copyError
        );
        REQUIRE_FALSE(copyError);
        if (scoreDefault.has_value()) {
            const std::filesystem::path document = projectDir / "assets" / "ui" / "hud.ui.json";
            std::string text = file_text(document);
            const usize at = text.find(EXPORT_HUD_SCORE_DEFAULT);
            REQUIRE(at != std::string::npos);
            text.replace(
              at,
              EXPORT_HUD_SCORE_DEFAULT.size(),
              std::format(R"("name": "Score", "kind": "INT", "direction": "in", "default": {})", *scoreDefault)
            );
            std::ofstream stream(document, std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << text;
        }
        return projectDir;
    }

    /// <summary>
    /// The stand-in distribution folder of export_ui_distribution() with the build's own licence notices, so the
    /// exported THIRD_PARTY_NOTICES.txt is the one a game ships.
    /// </summary>
    [[nodiscard]] std::filesystem::path export_hud_distribution(const temp_directory &directory) {
        const std::filesystem::path distribution = export_ui_distribution(directory);
        for (const std::string_view name : {"THIRD_PARTY_NOTICES.txt", "THIRD_PARTY_NOTICES.freetype.txt"}) {
            CAPTURE(name);
            std::error_code copyError = {};
            std::filesystem::copy_file(
              core::executable_directory() / name,
              distribution / name,
              std::filesystem::copy_options::overwrite_existing,
              copyError
            );
            REQUIRE_FALSE(copyError);
        }
        return distribution;
    }

    /// <summary>
    /// The relative paths of every file below 'root' whose name ends in 'suffix'.
    /// </summary>
    [[nodiscard]] std::vector<std::string> export_hud_files_ending(
      const std::filesystem::path &root,
      std::string_view suffix
    ) {
        std::vector<std::string> found = {};
        for (const std::filesystem::directory_entry &entry : std::filesystem::recursive_directory_iterator(root)) {
            const std::string name = entry.path().filename().generic_string();
            if (entry.is_regular_file() && name.ends_with(suffix)) {
                found.push_back(std::filesystem::relative(entry.path(), root).generic_string());
            }
        }
        return found;
    }

    /// <summary>
    /// What 21.4 asks of the exported folder and its pack: the engine family cooked with its font programs and no
    /// font file of its own, no loose engine file, conjure_freetype with FreeType's credit, and the note that names
    /// the label and ui.default_font.
    /// </summary>
    void export_hud_check_folder(const std::filesystem::path &outputDir, const export_report &report) {
        core::vfs::native_file_system files(outputDir / "cooked", true);
        assets::pack_reader pack = {};
        CONJURE_REQUIRE_OK(pack.open(files, "content.cpak"));
        const assets::pack_toc_entry *inter = pack.find_by_name(EXPORT_UI_INTER);
        REQUIRE(inter != nullptr);
        const std::filesystem::path fonts = core::executable_directory() / "engine" / "fonts";
        const std::filesystem::path face = fonts / "inter" / "Inter-Regular.ttf";
        std::error_code sizeError = {};
        const u64 regularFace = static_cast<u64>(std::filesystem::file_size(face, sizeError));
        REQUIRE_FALSE(sizeError);
        CHECK(inter->blobSize > regularFace);
        CHECK(pack.find_by_name(EXPORT_HUD_DOCUMENT) != nullptr);
        for (const assets::pack_toc_entry &entry : pack.toc()) {
            const std::string_view name = pack.name_of(entry);
            CAPTURE(name);
            CHECK_FALSE(name.ends_with(".ttf"));
            CHECK(entry.type != assets::make_asset_type_id(text::FONT_FILE_TYPE_NAME));
        }

        CHECK_FALSE(std::filesystem::exists(outputDir / "engine"));
        CHECK(export_hud_files_ending(outputDir, ".ttf").empty());
        CHECK(std::filesystem::is_regular_file(outputDir / core::dynamic_library::decorate_name("conjure_freetype")));
        const std::string notices = file_text(outputDir / export_pipeline::NOTICES_FILE_NAME);
        CHECK(notices.find("The FreeType Project") != std::string::npos);

        REQUIRE_FALSE(report.notes.empty());
        const std::string node = std::format("node 'ScoreLabel' of '{}'", EXPORT_HUD_DOCUMENT);
        CHECK(report.notes[0].find(EXPORT_UI_INTER) != std::string::npos);
        CHECK(report.notes[0].find(node) != std::string::npos);
        CHECK(report.notes[0].find("ui_hud.cnjr ui.default_font") != std::string::npos);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // The size the exported game's HUD is drawn at, and soft_raster's ids of the first page of the glyph pool and of
    // the default font.
    constexpr u32 EXPORT_HUD_WIDTH = 960;
    constexpr u32 EXPORT_HUD_HEIGHT = 540;
    constexpr u64 EXPORT_HUD_PAGE_BASE = 0x100;
    constexpr u64 EXPORT_HUD_FONT_PAGE_BASE = 0x10000;

    /// <summary>
    /// Shows the registered HUD of a booted export, steps until a frame paints nothing new (every glyph is in the
    /// pool) and draws the GAME context's draw data with soft_raster. The HUD's text is in 'textMaterial': of a
    /// DYNAMIC font from the pool, or of an SDF font from the font's own pages.
    /// </summary>
    [[nodiscard]] core::image export_hud_picture(application &cooked, ui::draw_material textMaterial) {
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(cooked.context().ui);
        const ui::instance_handle hud = runtime.find_registered(ui::GAME_CONTEXT, "Hud");
        REQUIRE(hud.is_valid());
        CONJURE_REQUIRE_OK(runtime.show_screen(hud));
        CONJURE_REQUIRE_OK(cooked.step_frame());
        bool settled = false;
        for (u32 frame = 0; frame < 8 && !settled; ++frame) {
            const u64 paints = runtime.counters().paintsRun;
            CONJURE_REQUIRE_OK(cooked.step_frame());
            settled = runtime.counters().paintsRun == paints;
        }
        REQUIRE(settled);

        // A headless runtime on the null device has no picture for a GAME list (no swapchain without a real window,
        // no off-screen target on that device), so the renderer gets no list to read back; its extraction still hands
        // the renderer every glyph page the text draws from, and the list would be a copy of these draw data.
        const renderer_subsystem &rendering = CONJURE_REQUIRE_NOT_NULL(renderer_subsystem::find(cooked.subsystems()));
        const text::glyph_pool &pool = runtime.glyph_pool();
        const bool dynamic = textMaterial == ui::draw_material::COVERAGE_TEXT;
        REQUIRE((pool.page_count() > 0) == dynamic);
        for (u32 page = 0; page < pool.page_count(); ++page) {
            CAPTURE(page);
            CHECK(rendering.ui_glyph_page(static_cast<u16>(page)).is_valid());
        }
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(cooked.context().assets);
        const std::optional<assets::asset_id> defaultFont =
          assets.find(CONJURE_REQUIRE_NOT_NULL(cooked.context().project).description().ui.defaultFont);
        REQUIRE(defaultFont.has_value());
        const text::font_family &font =
          CONJURE_REQUIRE_NOT_NULL(assets.bind<text::font_family>(*defaultFont).get());
        const text::glyph_atlas atlas(font);
        const ui_subsystem &gameUi = CONJURE_REQUIRE_NOT_NULL(ui_subsystem::find(cooked.subsystems()));
        REQUIRE((atlas.page_count() > 0) == !dynamic);
        for (u32 page = 0; page < atlas.page_count(); ++page) {
            CAPTURE(page);
            CHECK(gameUi.font_page(font.identity(), static_cast<u16>(page)).is_valid());
        }

        const ui::draw_data &painted = CONJURE_REQUIRE_NOT_NULL(runtime.draw_data_of(ui::GAME_CONTEXT));
        conjure::testing::raster_draw_list list = {};
        for (const ui::draw_vertex &vertex : painted.vertices) {
            list.vertices.push_back({vertex.position.x, vertex.position.y, vertex.uv.x, vertex.uv.y, vertex.colour});
        }
        list.indices = painted.indices;
        conjure::testing::raster_draw_list withoutText = {};
        u32 textCommands = 0;
        for (const ui::draw_command &command : painted.commands) {
            conjure::testing::raster_command converted = {
              .clip = {command.clip.min.x, command.clip.min.y, command.clip.max.x, command.clip.max.y},
              .firstIndex = command.firstIndex,
              .indexCount = command.indexCount,
            };
            switch (command.material) {
                case ui::draw_material::SOLID:
                    converted.material = conjure::testing::raster_material::SOLID;
                    break;
                case ui::draw_material::COVERAGE_TEXT:
                    converted.material = conjure::testing::raster_material::COVERAGE;
                    converted.texture = EXPORT_HUD_PAGE_BASE + command.glyphs.page;
                    CHECK(command.glyphs.from == ui::glyph_page_ref::source::DYNAMIC_POOL);
                    ++textCommands;
                    break;
                case ui::draw_material::SDF_TEXT:
                    converted.material = conjure::testing::raster_material::SDF;
                    converted.texture = EXPORT_HUD_FONT_PAGE_BASE + command.glyphs.page;
                    REQUIRE(command.effect < painted.effects.size());
                    converted.edgeGain = painted.effects[command.effect].edgeGain;
                    CHECK(command.glyphs.from == ui::glyph_page_ref::source::FONT_PAGE);
                    CHECK(command.glyphs.family == font.identity());
                    ++textCommands;
                    break;
                case ui::draw_material::IMAGE:
                    FAIL_CHECK("the HUD draws no texture");
                    break;
            }
            list.commands.push_back(converted);
            if (command.material == textMaterial) {
                continue;
            }
            CHECK(command.material == ui::draw_material::SOLID);
            withoutText.commands.push_back(converted);
        }
        CHECK(textCommands > 0);
        withoutText.vertices = list.vertices;
        withoutText.indices = list.indices;

        conjure::testing::soft_raster raster(EXPORT_HUD_WIDTH, EXPORT_HUD_HEIGHT);
        for (u32 page = 0; page < pool.page_count(); ++page) {
            raster.add_texture({
              EXPORT_HUD_PAGE_BASE + page,
              text::GLYPH_POOL_PAGE_SIZE,
              text::GLYPH_POOL_PAGE_SIZE,
              pool.page_pixels(static_cast<u16>(page)).data(),
              conjure::testing::raster_texture_format::R8,
            });
        }
        for (u32 page = 0; page < atlas.page_count(); ++page) {
            raster.add_texture({
              EXPORT_HUD_FONT_PAGE_BASE + page,
              atlas.page_size(),
              atlas.page_size(),
              atlas.page_pixels(static_cast<u16>(page)).data(),
              conjure::testing::raster_texture_format::R8,
            });
        }
        raster.clear({0, 0, 0, 255});
        const conjure::testing::raster_stats drawn = raster.draw(list);
        CHECK(drawn.unknownTextures == 0);
        CHECK(drawn.outOfRangeTriangles == 0);
        CHECK(drawn.rejectedCommands == 0);
        core::image picture = raster.to_image();

        // The text put ink on the picture: "Score 120" is 20 pixels high in it.
        conjure::testing::soft_raster plain(EXPORT_HUD_WIDTH, EXPORT_HUD_HEIGHT);
        plain.clear({0, 0, 0, 255});
        CHECK(plain.draw(withoutText).rejectedCommands == 0);
        const core::image background = plain.to_image();
        u32 inked = 0;
        for (u32 y = 0; y < EXPORT_HUD_HEIGHT; ++y) {
            for (u32 x = 0; x < EXPORT_HUD_WIDTH; ++x) {
                inked += picture.pixel(x, y) == background.pixel(x, y) ? 0u : 1u;
            }
        }
        CHECK(inked > 200);
        return picture;
    }

    /// <summary>
    /// Boots the exported folder in process at the HUD's size with the renderer on the null device ('scripting'
    /// configures the script runtime and the scripting bindings are added as the runtime adds them, so the script's
    /// ui_* entries are filled; null runs no script) and draws the HUD (export_hud_picture).
    /// </summary>
    [[nodiscard]] core::image export_hud_boot(
      const std::filesystem::path &outputDir,
      ui::draw_material textMaterial,
      void (*scripting)(engine_config &config)
    ) {
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        application_desc desc = project_desc(std::move(exported).value(), 0);
        desc.config.window.width = EXPORT_HUD_WIDTH;
        desc.config.window.height = EXPORT_HUD_HEIGHT;
        engine_test::enable_null_rendering(desc.config);
        if (scripting != nullptr) {
            scripting(desc.config);
        }
        application cooked(std::move(desc));
#if CONJURE_ENGINE_TEST_HAS_DOTNET
        if (scripting != nullptr) {
            cooked.add_subsystem(std::make_unique<bindings::scripting_bindings_subsystem>());
        }
#endif
        CONJURE_REQUIRE_OK(cooked.initialise());
        core::image picture = export_hud_picture(cooked, textMaterial);
        cooked.shutdown();
        return picture;
    }

    /// <summary>
    /// Checks the HUD the exported folder draws (export_hud_boot) against the reference picture of "Score 120" under
    /// the UI limits before writing any pictures. Check the pixels again after a successful read or update.
    /// </summary>
    void export_hud_check_picture(
      const std::filesystem::path &outputDir,
      void (*scripting)(engine_config &config) = nullptr
    ) {
        const core::image picture = export_hud_boot(outputDir, ui::draw_material::COVERAGE_TEXT, scripting);
        conjure::testing::golden_options options = {};
        options.referenceRoot = std::filesystem::path(CONJURE_ENGINE_TEST_DATA_DIR);
        options.backendName = "score_120";
        constexpr auto limits = conjure::testing::UI_GOLDEN_LIMITS;
        options.channelTolerance = limits.channelTolerance;
        options.maxMismatchFraction =
          static_cast<f32>(limits.maxMismatchedPixels) / static_cast<f32>(EXPORT_HUD_WIDTH * EXPORT_HUD_HEIGHT);
        options.maxMeanAbsoluteError = limits.maxMeanAbsoluteError;
        options.requireUiLimits = true;
        const conjure::testing::golden_result verdict =
          conjure::testing::golden_image::compare("ui_export", picture, options);
        CHECK_MESSAGE(verdict.passed, verdict.message);
        if (!verdict.passed) {
            return;
        }
        // The reference is tagged sRGB, so the decoder hands its samples over untouched.
        const core::result<renderer::texture_asset> reference =
          renderer::texture_asset::load_from_file(verdict.referencePath, renderer::texture_colour_space::SRGB, false);
        CONJURE_REQUIRE_OK(reference);
        const renderer::texture_mip &top = reference.value().mips().front();
        REQUIRE(top.width == picture.width());
        REQUIRE(top.height == picture.height());
        core::image expected(top.width, top.height);
        REQUIRE(top.pixels.size() == expected.pixels().size());
        std::copy(top.pixels.begin(), top.pixels.end(), expected.pixels().begin());
        const auto errors = conjure::testing::compare_ui_images(expected, picture, limits, true);
        CHECK(errors.meanAbsoluteError <= limits.maxMeanAbsoluteError);
        CHECK(errors.alphaMeanAbsoluteError <= limits.maxMeanAbsoluteError);
        CHECK_MESSAGE(errors.largestCluster <= limits.maxCluster, errors.message);
    }
#endif
}

TEST_SUITE("engine/export") {

    TEST_CASE("export_pipeline - the HUD fixture exports a game that draws Score 120 from its pack") {
        log_capture logs = {};
        temp_directory directory("engine_export_hud");
        const std::filesystem::path projectDir = export_hud_copy(directory, 120);
        core::result<project> loaded = project::load(projectDir);
        CONJURE_REQUIRE_OK(loaded);
        const std::filesystem::path outputDir = directory.path() / "out";
        const std::filesystem::path distribution = export_hud_distribution(directory);
        std::string interId = {};
        const core::result<export_report> ran = export_ui_run(loaded.value(), outputDir, interId, distribution);
        CONJURE_REQUIRE_OK(ran);
        export_hud_check_folder(outputDir, ran.value());
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        export_hud_check_picture(outputDir);
#endif
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("export_pipeline - the HUD fixture in an SDF font exports a game that draws from the pages in its pack") {
        log_capture logs = {};
        temp_directory directory("engine_export_hud_sdf");
        const std::filesystem::path projectDir = export_hud_copy(directory, 120);
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/fonts/hud.font.json",
          R"({"format": "conjure.font", "version": 1, "faces": {"regular": "hud.ttf"},
          "licence": {"type": "OFL-1.1", "file": "OFL.txt"},
          "render": {"mode": "SDF", "sdf": {"bakeEmPx": 32, "spreadPx": 6}}, "glyphs": {"sets": ["BASIC_LATIN"]}})"
        ));
        const std::filesystem::path inter = core::executable_directory() / "engine" / "fonts" / "inter";
        const std::filesystem::path fonts = projectDir / "assets" / "fonts";
        std::error_code copyError = {};
        std::filesystem::copy_file(inter / "Inter-Regular.ttf", fonts / "hud.ttf", copyError);
        REQUIRE_FALSE(copyError);
        std::filesystem::copy_file(inter / "LICENSE.txt", fonts / "OFL.txt", copyError);
        REQUIRE_FALSE(copyError);
        std::string settings = file_text(projectDir / "ui_hud.cnjr");
        const usize at = settings.find(EXPORT_UI_INTER);
        REQUIRE(at != std::string::npos);
        settings.replace(at, EXPORT_UI_INTER.size(), "assets://fonts/hud.font.json");
        CONJURE_REQUIRE_OK(directory.write_text("project/ui_hud.cnjr", settings));

        core::result<project> loaded = project::load(projectDir);
        CONJURE_REQUIRE_OK(loaded);
        const std::filesystem::path outputDir = directory.path() / "out";
        const std::filesystem::path distribution = export_hud_distribution(directory);
        std::string interId = {};
        CONJURE_REQUIRE_OK(export_ui_run(loaded.value(), outputDir, interId, distribution));
        static_cast<void>(export_hud_boot(outputDir, ui::draw_material::SDF_TEXT, nullptr));
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
#endif

#if CONJURE_ENGINE_TEST_HAS_DOTNET && defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE(
      "export_pipeline - the HUD fixture's script writes Score = 120 and the exported game draws it [dotnet][slow]"
      * doctest::timeout(DOTNET_SUBCASE_SECONDS)
    ) {
        // The export builds the fixture's scripts with the real dotnet over copies of the engine's managed projects
        // (stage_engine_managed); the exported folder then boots on the real CLR from its own managed folder.
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        temp_directory directory("engine_export_hud_dotnet");
        const std::filesystem::path bootstrap = stage_engine_managed(directory);
        const std::filesystem::path projectDir = export_hud_copy(directory, std::nullopt);
        const std::filesystem::path scriptsProject = projectDir / "Game.csproj";
        REQUIRE_MESSAGE(
          std::filesystem::is_regular_file(scriptsProject),
          "tests/assets/projects/ui_hud/Game.csproj is missing"
        );
        core::result<project> loaded = project::load(projectDir);
        CONJURE_REQUIRE_OK(loaded);
        const std::filesystem::path outputDir = directory.path() / "out";
        const std::filesystem::path distribution = export_hud_distribution(directory);
        CONJURE_REQUIRE_OK(directory.write_text("dist/shaders/index.json", "{}"));   // an export without is refused
        const core::result<export_report> ran =
          export_managed(loaded.value(), false, bootstrap, scriptsProject, outputDir, {}, distribution);
        REQUIRE_MESSAGE(ran.has_value(), ran.get_error().to_string());
        CHECK(ran.value().managedPublished);
        REQUIRE(std::filesystem::is_regular_file(outputDir / "managed" / "Game.dll"));

        export_hud_check_picture(outputDir, [](engine_config &config) {
            config.scripting.enabled = true;
            config.scripting.required = true;
            config.scripting.useNullHost = false;
            config.scripting.hotReload = false;
        });
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
#endif
}

namespace {

    // The module.json of a plugin that ships a content folder and no code.
    constexpr std::string_view STEPWISE_CONTENT_PLUGIN =
      R"({"schema": 1, "name": "extras", "version": "1.0.0", "kind": "plugin", "engine": "*", "content": ["content"]})";

    /// <summary>
    /// A module consumer that refuses the module 'refuses' and says that something still uses the module 'keeps'
    /// after it left. A manifest-only plugin then fails its load, or ends FAULTED, without a binary of its own.
    /// </summary>
    class awkward_consumer final : public modules::module_consumer {
        public:
            modules::module_id refuses = {};
            modules::module_id keeps = {};

        public:
            awkward_consumer() = default;
            ~awkward_consumer() override = default;

        public:
            [[nodiscard]] core::string_id name() const noexcept override {
                return core::string_id("test.awkward");
            }

            [[nodiscard]] core::result<void> validate(
              modules::module_id id,
              const modules::module_registration_set &,
              const modules::module_registry &
            ) override {
                if (refuses.is_valid() && id == refuses) {
                    return core::make_error(engine_error::BAD_ARGUMENTS, "the rebuilt plugin is broken");
                }
                return {};
            }

            void attach(
              modules::module_id,
              modules::module_context &,
              const modules::module_registration_set &
            ) override {}

            [[nodiscard]] core::result<void> can_detach(modules::module_id, modules::unload_policy) override {
                return {};
            }

            void detach(modules::module_id, modules::reload_context *) override {}
            void restore(modules::module_id, const modules::reload_context &) override {}

            [[nodiscard]] u32 live_use_count(modules::module_id id) const override {
                return keeps.is_valid() && id == keeps ? 1 : 0;
            }
    };

    // A second one, for the cases that load a plugin while an export runs.
    constexpr std::string_view STEPWISE_LATER_PLUGIN =
      R"({"schema": 1, "name": "later", "version": "1.0.0", "kind": "plugin", "engine": "*", "content": ["content"]})";

    /// <summary>
    /// The settings of an export that runs no tool: steps 2, 4 and 6 do the work, and step 5 too when 'distribution'
    /// names a folder to copy the runtime from.
    /// </summary>
    [[nodiscard]] export_settings stepwise_settings(
      const std::filesystem::path &outputDir,
      const std::filesystem::path &distribution = {}
    ) {
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.replaceEarlierExport = true;
        settings.distributionDirectory = distribution;
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = !distribution.empty();
        settings.copyShaders = false;
        return settings;
    }

    /// <summary>
    /// A progress_fn that appends the name of each step it is told about to 'announced'.
    /// </summary>
    [[nodiscard]] progress_fn stepwise_recorder(std::vector<std::string> &announced) {
        return [&announced](std::string_view step, f32) {
            announced.emplace_back(step);
        };
    }

    /// <summary>
    /// Every file and folder below 'directory', as paths relative to it, sorted.
    /// </summary>
    [[nodiscard]] std::vector<std::string> stepwise_listing(const std::filesystem::path &directory) {
        std::vector<std::string> names = {};
        std::error_code error = {};
        std::filesystem::recursive_directory_iterator walker(directory, error);
        const std::filesystem::recursive_directory_iterator end = {};
        while (!error && walker != end) {
            names.push_back(walker->path().lexically_relative(directory).generic_string());
            walker.increment(error);
        }
        REQUIRE_FALSE(error);
        std::sort(names.begin(), names.end());
        return names;
    }

#if CONJURE_PLATFORM_LINUX
    /// <summary>
    /// While it lives no file of this process can grow past 'bytes': a write past them fails, after those that fit
    /// are in the file, as it does on a full drive.
    /// </summary>
    class file_size_limit final {
        private:
            rlimit mBefore = {};
            void (*mHandler)(int) = nullptr;

        public:
            explicit file_size_limit(rlim_t bytes) {
                REQUIRE(getrlimit(RLIMIT_FSIZE, &mBefore) == 0);
                rlimit lowered = mBefore;
                lowered.rlim_cur = bytes;
                // The signal of such a write would end the process.
                mHandler = std::signal(SIGXFSZ, SIG_IGN);
                REQUIRE(setrlimit(RLIMIT_FSIZE, &lowered) == 0);
            }

            ~file_size_limit() {
                (void) setrlimit(RLIMIT_FSIZE, &mBefore);
                (void) std::signal(SIGXFSZ, mHandler);
            }

            file_size_limit(const file_size_limit &) = delete;
            file_size_limit &operator=(const file_size_limit &) = delete;
    };
#endif

    /// <summary>
    /// stepwise_settings with step 1 switched on: the add-on of the project at 'root' (open_native_module) is built by
    /// 'cmake'. Writes the stub's mode when one is given. To be called after 'app' has started, on a project with an
    /// extensions.build preset.
    /// </summary>
    [[nodiscard]] export_settings stepwise_native_settings(
      application &app,
      const std::filesystem::path &root,
      const std::filesystem::path &outputDir,
      const std::string &cmake,
      std::string_view mode = {}
    ) {
        open_native_module(app, root);
        if (!mode.empty()) {
            std::ofstream modeFile(root / STUB_MODE_FILE, std::ios::binary | std::ios::trunc);
            REQUIRE(modeFile.is_open());
            modeFile << mode << '\n';
        }
        export_settings settings = stepwise_settings(outputDir);
        settings.buildNativeModule = true;
        settings.cmakeExecutable = cmake;
        settings.processTimeoutSeconds = 60.0;
        return settings;
    }

    /// <summary>
    /// A stand-in cmake that runs until a file named release.txt exists in its working directory, the project root:
    /// a tool that cannot end before the case lets it (conjure_process_child's wait-for mode; it gives up with exit
    /// code 4 after 60 s).
    /// </summary>
    [[nodiscard]] std::string stepwise_waiting_cmake(const temp_directory &directory) {
        const core::result<std::filesystem::path> waiting = replaying_copy(
          directory,
          std::filesystem::path(CONJURE_ENGINE_TEST_PROCESS_CHILD),
          "waiting_cmake",
          "wait-for release.txt\n"
        );
        CONJURE_REQUIRE_OK(waiting);
        return utf8(waiting.value());
    }
}

TEST_SUITE("engine/export") {

    TEST_CASE("export_run - a window can yield after each member and produces the same pack") {
        log_capture logs = {};
        temp_directory directory("engine_export_members");
        project loaded = engine_test::write_project(directory.path() / "project", "members");
        for (int index = 0; index < 9; ++index) {
            CONJURE_REQUIRE_OK(directory.write_text(std::format("project/assets/item{}.bytes", index), "item"));
        }
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const auto settings = stepwise_settings(directory.path() / "out");
        const auto reference = pipeline.run(settings);
        CONJURE_REQUIRE_OK(reference);
        std::vector<std::string> announced = {};
        const auto begun = pipeline.begin(settings, stepwise_recorder(announced));
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        usize yields = 0;
        while (!run.finished()) {
            usize calls = 0;
            run.advance_frame(export_wait::POLL, [&]() {
                ++calls;
                return false;
            });
            REQUIRE(calls <= 1);
            if (calls != 0 && run.piece().action == "Checking assets") {
                ++yields;
                CHECK(run.piece().done == yields);
                CHECK(run.current_step() == "cook_assets");
            }
        }
        const auto result = run.take_result();
        CONJURE_REQUIRE_OK(result);
        REQUIRE(yields >= 8);
        CHECK(result->contentHash == reference->contentHash);
        CHECK(result->packBytes == reference->packBytes);
        CHECK(result->assetCount == reference->assetCount);
        CHECK(announced.size() == export_pipeline::STEP_NAMES.size() + 1);
    }

    TEST_CASE("export_pipeline - begin announces the first step and each advance finishes one step and announces "
      "the next") {
        // Code sweep F490: an export a host spreads over its frames. begin() checks the settings and names step 1;
        // each advance() then does one step's work and names the next step before it returns, so the host can show
        // a step before the call that works on it.
        log_capture logs = {};
        temp_directory directory("engine_export_stepwise");
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "stepwise");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        std::vector<std::string> announced = {};
        std::vector<f32> fractions = {};
        const progress_fn progress = [&announced, &fractions](std::string_view step, f32 fraction) {
            announced.emplace_back(step);
            fractions.push_back(fraction);
        };

        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(stepwise_settings(outputDir), progress);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        CHECK(announced == std::vector<std::string>{"build_game_module"});
        CHECK_FALSE(run.finished());
        CHECK(std::filesystem::is_directory(outputDir));
        CHECK(stepwise_listing(outputDir).empty());
        CONJURE_CHECK_ERROR(run.take_result(), core::error_code::INVALID_STATE);

        const usize stepCount = export_pipeline::STEP_NAMES.size();
        for (usize step = 0; step < stepCount; ++step) {
            CAPTURE(step);
            REQUIRE_FALSE(run.finished());
            CHECK(run.current_step() == export_pipeline::STEP_NAMES[step]);
            run.advance(export_wait::POLL);
            REQUIRE(announced.size() == step + 2);
            const bool last = step + 1 == stepCount;
            CHECK(announced.back() == (last ? std::string_view("done") : export_pipeline::STEP_NAMES[step + 1]));
            CHECK(fractions.back() == doctest::Approx(static_cast<f32>(step + 1) / static_cast<f32>(stepCount)));
            // Everything the steps write appears in the output with the last call.
            CHECK(std::filesystem::exists(outputDir / "cooked" / "content.cpak") == last);
            CHECK(std::filesystem::exists(outputDir / "project.json") == last);
        }
        CHECK_FALSE(std::filesystem::exists(outputDir / ".conjure_export"));
        CHECK(run.finished());
        CHECK(run.current_step() == "done");

        // A finished run has nothing left to do or to cancel, and gives its result once.
        run.advance(export_wait::BLOCK);
        run.cancel();
        CHECK(announced.size() == stepCount + 1);
        const core::result<export_report> result = run.take_result();
        CONJURE_REQUIRE_OK(result);
        check_steps(result.value(), {"build_game_module", "publish_managed", "copy_runtime"});
        CHECK(result.value().assetCount >= 1);
        CONJURE_CHECK_ERROR(run.take_result(), core::error_code::INVALID_STATE);
        begun.value().reset();
        app.shutdown();
    }

    TEST_CASE("export_pipeline - a refusal before step 1 comes from begin and creates nothing") {
        log_capture logs = {};
        temp_directory directory("engine_export_begin_refusal");
        const std::filesystem::path projectDir = directory.path() / "project";
        project loaded = engine_test::write_project(projectDir, "refused");
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        std::vector<std::string> announced = {};
        export_settings settings = stepwise_settings(directory.path() / "new" / "out");

        SUBCASE("no output directory") {
            settings.outputDirectory.clear();
        }
        SUBCASE("the project directory itself") {
            settings.outputDirectory = projectDir;
        }
        SUBCASE("an artifacts directory inside the output, which is found once the output exists") {
            settings.artifactsDirectory = settings.outputDirectory / "obj";
        }

        const core::result<std::unique_ptr<export_run>> begun =
          pipeline.begin(settings, stepwise_recorder(announced));
        app.shutdown();
        CONJURE_CHECK_ERROR(begun, engine_error::BAD_ARGUMENTS);
        CHECK(announced.empty());
        // The folders begin() created for the output are gone again, and the project gained nothing.
        CHECK_FALSE(std::filesystem::exists(directory.path() / "new"));
        CHECK_FALSE(std::filesystem::exists(projectDir / "cooked"));
    }

    TEST_CASE("export_pipeline - run and a begin/advance loop write the same folder and report") {
        // Code sweep F490: run() is a loop over begin() and advance(), and a host that makes the calls itself gets
        // the same export.
        log_capture logs = {};
        temp_directory directory("engine_export_same");
        project loaded = engine_test::write_project(directory.path() / "project", "same");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "gold:10"));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/more.bytes", "a second blob"));
        write_distribution(directory);
        const std::filesystem::path distribution = directory.path() / "dist";
        const std::filesystem::path whole = directory.path() / "out_run";
        const std::filesystem::path stepped = directory.path() / "out_steps";
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());

        std::vector<std::string> announcedWhole = {};
        const core::result<export_report> ran =
          pipeline.run(stepwise_settings(whole, distribution), stepwise_recorder(announcedWhole));
        CONJURE_REQUIRE_OK(ran);

        std::vector<std::string> announcedStepped = {};
        core::result<std::unique_ptr<export_run>> begun =
          pipeline.begin(stepwise_settings(stepped, distribution), stepwise_recorder(announcedStepped));
        CONJURE_REQUIRE_OK(begun);
        usize calls = 0;
        while (!begun.value()->finished()) {
            begun.value()->advance(export_wait::POLL);
            ++calls;
            REQUIRE(calls <= export_pipeline::STEP_NAMES.size());
        }
        const core::result<export_report> walked = begun.value()->take_result();
        begun.value().reset();
        app.shutdown();
        CONJURE_REQUIRE_OK(walked);

        // An export without tools takes one call a step.
        CHECK(calls == export_pipeline::STEP_NAMES.size());
        CHECK(announcedWhole.size() == export_pipeline::STEP_NAMES.size() + 1);
        CHECK(announcedStepped == announcedWhole);
        check_steps(ran.value(), {"build_game_module", "publish_managed"});
        CHECK(walked.value().steps == ran.value().steps);
        CHECK(walked.value().skippedSteps == ran.value().skippedSteps);
        CHECK(walked.value().assetCount == ran.value().assetCount);
        CHECK(walked.value().packBytes == ran.value().packBytes);
        CHECK(walked.value().contentHash == ran.value().contentHash);
        CHECK(walked.value().modulesExported == ran.value().modulesExported);
        CHECK(walked.value().copiedFiles == ran.value().copiedFiles);
        CHECK(walked.value().warnings == ran.value().warnings);
        CHECK(walked.value().notes == ran.value().notes);
        const std::vector<std::string> files = stepwise_listing(whole);
        CHECK(std::find(files.begin(), files.end(), "cooked/content.cpak") != files.end());
        CHECK(std::find(files.begin(), files.end(), game_program("same")) != files.end());
        CHECK(stepwise_listing(stepped) == files);
        CHECK(file_text(stepped / "project.json") == file_text(whole / "project.json"));
    }

    TEST_CASE("export_run - a window can stop a dispatched player copy before the earlier game is replaced") {
        log_capture logs = {};
        temp_directory directory("engine_export_copy_frames");
        const auto output = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "ships");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const auto settings = stepwise_settings(output, directory.path() / "dist");
        const auto earlier = pipeline.run(settings);
        CONJURE_REQUIRE_OK(earlier);
        const std::string payload(2 * 1024 * 1024 + 17, 'p');
        CONJURE_REQUIRE_OK(directory.write_text("dist/" + runtime_name(), payload));
        const auto begun = pipeline.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        auto &run = *begun.value();
        const auto tick = [&]() { run.advance_frame(export_wait::POLL, [] { return true; }); };
        while (!run.finished() && run.current_step() != "copy_runtime") {
            tick();
        }
        tick();   // dispatch only, even if the worker has already copied the file
        REQUIRE(run.current_step() == "copy_runtime");
        core::vfs::native_file_system files(output, false);
        const auto program = game_program("ships");
        SUBCASE("stop") {
            while (!run.finished()) {
                run.cancel_frame();
            }
            CONJURE_CHECK_ERROR(run.take_result(), core::error_code::CANCELLED);
            const auto original = files.read_file(program);
            CONJURE_REQUIRE_OK(original);
            CHECK(original->empty());
            CHECK_FALSE(files.exists(".conjure_export"));
        }
        SUBCASE("finish") {
            while (!run.finished()) {
                tick();
            }
            const auto completed = run.take_result();
            CONJURE_REQUIRE_OK(completed);
            CHECK(completed->runtimeFile == program);
            const auto shipped = files.read_text_file(program);
            CONJURE_REQUIRE_OK(shipped);
            CHECK(*shipped == payload);
            CHECK(completed->copiedFiles == earlier->copiedFiles);
        }
    }

    TEST_CASE("export_run - stopping a windowed cook wakes a waiting worker and preserves the earlier game") {
        log_capture logs = {};
        temp_directory directory("engine_export_stop_cook");
        const auto output = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "stopping");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/one.bytes", "first"));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/two.bytes", "second"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const auto settings = stepwise_settings(output);
        CONJURE_REQUIRE_OK(pipeline.run(settings));
        core::vfs::native_file_system files(output, false);
        const auto before = files.read_file("cooked/content.cpak");
        CONJURE_REQUIRE_OK(before);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/one.bytes", "changed"));
        const auto begun = pipeline.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        bool suspended = false;
        while (!suspended && !run.finished()) {
            run.advance_frame(export_wait::POLL, [&]() {
                suspended = true;
                return false;
            });
        }
        REQUIRE(suspended);
        CHECK(run.piece().action == "Checking assets");
        while (!run.finished()) {
            run.cancel_frame();
        }
        CONJURE_CHECK_ERROR(run.take_result(), core::error_code::CANCELLED);
        const auto after = files.read_file("cooked/content.cpak");
        CONJURE_REQUIRE_OK(after);
        CHECK(*after == *before);
        CHECK_FALSE(files.exists(".conjure_export"));
        CONJURE_REQUIRE_OK(pipeline.run(settings));
    }

    TEST_CASE("export_pipeline - cancel between steps ends with CANCELLED and leaves nothing of the export") {
        log_capture logs = {};
        temp_directory directory("engine_export_cancel");
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "cancelled");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        std::vector<std::string> announced = {};
        const export_settings settings = stepwise_settings(outputDir);
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(settings, stepwise_recorder(announced));
        CONJURE_REQUIRE_OK(begun);
        begun.value()->advance(export_wait::POLL);
        begun.value()->advance(export_wait::POLL);
        REQUIRE(begun.value()->current_step() == "publish_managed");

        SUBCASE("cancel() names the step it stopped before") {
            export_run &run = *begun.value();
            run.cancel();
            CHECK(run.finished());
            CHECK(run.current_step() == "done");
            const core::result<export_report> result = run.take_result();
            CONJURE_CHECK_ERROR(result, core::error_code::CANCELLED);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.get_error().message() == "export cancelled during step 'publish_managed'");
            // Nothing more happens in a cancelled run.
            run.advance(export_wait::BLOCK);
            CHECK(run.finished());
        }
        SUBCASE("destroying an unfinished run cancels it") {
            begun.value().reset();
        }

        // No later step ran or was announced, and the output, which the export had created, is gone.
        CHECK(announced == std::vector<std::string>{"build_game_module", "cook_assets", "publish_managed"});
        CHECK_FALSE(std::filesystem::exists(outputDir));

        // The next export into the folder succeeds, as it does after a failed one, and finds nothing there.
        begun.value().reset();
        const core::result<export_report> again = pipeline.run(settings);
        app.shutdown();
        CONJURE_REQUIRE_OK(again);
        CHECK(count_warnings(again.value(), "no project.json of an earlier export") == 0);
        CHECK(std::filesystem::is_regular_file(outputDir / "project.json"));
    }

    TEST_CASE("export_pipeline - a rename cancelled or overtaken before the move preserves the game") {
        log_capture logs = {};
        temp_directory directory("engine_export_name_while_cooking");
        project game = engine_test::write_project(directory.path() / "project", "Before");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        const auto output = directory.path() / "out";
        CONJURE_REQUIRE_OK(export_with_runtime(game, directory, output, false));
        const auto before = file_text(output / "project.json");
        const auto receipt = file_text(output / "cooked/program.json");
        game.description().name = "After";
        application app(project_desc(game, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = stepwise_settings(output);
        settings.copyRuntime = true;
        settings.copyShaders = false;
        settings.replaceEarlierExport = true;
        settings.distributionDirectory = directory.path() / "dist";
        auto begun = pipeline.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        while (run.current_step() != "write_project") {
            run.advance(export_wait::POLL);
            REQUIRE_FALSE(run.finished());
        }
        SUBCASE("cancel") {
            run.cancel();
            CONJURE_CHECK_ERROR(run.take_result(), core::error_code::CANCELLED);
        }
        SUBCASE("an outside save takes the new name") {
            CONJURE_REQUIRE_OK(directory.write_text("out/" + game_program("After"), "mine"));
            run.advance(export_wait::BLOCK);
            REQUIRE(run.finished());
            CHECK_FALSE(run.take_result().has_value());
            CHECK(file_text(output / game_program("After")) == "mine");
        }
        begun.value().reset();
        app.shutdown();
        CHECK(std::filesystem::is_regular_file(output / game_program("Before")));
        CHECK(file_text(output / "project.json") == before);
        CHECK(file_text(output / "cooked/program.json") == receipt);
    }

    TEST_CASE("export_pipeline - an exported game is replaced only when the export is told to") {
        log_capture logs = {};
        temp_directory directory("engine_export_replace");
        project loaded = engine_test::write_project(directory.path() / "project", "replace");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path outputDir = directory.path() / "out";
        CHECK_FALSE(export_settings{}.replaceEarlierExport);
        export_settings settings = stepwise_settings(outputDir);
        settings.replaceEarlierExport = false;
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        // A folder without a game needs no permission.
        CONJURE_REQUIRE_OK(pipeline.run(settings));
        CONJURE_REQUIRE_OK(directory.write_text("out/modules/old/module.json", "{}"));
        const std::vector<std::string> before = stepwise_listing(outputDir);

        const core::result<export_report> refused = pipeline.run(settings);

        CONJURE_CHECK_ERROR(refused, core::error_code::ALREADY_EXISTS);
        CHECK(stepwise_listing(outputDir) == before);
        settings.replaceEarlierExport = true;
        const core::result<export_report> replaced = pipeline.run(settings);
        app.shutdown();
        CONJURE_REQUIRE_OK(replaced);
        CHECK_FALSE(std::filesystem::exists(outputDir / "modules" / "old"));
    }

    TEST_CASE("export_pipeline - cancelling at every stage removes only the partial export") {
        log_capture logs = {};
        temp_directory directory("stage_cancel");
        project loaded = engine_test::write_project(directory.path() / "project", "Stages");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const auto folder = directory.path() / "out";
        for (const auto step : export_pipeline::STEP_NAMES) {
            CAPTURE(step);
            auto begun = pipeline.begin(stepwise_settings(folder));
            CONJURE_REQUIRE_OK(begun);
            auto &run = *begun.value();
            while (run.current_step() != step) {
                REQUIRE_FALSE(run.finished());
                run.advance(export_wait::BLOCK);
            }
            run.cancel();
            CONJURE_CHECK_ERROR(run.take_result(), core::error_code::CANCELLED);
            CHECK_FALSE(std::filesystem::exists(folder));
        }
        app.shutdown();
    }

    TEST_CASE("export_pipeline - replacing from the dialog needs the same destination through publication") {
        log_capture logs = {};
        temp_directory directory("export_consent");
        project loaded = engine_test::write_project(directory.path() / "project", "Consent");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "v1"));
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", R"({"cooked": true})"));
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "earlier"));
        const auto folder = directory.path() / "out";
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        auto settings = stepwise_settings(folder);
        const auto review = std::make_shared<export_review>();
        settings.review = review;
        settings.replaceEarlierExport = false;
        CONJURE_CHECK_ERROR(pipeline.begin(settings), core::error_code::ALREADY_EXISTS);
        settings.replaceEarlierExport = true;
        SUBCASE("a changed pack while deciding") {
            CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "outside edit"));
            const auto refused = pipeline.begin(settings);
            REQUIRE_FALSE(refused.has_value());
            CHECK(refused.get_error().message().find("out/cooked/content.cpak") != std::string::npos);
            CHECK(file_text(folder / "cooked/content.cpak") == "outside edit");
        }
        SUBCASE("a moved destination must not be recreated") {
            std::error_code error = {};
            std::filesystem::rename(folder, directory.path() / "elsewhere", error);
            REQUIRE_FALSE(error);
            CHECK_FALSE(pipeline.begin(settings).has_value());
            CHECK_FALSE(std::filesystem::exists(folder));
        }
        SUBCASE("a link points to a different game at the same path") {
            std::error_code error = {};
            std::filesystem::rename(folder, directory.path() / "elsewhere", error);
            REQUIRE_FALSE(error);
            CONJURE_REQUIRE_OK(directory.write_text("other/project.json", R"({"cooked": true})"));
            const auto failed = link_folder(directory.file("other"), folder);
            REQUIRE_MESSAGE(failed.empty(), failed);
            CHECK_FALSE(pipeline.begin(settings).has_value());
            CHECK(file_text(directory.file("other/project.json")) == R"({"cooked": true})");
            CHECK_FALSE(std::filesystem::exists(directory.file("other/.conjure_export")));
        }
        SUBCASE("a change between cooking and publication") {
            auto begun = pipeline.begin(settings);
            CONJURE_REQUIRE_OK(begun);
            auto &run = *begun.value();
            while (run.current_step() != "write_project") {
                REQUIRE_FALSE(run.finished());
                run.advance(export_wait::BLOCK);
            }
            CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "new user data"));
            run.advance(export_wait::BLOCK);
            REQUIRE(run.finished());
            CHECK_FALSE(run.take_result().has_value());
            CHECK(file_text(folder / "cooked/content.cpak") == "new user data");
            CHECK_FALSE(std::filesystem::exists(folder / ".conjure_export"));
        }
        app.shutdown();
    }

    TEST_CASE("export_pipeline - an export from the dialog names the link in the chosen folder and works without it") {
        // The refusal said only that the folder holds links or unreadable files, and never which.
        log_capture logs = {};
        temp_directory directory("export_review_link");
        project loaded = engine_test::write_project(directory.path() / "project", "Linked");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("elsewhere/other.sav", "2"));
        CONJURE_REQUIRE_OK(directory.write_text("out/saves/slot.sav", "1"));
        const auto folder = directory.path() / "out";
        const auto link = folder / "saves" / "linked";
        const std::string failure = link_folder(directory.file("elsewhere"), link);
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        auto settings = stepwise_settings(folder);
        const auto review = std::make_shared<export_review>();
        settings.review = review;

        const auto refused = pipeline.begin(settings);

        CONJURE_CHECK_ERROR(refused, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(refused.has_value());
        const std::string message = refused.get_error().message();
        CAPTURE(message);
        CHECK(message.find("out/saves/linked") != std::string::npos);
        CHECK(file_text(directory.file("elsewhere/other.sav")) == "2");
        CHECK(file_text(folder / "saves" / "slot.sav") == "1");
        CHECK_FALSE(std::filesystem::exists(folder / ".conjure_export"));

        // The person removes what the message names and exports again.
        CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(link));
        const auto exported = pipeline.run(settings);
        app.shutdown();
        CONJURE_REQUIRE_OK(exported);
        CHECK(holds_cooked_project(folder));
        CHECK(file_text(folder / "saves" / "slot.sav") == "1");
        CHECK(file_text(directory.file("elsewhere/other.sav")) == "2");
    }

    TEST_CASE("export_pipeline - a chosen folder that cannot be made leaves none of the folders around it") {
        // No file system takes a name of this length. On Windows the folders before it were made and stayed, empty.
        log_capture logs = {};
        temp_directory directory("export_unmade_folder");
        project loaded = engine_test::write_project(directory.path() / "project", "Unmade");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const auto games = directory.path() / "games";
        const std::string name(300, 'x');

        const auto refused = pipeline.run(stepwise_settings(games / "new" / name));

        CONJURE_CHECK_ERROR(refused, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.get_error().message().find("games/new/" + name) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(games));
        const auto exported = pipeline.run(stepwise_settings(games / "new" / "short"));
        app.shutdown();
        CONJURE_REQUIRE_OK(exported);
        CHECK(holds_cooked_project(games / "new" / "short"));
    }

    TEST_CASE("export_pipeline - cancellation leaves a substituted work folder alone") {
        log_capture logs = {};
        temp_directory directory("export_work_identity");
        project loaded = engine_test::write_project(directory.path() / "project", "Untouched");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const auto folder = directory.path() / "out";
        auto begun = pipeline.begin(stepwise_settings(folder));
        CONJURE_REQUIRE_OK(begun);
        auto &run = *begun.value();
        run.advance(export_wait::BLOCK);
        run.advance(export_wait::BLOCK);
        REQUIRE_FALSE(run.finished());
        std::error_code error = {};
        std::filesystem::rename(folder, directory.path() / "moved", error);
        if (error) {
            // Windows can keep the folder in place while the export owns the lock.
            CHECK(CONJURE_PLATFORM_WINDOWS != 0);
            CHECK(std::filesystem::exists(folder / ".conjure_export/new"));
        } else {
            CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/new/notes", "keep"));
        }
        run.cancel();
        if (!error) {
            CHECK(file_text(folder / ".conjure_export/new/notes") == "keep");
        }
        app.shutdown();
    }

    TEST_CASE("startup_files - an incomplete record cannot authorise keeping a staged game") {
        temp_directory directory("startup_record");
        const auto stage = directory.path() / "missing";
        startup_files before = {};
        CHECK_FALSE(before.record(stage).has_value());
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directory(stage, error));
        CHECK_FALSE(before.verify(stage).has_value());
        CONJURE_REQUIRE_OK(before.record(stage));
        CONJURE_REQUIRE_OK(before.verify(stage));
    }

    TEST_CASE("startup_files - what is wrong in the destination has a name and other words than the staged game") {
        // The window said that the folder holds links or unreadable files, or has changed, and never which file.
        temp_directory directory("export_destination");
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", "{}"));
        CONJURE_REQUIRE_OK(directory.write_text("out/saves/slot.sav", "1"));
        const auto folder = directory.path() / "out";
        startup_files files = {};
        CONJURE_REQUIRE_OK(files.record(folder, true));
        CONJURE_REQUIRE_OK(files.verify(folder, true));
        std::string_view named = {};
        SUBCASE("a link") {
            CONJURE_REQUIRE_OK(directory.write_text("elsewhere/other.sav", "2"));
            const auto failure = link_folder(directory.file("elsewhere"), folder / "saves" / "linked");
            REQUIRE_MESSAGE(failure.empty(), failure);
            named = "out/saves/linked";
            startup_files again = {};
            const auto recorded = again.record(folder, true);
            CONJURE_CHECK_ERROR(recorded, core::error_code::IO_FAILURE);
            REQUIRE_FALSE(recorded.has_value());
            CHECK(recorded.get_error().message().find(named) != std::string::npos);
        }
        SUBCASE("a changed file") {
            CONJURE_REQUIRE_OK(directory.write_text("out/saves/slot.sav", "changed"));
            named = "out/saves/slot.sav";
        }
        SUBCASE("a new file") {
            CONJURE_REQUIRE_OK(directory.write_text("out/saves/slot2.sav", "2"));
            named = "out/saves/slot2.sav";
        }
        SUBCASE("a file that is gone") {
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(folder / "saves" / "slot.sav", error));
            named = "out/saves/slot.sav";
        }
        SUBCASE("the folder is a link now") {
            // To another drive, for example, after the first one was full.
            std::error_code error = {};
            std::filesystem::rename(folder, directory.path() / "moved", error);
            REQUIRE_FALSE(error);
            const auto failure = link_folder(directory.file("moved"), folder);
            REQUIRE_MESSAGE(failure.empty(), failure);
            named = "/out'";
        }
        const auto verified = files.verify(folder, true);
        CONJURE_CHECK_ERROR(verified, core::error_code::IO_FAILURE);
        REQUIRE_FALSE(verified.has_value());
        const std::string message = verified.get_error().message();
        CAPTURE(message);
        CHECK(message.find(named) != std::string::npos);
        CHECK(message.find("staged") == std::string::npos);
        CHECK(message.find("startup") == std::string::npos);
    }

    TEST_CASE("export_pipeline - a failed player check waits only for the local export and keeps the same stage") {
        log_capture logs = {};
        temp_directory directory("review_export");
        project loaded = engine_test::write_project(directory.path() / "project", "Review");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "v1"));
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", R"({"cooked": true})"));
        write_distribution(directory);
        const auto folder = directory.path() / "out";
        const auto stage = folder / ".conjure_export/new";
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        auto settings = stepwise_settings(folder, directory.path() / "dist");
        auto review = std::make_shared<export_review>();
        settings.review = review;
        settings.checkStartup = true;
        std::vector<std::string> told = {};
        auto begun = pipeline.begin(settings, [&](std::string_view step, f32) { told.emplace_back(step); });
        CONJURE_REQUIRE_OK(begun);
        auto &run = *begun.value();
        while (run.current_step() != "check_startup") {
            REQUIRE_FALSE(run.finished());
            run.advance(export_wait::POLL);
        }
        REQUIRE_FALSE(told.empty());
        CHECK(told.back() == "check_startup");
        told.clear();
        // What is told after the check: a window that only follows the steps blames the last one for a failure.
        std::vector<std::string> later = {};
        bool keep = false;
        std::string_view refused = {};
        SUBCASE("cancel during the check") {
            run.cancel();
        }
        SUBCASE("keep or discard the staged game") {
            while (!review->failure.has_value()) {
                REQUIRE_FALSE(run.finished());
                run.advance(export_wait::POLL);
            }
            CHECK(review->failure->status == "failed");
            CHECK_FALSE(review->failure->cause.empty());
            const auto staged = file_text(stage / "project.json");
            REQUIRE_FALSE(staged.empty());
            run.advance(export_wait::POLL);
            REQUIRE_FALSE(run.finished());
            CHECK(file_text(folder / "project.json") == R"({"cooked": true})");
            CHECK(told.empty());
            SUBCASE("keep publishes exactly this export") {
                review->keep = true;
                keep = true;
                later = {"write_project", "done"};
            }
            SUBCASE("discard") {
                review->keep = false;
            }
            SUBCASE("the window went away") {
                review.reset();
            }
            SUBCASE("even Keep cannot ship outside edits") {
                CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/new/extra", "foreign"));
                review->keep = true;
                later = {"write_project", "check_startup"};
                refused = "export step 'check_startup' failed: The game added a file to its own folder during "
                          "startup: extra";
            }
            run.advance(export_wait::POLL);
            if (keep) {
                CHECK(file_text(folder / "project.json") == staged);
            }
        }
        REQUIRE(run.finished());
        CHECK(told == later);
        const auto result = run.take_result();
        CHECK(result.has_value() == keep);
        if (!keep) {
            CHECK(file_text(folder / "project.json") == R"({"cooked": true})");
        }
        if (!refused.empty()) {
            REQUIRE_FALSE(result.has_value());
            CHECK(result.get_error().message() == refused);
        }
        CHECK_FALSE(std::filesystem::exists(folder / ".conjure_export"));
        app.shutdown();
    }

    TEST_CASE("export_pipeline - a fresh destination cannot replace a racing writer") {
        log_capture logs = {};
        temp_directory directory("export_fresh");
        project loaded = engine_test::write_project(directory.path() / "project", "fresh");
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const auto folder = directory.path() / "out";
        auto settings = stepwise_settings(folder);
        settings.requireNewDirectory = true;
        SUBCASE("another writer got the folder first") {
            CONJURE_REQUIRE_OK(directory.write_text("out/note", "keep"));
            CHECK_FALSE(pipeline.begin(settings).has_value());
            CHECK(file_text(folder / "note") == "keep");
        }
        SUBCASE("another writer added a file before publication") {
            auto begun = pipeline.begin(settings);
            CONJURE_REQUIRE_OK(begun);
            CONJURE_REQUIRE_OK(directory.write_text("out/project.json", R"({"cooked": true})"));
            while (!begun.value()->finished()) {
                begun.value()->advance(export_wait::BLOCK);
            }
            CHECK_FALSE(begun.value()->take_result().has_value());
            CHECK(file_text(folder / "project.json") == R"({"cooked": true})");
        }
        app.shutdown();
    }

    TEST_CASE("export_pipeline - an earlier game is whole until the new export is complete") {
        log_capture logs = {};
        temp_directory directory("engine_export_untouched");
        project loaded = engine_test::write_project(directory.path() / "project", "untouched");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path outputDir = directory.path() / "out";
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", R"({"cooked": true})"));
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "earlier"));
        CONJURE_REQUIRE_OK(directory.write_text("out/modules/old/module.json", "{}"));
        CONJURE_REQUIRE_OK(directory.write_text("out/saves/slot1.sav", "save"));
        const std::vector<std::string> before = stepwise_listing(outputDir);
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(stepwise_settings(outputDir));
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        while (run.current_step() != "write_project") {
            run.advance(export_wait::POLL);
            REQUIRE_FALSE(run.finished());
            CHECK(file_text(outputDir / "project.json") == R"({"cooked": true})");
            CHECK(file_text(outputDir / "cooked" / "content.cpak") == "earlier");
            CHECK(std::filesystem::is_regular_file(outputDir / "modules" / "old" / "module.json"));
        }
        SUBCASE("a cancelled export leaves it, and the next one replaces it") {
            run.cancel();
            CHECK(stepwise_listing(outputDir) == before);
            CHECK(file_text(outputDir / "cooked" / "content.cpak") == "earlier");
            // At once, while the window still holds the cancelled one.
            CONJURE_CHECK_OK(pipeline.run(stepwise_settings(outputDir)));
            CHECK(holds_cooked_project(outputDir));
            CHECK(file_text(outputDir / "cooked" / "content.cpak") != "earlier");
            CHECK_FALSE(std::filesystem::exists(outputDir / "modules"));
            CHECK(file_text(outputDir / "saves" / "slot1.sav") == "save");
            CHECK_FALSE(std::filesystem::exists(outputDir / ".conjure_export"));
        }
        SUBCASE("a second export into the folder is refused meanwhile") {
            CONJURE_CHECK_ERROR(pipeline.run(stepwise_settings(outputDir)), engine_error::EXPORT_FAILED);
            run.advance(export_wait::POLL);
            REQUIRE(run.finished());
            CONJURE_CHECK_OK(run.take_result());
        }
        SUBCASE("a complete one replaces it and keeps what is not an export's") {
            run.advance(export_wait::POLL);
            REQUIRE(run.finished());
            CONJURE_CHECK_OK(run.take_result());
            CHECK(holds_cooked_project(outputDir));
            CHECK(file_text(outputDir / "cooked" / "content.cpak") != "earlier");
            CHECK_FALSE(std::filesystem::exists(outputDir / "modules"));
            CHECK(file_text(outputDir / "saves" / "slot1.sav") == "save");
            CHECK_FALSE(std::filesystem::exists(outputDir / ".conjure_export"));
        }
        begun.value().reset();
        app.shutdown();
    }

    TEST_CASE("export_pipeline - an export after one that was killed during its move finds the earlier game again") {
        // The editor or the PC went down once the earlier game was put aside: its project.json is not in the folder.
        // Taken for a free one, the folder would get the new game unasked, and the earlier one would be deleted.
        log_capture logs = {};
        temp_directory directory("engine_export_killed_move");
        project loaded = engine_test::write_project(directory.path() / "project", "killed_move");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path outputDir = directory.path() / "out";
        const std::filesystem::path pack = outputDir / "cooked" / "content.cpak";
        const std::string earlierProject = R"({"cooked": true, "name": "earlier"})";
        CONJURE_REQUIRE_OK(directory.write_text("out/saves/slot1.sav", "save"));
        CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/previous/project.json", earlierProject));
        CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/previous/cooked/content.cpak", "earlier"));
        CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/new/project.json", R"({"cooked": true})"));
        CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/new/cooked/content.cpak", "new"));
        CONJURE_REQUIRE_OK(directory.write_text(
          "out/.conjure_export/state.json",
          R"({"schema": 1, "phase": "moving", "aside": ["cooked", "project.json"], "emptied": [],
            "folders": ["cooked"], "files": [{"path": "cooked/content.cpak", "size": 3, "write_time": 1},
            {"path": "project.json", "size": 16, "write_time": 1}]})"
        ));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = stepwise_settings(outputDir);
        usize expected = 0;
        SUBCASE("told to replace it, the export says what it found") {
            expected = 1;
        }
        SUBCASE("not told to, it only puts the earlier game back") {
            settings.replaceEarlierExport = false;
            CONJURE_CHECK_ERROR(pipeline.run(settings), core::error_code::ALREADY_EXISTS);
            CHECK(file_text(outputDir / "project.json") == earlierProject);
            CHECK(file_text(pack) == "earlier");
            CHECK_FALSE(std::filesystem::exists(outputDir / ".conjure_export"));
            settings.replaceEarlierExport = true;
        }

        const core::result<export_report> ran = pipeline.run(settings);

        app.shutdown();
        CONJURE_REQUIRE_OK(ran);
        CHECK(count_warnings(ran.value(), "the earlier export was put back") == expected);
        CHECK(holds_cooked_project(outputDir));
        CHECK(file_text(outputDir / "project.json") != earlierProject);
        CHECK(std::filesystem::is_regular_file(pack));
        CHECK(file_text(pack) != "earlier");
        CHECK(file_text(pack) != "new");
        CHECK(file_text(outputDir / "saves" / "slot1.sav") == "save");
        CHECK_FALSE(std::filesystem::exists(outputDir / ".conjure_export"));
    }

    TEST_CASE("export_pipeline - a game that appears in the folder while the export runs is not replaced unasked") {
        // The folder was free when the export began: another export finished there, or a person copied a game in.
        log_capture logs = {};
        temp_directory directory("engine_export_game_appears");
        project loaded = engine_test::write_project(directory.path() / "project", "game_appears");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path outputDir = directory.path() / "out";
        std::string_view lastFreeStep = "write_project";
        bool isProject = false;
        SUBCASE("an exported game during step 1") {
            lastFreeStep = "cook_assets";
        }
        SUBCASE("an exported game after the cook") {}
        SUBCASE("a project after the cook") {
            isProject = true;
        }
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = stepwise_settings(outputDir);
        settings.replaceEarlierExport = false;
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        while (run.current_step() != lastFreeStep) {
            run.advance(export_wait::POLL);
            REQUIRE_FALSE(run.finished());
        }
        const std::string theirs = isProject ? R"({"name": "theirs"})" : R"({"cooked": true, "name": "theirs"})";
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", theirs));
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "theirs"));
        if (lastFreeStep == "cook_assets") {
            // Refused as step 2 begins, not after a cook nobody can use.
            run.advance(export_wait::POLL);
            REQUIRE(run.finished());
        }
        for (usize call = 0; call < export_pipeline::STEP_NAMES.size() && !run.finished(); ++call) {
            run.advance(export_wait::POLL);
        }
        REQUIRE(run.finished());
        const core::result<export_report> result = run.take_result();
        begun.value().reset();
        app.shutdown();

        if (isProject) {
            CONJURE_CHECK_ERROR(result, engine_error::BAD_ARGUMENTS);
        } else {
            CONJURE_CHECK_ERROR(result, core::error_code::ALREADY_EXISTS);
        }
        CHECK(file_text(outputDir / "project.json") == theirs);
        CHECK(file_text(outputDir / "cooked" / "content.cpak") == "theirs");
        CHECK_FALSE(std::filesystem::exists(outputDir / ".conjure_export"));
    }

#if !CONJURE_PLATFORM_WINDOWS
    TEST_CASE("export_pipeline - a drive that filled up during the cook ends the export there") {
        // The library to copy grows past what is free after the export began: a file that is one hole.
        log_capture logs = {};
        temp_directory directory("engine_export_space_after_cook");
        project loaded = engine_test::write_project(directory.path() / "project", "space_after_cook");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        const std::filesystem::path outputDir = directory.path() / "out";
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", R"({"cooked": true})"));
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "earlier"));
        const std::vector<std::string> before = stepwise_listing(outputDir);
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = stepwise_settings(outputDir);
        settings.copyRuntime = true;
        settings.copyShaders = false;
        settings.distributionDirectory = directory.path() / "dist";
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        run.advance(export_wait::POLL);
        REQUIRE(run.current_step() == "cook_assets");
        std::error_code error = {};
        const std::filesystem::space_info space = std::filesystem::space(directory.path(), error);
        REQUIRE_FALSE(error);
        const std::filesystem::path library =
          directory.path() / "dist" / core::dynamic_library::decorate_name("conjure_shared");
        std::filesystem::resize_file(library, space.available + (std::uintmax_t{1} << 36), error);
        if (!error) {
            run.advance(export_wait::POLL);
            REQUIRE(run.finished());
            const core::result<export_report> result = run.take_result();
            CONJURE_CHECK_ERROR(result, engine_error::EXPORT_FAILED);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.get_error().message().find("cook_assets") != std::string::npos);
            CHECK(result.get_error().message().find("are missing") != std::string::npos);
            CHECK(stepwise_listing(outputDir) == before);
            CHECK(file_text(outputDir / "cooked" / "content.cpak") == "earlier");
        } else {
            MESSAGE("this file system holds no file of that size: the refusal is not exercised");
        }
        begun.value().reset();
        app.shutdown();
    }

#endif

#if CONJURE_PLATFORM_LINUX
    TEST_CASE("export_pipeline - a file that is only written in part ends the export and names it") {
        // A drive that fills up while the game is copied. The limit stands in for it: the library's first bytes are
        // written and the rest is refused.
        log_capture logs = {};
        temp_directory directory("engine_export_partial_copy");
        project loaded = engine_test::write_project(directory.path() / "project", "partial_copy");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        write_distribution(directory);
        constexpr u64 LIMIT = u64{8} << 20;
        const std::string libraryName = core::dynamic_library::decorate_name("conjure_shared");
        std::error_code error = {};
        std::filesystem::resize_file(directory.path() / "dist" / libraryName, LIMIT * 2, error);
        REQUIRE_FALSE(error);
        const std::filesystem::path outputDir = directory.path() / "out";
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", R"({"cooked": true})"));
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "earlier"));
        const std::vector<std::string> before = stepwise_listing(outputDir);
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const export_settings settings = stepwise_settings(outputDir, directory.path() / "dist");
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        while (run.current_step() != "copy_runtime") {
            run.advance(export_wait::BLOCK);
            REQUIRE_FALSE(run.finished());
        }
        {
            const file_size_limit full(LIMIT);
            run.advance(export_wait::BLOCK);
        }

        REQUIRE(run.finished());
        const core::result<export_report> result = run.take_result();
        CONJURE_CHECK_ERROR(result, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(result.has_value());
        const std::string message = result.get_error().message();
        CAPTURE(message);
        CHECK(message.find("copy_runtime") != std::string::npos);
        CHECK(message.find(libraryName) != std::string::npos);
        CHECK(stepwise_listing(outputDir) == before);
        CHECK(file_text(outputDir / "cooked" / "content.cpak") == "earlier");
        begun.value().reset();

        // With room again the next one replaces the earlier game.
        const core::result<export_report> again = pipeline.run(settings);
        app.shutdown();
        CONJURE_REQUIRE_OK(again);
        CHECK(holds_cooked_project(outputDir));
        CHECK(file_text(outputDir / "cooked" / "content.cpak") != "earlier");
        CHECK(std::filesystem::file_size(outputDir / libraryName, error) == LIMIT * 2);
    }
#endif

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("export_pipeline - an export that cannot wait for a person still waits out a moment's hold") {
        // A virus scanner or a backup holds a file of the earlier game just when an export starts, often because the
        // one before it has just ended, or when the new game is complete. The sink lets go as soon as the export says
        // that it waits, so nothing here depends on the time.
        class releasing_sink final : public core::log_sink {
            private:
                std::ifstream &mHeld;

            public:
                explicit releasing_sink(std::ifstream &held) :
                    mHeld(held) {}

                ~releasing_sink() override {}

            public:
                void write(const core::log_message &message) override {
                    if (message.text.find("is in use; waiting") != std::string_view::npos) {
                        mHeld.close();
                    }
                }
        };
        log_capture logs = {};
        temp_directory directory("engine_export_moment");
        project loaded = engine_test::write_project(directory.path() / "project", "moment");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path outputDir = directory.path() / "out";
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", R"({"cooked": true})"));
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "earlier"));
        application_desc desc = project_desc(loaded, 0);
        desc.config.logLevel = core::log_level::INFO;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        bool atStart = false;
        SUBCASE("as it starts") {
            atStart = true;
        }
        SUBCASE("once the new game is complete") {}
        std::ifstream held = {};
        const std::shared_ptr<core::log_sink> sink = std::make_shared<releasing_sink>(held);
        const auto hold = [&]() {
            held.open(outputDir / "cooked" / "content.cpak", std::ios::binary);
            REQUIRE(held.is_open());
            core::log::add_sink(sink);
        };
        if (atStart) {
            hold();
        }
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(stepwise_settings(outputDir));
        if (atStart) {
            core::log::remove_sink(sink);
            CHECK_FALSE(held.is_open());
            held.close();
        }
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        while (run.current_step() != "write_project") {
            run.advance(export_wait::BLOCK);
            REQUIRE_FALSE(run.finished());
        }
        if (!atStart) {
            hold();
        }
        run.advance(export_wait::BLOCK);
        core::log::remove_sink(sink);
        held.close();

        REQUIRE(run.finished());
        CONJURE_CHECK_OK(run.take_result());
        CHECK(holds_cooked_project(outputDir));
        CHECK(file_text(outputDir / "cooked" / "content.cpak") != "earlier");
        begun.value().reset();
        app.shutdown();
    }

    TEST_CASE("export_pipeline - a finished export waits for a game that was started meanwhile") {
        // The game's file is free when the export begins and held when it is complete. A person is asked to close the
        // game, and nothing has to be built again.
        log_capture logs = {};
        temp_directory directory("engine_export_waits");
        project loaded = engine_test::write_project(directory.path() / "project", "waits");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path outputDir = directory.path() / "out";
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", R"({"cooked": true})"));
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "earlier"));
        const std::vector<std::string> before = stepwise_listing(outputDir);
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(stepwise_settings(outputDir));
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        while (run.current_step() != "write_project") {
            run.advance(export_wait::POLL);
            REQUIRE_FALSE(run.finished());
        }
        CHECK(run.waiting_for().empty());
        std::ifstream game(outputDir / "cooked" / "content.cpak", std::ios::binary);
        REQUIRE(game.is_open());
        for (int visit = 0; visit < 3; ++visit) {
            run.advance(export_wait::POLL);
            REQUIRE_FALSE(run.finished());
            CHECK(run.current_step() == "write_project");
            CHECK(run.waiting_for().find("content.cpak' is in use: close the program") != std::string_view::npos);
        }
        SUBCASE("it completes once the game is closed") {
            game.close();
            run.advance(export_wait::POLL);
            REQUIRE(run.finished());
            CHECK(run.waiting_for().empty());
            CONJURE_CHECK_OK(run.take_result());
            CHECK(holds_cooked_project(outputDir));
            CHECK(file_text(outputDir / "cooked" / "content.cpak") != "earlier");
        }
        SUBCASE("cancelling keeps the earlier game") {
            run.cancel();
            CHECK(run.waiting_for().empty());
            game.close();
            CHECK(stepwise_listing(outputDir) == before);
            CHECK(file_text(outputDir / "cooked" / "content.cpak") == "earlier");
        }
        SUBCASE("an export that cannot wait fails naming the file") {
            run.advance(export_wait::BLOCK);
            game.close();
            REQUIRE(run.finished());
            const core::result<export_report> result = run.take_result();
            CONJURE_CHECK_ERROR(result, engine_error::EXPORT_FAILED);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.get_error().message().find("content.cpak' is in use") != std::string::npos);
            CHECK(stepwise_listing(outputDir) == before);
        }
        begun.value().reset();
        app.shutdown();
    }
#else
    TEST_CASE("export_pipeline - an export that cannot fit on the drive is refused before any work") {
        // A shared library larger than what is free, which takes no room itself: the file is one hole.
        log_capture logs = {};
        temp_directory directory("engine_export_no_space");
        project loaded = engine_test::write_project(directory.path() / "project", "no_space");
        write_distribution(directory);
        std::error_code error = {};
        const std::filesystem::space_info space = std::filesystem::space(directory.path(), error);
        REQUIRE_FALSE(error);
        const std::filesystem::path library =
          directory.path() / "dist" / core::dynamic_library::decorate_name("conjure_shared");
        std::filesystem::resize_file(library, space.available + (std::uintmax_t{1} << 36), error);
        if (error) {
            MESSAGE("this file system holds no file of that size: the refusal is not exercised");
            return;
        }
        const std::filesystem::path outputDir = directory.path() / "out";

        const core::result<export_report> ran =
          export_from_distribution(loaded, outputDir, directory.path() / "dist", true);

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("prepare") != std::string::npos);
        CHECK(message.find("are missing") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir));
    }
#endif

    TEST_CASE("export_run - a captured cook holds module code but leaves the live assets editable") {
        log_capture logs = {};
        temp_directory directory("engine_export_live_edits");
        const auto output = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "plugged");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/one.bytes", "before"));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/two.bytes", "before"));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/module.json", STEPWISE_CONTENT_PLUGIN));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/content/readme.txt", "extras"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        auto *manager = app.context().modules;
        auto *database = app.context().assetDatabase;
        REQUIRE(manager != nullptr);
        REQUIRE(database != nullptr);
        const auto extras = manager->registry().find(core::string_id("extras"));
        REQUIRE(extras.is_valid());
        export_pipeline pipeline(app.context());
        const auto begun = pipeline.begin(stepwise_settings(output));
        CONJURE_REQUIRE_OK(begun);
        auto &run = *begun.value();
        bool suspended = false;
        while (!suspended && !run.finished()) {
            run.advance_frame(export_wait::POLL, [&]() {
                suspended = true;
                return false;
            });
        }
        REQUIRE(suspended);
        CHECK_FALSE(database->has_open_batch());
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/one.bytes", "saved while exporting"));
        CONJURE_REQUIRE_OK(database->scan());
        CONJURE_CHECK_ERROR(manager->unload(extras), modules::module_error::IN_USE);
        manager->request_unload(extras, modules::unload_policy::REFUSE_IF_IN_USE);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(manager->pending_count() == 1);
        run.cancel();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(manager->pending_count() == 0);
        // Unloading ends the id: the module stays known under a new one.
        CHECK_FALSE(manager->registry().is_valid(extras));
        const auto unloaded = manager->registry().find(core::string_id("extras"));
        REQUIRE(unloaded.is_valid());
        CHECK(manager->registry().state(unloaded) != modules::module_state::LOADED);
    }

    TEST_CASE("export_pipeline - a module unloaded between the cook and step 4 fails the export") {
        // Code sweep F490: run() does its six steps without a frame between them, so no module request is applied
        // while it works. A host that spreads the steps over its frames can unload a module after the cook counted
        // on it, and step 4 would then ship a game without the module and say nothing.
        log_capture logs = {};
        temp_directory directory("engine_export_module_change");
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "plugged");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/module.json", STEPWISE_CONTENT_PLUGIN));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/content/readme.txt", "extras"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        modules::module_manager *manager = app.context().modules;
        REQUIRE(manager != nullptr);
        const core::string_id name("extras");
        const modules::module_id extras = manager->registry().find(name);
        REQUIRE(extras.is_valid());
        REQUIRE(manager->registry().state(extras) == modules::module_state::LOADED);
        export_pipeline pipeline(app.context());
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(stepwise_settings(outputDir));
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        run.advance(export_wait::POLL);
        run.advance(export_wait::POLL);
        REQUIRE(run.current_step() == "publish_managed");

        bool shipsExtras = true;
        SUBCASE("the module stays loaded") {}
        SUBCASE("the module is unloaded and loaded again, so the same modules ship") {
            CONJURE_REQUIRE_OK(manager->unload(extras));
            CONJURE_REQUIRE_OK(manager->load(manager->registry().find(name)));
        }
        SUBCASE("the module is unloaded") {
            CONJURE_REQUIRE_OK(manager->unload(extras));
            shipsExtras = false;
        }

        for (usize call = 0; call < export_pipeline::STEP_NAMES.size() && !run.finished(); ++call) {
            run.advance(export_wait::POLL);
        }
        REQUIRE(run.finished());
        const core::result<export_report> result = run.take_result();
        begun.value().reset();
        app.shutdown();

        if (shipsExtras) {
            CONJURE_REQUIRE_OK(result);
            CHECK(result.value().modulesExported == 1);
            CHECK(std::filesystem::is_regular_file(outputDir / "modules" / "extras" / "module.json"));
            CHECK(std::filesystem::is_regular_file(outputDir / "project.json"));
            return;
        }
        CONJURE_CHECK_ERROR(result, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(result.has_value());
        const std::string message = result.get_error().message();
        CHECK(message.find("export_modules") != std::string::npos);
        CHECK(message.find("the project's modules changed while the export ran") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir / "modules"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "project.json"));
    }

    TEST_CASE("regression - #360 an export ships the modules it began with or stops, naming the module that changed") {
        // Before the fix the modules that ship were listed when step 2 started. A module that went while a tool of
        // step 1 ran was then missing from that list and from step 4's, and the export reported success for a game
        // without it. A module loaded after the cook did stop the export, in words that named no module.
        log_capture logs = {};
        temp_directory directory("engine_export_module_set");
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "plugged");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/module.json", STEPWISE_CONTENT_PLUGIN));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/content/readme.txt", "extras"));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/later/module.json", STEPWISE_LATER_PLUGIN));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/later/content/readme.txt", "later"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        modules::module_manager *manager = app.context().modules;
        REQUIRE(manager != nullptr);
        const core::string_id extras("extras");
        const core::string_id later("later");
        REQUIRE(manager->registry().find(extras).is_valid());
        REQUIRE(manager->registry().find(later).is_valid());
        // The exports below begin with 'extras' alone.
        CONJURE_REQUIRE_OK(manager->unload(manager->registry().find(later)));
        export_pipeline pipeline(app.context());
        // An earlier export of the same project is in the folder, finished.
        const core::result<export_report> earlier = pipeline.run(stepwise_settings(outputDir));
        CONJURE_REQUIRE_OK(earlier);
        REQUIRE(earlier.value().modulesExported == 1);
        REQUIRE(std::filesystem::is_regular_file(outputDir / "modules" / "extras" / "module.json"));

        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(stepwise_settings(outputDir));
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        std::string_view failedStep = {};
        std::string_view change = {};
        bool earlierExportStays = false;
        SUBCASE("a module that goes before the first advance stops the export before step 2 clears anything") {
            CONJURE_REQUIRE_OK(manager->unload(manager->registry().find(extras)));
            failedStep = "cook_assets";
            change = "(no longer loaded: extras); load them again before you export";
            earlierExportStays = true;
        }
        SUBCASE("a module loaded after the cook stops the export at step 4") {
            run.advance(export_wait::POLL);
            run.advance(export_wait::POLL);
            REQUIRE(run.current_step() == "publish_managed");
            CONJURE_REQUIRE_OK(manager->load(manager->registry().find(later)));
            failedStep = "export_modules";
            change = "(loaded since it began: later); export again";
        }

        for (usize call = 0; call < export_pipeline::STEP_NAMES.size() && !run.finished(); ++call) {
            run.advance(export_wait::POLL);
        }
        REQUIRE(run.finished());
        const core::result<export_report> result = run.take_result();
        begun.value().reset();
        app.shutdown();

        CONJURE_CHECK_ERROR(result, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(result.has_value());
        const std::string message = result.get_error().message();
        CAPTURE(message);
        CHECK(message.find(failedStep) != std::string::npos);
        CHECK(message.find("the project's modules changed while the export ran") != std::string::npos);
        CHECK(message.find(change) != std::string::npos);
        if (earlierExportStays) {
            // Step 2 asked before it cleared the folder: the earlier export is whole.
            CHECK(std::filesystem::is_regular_file(outputDir / "modules" / "extras" / "module.json"));
            CHECK(std::filesystem::is_regular_file(outputDir / "project.json"));
            CHECK(std::filesystem::is_directory(outputDir / "cooked"));
        }
    }

    TEST_CASE("regression - code sweep F340 an export names a module that is not loaded") {
        // Before the fix step 4 shipped what was loaded and said nothing of the rest.
        log_capture logs = {};
        logs.allow_errors();   // a plugin that cannot load is an ERROR line of the module manager
        temp_directory directory("engine_export_not_loaded");
        const std::filesystem::path outputDir = directory.path() / "out";
        std::string_view modulesSection = {};
        std::string plugin = {};
        std::string_view unloads = {};
        std::vector<std::string_view> refusal = {};
        usize warnings = 0;
        SUBCASE("a plugin that failed to load refuses the export with the reason") {
            plugin = R"({"schema": 1, "name": "broken", "version": "1.0.0", "kind": "plugin", "engine": "*",
              "binary": "broken"})";
            refusal = {"export_modules", "'broken' is not loaded", "does not exist"};
        }
        SUBCASE("a plugin whose module.json is rejected refuses the export with the reason") {
            plugin = R"({"schema": 1, "name": "weather",})";
            refusal = {"export_modules", "'second' is not loaded", "module.json", "parse error at line 1"};
        }
        SUBCASE("a plugin whose name another one has refuses the export too") {
            plugin = R"({"schema": 1, "name": "extras", "version": "1.0.0", "kind": "plugin", "engine": "*"})";
            refusal = {"export_modules", "'second' is not loaded", "already registered"};
        }
        SUBCASE("an editor-only plugin whose name another one has is no error and no warning") {
            plugin = R"({"schema": 1, "name": "extras", "version": "1.0.0", "kind": "plugin", "engine": "*",
              "editorOnly": true})";
        }
        SUBCASE("a plugin the project requires, unloaded meanwhile, refuses the export") {
            modulesSection = R"("modules": {"required": ["extras"]})";
            unloads = "extras";
            refusal = {"export_modules", "'extras' is not loaded"};
        }
        SUBCASE("every plugin that stops the export is named, with what helps") {
            modulesSection = R"("modules": {"required": ["extras"]})";
            plugin = R"({"schema": 1, "name": "broken", "version": "1.0.0", "kind": "plugin", "engine": "*",
              "binary": "broken"})";
            unloads = "extras";
            refusal = {
              "'broken' is not loaded", "'extras' is not loaded", "build or repair", "reopen the project",
              "module.load", "folder out",
            };
        }
        SUBCASE("a plugin someone unloaded and the project does not require is named in a warning") {
            unloads = "extras";
            warnings = 1;
        }
        SUBCASE("a plugin for other platforms is no error and no warning") {
            plugin = std::string(R"({"schema": 1, "name": "elsewhere", "version": "1.0.0", "kind": "plugin", )")
              + R"("engine": "*", "platforms": [")" + (CONJURE_PLATFORM_WINDOWS ? "linux" : "windows") + R"("]})";
        }
        SUBCASE("an editor-only plugin that failed to load is no error and no warning") {
            plugin = R"({"schema": 1, "name": "broken", "version": "1.0.0", "kind": "plugin", "engine": "*",
              "binary": "broken", "editorOnly": true})";
        }
        SUBCASE("a plugin that requires an editor-only one refuses the export") {
            plugin = R"({"schema": 1, "name": "tools", "version": "1.0.0", "kind": "plugin", "engine": "*",
              "editorOnly": true})";
            CONJURE_REQUIRE_OK(directory.write_text(
              "project/modules/user/module.json",
              R"({"schema": 1, "name": "user", "version": "1.0.0", "kind": "plugin", "engine": "*",
                "dependencies": [{"name": "tools", "version": "*"}]})"
            ));
            refusal = {"export_modules", "'user' requires 'tools', which is editor-only"};
        }
        project loaded = engine_test::write_project(directory.path() / "project", "plugged", {}, modulesSection);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/module.json", STEPWISE_CONTENT_PLUGIN));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/content/readme.txt", "extras"));
        if (!plugin.empty()) {
            CONJURE_REQUIRE_OK(directory.write_text("project/modules/second/module.json", plugin));
        }
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().modules != nullptr);
        modules::module_manager &manager = *app.context().modules;
        if (!unloads.empty()) {
            CONJURE_REQUIRE_OK(manager.unload(manager.registry().find(core::string_id(unloads))));
        }

        const core::result<export_report> ran = export_pipeline(app.context()).run(stepwise_settings(outputDir));
        app.shutdown();

        if (refusal.empty()) {
            CONJURE_REQUIRE_OK(ran);
            CHECK(ran.value().modulesExported == (unloads.empty() ? 1u : 0u));
            CHECK(count_warnings(ran.value(), "module 'extras' is not loaded") == warnings);
            CHECK(count_warnings(ran.value(), "is not loaded") == warnings);
            return;
        }
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().message();
        CAPTURE(message);
        for (const std::string_view text : refusal) {
            CHECK(message.find(text) != std::string::npos);
        }
        // Refused before step 1: nothing is written, and an earlier export would be whole.
        CHECK_FALSE(std::filesystem::exists(outputDir));
    }

    TEST_CASE("regression - code sweep F340 a module that was only found stops an export when the project would load "
      "it") {
        // module.discover registers what it finds and loads nothing. Plugins somebody looked at in a shared folder are
        // none of the project's; one that came into the project's own folder loads when the project opens again.
        log_capture logs = {};
        temp_directory directory("engine_export_discovered");
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "found");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/module.json", STEPWISE_CONTENT_PLUGIN));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/content/readme.txt", "extras"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().modules != nullptr);
        bool refused = false;
        std::string folder = "shared";
        std::string_view manifest = STEPWISE_LATER_PLUGIN;
        SUBCASE("in a folder outside the project: it is left alone") {}
        SUBCASE("in the project's module folder: the export stops") {
            refused = true;
            folder = "project/modules";
        }
        SUBCASE("rejected in a folder outside the project: it is left alone") {
            manifest = "{";
        }
        SUBCASE("rejected in the project's module folder: the export stops") {
            refused = true;
            folder = "project/modules";
            manifest = "{";
        }
        CONJURE_REQUIRE_OK(directory.write_text(folder + "/later/module.json", manifest));
        CONJURE_REQUIRE_OK(app.context().modules->discover(directory.path() / folder));

        const core::result<export_report> ran = export_pipeline(app.context()).run(stepwise_settings(outputDir));
        app.shutdown();
        if (!refused) {
            CONJURE_REQUIRE_OK(ran);
            CHECK(ran.value().modulesExported == 1);
            CHECK(count_warnings(ran.value(), "later") == 0);
            return;
        }
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("'later' is not loaded") != std::string::npos);
        CHECK(message.find("reopen the project") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(outputDir));
    }

    TEST_CASE("regression - code sweep F340 an export stops for a module that a failed reload or unload left out") {
        // Nobody unloaded these on purpose. A plugin that needs another one goes out with it for a reload and stays out
        // when that one fails, also after the repaired one is back. A FAULTED one never comes back in this session.
        log_capture logs = {};
        logs.allow_errors();   // the failed load and the FAULTED module are ERROR lines of the module manager
        temp_directory directory("engine_export_left_out");
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(directory.path() / "project", "left_out");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/modules/base/module.json",
          R"({"schema": 1, "name": "base", "version": "1.0.0", "kind": "plugin", "engine": "*"})"
        ));
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/modules/addon/module.json",
          R"({"schema": 1, "name": "addon", "version": "1.0.0", "kind": "plugin", "engine": "*",
            "dependencies": [{"name": "base", "version": "*"}]})"
        ));
        awkward_consumer awkward = {};
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().modules != nullptr);
        modules::module_manager &manager = *app.context().modules;
        CONJURE_REQUIRE_OK(manager.add_late_consumer(awkward));
        const modules::module_id base = manager.registry().find(core::string_id("base"));
        const modules::module_id addon = manager.registry().find(core::string_id("addon"));
        REQUIRE(manager.registry().state(addon) == modules::module_state::LOADED);
        std::vector<std::string_view> refusal = {};
        SUBCASE("a plugin that went out with another one for a reload and did not come back") {
            awkward.refuses = base;
            CHECK_FALSE(manager.reload(base, modules::reload_scope::FULL).has_value());
            awkward.refuses = {};
            CONJURE_REQUIRE_OK(manager.load(base));
            REQUIRE(manager.registry().state(addon) == modules::module_state::UNLOADED);
            CHECK(manager.registry().awaits_reload(addon));
            CHECK_FALSE(manager.registry().awaits_reload(base));
            refusal = {"'addon' is not loaded", "reload", "reopen the project"};
        }
        SUBCASE("a faulted plugin: only another start of the editor helps") {
            awkward.keeps = addon;
            const expect_assert asserts;
            CONJURE_CHECK_ERROR(
              manager.unload(addon, modules::unload_policy::REMOVE_INSTANCES),
              modules::module_error::FAULTED
            );
            CHECK(asserts.count() == testing::expected_asserts(1));
            awkward.keeps = {};
            refusal = {"'addon' is faulted", "restart the editor"};
        }

        const core::result<export_report> ran = export_pipeline(app.context()).run(stepwise_settings(outputDir));
        app.shutdown();
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message = ran.get_error().message();
        CAPTURE(message);
        for (const std::string_view text : refusal) {
            CHECK(message.find(text) != std::string::npos);
        }
        CHECK_FALSE(std::filesystem::exists(outputDir));
    }

    TEST_CASE("regression - code sweep F340 a game exported from a project with its own plugin folder finds its "
      "plugins") {
        // Step 4 writes every module to <dir>/modules/<name>, whatever folder the project keeps it in. The exported
        // project.json named the project's folder, and an editor-only plugin among the required ones, which the
        // export leaves out: the game started without its plugins, or not at all.
        log_capture logs = {};
        temp_directory directory("engine_export_plugin_folder");
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(
          directory.path() / "project",
          "own_folder",
          {},
          R"("modules": {"search_paths": ["plugins"], "required": ["extras", "tools"]})"
        );
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("project/plugins/extras/module.json", STEPWISE_CONTENT_PLUGIN));
        CONJURE_REQUIRE_OK(directory.write_text("project/plugins/extras/content/readme.txt", "extras"));
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/plugins/tools/module.json",
          R"({"schema": 1, "name": "tools", "version": "1.0.0", "kind": "plugin", "engine": "*", "editorOnly": true})"
        ));
        {
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            const core::result<export_report> ran = export_pipeline(app.context()).run(stepwise_settings(outputDir));
            app.shutdown();
            CONJURE_REQUIRE_OK(ran);
            CHECK(ran.value().modulesExported == 1);
            CHECK(count_warnings(ran.value(), "'tools' is editor-only") == 1);
        }

        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        const modules_settings &shipped = exported.value().description().modules;
        CHECK(shipped.searchPaths == std::vector<std::filesystem::path>{"modules"});
        CHECK(shipped.required == std::vector<std::string>{"extras"});
        application game(project_desc(std::move(exported).value(), 1));
        CONJURE_REQUIRE_OK(game.initialise());
        REQUIRE(game.context().modules != nullptr);
        const modules::module_registry &registry = game.context().modules->registry();
        const modules::module_id extras = registry.find(core::string_id("extras"));
        const bool found = extras.is_valid() && registry.state(extras) == modules::module_state::LOADED;
        game.shutdown();
        CHECK(found);
    }

    TEST_CASE("export_pipeline - advance with POLL returns while the tool runs and finishes after it exits") {
        // Code sweep F490: a host that draws between two calls asks with POLL, and the call returns while cmake (or
        // dotnet) still runs. Before the fix every call waited for the tool, and the editor's window stood still
        // for as long as the build took.
        log_capture logs = {};
        temp_directory directory("engine_export_poll_tool");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "polled", {}, R"("extensions": {"build": "dist"})");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::string cmake = stepwise_waiting_cmake(directory);
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const export_settings settings = stepwise_native_settings(app, projectDir, outputDir, cmake);
        std::vector<std::string> announced = {};
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(settings, stepwise_recorder(announced));
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();

        // The first call starts the tool and returns; the next ones find it running and return as well.
        for (u32 call = 0; call < 3; ++call) {
            CAPTURE(call);
            run.advance(export_wait::POLL);
            REQUIRE_FALSE(run.finished());
            CHECK(run.current_step() == "build_game_module");
        }
        CHECK(announced == std::vector<std::string>{"build_game_module"});
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked"));

        // Released, the tool ends. A call that polls sees that and ends step 1, and the calls after it do the other
        // steps. Were the tool never to see the file, it would give up after 60 s and the export would fail.
        CONJURE_REQUIRE_OK(directory.write_text("project/release.txt", "go"));
        while (!run.finished()) {
            run.advance(export_wait::POLL);
        }
        const core::result<export_report> result = run.take_result();
        CONJURE_REQUIRE_OK(result);
        CHECK(result.value().nativeModuleBuilt);
        check_steps(result.value(), {"publish_managed", "copy_runtime"});
        CHECK(announced.size() == export_pipeline::STEP_NAMES.size() + 1);
        CHECK(announced.back() == "done");
        CHECK(std::filesystem::is_regular_file(outputDir / "project.json"));
        begun.value().reset();
        app.shutdown();
    }

    TEST_CASE("export_pipeline - cancel while a tool runs ends with CANCELLED and runs no later step") {
        // Nothing releases the tool here: the run ends without waiting for it. That the tool and what it started
        // are killed is core::process's own contract, tested with it.
        log_capture logs = {};
        temp_directory directory("engine_export_cancel_tool");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "stopped", {}, R"("extensions": {"build": "dist"})");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::string cmake = stepwise_waiting_cmake(directory);
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        const export_settings settings = stepwise_native_settings(app, projectDir, outputDir, cmake);
        std::vector<std::string> announced = {};
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(settings, stepwise_recorder(announced));
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        run.advance(export_wait::POLL);
        REQUIRE_FALSE(run.finished());
        REQUIRE(run.current_step() == "build_game_module");

        SUBCASE("cancel()") {
            run.cancel();
            CHECK(run.finished());
            CHECK(run.current_step() == "done");
            const core::result<export_report> result = run.take_result();
            CONJURE_CHECK_ERROR(result, core::error_code::CANCELLED);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.get_error().message() == "export cancelled during step 'build_game_module'");
            // A cancelled run stays ended, whichever way it is asked to go on.
            run.advance(export_wait::BLOCK);
            run.advance(export_wait::POLL);
            CHECK(run.finished());
        }
        SUBCASE("destroying the run") {}

        begun.value().reset();
        CHECK(announced == std::vector<std::string>{"build_game_module"});
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "project.json"));
        app.shutdown();
    }

    TEST_CASE("export_pipeline - a tool that fails reports the same message when polled") {
        // The two ways of waiting end a failed tool with the same words, which are the ones an export has always
        // used: the step, the tool, its exit code and the end of its output. Each of the two exports runs the tool
        // once.
        log_capture logs = {};
        temp_directory directory("engine_export_poll_failure");
        const std::filesystem::path projectDir = directory.path() / "project";
        project loaded = engine_test::write_project(projectDir, "failing", {}, R"("extensions": {"build": "dist"})");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = stepwise_native_settings(
          app, projectDir, directory.path() / "out_run", CONJURE_EXPORT_TOOL_STUB_PATH, "exit 3"
        );

        const std::string expected = std::format(
          "export step 'build_game_module' failed: '{}' exited with 3: stub failed",
          CONJURE_EXPORT_TOOL_STUB_PATH
        );
        const core::result<export_report> ran = pipeline.run(settings);
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        CHECK(ran.get_error().message() == expected);

        settings.outputDirectory = directory.path() / "out_poll";
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        while (!run.finished()) {
            run.advance(export_wait::POLL);
        }
        const core::result<export_report> polled = run.take_result();
        CONJURE_CHECK_ERROR(polled, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(polled.has_value());
        CHECK(polled.get_error().message() == expected);
        CHECK(file_text(projectDir / STUB_CALLS_FILE) ==
          "--build --preset dist --config Distribution\n--build --preset dist --config Distribution\n");
        CHECK_FALSE(std::filesystem::exists(settings.outputDirectory / "cooked"));
        begun.value().reset();
        app.shutdown();
    }

    TEST_CASE("export_pipeline - a tool that outlives the process timeout is killed when polled") {
        // The limit holds for a host that only ever polls: the call that finds the tool past it kills the tool and
        // ends the export with the words run() uses.
        log_capture logs = {};
        temp_directory directory("engine_export_poll_timeout");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "overdue", {}, R"("extensions": {"build": "dist"})");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        // conjure_process_child's sleep mode stands in for a cmake that hangs.
        const core::result<std::filesystem::path> hanging = replaying_copy(
          directory,
          std::filesystem::path(CONJURE_ENGINE_TEST_PROCESS_CHILD),
          "hanging_cmake",
          "sleep 30000\n"
        );
        CONJURE_REQUIRE_OK(hanging);
        const std::string cmake = utf8(hanging.value());
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = stepwise_native_settings(app, projectDir, outputDir, cmake);
        settings.processTimeoutSeconds = 0.5;
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        usize calls = 0;
        while (!run.finished()) {
            run.advance(export_wait::POLL);
            ++calls;
        }
        // The first call started the tool and returned, so it took more than one to see the limit pass.
        CHECK(calls > 1);
        const core::result<export_report> result = run.take_result();
        CONJURE_CHECK_ERROR(result, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.get_error().message() ==
          std::format("export step 'build_game_module' failed: '{}' timed out after 0.5 s", cmake));
        CHECK_FALSE(std::filesystem::exists(outputDir / "cooked"));
        begun.value().reset();
        app.shutdown();
    }

    TEST_CASE("export_pipeline - step 3 starts its dotnet commands one after the other when polled and a cancel "
      "removes the staging directory") {
        // The stand-in dotnet answers --version at once. Its publish and its build each write a file when they
        // start and then run until the case releases them (or 30 s have passed), so the case sees which command
        // runs. The same file holds the value of MSBUILDNODEREUSE the command was given.
        log_capture logs = {};
        temp_directory directory("engine_export_poll_dotnet");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "polled_dotnet");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("project/Game.csproj", "<Project />\n"));
        CONJURE_REQUIRE_OK(directory.write_text("Boot.csproj", "<Project />\n"));
        const core::result<std::filesystem::path> dotnet = replaying_copy(
          directory,
          std::filesystem::path(CONJURE_ENGINE_TEST_PROCESS_CHILD),
          "waiting_dotnet",
          std::format(
            "when --version echo {}\n"
            "when publish report publish_started.txt publish_release.txt MSBUILDNODEREUSE\n"
            "when build report build_started.txt build_release.txt MSBUILDNODEREUSE\n"
            "exit 2\n",
            required_dotnet_sdk_version()
          )
        );
        CONJURE_REQUIRE_OK(dotnet);
        const std::filesystem::path publishStarted = projectDir / "publish_started.txt";
        const std::filesystem::path buildStarted = projectDir / "build_started.txt";
        application_desc desc = scripted_desc(loaded, false);
        desc.config.logLevel = core::log_level::INFO;       // STAGING_LINE is an INFO line
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = stepwise_settings(outputDir);
        settings.publishManaged = true;
        settings.bootstrapProject = directory.path() / "Boot.csproj";
        settings.scriptsProject = projectDir / "Game.csproj";
        settings.dotnetExecutable = utf8(dotnet.value());
        settings.processTimeoutSeconds = 60.0;
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        run.advance(export_wait::POLL);
        run.advance(export_wait::POLL);
        REQUIRE(run.current_step() == "publish_managed");

        // The next call prepares the step and starts the publish; the calls after it find the publish running. Each
        // command is given the environment that keeps MSBuild from leaving a node behind.
        const std::string publishReport = poll_until_report(run, publishStarted);
        REQUIRE_FALSE(run.finished());
        CHECK(run.current_step() == "publish_managed");
        CHECK(publishReport.find("env=0\n") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(buildStarted));
        const std::vector<std::filesystem::path> staging = logged_paths(logs, STAGING_LINE);
        REQUIRE(staging.size() == 1);
        CHECK(std::filesystem::is_directory(staging.front()));

        // Released, the publish ends. BLOCK waits for that and starts the build: the next command, not the same one
        // again, which would have found its release file and gone on to the end of the step.
        CONJURE_REQUIRE_OK(directory.write_text("project/publish_release.txt", "go"));
        run.advance(export_wait::BLOCK);
        const std::string buildReport = poll_until_report(run, buildStarted);
        REQUIRE_FALSE(run.finished());
        CHECK(run.current_step() == "publish_managed");
        CHECK(buildReport.find("env=0\n") != std::string::npos);
        CHECK(std::filesystem::is_directory(staging.front()));

        // Cancelled while the build runs: the run ends at once, and the staging directory goes with it.
        run.cancel();
        const core::result<export_report> result = run.take_result();
        CONJURE_CHECK_ERROR(result, core::error_code::CANCELLED);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.get_error().message() == "export cancelled during step 'publish_managed'");
        CHECK_FALSE(std::filesystem::exists(staging.front()));
        CHECK_FALSE(std::filesystem::exists(outputDir / "project.json"));
        begun.value().reset();
        app.shutdown();
    }

    TEST_CASE("regression - F490 an export whose scripts change while it runs warns that they may not match the "
      "assets") {
        // Step 2 packs the scenes, and step 3 builds the scripts later: a class renamed in between is missing in the
        // game although a scene names it. The stand-in dotnet builds until the case releases it.
        log_capture logs = {};
        temp_directory directory("engine_export_scripts_changed");
        const std::filesystem::path prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        project loaded = engine_test::write_project(projectDir, "scripts_changed");
        const std::filesystem::path scripts = projectDir / "assets" / "scripts";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("project/Game.csproj", "<Project />\n"));
        write_file(scripts / "Player.cs", "class Player {}\n");
        write_file(scripts / "Enemies" / "Slime.cs", "class Slime {}\n");
        CONJURE_REQUIRE_OK(directory.write_text("project/build_list.txt", std::format(
          "script {}\nscript {}\n",
          utf8(scripts / "Enemies" / "Slime.cs"),
          utf8(scripts / "Player.cs")
        )));
        const core::result<std::filesystem::path> dotnet = replaying_copy(
          directory,
          std::filesystem::path(CONJURE_ENGINE_TEST_PROCESS_CHILD),
          "waiting_dotnet",
          std::format(
            "when --version echo {}\n"
            "when build build-list build_list.txt report build_started.txt build_release.txt\n"
            "exit 2\n",
            required_dotnet_sdk_version()
          )
        );
        CONJURE_REQUIRE_OK(dotnet);
        application app(scripted_desc(loaded, false));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = stepwise_settings(outputDir);
        settings.publishManaged = true;
        settings.prebuiltManagedDirectory = prebuilt;
        settings.scriptsProject = projectDir / "Game.csproj";
        settings.dotnetExecutable = utf8(dotnet.value());
        settings.processTimeoutSeconds = 60.0;
        core::result<std::unique_ptr<export_run>> begun = pipeline.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        REQUIRE_FALSE(poll_until_report(run, projectDir / "build_started.txt").empty());

        usize expected = 1;
        std::error_code error = {};
        SUBCASE("a script was saved") {
            write_file(scripts / "Enemies" / "Slime.cs", "class GreenSlime {}\n");
        }
        SUBCASE("a script was added") {
            write_file(scripts / "Enemies" / "Bat.cs", "class Bat {}\n");
        }
        SUBCASE("a script was deleted") {
            REQUIRE(std::filesystem::remove(scripts / "Player.cs", error));
        }
        SUBCASE("only the build wrote, and an asset changed") {
            const std::filesystem::path artifacts = projectDir / ".conjure" / "scripts";
            write_file(artifacts / "obj" / "Game.AssemblyInfo.cs", "// generated\n");
            write_file(artifacts / "bin" / "Release" / "Copied.cs", "// generated\n");
            // And where a build that isn't the editor's writes.
            write_file(scripts / "obj" / "Game.AssemblyInfo.cs", "// generated\n");
            write_file(scripts / "bin" / "Release" / "Copied.cs", "// generated\n");
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "changed"));
            expected = 0;
        }
        CONJURE_REQUIRE_OK(directory.write_text("project/build_release.txt", "go"));
        while (!run.finished()) {
            run.advance(export_wait::BLOCK);
        }
        const core::result<export_report> result = run.take_result();
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(
          result.value(),
          "Scripts changed while the export ran. Export again to be sure they match."
        ) == expected);
        begun.value().reset();
        app.shutdown();
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Assets that script fields name (#267)

namespace {

    // The assets of the cases below, by the id their .meta files give them.
    constexpr std::string_view SCRIPT_ASSET_SINGLE = "11111111-0000-4000-8000-000000000001";
    constexpr std::string_view SCRIPT_ASSET_LISTED = "11111111-0000-4000-8000-000000000002";
    constexpr std::string_view SCRIPT_ASSET_PREFAB = "11111111-0000-4000-8000-000000000003";
    constexpr std::string_view SCRIPT_ASSET_NESTED = "11111111-0000-4000-8000-000000000004";
    constexpr std::string_view SCRIPT_ASSET_ENTITY_FIELD = "11111111-0000-4000-8000-000000000005";
    constexpr std::string_view SCRIPT_ASSET_DELETED = "11111111-0000-4000-8000-00000000dead";

    /// <summary>
    /// Writes a file below the project's assets folder, with a .meta file that gives it 'id'.
    /// </summary>
    void write_script_asset(
      const temp_directory &directory,
      std::string_view path,
      std::string_view importer,
      std::string_view id,
      std::string_view text
    ) {
        const std::string file = std::format("project/assets/{}", path);
        CONJURE_REQUIRE_OK(directory.write_text(file, text));
        CONJURE_REQUIRE_OK(directory.write_text(
          file + ".meta",
          std::format(
            R"({{"importer": "{}", "importerVersion": 1, "schema": 1, "settings": {{}}, "subAssets": {{}},
            "uuid": "{}"}})",
            importer,
            id
          )
        ));
    }

    /// <summary>
    /// The archive of one entity named 'entity' whose only script has the members 'script' ("fields" and any other).
    /// </summary>
    [[nodiscard]] std::string script_archive(std::string_view entity, std::string_view script) {
        return std::format(
          R"("archive": {{"entities": [{{"components": {{
            "conjure.scene.guid": {{"value": "22222222-0000-4000-8000-000000000001"}},
            "conjure.scene.name": {{"value": "{}"}},
            "conjure.scripting.script_component": {{"scripts": [{{"class": "Game.Spawner", "hash": 7, {}}}]}}}}}}]}})",
          entity,
          script
        );
    }

    // The startup scene is always covered. A different candidate makes a computed name distinguishable
    // from a typed argument even when the project has no Always Export entries.
    void write_unlisted_scene(const temp_directory &directory) {
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/scenes/unlisted.scene.json",
            R"({"format":"conjure.scene","version":1,"name":"B","settings":{},"roots":[],"archive":{"entities":[]}})"
        ));
    }

    /// <summary>
    /// Writes the assets a script of the startup scene may name: two data files, a prefab whose own script names a
    /// third, one that only a field for entities holds and one that nothing names.
    /// </summary>
    void write_script_assets(const temp_directory &directory) {
        constexpr std::string_view BYTES = "conjure.assets.binary";
        write_script_asset(directory, "data/single.bytes", BYTES, SCRIPT_ASSET_SINGLE, "single");
        write_script_asset(directory, "data/listed.bytes", BYTES, SCRIPT_ASSET_LISTED, "listed");
        write_script_asset(directory, "data/nested.bytes", BYTES, SCRIPT_ASSET_NESTED, "nested");
        write_script_asset(directory, "data/entity.bytes", BYTES, SCRIPT_ASSET_ENTITY_FIELD, "entity");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/unused.bytes", "unused"));
        const std::string inner = std::format(R"("fields": {{"Loot": "{}"}})", SCRIPT_ASSET_NESTED);
        write_script_asset(
          directory,
          "prefabs/chest.prefab.json",
          "conjure.scene.prefab_importer",
          SCRIPT_ASSET_PREFAB,
          std::format(
            R"({{"format": "conjure.prefab", "version": 1, "name": "Chest", {}}})", script_archive("Chest", inner)
          )
        );
    }

    /// <summary>
    /// Writes a project whose startup scene holds one script with the members 'script', and the assets that script
    /// may name (write_script_assets). 'settings' are further members of project.json. Returns what the export of
    /// its content answered.
    /// </summary>
    [[nodiscard]] core::result<export_report> export_script_scene(
      const temp_directory &directory,
      std::string_view script,
      std::string_view settings = {}
    ) {
        write_script_assets(directory);
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/scenes/start.scene.json",
          std::format(
            R"({{"format": "conjure.scene", "version": 1, "name": "start", "settings": {{}},
            "roots": ["22222222-0000-4000-8000-000000000001"], {}}})",
            script_archive("Spawn point", script)
          )
        ));
        const project loaded = engine_test::write_project(
          directory.path() / "project", "script_fields", "scenes/start.scene.json", settings
        );
        return export_content(loaded, directory.path() / "out");
    }

    [[nodiscard]] std::string joined_paths(const std::vector<std::string> &paths) {
        std::string text = {};
        for (const std::string &path : paths) {
            text += std::format("{}{}", text.empty() ? "" : ", ", path);
        }
        return text;
    }

    /// <summary>
    /// The files of the exported pack whose path starts with 'prefix', sorted, without it, one after the other
    /// ("a, b").
    /// </summary>
    [[nodiscard]] std::string exported_assets(const temp_directory &directory, std::string_view prefix) {
        const core::result<core::json::document> manifest =
          core::json::document::parse_file(directory.path() / "out" / "cooked" / "manifest.json");
        CONJURE_REQUIRE_OK(manifest);
        std::vector<std::string> paths = {};
        for (const core::json::value entry : manifest.value().root()) {
            const std::string_view name = entry["name"].as_string();
            if (name.starts_with(prefix)) {
                paths.emplace_back(name.substr(prefix.size()));
            }
        }
        std::sort(paths.begin(), paths.end());
        return joined_paths(paths);
    }

    // The project's own files.
    [[nodiscard]] std::string exported_project_assets(const temp_directory &directory) {
        return exported_assets(directory, "assets://");
    }

    // The files of modules, as "<module>/<file>".
    [[nodiscard]] std::string exported_module_assets(const temp_directory &directory) {
        return exported_assets(directory, "modules://");
    }
}

TEST_SUITE("engine/export_script_assets") {

    TEST_CASE("export_pipeline - a C# component keeps its AssetId without a running assembly") {
        log_capture logs = {};
        const temp_directory directory("engine_export_component_id");
        write_script_asset(directory, "data/single.bytes", "conjure.assets.binary", SCRIPT_ASSET_SINGLE, "one");
        write_script_asset(directory, "data/entity.bytes", "conjure.assets.binary", SCRIPT_ASSET_ENTITY_FIELD, "two");
        std::string component = "Game.Drop";
        bool known = true;
        bool missing = false;
        bool registered = false;
        SUBCASE("typed and switched off") {}
        SUBCASE("the runtime describes a component from a module") {
            registered = true;
        }
        SUBCASE("typed but missing") {
            missing = true;
        }
        SUBCASE("a saved component from an assembly with no sources") {
            component = "Library.Drop";
            known = false;
        }
        if (known && !registered) {
            CONJURE_REQUIRE_OK(directory.write_text(
              "project/assets/Drop.cs",
              "namespace Game; [EcsComponent] public struct Drop { public AssetId Other, Item; public int Amount; }"
            ));
        }
        const auto scene = std::format(R"({{
          "format":"conjure.scene","version":1,"name":"start","settings":{{}},
          "roots":["{}"],"archive":{{"entities":[{{"components":{{
            "conjure.scene.guid":{{"value":"{}"}},"conjure.scene.name":{{"value":"Gate"}},
            "{}":{{"item":"{}"{}}},"{}:off":{{}}
          }}}}]}}
        }})", SCRIPT_ASSET_ENTITY_FIELD, SCRIPT_ASSET_ENTITY_FIELD, component,
          missing ? SCRIPT_ASSET_DELETED : SCRIPT_ASSET_SINGLE,
          known ? std::format(R"(,"oldField":"{}")", SCRIPT_ASSET_ENTITY_FIELD) : "", component);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/start.scene.json", scene));
        const auto loaded = engine_test::write_project(directory.path() / "project", "carry", "start.scene.json");
        for (u32 pass = 0; pass < 2; ++pass) {
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            if (registered) {
                const std::array<ecs::dynamic_field_desc, 1> fields = {{
                  {core::string_id::intern("item"), core::reflect::type_id_of<core::uuid>(), 0}
                }};
                ecs::dynamic_component_desc drop = {};
                drop.name = core::string_id(component);
                drop.size = sizeof(core::uuid);
                drop.alignment = alignof(core::uuid);
                drop.fields = fields;
                drop.flags = ecs::component_flags::SWITCHABLE;
                CONJURE_REQUIRE_OK(app.context().components->register_dynamic(drop));
            }
            export_pipeline pipeline(app.context());
            export_settings options = {};
            options.outputDirectory = directory.path() / "out";
            options.replaceEarlierExport = true;
            options.buildNativeModule = false;
            options.publishManaged = false;
            options.copyRuntime = false;
            const auto result = pipeline.run(options);
            app.shutdown();
            CONJURE_REQUIRE_OK(result);
            const auto expected = missing ? "start.scene.json" : "data/single.bytes, start.scene.json";
            CHECK(exported_project_assets(directory) == expected);
            CHECK(count_warnings(result.value(), SCRIPT_ASSET_ENTITY_FIELD) == 0);
            CHECK(count_warnings(result.value(), SCRIPT_ASSET_DELETED) == (missing ? 1u : 0u));
            if (missing) {
                CHECK(count_warnings(result.value(), "field 'item'") == 1);
                CHECK(count_warnings(result.value(), "Game.Drop") == 1);
            }
        }
    }

    TEST_CASE("export_pipeline - literal script defaults and engine calls extend the prefab closure before build") {
        log_capture logs = {};
        const temp_directory directory("engine_export_code_defaults");
        constexpr auto CODE = R"cs(namespace Game;
class Spawner : ScriptBehaviour {
    public AssetRef<Sound> Sound = new(new AssetId(0x1111111100004000UL, 0x8000_0000_0000_0001UL));
    public string Hint = "11111111-0000-4000-8000-000000000002";
    public AssetRef<Sound> Silent = new(new AssetId(0, 0));
    void Use() {
        global::Conjure.Prefab.Find(@"assets://prefabs/chest.prefab.json");
        Conjure.Scene.Load("assets://scenes/start.scene.json", true);
        // Scene.Load("assets://data/entity.bytes");
        MyScene.Load("assets://data/entity.bytes");
        Other.AssetRef<Sound>.Find("assets://data/entity.bytes");
        string log = "Prefab.Find(\"assets://data/unused.bytes\")";
    }
})cs";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Spawn.cs", CODE));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(exported_project_assets(directory) ==
          "data/entity.bytes, data/listed.bytes, data/nested.bytes, data/single.bytes, "
          "prefabs/chest.prefab.json, scenes/start.scene.json");
        CHECK(count_warnings(result.value(), "Always Export") == 0);
    }

    TEST_CASE("export_pipeline - a literal scene followed by another argument needs no path warning") {
        log_capture logs = {};
        const temp_directory directory("engine_export_second_argument");
        write_unlisted_scene(directory);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs",
          R"(class Door { void Open() { Scene.Load("assets://scenes/unlisted.scene.json", true); } })"
        ));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(exported_project_assets(directory) == "scenes/start.scene.json, scenes/unlisted.scene.json");
        CHECK(count_warnings(result.value(), "Scene.Load builds an asset path") == 0);
    }

    TEST_CASE("export_pipeline - named path calls keep their files and identify missing or unreadable paths") {
        log_capture logs = {};
        const temp_directory directory("engine_export_named_paths");
        write_unlisted_scene(directory);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs", R"cs(class Door {
    void Open() {
        Scene.Load(additive: true, path: "assets://scenes/unlisted.scene.json");
        AssetRef<Sound>.Find(path: @"assets://data/single.bytes");
        Prefab.Find(path: "assets://prefabs/chest.prefab.json");
        Scene.Load(path: "assets://levels/gone.scene.json");
        Prefab.Find(path: "assets://gone.prefab.json");
        AssetRef<Sound>.Find(path: "assets://data/gone.bytes");
        Scene.Load(additive: Check(1, 2), path: "assets://levels/lost.scene.json");
        Scene.Load("assets://levels/also-lost.scene.json");
        Scene.Load(path: "assets://levels/\u0061.scene.json");
        Log("assets://ignore.bytes");
    }
})cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(exported_project_assets(directory) ==
          "data/nested.bytes, data/single.bytes, prefabs/chest.prefab.json, "
          "scenes/start.scene.json, scenes/unlisted.scene.json");
        CHECK(count_warnings(result.value(), "Door.cs, line 6, Scene.Load") == 1);
        CHECK(count_warnings(result.value(), "Door.cs, line 7, Prefab.Find") == 1);
        CHECK(count_warnings(result.value(), "Door.cs, line 8, AssetRef.Find") == 1);
        CHECK(count_warnings(result.value(), "Door.cs, line 9, Scene.Load") == 1);
        CHECK(count_warnings(result.value(), "Door.cs, line 10, Scene.Load") == 1);
        CHECK(count_warnings(result.value(), "Door.cs, line 11, Scene.Load") == 1);
        CHECK(count_warnings(result.value(), "cannot read the path") == 1);
        CHECK(count_warnings(result.value(), "in the export. Check the path, and that the file is imported.") == 5);
        CHECK(count_warnings(result.value(), "Scene.Load cannot use 'assets://levels/gone.scene.json'") == 1);
        CHECK(count_warnings(result.value(), "gone.scene.json") == 1);
        CHECK(count_warnings(result.value(), "ignore.bytes") == 0);
    }

    TEST_CASE("export_pipeline - tracked loads find the named path after either request or additive") {
        log_capture logs = {};
        const temp_directory directory("engine_export_tracked_paths");
        write_unlisted_scene(directory);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs", R"cs(class Door {
    void Open() {
        Scene.Load(request: out var load, path: "assets://scenes/unlisted.scene.json");
        Scene.Load(request: out _, additive: Check(1, 2), path: "assets://levels/gone.scene.json");
        Scene.Load(additive: Check(1, 2), @request: out _, @path: "assets://levels/lost.scene.json");
    }
})cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(exported_project_assets(directory) == "scenes/start.scene.json, scenes/unlisted.scene.json");
        CHECK(count_warnings(result.value(), "Scene.Load builds an asset path") == 0);
        CHECK(count_warnings(result.value(), "Scene.Load cannot use 'assets://levels/gone.scene.json'") == 1);
        CHECK(count_warnings(result.value(), "Scene.Load cannot use 'assets://levels/lost.scene.json'") == 1);
    }

    TEST_CASE("export_pipeline - only complete scene choices avoid a computed path warning") {
        log_capture logs = {};
        const temp_directory directory("engine_export_choices");
        write_unlisted_scene(directory);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Choices.cs", R"cs(class Menu {
    void Go() {
        Scene.Load("assets://levels/" + (won ? "win" : "lose") + ".scene.json");
        Prefab.Find(folder + (boss ? "boss" : "bat"));
        Scene.Load(PathOf(won ? "Win" : "Lose"));
        Scene.Load(won ? "Win" : "Lose");
        Scene.Load(HasWon() ? "assets://data/single.bytes" : "assets://data/listed.bytes");
        Scene.Load(wins[offset] ? "assets://data/single.bytes" : "assets://data/listed.bytes");
    }
})cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Choices.cs, line 3, Scene.Load builds") == 1);
        CHECK(count_warnings(result.value(), "from 'assets://levels/'") == 1);
        CHECK(count_warnings(result.value(), "Choices.cs, line 4, Prefab.Find(folder)") == 1);
        CHECK(count_warnings(result.value(), "Choices.cs, line 5, Scene.Load builds") == 1);
        CHECK(count_warnings(result.value(), "Choices.cs, line 6, Scene.Load builds") == 1);
        CHECK(count_warnings(result.value(), "Always Export") == 4);
        CHECK(exported_project_assets(directory) == "data/listed.bytes, data/single.bytes, scenes/start.scene.json");
    }

    TEST_CASE("export_pipeline - named and indexed arguments and typed scene alternatives are quiet") {
        log_capture logs = {};
        const temp_directory directory("engine_export_typed_choices");
        write_unlisted_scene(directory);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Menu.cs", R"cs(class Menu {
    public AssetRef<SceneAsset>[] Levels;
    public List<AssetRef<SceneAsset>> More;
    public AssetRef<SceneAsset>? Victory;
    public AssetRef<SceneAsset> Defeat;
    void Go() {
        Scene.Load(Levels[Order[index]]);
        Scene.Load(More[Current()]);
        Scene.Load(Won() ? Victory : Defeat);
        Scene.Load(path: "assets://data/single.bytes");
        Scene.Load(level.Scene);
        Scene.Load(Won() ? Victory : Compute());
    }
})cs"));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Level.cs",
            "class Level { public AssetRef<SceneAsset> Scene; }"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Menu.cs, line 12, Scene.Load") == 1);
        CHECK(count_warnings(result.value(), "Always Export") == 1);
        CHECK(exported_project_assets(directory) == "data/single.bytes, scenes/start.scene.json");
    }

    TEST_CASE("export_pipeline - a string declaration prevents unrelated names from hiding computed calls") {
        log_capture logs = {};
        const temp_directory directory("engine_export_shadowed");
        write_unlisted_scene(directory);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Menu.cs", R"cs(class Other {
    const string path = "assets://levels/";
    void Go() { const string secret = "assets://else/"; }
}
class Menu {
    void Open(string path) { Scene.Load(path); }
    void Open(AssetRef<SceneAsset> level) { Scene.Load(level); }
    void Open(string level) { Scene.Load(level); }
    void Spawn() { Prefab.Find(secret + kind); }
})cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Scene.Load(path) builds an asset path.") == 1);
        CHECK(count_warnings(result.value(), "Scene.Load(level) builds an asset path.") == 1);
        CHECK(count_warnings(result.value(), "Prefab.Find(secret) builds an asset path.") == 1);
    }

    TEST_CASE("export_pipeline - unrelated reference names cannot hide scene choices") {
        log_capture logs = {};
        const temp_directory directory("engine_export_scoped_names");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/levels/more.scene.json",
            R"({"format":"conjure.scene","version":1,"name":"More","settings":{},"roots":[],"archive":{"entities":[]}})"
        ));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs", R"cs(namespace Game;
class Door {
    public AssetRef<SceneAsset> Level;
    void Open(AssetRef<SceneAsset> level) {}
}
class Save { public string Level; }
class BaseMenu { public AssetRef<SceneAsset> Home; }
)cs"));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Menu.cs", R"cs(namespace Game;
class Menu : BaseMenu {
    void Open(Save save) {
        var level = $"assets://levels/{_index}.scene.json";
        Scene.Load(level);
        Scene.Load(save.Level);
        Scene.Load(Home);
    }
    void Next() { names.ForEach(level => Scene.Load(level)); }
})cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Menu.cs, line 5, Scene.Load(level) builds") == 1);
        CHECK(count_warnings(result.value(), "Menu.cs, line 6, Scene.Load(save.Level) builds") == 1);
        CHECK(count_warnings(result.value(), "Menu.cs, line 9, Scene.Load(level) builds") == 1);
        CHECK(count_warnings(result.value(), "Always Export") == 3);
    }

    TEST_CASE("export_pipeline - a folder constant and a fixed suffix pack the single named file") {
        log_capture logs = {};
        const temp_directory directory("engine_export_constant_join");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Menu.cs", R"cs(namespace Game;
class Paths {
    public static class Loot {
        public const string Folder = "assets://prefabs/";
        public const string Data = "assets://data/";
        public const string Coin = Data + "single.bytes";
        public const string Reward = "assets://data/listed.bytes";
    }
}
class Menu {
    void Go() {
        Prefab.Find(Paths.Loot.Folder + "chest.prefab.json");
        AssetRef<Sound>.Find(Paths.Loot.Coin);
        AssetRef<Sound>.Find(Paths.Loot.Reward);
    }
})cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Always Export") == 0);
        CHECK(exported_project_assets(directory) ==
            "data/listed.bytes, data/nested.bytes, data/single.bytes, "
            "prefabs/chest.prefab.json, scenes/start.scene.json");
    }

    TEST_CASE("export_pipeline - folder constants follow their block and retain ambiguous matches") {
        log_capture logs = {};
        const temp_directory directory("engine_export_local_folders");
        constexpr auto LEVEL =
          R"({"format":"conjure.scene","version":1,"name":"Exit","settings":{},"roots":[],"archive":{"entities":[]}})";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/one/exit.scene.json", LEVEL));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/two/exit.scene.json", LEVEL));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/one/unused.scene.json", LEVEL));
        SUBCASE("a local belongs to the enclosing method including its nested blocks") {
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/Menu.cs", R"cs(class Menu {
    void One() { const string Folder = "assets://one/"; Scene.Load(Folder + "exit.scene.json"); }
    void Two() {
        const string Folder = "assets://two/";
        if (Ready()) { Scene.Load(Folder + "exit.scene.json"); }
    }
})cs"));
        }
        SUBCASE("a local shadow ends at the closing brace") {
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/Menu.cs", R"cs(class Menu {
    const string Folder = "assets://one/";
    void One() { Scene.Load(Folder + "exit.scene.json"); }
    void Two() {
        const string Folder = "assets://two/";
        const string Exit = Folder + "exit.scene.json";
        Scene.Load(Exit);
    }
})cs"));
        }
        SUBCASE("an unqualified name with two possible owners keeps both files") {
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/Menu.cs", R"cs(using static One;
class One { public const string Folder = "assets://one/"; }
class Two { public const string Folder = "assets://two/"; }
class Menu { void Go() { Scene.Load(Folder + "exit.scene.json"); } })cs"));
        }
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Always Export") == 0);
        CHECK(exported_project_assets(directory) ==
          "one/exit.scene.json, scenes/start.scene.json, two/exit.scene.json");
    }

    TEST_CASE("export_pipeline - an interpolated constant and an unknown scene name use different coverage") {
        log_capture logs = {};
        const temp_directory directory("engine_export_interpolated");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/levels/more.scene.json",
            R"({"format":"conjure.scene","version":1,"name":"More","settings":{},"roots":[],"archive":{"entities":[]}})"
        ));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Menu.cs", R"cs(class Paths {
    public static class Game { public const string Levels = "assets://levels/"; }
}
class Menu {
    void Open(string name) {
        Scene.Load($"{Paths.Game.Levels}{name}.scene.json");
        Scene.Load(Choose());
    }
})cs"));
        std::string_view settings = {};
        u32 folder = 1;
        u32 unknown = 1;
        SUBCASE("no listed files") {}
        SUBCASE("the known folder") {
            write_unlisted_scene(directory);
            settings = R"("assets":{"always_include":["assets://levels/more.scene.json"]})";
            folder = 0;
        }
        SUBCASE("all candidate scenes") {
            settings = R"("assets":{"always_include":["assets://levels/more.scene.json"]})";
            folder = 0;
            unknown = 0;
        }
        const auto result = export_script_scene(directory, R"("fields": {})", settings);
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "from 'assets://levels/'") == folder);
        CHECK(count_warnings(result.value(), "Always Export") == folder + unknown);
    }

    TEST_CASE("export_pipeline - compiled whole paths and literal ids work in every expression") {
        log_capture logs = {};
        const temp_directory directory("engine_export_expressions");
        constexpr auto CODE = R"cs(namespace Game;
class Assets {
    static readonly LevelInfo[] Levels = { new("One", "assets://data/listed.bytes") };
    public Prefab Prize { get; } = new(new AssetId(0x1111111100004000ul, 0x8000000000000003ul));
    public void Open(bool won) {
        Scene.Load(won ? "assets://data/single.bytes" : "assets://data/entity.bytes");
        Spawn("assets://prefabs/chest.prefab.json");
        var id = new AssetId(0x1111111100004000UL, 0x8000_0000_0000_0002UL);
        string suffix = "assets://data/unused.bytes" + tail;
        var part = head + "assets://data/unused.bytes";
        const string log = "assets://not-found.bytes";
        const string api = "3fa85f64-5717-4562-b3fc-2c963f66afa6";
        const string script = "assets://Assets.cs";
    }
})cs";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Assets.cs", CODE));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(exported_project_assets(directory) ==
              "data/entity.bytes, data/listed.bytes, data/nested.bytes, data/single.bytes, "
              "prefabs/chest.prefab.json, scenes/start.scene.json");
        CHECK(count_warnings(result.value(), "Always Export") == 0);
        CHECK(count_warnings(result.value(), "is no asset of this project") == 0);
    }

    TEST_CASE("export_pipeline - a method or property can be the only user of a literal id") {
        log_capture logs = {};
        const temp_directory directory("engine_export_expression_id");
        std::string_view code = {};
        SUBCASE("method") {
            code = "class Door { void Go() { Use(new AssetId(0x1111111100004000UL,0x8000000000000001UL)); }}";
        }
        SUBCASE("property") {
            code = "class Door { Drop Item {get;} = new(new AssetId(0x1111111100004000UL,0x8000000000000001UL)); }";
        }
        SUBCASE("target typed id") {
            code = "class Door { void Go() { AssetId coin = new(0x1111111100004000UL,0x8000000000000001UL); }}";
        }
        SUBCASE("local path") {
            code = R"(class Door { void Go() { var path = "assets://data/single.bytes"; }})";
        }
        SUBCASE("helper argument") {
            code = R"cs(class Door { void Go() { Use("assets://data/single.bytes"); }})cs";
        }
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs", code));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(exported_project_assets(directory) == "data/single.bytes, scenes/start.scene.json");
    }

    TEST_CASE("export_pipeline - scene fields stay export roots without runtime preloading") {
        log_capture logs = {};
        const temp_directory directory("engine_export_script_scene");
        constexpr auto NEXT = "22222222-0000-4000-8000-000000000002";
        write_script_asset(
          directory, "scenes/next.scene.json", "conjure.scene.scene_importer", NEXT,
          R"({"format":"conjure.scene","version":1,"name":"Next","settings":{},"roots":[],"archive":{"entities":[]}})"
        );
        const auto result = export_script_scene(directory, std::format(R"("fields": {{"Rooms": ["{}"]}})", NEXT));
        CONJURE_REQUIRE_OK(result);
        CHECK(exported_project_assets(directory) == "scenes/next.scene.json, scenes/start.scene.json");
    }

    TEST_CASE("export_pipeline - only unresolved engine calls and asset fields need a warning") {
        log_capture logs = {};
        const temp_directory directory("engine_export_unresolved");
        write_unlisted_scene(directory);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs", R"cs(class Door {
    public AssetId Unknown = Assets.Clip;
    void Open(AssetRef<Sound> audio, string hint = "assets://data/single.bytes") {
        global::Conjure.AssetRef<Sound>.Find(path);
        Scene.Load(dynamicName, true);
        Prefab.Find(folder + name);
        Other.Prefab.Find(folder + name);
        const string Here = "assets://scenes/start.scene.json";
        Scene.Load(Here, true);
    }
})cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Door.cs, line 2, Unknown") == 1);
        CHECK(count_warnings(result.value(), "Door.cs, line 4, AssetRef.Find(path)") == 1);
        CHECK(count_warnings(result.value(), "Door.cs, line 5, Scene.Load(dynamicName)") == 1);
        CHECK(count_warnings(result.value(), "Door.cs, line 6, Prefab.Find(folder)") == 1);
        CHECK(count_warnings(result.value(), "Always Export") == 4);
        CHECK(exported_project_assets(directory) == "data/single.bytes, scenes/start.scene.json");
    }

    TEST_CASE("export_pipeline - empty fields and nonasset expressions are quiet") {
        log_capture logs = {};
        const temp_directory directory("engine_export_quiet_defaults");
        constexpr auto CODE = R"cs(class Music {
    public AssetRef<Sound> Clip = default;
    public AssetRef<Sound> Silent = new();
    public AssetRef<Sound>[] Clips = [];
    public AssetRef<Sound>[] Empty = Array.Empty<AssetRef<Sound>>();
    public AssetRef<Sound>[] Missing = null;
    private AssetId _last = AssetId.Null;
    const string Site = "https://example.com/a";
    const string Piece = "assets://data/single.bytes" + suffix;
    string Version = "https://example.com/" + suffix;
    string Neither = $"assets://data/unused.bytes";
    public void Play(AssetRef<Sound> clip, float volume = 1.0f) {}
    bool Holds(AssetId id) => _last == id;
    void Go() {
        AssetRef<Sound>.Find("https://example.com/" + suffix);
        Prefab.Find("save://levels/" + suffix);
        Other.AssetRef<Sound>.Find("assets://data/" + suffix);
        MyScene.Load(levelName);
    }
})cs";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Music.cs", CODE));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(exported_project_assets(directory) == "scenes/start.scene.json");
        CHECK(count_warnings(result.value(), "Always Export") == 0);
        CHECK(count_warnings(result.value(), "is no asset of this project") == 0);
    }

    TEST_CASE("export_pipeline - typed scene arguments and whole constants across sources are quiet") {
        log_capture logs = {};
        const temp_directory directory("engine_export_known_arguments");
        write_unlisted_scene(directory);
        constexpr auto CODE = R"cs(namespace Game;
class Door {
    public AssetRef<SceneAsset> NextLevel;
    void Go(AssetRef<SceneAsset> level) {
        AssetRef<SceneAsset> local = level;
        Scene.Load(this.NextLevel);
        Scene.Load(level);
        Scene.Load(local, true);
        Prefab.Find(Paths.Reward);
        global::Conjure.AssetRef<Sound>.Find(Paths.Sound);
    }
})cs";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs", CODE));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Paths.cs", R"cs(namespace Game;
class Paths {
    public const string Reward = "assets://prefabs/chest.prefab.json";
    public static readonly string Sound = "assets://data/single.bytes";
})cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Always Export") == 0);
        CHECK(exported_project_assets(directory) ==
              "data/nested.bytes, data/single.bytes, prefabs/chest.prefab.json, scenes/start.scene.json");
    }

    TEST_CASE("export_pipeline - source literals preserve quotes and escaped backslashes") {
        const temp_directory directory("engine_export_quotes");
        constexpr std::string_view CODE = R"cs(class Paths {
    const string First = "assets://sub\\file";
    const string Second = "assets://a\"b";
    const string Third = @"assets://c""d";
})cs";
        CONJURE_REQUIRE_OK(directory.write_text("Paths.cs", CODE));
        project_script script = {};
        script.file = directory.path() / "Paths.cs";
        script.hash = core::hash::fnv1a64(CODE);
        csharp::source_assets found = {};
        REQUIRE(csharp::read_project_source(script, &found).isComplete);
        REQUIRE(found.sites.size() == 3);
        CHECK(found.sites[0].path == "assets://sub\\file");
        CHECK(found.sites[1].path == "assets://a\"b");
        CHECK(found.sites[2].path == "assets://c\"d");
    }

    TEST_CASE("export_pipeline - Unicode spaces break words but survive inside file names") {
        log_capture logs = {};
        const temp_directory directory("engine_export_unicode_space");
        write_unlisted_scene(directory);
        constexpr std::string_view CODE =
          "class\xE3\x80\x80" "Door { void Open() {\n"
          " Scene\xC2\xA0.Load(\"assets://data/full\xE3\x80\x80" "width.bytes\");\n"
          " Prefab.Find(\"assets://data/no\xC2\xA0" "break.bytes\");\n"
          " Scene\xE3\x80\x80.Load(path); } }";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs", CODE));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/full\xE3\x80\x80" "width.bytes", "1"));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/no\xC2\xA0" "break.bytes", "2"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(exported_project_assets(directory) ==
              "data/full\xE3\x80\x80" "width.bytes, data/no\xC2\xA0" "break.bytes, scenes/start.scene.json");
        CHECK(count_warnings(result.value(), "Door.cs, line 4, Scene.Load(path)") == 1);
    }

    TEST_CASE("export_pipeline - an excluded obj script cannot introduce an asset") {
        log_capture logs = {};
        const temp_directory directory("engine_export_obj_code");
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/obj/Made.cs", R"(class Old { const string File = "assets://data/single.bytes"; })"
        ));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(exported_project_assets(directory) == "scenes/start.scene.json");
    }

    TEST_CASE("export_pipeline - Always Export checks only plausible targets of a computed call") {
        log_capture logs = {};
        const temp_directory directory("engine_export_matching_candidates");
        auto call = "Prefab.Find(Paths.Folder + kind)";
        std::string_view settings = {};
        bool covered = false;
        SUBCASE("no entry for the folder") {}
        SUBCASE("prefab only") {
            settings = R"("assets":{"always_include":["assets://prefabs/chest.prefab.json"]})";
            covered = true;
        }
        SUBCASE("scene only") {
            call = "Scene.Load(Paths.Folder + kind, true)";
            settings = R"("assets":{"always_include":["assets://prefabs/door.scene.json"]})";
            covered = true;
        }
        SUBCASE("asset lookup needs both") {
            call = "AssetRef<Item>.Find(Paths.Folder + kind)";
            settings = R"("assets":{"always_include":["assets://prefabs/door.scene.json"]})";
        }
        SUBCASE("asset lookup excludes scripts and unsupported files") {
            call = "AssetRef<Item>.Find(Paths.Folder + kind)";
            settings = R"("assets":{"always_include":[
                "assets://prefabs/door.scene.json", "assets://prefabs/chest.prefab.json"]})";
            covered = true;
        }
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/prefabs/Drop.cs",
          std::format("class Drop {{ void Spawn(string kind) {{ {}; }} }}", call)
        ));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Paths.cs",
          R"(class Paths { public const string Folder = "assets://prefabs/"; })"
        ));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/prefabs/readme.unknown", "unused"));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/prefabs/door.scene.json",
          R"({"format":"conjure.scene","version":1,"name":"Door","settings":{},"roots":[],"archive":{"entities":[]}})"
        ));
        const auto result = export_script_scene(directory, R"("fields": {})", settings);
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Always Export") == (covered ? 0u : 1u));
        CHECK(count_warnings(result.value(), "from 'assets://prefabs/'") == (covered ? 0u : 1u));
        CHECK(count_warnings(result.value(), "is no asset of this project") == 0);
    }

    TEST_CASE("export_pipeline - whole-project scanning still reports computed engine content") {
        log_capture logs = {};
        const temp_directory directory("engine_export_optional_shapes");
        const project loaded = engine_test::write_project(directory.path() / "project", "all");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Shapes.cs", R"cs(class Shapes {
    const string Skies = "engine://skies/";
    void Show(string name) {
        AssetRef<MeshAsset>.Find("engine://shapes/" + name);
        AssetRef<Texture>.Find(Skies + name);
        Scene.Load("assets://scenes/" + name);
    }
})cs"));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Half.cs", "class Half { /*"));
        const auto result = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "from 'engine://shapes/'") == 1);
        CHECK(count_warnings(result.value(), "from 'engine://skies/'") == 1);
        CHECK(count_warnings(result.value(), "Always Export") == 2);
        CHECK(count_warnings(result.value(), "Could not check all of") == 0);
    }

    TEST_CASE("export_pipeline - an incomplete source excluded by the compiler needs no advice") {
        log_capture logs = {};
        const temp_directory directory("engine_export_incomplete_obj");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/obj/Half.cs", "class Half { /*"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Could not check all of") == 0);
        CHECK(count_warnings(result.value(), "Always Export") == 0);
    }

    TEST_CASE("export_pipeline - a whole project needs no computed path warning") {
        log_capture logs = {};
        const temp_directory directory("engine_export_all_code");
        const project loaded = engine_test::write_project(directory.path() / "project", "all");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs",
          R"cs(class Door { void Open(string name) { Scene.Load("assets://levels/" + name); } })cs"
        ));
        const auto result = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Always Export") == 0);
    }

    TEST_CASE("export_pipeline - matching ids in short constructors pack from scalar list array and property") {
        log_capture logs = {};
        const temp_directory directory("engine_export_short_ids");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Ids.cs", R"cs(class Ids {
    static readonly AssetId Coin = new(0x1111111100004000UL, 0x8000000000000001UL);
    public List<AssetId> Loot = new() { new(0x1111111100004000UL, 0x8000000000000002UL) };
    public AssetId[] Levels = { new(0x1111111100004000UL, 0x8000000000000005UL) };
    public AssetId Reward { get; } = new(0x1111111100004000UL, 0x8000000000000004UL);
    Point Position { get; } = new(5, 3);
})cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Always Export") == 0);
        CHECK(exported_project_assets(directory) ==
            "data/entity.bytes, data/listed.bytes, data/nested.bytes, data/single.bytes, scenes/start.scene.json");
    }

    TEST_CASE("export_pipeline - explicit collections and unrelated generic arguments create no field warning") {
        log_capture logs = {};
        const temp_directory directory("engine_export_explicit_fields");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Holder.cs", R"cs(class Holder {
    public List<AssetRef<PrefabAsset>> Full = new List<AssetRef<PrefabAsset>>(16);
    public List<AssetRef<PrefabAsset>> Empty = new List<AssetRef<PrefabAsset>>();
    public AssetRef<PrefabAsset>[] Slots = new AssetRef<PrefabAsset>[4];
    public Dictionary<string, AssetRef<PrefabAsset>> Map = Pick();
    public Action<AssetId> Done = Pick();
    [Tooltip("Pick one")] public AssetRef<PrefabAsset> Reward = Pick();
})cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Holder.cs, line 7, Reward") == 1);
        CHECK(count_warnings(result.value(), "Always Export") == 1);
    }

    TEST_CASE("export_pipeline - ambiguous bare constants keep one warning without an invented folder") {
        log_capture logs = {};
        const temp_directory directory("engine_export_ambiguous_constant");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Boxes.cs", R"cs(
class Chest { public const string Folder = "assets://chests/"; }
class Crate { public const string Folder = "assets://crates/"; }
class Door { void Open() { Prefab.Find(Folder + name); } })cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Prefab.Find(Folder) builds an asset path.") == 1);
        CHECK(count_warnings(result.value(), "Always Export") == 1);
    }

    TEST_CASE("export_pipeline - code-only classes supply compiled defaults including a direct base field") {
        log_capture logs = {};
        const temp_directory directory("engine_export_code_only");
        constexpr std::string_view CODE = R"cs(namespace Game;
abstract class Enemy : ScriptBehaviour { public AssetRef<Sound> Drop = Rewards.Pick(); }
class Bat : Enemy {}
class Spawner : ScriptBehaviour { public AssetRef<Sound> Coin = Rewards.Coin; }
class Spawn { void Go() { entity.AddScript<Spawner>(); entity.AddScript<Bat>(); } })cs";
        const auto hash = core::hash::fnv1a64(CODE);
        const auto note = std::format(R"({{"schema_version":1,"classes":[
          {{"name":"Game.Spawner","file":"assets://Spawn.cs","hash":"{:016x}","fields":[
            {{"name":"Coin","kind":"ASSET","default":"{}"}}]}},
          {{"name":"Game.Bat","file":"assets://Spawn.cs","hash":"{:016x}","fields":[
            {{"name":"Drop","kind":"ASSET","default":"{}"}}]}}
        ]}})", hash, SCRIPT_ASSET_SINGLE, hash, SCRIPT_ASSET_LISTED);
        CONJURE_REQUIRE_OK(directory.write_text("project/.conjure/scripts/classes.json", note));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Spawn.cs", CODE));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Always Export") == 0);
        CHECK(exported_project_assets(directory) == "data/listed.bytes, data/single.bytes, scenes/start.scene.json");
    }

    TEST_CASE("export_pipeline - string keys in the Inspector stay quiet while paths and missing assets warn") {
        log_capture logs = {};
        const temp_directory directory("engine_export_text_ids");
        constexpr std::string_view CODE = "namespace Game; class Spawner : ScriptBehaviour {}";
        const auto note = std::format(R"({{"schema_version":1,"classes":[
          {{"name":"Game.Spawner","file":"assets://Spawn.cs","hash":"{:016x}","fields":[
            {{"name":"Key","kind":"STRING","default":""}},
            {{"name":"Keys","kind":"LIST","elementKind":"STRING","default":[]}},
            {{"name":"File","kind":"STRING","default":""}},
            {{"name":"Clip","kind":"ASSET","default":""}}]}}
        ]}})", core::hash::fnv1a64(CODE));
        CONJURE_REQUIRE_OK(directory.write_text("project/.conjure/scripts/classes.json", note));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Spawn.cs", CODE));
        constexpr auto FIELDS = R"("fields":{
            "Key":"3fa85f64-5717-4562-b3fc-2c963f66afa6",
            "Keys":["3fa85f64-5717-4562-b3fc-2c963f66afa7"],
            "File":"assets://scenes/gone.scene.json",
            "Clip":"3fa85f64-5717-4562-b3fc-2c963f66afa8"
        })";
        const auto archive = core::str::replace_all(
          script_archive("Gate", FIELDS),
          R"("hash": 7)",
          std::format(R"("hash": {})", core::hash::fnv1a64("Game.Spawner"))
        );
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/start.scene.json",
          std::format(R"({{"format":"conjure.scene","version":1,"name":"start","settings":{{}},
          "roots":["22222222-0000-4000-8000-000000000001"],{}}})", archive)
        ));
        const project loaded = engine_test::write_project(directory.path() / "project", "defaults", "start.scene.json");
        const auto result = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "field 'Key'") == 0);
        CHECK(count_warnings(result.value(), "field 'Keys'") == 0);
        CHECK(count_warnings(result.value(), "field 'File'") == 1);
        CHECK(count_warnings(result.value(), "field 'Clip'") == 1);
    }

    TEST_CASE("export_pipeline - a current class supplies an unknown default and a text path") {
        log_capture logs = {};
        const temp_directory directory("engine_export_known_field");
        constexpr std::string_view CODE =
          "namespace Game; class Spawner : ScriptBehaviour { public AssetRef<Sound> Drop = Pick(); }";
        bool stale = false;
        SUBCASE("current") {}
        SUBCASE("a stale note does not hide the warning") {
            stale = true;
        }
        const auto note = std::format(R"({{"schema_version":1,"classes":[
          {{"name":"Game.Spawner","file":"assets://Spawn.cs","hash":"{:016x}","fields":[
          {{"name":"Drop","kind":"ASSET","default":"{}"}},
          {{"name":"Key","kind":"STRING","default":"3fa85f64-5717-4562-b3fc-2c963f66afa6"}},
          {{"name":"Source","kind":"STRING","default":"assets://Spawn.cs"}},
          {{"name":"Hint","kind":"STRING","default":"assets://data/listed.bytes"}}]}}
        ]}})", stale ? 1u : core::hash::fnv1a64(CODE), SCRIPT_ASSET_SINGLE);
        CONJURE_REQUIRE_OK(directory.write_text("project/.conjure/scripts/classes.json", note));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Spawn.cs", CODE));
        write_script_asset(directory, "data/single.bytes", "conjure.assets.binary", SCRIPT_ASSET_SINGLE, "one");
        write_script_asset(directory, "data/listed.bytes", "conjure.assets.binary", SCRIPT_ASSET_LISTED, "two");
        const auto archive = core::str::replace_all(
          script_archive("Gate", R"("fields":{})"),
          R"("hash": 7)",
          std::format(R"("hash": {})", core::hash::fnv1a64("Game.Spawner"))
        );
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/start.scene.json",
          std::format(R"({{"format":"conjure.scene","version":1,"name":"start","settings":{{}},
          "roots":["22222222-0000-4000-8000-000000000001"],{}}})", archive)
        ));
        const project loaded = engine_test::write_project(directory.path() / "project", "defaults", "start.scene.json");
        const auto result = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Spawn.cs, line 1, Drop") == (stale ? 1u : 0u));
        CHECK(count_warnings(result.value(), "is no asset of this project") == 0);
        CHECK(exported_project_assets(directory) ==
              (stale ? "start.scene.json" : "data/listed.bytes, data/single.bytes, start.scene.json"));
    }

    TEST_CASE("export_pipeline - a text default cannot pull a file without an importer into the cook") {
        log_capture logs = {};
        const temp_directory directory("engine_export_text_unknown");
        constexpr std::string_view CODE = "namespace Game; class Spawner : ScriptBehaviour {}";
        const auto note = std::format(R"({{"schema_version":1,"classes":[
          {{"name":"Game.Spawner","file":"assets://Spawn.cs","hash":"{:016x}","fields":[
          {{"name":"Notes","kind":"STRING","default":"assets://data/notes.unknown"}},
          {{"name":"Hint","kind":"STRING","default":"assets://data/listed.bytes"}}]}}
        ]}})", core::hash::fnv1a64(CODE));
        CONJURE_REQUIRE_OK(directory.write_text("project/.conjure/scripts/classes.json", note));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Spawn.cs", CODE));
        write_script_asset(directory, "data/notes.unknown", "absent.importer", SCRIPT_ASSET_SINGLE, "notes");
        write_script_asset(directory, "data/listed.bytes", "conjure.assets.binary", SCRIPT_ASSET_LISTED, "listed");
        const auto archive = core::str::replace_all(
          script_archive("Gate", R"("fields":{})"),
          R"("hash": 7)",
          std::format(R"("hash": {})", core::hash::fnv1a64("Game.Spawner"))
        );
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/start.scene.json",
          std::format(R"({{"format":"conjure.scene","version":1,"name":"start","settings":{{}},
            "roots":["22222222-0000-4000-8000-000000000001"],{}}})", archive)
        ));
        const project loaded = engine_test::write_project(directory.path() / "project", "defaults", "start.scene.json");
        const auto result = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(result);
        CHECK(exported_project_assets(directory) == "data/listed.bytes, start.scene.json");
    }

    TEST_CASE("export_pipeline - a computed mount warns like a computed file name") {
        log_capture logs = {};
        const temp_directory directory("engine_export_computed_mount");
        write_unlisted_scene(directory);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Menu.cs", R"cs(class Menu {
    void Go(string end) {
        Scene.Load("assets" + "://scenes/unlisted.scene.json");
        Prefab.Find("asse" + end);
        AssetRef<Sound>.Find(path: "assets:/" + end);
        Scene.Load("save" + end);
        Prefab.Find("https://" + end);
    }
})cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Menu.cs, line 3, Scene.Load builds an asset path from 'assets'") == 1);
        CHECK(count_warnings(result.value(), "Prefab.Find builds an asset path from 'asse'") == 1);
        CHECK(count_warnings(result.value(), "AssetRef.Find builds an asset path from 'assets:/'") == 1);
        CHECK(count_warnings(result.value(), "Always Export") == 3);
        CHECK(exported_project_assets(directory) == "scenes/start.scene.json");
    }

    TEST_CASE("export_pipeline - a script warning identifies the picker kind and prefix independently of the log") {
        log_capture logs = {};
        const temp_directory directory("engine_export_picker");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Gate.cs", R"cs(class Gate {
    void Open(string name) {
        Scene.Load("assets://scenes/extra/" + name);
        Prefab.Find("assets://prefabs/" + name);
        AssetRef<AudioClipAsset>.Find("assets://sounds/" + name);
        AssetRef<Other>.Find(name);
        Scene.Load("assets://missing.scene.json");
    }
    public AssetRef<Conjure.TextureAsset> Face = Choose();
})cs"));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        const auto &report = result.value();
        REQUIRE(report.fileHints.size() == 5);
        const auto check = [&](usize line, std::string_view kind, std::string_view prefix) {
            CAPTURE(line);
            const auto match = std::ranges::find_if(report.fileHints, [line](const auto &pair) {
                return pair.second.line == line;
            });
            REQUIRE(match != report.fileHints.end());
            REQUIRE(match->first < report.warnings.size());
            const auto &warning = report.warnings[match->first];
            CHECK(warning.find(std::format("Gate.cs, line {},", line)) != std::string::npos);
            CHECK(warning.find("Always Export") != std::string::npos);
            CHECK(match->second.type == kind);
            CHECK(match->second.prefix == prefix);
        };
        check(3, "conjure.scene.scene", "assets://scenes/extra/");
        check(4, "conjure.scene.prefab", "assets://prefabs/");
        check(5, "conjure.audio.clip", "assets://sounds/");
        check(6, "", "");
        check(9, "conjure.renderer.texture", "");
        CHECK(count_warnings(report, "cannot use 'assets://missing.scene.json'") == 1);
    }

    TEST_CASE("export_pipeline - computed paths warn once unless Always Export covers the known prefix") {
        log_capture logs = {};
        const temp_directory directory("engine_export_code_paths");
        std::string_view call = R"(AssetRef<Sound>.Find("assets://data/si" + suffix))";
        std::string_view settings = {};
        bool covered = false;
        SUBCASE("the prefix alone is not a path") {}
        SUBCASE("one of two candidates is not enough") {
            call = R"(Conjure.Scene.Load($"assets://data/{suffix}"))";
            settings = R"("assets": {"always_include": ["assets://data/single.bytes"]})";
        }
        SUBCASE("every known candidate covered") {
            settings = R"("assets": {"always_include": ["assets://data/single.bytes"]})";
            covered = true;
        }
        SUBCASE("literal expression uses the whole path") {
            call = R"(AssetRef<Sound>.Find("assets://data/single.bytes"))";
            covered = true;
        }
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/Doors.cs",
          std::format("class Doors {{\n void Open(string suffix) {{\n {};\n"
                      " Prefab.Find(\"assets://prefabs/chest.prefab.json\");\n }}\n}}", call)
        ));
        const auto result = export_script_scene(directory, R"("fields": {})", settings);
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Always Export") == (covered ? 0u : 1u));
        if (!covered) {
            CHECK(count_warnings(result.value(), "Doors.cs, line 3") == 1);
            CHECK(count_warnings(result.value(), "assets://data/") == 1);
        }
        CHECK(count_warnings(result.value(), "is no asset of this project") == 0);
        const bool single = !settings.empty() || covered;
        CHECK(exported_project_assets(directory) == (single
          ? "data/nested.bytes, data/single.bytes, prefabs/chest.prefab.json, scenes/start.scene.json"
          : "data/nested.bytes, prefabs/chest.prefab.json, scenes/start.scene.json"));
    }

    TEST_CASE("export_pipeline - an incomplete source gives one warning across closure expansion") {
        log_capture logs = {};
        const temp_directory directory("engine_export_incomplete_source");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Half.cs", "class Half { /*"));
        const auto result = export_script_scene(
          directory, R"("fields": {"Next":"assets://prefabs/chest.prefab.json"})"
        );
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Half.cs") == 1);
        CHECK(count_warnings(result.value(), "Always Export") == 1);
        CHECK(exported_project_assets(directory) ==
          "data/nested.bytes, prefabs/chest.prefab.json, scenes/start.scene.json");
    }

    TEST_CASE("export_pipeline - an unknown script default names the field and skips a commented call") {
        log_capture logs = {};
        const temp_directory directory("engine_export_unknown_default");
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/Treasure.cs",
          "class Treasure : ScriptBehaviour { public AssetRef<Sound> Drop = ChooseClip();\n"
          " public AssetRef<Sound> Bell = new(ChooseSoundId()); }\n"
          "/* Prefab.Find(anotherPath); */"
        ));
        const auto result = export_script_scene(directory, R"("fields": {})");
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Treasure.cs, line 1, Drop") == 1);
        CHECK(count_warnings(result.value(), "Treasure.cs, line 2, Bell") == 1);
        CHECK(count_warnings(result.value(), "Always Export") == 2);
    }

    TEST_CASE("export_pipeline - the reachable class uses its current default unless the field is overridden") {
        log_capture logs = {};
        const temp_directory directory("engine_export_class_defaults");
        write_script_asset(directory, "data/single.bytes", "conjure.assets.binary", SCRIPT_ASSET_SINGLE, "one");
        write_script_asset(directory, "data/listed.bytes", "conjure.assets.binary", SCRIPT_ASSET_LISTED, "two");
        constexpr std::string_view CODE = "namespace Game; class Spawner : ScriptBehaviour {}";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Spawn.cs", CODE));
        bool runtime = false;
        bool stale = false;
        bool cleared = false;
        SUBCASE("matching compiler note") {}
        SUBCASE("stale compiler note") {
            stale = true;
        }
        SUBCASE("explicitly empty list") {
            cleared = true;
        }
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        SUBCASE("loaded module with no note") {
            runtime = true;
        }
#endif
        const auto classes = std::format(R"({{"schema_version":1,"classes":[
          {{"name":"Game.Spawner","file":"assets://Spawn.cs","hash":"{:016x}","fields":[
            {{"name":"Drops","kind":"LIST","elementKind":"ASSET","meta":{{"hidden":true}},"default":["{}"]}}]}},
          {{"name":"Game.Absent","file":"assets://Spawn.cs","hash":"{:016x}","fields":[
            {{"name":"Drop","kind":"ASSET","elementKind":"INT32","default":"{}"}}]}}
        ]}})", stale ? 1u : core::hash::fnv1a64(CODE), SCRIPT_ASSET_SINGLE, core::hash::fnv1a64(CODE),
          SCRIPT_ASSET_LISTED);
        if (runtime) {
            CONJURE_REQUIRE_OK(directory.write_text("project/Plugin.dll", "plugin"));
            CONJURE_REQUIRE_OK(directory.write_text("project/Plugin.classes.json", classes));
        } else {
            CONJURE_REQUIRE_OK(directory.write_text("project/.conjure/scripts/classes.json", classes));
        }
        const auto archive = core::str::replace_all(
          script_archive("Gate", cleared ? R"("fields":{"Drops":[]})" : R"("fields":{})"),
          R"("hash": 7)",
          std::format(R"("hash": {})", core::hash::fnv1a64("Game.Spawner"))
        );
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/start.scene.json",
          std::format(R"({{"format":"conjure.scene","version":1,"name":"start","settings":{{}},
            "roots":["22222222-0000-4000-8000-000000000001"],{}}})", archive)
        ));
        const project loaded = engine_test::write_project(directory.path() / "project", "defaults", "start.scene.json");
        application_desc desc = project_desc(loaded, 0);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (runtime) {
            desc.config.scripting.enabled = true;
            desc.config.scripting.required = true;
            desc.config.scripting.useNullHost = true;
            desc.config.scripting.gameAssembly = "Plugin.dll";
        }
#endif
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = directory.path() / "out";
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        const auto result = pipeline.run(settings);
        CONJURE_REQUIRE_OK(result);
        const auto expected = stale || cleared ? "start.scene.json" : "data/single.bytes, start.scene.json";
        CHECK(exported_project_assets(directory) == expected);
        app.shutdown();
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("export_pipeline - editing the source invalidates a loaded class default") {
        log_capture logs = {};
        const temp_directory directory("engine_export_changed_class");
        constexpr std::string_view CODE =
          "namespace Game; class Spawner : ScriptBehaviour { public AssetRef<Sound> Drop = Rewards.Old; }";
        const auto classes = std::format(R"({{"schema_version":1,"classes":[
          {{"name":"Game.Spawner","file":"assets://Spawn.cs","hash":"{:016x}","fields":[
            {{"name":"Drop","kind":"ASSET","elementKind":"INT32","default":"{}"}}]}}
        ]}})", core::hash::fnv1a64(CODE), SCRIPT_ASSET_SINGLE);
        CONJURE_REQUIRE_OK(directory.write_text("project/.conjure/scripts/classes.json", classes));
        CONJURE_REQUIRE_OK(directory.write_text("project/Plugin.dll", "plugin"));
        CONJURE_REQUIRE_OK(directory.write_text("project/Plugin.classes.json", classes));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Spawn.cs", CODE));
        write_script_asset(directory, "data/single.bytes", "conjure.assets.binary", SCRIPT_ASSET_SINGLE, "one");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/start.scene.json",
            R"({"format":"conjure.scene","version":1,"name":"Home","settings":{},"roots":[],"archive":{"entities":[]}})"
        ));
        const project loaded = engine_test::write_project(directory.path() / "project", "defaults", "start.scene.json");
        application_desc desc = project_desc(loaded, 0);
        desc.config.scripting.enabled = true;
        desc.config.scripting.required = true;
        desc.config.scripting.useNullHost = true;
        desc.config.scripting.gameAssembly = "Plugin.dll";
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        const auto &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().scripting);
        const auto hash = core::hash::fnv1a64("Game.Spawner");
        REQUIRE(runtime.classes().find(hash) != nullptr);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Spawn.cs",
            "namespace Game; class Spawner : ScriptBehaviour { public AssetRef<Sound> Drop = Rewards.New; }"
        ));
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = directory.path() / "out";
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        const auto result = pipeline.run(settings);
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Spawn.cs, line 1, Drop has an unknown asset default") == 1);
        CHECK(exported_project_assets(directory) == "start.scene.json");
        app.shutdown();
    }

    TEST_CASE("export_pipeline - a loaded class outside the project sources is not a missing script") {
        log_capture logs = {};
        const temp_directory directory("engine_export_external_script");
        CONJURE_REQUIRE_OK(directory.write_text("project/Plugin.dll", "plugin"));
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/Plugin.classes.json", R"({"classes":[{"name":"Game.Spawner","fields":[]}]})"
        ));
        const std::string archive = core::str::replace_all(
          script_archive("Nest", R"("fields": {})"),
          R"("hash": 7)",
          std::format(R"("hash": {})", core::hash::fnv1a64("Game.Spawner"))
        );
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/start.scene.json",
          std::format(
            R"({{"format": "conjure.scene", "version": 1, "name": "start", "settings": {{}},
            "roots": ["22222222-0000-4000-8000-000000000001"], {}}})",
            archive
          )
        ));
        const project loaded = engine_test::write_project(directory.path() / "project", "external", "start.scene.json");
        application_desc desc = project_desc(loaded, 0);
        desc.config.scripting.enabled = true;
        desc.config.scripting.required = true;
        desc.config.scripting.useNullHost = true;
        desc.config.scripting.gameAssembly = "Plugin.dll";
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = directory.path() / "out";
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        const core::result<export_report> ran = pipeline.run(settings);
        CONJURE_REQUIRE_OK(ran);
        CHECK(count_warnings(ran.value(), "Missing Script:") == 0);
        app.shutdown();
    }
#endif

    TEST_CASE("regression - #424 a successful export build settles warnings about a changed script") {
        log_capture logs = {};
        temp_directory directory("engine_export_renamed_script");
        const auto prebuilt = write_prebuilt_sdk(directory, "editor/managed", prebuilt_manifest());
        const auto root = directory.path() / "project";
        const std::string archive = core::str::replace_all(
          script_archive("Lever", R"("fields": {})"),
          R"("class": "Game.Spawner", "hash": 7)",
          std::format(R"("hash": {})", core::hash::fnv1a64("Game.Swing"))
        );
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/start.scene.json",
          std::format(
            R"({{"format": "conjure.scene", "version": 1, "name": "start", "settings": {{}},
            "roots": ["22222222-0000-4000-8000-000000000001"], {}}})",
            archive
          )
        ));
        const project loaded = engine_test::write_project(root, "renamed", "start.scene.json");
        std::string_view source = "namespace Game; class Swinger {}";
        std::string_view note = R"({"name":"Game.Swing","file":"assets://Swing.cs","hash":"0000000000000001"})";
        usize expected = 0;
        SUBCASE("the old file now declares a different class") {
            expected = 1;
        }
        SUBCASE("the old file still declares the same class") {
            source = "namespace Game; class Swing {}";
        }
        SUBCASE("the compiler alone knew the old class") {
            note = R"({"name":"Game.Swing","fields":[]})";
        }
        SUBCASE("the namespace still depends on the build") {
            source = "#if DEMO\nnamespace Demo;\n#else\nnamespace Game;\n#endif\nclass Swing {}";
        }
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Swing.cs", source));
        CONJURE_REQUIRE_OK(directory.write_text("project/.conjure/scripts/classes.json", std::format(
          R"({{"schema_version":1,"classes":[{}]}})", note
        )));
        CONJURE_REQUIRE_OK(directory.write_text("project/Game.csproj", "<Project />\n"));
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/build_list.txt", std::format("script {}\n", utf8(root / "assets" / "Swing.cs"))
        ));
        const auto dotnet = replaying_copy(
          directory,
          std::filesystem::path(CONJURE_ENGINE_TEST_PROCESS_CHILD),
          "fake_dotnet",
          std::format("when --version echo {}\nbuild-list build_list.txt exit 0\n", required_dotnet_sdk_version())
        );
        CONJURE_REQUIRE_OK(dotnet);
        const auto ran = export_prebuilt(
          loaded, scripting_settings{}, prebuilt, directory.path() / "out", dotnet.value(), root / "Game.csproj"
        );
        CONJURE_REQUIRE_OK(ran);
        CHECK(ran.value().managedPublished);
        CHECK(count_warnings(ran.value(), "Missing Script:") == expected);
        CHECK(count_warnings(ran.value(), "Missing Script: Game.Swing on 'Lever' in 'assets://start.scene.json'") ==
          expected);
    }

    TEST_CASE("regression - #424 an export names each missing script with its object and shipped file") {
        log_capture logs = {};
        const temp_directory directory("engine_export_missing_script");
        const auto archive = [](std::string_view entity, std::string_view scripts) {
            return std::format(
              R"("archive": {{"entities": [{{"components": {{
                "conjure.scene.guid": {{"value": "22222222-0000-4000-8000-000000000001"}},
                "conjure.scene.name": {{"value": "{}"}},
                "conjure.scripting.script_component": {{"scripts": [{}]}}}}}}]}})",
              entity,
              scripts
            );
        };
        const std::string entries = std::format(
          R"({{"class": "Game.Swing", "fields": {{"Chest": "{}"}}}}, {{"hash": {}}})",
          SCRIPT_ASSET_PREFAB,
          core::hash::fnv1a64("Game.Door")
        );
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/scenes/start.scene.json",
          std::format(
            R"({{"format": "conjure.scene", "version": 1, "name": "start", "settings": {{}},
            "roots": ["22222222-0000-4000-8000-000000000001"], {}}})",
            archive("Lever", entries)
          )
        ));
        write_script_asset(
          directory,
          "prefabs/chest.prefab.json",
          "conjure.scene.prefab_importer",
          SCRIPT_ASSET_PREFAB,
          std::format(
            R"({{"format": "conjure.prefab", "version": 1, "name": "Chest", {}}})",
            archive("Chest", R"({"class": "Game.Swing"})")
          )
        );
        const project loaded = engine_test::write_project(
          directory.path() / "project", "missing_script", "scenes/start.scene.json"
        );
        bool isMissing = true;
        SUBCASE("both files refer to the lost class and the hash of a present one still resolves") {
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs", "namespace Game; class Door {}"));
        }
        SUBCASE("the class moved into another file and has no usable script base") {
            CONJURE_REQUIRE_OK(directory.write_text(
              "project/assets/new/Other.cs", "namespace Game; class Door {} abstract class Swing {}"
            ));
            isMissing = false;
        }
        SUBCASE("the source ends inside a comment") {
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs", "namespace Game; class Door {} /*"));
            isMissing = false;
        }
        SUBCASE("the previously known file changed and the new build has not been loaded") {
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs", "namespace Game; class Door {}"));
            CONJURE_REQUIRE_OK(directory.write_text(
              "project/.conjure/scripts/classes.json",
              R"({"schema_version":1,"classes":[{"name":"Game.Swing","file":"assets://Door.cs",
                "hash":"0000000000000001","fields":[]}]})"
            ));
            isMissing = false;
        }
        SUBCASE("only the compiler saw the declaration in the last loaded build") {
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/Door.cs", "namespace Game; class Door {}"));
            CONJURE_REQUIRE_OK(directory.write_text(
              "project/.conjure/scripts/classes.json",
              R"({"schema_version":1,"classes":[{"name":"Game.Swing","fields":[]}]})"
            ));
            isMissing = false;
        }
        const core::result<export_report> ran = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(ran);
        CHECK(count_warnings(ran.value(), "Missing Script:") == (isMissing ? 2U : 0U));
        if (isMissing) {
            CHECK(count_warnings(
              ran.value(), "Missing Script: Game.Swing on 'Lever' in 'assets://scenes/start.scene.json'"
            ) == 1);
            CHECK(count_warnings(
              ran.value(), "Missing Script: Game.Swing on 'Chest' in 'assets://prefabs/chest.prefab.json'"
            ) == 1);
        }
    }

    TEST_CASE("export_pipeline - an off component and script keep their switches and referenced assets") {
        log_capture logs = {};
        const temp_directory directory("engine_export_switches");
        write_script_asset(directory, "data/single.bytes", "conjure.assets.binary", SCRIPT_ASSET_SINGLE, "single");
        const auto source = std::format(R"({{
          "format":"conjure.scene","version":1,"name":"start","settings":{{}},
          "roots":["22222222-0000-4000-8000-000000000001"],
          "archive":{{"entities":[{{"components":{{
            "conjure.scene.guid":{{"value":"22222222-0000-4000-8000-000000000001"}},
            "conjure.scene.name":{{"value":"Door"}},
            "conjure.renderer.sprite":{{}}, "conjure.renderer.sprite:off":{{}},
            "conjure.scripting.script_component":{{"scripts":[{{
              "class":"Game.Spawner","hash":7,"enabled":false,"fields":{{"Sound":"{}"}}
            }}]}}
          }}}}]}}
        }})", SCRIPT_ASSET_SINGLE);
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/scenes/start.scene.json", source));
        const auto loaded = engine_test::write_project(directory.path() / "project", "off", "scenes/start.scene.json");
        const auto ran = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(ran);
        core::vfs::native_file_system files(directory.path() / "out" / "cooked", true);
        assets::pack_reader pack = {};
        CONJURE_REQUIRE_OK(pack.open(files, "content.cpak"));
        CHECK(pack.find_by_name("assets://data/single.bytes") != nullptr);
        const auto *entry = pack.find_by_name("assets://scenes/start.scene.json");
        REQUIRE(entry != nullptr);
        const auto blob = pack.read(*entry);
        CONJURE_REQUIRE_OK(blob);
        const auto &bytes = blob.value().payload;
        const auto parsed = core::json::document::parse(
          std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size())
        );
        CONJURE_REQUIRE_OK(parsed);
        const auto values = parsed.value().root()["archive"]["entities"][0]["components"];
        CHECK(values.contains("conjure.renderer.sprite:off"));
        CHECK_FALSE(values["conjure.scripting.script_component"]["scripts"][0]["enabled"].as_bool(true));
    }

    TEST_CASE("regression - #267 an export holds the assets that script fields name") {
        // The scene's importer lists the assets of components only, so an asset that nothing but a script field named
        // was missing from the game, and the export did not say so.
        log_capture logs = {};
        const temp_directory directory("engine_export_script_fields");
        const std::string scene = "scenes/start.scene.json";
        std::string script = {};
        std::vector<std::string> expected = {};
        SUBCASE("a single value") {
            script = std::format(R"("fields": {{"Sound": "{}", "Lives": 3}})", SCRIPT_ASSET_SINGLE);
            expected = {"data/single.bytes", scene};
        }
        SUBCASE("a list") {
            script = std::format(
              R"("fields": {{"Sounds": ["{}", null, "", "{}"]}})", SCRIPT_ASSET_SINGLE, SCRIPT_ASSET_LISTED
            );
            expected = {"data/listed.bytes", "data/single.bytes", scene};
        }
        SUBCASE("a value inside another") {
            script = std::format(R"("fields": {{"Waves": [{{"Drops": ["{}"]}}]}})", SCRIPT_ASSET_LISTED);
            expected = {"data/listed.bytes", scene};
        }
        SUBCASE("a prefab whose own script names one more") {
            script = std::format(R"("fields": {{"Chest": "{}"}})", SCRIPT_ASSET_PREFAB);
            expected = {"data/nested.bytes", "prefabs/chest.prefab.json", scene};
        }
        SUBCASE("a field that holds entities names no asset") {
            script = std::format(
              R"("entityFields": ["Target"], "fields": {{"Target": "{}", "Sound": "{}"}})",
              SCRIPT_ASSET_ENTITY_FIELD,
              SCRIPT_ASSET_SINGLE
            );
            expected = {"data/single.bytes", scene};
        }
        SUBCASE("a path typed into a text field, as Scene.Load takes it") {
            script =
              R"("fields": {"Next": "assets://prefabs/chest.prefab.json", "All": ["assets://data/listed.bytes"]})";
            expected = {"data/listed.bytes", "data/nested.bytes", "prefabs/chest.prefab.json", scene};
        }
        SUBCASE("text, numbers and the null id name nothing") {
            script = R"("fields": {"Title": "Level 1", "Speed": 2.5, "None": "00000000-0000-0000-0000-000000000000",
              "Url": "https://example.com/data/single.bytes", "Help": "See assets://data/single.bytes",
              "Short": "data/single.bytes"})";
            expected = {scene};
        }
        const core::result<export_report> ran = export_script_scene(directory, script);
        CONJURE_REQUIRE_OK(ran);
        CHECK(exported_project_assets(directory) == joined_paths(expected));
        CHECK(count_warnings(ran.value(), "is no asset of this project") == 0);
    }

    TEST_CASE("export_pipeline - version 2 copy changes carry typed assets and the defaults of added scripts") {
        log_capture logs = {};
        const temp_directory directory("engine_export_copy_defaults");
        write_script_assets(directory);
        constexpr std::string_view CODE =
          "namespace Game; [EcsComponent] public struct Drop { public AssetId Item; } "
          "class Bonus : ScriptBehaviour {}";
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/Bonus.cs", CODE));
        CONJURE_REQUIRE_OK(directory.write_text("project/.conjure/scripts/classes.json", std::format(
          R"({{"schema_version":1,"classes":[
            {{"name":"Game.Bonus","file":"assets://Bonus.cs","hash":"{:016x}","fields":[
              {{"name":"Reward","kind":"ASSET","default":"{}"}},
              {{"name":"Key","kind":"STRING","default":""}}]}}]}})",
          core::hash::fnv1a64(CODE), SCRIPT_ASSET_SINGLE
        )));
        const auto scene = std::format(
          R"({{"format":"conjure.scene","version":2,"name":"start","settings":{{}},"entities":[],
            "instances":[{{"guid":"33333333-0000-4000-8000-000000000002","prefab":"{}","name":"Chest",
              "transform":{{}},"order":0}}],
            "changes":[{{"part":["33333333-0000-4000-8000-000000000002"],"components":{{
              "Game.Drop":{{"add":{{"item":"{}","retired":"{}"}}}},
              "conjure.scripting.script_component":{{"list":[{{"add":{{
                "class":"Game.Bonus","hash":{},"fields":{{"Key":"{}"}}
              }}}}]}}
            }}}}]}})",
          SCRIPT_ASSET_PREFAB, SCRIPT_ASSET_LISTED, SCRIPT_ASSET_ENTITY_FIELD,
          core::hash::fnv1a64("Game.Bonus"), SCRIPT_ASSET_DELETED
        );
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/start.scene.json", scene));
        const auto loaded = engine_test::write_project(directory.path() / "project", "changes", "start.scene.json");
        const auto ran = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(ran);
        CHECK(exported_project_assets(directory) ==
          "data/listed.bytes, data/nested.bytes, data/single.bytes, prefabs/chest.prefab.json, start.scene.json");
        CHECK(count_warnings(ran.value(), SCRIPT_ASSET_DELETED) == 0);
    }

    TEST_CASE("export_pipeline - an export holds the assets that the script fields of a version 2 scene name") {
        // A scene that holds copies has its scripts on its own parts and in what it says about the parts of a copy:
        // the fields it sets on an entry of the prefab, and a whole script component it adds. A reader of the
        // version 1 archive alone finds none of them, and the game would miss all three files.
        log_capture logs = {};
        const temp_directory directory("engine_export_script_fields_nested");
        constexpr std::string_view CRATE = "11111111-0000-4000-8000-000000000006";
        write_script_assets(directory);
        write_script_asset(
          directory,
          "prefabs/crate.prefab.json",
          "conjure.scene.prefab_importer",
          CRATE,
          R"({"format": "conjure.prefab", "version": 1, "name": "Crate", "archive": {"entities": [{"components": {
            "conjure.scene.guid": {"value": "22222222-0000-4000-8000-000000000002"},
            "conjure.scene.name": {"value": "Crate"}}}]}})"
        );
        const std::string spawner = std::format(
          R"({{"guid": "33333333-0000-4000-8000-000000000001", "order": 0, "components": {{
            "conjure.scene.name": {{"value": "Spawn point"}},
            "conjure.scripting.script_component": {{"scripts": [
              {{"class": "Game.Spawner", "hash": 7, "fields": {{"Sound": "{}"}}}}]}}}}}})",
          SCRIPT_ASSET_SINGLE
        );
        const std::string copies = std::format(
          R"({{"guid": "33333333-0000-4000-8000-000000000002", "prefab": "{}", "name": "Chest", "transform": {{}},
            "order": 1}},
          {{"guid": "33333333-0000-4000-8000-000000000003", "prefab": "{}", "name": "Crate", "transform": {{}},
            "order": 2}})",
          SCRIPT_ASSET_PREFAB,
          CRATE
        );
        // The chest's own script names the nested file; the scene gives that field another one. The crate has no
        // script, and the scene adds one whose field for entities names no asset.
        const std::string changes = std::format(
          R"({{"part": ["33333333-0000-4000-8000-000000000002"], "components": {{
            "conjure.scripting.script_component": {{"list": [{{"hash": 7, "nth": 0, "set": {{"Loot": "{}"}}}}]}}}}}},
          {{"part": ["33333333-0000-4000-8000-000000000003"], "components": {{
            "conjure.scripting.script_component": {{"add": {{"scripts": [
              {{"class": "Game.Spawner", "hash": 7, "entityFields": ["Target"],
                "fields": {{"Drop": "{}", "Target": "{}"}}}}]}}}}}}}})",
          SCRIPT_ASSET_LISTED,
          SCRIPT_ASSET_ENTITY_FIELD,
          SCRIPT_ASSET_DELETED
        );
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/scenes/start.scene.json",
          std::format(
            R"({{"format": "conjure.scene", "version": 2, "name": "start", "settings": {{}},
            "entities": [{}], "instances": [{}], "changes": [{}]}})",
            spawner,
            copies,
            changes
          )
        ));
        const project loaded =
          engine_test::write_project(directory.path() / "project", "script_fields", "scenes/start.scene.json");
        const core::result<export_report> ran = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(ran);
        CHECK(
          exported_project_assets(directory) ==
          "data/entity.bytes, data/listed.bytes, data/nested.bytes, data/single.bytes, prefabs/chest.prefab.json, "
          "prefabs/crate.prefab.json, scenes/start.scene.json"
        );
        CHECK(count_warnings(ran.value(), "is no asset of this project") == 0);
    }

    TEST_CASE("export_pipeline - a script field that names a deleted asset is one warning saying where it is") {
        log_capture logs = {};
        const temp_directory directory("engine_export_script_deleted");
        const core::result<export_report> ran = export_script_scene(
          directory,
          std::format(
            R"("fields": {{"Sound": "{0}", "Sounds": ["{0}", "{1}"], "Next": "assets://scenes/gone.scene.json",
            "Again": "assets://scenes/gone.scene.json"}})",
            SCRIPT_ASSET_DELETED,
            SCRIPT_ASSET_LISTED
          )
        );
        CONJURE_REQUIRE_OK(ran);
        CHECK(exported_project_assets(directory) == "data/listed.bytes, scenes/start.scene.json");
        CHECK(count_warnings(ran.value(), SCRIPT_ASSET_DELETED) == 1);
        CHECK(count_warnings(
          ran.value(),
          "field 'Sound' of script 'Game.Spawner' on 'Spawn point' in 'assets://scenes/start.scene.json' holds the id "
          "11111111-0000-4000-8000-00000000dead, which is no asset of this project"
        ) == 1);
        CHECK(count_warnings(
          ran.value(),
          "field 'Next' of script 'Game.Spawner' on 'Spawn point' in 'assets://scenes/start.scene.json' holds the path "
          "'assets://scenes/gone.scene.json', which is no asset of this project"
        ) == 1);
        CHECK(count_warnings(ran.value(), "gone.scene.json") == 1);
    }

    TEST_CASE("regression - #242 an export holds the assets that project.json assets.always_include lists") {
        // An asset that only code names, by its path, could not be exported from the editor: only the engine's own
        // export_settings had a list, which project.export never filled.
        log_capture logs = {};
        const temp_directory directory("engine_export_always_include");
        const core::result<export_report> ran = export_script_scene(
          directory,
          R"("fields": {})",
          R"("assets": {"always_include": ["assets://prefabs/chest.prefab.json", "assets://data/absent.bytes"]})"
        );
        CONJURE_REQUIRE_OK(ran);
        // The prefab brings what it uses, as every other root does.
        CHECK(exported_project_assets(directory) ==
          "data/nested.bytes, prefabs/chest.prefab.json, scenes/start.scene.json");
        CHECK(count_warnings(ran.value(), "always_include 'assets://data/absent.bytes' is not a known asset") == 1);
        CHECK(count_warnings(ran.value(), "always_include") == 1);
    }

    TEST_CASE("export_pipeline - a font file in always_include is a warning that names what to list") {
        log_capture logs = {};
        const temp_directory directory("engine_export_listed_font");
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/fonts/title.font.json",
          R"({"format": "conjure.font", "version": 1, "faces": {"regular": "title.ttf"},
          "render": {"mode": "DYNAMIC"}})"
        ));
        std::error_code copyError = {};
        std::filesystem::copy_file(
          core::executable_directory() / "engine" / "fonts" / "inter" / "Inter-Regular.ttf",
          directory.path() / "project" / "assets" / "fonts" / "title.ttf",
          copyError
        );
        REQUIRE_FALSE(copyError);
        const core::result<export_report> ran = export_script_scene(
          directory,
          R"("fields": {})",
          R"("assets": {"always_include": ["assets://fonts/title.ttf"]})"
        );
        CONJURE_REQUIRE_OK(ran);
        CHECK(exported_project_assets(directory) == "scenes/start.scene.json");
        CHECK(count_warnings(
          ran.value(),
          "always_include 'assets://fonts/title.ttf' is a file that is never packed by itself; list "
          "'assets://fonts/title.font.json', which uses it, instead"
        ) == 1);
    }

    TEST_CASE("export_pipeline - the note about the engine font names always_include or the script field that "
              "holds it") {
        log_capture logs = {};
        const temp_directory directory("engine_export_engine_font_users");
        std::string_view script = R"("fields": {})";
        std::string_view settings = {};
        std::string_view user = {};
        SUBCASE("always_include") {
            settings = R"("assets": {"always_include": ["engine://fonts/inter/inter.font.json"]})";
            user = "project.cnjr assets.always_include";
        }
        SUBCASE("a script field") {
            script = R"("fields": {"Font": "engine://fonts/inter/inter.font.json"})";
            user = "field 'Font' of script 'Game.Spawner' on 'Spawn point' in 'assets://scenes/start.scene.json'";
        }
        const core::result<export_report> ran = export_script_scene(directory, script, settings);
        CONJURE_REQUIRE_OK(ran);
        REQUIRE(ran.value().notes.size() == 1);
        const std::string &note = ran.value().notes.front();
        CAPTURE(note);
        CHECK(note.starts_with("'engine://fonts/inter/inter.font.json' ("));
        CHECK(note.ends_with(std::format("is in the pack because {} names it", user)));
    }

    TEST_CASE("export_pipeline - a refused export names always_include and the script fields that use the asset") {
        log_capture logs = {};
        // The cook logs what it refuses.
        logs.allow_errors();
        const temp_directory directory("engine_export_refused_users");
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/fonts/title.font.json",
          R"({"format": "conjure.font", "version": 1, "faces": {"regular": "title.ttf"},
          "render": {"mode": "DYNAMIC"}})"
        ));
        std::error_code copyError = {};
        std::filesystem::copy_file(
          core::executable_directory() / "engine" / "fonts" / "inter" / "Inter-Regular.ttf",
          directory.path() / "project" / "assets" / "fonts" / "title.ttf",
          copyError
        );
        REQUIRE_FALSE(copyError);
        const core::result<export_report> ran = export_script_scene(
          directory,
          R"("fields": {"Body": "assets://fonts/title.font.json", "Caption": "assets://fonts/title.font.json",
          "Font": "assets://fonts/title.font.json", "Hint": "assets://fonts/title.font.json",
          "Title": "assets://fonts/title.font.json", "Unit": "assets://fonts/title.font.json"})",
          R"("assets": {"always_include": ["assets://fonts/title.font.json"]})"
        );
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string &message = ran.get_error().message();
        CAPTURE(message);
        std::string used = "'assets://fonts/title.font.json' (used by project.cnjr assets.always_include";
        for (const std::string_view field : {"Body", "Caption", "Font", "Hint"}) {
            used += std::format(
              ", field '{}' of script 'Game.Spawner' on 'Spawn point' in 'assets://scenes/start.scene.json'",
              field
            );
        }
        used += " and 2 more): its licence is not declared";
        CHECK(message.find(used) != std::string::npos);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - #424 a script in always_include is a warning that says where scripts go") {
        // The warning for a file that is never packed told its reader to list the .font.json that uses it.
        log_capture logs = {};
        const temp_directory directory("engine_export_listed_script");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/enemies/Slime.cs", "class Slime {}\n"));
        const core::result<export_report> ran = export_script_scene(
          directory,
          R"("fields": {})",
          R"("assets": {"always_include": ["assets://enemies/Slime.cs"]})"
        );
        CONJURE_REQUIRE_OK(ran);
        CHECK(exported_project_assets(directory) == "scenes/start.scene.json");
        CHECK(count_warnings(
          ran.value(),
          "always_include 'assets://enemies/Slime.cs': Scripts can't be packed as files. They are compiled into "
          "Game.dll."
        ) == 1);
        CHECK(count_warnings(ran.value(), ".font.json") == 0);
        CHECK(count_warnings(ran.value(), "Slime.cs") == 1);
    }

    TEST_CASE("regression - #424 a script copied with its .meta does not stop the export of a whole project") {
        // Two scripts with one uuid: the second one's record is broken, and a project without a startup scene exports
        // every asset it has. No export packs a script, so none may fail over one.
        log_capture logs = {};
        logs.allow_errors();
        const temp_directory directory("engine_export_copied_script");
        for (const std::string_view name : {"Slime.cs", "Slime copy.cs"}) {
            write_script_asset(
              directory,
              name,
              "conjure.scripting.script_source_importer",
              "33333333-0000-4000-8000-000000000001",
              "class Slime {}\n"
            );
        }
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "notes"));
        const project loaded = engine_test::write_project(directory.path() / "project", "copied_script");
        const core::result<export_report> ran = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(ran);
        CHECK(exported_project_assets(directory) == "data/notes.bytes");
        CHECK(count_warnings(ran.value(), "Slime") == 0);
    }
#endif

    TEST_CASE("export_pipeline - a contracts manifest in always_include is not said to belong to a font") {
        log_capture logs = {};
        const temp_directory directory("engine_export_listed_manifest");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/scripts/ui.contracts.json", "{}\n"));
        const core::result<export_report> ran = export_script_scene(
          directory,
          R"("fields": {})",
          R"("assets": {"always_include": ["assets://scripts/ui.contracts.json"]})"
        );
        CONJURE_REQUIRE_OK(ran);
        CHECK(exported_project_assets(directory) == "scenes/start.scene.json");
        CHECK(count_warnings(
          ran.value(),
          "always_include 'assets://scripts/ui.contracts.json' is a file that is never packed; take it out of the list"
        ) == 1);
        CHECK(count_warnings(ran.value(), ".font.json") == 0);
    }

    TEST_CASE("regression - F034 a module's content is in the exported game") {
        // The exported module.json named a content folder that no step wrote, so the module found nothing in the game.
        log_capture logs = {};
        const temp_directory directory("engine_export_module_content");
        std::string_view scene = {};
        std::string_view projectAssets = "data/notes.bytes, scenes/start.scene.json";
        SUBCASE("a game with a startup scene, which refers to none of it") {
            scene = "scenes/start.scene.json";
            projectAssets = "scenes/start.scene.json";
        }
        SUBCASE("a game without one") {}
        const project loaded = engine_test::write_project(directory.path() / "project", "content", scene);
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/scenes/start.scene.json",
          R"({"format": "conjure.scene", "version": 1, "name": "start", "settings": {}, "roots": [],
          "archive": {"entities": []}})"
        ));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/module.json", STEPWISE_CONTENT_PLUGIN));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/content/tables/loot.bytes", "gold:10"));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/content/readme.txt", "no importer reads this"));

        const core::result<export_report> ran = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(ran);
        CHECK(ran.value().modulesExported == 1);
        CHECK(exported_project_assets(directory) == projectAssets);
        CHECK(exported_module_assets(directory) == "extras/tables/loot.bytes");
        CHECK(count_warnings(ran.value(), "'modules://extras/readme.txt' skipped: record is NO_IMPORTER") == 1);
        CHECK(count_warnings(ran.value(), "extras") == 1);
        CHECK(std::filesystem::is_regular_file(directory.path() / "out/modules/extras/module.json"));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "out/modules/extras/content"));

        const core::result<project> exported = project::load(directory.path() / "out");
        CONJURE_REQUIRE_OK(exported);
        application game(project_desc(exported.value(), 0));
        CONJURE_REQUIRE_OK(game.initialise());
        REQUIRE(game.context().assets != nullptr);
        CHECK(game.context().modules->registry().find(core::string_id("extras")).is_valid());
        const std::optional<assets::asset_id> loot = game.context().assets->find("modules://extras/tables/loot.bytes");
        REQUIRE(loot.has_value());
        {
            const assets::asset_handle handle = game.context().assets->load(*loot);
            game.context().assets->flush();
            const assets::binary_asset *bytes = handle.get<assets::binary_asset>();
            REQUIRE(bytes != nullptr);
            const std::string_view text(reinterpret_cast<const char *>(bytes->bytes.data()), bytes->bytes.size());
            CHECK(text == "gold:10");
        }
        // No folder is missing from the exported module, so the game has nothing to say about it.
        CHECK_FALSE(logs.contains(core::log_level::WARN, "content folder"));
        game.shutdown();
    }

    TEST_CASE("export_pipeline - refuses an output or artifacts folder inside a module's content folder") {
        // The next scan would take the exported files in as assets, as it would in the assets folder.
        log_capture logs = {};
        const temp_directory directory("engine_export_into_module");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path content = projectDir / "modules" / "extras" / "content";
        const project loaded = engine_test::write_project(projectDir, "content");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/module.json", STEPWISE_CONTENT_PLUGIN));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/content/loot.bytes", "gold:10"));
        export_settings settings = {};
        settings.outputDirectory = directory.path() / "out";
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        std::string_view refused = {};
        SUBCASE("the output") {
            settings.outputDirectory = content / "out";
            refused = "export output";
        }
        SUBCASE("the output, the content folder itself") {
            settings.outputDirectory = content;
            refused = "export output";
        }
        SUBCASE("the artifacts") {
            settings.artifactsDirectory = content / "artifacts";
            refused = "export artifacts directory";
        }
        SUBCASE("the module's folder beside its content, which is fine") {
            settings.artifactsDirectory = projectDir / "modules" / "extras" / "artifacts";
        }
        SUBCASE("a module that lists the whole project, whose files are not its content") {
            CONJURE_REQUIRE_OK(directory.write_text(
              "project/module.json",
              R"({"schema": 1, "name": "content", "version": "1.0.0", "kind": "game", "engine": "*",
              "content": ["."]})"
            ));
            settings.outputDirectory = projectDir / "export";
        }

        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        const core::result<export_report> ran = export_pipeline(app.context()).run(settings);
        app.shutdown();
        if (refused.empty()) {
            CONJURE_CHECK_OK(ran);
            CHECK(std::filesystem::is_regular_file(settings.outputDirectory / "project.json"));
            return;
        }
        CONJURE_CHECK_ERROR(ran, engine_error::BAD_ARGUMENTS);
        REQUIRE_FALSE(ran.has_value());
        const std::string message(ran.get_error().message());
        CHECK(message.find(refused) != std::string::npos);
        CHECK(message.find("of module 'extras'") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(directory.path() / "out"));
        CHECK_FALSE(std::filesystem::exists(content / "out"));
        CHECK_FALSE(std::filesystem::exists(content / "project.json"));
    }

    TEST_CASE("regression - #389 an outside plugin keeps its id and the export warns about an edited copy") {
        log_capture logs = {};
        const temp_directory directory("engine_export_plugin_copy");
        bool warm = false;
        bool includeAll = false;
        SUBCASE("a fresh checkout") {}
        SUBCASE("the project used the copy before the plugin arrived") {
            warm = true;
        }
        SUBCASE("a game without a scene asks for the excluded copy too") {
            includeAll = true;
            logs.allow_errors();
        }
        const project loaded = engine_test::write_project(
          directory.path() / "project",
          "content",
          includeAll ? "" : "start.scene.json",
          R"("modules": {"search_paths": ["../shelf"]})"
        );
        if (!includeAll) {
            CONJURE_REQUIRE_OK(directory.write_text(
              "project/assets/start.scene.json",
              R"({"format": "conjure.scene", "version": 1, "name": "start", "settings": {}, "roots": [],
              "archive": {"entities": []}})"
            ));
        }
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/wall.bytes", "edited"));
        CONJURE_REQUIRE_OK(directory.write_text("shelf/extras/content/wall.bytes", "plugin"));
        assets::asset_meta meta = {};
        meta.id = assets::asset_id::generate();
        meta.importerId = std::string(assets::binary_importer::ID);
        meta.importerVersion = assets::binary_importer::VERSION;
        core::vfs::native_file_system files(directory.path(), false);
        constexpr std::string_view SOURCE = "shelf/extras/content/wall.bytes.meta";
        constexpr std::string_view COPY = "project/assets/wall.bytes.meta";
        CONJURE_REQUIRE_OK(assets::write_asset_meta(files, SOURCE, meta));
        const auto original = files.read_file(SOURCE);
        CONJURE_REQUIRE_OK(original);
        CONJURE_REQUIRE_OK(files.write_file(COPY, *original));
        // Equal size and write time must not let the copy's cache stand in for the plugin's bytes.
        std::error_code error = {};
        const auto stamp = std::filesystem::last_write_time(directory.file("project/assets/wall.bytes"), error);
        REQUIRE_FALSE(error);
        std::filesystem::last_write_time(directory.file("shelf/extras/content/wall.bytes"), stamp, error);
        REQUIRE_FALSE(error);
        if (warm) {
            application before(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(before.initialise());
            CHECK(before.context().assetDatabase->find_by_path("assets://wall.bytes") == meta.id);
            before.shutdown();
        }
        CONJURE_REQUIRE_OK(directory.write_text("shelf/extras/module.json", STEPWISE_CONTENT_PLUGIN));
        constexpr std::string_view OWNER = "modules://extras/wall.bytes";
        constexpr std::string_view ACTION = "Delete assets/wall.bytes.meta to give the copy an id of its own.";
        {
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            const auto &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
            CHECK(database.find_by_path(OWNER) == meta.id);
            const auto copy = database.find_by_path("assets://wall.bytes");
            REQUIRE(copy.has_value());
            CHECK(database.status_of(*copy) == assets::asset_record_status::DUPLICATE_UUID);
            CHECK(logs.contains(core::log_level::WARN, "assets://wall.bytes"));
            CHECK(logs.contains(core::log_level::WARN, OWNER));
            CHECK(logs.contains(core::log_level::WARN, "Scenes that use this id now show the plugin"));
            CHECK(logs.contains(core::log_level::WARN, ACTION));
            const auto handle = app.context().assets->load_blocking(meta.id);
            CONJURE_REQUIRE_OK(handle);
            const auto &asset = CONJURE_REQUIRE_NOT_NULL(handle->get<assets::binary_asset>());
            CHECK(std::string_view(reinterpret_cast<const char *>(asset.bytes.data()), asset.bytes.size()) == "plugin");
        }
        const auto ran = export_content(loaded, directory.path() / "out");
        CHECK(files.read_file(SOURCE).value() == *original);
        CHECK(files.read_file(COPY).value() == *original);
        if (includeAll) {
            CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
            REQUIRE_FALSE(ran.has_value());
            const std::string message(ran.get_error().message());
            CHECK(message.find(OWNER) != std::string::npos);
            CHECK(message.find("assets://wall.bytes") != std::string::npos);
            CHECK(message.find(ACTION) != std::string::npos);
            CHECK_FALSE(files.exists("out/cooked/content.cpak"));
            return;
        }
        CONJURE_REQUIRE_OK(ran);
        CHECK(count_warnings(*ran, OWNER) == 1);
        CHECK(count_warnings(*ran, "assets://wall.bytes") == 1);
        CHECK(count_warnings(*ran, "Scenes that use this id now show the plugin") == 1);
        CHECK(count_warnings(*ran, ACTION) == 1);
        CHECK(exported_module_assets(directory) == "extras/wall.bytes");
        CHECK(exported_project_assets(directory) == "start.scene.json");
    }

    TEST_CASE("regression - #389 two outside plugins claiming the same id stop the export with both paths") {
        log_capture logs = {};
        logs.allow_errors();
        const temp_directory directory("engine_export_plugin_clash");
        const project loaded = engine_test::write_project(
          directory.path() / "project",
          "content",
          {},
          R"("modules": {"search_paths": ["../shelf"]})"
        );
        CONJURE_REQUIRE_OK(directory.write_text("shelf/extras/module.json", STEPWISE_CONTENT_PLUGIN));
        CONJURE_REQUIRE_OK(directory.write_text(
          "shelf/second/module.json",
          R"({"schema": 1, "name": "second", "version": "1.0.0", "kind": "plugin", "engine": "*",
          "content": ["content"]})"
        ));
        core::vfs::native_file_system files(directory.path(), false);
        assets::asset_meta meta = {};
        meta.id = assets::asset_id::generate();
        meta.importerId = std::string(assets::binary_importer::ID);
        meta.importerVersion = assets::binary_importer::VERSION;
        for (const std::string_view plugin : {"extras", "second"}) {
            const std::string file = std::format("shelf/{}/content/wall.bytes", plugin);
            CONJURE_REQUIRE_OK(directory.write_text(file, plugin));
            CONJURE_REQUIRE_OK(assets::write_asset_meta(files, file + ".meta", meta));
        }
        const auto ran = export_content(loaded, directory.path() / "out");
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string message(ran.get_error().message());
        CHECK(message.find("modules://extras/wall.bytes") != std::string::npos);
        CHECK(message.find("modules://second/wall.bytes") != std::string::npos);
        CHECK(message.find("delete the .meta") == std::string::npos);
        CHECK_FALSE(files.exists("out/cooked/content.cpak"));
    }

    TEST_CASE("regression - #389 a plugin linked into the project gets only its missing meta files") {
        log_capture logs = {};
        const temp_directory directory("engine_export_linked_plugin");
        const project loaded = engine_test::write_project(directory.path() / "project", "content");
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/README", "local plugins"));
        CONJURE_REQUIRE_OK(directory.write_text("shelf/extras/module.json", STEPWISE_CONTENT_PLUGIN));
        CONJURE_REQUIRE_OK(directory.write_text("shelf/extras/content/loot.bytes", "gold:10"));
        CONJURE_REQUIRE_OK(directory.write_text("shelf/extras/content/wall.bytes", "wall"));
        const std::string failure =
          link_folder(directory.file("shelf/extras"), directory.file("project/modules/extras"));
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        core::vfs::native_file_system files(directory.file("shelf/extras/content"), false);
        assets::asset_meta meta = {};
        meta.id = assets::asset_id::generate();
        meta.importerId = std::string(assets::binary_importer::ID);
        meta.importerVersion = assets::binary_importer::VERSION;
        const std::string original = assets::serialize_asset_meta(meta) + "\n";
        CONJURE_REQUIRE_OK(files.write_text_file("wall.bytes.meta", original));
        SUBCASE("a missing sidecar and then a complete folder") {
            CONJURE_REQUIRE_OK(export_content(loaded, directory.path() / "out"));
            CHECK(exported_module_assets(directory) == "extras/loot.bytes, extras/wall.bytes");
            CHECK(files.read_text_file("wall.bytes.meta").value() == original);
            const auto first = files.read_file("loot.bytes.meta");
            CONJURE_REQUIRE_OK(first);
            CONJURE_REQUIRE_OK(assets::read_asset_meta(files, "loot.bytes.meta"));
            const auto stamp = files.stat("loot.bytes.meta");
            CONJURE_REQUIRE_OK(stamp);
            CONJURE_REQUIRE_OK(export_content(loaded, directory.path() / "out"));
            CHECK(files.read_file("loot.bytes.meta").value() == *first);
            const auto reopened = files.stat("loot.bytes.meta");
            CONJURE_REQUIRE_OK(reopened);
            CHECK(reopened->writeTimeNanoseconds == stamp->writeTimeNanoseconds);
            CHECK(files.read_text_file("wall.bytes.meta").value() == original);
        }
        SUBCASE("opening a linked folder does not fill in a pre-existing sidecar") {
            meta.id = assets::asset_id::generate();
            meta.importerId.clear();
            const std::string bare = assets::serialize_asset_meta(meta) + "\n";
            CONJURE_REQUIRE_OK(files.write_text_file("loot.bytes.meta", bare));
            application app(project_desc(loaded, 0));
            CONJURE_REQUIRE_OK(app.initialise());
            CHECK(files.read_text_file("loot.bytes.meta").value() == bare);
            CHECK(files.read_text_file("wall.bytes.meta").value() == original);
        }
        SUBCASE("a damaged sidecar stays untouched") {
            logs.allow_errors();
            CONJURE_REQUIRE_OK(files.write_text_file("loot.bytes.meta", "<<<<<<< ours\n"));
            CONJURE_CHECK_ERROR(export_content(loaded, directory.path() / "out"), engine_error::EXPORT_FAILED);
            CHECK(files.read_text_file("loot.bytes.meta").value() == "<<<<<<< ours\n");
            CHECK(files.read_text_file("wall.bytes.meta").value() == original);
        }
    }

    TEST_CASE("export_pipeline - a plugin outside the project ships with the .meta files it came with") {
        log_capture logs = {};
        const temp_directory directory("engine_export_outside_plugin");
        const project loaded = engine_test::write_project(
          directory.path() / "project",
          "content",
          {},
          R"("modules": {"search_paths": ["../shelf"]})"
        );
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("shelf/extras/module.json", STEPWISE_CONTENT_PLUGIN));
        CONJURE_REQUIRE_OK(directory.write_text("shelf/extras/content/loot.bytes", "gold:10"));
        CONJURE_REQUIRE_OK(directory.write_text("shelf/extras/content/README", "no importer reads this"));
        const std::filesystem::path content = directory.path() / "shelf" / "extras" / "content";
        assets::asset_meta meta = {};
        meta.id = assets::asset_id::generate();
        meta.importerId = std::string(assets::binary_importer::ID);
        meta.importerVersion = 1;
        core::vfs::native_file_system files(content, false);
        CONJURE_REQUIRE_OK(assets::write_asset_meta(files, "loot.bytes.meta", meta));
        bool ships = true;
        SUBCASE("with them") {}
        SUBCASE("without one") {
            CONJURE_REQUIRE_OK(files.remove("loot.bytes.meta"));
            logs.allow_errors();
            ships = false;
        }

        const core::result<export_report> ran = export_content(loaded, directory.path() / "out");
        CHECK(std::filesystem::exists(content / "loot.bytes.meta") == ships);
        CHECK_FALSE(std::filesystem::exists(content / "README.meta"));
        if (!ships) {
            CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
            CHECK(logs.contains(core::log_level::ERR, "modules://extras/loot.bytes"));
            CHECK_FALSE(std::filesystem::exists(directory.path() / "out" / "cooked" / "content.cpak"));
            return;
        }
        CONJURE_REQUIRE_OK(ran);
        CHECK(exported_module_assets(directory) == "extras/loot.bytes");
        CHECK(count_warnings(ran.value(), "'modules://extras/README' skipped: it has no .meta") == 1);
        const core::result<project> exported = project::load(directory.path() / "out");
        CONJURE_REQUIRE_OK(exported);
        application game(project_desc(exported.value(), 0));
        CONJURE_REQUIRE_OK(game.initialise());
        REQUIRE(game.context().assets != nullptr);
        const std::optional<assets::asset_id> loot = game.context().assets->find("modules://extras/loot.bytes");
        REQUIRE(loot.has_value());
        CHECK(*loot == meta.id);
        game.shutdown();
    }

    TEST_CASE("export_pipeline - a module with several content folders, or a missing one, is named in a warning") {
        log_capture logs = {};
        const temp_directory directory("engine_export_plugin_content");
        const project loaded = engine_test::write_project(directory.path() / "project", "content");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/extras/content/loot.bytes", "gold:10"));
        std::string_view place = "project/modules/extras/module.json";
        std::string_view manifest = STEPWISE_CONTENT_PLUGIN;
        std::string_view warning = {};
        std::string_view content = "extras/loot.bytes";
        SUBCASE("one folder") {}
        SUBCASE("two folders") {
            manifest = R"({"schema": 1, "name": "extras", "version": "1.0.0", "kind": "plugin", "engine": "*",
              "content": ["content", "more"]})";
            warning = "module 'extras' lists 2 content folders; only 'content' is cooked";
        }
        SUBCASE("a folder that does not exist") {
            manifest = R"({"schema": 1, "name": "extras", "version": "1.0.0", "kind": "plugin", "engine": "*",
              "content": ["data"]})";
            warning = "module 'extras' lists the content folder 'data', which does not exist";
            content = {};
        }
        SUBCASE("the project's assets folder, which the cook takes from") {
            // The game's own module, in the folder of the project.
            place = "project/module.json";
            manifest = R"({"schema": 1, "name": "content", "version": "1.0.0", "kind": "game", "engine": "*",
              "content": ["assets"]})";
            content = {};
        }
        CONJURE_REQUIRE_OK(directory.write_text(place, manifest));
        const core::result<export_report> ran = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(ran);
        CHECK(ran.value().modulesExported == 1);
        CHECK(exported_project_assets(directory) == "data/notes.bytes");
        CHECK(exported_module_assets(directory) == content);
        CHECK(count_warnings(ran.value(), "content folder") == (warning.empty() ? 0 : 1));
        if (!warning.empty()) {
            CHECK(count_warnings(ran.value(), warning) == 1);
        }
    }

    TEST_CASE("regression - F034 the content of an editor-only module stays out of an export of everything") {
        // A project without a startup scene exports every asset, and an editor's tool is none of the game's.
        log_capture logs = {};
        const temp_directory directory("engine_export_editor_content");
        const project loaded = engine_test::write_project(directory.path() / "project", "content");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/modules/tools/module.json",
          R"({"schema": 1, "name": "tools", "version": "1.0.0", "kind": "plugin", "engine": "*", "editorOnly": true,
          "content": ["content"]})"
        ));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/tools/content/brush.bytes", "brush"));
        CONJURE_REQUIRE_OK(directory.write_text("project/modules/tools/content/readme.txt", "no importer reads this"));
        const core::result<export_report> ran = export_content(loaded, directory.path() / "out");
        CONJURE_REQUIRE_OK(ran);
        // The editor did index it, so nothing but the rule keeps it out.
        CHECK(std::filesystem::is_regular_file(
          directory.path() / "project/modules/tools/content/brush.bytes.meta"
        ));
        CHECK(ran.value().modulesExported == 0);
        CHECK(exported_project_assets(directory) == "data/notes.bytes");
        CHECK(exported_module_assets(directory) == "");
        CHECK(count_warnings(ran.value(), "modules://") == 0);
    }

    TEST_CASE("export_pipeline - an export sees which assets came and went while the project was open") {
        // Nothing watches the files of a headless editor, which is how an agent works, or with hot reload off. The
        // database keeps the record of a deleted file and has none of a new one.
        log_capture logs = {};
        const temp_directory directory("engine_export_deleted_open");
        const std::string script = std::format(R"("fields": {{"Sound": "{}"}})", SCRIPT_ASSET_SINGLE);
        CONJURE_REQUIRE_OK(export_script_scene(directory, script));
        const project loaded = engine_test::write_project(
          directory.path() / "project",
          "script_fields",
          "scenes/start.scene.json",
          R"("assets": {"always_include": ["assets://data/listed.bytes", "assets://data/late.bytes"]})"
        );
        application app(project_desc(loaded, 0));
        CONJURE_REQUIRE_OK(app.initialise());
        for (const std::string_view name : {"single.bytes", "listed.bytes"}) {
            std::error_code failure = {};
            CHECK(std::filesystem::remove(loaded.assets_directory() / "data" / name, failure));
        }
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/late.bytes", "late"));
        export_settings settings = {};
        settings.outputDirectory = directory.path() / "out";
        settings.replaceEarlierExport = true;
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = false;
        const core::result<export_report> ran = export_pipeline(app.context()).run(settings);
        CONJURE_REQUIRE_OK(ran);
        app.shutdown();
        CHECK(exported_project_assets(directory) == "data/late.bytes, scenes/start.scene.json");
        CHECK(count_warnings(ran.value(), "late.bytes") == 0);
        CHECK(count_warnings(ran.value(), "always_include 'assets://data/listed.bytes' is not a known asset") == 1);
        CHECK(count_warnings(ran.value(), SCRIPT_ASSET_SINGLE) == 1);
    }
}

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
/*===========================================================================*/
/*===========================================================================*/
// A broken model in a refused export

namespace {

    constexpr u32 EXPORT_MODEL_MESHES = 6;

    /// <summary>
    /// A .gltf of EXPORT_MODEL_MESHES meshes, each the one triangle of an embedded buffer: three u16 indices, then
    /// three POSITION vectors.
    /// </summary>
    [[nodiscard]] std::string export_model() {
        std::string meshes = {};
        std::string nodes = {};
        std::string roots = {};
        for (u32 index = 0; index < EXPORT_MODEL_MESHES; ++index) {
            const std::string_view separator = index == 0 ? "" : ", ";
            meshes += separator;
            meshes += R"({"primitives": [{"attributes": {"POSITION": 1}, "indices": 0}]})";
            nodes += std::format(R"({}{{"mesh": {}, "name": "tree {}"}})", separator, index, index);
            roots += std::format("{}{}", separator, index);
        }
        return std::format(
          R"({{
  "asset": {{"version": "2.0"}},
  "scene": 0,
  "scenes": [{{"nodes": [{}]}}],
  "nodes": [{}],
  "meshes": [{}],
  "buffers": [{{
    "uri": "data:application/octet-stream;base64,AAABAAIAAAAAAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAACAPwAAAAA=",
    "byteLength": 44
  }}],
  "bufferViews": [
    {{"buffer": 0, "byteOffset": 0, "byteLength": 6, "target": 34963}},
    {{"buffer": 0, "byteOffset": 8, "byteLength": 36, "target": 34962}}
  ],
  "accessors": [
    {{"bufferView": 0, "componentType": 5123, "count": 3, "type": "SCALAR", "max": [2], "min": [0]}},
    {{"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3", "max": [1, 1, 0], "min": [0, 0, 0]}}
  ]
}})",
          roots,
          nodes,
          meshes
        );
    }
}

TEST_SUITE("engine/export") {

    TEST_CASE("export_pipeline - Always Export for a model covers a computed mesh suffix") {
        log_capture logs = {};
        const temp_directory directory("engine_export_model_suffix");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/models/tree.gltf", export_model()));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/models/Trees.cs",
            R"cs(class Trees { void Read(int n) { AssetRef<Item>.Find("assets://models/tree.gltf#mesh/" + n); } })cs"
        ));
        const auto result = export_script_scene(
          directory, R"("fields": {})", R"("assets":{"always_include":["assets://models/tree.gltf"]})"
        );
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Always Export") == 0);
    }

    TEST_CASE("export_pipeline - including a model covers its parts for a computed path") {
        log_capture logs = {};
        const temp_directory directory("engine_export_covered_model");
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/models/tree.gltf", export_model()));
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/models/Trees.cs",
          R"cs(class Trees { void Read(string key) { AssetRef<Item>.Find("assets://models/" + key); } })cs"
        ));
        const auto result = export_script_scene(
          directory, R"("fields": {})", R"("assets":{"always_include":["assets://models/tree.gltf"]})"
        );
        CONJURE_REQUIRE_OK(result);
        CHECK(count_warnings(result.value(), "Always Export") == 0);
    }

    TEST_CASE("export_pipeline - a model that cannot be cooked is one failure of a refused export, used by the scene "
              "that names its meshes") {
        log_capture logs = {};
        // The cook logs what it refuses.
        logs.allow_errors();
        const temp_directory directory("engine_export_broken_model");
        const std::filesystem::path outputDir = directory.path() / "out";
        const project loaded = engine_test::write_project(directory.path() / "project", "broken_model");
        // The .meta gives the meshes their ids, and the scene has an entity for each: more than the answer has places.
        std::string parts = {};
        std::string entities = {};
        std::string roots = {};
        for (u32 index = 0; index < EXPORT_MODEL_MESHES; ++index) {
            const std::string_view separator = index == 0 ? "" : ", ";
            const std::string mesh = std::format("33333333-0000-4000-8000-00000000001{}", index);
            const std::string entity = std::format("33333333-0000-4000-8000-00000000002{}", index);
            parts += std::format(R"({}"mesh/{}": "{}")", separator, index, mesh);
            roots += std::format(R"({}"{}")", separator, entity);
            entities += std::format(
              R"({}{{"components": {{
                "conjure.scene.guid": {{"value": "{}"}},
                "conjure.scene.name": {{"value": "Tree {}"}},
                "conjure.renderer.mesh_renderer": {{"mesh": "{}"}}}}}})",
              separator,
              entity,
              index,
              mesh
            );
        }
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/scenes/level.scene.json",
          std::format(
            R"({{"format": "conjure.scene", "version": 1, "name": "level", "settings": {{}},
            "roots": [{}], "archive": {{"entities": [{}]}}}})",
            roots,
            entities
          )
        ));
        CONJURE_REQUIRE_OK(directory.write_text(
          "project/assets/models/tree.gltf.meta",
          std::format(
            R"({{"importer": "conjure.renderer.gltf", "importerVersion": 1, "schema": 1, "settings": {{}},
            "subAssets": {{{}}}, "uuid": "33333333-0000-4000-8000-000000000001"}})",
            parts
          )
        ));
        const std::string whole = export_model();
        const std::string broken = whole.substr(0, 200);
        std::string_view reason = "";
        bool partsFail = true;
        SUBCASE("broken after an export, with its parts still in the cache") {
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/models/tree.gltf", whole));
            CONJURE_REQUIRE_OK(export_content(loaded, outputDir));
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/models/tree.gltf", broken));
            partsFail = false;
        }
        SUBCASE("broken on a fresh checkout, where no part has a blob in the cache") {
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/models/tree.gltf", broken));
        }
        SUBCASE("deleted after an export") {
            CONJURE_REQUIRE_OK(directory.write_text("project/assets/models/tree.gltf", whole));
            CONJURE_REQUIRE_OK(export_content(loaded, outputDir));
            const std::filesystem::path models = directory.path() / "project" / "assets" / "models";
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(models / "tree.gltf", error));
            REQUIRE(std::filesystem::remove(models / "tree.gltf.meta", error));
            reason = "its file is gone: put it back, or take it out of what names it\n";
        }
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/textures/wood.png", "no picture"));

        const core::result<export_report> ran = export_content(loaded, outputDir);
        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        const std::string &message = ran.get_error().message();
        CAPTURE(message);
        CHECK(message.find("2 assets cannot be cooked, so nothing was written\n") != std::string::npos);
        const usize model = message.find(
          std::format("\n'assets://models/tree.gltf' (used by 'assets://scenes/level.scene.json'): {}", reason)
        );
        const usize texture = message.find("\n'assets://textures/wood.png': ");
        REQUIRE(model != std::string::npos);
        REQUIRE(texture != std::string::npos);
        CHECK(model < texture);
        CHECK(message.find("tree.gltf#") == std::string::npos);
        CHECK(message.find("which the log names") == std::string::npos);
        // The log names the parts that failed.
        CHECK(logs.contains(core::log_level::ERR, "assets://models/tree.gltf#mesh/5") == partsFail);
    }
}
#endif

// The C++ add-ons of a game, which step 1 builds and step 4 copies.
namespace {

    // What CMake keeps in the CMakeCache.txt of a build folder, as far as the export reads it: a generator that builds
    // the one configuration it was set up for, the same without one, so nobody knows what it builds, and a generator
    // with several, which fails by itself without the one it is told.
    constexpr std::string_view DISTRIBUTION_CACHE =
      "CMAKE_GENERATOR:INTERNAL=Ninja\nCMAKE_BUILD_TYPE:STRING=Distribution\n";
    constexpr std::string_view UNNAMED_CACHE = "CMAKE_GENERATOR:INTERNAL=Ninja\nCMAKE_BUILD_TYPE:STRING=\n";
    constexpr std::string_view SEVERAL_CACHE = "CMAKE_GENERATOR:INTERNAL=Ninja Multi-Config\n";
    // What the stub is told, once for all add-ons, when the project names the preset "dist".
    constexpr std::string_view PRESET_CALL = "--build --preset dist --config Distribution\n";
    // What the file "out/cooked/content.cpak" of an addon_fixture holds.
    constexpr std::string_view EARLIER_PACK = "earlier";

    /// <summary>
    /// The path with '/' between its folders as UTF-8, as the export gives it to cmake and names it in its messages.
    /// </summary>
    [[nodiscard]] std::string generic_utf8(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    /// <summary>
    /// How many captured lines of 'level' hold 'text'.
    /// </summary>
    [[nodiscard]] usize count_lines(const log_capture &logs, core::log_level level, std::string_view text) {
        const std::vector<std::string> lines = logs.messages(level);
        return static_cast<usize>(std::ranges::count_if(lines, [text](const std::string &line) {
            return line.find(text) != std::string::npos;
        }));
    }

    /// <summary>
    /// An open project with the C++ add-ons 'names' in its modules folder, and an earlier export of it in "out". Each
    /// add-on starts as a finished binary, without sources and without the binary itself: a case places that, and
    /// makes it one with sources (write_sources(), set_up()). The export's cmake is conjure_export_tool_stub, which
    /// does as script() says.
    /// </summary>
    struct addon_fixture {
        log_capture logs = {};
        temp_directory directory{"addon"};
        std::filesystem::path root = {};
        std::filesystem::path output = {};
        std::vector<std::string> earlier = {};      // the files of the earlier export
        std::unique_ptr<application> app = {};

        explicit addon_fixture(
          const std::vector<std::string_view> &names,
          std::string_view preset = {},
          std::string_view extraJson = {}
        ) {
            std::string json = preset.empty() ? "" : std::format(R"("extensions": {{"build": "{}"}})", preset);
            json += (json.empty() || extraJson.empty() ? "" : ", ") + std::string(extraJson);
            const project written = engine_test::write_project(directory.path() / "project", "addons", {}, json);
            root = written.root_directory();
            output = directory.path() / "out";
            write_file(root / "assets" / "data" / "notes.bytes", "x");
            CONJURE_REQUIRE_OK(directory.write_text("out/project.json", R"({"cooked": true})"));
            CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", EARLIER_PACK));
            earlier = stepwise_listing(output);
            for (const std::string_view name : names) {
                write_file(folder(name) / "module.json", manifest(name, ""));
            }
            application_desc desc = project_desc(written, 0);
            desc.config.logLevel = core::log_level::INFO;
            app = std::make_unique<application>(std::move(desc));
            CONJURE_REQUIRE_OK(app->initialise());
            // Only now: the application would try to load the binary, while the export reads the file again.
            for (const std::string_view name : names) {
                declare(name);
            }
        }

        [[nodiscard]] static std::string manifest(std::string_view name, std::string_view extra) {
            constexpr std::string_view START =
              R"({{"schema": 1, "name": "{}", "version": "1.0.0", "kind": "plugin", "engine": "*"{}}})";
            return std::format(START, name, extra);
        }

        /// <summary>
        /// Writes the module.json of an add-on that names its binary, with 'extra' behind it.
        /// </summary>
        void declare(std::string_view name, std::string_view extra = {}) const {
            write_file(folder(name) / "module.json", manifest(name, std::format(R"(, "binary": "{}"{})", name, extra)));
        }

        [[nodiscard]] std::filesystem::path folder(std::string_view name) const {
            return root / "modules" / std::string(name);
        }

        /// <summary>
        /// The Distribution build of an add-on, which the export ships.
        /// </summary>
        [[nodiscard]] std::filesystem::path binary(std::string_view name) const {
            const modules::binary_triplet triplet = modules::host_binary_triplet(modules::build_config::DISTRIBUTION);
            return modules::module_binary_directory(folder(name), triplet) / core::dynamic_library::decorate_name(name);
        }

        /// <summary>
        /// Where that file lies while only a new build may take its place.
        /// </summary>
        [[nodiscard]] std::filesystem::path last(std::string_view name) const {
            return folder(name) / "bin" / ("last_" + core::dynamic_library::decorate_name(name));
        }

        [[nodiscard]] std::filesystem::path cache(std::string_view name) const {
            return folder(name) / "build" / "CMakeCache.txt";
        }

        /// <summary>
        /// Gives an add-on sources whose CMake build nobody has set up.
        /// </summary>
        void write_sources(std::string_view name) const {
            write_file(folder(name) / "CMakeLists.txt", "add_library(addon SHARED addon.cpp)\n");
        }

        /// <summary>
        /// Gives an add-on sources whose CMake build is set up, with 'text' as its CMakeCache.txt.
        /// </summary>
        void set_up(std::string_view name, std::string_view text) const {
            write_sources(name);
            write_file(cache(name), text);
        }

        void place(std::string_view name, std::string_view text) const {
            write_file(binary(name), text);
        }

        /// <summary>
        /// The lines the stub works through (export_tool_stub.cpp).
        /// </summary>
        void script(std::string_view lines) const {
            write_file(root / STUB_MODE_FILE, lines);
        }

        /// <summary>
        /// The stub's line that builds an add-on: 'text' is the new binary.
        /// </summary>
        [[nodiscard]] std::string build_line(std::string_view name, std::string_view text) const {
            return std::format("write {} {}\n", generic_utf8(binary(name).lexically_relative(root)), text);
        }

        /// <summary>
        /// The command line that builds an add-on in its own build folder.
        /// </summary>
        [[nodiscard]] std::string build_call(std::string_view name) const {
            return std::format("--build {} --config Distribution\n", generic_utf8(folder(name) / "build"));
        }

        /// <summary>
        /// The command lines the stub was given, one per line. Empty when no cmake ran.
        /// </summary>
        [[nodiscard]] std::string calls() const {
            return file_text(root / STUB_CALLS_FILE);
        }

        /// <summary>
        /// An export into "out" that builds the add-ons.
        /// </summary>
        [[nodiscard]] export_settings settings() const {
            export_settings wanted = stepwise_settings(output);
            wanted.buildNativeModule = true;
            wanted.cmakeExecutable = CONJURE_EXPORT_TOOL_STUB_PATH;
            wanted.processTimeoutSeconds = 60.0;
            return wanted;
        }

        [[nodiscard]] core::result<export_report> run(const export_settings &wanted) const {
            return export_pipeline(app->context()).run(wanted);
        }

        [[nodiscard]] core::result<std::unique_ptr<export_run>> begin(const export_settings &wanted) const {
            return export_pipeline(app->context()).begin(wanted);
        }

        /// <summary>
        /// Begins an export and cancels it once step 1 has ended well. Returns the error of a step 1 that failed.
        /// </summary>
        [[nodiscard]] core::result<void> run_step_1(const export_settings &wanted) const {
            const core::result<std::unique_ptr<export_run>> begun = begin(wanted);
            CONJURE_REQUIRE_OK(begun);
            export_run &active = *begun.value();
            while (active.current_step() == export_pipeline::STEP_NAMES[0]) {
                active.advance(export_wait::BLOCK);
            }
            if (!active.finished()) {
                return core::result<void>::success();
            }
            const core::result<export_report> ended = active.take_result();
            REQUIRE_FALSE(ended.has_value());
            return ended.get_error();
        }

        [[nodiscard]] const project &loaded() const {
            return CONJURE_REQUIRE_NOT_NULL(app->context().project);
        }

        void unload(std::string_view name) const {
            modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(app->context().modules);
            CONJURE_REQUIRE_OK(manager.unload(manager.registry().find(core::string_id(name))));
        }

        /// <summary>
        /// Whether another build of the add-ons could begin now, as the editor's module.build asks it.
        /// </summary>
        [[nodiscard]] bool can_build() const {
            const core::result<core::file_lock> lock = lock_addon_builds(loaded());
            if (!lock.has_value()) {
                CONJURE_CHECK_ERROR(lock, core::error_code::INVALID_STATE);
            }
            return lock.has_value();
        }

        void check_earlier_export() const {
            CHECK(stepwise_listing(output) == earlier);
            CHECK(file_text(output / "cooked" / "content.cpak") == EARLIER_PACK);
            CHECK(file_text(output / "project.json") == R"({"cooked": true})");
        }

        /// <summary>
        /// Checks that an export ended in step 1 with an error that holds each of 'texts'.
        /// </summary>
        template <typename ValueType>
        void check_step_1_failed(
          const core::result<ValueType> &ended,
          const std::vector<std::string> &texts
        ) const {
            CONJURE_CHECK_ERROR(ended, engine_error::EXPORT_FAILED);
            REQUIRE_FALSE(ended.has_value());
            const std::string message = ended.get_error().message();
            CAPTURE(message);
            CHECK(message.find("build_game_module") != std::string::npos);
            for (const std::string &text : texts) {
                CAPTURE(text);
                CHECK(message.find(text) != std::string::npos);
            }
        }
    };

    /// <summary>
    /// Sets or removes INCLUDE, by which Microsoft's compiler finds its headers, for this process while it lives. The
    /// one of a Developer Command Prompt is read only to be put back; elsewhere nobody sets it.
    /// </summary>
    class include_variable final {
        private:
            std::string mBefore = {};

        public:
            explicit include_variable(bool isSet) {
#if CONJURE_PLATFORM_WINDOWS
                char *text = nullptr;
                usize size = 0;
                REQUIRE(_dupenv_s(&text, &size, "INCLUDE") == 0);
                if (text != nullptr) {
                    mBefore = text;
                    std::free(text);
                }
#endif
                set(isSet ? "C:/tools/include" : "");
            }

            ~include_variable() {
                set(mBefore);
            }

            include_variable(const include_variable &) = delete;
            include_variable &operator=(const include_variable &) = delete;

        private:
            static void set(const std::string &value) {
#if CONJURE_PLATFORM_WINDOWS
                // An empty value removes the variable.
                CHECK(_putenv_s("INCLUDE", value.c_str()) == 0);
#else
                const int failed = value.empty() ? unsetenv("INCLUDE") : setenv("INCLUDE", value.c_str(), 1);
                CHECK(failed == 0);
#endif
            }
    };
}

TEST_SUITE("engine/export") {

    // What a person has: the last build of an add-on, a finished binary and the earlier export.

    TEST_CASE("export_run - step 1 with a preset ships a new build or puts the last one back") {
        // Nobody knows the folder a preset builds in, so an old binary could pass as the new one. It lies aside while
        // cmake works, and only a new build takes its place.
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.write_sources("alpha");
        fixture.place("alpha", "last build");
        std::string shipped = {};
        std::vector<std::string> refusal = {"'alpha'"};
        SUBCASE("a new build ships and the last one goes") {
            fixture.script(fixture.build_line("alpha", "new build"));
            shipped = "new build";
        }
        SUBCASE("cmake ends well without a build") {}
        SUBCASE("cmake fails after half a file") {
            fixture.script(fixture.build_line("alpha", "half a file") + "exit 3\n");
            refusal = {"exited with 3"};
        }

        const core::result<export_report> ran = fixture.run(fixture.settings());

        CHECK(fixture.calls() == PRESET_CALL);
        CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
        if (!shipped.empty()) {
            CONJURE_REQUIRE_OK(ran);
            CHECK(ran.value().nativeModuleBuilt);
            CHECK(file_text(fixture.binary("alpha")) == shipped);
            return;
        }
        fixture.check_step_1_failed(ran, refusal);
        CHECK(file_text(fixture.binary("alpha")) == "last build");
        fixture.check_earlier_export();
    }

    TEST_CASE("export_run - a last build that cannot go after a good one is a warning that names it") {
        // The next export would take it for the good build of an editor that died, and ship the old add-on.
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.write_sources("alpha");
        fixture.place("alpha", "last build");
        fixture.script(fixture.build_line("alpha", "new build"));
        core::result<std::unique_ptr<export_run>> begun = fixture.begin(fixture.settings());
        CONJURE_REQUIRE_OK(begun);
        begun.value()->advance(export_wait::POLL);
        REQUIRE(begun.value()->current_step() == export_pipeline::STEP_NAMES[0]);
        const std::filesystem::path last = fixture.last("alpha");
        REQUIRE(std::filesystem::exists(last));
        const auto finish = [&begun] {
            while (!begun.value()->finished()) {
                begun.value()->advance(export_wait::BLOCK);
            }
        };
#if CONJURE_PLATFORM_WINDOWS
        // A stream of Microsoft's standard library shares its file for reading and writing, never for deletion.
        std::ifstream held(last, std::ios::binary);
        REQUIRE(held.is_open());
        finish();
        held.close();
#else
        // POSIX removes a name from a folder only with write permission on the folder, which root does not need.
        const std::filesystem::path folder = last.parent_path();
        const std::filesystem::perm_options replace = std::filesystem::perm_options::replace;
        const std::filesystem::perms readOnly = std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec;
        std::error_code error = {};
        std::filesystem::permissions(folder, readOnly, replace, error);
        REQUIRE_FALSE(error);
        finish();
        // Restored before anything can stop the case, so the temp directory can be removed again.
        std::filesystem::permissions(folder, std::filesystem::perms::owner_all, replace, error);
        REQUIRE_FALSE(error);
        if (!std::filesystem::exists(last)) {
            MESSAGE("this process removes files from a folder without write permission (root): the failure of a "
                    "removal is not exercised");
            return;
        }
#endif

        const core::result<export_report> ended = begun.value()->take_result();
        CONJURE_REQUIRE_OK(ended);
        CHECK(file_text(last) == "last build");
        CHECK(file_text(fixture.binary("alpha")) == "new build");
        const std::string name = utf8(last.filename());
        CHECK(std::ranges::count_if(ended.value().warnings, [&name](const std::string &warning) {
            return warning.find(name) != std::string::npos;
        }) == 1);
    }

    TEST_CASE("export_run - an export that is stopped while cmake works puts the last build back") {
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.write_sources("alpha");
        fixture.place("alpha", "last build");
        export_settings settings = fixture.settings();
        settings.cmakeExecutable = stepwise_waiting_cmake(fixture.directory);
        core::result<std::unique_ptr<export_run>> begun = fixture.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        begun.value()->advance(export_wait::POLL);
        REQUIRE_FALSE(begun.value()->finished());
        CHECK_FALSE(std::filesystem::exists(fixture.binary("alpha")));
        CHECK(file_text(fixture.last("alpha")) == "last build");
        fixture.place("alpha", "half a file");

        bool isBack = true;
        SUBCASE("cancelled") {
            begun.value()->cancel();
            CONJURE_CHECK_ERROR(begun.value()->take_result(), core::error_code::CANCELLED);
        }
        SUBCASE("dropped by its host") {
            begun.value().reset();
        }
        SUBCASE("a last build that cannot go back stays aside and the log names it") {
            // A file has the name of the folder the binary was in.
            const std::filesystem::path taken = fixture.binary("alpha").parent_path();
            std::error_code error = {};
            std::filesystem::remove_all(taken, error);
            REQUIRE_FALSE(error);
            write_file(taken, "a file");
            begun.value()->cancel();
            CHECK(count_lines(fixture.logs, core::log_level::WARN, utf8(fixture.last("alpha").filename())) == 1);
            isBack = false;
        }

        CHECK(std::filesystem::exists(fixture.last("alpha")) != isBack);
        CHECK(file_text(isBack ? fixture.binary("alpha") : fixture.last("alpha")) == "last build");
        fixture.check_earlier_export();
    }

    TEST_CASE("export_run - a build that a killed editor left aside is back before anything is copied") {
        // An editor that dies in step 1 leaves the last build in bin/last_<file>. Every later export looks for it, also
        // one that builds nothing, since that one copies the last build too.
        const addon_fixture fixture({"alpha"});
        struct left_behind {
            std::string_view inPlace = {};
            std::string_view aside = {};
            std::string_view shipped = {};
        };
        std::vector<left_behind> left = {};
        SUBCASE("with sources the one aside is the good one") {
            fixture.set_up("alpha", DISTRIBUTION_CACHE);
            left = {{"half a file", "last build", "last build"}, {"", "last build", "last build"}};
        }
        SUBCASE("a finished binary that a person has put there since is the good one") {
            left = {{"from the shop", "older", "from the shop"}};
        }
        SUBCASE("a finished binary that only lies aside is put back") {
            left = {{"", "from the shop", "from the shop"}};
        }
        for (const bool builds : {false, true}) {
            CAPTURE(builds);
            for (const left_behind &files : left) {
                CAPTURE(files.inPlace);
                std::error_code error = {};
                std::filesystem::remove(fixture.binary("alpha"), error);
                REQUIRE_FALSE(error);
                if (!files.inPlace.empty()) {
                    fixture.place("alpha", files.inPlace);
                }
                write_file(fixture.last("alpha"), files.aside);
                export_settings settings = fixture.settings();
                settings.buildNativeModule = builds;
                CONJURE_CHECK_OK(fixture.run(settings));
                CHECK(file_text(fixture.binary("alpha")) == files.shipped);
                CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
            }
        }
    }

    [[nodiscard]] std::filesystem::path preset_marker(
      const addon_fixture &fixture, std::string_view name = "alpha"
    ) {
        return fixture.folder(name) / "bin" / (".conjure-building-" + core::dynamic_library::decorate_name(name));
    }

    [[nodiscard]] std::filesystem::path unfinished_build(const addon_fixture &fixture) {
        return fixture.folder("alpha") / "bin" /
          (".conjure-unfinished-" + core::dynamic_library::decorate_name("alpha"));
    }

    TEST_CASE("export_run - a preset retry gets an empty output path even when the stamp can repeat") {
        const addon_fixture fixture({"alpha"}, "dist");
        write_file(preset_marker(fixture), "");
        fixture.place("alpha", "half");
        std::error_code error = {};
        const auto stamp = std::filesystem::last_write_time(fixture.binary("alpha"), error);
        REQUIRE_FALSE(error);
        SUBCASE("another retry died while the file was aside") {
            std::filesystem::rename(fixture.binary("alpha"), unfinished_build(fixture), error);
            REQUIRE_FALSE(error);
        }
        SUBCASE("another retry died after writing a new file") {
            write_file(unfinished_build(fixture), "older");
        }
        SUBCASE("only the marked file remains") {}
        auto wanted = fixture.settings();
        wanted.cmakeExecutable = stepwise_waiting_cmake(fixture.directory);
        const auto begun = fixture.begin(wanted);
        CONJURE_REQUIRE_OK(begun);
        auto &run = *begun.value();
        run.advance(export_wait::POLL);
        REQUIRE_FALSE(run.finished());
        CHECK_FALSE(std::filesystem::exists(fixture.binary("alpha")));
        CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
        CHECK(file_text(unfinished_build(fixture)) == "half");
        fixture.place("alpha", "done");
        std::filesystem::last_write_time(fixture.binary("alpha"), stamp, error);
        REQUIRE_FALSE(error);
        write_file(fixture.root / "release.txt", "go");
        while (!run.finished()) {
            run.advance(export_wait::BLOCK);
        }
        CONJURE_REQUIRE_OK(run.take_result());
        CHECK(file_text(fixture.binary("alpha")) == "done");
        CHECK_FALSE(std::filesystem::exists(unfinished_build(fixture)));
        CHECK_FALSE(std::filesystem::exists(preset_marker(fixture)));
    }

    TEST_CASE("export_run - another preset failure keeps the newer file marked for a fresh retry") {
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.place("alpha", "half");
        write_file(preset_marker(fixture), "");
        fixture.script(fixture.build_line("alpha", "almost") + "exit 3\n");
        fixture.check_step_1_failed(fixture.run(fixture.settings()), {"exited with 3"});
        CHECK(std::filesystem::exists(preset_marker(fixture)));
        CHECK(file_text(fixture.binary("alpha")) == "almost");
        CHECK_FALSE(std::filesystem::exists(unfinished_build(fixture)));
        fixture.script(fixture.build_line("alpha", "finished"));
        CONJURE_REQUIRE_OK(fixture.run(fixture.settings()));
        CHECK(file_text(fixture.binary("alpha")) == "finished");
        CHECK_FALSE(std::filesystem::exists(preset_marker(fixture)));
    }

    TEST_CASE("export_run - the tool sees both first build markers and failure settles both") {
        const addon_fixture fixture({"alpha", "beta"}, "dist");
        fixture.write_sources("beta");
        // The stub exits 97 if a file it is asked to print is absent, even for an empty marker.
        std::string script = {};
        for (const auto *name : {"alpha", "beta"}) {
            script += "print " + generic_utf8(preset_marker(fixture, name).lexically_relative(fixture.root)) + "\n";
        }
        fixture.script(script + fixture.build_line("alpha", "partial") + "exit 3\n");
        fixture.check_step_1_failed(fixture.run(fixture.settings()), {"exited with 3"});
        for (const auto *name : {"alpha", "beta"}) {
            CHECK_FALSE(std::filesystem::exists(fixture.binary(name)));
            CHECK_FALSE(std::filesystem::exists(preset_marker(fixture, name)));
        }
    }

    TEST_CASE("export_pipeline - a running preset takes priority over a lone marker") {
        const addon_fixture fixture({"alpha"}, "dist");
        auto other = lock_addon_builds(fixture.loaded());
        CONJURE_REQUIRE_OK(other);
        REQUIRE(other.value().held());
        write_file(preset_marker(fixture), "");
        auto wanted = fixture.settings();
        wanted.buildNativeModule = false;
        fixture.check_step_1_failed(fixture.begin(wanted), {"is being built"});
        other.value().release();
        fixture.check_step_1_failed(fixture.begin(wanted), {"interrupted", "buildNativeModule"});
        CHECK(fixture.can_build());
    }

    TEST_CASE("export_run - the interrupted build advice names what the preset can do") {
        SUBCASE("no preset remains") {
            const addon_fixture fixture({"alpha"});
            fixture.write_sources("alpha");
            write_file(preset_marker(fixture), "");
            fixture.check_step_1_failed(fixture.begin(fixture.settings()), {"'alpha'", "Name a CMake build preset"});
        }
        SUBCASE("the preset ran but omitted the file") {
            const addon_fixture fixture({"alpha"}, "dist");
            write_file(preset_marker(fixture), "");
            fixture.check_step_1_failed(fixture.run(fixture.settings()), {"'dist'", "'alpha'", "Add it to the preset"});
        }
        SUBCASE("something else occupies the marker path") {
            const addon_fixture fixture({"alpha"}, "dist");
            write_file(preset_marker(fixture), "mine");
            fixture.check_step_1_failed(fixture.run(fixture.settings()), {
              "'alpha'", utf8(preset_marker(fixture).filename()), "Move"
            });
            CHECK(file_text(preset_marker(fixture)) == "mine");
        }
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("export_run - a held old binary never leaves a finished replacement marked") {
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.place("alpha", "last build");
        fixture.script(fixture.build_line("alpha", "new build"));
        const auto begun = fixture.begin(fixture.settings());
        CONJURE_REQUIRE_OK(begun);
        auto &run = *begun.value();
        run.advance(export_wait::POLL);
        std::ifstream held(fixture.last("alpha"), std::ios::binary);
        REQUIRE(held.is_open());
        while (!run.finished()) {
            run.advance(export_wait::BLOCK);
        }
        held.close();
        const auto ended = run.take_result();
        CONJURE_REQUIRE_OK(ended);
        CHECK(count_warnings(ended.value(), utf8(fixture.last("alpha").filename())) == 1);
        CHECK_FALSE(std::filesystem::exists(preset_marker(fixture)));
        auto wanted = fixture.settings();
        wanted.buildNativeModule = false;
        CONJURE_REQUIRE_OK(fixture.run(wanted));
        CHECK(file_text(fixture.binary("alpha")) == "new build");
    }

    TEST_CASE("export_run - a held marker keeps the good backup aside until both can settle") {
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.place("alpha", "complete");
        auto wanted = fixture.settings();
        const auto marker = preset_marker(fixture);
        SUBCASE("recover an interrupted build") {
            write_file(fixture.last("alpha"), "complete");
            fixture.place("alpha", "partial");
            write_file(marker, "");
            wanted.buildNativeModule = false;
            std::ifstream held(marker, std::ios::binary);
            REQUIRE(held.is_open());
            fixture.check_step_1_failed(fixture.run(wanted), {"'alpha'", utf8(marker.filename())});
        }
        SUBCASE("the tool omitted the add-on or failed") {
            bool fails = false;
            SUBCASE("omitted") {}
            SUBCASE("failed") {
                fixture.script(fixture.build_line("alpha", "partial") + "exit 3\n");
                fails = true;
            }
            const auto begun = fixture.begin(wanted);
            CONJURE_REQUIRE_OK(begun);
            auto &run = *begun.value();
            run.advance(export_wait::POLL);
            std::ifstream held(marker, std::ios::binary);
            REQUIRE(held.is_open());
            while (!run.finished()) {
                run.advance(export_wait::BLOCK);
            }
            if (fails) {
                fixture.check_step_1_failed(run.take_result(), {"exited with 3"});
            } else {
                fixture.check_step_1_failed(run.take_result(), {"'alpha'", utf8(marker.filename())});
            }
            CHECK(count_lines(fixture.logs, core::log_level::WARN, "could not be put back") == 1);
        }
        CHECK_FALSE(std::filesystem::exists(fixture.binary("alpha")));
        CHECK(file_text(fixture.last("alpha")) == "complete");
        CHECK(std::filesystem::exists(marker));
        wanted.buildNativeModule = false;
        CONJURE_REQUIRE_OK(fixture.run(wanted));
        CHECK(file_text(fixture.binary("alpha")) == "complete");
        CHECK_FALSE(std::filesystem::exists(marker));
        CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
    }

    TEST_CASE("export_run - a held marker warns by name but does not keep the old build after success") {
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.place("alpha", "old");
        fixture.script(fixture.build_line("alpha", "new build"));
        const auto begun = fixture.begin(fixture.settings());
        CONJURE_REQUIRE_OK(begun);
        auto &run = *begun.value();
        run.advance(export_wait::POLL);
        std::ifstream held(preset_marker(fixture), std::ios::binary);
        REQUIRE(held.is_open());
        while (!run.finished()) {
            run.advance(export_wait::BLOCK);
        }
        const auto ended = run.take_result();
        CONJURE_REQUIRE_OK(ended);
        CHECK(count_warnings(ended.value(), utf8(preset_marker(fixture).filename())) == 1);
        CHECK(count_warnings(ended.value(), "'alpha'") == 1);
        CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
        CHECK(file_text(fixture.binary("alpha")) == "new build");
    }
#else
    TEST_CASE("export_run - a marked linked backup moves back as a link") {
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.place("alpha", "partial");
        write_file(fixture.binary("alpha").parent_path() / "versioned", "complete");
        write_file(preset_marker(fixture), "");
        std::error_code error = {};
        std::filesystem::create_symlink("versioned", fixture.last("alpha"), error);
        REQUIRE_FALSE(error);
        auto wanted = fixture.settings();
        wanted.buildNativeModule = false;
        CONJURE_REQUIRE_OK(fixture.run_step_1(wanted));
        CHECK(std::filesystem::is_symlink(fixture.binary("alpha")));
        CHECK(file_text(fixture.binary("alpha")) == "complete");
        CHECK_FALSE(std::filesystem::exists(preset_marker(fixture)));
    }
#endif

    TEST_CASE("export_run - a marked preset puts the saved binary back even on a copy-only export") {
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.place("alpha", "half");
        write_file(fixture.last("alpha"), "complete");
        write_file(preset_marker(fixture), "");
        export_settings wanted = fixture.settings();
        wanted.buildNativeModule = false;

        CONJURE_REQUIRE_OK(fixture.run(wanted));

        CHECK(fixture.calls().empty());
        CHECK(file_text(fixture.binary("alpha")) == "complete");
        CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
        CHECK_FALSE(std::filesystem::exists(preset_marker(fixture)));
    }

    TEST_CASE("export_run - a marked preset without a backup needs a rebuild before any writes") {
        bool builds = false;
        SUBCASE("copy only") {
        }
        SUBCASE("the preset is gone") {
            builds = true;
        }
        const addon_fixture fixture({"alpha"}, builds ? "" : "dist");
        fixture.place("alpha", "half");
        write_file(preset_marker(fixture), "");
        export_settings wanted = fixture.settings();
        wanted.buildNativeModule = builds;
        wanted.outputDirectory = fixture.directory.path() / "new" / "game";

        fixture.check_step_1_failed(fixture.begin(wanted), {"'alpha'", "interrupted", "build", "finished"});

        CHECK_FALSE(std::filesystem::exists(wanted.outputDirectory.parent_path()));
        CHECK(fixture.calls().empty());
        CHECK(file_text(fixture.binary("alpha")) == "half");
        CHECK(std::filesystem::exists(preset_marker(fixture)));
        fixture.check_earlier_export();
    }

    TEST_CASE("export_run - a preset must replace an interrupted first build") {
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.place("alpha", "half");
        write_file(preset_marker(fixture), "");
        SUBCASE("a successful tool that did not write the file") {
            fixture.check_step_1_failed(fixture.run(fixture.settings()), {"'alpha'", "interrupted", "finished"});
            CHECK(file_text(fixture.binary("alpha")) == "half");
        }
        SUBCASE("a tool failure after writing") {
            fixture.script(fixture.build_line("alpha", "still unfinished") + "exit 3\n");
            CHECK_FALSE(fixture.run(fixture.settings()).has_value());
        }
        SUBCASE("a successful rebuild of the same size with a new time") {
            std::error_code error = {};
            const auto stamp = std::filesystem::last_write_time(fixture.binary("alpha"), error);
            REQUIRE_FALSE(error);
            std::filesystem::last_write_time(fixture.binary("alpha"), stamp - std::chrono::hours(2), error);
            REQUIRE_FALSE(error);
            fixture.script(fixture.build_line("alpha", "done"));
            CONJURE_REQUIRE_OK(fixture.run(fixture.settings()));
            CHECK(file_text(fixture.binary("alpha")) == "done");
            CHECK_FALSE(std::filesystem::exists(preset_marker(fixture)));
            return;
        }
        CHECK(fixture.calls() == PRESET_CALL);
        CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
        CHECK(std::filesystem::exists(preset_marker(fixture)));
        export_settings copy = fixture.settings();
        copy.buildNativeModule = false;
        fixture.check_step_1_failed(fixture.begin(copy), {"'alpha'", "interrupted"});
        fixture.check_earlier_export();
    }

    TEST_CASE("export_run - a changed size proves a preset wrote even at the same timestamp") {
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.place("alpha", "half");
        write_file(preset_marker(fixture), "");
        std::error_code error = {};
        const auto stamp = std::filesystem::last_write_time(fixture.binary("alpha"), error);
        REQUIRE_FALSE(error);
        export_settings wanted = fixture.settings();
        wanted.cmakeExecutable = stepwise_waiting_cmake(fixture.directory);
        const auto begun = fixture.begin(wanted);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        run.advance(export_wait::POLL);
        REQUIRE_FALSE(run.finished());
        CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
        fixture.place("alpha", "complete");
        std::filesystem::last_write_time(fixture.binary("alpha"), stamp, error);
        REQUIRE_FALSE(error);
        write_file(fixture.root / "release.txt", "go");
        while (!run.finished()) {
            run.advance(export_wait::BLOCK);
        }
        CONJURE_REQUIRE_OK(run.take_result());
        CHECK_FALSE(std::filesystem::exists(preset_marker(fixture)));
        CHECK(file_text(fixture.binary("alpha")) == "complete");
    }

    TEST_CASE("export_run - a preset marks the build before launch and settles cancellation") {
        const addon_fixture fixture({"alpha"}, "dist");
        bool hadBinary = false;
        SUBCASE("a first build") {
        }
        SUBCASE("a build with a backup") {
            fixture.place("alpha", "complete");
            hadBinary = true;
        }
        export_settings wanted = fixture.settings();
        wanted.cmakeExecutable = stepwise_waiting_cmake(fixture.directory);
        const auto begun = fixture.begin(wanted);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        run.advance(export_wait::POLL);
        REQUIRE_FALSE(run.finished());
        CHECK(std::filesystem::is_regular_file(preset_marker(fixture)));
        fixture.place("alpha", "half");
        run.cancel();
        CONJURE_CHECK_ERROR(run.take_result(), core::error_code::CANCELLED);
        CHECK_FALSE(std::filesystem::exists(preset_marker(fixture)));
        CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
        CHECK(std::filesystem::exists(fixture.binary("alpha")) == hadBinary);
        if (hadBinary) {
            CHECK(file_text(fixture.binary("alpha")) == "complete");
        }
        fixture.check_earlier_export();
    }

    TEST_CASE("export_run - a preset that follows a killed editor starts with the good binary") {
        const addon_fixture fixture({"alpha"}, "dist");
        std::string_view expected = {};
        bool isBuilt = true;
        fixture.place("alpha", "in its place");
        write_file(fixture.last("alpha"), "aside");
        SUBCASE("a finished binary the preset leaves out keeps its place") {
            expected = "in its place";
        }
        SUBCASE("a finished binary the preset builds is the new one") {
            fixture.script(fixture.build_line("alpha", "new build"));
            expected = "new build";
        }
        SUBCASE("a finished binary keeps its place when cmake fails") {
            fixture.script(fixture.build_line("alpha", "half a file") + "exit 3\n");
            expected = "in its place";
            isBuilt = false;
        }
        SUBCASE("with sources the one aside is the good one when cmake fails") {
            fixture.write_sources("alpha");
            fixture.script(fixture.build_line("alpha", "half a file") + "exit 3\n");
            expected = "aside";
            isBuilt = false;
        }

        const core::result<export_report> ran = fixture.run(fixture.settings());

        CHECK(ran.has_value() == isBuilt);
        CHECK(fixture.calls() == PRESET_CALL);
        CHECK(file_text(fixture.binary("alpha")) == expected);
        CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
    }

    TEST_CASE("export_run - a build left aside that cannot be put back ends step 1 and stays") {
        const addon_fixture fixture({"alpha"});
        fixture.set_up("alpha", DISTRIBUTION_CACHE);
        write_file(fixture.last("alpha"), "last build");
        write_file(fixture.binary("alpha").parent_path(), "a file");

        const core::result<export_report> ran = fixture.run(fixture.settings());

        fixture.check_step_1_failed(ran, {"'alpha'", utf8(fixture.last("alpha").filename())});
        CHECK(fixture.calls().empty());
        CHECK(file_text(fixture.last("alpha")) == "last build");
        fixture.check_earlier_export();
    }

    TEST_CASE("export_run - a preset that builds one of two finished add-ons gives the other its binary back") {
        const addon_fixture fixture({"alpha", "beta"}, "dist");
        fixture.place("alpha", "alpha from the shop");
        fixture.place("beta", "beta from the shop");
        fixture.script(fixture.build_line("alpha", "new build"));

        const core::result<export_report> ran = fixture.run(fixture.settings());

        CONJURE_REQUIRE_OK(ran);
        CHECK(file_text(fixture.binary("alpha")) == "new build");
        CHECK(file_text(fixture.binary("beta")) == "beta from the shop");
        for (const std::string_view name : {"alpha", "beta"}) {
            CAPTURE(name);
            CHECK_FALSE(std::filesystem::exists(fixture.last(name)));
            CHECK_FALSE(std::filesystem::exists(preset_marker(fixture, name)));
        }
        CHECK(count_warnings(ran.value(), "add-on") == 0);
        CHECK(count_lines(fixture.logs, core::log_level::INFO, "did not build the C++ add-on 'beta'") == 1);
        CHECK(count_lines(fixture.logs, core::log_level::INFO, "did not build the C++ add-on 'alpha'") == 0);
        CONJURE_REQUIRE_OK(fixture.run(fixture.settings()));
    }

    TEST_CASE("export_run - only an add-on set up without a configuration is moved aside in its own build") {
        // Its CMakeLists.txt may choose Distribution, and nothing tells. A build that is known to make Distribution may
        // find the binary up to date, and must find it in its place then.
        const addon_fixture fixture({"alpha", "beta"});
        fixture.set_up("beta", DISTRIBUTION_CACHE);
        fixture.place("alpha", "alpha's last build");
        fixture.place("beta", "beta's last build");
        SUBCASE("with an empty entry") {
            fixture.set_up("alpha", UNNAMED_CACHE);
        }
        SUBCASE("without an entry") {
            fixture.set_up("alpha", "CMAKE_GENERATOR:INTERNAL=Ninja\n");
        }
        export_settings settings = fixture.settings();
        settings.cmakeExecutable = stepwise_waiting_cmake(fixture.directory);
        core::result<std::unique_ptr<export_run>> begun = fixture.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        run.advance(export_wait::POLL);
        REQUIRE_FALSE(run.finished());

        CHECK_FALSE(std::filesystem::exists(fixture.binary("alpha")));
        CHECK(file_text(fixture.last("alpha")) == "alpha's last build");
        CHECK(file_text(fixture.binary("beta")) == "beta's last build");
        CHECK_FALSE(std::filesystem::exists(fixture.last("beta")));

        fixture.place("alpha", "alpha's new build");
        write_file(fixture.root / "release.txt", "go");
        while (!run.finished()) {
            run.advance(export_wait::BLOCK);
        }
        CONJURE_CHECK_OK(run.take_result());
        CHECK(file_text(fixture.binary("alpha")) == "alpha's new build");
        CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
        CHECK(file_text(fixture.binary("beta")) == "beta's last build");
    }

    TEST_CASE("export_run - an add-on set up without a configuration fails without a new build") {
        const addon_fixture fixture({"alpha"});
        fixture.set_up("alpha", UNNAMED_CACHE);
        std::string_view last = "last build";
        std::string refusal = "'alpha'";
        SUBCASE("cmake ends well and the last build is back") {}
        SUBCASE("cmake ends well and there was no last build") {
            last = "";
        }
        SUBCASE("cmake fails after half a file and the last build is back") {
            fixture.script(fixture.build_line("alpha", "half a file") + "exit 3\n");
            refusal = "exited with 3";
        }
        if (!last.empty()) {
            fixture.place("alpha", last);
        }

        const core::result<export_report> ran = fixture.run(fixture.settings());

        fixture.check_step_1_failed(ran, {refusal});
        CHECK(fixture.calls() == fixture.build_call("alpha"));
        CHECK(std::filesystem::exists(fixture.binary("alpha")) != last.empty());
        CHECK(file_text(fixture.binary("alpha")) == last);
        CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
        fixture.check_earlier_export();
    }

    // What is refused before anything is written.

    TEST_CASE("export_pipeline - begin refuses a C++ add-on whose build is not set up and writes nothing") {
        const addon_fixture fixture({"alpha", "beta"});
        fixture.place("alpha", "from the shop");
        fixture.place("beta", "last build");
        fixture.write_sources("beta");
        SUBCASE("without a build folder") {}
        SUBCASE("with a folder named build that CMake did not make") {
            // A person may export a game into one of that name.
            write_file(fixture.folder("beta") / "build" / "project.json", "{}");
        }
        for (const std::filesystem::path &folder : {fixture.output, fixture.directory.path() / "new" / "out"}) {
            CAPTURE(generic_utf8(folder));
            export_settings settings = fixture.settings();
            settings.outputDirectory = folder;
            const core::result<std::unique_ptr<export_run>> begun = fixture.begin(settings);
            fixture.check_step_1_failed(begun, {"'beta'"});
            CHECK(begun.get_error().message().find("'alpha'") == std::string::npos);
        }
        CHECK_FALSE(std::filesystem::exists(fixture.directory.path() / "new"));
        CHECK_FALSE(std::filesystem::exists(fixture.root / ".conjure" / "addon_build.lock"));
        CHECK(fixture.calls().empty());
        CHECK(file_text(fixture.binary("beta")) == "last build");
        fixture.check_earlier_export();
    }

    TEST_CASE("export_pipeline - begin refuses a preset name that cmake could read as an option") {
        const addon_fixture fixture({"alpha"}, "--fresh");
        fixture.write_sources("alpha");
        fixture.place("alpha", "last build");
        fixture.check_step_1_failed(fixture.begin(fixture.settings()), {"extensions"});
        CHECK(fixture.calls().empty());
        CHECK_FALSE(std::filesystem::exists(fixture.root / ".conjure" / "addon_build.lock"));
        CHECK(file_text(fixture.binary("alpha")) == "last build");
        fixture.check_earlier_export();
    }

    TEST_CASE("addon_build_arguments - name the preset or the add-on's own build folder in any configuration") {
        // module.build of the editor and the export ask here, so both give cmake the same command line.
        const temp_directory directory("addon_arguments");
        const auto projectWith = [&directory](std::string_view preset) {
            const std::string json = std::format(R"("extensions": {{"build": "{}"}})", preset);
            return engine_test::write_project(directory.path() / "project", "arguments", {}, json);
        };
        const std::filesystem::path addon = directory.unicode() / "addon";
        SUBCASE("a preset, whatever the add-on's folder holds") {
            write_file(addon / "build" / "CMakeCache.txt", DISTRIBUTION_CACHE);
            const auto arguments = addon_build_arguments(projectWith("dist-1.2_x"), "addon", addon, "Development");
            CONJURE_REQUIRE_OK(arguments);
            CHECK(arguments.value()
              == std::vector<std::string>{"--build", "--preset", "dist-1.2_x", "--config", "Development"});
        }
        SUBCASE("a preset as the member of an object") {
            constexpr std::string_view JSON = R"("extensions": {"build": {"preset": "dist"}})";
            const project loaded = engine_test::write_project(directory.path() / "project", "arguments", {}, JSON);
            const auto arguments = addon_build_arguments(loaded, "addon", addon, "Distribution");
            CONJURE_REQUIRE_OK(arguments);
            CHECK(arguments.value()
              == std::vector<std::string>{"--build", "--preset", "dist", "--config", "Distribution"});
        }
        SUBCASE("a build folder outside ASCII") {
            write_file(addon / "build" / "CMakeCache.txt", DISTRIBUTION_CACHE);
            const auto arguments = addon_build_arguments(projectWith(""), "addon", addon, "Distribution");
            CONJURE_REQUIRE_OK(arguments);
            CHECK(arguments.value()
              == std::vector<std::string>{"--build", generic_utf8(addon / "build"), "--config", "Distribution"});
        }
        SUBCASE("neither of the two") {
            CONJURE_CHECK_ERROR(
              addon_build_arguments(projectWith(""), "addon", addon, "Distribution"),
              core::error_code::INVALID_STATE
            );
        }
        SUBCASE("a preset name with other characters than a name has") {
            write_file(addon / "build" / "CMakeCache.txt", DISTRIBUTION_CACHE);
            for (const std::string_view preset : {"--fresh", "-", "a b", "../dist", "a;b", "a&b", "%PATH%"}) {
                CAPTURE(preset);
                CONJURE_CHECK_ERROR(
                  addon_build_arguments(projectWith(preset), "addon", addon, "Distribution"),
                  core::error_code::INVALID_STATE
                );
            }
        }
    }

    // Two programs never build and copy the same add-on at once.

    TEST_CASE("export_run - other builds of the add-ons wait from begin until step 4 has copied them") {
        const addon_fixture fixture({"alpha"});
        fixture.place("alpha", "last build");
        export_settings settings = fixture.settings();
        SUBCASE("an export that builds an add-on") {
            fixture.set_up("alpha", DISTRIBUTION_CACHE);
        }
        SUBCASE("an export that copies its last build") {
            fixture.set_up("alpha", DISTRIBUTION_CACHE);
            settings.buildNativeModule = false;
        }
        SUBCASE("an export that copies a finished binary") {}
        REQUIRE(fixture.can_build());

        core::result<std::unique_ptr<export_run>> begun = fixture.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        for (const std::string_view step : {"build_game_module", "cook_assets", "publish_managed", "export_modules"}) {
            CAPTURE(step);
            REQUIRE(run.current_step() == step);
            // The first call of a step with a tool only starts it.
            while (run.current_step() == step) {
                CHECK_FALSE(fixture.can_build());
                run.advance(export_wait::BLOCK);
            }
        }
        REQUIRE(run.current_step() == "copy_runtime");
        CHECK(fixture.can_build());
        while (!run.finished()) {
            run.advance(export_wait::BLOCK);
        }
        CONJURE_CHECK_OK(run.take_result());
    }

    TEST_CASE("export_run - other builds of the add-ons go on after an export that did not finish") {
        const addon_fixture fixture({"alpha"});
        fixture.set_up("alpha", DISTRIBUTION_CACHE);
        fixture.place("alpha", "last build");
        export_settings settings = fixture.settings();
        const auto runUntil = [](export_run &run, std::string_view step) {
            while (!run.finished() && run.current_step() != step) {
                run.advance(export_wait::BLOCK);
            }
        };
        SUBCASE("cancelled in any step up to the copy") {
            for (const std::string_view step :
                 {"build_game_module", "cook_assets", "publish_managed", "export_modules"}) {
                CAPTURE(step);
                core::result<std::unique_ptr<export_run>> begun = fixture.begin(settings);
                CONJURE_REQUIRE_OK(begun);
                runUntil(*begun.value(), step);
                REQUIRE_FALSE(begun.value()->finished());
                CHECK_FALSE(fixture.can_build());
                begun.value()->cancel();
                // The host may keep the ended run for as long as it shows it.
                CHECK(fixture.can_build());
            }
        }
        SUBCASE("a failed cmake") {
            fixture.script("exit 3\n");
            core::result<std::unique_ptr<export_run>> begun = fixture.begin(settings);
            CONJURE_REQUIRE_OK(begun);
            runUntil(*begun.value(), "cook_assets");
            REQUIRE(begun.value()->finished());
            CHECK(fixture.can_build());
        }
        SUBCASE("a failed step after step 1") {
            std::string_view step = {};
            SUBCASE("the cook") {
                step = "cook_assets";
            }
            SUBCASE("the copy") {
                step = "export_modules";
            }
            core::result<std::unique_ptr<export_run>> begun = fixture.begin(settings);
            CONJURE_REQUIRE_OK(begun);
            export_run &run = *begun.value();
            runUntil(run, step);
            // Neither step goes on without a module the export began with.
            fixture.unload("alpha");
            run.advance(export_wait::BLOCK);
            REQUIRE(run.finished());
            const core::result<export_report> ended = run.take_result();
            REQUIRE_FALSE(ended.has_value());
            CHECK(ended.get_error().message().find(step) != std::string::npos);
            CHECK(fixture.can_build());
        }
        SUBCASE("a refusal once the lock is held") {
            settings.artifactsDirectory = fixture.output / "obj";
            CHECK_FALSE(fixture.begin(settings).has_value());
            CHECK(fixture.can_build());
            settings.artifactsDirectory.clear();
            settings.replaceEarlierExport = false;
            CONJURE_CHECK_ERROR(fixture.begin(settings), core::error_code::ALREADY_EXISTS);
            CHECK(fixture.can_build());
        }
        fixture.check_earlier_export();
    }

    TEST_CASE("export_pipeline - begin is refused while another build of the add-ons runs and writes nothing") {
        const addon_fixture fixture({"alpha"});
        fixture.set_up("alpha", DISTRIBUTION_CACHE);
        fixture.place("alpha", "last build");
        core::result<core::file_lock> other = lock_addon_builds(fixture.loaded());
        CONJURE_REQUIRE_OK(other);
        REQUIRE(other.value().held());
        export_settings settings = fixture.settings();
        for (const bool builds : {true, false}) {
            CAPTURE(builds);
            settings.buildNativeModule = builds;
            for (const std::filesystem::path &folder : {fixture.output, fixture.directory.path() / "new" / "out"}) {
                settings.outputDirectory = folder;
                fixture.check_step_1_failed(fixture.begin(settings), {"is being built"});
            }
        }
        CHECK_FALSE(std::filesystem::exists(fixture.directory.path() / "new"));
        CHECK(fixture.calls().empty());
        fixture.check_earlier_export();

        other.value().release();
        CONJURE_CHECK_OK(fixture.run(settings));
    }

    TEST_CASE("export_pipeline - a game without a C++ add-on neither takes the lock of the builds nor waits for it") {
        const addon_fixture fixture({});
        CONJURE_CHECK_OK(fixture.run(fixture.settings()));
        CHECK_FALSE(std::filesystem::exists(fixture.root / ".conjure" / "addon_build.lock"));
        const core::result<core::file_lock> other = lock_addon_builds(fixture.loaded());
        CONJURE_REQUIRE_OK(other);
        CONJURE_CHECK_OK(fixture.run(fixture.settings()));
    }

    // What the CMakeCache.txt of an add-on's own build folder says, and what step 1 makes of it.

    TEST_CASE("export_run - a build folder of another configuration is refused before cmake runs") {
        // Such a build ends well with its own configuration, and the old binary would ship as the new one.
        const addon_fixture fixture({"alpha"});
        fixture.place("alpha", "last build");
        const std::array<std::string_view, 8> caches = {
            "CMAKE_GENERATOR:INTERNAL=Ninja\nCMAKE_BUILD_TYPE:STRING=Development\n",
            "CMAKE_GENERATOR:INTERNAL=Ninja\r\nCMAKE_BUILD_TYPE:STRING=Development\r\n",
            "CMAKE_GENERATOR:INTERNAL=Unix Makefiles\nCMAKE_BUILD_TYPE:STRING=Release\n",
            // The list of what the entry may be is no choice, and neither is a list that this generator ignores.
            "CMAKE_BUILD_TYPE-STRINGS:INTERNAL=Development;Distribution\nCMAKE_BUILD_TYPE:STRING=Development\n",
            "CMAKE_CONFIGURATION_TYPES:STRING=Development;Distribution\nCMAKE_BUILD_TYPE:STRING=Development\n",
            "CMAKE_BUILD_TYPE:STRING=DistributionTest\n",
            "CMAKE_GENERATOR:INTERNAL=Xcode\nCMAKE_BUILD_TYPE:STRING=Distribution\n",
            "CMAKE_GENERATOR:INTERNAL=Xcode\nCMAKE_CONFIGURATION_TYPES:STRING=Debug;Release\n",
        };
        for (const std::string_view cache : caches) {
            CAPTURE(cache);
            fixture.set_up("alpha", cache);
            fixture.check_step_1_failed(fixture.run(fixture.settings()), {"no Distribution build", "'alpha'"});
            CHECK(file_text(fixture.binary("alpha")) == "last build");
            CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
        }
        CHECK(fixture.calls().empty());
        fixture.check_earlier_export();
    }

    TEST_CASE("export_run - a build folder that makes Distribution builds and may find the binary up to date") {
        const addon_fixture fixture({"alpha"});
        fixture.place("alpha", "last build");
        const std::array<std::string_view, 8> caches = {
            DISTRIBUTION_CACHE,
            "CMAKE_GENERATOR:INTERNAL=Ninja\r\nCMAKE_BUILD_TYPE:STRING=distribution\r\n",
            "CMAKE_BUILD_TYPE-STRINGS:INTERNAL=Debug;Release\nCMAKE_BUILD_TYPE:STRING=Distribution\n",
            "CMAKE_GENERATOR:INTERNAL=Xcode\nCMAKE_CONFIGURATION_TYPES:STRING=Development;Distribution\n",
            // These fail by themselves without Distribution, and their list may leave out what a CMakeLists.txt adds.
            SEVERAL_CACHE,
            "CMAKE_GENERATOR:INTERNAL=Ninja Multi-Config\nCMAKE_CONFIGURATION_TYPES:STRING=Debug;Release\n",
            "CMAKE_GENERATOR:INTERNAL=Visual Studio 17 2022\n",
            "CMAKE_GENERATOR:INTERNAL=Visual Studio 18 2026\nCMAKE_CONFIGURATION_TYPES:STRING=Debug;Release\n",
        };
        std::string calls = {};
        for (const std::string_view cache : caches) {
            CAPTURE(cache);
            fixture.set_up("alpha", cache);
            CONJURE_CHECK_OK(fixture.run_step_1(fixture.settings()));
            calls += fixture.build_call("alpha");
            CHECK(fixture.calls() == calls);
            CHECK(file_text(fixture.binary("alpha")) == "last build");
        }
    }

    TEST_CASE("export_run - a build folder that was set up for another folder is refused before cmake runs") {
        // A copied project: the build files name the first one, so cmake would build there, and the binary that came
        // along with the copy would ship.
        std::string_view preset = {};
        bool isRefused = true;
        SUBCASE("in the add-on's own build") {}
        SUBCASE("which a preset does not use") {
            preset = "dist";
            isRefused = false;
        }
        const addon_fixture fixture({"alpha", "beta"}, preset);
        fixture.set_up("alpha", DISTRIBUTION_CACHE);
        fixture.place("alpha", "alpha's last build");
        fixture.place("beta", "beta's last build");
        write_file(fixture.directory.path() / "other" / "build" / "CMakeCache.txt", DISTRIBUTION_CACHE);
        const std::array<std::string, 3> folders = {
            generic_utf8(fixture.directory.path() / "other" / "build"),
            generic_utf8(fixture.directory.path() / "moved" / "build"),    // no longer there
            "/games/caf\xE9/build",                                        // no UTF-8
        };
        for (const std::string &folder : folders) {
            for (const std::string_view cache : {DISTRIBUTION_CACHE, SEVERAL_CACHE}) {
                CAPTURE(cache);
                fixture.set_up("beta", std::format("{}CMAKE_CACHEFILE_DIR:INTERNAL={}\n", cache, folder));
                if (isRefused) {
                    fixture.check_step_1_failed(fixture.run(fixture.settings()), {"'beta'", "another folder"});
                    CHECK(fixture.calls().empty());
                } else {
                    fixture.script(fixture.build_line("alpha", "new build") + fixture.build_line("beta", "new build"));
                    CONJURE_CHECK_OK(fixture.run_step_1(fixture.settings()));
                }
            }
        }
        const bool isUntouched = file_text(fixture.binary("alpha")) == "alpha's last build"
          && file_text(fixture.binary("beta")) == "beta's last build";
        CHECK(isUntouched == isRefused);
        fixture.check_earlier_export();
    }

    TEST_CASE("export_run - a build folder is its own in every spelling of its path") {
        // One spelling leads through a link to the project's folder, which brings the letters outside ASCII: a
        // project in such a folder does not open here, since only the editor and the player ask Windows for UTF-8.
        std::filesystem::path linkName = "linked";
        SUBCASE("in ASCII") {}
        SUBCASE("outside ASCII") {
            linkName = u8"verkn\u00FCpft_\u03BB_\u65E5\u672C";
        }
        const addon_fixture fixture({"alpha"});
        fixture.place("alpha", "last build");
        const std::string folder = generic_utf8(fixture.folder("alpha") / "build");
        const std::filesystem::path link = fixture.directory.path() / linkName;
        const std::string failure = link_folder(fixture.root, link);
        REQUIRE_MESSAGE(failure.empty(), failure);
        std::vector<std::string> spellings = {
            folder,
            folder + "/",
            generic_utf8(link / "modules" / "alpha" / "build"),
            "",         // a cache without the entry
        };
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            std::string backslashes = folder;
            std::ranges::replace(backslashes, '/', '\\');
            spellings.push_back(std::move(backslashes));
            spellings.push_back(core::str::to_lower(folder));
        }
        for (const std::string &spelling : spellings) {
            CAPTURE(spelling);
            const std::string entry = std::format("CMAKE_CACHEFILE_DIR:INTERNAL={}\n", spelling);
            fixture.set_up("alpha", std::string(DISTRIBUTION_CACHE) + (spelling.empty() ? "" : entry));
            CONJURE_CHECK_OK(fixture.run_step_1(fixture.settings()));
        }
    }

    TEST_CASE("export_run - a build folder that no longer makes Distribution once cmake has run fails step 1") {
        const addon_fixture fixture({"alpha"});
        fixture.set_up("alpha", DISTRIBUTION_CACHE);
        fixture.place("alpha", "last build");
        std::vector<std::string> refusal = {"'alpha'"};
        SUBCASE("its CMakeLists.txt chose another configuration") {
            fixture.script("write modules/alpha/build/CMakeCache.txt CMAKE_BUILD_TYPE:STRING=Development\n");
            refusal.emplace_back("no Distribution build");
        }
        SUBCASE("it writes another file than module.json names") {
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(fixture.binary("alpha"), error));
            refusal.push_back(generic_utf8(fixture.binary("alpha")));
        }

        const core::result<export_report> ran = fixture.run(fixture.settings());

        CHECK(fixture.calls() == fixture.build_call("alpha"));
        fixture.check_step_1_failed(ran, refusal);
        fixture.check_earlier_export();
    }

    TEST_CASE("export_run - a CMakeCache.txt that goes after begin fails step 1 before cmake runs") {
        const addon_fixture fixture({"alpha"});
        fixture.set_up("alpha", DISTRIBUTION_CACHE);
        fixture.place("alpha", "last build");
        core::result<std::unique_ptr<export_run>> begun = fixture.begin(fixture.settings());
        CONJURE_REQUIRE_OK(begun);
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(fixture.cache("alpha"), error));
        begun.value()->advance(export_wait::BLOCK);
        REQUIRE(begun.value()->finished());
        fixture.check_step_1_failed(begun.value()->take_result(), {"CMakeCache.txt"});
        CHECK(fixture.calls().empty());
        CHECK(file_text(fixture.binary("alpha")) == "last build");
        fixture.check_earlier_export();
    }

    // What step 1 builds.

    TEST_CASE("export_pipeline - a preset builds every add-on with one command") {
        const addon_fixture fixture({"alpha", "beta"}, "dist");
        for (const std::string_view name : {"alpha", "beta"}) {
            // The build folders are not used: the preset has its own.
            fixture.set_up(name, DISTRIBUTION_CACHE);
        }
        fixture.script(fixture.build_line("alpha", "new alpha") + fixture.build_line("beta", "new beta"));

        const core::result<export_report> ran = fixture.run(fixture.settings());

        CONJURE_REQUIRE_OK(ran);
        CHECK(ran.value().nativeModuleBuilt);
        CHECK(fixture.calls() == PRESET_CALL);
        CHECK(file_text(fixture.binary("alpha")) == "new alpha");
        CHECK(file_text(fixture.binary("beta")) == "new beta");
    }

    TEST_CASE("export_pipeline - a new C++ add-on requires reopening before any build or output") {
        const addon_fixture fixture({});
        auto folder = fixture.root;
        SUBCASE("beside the project file") {}
        SUBCASE("inside a project module folder") {
            folder = fixture.folder("late");
        }
        write_file(folder / "module.json", addon_fixture::manifest("late", R"(, "binary": "late")"));
        write_file(folder / "CMakeLists.txt", "add_library(late SHARED late.cpp)\n");
        write_file(folder / "build" / "CMakeCache.txt", DISTRIBUTION_CACHE);
        auto settings = fixture.settings();
        for (const bool builds : {true, false}) {
            settings.buildNativeModule = builds;
            for (const auto &target : {fixture.output, fixture.directory.path() / "new" / "out"}) {
                settings.outputDirectory = target;
                fixture.check_step_1_failed(fixture.begin(settings), {"'late'", "Open the project again, then export"});
            }
        }
        CHECK(fixture.calls().empty());
        CHECK_FALSE(std::filesystem::exists(fixture.root / ".conjure" / "addon_build.lock"));
        CHECK_FALSE(std::filesystem::exists(fixture.directory.path() / "new"));
        fixture.check_earlier_export();
    }

    TEST_CASE("export_pipeline - without a preset step 1 builds each add-on of the project that ships in its folder") {
        const addon_fixture fixture({"alpha", "beta"});
        fixture.set_up("alpha", DISTRIBUTION_CACHE);
        fixture.place("alpha", "last build");
        // Whoever counts what does not ship refuses the export, since nobody has set its build up.
        std::string calls = fixture.build_call("alpha");
        SUBCASE("one after the other") {
            fixture.set_up("beta", DISTRIBUTION_CACHE);
            fixture.place("beta", "last build");
            calls += fixture.build_call("beta");
        }
        SUBCASE("with the one in the project's own folder first") {
            // Register it as on project open, then name its binary as the fixture does for alpha.
            write_file(fixture.root / "module.json", addon_fixture::manifest("own", ""));
            auto &manager = CONJURE_REQUIRE_NOT_NULL(fixture.app->context().modules);
            const auto own = manager.add_manifest(fixture.root / "module.json");
            CONJURE_REQUIRE_OK(own);
            CONJURE_REQUIRE_OK(manager.load(own.value()));
            write_file(fixture.root / "module.json", addon_fixture::manifest("own", R"(, "binary": "own")"));
            write_file(fixture.root / "CMakeLists.txt", "add_library(own SHARED own.cpp)\n");
            write_file(fixture.root / "build" / "CMakeCache.txt", DISTRIBUTION_CACHE);
            const modules::binary_triplet triplet = modules::host_binary_triplet(modules::build_config::DISTRIBUTION);
            const std::filesystem::path folder = modules::module_binary_directory(fixture.root, triplet);
            write_file(folder / core::dynamic_library::decorate_name("own"), "last build");
            calls = std::format("--build {} --config Distribution\n{}", generic_utf8(fixture.root / "build"), calls);
        }
        SUBCASE("without one that is not loaded") {
            fixture.write_sources("beta");
            fixture.unload("beta");
        }
        SUBCASE("without one that is only for the editor") {
            fixture.write_sources("beta");
            fixture.declare("beta", R"(, "editorOnly": true)");
        }
        SUBCASE("without one for other platforms") {
            fixture.write_sources("beta");
            fixture.declare(
              "beta",
              CONJURE_PLATFORM_WINDOWS ? R"(, "platforms": ["linux"])" : R"(, "platforms": ["windows"])"
            );
        }
        SUBCASE("without a plugin of the engine") {
            fixture.set_up("beta", DISTRIBUTION_CACHE);
            fixture.place("beta", "last build");
            calls += fixture.build_call("beta");
            // A folder outside the project, as the engine's own plugins are.
            const std::filesystem::path plugin = fixture.directory.path() / "engine" / "plugins" / "shared";
            write_file(plugin / "module.json", addon_fixture::manifest("shared", ""));
            modules::module_manager &manager = CONJURE_REQUIRE_NOT_NULL(fixture.app->context().modules);
            const core::result<modules::module_id> added = manager.add_manifest(plugin / "module.json");
            CONJURE_REQUIRE_OK(added);
            CONJURE_REQUIRE_OK(manager.load(added.value()));
            write_file(plugin / "module.json", addon_fixture::manifest("shared", R"(, "binary": "shared")"));
            write_file(plugin / "CMakeLists.txt", "add_library(shared SHARED shared.cpp)\n");
        }

        const core::result<export_report> ran = fixture.run(fixture.settings());

        CONJURE_CHECK_OK(ran);
        CHECK(fixture.calls() == calls);
    }

    TEST_CASE("export_pipeline - an export that builds no add-on runs no cmake and warns of each one with sources") {
        const addon_fixture fixture({"alpha", "beta", "gamma"});
        // Nobody has set up the build of alpha: this export does not need it.
        fixture.write_sources("alpha");
        fixture.set_up("beta", "CMAKE_BUILD_TYPE:STRING=Development\n");
        for (const std::string_view name : {"alpha", "beta", "gamma"}) {
            fixture.place(name, "last build");
        }
        export_settings settings = fixture.settings();
        settings.buildNativeModule = false;

        const core::result<export_report> ran = fixture.run(settings);

        CONJURE_REQUIRE_OK(ran);
        CHECK(fixture.calls().empty());
        CHECK_FALSE(ran.value().nativeModuleBuilt);
        CHECK(count_warnings(ran.value(), "did not build the C++ add-on 'alpha'") == 1);
        CHECK(count_warnings(ran.value(), "did not build the C++ add-on 'beta'") == 1);
        CHECK(count_warnings(ran.value(), "'gamma'") == 0);
        CHECK(count_lines(fixture.logs, core::log_level::INFO, "The C++ add-on 'gamma' has no CMake build") == 1);
        CHECK(count_lines(fixture.logs, core::log_level::INFO, "has no CMake build") == 1);
    }

    TEST_CASE("export_pipeline - steps_with_work has step 1 for an add-on with sources and not for a finished one") {
        // The window of the export shows a row for each of them.
        const auto builds = [](const addon_fixture &fixture, bool buildsModule) {
            const auto steps =
              export_pipeline::steps_with_work(fixture.loaded(), fixture.app->context().modules, buildsModule);
            REQUIRE_FALSE(steps.empty());
            return steps.front() == export_pipeline::STEP_NAMES[0];
        };
        SUBCASE("without a preset") {
            const addon_fixture fixture({"alpha"});
            CHECK_FALSE(builds(fixture, true));
            // Not set up: the export is refused because of this step, so the step is there.
            fixture.write_sources("alpha");
            CHECK(builds(fixture, true));
            CHECK_FALSE(builds(fixture, false));
            fixture.set_up("alpha", DISTRIBUTION_CACHE);
            CHECK(builds(fixture, true));
            CHECK_FALSE(builds(fixture, false));
        }
        SUBCASE("with a preset, which may build the finished one") {
            const addon_fixture fixture({"alpha"}, "dist");
            CHECK(builds(fixture, true));
            CHECK_FALSE(builds(fixture, false));
        }
    }

    // What the export says when cmake fails, and what of cmake's output goes to the log.

    TEST_CASE("export_pipeline - a cmake that fails has a plain cause in the error and its own lines in the log") {
        struct failed_build {
            std::string_view printed = {};
            std::vector<std::string> causes = {};
        };
        std::string_view preset = {};
        std::string script = "print printed.txt\nexit 2\n";
        std::vector<failed_build> builds = {};
        const std::vector<std::string> badPreset = {"CMakePresets.json", "'dist'"};
        SUBCASE("a preset that cmake cannot use") {
            preset = "dist";
            builds = {
                {"CMake Error: No such build preset in C:/game: \"dist\"", badPreset},
                {"CMake Error: Could not read presets from C:/game: File not found", badPreset},
            };
        }
        SUBCASE("a preset without the Distribution configuration") {
            preset = "dist";
            builds = {{"ninja: error: loading 'build-Distribution.ninja': no such file", {"'alpha', 'beta'"}}};
        }
        SUBCASE("an add-on without the Distribution configuration in its own folder") {
            // Only that one is named: the other one was built.
            script = "when modules/beta/build print printed.txt\nwhen modules/beta/build exit 1\n";
            builds = {
                {"ninja: error: loading 'build-Distribution.ninja': no such file", {"Distribution build", " 'beta'"}},
                {"MSBUILD : error MSB8013: no such configuration", {"Distribution build", " 'beta'"}},
            };
        }
        SUBCASE("a build folder that cmake does not know") {
            builds = {
                {"Error: C:/game/modules/alpha/build is not a directory", {"not set up on this computer"}},
                {"Error: not a CMake build directory (missing CMakeCache.txt)", {"not set up on this computer"}},
            };
        }
        SUBCASE("a compiler error") {
            // A verbose build prints the name of Ninja's file, and an add-on may print anything.
            builds = {
                {
                  "ninja -f build-Distribution.ninja\nalpha.cpp(3): error C2065: 'speed': undeclared identifier",
                  {"exited with 2", "error C2065: 'speed': undeclared identifier"}
                },
                {"alpha.cpp:7: error: Error: is not a directory", {"exited with 2", "alpha.cpp:7: error"}},
            };
        }
        addon_fixture fixture({"alpha", "beta"}, preset);
        for (const std::string_view name : {"alpha", "beta"}) {
            fixture.set_up(name, SEVERAL_CACHE);
            fixture.place(name, "last build");
        }
        fixture.script(script);
        for (const failed_build &build : builds) {
            CAPTURE(build.printed);
            write_file(fixture.root / "printed.txt", std::format("{}\n", build.printed));
            fixture.logs.clear();
            const core::result<export_report> ran = fixture.run(fixture.settings());
            fixture.check_step_1_failed(ran, build.causes);
            if (script.starts_with("when")) {
                CHECK(ran.get_error().message().find("'alpha'") == std::string::npos);
            }
            for (const std::string_view line : core::str::split_lines(build.printed)) {
                CHECK(count_lines(fixture.logs, core::log_level::INFO, line) == 1);
            }
            CHECK(file_text(fixture.binary("beta")) == "last build");
        }
        fixture.check_earlier_export();
    }

    TEST_CASE("export_pipeline - a compiler without its headers is blamed on the missing build tools") {
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.script("print printed.txt\nexit 2\n");
        const auto blamesTools = [&fixture](std::string_view printed, bool hasInclude) {
            CAPTURE(printed);
            const include_variable include(hasInclude);
            write_file(fixture.root / "printed.txt", std::format("{}\n", printed));
            const core::result<export_report> ran = fixture.run(fixture.settings());
            CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
            REQUIRE_FALSE(ran.has_value());
            const std::string message = ran.get_error().message();
            const bool isOwn = message.find("exited with 2") != std::string::npos;
            const bool isTools = message.find("Visual Studio build tools") != std::string::npos;
            CHECK(isOwn != isTools);
            return isTools;
        };
        constexpr std::string_view NO_HEADER = "alpha.cpp(1): fatal error C1083: Cannot open include file: 'string'";
        SUBCASE("each sign of it") {
            const std::array<std::string_view, 5> signs = {
                NO_HEADER,
                "LINK : fatal error LNK1104: cannot open file 'kernel32.lib'",
                "LINK : fatal error LNK1158: cannot run 'rc.exe'",
                "LINK : fatal error LNK1181: cannot open input file 'user32.lib'",
                "RC Pass 1: command \"rc /fo\" failed",
            };
            for (const std::string_view sign : signs) {
                CHECK(blamesTools(sign, false));
            }
        }
        SUBCASE("not when the headers are set up") {
            CHECK_FALSE(blamesTools(NO_HEADER, true));
        }
        SUBCASE("not from Visual Studio which sets them up itself") {
            CHECK_FALSE(blamesTools(std::format("{} [C:/game/build/alpha.vcxproj]", NO_HEADER), false));
        }
        SUBCASE("not for an ordinary error") {
            CHECK_FALSE(blamesTools("alpha.cpp(3): error C2065: 'speed': undeclared identifier", false));
        }
    }

    TEST_CASE("export_pipeline - a computer without CMake is told so and keeps the last build") {
        const addon_fixture fixture({"alpha"}, "dist");
        fixture.write_sources("alpha");
        fixture.place("alpha", "last build");
        export_settings settings = fixture.settings();
        settings.cmakeExecutable = "no_such_tool_xyz";
        const core::result<export_report> ran = fixture.run(settings);
        fixture.check_step_1_failed(ran, {"CMake could not be started"});
        CHECK(ran.get_error().message().find("no_such_tool_xyz") == std::string::npos);
        CHECK(file_text(fixture.binary("alpha")) == "last build");
        CHECK_FALSE(std::filesystem::exists(fixture.last("alpha")));
        fixture.check_earlier_export();
    }

    TEST_CASE("export_run - each line of a tool is in the log or with the host when the log level hides it") {
        // The editor keeps a log file of an export. The host gets what the level hides, so each line is there once.
        addon_fixture fixture({"alpha"}, "dist");
        const std::array<std::string_view, 3> lines = {"the first line", "the second line", "a last one, no break"};
        write_file(fixture.root / "printed.txt", std::format("{}\n\n  {}  \n{}", lines[0], lines[1], lines[2]));
        fixture.script("print printed.txt\n");
        for (const core::log_level level : {core::log_level::INFO, core::log_level::WARN, core::log_level::ERR}) {
            for (const export_wait wait : {export_wait::POLL, export_wait::BLOCK}) {
                CAPTURE(static_cast<u32>(level));
                CAPTURE(wait == export_wait::POLL);
                std::vector<std::string> hidden = {};
                export_settings settings = fixture.settings();
                settings.hiddenLine = [&hidden](core::log_level lineLevel, std::string_view line) {
                    CHECK(lineLevel == core::log_level::INFO);
                    hidden.emplace_back(line);
                };
                fixture.logs.clear();
                core::log::set_global_level(level);
                core::result<std::unique_ptr<export_run>> begun = fixture.begin(settings);
                CONJURE_REQUIRE_OK(begun);
                while (begun.value()->current_step() == "build_game_module") {
                    begun.value()->advance(wait);
                }
                REQUIRE_FALSE(begun.value()->finished());
                begun.value()->cancel();

                const bool isLogged = level == core::log_level::INFO;
                for (const std::string_view line : lines) {
                    CAPTURE(line);
                    CHECK(count_lines(fixture.logs, core::log_level::INFO, line) == (isLogged ? usize{1} : usize{0}));
                    CHECK(std::ranges::count(hidden, std::string(line)) == (isLogged ? 0 : 1));
                }
                CHECK(std::ranges::count(hidden, std::string()) == 0);
            }
        }
    }

    TEST_CASE("export_pipeline - a line of a tool that is no UTF-8 has question marks in the log and in the error") {
        // Microsoft's tools write in the code page of the system. The log file, the window and the answer to an agent
        // are UTF-8, and one bad byte would make the whole answer unreadable.
        const addon_fixture fixture({"alpha"}, "dist");
        write_file(
          fixture.root / "printed.txt",
          "caf\xE9 \x81.cpp(1): error C2065\nna\xC3\xAFve.cpp(2): error C2065\n"
        );
        fixture.script("print printed.txt\nexit 2\n");

        const core::result<export_report> ran = fixture.run(fixture.settings());

        fixture.check_step_1_failed(ran, {"caf? ?.cpp(1): error C2065", "na\xC3\xAFve.cpp(2): error C2065"});
        CHECK(core::str::is_valid_utf8(ran.get_error().message()));
        CHECK(count_lines(fixture.logs, core::log_level::INFO, "caf? ?.cpp(1): error C2065") == 1);
        CHECK(count_lines(fixture.logs, core::log_level::INFO, "na\xC3\xAFve.cpp(2): error C2065") == 1);
    }

    // The warnings of a report, each with the step it belongs to.

    TEST_CASE("export_report - each warning has the step it came up in and is told once") {
        const addon_fixture fixture(
          {"alpha", "unused"}, {}, R"("assets": {"always_include": ["assets://absent.bytes"]})"
        );
        fixture.set_up("alpha", DISTRIBUTION_CACHE);
        fixture.place("alpha", "last build");
        fixture.unload("unused");
        CONJURE_REQUIRE_OK(fixture.directory.write_text("plain/cooked/content.cpak", "theirs"));
        std::vector<std::string> hidden = {};
        export_settings settings = fixture.settings();
        settings.outputDirectory = fixture.directory.path() / "plain";
        settings.buildNativeModule = false;
        settings.copyRuntime = true;
        settings.hiddenLine = [&hidden](core::log_level level, std::string_view line) {
            if (level == core::log_level::WARN) {
                hidden.emplace_back(line);
            }
        };
        bool isHidden = false;
        SUBCASE("in the log") {}
        SUBCASE("with the host when the log level hides warnings") {
            isHidden = true;
            core::log::set_global_level(core::log_level::ERR);
        }

        const core::result<export_report> ran = fixture.run(settings);

        CONJURE_REQUIRE_OK(ran);
        const export_report &report = ran.value();
        REQUIRE(report.warningSteps.size() == report.warnings.size());
        struct named_warning {
            std::string_view text = {};
            std::string_view step = {};
        };
        const std::array<named_warning, 5> expected = {{
            {"module 'unused' is not loaded", ""},      // found before the first step
            {"always_include 'assets://absent.bytes'", "cook_assets"},
            {"did not build the C++ add-on 'alpha'", "export_modules"},
            {"no distribution directory given", "copy_runtime"},
            {"were replaced: cooked/content.cpak", "write_project"},
        }};
        for (const named_warning &named : expected) {
            CAPTURE(named.text);
            const auto holds = [&named](const std::string &warning) {
                return warning.find(named.text) != std::string::npos;
            };
            REQUIRE(count_warnings(report, named.text) == 1);
            const auto found = std::ranges::find_if(report.warnings, holds);
            CHECK(report.warningSteps[static_cast<usize>(found - report.warnings.begin())] == named.step);
            CHECK(count_lines(fixture.logs, core::log_level::WARN, named.text) == (isHidden ? usize{0} : usize{1}));
            CHECK(std::ranges::count_if(hidden, holds) == (isHidden ? 1 : 0));
        }
    }

    TEST_CASE("export_report - the warning about a game kept despite its startup check belongs to that check") {
        const addon_fixture fixture({});
        write_distribution(fixture.directory);
        const std::shared_ptr<export_review> review = std::make_shared<export_review>();
        export_settings settings = fixture.settings();
        settings.distributionDirectory = fixture.directory.path() / "dist";
        settings.copyRuntime = true;
        settings.checkStartup = true;
        settings.review = review;
        core::result<std::unique_ptr<export_run>> begun = fixture.begin(settings);
        CONJURE_REQUIRE_OK(begun);
        export_run &run = *begun.value();
        // The stand-in player is an empty file, which no system starts.
        while (!run.finished() && !review->failure.has_value()) {
            run.advance(export_wait::POLL);
        }
        REQUIRE(review->failure.has_value());
        review->keep = true;
        while (!run.finished()) {
            run.advance(export_wait::POLL);
        }

        const core::result<export_report> ended = run.take_result();

        CONJURE_REQUIRE_OK(ended);
        const export_report &report = ended.value();
        REQUIRE(report.warningSteps.size() == report.warnings.size());
        REQUIRE(count_warnings(report, "Kept despite the failed startup check") == 1);
        const auto kept = std::ranges::find_if(report.warnings, [](const std::string &warning) {
            return warning.starts_with("Kept despite");
        });
        REQUIRE(kept != report.warnings.end());
        CHECK(report.warningSteps[static_cast<usize>(kept - report.warnings.begin())] == "check_startup");
        CHECK(count_lines(fixture.logs, core::log_level::WARN, "Kept despite the failed startup check") == 1);
    }

    TEST_CASE("export_pipeline - an export that fails has told its warnings once") {
        // Its report goes no further, and what it warns of may be why it failed.
        addon_fixture fixture({}, {}, R"("assets": {"always_include": ["assets://absent.bytes"]})");
        fixture.logs.allow_errors();    // the import of the broken scene
        write_file(fixture.root / "assets" / "scenes" / "broken.scene.json", "no JSON");

        const core::result<export_report> ran = fixture.run(fixture.settings());

        CONJURE_CHECK_ERROR(ran, engine_error::EXPORT_FAILED);
        REQUIRE_FALSE(ran.has_value());
        CHECK(ran.get_error().message().find("cook_assets") != std::string::npos);
        CHECK(count_lines(fixture.logs, core::log_level::WARN, "always_include 'assets://absent.bytes'") == 1);
        fixture.check_earlier_export();
    }
}

namespace {

    [[nodiscard]] core::uuid nested_part(u64 number) {
        return core::uuid(0x1D00000000000000ull, number);
    }

    [[nodiscard]] scene::file_entity nested_entity(
      u64 number,
      std::string_view name,
      std::initializer_list<u64> parent
    ) {
        scene::file_entity entity = {};
        entity.guid = nested_part(number);
        for (const u64 above : parent) {
            entity.place.parent.ids.push_back(nested_part(above));
        }
        auto components =
          core::json::document::parse(std::format(R"({{"conjure.scene.name":{{"value":"{}"}}}})", name));
        CONJURE_REQUIRE_OK(components);
        entity.components = std::move(components).value();
        return entity;
    }

    [[nodiscard]] scene::file_instance nested_copy(
      u64 number,
      const assets::asset_id &prefab,
      std::string_view name,
      std::initializer_list<u64> parent,
      u32 order
    ) {
        scene::file_instance instance = {};
        instance.guid = nested_part(number);
        instance.prefab = prefab;
        instance.name = std::string(name);
        for (const u64 above : parent) {
            instance.place.parent.ids.push_back(nested_part(above));
        }
        instance.place.order = order;
        return instance;
    }

    void write_nested_file(
      const temp_directory &directory,
      std::string_view path,
      const assets::asset_id &id,
      const scene::prefab_file &file
    ) {
        const core::result<std::string> text = scene::write_prefab_file(file);
        CONJURE_REQUIRE_OK(text);
        const bool isScene = file.kind == scene::prefab_file_kind::SCENE;
        write_script_asset(
          directory,
          path,
          isScene ? "conjure.scene.scene_importer" : "conjure.scene.prefab_importer",
          id.to_string(),
          text.value()
        );
    }

    /// <summary>
    /// The names of 'from' and of everything below it, as "name(child, child)", with "@" after a part that belongs
    /// to a copy of a prefab.
    /// </summary>
    [[nodiscard]] std::string nested_listing(const scene::scene &level, ecs::entity from) {
        const scene::name *label = level.world().get<scene::name>(from);
        std::string text = label != nullptr ? std::string(label->value.view()) : std::string("?");
        if (!scene::prefab::link_owner(level, from).is_null()) {
            text += "@";
        }
        std::string below = {};
        for (const ecs::entity child : level.tree().children_of(from)) {
            below += (below.empty() ? "" : ", ") + nested_listing(level, child);
        }
        return below.empty() ? text : text + "(" + below + ")";
    }
}

TEST_SUITE("engine/export") {

    TEST_CASE("export_pipeline - a version 2 scene comes up from the pack with every part of the prefabs it holds") {
        // In the exported game nothing but the pack says which prefabs a scene holds. A pack that kept the files and
        // lost that list would bring every copy up as an empty placeholder.
        log_capture logs = {};
        const temp_directory directory("engine_export_nested_pack");
        const assets::asset_id wheelId = core::uuid(0xA55E700000000000ull, 1);
        const assets::asset_id carId = core::uuid(0xA55E700000000000ull, 2);
        const assets::asset_id sceneId = core::uuid(0xA55E700000000000ull, 7);
        scene::prefab_file wheel = {};
        wheel.name = "wheel";
        wheel.entities.push_back(nested_entity(1, "wheel", {}));
        wheel.entities.push_back(nested_entity(2, "rim", {1}));
        scene::prefab_file car = {};
        car.name = "car";
        car.entities.push_back(nested_entity(10, "car", {}));
        car.instances.push_back(nested_copy(11, wheelId, "front", {10}, 0));
        scene::prefab_file start = {};
        start.kind = scene::prefab_file_kind::SCENE;
        start.name = "start";
        start.entities.push_back(nested_entity(30, "box", {}));
        start.instances.push_back(nested_copy(20, carId, "car", {}, 1024));
        start.instances.push_back(nested_copy(50, wheelId, "spare", {}, 2048));
        write_nested_file(directory, "prefabs/wheel.prefab.json", wheelId, wheel);
        write_nested_file(directory, "prefabs/car.prefab.json", carId, car);
        write_nested_file(directory, "scenes/start.scene.json", sceneId, start);
        const project loaded =
          engine_test::write_project(directory.path() / "project", "nested_pack", "scenes/start.scene.json");
        CONJURE_REQUIRE_OK(export_content(loaded, directory.path() / "out"));
        CHECK(
          exported_project_assets(directory) ==
          "prefabs/car.prefab.json, prefabs/wheel.prefab.json, scenes/start.scene.json"
        );

        // The exported folder alone: no database, no source files.
        core::result<project> exported = project::load(directory.path() / "out");
        CONJURE_REQUIRE_OK(exported);
        application cooked(project_desc(std::move(exported).value(), 1));
        CONJURE_REQUIRE_OK(cooked.initialise());
        REQUIRE(cooked.context().assetDatabase == nullptr);
        const scene::scene &level = cooked.context().scenes->active();
        std::string listing = {};
        for (const scene::root_entry &root : level.roots()) {
            listing += (listing.empty() ? "" : ", ") + nested_listing(level, root.entity);
        }
        CHECK(listing == "box, car@(front@(rim@)), spare@(rim@)");
        CHECK(logs.count(core::log_level::WARN) == 0);
        cooked.shutdown();
    }
}
