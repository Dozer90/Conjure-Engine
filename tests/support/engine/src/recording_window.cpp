#include "conjure/testing/recording_window.h"

namespace conjure::testing {

    recording_window::recording_window(platform::window &inner) :
        mInner(inner) {}

    recording_window::~recording_window() {}

    void recording_window::clear() noexcept {
        mCursorShapes.clear();
        mCursorModes.clear();
        mTitleWrites = 0;
        mSizeWrites = 0;
        mFullscreenWrites = 0;
        mFullscreenMonitor = 0;
    }

    platform::backend_kind recording_window::backend() const noexcept {
        return mInner.backend();
    }

    std::span<const platform::event> recording_window::pump_events() {
        return mInner.pump_events();
    }

    bool recording_window::should_close() const noexcept {
        return mInner.should_close();
    }

    void recording_window::request_close() noexcept {
        mInner.request_close();
    }

    void recording_window::cancel_close() noexcept {
        mInner.cancel_close();
    }

    math::uvec2 recording_window::framebuffer_size() const noexcept {
        return mInner.framebuffer_size();
    }

    math::uvec2 recording_window::window_size() const noexcept {
        return mInner.window_size();
    }

    math::uvec2 recording_window::windowed_size() const noexcept {
        return mInner.windowed_size();
    }

    math::vec2 recording_window::content_scale() const noexcept {
        return mInner.content_scale();
    }

    bool recording_window::is_minimised() const noexcept {
        return mInner.is_minimised();
    }

    bool recording_window::is_focused() const noexcept {
        return mInner.is_focused();
    }

    bool recording_window::is_visible() const noexcept {
        return mInner.is_visible();
    }

    bool recording_window::is_fullscreen() const noexcept {
        return mInner.is_fullscreen();
    }

    void recording_window::set_title(std::string_view title) {
        ++mTitleWrites;
        mInner.set_title(title);
    }

    std::string_view recording_window::title() const noexcept {
        return mInner.title();
    }

    core::result<void> recording_window::set_icon(std::span<const core::image> images) {
        return mInner.set_icon(images);
    }

    void recording_window::set_size(math::uvec2 logicalSize) {
        ++mSizeWrites;
        mInner.set_size(logicalSize);
    }

    core::result<void> recording_window::set_position(math::ivec2 position) {
        return mInner.set_position(position);
    }

    math::ivec2 recording_window::position() const noexcept {
        return mInner.position();
    }

    void recording_window::show() {
        mInner.show();
    }

    void recording_window::hide() {
        mInner.hide();
    }

    core::result<void> recording_window::set_fullscreen(bool fullscreen, u32 monitorIndex) {
        ++mFullscreenWrites;
        mFullscreenMonitor = monitorIndex;
        // The wrapped null window only has one output. Remember which virtual output the caller selected.
        if (monitorIndex < mMonitors.size()) {
            return mInner.set_fullscreen(fullscreen, 0);
        }
        return mInner.set_fullscreen(fullscreen, monitorIndex);
    }

    std::span<const platform::monitor_info> recording_window::monitors() const noexcept {
        if (!mMonitors.empty()) {
            return mMonitors;
        }
        return mInner.monitors();
    }

    std::span<const platform::video_mode> recording_window::video_modes(u32 monitorIndex) const noexcept {
        return mInner.video_modes(monitorIndex);
    }

    core::result<void> recording_window::set_cursor_mode(platform::cursor_mode mode) {
        mCursorModes.push_back(mode);
        return mInner.set_cursor_mode(mode);
    }

    platform::cursor_mode recording_window::current_cursor_mode() const noexcept {
        return mInner.current_cursor_mode();
    }

    void recording_window::set_cursor_shape(platform::cursor_shape shape) {
        mCursorShapes.push_back(shape);
        mInner.set_cursor_shape(shape);
    }

    platform::cursor_shape recording_window::current_cursor_shape() const noexcept {
        return mInner.current_cursor_shape();
    }

    core::result<void> recording_window::set_raw_mouse_motion(bool enabled) {
        return mInner.set_raw_mouse_motion(enabled);
    }

    void recording_window::set_cursor_position(math::vec2 logicalPosition) {
        mInner.set_cursor_position(logicalPosition);
    }

    std::string_view recording_window::gamepad_name(u32 index) const noexcept {
        return mInner.gamepad_name(index);
    }

    platform::native_window_handle recording_window::native_handle() const noexcept {
        return mInner.native_handle();
    }

    std::span<const char *const> recording_window::required_vulkan_instance_extensions() const noexcept {
        return mInner.required_vulkan_instance_extensions();
    }

    core::result<void> recording_window::create_vulkan_surface(void *instance, void **surface) const {
        return mInner.create_vulkan_surface(instance, surface);
    }

    core::result<std::string> recording_window::clipboard_text() const {
        return mInner.clipboard_text();
    }

    core::result<void> recording_window::set_clipboard_text(std::string_view text) {
        return mInner.set_clipboard_text(text);
    }
}
