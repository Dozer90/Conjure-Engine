#include "conjure/editor/kit/views.h"

#include "editor/kit/view_frame.h"
#include "editor/kit/widget_look.h"

#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"

#include "conjure/core/assert.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>

// The table view (views.h, docs/design/04b_editor_widget_kit.md 3.16.5): a header of kit-drawn cells that sort and
// resize, over virtualised rows with line rules.

namespace conjure::editor::kit {

    namespace {
        constexpr std::string_view TABLE_VIEW_ROW_KEY = "row";
        constexpr std::string_view HEADER_KEY = "header";
        constexpr std::string_view RESIZE_KEY = "resize";
        constexpr std::string_view ROWS_RESIZE_KEY = "resize.rows";
        constexpr std::string_view HINT_KEY = "hint";
        constexpr std::string_view TABLE_VIEW_CHEVRON_ICON = "chevron.down";

        // The table's state in the window it is drawn in, under the view's id: the order, whether the last frame's
        // header changed it, each column's dragged width (pixels at 100 %), the width a drag started from and the
        // most that drag can widen it to, and whether the pointer has moved since the grip held was pressed.
        constexpr std::string_view SORT_COLUMN_STATE = "sort.column";
        constexpr std::string_view SORT_DIRECTION_STATE = "sort.direction";
        constexpr std::string_view SORT_CHANGED_STATE = "sort.changed";
        constexpr std::string_view WIDTH_STATE = "width";
        constexpr std::string_view TABLE_VIEW_CURSOR_STATE = "cursor";
        constexpr std::string_view TABLE_VIEW_CURSOR_ID_STATE = "cursor.id";
        constexpr std::string_view TABLE_VIEW_CURSOR_LOST_STATE = "cursor.lost";
        constexpr std::string_view KEY_MOVE_STATE = "key.move";
        constexpr std::string_view TABLE_VIEW_DRAG_STATE = "drag";
        constexpr std::string_view DRAG_MOST_STATE = "drag.most";
        constexpr std::string_view TABLE_VIEW_DRAG_MOVED_STATE = "drag.moved";

        // The column an order names before the header was ever clicked (no state yet).
        constexpr int NEVER_SORTED = -2;

        // The start width a grip's drag takes after a double click gave the column its track back: no drag until the
        // button comes up, so the frames the second press stays down cannot write the first click's width again.
        constexpr f32 DRAG_RESET = -1.0f;

        // A text is cut when it is wider than its room by more than this (painter::text_in's own tolerance).
        constexpr f32 TABLE_VIEW_CUT_TOLERANCE = 1.0f / 16.0f;

        // A dragged column shown narrower than its dragged width by more than this was narrowed by the layout (a panel
        // narrowed after the drag); less is the arithmetic of placing the row.
        constexpr f32 TABLE_VIEW_NARROWED_TOLERANCE = 1.0f / 16.0f;

        [[nodiscard]] ImGuiID state_key(u32 view, std::string_view name) {
            return ImHashStr(name.data(), name.size(), view);
        }

        [[nodiscard]] ImGuiID state_key(u32 view, std::string_view name, usize column) {
            const u64 value = static_cast<u64>(column);
            return ImHashData(&value, sizeof(value), state_key(view, name));
        }

        // A column's width as the width store keeps it (#352): by its header, unless the header is empty or repeated,
        // so two columns never share a key.
        [[nodiscard]] detail::kept_width kept_column(u32 view, const table_view_props &props, usize index) {
            const table_column &column = props.columns[index];
            const bool keyed = column.resizable && !column.header.empty() &&
              std::ranges::count(props.columns, column.header, &table_column::header) == 1;
            return {state_key(view, WIDTH_STATE, index), props.persistScope, keyed ? column.header : ""};
        }

        /// <summary>
        /// chevron.down turned a half turn about its square's centre: an ascending order's chevron.
        /// </summary>
        void paint_chevron_up(const painter &paint, const math::vec2 &corner, f32 size, colour_token colour) {
            ImDrawList *list = paint.draw_list();
            if (list == nullptr) {
                return;
            }
            const int first = list->VtxBuffer.Size;
            paint.icon(TABLE_VIEW_CHEVRON_ICON, corner, size, colour);
            const f32 centreX = std::round(corner.x) + size * 0.5f;
            const f32 centreY = std::round(corner.y) + size * 0.5f;
            for (int index = first; index < list->VtxBuffer.Size; ++index) {
                ImDrawVert &vertex = list->VtxBuffer[index];
                vertex.pos = ImVec2(centreX * 2.0f - vertex.pos.x, centreY * 2.0f - vertex.pos.y);
            }
        }

