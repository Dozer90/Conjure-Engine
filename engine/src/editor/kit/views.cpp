#include "conjure/editor/kit/views.h"

#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/kit_context.h"
#include "editor/kit/view_frame.h"
#include "editor/kit/widget_look.h"

#include "conjure/core/assert.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

// The kit's data views (docs/design/04b_editor_widget_kit.md 3.16.5): their pure layout, the names of their
// enumerations and the empty state. The views themselves are in tree_view.cpp, list_view.cpp and table_view.cpp.

namespace conjure::editor::kit {

    namespace {
        // The level and category columns of a log line (3.16.3, .log), in pixels at 100 %, and the time column's cells.
        constexpr f32 LOG_LEVEL_WIDTH = 40.0f;
        constexpr f32 LOG_CATEGORY_WIDTH = 64.0f;
        constexpr f32 LOG_TIME_CELLS = 12.0f;

        // The least the level and category columns hold, in cells of the LOG font's own advance: the longest level
        // ("ERROR") and the longest built-in category ("scripting"). The code font's advance is snapped to whole
        // pixels at each size, so at 125 % and 150 % nine cells come out wider than 64 px scaled, and "scripting" was
        // cut.
        constexpr f32 LOG_LEVEL_CELLS = 5.0f;
        constexpr f32 LOG_CATEGORY_CELLS = 9.0f;

        // A text fits when it is at most this much wider than its room (painter::text_in's own tolerance), so a
        // column of whole cells never gains a pixel from a rounding error.
        constexpr f32 FIT_TOLERANCE = 1.0f / 16.0f;

        /// <summary>
        /// The whole pixels 'cells' cells of 'cell' take.
        /// </summary>
        [[nodiscard]] f32 cells_width(f32 cell, f32 cells) noexcept {
            return std::ceil(std::max(0.0f, cell * cells - FIT_TOLERANCE));
        }

        [[nodiscard]] f32 text_width(const text_metrics &metrics, type_role role, std::string_view text) {
            return text.empty() ? 0.0f : metrics.measure(role, text).x;
        }

        /// <summary>
        /// A square of 'size' centred vertically in 'area' at 'left'.
        /// </summary>
        [[nodiscard]] rect square_at(f32 left, const rect &area, f32 size) noexcept {
            return rect::at(math::vec2(left, centre_in(area.min.y, area.height(), size)), math::vec2(size, size));
        }

        [[nodiscard]] button_props action_button(const empty_state_props &props) noexcept {
            button_props button = {};
            button.label = props.action;
            button.look = button_look::FRAMED;
            button.height = control_height::SMALL;
            return button;
        }

        /// <summary>
        /// A row of columns before it is placed (arrange_columns, arrange_log_line): each column's slot (a dragged
        /// column FIXED at its dragged width), its own width (what it has undragged; its slot's size where it is not
        /// dragged) and its least: what a FILL column asks the others to leave it, and how narrow another column gets
        /// to leave it that (its own width where it never gives way).
        /// </summary>
        struct column_plan {
            std::array<slot, MAX_ROW_SLOTS> slots = {};
            std::array<f32, MAX_ROW_SLOTS> own = {};
            std::array<f32, MAX_ROW_SLOTS> least = {};
            usize count = 0;

            void add(const slot &value, f32 ownWidth) noexcept {
                add(value, ownWidth, ownWidth);
            }

            void add(const slot &value, f32 ownWidth, f32 leastWidth) noexcept {
                if (count >= MAX_ROW_SLOTS) {
                    return;
                }
                slots[count] = value;
                own[count] = ownWidth;
                least[count] = leastWidth;
                ++count;
            }
        };

        /// <summary>
        /// The slots of 'plan' in a row, GAP_LOG apart after PAD_CONTROL, to PAD_CONTROL before the end.
        /// </summary>
        [[nodiscard]] row_layout row_of(const column_plan &plan, const token_set &tokens) noexcept {
            row_layout row(tokens.px(metric::GAP_LOG), tokens.px(metric::PAD_CONTROL), tokens.px(metric::PAD_CONTROL));
            for (usize index = 0; index < plan.count; ++index) {
                const slot &value = plan.slots[index];
                switch (value.kind) {
                    case slot_kind::FILL:
                        (void) row.fill(value.weight, value.size);
                        break;
                    case slot_kind::FIT:
                        (void) row.fit(value.size);
                        break;
                    case slot_kind::FIXED:
                    default:
                        (void) row.fixed(value.size);
                        break;
                }
            }
            return row;
        }

