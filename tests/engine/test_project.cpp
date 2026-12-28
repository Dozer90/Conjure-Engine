#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "engine_test_support.h"

#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/json.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/types.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/project.h"

#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// project.h (docs/design/06_engine_loop.md 2.10, R39, R52, R53): load, validation errors, extensions
// preservation, fixed_hz round trips, apply_to and the module manifest listing; the legacy rendering.anti_aliasing
// (anti-aliasing design 2.5, lane L8): moved into rendering.defaults.anti_aliasing by parse() and to_json() ("msaa"
// renamed "msaa_sample_count", an existing defaults.anti_aliasing winning), reported by parse() with one WARN and
// left for the renderer to check.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    constexpr std::string_view FULL_PROJECT = R"({
  "schema_version": 1,
  "name": "full",
  "version": "1.2.3",
  "assets_root": "content",
  "cooked_root": "out/cooked",
  "startup_scene": "levels/main.scene.json",
  "modules": { "search_paths": ["plugins"], "engine_plugins": false, "required": ["com.studio.core"] },
  "window": { "title": "Full", "width": 1920, "height": 1080, "fullscreen": true, "resizable": false, "vsync": false },
  "time": { "fixed_hz": 120, "max_frame_delta_seconds": 0.25, "max_fixed_steps_per_frame": 4, "time_scale": 1.5,
            "interpolate_physics": false },
  "physics": { "enabled": true, "gravity": [0, -3.7, 0], "max_bodies": 1024, "collision_steps": 2 },
  "rendering": { "enabled": true, "backend": "vulkan", "gpu_validation": true },
  "audio": { "enabled": true, "backend": "miniaudio", "sample_rate": 44100, "device": "Speakers", "master_gain": 0.5,
             "doppler_factor": 1.0, "speed_of_sound": 340.0,
             "groups": [{ "name": "music", "gain": 0.8 }, { "name": "voice", "parent": "music", "gain": 0.9 }] },
  "assets": { "hot_reload": false },
  "scripting": { "enabled": true, "required": false, "assembly": "Scripts/bin/Game.dll", "hot_reload": false,
                 "export_mode": "self-contained", "debug_symbols": true },
  "layers": ["default", "player", "enemies"],
  "extensions": { "physics_layers": { "names": ["default", "player"] }, "build": "distribution" },
  "custom_tool": { "answer": 42 }
})";

    /// <summary>
    /// A project whose "rendering" section is 'rendering' (the members inside the braces).
    /// </summary>
    [[nodiscard]] core::result<project> parse_rendering(std::string_view rendering) {
        const std::string text =
          std::format(R"({{"schema_version": 1, "name": "aa", "rendering": {{{}}}}})", rendering);
        return project::parse(text, std::filesystem::path("."));
    }

    /// <summary>
    /// An exported (cooked) project whose "runtime_components" value is 'components' (the JSON text of the value).
    /// </summary>
    [[nodiscard]] core::result<project> parse_runtime_components(std::string_view components) {
        const std::string text = std::format(
          R"({{"schema_version": 1, "name": "rc", "cooked": true, "runtime_components": {}}})", components
        );
        return project::parse(text, std::filesystem::path("."));
    }

    /// <summary>
    /// A project whose "ui" value is 'ui' (the JSON text of the value).
    /// </summary>
    [[nodiscard]] core::result<project> parse_ui(std::string_view ui) {
        const std::string text = std::format(R"({{"schema_version": 1, "name": "ui", "ui": {}}})", ui);
        return project::parse(text, std::filesystem::path("."));
    }

    /// <summary>
    /// The project to_json() wrote for 'source', parsed again.
    /// </summary>
    [[nodiscard]] core::result<project> reparse(const project &source) {
        return project::parse(core::json::to_string(source.to_json().root()), std::filesystem::path("."));
    }
}