        /// <summary>
        /// As a drag of column 'pressed''s grip first moves: each other column that 'placed' shows narrower than its
        /// dragged width (in 'state', under table 'view'), or than its track where nobody dragged it (#538, a column
        /// with a least), takes the width shown as its dragged width, so the row fits as it is shown and the pressed
        /// column alone changes as the pointer moves (#327). Columns shown at their full width are left as they are.
        /// </summary>
        void keep_shown_widths(
          ImGuiStorage &state,
          u32 view,
          std::span<const table_column> columns,
          const row_arrangement &placed,
          usize pressed,
          const token_set &tokens
        ) {
            const f32 scale = std::max(tokens.scale, MIN_KIT_SCALE);
            for (usize index = 0; index < columns.size() && index < placed.count; ++index) {
                const ImGuiID key = state_key(view, WIDTH_STATE, index);
                const f32 dragged = state.GetFloat(key, 0.0f);
                if (index == pressed || columns[index].track.kind == slot_kind::FILL) {
                    continue;
                }
                const bool isDragged = std::isfinite(dragged) && dragged > 0.0f;
                const f32 full = isDragged ? std::max(dragged, TABLE_MIN_COLUMN) : columns[index].track.size;
                const f32 shown = placed.box(index).extent;
                if (shown < view_px(full, tokens) - TABLE_VIEW_NARROWED_TOLERANCE) {
                    state.SetFloat(key, shown / scale);
                }
            }
        }

        /// <summary>
        /// Where a column's resize grip lies across: from 'start' (NaN for a column without one), 'leading' when it is
        /// the column's leading edge.
        /// </summary>
        struct grip_place {
            f32 start = std::numeric_limits<f32>::quiet_NaN();
            bool leading = false;
        };

        /// <summary>
        /// Each column's resize grip, 'width' wide: the gap after a resizable column that is not FILL, or the gap
        /// before it for a column after a FILL one, since a FILL column takes what the others leave, so such a column
        /// keeps its trailing edge where it is and moves its leading edge when its width changes; its grip is that
        /// leading edge, so the boundary dragged follows the pointer (#327).
        /// </summary>
        [[nodiscard]] std::array<grip_place, MAX_ROW_SLOTS> grip_places(
          std::span<const table_column> columns,
          const row_arrangement &placed,
          f32 width
        ) noexcept {
            std::array<grip_place, MAX_ROW_SLOTS> places = {};
            bool fillBefore = false;
            for (usize index = 0; index < columns.size() && index < placed.count && index < places.size(); ++index) {
                const table_column &column = columns[index];
                const bool leading = fillBefore;
                fillBefore = fillBefore || column.track.kind == slot_kind::FILL;
                if (!column.resizable || column.track.kind == slot_kind::FILL) {
                    continue;
                }
                const slot_box box = placed.box(index);
                places[index] = grip_place{leading ? box.start - width : box.end(), leading};
            }
            return places;
        }

        /// <summary>
        /// True in the frame Enter (or the keypad's) went down.
        /// </summary>
        [[nodiscard]] bool table_view_enter_pressed() {
            return ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
        }

        /// <summary>
        /// True when the row 'item' (the item submitted last, in the rows' window) is activated this frame: its second
        /// click went down on it, ImGui's own activation of it came from Enter (navigation with PreferInput, while
        /// ImGui's keyboard cursor shows; Space presses only), or Enter went down unclaimed by ImGui while the row has
        /// the keyboard focus in the focused window (a click gives a row the focus and hides ImGui's cursor, and ImGui
        /// activates nothing then), no text field holding the keyboard.
        /// </summary>
        [[nodiscard]] bool row_activated(const widget_scope &item) {
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            if (item.hovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                return true;
            }
            if (item.pressed() && context.NavActivatePressedId == item.id() &&
                (context.NavActivateFlags & ImGuiActivateFlags_PreferInput) != 0) {
                return true;
            }
            const bool textInput = context.ActiveId != 0 && context.InputTextState.ID == context.ActiveId;
            return table_view_enter_pressed() && context.NavActivatePressedId == 0 && context.NavId == item.id() &&
              !textInput && ImGui::IsWindowFocused();
        }

    }

