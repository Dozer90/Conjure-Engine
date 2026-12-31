#include "conjure/editor/kit/views.h"

#include "editor/kit/view_frame.h"
#include "editor/kit/widget_look.h"

#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"

#include "conjure/core/assert.h"
#include "conjure/core/enum_flags.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

// The tree view (views.h, docs/design/04b_editor_widget_kit.md 3.16.5): the hierarchy's virtualised rows, their
// keyboard, selection, drag and drop and inline rename.

namespace conjure::editor::kit {

    namespace {
        constexpr std::string_view TREE_VIEW_ROW_KEY = "row";
        constexpr std::string_view TREE_VIEW_END_KEY = "end";
        constexpr std::string_view RENAME_KEY = "rename";
        constexpr std::string_view TREE_VIEW_CURSOR_STATE = "cursor";
        constexpr std::string_view TREE_VIEW_CURSOR_ID_STATE = "cursor.id";
        constexpr std::string_view TREE_VIEW_NAV_STATE = "nav";
        constexpr std::string_view TREE_VIEW_NAV_SEEN_STATE = "nav.seen";
        constexpr std::string_view CHEVRON_ICON = "chevron.down";
        constexpr const char *DRAG_PAYLOAD = "conjure.kit.tree_row";

        // The share of a row's height at its top and at its bottom where a drop goes before or after it; between them
        // it goes inside (half each for a row that takes no children).
        constexpr f32 DROP_EDGE_SHARE = 0.25f;

        /// <summary>
        /// What a dragged row carries: its identity (its key in a keyed tree, its index otherwise), the view it came
        /// from, and the row it was last drawn at, where the next frame looks for it first (rewritten each frame it is
        /// drawn). Sixteen bytes, which ImGui keeps in its own buffer without allocating.
        /// </summary>
        struct drag_payload {
            u64 key = 0;
            u32 view = 0;
            u32 row = 0;
        };
        static_assert(sizeof(drag_payload) == 16, "a tree's drag payload fits ImGui's 16 byte payload buffer");

        /// <summary>
        /// This view's payload, when the payload being dragged is one.
        /// </summary>
        [[nodiscard]] std::optional<drag_payload> payload_of(u32 view) {
            const ImGuiPayload *payload = ImGui::GetDragDropPayload();
            if (payload == nullptr || !payload->IsDataType(DRAG_PAYLOAD) || payload->DataSize != sizeof(drag_payload)) {
                return std::nullopt;
            }
            drag_payload data = {};
            std::memcpy(&data, payload->Data, sizeof(data));
            if (data.view != view) {
                return std::nullopt;
            }
            return data;
        }

        [[nodiscard]] select_mode tree_view_mode_of(const ImGuiIO &io, bool multiSelect) noexcept {
            if (!multiSelect) {
                return select_mode::REPLACE;
            }
            if (io.KeyCtrl && io.KeyShift) {
                return select_mode::RANGE_ADD;
            }
            if (io.KeyShift) {
                return select_mode::RANGE;
            }
            if (io.KeyCtrl) {
                return select_mode::TOGGLE;
            }
            return select_mode::REPLACE;
        }

        /// <summary>
        /// A key of the tree, claimed from ImGui's navigation while the view's window has the keyboard (a Shortcut
        /// route, honoured from the frame after it is first claimed), repeating while held.
        /// </summary>
        [[nodiscard]] bool tree_key(ImGuiKeyChord chord) {
            return ImGui::Shortcut(chord, ImGuiInputFlags_Repeat | ImGuiInputFlags_RouteFocused);
        }

        [[nodiscard]] f32 indent_of(u16 depth, const token_set &tokens) noexcept {
            return tokens.px(metric::TREE_INDENT_BASE) + tokens.px(metric::TREE_INDENT) * static_cast<f32>(depth);
        }

        [[nodiscard]] u16 deeper(u16 depth) noexcept {
            return depth == std::numeric_limits<u16>::max() ? depth : static_cast<u16>(depth + 1);
        }

        /// <summary>
        /// Where a drop at 'share' of a row's height goes among the places the row takes: before or after it in its top
        /// or bottom quarter and inside it between (halves for a row that takes no children); a place the row refuses
        /// gives way to inside, then to the other edge. nullopt for a row that takes no drop.
        /// </summary>
        [[nodiscard]] std::optional<drop_place> place_of(f32 share, tree_drop_flags drops) noexcept {
            const bool inside = has_flag(drops, tree_drop_flags::INSIDE);
            drop_place wanted = drop_place::INSIDE;
            if (inside) {
                if (share < DROP_EDGE_SHARE) {
                    wanted = drop_place::BEFORE;
                } else if (share >= 1.0f - DROP_EDGE_SHARE) {
                    wanted = drop_place::AFTER;
                }
            } else {
                wanted = share < 0.5f ? drop_place::BEFORE : drop_place::AFTER;
            }
            const tree_drop_flags flag = wanted == drop_place::BEFORE ? tree_drop_flags::BEFORE :
              (wanted == drop_place::AFTER ? tree_drop_flags::AFTER : tree_drop_flags::INSIDE);
            if (has_flag(drops, flag)) {
                return wanted;
            }
            if (inside) {
                return drop_place::INSIDE;
            }
            if (has_flag(drops, tree_drop_flags::BEFORE)) {
                return drop_place::BEFORE;
            }
            if (has_flag(drops, tree_drop_flags::AFTER)) {
                return drop_place::AFTER;
            }
            return std::nullopt;
        }

