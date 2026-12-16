#pragma once

#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/platform/button_action.h"
#include "conjure/platform/event.h"

#include <cmath>

// The game UI's place in the event pump (docs/design/19_ui_system.md 4.2, D34): frame step 3 offers every event
// the layer stack did not consume to the router application::set_ui_event_router installed, before input::apply.
// The pump, not the router, decides what may be consumed: a release, a level event (mouse_move, gamepad_axis,
// cursor_enter), a gamepad connection and every window event always continue to the input state, whatever the
// router answers, so no key or button stays down and no position or stick level freezes. After the frame's last
// pumped event the router settles the frame's capture flags, which gameplay reads to skip input meant for the UI.
// The game UI surface says where the game's picture is (19 6.5, 14.8): the game's whole picture in a runtime or an
// editor with no Game panel (WINDOW, the default: the window's framebuffer when windowed, the off-screen target of
// rendering.offscreenWidth x offscreenHeight in a headless runtime), a rectangle of the window while the Game panel
// shows it during a game, PLAYING or PAUSED (PICTURE), or nowhere while the panel is hidden or closed, has no area,
// or no game runs (HIDDEN). Each host also names the render target that holds the picture (pictureTarget), so the
// game UI draws onto the picture the player sees.
//
//   class my_router final : public engine::ui_event_router {
//       bool route_event(const platform::event &event) override { return hit_a_button(event); }
//       engine::ui_capture_flags settle_capture_flags() override { return mFlags; }
//   };
//   app.set_ui_event_router(&router);           // main thread; nullptr removes it

namespace conjure::engine {

    /// <summary>
    /// What the game UI holds this frame, settled after the last pumped event (19 4.2). POINTER: the pointer is
    /// over an interactive element, under a blocking modal or held by a drag; KEYBOARD and GAMEPAD: a document
    /// that captures navigation, a text field or a trapped popup holds focus.
    /// </summary>
    enum class ui_capture_flags : u8 {
        NONE = 0,
        POINTER = 1 << 0,
        KEYBOARD = 1 << 1,
        GAMEPAD = 1 << 2
    };
    CONJURE_ENUM_FLAGS(ui_capture_flags);

    /// <summary>
    /// Where the game's picture is, which decides the GAME surface the game UI lays out against and maps pointer
    /// events into (19 6.5, 14.8).
    /// </summary>
    enum class game_ui_surface_mode : u8 {
        WINDOW,     // no host maps the picture: the surface is the game's whole picture (the window's framebuffer;
                    // a headless runtime's off-screen target)
        PICTURE,    // a host shows the picture at windowRect: pointer events map through the transform
        HIDDEN      // a host shows no picture: the surface is empty; the UI keeps its last non-empty surface's
                    // layout (the WINDOW surface's when it has had none), paints nothing and ignores pointers
    };

    /// <summary>
    /// The game's picture in the window and the map from window coordinates (those pointer events carry,
    /// platform::mouse_move_event::position) to surface pixels: surface = xAxis * x + yAxis * y + offset, a 2 x 3
    /// affine transform. Only a PICTURE surface sets the rectangle, the size and the transform; a WINDOW surface
    /// takes its size and scale from the game's whole picture (the window, or a headless runtime's off-screen target).
    /// pictureTarget names the render target that holds the picture, which the game UI draws into: a host that
    /// renders the picture off-screen (the editor's Game panel, a screenshot of the game) sets its target; 0, the
    /// default, is the window's swapchain, or a headless runtime's off-screen target.
    /// </summary>
    struct game_ui_surface {
        math::rect windowRect = {};                     // the picture, in window coordinates
        math::vec2 surfaceSize = math::vec2(0.0f);      // the picture's target, in surface pixels
        math::vec2 xAxis = math::vec2(1.0f, 0.0f);      // first column of the window-to-surface transform
        math::vec2 yAxis = math::vec2(0.0f, 1.0f);      // second column
        math::vec2 offset = math::vec2(0.0f);           // translation column
        game_ui_surface_mode mode = game_ui_surface_mode::WINDOW;
        // The picture's render target as an opaque id (renderer::render_target_id::to_u64()); 0 = the swapchain
        u64 pictureTarget = 0;

        /// <summary>
        /// The surface of a host that shows no picture this frame.
        /// </summary>
        [[nodiscard]] static game_ui_surface hidden() noexcept {
            game_ui_surface surface = {};
            surface.mode = game_ui_surface_mode::HIDDEN;
            return surface;
        }

