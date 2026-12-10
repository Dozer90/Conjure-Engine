#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "engine_test_support.h"

#include "engine/engine_services.h"
#include "engine/frame_loop.h"

#include "conjure/core/error.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/exit_code.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"
#include "conjure/rhi/device.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/native_window.h"
    #include "conjure/rhi/null_device_stats.h"
    #include "conjure/rhi/shader_library.h"
    #include "conjure/rhi/swapchain.h"
#endif

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The failure rules of docs/design/06_engine_loop.md 6 and the render-failure cases of 06 10, run headless on
// the null device: a render_frame failure is logged once per distinct message and three consecutive ones quit
// with RUNTIME_FAILURE, a successful frame resets the count, device loss maps to DEVICE_LOST, and a resize
// without a swapchain is harmless. The swapchain cases (a resize retried in the next frame, an OUT_OF_DATE swapchain
// resized) drive frame_loop over services of their own, because the application builds no swapchain on the null
// window.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    [[nodiscard]] usize count_containing(const std::vector<std::string> &messages, std::string_view text) {
        return static_cast<usize>(std::count_if(messages.begin(), messages.end(), [text](const std::string &message) {
            return message.find(text) != std::string::npos;
        }));
    }

    [[nodiscard]] core::error disk_full() {
        return core::error(core::error_code::IO_FAILURE, "disk full");
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    constexpr u32 LOOP_WINDOW_WIDTH = 320;
    constexpr u32 LOOP_WINDOW_HEIGHT = 180;

    /// <summary>
    /// A frame_loop presenting to a null swapchain: a null window, the null device, a null swapchain of the window's
    /// size and a renderer presenting to it, in services of its own. The initialised headless application supplies
    /// the time, the layers and the pacer the loop reads as its friend; the application's own loop is not run.
    /// </summary>
    class presenting_loop {
        public:
            application app;
            engine_services services = {};
            platform::null_backend *window = nullptr;
            std::unique_ptr<frame_loop> loop = nullptr;

        public:
            presenting_loop() :
                app(engine_test::make_desc(engine_test::inline_config())) {
                REQUIRE_FALSE(engine_test::shader_directory().empty());
                CONJURE_REQUIRE_OK(app.initialise());
                platform::window_desc windowDesc = {};
                windowDesc.backend = platform::backend_kind::NULL_BACKEND;
                windowDesc.width = LOOP_WINDOW_WIDTH;
                windowDesc.height = LOOP_WINDOW_HEIGHT;
                std::unique_ptr<platform::null_backend> createdWindow = platform::null_backend::create(windowDesc);
                REQUIRE(createdWindow != nullptr);
                window = createdWindow.get();
                services.window = std::move(createdWindow);

                rhi::device_desc deviceDesc = {};
                deviceDesc.backend = rhi::graphics_backend::NULL_DEVICE;
                core::result<std::unique_ptr<rhi::device>> device = rhi::device::create(deviceDesc);
                CONJURE_REQUIRE_OK(device);
                services.device = std::move(device).value();
                core::result<std::unique_ptr<rhi::shader_library>> shaders =
                  rhi::shader_library::open(*services.device, engine_test::shader_directory());
                CONJURE_REQUIRE_OK(shaders);
                services.shaders = std::move(shaders).value();
                const math::uvec2 size = window->framebuffer_size();
                rhi::swapchain_desc swapchainDesc = {};
                swapchainDesc.width = size.x;
                swapchainDesc.height = size.y;
                swapchainDesc.vsync = false;
                core::result<std::unique_ptr<rhi::swapchain>> swapchain =
                  rhi::swapchain::create(*services.device, rhi::native_window(), swapchainDesc);
                CONJURE_REQUIRE_OK(swapchain);
                services.swapchain = std::move(swapchain).value();
                core::result<std::unique_ptr<renderer::renderer>> created =
                  renderer::renderer::create(presenting_desc());
                CONJURE_REQUIRE_OK(created);
                services.renderer = std::move(created).value();
                loop = std::make_unique<frame_loop>(app, services);
            }

            ~presenting_loop() {
                loop.reset();
                services.renderer.reset();
                app.shutdown();
            }

            presenting_loop(const presenting_loop &) = delete;
            presenting_loop &operator=(const presenting_loop &) = delete;

        public:
            /// <summary>
            /// The description of a renderer presenting to the swapchain, with small shadow maps and no ImGui.
            /// </summary>
            [[nodiscard]] renderer::renderer_desc presenting_desc() const {
                renderer::renderer_desc desc = {};
                desc.device = services.device.get();
                desc.swapchain = services.swapchain.get();
                desc.shaders = services.shaders.get();
                desc.cascadeResolution = 256;
                desc.atlasResolution = 256;
                desc.enableImGui = false;
                return desc;
            }

            /// <summary>
            /// Another renderer on the same swapchain that has drawn one view into it: until it is destroyed its
            /// framebuffer holds a back buffer, so the null swapchain refuses to resize, as DXGI's ResizeBuffers
            /// does while a back buffer is referenced (code sweep F044).
            /// </summary>
            [[nodiscard]] std::unique_ptr<renderer::renderer> make_back_buffer_holder() const {
                core::result<std::unique_ptr<renderer::renderer>> holder =
                  renderer::renderer::create(presenting_desc());
                CONJURE_REQUIRE_OK(holder);
                renderer::render_scene scene = {};
                scene.views.push_back(renderer::render_view());
                CONJURE_REQUIRE_OK(holder.value()->render(scene));
                return std::move(holder).value();
            }

            [[nodiscard]] math::uvec2 swapchain_size() const {
                return math::uvec2(services.swapchain->desc().width, services.swapchain->desc().height);
            }

            [[nodiscard]] u32 swapchain_resizes() const {
                const std::optional<rhi::null_device_stats> stats = services.device->null_stats();
                REQUIRE(stats.has_value());
                return stats->resizes;
            }
    };
#endif
}

