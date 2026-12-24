#pragma once

#include "conjure/platform/monitor.h"
#include "conjure/platform/window.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <cmath>
#include <span>

// The game's output surface (docs/design/06_engine_loop.md D4): the picture the player sees, in pixels, where its
// corner is in the window's logical coordinates and the scales that relate it to them and to the OS UI scale. It is
// the window's framebuffer unless a host shows the picture elsewhere (game_picture: the editor's Game view, a headless
// runtime's off-screen target). application::current_game_screen() is the one answer for the running game: scripts
// (Screen, Input), camera picking, the game UI and debug text all read it, so a point means the same pixel to each.
// Pixels start at (0, 0) in the picture's top left corner, y down. The scripting subsystem copies it into the
// per-frame block every frame, after the platform pump.

namespace conjure::engine {

    /// <summary>
    /// The game's picture where a host shows it: the rectangle it covers in the window, in logical window coordinates
    /// (those pointer events carry), and its size in pixels. Without area, the default, no host shows one and the
    /// picture is the window's framebuffer.
    /// </summary>
    struct game_picture {
        math::rect windowRect = {};
        math::uvec2 pixels = math::uvec2(0);

        [[nodiscard]] bool has_area() const noexcept {
            const math::vec2 size = windowRect.size();
            return pixels.x > 0 && pixels.y > 0 && size.x > 0.0f && size.y > 0.0f;
        }

        /// <summary>
        /// A picture of 'pixels' that covers all of 'window'. Without a window, and in one that has no size, a point
        /// maps to the pixel of the same number.
        /// </summary>
        [[nodiscard]] static game_picture over(const platform::window *window, math::uvec2 pixels) {
            const math::uvec2 units = window != nullptr ? window->window_size() : math::uvec2(0);
            game_picture picture = {};
            picture.windowRect.max = math::vec2(units.x > 0 && units.y > 0 ? units : pixels);
            picture.pixels = pixels;
            return picture;
        }

        [[nodiscard]] bool operator==(const game_picture &) const = default;
    };

    /// <summary>
    /// The screen a game draws to, as game_screen_of reports it.
    /// </summary>
    struct game_screen {
        math::uvec2 pixels = math::uvec2(0);        // the picture's size; 0 x 0 while minimised or with no window
        math::vec2 windowOrigin = math::vec2(0.0f); // the picture's top left corner in logical window coordinates
        math::vec2 contentScale = math::vec2(1.0f); // picture pixels per logical window unit, per axis
        f32 uiScale = 1.0f;                         // OS UI scale of the window's monitor (DPI / 96 on Windows)
        bool focused = false;
        bool minimised = false;
        bool fullscreen = false;

        /// <summary>
        /// A point in logical window coordinates as the picture's pixels.
        /// </summary>
        [[nodiscard]] math::vec2 to_pixels(math::vec2 windowPoint) const noexcept {
            return (windowPoint - windowOrigin) * contentScale;
        }

        [[nodiscard]] bool operator==(const game_screen &) const = default;
    };

    /// <summary>
    /// The UI scale (contentScale.y) of the first monitor whose bounds contain 'point': the rectangle from
    /// monitor_info::position spanning currentMode's width and height, in the virtual desktop coordinates that
    /// window::position() uses (screen coordinates: pixels, points on macOS). The bounds are used, not the work
    /// area, because a point over a task bar still belongs to its monitor. A monitor whose current mode is 0 x 0
    /// contains nothing. When no monitor contains the point, the primary monitor's scale
    /// (the first monitor's when none is marked primary); 1 when there are no monitors or the scale found is not
    /// a positive finite number.
    /// </summary>
    [[nodiscard]] inline f32 monitor_ui_scale(
      std::span<const platform::monitor_info> monitors,
      math::ivec2 point
    ) noexcept {
        const platform::monitor_info *chosen = nullptr;
        for (const platform::monitor_info &monitor : monitors) {
            const i64 left = static_cast<i64>(monitor.position.x);
            const i64 top = static_cast<i64>(monitor.position.y);
            const i64 right = left + static_cast<i64>(monitor.currentMode.width);
            const i64 bottom = top + static_cast<i64>(monitor.currentMode.height);
            const bool inside = point.x >= left && point.x < right && point.y >= top && point.y < bottom;
            if (inside) {
                chosen = &monitor;
                break;
            }
        }
        if (chosen == nullptr) {
            for (const platform::monitor_info &monitor : monitors) {
                if (monitor.isPrimary) {
                    chosen = &monitor;
                    break;
                }
            }
        }
        if (chosen == nullptr && !monitors.empty()) {
            chosen = &monitors.front();
        }
        if (chosen == nullptr) {
            return 1.0f;
        }
        const f32 scale = chosen->contentScale.y;
        if (!std::isfinite(scale) || !(scale > 0.0f)) {
            return 1.0f;
        }
        return scale;
    }

    /// <summary>
    /// The screen of 'window': its framebuffer in pixels (0 x 0 while minimised), content_scale(), the UI scale
    /// of the monitor under the window centre (position() + window_size() / 2, see monitor_ui_scale) and the
    /// focus, minimised and fullscreen states. A null window gives a default game_screen (0 x 0, scales 1,
    /// every state false). On a backend that cannot learn the window position (glfw on Wayland), position() is
    /// the last one requested, so the UI scale can be another monitor's than the one showing the window. Main
    /// thread only, like every window call.
    /// </summary>
    [[nodiscard]] inline game_screen game_screen_of(const platform::window *window) noexcept {
        game_screen screen = {};
        if (window == nullptr) {
            return screen;
        }
        screen.minimised = window->is_minimised();
        screen.focused = window->is_focused();
        screen.fullscreen = window->is_fullscreen();
        screen.pixels = screen.minimised ? math::uvec2(0) : window->framebuffer_size();
        screen.contentScale = window->content_scale();

        const math::uvec2 logicalSize = window->window_size();
        const math::ivec2 centre = window->position() + math::ivec2(logicalSize / 2u);
        screen.uiScale = monitor_ui_scale(window->monitors(), centre);
        return screen;
    }

    /// <summary>
    /// The screen of 'window' whose game picture is 'picture': its size, corner and scale come from the picture, the
    /// UI scale and the states from the window. While the window is minimised only the size is 0 x 0, so a point keeps
    /// its place in the picture. For a picture without area it is game_screen_of(window).
    /// </summary>
    [[nodiscard]] inline game_screen game_screen_of(
      const platform::window *window,
      const game_picture &picture
    ) noexcept {
        game_screen screen = game_screen_of(window);
        if (!picture.has_area()) {
            return screen;
        }
        screen.pixels = screen.minimised ? math::uvec2(0) : picture.pixels;
        screen.windowOrigin = picture.windowRect.min;
        screen.contentScale = math::vec2(picture.pixels) / picture.windowRect.size();
        return screen;
    }
}
