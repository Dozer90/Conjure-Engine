#include "editor/ui/safe_mode_bar.h"

#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/kit.h"

#include <algorithm>
#include <cmath>

namespace conjure::editor::ui::safe_mode_bar {

    namespace {
        constexpr f32 HEIGHT = 36.0f;
        constexpr kit::widget_options FRAME = {
            .kind = kit::widget_kind::CONTAINER, .interactive = false, .hoverable = false, .focusable = false,
        };
    }

    bool draw() {
        const kit::kit_context *kit = kit::current();
        if (kit == nullptr || !support::frame_is_open()) {
            return false;
        }
        // A stock ImGui widget here would show the canary (3.16.7): the bar is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        const kit::token_set &tokens = kit->tokens();
        const f32 height = std::round(HEIGHT * tokens.scale);
        const kit::viewport_bar bar(WINDOW_NAME, kit::bar_edge::TOP, height);
        if (!bar.visible()) {
            return false;
        }
        const math::vec2 size(std::max(1.0f, kit::available_width()), height);
        const kit::rect area = kit::rect::at(kit::layout_cursor(), size);
        const f32 pad = tokens.px(kit::metric::PAD_CONTROL);
        const f32 gap = tokens.px(kit::metric::GAP_TOOLBAR);
        const f32 icon = tokens.px(kit::metric::ICON_LARGE);
        const auto middle = [&area](f32 itemHeight) {
            return area.min.y + std::floor((area.height() - itemHeight) * 0.5f);
        };
        {
            kit::widget_scope frame(BAR_KEY, area, FRAME);
            frame.describe(
              kit::colour_token::PLAY_SOFT,
              kit::colour_token::CLEAR,
              kit::colour_token::PLAY_TEXT,
              kit::type_role::CONTROL
            );
            const kit::painter paint = frame.paint();
            paint.fill(area, kit::colour_token::PLAY_SOFT);
            paint.icon(
              "asset.problem",
              math::vec2(area.min.x + pad, middle(icon)),
              icon,
              kit::colour_token::PLAY_TEXT
            );
        }
        const kit::layout_guard inside;
        const kit::button_props props = {.label = "Trust and Reload", .height = kit::control_height::TINY};
        const math::vec2 button = kit::measure(props, kit->metrics(), tokens);
        const math::vec2 place(area.max.x - pad - button.x, middle(button.y));
        const f32 textLeft = area.min.x + pad + icon + gap;
        // A window too narrow for the whole line cuts the text, never the button.
        const f32 room = std::max(1.0f, place.x - gap - textLeft);
        kit::label(
          {.text = MESSAGE, .role = kit::type_role::CONTROL, .colour = kit::colour_token::PLAY_TEXT},
          kit::rect::at(math::vec2(textLeft, area.min.y), math::vec2(room, area.height()))
        );
        return kit::button(TRUST_KEY, props, kit::rect::at(place, button));
    }
}