        /// <summary>
        /// The marker of a drop at 'place' (BEFORE, AFTER or INSIDE) of a row whose fill is 'fill': INSIDE outlines the
        /// fill; BEFORE is a 2 px line at its top and AFTER at its bottom, from the indent of 'depth' (one deeper than
        /// the row's for a drop before its first child, whose top is the row's bottom).
        /// </summary>
        [[nodiscard]] rect marker_of(const rect &fill, u16 depth, drop_place place, const token_set &tokens) noexcept {
            if (place == drop_place::INSIDE) {
                return fill;
            }
            const f32 thickness = tokens.px(metric::OVERLINE);
            const f32 y = place == drop_place::BEFORE ? fill.min.y : fill.max.y;
            const f32 left = std::min(fill.max.x, fill.min.x + indent_of(depth, tokens));
            return rect{math::vec2(left, y - thickness * 0.5f), math::vec2(fill.max.x, y + thickness * 0.5f)};
        }

        /// <summary>
        /// True when a drop after this row would go before its first child: it shows its children and takes them.
        /// Whether the next row is that child is known only once it is drawn.
        /// </summary>
        [[nodiscard]] bool opens_onto_children(const tree_row &row) noexcept {
            return row.hasChildren && row.expanded && has_flag(row.drops, tree_drop_flags::INSIDE);
        }

        /// <summary>
        /// The span of a row's trailing parts (badge icon, badge, count, pin, dot) by the row's height, the reserved
        /// columns of a row with markers included; empty without them.
        /// </summary>
        [[nodiscard]] rect trailing_of(const tree_row_parts &parts, const rect &bounds) noexcept {
            f32 left = std::numeric_limits<f32>::infinity();
            f32 right = -std::numeric_limits<f32>::infinity();
            for (const rect *part : {&parts.badgeIcon, &parts.badge, &parts.count, &parts.pin, &parts.dot}) {
                if (part->empty()) {
                    continue;
                }
                left = std::min(left, part->min.x);
                right = std::max(right, part->max.x);
            }
            if (!(left < right)) {
                return {};
            }
            return rect{math::vec2(left, bounds.min.y), math::vec2(right, bounds.max.y)};
        }