TEST_SUITE("engine/render_failure") {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("render_failure - three consecutive render failures quit with RUNTIME_FAILURE and log once") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        logs.allow_errors();
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().renderer != nullptr);

        app.inject_render_failure(disk_full(), 3);
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.is_quit_requested());
        CHECK(app.current_exit_code() == exit_code::OK);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.is_quit_requested());
        CHECK(app.current_exit_code() == exit_code::RUNTIME_FAILURE);

        // The renderer kept running (its verdict was overruled after the fact) and the identical message was
        // logged once, followed by the escalation.
        CHECK(app.context().renderer->frame_count() == 3);
        const std::vector<std::string> errors = logs.messages(core::log_level::ERR);
        CHECK(count_containing(errors, "render_frame failed") == 1);
        CHECK(count_containing(errors, "disk full") == 1);
        CHECK(count_containing(errors, "consecutive render failures") == 1);
        app.shutdown();
    }

    TEST_CASE("render_failure - a successful frame resets the consecutive failure count") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        logs.allow_errors();
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());

        app.inject_render_failure(disk_full(), 2);
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());    // the injection is spent: this frame renders
        app.inject_render_failure(disk_full(), 2);
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.is_quit_requested());
        CHECK(app.current_exit_code() == exit_code::OK);

        // A different message is logged again; the same one is not.
        CONJURE_REQUIRE_OK(app.step_frame());
        app.inject_render_failure(core::error(core::error_code::IO_FAILURE, "other reason"), 1);
        CONJURE_REQUIRE_OK(app.step_frame());
        const std::vector<std::string> errors = logs.messages(core::log_level::ERR);
        CHECK(count_containing(errors, "disk full") == 2);
        CHECK(count_containing(errors, "other reason") == 1);
        CHECK_FALSE(app.is_quit_requested());
        app.shutdown();
    }

    TEST_CASE("render_failure - a lost device quits with DEVICE_LOST after on_device_lost") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        logs.allow_errors();
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().device != nullptr);
        REQUIRE(app.context().renderer != nullptr);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.context().renderer->is_lost());

        app.context().device->simulate_device_loss();
        CHECK(app.context().device->is_lost());
        CONJURE_REQUIRE_OK(app.step_frame());    // the frame completes; the loop asks run() to stop
        CHECK(app.is_quit_requested());
        CHECK(app.current_exit_code() == exit_code::DEVICE_LOST);
        CHECK(app.context().renderer->is_lost());
        CHECK(logs.contains(core::log_level::ERR, "graphics device lost"));
        CHECK(app.run() == static_cast<int>(exit_code::DEVICE_LOST));
        CHECK(app.state() == application_state::STOPPED);
    }

    TEST_CASE("render_failure - injecting a failure with zero frames disarms the hook") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        app.inject_render_failure(disk_full(), 5);
        app.inject_render_failure(disk_full(), 0);
        for (u32 frame = 0; frame < 5; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
        }
        CHECK_FALSE(app.is_quit_requested());
        CHECK(logs.count(core::log_level::ERR) == 0);
        app.shutdown();
    }