        /// <summary>
        /// The row of 'plan' to be placed across 'width' (#327, a panel narrowed after a drag): where the columns
        /// dragged wider than their own would leave a FILL column under its least, they give back what they were
        /// widened by, each in proportion to it, until every FILL column has its own least (the row shares its free
        /// width among them by weight) or every dragged column is back to its own width, never narrower. So the FILL
        /// column keeps its least and the grips stay in view wherever the undragged columns fit. A row too narrow even
        /// for those narrows the columns that have a least (#538, table_column::least), the last one first, each down
        /// to it; what is missing after that the FILL column goes without. Only the layout gives the width back: the
        /// widths the user dragged to are kept, and come back as the row widens again (as a property grid's label
        /// column). An infinite 'width' places the plan as it is.
        /// </summary>
        [[nodiscard]] row_layout fitted_row(column_plan plan, f32 width, const token_set &tokens) noexcept {
            const row_layout row = row_of(plan, tokens);
            if (!std::isfinite(width)) {
                return row;
            }
            f32 weights = 0.0f;
            f32 widened = 0.0f;
            f32 spare = 0.0f;
            for (usize index = 0; index < row.size(); ++index) {
                const slot &placed = row.at(index);
                if (placed.kind == slot_kind::FILL) {
                    weights += placed.weight;
                } else {
                    widened += std::max(0.0f, placed.size - plan.own[index]);
                    spare += std::max(0.0f, std::min(placed.size, plan.own[index]) - plan.least[index]);
                }
            }
            if (!(weights > 0.0f) || !(widened + spare > 0.0f)) {
                return row;
            }
            // The free width the row needs for each FILL column to come to its least, from which the row's own falls
            // short.
            f32 needed = 0.0f;
            for (usize index = 0; index < row.size(); ++index) {
                const slot &placed = row.at(index);
                if (placed.kind == slot_kind::FILL) {
                    const f32 shortBy = std::max(0.0f, plan.least[index] - placed.size);
                    needed = std::max(needed, shortBy * weights / placed.weight);
                }
            }
            const f32 shortfall = needed - (std::max(0.0f, width) - row.minimum_extent());
            if (!(shortfall > 0.0f)) {
                return row;
            }
            const f32 share = widened > 0.0f ? std::min(shortfall, widened) / widened : 0.0f;
            for (usize index = 0; index < row.size(); ++index) {
                const slot &placed = row.at(index);
                if (placed.kind != slot_kind::FILL) {
                    plan.slots[index].size = placed.size - std::max(0.0f, placed.size - plan.own[index]) * share;
                }
            }
            f32 missing = shortfall - widened * share;
            for (usize index = plan.count; index-- > 0 && missing > 0.0f;) {
                slot &column = plan.slots[index];
                if (column.kind != slot_kind::FILL) {
                    const f32 given = std::min(missing, std::max(0.0f, column.size - plan.least[index]));
                    column.size -= given;
                    missing -= given;
                }
            }
            return row_of(plan, tokens);
        }
    }

