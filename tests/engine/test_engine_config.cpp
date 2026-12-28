#include "conjure/testing/doctest.h"

#include "engine_test_support.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_error.h"
#include "conjure/rhi/device.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    #include "conjure/audio/audio_engine.h"
    #include "conjure/audio/audio_types.h"
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/physics_settings.h"
#endif

#include <array>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>

// engine_config.h (docs/design/06_engine_loop.md 2.3, D8, D9, D13): defaults, headless defaults, every
// validate() rule, the worker-count resolution, the names of the two sections that feed a module's settings and
// the GPU validation levels with the device flags each one starts (code sweep F458).

using namespace conjure;
using namespace conjure::engine;

TEST_SUITE("engine/engine_config") {

    TEST_CASE("engine_config - defaults validate") {
        const engine_config config = engine_config::defaults();
        CONJURE_CHECK_OK(config.validate());
        CHECK_FALSE(config.headless);
        CHECK(config.rendering.enabled);
        CHECK(config.time.fixedDeltaSeconds == 1.0f / 60.0f);
        CHECK(config.window.width == 1600);
        CHECK(config.window.height == 900);
    }

    TEST_CASE("engine_config - headless defaults validate and pick the null devices") {
        const engine_config config = engine_config::headless_defaults();
        CONJURE_CHECK_OK(config.validate());
        CHECK(config.headless);
        CHECK_FALSE(config.rendering.enabled);
        CHECK(config.rendering.backend == rhi_backend_choice::NULL_DEVICE);
        CHECK(config.audio.backend == audio_backend_choice::NULL_DEVICE);
        CHECK_FALSE(config.scripting.enabled);
        CHECK_FALSE(config.assets.hotReload);
        CHECK(config.window.width == 1280);
        CHECK(config.window.height == 720);
        CHECK(config.time.forcedFrameDeltaSeconds == 1.0f / 60.0f);
    }

    TEST_CASE("engine_config - asset hot reload is on by default and off headless") {
        // The file watcher's stat pass runs on a job thread every 500 ms and allocates there; a headless frame
        // (tests, servers, benchmarks) must not carry it (09 item 15a). Interactive runs keep the editor behaviour.
        CHECK(engine_config::defaults().assets.hotReload);
        CHECK_FALSE(engine_config::headless_defaults().assets.hotReload);
        engine_config config = engine_config::headless_defaults();
        config.assets.hotReload = true;
        CONJURE_CHECK_OK(config.validate());
        CHECK(config != engine_config::headless_defaults());
    }

    TEST_CASE("engine_config - a start imports every changed asset unless its host asks to import them later") {
        CHECK_FALSE(engine_config::defaults().assets.deferStartupImports);
        CHECK_FALSE(engine_config::headless_defaults().assets.deferStartupImports);
        engine_config config = engine_config::headless_defaults();
        config.assets.deferStartupImports = true;
        CONJURE_CHECK_OK(config.validate());
        CHECK(config != engine_config::headless_defaults());
    }

    TEST_CASE("regression - code sweep F626 the physics and audio sections share no name with the module settings") {
        static_assert(std::is_same_v<decltype(engine_config::physics), physics_config>);
        static_assert(std::is_same_v<decltype(engine_config::audio), audio_config>);
        const engine_config config = engine_config::defaults();
        CHECK(config.audio.deviceName.empty());

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
        {
            // A file that pulls in both namespaces names the module struct without qualification. While the
            // engine section was called audio_settings too, the name was ambiguous and this block did not
            // compile; the field the subsystem copies is deviceName on both sides.
            using namespace conjure::audio;
            static_assert(std::is_same_v<audio_settings, conjure::audio::audio_settings>);
            static_assert(std::is_same_v<decltype(audio_config::deviceName), decltype(audio_settings::deviceName)>);
            const audio_settings moduleDefaults = {};
            CHECK(config.audio.sampleRate == moduleDefaults.sampleRate);
            CHECK(config.audio.masterGain == moduleDefaults.masterGain);
            CHECK(config.audio.dopplerFactor == moduleDefaults.dopplerFactor);
            // engine_config.h builds without the audio module, so it repeats the constant as a literal.
            CHECK(config.audio.speedOfSound == DEFAULT_SPEED_OF_SOUND);
        }
#else
        MESSAGE("built without the audio module: the audio_settings half of the name check does not apply");
#endif

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        {
            using namespace conjure::physics;
            static_assert(std::is_same_v<physics_settings, conjure::physics::physics_settings>);
            const physics_settings moduleDefaults = {};
            CHECK(config.physics.gravity == moduleDefaults.gravity);
            CHECK(config.physics.maxBodies == moduleDefaults.maxBodies);
        }
#else
        MESSAGE("built without the physics module: the physics_settings half of the name check does not apply");
#endif
    }

    TEST_CASE("engine_config - only the editor holds a project's code back") {
        for (engine_config config : {engine_config::defaults(), engine_config::headless_defaults()}) {
            CHECK(config.runsProjectCode);
            config.runsProjectCode = false;
            CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
            config.editor = true;
            CONJURE_CHECK_OK(config.validate());
        }
    }

    TEST_CASE("engine_config - validate rejects a non-positive fixed delta") {
        engine_config config = engine_config::defaults();
        config.time.fixedDeltaSeconds = 0.0f;
        CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
        CHECK(config.validate().get_error().message().find("fixedDeltaSeconds") != std::string::npos);
    }

    TEST_CASE("engine_config - validate rejects a max frame delta below the fixed delta") {
        engine_config config = engine_config::defaults();
        config.time.maxFrameDeltaSeconds = config.time.fixedDeltaSeconds * 0.5f;
        CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
        CHECK(config.validate().get_error().message().find("maxFrameDeltaSeconds") != std::string::npos);
    }

    TEST_CASE("engine_config - validate rejects zero fixed steps per frame") {
        engine_config config = engine_config::defaults();
        config.time.maxFixedStepsPerFrame = 0;
        CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
    }

    TEST_CASE("engine_config - validate rejects a negative forced delta and a negative time scale") {
        engine_config config = engine_config::defaults();
        config.time.forcedFrameDeltaSeconds = -0.1f;
        CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
        config = engine_config::defaults();
        config.time.timeScale = -1.0f;
        CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
        config = engine_config::defaults();
        config.time.timeScale = std::numeric_limits<f32>::quiet_NaN();
        CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
    }

    TEST_CASE("engine_config - validate rejects a forced frame delta above maxFrameDeltaSeconds") {
        // begin_frame clamps every delta to maxFrameDeltaSeconds, so a larger forced delta would silently shrink.
        engine_config config = engine_config::defaults();
        config.time.forcedFrameDeltaSeconds = 0.5f;
        const core::result<void> rejected = config.validate();
        CONJURE_CHECK_ERROR(rejected, engine_error::INVALID_CONFIG);
        REQUIRE_FALSE(rejected.has_value());
        CHECK(rejected.get_error().message().find("forcedFrameDeltaSeconds") != std::string::npos);
        config.time.forcedFrameDeltaSeconds = config.time.maxFrameDeltaSeconds;
        CONJURE_CHECK_OK(config.validate());
    }

    TEST_CASE("engine_config - validate rejects a zero window size unless headless") {
        engine_config config = engine_config::defaults();
        config.window.width = 0;
        CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
        engine_config headless = engine_config::headless_defaults();
        headless.window.width = 0;
        headless.window.height = 0;
        CONJURE_CHECK_OK(headless.validate());
    }

    TEST_CASE("engine_config - validate rejects the null device unless headless") {
        engine_config config = engine_config::defaults();
        config.rendering.backend = rhi_backend_choice::NULL_DEVICE;
        CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
    }

    TEST_CASE("engine_config - validate rejects a real backend on a headless application") {
        engine_config config = engine_config::headless_defaults();
        config.rendering.enabled = true;
        config.rendering.backend = rhi_backend_choice::D3D12;
        CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
        config.rendering.backend = rhi_backend_choice::NULL_DEVICE;
        CONJURE_CHECK_OK(config.validate());
    }

    TEST_CASE("engine_config - the off-screen fields default to no target, no debug view and a hardware adapter") {
        for (const engine_config &config : {engine_config::defaults(), engine_config::headless_defaults()}) {
            CAPTURE(config.headless);
            CHECK_FALSE(config.rendering.preferSoftwareAdapter);
            CHECK(config.rendering.offscreenWidth == 0);
            CHECK(config.rendering.offscreenHeight == 0);
            CHECK(config.rendering.offscreenDebugView == offscreen_debug_view::NONE);
        }
        CHECK(MAX_OFFSCREEN_EXTENT == 16384);
    }

    TEST_CASE("regression - code sweep W5-GOLDEN-NIGHTLY-B a headless real backend validates with a size or software") {
        // Before W5-GOLDEN-NIGHTLY-B a headless application with rendering on was refused on every backend but the
        // null device, so nothing could render without a window. An off-screen size (a headless runtime's target)
        // or the software adapter (the editor's --offscreen --software-adapter) now lets it create a real device.
        engine_config config = engine_config::headless_defaults();
        config.rendering.enabled = true;
        SUBCASE("with an off-screen size") {
            config.rendering.offscreenWidth = 64;
            config.rendering.offscreenHeight = 48;
        }
        SUBCASE("with the software adapter") {
            config.rendering.preferSoftwareAdapter = true;
        }
        SUBCASE("with both") {
            config.rendering.offscreenWidth = 64;
            config.rendering.offscreenHeight = 48;
            config.rendering.preferSoftwareAdapter = true;
        }
        for (const rhi_backend_choice backend :
             {rhi_backend_choice::AUTO, rhi_backend_choice::D3D12, rhi_backend_choice::VULKAN}) {
            const std::string_view backendName = to_string(backend);
            CAPTURE(backendName);
            config.rendering.backend = backend;
            CONJURE_CHECK_OK(config.validate());
        }
    }

    TEST_CASE("engine_config - validate keeps refusing a headless real backend with neither a size nor software") {
        engine_config config = engine_config::headless_defaults();
        config.rendering.enabled = true;
        for (const rhi_backend_choice backend :
             {rhi_backend_choice::AUTO, rhi_backend_choice::D3D12, rhi_backend_choice::VULKAN}) {
            const std::string_view backendName = to_string(backend);
            CAPTURE(backendName);
            config.rendering.backend = backend;
            const core::result<void> rejected = config.validate();
            CONJURE_CHECK_ERROR(rejected, engine_error::INVALID_CONFIG);
            REQUIRE_FALSE(rejected.has_value());
            CHECK(rejected.get_error().message().find("rendering.backend") != std::string::npos);
            CHECK(rejected.get_error().message().find("renders on the null device only") != std::string::npos);
        }
        // The rule is about rendering: a headless run with rendering off names whatever backend it likes, and the
        // software adapter on the null device or in a windowed run changes nothing.
        config.rendering.enabled = false;
        CONJURE_CHECK_OK(config.validate());
        config.rendering.enabled = true;
        config.rendering.backend = rhi_backend_choice::NULL_DEVICE;
        config.rendering.preferSoftwareAdapter = true;
        CONJURE_CHECK_OK(config.validate());
        engine_config windowed = engine_config::defaults();
        windowed.rendering.preferSoftwareAdapter = true;
        CONJURE_CHECK_OK(windowed.validate());
    }

    TEST_CASE("engine_config - validate refuses an off-screen size with one zero side or a side above the maximum") {
        engine_config config = engine_config::headless_defaults();
        config.rendering.enabled = true;
        config.rendering.backend = rhi_backend_choice::D3D12;
        struct sized {
            u32 width = 0;
            u32 height = 0;
        };
        sized size = {};
        SUBCASE("a zero width") {
            size = {0, 64};
        }
        SUBCASE("a zero height") {
            size = {64, 0};
        }
        SUBCASE("a width one above the maximum") {
            size = {MAX_OFFSCREEN_EXTENT + 1, 64};
        }
        SUBCASE("a height one above the maximum") {
            size = {64, MAX_OFFSCREEN_EXTENT + 1};
        }
        SUBCASE("one zero side with the other above the maximum") {
            size = {0, MAX_OFFSCREEN_EXTENT + 1};
        }
        CAPTURE(size.width);
        CAPTURE(size.height);
        config.rendering.offscreenWidth = size.width;
        config.rendering.offscreenHeight = size.height;
        // The software adapter would make the headless backend valid on its own; the size is refused all the same.
        config.rendering.preferSoftwareAdapter = true;
        const core::result<void> rejected = config.validate();
        CONJURE_CHECK_ERROR(rejected, engine_error::INVALID_CONFIG);
        REQUIRE_FALSE(rejected.has_value());
        CHECK(rejected.get_error().message().find("rendering.offscreen") != std::string::npos);
        const std::string named = std::format("{} x {}", size.width, size.height);
        CHECK(rejected.get_error().message().find(named) != std::string::npos);

        // The largest side and a 1 x 1 target are valid.
        config.rendering.offscreenWidth = MAX_OFFSCREEN_EXTENT;
        config.rendering.offscreenHeight = MAX_OFFSCREEN_EXTENT;
        CONJURE_CHECK_OK(config.validate());
        config.rendering.offscreenWidth = 1;
        config.rendering.offscreenHeight = 1;
        CONJURE_CHECK_OK(config.validate());
    }

    TEST_CASE("engine_config - validate refuses an off-screen size outside a headless runtime on a real backend") {
        engine_config config = engine_config::headless_defaults();
        config.rendering.enabled = true;
        config.rendering.backend = rhi_backend_choice::VULKAN;
        config.rendering.offscreenWidth = 32;
        config.rendering.offscreenHeight = 32;
        CONJURE_REQUIRE_OK(config.validate());
        SUBCASE("a windowed run") {
            config.headless = false;
        }
        SUBCASE("the editor, even with the software adapter") {
            config.editor = true;
            config.rendering.preferSoftwareAdapter = true;
        }
        SUBCASE("rendering off") {
            config.rendering.enabled = false;
        }
        SUBCASE("the null device") {
            config.rendering.backend = rhi_backend_choice::NULL_DEVICE;
        }
        const core::result<void> rejected = config.validate();
        CONJURE_CHECK_ERROR(rejected, engine_error::INVALID_CONFIG);
        REQUIRE_FALSE(rejected.has_value());
        CHECK(rejected.get_error().message().find("rendering.offscreen") != std::string::npos);
    }

    TEST_CASE("engine_config - validate refuses an off-screen debug view without an off-screen size") {
        engine_config config = engine_config::headless_defaults();
        config.rendering.offscreenDebugView = offscreen_debug_view::AMBIENT_OCCLUSION;
        SUBCASE("rendering off on the null device") {
        }
        SUBCASE("a headless run on the software adapter") {
            config.rendering.enabled = true;
            config.rendering.backend = rhi_backend_choice::D3D12;
            config.rendering.preferSoftwareAdapter = true;
        }
        const core::result<void> rejected = config.validate();
        CONJURE_CHECK_ERROR(rejected, engine_error::INVALID_CONFIG);
        REQUIRE_FALSE(rejected.has_value());
        CHECK(rejected.get_error().message().find("rendering.offscreenDebugView") != std::string::npos);

        // With a target the view is valid; NONE needs none.
        config.rendering.enabled = true;
        config.rendering.backend = rhi_backend_choice::D3D12;
        config.rendering.offscreenWidth = 16;
        config.rendering.offscreenHeight = 16;
        CONJURE_CHECK_OK(config.validate());
        config.rendering.offscreenWidth = 0;
        config.rendering.offscreenHeight = 0;
        config.rendering.offscreenDebugView = offscreen_debug_view::NONE;
        config.rendering.preferSoftwareAdapter = true;
        CONJURE_CHECK_OK(config.validate());
    }

    TEST_CASE("engine_config - rendering settings compare equal only when every off-screen field matches") {
        const rendering_settings base = {};
        CHECK(base == rendering_settings{});
        rendering_settings changed = base;
        SUBCASE("preferSoftwareAdapter") {
            changed.preferSoftwareAdapter = true;
        }
        SUBCASE("offscreenWidth") {
            changed.offscreenWidth = 1;
        }
        SUBCASE("offscreenHeight") {
            changed.offscreenHeight = 1;
        }
        SUBCASE("offscreenDebugView") {
            changed.offscreenDebugView = offscreen_debug_view::AMBIENT_OCCLUSION;
        }
        CHECK_FALSE(changed == base);
        engine_config left = engine_config::defaults();
        engine_config right = left;
        right.rendering = changed;
        CHECK_FALSE(left == right);
    }

    TEST_CASE("engine_config - validate rejects a thread block larger than the arena") {
        engine_config config = engine_config::defaults();
        config.memory.frameThreadBlockBytes = config.memory.frameArenaBytes + 1;
        CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
    }

    TEST_CASE("engine_config - validate rejects a negative master gain and too many workers") {
        engine_config config = engine_config::defaults();
        config.audio.masterGain = -1.0f;
        CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
        config = engine_config::defaults();
        config.jobs.workerCount = 257;
        CONJURE_CHECK_ERROR(config.validate(), engine_error::INVALID_CONFIG);
    }

    TEST_CASE("engine_config - the worker-count bound is job_system's MAX_WORKER_COUNT") {
        // validate() rejects exactly what job_system::start would refuse and names the bound in its message.
        engine_config config = engine_config::headless_defaults();
        config.jobs.workerCount = core::jobs::MAX_WORKER_COUNT;
        CONJURE_CHECK_OK(config.validate());
        config.jobs.workerCount = core::jobs::MAX_WORKER_COUNT + 1;
        const core::result<void> rejected = config.validate();
        CONJURE_CHECK_ERROR(rejected, engine_error::INVALID_CONFIG);
        REQUIRE_FALSE(rejected.has_value());
        const std::string message = rejected.get_error().message();
        CHECK(message.find("jobs.workerCount") != std::string::npos);
        CHECK(message.find(std::to_string(core::jobs::MAX_WORKER_COUNT)) != std::string::npos);
    }

    TEST_CASE("regression - code sweep F458 a Debug build defaults to the debug layer, not GPU-based validation") {
        // GPU-based validation slows every frame down; a Debug run asks for it explicitly. The other
        // configurations start without validation. headless_defaults() starts from defaults() and keeps the level.
        const engine_config config = engine_config::defaults();
        const engine_config headless = engine_config::headless_defaults();
#if CONJURE_DEBUG
        CHECK(config.rendering.gpuValidation == gpu_validation_level::DEBUG_LAYER);
#else
        CHECK(config.rendering.gpuValidation == gpu_validation_level::OFF);
#endif
        CHECK(headless.rendering.gpuValidation == config.rendering.gpuValidation);
        // A section built by hand starts at OFF: the build default comes from defaults() alone.
        const rendering_settings plain = {};
        CHECK(plain.gpuValidation == gpu_validation_level::OFF);
    }

    TEST_CASE("engine_config - GPU validation levels are ordered and named as project.json spells them") {
        // project::apply_to raises the level with std::max, which relies on this order.
        CHECK(gpu_validation_level::OFF < gpu_validation_level::DEBUG_LAYER);
        CHECK(gpu_validation_level::DEBUG_LAYER < gpu_validation_level::GPU_BASED);

        const std::array<gpu_validation_level, 3> levels = {
            gpu_validation_level::OFF, gpu_validation_level::DEBUG_LAYER, gpu_validation_level::GPU_BASED
        };
        const std::array<std::string_view, 3> names = {"off", "debug_layer", "gpu_based"};
        for (usize index = 0; index < levels.size(); ++index) {
            CAPTURE(index);
            CHECK(to_string(levels[index]) == names[index]);
            const core::result<gpu_validation_level> parsed = parse_gpu_validation_level(names[index]);
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value() == levels[index]);
        }

        SUBCASE("the names parse in any case") {
            const core::result<gpu_validation_level> upper = parse_gpu_validation_level("GPU_Based");
            CONJURE_REQUIRE_OK(upper);
            CHECK(upper.value() == gpu_validation_level::GPU_BASED);
        }
        SUBCASE("the command-line spellings, booleans and empty text are BAD_ARGUMENTS naming the value") {
            const std::array<std::string_view, 6> refused = {"debug", "gpu", "true", "false", "", "debug layer"};
            for (const std::string_view text : refused) {
                CAPTURE(text);
                const core::result<gpu_validation_level> parsed = parse_gpu_validation_level(text);
                CONJURE_CHECK_ERROR(parsed, engine_error::BAD_ARGUMENTS);
                REQUIRE_FALSE(parsed.has_value());
                CHECK(parsed.get_error().message().find(std::format("'{}'", text)) != std::string::npos);
            }
        }
    }

    TEST_CASE("regression - code sweep F458 each GPU validation level starts the device with its own flags") {
        // rhi_subsystem maps the level onto rhi::device_desc: OFF neither flag, DEBUG_LAYER the debug layer only
        // (before F458 a Debug run always added GPU-based validation too), GPU_BASED both. The null device keeps
        // the description it was created with, so the flags are visible here; only D3D12 acts on the second.
        struct expectation {
            gpu_validation_level level = gpu_validation_level::OFF;
            bool debugLayer = false;
            bool gpuBased = false;
        };
        expectation expected = {};
        SUBCASE("off") {
            expected = {gpu_validation_level::OFF, false, false};
        }
        SUBCASE("debug layer") {
            expected = {gpu_validation_level::DEBUG_LAYER, true, false};
        }
        SUBCASE("gpu based") {
            expected = {gpu_validation_level::GPU_BASED, true, true};
        }
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        config.rendering.gpuValidation = expected.level;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().device != nullptr);
        CHECK(app.context().device->desc().enableDebugLayer == expected.debugLayer);
        CHECK(app.context().device->desc().enableGpuValidation == expected.gpuBased);
        app.shutdown();
    }

    TEST_CASE("engine_config - automatic worker count is hardware minus one clamped to the range") {
        jobs_settings automatic = {};
        CHECK(automatic.workerCount == AUTO_WORKER_COUNT);
        CHECK(resolve_worker_count(automatic, 1) == MIN_AUTO_WORKER_COUNT);
        CHECK(resolve_worker_count(automatic, 0) == MIN_AUTO_WORKER_COUNT);
        CHECK(resolve_worker_count(automatic, 9) == 8);
        CHECK(resolve_worker_count(automatic, 64) == MAX_AUTO_WORKER_COUNT);
        jobs_settings explicitCount = {};
        explicitCount.workerCount = 3;
        CHECK(resolve_worker_count(explicitCount, 64) == 3);
        CHECK(resolve_worker_count(automatic) >= MIN_AUTO_WORKER_COUNT);
    }

    TEST_CASE("engine_config - a worker count of zero is the inline job mode and validates") {
        // 08_testing.md D4: 0 = every job runs on the calling thread, the determinism baseline.
        jobs_settings inlineJobs = {};
        inlineJobs.workerCount = 0;
        CHECK(resolve_worker_count(inlineJobs, 64) == 0);
        engine_config config = engine_config::headless_defaults();
        config.jobs.workerCount = 0;
        CONJURE_CHECK_OK(config.validate());
        config.jobs.workerCount = AUTO_WORKER_COUNT;
        CONJURE_CHECK_OK(config.validate());
    }

    TEST_CASE("engine_config - enum names round-trip through parse and to_string") {
        const std::array<rhi_backend_choice, 4> rhiChoices = {
            rhi_backend_choice::AUTO,
            rhi_backend_choice::D3D12,
            rhi_backend_choice::VULKAN,
            rhi_backend_choice::NULL_DEVICE,
        };
        for (const rhi_backend_choice value : rhiChoices) {
            const core::result<rhi_backend_choice> parsed = parse_rhi_backend_choice(to_string(value));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value() == value);
        }
        const std::array<audio_backend_choice, 3> audioChoices = {
            audio_backend_choice::AUTO, audio_backend_choice::MINIAUDIO, audio_backend_choice::NULL_DEVICE
        };
        for (const audio_backend_choice value : audioChoices) {
            const core::result<audio_backend_choice> parsed = parse_audio_backend_choice(to_string(value));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value() == value);
        }
        const std::array<script_export_mode, 2> exportModes = {
            script_export_mode::FRAMEWORK_DEPENDENT, script_export_mode::SELF_CONTAINED
        };
        for (const script_export_mode value : exportModes) {
            const core::result<script_export_mode> parsed = parse_script_export_mode(to_string(value));
            CONJURE_REQUIRE_OK(parsed);
            CHECK(parsed.value() == value);
        }
        CONJURE_CHECK_ERROR(parse_rhi_backend_choice("metal"), engine_error::BAD_ARGUMENTS);
        CONJURE_CHECK_ERROR(parse_audio_backend_choice("wasapi"), engine_error::BAD_ARGUMENTS);
        CONJURE_CHECK_ERROR(parse_script_export_mode("portable"), engine_error::BAD_ARGUMENTS);
    }
}
