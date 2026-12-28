#pragma once

#include "engine/engine_services.h"

#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_subsystem.h"

#include "conjure/core/result.h"
#include "conjure/platform/native_handle.h"
#include "conjure/rhi/backend.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/native_window.h"
#include "conjure/rhi/texture_format.h"

#include <functional>
#include <span>
#include <vector>

// Startup step 7 (docs/design/06_engine_loop.md 3.4): the graphics device and, for a real window, the
// swapchain. Skipped when rendering.enabled == false (the context pointer stays null). AUTO tries the
// platform default and then the other compiled backend once, and a backend whose device can't make the window's
// swapchain counts as one that can't start; the native window handle is copied field by
// field into rhi::native_window because the rhi never includes platform (09 R30). The swapchain is RGBA8_UNORM for
// the editor and the runtime alike (swapchain_format; docs/design/19_ui_system.md 13.3).

namespace conjure::engine {

    class rhi_subsystem final : public engine_subsystem {
        private:
            engine_services *mServices = nullptr;
            bool mSkipped = false;

        public:
            explicit rhi_subsystem(engine_services &services);
            ~rhi_subsystem() override;

        public:
            [[nodiscard]] std::string_view name() const noexcept override;
            [[nodiscard]] core::result<void> startup(engine_context &context) override;
            void shutdown(engine_context &context) override;

            /// <summary>
            /// True when rendering was disabled and no device exists.
            /// </summary>
            [[nodiscard]] bool is_skipped() const noexcept {
                return mSkipped;
            }

            /// <summary>
            /// The backends to try in order for a choice: the explicit one, or for AUTO the platform default
            /// followed by the other compiled real backend. With 'tryOthers' an explicit real backend is followed by
            /// those AUTO would try (rendering_settings::tryOtherBackends).
            /// </summary>
            [[nodiscard]] static std::vector<rhi::graphics_backend> candidate_backends(
              rhi_backend_choice choice,
              bool tryOthers = false
            );

            /// <summary>
            /// Calls 'start' for the candidates in order until one succeeds, with a WARN for each that fails; the
            /// rest are not asked. DEVICE_CREATE_FAILED with the last failure when none does.
            /// </summary>
            [[nodiscard]] static core::result<void> start_first_of(
              std::span<const rhi::graphics_backend> candidates,
              const std::function<core::result<void>(rhi::graphics_backend backend)> &start
            );

            /// <summary>
            /// The format of the swapchain, the editor's and the runtime's: RGBA8_UNORM, a display-referred target.
            /// The renderer tonemaps into its own RGBA8_SRGB intermediate and the blit encodes that into the
            /// swapchain, so the scene looks as it would in an sRGB target; the editor's ImGui colours and a game's UI
            /// are display-referred and blend in sRGB space, as authoring tools show them.
            /// </summary>
            [[nodiscard]] static rhi::texture_format swapchain_format() noexcept;

            /// <summary>
            /// The rhi copy of a platform window handle.
            /// </summary>
            [[nodiscard]] static rhi::native_window to_native_window(
              const platform::native_window_handle &handle
            ) noexcept;
    };
}
