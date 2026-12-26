#pragma once

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/platform/key.h"

#include <optional>
#include <string_view>

// The pointer and the keyboard as the current ImGui frame sees them (docs/design/04b_editor_widget_kit.md 3.16.4), for
// the surfaces that read more than a widget_scope reports: a picture that orbits, pans and zooms a camera under a drag
// or the wheel, picks with a modifier held, and takes single-key tools while the pointer is over it (the Scene view).
// A widget_scope still decides who has the pointer (hovered, held, pressed); these say what the pointer and the keys
// did. focus_window(), capture_input() and leave_input_to_engine() decide which panel or game gets input:
// nothing here claims a key, an item or a route (kit::shortcut does that).
//
// Every function answers for the current ImGui context and window, and gives the neutral answer (nothing held,
// nothing moved, no window hovered) without a context, so code that runs before a frame begins (a picture sizing its
// render target) may ask. Main thread only.

namespace conjure::editor::kit {

    /// <summary>
    /// A mouse button.
    /// </summary>
    enum class mouse_button : u8 {
        LEFT = 0,
        RIGHT,
        MIDDLE
    };

    /// <summary>
    /// "left", "right", "middle"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(mouse_button button) noexcept;

    /// <summary>
    /// True while an ImGui frame is open on the current context (NewFrame has run and Render or EndFrame has not) and
    /// its font atlas is built: the only time a surface may draw, since drawing outside it corrupts ImGui's state.
    /// False without a context.
    /// </summary>
    [[nodiscard]] CONJURE_API bool frame_is_open() noexcept;

    /// <summary>
    /// Where the pointer is, in screen pixels; nullopt while it is nowhere (outside every window of the application, or
    /// before the platform reported a position) and without an ImGui context.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<math::vec2> mouse_position() noexcept;

    /// <summary>
    /// How far the pointer moved since the last frame, in screen pixels; zero while it is nowhere, in the frame it came
    /// back, and without a context.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 mouse_delta() noexcept;

    /// <summary>
    /// The vertical wheel this frame, in notches (positive away from the user); zero without a context.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 mouse_wheel() noexcept;

    /// <summary>
    /// True while the button is held; false without a context.
    /// </summary>
    [[nodiscard]] CONJURE_API bool mouse_down(mouse_button button) noexcept;

    /// <summary>
    /// True in the frame the button went down; false without a context.
    /// </summary>
    [[nodiscard]] CONJURE_API bool mouse_clicked(mouse_button button) noexcept;

    /// <summary>
    /// True in the frame the button went up, even while a drag payload is still present. False without a context.
    /// </summary>
    [[nodiscard]] CONJURE_API bool mouse_released(mouse_button button) noexcept;

    /// <summary>
    /// True while the button is held and the pointer has moved past ImGui's drag threshold since it went down; false
    /// without a context.
    /// </summary>
    [[nodiscard]] CONJURE_API bool mouse_dragging(mouse_button button) noexcept;

    /// <summary>
    /// How far the pointer has to move from a press, in screen pixels, before mouse_dragging calls it a drag; 0 without
    /// a context.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 mouse_drag_threshold() noexcept;

    /// <summary>
    /// The modifiers held this frame (CONTROL, SHIFT, ALT, SUPER; CONTROL is Cmd on macOS, as ImGui swaps them there);
    /// NONE without a context.
    /// </summary>
    [[nodiscard]] CONJURE_API platform::key_modifier_flags modifiers_held() noexcept;

    /// <summary>
    /// True in the frame the key (the engine's key vocabulary, as kit::shortcut takes it) went down, whatever the
    /// modifiers, and, with 'repeat', at the key-repeat rate while it is held. No route is claimed or honoured, so the
    /// caller decides whose key it is (a window under the pointer, no text field editing). False for a key ImGui has
    /// none for and without a context.
    /// </summary>
    [[nodiscard]] CONJURE_API bool key_pressed(platform::key key, bool repeat = false) noexcept;

    /// <summary>True on every frame while the key is held, independent of key repeat.</summary>
    [[nodiscard]] CONJURE_API bool key_down(platform::key key) noexcept;

    /// <summary>The UI frame's duration in real seconds, independent of play speed. Zero without a context.</summary>
    [[nodiscard]] CONJURE_API f32 frame_seconds() noexcept;

