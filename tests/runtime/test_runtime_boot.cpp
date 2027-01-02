#include "conjure/testing/doctest.h"

#include "runtime_platform.h"
#include "runtime_test_support.h"
#include "startup_report.h"

#include "conjure/testing/folder_link.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_assets.h"
#include "conjure/testing/test_environment.h"

#include "conjure/core/dynamic_library.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/command_line.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_version.h"
#include "conjure/engine/exit_code.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The boot cases of 08_testing.md 5.2 (runtime row): an exported folder boots headless for 60 frames with exit
// 0, both with the build's runtime and with the copy the export placed into the folder (also without --project:
// the project.json next to the executable, the double-click launch), a development project boots directly, the
// flags reach the engine configuration, a path outside the active code page survives, and --help exits 0 with
// the whole option list on a piped standard output. One [window] case (CONJURE_TEST_WINDOW=1, never in CI) runs
// the runtime on a real window and a real graphics device. The --scripting cases (06 D12): a scripted project
// boots headless without a script runtime, --headless --scripting starts one, and the [dotnet] cases load the CLR.
// They exist only in builds that can run them (the scripting module and the managed SDK), so a build
// without them has no entry that could only report itself as skipped.
// One case holds a Windows Distribution build to the Visual C++ runtime DLLs it ships (06 3.6 step 5), and one
// holds every build to the licence notices it writes next to the runtime and an export ships (06 D15). The runtime
// components (19 12.1.15): a run from sources loads every one beside the runtime and reports a missing one, a game
// with a DYNAMIC font ships conjure_freetype with its notices and its own runtime loads it, and a cooked game whose
// listed component does not load stops, naming the file. The game UI fixture tests/assets/projects/ui_hud, exported,
// boots headless with its HUD and loads FreeType for its DYNAMIC default font.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;
using namespace runtime_test;

namespace {

    [[nodiscard]] std::string game_program(std::string_view name) {
        return std::string(name) + (CONJURE_PLATFORM_WINDOWS ? ".exe" : "");
    }

    /// <summary>
    /// Writes the tiny project with a DYNAMIC font family (assets://fonts/title.font.json over the engine font's
    /// regular face, with the engine font's licence) and exports it into 'outputDir' with the family cooked and the
    /// build's runtime copied.
    /// </summary>
    void export_dynamic_font_project(
      const std::filesystem::path &projectDir,
      const std::filesystem::path &outputDir,
      const test_game &game
    ) {
        write_tiny_project(projectDir, game.name());
        write_file(
          projectDir / "assets" / "fonts" / "title.font.json",
          R"({"format": "conjure.font", "version": 1, "faces": {"regular": "title.ttf"}, )"
          R"("licence": {"type": "OFL-1.1", "file": "OFL.txt"}, "render": {"mode": "DYNAMIC"}})"
        );
        const std::filesystem::path inter = runtime_bin_dir() / "engine" / "fonts" / "inter";
        const std::filesystem::path fonts = projectDir / "assets" / "fonts";
        std::error_code copyError = {};
        std::filesystem::copy_file(inter / "Inter-Regular.ttf", fonts / "title.ttf", copyError);
        REQUIRE_FALSE(copyError);
        std::filesystem::copy_file(inter / "LICENSE.txt", fonts / "OFL.txt", copyError);
        REQUIRE_FALSE(copyError);

        core::result<project> loaded = project::load(projectDir);
        CONJURE_REQUIRE_OK(loaded);
        application_desc desc = {};
        desc.config = engine_config::headless_defaults();
        desc.config.jobs.workerCount = 0;
        desc.config.logLevel = core::log_level::WARN;
        desc.config.modules.enginePlugins = false;
        desc.config.projectPath = loaded.value().root_directory();
        loaded.value().apply_to(desc.config);
        desc.project = std::move(loaded).value();
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = true;
        settings.copyShaders = false;
        settings.distributionDirectory = runtime_bin_dir();
        settings.alwaysInclude = {"assets://data/notes.bytes", "assets://fonts/title.font.json"};
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();
        CONJURE_REQUIRE_OK(ran);
    }

    /// <summary>
    /// Copies the game UI fixture tests/assets/projects/ui_hud into 'projectDir' and exports it into 'outputDir' with
    /// the build's runtime and components copied (no managed code: the boot runs no script).
    /// </summary>
    void export_ui_hud_project(
      const std::filesystem::path &projectDir,
      const std::filesystem::path &outputDir,
      const test_game &game
    ) {
        std::error_code copyError = {};
        std::filesystem::copy(
          repo_asset("projects/ui_hud"), projectDir, std::filesystem::copy_options::recursive, copyError
        );
        REQUIRE_FALSE(copyError);
        core::result<project> loaded = project::load(projectDir);
        CONJURE_REQUIRE_OK(loaded);
        loaded.value().description().name = game.name();
        application_desc desc = {};
        desc.config = engine_config::headless_defaults();
        desc.config.jobs.workerCount = 0;
        desc.config.logLevel = core::log_level::WARN;
        desc.config.modules.enginePlugins = false;
        desc.config.projectPath = loaded.value().root_directory();
        loaded.value().apply_to(desc.config);
        desc.project = std::move(loaded).value();
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_pipeline pipeline(app.context());
        export_settings settings = {};
        settings.outputDirectory = outputDir;
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyRuntime = true;
        settings.copyShaders = false;
        settings.distributionDirectory = runtime_bin_dir();
        const core::result<export_report> ran = pipeline.run(settings);
        app.shutdown();
        CONJURE_REQUIRE_OK(ran);
    }
}