    /// <summary>
    /// Makes the row 'item' (the item submitted last) a drag source of 'payload' and true while it is carried: once
    /// the pointer moves past ImGui's drag threshold with the button held on it, the drag carries GRID_DRAG_PAYLOAD
    /// (copied once as it begins) and the kit's tooltip shows 'label' at the pointer; ImGui draws no preview.
    /// </summary>
    bool detail::carry_row(std::string_view payload, std::string_view label) {
        if (payload.empty() || !ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
            return false;
        }
        (void) ImGui::SetDragDropPayload(GRID_DRAG_PAYLOAD.data(), payload.data(), payload.size(), ImGuiCond_Once);
        detail::show_drag_label(label.empty() ? payload : label);
        ImGui::EndDragDropSource();
        return true;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // table_view

    table_view::table_view(std::string_view key, const table_view_props &props) :
        mProps(props) {
        CONJURE_ASSERT(!key.empty(), "a table_view needs a key");
        CONJURE_ASSERT(props.columns.size() <= MAX_ROW_SLOTS, "a table_view has at most MAX_ROW_SLOTS columns");
        if (mProps.columns.size() > MAX_ROW_SLOTS) {
            mProps.columns = mProps.columns.first(MAX_ROW_SLOTS);
        }
        mFrame = detail::acquire_view_frame();
        if (mFrame == nullptr || key.empty()) {
            return;
        }
        const token_set &tokens = require_kit().tokens();
        mId = widget_id(key);

        // What the header left in the last frame, in the window the table is drawn in.
        ImGuiStorage &state = *ImGui::GetStateStorage();
        const int column = state.GetInt(state_key(mId, SORT_COLUMN_STATE), NEVER_SORTED);
        if (column == NEVER_SORTED) {
            mSort = props.sort;
        } else {
            mSort.column = column < 0 ? NO_VIEW_ROW : static_cast<usize>(column);
            mSort.direction = static_cast<sort_direction>(state.GetInt(state_key(mId, SORT_DIRECTION_STATE), 0));
        }
        mSortChanged = state.GetBool(state_key(mId, SORT_CHANGED_STATE), false);
        if (mSortChanged) {
            state.SetBool(state_key(mId, SORT_CHANGED_STATE), false);
        }
        std::array<f32, MAX_ROW_SLOTS> widths = {};
        for (usize index = 0; index < mProps.columns.size(); ++index) {
            detail::seed_width(kept_column(mId, mProps, index));
            widths[index] = state.GetFloat(state_key(mId, WIDTH_STATE, index), 0.0f);
        }

        // The header's row is taken now, above the rows' window, and drawn once the rows are, over their columns.
        const ImVec2 available = ImGui::GetContentRegionAvail();
        const ImVec2 extent = ImGui::CalcItemSize(ImVec2(props.size.x, props.size.y), available.x, available.y);
        const f32 headerHeight = tokens.px(metric::TABLE_HEADER);
        mHeader = rect::at(layout_cursor(), math::vec2(std::max(1.0f, extent.x), headerHeight));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        ImGui::ItemSize(ImVec2(mHeader.width(), headerHeight));
        ImGui::PopStyleVar();

        const math::vec2 rows(mHeader.width(), std::max(1.0f, extent.y - headerHeight));
        const std::span<const f32> dragged(widths.data(), mProps.columns.size());
        // The rows keep the table's whole width under an overlay scrollbar, as the tree's (the v12 images: ImGui's own
        // took the pointer only in its middle 2 px, inside a dock splitter's hover padding at a panel's edge), so the
        // columns never move as the rows come to scroll, and the header's cells lie over them.
        if (!detail::open_view(*mFrame, key, rows, colour_token::CLEAR, tokens.px(metric::TABLE_ROW), props.rows)) {
            // The rows' window shows nothing this frame (ImGui skips a child its parent clips away), while the header
            // above it may still show: its cells go over the columns the rows have.
            mColumns = arrange_columns(mProps.columns, mHeader.min.x, mHeader.width(), tokens, dragged);
            return;
        }
        if (props.toTop) {
            ImGui::SetScrollY(0.0f);
        }
        const ImGuiWindow &window = *mFrame->window;
        const f32 left = window.WorkRect.Min.x;
        const f32 width = std::max(0.0f, window.WorkRect.Max.x - left);
        mColumns = arrange_columns(mProps.columns, left, width, tokens, dragged);
        rows_grips();
        begin_keyboard();
    }

    table_view::~table_view() {
        if (mFrame == nullptr) {
            return;
        }
        finish();
        const bool opened = mFrame->open;
        detail::close_view(*mFrame);
        if (opened) {
            draw_header();
        }
        detail::release_view_frame(mFrame);
    }

    void table_view::reveal(usize row) {
        CONJURE_ASSERT(mFrame == nullptr || !mFrame->clipping, "table_view::reveal comes before the first step()");
        if (mFrame == nullptr || mFinished || mFrame->clipping || row >= mProps.rows) {
            return;
        }
        detail::include_row(*mFrame, row);
        detail::scroll_to_row(*mFrame, row);
    }

    bool table_view::step() {
        if (mFrame == nullptr || mFinished) {
            return false;
        }
        if (detail::step_rows(*mFrame)) {
            return true;
        }
        finish();
        return false;
    }

    usize table_view::first() const noexcept {
        return mFrame != nullptr ? detail::run_first(*mFrame) : 0;
    }

    usize table_view::last() const noexcept {
        return mFrame != nullptr ? detail::run_last(*mFrame) : 0;
    }

    void table_view::finish() {
        if (mFinished) {
            return;
        }
        mFinished = true;
        if (mFrame != nullptr && mFrame->clipping) {
            mFrame->clipper.End();
            mFrame->clipping = false;
        }
        keep_keyboard();
    }

    void table_view::begin_keyboard() {
        if (!mProps.selectable) {
            return;
        }
        // ImGui reports a move by a key and the focus a new window gives its first item alike, one frame after either.
        // Only a move is asked for as the frame before begins.
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        const i64 frame = context.FrameCount;
        mKeyMoved = detail::read_state(*mFrame, KEY_MOVE_STATE, -1) == frame - 1;
        if (context.NavMoveSubmitted && (context.NavMoveFlags & ImGuiNavMoveFlags_FocusApi) == 0) {
            detail::write_state(*mFrame, KEY_MOVE_STATE, frame);
        }
        const u32 kept = detail::read_id_state(*mFrame, TABLE_VIEW_CURSOR_ID_STATE);
        if (kept == 0 || kept != context.NavId || !detail::has_focus(*mFrame) || mProps.rows == 0) {
            return;
        }
        const i64 row = mProps.toTop ? 0 : std::max<i64>(0, detail::read_state(*mFrame, TABLE_VIEW_CURSOR_STATE, 0));
        mCursorId = kept;
        mCursor = std::min(static_cast<usize>(row), mProps.rows - 1);
        mCursorLost = detail::read_state(*mFrame, TABLE_VIEW_CURSOR_LOST_STATE, 0) != 0;
        detail::include_row(*mFrame, mCursor);
    }

    void table_view::keep_keyboard() {
        if (mFrame == nullptr || !mProps.selectable || !mFrame->visible || !mFrame->done) {
            return;     // the caller stopped early: whether the keyboard's row went is not known
        }
        // It went, or others moved it out of the rows drawn. Its id stays, for when it comes back (undo).
        const bool lost = !mCursorFound && mCursorId != 0;
        if (mCursorFound || lost) {
            detail::write_state(*mFrame, TABLE_VIEW_CURSOR_STATE, static_cast<i64>(mCursor));
        }
        if (mCursorFound) {
            detail::write_id_state(*mFrame, TABLE_VIEW_CURSOR_ID_STATE, ImGui::GetCurrentContext()->NavId);
        } else if (!lost && detail::has_focus(*mFrame)) {
            detail::write_id_state(*mFrame, TABLE_VIEW_CURSOR_ID_STATE, 0);
        } else if (!lost) {
            return;     // the keyboard is elsewhere, and comes back to the row it left (a dialog closes)
        }
        detail::write_state(*mFrame, TABLE_VIEW_CURSOR_LOST_STATE, lost ? 1 : 0);
    }

    void table_view::rows_grips() {
        // In the rows' window before any row, so a divider's strip takes the left button over the rows it runs down
        // (ImGui gives the hover to the first item under it; the rows let others overlap them): a press in a row's
        // part of the gap drags the column and selects no row. It takes nothing else: the row there is hovered too,
        // for its tooltip and right-click menu (share_hover), and keeps its look. Its state joins the header grip's
        // in draw_header, which paints the one line.
        const token_set &tokens = mFrame->kit->tokens();
        ImGuiWindow &window = *mFrame->window;
        // The dividers are painted after the rows' window closes (draw_header), into its draw list.
        mRowsPaint.emplace(*window.DrawList, *mFrame->kit);
        mRowsClip = rect{
          math::vec2(window.InnerClipRect.Min.x, window.InnerClipRect.Min.y),
          math::vec2(window.InnerClipRect.Max.x, window.InnerClipRect.Max.y),
        };
        const f32 rowsTop = detail::next_row(*mFrame).min.y;
        mRowsBottom = rowsTop + static_cast<f32>(mProps.rows) * mFrame->rowHeight;
        const f32 top = std::max(rowsTop, window.InnerClipRect.Min.y);
        const f32 bottom = std::min(mRowsBottom, window.InnerClipRect.Max.y);
        if (!(bottom > top)) {
            return;
        }
        const f32 gripWidth = std::max(tokens.px(metric::LINE_WIDTH), tokens.px(metric::GAP_LOG));
        const std::array<grip_place, MAX_ROW_SLOTS> places = grip_places(mProps.columns, mColumns, gripWidth);
        const layout_guard layout;
        for (usize index = 0; index < mProps.columns.size() && index < mColumns.count; ++index) {
            const grip_place &place = places[index];
            if (!std::isfinite(place.start)) {
                continue;
            }
            const rect strip{math::vec2(place.start, top), math::vec2(place.start + gripWidth, bottom)};
            const id_scope scope(static_cast<u64>(index));
            widget_options handle = {};
            handle.kind = widget_kind::SEPARATOR;
            handle.focusable = false;
            widget_scope item(ROWS_RESIZE_KEY, strip, handle);
            rows_grip &grip = mRowsGrips[index];
            grip.id = item.id();
            grip.hovered = item.hovered();
            grip.held = item.held();
            detail::share_hover(item);
            if (grip.hovered || grip.held) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }
            item.describe(colour_token::CLEAR, colour_token::LINE2, colour_token::CLEAR, type_role::CAPTION);
        }
    }

