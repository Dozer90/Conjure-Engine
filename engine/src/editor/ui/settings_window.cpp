#include "editor/ui/settings_window.h"

#include "conjure/editor/kit/kit.h"

#include "conjure/core/string_utils.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        // The column at 100 % UI scale: its width and padding, what surrounds the search field, and a group's name.
        constexpr f32 SETTINGS_COLUMN_WIDTH = 200.0f;
        constexpr math::vec2 COLUMN_PADDING = math::vec2(6.0f, 8.0f);
        constexpr f32 SEARCH_MARGIN = 4.0f;
        constexpr f32 GROUP_INDENT = 10.0f;
        constexpr f32 GROUP_ABOVE = 12.0f;
        constexpr f32 GROUP_BELOW = 4.0f;
    }

    const settings_page *settings_window::begin(
      kit::panel_shell &shell,
      std::span<const settings_page> pages,
      const std::function<bool(const settings_page &page)> &rowsMatch
    ) {
        const kit::token_set &tokens = kit::require_kit().tokens();
        const auto px = [&tokens](f32 value) {
            return std::round(value * tokens.scale);
        };
        const bool column = shell.begin_side(SETTINGS_COLUMN_WIDTH, COLUMN_PADDING);
        const math::vec2 corner = kit::layout_cursor();
        const f32 width = std::max(1.0f, kit::available_width());
        f32 y = corner.y;
        if (column) {
            const f32 margin = px(SEARCH_MARGIN);
            const kit::rect field = kit::rect::at(
              math::vec2(corner.x + margin, y),
              math::vec2(std::max(1.0f, width - margin * 2.0f), tokens.px(kit::metric::CONTROL_SMALL))
            );
            (void) kit::search_field(
              SEARCH_KEY,
              mQuery,
              {.placeholder = "Search settings", .height = kit::field_height::SMALL, .live = true},
              field
            );
            y = field.max.y + margin;
        }

        const settings_page *shown = nullptr;
        std::vector<const settings_page *> found = {};
        for (const settings_page &page : pages) {
            if (!finds({page.title}) && !rowsMatch(page)) {
                continue;
            }
            found.push_back(&page);
            if (shown == nullptr || page.key == mSelected) {
                shown = &page;
            }
        }
        if (column) {
            std::string_view group = {};
            const f32 height = tokens.px(kit::metric::CONTROL_HEIGHT);
            const settings_page *chosen = nullptr;
            for (const settings_page *page : found) {
                if (page->group != group && !page->group.empty()) {
                    const f32 inset = px(GROUP_INDENT);
                    const f32 line =
                      kit::require_kit().metrics().measure(kit::type_role::GROUP_CAPTION, page->group).y;
                    kit::label(
                      {.text = page->group, .role = kit::type_role::GROUP_CAPTION, .colour = kit::colour_token::FAINT},
                      kit::rect::at(
                        math::vec2(corner.x + inset, y + px(GROUP_ABOVE)),
                        math::vec2(std::max(1.0f, width - inset * 2.0f), line)
                      )
                    );
                    y += px(GROUP_ABOVE) + line + px(GROUP_BELOW);
                }
                group = page->group;
                const kit::rect place = kit::rect::at(math::vec2(corner.x, y), math::vec2(width, height));
                if (kit::nav_row(page->key, {.label = page->title, .selected = page == shown}, place)) {
                    chosen = page;
                }
                y += height;
            }
            if (chosen != nullptr) {
                select(chosen->key);
                shown = chosen;
            }
        }
        shell.end_side();
        // All pages are drawn into one scrolling area, which would keep the place of the page before.
        const std::string_view key = shown != nullptr ? shown->key : std::string_view{};
        if (key != mShown) {
            shell.content_from_top();
            mShown.assign(key);
        }
        if (!shell.begin_content()) {
            return nullptr;
        }
        if (shown == nullptr) {
            (void) kit::empty_state(NO_MATCH_KEY, {.text = "No settings match"});
            return nullptr;
        }
        mWholePage = finds({shown->title});
        return shown;
    }

    bool settings_window::shows(std::initializer_list<std::string_view> texts) const {
        return mWholePage || finds(texts);
    }

    bool settings_window::finds(std::initializer_list<std::string_view> texts) const {
        const std::string_view query = core::str::trim(mQuery);
        return std::any_of(texts.begin(), texts.end(), [query](std::string_view text) {
            return core::str::icontains_unicode(text, query);
        });
    }

    void settings_window::select(std::string_view key) {
        mSelected.assign(key);
    }

    void settings_window::set_query(std::string_view query) {
        mQuery.assign(query);
    }

    kit::rect setting_slot(const kit::property_row &row, f32 width) {
        const kit::rect line = row.line(0);
        const f32 wanted = std::round(width * kit::require_kit().tokens().scale);
        return kit::rect::at(line.min, math::vec2(std::min(wanted, line.width()), line.height()));
    }
}
