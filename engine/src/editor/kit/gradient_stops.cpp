#include "conjure/editor/kit/colour_picker.h"

#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/widget_look.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

// The gradient stop editor (colour_picker.h, docs/design/04b_editor_widget_kit.md 3.16.4): the Theme editor's chrome
// gradients as a bar with a handle per stop and the selected stop's colour, position and remove button.

namespace conjure::editor::kit {

    namespace {
        constexpr std::string_view BAR_KEY = "bar";
        constexpr std::string_view COLOUR_KEY = "colour";
        constexpr std::string_view POSITION_KEY = "position";
        constexpr std::string_view REMOVE_KEY = "remove";

        // The editor's state in its window's storage, under its key: the selected stop, a handle held (its index, the
        // stop its drag moves once it passed ImGui's drag threshold, or NO_STOP until then, that stop's position as
        // the drag began, the pointer's offset from the stop's place at the press, whether it moved yet), and a handle
        // the keyboard goes to in the next frame (a stop Insert added).
        constexpr std::string_view SELECTED_STATE = "selected";
        constexpr std::string_view GRADIENT_STOPS_DRAG_STATE = "drag";
        constexpr std::string_view DRAG_HELD_STATE = "drag.held";
        constexpr std::string_view DRAG_INDEX_STATE = "drag.index";
        constexpr std::string_view GRADIENT_STOPS_DRAG_START_STATE = "drag.start";
        constexpr std::string_view DRAG_GRAB_STATE = "drag.grab";
        constexpr std::string_view DRAG_MOVED_STATE = "drag.moved";
        constexpr std::string_view FOCUS_STATE = "focus";

        // No stop: a drag that has not passed the threshold yet, or no handle to give the keyboard to.
        constexpr f32 NO_STOP = -1.0f;

        // The position field's digits and drag speed (a share of the bar per pixel).
        constexpr i32 POSITION_DECIMALS = 2;
        constexpr f64 POSITION_SPEED = 0.005;

        [[nodiscard]] f32 gradient_stops_px(f32 base, const token_set &tokens) noexcept {
            return std::round(base * tokens.scale);
        }

        [[nodiscard]] f32 gradient_stops_unit(f32 value) noexcept {
            return std::isnan(value) ? 0.0f : std::clamp(value, 0.0f, 1.0f);
        }

        /// <summary>
        /// An index kept in the window's storage as a float (stored_f32), or nullopt for NO_STOP and anything negative.
        /// </summary>
        [[nodiscard]] std::optional<usize> stored_index(std::string_view key) {
            const f32 stored = stored_f32(key, NO_STOP);
            if (!(stored >= 0.0f)) {
                return std::nullopt;
            }
            return static_cast<usize>(stored);
        }

        /// <summary>
        /// The x of a position (0 to 1) along the bar.
        /// </summary>
        [[nodiscard]] f32 x_of(const rect &bar, f32 position) noexcept {
            return bar.min.x + bar.width() * gradient_stops_unit(position);
        }

        /// <summary>
        /// The range a stop may move in: between its neighbours' positions (0 and 1 at the ends).
        /// </summary>
        [[nodiscard]] math::vec2 range_of(std::span<const theme_gradient_stop> stops, usize index) noexcept {
            const f32 low = index > 0 ? stops[index - 1].position : 0.0f;
            const f32 high = index + 1 < stops.size() ? stops[index + 1].position : 1.0f;
            return math::vec2(gradient_stops_unit(low), std::max(gradient_stops_unit(low), gradient_stops_unit(high)));
        }

        /// <summary>
        /// The stop a drag of the handle 'held' moves: stops at one place (a sharp edge) share one handle, so the drag
        /// takes the last of them when it heads right and the first when it heads left, the one free to move that way.
        /// </summary>
        [[nodiscard]] usize stop_dragged(std::span<const theme_gradient_stop> stops, usize held, f32 heading) noexcept {
            usize first = held;
            usize last = held;
            while (first > 0 && stops[first - 1].position == stops[held].position) {
                --first;
            }
            while (last + 1 < stops.size() && stops[last + 1].position == stops[held].position) {
                ++last;
            }
            if (heading > 0.0f) {
                return last;
            }
            return heading < 0.0f ? first : held;
        }

