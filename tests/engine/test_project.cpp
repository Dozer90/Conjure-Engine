#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "engine_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/json.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/project.h"

#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

// project.h (docs/design/06_engine_loop.md 2.10, R39, R52, R53): load, validation errors, extensions
// preservation, fixed_hz round trips, apply_to and the module manifest listing; rendering.anti_aliasing (wave 3
// anti-aliasing design 3.5): its reading, its errors, its writing and apply_to's copy of it.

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
    /// The project to_json() wrote for 'source', parsed again.
    /// </summary>
    [[nodiscard]] core::result<project> reparse(const project &source) {
        return project::parse(core::json::to_string(source.to_json().root()), std::filesystem::path("."));
    }
}

TEST_SUITE("engine/project") {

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
        CHECK(loaded.file_path() == loaded.root_directory() / "project.json");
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
        CHECK(
          keys == std::vector<std::string_view>{"gpu_validation", "enabled", "defaults", "backend", "anti_aliasing"}
        );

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
        CHECK(rendering.size() == 4);
        CHECK(rendering.contains("enabled"));
        CHECK(rendering.contains("backend"));
        CHECK(rendering.contains("gpu_validation"));
        CHECK(rendering.contains("anti_aliasing"));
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

    TEST_CASE("project - rendering.anti_aliasing reads every member and round-trips through to_json") {
        struct sample {
            std::string_view json = {};
            anti_aliasing_config expected = {};
        };
        const std::array<sample, 6> samples = {{
            {R"({"msaa": 1, "post": "none", "fxaa_subpixel": 0.75})", {1, post_anti_aliasing_choice::NONE, 0.75f}},
            {R"({"msaa": 2, "post": "fxaa", "fxaa_subpixel": 0})", {2, post_anti_aliasing_choice::FXAA, 0.0f}},
            {R"({"msaa": 4, "post": "FXAA", "fxaa_subpixel": 1})", {4, post_anti_aliasing_choice::FXAA, 1.0f}},
            {R"({"msaa": 8, "post": "None", "fxaa_subpixel": 0.3})", {8, post_anti_aliasing_choice::NONE, 0.3f}},
            {R"({"msaa": 4})", {4, post_anti_aliasing_choice::NONE, 0.75f}},
            {R"({"post": "fxaa"})", {1, post_anti_aliasing_choice::FXAA, 0.75f}},
        }};
        for (const sample &entry : samples) {
            CAPTURE(entry.json);
            const core::result<project> parsed = parse_rendering(std::format(R"("anti_aliasing": {})", entry.json));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().description().rendering.antiAliasing == entry.expected);

            // The writer spells post in lower case and writes every member, the defaults of absent ones included.
            const core::json::document written = parsed.value().to_json();
            const core::json::value section = written.root()["rendering"]["anti_aliasing"];
            REQUIRE(section.is_object());
            CHECK(section.size() == 3);
            CHECK(section["msaa"].as_u64() == entry.expected.msaa);
            const std::string_view post = entry.expected.post == post_anti_aliasing_choice::FXAA ? "fxaa" : "none";
            CHECK(section["post"].as_string() == post);
            CHECK(section["fxaa_subpixel"].as_f32(-1.0f) == entry.expected.fxaaSubpixel);
            const core::result<project> reread = reparse(parsed.value());
            CONJURE_REQUIRE_OK(reread);
            CHECK(reread.value().description().rendering.antiAliasing == entry.expected);
        }
    }

    TEST_CASE("project - an absent rendering.anti_aliasing is off and is saved with the defaults") {
        // Decision 10: a project that names no anti-aliasing renders as before, one sample and no post filter.
        const anti_aliasing_config defaults = {};
        CHECK(defaults.msaa == 1);
        CHECK(defaults.post == post_anti_aliasing_choice::NONE);
        CHECK(defaults.fxaaSubpixel == 0.75f);
        CHECK(rendering_settings{}.antiAliasing == defaults);
        CHECK(engine_config::defaults().rendering.antiAliasing == defaults);
        CHECK(engine_config::headless_defaults().rendering.antiAliasing == defaults);

        SUBCASE("no rendering section") {
            const core::result<project> parsed =
              project::parse(R"({"schema_version": 1, "name": "bare"})", std::filesystem::path("."));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().description().rendering.antiAliasing == defaults);
            // The view lives as long as the document it reads.
            const core::json::document written = parsed.value().to_json();
            const core::json::value section = written.root()["rendering"]["anti_aliasing"];
            CHECK(section["msaa"].as_u64() == 1);
            CHECK(section["post"].as_string() == "none");
            CHECK(section["fxaa_subpixel"].as_f64() == doctest::Approx(0.75));
        }
        SUBCASE("a rendering section without the key") {
            const core::result<project> parsed = parse_rendering(R"("enabled": true)");
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().description().rendering.antiAliasing == defaults);
        }
        SUBCASE("an empty object") {
            const core::result<project> parsed = parse_rendering(R"("anti_aliasing": {})");
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value().description().rendering.antiAliasing == defaults);
        }
    }

    TEST_CASE("project - each invalid rendering.anti_aliasing value is PROJECT_INVALID naming its key path") {
        constexpr std::string_view OBJECT = "rendering/anti_aliasing: expected an object";
        constexpr std::string_view MSAA = "rendering/anti_aliasing/msaa: expected 1, 2, 4 or 8";
        constexpr std::string_view POST = R"(rendering/anti_aliasing/post: expected "none" or "fxaa")";
        constexpr std::string_view SUBPIXEL = "rendering/anti_aliasing/fxaa_subpixel: expected a number in [0, 1]";
        struct sample {
            std::string_view json = {};
            std::string_view message = {};     // after "project.json "
        };
        const std::array<sample, 18> samples = {{
            {R"(4)", OBJECT},
            {R"([4])", OBJECT},
            {R"({"msaa": 0})", MSAA},
            {R"({"msaa": 3})", MSAA},
            {R"({"msaa": 16})", MSAA},
            {R"({"msaa": -4})", MSAA},
            {R"({"msaa": 4.0})", MSAA},
            {R"({"msaa": "4"})", MSAA},
            {R"({"msaa": 4294967300})", MSAA},
            {R"({"post": "smaa"})", POST},
            {R"({"post": ""})", POST},
            {R"({"post": 1})", POST},
            {R"({"post": null})", POST},
            {R"({"fxaa_subpixel": -0.01})", SUBPIXEL},
            {R"({"fxaa_subpixel": 1.5})", SUBPIXEL},
            {R"({"fxaa_subpixel": 1e300})", SUBPIXEL},
            {R"({"fxaa_subpixel": "0.5"})", SUBPIXEL},
            {R"({"fxaa_subpixel": true})", SUBPIXEL},
        }};
        for (const sample &entry : samples) {
            CAPTURE(entry.json);
            const core::result<project> parsed = parse_rendering(std::format(R"("anti_aliasing": {})", entry.json));
            CONJURE_CHECK_ERROR(parsed, engine_error::PROJECT_INVALID);
            REQUIRE_FALSE(parsed.has_value());
            CHECK(parsed.get_error().message() == std::format("project.json {}", entry.message));
        }
    }

    TEST_CASE("project - members of rendering.anti_aliasing the engine does not read survive to_json") {
        // The section is written over the raw object the file had, as the rendering section itself is (W3-RS-L2).
        const core::result<project> parsed =
          parse_rendering(R"("anti_aliasing": {"studio_note": "kept", "msaa": 2})");
        CONJURE_REQUIRE_OK(parsed);
        project edited = parsed.value();
        edited.description().rendering.antiAliasing.msaa = 8;
        const core::json::document written = edited.to_json();
        const core::json::value section = written.root()["rendering"]["anti_aliasing"];
        CHECK(section["studio_note"].as_string() == "kept");
        CHECK(section["msaa"].as_u64() == 8);
        std::vector<std::string_view> keys = {};
        for (const core::json::member entry : section.members()) {
            keys.push_back(entry.key);
        }
        CHECK(keys == std::vector<std::string_view>{"studio_note", "msaa", "post", "fxaa_subpixel"});
    }

    TEST_CASE("project - a rendering.anti_aliasing post outside the enum is written as none") {
        // What the renderer makes of such a value; the file then reads back as a valid project.
        const core::result<project> parsed = parse_rendering(R"("anti_aliasing": {"post": "fxaa"})");
        CONJURE_REQUIRE_OK(parsed);
        project edited = parsed.value();
        edited.description().rendering.antiAliasing.post = static_cast<post_anti_aliasing_choice>(7);
        const core::json::document written = edited.to_json();
        CHECK(written.root()["rendering"]["anti_aliasing"]["post"].as_string() == "none");
        const core::result<project> reread = reparse(edited);
        CONJURE_REQUIRE_OK(reread);
        CHECK(reread.value().description().rendering.antiAliasing.post == post_anti_aliasing_choice::NONE);
    }

    TEST_CASE(
      "regression - code sweep W3-AA-L5 project::apply_to carries rendering.anti_aliasing into engine_config, "
      "headless included"
    ) {
        // The first draft of the design read the key but apply_to copied rendering fields one at a time and never this
        // one, so the renderer started without the project's anti-aliasing in every run.
        const core::result<project> parsed =
          parse_rendering(R"("anti_aliasing": {"msaa": 4, "post": "fxaa", "fxaa_subpixel": 0.25})");
        CONJURE_REQUIRE_OK(parsed);
        const anti_aliasing_config expected = {4, post_anti_aliasing_choice::FXAA, 0.25f};

        SUBCASE("interactive") {
            engine_config interactive = engine_config::defaults();
            parsed.value().apply_to(interactive);
            CHECK(interactive.rendering.antiAliasing == expected);
        }
        SUBCASE("headless") {
            // Headless keeps its null devices and disabled rendering, but a headless run that turns rendering on
            // renders with the project's anti-aliasing.
            engine_config headless = engine_config::headless_defaults();
            parsed.value().apply_to(headless);
            CHECK(headless.rendering.antiAliasing == expected);
            CHECK_FALSE(headless.rendering.enabled);
            CHECK(headless.rendering.backend == rhi_backend_choice::NULL_DEVICE);
        }
        SUBCASE("a project without the key puts back the defaults") {
            const core::result<project> bare = parse_rendering(R"("enabled": true)");
            CONJURE_REQUIRE_OK(bare);
            engine_config config = engine_config::headless_defaults();
            config.rendering.antiAliasing = expected;
            bare.value().apply_to(config);
            CHECK(config.rendering.antiAliasing == anti_aliasing_config{});
        }
    }
}
