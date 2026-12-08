#include "conjure/testing/doctest.h"

#include "conjure/testing/golden_image.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "golden_test_support.h"

#include "conjure/core/image.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

// The editor goldens of docs/design/08_testing.md 6.2, beside the engine scenes of test_golden_scenes.cpp and on the
// same software adapter (D3D12's WARP on Windows, the CPU Vulkan driver elsewhere: lavapipe in the nightly):
//
//   imgui_frame     one fixed Dear ImGui frame drawn by the renderer's imgui_renderer into a 640 x 360 RGBA8 sRGB
//                   texture, in builds with the editor and Dear ImGui (CONJURE_GOLDEN_IMGUI_FRAME)
//   ai_screenshot   the picture an AI client gets from view.screenshot of an in-process headless editor that renders
//                   off-screen on the software adapter, in builds with the editor core (CONJURE_GOLDEN_AI_SCREENSHOT)
//
// Both compare with tests/golden/reference/<name>/<backend>.jxl. A build without the editor compiles this file to
// nothing; like the scene cases, both are registered with CTest only when CONJURE_TEST_GOLDEN_IMAGES is ON, and run
// directly in a build with the option OFF they skip where the software adapter is missing and otherwise fail at
// require_golden_run with the message render_offscreen refuses with.

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR

#if defined(CONJURE_GOLDEN_IMGUI_FRAME) && CONJURE_GOLDEN_IMGUI_FRAME
    #include "renderer_imgui_frame_support.h"

    #include "conjure/core/math.h"
    #include "conjure/renderer/imgui_renderer.h"
    #include "conjure/rhi/device.h"
    #include "conjure/rhi/shader_library.h"
    #include "conjure/rhi/texture_format.h"

    #include <imgui.h>

    #include <array>
#endif

#if defined(CONJURE_GOLDEN_AI_SCREENSHOT) && CONJURE_GOLDEN_AI_SCREENSHOT
    #include "conjure/assets/asset_manager.h"
    #include "conjure/core/clock.h"
    #include "conjure/core/json/document.h"
    #include "conjure/core/json/value.h"
    #include "conjure/editor/command_dispatcher.h"
    #include "conjure/editor/editor_application.h"
    #include "conjure/editor/editor_context.h"
    #include "conjure/editor/editor_error.h"
    #include "conjure/editor/editor_options.h"
    #include "conjure/editor/event_broadcaster.h"
    #include "conjure/editor/protocol/protocol_message.h"
    #include "conjure/editor/screenshot_service.h"
    #include "conjure/engine/application.h"
    #include "conjure/engine/engine_context.h"
    #include "conjure/rhi/device.h"
    #include "engine/subsystems/renderer_subsystem.h"

    #include <format>
    #include <functional>
    #include <optional>
    #include <string_view>
#endif

#include <filesystem>
#include <memory>
#include <string>
#include <utility>

using namespace conjure;
using namespace conjure::golden_test;
using namespace conjure::testing;

#if defined(CONJURE_GOLDEN_IMGUI_FRAME) && CONJURE_GOLDEN_IMGUI_FRAME

using namespace conjure::testing::imgui_frame_support;

namespace {
    // The size of the frame: that of the engine scenes (golden_options' defaults).
    constexpr u32 FRAME_WIDTH = 640;
    constexpr u32 FRAME_HEIGHT = 360;

    // The 32 samples of the frame's PlotLines: one period of a sine between 0 and 1, rounded to two decimals, so the
    // curve is the same on every platform whatever its maths library computes.
    constexpr std::array<f32, 32> PLOT_SAMPLES = {
      0.50f, 0.60f, 0.69f, 0.78f, 0.85f, 0.91f, 0.96f, 0.99f, 1.00f, 0.99f, 0.96f, 0.91f, 0.85f, 0.78f, 0.69f, 0.60f,
      0.50f, 0.40f, 0.31f, 0.22f, 0.15f, 0.09f, 0.04f, 0.01f, 0.00f, 0.01f, 0.04f, 0.09f, 0.15f, 0.22f, 0.31f, 0.40f,
    };

    /// <summary>
    /// A device on the software adapter of the platform's golden backend, without a debug layer (WARP runs without
    /// the Graphics Tools the D3D12 one needs), or the case fails.
    /// </summary>
    [[nodiscard]] std::unique_ptr<rhi::device> make_software_device() {
        rhi::device_desc desc = {};
        desc.backend = golden_backend();
        desc.preferSoftwareAdapter = true;
        core::result<std::unique_ptr<rhi::device>> created = rhi::device::create(desc);
        CONJURE_REQUIRE_OK(created);
        return std::move(created).value();
    }

