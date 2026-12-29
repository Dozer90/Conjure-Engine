#pragma once

#include "conjure/platform/backend.h"
#include "conjure/platform/event.h"
#include "conjure/platform/monitor.h"
#include "conjure/platform/native_handle.h"

#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/image.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// The abstract window (docs/design/11_platform.md 2.4, 4.2). One live window per process in v1;
// created through create_window() for the backend named in window_desc. Every call is main thread
// only (asserted in Debug and Development); no call at frame time can fail.

namespace conjure::platform {

    class null_backend;

    enum class window_flags : u8 {
        NONE = 0,
        RESIZABLE = 1 << 0,
        DECORATED = 1 << 1,
        VISIBLE = 1 << 2,
        FLOATING = 1 << 3,
        MAXIMISED = 1 << 4,
        SCALE_TO_MONITOR = 1 << 5,
        SCALE_FRAMEBUFFER = 1 << 6,
        DEFAULT = RESIZABLE | DECORATED | VISIBLE | SCALE_TO_MONITOR | SCALE_FRAMEBUFFER
    };
    CONJURE_ENUM_FLAGS(window_flags);

    enum class display_server_hint : u8 {   // Linux only; the GLFW_PLATFORM init hint
        ANY = 0,
        X11,
        WAYLAND
    };

    enum class cursor_mode : u8 {           // GLFW_CURSOR_* (CAPTURED is 3.4)
        NORMAL = 0,
        HIDDEN,
        DISABLED,
        CAPTURED
    };

    /// <summary>
    /// Standard pointer shapes. NONE hides the pointer in NORMAL mode without changing the game's cursor mode.
    /// </summary>
    enum class cursor_shape : u8 {
        ARROW = 0,
        I_BEAM,
        CROSSHAIR,
        POINTING_HAND,
        RESIZE_EW,
        RESIZE_NS,
        RESIZE_NWSE,
        RESIZE_NESW,
        RESIZE_ALL,
        NOT_ALLOWED,
        NONE
    };

    /// <summary>
    /// The enumerator name of a cursor mode ("DISABLED"), or "" for unknown values.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(cursor_mode mode) noexcept;

    /// <summary>
    /// Parses a cursor mode name case-insensitively; nullopt for anything else.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<cursor_mode> parse_cursor_mode(std::string_view name) noexcept;

    /// <summary>
    /// Longest title create_window accepts, in bytes.
    /// </summary>
    inline constexpr usize MAX_WINDOW_TITLE_BYTES = 255;

    /// <summary>
    /// Most images window::set_icon accepts in one call.
    /// </summary>
    inline constexpr usize MAX_WINDOW_ICON_IMAGES = 16;

    /// <summary>
    /// Largest width or height of one window icon image in pixels: the largest icon Windows draws, and small
    /// enough that a full set fits in one X11 window property.
    /// </summary>
    inline constexpr u32 MAX_WINDOW_ICON_DIMENSION = 256;

    struct window_desc {
        backend_kind backend = backend_kind::GLFW;
        std::string title = "Conjure";
        u32 width = 1600;                                   // logical size; the engine passes window_settings
        u32 height = 900;
        window_flags flags = window_flags::DEFAULT;
        bool fullscreen = false;                            // borderless fullscreen on monitorIndex (P12)
        u32 monitorIndex = 0;
        std::optional<math::ivec2> position = std::nullopt; // nullopt = let the OS / centre on the monitor
        display_server_hint displayServer = display_server_hint::ANY;
        std::string_view gamepadMappings = {};              // extra SDL_GameControllerDB lines
        math::vec2 nullContentScale = math::vec2(1.0f);     // null backend only: reported content scale
        std::string applicationId = {};                    // Linux desktop entry ID without .desktop, or OS default
    };

    class CONJURE_API window {
        public:
            window();
            virtual ~window();

            window(const window &) = delete;
            window &operator=(const window &) = delete;

        public:
            /// <summary>
            /// The backend behind this window.
            /// </summary>
            [[nodiscard]] virtual backend_kind backend() const noexcept = 0;