TEST_SUITE("engine/project") {

    TEST_CASE("project - only an omitted window title follows the game name through save and reopen") {
        temp_directory directory("engine_project_title");
        for (const std::string_view title : {"", "Conjure", "First"}) {
            CAPTURE(title);
            const std::string window = title.empty() ? "" : std::format(R"(,"window":{{"title":"{}"}})", title);
            auto game = project::parse(std::format(R"({{"name":"First"{}}})", window), directory.path());
            CONJURE_REQUIRE_OK(game);
            CHECK(game.value().game_name() == "First");
            CHECK(game.value().description().window.title == (title.empty() ? "First" : title));
            game.value().description().name = "Second";
            engine_config config = engine_config::defaults();
            game.value().apply_to(config);
            CHECK(config.window.title == (title.empty() ? "Second" : title));
            CONJURE_REQUIRE_OK(game.value().save());
            const auto reopened = project::load(directory.path());
            CONJURE_REQUIRE_OK(reopened);
            CHECK(reopened.value().description().window.title == config.window.title);
            CHECK(reopened.value().to_json().root()["window"].contains("title") == !title.empty());
        }
    }

    TEST_CASE("game_file_stem - one portable filename without adding a hash to the game") {
        CHECK(game_file_stem("Café Run") == "Café Run");
        CHECK(game_file_stem(" . Café  / Run.  .ExE ") == "Café Run");
        CHECK(game_file_stem("..\\ /:*?\"<>|\t..") == "Game");
        CHECK(game_file_stem("..A/**B\\C:\n D...") == "A B C D");
        CHECK(game_file_stem(std::string_view("A\0B", 3)) == "A B");
        CHECK(game_file_stem("A?B") == game_file_stem("A*B"));
        CHECK(game_file_stem("-options") == "Game -options");
        CHECK(game_file_stem("COM10") == "COM10");
        CHECK(game_file_stem("Game.exe.exe") == "Game");
        CHECK(game_file_stem("Castle.CnJr.eXe.CNJR.cnjr") == "Castle");
        for (const std::string_view reserved : {
          "cOn", "AUX.txt", "PRN .abc", "nul", "COM1", "lPt9.a", "COM²", "LPT¹", "CONOUT$", "conin$",
          "project.json", "COOKED", "managed", "modules", "shaders", "conjure_runtime", "libconjure_shared.so",
          "third_party_notices.txt", "CONTENT_NOTICES.txt", "nethost.dll"
        }) {
            CAPTURE(reserved);
            CHECK(game_file_stem(reserved) == "Game " + std::string(reserved));
        }
        const std::string prefix(119, 'a');
        CHECK(game_file_stem(prefix + "éé") == prefix);
        CHECK(game_file_stem(prefix + "xx") == prefix + "x");
    }

    TEST_CASE("project - parse reads every section") {
        log_capture logs = {};
        const core::result<project> parsed = project::parse(FULL_PROJECT, std::filesystem::path("C:/projects/full"));
        CONJURE_REQUIRE_OK(parsed);
        const project_description &desc = parsed.value().description();
        CHECK(desc.name == "full");
        CHECK(desc.version == "1.2.3");
        CHECK(desc.assetsRoot.generic_string() == "content");
        CHECK(desc.cookedRoot.generic_string() == "out/cooked");
        CHECK(desc.startupScene.generic_string() == "levels/main.scene.json");
        REQUIRE(desc.modules.searchPaths.size() == 1);
        CHECK(desc.modules.searchPaths[0].generic_string() == "plugins");
        CHECK_FALSE(desc.modules.enginePlugins);
        CHECK(desc.modules.required == std::vector<std::string>{"com.studio.core"});
        CHECK(desc.window.width == 1920);
        CHECK(desc.window.fullscreen);
        CHECK_FALSE(desc.window.resizable);
        CHECK_FALSE(desc.window.vsync);
        CHECK(std::abs(desc.time.fixedDeltaSeconds - 1.0f / 120.0f) < 1.0e-7f);
        CHECK(desc.time.maxFrameDeltaSeconds == 0.25f);
        CHECK(desc.time.maxFixedStepsPerFrame == 4);
        CHECK(desc.time.timeScale == 1.5f);
        CHECK_FALSE(desc.time.interpolatePhysics);
        CHECK(desc.physics.gravity.y == -3.7f);
        CHECK(desc.physics.maxBodies == 1024);
        CHECK(desc.physicsSection.root()["collision_steps"].as_u64() == 2);
        CHECK(desc.rendering.backend == rhi_backend_choice::VULKAN);
        CHECK(desc.rendering.gpuValidation == gpu_validation_level::GPU_BASED);
        CHECK(desc.audio.backend == audio_backend_choice::MINIAUDIO);
        CHECK(desc.audio.sampleRate == 44100);
        CHECK(desc.audio.deviceName == "Speakers");
        REQUIRE(desc.audio.groups.size() == 2);
        CHECK(desc.audio.groups[1].parent == "music");
        CHECK_FALSE(desc.assets.hotReload);
        CHECK(desc.scripting.gameAssembly.generic_string() == "Scripts/bin/Game.dll");
        CHECK(desc.scripting.exportMode == script_export_mode::SELF_CONTAINED);
        CHECK(desc.scripting.exportDebugSymbols);
        CHECK(desc.layers.size() == 3);
        CHECK(desc.extensions.root()["physics_layers"]["names"][1].as_string() == "player");
        CHECK(desc.extensions.root()["build"].as_string() == "distribution");
        // The unknown top-level key moved into extensions with a warning.
        CHECK(desc.extensions.root()["custom_tool"]["answer"].as_u64() == 42);
        CHECK(logs.contains(core::log_level::WARN, "custom_tool"));
        CHECK(parsed.value().assets_directory().generic_string() == "C:/projects/full/content");
        CHECK(parsed.value().cooked_directory().generic_string() == "C:/projects/full/out/cooked");
    }

    TEST_CASE("project - load reads the file and resolves relative paths against the root") {
        temp_directory directory("engine_project");
        const project loaded = engine_test::write_project(directory.path(), "loaded", "main.scene.json");
        CHECK(loaded.description().name == "loaded");
        CHECK(loaded.root_directory() == std::filesystem::absolute(directory.path()).lexically_normal());
        CHECK(loaded.assets_directory() == loaded.root_directory() / "assets");
        CHECK(loaded.file_path() == loaded.root_directory() / "project.cnjr");
    }

    TEST_CASE("regression - code sweep F190 project in a folder past MAX_PATH is saved, loaded and lists its modules "
      "in the usual form") {
        log_capture logs = {};
        temp_directory directory("engine_project_deep");
        const std::filesystem::path root = directory.deep();
        const project created = engine_test::write_project(
          root,
          "deep",
          "",
          R"("modules": { "search_paths": ["modules"] })"
        );
        CONJURE_REQUIRE_OK(created.save());
        const std::string relative = root.lexically_relative(directory.path()).generic_string();
        CONJURE_REQUIRE_OK(directory.write_text(relative + "/module.json", "{}"));
        CONJURE_REQUIRE_OK(directory.write_text(relative + "/modules/alpha/module.json", "{}"));

        const core::result<project> loaded = project::load(root);
        CONJURE_REQUIRE_OK(loaded);
        CHECK(loaded.value().description().name == "deep");
        CHECK(loaded.value().root_directory() == root);
        const std::vector<project_module_entry> entries = loaded.value().module_manifests();
        REQUIRE(entries.size() == 2);
        CHECK(entries[0].manifestPath == root / "module.json");
        CHECK(entries[1].manifestPath == root / "modules" / "alpha" / "module.json");
        CHECK(loaded.value().to_json().to_string().find('?') == std::string::npos);
    }

    TEST_CASE("project - a selected file keeps its name and root across edits, even with another project beside it") {
        temp_directory directory("engine_project_file");
        const std::string leaf = "Gäst Land.CNJR";
        const auto file = directory.path() / std::filesystem::path(std::u8string(leaf.begin(), leaf.end()));
        CONJURE_REQUIRE_OK(core::json::object({{"name", "Title"}}).write_file(file));
        auto game = project::load(directory.path());
        CONJURE_REQUIRE_OK(game);
        CHECK(game.value().file_path() == file);
        CHECK(game.value().root_directory() == directory.path());
        CONJURE_REQUIRE_OK(directory.write_text("A.cnjr", R"({"name":"Other"})"));
        const auto ambiguous = project::load(directory.path());
        REQUIRE_FALSE(ambiguous.has_value());
        CONJURE_CHECK_ERROR(ambiguous, engine_error::PROJECT_INVALID);
        CHECK(
          ambiguous.get_error().message() ==
          std::format("This folder contains 'A.cnjr' and '{}'. Open one of these files instead of the folder.", leaf)
        );
        CONJURE_REQUIRE_OK(directory.write_text("B.cnjr", R"({"name":"Third"})"));
        const auto three = project::load(directory.path());
        REQUIRE_FALSE(three.has_value());
        CHECK(
          three.get_error().message() ==
          std::format(
            "This folder contains 'A.cnjr', 'B.cnjr', and '{}'. Open one of these files instead of the folder.", leaf
          )
        );
        std::error_code cleared = {};
        REQUIRE(std::filesystem::remove(directory.path() / "B.cnjr", cleared));
        auto chosen = project::load(file);
        CONJURE_REQUIRE_OK(chosen);
        auto edited = chosen.value().reparse(R"({"name":"Another Title"})");
        CONJURE_REQUIRE_OK(edited);
        const project copy = edited.value();
        CONJURE_REQUIRE_OK(copy.save());
        const auto reopened = project::load(file);
        CONJURE_REQUIRE_OK(reopened);
        CHECK(reopened.value().game_name() == "Another Title");
        CHECK_FALSE(std::filesystem::exists(directory.path() / "Another Title.cnjr"));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "project.json"));
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        CHECK_FALSE(copy.save().has_value());
        CONJURE_CHECK_ERROR(project::load(file), engine_error::PROJECT_NOT_FOUND);
        const auto other = project::load(directory.path());
        CONJURE_REQUIRE_OK(other);
        CHECK(other.value().game_name() == "Other");
    }

    TEST_CASE("project - a single source wins beside project.json and only opening warns once") {
        log_capture logs = {};
        temp_directory directory("engine_project_legacy");
        CONJURE_REQUIRE_OK(directory.write_text("project.json", R"({"name":"Old"})"));
        const auto legacy = project::load(directory.path());
        REQUIRE_FALSE(legacy.has_value());
        CONJURE_CHECK_ERROR(legacy, engine_error::PROJECT_INVALID);
        CHECK(legacy.get_error().message().find("Old.cnjr") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(directory.path() / "Old.cnjr"));
        CONJURE_REQUIRE_OK(directory.write_text("New.cnjr", R"({"name":"New"})"));
        CONJURE_REQUIRE_OK(project::locate(directory.path()));
        CONJURE_REQUIRE_OK(project::load(directory.path(), project_parse_warnings::QUIET));
        CHECK(logs.count(core::log_level::WARN) == 0);
        const auto opened = project::load(directory.path());
        CONJURE_REQUIRE_OK(opened);
        CHECK(opened.value().game_name() == "New");
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "New.cnjr"));
        CHECK(logs.contains(core::log_level::WARN, "project.json"));
        CHECK(std::filesystem::is_regular_file(directory.path() / "project.json"));
    }

    TEST_CASE("project - discovery refuses bad files by name, without guessing a sibling") {
        temp_directory directory("engine_project_discovery");
        CONJURE_REQUIRE_OK(directory.write_text("Good.cnjr", R"({"name":"Working"})"));
        SUBCASE("malformed") {
            CONJURE_REQUIRE_OK(directory.write_text("Bad.cnjr", "{"));
            const auto result = project::load(directory.path() / "Bad.cnjr");
            REQUIRE_FALSE(result.has_value());
            CONJURE_CHECK_ERROR(result, engine_error::PROJECT_PARSE_FAILED);
            CHECK(result.get_error().message().find("Bad.cnjr") != std::string::npos);
        }
        SUBCASE("newer version") {
            CONJURE_REQUIRE_OK(directory.write_text("Later.cnjr", R"({"schema_version":999,"name":"Later"})"));
            const auto result = project::load(directory.path() / "Later.cnjr");
            REQUIRE_FALSE(result.has_value());
            CONJURE_CHECK_ERROR(result, engine_error::PROJECT_SCHEMA_TOO_NEW);
            CHECK(result.get_error().message().find("Later.cnjr") != std::string::npos);
        }
        SUBCASE("missing explicit file") {
            CONJURE_CHECK_ERROR(project::load(directory.path() / "Gone.cnjr"), engine_error::PROJECT_NOT_FOUND);
        }
    }

    TEST_CASE("project - a folder opens through a link under the link's own path, and a broken link does not") {
        temp_directory directory("engine_project_link");
        CONJURE_REQUIRE_OK(directory.write_text("real/Game.cnjr", R"({"name":"Linked"})"));
        const auto real = directory.path() / "real";
        const auto link = directory.path() / "link";
        const std::string refused = link_folder(real, link);
        REQUIRE_MESSAGE(refused.empty(), "cannot link a folder: " << refused);
        const auto found = project::locate(link);
        CONJURE_REQUIRE_OK(found);
        CHECK(found.value() == link / "Game.cnjr");
        const auto opened = project::load(link);
        CONJURE_REQUIRE_OK(opened);
        CHECK(opened.value().game_name() == "Linked");
        CHECK(opened.value().root_directory() == link);
        CHECK(opened.value().file_path() == link / "Game.cnjr");
        // A link inside the folder is no project file, whatever it is called.
        const std::string second = link_folder(real, real / "Other.cnjr");
        REQUIRE_MESSAGE(second.empty(), "cannot link a folder: " << second);
        CONJURE_CHECK_ERROR(project::locate(link), core::error_code::IO_FAILURE);
        std::error_code error = {};
        std::filesystem::remove(real / "Other.cnjr", error);
        REQUIRE_FALSE(error);
        REQUIRE(std::filesystem::remove(real / "Game.cnjr", error));
        REQUIRE(std::filesystem::remove(real, error));
        CONJURE_CHECK_ERROR(project::locate(link), core::error_code::IO_FAILURE);
    }

    TEST_CASE("project_file_name - portable names keep their spaces and unsafe ones use the game stem") {
        CHECK(project_file_name("Grid  Sweeper") == "Grid  Sweeper.cnjr");
        CHECK(project_file_name("Cave: Escape") == "Cave Escape.cnjr");
        CHECK(project_file_name("NUL") == "Game NUL.cnjr");
        CHECK(project_file_name(std::string(300, 'a')) == std::string(120, 'a') + ".cnjr");
    }

    TEST_CASE("project - a missing file is PROJECT_NOT_FOUND") {
        temp_directory directory("engine_project_missing");
        CONJURE_CHECK_ERROR(project::load(directory.path() / "absent"), engine_error::PROJECT_NOT_FOUND);
    }

    TEST_CASE("project - malformed JSON is PROJECT_PARSE_FAILED and reports the position") {
        const core::result<project> parsed = project::parse("{ \"name\": \"x\", ", std::filesystem::path("."));
        CONJURE_CHECK_ERROR(parsed, engine_error::PROJECT_PARSE_FAILED);
        CHECK_FALSE(parsed.get_error().message().empty());
    }

    TEST_CASE("project - a newer schema is rejected") {
        CONJURE_CHECK_ERROR(
          project::parse(R"({"schema_version": 99, "name": "x"})", std::filesystem::path(".")),
          engine_error::PROJECT_SCHEMA_TOO_NEW
        );
    }

    TEST_CASE("project - a missing name and wrong types are PROJECT_INVALID") {
        const std::filesystem::path here(".");
        CONJURE_CHECK_ERROR(project::parse(R"({"schema_version": 1})", here), engine_error::PROJECT_INVALID);
        CONJURE_CHECK_ERROR(
          project::parse(R"({"schema_version": 1, "name": "x", "window": { "width": "wide" }})", here),
          engine_error::PROJECT_INVALID
        );
        CONJURE_CHECK_ERROR(
          project::parse(R"({"schema_version": 1, "name": "x", "time": { "fixed_hz": 0 }})", here),
          engine_error::PROJECT_INVALID
        );
        CONJURE_CHECK_ERROR(
          project::parse(R"({"schema_version": 1, "name": "x", "rendering": { "backend": "metal" }})", here),
          engine_error::PROJECT_INVALID
        );
        CONJURE_CHECK_ERROR(project::parse(R"([1, 2])", std::filesystem::path(".")), engine_error::PROJECT_INVALID);
    }

    TEST_CASE("project - unknown keys survive a save and fixed_hz round-trips") {
        log_capture logs = {};
        temp_directory directory("engine_project_save");
        {
            core::result<project> parsed = project::parse(FULL_PROJECT, directory.path());
            CONJURE_REQUIRE_OK(parsed);
            CONJURE_REQUIRE_OK(parsed.value().save());
        }
        const core::result<project> reloaded = project::load(directory.path());
        CONJURE_REQUIRE_OK(reloaded);
        const project_description &desc = reloaded.value().description();
        CHECK(desc.extensions.root()["custom_tool"]["answer"].as_u64() == 42);
        CHECK(desc.extensions.root()["build"].as_string() == "distribution");
        CHECK(std::abs(desc.time.fixedDeltaSeconds - 1.0f / 120.0f) < 1.0e-7f);
        CHECK(desc.physicsSection.root()["collision_steps"].as_u64() == 2);
        CHECK(desc.audio.groups.size() == 2);
        CHECK(desc.layers.size() == 3);
        const core::json::document written = reloaded.value().to_json();
        CHECK(written.root()["time"]["fixed_hz"].as_f64() == 120.0);
        CHECK(written.root()["cooked"].as_bool() == false);
        CHECK(written.root()["assets"]["hot_reload"].as_bool() == false);
        CHECK(written.root()["rendering"]["gpu_validation"].as_string() == "gpu_based");
        CHECK(desc.rendering.gpuValidation == gpu_validation_level::GPU_BASED);
        CHECK_FALSE(logs.contains(core::log_level::WARN, "'assets'"));
    }

    TEST_CASE("project - gpu_validation reads the three level names and the boolean of older projects") {
        // Before code sweep F458 the key was a boolean and true turned on GPU-based validation as well.
        struct sample {
            std::string_view json = {};
            gpu_validation_level level = gpu_validation_level::OFF;
        };
        const std::array<sample, 6> samples = {{
            {R"("off")", gpu_validation_level::OFF},
            {R"("debug_layer")", gpu_validation_level::DEBUG_LAYER},
            {R"("gpu_based")", gpu_validation_level::GPU_BASED},
            {R"("Debug_Layer")", gpu_validation_level::DEBUG_LAYER},
            {"true", gpu_validation_level::GPU_BASED},
            {"false", gpu_validation_level::OFF},
        }};
        for (const sample &entry : samples) {
            CAPTURE(entry.json);
            const std::string text =
              std::format(R"({{"schema_version": 1, "name": "v", "rendering": {{"gpu_validation": {}}}}})", entry.json);
            const core::result<project> parsed = project::parse(text, std::filesystem::path("."));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().description().rendering.gpuValidation == entry.level);
            // to_json writes the name, which reads back as the same level.
            const core::json::document written = parsed.value().to_json();
            CHECK(written.root()["rendering"]["gpu_validation"].as_string() == to_string(entry.level));
            const std::string writtenText = core::json::to_string(written.root());
            const core::result<project> reread = project::parse(writtenText, std::filesystem::path("."));
            CONJURE_REQUIRE_OK(reread);
            CHECK(reread.value().description().rendering.gpuValidation == entry.level);
        }

        SUBCASE("an absent key is OFF, the level of a section built by hand") {
            const core::result<project> bare = project::parse(
              R"({"schema_version": 1, "name": "bare", "rendering": {"enabled": true}})",
              std::filesystem::path(".")
            );
            CONJURE_REQUIRE_OK(bare);
            CHECK(bare.value().description().rendering.gpuValidation == gpu_validation_level::OFF);
        }
        SUBCASE("an unknown name or another type is PROJECT_INVALID naming the key") {
            const std::array<std::string_view, 5> refused = {R"("gpu")", R"("debug")", R"("")", "1", "null"};
            for (const std::string_view json : refused) {
                CAPTURE(json);
                const std::string text =
                  std::format(R"({{"schema_version": 1, "name": "v", "rendering": {{"gpu_validation": {}}}}})", json);
                const core::result<project> parsed = project::parse(text, std::filesystem::path("."));
                CONJURE_CHECK_ERROR(parsed, engine_error::PROJECT_INVALID);
                REQUIRE_FALSE(parsed.has_value());
                CHECK(parsed.get_error().message().find("rendering/gpu_validation") != std::string::npos);
            }
        }
    }

    TEST_CASE("project - apply_to only raises the GPU validation level") {
        // A saved project always names a level, usually OFF, so the project raises the build default and never
        // lowers it; --gpu-validation lowers it for one run (test_application_desc.cpp).
        struct sample {
            gpu_validation_level configured = gpu_validation_level::OFF;
            gpu_validation_level project = gpu_validation_level::OFF;
            gpu_validation_level merged = gpu_validation_level::OFF;
        };
        const std::array<sample, 5> samples = {{
            {gpu_validation_level::DEBUG_LAYER, gpu_validation_level::OFF, gpu_validation_level::DEBUG_LAYER},
            {gpu_validation_level::DEBUG_LAYER, gpu_validation_level::GPU_BASED, gpu_validation_level::GPU_BASED},
            {gpu_validation_level::OFF, gpu_validation_level::DEBUG_LAYER, gpu_validation_level::DEBUG_LAYER},
            {gpu_validation_level::GPU_BASED, gpu_validation_level::DEBUG_LAYER, gpu_validation_level::GPU_BASED},
            {gpu_validation_level::OFF, gpu_validation_level::OFF, gpu_validation_level::OFF},
        }};
        for (const sample &entry : samples) {
            CAPTURE(to_string(entry.configured));
            CAPTURE(to_string(entry.project));
            const std::string text = std::format(
              R"({{"schema_version": 1, "name": "v", "rendering": {{"gpu_validation": "{}"}}}})",
              to_string(entry.project)
            );
            const core::result<project> parsed = project::parse(text, std::filesystem::path("."));
            CONJURE_REQUIRE_OK(parsed);
            // Headless or not: the level is merged in both cases (the headless guard of apply_to does not cover it).
            engine_config interactive = engine_config::defaults();
            interactive.rendering.gpuValidation = entry.configured;
            parsed.value().apply_to(interactive);
            CHECK(interactive.rendering.gpuValidation == entry.merged);
            engine_config headless = engine_config::headless_defaults();
            headless.rendering.gpuValidation = entry.configured;
            parsed.value().apply_to(headless);
            CHECK(headless.rendering.gpuValidation == entry.merged);
        }
    }

    TEST_CASE("project - the audio device is the key \"device\" in the file and deviceName in the section") {
        // The section was renamed (code sweep F626); the file format was not.
        core::result<project> parsed = project::parse(FULL_PROJECT, std::filesystem::path("."));
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().description().audio.deviceName == "Speakers");

        parsed.value().description().audio.deviceName = "Headset";
        const core::json::document written = parsed.value().to_json();
        CHECK(written.root()["audio"]["device"].as_string() == "Headset");
        CHECK_FALSE(written.root()["audio"]["device_name"].is_valid());
        CHECK_FALSE(written.root()["audio"]["deviceName"].is_valid());

        engine_config config = engine_config::defaults();
        parsed.value().apply_to(config);
        CHECK(config.audio.deviceName == "Headset");

        // A wrong type is refused under the name the file uses.
        const core::result<project> wrong = project::parse(
          R"({"schema_version": 1, "name": "wrong", "audio": {"device": 7}})",
          std::filesystem::path(".")
        );
        CONJURE_CHECK_ERROR(wrong, engine_error::PROJECT_INVALID);
    }

    TEST_CASE("project - the assets section defaults to hot reload on and rejects a non-boolean") {
        const core::result<project> bare = project::parse(
          R"({"schema_version": 1, "name": "bare"})",
          std::filesystem::path(".")
        );
        CONJURE_REQUIRE_OK(bare);
        CHECK(bare.value().description().assets.hotReload);
        const core::result<project> bad = project::parse(
          R"({"schema_version": 1, "name": "bad", "assets": {"hot_reload": 1}})",
          std::filesystem::path(".")
        );
        CONJURE_CHECK_ERROR(bad, engine_error::PROJECT_INVALID);

        // Schema 1 reserves "assets": an unknown member of the section parses (no error, no WARN) and is dropped by
        // to_json like the unknown members of every other section; only a top-level unknown key reaches extensions.
        log_capture logs = {};
        const core::result<project> extra = project::parse(
          R"({"schema_version": 1, "name": "extra", "assets": {"hot_reload": false, "cache_dir": ".cache"}})",
          std::filesystem::path(".")
        );
        CONJURE_REQUIRE_OK(extra);
        CHECK_FALSE(extra.value().description().assets.hotReload);
        CHECK_FALSE(logs.contains(core::log_level::WARN, "cache_dir"));
        const core::json::document written = extra.value().to_json();
        CHECK(written.root()["assets"]["hot_reload"].as_bool() == false);
        CHECK_FALSE(written.root()["assets"]["cache_dir"].is_valid());
        CHECK_FALSE(written.root()["extensions"]["assets"].is_valid());
        CHECK_FALSE(written.root()["extensions"]["cache_dir"].is_valid());
    }

    TEST_CASE("project - a file without an icon saves without one") {
        const core::result<project> bare =
          project::parse(R"({"schema_version": 1, "name": "bare"})", std::filesystem::path("."));
        CONJURE_REQUIRE_OK(bare);
        CHECK(bare.value().description().icon.empty());
        CHECK_FALSE(bare.value().to_json().root().contains("icon"));
    }

    TEST_CASE("project - icon parses, treats \"\" as none, and round-trips, and another tool's stays in extensions") {
        const auto parse_icon = [](std::string_view icon) {
            const std::string text = std::format(R"({{"schema_version": 1, "name": "x", "icon": {}}})", icon);
            return project::parse(text, std::filesystem::path("."));
        };
        const log_capture logs = {};
        // The file is not looked for: a picture deleted since the last save leaves the project loadable.
        const core::result<project> named = parse_icon(R"("assets://textures//brand/../logo.png")");
        CONJURE_REQUIRE_OK(named);
        CHECK(named.value().description().icon == "assets://textures/logo.png");
        CHECK_FALSE(named.value().description().extensions.root().contains("icon"));
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(named.value().to_json().root()["icon"].as_string() == "assets://textures/logo.png");
        const core::result<project> reread = reparse(named.value());
        CONJURE_REQUIRE_OK(reread);
        CHECK(reread.value().description().icon == "assets://textures/logo.png");

        const core::result<project> none = parse_icon(R"("")");
        CONJURE_REQUIRE_OK(none);
        CHECK(none.value().description().icon.empty());
        CHECK_FALSE(none.value().to_json().root().contains("icon"));

        // A file may have used the key before it meant anything here. It opens as it did: the member is an unknown
        // one, kept in extensions with one WARN.
        for (const std::string_view refused : {
               "7", R"("textures/logo.png")", R"("assets://")", R"("assets://../logo.png")", R"("assets:///logo.png")",
               R"("assets://C:/logo.png")"
             }) {
            CAPTURE(refused);
            log_capture opening = {};
            const core::result<project> parsed = parse_icon(refused);
            CONJURE_REQUIRE_OK(parsed);
            CHECK(opening.count(core::log_level::WARN) == 1);
            CHECK(opening.contains(core::log_level::WARN, "icon: "));
            CHECK(parsed.value().description().icon.empty());
            const core::json::document written = parsed.value().to_json();
            CHECK_FALSE(written.root().contains("icon"));
            const core::result<core::json::document> given = core::json::document::parse(refused);
            CONJURE_REQUIRE_OK(given);
            CHECK(written.root()["extensions"]["icon"] == given.value().root());
            const core::result<project> saved = reparse(parsed.value());
            CONJURE_REQUIRE_OK(saved);
            CHECK(saved.value().to_json().root()["extensions"]["icon"] == given.value().root());
            CONJURE_CHECK_ERROR(project::read_icon(given.value().root()), engine_error::PROJECT_INVALID);
        }
    }

    TEST_CASE("project - assets.always_include is a list of asset paths that survives a save") {
        const auto parse_list = [](std::string_view list) {
            const std::string text =
              std::format(R"({{"schema_version": 1, "name": "x", "assets": {{"always_include": {}}}}})", list);
            return project::parse(text, std::filesystem::path("."));
        };
        const core::result<project> bare =
          project::parse(R"({"schema_version": 1, "name": "bare"})", std::filesystem::path("."));
        CONJURE_REQUIRE_OK(bare);
        CHECK(bare.value().description().alwaysInclude.empty());
        // Written also when it is empty, so that Project Settings shows the row.
        const core::json::document empty = bare.value().to_json();
        CHECK(empty.root()["assets"]["always_include"].is_array());
        CHECK(empty.root()["assets"]["always_include"].size() == 0);

        const core::result<project> listed =
          parse_list(R"(["assets://scenes/bonus.scene.json", "engine://fonts//inter/./inter.font.json"])");
        CONJURE_REQUIRE_OK(listed);
        const std::vector<std::string> expected = {
          "assets://scenes/bonus.scene.json", "engine://fonts/inter/inter.font.json"
        };
        CHECK(listed.value().description().alwaysInclude == expected);
        const core::result<project> reread = reparse(listed.value());
        CONJURE_REQUIRE_OK(reread);
        CHECK(reread.value().description().alwaysInclude == expected);

        for (const std::string_view refused : {
               R"("assets://scenes/bonus.scene.json")", R"([7])", R"([""])", R"(["scenes/bonus.scene.json"])",
               R"(["assets://"])", R"(["assets://../secret.txt"])", R"(["assets:///etc/hosts"])"
             }) {
            CAPTURE(refused);
            const core::result<project> parsed = parse_list(refused);
            CONJURE_CHECK_ERROR(parsed, engine_error::PROJECT_INVALID);
            CHECK(parsed.get_error().message().find("assets/always_include") != std::string::npos);
        }
        // An entry with no text to look for is named by its place.
        for (const std::string_view broken : {"null", R"("")"}) {
            CAPTURE(broken);
            const core::result<project> parsed =
              parse_list(std::format(R"(["assets://a.bytes", "assets://b.bytes", {}])", broken));
            CONJURE_CHECK_ERROR(parsed, engine_error::PROJECT_INVALID);
            CHECK(parsed.get_error().message().find("entry 3 of the list") != std::string::npos);
        }
    }

    TEST_CASE("project - window.aspect_ratio fills by default, takes any ratio, is always written, refuses the rest") {
        const auto parse_window = [](std::string_view window) {
            const std::string text =
              std::format(R"({{"schema_version": 1, "name": "ratio", "window": {{{}}}}})", window);
            return project::parse(text, std::filesystem::path("."));
        };
        const core::result<project> older = parse_window(R"("width": 640)");
        CONJURE_REQUIRE_OK(older);
        CHECK(older.value().description().window.aspectRatio.fills());
        CHECK(older.value().to_json().root()["window"]["aspect_ratio"].as_string() == "fill");

        const core::result<project> framed = parse_window(R"("aspect_ratio": "5:4")");
        CONJURE_REQUIRE_OK(framed);
        CHECK(framed.value().description().window.aspectRatio == aspect_ratio{5, 4});
        CHECK(framed.value().to_json().root()["window"]["aspect_ratio"].as_string() == "5:4");
        const core::result<project> again = reparse(framed.value());
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value().description().window == framed.value().description().window);

        // A headless run frames its picture too, so a captured frame looks as the game does.
        for (engine_config config : {engine_config::defaults(), engine_config::headless_defaults()}) {
            framed.value().apply_to(config);
            CHECK(config.window.aspectRatio == aspect_ratio{5, 4});
        }

        for (const std::string_view refused : {R"("wide")", R"("")", R"("0:9")", "1.5", "null", "true"}) {
            CAPTURE(refused);
            const core::result<project> bad = parse_window(std::format(R"("aspect_ratio": {})", refused));
            CONJURE_CHECK_ERROR(bad, engine_error::PROJECT_INVALID);
            CHECK(bad.get_error().message().find("aspect_ratio") != std::string_view::npos);
        }
    }

    TEST_CASE("project - startup_problems names what a start with a window refuses, a part at a time") {
        const auto problems_of = [](std::string_view members) {
            const core::result<project> parsed = project::parse(
              std::format(R"({{"schema_version": 1, "name": "problems"{}{}}})", members.empty() ? "" : ", ", members),
              std::filesystem::path(".")
            );
            REQUIRE_MESSAGE(parsed.has_value(), describe_error(parsed));
            return parsed.value().startup_problems();
        };
        using enum startup_check;
        CHECK(problems_of("").empty());
        CHECK(problems_of(R"("window": {"width": 1, "height": 1}, "time": {"fixed_hz": 10})").empty());

        // The window's size and the null device count although this run has no window.
        struct sample {
            std::string_view members = {};
            std::string_view named = {};
        };
        const std::array<sample, 8> refused = {{
            {R"("window": {"height": 0})", "window"},
            {R"("rendering": {"backend": "null"})", "rendering.backend"},
            {R"("time": {"max_fixed_steps_per_frame": 0})", "time.maxFixedStepsPerFrame"},
            {R"("time": {"time_scale": -1})", "time.timeScale"},
            {R"("time": {"fixed_hz": 5})", "time.maxFrameDeltaSeconds"},
            {R"("time": {"max_frame_delta_seconds": 0.001})", "time.maxFrameDeltaSeconds"},
            {R"("time": {"forced_frame_delta_seconds": 1})", "time.forcedFrameDeltaSeconds"},
            {R"("audio": {"master_gain": -1})", "audio.masterGain"},
        }};
        for (const sample &entry : refused) {
            CAPTURE(entry.members);
            const std::vector<startup_problem> problems = problems_of(entry.members);
            REQUIRE(problems.size() == 1);
            CHECK(problems[0].check == CONFIGURATION);
            CHECK(problems[0].message.starts_with("the project would not open: "));
            CHECK(problems[0].message.find(entry.named) != std::string::npos);
        }
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        for (const std::string_view members : {
          std::string_view(R"("physics": {"max_bodies": 0})"),
          std::string_view(R"("physics": {"gravity": [0, -2000, 0]})"),
          std::string_view(R"("physics": {"collision_steps": 0})"),
        }) {
            CAPTURE(members);
            const std::vector<startup_problem> problems = problems_of(members);
            REQUIRE(problems.size() == 1);
            CHECK(problems[0].check == PHYSICS);
            CHECK(problems[0].message.starts_with("the project would not open: "));
        }
        // Nothing reads the limits of a physics that is off.
        CHECK(problems_of(R"("physics": {"enabled": false, "max_bodies": 0})").empty());
#endif
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        for (const std::string_view members : {
          std::string_view(R"("audio": {"sample_rate": 1})"),
          std::string_view(R"("audio": {"doppler_factor": -1})"),
          std::string_view(R"("audio": {"speed_of_sound": 0})"),
          std::string_view(R"("audio": {"groups": [{"name": "Music"}, {"name": "Music"}]})"),
        }) {
            CAPTURE(members);
            const std::vector<startup_problem> problems = problems_of(members);
            REQUIRE(problems.size() == 1);
            CHECK(problems[0].check == AUDIO);
            CHECK(problems[0].message.starts_with("the game would have no sound: "));
        }
        CHECK(problems_of(R"("audio": {"enabled": false, "sample_rate": 1})").empty());
        CHECK(problems_of(R"("window": {"width": 0}, "audio": {"sample_rate": 1})").size() == 2);
#endif
    }

    TEST_CASE("project - apply_to copies the project settings and honours headless") {
        core::result<project> parsed = project::parse(FULL_PROJECT, std::filesystem::path("."));
        CONJURE_REQUIRE_OK(parsed);

        engine_config interactive = engine_config::defaults();
        parsed.value().apply_to(interactive);
        CHECK(interactive.window.width == 1920);
        CHECK(interactive.rendering.backend == rhi_backend_choice::VULKAN);
        CHECK(interactive.audio.backend == audio_backend_choice::MINIAUDIO);
        CHECK(interactive.scripting.enabled);
        CHECK_FALSE(interactive.assets.hotReload);
        CHECK(interactive.scripting.exportMode == script_export_mode::SELF_CONTAINED);
        CHECK(interactive.startupSceneOverride.generic_string() == "levels/main.scene.json");
        CHECK(interactive.modules.required == std::vector<std::string>{"com.studio.core"});

        engine_config headless = engine_config::headless_defaults();
        parsed.value().apply_to(headless);
        CHECK(headless.window.width == 1280);
        CHECK(headless.rendering.backend == rhi_backend_choice::NULL_DEVICE);
        CHECK(headless.audio.backend == audio_backend_choice::NULL_DEVICE);
        CHECK_FALSE(headless.scripting.enabled);
        CHECK(headless.time.forcedFrameDeltaSeconds == 1.0f / 60.0f);

        // A project asking for hot reload never switches the watcher on under headless (D8, 09 item 15a).
        core::result<project> watching = project::parse(
          R"({"schema_version": 1, "name": "watching", "assets": {"hot_reload": true}})",
          std::filesystem::path(".")
        );
        CONJURE_REQUIRE_OK(watching);
        engine_config headlessWatching = engine_config::headless_defaults();
        watching.value().apply_to(headlessWatching);
        CHECK_FALSE(headlessWatching.assets.hotReload);
        engine_config interactiveWatching = engine_config::defaults();
        interactiveWatching.assets.hotReload = false;
        watching.value().apply_to(interactiveWatching);
        CHECK(interactiveWatching.assets.hotReload);
        CHECK(std::abs(headless.time.fixedDeltaSeconds - 1.0f / 120.0f) < 1.0e-7f);

        engine_config overridden = engine_config::defaults();
        overridden.startupSceneOverride = "other.scene.json";
        parsed.value().apply_to(overridden);
        CHECK(overridden.startupSceneOverride.generic_string() == "other.scene.json");
    }

    TEST_CASE("project - a headless apply keeps the forced delta within the frame clamp") {
        // The headless 1/60 forced delta is above this project's 1/120 clamp: apply_to lowers it to the clamp,
        // the delta begin_frame would have used anyway, so the configuration still validates.
        const core::result<project> parsed = project::parse(
          R"({"schema_version": 1, "name": "fast", "time": {"fixed_hz": 240, "max_frame_delta_seconds": 0.008333333}})",
          std::filesystem::path(".")
        );
        CONJURE_REQUIRE_OK(parsed);
        engine_config headless = engine_config::headless_defaults();
        parsed.value().apply_to(headless);
        CHECK(headless.time.maxFrameDeltaSeconds == 0.008333333f);
        CHECK(headless.time.forcedFrameDeltaSeconds == headless.time.maxFrameDeltaSeconds);
        CONJURE_CHECK_OK(headless.validate());
    }

    TEST_CASE("project - saved floats are the shortest decimal that reads back as the same f32") {
        const core::result<project> parsed = project::parse(
          R"({"schema_version":1,"name":"x","time":{"max_frame_delta_seconds":0.1},"physics":{"gravity":[0,-9.81,0]}})",
          std::filesystem::path(".")
        );
        CONJURE_REQUIRE_OK(parsed);
        const std::string text = parsed.value().to_json().to_string();
        CHECK(text.find("0.1") != std::string::npos);
        CHECK(text.find("-9.81") != std::string::npos);
        CHECK(text.find("0.10000000149011612") == std::string::npos);
        CHECK(text.find("-9.8100004196167") == std::string::npos);

        const core::result<project> reread = project::parse(text, std::filesystem::path("."));
        CONJURE_REQUIRE_OK(reread);
        CHECK(reread.value().description().time.maxFrameDeltaSeconds == 0.1f);
        CHECK(reread.value().description().physics.gravity.y == -9.81f);
    }

    TEST_CASE("project - a vec3 component outside the f32 range is PROJECT_INVALID") {
        CONJURE_CHECK_ERROR(
          project::parse(
            R"({"schema_version": 1, "name": "x", "physics": {"gravity": [0, -1e39, 0]}})",
            std::filesystem::path(".")
          ),
          engine_error::PROJECT_INVALID
        );
        const core::result<project> earthly = project::parse(
          R"({"schema_version": 1, "name": "x", "physics": {"gravity": [0, -9.81, 0]}})",
          std::filesystem::path(".")
        );
        CONJURE_REQUIRE_OK(earthly);
        CHECK(earthly.value().description().physics.gravity.y == -9.81f);
    }

    TEST_CASE("project - an unknown top-level key never replaces the same member of extensions") {
        log_capture logs = {};
        const core::result<project> parsed = project::parse(
          R"({"schema_version": 1, "name": "g", "extensions": {"build": "dist"}, "build": 123})",
          std::filesystem::path(".")
        );
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().description().extensions.root()["build"].as_string() == "dist");
        CHECK(logs.contains(core::log_level::WARN, "'build'"));
        const core::json::document written = parsed.value().to_json();
        CHECK(written.root()["extensions"]["build"].as_string() == "dist");
    }

    TEST_CASE("project - a quiet parse logs none of the parse's WARNs and gives the same project") {
        // Every case parse() reports: an unknown top-level key, one that extensions already holds, a source
        // project's runtime_components and a legacy rendering.anti_aliasing.
        constexpr std::string_view WARNED_PROJECT = R"({
          "schema_version": 1,
          "name": "quiet",
          "my_tool": {"level": 3},
          "build": 123,
          "extensions": {"build": "dist"},
          "runtime_components": [],
          "rendering": {"anti_aliasing": {"msaa": 4}}
        })";
        const std::filesystem::path root(".");
        log_capture logged = {};
        const core::result<project> loud = project::parse(WARNED_PROJECT, root);
        CONJURE_REQUIRE_OK(loud);
        CHECK(logged.count(core::log_level::WARN) == 4);

        log_capture quietLogs = {};
        const core::result<project> quiet = project::parse(WARNED_PROJECT, root, project_parse_warnings::QUIET);
        CONJURE_REQUIRE_OK(quiet);
        CHECK(quietLogs.count(core::log_level::WARN) == 0);
        CHECK(quiet.value().to_json() == loud.value().to_json());
        CHECK(quiet.value().description().extensions.root()["my_tool"]["level"].as_u64() == 3);
        CHECK(quiet.value().description().extensions.root()["build"].as_string() == "dist");
    }

    TEST_CASE("regression - code sweep W3-RS-L2 rendering.defaults and unknown keys survive to_json and save") {
        // to_json used to write a fresh rendering object of the three engine keys, so a save (and project.set_settings,
        // and the cooked export, which write the same document) dropped the project's rendering defaults.
        log_capture logs = {};
        temp_directory directory("engine_project_rendering_defaults");
        constexpr std::string_view RENDERING = R"("rendering": {"defaults": {"post_process": {"tonemap": "agx",
          "bloom_intensity": 0.06, "future_key": [1, 2]}, "ssao": {"radius": 0.75}}, "enabled": true,
          "backend": "null", "studio_note": "kept"})";
        const project written = engine_test::write_project(directory.path(), "kept", {}, RENDERING);
        const core::json::value section = written.description().renderingSection.root();
        REQUIRE(section.is_object());
        const core::json::document defaults = core::json::document::from_value(section["defaults"]);
        CHECK(defaults.root()["post_process"]["tonemap"].as_string() == "agx");

        SUBCASE("to_json and parse again") {
            const core::json::document document = written.to_json();
            CHECK(core::json::document::from_value(document.root()["rendering"]["defaults"]) == defaults);
            CHECK(document.root()["rendering"]["studio_note"].as_string() == "kept");
            const core::result<project> reparsed =
              project::parse(core::json::to_string(document.root()), written.root_directory());
            CONJURE_REQUIRE_OK(reparsed);
            const core::json::value again = reparsed.value().description().renderingSection.root();
            CHECK(core::json::document::from_value(again["defaults"]) == defaults);
            CHECK(again["studio_note"].as_string() == "kept");
        }
        SUBCASE("save and load") {
            CONJURE_REQUIRE_OK(written.save());
            const core::result<project> reloaded = project::load(directory.path());
            CONJURE_REQUIRE_OK(reloaded);
            const core::json::value again = reloaded.value().description().renderingSection.root();
            CHECK(core::json::document::from_value(again["defaults"]) == defaults);
            CHECK(again["studio_note"].as_string() == "kept");
            CHECK(reloaded.value().description().rendering.backend == rhi_backend_choice::NULL_DEVICE);
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("project - the engine's rendering keys are written over the raw rendering section") {
        // The section as the file had it says one thing, the parsed (and since edited) settings another: the
        // settings win, keep their place in the section, and the other members stay.
        const core::result<project> parsed = project::parse(
          R"({"schema_version": 1, "name": "o", "rendering": {"gpu_validation": "debug_layer", "enabled": false,
              "defaults": {"ssao": {"enabled": false}}}})",
          std::filesystem::path(".")
        );
        CONJURE_REQUIRE_OK(parsed);
        project edited = parsed.value();
        edited.description().rendering.enabled = true;
        edited.description().rendering.gpuValidation = gpu_validation_level::OFF;
        edited.description().rendering.backend = rhi_backend_choice::VULKAN;
        const core::json::document document = edited.to_json();
        const core::json::value rendering = document.root()["rendering"];
        CHECK(rendering["enabled"].as_bool());
        CHECK(rendering["gpu_validation"].as_string() == "off");
        CHECK(rendering["backend"].as_string() == to_string(rhi_backend_choice::VULKAN));
        CHECK_FALSE(rendering["defaults"]["ssao"]["enabled"].as_bool());
        std::vector<std::string_view> keys = {};
        for (const core::json::member entry : rendering.members()) {
            keys.push_back(entry.key);
        }
        CHECK(keys == std::vector<std::string_view>{"gpu_validation", "enabled", "defaults", "backend"});

        SUBCASE("a section that is not an object is replaced by one with the engine's keys") {
            edited.description().renderingSection = core::json::document{};
            const core::json::document rebuilt = edited.to_json();
            CHECK(rebuilt.root()["rendering"].is_object());
            CHECK(rebuilt.root()["rendering"]["enabled"].as_bool());
            CHECK_FALSE(rebuilt.root()["rendering"].contains("defaults"));
        }
    }

    TEST_CASE("project - a project without a rendering section writes no rendering defaults") {
        const core::result<project> parsed =
          project::parse(R"({"schema_version": 1, "name": "bare"})", std::filesystem::path("."));
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().description().renderingSection.root().is_object());
        CHECK(parsed.value().description().renderingSection.root().size() == 0);
        const core::json::document document = parsed.value().to_json();
        const core::json::value rendering = document.root()["rendering"];
        REQUIRE(rendering.is_object());
        CHECK(rendering.size() == 3);
        CHECK(rendering.contains("enabled"));
        CHECK(rendering.contains("backend"));
        CHECK(rendering.contains("gpu_validation"));
        // The anti-aliasing group is a rendering default like the others: written only when the project has it.
        CHECK_FALSE(rendering.contains("anti_aliasing"));
        CHECK_FALSE(rendering.contains("defaults"));
    }

    TEST_CASE("project - parse keeps rendering.defaults without checking it") {
        // The project knows no renderer type: the renderer subsystem and the export check the defaults.
        log_capture logs = {};
        const std::array<std::string_view, 3> unchecked = {
            R"({"ssao": {"radius": "wide"}})",
            R"({"post_process": {"bloom_intensity": 1000}, "fog": {}})",
            "42",
        };
        for (const std::string_view defaults : unchecked) {
            CAPTURE(defaults);
            const std::string text =
              std::format(R"({{"schema_version": 1, "name": "u", "rendering": {{"defaults": {}}}}})", defaults);
            const core::result<project> parsed = project::parse(text, std::filesystem::path("."));
            CONJURE_REQUIRE_OK(parsed);
            const core::result<core::json::document> expected = core::json::document::parse(defaults);
            CONJURE_REQUIRE_OK(expected);
            const core::json::value kept = parsed.value().description().renderingSection.root()["defaults"];
            CHECK(core::json::document::from_value(kept) == expected.value());
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("project - a root given with a trailing separator names the game module after its folder") {
        temp_directory directory("engine_project_trailing");
        const project written = engine_test::write_project(directory.path(), "trailing");
        CHECK(written.description().name == "trailing");
        CONJURE_REQUIRE_OK(directory.write_text("module.json", "{}"));

        const core::result<project> loaded = project::load(directory.path() / "");
        CONJURE_REQUIRE_OK(loaded);
        CHECK(loaded.value().root_directory().filename() == directory.path().filename());
        const std::vector<project_module_entry> entries = loaded.value().module_manifests();
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].name == directory.path().filename().generic_string());
    }

    TEST_CASE("project - the cooked flag and root are read") {
        const core::result<project> parsed = project::parse(
          R"({"schema_version": 1, "name": "shipped", "cooked": true, "cooked_root": "cooked"})",
          std::filesystem::path("D:/game")
        );
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().description().cooked);
        CHECK(parsed.value().cooked_directory().generic_string() == "D:/game/cooked");
    }

    TEST_CASE("project - module_manifests lists the game module and the search path children") {
        temp_directory directory("engine_project_modules");
        const project loaded = engine_test::write_project(
          directory.path(),
          "with_modules",
          "",
          R"("modules": { "search_paths": ["modules"], "required": ["beta"] })"
        );
        CONJURE_REQUIRE_OK(directory.write_text("module.json", "{}"));
        std::filesystem::create_directories(directory.path() / "modules" / "alpha");
        std::filesystem::create_directories(directory.path() / "modules" / "beta");
        std::filesystem::create_directories(directory.path() / "modules" / "no_manifest");
        CONJURE_REQUIRE_OK(directory.write_text("modules/alpha/module.json", "{}"));
        CONJURE_REQUIRE_OK(directory.write_text("modules/beta/module.json", "{}"));

        const std::vector<project_module_entry> entries = loaded.module_manifests();
        REQUIRE(entries.size() == 3);
        CHECK(entries[0].required);
        CHECK(entries[0].manifestPath == loaded.root_directory() / "module.json");
        CHECK(entries[1].name == "alpha");
        CHECK_FALSE(entries[1].required);
        CHECK(entries[2].name == "beta");
        CHECK(entries[2].required);
    }

    TEST_CASE("regression - linux port 1 a scheme-qualified startup scene is written back with its scheme") {
        // On POSIX the generic form of "assets://levels/main.scene.json" collapses the scheme's "//", which
        // to_json wrote into project.json as "assets:/levels/main.scene.json".
        temp_directory directory("engine_project_scheme_scene");
        std::string text(FULL_PROJECT);
        constexpr std::string_view RELATIVE_SCENE = "\"levels/main.scene.json\"";
        const usize at = text.find(RELATIVE_SCENE);
        REQUIRE(at != std::string::npos);
        text.replace(at, RELATIVE_SCENE.size(), "\"assets://levels/main.scene.json\"");
        const core::result<project> parsed = project::parse(text, directory.path());
        CONJURE_REQUIRE_OK(parsed);
        const core::json::document written = parsed.value().to_json();
        CHECK(written.root()["startup_scene"].as_string() == "assets://levels/main.scene.json");
    }

    TEST_CASE("project - UTF-8 names round trip through project paths and a qualified startup scene") {
        constexpr std::string_view source = R"({
          "name":"City", "schema_version":1, "cooked":true,
          "assets_root":"\u6771/assets", "cooked_root":"\u6771/cooked",
          "startup_scene":"assets://\u6771/room.scene.json",
          "scripting":{"assembly":"\u6771/Game.dll"},
          "modules":{"search_paths":["\u6771/plugins"]},
          "runtime_components":[
            {"component":"game_module","file":"\u6771/g.dll","identity":"fnv1a64:0123456789abcdef"}
          ]
        })";
        const auto parsed = project::parse(source, ".");
        CONJURE_REQUIRE_OK(parsed);
        const auto reread = reparse(*parsed);
        CONJURE_REQUIRE_OK(reread);
        const auto &desc = reread->description();
        CHECK(desc.assetsRoot == std::filesystem::path(u8"\u6771/assets"));
        CHECK(desc.cookedRoot == std::filesystem::path(u8"\u6771/cooked"));
        CHECK(desc.scripting.gameAssembly == std::filesystem::path(u8"\u6771/Game.dll"));
        REQUIRE(desc.modules.searchPaths.size() == 1);
        CHECK(desc.modules.searchPaths.front() == std::filesystem::path(u8"\u6771/plugins"));
        REQUIRE(desc.runtimeComponents.has_value());
        REQUIRE(desc.runtimeComponents->size() == 1);
        CHECK(desc.runtimeComponents->front().file == std::filesystem::path(u8"\u6771/g.dll"));
        constexpr std::string_view startup = "assets://\xE6\x9D\xB1/room.scene.json";
        CHECK(engine::detail::startup_scene_asset_path(desc.startupScene) == startup);
        CHECK(reread->to_json().root()["startup_scene"].as_string() == startup);
        CHECK(engine::detail::startup_scene_asset_path(std::filesystem::path(u8"\u6771/room.scene.json")) == startup);
    }

    TEST_CASE("generic_path_text - keeps a scheme's slashes, normalises the rest and leaves other paths generic") {
        const auto text_of = [](std::string_view given) {
            return engine::detail::generic_path_text(std::filesystem::path(given));
        };
        CHECK(text_of("assets://a//b") == "assets://a/b");
        CHECK(text_of("assets://levels/./main.scene.json") == "assets://levels/main.scene.json");
        CHECK(text_of("levels/main.scene.json") == "levels/main.scene.json");
        CHECK(text_of("assets") == "assets");
        CHECK(text_of("").empty());
        // A scheme mount_table::split rejects is not a scheme: the text is only put in generic form.
        CHECK(text_of("a b://c") == std::filesystem::path("a b://c").generic_string());
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CHECK(text_of("levels\\x") == "levels/x");
            CHECK(text_of("assets://levels\\x") == "assets://levels/x");
        }
    }

    TEST_CASE("startup_scene_asset_path - a scheme-qualified scene as given, anything else under assets://") {
        const auto asset_path_of = [](std::string_view given) {
            return engine::detail::startup_scene_asset_path(std::filesystem::path(given));
        };
        CHECK(asset_path_of("assets://levels/main.scene.json") == "assets://levels/main.scene.json");
        CHECK(asset_path_of("levels/main.scene.json") == "assets://levels/main.scene.json");
        CHECK(asset_path_of("/levels/../levels/main.scene.json") == "assets://levels/main.scene.json");
    }

    TEST_CASE(
      "regression - code sweep W3-AA-L8 a project saved with rendering.anti_aliasing loads into "
      "rendering.defaults.anti_aliasing"
    ) {
        // Anti-aliasing joined the rendering defaults (anti-aliasing design 2.5): a project saved before keeps its
        // values, read where the renderer reads the group, and is written with the group in its new home only.
        log_capture logs = {};
        const core::result<project> parsed =
          parse_rendering(R"("anti_aliasing": {"msaa": 4, "post": "fxaa", "fxaa_subpixel": 0.25})");
        CONJURE_REQUIRE_OK(parsed);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(
          logs.contains(core::log_level::WARN, "rendering.anti_aliasing is read as rendering.defaults.anti_aliasing")
        );
        const core::json::value section = parsed.value().description().renderingSection.root();
        CHECK_FALSE(section.contains("anti_aliasing"));
        CHECK(
          core::json::to_string(section["defaults"]["anti_aliasing"]) ==
          R"({"msaa_sample_count":4,"post":"fxaa","fxaa_subpixel":0.25})"
        );
        const core::json::document written = parsed.value().to_json();
        const core::json::value rendering = written.root()["rendering"];
        CHECK_FALSE(rendering.contains("anti_aliasing"));
        CHECK(rendering["defaults"]["anti_aliasing"]["msaa_sample_count"].as_u64() == 4);
        const core::result<project> reread = reparse(parsed.value());
        CONJURE_REQUIRE_OK(reread);
        const core::json::value rereadDefaults = reread.value().description().renderingSection.root()["defaults"];
        CHECK(core::json::to_string(rereadDefaults) == core::json::to_string(section["defaults"]));
        CHECK_FALSE(reread.value().description().renderingSection.root().contains("anti_aliasing"));
        // The file written in the new form loads without a word.
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("project - each member of a legacy rendering.anti_aliasing moves in place, msaa renamed") {
        struct sample {
            std::string_view legacy = {};
            std::string_view moved = {};    // canonical rendering.defaults.anti_aliasing
        };
        const std::array<sample, 6> samples = {{
            {R"({"msaa": 2})", R"({"msaa_sample_count":2})"},
            {R"({"post": "FXAA", "msaa": 8})", R"({"post":"FXAA","msaa_sample_count":8})"},
            {R"({"studio_note": "kept", "msaa": 2})", R"({"studio_note":"kept","msaa_sample_count":2})"},
            // Both spellings: the new one wins and the legacy one is dropped (its own WARN).
            {R"({"msaa": 2, "msaa_sample_count": 4})", R"({"msaa_sample_count":4})"},
            {R"({})", R"({})"},
            // Not an object: moved as it is, for the renderer to refuse at rendering/defaults/anti_aliasing.
            {R"(4)", R"(4)"},
        }};
        for (const sample &entry : samples) {
            CAPTURE(entry.legacy);
            log_capture logs = {};
            const core::result<project> parsed = parse_rendering(std::format(R"("anti_aliasing": {})", entry.legacy));
            CONJURE_REQUIRE_OK(parsed);
            const core::json::value section = parsed.value().description().renderingSection.root();
            CHECK_FALSE(section.contains("anti_aliasing"));
            const core::json::value moved = section["defaults"]["anti_aliasing"];
            CHECK(core::json::to_string(moved) == entry.moved);
            const bool msaaDropped = entry.legacy.find("msaa_sample_count") != std::string_view::npos;
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(logs.contains(core::log_level::WARN, "is read as rendering.defaults.anti_aliasing"));
            CHECK(logs.contains(core::log_level::WARN, "its msaa is ignored") == msaaDropped);
        }
    }

    TEST_CASE("project - rendering.defaults.anti_aliasing wins over a legacy rendering.anti_aliasing") {
        log_capture logs = {};
        const core::result<project> parsed = parse_rendering(
          R"("anti_aliasing": {"msaa": 8}, "defaults": {"ssao": {"radius": 2}, "anti_aliasing": {"post": "fxaa"}})"
        );
        CONJURE_REQUIRE_OK(parsed);
        const core::json::value section = parsed.value().description().renderingSection.root();
        CHECK_FALSE(section.contains("anti_aliasing"));
        CHECK(
          core::json::to_string(section["defaults"]) ==
          R"({"ssao":{"radius":2},"anti_aliasing":{"post":"fxaa"}})"
        );
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(
          core::log_level::WARN, "rendering.anti_aliasing is ignored because rendering.defaults.anti_aliasing is set"
        ));
    }

    TEST_CASE("project - a legacy rendering.anti_aliasing joins a null or other defaults, never a non-object one") {
        log_capture logs = {};
        SUBCASE("null defaults become an object holding the group") {
            const core::result<project> parsed = parse_rendering(R"("defaults": null, "anti_aliasing": {"msaa": 2})");
            CONJURE_REQUIRE_OK(parsed);
            const core::json::value section = parsed.value().description().renderingSection.root();
            CHECK(
              core::json::to_string(section["defaults"]) ==
              R"({"anti_aliasing":{"msaa_sample_count":2}})"
            );
            CHECK_FALSE(section.contains("anti_aliasing"));
            CHECK(logs.contains(core::log_level::WARN, "is read as rendering.defaults.anti_aliasing"));
        }
        SUBCASE("other defaults keep their groups and gain the moved one") {
            const core::result<project> parsed =
              parse_rendering(R"("defaults": {"ssao": {"radius": 2}}, "anti_aliasing": {"msaa": 2})");
            CONJURE_REQUIRE_OK(parsed);
            const core::json::value section = parsed.value().description().renderingSection.root();
            CHECK(
              core::json::to_string(section["defaults"]) ==
              R"({"ssao":{"radius":2},"anti_aliasing":{"msaa_sample_count":2}})"
            );
            CHECK_FALSE(section.contains("anti_aliasing"));
            CHECK(logs.contains(core::log_level::WARN, "is read as rendering.defaults.anti_aliasing"));
        }
        SUBCASE("defaults that are not an object keep the legacy key, which the file keeps too") {
            // The renderer reports such defaults at rendering/defaults; nothing is lost on save.
            const core::result<project> parsed = parse_rendering(R"("defaults": [1], "anti_aliasing": {"msaa": 2})");
            CONJURE_REQUIRE_OK(parsed);
            const core::json::value section = parsed.value().description().renderingSection.root();
            CHECK(section["defaults"].is_array());
            CHECK(section["anti_aliasing"]["msaa"].as_u64() == 2);
            const core::json::document written = parsed.value().to_json();
            CHECK(written.root()["rendering"]["anti_aliasing"]["msaa"].as_u64() == 2);
            CHECK(logs.contains(
              core::log_level::WARN, "rendering.anti_aliasing is ignored because rendering.defaults is not an object"
            ));
        }
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("project - parse leaves the anti-aliasing values to the renderer to check") {
        // The group is checked with the other rendering defaults (strictly by the runtime and the export, leniently by
        // the editor), so a value the renderer refuses still parses, legacy key or not.
        const std::array<std::string_view, 4> unchecked = {
            R"("anti_aliasing": {"msaa": 3})",
            R"("anti_aliasing": {"post": "smaa", "fxaa_subpixel": 9})",
            R"("defaults": {"anti_aliasing": {"msaa_sample_count": 16}})",
            R"("defaults": {"anti_aliasing": "fxaa"})",
        };
        for (const std::string_view rendering : unchecked) {
            CAPTURE(rendering);
            CONJURE_CHECK_OK(parse_rendering(rendering));
        }
    }

    TEST_CASE("project - to_json writes a legacy anti_aliasing member a caller put back into the section moved") {
        const core::result<project> parsed = parse_rendering(R"("enabled": true)");
        CONJURE_REQUIRE_OK(parsed);
        project edited = parsed.value();
        const core::result<core::json::document> legacy = core::json::document::parse(R"({"msaa": 4})");
        CONJURE_REQUIRE_OK(legacy);
        edited.description().renderingSection.set("anti_aliasing", legacy.value());
        log_capture logs = {};
        const core::json::document written = edited.to_json();
        const core::json::value rendering = written.root()["rendering"];
        CHECK_FALSE(rendering.contains("anti_aliasing"));
        CHECK(rendering["defaults"]["anti_aliasing"]["msaa_sample_count"].as_u64() == 4);
        // The project itself is not changed by writing it, and writing it, which every save does, logs nothing.
        CHECK(edited.description().renderingSection.root().contains("anti_aliasing"));
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("project - runtime_components reads the export's list and refuses bad entries") {
        // The list an export writes (conjure/core/runtime_loading.h, docs/CONVENTIONS.md section 9).
        constexpr std::string_view LISTED = R"([
          {"component": "game_module", "file": "modules/g/bin/x/g.dll", "identity": "fnv1a64:0123456789abcdef"},
          {"component": "window_system", "file": "", "identity": "system"}
        ])";
        const core::result<project> parsed = parse_runtime_components(LISTED);
        CONJURE_REQUIRE_OK(parsed);
        const std::optional<std::vector<core::runtime_component_listing>> &listed =
          parsed.value().description().runtimeComponents;
        REQUIRE(listed.has_value());
        REQUIRE(listed->size() == 2);
        CHECK(listed->at(0).component == core::runtime_component::GAME_MODULE);
        CHECK(listed->at(0).file == std::filesystem::path("modules/g/bin/x/g.dll"));
        CHECK(listed->at(0).identity == "fnv1a64:0123456789abcdef");
        CHECK(listed->at(1).component == core::runtime_component::WINDOW_SYSTEM);
        CHECK(listed->at(1).file.empty());
        CHECK(listed->at(1).identity == "system");

        const core::result<project> reread = reparse(parsed.value());
        CONJURE_REQUIRE_OK(reread);
        CHECK(reread.value().description().runtimeComponents == listed);

        // A project from sources lists nothing, and to_json() writes no key for it. One that carries a list, even
        // a malformed one, gets a WARN and the list is ignored (doc 19 12.1.15).
        const core::result<project> bare = project::parse(R"({"schema_version": 1, "name": "x"})", ".");
        CONJURE_REQUIRE_OK(bare);
        CHECK_FALSE(bare.value().description().runtimeComponents.has_value());
        CHECK_FALSE(bare.value().to_json().root().contains("runtime_components"));
        {
            log_capture logs = {};
            const core::result<project> source =
              project::parse(R"({"schema_version": 1, "name": "x", "runtime_components": ["freetype"]})", ".");
            CONJURE_REQUIRE_OK(source);
            CHECK_FALSE(source.value().description().runtimeComponents.has_value());
            CHECK(logs.contains(core::log_level::WARN, "runtime_components"));
        }
        const core::result<project> empty = parse_runtime_components("[]");
        CONJURE_REQUIRE_OK(empty);
        REQUIRE(empty.value().description().runtimeComponents.has_value());
        CHECK(empty.value().description().runtimeComponents->empty());

        constexpr std::string_view FILE_IDENTITY = "fnv1a64:0123456789abcdef";
        const std::array<std::string, 12> refused = {
          // Not an array of objects.
          std::string(R"({"component": "game_module"})"),
          std::string(R"(["freetype"])"),
          // An unknown component.
          std::format(R"([{{"component": "plugin", "file": "p.dll", "identity": "{}"}}])", FILE_IDENTITY),
          // Files that are not below the project root.
          std::format(R"([{{"component": "game_module", "file": "../x.dll", "identity": "{}"}}])", FILE_IDENTITY),
          std::format(R"([{{"component": "game_module", "file": "a/../../x.dll", "identity": "{}"}}])", FILE_IDENTITY),
          std::format(R"([{{"component": "game_module", "file": "/x.dll", "identity": "{}"}}])", FILE_IDENTITY),
          // Identities: empty, not a file identity, "system" for a listed file, and a file identity without a file.
          std::string(R"([{"component": "game_module", "file": "g.dll", "identity": ""}])"),
          std::string(R"([{"component": "game_module", "file": "g.dll", "identity": "fnv1a64:0123"}])"),
          std::string(R"([{"component": "game_module", "file": "g.dll", "identity": "fnv1a64:0123456789ABCDEF"}])"),
          std::string(R"([{"component": "csharp_runtime", "file": "managed/hostfxr.dll", "identity": "system"}])"),
          std::format(R"([{{"component": "window_system", "file": "", "identity": "{}"}}])", FILE_IDENTITY),
          // The game module ships with the game: it is never a system component.
          std::string(R"([{"component": "game_module", "file": "", "identity": "system"}])"),
        };
        for (const std::string &components : refused) {
            CAPTURE(components);
            CONJURE_CHECK_ERROR(parse_runtime_components(components), engine_error::PROJECT_INVALID);
        }
        CONJURE_CHECK_ERROR(parse_runtime_components(R"("all")"), engine_error::PROJECT_INVALID);
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            // A drive-relative path names a root without a root directory.
            const std::string driveRelative =
              std::format(R"([{{"component": "game_module", "file": "C:x.dll", "identity": "{}"}}])", FILE_IDENTITY);
            CONJURE_CHECK_ERROR(parse_runtime_components(driveRelative), engine_error::PROJECT_INVALID);
        }
        CONJURE_CHECK_ERROR(
          parse_runtime_components(R"([{"component": "freetype", "file": "", "identity": "system"}])"),
          engine_error::PROJECT_INVALID
        );
    }

    TEST_CASE("project - the ui section is read, normalised and written back by to_json") {
        log_capture logs = {};
        const core::result<project> parsed = parse_ui(R"({
          "registry": "assets://ui//menus/../game.uiregistry.json",
          "default_font": "engine://fonts/inter/inter.font.json",
          "text": { "dynamic_pool_pages": 32, "rasterise_per_frame": 64 }
        })");
        CONJURE_REQUIRE_OK(parsed);
        const ui_project_settings &ui = parsed.value().description().ui;
        CHECK(ui.registry == "assets://ui/game.uiregistry.json");
        CHECK(ui.defaultFont == "engine://fonts/inter/inter.font.json");
        CHECK(ui.text.dynamicPoolPages == 32);
        CHECK(ui.text.rasterisePerFrame == 64);
        // A known section: no WARN and nothing in extensions.
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK_FALSE(parsed.value().description().extensions.root().contains("ui"));

        const core::json::document written = parsed.value().to_json();
        const core::json::value section = written.root()["ui"];
        CHECK(section["registry"].as_string() == "assets://ui/game.uiregistry.json");
        CHECK(section["default_font"].as_string() == "engine://fonts/inter/inter.font.json");
        CHECK(section["text"]["dynamic_pool_pages"].as_u64() == 32);
        CHECK(section["text"]["rasterise_per_frame"].as_u64() == 64);
        const core::result<project> reread = reparse(parsed.value());
        CONJURE_REQUIRE_OK(reread);
        CHECK(reread.value().description().ui == ui);

        // A suffix in another case matches, as an importer matches the file.
        const core::result<project> upper = parse_ui(R"({"default_font": "assets://Fonts/Title.FONT.JSON"})");
        CONJURE_REQUIRE_OK(upper);
        CHECK(upper.value().description().ui.defaultFont == "assets://Fonts/Title.FONT.JSON");

        // The path is read by the file system's rules on every platform: a backslash is a separator and a trailing
        // separator is dropped, so each spelling below stores the same text.
        const core::result<project> backslash =
          parse_ui(R"({"registry": "assets://ui\\menus\\..\\game.uiregistry.json"})");
        CONJURE_REQUIRE_OK(backslash);
        CHECK(backslash.value().description().ui.registry == "assets://ui/game.uiregistry.json");
        const core::result<project> trailing = parse_ui(R"({"default_font": "assets://fonts/title.font.json/"})");
        CONJURE_REQUIRE_OK(trailing);
        CHECK(trailing.value().description().ui.defaultFont == "assets://fonts/title.font.json");

        // A non-ASCII path is kept byte for byte through parse and to_json.
        const std::string menuPath = "assets://ui/\xE3\x83\xA1\xE3\x83\x8B\xE3\x83\xA5\xE3\x83\xBC.uiregistry.json";
        const core::result<project> unicode = parse_ui(std::format(R"({{"registry": "{}"}})", menuPath));
        CONJURE_REQUIRE_OK(unicode);
        CHECK(unicode.value().description().ui.registry == menuPath);
        CHECK(unicode.value().to_json().root()["ui"]["registry"].as_string() == menuPath);

        // The largest pool budget is accepted.
        const core::result<project> largest = parse_ui(R"({"text": {"dynamic_pool_pages": 16383}})");
        CONJURE_REQUIRE_OK(largest);
        CHECK(largest.value().description().ui.text.dynamicPoolPages == 16383);
    }

    TEST_CASE("project - ui.engine_font_fallback is read and written back, and only a boolean is accepted") {
        log_capture logs = {};
        for (const bool on : {true, false}) {
            CAPTURE(on);
            const core::result<project> parsed = parse_ui(std::format(R"({{"engine_font_fallback": {}}})", on));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().description().ui.engineFontFallback == on);
            const core::json::document written = parsed.value().to_json();
            REQUIRE(written.root()["ui"]["engine_font_fallback"].is_bool());
            CHECK(written.root()["ui"]["engine_font_fallback"].as_bool(!on) == on);
            const core::result<project> reread = reparse(parsed.value());
            CONJURE_REQUIRE_OK(reread);
            CHECK(reread.value().description().ui == parsed.value().description().ui);
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
        for (const std::string_view refused : {R"("true")", "1", "null", "[]"}) {
            CAPTURE(refused);
            const core::result<project> parsed = parse_ui(std::format(R"({{"engine_font_fallback": {}}})", refused));
            CONJURE_CHECK_ERROR(parsed, engine_error::PROJECT_INVALID);
            if (!parsed.has_value()) {
                CHECK(parsed.get_error().message().find("ui/engine_font_fallback") != std::string::npos);
            }
        }
    }

    TEST_CASE("project - the UI text field descriptions agree with a fresh project's settings") {
        const auto fields = ui_text_fields();
        REQUIRE(fields.size() == 2);
        const auto bare = project::parse(R"({"schema_version":1,"name":"bare"})", ".");
        CONJURE_REQUIRE_OK(bare);
        const auto document = bare.value().to_json();
        const ui_text_settings defaults = {};
        for (const auto &field : fields) {
            CAPTURE(field.key);
            REQUIRE(field.member != nullptr);
            const u32 initial = defaults.*field.member;
            CHECK(field.minimum <= initial);
            CHECK(field.maximum >= initial);
            CHECK_FALSE(field.help.empty());
            CHECK(document.root()["ui"]["text"][field.key].as_u64() == initial);
        }
    }

    TEST_CASE("project - without a ui section to_json writes it with no registry, no default font and the budgets") {
        const ui_text_settings defaults = {};
        CHECK(defaults.dynamicPoolPages == 16);
        CHECK(defaults.rasterisePerFrame == 256);
        const core::result<project> bare = project::parse(R"({"schema_version": 1, "name": "bare"})", ".");
        CONJURE_REQUIRE_OK(bare);
        CHECK(bare.value().description().ui == ui_project_settings{});
        const core::json::document written = bare.value().to_json();
        const core::json::value section = written.root()["ui"];
        REQUIRE(section.is_object());
        CHECK(section.size() == 6);
        CHECK(section["registry"].as_string().empty());
        CHECK(section["default_font"].as_string().empty());
        CHECK_FALSE(section["engine_font_fallback"].as_bool(true));
        CHECK(section["scale_policy"].as_string() == "match_min");
        REQUIRE(section["reference_size"].size() == 2);
        CHECK(section["reference_size"][0].as_f64() == 1920.0);
        CHECK(section["reference_size"][1].as_f64() == 1080.0);
        CHECK(section["text"].size() == 2);
        CHECK(section["text"]["dynamic_pool_pages"].as_u64() == 16);
        CHECK(section["text"]["rasterise_per_frame"].as_u64() == 256);
        const core::result<project> reread = reparse(bare.value());
        CONJURE_REQUIRE_OK(reread);
        CHECK(reread.value().description().ui == ui_project_settings{});

        // Empty paths are none; a section without "text" keeps the budgets.
        const core::result<project> empty = parse_ui(R"({"registry": "", "default_font": ""})");
        CONJURE_REQUIRE_OK(empty);
        CHECK(empty.value().description().ui == ui_project_settings{});
    }

    TEST_CASE("project - the ui scale is a policy's name and a size, and what is neither is PROJECT_INVALID") {
        const core::result<project> parsed =
          parse_ui(R"({"scale_policy": "Match_Height", "reference_size": [1280, 720.5]})");
        CONJURE_REQUIRE_OK(parsed);
        const ui_project_settings &ui = parsed.value().description().ui;
        CHECK(ui.scalePolicy == ui::scale_policy::MATCH_HEIGHT);
        CHECK(ui.referenceSize == math::vec2(1280.0f, 720.5f));
        const core::json::document written = parsed.value().to_json();
        CHECK(written.root()["ui"]["scale_policy"].as_string() == "match_height");
        const core::result<project> reread = reparse(parsed.value());
        CONJURE_REQUIRE_OK(reread);
        CHECK(reread.value().description().ui == ui);
        for (const ui::scale_policy policy :
             {ui::scale_policy::MATCH_MIN, ui::scale_policy::MATCH_HEIGHT, ui::scale_policy::PHYSICAL}) {
            const core::result<ui::scale_policy> named = parse_scale_policy(to_string(policy));
            CONJURE_REQUIRE_OK(named);
            CHECK(named.value() == policy);
        }
        CONJURE_CHECK_OK(parse_ui(R"({"reference_size": [1, 16384]})"));

        for (const std::string_view refused : {R"("wide")", R"("")", "1"}) {
            CAPTURE(refused);
            const core::result<project> bad = parse_ui(std::format(R"({{"scale_policy": {}}})", refused));
            CONJURE_CHECK_ERROR(bad, engine_error::PROJECT_INVALID);
            CHECK(bad.get_error().message().find("ui/scale_policy") != std::string::npos);
        }
        for (const std::string_view refused :
             {"[1920]", "[1920, 1080, 1]", "[0, 1080]", "[1920, 0.5]", "[1920, 16385]", R"([1920, "a"])", "1920"}) {
            CAPTURE(refused);
            const core::result<project> bad = parse_ui(std::format(R"({{"reference_size": {}}})", refused));
            CONJURE_CHECK_ERROR(bad, engine_error::PROJECT_INVALID);
            CHECK(bad.get_error().message().find("ui/reference_size") != std::string::npos);
        }
    }

    TEST_CASE("project - an unknown member of the ui section parses without a WARN and to_json drops it") {
        log_capture logs = {};
        const core::result<project> parsed = parse_ui(R"({
          "registry": "assets://ui/game.uiregistry.json",
          "engine_font_scale": 2,
          "text": { "dynamic_pool_pages": 8, "page_size": 1024 }
        })");
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().description().ui.text.dynamicPoolPages == 8);
        CHECK(logs.count(core::log_level::WARN) == 0);
        const core::json::document written = parsed.value().to_json();
        CHECK_FALSE(written.root()["ui"].contains("engine_font_scale"));
        CHECK_FALSE(written.root()["ui"]["text"].contains("page_size"));
        CHECK_FALSE(written.root()["extensions"].contains("engine_font_scale"));
        CHECK_FALSE(written.root()["extensions"].contains("ui"));
    }

    TEST_CASE("project - a ui path that names no document of its kind and bad ui budgets are PROJECT_INVALID") {
        struct refusal {
            std::string_view ui = {};
            std::string_view pointer = {};
        };
        const std::array<refusal, 20> refused = {{
          {.ui = R"([])", .pointer = "ui:"},
          {.ui = R"({"registry": 3})", .pointer = "ui/registry"},
          // No scheme, another document kind, outside its mount, no stem, no scheme name.
          {.ui = R"({"registry": "ui/game.uiregistry.json"})", .pointer = "ui/registry"},
          {.ui = R"({"registry": "assets://ui/game.ui.json"})", .pointer = "ui/registry"},
          {.ui = R"({"registry": "assets://../game.uiregistry.json"})", .pointer = "ui/registry"},
          {.ui = R"({"registry": "assets://ui/.uiregistry.json"})", .pointer = "ui/registry"},
          {.ui = R"({"registry": "://game.uiregistry.json"})", .pointer = "ui/registry"},
          {.ui = R"({"default_font": "assets://fonts/title.ttf"})", .pointer = "ui/default_font"},
          {.ui = R"({"default_font": "fonts/title.font.json"})", .pointer = "ui/default_font"},
          {.ui = R"({"default_font": "assets://"})", .pointer = "ui/default_font"},
          {.ui = R"({"default_font": "assets:///fonts/title.font.json"})", .pointer = "ui/default_font"},
          // A backslash climbs out of the mount as a slash does; a drive letter is a root on every platform.
          {.ui = R"({"default_font": "assets://ui\\..\\..\\x.font.json"})", .pointer = "ui/default_font"},
          {.ui = R"({"default_font": "assets://C:/fonts/x.font.json"})", .pointer = "ui/default_font"},
          {.ui = R"({"text": 16})", .pointer = "ui/text"},
          {.ui = R"({"text": {"dynamic_pool_pages": 0}})", .pointer = "ui/text/dynamic_pool_pages"},
          {.ui = R"({"text": {"dynamic_pool_pages": 1.5}})", .pointer = "ui/text/dynamic_pool_pages"},
          {.ui = R"({"text": {"dynamic_pool_pages": 16384}})", .pointer = "ui/text/dynamic_pool_pages"},
          {.ui = R"({"text": {"rasterise_per_frame": 0}})", .pointer = "ui/text/rasterise_per_frame"},
          {.ui = R"({"text": {"rasterise_per_frame": -1}})", .pointer = "ui/text/rasterise_per_frame"},
          {.ui = R"({"text": {"rasterise_per_frame": 4294967296}})", .pointer = "ui/text/rasterise_per_frame"},
        }};
        for (const refusal &entry : refused) {
            CAPTURE(entry.ui);
            const core::result<project> parsed = parse_ui(entry.ui);
            CONJURE_CHECK_ERROR(parsed, engine_error::PROJECT_INVALID);
            if (!parsed.has_value()) {
                CHECK(parsed.get_error().message().find(entry.pointer) != std::string::npos);
            }
        }
        // The message names the path it refused and the kind of document the key takes.
        const core::result<project> font = parse_ui(R"({"default_font": "assets://fonts/title.ttf"})");
        REQUIRE_FALSE(font.has_value());
        const std::string message(font.get_error().message());
        CHECK(message.find("'assets://fonts/title.ttf' names no font document") != std::string::npos);
        // The file is not looked up: a path to no file on disk is accepted.
        CONJURE_CHECK_OK(parse_ui(R"({"default_font": "assets://fonts/absent.font.json"})"));
    }
}