    /// <summary>Keep keys and both wheel axes with the drag while it owns the pointer.</summary>
    CONJURE_API void capture_input();

    /// <summary>Yield the active text edit to a pointer press in a different panel.</summary>
    CONJURE_API void finish_text_input();

    /// <summary>Consume Alt as part of a drag so its release does not activate the menu bar.</summary>
    CONJURE_API void claim_alt_drag();

    /// <summary>Queue the visible pointer after the platform releases a relative mouse lock.</summary>
    CONJURE_API void restore_pointer(math::vec2 position);

    /// <summary>
    /// True in the frame the key went down with exactly these modifiers held (CAPS_LOCK and NUM_LOCK are ignored),
    /// never at the repeat rate: a single-key tool (W, E, R) that a modifier turns into someone else's shortcut. No
    /// route is claimed or honoured. False for a key ImGui has none for and without a context.
    /// </summary>
    [[nodiscard]] CONJURE_API bool key_chord_pressed(
      platform::key key,
      platform::key_modifier_flags modifiers = platform::key_modifier_flags::NONE
    ) noexcept;

    /// <summary>
    /// True in the frame the application lost the keyboard to another one: every key and button counts as released
    /// then, which ends a drag that should be given up instead. False without a context.
    /// </summary>
    [[nodiscard]] CONJURE_API bool application_focus_lost() noexcept;

    /// <summary>
    /// True while a text field has the keyboard (ImGui's WantTextInput, as of the last frame's end): typed letters are
    /// text then, never single-key tools. False without a context.
    /// </summary>
    [[nodiscard]] CONJURE_API bool text_input_active() noexcept;

    /// <summary>
    /// True while the current window, or a window inside it, has the keyboard focus; false outside a window.
    /// </summary>
    [[nodiscard]] CONJURE_API bool window_focused() noexcept;

    /// <summary>
    /// Gives the current window the keyboard focus, as a press in it does, for a press ImGui does not see
    /// (engine::imgui_layer keeps a hidden, held cursor's from it). Nothing outside a window.
    /// </summary>
    CONJURE_API void focus_window() noexcept;

    /// <summary>
    /// True while the pointer is over the current window, or a window inside it, and nothing (a popup, a drag of
    /// another item) keeps the hover from it; false outside a window.
    /// </summary>
    [[nodiscard]] CONJURE_API bool window_hovered() noexcept;

    /// <summary>
    /// True over the current window even when a non-modal menu blocks hover. A surface can recognize the press
    /// that dismisses the menu before a drag leaves the window. False over the menu itself, a child or another
    /// window, while a modal is open or another item blocks hover, and outside a window.
    /// </summary>
    [[nodiscard]] CONJURE_API bool window_hovered_for_context_press() noexcept;

    /// <summary>
    /// True when files dropped on the editor window now land on the current window: the pointer is over it, or a
    /// window inside it, and no popup is open anywhere (a menu, a context menu or a dialog takes the drop away). Unlike
    /// window_hovered, an active item elsewhere (a text field still being edited, the Assets filter) does not keep the
    /// hover away: a drop from another application ends no edit. False outside a window.
    /// </summary>
    [[nodiscard]] CONJURE_API bool window_takes_drop() noexcept;

    /// <summary>
    /// How many framebuffer pixels one screen pixel spans on each axis (ImGui's DisplayFramebufferScale: 1 on Windows,
    /// 2 on a Retina display); (1, 1) without a context, and any axis that is not a positive finite number counts as 1.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 framebuffer_scale() noexcept;

    /// <summary>
    /// Leaves the next frame's mouse events (with 'mouse') and keyboard events (with 'keyboard') to the engine: ImGui
    /// keeps seeing them, so the editor's shortcuts and hovers still work, but does not claim them (its
    /// WantCaptureMouse and WantCaptureKeyboard are false from the next frame on, ImGui's SetNextFrameWantCapture*), so
    /// the engine's input, and the game playing in the Game view, receives them. Called in every frame the events are
    /// to go to the engine; a frame that does not call it lets ImGui claim them again. Nothing for false, and nothing
    /// without a context.
    /// </summary>
    CONJURE_API void leave_input_to_engine(bool mouse, bool keyboard) noexcept;
}