    void table_view::draw_header() {
        // In the window the table is drawn in, at the row taken above the rows; the layout stays below the rows.
        const layout_guard layout;
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        const text_metrics &metrics = kit.metrics();
        ImGuiContext &context = *ImGui::GetCurrentContext();
        ImGuiStorage &state = *ImGui::GetStateStorage();
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const f32 gap = tokens.px(metric::GAP_LOG);
        const f32 chevron = tokens.px(metric::ICON_TINY);
        const f32 radius = tokens.px(metric::RADIUS_FIELD);
        const painter rule = painter::window();
        rule.fill(rect{math::vec2(mHeader.min.x, mHeader.max.y - line), mHeader.max}, colour_token::LINE);

        // The header's cells and grips are items of the window the table is drawn in, keyed under the table's own id
        // (its rows are scoped by their window), so two tables there never share an id.
        const id_scope table(static_cast<u64>(mId));
        // A column after the FILL one is dragged by its leading edge (grip_places).
        const f32 gripWidth = std::max(line, gap);
        const std::array<grip_place, MAX_ROW_SLOTS> places = grip_places(mProps.columns, mColumns, gripWidth);
        // What the FILL columns can give up before they come to their least (fill_least): the most a drag widens a
        // column by, so the FILL column keeps its least and the columns after it stay in view, a leading grip stopping
        // where it is once the FILL column is at its least (#327). A table without a FILL column has nothing to take
        // from, and its drags no upper bound. The room is summed over the FILL columns, which is exact for one (no
        // resizable table has two); with several, arrange_columns still keeps each its own least, so a column dragged
        // past it shows no wider. A narrowed panel is arrange_columns' too: it places the columns narrower, so a drag
        // starts from the width shown, and as it moves the other columns keep the widths shown (keep_shown_widths).
        f32 fillRoom = 0.0f;
        bool hasFill = false;
        for (usize index = 0; index < mProps.columns.size() && index < mColumns.count; ++index) {
            const slot &track = mProps.columns[index].track;
            if (track.kind == slot_kind::FILL) {
                const f32 least = view_px(fill_least(mProps.columns[index]), tokens);
                fillRoom += std::max(0.0f, mColumns.box(index).extent - least);
                hasFill = true;
            }
        }
        const f32 room = hasFill ? fillRoom : std::numeric_limits<f32>::infinity();
        for (usize index = 0; index < mProps.columns.size() && index < mColumns.count; ++index) {
            const table_column &column = mProps.columns[index];
            const slot_box box = mColumns.box(index);
            const rect cell{
              math::vec2(box.start, mHeader.min.y),
              math::vec2(std::max(box.start, box.end()), mHeader.max.y - line),
            };
            const id_scope scope(static_cast<u64>(index));

            // The cell: a ghost that sorts by its column when it is sortable.
            widget_options options = {};
            options.kind = widget_kind::TABLE_HEADER;
            options.interactive = column.sortable;
            options.hoverable = column.sortable;
            options.focusable = column.sortable;
            {
                widget_scope item(HEADER_KEY, cell, options);
                if (item.pressed()) {
                    if (mSort.column == index && mSort.direction == sort_direction::ASCENDING) {
                        mSort.direction = sort_direction::DESCENDING;
                    } else {
                        mSort = table_sort{index, sort_direction::ASCENDING};
                    }
                    state.SetInt(state_key(mId, SORT_COLUMN_STATE), static_cast<int>(index));
                    state.SetInt(state_key(mId, SORT_DIRECTION_STATE), static_cast<int>(mSort.direction));
                    state.SetBool(state_key(mId, SORT_CHANGED_STATE), true);
                }
                const bool sorted = mSort.column == index && mSort.direction != sort_direction::NONE;
                const detail::row_look look = column.sortable ?
                  detail::look_of_row(false, item.look(), item.disabled()) :
                  detail::row_look{.disabled = item.disabled()};
                const colour_token text = look.ink(sorted ? colour_token::MUTED : colour_token::FAINT);
                item.describe(look.fill, colour_token::CLEAR, text, type_role::CAPTION);
                if (item.visible()) {
                    const painter paint = item.paint();
                    paint.fill(cell, look.fill, radius);
                    rect label = cell;
                    if (sorted) {
                        label.max.x = std::max(label.min.x, label.max.x - chevron - tokens.px(metric::GAP_ICON_TEXT));
                    }
                    paint.text_in(type_role::CAPTION, label, text, column.header, column.align);
                    if (sorted) {
                        const f32 natural = metrics.measure(type_role::CAPTION, column.header).x;
                        const f32 textWidth = std::min(natural, label.width());
                        f32 at = label.max.x + tokens.px(metric::GAP_ICON_TEXT);
                        if (column.align == text_align::LEFT) {
                            at = label.min.x + textWidth + tokens.px(metric::GAP_ICON_TEXT);
                        }
                        const math::vec2 corner(at, centre_in(cell.min.y, cell.height(), chevron));
                        if (mSort.direction == sort_direction::DESCENDING) {
                            paint.icon(TABLE_VIEW_CHEVRON_ICON, corner, chevron, text);
                        } else {
                            paint_chevron_up(paint, corner, chevron, text);
                        }
                    }
                    detail::focus_ring(paint, item.look(), cell, radius);
                }
            }

            // The grip: the gap after the column (before it, for a column after the FILL one), which drags its
            // width; a double click gives it back its track. It and the column's strip down the rows are one divider.
            const grip_place &place = places[index];
            if (!std::isfinite(place.start)) {
                continue;
            }
            const bool leadingGrip = place.leading;
            const rect grip{
              math::vec2(place.start, mHeader.min.y),
              math::vec2(place.start + gripWidth, mHeader.max.y),
            };
            widget_options handle = {};
            handle.kind = widget_kind::TABLE_HEADER;
            handle.focusable = false;
            widget_scope item(RESIZE_KEY, grip, handle);
            const rows_grip &rows = mRowsGrips[index];
            const bool hovered = item.hovered() || rows.hovered;
            const bool held = item.held() || rows.held;
            if (hovered || held) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }
            const bool justPressed = context.ActiveIdIsJustActivated && context.ActiveId != 0 &&
              (context.ActiveId == item.id() || context.ActiveId == rows.id);
            const f32 scale = std::max(tokens.scale, MIN_KIT_SCALE);
            const ImGuiID movedKey = state_key(mId, TABLE_VIEW_DRAG_MOVED_STATE);
            const bool reset = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            if (reset) {
                state.SetFloat(state_key(mId, WIDTH_STATE, index), 0.0f);
                state.SetFloat(state_key(mId, TABLE_VIEW_DRAG_STATE, index), DRAG_RESET);
            } else if (held) {
                // The bounds are taken as the drag starts, from the columns the press saw.
                const f32 widest = (box.extent + room) / scale;
                if (justPressed) {
                    state.SetFloat(state_key(mId, TABLE_VIEW_DRAG_STATE, index), box.extent / scale);
                    state.SetFloat(state_key(mId, DRAG_MOST_STATE, index), widest);
                    state.SetBool(movedKey, false);
                }
                const f32 start = state.GetFloat(state_key(mId, TABLE_VIEW_DRAG_STATE, index), box.extent / scale);
                const f32 moved =
                  (context.IO.MousePos.x - context.IO.MouseClickedPos[ImGuiMouseButton_Left].x) / scale;
                // Nothing is written until the pointer moves past the drag threshold, so a click, and its wobble of a
                // pixel or two, keeps the widths dragged to. As it first moves, the other dragged columns take the
                // widths shown, so the grip follows the pointer from where the press saw it; past the threshold the
                // width takes the whole movement, so the line catches up with the pointer. A pointer whose position
                // is not known (outside every window, on some backends) writes nothing.
                const bool known = ImGui::IsMousePosValid();
                if (start >= 0.0f && known && !state.GetBool(movedKey, false) && detail::drag_past_threshold()) {
                    state.SetBool(movedKey, true);
                    keep_shown_widths(state, mId, mProps.columns, mColumns, index, tokens);
                }
                if (start >= 0.0f && known && state.GetBool(movedKey, false)) {
                    const f32 most =
                      std::max(TABLE_MIN_COLUMN, state.GetFloat(state_key(mId, DRAG_MOST_STATE, index), widest));
                    const f32 resized = leadingGrip ? start - moved : start + moved;
                    state.SetFloat(state_key(mId, WIDTH_STATE, index), std::clamp(resized, TABLE_MIN_COLUMN, most));
                }
            }
            const bool pressed = held && justPressed;
            detail::track_width(kept_column(mId, mProps, index), reset, pressed, held, state.GetBool(movedKey));
            // One unbroken 1 px line down the middle of the gap from the header's top through every row shown, the
            // selected ones included (the owner's look, round 4: "It must be one single line as it moves everything
            // together"), in line2 at rest, so it can be found (his ruling on form 17c), under the pointer and while
            // dragged (his round 5 look: "Keep the line using the dark accent colour, I don't like the changing
            // hovered or clicked."); the resize pointer shows it can be dragged. The strip down the rows records
            // line2 as it is submitted.
            item.describe(colour_token::CLEAR, colour_token::LINE2, colour_token::CLEAR, type_role::CAPTION);
            paint_divider(std::floor(grip.centre().x), line, item.visible());
        }
    }

    void table_view::paint_divider(f32 left, f32 width, bool headerVisible) const {
        // line2 in every state, at rest, under the pointer and while dragged (draw_header).
        constexpr colour_token DIVIDER_COLOUR = colour_token::LINE2;
        const f32 right = left + width;
        if (!mRowsPaint.has_value() || mRowsPaint->draw_list() == nullptr) {
            // The rows' window shows nothing this frame: the header's piece only.
            if (headerVisible) {
                const rect piece{math::vec2(left, mHeader.min.y), math::vec2(right, mHeader.max.y)};
                painter::window().fill(piece, DIVIDER_COLOUR);
            }
            return;
        }
        // One quad in the rows' window's draw list, which ImGui renders after the window the header is in, so it lies
        // over the rows' fills (a selected row's accentSoft) and the rules, with no seam where the header meets the
        // rows: clipped to the header and the rows' visible area together, inside what clips the header.
        const ImGuiWindow *host = ImGui::GetCurrentWindowRead();
        ImVec2 clipMin(std::min(mHeader.min.x, mRowsClip.min.x), std::min(mHeader.min.y, mRowsClip.min.y));
        ImVec2 clipMax(std::max(mHeader.max.x, mRowsClip.max.x), std::max(mHeader.max.y, mRowsClip.max.y));
        if (host != nullptr) {
            clipMin = ImMax(clipMin, host->ClipRect.Min);
            clipMax = ImMin(clipMax, host->ClipRect.Max);
        }
        if (!(clipMax.x > clipMin.x) || !(clipMax.y > clipMin.y)) {
            return;
        }
        const f32 bottom = std::max(mHeader.max.y, std::min(mRowsBottom, mRowsClip.max.y));
        ImDrawList &rows = *mRowsPaint->draw_list();
        rows.PushClipRect(clipMin, clipMax, false);
        mRowsPaint->fill(rect{math::vec2(left, mHeader.min.y), math::vec2(right, bottom)}, DIVIDER_COLOUR);
        rows.PopClipRect();
    }

    bool table_view::has_keyboard() const {
        if (mFrame == nullptr || is_disabled() || !detail::has_focus(*mFrame)) {
            return false;
        }
        // A text field being edited in a cell keeps its keys.
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        return context.ActiveId == 0 || context.InputTextState.ID != context.ActiveId;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // table_row

    table_row::table_row(table_view &table, usize index, const table_row_props &props) :
        mTable(&table),
        mSelected(props.selected) {
        CONJURE_ASSERT(table.mFrame == nullptr || table.mFrame->clipping, "a table_row draws a row of a step()");
        if (table.mFrame == nullptr || !table.mFrame->clipping || index >= table.mProps.rows) {
            return;
        }
        const detail::view_frame &frame = *table.mFrame;
        const token_set &tokens = frame.kit->tokens();
        mScope.emplace(table.mProps.keyed ? props.key : static_cast<u64>(index));
        mOpen = true;
        mBounds = detail::next_row(frame);

        // Interactive cells need overlap. A plain row can take a press as the pointer arrives, like a tile.
        widget_options options = {};
        options.kind = widget_kind::TABLE_ROW;
        options.interactive = table.mProps.selectable;
        options.hoverable = table.mProps.selectable;
        options.focusable = table.mProps.selectable;
        options.allowOverlap = props.allowOverlap;
        widget_scope item(TABLE_VIEW_ROW_KEY, mBounds, options);
        mAfter = save_layout_state();
        mLook = item.look();
        // In a divider's gap the row is hovered for its tooltip and menu, but keeps its look: a left press there
        // drags the column (table_view::rows_grips).
        if (std::ranges::any_of(table.mRowsGrips, [](const table_view::rows_grip &grip) { return grip.hovered; })) {
            mLook = mLook & ~item_state_flags::HOVERED;
        }
        mDisabled = item.disabled();
        mPressed = item.pressed();
        mRecordItem = item.record_index();
        if (table.mProps.selectable && !mDisabled && item.id() != 0) {
            // The row is the item submitted last for both: the activation reads its hover and press, the drag source
            // takes it as its source.
            ImGuiContext &context = *ImGui::GetCurrentContext();
            mActivated = row_activated(item);
            mReached = table.mKeyMoved && context.NavJustMovedToId == item.id();
            const bool upOrDown = context.NavMoveDir == ImGuiDir_Up || context.NavMoveDir == ImGuiDir_Down;
            if (table.mCursorLost && index == table.mCursor && context.NavMoveSubmitted && upOrDown) {
                // The keyboard's row went and this one took its place. ImGui would count from the place and pass it.
                ImGui::NavMoveRequestCancel();
                ImGui::SetFocusID(item.id(), frame.window);
                context.NavCursorVisible = true;
                context.NavHighlightItemUnderNav = true;
                mReached = true;
            }
            const ImVec2 rightDown = context.IO.MouseClickedPos[ImGuiMouseButton_Right];
            if (item.hovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
                mBounds.contains(math::vec2(rightDown.x, rightDown.y))) {
                // The keyboard goes to the row before its menu opens, as a grid's tile takes it: the menu gives it back
                // here, so a key the menu names acts on the row the menu was opened on.
                ImGui::FocusWindow(frame.window);
                ImGui::SetFocusID(item.id(), frame.window);
            }
            if (context.NavId == item.id()) {
                table.mCursor = index;
                table.mCursorFound = true;
            }
            if (table.mProps.dragSource && detail::carry_row(props.payload, props.dragLabel)) {
                // A row being carried keeps its look at rest: the held fill it would keep for the whole drag reads as
                // a dark hole in the table (as a tree row's and a grid tile's).
                mLook = mLook & ~(item_state_flags::HOVERED | item_state_flags::HELD);
            }
        }

        const detail::row_look look = detail::look_of_row(mSelected, mLook, mDisabled);
        item.describe(look.fill, colour_token::LINE, look.ink(colour_token::BODY_TEXT), type_role::BODY);
        if (!item.visible()) {
            return;
        }
        const painter paint = item.paint();
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const rect fill = detail::fill_of_row(rect{mBounds.min, mBounds.max - math::vec2(0.0f, line)}, tokens);
        const f32 radius = tokens.px(metric::RADIUS_FIELD);
        paint.fill(fill, look.fill, radius);
        if (look.line != colour_token::CLEAR) {
            paint.stroke(fill, look.line, radius);
        }
        paint.fill(rect{math::vec2(mBounds.min.x, mBounds.max.y - line), mBounds.max}, colour_token::LINE);
        detail::focus_ring(paint, mLook, fill, radius);
    }

    table_row::~table_row() {
        if (!mOpen) {
            return;
        }
        // Whatever the cells submitted, the next row goes where the clipper expects it.
        restore_layout_state(mAfter);
    }

    rect table_row::cell(usize column) const noexcept {
        if (mTable == nullptr || column >= mTable->mColumns.count || column >= mTable->mProps.columns.size()) {
            return {};
        }
        const f32 line = mTable->mFrame != nullptr ? mTable->mFrame->kit->tokens().px(metric::LINE_WIDTH) : 0.0f;
        const slot_box box = mTable->mColumns.box(column);
        return rect{
          math::vec2(box.start, mBounds.min.y),
          math::vec2(std::max(box.start, box.end()), std::max(mBounds.min.y, mBounds.max.y - line)),
        };
    }

    void table_row::text(usize column, std::string_view text, type_role role, colour_token colour) const {
        const rect area = cell(column);
        if (!mOpen || area.empty()) {
            return;
        }
        const painter paint = painter::window(mRecordItem);
        paint.text_in(role, area, ink(colour), text, mTable->mProps.columns[column].align);
    }

    rect table_row::draw_icon(usize column, std::string_view name, bool dimmed) const {
        const rect area = cell(column);
        if (!mOpen || area.empty()) {
            return {};
        }
        kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        const f32 size = tokens.px(metric::ICON);
        const painter paint = painter::window(mRecordItem);
        if (area.width() >= size) {
            const math::vec2 corner(area.min.x, centre_in(area.min.y, area.height(), size));
            if (dimmed && paint.draw_list() != nullptr) {
                const auto tint = dimmed_ink();
                (void) kit.icons().draw(
                  *paint.draw_list(), name, corner, size, tokens.colour(tint), tokens, icon_tint::CALLER
                );
            } else {
                paint.icon(name, corner, size, ink(colour_token::MUTED));
            }
        }
        const f32 left = area.min.x + size + tokens.px(metric::GAP_ROW);
        return rect{math::vec2(std::min(left, area.max.x), area.min.y), area.max};
    }

    void table_row::icon_text(
      usize column,
      std::string_view icon,
      std::string_view text,
      type_role role,
      colour_token colour
    ) const {
        const bool dimmed = colour == colour_token::DIMMED_TEXT;
        const rect area = draw_icon(column, icon, dimmed);
        if (!area.empty()) {
            const auto label = dimmed ? dimmed_ink() : ink(colour);
            painter::window(mRecordItem).text_in(role, area, label, text);
        }
    }

    void table_row::runs(usize column, std::span<const text_run> runs, type_role role) const {
        const rect area = cell(column);
        if (!mOpen || area.empty()) {
            return;
        }
        const painter paint = painter::window(mRecordItem);
        const text_metrics &metrics = require_kit().metrics();
        f32 left = area.min.x;
        for (const text_run &run : runs) {
            if (left >= area.max.x) {
                break;
            }
            const rect room{math::vec2(left, area.min.y), area.max};
            paint.text_in(role, room, ink(run.colour), run.text);
            const f32 width = run.text.empty() ? 0.0f : metrics.measure(role, run.text).x;
            if (width > room.width() + TABLE_VIEW_CUT_TOLERANCE) {
                break;
            }
            left += width;
        }
    }

    void table_row::hint(usize column, std::string_view text) const {
        const rect area = cell(column);
        if (!mOpen || area.empty() || text.empty()) {
            return;
        }
        // A passive item over the cell, so ImGui's tooltip delay and stationary rule apply to it as to any widget; the
        // row puts the layout back below itself whatever its cells submitted.
        const id_scope scope(static_cast<u64>(column));
        widget_options options = {};
        options.kind = widget_kind::CUSTOM;
        options.interactive = false;
        options.focusable = false;
        options.allowOverlap = true;
        {
            const widget_scope item(HINT_KEY, area, options);
        }
        (void) tooltip(text);
    }

    colour_token table_row::dimmed_ink() const noexcept {
        // Cut keeps the selection, whose fill leaves DIMMED_TEXT too little contrast to read.
        return mSelected && !mDisabled ? colour_token::MUTED : ink(colour_token::DIMMED_TEXT);
    }

    colour_token table_row::ink(colour_token colour) const noexcept {
        return detail::look_of_row(mSelected, mLook, mDisabled).ink(colour);
    }
}