#endif

    TEST_CASE("render_failure - a framebuffer resize without a swapchain reaches the layers and nothing else") {
        log_capture logs = {};
        std::vector<std::string> log = {};
        engine_config config = engine_test::inline_config();
        application app(engine_test::make_desc(config));
        app.layers().push_layer(std::make_unique<engine_test::probe_layer>("L", log));
        CONJURE_REQUIRE_OK(app.initialise());
        platform::null_backend *window = app.context().window->as_null();
        REQUIRE(window != nullptr);
        CONJURE_REQUIRE_OK(app.step_frame());
        log.clear();

        // Headless: no swapchain, so apply_resize has nothing to resize and must neither fail nor retry.
        window->simulate_resize(800, 600);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.context().window->framebuffer_size() == math::uvec2(800, 600));
        CHECK(engine_test::filter_log(log, "L.event").size() == 1);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.is_quit_requested());
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
        app.shutdown();
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("regression - code sweep A13-1 a swapchain resize that fails once is retried in the next frame") {
        // The retry ran in the frame that failed, straight after the pump, with nothing changed in between, so one
        // transient failure became the second and quit with RUNTIME_FAILURE (06_engine_loop.md 6: retry once next
        // frame).
        log_capture logs = {};
        presenting_loop fixture = {};
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        const u32 resizesBefore = fixture.swapchain_resizes();
        std::unique_ptr<renderer::renderer> holder = fixture.make_back_buffer_holder();

        fixture.window->simulate_resize(400, 200);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK(logs.contains(core::log_level::WARN, "swapchain resize failed, retrying next frame"));
        CHECK(fixture.swapchain_size() == math::uvec2(LOOP_WINDOW_WIDTH, LOOP_WINDOW_HEIGHT));
        CHECK_FALSE(fixture.app.is_quit_requested());

        // Whatever held the back buffer lets go between the frames; the next frame's retry succeeds.
        holder.reset();
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK(fixture.swapchain_size() == math::uvec2(400, 200));
        CHECK(fixture.swapchain_resizes() == resizesBefore + 1);
        CHECK_FALSE(fixture.app.is_quit_requested());
        CHECK(fixture.app.current_exit_code() == exit_code::OK);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK(fixture.swapchain_resizes() == resizesBefore + 1);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("frame_loop - a resize that fails in the next frame as well quits with RUNTIME_FAILURE") {
        log_capture logs = {};
        logs.allow_errors();
        presenting_loop fixture = {};
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        const std::unique_ptr<renderer::renderer> holder = fixture.make_back_buffer_holder();

        fixture.window->simulate_resize(400, 200);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK_FALSE(fixture.app.is_quit_requested());
        CHECK(logs.count(core::log_level::ERR) == 0);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK(fixture.app.is_quit_requested());
        CHECK(fixture.app.current_exit_code() == exit_code::RUNTIME_FAILURE);
        CHECK(logs.contains(core::log_level::ERR, "swapchain resize failed twice"));
    }

    TEST_CASE("frame_loop - a newer framebuffer size replaces the pending retry of a failed resize") {
        log_capture logs = {};
        presenting_loop fixture = {};
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        const u32 resizesBefore = fixture.swapchain_resizes();
        std::unique_ptr<renderer::renderer> holder = fixture.make_back_buffer_holder();

        fixture.window->simulate_resize(400, 200);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        holder.reset();
        // The next pump brings a newer size: only it is applied, the stale retry never is.
        fixture.window->simulate_resize(480, 270);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK(fixture.swapchain_size() == math::uvec2(480, 270));
        CHECK(fixture.swapchain_resizes() == resizesBefore + 1);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK(fixture.swapchain_size() == math::uvec2(480, 270));
        CHECK(fixture.swapchain_resizes() == resizesBefore + 1);
        CHECK_FALSE(fixture.app.is_quit_requested());
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("regression - code sweep A13-1 a newer size that fails once gets a retry of its own") {
        // The newer size replaced the pending retry but inherited its failure count, so its first failure counted as
        // the second and quit with RUNTIME_FAILURE: a live drag that failed transiently twice ended the process.
        log_capture logs = {};
        presenting_loop fixture = {};
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        const u32 resizesBefore = fixture.swapchain_resizes();
        std::unique_ptr<renderer::renderer> holder = fixture.make_back_buffer_holder();

        fixture.window->simulate_resize(400, 200);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        // The drag goes on, and the newer size fails the same way.
        fixture.window->simulate_resize(480, 270);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK_FALSE(fixture.app.is_quit_requested());
        CHECK(logs.count(core::log_level::ERR) == 0);
        CHECK(fixture.swapchain_resizes() == resizesBefore);

        holder.reset();
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK(fixture.swapchain_size() == math::uvec2(480, 270));
        CHECK(fixture.swapchain_resizes() == resizesBefore + 1);
        CHECK_FALSE(fixture.app.is_quit_requested());
        CHECK(fixture.app.current_exit_code() == exit_code::OK);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("frame_loop - a resize event of the pending retry's own size is that retry and counts toward the quit") {
        log_capture logs = {};
        logs.allow_errors();
        presenting_loop fixture = {};
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        const std::unique_ptr<renderer::renderer> holder = fixture.make_back_buffer_holder();

        fixture.window->simulate_resize(400, 200);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        fixture.window->simulate_resize(400, 200);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK(fixture.app.is_quit_requested());
        CHECK(fixture.app.current_exit_code() == exit_code::RUNTIME_FAILURE);
        CHECK(logs.contains(core::log_level::ERR, "swapchain resize failed twice"));
    }

    TEST_CASE("regression - code sweep L-port-1 an OUT_OF_DATE swapchain is resized to the framebuffer size") {
        // A Vulkan surface can go out of date at the same size (a display mode or output change): no resize event
        // comes, and nothing answered OUT_OF_DATE, so every later acquire failed and the window froze for good.
        log_capture logs = {};
        presenting_loop fixture = {};
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        const u32 resizesBefore = fixture.swapchain_resizes();

        fixture.services.device->inject_null_fault(rhi::null_fault::ACQUIRE_OUT_OF_DATE);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK(fixture.services.renderer->stats().swapchainOutOfDate);
        CHECK(fixture.swapchain_resizes() == resizesBefore);

        // The next frame resizes the swapchain to the window's framebuffer size before it renders, and acquires.
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK(fixture.swapchain_resizes() == resizesBefore + 1);
        CHECK(fixture.swapchain_size() == fixture.window->framebuffer_size());
        CHECK_FALSE(fixture.services.renderer->stats().swapchainOutOfDate);
        CONJURE_REQUIRE_OK(fixture.loop->run_frame(std::nullopt));
        CHECK(fixture.swapchain_resizes() == resizesBefore + 1);
        CHECK_FALSE(fixture.app.is_quit_requested());
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
#endif
}
