#include "conjure/editor/kit/controls.h"

#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "editor/kit/widget_look.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>

// The kit's controls (docs/design/04b_editor_widget_kit.md 3.16.4), at the mockup's geometry (3.16.3).

namespace conjure::editor::kit {

    namespace {

        [[nodiscard]] bool controls_has(item_state_flags look, item_state_flags flag) noexcept {
            return (look & flag) == flag;
        }

        /// <summary>
        /// An icon's top-left corner when it is centred in a rectangle, on whole pixels.
        /// </summary>
        [[nodiscard]] math::vec2 centred_icon(const rect &area, f32 size) noexcept {
            return math::vec2(centre_in(area.min.x, area.width(), size), centre_in(area.min.y, area.height(), size));
        }

        /*-------------------------------------------------------------------*/
        // Button parts

        /// <summary>
        /// The widths of a button's parts (0: the part is absent), its padding and the gap between parts.
        /// </summary>
        struct button_parts {
            f32 padding = 0.0f;
            f32 gap = 0.0f;
            f32 icon = 0.0f;
            f32 label = 0.0f;
            f32 detail = 0.0f;
            f32 shortcut = 0.0f;
            f32 chevron = 0.0f;
            usize count = 0;

            /// <summary>
            /// The parts side by side with a gap between neighbours.
            /// </summary>
            [[nodiscard]] f32 content() const noexcept {
                const f32 parts = icon + label + detail + shortcut + chevron;
                return parts + gap * static_cast<f32>(count > 0 ? count - 1 : 0);
            }
        };

        [[nodiscard]] button_parts parts_of(
          const button_props &props,
          const text_metrics &metrics,
          const token_set &tokens
        ) {
            button_parts parts = {};
            parts.padding = tokens.px(props.compact ? metric::PAD_SEARCH : metric::PAD_CONTROL);
            parts.gap = tokens.px(metric::GAP_ROW);
            const auto add = [&parts](f32 &part, f32 width) {
                part = width;
                ++parts.count;
            };
            if (!props.icon.empty()) {
                add(parts.icon, tokens.px(props.iconSize));
            }
            if (!props.label.empty()) {
                add(parts.label, metrics.measure(type_role::CONTROL, props.label).x);
            }
            if (!props.detail.empty()) {
                const type_role role = props.monoDetail ? type_role::MONO : type_role::CONTROL;
                add(parts.detail, metrics.measure(role, props.detail).x);
            }
            if (!props.shortcut.empty()) {
                add(parts.shortcut, metrics.measure(type_role::CONTROL, props.shortcut).x);
            }
            if (props.dropdown) {
                add(parts.chevron, tokens.px(metric::ICON_TINY));
            }
            return parts;
        }

        /// <summary>
        /// The tokens one button state is painted with.
        /// </summary>
        struct button_colours {
            colour_token fill = colour_token::CONTROL;
            colour_token line = colour_token::CONTROL_LINE;
            colour_token ring = colour_token::CLEAR;       // 1 px just outside the edge (an open toned button)
            colour_token text = colour_token::BODY_TEXT;
            colour_token detail = colour_token::MUTED;
            colour_token shortcut = colour_token::FAINT;
        };

        /// <summary>
        /// The tokens of one button state; 'open' is an open dropdown's look (3.16.12): the hovered fill (held while
        /// pressed) inside an edge in the focus ring's accent, so an open dropdown is told from a closed one at rest by
        /// its fill and its edge, and from a closed one under the pointer by its edge. A button in a tone (a
        /// persist-toned opener) keeps its tone's own colour for that edge and doubles it with a ring just outside,
        /// never the accent beside the tone's hue (the v8 images: orange around green in Autumn). Disabled, it is drawn
        /// disabled.
        /// </summary>
        [[nodiscard]] button_colours colours_for(
          const button_props &props,
          item_state_flags look,
          bool disabled,
          bool open
        ) {
            button_colours colours = {};
            detail::state_fills fills = detail::framed_fills(props.emphasis);
            const tone_colours toned = colours_of(props.emphasis);
            colours.line = toned.line;
            colours.text = toned.text;
            colours.detail = props.emphasis == tone::NONE ? colour_token::MUTED : toned.text;
            // A shortcut is a hint, faint, only on the plain look at rest. Faint is held on no fill: the plain steps
            // and a tone's soft fill would take it under its class (Midnight's hovered 2.57:1, High contrast's
            // accentSoft 1.33:1), so there it takes the detail's colour, which every one of them keeps at 4.5:1
            // (3.16.12, the content guarantee).
            const bool stepped =
              controls_has(look, item_state_flags::HOVERED) || controls_has(look, item_state_flags::HELD);
            colours.shortcut = props.emphasis == tone::NONE && !stepped ? colour_token::FAINT : colours.detail;
            switch (props.look) {
                case button_look::GHOST:
                    fills = detail::ghost_fills(props.emphasis);
                    colours.line = colour_token::CLEAR;
                    break;
                case button_look::DASHED:
                    // An unfilled dashed outline, as the mockup's Add component: a ghost inside its dashes (clear at
                    // rest, the ghost's steps under the pointer and pressed), 3.16.12.
                    fills = detail::ghost_fills(props.emphasis);
                    break;
                case button_look::PRIMARY:
                    // On the accent fill the label, detail, shortcut, icon and chevron take its ink (the theme's
                    // accentText; white or black only where no fill of the accent's hue lets it read), which the
                    // fill's lightness lets read in every state (3.16.12).
                    fills = detail::ACCENT_FILLS;
                    colours.line = colour_token::CLEAR;
                    colours.text = colour_token::ACCENT_FILL_TEXT;
                    colours.detail = colour_token::ACCENT_FILL_TEXT;
                    colours.shortcut = colour_token::ACCENT_FILL_TEXT;
                    break;
                case button_look::FRAMED:
                default:
                    break;
            }
            if (disabled) {
                // One disabled look for every tone and look: the control fill (none for a ghost or a dashed
                // outline), the dimmed edge (none for a ghost) and the dimmed content. A tone's fill under dimmed
                // content would be unreadable (accent in High contrast).
                const bool ghost = props.look == button_look::GHOST;
                const bool unfilled = ghost || props.look == button_look::DASHED;
                colours.fill = unfilled ? colour_token::CLEAR : colour_token::CONTROL;
                colours.line = ghost ? colour_token::CLEAR : colour_token::DISABLED_LINE;
                colours.text = colour_token::DISABLED_TEXT;
                colours.detail = colour_token::DISABLED_TEXT;
                colours.shortcut = colour_token::DISABLED_TEXT;
                return colours;
            }
            colours.fill = fills.pick(look);
            if (open) {
                if (!controls_has(look, item_state_flags::HELD)) {
                    colours.fill = fills.hovered;
                }
                if (props.emphasis == tone::NONE) {
                    colours.line = colour_token::FOCUS_RING;
                } else {
                    colours.line = toned.line;
                    colours.ring = toned.line;
                }
            }
            return colours;
        }

