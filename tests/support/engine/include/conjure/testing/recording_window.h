#pragma once

#include "conjure/core/image.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/platform/backend.h"
#include "conjure/platform/event.h"
#include "conjure/platform/monitor.h"
#include "conjure/platform/native_handle.h"
#include "conjure/platform/window.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// A platform::window that passes every call on to another window (usually the application's null backend) and
// records the cursor shapes and modes set through it, in order. A case hands it to the code under test in place of
// the real window, for instance as the engine_context::window of a context it attaches a layer with, and then reads
// what that code asked of the window, which the wrapped window's state alone cannot show: a shape set twice, or a
// shape never re-sent because it had not changed.
//
//   platform::null_backend &inner = *app.context().window->as_null();
//   testing::recording_window window(inner);
//   engine::engine_context context = app.context();
//   context.window = &window;
//   CONJURE_REQUIRE_OK(layer.on_attach(context));
//   ...
//   CHECK(window.mCursorShapes.size() == 1);
//
// It is not a null backend (as_null() answers nullptr); drive the wrapped window's simulation controls directly.
// Main thread only, as every window is.

namespace conjure::testing {

    /// <summary>
    /// A forwarding window that records cursor changes and counts title, size and fullscreen writes.
    /// </summary>
    class recording_window final : public platform::window {
        private:
            platform::window &mInner;

        public:
            std::vector<platform::cursor_shape> mCursorShapes = {};   // every set_cursor_shape argument, in order
            std::vector<platform::cursor_mode> mCursorModes = {};     // every set_cursor_mode argument, in order
            u32 mTitleWrites = 0;
            u32 mSizeWrites = 0;
            u32 mFullscreenWrites = 0;
            u32 mFullscreenMonitor = 0;
            std::vector<platform::monitor_info> mMonitors = {};      // optional virtual desktop for placement tests

        public:
            explicit recording_window(platform::window &inner);
            ~recording_window() override;

            recording_window(const recording_window &) = delete;
            recording_window &operator=(const recording_window &) = delete;

        public:
            /// <summary>
            /// Forgets the recorded calls.
            /// </summary>
            void clear() noexcept;

            /*---------------------------------------------------------------*/
            // window: forwarded to the wrapped window

            [[nodiscard]] platform::backend_kind backend() const noexcept override;
            [[nodiscard]] std::span<const platform::event> pump_events() override;
            [[nodiscard]] bool should_close() const noexcept override;
            void request_close() noexcept override;
            void cancel_close() noexcept override;
            [[nodiscard]] math::uvec2 framebuffer_size() const noexcept override;
            [[nodiscard]] math::uvec2 window_size() const noexcept override;
            [[nodiscard]] math::uvec2 windowed_size() const noexcept override;
            [[nodiscard]] math::vec2 content_scale() const noexcept override;
            [[nodiscard]] bool is_minimised() const noexcept override;
            [[nodiscard]] bool is_focused() const noexcept override;
            [[nodiscard]] bool is_visible() const noexcept override;
            [[nodiscard]] bool is_fullscreen() const noexcept override;
            void set_title(std::string_view title) override;
            [[nodiscard]] std::string_view title() const noexcept override;
            [[nodiscard]] core::result<void> set_icon(std::span<const core::image> images) override;
            void set_size(math::uvec2 logicalSize) override;
            [[nodiscard]] core::result<void> set_position(math::ivec2 position) override;
            [[nodiscard]] math::ivec2 position() const noexcept override;
            void show() override;
            void hide() override;
            [[nodiscard]] core::result<void> set_fullscreen(bool fullscreen, u32 monitorIndex = 0) override;
            [[nodiscard]] std::span<const platform::monitor_info> monitors() const noexcept override;
            [[nodiscard]] std::span<const platform::video_mode> video_modes(u32 monitorIndex) const noexcept override;
            [[nodiscard]] core::result<void> set_cursor_mode(platform::cursor_mode mode) override;
            [[nodiscard]] platform::cursor_mode current_cursor_mode() const noexcept override;
            void set_cursor_shape(platform::cursor_shape shape) override;
            [[nodiscard]] platform::cursor_shape current_cursor_shape() const noexcept override;
            [[nodiscard]] core::result<void> set_raw_mouse_motion(bool enabled) override;
            void set_cursor_position(math::vec2 logicalPosition) override;
            [[nodiscard]] std::string_view gamepad_name(u32 index) const noexcept override;
            [[nodiscard]] platform::native_window_handle native_handle() const noexcept override;
            [[nodiscard]] std::span<const char *const> required_vulkan_instance_extensions() const noexcept override;
            [[nodiscard]] core::result<void> create_vulkan_surface(void *instance, void **surface) const override;
            [[nodiscard]] core::result<std::string> clipboard_text() const override;
            [[nodiscard]] core::result<void> set_clipboard_text(std::string_view text) override;
    };
}
