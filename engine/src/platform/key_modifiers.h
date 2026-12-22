#pragma once

#include "conjure/platform/button_action.h"
#include "conjure/platform/key.h"

// The rule behind the modifier flags of the glfw backend's key events, kept apart from GLFW so that
// tests/platform/test_key_modifiers.cpp checks it headless on every OS.

namespace conjure::platform::detail {

    /// <summary>
    /// The flag a modifier key itself stands for: SHIFT for LEFT_SHIFT and RIGHT_SHIFT, and likewise CONTROL, ALT
    /// and SUPER. NONE for every other key, CAPS_LOCK and NUM_LOCK included: their flags are lock states, which a
    /// press toggles and a release leaves alone.
    /// </summary>
    [[nodiscard]] constexpr key_modifier_flags own_modifier_of(key code) noexcept {
        switch (code) {
            case key::LEFT_SHIFT:
            case key::RIGHT_SHIFT:
                return key_modifier_flags::SHIFT;
            case key::LEFT_CONTROL:
            case key::RIGHT_CONTROL:
                return key_modifier_flags::CONTROL;
            case key::LEFT_ALT:
            case key::RIGHT_ALT:
                return key_modifier_flags::ALT;
            case key::LEFT_SUPER:
            case key::RIGHT_SUPER:
                return key_modifier_flags::SUPER;
            default:
                return key_modifier_flags::NONE;
        }
    }

    /// <summary>
    /// The key on the other side of the keyboard that stands for the same flag (RIGHT_SHIFT for LEFT_SHIFT);
    /// key::UNKNOWN for a key that is not one of the eight modifier keys.
    /// </summary>
    [[nodiscard]] constexpr key paired_modifier_key(key code) noexcept {
        switch (code) {
            case key::LEFT_SHIFT:
                return key::RIGHT_SHIFT;
            case key::RIGHT_SHIFT:
                return key::LEFT_SHIFT;
            case key::LEFT_CONTROL:
                return key::RIGHT_CONTROL;
            case key::RIGHT_CONTROL:
                return key::LEFT_CONTROL;
            case key::LEFT_ALT:
                return key::RIGHT_ALT;
            case key::RIGHT_ALT:
                return key::LEFT_ALT;
            case key::LEFT_SUPER:
                return key::RIGHT_SUPER;
            case key::RIGHT_SUPER:
                return key::LEFT_SUPER;
            default:
                return key::UNKNOWN;
        }
    }

    /// <summary>
    /// The modifiers a key event carries, given the ones the display server 'reported' with it. For a modifier key
    /// the servers disagree about its own flag: Win32 and Cocoa report the state the event leaves, X11 and Wayland
    /// the state before it, so there a Shift press arrives without SHIFT and its release still with it (code sweep
    /// F283). The key's own flag is therefore taken from the event: set by a PRESS or REPEAT, and after a RELEASE
    /// set only while the key on the other side ('pairedKeyDown') still holds it. Every other flag, and every
    /// other key's event, passes through as reported. 'code' names the key's place on the keyboard: on X11 and
    /// Wayland a layout that remaps modifier keys (Caps Lock as Control, Alt and Super swapped) can still leave
    /// the flag it gives the key set after the release, until the next key event.
    /// </summary>
    [[nodiscard]] constexpr key_modifier_flags event_modifiers(
      key code,
      button_action action,
      key_modifier_flags reported,
      bool pairedKeyDown
    ) noexcept {
        const key_modifier_flags own = own_modifier_of(code);
        if (own == key_modifier_flags::NONE) {
            return reported;
        }
        const bool held = action != button_action::RELEASE || pairedKeyDown;
        return held ? reported | own : reported & ~own;
    }
}