        /// <summary>
        /// Where a stop goes that is added from the keyboard at the stop 'index': halfway to its next neighbour, or to
        /// its previous one for the last stop (a lone stop goes halfway to the far end).
        /// </summary>
        [[nodiscard]] f32 inserted_position(std::span<const theme_gradient_stop> stops, usize index) noexcept {
            const f32 at = gradient_stops_unit(stops[index].position);
            if (index + 1 < stops.size()) {
                return (at + gradient_stops_unit(stops[index + 1].position)) * 0.5f;
            }
            if (index > 0) {
                return (gradient_stops_unit(stops[index - 1].position) + at) * 0.5f;
            }
            return at < 0.5f ? (at + 1.0f) * 0.5f : at * 0.5f;
        }

        /// <summary>
        /// Paints the gradient across the bar: the checkerboard under it, each stretch between two stops mixed between
        /// their colours, the end colours held before the first stop and after the last, and its 'edge' (controlLine,
        /// or the error colour while a problem marks the stops).
        /// </summary>
        void paint_bar(
          const painter &paint,
          const rect &bar,
          std::span<const theme_gradient_stop> stops,
          colour_token edge
        ) {
            paint_checkerboard(paint, bar);
            if (!stops.empty()) {
                const f32 first = x_of(bar, stops.front().position);
                const f32 last = x_of(bar, stops.back().position);
                const theme_colour &head = stops.front().colour;
                const theme_colour &tail = stops.back().colour;
                paint.fill_gradient(rect{bar.min, math::vec2(first, bar.max.y)}, head, head, head, head);
                for (usize index = 0; index + 1 < stops.size(); ++index) {
                    const theme_colour &from = stops[index].colour;
                    const theme_colour &to = stops[index + 1].colour;
                    const rect stretch{
                      math::vec2(x_of(bar, stops[index].position), bar.min.y),
                      math::vec2(x_of(bar, stops[index + 1].position), bar.max.y),
                    };
                    paint.fill_gradient(stretch, from, to, to, from);
                }
                paint.fill_gradient(rect{math::vec2(last, bar.min.y), bar.max}, tail, tail, tail, tail);
            }
            paint.stroke(bar, edge);
        }

        /// <summary>
        /// A handle's options: interactive and focusable (Left, Right and Delete act on it), pressed when the button
        /// goes down so it selects at once and drags from there.
        /// </summary>
        [[nodiscard]] widget_options handle_options() noexcept {
            widget_options options = detail::options_of(widget_kind::GRADIENT_STOP);
            options.pressOnClick = true;
            return options;
        }

        /// <summary>
        /// True when the navigation focus is on the item 'id' and no item holds the keyboard (a field being edited).
        /// </summary>
        [[nodiscard]] bool keyboard_on(u32 id) {
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            return id != 0 && context.NavId == id && context.ActiveId == 0;
        }

        /// <summary>
        /// Which way Left (-1) or Right (+1) moves the handle the keyboard is on, 0 for neither: the arrow is the
        /// handle's, so the move it asked of ImGui's navigation is cancelled (as a section header's Left and Right).
        /// </summary>
        [[nodiscard]] i32 nudge_direction(u32 id) {
            ImGuiContext &context = *ImGui::GetCurrentContext();
            if (!keyboard_on(id)) {
                return 0;
            }
            if (context.NavMoveDir != ImGuiDir_Left && context.NavMoveDir != ImGuiDir_Right) {
                return 0;
            }
            const i32 direction = context.NavMoveDir == ImGuiDir_Left ? -1 : 1;
            ImGui::NavClearPreferredPosForAxis(ImGuiAxis_X);
            ImGui::NavMoveRequestCancel();
            return direction;
        }

        /// <summary>
        /// What a handle paints: where, its stop's colour, its edge, its state (for the focus ring) and whether its
        /// stop is the selected one.
        /// </summary>
        struct handle_look {
            rect area = {};
            theme_colour colour = {};
            colour_token line = colour_token::CLEAR;
            item_state_flags state = item_state_flags::NONE;
            bool chosen = false;
        };

