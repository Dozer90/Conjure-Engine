#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "engine_test_support.h"

#include "conjure/core/log.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/platform/native_handle.h"
#include "conjure/rhi/backend.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/native_window.h"
#include "conjure/rhi/texture_format.h"
#include "engine/subsystems/rhi_subsystem.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
#endif

#include <cstdint>
#include <vector>

// rhi_subsystem (docs/design/06_engine_loop.md 3.4 step 7): the backends AUTO tries, the native window copy and
// the swapchain format, which follows the editor flag (code sweep F400 option B: the editor presents through
// RGBA8_UNORM so ImGui blends in sRGB space; the runtime keeps RGBA8_SRGB), and rendering.preferSoftwareAdapter
// forwarded to the device description (W5-GOLDEN-NIGHTLY-B). A swapchain needs a real window, so the format is
// checked through the pure function and the headless start through an application.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

TEST_SUITE("engine/rhi_subsystem") {

    TEST_CASE("rhi_subsystem - the editor's swapchain is RGBA8_UNORM and the runtime's RGBA8_SRGB") {
        engine_config runtime = engine_config::defaults();
        runtime.editor = false;
        CHECK(rhi_subsystem::swapchain_format(runtime) == rhi::texture_format::RGBA8_SRGB);
        engine_config editor = engine_config::defaults();
        editor.editor = true;
        CHECK(rhi_subsystem::swapchain_format(editor) == rhi::texture_format::RGBA8_UNORM);
        // Both are formats every backend can present (swapchain.h).
        CHECK(rhi::bytes_per_pixel(rhi_subsystem::swapchain_format(runtime)) == 4);
        CHECK(rhi::bytes_per_pixel(rhi_subsystem::swapchain_format(editor)) == 4);
        CHECK(rhi::is_srgb(rhi_subsystem::swapchain_format(runtime)));
        CHECK_FALSE(rhi::is_srgb(rhi_subsystem::swapchain_format(editor)));
    }

    TEST_CASE("rhi_subsystem - an explicit backend is the only candidate and AUTO tries the default first") {
        const std::vector<rhi::graphics_backend> nullOnly = rhi_subsystem::candidate_backends(
          rhi_backend_choice::NULL_DEVICE
        );
        REQUIRE(nullOnly.size() == 1);
        CHECK(nullOnly[0] == rhi::graphics_backend::NULL_DEVICE);
        const std::vector<rhi::graphics_backend> automatic = rhi_subsystem::candidate_backends(
          rhi_backend_choice::AUTO
        );
        REQUIRE_FALSE(automatic.empty());
        CHECK(automatic.front() == rhi::default_graphics_backend());
        CHECK(automatic.size() <= 2);
        for (const rhi::graphics_backend backend : automatic) {
            CHECK(backend != rhi::graphics_backend::NULL_DEVICE);
        }
    }

    TEST_CASE("rhi_subsystem - a native window handle is copied field by field") {
        platform::native_window_handle handle = {};
        handle.kind = platform::native_handle_kind::X11;
        handle.window = reinterpret_cast<void *>(static_cast<std::uintptr_t>(0x1234));
        handle.display = reinterpret_cast<void *>(static_cast<std::uintptr_t>(0x5678));
        handle.x11Window = 42;
        const rhi::native_window window = rhi_subsystem::to_native_window(handle);
        CHECK(window.kind == rhi::native_window_kind::X11);
        CHECK(window.window == handle.window);
        CHECK(window.display == handle.display);
        CHECK(window.x11Window == 42);
        CHECK(rhi_subsystem::to_native_window(platform::native_window_handle()).kind == rhi::native_window_kind::NONE);
    }

    TEST_CASE("regression - code sweep W5-GOLDEN-NIGHTLY-B preferSoftwareAdapter reaches the rhi device description") {
        // The null device keeps the description it was created with, so the forwarded flag is visible without a
        // GPU; the AUTO order (candidate_backends) does not depend on it.
        for (const bool software : {false, true}) {
            CAPTURE(software);
            engine_config config = engine_test::inline_config();
            engine_test::enable_null_rendering(config);
            config.rendering.preferSoftwareAdapter = software;
            application app(engine_test::make_desc(config));
            CONJURE_REQUIRE_OK(app.initialise());
            REQUIRE(app.context().device != nullptr);
            CHECK(app.context().device->backend() == rhi::graphics_backend::NULL_DEVICE);
            CHECK(app.context().device->desc().preferSoftwareAdapter == software);
            app.shutdown();
        }
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("rhi_subsystem - an editor started headless gets a device and no swapchain") {
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        engine_config config = engine_test::inline_config();
        engine_test::enable_null_rendering(config);
        config.editor = true;
        application app(engine_test::make_desc(config));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(app.context().device != nullptr);
        REQUIRE(app.context().renderer != nullptr);
        CHECK(app.context().renderer->desc().swapchain == nullptr);
        CHECK(app.context().renderer->imgui() == nullptr);      // the ImGui backend needs a swapchain
        CHECK(logs.count(core::log_level::WARN) == 0);
        app.shutdown();
    }
#endif
}