            /// <summary>
            /// Processes OS events and returns this frame's batch; the span is valid until the next
            /// call. Several framebuffer size changes in one pump are coalesced into one
            /// framebuffer_resized_event at the end of the batch (P10). A content_scale_changed_event comes
            /// before it when a real window's framebuffer to window ratio changed since the scale last announced
            /// (before any, the ratio the window was created with, or 1 when it had no size then): a framebuffer
            /// that a fractional scale only rounds differently is no change. The null backend queues one per
            /// simulate_content_scale call.
            /// </summary>
            [[nodiscard]] virtual std::span<const event> pump_events() = 0;

            /// <summary>
            /// True once the user or request_close() asked the window to close.
            /// </summary>
            [[nodiscard]] virtual bool should_close() const noexcept = 0;

            /// <summary>
            /// Marks the window as asked to close; should_close() is true afterwards.
            /// </summary>
            virtual void request_close() noexcept = 0;

            /// <summary>
            /// Withdraws a close request, the user's or request_close()'s: should_close() is false afterwards and the
            /// window stays open (an application that asks the user first keeps it open this way). A close_event
            /// already queued is still delivered.
            /// </summary>
            virtual void cancel_close() noexcept = 0;

            /// <summary>
            /// Drawable size in pixels; 0 x 0 while minimised.
            /// </summary>
            [[nodiscard]] virtual math::uvec2 framebuffer_size() const noexcept = 0;

            /// <summary>
            /// Size in logical screen coordinates.
            /// </summary>
            [[nodiscard]] virtual math::uvec2 window_size() const noexcept = 0;

            /// <summary>
            /// Last nonzero logical size in windowed mode, or the initial restore size if created fullscreen.
            /// This remains available when a minimised window reports a size of zero.
            /// </summary>
            [[nodiscard]] virtual math::uvec2 windowed_size() const noexcept = 0;

            /// <summary>
            /// framebuffer_size() / window_size() per axis: 1 on Windows and X11, where the framebuffer is as
            /// large as the window, and, with window_flags::SCALE_FRAMEBUFFER (part of DEFAULT), the backing
            /// scale on a macOS Retina display or a scaled Wayland output; 1 there too without that flag. While
            /// either size has a zero axis (minimised) the last ratio the window had is kept, 1 if it never had
            /// a size. It is not the OS UI scale a monitor is set to; monitors()[i].contentScale reports that.
            /// The null backend reports window_desc::nullContentScale, then what simulate_content_scale set.
            /// </summary>
            [[nodiscard]] virtual math::vec2 content_scale() const noexcept = 0;

            [[nodiscard]] virtual bool is_minimised() const noexcept = 0;
            [[nodiscard]] virtual bool is_focused() const noexcept = 0;
            [[nodiscard]] virtual bool is_visible() const noexcept = 0;
            [[nodiscard]] virtual bool is_fullscreen() const noexcept = 0;

            /// <summary>
            /// Changes the title shown by the OS (UTF-8).
            /// </summary>
            virtual void set_title(std::string_view title) = 0;

            /// <summary>
            /// The current title.
            /// </summary>
            [[nodiscard]] virtual std::string_view title() const noexcept = 0;

            /// <summary>
            /// Sets the icon the OS shows for this window (title bar, task switcher, taskbar) from RGBA8 images;
            /// the OS picks the size closest to each use, so pass several (16, 32 and 48 px at least). The pixels
            /// are copied. An empty span restores the default icon. INVALID_ARGUMENT, icon unchanged, when
            /// validate_window_icon rejects the images; FEATURE_UNAVAILABLE where windows have no icon of their
            /// own (macOS shows the application bundle's, Wayland the desktop file's).
            /// </summary>
            [[nodiscard]] virtual core::result<void> set_icon(std::span<const core::image> images) = 0;