        /// <summary>
        /// Paints a button's frame and parts in its look, or, when 'open', in an open dropdown's (colours_for).
        /// </summary>
        void paint_button(widget_scope &scope, const button_props &props, item_state_flags look, bool open) {
            const token_set &tokens = scope.tokens();
            const text_metrics &metrics = scope.kit().metrics();
            const button_colours colours = colours_for(props, look, scope.disabled(), open);
            const rect &bounds = scope.bounds();
            const painter paint = scope.paint();
            const f32 radius = tokens.px(metric::RADIUS_CONTROL);

            const bool dashed = props.look == button_look::DASHED;
            const corner_flags corners = dashed ? corner_flags::ALL : props.corners;
            paint.fill(bounds, colours.fill, radius, corners);
            if (dashed) {
                const f32 dash = tokens.px(metric::DASH);
                paint.dashed(bounds, colours.line, dash, dash, 0.0f, radius);
            } else {
                paint.stroke(bounds, colours.line, radius, 0.0f, corners);
            }
            if (colours.ring != colour_token::CLEAR) {
                paint.ring(bounds, colours.ring, radius, tokens.px(metric::LINE_WIDTH), 0.0f, corners);
            }

            // The parts left to right after the padding (centred when the button fills, and an icon alone in every
            // rectangle); the label gives way first when the rectangle is narrower than the button.
            const button_parts parts = parts_of(props, metrics, tokens);
            const f32 inner = std::max(0.0f, bounds.width() - parts.padding * 2.0f);
            const f32 content = parts.content();
            const f32 label = std::clamp(parts.label - std::max(0.0f, content - inner), 0.0f, parts.label);
            f32 x = bounds.min.x + parts.padding;
            const bool iconAlone = parts.count == 1 && parts.icon > 0.0f;
            if (iconAlone || (props.fill && content < inner)) {
                x = std::floor(bounds.min.x + (bounds.width() - content) * 0.5f);
            }
            const auto span = [&](f32 width) {
                const rect area{math::vec2(x, bounds.min.y), math::vec2(x + width, bounds.max.y)};
                x += width + parts.gap;
                return area;
            };
            if (parts.icon > 0.0f) {
                const rect area = span(parts.icon);
                paint.icon(props.icon, centred_icon(area, parts.icon), parts.icon, colours.text);
            }
            if (parts.label > 0.0f) {
                paint.text_in(type_role::CONTROL, span(label), colours.text, props.label);
            }
            if (parts.detail > 0.0f) {
                const type_role role = props.monoDetail ? type_role::MONO : type_role::CONTROL;
                paint.text_in(role, span(parts.detail), colours.detail, props.detail);
            }
            if (parts.shortcut > 0.0f) {
                paint.text_in(type_role::CONTROL, span(parts.shortcut), colours.shortcut, props.shortcut);
            }
            if (parts.chevron > 0.0f) {
                // An open dropdown's chevron points up (3.16.12): the menu it shows hangs from it.
                const rect area = span(parts.chevron);
                const icon_turn turn = open && !scope.disabled() ? icon_turn::HALF : icon_turn::NONE;
                paint.icon("chevron.down", centred_icon(area, parts.chevron), parts.chevron, colours.text, turn);
            }
            detail::focus_ring(paint, look, bounds, radius, corners);
            scope.describe(colours.fill, colours.line, colours.text, type_role::CONTROL);
        }