        /// <summary>
        /// Paints a handle: its stop's colour over the checkerboard (both rounded as the handle is), its edge and the
        /// focus ring. The selected stop's edge is a LINE_WIDTH of panel inside the handle with an OVERLINE of its line
        /// outside it, so the mark shows whatever the stop's colour (the accent itself included, the v11 images: High
        /// contrast's yellow stop with no mark on it) and the stop keeps as much of its colour as any handle: drawn
        /// inside, the mark left it 4 x 4 px of its 10 x 10 at 100 %. The mark reaches a line's width into the bar's
        /// edge above the handles' row.
        /// </summary>
        void paint_handle(const painter &paint, const handle_look &look, const token_set &tokens) {
            const f32 radius = tokens.px(metric::RADIUS_CHECKBOX);
            if (look.colour.a < 255) {
                paint_checkerboard(paint, look.area, radius);
            }
            paint.fill_colour(look.area, look.colour, radius);
            if (look.chosen) {
                const f32 edge = tokens.px(metric::OVERLINE);
                paint.stroke(look.area, colour_token::PANEL, radius, tokens.px(metric::LINE_WIDTH));
                paint.stroke(look.area.inset(-edge), look.line, radius + edge, edge);
            } else {
                paint.stroke(look.area, look.line, radius, tokens.px(metric::LINE_WIDTH));
            }
            detail::focus_ring(paint, look.state, look.area, radius);
        }

        /// <summary>
        /// A handle's edge that is not the selected stop's: muted at rest, which reads on the panel around it in every
        /// theme whatever the stop's colour (controlLine was 1.45 to 1.66:1 there, so a dark stop's handle vanished),
        /// text under the pointer, the accent held, the disabled edge while disabled.
        /// </summary>
        [[nodiscard]] colour_token handle_line(item_state_flags look, bool disabled) noexcept {
            if (disabled) {
                return colour_token::DISABLED_LINE;
            }
            if (has_flag(look, item_state_flags::HELD)) {
                return colour_token::ACCENT;
            }
            if (has_flag(look, item_state_flags::HOVERED)) {
                return colour_token::BODY_TEXT;
            }
            return colour_token::MUTED;
        }