TEST_SUITE("runtime/runtime_boot") {

    TEST_CASE("player_log_file - the full game name separates logs with an identical safe filename") {
        temp_directory directory("runtime_player_log");
        const auto state = directory.path() / "Conjure";
        const auto first = runtime::player_log_file(state, "A?B");
        const auto second = runtime::player_log_file(state, "A/B");
        REQUIRE(std::filesystem::is_regular_file(first));
        REQUIRE(std::filesystem::is_regular_file(second));
        const auto key = std::format("A B-{:016x}", core::hash::fnv1a64("A?B"));
        CHECK(first == state / "games" / key / "conjure_runtime.log");
        CHECK(first == runtime::player_log_file(state, "A?B"));
        CHECK(first != second);
        CHECK(runtime::player_log_file({}, "No Home").empty());
        CHECK(runtime::player_log_file("relative", "No Home").empty());
    }

    TEST_CASE("player_log_file - a redirected home or AppData keeps a writable game log") {
        temp_directory directory("runtime_redirected_log");
        const auto target = directory.path() / "other";
        const auto home = directory.path() / "home";
        REQUIRE(std::filesystem::create_directory(target));
        const auto error = link_folder(target, home);
        REQUIRE_MESSAGE(error.empty(), error);
        const auto key = std::format("Example-{:016x}", core::hash::fnv1a64("Example"));
        for (const auto *relative : {"Conjure", ".local/state/conjure", "Library/Application Support/Conjure"}) {
            CAPTURE(relative);
            const auto file = runtime::player_log_file(home / relative, "Example");
            REQUIRE_FALSE(file.empty());
            {
                std::ofstream stream(file, std::ios::app | std::ios::binary);
                REQUIRE(stream.is_open());
                stream << "game started";
            }
            CHECK(read_text_file(target / relative / "games" / key / "conjure_runtime.log") == "game started");
        }
    }

    TEST_CASE("player_log_file - links and occupied names never redirect the default log") {
        temp_directory directory("runtime_unsafe_log");
        const auto state = directory.path() / "Conjure";
        const auto leaf = std::format("Example-{:016x}", core::hash::fnv1a64("Example"));
        const auto target = directory.path() / "target";
        CONJURE_REQUIRE_OK(directory.write_text("target/keep", "unchanged"));
        SUBCASE("the Conjure directory is a link") {
            const auto error = link_folder(target, state);
            REQUIRE_MESSAGE(error.empty(), error);
        }
        SUBCASE("the games directory is a link") {
            REQUIRE(std::filesystem::create_directory(state));
            const auto error = link_folder(target, state / "games");
            REQUIRE_MESSAGE(error.empty(), error);
        }
        SUBCASE("a file blocks the state folder") {
            CONJURE_REQUIRE_OK(directory.write_text("Conjure", "mine"));
        }
        SUBCASE("the game's own folder is a link") {
            REQUIRE(std::filesystem::create_directories(state / "games"));
            const auto error = link_folder(target, state / "games" / leaf);
            REQUIRE_MESSAGE(error.empty(), error);
        }
        SUBCASE("the log itself is a link") {
            const auto parent = state / "games" / leaf;
            REQUIRE(std::filesystem::create_directories(parent));
            const auto error = link_folder(target, parent / "conjure_runtime.log");
            REQUIRE_MESSAGE(error.empty(), error);
        }
        CHECK(runtime::player_log_file(state, "Example").empty());
        CHECK_FALSE(std::filesystem::exists(target / "games"));
        CHECK_FALSE(std::filesystem::exists(target / leaf));
        CHECK_FALSE(std::filesystem::exists(target / "conjure_runtime.log"));
        CHECK(read_text_file(target / "keep") == "unchanged");
    }

    TEST_CASE("conjure_runtime - an exported game honours an explicit log file") {
        log_capture logs = {};
        temp_directory directory("runtime_player_explicit_log");
        const test_game game = {};
        const auto projectDir = directory.path() / "project";
        const auto outputDir = directory.path() / "out";
        const auto log = directory.path() / "other" / "player.log";
        write_tiny_project(projectDir, game.name());
        export_tiny_project(projectDir, outputDir, true);
        const auto result = run_runtime(
          {"--headless", "--frames", "5", "--log-file", path_argument(log)},
          outputDir / game_program(game.name())
        );
        REQUIRE(result.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(read_text_file(log), "shutting down after 5 frame(s)"));
        CHECK_FALSE(std::filesystem::exists(outputDir / "conjure_runtime.log"));
    }

#if CONJURE_DISTRIBUTION
    TEST_CASE("conjure_runtime - a source project keeps its local Distribution log") {
        log_capture logs = {};
        temp_directory directory("runtime_source_log");
        const auto projectDir = directory.path() / "project";
        write_tiny_project(projectDir);
        const auto result = run_runtime({"--project", path_argument(projectDir), "--headless", "--frames", "5"});
        REQUIRE(result.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(read_text_file(projectDir / "conjure_runtime.log"), "shutting down after 5 frame(s)"));
    }

    TEST_CASE("conjure_runtime - an early failure names the player program in the user log folder") {
        log_capture logs = {};
        temp_directory directory("runtime_early_log");
        const test_game game = {};
        const auto projectDir = directory.path() / "project";
        const auto output = directory.path() / "out";
        write_tiny_project(projectDir, game.name());
        export_tiny_project(projectDir, output, true);
        const test_game early("Early Failure");
        const auto renamed = output / game_program(early.name());
        std::filesystem::rename(output / game_program(game.name()), renamed);
        const auto result = run_runtime({"--unknown-option-for-this-log"}, renamed);
        REQUIRE(result.exitCode == static_cast<i32>(exit_code::BAD_ARGUMENTS));
        const auto key = std::format("{}-{:016x}", early.name(), core::hash::fnv1a64(early.name()));
        const auto log = runtime::player_state_directory() / "games" / key / "conjure_runtime.log";
        CHECK(contains(read_text_file(log), "--unknown-option-for-this-log"));
        CHECK_FALSE(std::filesystem::exists(output / "conjure_runtime.log"));
    }
#endif

    TEST_CASE("export_pipeline - checks the named game before publishing or cancelling the staged export") {
        log_capture logs = {};
        temp_directory directory("runtime_staged_check");
        const test_game game = {};
        const auto source = directory.path() / "source";
        const auto output = directory.path() / "out";
        write_tiny_project(source, game.name());
        auto loaded = project::load(source);
        CONJURE_REQUIRE_OK(loaded);
        loaded->description().scripting.enabled = false;
        bool cancel = false;
        bool scene = true;
        SUBCASE("scene loaded") {}
        SUBCASE("no startup scene configured") {
            scene = false;
            loaded->description().startupScene.clear();
        }
        SUBCASE("cancel after starting the check") {
            cancel = true;
        }
        application_desc desc = {};
        desc.config = engine_config::headless_defaults();
        desc.config.jobs.workerCount = 0;
        desc.config.modules.enginePlugins = false;
        desc.config.projectPath = loaded->root_directory();
        loaded->apply_to(desc.config);
        desc.project = std::move(loaded).value();
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        export_settings settings = {};
        settings.outputDirectory = output;
        settings.buildNativeModule = false;
        settings.publishManaged = false;
        settings.copyShaders = false;
        settings.checkStartup = true;
        settings.alwaysInclude = {"assets://data/notes.bytes"};
        settings.distributionDirectory = runtime_bin_dir();
        export_pipeline pipeline(app.context());
        auto run = pipeline.begin(settings, {});
        CONJURE_REQUIRE_OK(run);
        while (!(*run)->finished() && (*run)->current_step() != "check_startup") {
            (*run)->advance(export_wait::POLL);
        }
        REQUIRE((*run)->current_step() == "check_startup");
        CHECK_FALSE(std::filesystem::exists(output / "project.json"));
        if (cancel) {
            (*run)->cancel();
            CONJURE_CHECK_ERROR((*run)->take_result(), core::error_code::CANCELLED);
            CHECK((*run)->startup_check().status == "cancelled");
            CHECK_FALSE(std::filesystem::exists(output / "project.json"));
        } else {
            (*run)->advance(export_wait::BLOCK);
            const auto result = (*run)->take_result();
            CONJURE_REQUIRE_OK(result);
            const auto &check = result->startupCheck;
            CHECK(check.status == "passed");
            CHECK(check.frames == 60);
            CHECK(check.scene == (scene ? "loaded" : "none"));
            CHECK(check.scripts == "disabled");
            CHECK(check.exitCode == 0);
            CHECK(std::filesystem::is_regular_file(output / game_program(game.name())));
            CHECK_FALSE(std::filesystem::exists(output / "startup.json"));
            CHECK_FALSE(std::filesystem::exists(output / "game.log"));
            CHECK_FALSE(std::filesystem::exists(output / "conjure_runtime.log"));
        }
        CHECK_FALSE(std::filesystem::exists(output / ".conjure_export"));
        app.shutdown();
    }

    TEST_CASE("conjure_runtime - a startup report inherits the permissions of an ordinary atomic write") {
        log_capture logs = {};
        temp_directory directory("runtime_startup_permissions");
        const test_game game = {};
        const auto projectDir = directory.path() / "project";
        const auto outputDir = directory.path() / "out";
        const auto control = directory.path() / "ordinary.json";
        const auto receipt = directory.path() / "receipt.json";
        write_tiny_project(projectDir, game.name());
        export_tiny_project(projectDir, outputDir, false);
        CONJURE_REQUIRE_OK(core::vfs::write_native_file_atomic(control, {}));
        const auto result = run_runtime({
          "--project", path_argument(outputDir), "--headless", "--frames", "60", "--audio", "null",
          "--log-file", path_argument(directory.path() / "check.log"), "--startup-report", path_argument(receipt),
        });
        REQUIRE_MESSAGE(result.exitCode == 0, all_output(result));
        const auto report = core::json::document::parse_file(receipt);
        CONJURE_REQUIRE_OK(report);
        CHECK(report->root()["complete"].as_bool());
        const auto expected = core::vfs::is_private_file(control);
        const auto observed = core::vfs::is_private_file(receipt);
        CONJURE_REQUIRE_OK(expected);
        CONJURE_REQUIRE_OK(observed);
        CHECK(*observed == *expected);
    }

    TEST_CASE("conjure_runtime - only a busy final startup report gets two seconds of retries") {
        core::manual_clock clock = {};
        int attempts = 0;
        SUBCASE("a scanner releases the file on the last attempt") {
            const auto written = runtime::finish_startup_report(clock, [&]() -> core::status {
                if (++attempts == 41) {
                    return core::status::success();
                }
                return core::error(core::error_code::IO_FAILURE, "busy");
            });
            CONJURE_REQUIRE_OK(written);
            CHECK(attempts == 41);
            CHECK(clock.now_seconds() == doctest::Approx(2.0));
        }
        SUBCASE("a lasting lock is reported") {
            const auto written = runtime::finish_startup_report(clock, [&]() -> core::status {
                ++attempts;
                return core::error(core::error_code::IO_FAILURE, "busy");
            });
            CONJURE_CHECK_ERROR(written, core::error_code::IO_FAILURE);
            CHECK(attempts == 41);
            CHECK(clock.now_seconds() == doctest::Approx(2.0));
        }
        SUBCASE("a different error is returned immediately") {
            const auto written = runtime::finish_startup_report(clock, [&]() -> core::status {
                ++attempts;
                return core::error(core::error_code::INVALID_ARGUMENT, "invalid path");
            });
            CONJURE_CHECK_ERROR(written, core::error_code::INVALID_ARGUMENT);
            CHECK(attempts == 1);
            CHECK(clock.now_seconds() == 0.0);
        }
    }

    TEST_CASE("conjure_runtime - the startup report records the scene and completed frames in a fresh file") {
        log_capture logs = {};
        temp_directory directory("runtime_startup_report");
        const test_game game = {};
        const auto projectDir = directory.path() / "project";
        const auto outputDir = directory.path() / "out";
        const auto receipt = directory.path() / "receipt.json";
        write_tiny_project(projectDir, game.name());
        export_tiny_project(projectDir, outputDir, false);
        const auto run = [&] {
            return run_runtime({
              "--project", path_argument(outputDir), "--headless", "--frames", "60", "--audio", "null",
              "--log-file", path_argument(directory.path() / "check.log"), "--startup-report", path_argument(receipt),
            });
        };
        SUBCASE("a new report") {
            const auto result = run();
            REQUIRE_MESSAGE(result.exitCode == 0, all_output(result));
            const auto report = core::json::document::parse_file(receipt);
            CONJURE_REQUIRE_OK(report);
            CHECK(report->root()["complete"].as_bool());
            CHECK(report->root()["frames"].as_i64() == 60);
            CHECK(report->root()["scene"].as_string() == "loaded");
            CHECK(report->root()["scripts"].as_string() == "disabled");
            CHECK(report->root()["progress"].as_i64() > 60);
            CHECK_FALSE(std::filesystem::exists(outputDir / "conjure_runtime.log"));
        }
        SUBCASE("an earlier file is never mistaken for a result or replaced") {
            write_file(receipt, "existing");
            CHECK(run().exitCode != 0);
            CHECK(read_text_file(receipt) == "existing");
        }
    }

    TEST_CASE("conjure_runtime - boots an exported folder headless for 60 frames and exits 0") {
        log_capture logs = {};
        temp_directory directory("runtime_export_boot");
        const test_game game = {};
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        write_tiny_project(projectDir, game.name());
        export_tiny_project(projectDir, outputDir, false);

        const core::process_result result =
          run_runtime({"--project", path_argument(outputDir), "--headless", "--frames", "60"});
        const std::string output = all_output(result);
        INFO(output);
        CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(output, "startup scene 'assets://scenes/start.scene.json' loaded"));
        CHECK(contains(output, "shutting down after 60 frame(s)"));
        CHECK(contains(output, "cooked asset(s) in the pack"));
    }

    TEST_CASE("conjure_runtime - the exported folder runs standalone from its own copy of the runtime") {
        log_capture logs = {};
        temp_directory directory("runtime_export_standalone");
        const test_game game = {};
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        write_tiny_project(projectDir, game.name());
        export_tiny_project(projectDir, outputDir, true);
        const std::filesystem::path copiedRuntime = outputDir / game_program(game.name());
        REQUIRE(std::filesystem::is_regular_file(copiedRuntime));

        const core::process_result result =
          run_runtime({"--project", path_argument(outputDir), "--headless", "--frames", "60"}, copiedRuntime);
        const std::string output = all_output(result);
        INFO(output);
        CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(output, "shutting down after 60 frame(s)"));
    }

    TEST_CASE("regression - code sweep F071 [window] a windowed run from the build tree exits 0 after thirty frames") {
        CONJURE_TEST_REQUIRE(precondition::REAL_WINDOW);
        log_capture logs = {};
        temp_directory directory("runtime_windowed");
        const std::filesystem::path projectDir = directory.path() / "project";
        write_tiny_project(projectDir);

        // No --headless and no shader directory: a real window, the default graphics device with its swapchain
        // (under the API's debug layer in a Debug build) and the shader library next to the executable (F027).
        // The run used to die at shutdown with 0x87D, the swapchain's buffers released under their last present.
        const core::process_result result = run_runtime({"--project", path_argument(projectDir), "--frames", "30"});
        const std::string output = all_output(result);
        INFO(output);
        CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(output, "device with swapchain"));
        CHECK(contains(output, "shutting down after 30 frame(s)"));
        CHECK_FALSE(contains(output, "[ERROR]"));
    }

    TEST_CASE("regression - review 4 without --project the runtime runs the project.json next to the executable") {
        log_capture logs = {};
        temp_directory directory("runtime_double_click");
        const test_game game = {};
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        write_tiny_project(projectDir, game.name());
        export_tiny_project(projectDir, outputDir, true);
        const std::filesystem::path copiedRuntime = outputDir / game_program(game.name());
        REQUIRE(std::filesystem::is_regular_file(copiedRuntime));

        // The way a player starts an exported folder: no arguments but the ones a launcher would add.
        const core::process_result result = run_runtime({"--headless", "--frames", "5"}, copiedRuntime);
        const std::string output = all_output(result);
        INFO(output);
        CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(output, "startup scene 'assets://scenes/start.scene.json' loaded"));
        CHECK(contains(output, "shutting down after 5 frame(s)"));