            /// <summary>
            /// Resizes the window in logical coordinates; the framebuffer change arrives as an event. Ignored
            /// while fullscreen: the window keeps covering its monitor, and leaving fullscreen restores the
            /// windowed size from before.
            /// </summary>
            virtual void set_size(math::uvec2 logicalSize) = 0;

            /// <summary>
            /// Moves the window on the virtual desktop. FEATURE_UNAVAILABLE where the display server
            /// does not allow it (Wayland). Ignored while fullscreen (success, nothing moves): leaving
            /// fullscreen restores the windowed position from before.
            /// </summary>
            [[nodiscard]] virtual core::result<void> set_position(math::ivec2 position) = 0;

            /// <summary>
            /// Position of the client area on the virtual desktop in logical coordinates.
            /// </summary>
            [[nodiscard]] virtual math::ivec2 position() const noexcept = 0;

            /// <summary>
            /// Shows the window; it takes focus when the OS allows it. A fullscreen window too, except the compositor
            /// fullscreen of Wayland, which GLFW never shows or hides.
            /// </summary>
            virtual void show() = 0;

            /// <summary>
            /// Hides the window, and the OS moves focus elsewhere (the null backend's focus changes only through
            /// simulate_focus). A fullscreen window too, except on Wayland (see show()).
            /// </summary>
            virtual void hide() = 0;

            /// <summary>
            /// Borderless fullscreen on monitors()[monitorIndex] with its current video mode (P12): the window
            /// loses its decoration and covers the monitor without owning it, so losing focus neither minimises
            /// it nor keeps it above other applications (an X11 window manager decides itself whether its panels
            /// stay above). Called while fullscreen, the window moves to that monitor. false returns to the
            /// previous windowed size, position and decoration; a window created fullscreen without
            /// window_desc::position is centred on its monitor's work area. Wayland, where a window cannot be
            /// placed, uses the compositor's fullscreen instead, which also stays on focus loss. While a
            /// fullscreen window is shown and not minimised, the display stays awake on Windows and macOS hides the
            /// menu bar and the Dock whenever the application is active; on Wayland the display stays awake while
            /// fullscreen when the compositor supports the idle-inhibit protocol, and an X11 screen saver may still
            /// start. A window created fullscreen is shown only with window_flags::VISIBLE, except on Wayland, and
            /// window_flags::MAXIMISED maximises it only when it first leaves fullscreen (the null backend has no
            /// maximised state). MONITOR_NOT_FOUND leaves the window unchanged.
            /// </summary>
            [[nodiscard]] virtual core::result<void> set_fullscreen(bool fullscreen, u32 monitorIndex = 0) = 0;

            /// <summary>
            /// The connected monitors, primary first; refreshed by pump_events(). A real window rebuilds the list
            /// after a monitor connects or disconnects or the OS reports a new UI scale for the window; a scale
            /// change on a monitor the window is not on raises no such report, so that monitor's contentScale
            /// stays stale until the next rebuild.
            /// </summary>
            [[nodiscard]] virtual std::span<const monitor_info> monitors() const noexcept = 0;

            /// <summary>
            /// The video modes a monitor supports; empty for an unknown index.
            /// </summary>
            [[nodiscard]] virtual std::span<const video_mode> video_modes(u32 monitorIndex) const noexcept = 0;

            /// <summary>
            /// Changes how the cursor behaves over the window. FEATURE_UNAVAILABLE leaves the mode
            /// unchanged. Cocoa on macOS does not implement CAPTURED. A Wayland compositor without
            /// pointer locking cannot apply DISABLED.
            /// </summary>
            [[nodiscard]] virtual core::result<void> set_cursor_mode(cursor_mode mode) = 0;

            [[nodiscard]] virtual cursor_mode current_cursor_mode() const noexcept = 0;

            /// <summary>
            /// Selects the pointer over this window. A shape the desktop lacks falls back to the default pointer.
            /// </summary>
            virtual void set_cursor_shape(cursor_shape shape) = 0;

            /// <summary>
            /// The requested shape, initially ARROW, even when hidden or using the desktop fallback (unchanged by a
            /// call whose hiding or showing of the pointer failed).
            /// </summary>
            [[nodiscard]] virtual cursor_shape current_cursor_shape() const noexcept = 0;

