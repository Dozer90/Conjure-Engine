#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "engine_test_support.h"

#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/platform/native_handle.h"
#include "conjure/rhi/backend.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/native_window.h"
#include "conjure/rhi/texture_format.h"
#include "engine/subsystems/rhi_subsystem.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
#endif

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// rhi_subsystem (docs/design/06_engine_loop.md 3.4 step 7): the backends AUTO tries, the native window copy and
// the swapchain format, RGBA8_UNORM for the editor and the runtime alike (code sweep F400 option B for the editor's
// ImGui; docs/design/19_ui_system.md 13.3 for the runtime, whose game UI blends in display space after the blit), and
// rendering.preferSoftwareAdapter forwarded to the device description (W5-GOLDEN-NIGHTLY-B). A swapchain needs a real
// window, so the format is checked through the pure function and the headless start through an application.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

TEST_SUITE("engine/rhi_subsystem") {

    TEST_CASE("rhi_subsystem - the editor's and the runtime's swapchain is the display-referred RGBA8_UNORM") {
        // One format for every configuration: the scene reaches the swapchain through the blit, which encodes, and
        // ImGui and game UI draw display-referred colours after it.
        CHECK(rhi_subsystem::swapchain_format() == rhi::texture_format::RGBA8_UNORM);
        // A format every backend can present (swapchain.h), and one that stores the encoded values as they are.
        CHECK(rhi::bytes_per_pixel(rhi_subsystem::swapchain_format()) == 4);
        CHECK_FALSE(rhi::is_srgb(rhi_subsystem::swapchain_format()));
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

    TEST_CASE("rhi_subsystem - a preferred backend is tried first, then the others, and an explicit --rhi alone") {
        const std::vector<rhi::graphics_backend> automatic = rhi_subsystem::candidate_backends(
          rhi_backend_choice::AUTO
        );
        struct named_backend {
            rhi_backend_choice choice = rhi_backend_choice::AUTO;
            rhi::graphics_backend backend = rhi::graphics_backend::NULL_DEVICE;
        };
        const std::array<named_backend, 2> named = {{
            {rhi_backend_choice::D3D12, rhi::graphics_backend::D3D12},
            {rhi_backend_choice::VULKAN, rhi::graphics_backend::VULKAN},
        }};
        for (const named_backend &entry : named) {
            CAPTURE(to_string(entry.choice));
            const std::vector<rhi::graphics_backend> alone = rhi_subsystem::candidate_backends(entry.choice);
            CHECK(alone == std::vector<rhi::graphics_backend>{entry.backend});
            const std::vector<rhi::graphics_backend> preferred = rhi_subsystem::candidate_backends(entry.choice, true);
            REQUIRE_FALSE(preferred.empty());
            CHECK(preferred.front() == entry.backend);
            // Every backend AUTO tries is there, once.
            for (const rhi::graphics_backend backend : automatic) {
                CHECK(std::count(preferred.begin(), preferred.end(), backend) == 1);
            }
            CHECK(std::count(preferred.begin(), preferred.end(), rhi::graphics_backend::NULL_DEVICE) == 0);
        }
        // The null device is no preference: nothing follows it.
        CHECK(rhi_subsystem::candidate_backends(rhi_backend_choice::NULL_DEVICE, true).size() == 1);
        CHECK(rhi_subsystem::candidate_backends(rhi_backend_choice::AUTO, true) == automatic);
    }

    TEST_CASE("rhi_subsystem - a backend that can't start gives way to the next, and a sole one says why it can't") {
        // A start is the device and the window's swapchain: either failing is a failure of the backend.
        const auto refuse = [](std::string_view reason) -> core::result<void> {
            return core::make_error(engine_error::DEVICE_CREATE_FAILED, std::string(reason));
        };
        const std::array<rhi::graphics_backend, 3> candidates = {
            rhi::graphics_backend::D3D12, rhi::graphics_backend::VULKAN, rhi::graphics_backend::NULL_DEVICE,
        };
        std::vector<rhi::graphics_backend> asked = {};
        {
            log_capture logs = {};
            const core::result<void> started = rhi_subsystem::start_first_of(
              candidates,
              [&](rhi::graphics_backend backend) -> core::result<void> {
                  asked.push_back(backend);
                  return backend == rhi::graphics_backend::VULKAN ? core::result<void>::success() :
                    refuse("swapchain creation failed");
              }
            );
            CONJURE_CHECK_OK(started);
            // Nothing after the one that started is asked.
            CHECK(asked == std::vector<rhi::graphics_backend>{
              rhi::graphics_backend::D3D12, rhi::graphics_backend::VULKAN,
            });
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(logs.contains(core::log_level::WARN, "swapchain creation failed"));
        }
        // An explicit --rhi is one candidate: nothing stands in for it.
        asked.clear();
        const log_capture logs = {};
        const core::result<void> demanded = rhi_subsystem::start_first_of(
          rhi_subsystem::candidate_backends(rhi_backend_choice::VULKAN),
          [&](rhi::graphics_backend backend) -> core::result<void> {
              asked.push_back(backend);
              return refuse("no such driver");
          }
        );
        CONJURE_CHECK_ERROR(demanded, engine_error::DEVICE_CREATE_FAILED);
        CHECK(demanded.get_error().message().find("no such driver") != std::string::npos);
        CHECK(asked == std::vector<rhi::graphics_backend>{rhi::graphics_backend::VULKAN});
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