        /// <summary>
        /// One edit made and ended in the frame it happens (an add, a remove, a nudge).
        /// </summary>
        [[nodiscard]] edit_result one_edit() noexcept {
            edit_result result = {};
            result.started = true;
            result.changed = true;
            result.committed = true;
            return result;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Pure layout

    gradient_stops_parts arrange_gradient_stops(const rect &bounds, const token_set &tokens) noexcept {
        gradient_stops_parts parts = {};
        const f32 row = tokens.px(metric::CONTROL_TINY);
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const f32 gap = tokens.px(metric::GAP_ROW);
        const f32 handle = gradient_stops_px(GRADIENT_HANDLE_HEIGHT, tokens);
        const f32 width = std::max(0.0f, bounds.width());
        // The handles centre on the bar's ends too: the bar is inset half a handle on each side.
        const f32 inset = std::min(std::round(gradient_stops_px(GRADIENT_HANDLE_WIDTH, tokens) * 0.5f), width * 0.5f);
        f32 y = bounds.min.y;
        parts.bar = rect{math::vec2(bounds.min.x + inset, y), math::vec2(bounds.min.x + width - inset, y + row)};
        y += row + line;
        parts.handles = rect{math::vec2(bounds.min.x, y), math::vec2(bounds.min.x + width, y + handle)};
        y += handle + gap;
        const f32 remove = tokens.px(metric::HEADER_ACTION);
        const f32 position = gradient_stops_px(COLOUR_CHANNEL_WIDTH, tokens);
        const f32 right = bounds.min.x + width;
        parts.remove = rect{math::vec2(std::max(bounds.min.x, right - remove), y), math::vec2(right, y + row)};
        const f32 positionEnd = std::max(bounds.min.x, parts.remove.min.x - gap);
        parts.position = rect{
          math::vec2(std::max(bounds.min.x, positionEnd - position), y),
          math::vec2(positionEnd, y + row),
        };
        const f32 colourEnd = std::max(bounds.min.x, parts.position.min.x - gap);
        parts.colour = rect{math::vec2(bounds.min.x, y), math::vec2(colourEnd, y + row)};
        y += row;
        parts.size = math::vec2(width, y - bounds.min.y);
        return parts;
    }

    rect gradient_handle(const rect &bar, const rect &handles, f32 position, const token_set &tokens) noexcept {
        const f32 width = gradient_stops_px(GRADIENT_HANDLE_WIDTH, tokens);
        const f32 centre = x_of(bar, position);
        const f32 left = std::round(centre - width * 0.5f);
        return rect{math::vec2(left, handles.min.y), math::vec2(left + width, handles.max.y)};
    }

    theme_colour gradient_colour(std::span<const theme_gradient_stop> stops, f32 position) noexcept {
        if (stops.empty()) {
            return theme_colour{0, 0, 0, 0};
        }
        const f32 at = gradient_stops_unit(position);
        if (at <= stops.front().position) {
            return stops.front().colour;
        }
        if (at >= stops.back().position) {
            return stops.back().colour;
        }
        for (usize index = 0; index + 1 < stops.size(); ++index) {
            const theme_gradient_stop &from = stops[index];
            const theme_gradient_stop &to = stops[index + 1];
            if (at >= from.position && at <= to.position) {
                const f32 span = to.position - from.position;
                const f32 share = span > 0.0f ? (at - from.position) / span : 0.0f;
                return mix_theme_colours(from.colour, to.colour, share);
            }
        }
        return stops.back().colour;
    }

    math::vec2 measure(const gradient_stops_props &props, const text_metrics &metrics, const token_set &tokens) {
        (void) metrics;
        const rect bounds = rect::at(math::vec2(0.0f, 0.0f), math::vec2(std::max(0.0f, props.width), 0.0f));
        return arrange_gradient_stops(bounds, tokens).size;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The editor

    edit_result gradient_stops(
      std::string_view key,
      std::vector<theme_gradient_stop> &stops,
      const gradient_stops_props &props,
      const std::optional<rect> &bounds
    ) {
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        math::vec2 size = measure(props, kit.metrics(), tokens);
        if (props.width <= 0.0f && !bounds.has_value() && kit.host() == nullptr) {
            size = detail::fill_size(size, 0.0f);
        }
        edit_result result = {};
        const widget_options frameOptions = detail::frame_options(widget_kind::GRADIENT);
        detail::with_scope(key, bounds, size, frameOptions, [&](widget_scope &frame) {
            const layout_guard layout;
            frame.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::CLEAR, type_role::BODY);
            const gradient_stops_parts parts = arrange_gradient_stops(frame.bounds(), tokens);
            const id_scope ids(key);
            const painter paint = frame.paint();
            const bool disabled = frame.disabled();
            const usize count = stops.size();
            usize selected = static_cast<usize>(std::max(0.0f, stored_f32(SELECTED_STATE, 0.0f)));
            if (count > 0) {
                selected = std::min(selected, count - 1);
            }

            // The bar: a press away from the handles adds a stop there, in the gradient's colour at that place.
            std::optional<f32> added = std::nullopt;
            bool addedByKeyboard = false;
            {
                widget_options options = {};
                options.kind = widget_kind::COLOUR_SLIDER;
                options.focusable = false;
                options.pressOnClick = true;
                widget_scope bar(BAR_KEY, parts.bar, options);
                // The hand while a click adds a stop (#331), the forbidden sign while disabled.
                detail::pointer_cursor(bar, count < props.maxStops);
                kit.record().append_text(bar.record_index(), "Gradient");
                const bool invalid = has_flag(props.marks, field_mark_flags::INVALID);
                const colour_token edge = invalid ? colour_token::ERR : colour_token::CONTROL_LINE;
                bar.describe(colour_token::CLEAR, edge, colour_token::CLEAR, type_role::BODY);
                if (bar.pressed() && !bar.disabled() && count < props.maxStops) {
                    const f32 share = (ImGui::GetIO().MousePos.x - parts.bar.min.x) / std::max(1.0f, parts.bar.width());
                    added = gradient_stops_unit(share);
                }
                if (frame.visible()) {
                    paint_bar(paint, parts.bar, stops, edge);
                }
                if (count < props.maxStops) {
                    (void) tooltip("Click to add a stop here");
                }
            }

            // The handles: a press selects, a drag past ImGui's threshold moves between the neighbours, from where the
            // stop was by as far as the pointer went (a press off the stop's centre never moves it); the keyboard
            // nudges, removes and adds. The drag's state is the editor's (read and written here, outside the handles'
            // own id scopes).
            std::optional<usize> removed = std::nullopt;
            const bool dragging = stored_bool(GRADIENT_STOPS_DRAG_STATE, false);
            const std::optional<usize> heldBefore = stored_index(DRAG_HELD_STATE);
            std::optional<usize> dragIndex = stored_index(DRAG_INDEX_STATE);
            bool moved = stored_bool(DRAG_MOVED_STATE, false);
            f32 dragStart = stored_f32(GRADIENT_STOPS_DRAG_START_STATE, 0.0f);
            f32 grab = stored_f32(DRAG_GRAB_STATE, 0.0f);
            const std::optional<usize> focus = stored_index(FOCUS_STATE);
            store_f32(FOCUS_STATE, NO_STOP);
            std::optional<usize> held = std::nullopt;
            const f32 pointer = ImGui::GetIO().MousePos.x;
            // The selected handle is painted after the others, over a neighbour at its place, so its accent edge always
            // shows (a press on stops at one place selects the one it lands on, which then comes on top).
            std::optional<handle_look> onTop = std::nullopt;
            for (usize index = 0; index < count; ++index) {
                theme_gradient_stop &stop = stops[index];
                const rect area = gradient_handle(parts.bar, parts.handles, stop.position, tokens);
                const id_scope handleIds(static_cast<u64>(index));
                widget_scope handle("handle", area, handle_options());
                // A handle drags sideways: the horizontal resize under the pointer and through its drag, as a number
                // field's (#331); the forbidden sign while disabled.
                if (!handle.disabled() && (handle.hovered() || handle.held()) &&
                  ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                } else {
                    detail::pointer_cursor(handle, false);
                }
                if (focus.has_value() && *focus == index && !handle.disabled()) {
                    // A stop Insert added in the last frame: the keyboard goes on with its handle.
                    ImGui::SetFocusID(handle.id(), ImGui::GetCurrentWindow());
                }
                if (handle.pressed() && !handle.disabled()) {
                    selected = index;
                }
                const math::vec2 range = range_of(stops, index);
                if (handle.held() && !handle.disabled()) {
                    held = index;
                    if (!dragging || heldBefore != index) {
                        // A new hold: nothing moves until it drags, and the pointer's offset from the stop's place is
                        // kept, so the stop follows the pointer from where it was.
                        dragIndex = std::nullopt;
                        moved = false;
                        dragStart = stop.position;
                        grab = pointer - x_of(parts.bar, stop.position);
                    }
                } else if (!handle.disabled()) {
                    const f32 step = GRADIENT_NUDGE * (ImGui::GetIO().KeyShift ? 10.0f : 1.0f);
                    const i32 direction = nudge_direction(handle.id());
                    const f32 nudged = std::clamp(stop.position + step * static_cast<f32>(direction), range.x, range.y);
                    if (direction != 0 && nudged != stop.position) {
                        stop.position = nudged;
                        selected = index;
                        detail::join_results(result, one_edit());
                        // A held arrow is one drag: only its first press, or one of a gamepad, begins another.
                        const ImGuiKey arrow = direction < 0 ? ImGuiKey_LeftArrow : ImGuiKey_RightArrow;
                        kit.edits().report_drag(!ImGui::IsKeyDown(arrow) || ImGui::IsKeyPressed(arrow, false));
                    }
                    if (keyboard_on(handle.id())) {
                        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && count > props.minStops) {
                            removed = index;
                        }
                        if (ImGui::IsKeyPressed(ImGuiKey_Insert, false) && count < props.maxStops) {
                            added = inserted_position(stops, index);
                            addedByKeyboard = true;
                        }
                    }
                }
                // Paint: the stop's colour over the checkerboard, its edge (handle_line), the selected one's edge the
                // accent and OVERLINE thick inside a line of panel.
                kit.record().append_text(handle.record_index(), "Stop");
                handle_look look = {};
                look.area = area;
                look.colour = stop.colour;
                look.chosen = index == selected;
                look.state = handle.look();
                look.line = handle_line(handle.look(), disabled);
                if (look.chosen && !disabled) {
                    look.line = colour_token::ACCENT;
                }
                handle.describe(colour_token::CLEAR, look.line, colour_token::CLEAR, type_role::BODY);
                if (!handle.visible()) {
                    continue;
                }
                if (!look.chosen) {
                    paint_handle(paint, look, tokens);
                    continue;
                }
                if (onTop.has_value()) {
                    // A press on a later handle chose it in this frame: the one chosen before goes under it.
                    paint_handle(paint, *onTop, tokens);
                }
                onTop = look;
            }
            if (onTop.has_value()) {
                paint_handle(paint, *onTop, tokens);
            }

            // The held handle's drag, once the mouse holding it has passed ImGui's drag threshold (the keyboard's Space
            // or Enter holds a handle too, without the mouse: it only selects).
            const bool byMouse = ImGui::GetCurrentContext()->ActiveIdSource == ImGuiInputSource_Mouse;
            if (held.has_value() && byMouse && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
                if (!dragIndex.has_value()) {
                    const f32 heading = pointer - ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left].x;
                    dragIndex = stop_dragged(stops, *held, heading);
                    dragStart = stops[*dragIndex].position;
                }
                theme_gradient_stop &stop = stops[*dragIndex];
                const math::vec2 range = range_of(stops, *dragIndex);
                const f32 along =
                  gradient_stops_unit((pointer - grab - parts.bar.min.x) / std::max(1.0f, parts.bar.width()));
                const f32 position = std::clamp(along, range.x, range.y);
                selected = *dragIndex;
                if (position != stop.position) {
                    stop.position = position;
                    result.changed = true;
                    result.started = result.started || !moved;
                    kit.edits().report_drag(!moved);
                    moved = true;
                }
            }
            if (held.has_value()) {
                store_bool(GRADIENT_STOPS_DRAG_STATE, true);
                store_f32(DRAG_HELD_STATE, static_cast<f32>(*held));
                store_f32(DRAG_INDEX_STATE, dragIndex.has_value() ? static_cast<f32>(*dragIndex) : NO_STOP);
                store_f32(GRADIENT_STOPS_DRAG_START_STATE, dragStart);
                store_f32(DRAG_GRAB_STATE, grab);
                store_bool(DRAG_MOVED_STATE, moved);
            } else if (dragging) {
                // The drag ended: released, or Escape let go of the handle and puts its position back.
                store_bool(GRADIENT_STOPS_DRAG_STATE, false);
                store_bool(DRAG_MOVED_STATE, false);
                store_f32(DRAG_HELD_STATE, NO_STOP);
                store_f32(DRAG_INDEX_STATE, NO_STOP);
                if (moved && dragIndex.has_value() && *dragIndex < stops.size()) {
                    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                        stops[*dragIndex].position = dragStart;
                        kit.edits().report_drag(false);
                        result.changed = true;
                        result.cancelled = true;
                    } else {
                        result.committed = stops[*dragIndex].position != dragStart;
                        result.cancelled = !result.committed;
                    }
                }
            }

            // The selected stop's colour, position and remove button.
            if (selected < stops.size()) {
                theme_gradient_stop &stop = stops[selected];
                colour_swatch_props colour = {};
                colour.alpha = props.alpha;
                colour.marks = props.marks;
                detail::join_results(result, colour_swatch(COLOUR_KEY, stop.colour, colour, parts.colour));
                const math::vec2 range = range_of(stops, selected);
                number_field_props position = {};
                position.speed = POSITION_SPEED;
                position.minimum = static_cast<f64>(range.x);
                position.maximum = static_cast<f64>(range.y);
                position.decimals = POSITION_DECIMALS;
                position.marks = props.marks;
                detail::join_results(result, number_field(POSITION_KEY, stop.position, position, parts.position));
                (void) tooltip("Position along the gradient, 0 to 1");
                {
                    const disabled_scope atLeast(stops.size() <= props.minStops);
                    icon_button_props remove = {};
                    remove.icon = "action.remove";
                    remove.label = "Remove the stop";
                    remove.size = icon_button_size::HEADER;
                    remove.iconSize = metric::ICON_SMALL;
                    if (icon_button(REMOVE_KEY, remove, parts.remove) && stops.size() > props.minStops) {
                        removed = selected;
                    }
                    (void) tooltip(remove.label);
                }
            }

            // The structural edits last, once nothing points into the stops any more.
            if (removed.has_value() && *removed < stops.size() && stops.size() > props.minStops) {
                stops.erase(stops.begin() + static_cast<std::ptrdiff_t>(*removed));
                selected = std::min(*removed, stops.size() - 1);
                detail::join_results(result, one_edit());
            } else if (added.has_value() && stops.size() < props.maxStops) {
                theme_gradient_stop stop = {};
                stop.position = *added;
                stop.colour = gradient_colour(stops, *added);
                // In order: after every stop at or before its place.
                const auto before = [](f32 position, const theme_gradient_stop &other) {
                    return position < other.position;
                };
                auto place = std::upper_bound(stops.begin(), stops.end(), stop.position, before);
                selected = static_cast<usize>(place - stops.begin());
                stops.insert(place, stop);
                detail::join_results(result, one_edit());
                if (addedByKeyboard) {
                    store_f32(FOCUS_STATE, static_cast<f32>(selected));
                }
            }
            store_f32(SELECTED_STATE, static_cast<f32>(selected));
        });
        return result;
    }
}