            /// <summary>
            /// Raw (unaccelerated) mouse motion while the cursor is DISABLED. FEATURE_UNAVAILABLE
            /// when the system does not provide it.
            /// </summary>
            [[nodiscard]] virtual core::result<void> set_raw_mouse_motion(bool enabled) = 0;

            /// <summary>
            /// Warps the cursor to a position in logical window coordinates.
            /// </summary>
            virtual void set_cursor_position(math::vec2 logicalPosition) = 0;

            /// <summary>
            /// Human-readable name of a connected gamepad slot (glfwGetGamepadName); empty when the
            /// slot is not connected or the index is out of range (R57).
            /// </summary>
            [[nodiscard]] virtual std::string_view gamepad_name(u32 index) const noexcept = 0;

            /// <summary>
            /// Opaque per-OS handles for rhi (D3D12 swapchain, MoltenVK). kind == NONE on the null backend.
            /// </summary>
            [[nodiscard]] virtual native_window_handle native_handle() const noexcept = 0;

            /// <summary>
            /// Instance extensions Vulkan needs to present to this window; empty on the null backend
            /// and when Vulkan is unavailable. Main thread only. On GLFW the first call loads the system's
            /// Vulkan loader, so ask during startup, never mid-game.
            /// </summary>
            [[nodiscard]] virtual std::span<const char *const> required_vulkan_instance_extensions() const noexcept = 0;

            /// <summary>
            /// Creates a VkSurfaceKHR for VkInstance 'instance' and stores it in *surface (both are
            /// 64-bit handles passed as opaque pointers; no Vulkan header is involved).
            /// VULKAN_UNSUPPORTED on the null backend or without a Vulkan loader; SURFACE_CREATE_FAILED
            /// with the VkResult in the message otherwise.
            /// </summary>
            [[nodiscard]] virtual core::result<void> create_vulkan_surface(void *instance, void **surface) const = 0;

            /// <summary>
            /// The clipboard's text (UTF-8). CLIPBOARD_UNAVAILABLE when it holds no text or the
            /// platform refused.
            /// </summary>
            [[nodiscard]] virtual core::result<std::string> clipboard_text() const = 0;

            /// <summary>
            /// Replaces the clipboard's text (UTF-8).
            /// </summary>
            [[nodiscard]] virtual core::result<void> set_clipboard_text(std::string_view text) = 0;

            /// <summary>
            /// This window as the null backend, or nullptr for a real window.
            /// </summary>
            [[nodiscard]] virtual null_backend *as_null() noexcept;
    };

    /// <summary>
    /// Checks a description the way create_window does: a non-fullscreen window needs a non-zero
    /// size, the title is at most MAX_WINDOW_TITLE_BYTES bytes and the backend is a known kind.
    /// Fails with INVALID_DESC naming the field.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> validate_window_desc(const window_desc &desc);

    /// <summary>
    /// Checks icon images the way window::set_icon does: at most MAX_WINDOW_ICON_IMAGES of them, none empty
    /// and none wider or taller than MAX_WINDOW_ICON_DIMENSION. An empty span is valid (the default icon).
    /// Fails with INVALID_ARGUMENT naming the first offending image.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> validate_window_icon(std::span<const core::image> images);

    /// <summary>
    /// Creates the window for desc.backend. Main thread only. Exactly one live window per process
    /// in v1: a second call asserts and returns INVALID_DESC. BACKEND_NOT_COMPILED when the glfw
    /// backend was not built; INIT_FAILED / WINDOW_CREATE_FAILED / MONITOR_NOT_FOUND from the glfw
    /// backend as described in 11_platform.md 6.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<std::unique_ptr<window>> create_window(const window_desc &desc);

    /// <summary>
    /// Number of windows alive in this process (0 or 1 in v1).
    /// </summary>
    [[nodiscard]] CONJURE_API u32 live_window_count() noexcept;
}
