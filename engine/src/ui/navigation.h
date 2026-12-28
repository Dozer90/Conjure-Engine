#pragma once

#include "ui/elements/elements.h"

#include "ui/input_router.h"

#include "conjure/ui/context.h"

#include "conjure/platform/event.h"

#include <array>
#include <bitset>
#include <vector>

namespace conjure::ui::detail {

    enum class direction : u8 {
        UP, DOWN, LEFT, RIGHT, NEXT, PREVIOUS, NONE
    };

    /// <summary>
    /// A screen remembers its stops across a modal. Node indices belong to this instance alone, never to its slot
    /// after reuse. Scope memories are allocated only for menus, when their focus map is made.
    /// </summary>
    struct focus_map {
        struct player_focus {
            u16 stop = PROGRAM_NONE;
            std::vector<u16> memory = {};
        };

        std::array<player_focus, MAX_PLAYERS> players = {};
        std::vector<u16> stops = {};

        std::vector<math::rect> bounds = {};

        void refresh(const element_tree &tree, const hit_list &hits, bool reset);
        void focus(const element_tree &tree, u8 player, u16 node);
        void move(const element_tree &tree, u8 player, direction way);
        [[nodiscard]] element_handle current(const element_tree &tree, u8 player) const noexcept;
    };

    /// <summary>
    /// Held input belongs to the context, never to a screen that may be covered or replaced. A stick level is
    /// observed even though the platform input snapshot must also receive it (19 4.2).
    /// </summary>
    struct navigation_input {
        math::vec2 stick = {};
        direction axis = direction::NONE;
        direction pad = direction::NONE;
        std::array<direction, 4> held = {};
        u8 count = 0;
        std::bitset<platform::KEY_COUNT> pressed = {};
        f32 delay = 0.0f;
        element_handle confirm = {};
        platform::key key = platform::key::UNKNOWN;       // UNKNOWN for pad A
        bool pointerMode = false;
        bool active = false;
        bool awaitCentre = false;

        void cancel() noexcept;
        void hold(direction way, bool down) noexcept;
        [[nodiscard]] direction deflect() noexcept;
        [[nodiscard]] direction repeat(f32 seconds) noexcept;
    };

    [[nodiscard]] direction key_direction(const platform::key_event &key) noexcept;
    [[nodiscard]] direction pad_direction(platform::gamepad_button button) noexcept;
}