        /// <summary>
        /// The marker of a drop at the END: a 2 px line along the top of the area below the rows, from the top depth.
        /// </summary>
        [[nodiscard]] rect end_marker(const rect &area, const token_set &tokens) noexcept {
            const rect fill = detail::fill_of_row(area, tokens);
            const f32 thickness = tokens.px(metric::OVERLINE);
            const f32 left = std::min(fill.max.x, fill.min.x + indent_of(0, tokens));
            return rect{
              math::vec2(left, area.min.y - thickness * 0.5f),
              math::vec2(fill.max.x, area.min.y + thickness * 0.5f),
            };
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    tree_view::tree_view(std::string_view key, const tree_view_props &props) :
        mProps(props) {
        CONJURE_ASSERT(!key.empty(), "a tree_view needs a key");
        mFrame = detail::acquire_view_frame();
        if (mFrame == nullptr) {
            return;
        }
        const token_set &tokens = require_kit().tokens();
        mDisabled = is_disabled();
        // The rows run the view's whole width, the scrollbar over their right inset (3.16.12: the mockup's 4 to 258).
        const bool visible = detail::open_view(
          *mFrame,
          key,
          props.size,
          colour_token::CLEAR,
          tokens.px(metric::ROW),
          props.rows
        );
        mId = mFrame->id;
        if (visible && mProps.dragDrop && !mDisabled) {
            // A row of this view being dragged, known before any row is drawn: the caller reads drag_key() to refuse
            // the drop on that row's descendants. An index tree's row is its index, gone once the rows end before
            // it; a keyed tree's row may be drawn anywhere now: it is looked for by its key, first where it was drawn
            // last.
            if (const std::optional<drag_payload> payload = payload_of(mId); payload.has_value()) {
                const usize row = static_cast<usize>(payload->row);
                mDragging = mProps.keyed || row < props.rows;
                mDragKey = payload->key;
                mDragSource = row < props.rows ? row : NO_VIEW_ROW;
            }
        }
    }

    tree_view::~tree_view() {
        if (mFrame == nullptr) {
            return;
        }
        finish();
        detail::close_view(*mFrame);
        detail::release_view_frame(mFrame);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Public methods

    void tree_view::reveal(usize row) {
        CONJURE_ASSERT(!mStepped, "tree_view::reveal comes before the first step()");
        if (mStepped || row >= mProps.rows) {
            return;
        }
        mReveal = row;
    }

    void tree_view::rename(usize row, std::string &text, bool start) {
        CONJURE_ASSERT(!mStepped, "tree_view::rename comes before the first step()");
        if (mStepped) {
            return;
        }
        mRenameRow = row;
        mRenameText = &text;
        mRenameStart = start;
    }

    void tree_view::preview_drop(usize row, drop_place place) {
        CONJURE_ASSERT(!mStepped, "tree_view::preview_drop comes before the first step()");
        if (mStepped || (place != drop_place::END && row >= mProps.rows)) {
            return;
        }
        mPreviewRow = row;
        mPreviewPlace = place;
        mPreviewing = true;
    }

    bool tree_view::step() {
        if (mFrame == nullptr || mFinished) {
            return false;
        }
        if (!mStepped) {
            begin_rows();
        }
        if (detail::step_rows(*mFrame)) {
            return true;
        }
        finish();
        return false;
    }

    usize tree_view::first() const noexcept {
        return mFrame != nullptr ? detail::run_first(*mFrame) : 0;
    }

    usize tree_view::last() const noexcept {
        return mFrame != nullptr ? detail::run_last(*mFrame) : 0;
    }

    void tree_view::row(usize index, const tree_row &row) {
        CONJURE_ASSERT(mFrame == nullptr || mFrame->clipping, "tree_view::row draws the rows of a step()");
        if (mFrame == nullptr || !mFrame->clipping || index >= mProps.rows) {
            return;
        }
        kit_context &kit = *mFrame->kit;
        const token_set &tokens = kit.tokens();
        const rect bounds = detail::next_row(*mFrame);
        tree_row_parts parts = arrange_tree_row(row, bounds, kit.metrics(), tokens);
        mLastFill = parts.fill;
        const type_role role = row.heading ? type_role::HEADING : type_role::BODY;
        rect status = {};
        if (!row.nameDotKey.empty()) {
            const f32 diameter = tokens.px(metric::STATUS_DOT);
            const f32 gap = tokens.px(metric::GAP_ROW);
            // Keep the dot visible when the name is ellipsised. Short names keep it beside the last letter.
            if (parts.name.width() >= diameter + gap) {
                parts.name.max.x -= diameter + gap;
                const f32 width = kit.metrics().measure(role, row.name).x;
                const f32 left = parts.name.min.x + std::min(parts.name.width(), width);
                const f32 top = centre_in(bounds.min.y, bounds.height(), diameter);
                status = rect::at(math::vec2(left + gap, top), math::vec2(diameter));
            }
        }
        // A keyed tree's row is its key wherever it is drawn, so its id, its field and a drag of it follow it when rows
        // above it come or go; an index tree's row is its index.
        const u64 identity = mProps.keyed ? row.key : static_cast<u64>(index);
        const id_scope scope(identity);
        const u32 rowId = widget_id(TREE_VIEW_ROW_KEY);
        const bool renaming = index == mRenameRow && mRenameText != nullptr;

        // What waits for this row: the keyboard's row drawn somewhere else than the last frame left it, the dragged
        // row, and a first child that Right or a drop after the row above looks for.
        if (mCursorStartId != 0 && rowId == mCursorStartId && index != mCursorStart) {
            follow_cursor(index);
        }
        const bool dragged = mDragging && identity == mDragKey;
        if (dragged) {
            mDragSource = index;
            mDragSeen = true;
        }
        if (mPendingKey == pending_key::FIRST_CHILD && index == mPendingRow + 1) {
            mPendingKey = pending_key::NONE;
            if (row.parent == mPendingRow) {
                move_cursor(index, false);
            }
        }
        if (index == mMarkerBelowRow) {
            // A line after the row above lies half over this one: its lower half takes this row's ink.
            mMarkerBelow = row.selected;
            mMarkerBelowRow = NO_VIEW_ROW;
        }
        if (mConvertRow != NO_VIEW_ROW && index == mConvertRow + 1) {
            resolve_conversion(index, row, dragged);
        }

        // The renamed row takes no pointer and no keyboard: its field does.
        widget_options options = {};
        options.kind = widget_kind::TREE_ROW;
        options.interactive = !renaming;
        options.hoverable = !renaming;
        options.focusable = !renaming;
        widget_scope item(TREE_VIEW_ROW_KEY, bounds, options);
        if (!renaming && item.id() != 0) {
            ImGuiContext &context = *ImGui::GetCurrentContext();
            // The keyboard's row follows ImGui's focus when it moves to a row (a click, Tab into the view), never when
            // it stayed: a key or reveal() moved the keyboard's row away from it, and a key's row takes it below.
            const bool focusMoved = context.NavId == item.id() && context.NavId != mNavSeen;
            if (focusMoved && detail::has_focus(*mFrame)) {
                mCursor = index;
            }
            if (mNavPending && index == mCursor && detail::has_focus(*mFrame)) {
                ImGui::SetFocusID(item.id(), mFrame->window);
                context.NavCursorVisible = true;
                context.NavHighlightItemUnderNav = true;
                mNavPending = false;
            }
            if (!item.disabled()) {
                take_pointer(index, row, parts, item);
                const auto &down = context.IO.MouseClickedPos[ImGuiMouseButton_Left];
                if (row.openHint.empty() || !parts.open.contains(math::vec2(down.x, down.y))) {
                    if (!row.payload.empty() && !renaming) {
                        (void) detail::carry_row(row.payload, row.name);
                    } else {
                        take_drag(index, row, identity);
                    }
                }
                // A drag that began on this row this frame is its own: never dropped on itself.
                if (!(mDragging && identity == mDragKey)) {
                    take_drop(index, row, parts);
                }
            }
        }
        const bool previewHere = mPreviewing && index == mPreviewRow && mPreviewPlace != drop_place::END;
        if (previewHere && !mDragging) {
            place_marker(index, row, parts.fill, mPreviewPlace);
            if (mPreviewPlace == drop_place::AFTER && opens_onto_children(row) && index + 1 < mProps.rows) {
                mConvertRow = index;
                mConvertFill = parts.fill;
                mConvertDepth = deeper(row.depth);
                mConvertForDrop = false;
            }
        }
        // The keys that need the keyboard's row are resolved at it: where its row is drawn now, once it was drawn.
        const bool cursorRow = mCursorStartId != 0 ? rowId == mCursorStartId : index == mCursor;
        const bool waiting = mPendingKey == pending_key::LEFT || mPendingKey == pending_key::RIGHT ||
          mPendingKey == pending_key::ENTER || mPendingKey == pending_key::OPEN;
        if (cursorRow && waiting) {
            resolve_key(index, row);
        }
        if (index == mCursor) {
            mCursorDrawn = index;
            mCursorDrawnId = rowId;
        }

        // A row's hint shows while the pointer rests on its trailing parts (what a badge or the change dot means).
        if ((!row.hint.empty() || !row.openHint.empty()) && !renaming && item.hovered()) {
            const ImVec2 pointer = ImGui::GetIO().MousePos;
            const rect trailing = trailing_of(parts, bounds);
            const math::vec2 at(pointer.x, pointer.y);
            const bool open = !row.openHint.empty() && parts.open.contains(at);
            if ((open || (!row.hint.empty() && (row.heading || trailing.contains(at) || status.contains(at)))) &&
                detail::tooltip_due(ImGuiHoveredFlags_None)) {
                show_tooltip(open ? row.openHint : row.hint);
            }
        }

        // Paint. One dim rule (3.16.12): a dimmed row's name and icon, every paint of the icon, in DIMMED_TEXT. A row
        // being carried keeps its look at rest: the held fill it would keep for the whole drag reads as a dark hole in
        // the tree (3.16.12, the v9 images).
        item_state_flags shown = item.look();
        if (mDragging && identity == mDragKey) {
            shown = shown & ~(item_state_flags::HOVERED | item_state_flags::HELD);
        }
        const detail::row_look look = detail::look_of_row(row.selected, shown, item.disabled());
        colour_token nameColour = colour_token::BODY_TEXT;
        if (row.heading) {
            nameColour = colour_token::STRONG;
        } else if (row.dimmed) {
            nameColour = colour_token::DIMMED_TEXT;
        }
        const colour_token name = look.ink(nameColour);
        item.describe(look.fill, look.line, name, role);
        if (item.visible()) {
            const painter paint = item.paint();
            const f32 radius = tokens.px(metric::RADIUS_FIELD);
            paint.fill(parts.fill, look.fill, radius);
            if (look.line != colour_token::CLEAR) {
                paint.stroke(parts.fill, look.line, radius);
            }
            if (!row.openHint.empty()) {
                const f32 size = tokens.px(metric::ICON);
                const math::vec2 corner(parts.open.min.x, centre_in(bounds.min.y, bounds.height(), size));
                paint.icon(CHEVRON_ICON, corner, size, look.ink(colour_token::BODY_TEXT), icon_turn::QUARTER);
            }
            if (row.hasChildren) {
                const f32 size = tokens.px(metric::ICON_TINY);
                const math::vec2 corner(parts.chevron.min.x, centre_in(bounds.min.y, bounds.height(), size));
                const icon_turn turn = row.expanded ? icon_turn::NONE : icon_turn::QUARTER;
                paint.icon(CHEVRON_ICON, corner, size, look.ink(colour_token::MUTED), turn);
            }
            if (!row.icon.empty()) {
                const bool wholeInk = (look.selected || row.dimmed) && !look.disabled;
                if (wholeInk && paint.draw_list() != nullptr) {
                    // Every paint of the icon in one ink, its own token paints included: the selected family's (an
                    // accent prefab icon would not read on the selected fill) or the dimmed one (a coloured icon dims
                    // with its name), 3.16.12.
                    const theme_colour ink = tokens.colour(look.ink(row.dimmed ? colour_token::DIMMED_TEXT :
                      colour_token::BODY_TEXT));
                    (void) kit.icons().draw(
                      *paint.draw_list(),
                      row.icon,
                      parts.icon.min,
                      parts.icon.width(),
                      ink,
                      tokens,
                      icon_tint::CALLER
                    );
                } else {
                    paint.icon(row.icon, parts.icon.min, parts.icon.width(), look.ink(colour_token::BODY_TEXT));
                }
            }
            if (!renaming) {
                paint.text_in(role, parts.name, name, row.name);
                if (!status.empty()) {
                    const widget_options marker = {
                      .kind = widget_kind::DOT, .interactive = false, .hoverable = false, .focusable = false,
                    };
                    const layout_guard layout;
                    widget_scope dotItem(row.nameDotKey, status, marker);
                    draw(dotItem, dot_props{.colour = colour_token::PLAY, .diameter = metric::STATUS_DOT});
                }
                const colour_token badge = look.ink(colours_of(row.badgeTone).text);
                if (!row.badgeIcon.empty()) {
                    paint.icon(row.badgeIcon, parts.badgeIcon.min, parts.badgeIcon.width(), badge);
                }
                if (!row.badge.empty()) {
                    paint.text_in(type_role::BODY, parts.badge, badge, row.badge);
                }
                if (!row.count.empty()) {
                    paint.text_in(type_role::BODY, parts.count, look.ink(colour_token::MUTED), row.count);
                }
                if (row.pinned) {
                    paint.icon("persist.pin", parts.pin.min, parts.pin.width(), look.ink(colour_token::PERSIST));
                }
                if (row.changed) {
                    paint.dot(parts.dot.centre(), parts.dot.width(), look.ink(colour_token::PLAY));
                }
            }
            detail::focus_ring(paint, shown, parts.fill, radius);
        }

        if (renaming) {
            // The field starts GAP_ICON_TEXT after the icon's column (the chevron's without one), where its edge does
            // not touch the icon, and covers the trailing parts; its text starts a field's padding further on.
            text_field_props field = {};
            field.role = type_role::BODY;
            field.height = field_height::SMALL;
            field.takeFocus = mRenameStart;
            const f32 lead = parts.name.min.x - tokens.px(metric::GAP_ROW) + tokens.px(metric::GAP_ICON_TEXT);
            const f32 left = std::max(parts.fill.min.x, lead);
            const rect area{math::vec2(left, bounds.min.y), math::vec2(std::max(left, parts.fill.max.x), bounds.max.y)};
            const layout_guard layout;
            mEvents.rename = text_field(RENAME_KEY, *mRenameText, field, area);
        }
        mPreviousRow = index;
        mPreviousSelected = row.selected;
    }

    std::optional<usize> tree_view::drag_source() const noexcept {
        if (!mDragging || mDragSource == NO_VIEW_ROW) {
            return std::nullopt;
        }
        return mDragSource;
    }

    std::optional<u64> drop_tree_row(u32 source, const rect &area) {
        if (source == 0 || is_disabled()) {
            return std::nullopt;
        }
        const auto payload = payload_of(source);
        const ImVec2 least(area.min.x, area.min.y);
        const ImVec2 most(area.max.x, area.max.y);
        if (!payload || !ImGui::IsMouseHoveringRect(least, most) || !window_takes_drop()) {
            return std::nullopt;
        }
        kit_context &kit = require_kit();
        const painter paint(*ImGui::GetWindowDrawList(), kit);
        paint.stroke(area, colour_token::DROP_LINE, kit.tokens().px(metric::RADIUS_FIELD));
        if (!mouse_released(mouse_button::LEFT)) {
            return std::nullopt;
        }
        focus_window();
        return payload->key;
    }

    std::optional<u64> tree_view::drag_key() const noexcept {
        if (!mDragging || !mProps.keyed) {
            return std::nullopt;
        }
        return mDragKey;
    }

    bool tree_view::has_keyboard() const {
        if (mFrame == nullptr || mDisabled || mRenameRow != NO_VIEW_ROW || !detail::has_focus(*mFrame)) {
            return false;
        }
        // A text field being edited inside the view keeps its keys.
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        return context.ActiveId == 0 || context.InputTextState.ID != context.ActiveId;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void tree_view::begin_rows() {
        mStepped = true;
        if (mFrame == nullptr || !mFrame->visible) {
            return;
        }
        const usize rows = mProps.rows;

        // The keyboard's row from the last frame, held to the rows there are now, and the id its row had there: a keyed
        // tree finds it by that id where it is drawn now.
        const i64 stored = detail::read_state(*mFrame, TREE_VIEW_CURSOR_STATE, -1);
        if (stored >= 0 && rows > 0) {
            const usize row = static_cast<usize>(stored);
            mCursor = std::min(row, rows - 1);
            mCursorStartId = row < rows ? detail::read_id_state(*mFrame, TREE_VIEW_CURSOR_ID_STATE) : 0;
        }
        mCursorStart = mCursor;
        mNavPending = detail::read_state(*mFrame, TREE_VIEW_NAV_STATE, 0) != 0;
        mNavSeen = detail::read_id_state(*mFrame, TREE_VIEW_NAV_SEEN_STATE);

        if (mRenameRow != NO_VIEW_ROW && mRenameRow >= rows) {
            // The row went away under the rename: it ends, as Escape would end it.
            mEvents.rename.cancelled = true;
            mRenameRow = NO_VIEW_ROW;
            mRenameText = nullptr;
        }
        if (mRenameRow != NO_VIEW_ROW && mRenameStart) {
            mReveal = mRenameRow;
        }
        if (mReveal != NO_VIEW_ROW) {
            // A row of this frame's: nothing to follow.
            mCursor = mReveal;
            mCursorStart = mReveal;
            mCursorStartId = 0;
            detail::scroll_to_row(*mFrame, mReveal);
        }
        read_keys();

        // These rows are drawn wherever the view is scrolled: the keyboard's row (ImGui's focus stays alive on it),
        // the renamed row (its field keeps its edit) and the dragged row (ImGui cancels a drag whose source is not
        // submitted). Then the rows that say whether the row before them is their parent: the one after the keyboard's
        // for Right, the one after the row under the pointer during a drag, the one after a previewed drop's.
        detail::include_row(*mFrame, mCursor);
        detail::include_row(*mFrame, mRenameRow);
        detail::include_row(*mFrame, mDragSource);
        if (mPendingKey == pending_key::RIGHT && mCursor != NO_VIEW_ROW) {
            detail::include_row(*mFrame, mCursor + 1);
        }
        if (mDragging) {
            const f32 pointer = ImGui::GetIO().MousePos.y - mFrame->window->DC.CursorPos.y;
            if (std::isfinite(pointer) && pointer >= 0.0f) {
                const f64 under = std::floor(static_cast<f64>(pointer) / static_cast<f64>(mFrame->rowHeight));
                if (under + 1.0 < static_cast<f64>(rows)) {
                    detail::include_row(*mFrame, static_cast<usize>(under) + 1);
                }
            }
        }
        if (mPreviewing && mPreviewPlace == drop_place::AFTER) {
            detail::include_row(*mFrame, mPreviewRow + 1);
        }
    }

    void tree_view::read_keys() {
        if (mDisabled || !detail::has_focus(*mFrame) || mRenameRow != NO_VIEW_ROW) {
            return;
        }
        // Every key is claimed each frame the view has the keyboard, pressed or not, so the routes stay its own.
        const bool up = tree_key(ImGuiKey_UpArrow);
        const bool upShift = tree_key(ImGuiMod_Shift | ImGuiKey_UpArrow);
        const bool down = tree_key(ImGuiKey_DownArrow);
        const bool downShift = tree_key(ImGuiMod_Shift | ImGuiKey_DownArrow);
        const bool home = tree_key(ImGuiKey_Home);
        const bool homeShift = tree_key(ImGuiMod_Shift | ImGuiKey_Home);
        const bool end = tree_key(ImGuiKey_End);
        const bool endShift = tree_key(ImGuiMod_Shift | ImGuiKey_End);
        const bool pageUp = tree_key(ImGuiKey_PageUp);
        const bool pageUpShift = tree_key(ImGuiMod_Shift | ImGuiKey_PageUp);
        const bool pageDown = tree_key(ImGuiKey_PageDown);
        const bool pageDownShift = tree_key(ImGuiMod_Shift | ImGuiKey_PageDown);
        const bool left = tree_key(ImGuiKey_LeftArrow);
        const bool right = tree_key(ImGuiKey_RightArrow);
        const bool enterMain = tree_key(ImGuiKey_Enter);
        const bool enterKeypad = tree_key(ImGuiKey_KeypadEnter);
        const bool enter = enterMain || enterKeypad;
        const bool open = tree_key(ImGuiMod_Ctrl | ImGuiKey_Enter);
        const usize rows = mProps.rows;
        if (rows == 0) {
            return;
        }

        const usize from = mCursor;
        const bool none = from == NO_VIEW_ROW;
        // The rows above firstKeyRow (a heading) are the pointer's alone: no key moves onto them, and with no row at or
        // below it (a collapsed heading) no key moves at all.
        const usize lowest = mProps.firstKeyRow;
        const bool movable = lowest < rows;
        // A page is the rows the window shows less one, and at least one row: a window shorter than three rows moves
        // one. Counted in floating point, so a window shorter than a row cannot wrap the count below zero.
        const f32 visible = mFrame->window->InnerRect.GetHeight();
        const f32 shown = std::floor(std::max(0.0f, visible) / mFrame->rowHeight);
        mPage = shown > 2.0f ? static_cast<usize>(shown) - 1 : 1;
        key_move move = key_move::NONE;
        usize target = NO_VIEW_ROW;
        bool extend = false;
        if (up || upShift) {
            move = key_move::UP;
            extend = upShift;
        } else if (down || downShift) {
            move = key_move::DOWN;
            extend = downShift;
        } else if (home || homeShift) {
            target = lowest;
            extend = homeShift;
        } else if (end || endShift) {
            target = rows - 1;
            extend = endShift;
        } else if (pageUp || pageUpShift) {
            move = key_move::PAGE_UP;
            extend = pageUpShift;
        } else if (pageDown || pageDownShift) {
            move = key_move::PAGE_DOWN;
            extend = pageDownShift;
        }
        if (!movable) {
            move = key_move::NONE;
            target = NO_VIEW_ROW;
        }
        if (move != key_move::NONE) {
            // Without a keyboard row any move starts at the first row; with one it is made from where that row was
            // drawn, and again from where it is drawn now if rows above it came or went (follow_cursor).
            mKeyMove = none ? key_move::NONE : move;
            target = none ? lowest : move_target(from);
        }
        mKeyExtend = extend && mProps.multiSelect;
        if (target != NO_VIEW_ROW) {
            move_cursor(target, mKeyExtend);
            return;
        }
        if (none) {
            return;
        }
        if (left) {
            mPendingKey = pending_key::LEFT;
        } else if (right) {
            mPendingKey = pending_key::RIGHT;
        } else if (open) {
            mPendingKey = pending_key::OPEN;
        } else if (enter) {
            mPendingKey = pending_key::ENTER;
        }
    }

    usize tree_view::move_target(usize from) const noexcept {
        const usize last = mProps.rows > 0 ? mProps.rows - 1 : 0;
        const usize start = std::min(from, last);
        // Up and Page Up stop at firstKeyRow; from a row above it (a heading the pointer chose) they stay.
        const usize lowest = std::min(mProps.firstKeyRow, last);
        switch (mKeyMove) {
            case key_move::UP:
                return start > lowest ? start - 1 : start;
            case key_move::DOWN:
                return start >= last ? last : start + 1;
            case key_move::PAGE_UP:
                if (start <= lowest) {
                    return start;
                }
                return start - lowest < mPage ? lowest : start - mPage;
            case key_move::PAGE_DOWN:
                // Measured from the end, so a page never wraps past the last row.
                return last - start < mPage ? last : start + mPage;
            default:
                return start;
        }
    }

    void tree_view::move_cursor(usize target, bool extend) {
        mCursor = target;
        mEvents.select = tree_select{target, extend ? select_mode::RANGE : select_mode::REPLACE};
        detail::include_row(*mFrame, target);
        detail::scroll_to_row(*mFrame, target);
        mNavPending = true;
    }

    void tree_view::follow_cursor(usize index) {
        if (mKeyMove != key_move::NONE) {
            // The key's move was made from where the row was: it is made again from where the row is.
            move_cursor(move_target(index), mKeyExtend);
        } else if (mCursor == mCursorStart) {
            mCursor = index;
        }
        mCursorStart = index;
    }

    void tree_view::resolve_key(usize index, const tree_row &row) {
        const pending_key key = mPendingKey;
        mPendingKey = pending_key::NONE;
        if (key == pending_key::OPEN) {
            if (!row.openHint.empty()) {
                mEvents.open = index;
            }
            return;
        }
        if (key == pending_key::ENTER) {
            mEvents.activate = index;
            return;
        }
        if (key == pending_key::LEFT) {
            if (row.hasChildren && row.expanded) {
                mEvents.toggle = tree_toggle{index, false};
            } else if (row.parent != NO_VIEW_ROW && row.parent < mProps.rows && row.parent >= mProps.firstKeyRow) {
                move_cursor(row.parent, false);
            }
            return;
        }
        if (!row.hasChildren) {
            return;
        }
        if (!row.expanded) {
            mEvents.toggle = tree_toggle{index, true};
        } else if (index + 1 < mProps.rows) {
            // Pre-order: an expanded row's first child is the row after it, when that row names it as its parent (a
            // filter may hide every child of a row it shows expanded).
            mPendingKey = pending_key::FIRST_CHILD;
            mPendingRow = index;
        }
    }

    void tree_view::resolve_conversion(usize index, const tree_row &row, bool dragged) {
        const usize parent = mConvertRow;
        mConvertRow = NO_VIEW_ROW;
        if (row.parent != parent) {
            // The expanded row shows none of its children here (a filter hid them): the drop stays after it.
            return;
        }
        if (dragged || !has_flag(row.drops, tree_drop_flags::BEFORE)) {
            // Before the dragged row itself, or before a first child that refuses rows beside it: no drop there.
            mMarker = {};
            mMarkerInside = false;
            if (mConvertForDrop) {
                mDropTarget = NO_VIEW_ROW;
                mDropDelivered = false;
            }
            return;
        }
        // Before the first child: the line at the parent's bottom, one depth further in.
        mMarker = marker_of(mConvertFill, mConvertDepth, drop_place::AFTER, mFrame->kit->tokens());
        mMarkerInside = false;
        if (mConvertForDrop) {
            mDropTarget = index;
            mDropPlace = drop_place::BEFORE;
        }
    }

    void tree_view::place_marker(usize index, const tree_row &row, const rect &fill, drop_place place) {
        mMarker = marker_of(fill, row.depth, place, mFrame->kit->tokens());
        mMarkerInside = place == drop_place::INSIDE;
        mMarkerBelowRow = NO_VIEW_ROW;
        // Which fills the marker lies over, for its ink: the row's own for an outline; for a line on a row's top, the
        // row above (drawn just before it, when it shows) and the row; on its bottom, the row and the one after it,
        // known once that one is drawn (none drawn: the area below the rows).
        if (place == drop_place::INSIDE) {
            mMarkerAbove = row.selected;
            mMarkerBelow = row.selected;
        } else if (place == drop_place::BEFORE) {
            mMarkerAbove = index > 0 && mPreviousRow == index - 1 && mPreviousSelected;
            mMarkerBelow = row.selected;
        } else {
            mMarkerAbove = row.selected;
            mMarkerBelow = false;
            mMarkerBelowRow = index + 1 < mProps.rows ? index + 1 : NO_VIEW_ROW;
        }
    }

    void tree_view::place_end_marker(const rect &area, const token_set &tokens) {
        mMarker = end_marker(area, tokens);
        mMarkerInside = false;
        mMarkerBelowRow = NO_VIEW_ROW;
        // Over the last row's bottom, when it was the row drawn last, and the empty area below it.
        mMarkerAbove = mProps.rows > 0 && mPreviousRow == mProps.rows - 1 && mPreviousSelected;
        mMarkerBelow = false;
    }

    void tree_view::paint_marker(const painter &paint) const {
        // The ink of what the marker lies over (3.16.12): ACCENT_TEXT on a selected row's fill, where accent may not
        // show (High contrast's accent is its accentSoft), DROP_LINE elsewhere. A line on the border of two rows is
        // drawn half in each one's ink.
        const token_set &tokens = mFrame->kit->tokens();
        const colour_token above = mMarkerAbove ? colour_token::ACCENT_TEXT : colour_token::DROP_LINE;
        const colour_token below = mMarkerBelow ? colour_token::ACCENT_TEXT : colour_token::DROP_LINE;
        if (mMarkerInside) {
            const f32 thickness = tokens.px(metric::OVERLINE);
            const f32 radius = tokens.px(metric::RADIUS_FIELD);
            if (!mMarkerAbove) {
                paint.stroke(mMarker, above, radius, thickness);
                return;
            }
            // On a selected row the outline lies its own width inside the fill, which shows on both its sides: at the
            // fill's edge, against a panel the colour of its ink (High contrast's black), it only made the row look
            // smaller (3.16.12, the v9 images).
            paint.stroke(mMarker.inset(thickness, thickness), above, std::max(0.0f, radius - thickness), thickness);
            return;
        }
        if (above == below) {
            paint.fill(mMarker, above);
            return;
        }
        const f32 border = std::round(mMarker.centre().y);
        paint.fill(rect{mMarker.min, math::vec2(mMarker.max.x, border)}, above);
        paint.fill(rect{math::vec2(mMarker.min.x, border), mMarker.max}, below);
    }

    void tree_view::take_pointer(
      usize index,
      const tree_row &row,
      const tree_row_parts &parts,
      const widget_scope &item
    ) {
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        const ImGuiIO &io = context.IO;
        const math::vec2 down(io.MouseClickedPos[ImGuiMouseButton_Left].x, io.MouseClickedPos[ImGuiMouseButton_Left].y);
        const bool byKeyboard = context.NavActivateId == item.id();
        if (!byKeyboard && !row.openHint.empty() && parts.open.contains(down) &&
          (item.pressed() || ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))) {
            if (item.pressed() && parts.open.contains(math::vec2(io.MousePos.x, io.MousePos.y))) {
                mEvents.open = index;
            }
            return;
        }
        const bool onChevron = row.hasChildren && !byKeyboard && parts.chevron.contains(down);
        if (item.pressed()) {
            if (onChevron) {
                mEvents.toggle = tree_toggle{index, !row.expanded};
            } else {
                mEvents.select = tree_select{index, tree_view_mode_of(io, mProps.multiSelect)};
                mCursor = index;
            }
        }
        if (item.hovered() && !onChevron && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            mEvents.activate = index;
        }
        const ImVec2 rightDown = io.MouseClickedPos[ImGuiMouseButton_Right];
        if (item.hovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
            item.bounds().contains(math::vec2(rightDown.x, rightDown.y))) {
            mEvents.context = index;
            mEvents.contextAt = math::vec2(io.MousePos.x, io.MousePos.y);
        }
    }

    void tree_view::take_drag(usize index, const tree_row &row, u64 identity) {
        if (!mProps.dragDrop || !row.draggable) {
            return;
        }
        // No preview tooltip of ImGui's own: the kit's tooltip shows the row's name at the pointer.
        if (!ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)) {
            return;
        }
        drag_payload payload = {};
        payload.key = identity;
        payload.view = mId;
        payload.row = static_cast<u32>(std::min<usize>(index, std::numeric_limits<u32>::max()));
        // Rewritten each frame: the row it is drawn at now is where the next frame looks for it first.
        (void) ImGui::SetDragDropPayload(DRAG_PAYLOAD, &payload, sizeof(payload), ImGuiCond_Always);
        show_tooltip(row.name);
        ImGui::EndDragDropSource();
        mDragging = true;
        mDragKey = identity;
        mDragSource = index;
        mDragSeen = true;
    }

    void tree_view::take_drop(usize index, const tree_row &row, const tree_row_parts &parts) {
        if (!mDragging || row.drops == tree_drop_flags::NONE) {
            return;
        }
        if (!ImGui::BeginDragDropTarget()) {
            return;
        }
        const rect &fill = parts.fill;
        const f32 share = (ImGui::GetIO().MousePos.y - fill.min.y) / std::max(1.0f, fill.height());
        if (const std::optional<drop_place> place = place_of(share, row.drops); place.has_value()) {
            constexpr ImGuiDragDropFlags ACCEPT = ImGuiDragDropFlags_AcceptBeforeDelivery |
              ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload(DRAG_PAYLOAD, ACCEPT); payload != nullptr) {
                mDropTarget = index;
                mDropPlace = *place;
                mDropDelivered = payload->IsDelivery();
                place_marker(index, row, fill, *place);
                // After an expanded row that takes children the drop goes before its first child, which the next row
                // is only when it names this row as its parent: decided as it is drawn (resolve_conversion).
                const bool convertible = *place == drop_place::AFTER && opens_onto_children(row);
                mConvertRow = convertible && index + 1 < mProps.rows ? index : NO_VIEW_ROW;
                mConvertFill = fill;
                mConvertDepth = deeper(row.depth);
                mConvertForDrop = true;
            }
        }
        ImGui::EndDragDropTarget();
    }