    f32 view_px(f32 base, const token_set &tokens) noexcept {
        return std::round(base * tokens.scale);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Names

    std::string_view to_string(select_mode mode) noexcept {
        switch (mode) {
            case select_mode::REPLACE:
                return "replace";
            case select_mode::TOGGLE:
                return "toggle";
            case select_mode::RANGE:
                return "range";
            case select_mode::RANGE_ADD:
                return "range_add";
            case select_mode::CLEAR:
                return "clear";
            default:
                return {};
        }
    }

    std::string_view to_string(drop_place place) noexcept {
        switch (place) {
            case drop_place::BEFORE:
                return "before";
            case drop_place::AFTER:
                return "after";
            case drop_place::INSIDE:
                return "inside";
            case drop_place::END:
                return "end";
            default:
                return {};
        }
    }

    std::string_view to_string(list_look look) noexcept {
        switch (look) {
            case list_look::LOG:
                return "log";
            case list_look::HISTORY:
                return "history";
            default:
                return {};
        }
    }

    std::string_view to_string(sort_direction direction) noexcept {
        switch (direction) {
            case sort_direction::NONE:
                return "none";
            case sort_direction::ASCENDING:
                return "ascending";
            case sort_direction::DESCENDING:
                return "descending";
            default:
                return {};
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Tree rows

    tree_row_parts arrange_tree_row(
      const tree_row &row,
      const rect &area,
      const text_metrics &metrics,
      const token_set &tokens
    ) {
        tree_row_parts parts = {};
        const f32 inset = view_px(VIEW_ROW_INSET, tokens);
        parts.fill = rect{
          math::vec2(area.min.x + inset, area.min.y),
          math::vec2(std::max(area.min.x + inset, area.max.x - inset), area.max.y),
        };
        const f32 gap = tokens.px(metric::GAP_ROW);

        // Leading: the indent, the chevron (or its space), the icon, then the name.
        const f32 indent = tokens.px(metric::TREE_INDENT_BASE) + tokens.px(metric::TREE_INDENT) *
          static_cast<f32>(row.depth);
        const f32 chevron = tokens.px(metric::ICON_TINY);
        f32 cursor = parts.fill.min.x + indent;
        if (row.hasChildren) {
            parts.chevron = rect{math::vec2(cursor, area.min.y), math::vec2(cursor + chevron, area.max.y)};
        }
        cursor += chevron + gap;
        if (!row.icon.empty() || row.iconSpace) {
            const f32 icon = tokens.px(metric::ICON);
            if (!row.icon.empty()) {
                parts.icon = square_at(cursor, area, icon);
            }
            cursor += icon + gap;
        }
        const f32 nameStart = cursor;

        // Trailing, from the end leftwards: the dot, the pin, the count, the badge's text and icon. With markers the
        // dot's and the pin's columns are kept even when empty, so the pins and dots of a tree line up down its rows; a
        // pinned row keeps the dot's column too, so its pin always sits left of it.
        f32 end = parts.fill.max.x - view_px(VIEW_ROW_PADDING, tokens);
        bool trailing = false;
        if (!row.openHint.empty()) {
            const f32 side = tokens.px(metric::ICON);
            parts.open = rect{math::vec2(end - side, area.min.y), math::vec2(end, area.max.y)};
            end -= side + gap;
        }
        if (row.changed || row.markers || row.pinned) {
            const f32 dot = tokens.px(metric::DOT);
            parts.dot = square_at(end - dot, area, dot);
            end -= dot;
            trailing = true;
        }
        // After the pin's column the next part follows GAP_ICON_TEXT on, which the column already took.
        bool joined = false;
        if (row.pinned || row.markers) {
            if (trailing) {
                end -= tokens.px(metric::GAP_CHECK);
            }
            const f32 pin = tokens.px(metric::ICON_STATUS);
            parts.pin = square_at(end - pin, area, pin);
            end -= pin + tokens.px(metric::GAP_ICON_TEXT);
            trailing = true;
            joined = true;
        }
        if (!row.count.empty()) {
            if (trailing && !joined) {
                end -= row.changed ? tokens.px(metric::GAP_CHECK) : gap;
            }
            joined = false;
            const f32 width = text_width(metrics, type_role::BODY, row.count);
            parts.count = rect{math::vec2(end - width, area.min.y), math::vec2(end, area.max.y)};
            end -= width;
            trailing = true;
        }
        if (!row.badge.empty() || !row.badgeIcon.empty()) {
            if (trailing && !joined) {
                end -= parts.count.empty() ? tokens.px(metric::GAP_CHECK) : gap;
            }
            joined = false;
            if (!row.badge.empty()) {
                const f32 width = text_width(metrics, type_role::BODY, row.badge);
                parts.badge = rect{math::vec2(end - width, area.min.y), math::vec2(end, area.max.y)};
                end -= width;
            }
            if (!row.badgeIcon.empty()) {
                const f32 icon = tokens.px(metric::ICON_STATUS);
                if (!row.badge.empty()) {
                    end -= tokens.px(metric::GAP_ICON_TEXT);
                }
                parts.badgeIcon = square_at(end - icon, area, icon);
                end -= icon;
            }
            trailing = true;
        }
        // The pin's column took GAP_ICON_TEXT after it; the name keeps GAP_ROW from the trailing parts in every case.
        const f32 nameGap = joined ? gap - tokens.px(metric::GAP_ICON_TEXT) : gap;
        const f32 nameEnd = trailing ? end - nameGap : end;
        parts.name = rect{math::vec2(nameStart, area.min.y), math::vec2(std::max(nameStart, nameEnd), area.max.y)};
        return parts;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Log lines

    f32 log_time_width(const text_metrics &metrics) {
        // One cell is the code font's own advance, so the column holds "12:02:41.118" in any code font.
        return metrics.measure(type_role::LOG, "0").x * LOG_TIME_CELLS;
    }

    namespace {
        /// <summary>
        /// The width log column 'column' (time, level, category) was dragged to, in pixels at 100 %: 0 where 'widths'
        /// gives none (or one that is not above 0 and finite).
        /// </summary>
        [[nodiscard]] f32 dragged_log_width(std::span<const f32> widths, usize column) noexcept {
            const f32 width = column < widths.size() ? widths[column] : 0.0f;
            return std::isfinite(width) && width > 0.0f ? std::max(width, TABLE_MIN_COLUMN) : 0.0f;
        }

        /// <summary>
        /// A log line's row: the time column (with it), the level and category columns (each its dragged width when
        /// 'widths' gives one) and the message filling the rest, at least 'messageWidth' wide, GAP_LOG apart after
        /// PAD_CONTROL, to PAD_CONTROL before the end. Placed across 'width', dragged columns give back what keeps the
        /// message TABLE_MIN_COLUMN (fitted_row).
        /// </summary>
        [[nodiscard]] row_layout log_line_layout(
          bool showTime,
          f32 messageWidth,
          const text_metrics &metrics,
          const token_set &tokens,
          std::span<const f32> widths = {},
          f32 width = std::numeric_limits<f32>::infinity()
        ) {
            column_plan plan = {};
            if (showTime) {
                const f32 own = log_time_width(metrics);
                const f32 dragged = dragged_log_width(widths, 0);
                if (dragged > 0.0f) {
                    plan.add(slot{slot_kind::FIXED, view_px(dragged, tokens), 1.0f}, own);
                } else {
                    plan.add(slot{slot_kind::FIT, own, 1.0f}, own);
                }
            }
            const f32 cell = metrics.measure(type_role::LOG, "0").x;
            const auto add_column = [widths, &tokens, &plan](usize column, f32 own) {
                const f32 dragged = dragged_log_width(widths, column);
                plan.add(slot{slot_kind::FIXED, dragged > 0.0f ? view_px(dragged, tokens) : own, 1.0f}, own);
            };
            add_column(1, std::max(view_px(LOG_LEVEL_WIDTH, tokens), cells_width(cell, LOG_LEVEL_CELLS)));
            add_column(2, std::max(view_px(LOG_CATEGORY_WIDTH, tokens), cells_width(cell, LOG_CATEGORY_CELLS)));
            plan.add(
              slot{slot_kind::FILL, messageWidth, 1.0f},
              messageWidth,
              std::max(messageWidth, view_px(TABLE_MIN_COLUMN, tokens))
            );
            return fitted_row(plan, width, tokens);
        }
    }

    log_line_columns arrange_log_line(
      const rect &area,
      bool showTime,
      const text_metrics &metrics,
      const token_set &tokens,
      std::span<const f32> widths
    ) {
        const row_layout row = log_line_layout(showTime, 0.0f, metrics, tokens, widths, area.width());
        const row_arrangement placed = row.arrange(area.min.x, area.width());
        const auto column = [&](usize index) {
            const slot_box box = placed.box(index);
            return rect{math::vec2(box.start, area.min.y), math::vec2(box.end(), area.max.y)};
        };
        log_line_columns columns = {};
        usize index = 0;
        if (showTime) {
            columns.time = column(index);
            ++index;
        }
        columns.level = column(index);
        columns.category = column(index + 1);
        columns.message = column(index + 2);
        return columns;
    }

    f32 log_line_width(std::string_view message, bool showTime, const text_metrics &metrics, const token_set &tokens) {
        // As list_view::line shows it: the first line of several, cut where the row cuts it, with the ellipsis.
        detail::log_line_buffer firstLine = {};
        const f32 width = text_width(metrics, type_role::LOG, detail::shown_log_message(message, firstLine));
        return std::ceil(log_line_layout(showTime, width, metrics, tokens).minimum_extent());
    }

    log_level_colours colours_of(core::log_level level) noexcept {
        switch (level) {
            case core::log_level::TRACE:
            case core::log_level::DEBUG:
                return log_level_colours{colour_token::MUTED, colour_token::MUTED};
            case core::log_level::WARN:
                return log_level_colours{colour_token::PLAY, colour_token::PLAY_TEXT};
            case core::log_level::ERR:
            case core::log_level::FATAL:
                return log_level_colours{colour_token::ERR, colour_token::ERR};
            case core::log_level::INFO:
            case core::log_level::OFF:
            default:
                return log_level_colours{colour_token::ACCENT, colour_token::BODY_TEXT};
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Table columns

    f32 fill_least(const table_column &column) noexcept {
        return std::max({TABLE_MIN_COLUMN, column.track.size, column.least});
    }

    row_arrangement arrange_columns(
      std::span<const table_column> columns,
      f32 origin,
      f32 width,
      const token_set &tokens,
      std::span<const f32> widths
    ) {
        column_plan plan = {};
        const usize count = std::min(columns.size(), MAX_ROW_SLOTS);
        for (usize index = 0; index < count; ++index) {
            const table_column &column = columns[index];
            const f32 own = view_px(std::max(0.0f, column.track.size), tokens);
            const f32 least = column.least > 0.0f ? view_px(column.least, tokens) : own;
            const f32 dragged = index < widths.size() ? widths[index] : 0.0f;
            if (std::isfinite(dragged) && dragged > 0.0f && column.track.kind != slot_kind::FILL) {
                const f32 shown = view_px(std::max(dragged, TABLE_MIN_COLUMN), tokens);
                plan.add(slot{slot_kind::FIXED, shown, 1.0f}, own, least);
                continue;
            }
            switch (column.track.kind) {
                case slot_kind::FILL:
                    plan.add(slot{slot_kind::FILL, own, column.track.weight}, own, view_px(fill_least(column), tokens));
                    break;
                case slot_kind::FIT:
                    plan.add(slot{slot_kind::FIT, own, 1.0f}, own, least);
                    break;
                case slot_kind::FIXED:
                default:
                    plan.add(slot{slot_kind::FIXED, own, 1.0f}, own, least);
                    break;
            }
        }
        const row_layout row = fitted_row(plan, width, tokens);
        return row.arrange(origin, width);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Empty state

    math::vec2 measure(const empty_state_props &props, const text_metrics &metrics, const token_set &tokens) {
        const f32 gap = tokens.px(metric::GAP_HEADER);
        f32 width = 0.0f;
        f32 height = 0.0f;
        usize parts = 0;
        if (!props.icon.empty()) {
            const f32 icon = view_px(EMPTY_STATE_ICON, tokens);
            width = std::max(width, icon);
            height += icon;
            ++parts;
        }
        if (!props.text.empty()) {
            const math::vec2 text = metrics.measure(type_role::BODY, props.text);
            width = std::max(width, text.x);
            height += text.y;
            ++parts;
        }
        if (!props.action.empty()) {
            const math::vec2 button = measure(action_button(props), metrics, tokens);
            width = std::max(width, button.x);
            height += button.y;
            ++parts;
        }
        if (parts > 1) {
            height += gap * static_cast<f32>(parts - 1);
        }
        return math::vec2(width, height);
    }

    math::vec2 empty_state_text_size(std::string_view text, f32 width, const text_metrics &metrics) {
        const math::vec2 natural = metrics.measure(type_role::BODY, text);
        if (text.empty() || natural.x <= width || !(width > 0.0f)) {
            return natural;
        }
        // Wider than the area: whole words to a line, as a tooltip's text wraps, each line at most the area's width.
        usize lines = 0;
        f32 widest = 0.0f;
        detail::for_each_wrapped_line(text, width, metrics, type_role::BODY, [&](std::string_view line) {
            ++lines;
            widest = std::max(widest, std::min(metrics.measure(type_role::BODY, line).x, width));
        });
        const f32 lineHeight = metrics.measure(type_role::BODY, std::string_view()).y;
        return math::vec2(std::min(std::ceil(widest), width), lineHeight * static_cast<f32>(std::max<usize>(lines, 1)));
    }

    empty_state_parts arrange_empty_state(
      const empty_state_props &props,
      const rect &area,
      const text_metrics &metrics,
      const token_set &tokens
    ) {
        empty_state_parts parts = {};
        const f32 gap = tokens.px(metric::GAP_HEADER);
        const f32 areaWidth = std::max(0.0f, area.width());
        // The block's height with its line wrapped to the area's width, so it is centred as drawn.
        math::vec2 size = measure(props, metrics, tokens);
        const math::vec2 natural = metrics.measure(type_role::BODY, props.text);
        const math::vec2 wrapped = empty_state_text_size(props.text, areaWidth, metrics);
        size.y += wrapped.y - natural.y;
        // Centred as a block; each part centred across, never wider than the area.
        const auto centred = [&](f32 top, f32 width, f32 height) {
            const f32 fitted = std::min(width, areaWidth);
            return rect::at(math::vec2(centre_in(area.min.x, areaWidth, fitted), top), math::vec2(fitted, height));
        };
        f32 top = centre_in(area.min.y, std::max(0.0f, area.height()), size.y);
        if (!props.icon.empty()) {
            const f32 icon = view_px(EMPTY_STATE_ICON, tokens);
            parts.icon = rect::at(math::vec2(centre_in(area.min.x, areaWidth, icon), top), math::vec2(icon, icon));
            top += icon + gap;
        }
        if (!props.text.empty()) {
            parts.text = centred(top, wrapped.x, wrapped.y);
            top += wrapped.y + gap;
        }
        if (!props.action.empty()) {
            const math::vec2 button = measure(action_button(props), metrics, tokens);
            parts.action = centred(top, button.x, button.y);
        }
        return parts;
    }

    bool empty_state(std::string_view key, const empty_state_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        rect area = {};
        if (bounds.has_value()) {
            area = *bounds;
        } else {
            const ImVec2 available = ImGui::GetContentRegionAvail();
            area = rect::at(layout_cursor(), math::vec2(std::max(0.0f, available.x), std::max(0.0f, available.y)));
        }
        const empty_state_parts parts = arrange_empty_state(props, area, kit.metrics(), tokens);

        widget_options options = {};
        options.kind = widget_kind::EMPTY_STATE;
        options.interactive = false;
        options.hoverable = false;
        options.focusable = false;
        bool pressed = false;
        {
            widget_scope scope(key, area, options);
            const bool disabled = scope.disabled();
            const colour_token icon = disabled ? colour_token::DISABLED_TEXT : colour_token::FAINT;
            const colour_token text = disabled ? colour_token::DISABLED_TEXT : props.colour;
            scope.describe(colour_token::CLEAR, colour_token::CLEAR, text, type_role::BODY);
            if (scope.visible()) {
                const painter paint = scope.paint();
                if (!props.icon.empty()) {
                    paint.icon(props.icon, parts.icon.min, parts.icon.width(), icon);
                }
                const f32 lineHeight = kit.metrics().measure(type_role::BODY, std::string_view()).y;
                if (!props.text.empty() && parts.text.height() <= lineHeight) {
                    paint.text_in(type_role::BODY, parts.text, text, props.text, text_align::CENTRE);
                } else if (!props.text.empty() && paint.draw_list() != nullptr) {
                    // Wrapped: each line centred under the one before, drawn without recording it, so the record holds
                    // the line whole.
                    kit.record().append_text(scope.record_index(), props.text);
                    const painter quiet(*paint.draw_list(), kit);
                    f32 lineTop = parts.text.min.y;
                    const f32 width = std::max(0.0f, area.width());
                    const auto draw_line = [&](std::string_view line) {
                        const rect row = rect::at(math::vec2(area.min.x, lineTop), math::vec2(width, lineHeight));
                        quiet.text_in(type_role::BODY, row, text, line, text_align::CENTRE);
                        lineTop += lineHeight;
                    };
                    detail::for_each_wrapped_line(props.text, width, kit.metrics(), type_role::BODY, draw_line);
                }
            }
            CONJURE_ASSERT(props.action.empty() || !key.empty(), "an empty state with an action needs a key");
            if (!props.action.empty() && !key.empty()) {
                // The button lies inside the state's area, which already advanced the layout: it is put back after.
                const layout_guard layout;
                const id_scope inside(key);
                pressed = button("action", action_button(props), parts.action);
            }
        }
        return pressed;
    }
}
