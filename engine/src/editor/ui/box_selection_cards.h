#pragma once

#include "conjure/editor/user_settings.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <optional>

// The three styles of box selection as cards that show what each does (Preferences > Scene View): a box is drawn over
// a triangle, and the triangle gets the selection's outline at the moment that style would select it. Private to
// conjure_editor_ui. Main thread only.

namespace conjure::editor::ui {

    /// <summary>
    /// How long a card's picture takes to play once, in seconds.
    /// </summary>
    inline constexpr f64 BOX_CARD_SECONDS = 3.6;

    /// <summary>
    /// One moment of a card's picture: how much of the box is drawn (0 to 1, from its top left corner), and whether
    /// the triangle is selected.
    /// </summary>
    struct box_card_frame {
        f32 box = 0.0f;
        bool selected = false;
    };

    /// <summary>
    /// The picture of 'style' after 'seconds', over and over. 'still' (less motion): always the moment the triangle is
    /// selected. Pure.
    /// </summary>
    [[nodiscard]] box_card_frame box_card_at(box_selection style, f64 seconds, bool still) noexcept;

    /// <summary>
    /// The room the three cards take, in pixels.
    /// </summary>
    [[nodiscard]] math::vec2 box_selection_cards_size();

    /// <summary>
    /// The cards side by side from 'corner', keyed by their styles' names ("intersect"), 'chosen' marked; the style
    /// pressed in this frame.
    /// </summary>
    [[nodiscard]] std::optional<box_selection> box_selection_cards(
      const math::vec2 &corner,
      box_selection chosen,
      f64 seconds,
      bool still
    );
}
