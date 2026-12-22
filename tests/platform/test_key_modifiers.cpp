#include "conjure/testing/doctest.h"

#include "platform/key_modifiers.h"

#include <array>

using namespace conjure;
using namespace conjure::platform;
using namespace conjure::platform::detail;

namespace {
    struct modifier_pair {
        key left = key::UNKNOWN;
        key right = key::UNKNOWN;
        key_modifier_flags flag = key_modifier_flags::NONE;
    };

    constexpr std::array<modifier_pair, 4> MODIFIER_PAIRS = {{
      {key::LEFT_SHIFT, key::RIGHT_SHIFT, key_modifier_flags::SHIFT},
      {key::LEFT_CONTROL, key::RIGHT_CONTROL, key_modifier_flags::CONTROL},
      {key::LEFT_ALT, key::RIGHT_ALT, key_modifier_flags::ALT},
      {key::LEFT_SUPER, key::RIGHT_SUPER, key_modifier_flags::SUPER},
    }};

    constexpr key_modifier_flags NONE = key_modifier_flags::NONE;
    constexpr key_modifier_flags SHIFT = key_modifier_flags::SHIFT;

    // Keys that are no modifier keys; the two lock keys among them, whose flags are lock states.
    constexpr std::array<key, 7> OTHER_KEYS = {
      key::UNKNOWN, key::A, key::SPACE, key::ENTER, key::CAPS_LOCK, key::NUM_LOCK, key::MENU,
    };
}

TEST_SUITE("platform/key_modifiers") {

    TEST_CASE("key_modifiers - each of the eight modifier keys names its flag and the key on the other side") {
        for (const modifier_pair &pair : MODIFIER_PAIRS) {
            CAPTURE(to_string(pair.left));
            CHECK(own_modifier_of(pair.left) == pair.flag);
            CHECK(own_modifier_of(pair.right) == pair.flag);
            CHECK(paired_modifier_key(pair.left) == pair.right);
            CHECK(paired_modifier_key(pair.right) == pair.left);
        }
        for (const key other : OTHER_KEYS) {
            CAPTURE(to_string(other));
            CHECK(own_modifier_of(other) == NONE);
            CHECK(paired_modifier_key(other) == key::UNKNOWN);
        }
    }

    TEST_CASE("regression - code sweep F283 a modifier key's own press sets its flag and its release clears it") {
        for (const modifier_pair &pair : MODIFIER_PAIRS) {
            for (const key code : {pair.left, pair.right}) {
                CAPTURE(to_string(code));
                // X11 and Wayland report the state before the event: nothing on the press, the flag on the release.
                CHECK(event_modifiers(code, button_action::PRESS, NONE, false) == pair.flag);
                CHECK(event_modifiers(code, button_action::REPEAT, NONE, false) == pair.flag);
                CHECK(event_modifiers(code, button_action::RELEASE, pair.flag, false) == NONE);
                // Win32 and Cocoa report the state the event leaves: the rule changes nothing there.
                CHECK(event_modifiers(code, button_action::PRESS, pair.flag, false) == pair.flag);
                CHECK(event_modifiers(code, button_action::RELEASE, NONE, false) == NONE);
            }
        }
    }

    TEST_CASE("regression - code sweep F283 releasing one side keeps the flag while the other side is held") {
        for (const modifier_pair &pair : MODIFIER_PAIRS) {
            for (const key code : {pair.left, pair.right}) {
                CAPTURE(to_string(code));
                CHECK(event_modifiers(code, button_action::RELEASE, pair.flag, true) == pair.flag);
                CHECK(event_modifiers(code, button_action::RELEASE, NONE, true) == pair.flag);
                CHECK(event_modifiers(code, button_action::PRESS, NONE, true) == pair.flag);
            }
        }
    }

    TEST_CASE("regression - code sweep F283 only the key's own flag changes, and only for a modifier key") {
        const key_modifier_flags held = key_modifier_flags::CONTROL | key_modifier_flags::CAPS_LOCK;

        // The other flags of a modifier key's event pass through.
        CHECK(event_modifiers(key::LEFT_SHIFT, button_action::PRESS, held, false) == (held | SHIFT));
        CHECK(event_modifiers(key::LEFT_SHIFT, button_action::RELEASE, held | SHIFT, false) == held);

        // Every other key carries what was reported, whatever the action or the fourth argument.
        const key_modifier_flags shifted = SHIFT | key_modifier_flags::NUM_LOCK;
        for (const key other : OTHER_KEYS) {
            CAPTURE(to_string(other));
            for (const button_action action : {button_action::PRESS, button_action::REPEAT, button_action::RELEASE}) {
                CHECK(event_modifiers(other, action, shifted, false) == shifted);
                CHECK(event_modifiers(other, action, shifted, true) == shifted);
                CHECK(event_modifiers(other, action, NONE, true) == NONE);
            }
        }
    }
}