    /// <summary>
    /// Builds the golden frame in the current context: one window at (20, 20), 600 x 320, holding a line of text, a
    /// button, a ticked checkbox, a slider at 0.5, a progress bar at 0.3 and the plot of PLOT_SAMPLES. Returns its
    /// draw data, valid until the next frame is begun.
    /// </summary>
    [[nodiscard]] ImDrawData *build_frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f));
        ImGui::SetNextWindowSize(ImVec2(600.0f, 320.0f));
        ImGui::Begin("Conjure golden frame");
        ImGui::Text("Dear ImGui on the software adapter");
        ImGui::Button("Button");
        bool ticked = true;
        ImGui::Checkbox("Checkbox", &ticked);
        f32 sliderValue = 0.5f;
        ImGui::SliderFloat("Slider", &sliderValue, 0.0f, 1.0f);
        ImGui::ProgressBar(0.3f);
        ImGui::PlotLines(
          "Plot",
          PLOT_SAMPLES.data(),
          static_cast<int>(PLOT_SAMPLES.size()),
          0,
          nullptr,
          0.0f,
          1.0f,
          ImVec2(0.0f, 80.0f)
        );
        ImGui::End();
        ImGui::Render();
        return ImGui::GetDrawData();
    }
}

#endif

#if defined(CONJURE_GOLDEN_AI_SCREENSHOT) && CONJURE_GOLDEN_AI_SCREENSHOT

namespace {
    // Frames the editor is pumped once the scene's assets are on the GPU, before the screenshot is asked for: the
    // settleFrames of the engine scenes.
    constexpr u32 SETTLE_FRAMES = 3;

    // The size of the screenshot: that of the engine scenes (golden_options' defaults).
    constexpr i64 SHOT_WIDTH = 640;
    constexpr i64 SHOT_HEIGHT = 360;

    // Wall-time bounds of the waits on work the editor does on other threads (code sweep FT2): the asset loads of
    // the opened scene, and the PNG the screenshot writes on a job. The dispatcher answers a request that waits longer
    // than its own timeout (editor_options::timeoutSeconds) with TIMEOUT, so the reply wait is a fallback.
    constexpr f64 ASSET_TIMEOUT_SECONDS = 60.0;
    constexpr f64 REPLY_TIMEOUT_SECONDS = 60.0;
    constexpr f64 DISPATCHER_TIMEOUT_SECONDS = 30.0;

    // What the editor logs when --offscreen falls back to the null device (editor_application::make_engine_desc).
    constexpr std::string_view NULL_FALLBACK_WARNING = "--offscreen without --software-adapter";

    // pbr_spheres: the camera, the render settings, the sun and 15 spheres.
    constexpr i64 PBR_SPHERES_ENTITIES = 18;
    constexpr u32 PBR_SPHERES_MESHES = 15;
    constexpr u32 PBR_SPHERES_LIGHTS = 1;

    /// <summary>
    /// Pumps editor frames until 'done' holds: a spin bounded by 'timeoutSeconds' of wall time, not by a frame count,
    /// because the work waited for runs on job-system workers and only wall time says how long it may take on a loaded
    /// machine. False once the time passed first. A frame that fails fails the case. The counterpart of step_until in
    /// tests/editor/editor_test_support (see editor_session_client).
    /// </summary>
    [[nodiscard]] bool pump_until(
      editor::editor_application &application,
      const std::function<bool()> &done,
      f64 timeoutSeconds
    ) {
        const f64 deadline = core::default_clock().now_seconds() + timeoutSeconds;
        while (!done()) {
            if (core::default_clock().now_seconds() >= deadline) {
                return false;
            }
            const core::result<void> pumped = application.pump_frame();
            REQUIRE_MESSAGE(pumped.has_value(), describe_error(pumped));
        }
        return true;
    }

    /// <summary>
    /// An in-process protocol client of the editor, as an AI client over TCP would be one: its requests go to the
    /// dispatcher with its client id, and an asynchronous reply comes back through its response sink while the
    /// editor is pumped. It mirrors headless_editor::send of tests/editor/editor_test_support (client registration,
    /// response sink, dispatch, pump until the reply), which is not compiled into this executable because it brings
    /// the whole editor test fixture set with it; a change to how that one paces or times out a reply belongs here
    /// too. Named apart from conjure::testing::protocol_client, the newline-delimited JSON client of
    /// test_support_engine, which this executable links.
    /// </summary>
    class editor_session_client {
        private:
            editor::editor_application *mApplication = nullptr;
            std::optional<editor::protocol_response> mReply = std::nullopt;
            u32 mClientId = 0;
            i64 mNextId = 1;

