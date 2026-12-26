#pragma once

#include "conjure/engine/aspect_ratio.h"

#include "conjure/platform/monitor.h"
#include "conjure/platform/window.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <cmath>
#include <optional>
#include <span>

// The game's output surface (docs/design/06_engine_loop.md D4): the picture the player sees, in pixels, where its
// corner is in the window's logical coordinates and the scales that relate it to them and to the OS UI scale. It is
// the window's framebuffer unless a host shows the picture elsewhere (game_picture: the editor's Game view, a headless
// runtime's off-screen target), and the part of it the project's aspect ratio leaves (framed).
// application::current_game_screen() is the one answer for the running game: scripts (Screen, Input), camera picking,
// the game UI and debug text all read it, so a point means the same pixel to each.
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
        bool framed = false;        // the host gives the game the mouse beside it too, over the black bars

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
        math::uvec2 targetOrigin = math::uvec2(0);  // the picture's top left corner in its target, framed ones only
        bool framed = false;                        // black bars fill the rest of the target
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

        /// <summary>
        /// True when a point in logical window coordinates is on one of the picture's pixels, not in a bar.
        /// </summary>
        [[nodiscard]] bool contains(math::vec2 windowPoint) const noexcept {
            const math::vec2 point = to_pixels(windowPoint);
            return point.x >= 0.0f && point.y >= 0.0f && point.x < static_cast<f32>(pixels.x)
              && point.y < static_cast<f32>(pixels.y);
        }

        /// <summary>
        /// The picture's pixels in its target.
        /// </summary>
        [[nodiscard]] math::urect place() const noexcept {
            return math::urect{targetOrigin.x, targetOrigin.y, pixels.x, pixels.y};
        }

        [[nodiscard]] bool operator==(const game_screen &) const = default;
    };

    /// <summary>
    /// Index of the first monitor containing the centre of a window in virtual desktop coordinates.
    /// Omit the size to look up a single point. The whole current mode counts, including the task bar.
    /// Returns no index for a point outside every monitor.
    /// </summary>
    [[nodiscard]] inline std::optional<u32> monitor_at(
      std::span<const platform::monitor_info> monitors,
      math::ivec2 position,
      math::uvec2 size = math::uvec2(0)
    ) noexcept {
        const i64 x = static_cast<i64>(position.x) + static_cast<i64>(size.x / 2u);
        const i64 y = static_cast<i64>(position.y) + static_cast<i64>(size.y / 2u);
        for (usize i = 0; i < monitors.size(); ++i) {
            const platform::monitor_info &monitor = monitors[i];
            const i64 left = static_cast<i64>(monitor.position.x);
            const i64 top = static_cast<i64>(monitor.position.y);
            const i64 right = left + static_cast<i64>(monitor.currentMode.width);
            const i64 bottom = top + static_cast<i64>(monitor.currentMode.height);
            if (x >= left && x < right && y >= top && y < bottom) {
                return static_cast<u32>(i);
            }
        }
        return std::nullopt;
    }

    /// <summary>
    /// UI scale at a point or window centre. Outside the desktop use the primary monitor, or the first
    /// when none is marked primary. Missing, nonpositive, and non-finite scales give 1.
    /// </summary>
    [[nodiscard]] inline f32 monitor_ui_scale(
      std::span<const platform::monitor_info> monitors,
      math::ivec2 point,
      math::uvec2 size = math::uvec2(0)
    ) noexcept {
        const auto index = monitor_at(monitors, point, size);
        const platform::monitor_info *chosen = index.has_value() ? &monitors[*index] : nullptr;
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

        screen.uiScale = monitor_ui_scale(window->monitors(), window->position(), window->window_size());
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

    /// <summary>
    /// 'whole', a screen that fills its target, with the picture framed to 'ratio' in it (framed_picture): the smaller
    /// size, its corner in the window and in the target, and the same scales and states. 'whole' itself when the
    /// picture covers it: a ratio that fills, a target of that shape, and a minimised window.
    /// </summary>
    [[nodiscard]] inline game_screen framed_screen(const game_screen &whole, const aspect_ratio &ratio) noexcept {
        const math::urect place = framed_picture(whole.pixels, ratio);
        if (math::uvec2(place.width, place.height) == whole.pixels) {
            return whole;
        }
        game_screen screen = whole;
        screen.pixels = math::uvec2(place.width, place.height);
        screen.targetOrigin = math::uvec2(place.x, place.y);
        screen.windowOrigin = whole.windowOrigin + math::vec2(screen.targetOrigin) / whole.contentScale;
        screen.framed = true;
        return screen;
    }
}
