#include "editor/ui/box_selection_cards.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/theme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace conjure::editor::ui {
    namespace {
        // The box stands at nothing first, grows, and rests before it starts again, as shares of one play.
        constexpr f64 GROWS_FROM = 0.08;
        constexpr f64 GROWS_UNTIL = 0.72;

        struct box_card {
            box_selection style = box_selection::INTERSECT;
            std::string_view name = {};
            f64 selectedFrom = 0.0;             // the share of one play at which the box has done what the style asks
            f32 still = 0.0f;                   // the box in the picture that does not move
        };

        constexpr std::array<box_card, 3> CARDS = {{
            {box_selection::INTERSECT, "Intersect", 0.337, 0.440f},
            {box_selection::ORIGIN, "Origin", 0.456, 0.626f},
            {box_selection::ENCOMPASS, "Encompass", 0.585, 0.828f},
        }};

        constexpr f32 BOX_CARD_GAP = 8.0f;          // at 100 % UI scale

        // The picture, in the pixels of kit::CHOICE_CARD_PICTURE: a triangle with its origin, and the whole box.
        constexpr std::array<math::vec2, 3> TRIANGLE = {
            math::vec2(68.0f, 22.0f), math::vec2(98.0f, 62.0f), math::vec2(38.0f, 62.0f),
        };
        constexpr math::vec2 ORIGIN = math::vec2(68.0f, 48.7f);
        constexpr f32 ORIGIN_DIAMETER = 6.0f;
        constexpr math::vec2 BOX_CORNER = math::vec2(14.0f, 10.0f);
        constexpr math::vec2 BOX_SIZE = math::vec2(108.0f, 66.0f);
        constexpr f32 TRIANGLE_LINE = 1.5f;
        constexpr f32 SELECTED_LINE = 2.5f;
        constexpr f32 BOX_ALPHA = 0.18f;

        [[nodiscard]] const box_card &card_of(box_selection style) noexcept {
            for (const box_card &card : CARDS) {
                if (card.style == style) {
                    return card;
                }
            }
            return CARDS.front();
        }

        struct placed_cards {
            std::array<kit::rect, CARDS.size()> areas = {};
            math::vec2 size = math::vec2(0.0f);
        };

        /// <summary>
        /// The cards from 'corner', as many on a line as 'width' has room for and at least one.
        /// </summary>
        [[nodiscard]] placed_cards place_cards(const math::vec2 &corner, f32 width) {
            const kit::kit_context &kit = kit::require_kit();
            const f32 gap = std::round(BOX_CARD_GAP * kit.tokens().scale);
            placed_cards placed = {};
            math::vec2 at(0.0f);
            for (usize index = 0; index < CARDS.size(); ++index) {
                const kit::choice_card_props props = {.label = CARDS[index].name};
                const math::vec2 one = kit::measure(props, kit.metrics(), kit.tokens());
                if (at.x > 0.0f && at.x + one.x > width) {
                    at = math::vec2(0.0f, placed.size.y + gap);
                }
                placed.areas[index] = kit::rect::at(corner + at, one);
                placed.size.x = std::max(placed.size.x, at.x + one.x);
                placed.size.y = std::max(placed.size.y, at.y + one.y);
                at.x += one.x + gap;
            }
            return placed;
        }

        void paint_picture(
          const kit::painter &paint,
          const kit::rect &area,
          const box_card &card,
          const box_card_frame &frame,
          const kit::token_set &tokens
        ) {
            const f32 scale = area.width() / kit::CHOICE_CARD_PICTURE.x;
            const auto at = [&](const math::vec2 &point) {
                return area.min + point * scale;
            };
            const std::array<math::vec2, 3> triangle = {at(TRIANGLE[0]), at(TRIANGLE[1]), at(TRIANGLE[2])};
            paint.polygon(triangle, kit::colour_token::CONTROL, kit::colour_token::FAINT, TRIANGLE_LINE * scale);
            if (frame.selected) {
                paint.polygon(triangle, kit::colour_token::CLEAR, kit::colour_token::WARNING, SELECTED_LINE * scale);
            }
            if (card.style == box_selection::ORIGIN) {
                paint.dot(at(ORIGIN), ORIGIN_DIAMETER * scale, kit::colour_token::STRONG);
            }
            const kit::rect box = kit::rect::at(at(BOX_CORNER), BOX_SIZE * (scale * frame.box));
            if (box.width() < 1.0f || box.height() < 1.0f) {
                return;
            }
            theme_colour tint = tokens.colour(kit::colour_token::ACCENT);
            tint.a = static_cast<u8>(std::lround(static_cast<f32>(tint.a) * BOX_ALPHA));
            paint.fill_colour(box, tint);
            paint.stroke(box, kit::colour_token::ACCENT);
        }
    }

    box_card_frame box_card_at(box_selection style, f64 seconds, bool still) noexcept {
        const box_card &card = card_of(style);
        if (still) {
            return {card.still, true};
        }
        const f64 share = std::isfinite(seconds) ? std::fmod(std::max(0.0, seconds), BOX_CARD_SECONDS) /
          BOX_CARD_SECONDS : 0.0;
        const f64 grown = std::clamp((share - GROWS_FROM) / (GROWS_UNTIL - GROWS_FROM), 0.0, 1.0);
        return {static_cast<f32>(grown), share >= card.selectedFrom};
    }

    math::vec2 box_selection_cards_size(f32 width) {
        return place_cards(math::vec2(0.0f), width).size;
    }

    std::optional<box_selection> box_selection_cards(
      const math::vec2 &corner,
      f32 width,
      box_selection chosen,
      f64 seconds,
      bool still
    ) {
        const kit::token_set &tokens = kit::require_kit().tokens();
        const placed_cards placed = place_cards(corner, width);
        std::optional<box_selection> pressed = {};
        for (usize index = 0; index < CARDS.size(); ++index) {
            const box_card &card = CARDS[index];
            const kit::rect &area = placed.areas[index];
            const kit::choice_card_props props = {.label = card.name, .selected = card.style == chosen};
            if (kit::choice_card(to_string(card.style), props, area)) {
                pressed = card.style;
            }
            paint_picture(
              kit::painter::window(),
              kit::choice_card_picture(area, tokens),
              card,
              box_card_at(card.style, seconds, still),
              tokens
            );
        }
        return pressed;
    }
}