        /// <summary>
        /// Records a control's accessible name as its text (it is never drawn).
        /// </summary>
        void record_name(widget_scope &scope, std::string_view name) {
            scope.kit().record().append_text(scope.record_index(), name);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Shared choices

    f32 height_of(control_height height, const token_set &tokens) noexcept {
        switch (height) {
            case control_height::SMALL:
                return tokens.px(metric::CONTROL_SMALL);
            case control_height::TINY:
                return tokens.px(metric::CONTROL_TINY);
            case control_height::LARGE:
                return tokens.px(metric::HEADER);
            case control_height::REGULAR:
            default:
                return tokens.px(metric::CONTROL_HEIGHT);
        }
    }

    math::vec2 size_of(icon_button_size size, const token_set &tokens) noexcept {
        switch (size) {
            case icon_button_size::PLAY:
                return math::vec2(tokens.px(metric::PLAY_BUTTON_WIDTH), tokens.px(metric::ICON_BUTTON_HEIGHT));
            case icon_button_size::HEADER:
                return math::vec2(tokens.px(metric::HEADER_ACTION), tokens.px(metric::HEADER_ACTION));
            case icon_button_size::SMALL:
                return math::vec2(tokens.px(metric::CONTROL_SMALL), tokens.px(metric::CONTROL_SMALL));
            case icon_button_size::REGULAR:
            default:
                return math::vec2(tokens.px(metric::ICON_BUTTON_WIDTH), tokens.px(metric::ICON_BUTTON_HEIGHT));
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Buttons

    math::vec2 measure(const button_props &props, const text_metrics &metrics, const token_set &tokens) {
        const button_parts parts = parts_of(props, metrics, tokens);
        return math::vec2(parts.padding * 2.0f + parts.content(), height_of(props.height, tokens));
    }

    bool draw(widget_scope &scope, const button_props &props) {
        const bool pressed = scope.pressed();
        if (props.label.empty()) {
            // An icon-only button: its name is what the record knows it by, as an icon button's label is. A labelled
            // button records its label when it draws it.
            record_name(scope, props.name);
        }
        if (scope.visible()) {
            paint_button(scope, props, scope.look(), props.open);
        }
        return pressed;
    }

    void detail::draw_inert(widget_scope &scope, const button_props &props) {
        if (props.label.empty()) {
            record_name(scope, props.name);
        }
        if (scope.visible()) {
            // Never pressed, so never stepped: the look without the pointer's states (a covered pin_toggle's rule).
            const item_state_flags look = scope.look() & ~(item_state_flags::HOVERED | item_state_flags::HELD);
            paint_button(scope, props, look, props.open);
        }
    }

    bool button(std::string_view key, const button_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        if (props.fill && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        const widget_options options = detail::options_of(widget_kind::BUTTON);
        return detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            detail::pointer_cursor(scope);
            return draw(scope, props);
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Icon buttons and toggles

    math::vec2 measure(const icon_button_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        return size_of(props.size, tokens);
    }

    bool draw(widget_scope &scope, const icon_button_props &props) {
        const bool pressed = scope.pressed();
        record_name(scope, props.label);
        if (!scope.visible()) {
            return pressed;
        }
        const token_set &tokens = scope.tokens();
        const bool disabled = scope.disabled();
        const colour_token fill = disabled ? detail::GHOST_FILLS.rest : detail::GHOST_FILLS.pick(scope.look());
        const colour_token icon = disabled ? colour_token::DISABLED_TEXT : props.iconColour;
        const painter paint = scope.paint();
        const f32 radius = tokens.px(metric::RADIUS_CONTROL);
        const f32 iconSize = tokens.px(props.iconSize);
        paint.fill(scope.bounds(), fill, radius);
        paint.icon(props.icon, centred_icon(scope.bounds(), iconSize), iconSize, icon);
        detail::focus_ring(paint, scope.look(), scope.bounds(), radius);
        scope.describe(fill, colour_token::CLEAR, icon, type_role::CONTROL);
        return pressed;
    }

    bool icon_button(std::string_view key, const icon_button_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        const math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        const widget_options options = detail::options_of(widget_kind::ICON_BUTTON);
        return detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            detail::pointer_cursor(scope);
            return draw(scope, props);
        });
    }

    math::vec2 measure(const toggle_props &props, const text_metrics &metrics, const token_set &tokens) {
        const math::vec2 square = size_of(props.size, tokens);
        if (!props.showLabel || props.label.empty()) {
            return square;
        }
        f32 width = tokens.px(metric::PAD_CONTROL) * 2.0f + metrics.measure(type_role::CONTROL, props.label).x;
        if (!props.icon.empty()) {
            width += tokens.px(props.iconSize) + tokens.px(metric::GAP_ROW);
        }
        return math::vec2(width, square.y);
    }

    bool draw(widget_scope &scope, const toggle_props &props) {
        const bool pressed = scope.pressed();
        const bool labelled = props.showLabel && !props.label.empty();
        if (!labelled) {
            record_name(scope, props.label);
        }
        if (!scope.visible()) {
            return pressed;
        }
        const token_set &tokens = scope.tokens();
        const bool disabled = scope.disabled();
        const detail::state_fills fills = props.on ? detail::framed_fills(props.emphasis) : detail::GHOST_FILLS;
        const colour_token fill = disabled ? detail::disabled_fill(props.on) : fills.pick(scope.look());
        const colour_token line = disabled ? detail::disabled_line(props.on) : colour_token::CLEAR;
        colour_token content = props.on ? detail::tone_text(props.emphasis) : props.iconColour;
        if (disabled) {
            content = colour_token::DISABLED_TEXT;
        }
        const painter paint = scope.paint();
        const rect &bounds = scope.bounds();
        const f32 radius = tokens.px(metric::RADIUS_CONTROL);
        paint.fill(bounds, fill, radius);
        paint.stroke(bounds, line, radius);

        const f32 iconSize = props.icon.empty() ? 0.0f : tokens.px(props.iconSize);
        if (!labelled) {
            paint.icon(props.icon, centred_icon(bounds, iconSize), iconSize, content);
        } else {
            // The icon and the label side by side, centred.
            const f32 gap = iconSize > 0.0f ? tokens.px(metric::GAP_ROW) : 0.0f;
            const f32 text = scope.kit().metrics().measure(type_role::CONTROL, props.label).x;
            f32 x = std::floor(bounds.min.x + (bounds.width() - (iconSize + gap + text)) * 0.5f);
            if (iconSize > 0.0f) {
                const math::vec2 corner(x, centre_in(bounds.min.y, bounds.height(), iconSize));
                paint.icon(props.icon, corner, iconSize, content);
                x += iconSize + gap;
            }
            const rect textArea{math::vec2(x, bounds.min.y), math::vec2(x + text, bounds.max.y)};
            paint.text_in(type_role::CONTROL, textArea, content, props.label);
        }
        detail::focus_ring(paint, scope.look(), bounds, radius);
        scope.describe(fill, line, content, type_role::CONTROL);
        return pressed;
    }

    bool toggle(std::string_view key, const toggle_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        const math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        const widget_options options = detail::options_of(widget_kind::TOGGLE);
        return detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            detail::pointer_cursor(scope);
            return draw(scope, props);
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Segmented control

    namespace {
        [[nodiscard]] toggle_props item_toggle(const segmented_props &props, usize index) noexcept {
            const segment_item &item = props.items[index];
            toggle_props toggled = {};
            toggled.icon = item.icon;
            toggled.label = item.label;
            toggled.size = props.size;
            toggled.iconSize = props.iconSize;
            toggled.emphasis = props.emphasis;
            toggled.on = index == props.selected;
            toggled.showLabel = item.icon.empty();
            return toggled;
        }
    }

    math::vec2 measure(const segmented_props &props, const text_metrics &metrics, const token_set &tokens) {
        const f32 padding = tokens.px(metric::PAD_SEGMENT);
        const usize count = std::min(props.items.size(), MAX_ROW_SLOTS);
        f32 width = padding * 2.0f + tokens.px(metric::GAP_SEGMENT) * static_cast<f32>(count > 0 ? count - 1 : 0);
        for (usize index = 0; index < count; ++index) {
            width += measure(item_toggle(props, index), metrics, tokens).x;
        }
        return math::vec2(width, size_of(props.size, tokens).y + padding * 2.0f);
    }

    row_arrangement arrange(
      const segmented_props &props,
      const rect &bounds,
      const text_metrics &metrics,
      const token_set &tokens
    ) {
        const f32 padding = tokens.px(metric::PAD_SEGMENT);
        row_layout row(tokens.px(metric::GAP_SEGMENT), padding, padding);
        const usize count = std::min(props.items.size(), MAX_ROW_SLOTS);
        for (usize index = 0; index < count; ++index) {
            (void) row.fit(measure(item_toggle(props, index), metrics, tokens).x);
        }
        return row.arrange(bounds.min.x, bounds.width());
    }

    std::optional<usize> segmented(
      std::string_view key,
      const segmented_props &props,
      const std::optional<rect> &bounds
    ) {
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        const math::vec2 size = measure(props, kit.metrics(), tokens);
        const widget_options options = detail::frame_options(widget_kind::SEGMENTED);
        return detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) -> std::optional<usize> {
            const layout_guard layout;
            const rect &track = scope.bounds();
            const f32 padding = tokens.px(metric::PAD_SEGMENT);
            if (scope.visible()) {
                scope.paint().fill(track, colour_token::SUNKEN, tokens.px(metric::RADIUS_GROUP));
            }
            scope.describe(colour_token::SUNKEN, colour_token::CLEAR, colour_token::CLEAR, type_role::CONTROL);
            const row_arrangement placed = arrange(props, track, kit.metrics(), tokens);
            const id_scope ids(key);
            std::optional<usize> chosen = std::nullopt;
            std::array<char, 24> buffer = {};
            for (usize index = 0; index < placed.count; ++index) {
                const slot_box box = placed.box(index);
                const rect area{
                  math::vec2(box.start, track.min.y + padding),
                  math::vec2(box.end(), track.max.y - padding)
                };
                if (toggle(detail::index_key(index, buffer), item_toggle(props, index), area)) {
                    chosen = index;
                }
            }
            return chosen;
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Checkbox and pin toggle

    math::vec2 measure(const checkbox_props &props, const text_metrics &metrics, const token_set &tokens) {
        const f32 box = tokens.px(metric::CHECKBOX);
        if (props.label.empty()) {
            return math::vec2(box, box);
        }
        const math::vec2 text = metrics.measure(type_role::BODY, props.label);
        const f32 height = std::max(tokens.px(metric::ROW), text.y);
        if (props.menuRow) {
            const f32 width = 2.0f * tokens.px(metric::PAD_CONTROL) + box + tokens.px(metric::GAP_HEADER) + text.x;
            return math::vec2(std::max(width, (120.0f - 2.0f * POPUP_PADDING) * tokens.scale), height);
        }
        return math::vec2(box + tokens.px(metric::GAP_CHECK) + text.x, height);
    }

    bool draw(widget_scope &scope, const checkbox_props &props) {
        const bool pressed = scope.pressed() && !has_flag(props.marks, field_mark_flags::READ_ONLY);
        if (props.label.empty()) {
            record_name(scope, props.name);
        }
        if (scope.visible()) {
            detail::paint_checkbox(scope.paint(), scope.bounds(), props, scope.look(), scope.disabled(), &scope);
        }
        return pressed;
    }

    void detail::paint_checkbox(
      const painter &paint,
      const rect &bounds,
      const checkbox_props &props,
      item_state_flags look,
      bool disabled,
      widget_scope *scope
    ) {
        const token_set &tokens = paint.tokens();
        const bool readOnly = has_flag(props.marks, field_mark_flags::READ_ONLY);
        const bool mixed = has_flag(props.marks, field_mark_flags::MIXED);
        const bool invalid = has_flag(props.marks, field_mark_flags::INVALID);
        const bool persisted = has_flag(props.marks, field_mark_flags::PERSISTED);
        const f32 size = tokens.px(metric::CHECKBOX);
        const f32 insetX = props.menuRow ? tokens.px(metric::PAD_CONTROL) : 0.0f;
        const math::vec2 corner(bounds.min.x + insetX, centre_in(bounds.min.y, bounds.height(), size));
        const rect box = rect::at(corner, math::vec2(size, size));

        // Ticked: the accent fill and edge in its states, the tick in its ink. Clear: a sunken box, the edge faint
        // under the pointer, and pressed SUNKEN_HELD, MIN_HELD_STEP away from its ink (the one state rule, 3.16.12; the
        // ghost's least press barely showed on sunken, the v12 images). Mixed: a clear box with the dash. Read-only:
        // no fill, the tick muted. Partly: a ticked box with a dash. The marks' edges as a field's: error, then
        // persist.
        const bool ticked = (props.checked || props.partly) && !mixed;
        colour_token fill = colour_token::SUNKEN;
        colour_token line = colour_token::CONTROL_LINE;
        colour_token tick = colour_token::ACCENT_FILL_TEXT;
        if (disabled) {
            fill = ticked ? colour_token::CONTROL : colour_token::SUNKEN;
            line = colour_token::DISABLED_LINE;
            tick = colour_token::DISABLED_TEXT;
        } else if (readOnly) {
            fill = colour_token::CLEAR;
            tick = colour_token::MUTED;
        } else if (ticked) {
            fill = detail::ACCENT_FILLS.pick(look);
            line = fill;
        } else {
            fill = detail::SUNKEN_FILLS.pick(look);
            const bool pointed =
              controls_has(look, item_state_flags::HOVERED) || controls_has(look, item_state_flags::HELD);
            line = pointed ? colour_token::FAINT : colour_token::CONTROL_LINE;
        }
        if (!disabled && invalid) {
            line = colour_token::ERR;
        } else if (!disabled && persisted) {
            line = colour_token::PERSIST;
        }
        const colour_token text = disabled ? colour_token::DISABLED_TEXT : props.labelColour;

        const f32 radius = tokens.px(metric::RADIUS_CHECKBOX);
        paint.fill(box, fill, radius);
        paint.stroke(box, line, radius);
        if (persisted) {
            paint.ring(box, colour_token::PERSIST_SOFT, radius);
        }
        colour_token content = text;
        if (mixed || (ticked && props.partly)) {
            // The selection's values differ, or some of a group is chosen: the field's mixed dash, centred in the box.
            const f32 dash = std::min(tokens.px(metric::ICON_TINY), size);
            const f32 inset = std::round((size - dash) * 0.5f);
            content = ticked ? tick : disabled ? colour_token::DISABLED_TEXT : colour_token::FAINT;
            const rect inner{box.min + math::vec2(inset, 0.0f), box.max - math::vec2(inset, 0.0f)};
            paint_mixed_mark(paint, inner, content);
        } else if (ticked) {
            paint.icon("check.tick", box.min, size, tick);
            content = tick;
        }
        if (!props.label.empty()) {
            const f32 start = box.max.x + tokens.px(props.menuRow ? metric::GAP_HEADER : metric::GAP_CHECK);
            paint.text_in(type_role::BODY, rect{math::vec2(start, bounds.min.y), bounds.max}, text, props.label);
        }
        detail::focus_ring(paint, look, box, radius);
        if (scope != nullptr) {
            scope->describe(fill, line, content, type_role::BODY);
        }
    }

    bool checkbox(std::string_view key, const checkbox_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        const math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        const widget_options options = detail::options_of(widget_kind::CHECKBOX);
        return detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            // A read-only box never changes: the arrow, not the hand.
            detail::pointer_cursor(scope, !has_flag(props.marks, field_mark_flags::READ_ONLY));
            return draw(scope, props);
        });
    }

    math::vec2 measure(const pin_toggle_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) props;
        (void) metrics;
        const f32 size = tokens.px(metric::PIN);
        return math::vec2(size, size);
    }

    bool draw(widget_scope &scope, const pin_toggle_props &props) {
        // A covered pin changes only through the wider pin that keeps its target: it never presses.
        const bool pressed = scope.pressed() && !props.covered;
        record_name(scope, props.label);
        if (!scope.visible()) {
            return pressed;
        }
        const token_set &tokens = scope.tokens();
        const item_state_flags look = scope.look();
        const bool disabled = scope.disabled();
        const bool on = props.on && !props.covered;
        const bool filled = on || props.covered;
        detail::state_fills fills = on ? detail::framed_fills(tone::PERSIST) : detail::GHOST_FILLS;
        if (props.covered) {
            // Never pressed, so never stepped: its rest fill under the pointer and held alike.
            fills = {colour_token::PERSIST_SOFT, colour_token::PERSIST_SOFT, colour_token::PERSIST_SOFT};
        }
        const colour_token fill = disabled ? detail::disabled_fill(filled) : fills.pick(look);
        const colour_token line = disabled ? detail::disabled_line(filled) : colour_token::CLEAR;
        colour_token icon = colour_token::PERSIST;
        if (disabled) {
            icon = colour_token::DISABLED_TEXT;
        } else if (!filled && !props.partial) {
            // A faint hint at rest, muted under the pointer and over a highlight band, where faint does not read.
            const bool pointed =
              controls_has(look, item_state_flags::HOVERED) || controls_has(look, item_state_flags::HELD);
            icon = pointed || props.highlighted ? colour_token::MUTED : colour_token::FAINT;
        }
        std::string_view name = on ? std::string_view("persist.pin") : std::string_view("persist.pin.outline");
        if (!props.icon.empty()) {
            name = props.icon;
        }
        const painter paint = scope.paint();
        const f32 radius = tokens.px(metric::RADIUS_FIELD);
        const f32 iconSize = tokens.px(metric::PIN_ICON);
        paint.fill(scope.bounds(), fill, radius);
        paint.stroke(scope.bounds(), line, radius);
        paint.icon(name, centred_icon(scope.bounds(), iconSize), iconSize, icon);
        detail::focus_ring(paint, look, scope.bounds(), radius);
        scope.describe(fill, line, icon, type_role::BODY);
        return pressed;
    }

    bool pin_toggle(std::string_view key, const pin_toggle_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        const math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        const widget_options options = detail::options_of(widget_kind::PIN_TOGGLE);
        return detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            // A covered pin never presses: the arrow, not the hand.
            detail::pointer_cursor(scope, !props.covered);
            return draw(scope, props);
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Passive controls

    math::vec2 measure(const badge_props &props, const text_metrics &metrics, const token_set &tokens) {
        const f32 text = metrics.measure(type_role::BADGE, props.text).x;
        return math::vec2(text + tokens.px(metric::PAD_FIELD) * 2.0f, tokens.px(metric::BADGE_HEIGHT));
    }

    void draw(widget_scope &scope, const badge_props &props) {
        if (!scope.visible()) {
            return;
        }
        const tone_colours toned = colours_of(props.emphasis);
        const colour_token text = props.emphasis == tone::NONE ? colour_token::MUTED : toned.text;
        const painter paint = scope.paint();
        paint.fill(scope.bounds(), toned.fill, scope.tokens().px(metric::RADIUS_BADGE));
        paint.text_in(type_role::BADGE, scope.bounds(), text, props.text, text_align::CENTRE);
        scope.describe(toned.fill, colour_token::CLEAR, text, type_role::BADGE);
    }

    void badge(const badge_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        const math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        detail::with_scope("", bounds, size, detail::options_of(widget_kind::BADGE, true), [&](widget_scope &scope) {
            draw(scope, props);
        });
    }

    math::vec2 measure(const dot_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        const f32 size = tokens.px(props.diameter);
        return math::vec2(size, size);
    }

    void draw(widget_scope &scope, const dot_props &props) {
        if (!scope.visible()) {
            return;
        }
        const f32 size = scope.tokens().px(props.diameter);
        scope.paint().dot(scope.bounds().centre(), size, props.colour);
        scope.describe(props.colour, colour_token::CLEAR, colour_token::CLEAR, type_role::BODY);
    }

    void dot(const dot_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        const math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        detail::with_scope("", bounds, size, detail::options_of(widget_kind::DOT, true), [&](widget_scope &scope) {
            draw(scope, props);
        });
    }

    math::vec2 measure(const label_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) tokens;
        return metrics.measure(props.role, props.text);
    }

    void draw(widget_scope &scope, const label_props &props) {
        const colour_token colour = scope.disabled() ? colour_token::DISABLED_TEXT : props.colour;
        scope.describe(colour_token::CLEAR, colour_token::CLEAR, colour, props.role);
        if (!scope.visible()) {
            return;
        }
        scope.paint().text_in(props.role, scope.bounds(), colour, props.text, props.align);
    }

    void label(const label_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        const math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        detail::with_scope("", bounds, size, detail::options_of(widget_kind::LABEL, true), [&](widget_scope &scope) {
            draw(scope, props);
        });
    }

    math::vec2 measure(const separator_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        const f32 line = tokens.px(metric::LINE_WIDTH);
        if (props.direction == separator_direction::HORIZONTAL) {
            return math::vec2(0.0f, line);
        }
        return math::vec2(line, tokens.px(metric::SEPARATOR_HEIGHT));
    }

    void draw(widget_scope &scope, const separator_props &props) {
        const bool vertical = props.direction == separator_direction::VERTICAL;
        const colour_token colour = vertical ? colour_token::CONTROL_LINE : colour_token::LINE2;
        scope.describe(colour, colour_token::CLEAR, colour_token::CLEAR, type_role::BODY);
        if (!scope.visible()) {
            return;
        }
        scope.paint().fill(scope.bounds(), colour);
    }

    void separator(const separator_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        if (props.direction == separator_direction::HORIZONTAL && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        const widget_options options = detail::options_of(widget_kind::SEPARATOR, true);
        detail::with_scope("", bounds, size, options, [&](widget_scope &scope) {
            draw(scope, props);
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Dropdown

    namespace {
        [[nodiscard]] button_props as_button(const dropdown_props &props) noexcept {
            button_props button = {};
            button.label = props.label;
            button.detail = props.value;
            button.height = props.height;
            button.dropdown = true;
            button.fill = props.fill;
            return button;
        }

        /// <summary>
        /// Paints the FIELD look: a sunken box pressed as a button (SUNKEN_FILLS: sunken at rest and under the pointer,
        /// SUNKEN_HELD pressed, open or not, so a press shows on an open field and open is told from
        /// pressed), its edge the field's (faint under the pointer, accent held). While 'open' (3.16.12) the box takes
        /// the ghost's hovered fill inside the focus ring's accent and its chevron points up: sunken inside an accent
        /// edge alone was almost the closed field with the keyboard's focus ring (the v11 images). Disabled, it is
        /// sunken with the dimmed edge.
        /// </summary>
        void paint_field_dropdown(widget_scope &scope, const dropdown_props &props, item_state_flags look, bool open) {
            const token_set &tokens = scope.tokens();
            const rect &bounds = scope.bounds();
            const bool disabled = scope.disabled();
            const bool readOnly = has_flag(props.marks, field_mark_flags::READ_ONLY);
            const bool invalid = has_flag(props.marks, field_mark_flags::INVALID);
            const bool persisted = has_flag(props.marks, field_mark_flags::PERSISTED);
            const bool mixed = has_flag(props.marks, field_mark_flags::MIXED);
            colour_token fill = disabled ? colour_token::SUNKEN : detail::SUNKEN_FILLS.pick(look);
            if (open && !disabled && !has_flag(look, item_state_flags::HELD)) {
                fill = colour_token::GHOST_HOVERED;
            }
            if (readOnly) {
                // As a read-only field: no fill, so it reads as a value that is shown, not one that is chosen.
                fill = colour_token::CLEAR;
            }
            const colour_token edge = detail::field_line(look, false, invalid, persisted);
            const colour_token pointed = open ? colour_token::FOCUS_RING : edge;
            const colour_token line = disabled ? colour_token::DISABLED_LINE : pointed;
            // Faint (a placeholder, the mixed dash) is derived to read on the sunken fill and the panel, never on a
            // stepped one: open (GHOST_HOVERED) or pressed (SUNKEN_HELD) it takes muted, which every step keeps, as a
            // button's shortcut does (Midnight's open fill took faint to 2.69:1).
            const bool faintReads = fill == colour_token::SUNKEN || fill == colour_token::CLEAR;
            const colour_token hint = faintReads ? colour_token::FAINT : colour_token::MUTED;
            colour_token text = readOnly ? colour_token::MUTED : colour_token::STRONG;
            if (props.destructive) {
                text = colour_token::ERR;
            }
            if (props.placeholder) {
                text = hint;
            }
            if (disabled) {
                text = colour_token::DISABLED_TEXT;
            }
            const colour_token chevron = disabled ? colour_token::DISABLED_TEXT : colour_token::MUTED;
            const painter paint = scope.paint();
            const f32 radius = tokens.px(metric::RADIUS_FIELD);
            const f32 padding = tokens.px(metric::PAD_FIELD);
            const f32 icon = tokens.px(metric::ICON_TINY);
            paint.fill(bounds, fill, radius);
            paint.stroke(bounds, line, radius);
            if (persisted) {
                paint.ring(bounds, colour_token::PERSIST_SOFT, radius);
            }
            const f32 chevronStart = bounds.max.x - padding - icon;
            rect textArea{
              math::vec2(bounds.min.x + padding, bounds.min.y),
              math::vec2(chevronStart - tokens.px(metric::GAP_ROW), bounds.max.y)
            };
            if (!mixed && !props.icon.empty() && textArea.width() >= icon) {
                const math::vec2 at(textArea.min.x, centre_in(bounds.min.y, bounds.height(), icon));
                paint.icon(props.icon, at, icon, text);
                textArea.min.x = std::min(textArea.max.x, textArea.min.x + icon + tokens.px(metric::GAP_ROW));
            }
            if (mixed) {
                // The selection's values differ: the mark stands for the value, which is still recorded.
                paint_mixed_mark(paint, textArea, disabled ? colour_token::DISABLED_TEXT : hint);
                scope.kit().record().append_text(scope.record_index(), props.value);
            } else {
                paint.text_in(type_role::BODY, textArea, text, props.value);
            }
            const math::vec2 corner(chevronStart, centre_in(bounds.min.y, bounds.height(), icon));
            const icon_turn turn = open && !disabled ? icon_turn::HALF : icon_turn::NONE;
            paint.icon("chevron.down", corner, icon, chevron, turn);
            detail::focus_ring(paint, look, bounds, radius);
            scope.describe(fill, line, text, type_role::BODY);
        }
    }

    rect dropdown_text(const dropdown_props &props, const rect &area) {
        const auto &kit = require_kit();
        const auto &tokens = kit.tokens();
        const f32 inset = tokens.px(metric::PAD_FIELD);
        const f32 space = tokens.px(metric::ICON_TINY) + tokens.px(metric::GAP_ROW);
        const f32 start = area.min.x + inset + (props.icon.empty() ? 0.0f : space);
        const f32 width = kit.metrics().measure(type_role::BODY, props.value).x;
        const f32 end = std::clamp(area.max.x - inset - space, start, start + width);
        return rect{math::vec2(start, area.min.y), math::vec2(end, area.max.y)};
    }

    math::vec2 measure(const dropdown_props &props, const text_metrics &metrics, const token_set &tokens) {
        if (props.look == dropdown_look::BUTTON) {
            return measure(as_button(props), metrics, tokens);
        }
        const f32 space = tokens.px(metric::GAP_ROW) + tokens.px(metric::ICON_TINY);
        const f32 width = tokens.px(metric::PAD_FIELD) * 2.0f + metrics.measure(type_role::BODY, props.value).x +
          (props.icon.empty() ? space : 2.0f * space);
        return math::vec2(width, height_of(props.height, tokens));
    }

    bool draw(widget_scope &scope, const dropdown_props &props) {
        const bool pressed = scope.pressed();
        if (!scope.visible()) {
            return pressed;
        }
        // An open dropdown has a look of its own, never held's (3.16.12): a press is the only held state. A disabled
        // one keeps the disabled look, open or not.
        if (props.look == dropdown_look::BUTTON) {
            paint_button(scope, as_button(props), scope.look(), props.open);
        } else {
            paint_field_dropdown(scope, props, scope.look(), props.open);
        }
        return pressed;
    }

    bool dropdown(std::string_view key, const dropdown_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        const bool fills = props.fill || props.look == dropdown_look::FIELD;
        if (fills && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        const widget_options options = detail::options_of(widget_kind::DROPDOWN);
        return detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            // A button-look dropdown is a button; a FIELD one is a field and keeps the arrow, as a combo box does.
            if (props.look == dropdown_look::BUTTON) {
                detail::pointer_cursor(scope);
            }
            return draw(scope, props);
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Navigation rows and choice cards

    namespace {
        // A choice card, in pixels at 100 %: its padding, the gap under its name and the name's line.
        constexpr f32 CHOICE_CARD_PADDING = 7.0f;
        constexpr f32 CHOICE_CARD_GAP = 6.0f;
        constexpr f32 CHOICE_CARD_NAME_LINE = 16.0f;
    }

    math::vec2 measure(const nav_row_props &props, const text_metrics &metrics, const token_set &tokens) {
        const f32 label = metrics.measure(type_role::BODY, props.label).x;
        return math::vec2(label + tokens.px(metric::PAD_CONTROL) * 2.0f, tokens.px(metric::CONTROL_HEIGHT));
    }

    bool draw(widget_scope &scope, const nav_row_props &props) {
        const bool pressed = scope.pressed();
        if (!scope.visible()) {
            return pressed;
        }
        const token_set &tokens = scope.tokens();
        const bool disabled = scope.disabled();
        const detail::state_fills fills = props.selected ? detail::framed_fills(tone::ACCENT) : detail::GHOST_FILLS;
        const colour_token fill = disabled ? detail::disabled_fill(props.selected) : fills.pick(scope.look());
        colour_token ink = props.selected ? colour_token::ACCENT_TEXT : colour_token::BODY_TEXT;
        if (disabled) {
            ink = colour_token::DISABLED_TEXT;
        }
        const painter paint = scope.paint();
        const rect &bounds = scope.bounds();
        const f32 radius = tokens.px(metric::RADIUS_FIELD);
        const f32 padding = tokens.px(metric::PAD_CONTROL);
        paint.fill(bounds, fill, radius);
        const rect text{
          math::vec2(bounds.min.x + padding, bounds.min.y),
          math::vec2(std::max(bounds.min.x + padding, bounds.max.x - padding), bounds.max.y)
        };
        paint.text_in(type_role::BODY, text, ink, props.label);
        detail::focus_ring(paint, scope.look(), bounds, radius);
        scope.describe(fill, colour_token::CLEAR, ink, type_role::BODY);
        return pressed;
    }

    bool nav_row(std::string_view key, const nav_row_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        if (!bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        const widget_options options = detail::options_of(widget_kind::NAV_ROW);
        return detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            detail::pointer_cursor(scope);
            return draw(scope, props);
        });
    }

    math::vec2 measure(const choice_card_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) props;
        (void) metrics;
        const f32 scale = tokens.scale;
        const f32 width = std::round(CHOICE_CARD_WIDTH * scale);
        const f32 padding = std::round(CHOICE_CARD_PADDING * scale);
        const f32 picture = (width - padding * 2.0f) * CHOICE_CARD_PICTURE.y / CHOICE_CARD_PICTURE.x;
        const f32 name = std::round(CHOICE_CARD_NAME_LINE * scale) + std::round(CHOICE_CARD_GAP * scale);
        return math::vec2(width, std::round(padding * 2.0f + name + picture));
    }

    rect choice_card_picture(const rect &card, const token_set &tokens) noexcept {
        const f32 scale = tokens.scale;
        const f32 padding = std::round(CHOICE_CARD_PADDING * scale);
        const f32 name = std::round(CHOICE_CARD_NAME_LINE * scale) + std::round(CHOICE_CARD_GAP * scale);
        const f32 top = card.min.y + padding + name;
        const f32 right = std::max(card.min.x + padding, card.max.x - padding);
        return rect{math::vec2(card.min.x + padding, top), math::vec2(right, std::max(top, card.max.y - padding))};
    }

    bool draw(widget_scope &scope, const choice_card_props &props) {
        const bool pressed = scope.pressed();
        if (!scope.visible()) {
            return pressed;
        }
        const token_set &tokens = scope.tokens();
        const bool disabled = scope.disabled();
        const colour_token fill = disabled ? detail::disabled_fill(true)
                                           : detail::framed_fills(tone::NONE).pick(scope.look());
        colour_token line = props.selected ? colour_token::ACCENT : colour_token::CONTROL_LINE;
        colour_token ink = props.selected ? colour_token::STRONG : colour_token::BODY_TEXT;
        if (disabled) {
            line = detail::disabled_line(true);
            ink = colour_token::DISABLED_TEXT;
        }
        const painter paint = scope.paint();
        const rect &bounds = scope.bounds();
        const f32 radius = tokens.px(metric::RADIUS_GROUP);
        const f32 thickness = tokens.px(metric::LINE_WIDTH);
        const f32 padding = std::round(CHOICE_CARD_PADDING * tokens.scale);
        paint.fill(bounds, fill, radius);
        paint.stroke(bounds, line, radius, props.selected ? thickness * 2.0f : thickness);
        const math::vec2 corner(bounds.min.x + padding, bounds.min.y + padding);
        const math::vec2 end(
          std::max(corner.x, bounds.max.x - padding),
          corner.y + std::round(CHOICE_CARD_NAME_LINE * tokens.scale)
        );
        paint.text_in(type_role::CONTROL, rect{corner, end}, ink, props.label, text_align::CENTRE);
        paint.fill(choice_card_picture(bounds, tokens), colour_token::SUNKEN, tokens.px(metric::RADIUS_FIELD));
        detail::focus_ring(paint, scope.look(), bounds, radius);
        scope.describe(fill, line, ink, type_role::CONTROL);
        return pressed;
    }

    bool choice_card(std::string_view key, const choice_card_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        const math::vec2 size = measure(props, kit.metrics(), kit.tokens());
        const widget_options options = detail::options_of(widget_kind::CHOICE_CARD);
        return detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            detail::pointer_cursor(scope);
            return draw(scope, props);
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Progress

    namespace {
        /// <summary>
        /// A fraction held to 0 to 1; one that is no number counts as 0.
        /// </summary>
        [[nodiscard]] f32 held_fraction(f32 fraction) noexcept {
            return std::isnan(fraction) ? 0.0f : std::clamp(fraction, 0.0f, 1.0f);
        }

        /// <summary>
        /// Where an indeterminate bar's segment starts, as a share of the room it sweeps (0 to 1): a triangle wave of
        /// period twice PROGRESS_SWEEP_SECONDS, out over one sweep and back over the next. A time that is not finite
        /// counts as 0.
        /// </summary>
        [[nodiscard]] f32 sweep_share(f64 seconds) noexcept {
            if (!std::isfinite(seconds)) {
                return 0.0f;
            }
            const f64 sweep = static_cast<f64>(PROGRESS_SWEEP_SECONDS);
            const f64 phase = std::fmod(std::abs(seconds), sweep * 2.0) / sweep;
            return static_cast<f32>(phase <= 1.0 ? phase : 2.0 - phase);
        }

        /// <summary>
        /// The options of a passive display: never focused; hovered only when it shows a tooltip (a sparkline).
        /// </summary>
        [[nodiscard]] widget_options display_options(widget_kind kind, bool hoverable) noexcept {
            widget_options options = detail::options_of(kind, true);
            options.hoverable = hoverable;
            options.focusable = false;
            return options;
        }
    }

    math::vec2 measure(const progress_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        return math::vec2(std::max(0.0f, props.width), tokens.px(metric::ROW));
    }

    progress_parts arrange_progress(
      const progress_props &props,
      const rect &bounds,
      f64 seconds,
      const text_metrics &metrics,
      const token_set &tokens
    ) {
        progress_parts parts = {};
        parts.track = bounds;
        if (!props.label.empty()) {
            // The label keeps its width at the end; the track gives way first, never below nothing.
            const f32 text = metrics.measure(type_role::BODY, props.label).x;
            const f32 start = std::max(bounds.min.x, bounds.max.x - text);
            parts.label = rect{math::vec2(start, bounds.min.y), bounds.max};
            parts.track.max.x = std::max(bounds.min.x, start - tokens.px(metric::GAP_ROW));
        }
        const f32 width = parts.track.width();
        if (props.fraction.has_value()) {
            const f32 done = std::round(width * held_fraction(*props.fraction));
            parts.done = rect{parts.track.min, math::vec2(parts.track.min.x + done, parts.track.max.y)};
            return parts;
        }
        const f32 segment = std::round(width * PROGRESS_SEGMENT_SHARE);
        const f32 start = parts.track.min.x + std::round((width - segment) * sweep_share(seconds));
        parts.done = rect{math::vec2(start, parts.track.min.y), math::vec2(start + segment, parts.track.max.y)};
        return parts;
    }

    void progress(const progress_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        math::vec2 size = measure(props, kit.metrics(), tokens);
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        const widget_options options = display_options(widget_kind::PROGRESS, false);
        detail::with_scope("", bounds, size, options, [&](widget_scope &scope) {
            const bool disabled = scope.disabled();
            const colour_token track = disabled ? colour_token::CONTROL : colour_token::SUNKEN;
            const colour_token line = disabled ? colour_token::DISABLED_LINE : colour_token::CONTROL_LINE;
            const colour_token done = disabled ? colour_token::DISABLED_TEXT : colour_token::ACCENT;
            const colour_token text = disabled ? colour_token::DISABLED_TEXT : colour_token::MUTED;
            scope.describe(track, line, done, type_role::BODY);
            if (!scope.visible()) {
                kit.record().append_text(scope.record_index(), props.label);
                return;
            }
            const f64 now = ImGui::GetTime();
            const progress_parts parts = arrange_progress(props, scope.bounds(), now, kit.metrics(), tokens);
            const painter paint = scope.paint();
            const f32 radius = tokens.px(metric::RADIUS_FIELD);
            paint.fill(parts.track, track, radius);
            if (parts.done.width() > 0.0f) {
                paint.fill(parts.done, done, radius);
            }
            paint.stroke(parts.track, line, radius);
            if (!props.label.empty()) {
                paint.text_in(type_role::BODY, parts.label, text, props.label, text_align::RIGHT);
            }
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Sparkline

    namespace {
        /// <summary>
        /// A value as a share of the range from 'range.x' (0) to 'range.y' (1), held to 0 to 1; one that is not finite
        /// lies at the bottom.
        /// </summary>
        [[nodiscard]] f32 share_of(f32 value, const math::vec2 &range) noexcept {
            if (!std::isfinite(value)) {
                return 0.0f;
            }
            const f32 span = range.y - range.x;
            if (!(span > 0.0f) || !std::isfinite(span)) {
                return 0.5f;
            }
            return std::clamp((value - range.x) / span, 0.0f, 1.0f);
        }

        /// <summary>
        /// How many points a sparkline of 'count' values draws in 'area' with room for 'room': one per value, or one
        /// per whole pixel column (at least two) when the values outnumber the columns or the room.
        /// </summary>
        [[nodiscard]] usize point_count(usize count, const rect &area, usize room) noexcept {
            const f32 width = std::clamp(std::floor(area.width()), 0.0f, 1.0e6f);
            const usize columns = std::max<usize>(2, static_cast<usize>(width));
            return std::min({count, columns, room});
        }

        /// <summary>
        /// The samples point 'point' of 'points' covers among 'count' values: [first, end).
        /// </summary>
        [[nodiscard]] std::pair<usize, usize> samples_of(usize point, usize points, usize count) noexcept {
            if (points >= count) {
                return {point, point + 1};
            }
            const usize first = point * count / points;
            const usize end = std::max(first + 1, (point + 1) * count / points);
            return {first, end};
        }

        /// <summary>
        /// The sample among [first, end) a point shows: the largest finite one, so a spike is never lost (the first
        /// when none is finite).
        /// </summary>
        [[nodiscard]] usize shown_sample(std::span<const f32> values, usize first, usize end) noexcept {
            usize best = first;
            for (usize index = first; index < end; ++index) {
                const bool better = std::isfinite(values[index]) &&
                  (!std::isfinite(values[best]) || values[index] > values[best]);
                if (better) {
                    best = index;
                }
            }
            return best;
        }

        /// <summary>
        /// The x of point 'point' of 'points' across 'area': the first at its left, the last at its right, a single
        /// point in the middle.
        /// </summary>
        [[nodiscard]] f32 point_x(usize point, usize points, const rect &area) noexcept {
            if (points <= 1) {
                return area.min.x + area.width() * 0.5f;
            }
            return area.min.x + area.width() * static_cast<f32>(point) / static_cast<f32>(points - 1);
        }

        /// <summary>
        /// The point nearest 'x' of 'points' placed across 'area' by point_x().
        /// </summary>
        [[nodiscard]] usize point_at(f32 x, usize points, const rect &area) noexcept {
            if (points <= 1 || !(area.width() > 0.0f)) {
                return 0;
            }
            const f32 share = std::clamp((x - area.min.x) / area.width(), 0.0f, 1.0f);
            const usize point = static_cast<usize>(std::lround(share * static_cast<f32>(points - 1)));
            return std::min(point, points - 1);
        }

        /// <summary>
        /// A sparkline's plot area: its box less PAD_FIELD on every side (never inverted).
        /// </summary>
        [[nodiscard]] rect plot_area(const rect &box, const token_set &tokens) noexcept {
            const f32 padding = tokens.px(metric::PAD_FIELD);
            const math::vec2 min = box.min + math::vec2(padding, padding);
            const math::vec2 max(std::max(min.x, box.max.x - padding), std::max(min.y, box.max.y - padding));
            return rect{min, max};
        }

        /// <summary>
        /// The longest tooltip a sparkline writes, in bytes: a value ("-3.402823e+38") and the unit after it; a longer
        /// unit is left out.
        /// </summary>
        constexpr usize SPARKLINE_TOOLTIP_SIZE = 96;

        /// <summary>
        /// A sample's value with 'decimals' digits (its shortest text when it is not finite) and the unit after a
        /// space, written into 'buffer'.
        /// </summary>
        [[nodiscard]] std::string_view value_text(
          f32 value,
          i32 decimals,
          std::string_view unit,
          std::array<char, SPARKLINE_TOOLTIP_SIZE> &buffer
        ) noexcept {
            char *const begin = buffer.data();
            char *const end = buffer.data() + buffer.size();
            const std::to_chars_result written = std::isfinite(value)
              ? std::to_chars(begin, end, value, std::chars_format::fixed, std::clamp(decimals, 0, 6))
              : std::to_chars(begin, end, value);
            usize length = written.ec == std::errc() ? static_cast<usize>(written.ptr - begin) : 0;
            if (!unit.empty() && length + 1 + unit.size() <= buffer.size()) {
                buffer[length] = ' ';
                std::copy(unit.begin(), unit.end(), buffer.begin() + static_cast<std::ptrdiff_t>(length + 1));
                length += 1 + unit.size();
            }
            return std::string_view(begin, length);
        }
    }

    math::vec2 measure(const sparkline_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        const bool sized = props.height > 0.0f && std::isfinite(props.height);
        const f32 height = sized ? props.height : std::round(SPARKLINE_HEIGHT * tokens.scale);
        return math::vec2(std::max(0.0f, props.width), height);
    }

    math::vec2 sparkline_range(const sparkline_props &props) noexcept {
        f32 bottom = props.minimum;
        f32 top = props.maximum;
        const bool given = std::isfinite(bottom) && std::isfinite(top) && top > bottom;
        if (!given) {
            bottom = std::numeric_limits<f32>::infinity();
            top = -std::numeric_limits<f32>::infinity();
            for (const f32 value : props.values) {
                if (std::isfinite(value)) {
                    bottom = std::min(bottom, value);
                    top = std::max(top, value);
                }
            }
            if (!(bottom <= top)) {
                bottom = 0.0f;
                top = 0.0f;
            }
        }
        if (!(top > bottom)) {
            // One unit centred on the line, so a flat line lies in the middle.
            return math::vec2(bottom - 0.5f, bottom + 0.5f);
        }
        return math::vec2(bottom, top);
    }

    usize sparkline_points(const sparkline_props &props, const rect &area, std::span<math::vec2> points) noexcept {
        const usize count = props.values.size();
        if (count == 0 || points.empty() || area.empty()) {
            return 0;
        }
        const math::vec2 range = sparkline_range(props);
        const usize shown = point_count(count, area, points.size());
        for (usize point = 0; point < shown; ++point) {
            const auto [first, end] = samples_of(point, shown, count);
            const f32 share = share_of(props.values[shown_sample(props.values, first, end)], range);
            points[point] = math::vec2(point_x(point, shown, area), area.max.y - share * area.height());
        }
        return shown;
    }

    std::optional<usize> sparkline_sample_at(const sparkline_props &props, const rect &area, f32 x) noexcept {
        const usize count = props.values.size();
        if (count == 0 || area.empty() || !std::isfinite(x) || x < area.min.x || x > area.max.x) {
            return std::nullopt;
        }
        const usize shown = point_count(count, area, MAX_SPARKLINE_POINTS);
        const auto [first, end] = samples_of(point_at(x, shown, area), shown, count);
        return shown_sample(props.values, first, end);
    }

    void sparkline(std::string_view key, const sparkline_props &props, const std::optional<rect> &bounds) {
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        math::vec2 size = measure(props, kit.metrics(), tokens);
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        const widget_options options = display_options(widget_kind::SPARKLINE, true);
        detail::with_scope(key, bounds, size, options, [&](widget_scope &scope) {
            const bool disabled = scope.disabled();
            const colour_token line = disabled ? colour_token::DISABLED_LINE : colour_token::CONTROL_LINE;
            const colour_token ink = disabled ? colour_token::DISABLED_TEXT : props.colour;
            const colour_token text = disabled ? colour_token::DISABLED_TEXT : colour_token::MUTED;
            scope.describe(colour_token::SUNKEN, line, ink, type_role::CAPTION);
            if (!scope.visible()) {
                kit.record().append_text(scope.record_index(), props.label);
                return;
            }
            const painter paint = scope.paint();
            const rect &box = scope.bounds();
            const f32 radius = tokens.px(metric::RADIUS_FIELD);
            paint.fill(box, colour_token::SUNKEN, radius);
            const rect area = plot_area(box, tokens);
            if (!props.label.empty()) {
                const f32 height = kit.metrics().measure(type_role::CAPTION, props.label).y;
                const rect labelArea{area.min, math::vec2(area.max.x, area.min.y + height)};
                paint.text_in(type_role::CAPTION, labelArea, text, props.label);
            }
            // The points on the stack: one per value or per pixel column, at most MAX_SPARKLINE_POINTS.
            std::array<math::vec2, MAX_SPARKLINE_POINTS> points = {};
            const usize count = sparkline_points(props, area, points);
            const f32 thickness = std::max(tokens.px(metric::LINE_WIDTH), std::round(1.5f * tokens.scale));
            {
                const clip_scope clip(paint, box);
                paint.polyline(std::span<const math::vec2>(points.data(), count), ink, thickness);
            }
            paint.stroke(box, line, radius);

            // The sample under the pointer: a dot on the line and its value in a tooltip.
            const std::optional<math::vec2> pointer = mouse_position();
            if (!scope.hovered() || !pointer.has_value() || count == 0) {
                return;
            }
            const std::optional<usize> sample = sparkline_sample_at(props, area, pointer->x);
            if (!sample.has_value()) {
                return;
            }
            const f32 value = props.values[*sample];
            const f32 share = share_of(value, sparkline_range(props));
            const f32 x = point_x(point_at(pointer->x, count, area), count, area);
            paint.dot(math::vec2(x, area.max.y - share * area.height()), tokens.px(metric::DOT), ink);
            std::array<char, SPARKLINE_TOOLTIP_SIZE> buffer = {};
            show_tooltip(value_text(value, props.decimals, props.unit, buffer));
        });
    }
}