        /// <summary>
        /// True when the GAME surface is empty: HIDDEN, or a PICTURE with no area.
        /// </summary>
        [[nodiscard]] bool is_empty() const noexcept {
            if (mode != game_ui_surface_mode::PICTURE) {
                return mode == game_ui_surface_mode::HIDDEN;
            }
            return windowRect.is_empty() || !(surfaceSize.x > 0.0f) || !(surfaceSize.y > 0.0f);
        }

        /// <summary>
        /// A window point in surface pixels.
        /// </summary>
        [[nodiscard]] math::vec2 to_surface(math::vec2 windowPoint) const noexcept {
            return xAxis * windowPoint.x + yAxis * windowPoint.y + offset;
        }

        [[nodiscard]] bool operator==(const game_ui_surface &) const = default;
    };

    /// <summary>
    /// The PICTURE surface for a picture drawn at 'windowRect' (window coordinates) whose target is 'surfacePixels'
    /// in size: windowRect.min maps to (0, 0) and windowRect.max to surfacePixels. A HIDDEN surface when either has
    /// no area or is not finite.
    /// </summary>
    [[nodiscard]] inline game_ui_surface make_game_ui_surface(
      math::rect windowRect,
      math::vec2 surfacePixels
    ) noexcept {
        const math::vec2 size = windowRect.size();
        const bool finite = std::isfinite(size.x) && std::isfinite(size.y) && std::isfinite(surfacePixels.x) &&
          std::isfinite(surfacePixels.y) && std::isfinite(windowRect.min.x) && std::isfinite(windowRect.min.y);
        if (!finite || !(size.x > 0.0f) || !(size.y > 0.0f) || !(surfacePixels.x > 0.0f) ||
            !(surfacePixels.y > 0.0f)) {
            return game_ui_surface::hidden();
        }
        const math::vec2 scale = surfacePixels / size;
        game_ui_surface surface = {};
        surface.windowRect = windowRect;
        surface.surfaceSize = surfacePixels;
        surface.xAxis = math::vec2(scale.x, 0.0f);
        surface.yAxis = math::vec2(0.0f, scale.y);
        surface.offset = -windowRect.min * scale;
        surface.mode = game_ui_surface_mode::PICTURE;
        return surface;
    }

    /// <summary>
    /// True for the events the game UI may consume: key presses and repeats, text, mouse button presses, scroll
    /// and gamepad button presses. Releases, level events (mouse_move, gamepad_axis, cursor_enter), gamepad
    /// connections and window events always reach the input state (19 D34): the pump ignores a router that
    /// claims one.
    /// </summary>
    [[nodiscard]] inline bool ui_may_consume(const platform::event &event) noexcept {
        if (const platform::key_event *key = platform::event_as<platform::key_event>(event); key != nullptr) {
            return key->action != platform::button_action::RELEASE;
        }
        if (const platform::mouse_button_event *button = platform::event_as<platform::mouse_button_event>(event);
            button != nullptr) {
            return button->action != platform::button_action::RELEASE;
        }
        if (const platform::gamepad_button_event *pad = platform::event_as<platform::gamepad_button_event>(event);
            pad != nullptr) {
            return pad->action != platform::button_action::RELEASE;
        }
        return platform::event_as<platform::text_event>(event) != nullptr ||
          platform::event_as<platform::mouse_scroll_event>(event) != nullptr;
    }

    /// <summary>
    /// The game UI's side of frame step 3, on the main thread: route_event inside the pump, settle_capture_flags
    /// right after it. The engine never owns the router: its installer removes it
    /// (application::set_ui_event_router(nullptr)) before it is destroyed; application::shutdown() also removes it.
    /// </summary>
    class CONJURE_API ui_event_router {
        public:
            ui_event_router();
            virtual ~ui_event_router();

            ui_event_router(const ui_event_router &) = delete;
            ui_event_router &operator=(const ui_event_router &) = delete;

        public:
            /// <summary>
            /// Every pumped event the layer stack did not consume, in arrival order, before input::apply. Return
            /// true to consume it; the answer counts only where ui_may_consume(event) is true.
            /// </summary>
            [[nodiscard]] virtual bool route_event(const platform::event &event) = 0;

            /// <summary>
            /// Once per frame after the last pumped event, also on a frame that pumped none: the capture flags of
            /// this frame, which application::ui_capture() then reports. Events the router queued for injection
            /// (protocol, replay) are routed here, before it settles, so they follow the pumped events (19 4.2).
            /// A router that removes or replaces itself here leaves this frame's flags NONE.
            /// </summary>
            [[nodiscard]] virtual ui_capture_flags settle_capture_flags() = 0;
    };
}