        public:
            explicit editor_session_client(editor::editor_application &application) :
                mApplication(&application) {
                editor::editor_context &context = mApplication->context();
                mClientId = context.events().register_client({});
                context.register_response_sink(mClientId, [this](const editor::protocol_response &response) {
                    mReply = response;
                });
            }

            ~editor_session_client() {
                mApplication->context().unregister_response_sink(mClientId);
                mApplication->context().events().unregister_client(mClientId);
            }

            editor_session_client(const editor_session_client &) = delete;
            editor_session_client &operator=(const editor_session_client &) = delete;
            editor_session_client(editor_session_client &&) = delete;
            editor_session_client &operator=(editor_session_client &&) = delete;

        public:
            /// <summary>
            /// Sends one request and returns its response, pumping the editor until an asynchronous one arrives.
            /// </summary>
            [[nodiscard]] editor::protocol_response send(std::string_view command, core::json::document args) {
                editor::protocol_request request = {};
                request.id = editor::make_id(mNextId);
                ++mNextId;
                request.command = std::string(command);
                request.args = std::move(args);
                request.clientId = mClientId;
                mReply.reset();
                editor::editor_context &context = mApplication->context();
                std::optional<editor::protocol_response> immediate = context.dispatcher().dispatch(request);
                if (immediate.has_value()) {
                    return std::move(immediate).value();
                }
                const std::function<bool()> replied = [this]() {
                    return mReply.has_value();
                };
                const bool answered = pump_until(*mApplication, replied, REPLY_TIMEOUT_SECONDS);
                REQUIRE_MESSAGE(answered, std::format("'{}' never answered", command));
                editor::protocol_response reply = std::move(mReply).value();
                mReply.reset();
                return reply;
            }
    };

    /// <summary>
    /// The text a failed response is reported with.
    /// </summary>
    [[nodiscard]] std::string describe(const editor::protocol_response &response) {
        return std::format("{}: {}", editor::to_string(response.errorCode), response.errorMessage);
    }

    /// <summary>
    /// True once the editor has no asset load in flight and every asset the open scene names is on the GPU.
    /// </summary>
    [[nodiscard]] bool scene_on_gpu(editor::editor_context &context) {
        const assets::asset_manager *manager = context.assets();
        const renderer::renderer *instance = context.renderer();
        if (manager == nullptr || instance == nullptr) {
            return false;
        }
        const assets::asset_manager_stats stats = manager->stats();
        if (stats.pending != 0 || stats.jobsInFlight != 0) {
            return false;
        }
        return unresolved_assets(context.world(), *instance) == 0;
    }
}

#endif

TEST_SUITE("golden/editor") {

#if defined(CONJURE_GOLDEN_IMGUI_FRAME) && CONJURE_GOLDEN_IMGUI_FRAME
    TEST_CASE("golden - imgui_frame matches its " CONJURE_GOLDEN_BACKEND " reference") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        require_golden_run();
        log_capture logs = {};
        imgui_context_scope imgui(FRAME_WIDTH, FRAME_HEIGHT);
        std::unique_ptr<rhi::device> device = make_software_device();
        REQUIRE(device->backend() == golden_backend());
        core::result<std::unique_ptr<rhi::shader_library>> shaders =
          rhi::shader_library::open(*device, shader_directory());
        CONJURE_REQUIRE_OK(shaders);
        // No resolver: the frame draws with the font atlas alone.
        core::result<std::unique_ptr<renderer::imgui_renderer>> created =
          renderer::imgui_renderer::create(*device, *shaders.value(), rhi::texture_format::RGBA8_SRGB, nullptr);
        CONJURE_REQUIRE_OK(created);
        std::unique_ptr<renderer::imgui_renderer> backend = std::move(created).value();
        const frame_target target =
          make_frame_target(*device, FRAME_WIDTH, FRAME_HEIGHT, rhi::texture_format::RGBA8_SRGB, "golden_imgui_frame");

        // The warm-up frame settles the window's first-frame layout; only the second frame is drawn.
        static_cast<void>(build_frame());
        ImDrawData *drawData = build_frame();
        // Cleared to opaque black first; the texels read back are the sRGB-encoded bytes the texture holds.
        const core::image actual =
          draw_and_read_back(*device, *backend, target, drawData, math::vec4(0.0f, 0.0f, 0.0f, 1.0f));

        // On an sRGB target the hardware encodes and the shader never does (imgui_renderer.h).
        const renderer::imgui_render_stats &stats = backend->stats();
        CHECK(stats.drawCalls >= 1);
        CHECK(stats.vertices > 0);
        CHECK(stats.commandsClipped == 0);
        CHECK(stats.srgbEncodedDraws == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);

        golden_options options = {};
        options.backendName = std::string(golden_image::platform_backend_name());
        const golden_result verdict = golden_image::compare("imgui_frame", actual, options);
        CHECK_MESSAGE(verdict.passed, verdict.message);
    }