    void tree_view::finish() {
        if (mFinished) {
            return;
        }
        mFinished = true;
        if (mFrame == nullptr || !mFrame->visible) {
            return;
        }
        if (mFrame->clipping) {
            // The caller stopped before the last run: the clipper ends and puts the layout below the rows.
            mFrame->clipper.End();
            mFrame->clipping = false;
        }
        // A key whose row was not drawn does nothing; a drop after an expanded row whose next row was not drawn stays
        // after it.
        mPendingKey = pending_key::NONE;
        mConvertRow = NO_VIEW_ROW;
        kit_context &kit = *mFrame->kit;
        const token_set &tokens = kit.tokens();

        // The area below the rows: a click there clears the selection, the right button asks for the view's menu, and
        // a row dropped there goes to the end.
        const rect area = detail::area_below_rows(*mFrame, mFrame->rowHeight);
        widget_options options = {};
        options.kind = widget_kind::CUSTOM;
        options.focusable = false;
        {
            const widget_scope below(TREE_VIEW_END_KEY, area, options);
            if (!below.disabled() && below.id() != 0) {
                const ImGuiContext &context = *ImGui::GetCurrentContext();
                const ImVec2 rightDown = context.IO.MouseClickedPos[ImGuiMouseButton_Right];
                if (below.pressed() && context.NavActivateId != below.id()) {
                    mEvents.select = tree_select{NO_VIEW_ROW, select_mode::CLEAR};
                }
                if (below.hovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
                    area.contains(math::vec2(rightDown.x, rightDown.y))) {
                    mEvents.context = NO_VIEW_ROW;
                    mEvents.contextAt = math::vec2(context.IO.MousePos.x, context.IO.MousePos.y);
                }
                if (mDragging && ImGui::BeginDragDropTarget()) {
                    constexpr ImGuiDragDropFlags ACCEPT = ImGuiDragDropFlags_AcceptBeforeDelivery |
                      ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
                    if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload(DRAG_PAYLOAD, ACCEPT);
                        payload != nullptr) {
                        place_end_marker(area, tokens);
                        mDropTarget = NO_VIEW_ROW;
                        mDropPlace = drop_place::END;
                        mDropDelivered = payload->IsDelivery();
                    }
                    ImGui::EndDragDropTarget();
                }
            }
        }
        // A drop names the dragged row where this frame drew it; a keyed row not drawn this frame (gone, or moved out
        // of the rows drawn) drops nothing rather than another row.
        if (mDropDelivered && mDragSeen && mDragSource != NO_VIEW_ROW) {
            mEvents.drop = tree_drop{mDragSource, mDropTarget, mDropPlace};
        }

        if (mPreviewing && mPreviewPlace == drop_place::END && !mDragging) {
            place_end_marker(area, tokens);
        }

        // The drop marker, over every row.
        if (!mMarker.empty() && mFrame->window != nullptr) {
            paint_marker(painter(*mFrame->window->DrawList, kit));
        }

        if (mStepped) {
            const i64 cursor = mCursor == NO_VIEW_ROW ? -1 : static_cast<i64>(mCursor);
            detail::write_state(*mFrame, TREE_VIEW_CURSOR_STATE, cursor);
            detail::write_id_state(*mFrame, TREE_VIEW_CURSOR_ID_STATE, mCursorDrawn == mCursor ? mCursorDrawnId : 0);
            detail::write_state(*mFrame, TREE_VIEW_NAV_STATE, mNavPending ? 1 : 0);
            detail::write_id_state(*mFrame, TREE_VIEW_NAV_SEEN_STATE, ImGui::GetCurrentContext()->NavId);
        }
    }
}