#if CONJURE_DISTRIBUTION
        // Distribution hides the console. An installed game's log must survive replacing the game.
        const auto state = runtime::player_state_directory();
        REQUIRE(state.is_absolute());
        const auto key = std::format("{}-{:016x}", game.name(), core::hash::fnv1a64(game.name()));
        const std::filesystem::path defaultLog = state / "games" / key / "conjure_runtime.log";
        CHECK_FALSE(std::filesystem::exists(outputDir / "conjure_runtime.log"));
        REQUIRE(std::filesystem::is_regular_file(defaultLog));
        const std::string logText = read_text_file(defaultLog);
        INFO(logText);
        CHECK(contains(logText, "shutting down after 5 frame(s)"));
#endif
    }

    TEST_CASE("regression - code sweep F790 a Windows Distribution build ships the Visual C++ runtime DLLs with "
      "the exported game") {
        if (!msvc_runtime_libraries_copied()) {
            // Linux and macOS have no such libraries, a Debug or Development build copies none (developer
            // builds run where the toolchain installed them), and neither does a configure that found no
            // redistributable folder of the compiler's version (it warned). tests/engine/test_export.cpp covers
            // the copy of export step 5 on every platform.
            MESSAGE("this build places no Visual C++ runtime DLLs next to conjure_runtime; nothing to check here");
            return;
        }
        log_capture logs = {};
        temp_directory directory("runtime_export_crt");
        const test_game game = {};
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        write_tiny_project(projectDir, game.name());

        // The build placed the libraries next to the runtime (runtime/CMakeLists.txt): at least the two every
        // architecture has, which conjure_runtime and conjure_shared both import.
        const std::vector<std::filesystem::path> built = msvc_runtime_libraries_in(runtime_bin_dir());
        CHECK(std::find(built.begin(), built.end(), std::filesystem::path("vcruntime140.dll")) != built.end());
        CHECK(std::find(built.begin(), built.end(), std::filesystem::path("msvcp140.dll")) != built.end());

        // The export carries every one of them, whole.
        export_tiny_project(projectDir, outputDir, true);
        CHECK(msvc_runtime_libraries_in(outputDir) == built);
        for (const std::filesystem::path &library : built) {
            CAPTURE(library);
            std::error_code error = {};
            const auto builtSize = std::filesystem::file_size(runtime_bin_dir() / library, error);
            REQUIRE_FALSE(error);
            const auto exportedSize = std::filesystem::file_size(outputDir / library, error);
            REQUIRE_FALSE(error);
            CHECK(builtSize > 0);
            CHECK(exportedSize == builtSize);
        }

        // And the exported runtime starts with the copies next to it, which the loader prefers to installed ones.
        const std::filesystem::path copiedRuntime = outputDir / game_program(game.name());
        REQUIRE(std::filesystem::is_regular_file(copiedRuntime));
        const core::process_result result = run_runtime({"--headless", "--frames", "5"}, copiedRuntime);
        const std::string output = all_output(result);
        INFO(output);
        CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
    }

    TEST_CASE("regression - code sweep F200 the build writes the licence notices next to the runtime and an export "
      "ships them") {
        log_capture logs = {};
        temp_directory directory("runtime_export_notices");
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        write_tiny_project(projectDir);

        // The build placed the notices next to the runtime (runtime/CMakeLists.txt, cmake/ConjureNotices.cmake).
        const std::filesystem::path builtNotices = runtime_bin_dir() / export_pipeline::NOTICES_FILE_NAME;
        REQUIRE(std::filesystem::is_regular_file(builtNotices));
        const std::string notices = read_text_file(builtNotices);
        // Conjure's own notice and licence open the file.
        const usize ownNotice = notices.find("the Conjure contributors");
        const usize ownLicence = notices.find("Version 2.0, January 2004");
        CHECK(ownNotice != std::string::npos);
        CHECK(ownLicence != std::string::npos);
        CHECK(ownNotice < ownLicence);
        // Then what this build links: yyjson is part of every build (core), and its entry carries the licence
        // text of the pinned source, not only its name.
        const usize yyjsonLicence = notices.find("Copyright (c) 2020 YaoYuan");
        CHECK(contains(notices, "yyjson"));
        CHECK(yyjsonLicence != std::string::npos);
        CHECK(ownLicence < yyjsonLicence);
        CHECK(contains(notices, "Permission is hereby granted, free of charge"));
        // An optional library is named exactly when the build links it: Jolt with the physics module, Dear ImGui
        // with the editor (never in a Distribution build).
        CHECK(contains(notices, "Jolt Physics") == physics_built());
        CHECK(contains(notices, "Dear ImGui") == editor_built());
        // A test tool reaches no binary that ships, and so no notices.
        CHECK_FALSE(contains(notices, "doctest"));

        // The export carries the file whole, and a folder exported without the runtime carries none.
        export_tiny_project(projectDir, outputDir, true);
        const std::filesystem::path exportedNotices = outputDir / export_pipeline::NOTICES_FILE_NAME;
        REQUIRE(std::filesystem::is_regular_file(exportedNotices));
        CHECK(read_text_file(exportedNotices) == notices);
        const std::filesystem::path plainDir = directory.path() / "plain";
        export_tiny_project(projectDir, plainDir, false);
        CHECK(std::filesystem::is_regular_file(plainDir / "project.json"));
        CHECK_FALSE(std::filesystem::exists(plainDir / export_pipeline::NOTICES_FILE_NAME));
    }

    TEST_CASE("conjure_runtime - a run from sources loads the runtime components beside it, and a missing one is "
      "an ERROR the run goes on after") {
        log_capture logs = {};
        temp_directory directory("runtime_components_from_sources");
        const test_game game = {};
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        write_tiny_project(projectDir, game.name());
        const std::string library = core::dynamic_library::decorate_name("conjure_freetype");

        // The build's runtime has the component beside it.
        const core::process_result built =
          run_runtime({"--project", path_argument(projectDir), "--headless", "--frames", "1"});
        const std::string builtOutput = all_output(built);
        INFO(builtOutput);
        CHECK(built.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(builtOutput, "runtime component 'freetype' loaded from '"));

        // A copy of the runtime made by an export of a game without DYNAMIC text has not, and runs all the same.
        export_tiny_project(projectDir, outputDir, true);
        const std::filesystem::path copiedRuntime = outputDir / game_program(game.name());
        REQUIRE(std::filesystem::is_regular_file(copiedRuntime));
        REQUIRE_FALSE(std::filesystem::exists(outputDir / library));
        const core::process_result copied =
          run_runtime({"--project", path_argument(projectDir), "--headless", "--frames", "1"}, copiedRuntime);
        const std::string copiedOutput = all_output(copied);
        INFO(copiedOutput);
        CHECK(copied.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(copiedOutput, "[ERROR]"));
        const std::string missingLine =
          std::format("runtime component 'freetype' did not load from '{}'", (outputDir / library).generic_string());
        CHECK(contains(copiedOutput, missingLine));
        CHECK(contains(copiedOutput, "shutting down after 1 frame(s)"));
    }

    TEST_CASE("conjure_runtime - a game with a DYNAMIC family ships FreeType and its credit, and its own runtime loads "
      "it") {
        log_capture logs = {};
        temp_directory directory("runtime_components_freetype");
        const test_game game = {};
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        export_dynamic_font_project(projectDir, outputDir, game);
        const std::string library = core::dynamic_library::decorate_name("conjure_freetype");
        REQUIRE(std::filesystem::is_regular_file(outputDir / library));

        // The game's notices are the build's, a blank line in the same line ends, then the component's fragment
        // with FreeType's credit.
        const std::string base = read_text_file(runtime_bin_dir() / export_pipeline::NOTICES_FILE_NAME);
        const std::string fragment = read_text_file(runtime_bin_dir() / "THIRD_PARTY_NOTICES.freetype.txt");
        REQUIRE_FALSE(base.empty());
        REQUIRE_FALSE(fragment.empty());
        const std::string_view lineEnd = base.find("\r\n") != std::string::npos ? "\r\n" : "\n";
        const std::string shipped = read_text_file(outputDir / export_pipeline::NOTICES_FILE_NAME);
        CHECK(shipped == std::format("{}{}{}", base, lineEnd, fragment));
        CHECK(contains(shipped, "Optional component: conjure_freetype"));
        CHECK(contains(shipped, "The FreeType Project"));

        const core::process_result result =
          run_runtime({"--headless", "--frames", "5"}, outputDir / game_program(game.name()));
        const std::string output = all_output(result);
        INFO(output);
        CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
        const std::string loadedLine =
          std::format("runtime component 'freetype' loaded from '{}'", (outputDir / library).generic_string());
        CHECK(contains(output, loadedLine));
        CHECK(contains(output, "shutting down after 5 frame(s)"));
    }

    TEST_CASE("conjure_runtime - the exported game UI fixture boots headless and loads FreeType for its HUD") {
        log_capture logs = {};
        temp_directory directory("runtime_ui_hud");
        const test_game game("ui_hud");
        const std::filesystem::path outputDir = directory.path() / "out";
        export_ui_hud_project(directory.path() / "project", outputDir, game);
        const std::string library = core::dynamic_library::decorate_name("conjure_freetype");
        REQUIRE(std::filesystem::is_regular_file(outputDir / library));

        const core::process_result result =
          run_runtime({"--headless", "--frames", "60"}, outputDir / game_program(game.name()));
        const std::string output = all_output(result);
        INFO(output);
        CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
        const std::string loadedLine =
          std::format("runtime component 'freetype' loaded from '{}'", (outputDir / library).generic_string());
        CHECK(contains(output, loadedLine));
        CHECK(contains(output, "startup scene 'assets://scenes/main.scene.json' loaded"));
        CHECK(contains(output, "shutting down after 60 frame(s)"));
        CHECK_FALSE(contains(output, "[ERROR]"));
        // The HUD's registry, document and default font loaded from the pack: a failure there logs a UI diagnostic or
        // says the default font draws as tofu. No script runs, so the HUD stays hidden and this process draws no text:
        // text drawn from the pack's font programs is checked in process by test_export's Score 120 picture, since a
        // headless runtime on the null device has no picture to compare and reports no glyph counts.
        CHECK_FALSE(contains(output, "UI_"));
        CHECK_FALSE(contains(output, "tofu"));
    }

    TEST_CASE("conjure_runtime - a cooked game loads only the components it lists, and stops naming the file of one "
      "that does not load") {
        log_capture logs = {};
        temp_directory directory("runtime_components_cooked");
        const test_game game = {};
        const std::filesystem::path projectDir = directory.path() / "project";
        const std::filesystem::path outputDir = directory.path() / "out";
        write_tiny_project(projectDir, game.name());
        export_tiny_project(projectDir, outputDir, false);

        // The game lists no component, so the one beside the build's runtime is not loaded.
        const core::process_result unlisted =
          run_runtime({"--project", path_argument(outputDir), "--headless", "--frames", "1"});
        const std::string unlistedOutput = all_output(unlisted);
        INFO(unlistedOutput);
        CHECK(unlisted.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(unlistedOutput, "shutting down after 1 frame(s)"));
        CHECK_FALSE(contains(unlistedOutput, "runtime component 'freetype'"));

        // A listed component whose file is not in the folder stops the start.
        core::result<project> exported = project::load(outputDir);
        CONJURE_REQUIRE_OK(exported);
        const std::string library = core::dynamic_library::decorate_name("conjure_freetype");
        std::optional<std::vector<core::runtime_component_listing>> &listed =
          exported.value().description().runtimeComponents;
        if (!listed.has_value()) {
            listed.emplace();
        }
        listed->push_back({
          core::runtime_component::FREETYPE,
          std::filesystem::path(library),
          "fnv1a64:0000000000000000",
        });
        CONJURE_REQUIRE_OK(exported.value().save());
        const core::process_result missing =
          run_runtime({"--project", path_argument(outputDir), "--headless", "--frames", "1"});
        const std::string missingOutput = all_output(missing);
        INFO(missingOutput);
        CHECK(missing.exitCode == static_cast<i32>(exit_code::INIT_FAILURE));
        const std::string missingLine =
          std::format("runtime component 'freetype' did not load from '{}'", (outputDir / library).generic_string());
        CHECK(contains(missingOutput, missingLine));
        CHECK(contains(missingOutput, "RUNTIME_COMPONENT_FAILED"));
        CHECK_FALSE(contains(missingOutput, "shutting down after 1 frame(s)"));
    }

    TEST_CASE("conjure_runtime - a development project boots directly and quits after --frames") {
        log_capture logs = {};
        temp_directory directory("runtime_dev_boot");
        const std::filesystem::path projectDir = directory.path() / "project";
        write_tiny_project(projectDir);

        const core::process_result result =
          run_runtime({"--project", path_argument(projectDir), "--headless", "--frames", "5"});
        const std::string output = all_output(result);
        INFO(output);
        CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(output, "startup scene 'assets://scenes/start.scene.json' loaded"));
        CHECK(contains(output, "shutting down after 5 frame(s)"));
    }

    TEST_CASE("conjure_runtime - plain --headless boots a scripted project and names --scripting in its log") {
        if (!scripting_built()) {
            MESSAGE("built without the scripting module: conjure_runtime has no scripting subsystem to leave off");
            return;
        }
        log_capture logs = {};
        temp_directory directory("runtime_headless_scripted");
        const std::filesystem::path projectDir = directory.path() / "project";
        // The assembly does not exist: a run that needed .NET or the game assembly would fail to start.
        write_scripted_project(projectDir, "Scripts/bin/Missing.dll");

        const core::process_result result =
          run_runtime({"--project", path_argument(projectDir), "--headless", "--frames", "5"});
        const std::string output = all_output(result);
        INFO(output);
        CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(output, "shutting down after 5 frame(s)"));
        CHECK(contains(output, HEADLESS_SCRIPTING_HINT));
        CHECK_FALSE(contains(output, SCRIPT_MARKER));
    }

    TEST_CASE("regression - code sweep F075 --headless --scripting starts the script runtime of a scripted project") {
        // No .NET needed to see that the flag arrived: the project's game assembly is missing, so the start
        // fails in the scripting subsystem. Which of its errors it is depends on the machine (no .NET runtime,
        // no managed SDK next to the runtime, or both there and the assembly missing); before the flag existed
        // the same command line was an unknown option, and nothing made a headless run reach this subsystem.
        if (!scripting_built()) {
            MESSAGE("built without the scripting module: --scripting has no subsystem to start");
            return;
        }
        log_capture logs = {};
        temp_directory directory("runtime_headless_scripting_flag");
        const std::filesystem::path projectDir = directory.path() / "project";
        write_scripted_project(projectDir, "Scripts/bin/Missing.dll");
        const std::string project = path_argument(projectDir);

        SUBCASE("the start fails in the scripting subsystem with exit 1") {
            const core::process_result result =
              run_runtime({"--project", project, "--headless", "--scripting", "--frames", "5"});
            const std::string output = all_output(result);
            INFO(output);
            CHECK(result.exitCode == static_cast<i32>(exit_code::INIT_FAILURE));
            CHECK(contains(result.standardError, RUNTIME_PREFIX));
            CHECK(contains(result.standardError, "initialisation failed"));
            const bool scriptingError = contains(result.standardError, "SCRIPT_RUNTIME_NOT_FOUND")
              || contains(result.standardError, "SCRIPT_RUNTIME_INIT_FAILED")
              || contains(result.standardError, "SCRIPT_ASSEMBLY_LOAD_FAILED");
            CHECK(scriptingError);
            CHECK_FALSE(contains(output, HEADLESS_SCRIPTING_HINT));
            CHECK_FALSE(contains(output, "shutting down after"));
        }
        SUBCASE("on a machine without a .NET runtime the start fails with SCRIPT_RUNTIME_NOT_FOUND") {
            // The child's .NET host is pointed at an empty directory, which is all a machine without .NET is to it.
            const std::filesystem::path emptyRoot = directory.path() / "no_dotnet";
            std::error_code ignored = {};
            std::filesystem::create_directories(emptyRoot, ignored);
            const core::process_result result = run_runtime(
              {"--project", project, "--headless", "--scripting", "--frames", "5"},
              runtime_executable(),
              dotnet_root_environment(emptyRoot)
            );
            const std::string output = all_output(result);
            INFO(output);
            CHECK(result.exitCode == static_cast<i32>(exit_code::INIT_FAILURE));
            if (!contains(result.standardError, "SCRIPT_RUNTIME_NOT_FOUND")) {
                MESSAGE(
                  "the .NET host of this machine found a runtime although DOTNET_ROOT names an empty directory; "
                  "the start without a runtime could not be exercised here"
                );
            } else {
                CHECK(contains(result.standardError, RUNTIME_PREFIX));
                CHECK(contains(result.standardError, "initialisation failed"));
                CHECK_FALSE(contains(output, "shutting down after"));

                // The same machine still boots the project headless without the flag.
                const core::process_result plain = run_runtime(
                  {"--project", project, "--headless", "--frames", "5"},
                  runtime_executable(),
                  dotnet_root_environment(emptyRoot)
                );
                INFO(all_output(plain));
                CHECK(plain.exitCode == static_cast<i32>(exit_code::OK));
                CHECK(contains(all_output(plain), "shutting down after 5 frame(s)"));
            }
        }
        SUBCASE("--scripting with --no-scripting is a bad argument") {
            const core::process_result result =
              run_runtime({"--project", project, "--headless", "--scripting", "--no-scripting", "--frames", "5"});
            INFO(all_output(result));
            CHECK(result.exitCode == static_cast<i32>(exit_code::BAD_ARGUMENTS));
            CHECK(contains(result.standardError, RUNTIME_PREFIX));
            CHECK(contains(result.standardError, "--no-scripting"));
            CHECK(contains(result.standardError, HELP_HINT));
        }
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("conjure_runtime - #454 a missing runtime gives the player remedy only when it is required") {
        // Keep both outputs. The engine's own failed step shows a headless run reached normal startup,
        // even though an interactive launch would already have stopped at the hostfxr probe.
        temp_directory directory("runtime_remedy");
        const temp_directory emptyRoot("no_dotnet");
        const auto projectDir = directory.path() / "project";
        const auto logFile = directory.path() / "player.log";
        std::vector<std::string> args = {
            "--project", path_argument(projectDir), "--headless", "--frames", "1", "--log-file", path_argument(logFile)
        };
        bool runScripts = true;
        bool required = true;
        bool selfContained = false;
        SUBCASE("the game needs a framework-dependent runtime") {}
        SUBCASE("the game should have supplied its own runtime") {
            selfContained = true;
        }
        SUBCASE("the player can continue without optional scripts") {
            required = false;
        }
        SUBCASE("plain headless automation leaves scripts off") {
            runScripts = false;
        }

        if (runScripts) {
            args.emplace_back("--scripting");
        }
        const std::string settings = std::format(
          R"("scripting": {{"enabled": true, "required": {}, "assembly": "Game.dll", "export_mode": "{}"}})",
          required,
          selfContained ? "self-contained" : "framework-dependent"
        );
        write_file(projectDir / "project.cnjr", project_text({}, settings));
        write_file(projectDir / "assets" / "notes.bytes", "x");
        const auto result = run_runtime(
          std::move(args),
          runtime_executable(),
          dotnet_root_environment(emptyRoot.path())
        );
        const std::string logText = read_text_file(logFile);
        INFO(all_output(result));
        INFO(logText);
        REQUIRE_FALSE(logText.empty());

        constexpr std::string_view REMEDY =
          "This game needs the .NET 10 Runtime. Install it from Microsoft, then start the game again.";
        constexpr std::string_view PAGE = "https://dotnet.microsoft.com/download/dotnet/10.0";
        if (runScripts && required) {
            CHECK(result.exitCode == static_cast<i32>(exit_code::INIT_FAILURE));
            CHECK(contains(logText, "startup failed: engine.SCRIPT_RUNTIME_NOT_FOUND"));
            constexpr std::string_view FAILURE =
              "conjure_runtime: initialisation failed: engine.SCRIPT_RUNTIME_NOT_FOUND: "
              "no .NET runtime was found (hostfxr)";
            CHECK(contains(result.standardError, FAILURE));
            CHECK(contains(logText, std::format("[runtime] {}", FAILURE)));
            if (!selfContained) {
                const std::string line = std::format("{}. {} {}", FAILURE, REMEDY, PAGE);
                CHECK(contains(result.standardError, line));
                CHECK(contains(logText, std::format("[runtime] {}", line)));
                return;
            }
        } else {
            CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
            const auto expected = runScripts ? "no .NET runtime found; scripting disabled" : HEADLESS_SCRIPTING_HINT;
            CHECK(contains(logText, expected));
        }
        CHECK_FALSE(contains(all_output(result), REMEDY));
        CHECK_FALSE(contains(all_output(result), PAGE));
        CHECK_FALSE(contains(logText, REMEDY));
        CHECK_FALSE(contains(logText, PAGE));
    }
#endif

// Compiled only where the build has the scripting module, the managed SDK and the test scripts
// (tests/runtime/CMakeLists.txt): in any other build the DOTNET_RUNTIME probe could only answer no, and a
// [dotnet] case that reports itself as skipped fails the skip check of the CI legs.
#if defined(CONJURE_RUNTIME_TEST_HAS_DOTNET) && CONJURE_RUNTIME_TEST_HAS_DOTNET
    TEST_CASE("conjure_runtime - #454 a missing game assembly does not request a runtime install [dotnet]") {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        temp_directory directory("runtime_missing_assembly");
        const auto projectDir = directory.path() / "project";
        const auto logFile = directory.path() / "player.log";
        write_scripted_project(projectDir, "Scripts/bin/Missing.dll");
        const auto result = run_runtime({
            "--project", path_argument(projectDir), "--headless", "--scripting", "--frames", "1",
            "--log-file", path_argument(logFile)
        });
        INFO(all_output(result));
        CHECK(result.exitCode == static_cast<i32>(exit_code::INIT_FAILURE));
        const auto check = [](std::string_view text) {
            CHECK(contains(text, "conjure_runtime: initialisation failed: engine.SCRIPT_ASSEMBLY_LOAD_FAILED"));
            CHECK(contains(text, "Missing.dll"));
            CHECK_FALSE(contains(text, "This game needs the .NET"));
            CHECK_FALSE(contains(text, "https://dotnet.microsoft.com/download/dotnet/"));
        };
        check(result.standardError);
        check(read_text_file(logFile));
    }

    TEST_CASE(
      "conjure_runtime - startup report requires a live managed script [dotnet]" * doctest::timeout(240)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        temp_directory directory("runtime_startup_scripts");
        const auto projectDir = directory.path() / "project";
        const auto receipt = directory.path() / "receipt.json";
        write_scripted_project(projectDir, test_scripts_assembly());
        const auto result = run_runtime({
          "--project", path_argument(projectDir), "--headless", "--scripting", "--frames", "60",
          "--log-file", path_argument(directory.path() / "check.log"), "--startup-report", path_argument(receipt),
        });
        REQUIRE_MESSAGE(result.exitCode == 0, all_output(result));
        const auto report = core::json::document::parse_file(receipt);
        CONJURE_REQUIRE_OK(report);
        CHECK(report->root()["complete"].as_bool());
        CHECK(report->root()["scripts"].as_string() == "started");
        CHECK(contains(all_output(result), SCRIPT_MARKER));
    }

    TEST_CASE("conjure_runtime - startup accepts a script created by the last flush of frame 60 [dotnet]"
      * doctest::timeout(240)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        temp_directory directory("runtime_last_spawn");
        const auto projectDir = directory.path() / "project";
        const auto receipt = directory.path() / "receipt.json";
        write_scripted_project(projectDir, test_scripts_assembly(), "Conjure.TestScripts.StartupSpawner");
        const auto result = run_runtime({
          "--project", path_argument(projectDir), "--headless", "--scripting", "--frames", "60",
          "--log-file", path_argument(directory.path() / "check.log"), "--startup-report", path_argument(receipt),
        });
        const auto output = all_output(result);
        REQUIRE_MESSAGE(result.exitCode == 0, output);
        CHECK(contains(output, "StartupChild.OnCreate"));
        CHECK_FALSE(contains(output, "StartupChild.OnStart"));
        const auto report = core::json::document::parse_file(receipt);
        CONJURE_REQUIRE_OK(report);
        CHECK(report->root()["complete"].as_bool());
        CHECK(report->root()["frames"].as_u64() == 60);
        CHECK(report->root()["scripts"].as_string() == "started");
    }

    TEST_CASE("conjure_runtime - startup report rejects an early quit and script faults [dotnet]"
      * doctest::timeout(240)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        temp_directory directory("runtime_startup_refused");
        const auto projectDir = directory.path() / "project";
        const auto receipt = directory.path() / "receipt.json";
        std::string_view script = {};
        std::string_view cause = {};
        SUBCASE("a game can return success before it finishes 60 frames") {
            script = "Conjure.TestScripts.QuitProbe";
            cause = "of 60 frames";
        }
        SUBCASE("a callback failure need not terminate the game") {
            script = "Conjure.TestScripts.CreateThrower";
            cause = "CreateThrower faults in OnCreate";
        }
        SUBCASE("the first exception is the cause, not the third that stops the callback") {
            script = "Conjure.TestScripts.Thrower";
            cause = "Thrower faults on update 0";
        }
        SUBCASE("a loaded assembly can still lack a class the scene needs") {
            script = "Conjure.TestScripts.UnavailableAtStartup";
            cause = "could not run";
        }
        write_scripted_project(projectDir, test_scripts_assembly(), script);
        const auto result = run_runtime({
          "--project", path_argument(projectDir), "--headless", "--scripting", "--frames", "60",
          "--log-file", path_argument(directory.path() / "check.log"), "--startup-report", path_argument(receipt),
        });
        CAPTURE(all_output(result));
        CHECK(result.exitCode != 0);
        // The log lines above it name the cause too. An export shows only the player's own last line.
        const auto last = result.standardError.rfind("conjure_runtime: ");
        REQUIRE(last != std::string::npos);
        CHECK(contains(std::string_view(result.standardError).substr(last), cause));
        CHECK_FALSE(contains(std::string_view(result.standardError).substr(last), "BACKEND_FAILURE"));
        const auto report = core::json::document::parse_file(receipt);
        CONJURE_REQUIRE_OK(report);
        CHECK_FALSE(report->root()["complete"].as_bool(true));
    }

    TEST_CASE(
      "regression - code sweep F075 --headless --scripting runs the C# scripts of a project [dotnet]"
      * doctest::timeout(240)
    ) {
        // Skipped only on a machine without a .NET runtime.
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        log_capture logs = {};
        temp_directory directory("runtime_headless_csharp");
        const std::filesystem::path projectDir = directory.path() / "project";
        write_scripted_project(projectDir, test_scripts_assembly());
        const std::string project = path_argument(projectDir);

        SUBCASE("with --scripting the script's OnDestroy line reaches the output") {
            const core::process_result result =
              run_runtime({"--project", project, "--headless", "--scripting", "--frames", "5"});
            const std::string output = all_output(result);
            INFO(output);
            CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
            CHECK(contains(output, "shutting down after 5 frame(s)"));
            CHECK(contains(output, SCRIPT_MARKER));
            CHECK_FALSE(contains(output, HEADLESS_SCRIPTING_HINT));
        }
        SUBCASE("without it the same project boots and no script runs") {
            const core::process_result result = run_runtime({"--project", project, "--headless", "--frames", "5"});
            const std::string output = all_output(result);
            INFO(output);
            CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
            CHECK(contains(output, "shutting down after 5 frame(s)"));
            CHECK_FALSE(contains(output, SCRIPT_MARKER));
            CHECK(contains(output, HEADLESS_SCRIPTING_HINT));
        }
    }
#endif

    TEST_CASE("conjure_runtime - --log-level, --width, --height and --jobs reach the engine configuration") {
        log_capture logs = {};
        temp_directory directory("runtime_flags");
        const std::filesystem::path projectDir = directory.path() / "project";
        write_file(projectDir / "project.cnjr", project_text({}));
        write_file(projectDir / "assets" / "data" / "notes.bytes", "x");
        const std::string project = path_argument(projectDir);

        SUBCASE("warn silences the INFO lines") {
            const core::process_result result =
              run_runtime({"--project", project, "--headless", "--frames", "2", "--log-level", "warn"});
            const std::string output = all_output(result);
            INFO(output);
            CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
            CHECK_FALSE(contains(output, "shutting down after"));
        }
        SUBCASE("the window size reaches the null window") {
            const core::process_result result = run_runtime(
              {"--project", project, "--headless", "--frames", "1", "--width", "320", "--height", "200"}
            );
            const std::string output = all_output(result);
            INFO(output);
            CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
            // platform_subsystem logs the window it created (06 3.4 step 6).
            CHECK(contains(output, "window 320 x 200"));
        }
        SUBCASE("--jobs 0 runs every job inline") {
            const core::process_result result =
              run_runtime({"--project", project, "--headless", "--frames", "1", "--jobs", "0"});
            INFO(all_output(result));
            CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
        }
        SUBCASE("--jobs auto resolves the worker count") {
            const core::process_result result =
              run_runtime({"--project", project, "--headless", "--frames", "1", "--jobs", "auto"});
            INFO(all_output(result));
            CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
        }
        SUBCASE("a non-numeric --jobs is a bad argument") {
            const core::process_result result =
              run_runtime({"--project", project, "--headless", "--frames", "1", "--jobs", "abc"});
            CHECK(result.exitCode == static_cast<i32>(exit_code::BAD_ARGUMENTS));
            CHECK(contains(result.standardError, RUNTIME_PREFIX));
            CHECK(contains(result.standardError, "--jobs"));
            CHECK(contains(result.standardError, HELP_HINT));
        }
        SUBCASE("more than 256 workers is an invalid merged configuration caused by the flag") {
            const core::process_result result =
              run_runtime({"--project", project, "--headless", "--frames", "1", "--jobs", "300"});
            CHECK(result.exitCode == static_cast<i32>(exit_code::BAD_ARGUMENTS));
            CHECK(contains(result.standardError, RUNTIME_PREFIX));
            CHECK(contains(result.standardError, "INVALID_CONFIG"));
            CHECK(contains(result.standardError, "jobs.workerCount"));
        }
        SUBCASE("an invalid log level is a bad argument") {
            const core::process_result result =
              run_runtime({"--project", project, "--headless", "--log-level", "loud"});
            CHECK(result.exitCode == static_cast<i32>(exit_code::BAD_ARGUMENTS));
            CHECK(contains(result.standardError, RUNTIME_PREFIX));
            CHECK(contains(result.standardError, "--log-level"));
        }
    }

    TEST_CASE("regression - review 4 a project path outside the active code page reaches the engine intact") {
        log_capture logs = {};
        temp_directory directory("runtime_utf8_path");
        // Latin-1 (ü), Greek (λ) and CJK (日本) characters: no single legacy code page holds them all.
        const std::filesystem::path projectDir =
          directory.path() / std::filesystem::path(std::u8string_view(u8"projekt_ü_λ_日本"));
        write_tiny_project(projectDir);

        const core::process_result result =
          run_runtime({"--project", path_argument(projectDir), "--headless", "--frames", "2"});
        const std::string output = all_output(result);
        INFO(output);
        CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(output, "startup scene 'assets://scenes/start.scene.json' loaded"));
        CHECK_FALSE(contains(output, "PROJECT_NOT_FOUND"));
    }

    TEST_CASE("conjure_runtime - --help prints the usage and exits 0") {
        // A process without a standard output (the console-less Distribution build) also shows the usage text in
        // a modal information box (code sweep F470), which needs a desktop and is not automated. run_runtime
        // fails the case when the child times out, so a run that returns proves a piped --help never opened it.
        const core::process_result result = run_runtime({"--help"});
        CHECK(result.exitCode == static_cast<i32>(exit_code::OK));
        CHECK(contains(result.standardOutput, USAGE_LINE));
        CHECK(contains(result.standardOutput, engine_version_string()));
        CHECK(result.standardError.empty());

        // Every option line, one by one: the text-mode stream of the child may turn every line feed into CR LF.
        const std::string_view help = command_line_help();
        REQUIRE_FALSE(help.empty());
        usize lineStart = 0;
        while (lineStart < help.size()) {
            usize lineEnd = help.find('\n', lineStart);
            if (lineEnd == std::string_view::npos) {
                lineEnd = help.size();
            }
            const std::string_view line = help.substr(lineStart, lineEnd - lineStart);
            CAPTURE(line);
            CHECK(contains(result.standardOutput, line));
            lineStart = lineEnd + 1;
        }

        // Help wins over every other outcome: nothing is loaded, so a missing project is not an error.
        const core::process_result withProject = run_runtime({"--project", "nowhere", "--bogus", "--help"});
        CHECK(withProject.exitCode == static_cast<i32>(exit_code::OK));
    }
}
