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

    math::vec2 box_selection_cards_size() {
        const kit::kit_context &kit = kit::require_kit();
        const f32 gap = std::round(BOX_CARD_GAP * kit.tokens().scale);
        math::vec2 size(0.0f);
        for (const box_card &card : CARDS) {
            const kit::choice_card_props props = {.label = card.name};
            const math::vec2 one = kit::measure(props, kit.metrics(), kit.tokens());
            size.x += one.x + (size.x > 0.0f ? gap : 0.0f);
            size.y = std::max(size.y, one.y);
        }
        return size;
    }

    std::optional<box_selection> box_selection_cards(
      const math::vec2 &corner,
      box_selection chosen,
      f64 seconds,
      bool still
    ) {
        const kit::kit_context &kit = kit::require_kit();
        const kit::token_set &tokens = kit.tokens();
        const f32 gap = std::round(BOX_CARD_GAP * tokens.scale);
        std::optional<box_selection> pressed = {};
        f32 left = corner.x;
        for (const box_card &card : CARDS) {
            const kit::choice_card_props props = {.label = card.name, .selected = card.style == chosen};
            const kit::rect area =
              kit::rect::at(math::vec2(left, corner.y), kit::measure(props, kit.metrics(), tokens));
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
            left = area.max.x + gap;
        }
        return pressed;
    }
}