#endif

#if defined(CONJURE_GOLDEN_AI_SCREENSHOT) && CONJURE_GOLDEN_AI_SCREENSHOT
    TEST_CASE("golden - ai_screenshot matches its " CONJURE_GOLDEN_BACKEND " reference") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        require_golden_run();
        log_capture logs = {};
        temp_directory projectCopy("golden_editor_project");
        temp_directory userConfig("golden_editor_user");
        temp_directory shots("golden_editor_shots");
        const std::filesystem::path project = stage_project(projectCopy.path());

        // A headless editor rendering off-screen on the software adapter (validate allows a real device without a
        // window only there), no TCP server, the staged golden project trusted for this session, and a scratch user
        // configuration folder instead of the user's own. No debug layer: the D3D12 debug layer needs the Graphics
        // Tools, which a runner need not have, and the engine scenes' fixture runs with validation off as well
        // (headless_engine sets gpuValidation OFF).
        editor::editor_options options = {};
        options.headless = true;
        options.offscreen = true;
        options.aiPort = u16{0};
        options.engineArguments = {"--software-adapter", "--gpu-validation", "off"};
        options.projectPath = project;
        options.trustProject = true;
        options.userConfigDirectory = userConfig.path();
        options.timeoutSeconds = DISPATCHER_TIMEOUT_SECONDS;
        editor::editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        editor::editor_context &context = application.context();

        // The software device, never the null fallback: a session on the null device would answer NOT_AVAILABLE.
        REQUIRE_FALSE_MESSAGE(
          logs.contains(core::log_level::WARN, NULL_FALLBACK_WARNING),
          "the editor fell back to the null device"
        );
        const rhi::device *device = context.engine_context().device;
        REQUIRE(device != nullptr);
        CHECK(device->backend() == golden_backend());
        CHECK(device->desc().preferSoftwareAdapter);
        REQUIRE(context.renderer() != nullptr);
        REQUIRE(context.screenshots().available());

        editor_session_client client(application);
        const editor::protocol_response opened =
          client.send("scene.open", core::json::object({{"path", "scenes/pbr_spheres.scene.json"}}));
        REQUIRE_MESSAGE(opened.ok, describe(opened));
        CHECK(opened.result.root()["entityCount"].as_i64(-1) == PBR_SPHERES_ENTITIES);

        // A scene opened from its file loads the assets it names on jobs: the picture must not depend on how fast
        // they finish, so the frames are pumped once all of them are on the GPU.
        const std::function<bool()> onGpu = [&context]() {
            return scene_on_gpu(context);
        };
        const bool settled = pump_until(application, onGpu, ASSET_TIMEOUT_SECONDS);
        REQUIRE_MESSAGE(settled, "the assets of pbr_spheres never reached the GPU");
        for (u32 frame = 0; frame < SETTLE_FRAMES; ++frame) {
            CONJURE_REQUIRE_OK(application.pump_frame());
        }

        const std::filesystem::path shot = shots.path() / "ai_screenshot.png";
        const editor::protocol_response taken = client.send(
          "view.screenshot",
          core::json::object({
            {"camera", "game"},
            {"width", SHOT_WIDTH},
            {"height", SHOT_HEIGHT},
            {"format", "png"},
            {"path", shot.generic_string()},
          })
        );
        REQUIRE_MESSAGE(taken.ok, describe(taken));

        // The frame the screenshot drew held the whole scene, every asset on the GPU.
        const engine::renderer_subsystem *subsystem =
          engine::renderer_subsystem::find(application.engine().subsystems());
        REQUIRE(subsystem != nullptr);
        CHECK(subsystem->stats().meshes == PBR_SPHERES_MESHES);
        CHECK(subsystem->stats().meshesSkipped == 0);
        CHECK(subsystem->stats().lights == PBR_SPHERES_LIGHTS);
        CHECK(unresolved_assets(context.world(), *context.renderer()) == 0);

        const core::result<core::image> actual = core::image::load_file(shot);
        CONJURE_REQUIRE_OK(actual);
        CHECK(static_cast<i64>(actual->width()) == SHOT_WIDTH);
        CHECK(static_cast<i64>(actual->height()) == SHOT_HEIGHT);
        golden_options goldenOptions = {};
        goldenOptions.backendName = std::string(golden_image::platform_backend_name());
        const golden_result verdict = golden_image::compare("ai_screenshot", actual.value(), goldenOptions);
        CHECK_MESSAGE(verdict.passed, verdict.message);
    }
#endif
}

#endif
