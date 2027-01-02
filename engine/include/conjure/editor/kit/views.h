#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/widget.h"

#include "conjure/core/api.h"
#include "conjure/core/enum_flags.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// The kit's data views (docs/design/04b_editor_widget_kit.md 3.16.5): the tree view (the hierarchy), the grid view
// (thumbnails), the list view (the console's log lines and the history's entries), the table view (the Persist table)
// and the empty state.
//
// A view is a scope that opens a scrolling child window of its own and submits only the rows the window shows, through
// ImGui's list clipper, so its cost per frame does not grow with the rows it does not show (3.16.10: the hierarchy's
// tree under 0.15 ms at any entity count). The caller owns the data: it tells the view how many rows there are and
// draws the rows the view asks for, by index, in a loop that mirrors the clipper:
//
//   kit::tree_view tree("tree", {.rows = rows.size(), .multiSelect = true, .dragDrop = true});
//   while (tree.step()) {
//       for (usize index = tree.first(); index < tree.last(); ++index) {
//           tree.row(index, {.name = names[index], .icon = "entity.prefab", .depth = depths[index], ...});
//       }
//   }
//   const kit::tree_view_events &events = tree.events();    // what the user asked for: the caller applies it
//
// A view never changes the data: a click, a key, a drop or a rename comes back as an event, and the caller changes its
// selection, expansion or hierarchy and shows the result in the next frame. Rows are keyed by their index, so their
// ImGui ids are stable while the rows are, and unique in the view; a keyed tree (tree_view_props::keyed) keys its rows
// by the caller's own identity instead, so a drag, the keyboard's row and a rename follow their row when rows above it
// come or go during the gesture (an AI client's edit, a spawn in play).
//
// Rows are drawn by the kit alone, through widget_scope and the painter, and recorded in the frame record (TREE_ROW,
// LOG_ROW, HISTORY_ROW, TABLE_ROW and TABLE_HEADER items, the view itself a CONTAINER keyed as the view). A row is a
// ghost (3.16.2, the one state rule): clear at rest, GHOST_HOVERED under the pointer and GHOST_HELD pressed, as a popup
// list's rows; a selected row is ACCENT_SOFT, SELECTED_HOVERED and SELECTED_HELD with everything on it in ACCENT_TEXT,
// the one ink that family keeps readable (3.16.12); the keyboard's row shows the focus ring. A faint text turns muted
// on a stepped fill, which faint does not read on. Inside a disabled_scope a view's rows take no hover and draw in
// DISABLED_TEXT.
//
// Every view scrolls under the kit's overlay scrollbar (3.16.12): its rows keep the view's whole width, and the bar
// lies over their right edge, clear of the hover padding of a dock splitter or a floating panel's border at a panel's
// edge, takes the pointer over its whole width, and is hidden at rest (it shows while the pointer is over the view or
// the view scrolls, then lingers and fades). The wheel scrolls the view anywhere over it.
//
// Main thread, inside an ImGui frame and window, with a current kit context. Steady frames allocate nothing.

namespace conjure::editor::kit {

    namespace detail {
        struct view_frame;
    }

    /*-----------------------------------------------------------------------*/
    // Metrics

    /// <summary>
    /// "No row": an index past every row (a click on the empty area below the rows, a drop at the end).
    /// </summary>
    inline constexpr usize NO_VIEW_ROW = ~static_cast<usize>(0);

    /// <summary>
    /// How far a row's fill lies inside the view's sides, in pixels at 100 % (the mockup's selected tree row spans x 4
    /// to 258 in the 262 px hierarchy).
    /// </summary>
    inline constexpr f32 VIEW_ROW_INSET = 4.0f;

    /// <summary>
    /// How far a row's trailing parts end inside its fill, in pixels at 100 %.
    /// </summary>
    inline constexpr f32 VIEW_ROW_PADDING = 8.0f;

    /// <summary>
    /// The least width a table column keeps when the user narrows it, and the least a FILL column (or a log's message)
    /// keeps when the user widens another, in pixels at 100 %.
    /// </summary>
    inline constexpr f32 TABLE_MIN_COLUMN = 24.0f;

    /// <summary>
    /// An empty state's icon, in pixels at 100 %.
    /// </summary>
    inline constexpr f32 EMPTY_STATE_ICON = 24.0f;

    /// <summary>
    /// A size in pixels at 100 % at the tokens' scale, rounded to a whole pixel (the views' constants above).
    /// </summary>
    [[nodiscard]] CONJURE_API f32 view_px(f32 base, const token_set &tokens) noexcept;

    /*-----------------------------------------------------------------------*/
    // Tree view

    /// <summary>
    /// Where a tree row takes a dragged row: BEFORE or AFTER it (a sibling) and INSIDE it (a child). NONE refuses it
    /// (the dragged row's own descendants, which a drop would put inside themselves); INSIDE alone is the scene's root,
    /// which has no siblings.
    /// </summary>
    enum class tree_drop_flags : u8 {
        NONE = 0,
        BEFORE = 1 << 0,
        AFTER = 1 << 1,
        INSIDE = 1 << 2,
        ALL = BEFORE | AFTER | INSIDE
    };
    CONJURE_ENUM_FLAGS(tree_drop_flags);

    /// <summary>
    /// One row of a tree (3.16.3, .hr): 22 tall, indented VIEW_ROW_INSET plus TREE_INDENT_BASE plus TREE_INDENT per
    /// depth; a 10 px chevron (or its space), the 14 px type icon, the name, then the trailing parts right-aligned: a
    /// badge (an 11 px icon and a text in its tone: "cannot be applied"), a count (muted: "64", a child count), the
    /// 11 px pin in persist and the 6 px change dot in play. A slot whose data the caller does not have is left empty;
    /// with 'markers' the pin's and the dot's columns are kept even when empty, so a tree's pins and dots line up down
    /// its rows (the Hierarchy in play). A dimmed row draws its name and its icon, every paint of it, in DIMMED_TEXT
    /// (3.16.12: one dim rule, the icon at 3:1 or more).
    /// </summary>
    struct tree_row {
        std::string_view name = {};
        std::string_view icon = {};             // the type icon ("entity.camera"); empty: none, the name moves left
                                                // unless iconSpace keeps the icon's column
        std::string_view badge = {};            // trailing text in the badge's tone
        std::string_view badgeIcon = {};        // the badge's leading icon ("persist.pin"); empty: none
        std::string_view count = {};            // trailing muted text
        std::string_view hint = {};             // tooltip on trailing parts, or anywhere on a heading
                                                // (what a badge or the change dot means); empty: none
        u64 key = 0;                            // a keyed tree's identity of the row (the entity's packed id), unique
                                                // in the view; unused unless tree_view_props::keyed
        tone badgeTone = tone::PERSIST;         // the badge's colour: the tone's text
        usize parent = NO_VIEW_ROW;             // the parent row's index (NO_VIEW_ROW at the top): Left moves there,
                                                // and Right and a drop after an expanded row go to the row after it
                                                // only when that row names this one as its parent
        tree_drop_flags drops = tree_drop_flags::ALL;   // where a dragged row may go (dragDrop)
        u16 depth = 0;
        bool hasChildren = false;               // shows the chevron
        bool expanded = false;                  // the chevron points down (right while collapsed)
        bool selected = false;
        bool heading = false;                   // the root row: HEADING in strong
        bool dimmed = false;                    // a disabled entity: its name and icon in DIMMED_TEXT (muted on a
                                                // stepped fill)
        bool changed = false;                   // the change dot
        bool pinned = false;                    // a filled persist.pin (ICON_STATUS) in persist, in its own column
        bool markers = false;                   // keep the pin's and the dot's columns even when they are empty
        bool draggable = true;                  // false: never picked up (the scene's root row)
        bool iconSpace = false;                 // without an icon, keep its column so the name lines up with its
                                                // siblings' (an entity of no particular type)
        std::string_view nameDotKey = {};       // status dot after the name, separate from the Play marker columns
        std::string_view payload = {};          // external drag, shared with table rows and grid tiles
        std::string_view openHint = {};         // nonempty adds a separate right arrow (Ctrl+Enter)
    };

    /// <summary>
    /// Where the parts of a tree row land, each empty when the row has no such part. 'fill' is the row's fill and
    /// focus ring, inset VIEW_ROW_INSET from the row's sides; 'chevron' is also the area a click toggles the row in.
    /// With tree_row::markers or tree_row::pinned, 'pin' and 'dot' are their reserved columns whether or not the row
    /// draws them.
    /// </summary>
    struct tree_row_parts {
        rect fill = {};
        rect chevron = {};
        rect icon = {};
        rect name = {};
        rect badgeIcon = {};
        rect badge = {};
        rect count = {};
        rect pin = {};
        rect dot = {};
        rect open = {};

        [[nodiscard]] bool operator==(const tree_row_parts &) const = default;
    };

    /// <summary>
    /// Places a tree row's parts in its rectangle 'area' (the view's whole width by ROW): the chevron at the row's
    /// indent, the icon GAP_ROW after it (or its empty column with iconSpace), the name GAP_ROW after that; from the
    /// fill's end less VIEW_ROW_PADDING leftwards the dot, GAP_CHECK, the count, GAP_ROW, the badge's text,
    /// GAP_ICON_TEXT and its icon, and GAP_ROW before the name's end. With 'markers' the end starts with the dot's
    /// column (DOT), GAP_CHECK and the pin's column (ICON_STATUS), both kept when empty, then GAP_ICON_TEXT before the
    /// count; without it a pinned row keeps the same two columns (the dot's drawn only when changed), so its pin sits
    /// left of the dot with GAP_CHECK between, and a row with neither is laid out as it was before pins. The trailing
    /// parts keep their measured widths and the name takes what is left (an ellipsis where it does not fit). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API tree_row_parts arrange_tree_row(
      const tree_row &row,
      const rect &area,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// How a click (or a key) asks the selection to change: REPLACE (a plain click, a key), TOGGLE (Ctrl+click),
    /// RANGE (Shift+click or Shift with a key: from the caller's anchor to the row), RANGE_ADD (Ctrl+Shift+click: the
    /// range added to the selection) and CLEAR (a click on the empty area below the rows).
    /// </summary>
    enum class select_mode : u8 {
        REPLACE = 0,
        TOGGLE,
        RANGE,
        RANGE_ADD,
        CLEAR
    };

    /// <summary>
    /// "replace", "toggle", "range", "range_add", "clear"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(select_mode mode) noexcept;

    /// <summary>
    /// Where a dragged row goes relative to the row it was dropped on: BEFORE or AFTER it (a sibling) or INSIDE it (a
    /// child); END is the empty area below the rows (the target is NO_VIEW_ROW).
    /// </summary>
    enum class drop_place : u8 {
        BEFORE = 0,
        AFTER,
        INSIDE,
        END
    };

    /// <summary>
    /// "before", "after", "inside", "end"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(drop_place place) noexcept;

    /// <summary>
    /// A selection change the view asks for.
    /// </summary>
    struct tree_select {
        usize row = NO_VIEW_ROW;
        select_mode mode = select_mode::REPLACE;

        [[nodiscard]] bool operator==(const tree_select &) const = default;
    };

    /// <summary>
    /// An expansion change the view asks for: a click on the chevron, Left or Right.
    /// </summary>
    struct tree_toggle {
        usize row = NO_VIEW_ROW;
        bool expand = false;

        [[nodiscard]] bool operator==(const tree_toggle &) const = default;
    };

    /// <summary>
    /// A row dropped on the view: the dragged row, the row it was dropped on (NO_VIEW_ROW for END) and where, both
    /// indices of the rows drawn in the frame of the drop.
    /// </summary>
    struct tree_drop {
        usize source = NO_VIEW_ROW;
        usize target = NO_VIEW_ROW;
        drop_place place = drop_place::BEFORE;

        [[nodiscard]] bool operator==(const tree_drop &) const = default;
    };

    /// <summary>
    /// What the user asked of a tree in one frame; each at most once a frame.
    /// </summary>
    struct tree_view_events {
        std::optional<tree_select> select = std::nullopt;
        std::optional<tree_toggle> toggle = std::nullopt;
        std::optional<usize> open = std::nullopt;       // the trailing arrow, independent of activation
        std::optional<usize> activate = std::nullopt;   // a double click or Enter on a row
        std::optional<usize> context = std::nullopt;    // the right button released where it went down: the row, or
                                                        // NO_VIEW_ROW below the rows (the caller opens its menu)
        math::vec2 contextAt = math::vec2(0.0f, 0.0f);  // where the right button was released for 'context', in
                                                        // screen pixels: where the caller's menu opens
        std::optional<tree_drop> drop = std::nullopt;
        edit_result rename = {};                        // the rename field's report (tree_view::rename)
    };

    /// <summary>
    /// A tree's rows and behaviour. 'size' follows ImGui's child sizes: 0 takes the space left in that direction, a
    /// negative value leaves that much of it.
    /// </summary>
    struct tree_view_props {
        usize rows = 0;
        math::vec2 size = math::vec2(0.0f, 0.0f);
        bool multiSelect = false;               // Ctrl and Shift ask for TOGGLE, RANGE and RANGE_ADD (false: REPLACE)
        bool dragDrop = false;                  // rows can be dragged and dropped on the view (reparenting)
        bool keyed = false;                     // each row's tree_row::key is its identity: its ImGui id, a drag, the
                                                // keyboard's row and a rename follow it to wherever it is drawn now
        usize firstKeyRow = 0;                  // the first row the keyboard moves to: Home, Up, Page Up and Left stop
                                                // there, so the rows above it (a heading, which selects nothing) take
                                                // the pointer alone
    };

    /// <summary>
    /// A virtualised tree (3.16.5): 22 px rows from the caller's flat, pre-order list of visible rows (the expansion
    /// and any filter are the caller's: it passes the rows that show, with their depths). It submits only the rows the
    /// window shows, plus the keyboard's cursor row, the row being renamed and the row being dragged, so the cost of a
    /// frame does not grow with the rows outside the view. Its rows run the view's whole width (their fills
    /// VIEW_ROW_INSET in from either side: 4 to 258 in the mockup's 262 px hierarchy): its scrollbar takes no gutter
    /// but lies over the rows at the view's right edge, its grab painted over them (3.16.12).
    ///
    /// - The pointer: a click selects (Ctrl toggles, Shift asks for a range, with multiSelect), a click on the chevron
    ///   toggles the row, a double click activates it, the right button opens the caller's menu (events().context), a
    ///   click below the rows clears the selection.
    /// - The keyboard, while the view has it: Up and Down move to the row above or below, Home and End to the first and
    ///   last row, Page Up and Page Down a page (each selecting it, or extending the range with Shift), Left collapses
    ///   an expanded row or moves to the parent, Right expands a collapsed row or moves to its first child (the row
    ///   after it, when that row names it as its parent), Enter activates. No move goes above firstKeyRow (Home goes
    ///   to it, Left on a row whose parent lies above it stays). The view claims these keys from ImGui's navigation
    ///   while it has the focus.
    /// - Drag and drop (dragDrop): a row dragged over another shows an insert line (2 px) before or after it at its
    ///   depth, or an outline around it for a drop inside, as far as the row's drops allow; the marker takes the ink of
    ///   the row it lies over, ACCENT_TEXT on a selected row's fill and DROP_LINE elsewhere, so a line on the border of
    ///   two rows is drawn half in each (3.16.12: it shows on High contrast's yellow selection); an outline on a
    ///   selected row lies its own width inside the row's fill, so the fill shows on both its sides (on High contrast's
    ///   yellow, an outline at the fill's edge only made the row look smaller); over the lower
    ///   part of an expanded row that takes children it shows the line before its first child (reported as BEFORE that
    ///   child) when the next row is that child, after the row otherwise (a filter hid its children); below the rows
    ///   it drops at the END. A row is never dropped on itself, and a row that is not draggable is never picked up.
    ///   The dragged row keeps its look at rest while it is carried (its held fill would leave a dark band for the
    ///   whole drag). preview_drop() shows a marker without a drag (the Widget gallery's sample).
    /// - Inline rename (rename()): the row's name becomes a text field through the kit's edit session, GAP_ICON_TEXT
    ///   after the type icon's column; Enter or a click elsewhere commits, Escape reverts (events().rename).
    /// - A row's hint shows in a tooltip while the pointer rests on its trailing parts.
    ///
    /// Inside a disabled_scope the view takes no pointer, no key and no drop. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API tree_view final {
        private:
            /// <summary>
            /// A key that waits for a row to be drawn, whose data it needs: LEFT, RIGHT and ENTER the keyboard's row,
            /// FIRST_CHILD the row after it (Right on an expanded row).
            /// </summary>
            enum class pending_key : u8 {
                NONE = 0,
                LEFT,
                RIGHT,
                ENTER,
                OPEN,
                FIRST_CHILD
            };

            /// <summary>
            /// A move of the keyboard's row relative to where it was, made from where the view last drew it and made
            /// again from where it is drawn now when rows above it came or went.
            /// </summary>
            enum class key_move : u8 {
                NONE = 0,
                UP,
                DOWN,
                PAGE_UP,
                PAGE_DOWN
            };

        private:
            detail::view_frame *mFrame = nullptr;
            tree_view_props mProps = {};
            tree_view_events mEvents = {};
            rect mLastFill = {};
            std::string *mRenameText = nullptr;
            usize mRenameRow = NO_VIEW_ROW;
            usize mReveal = NO_VIEW_ROW;            // a row reveal() asked for
            usize mCursor = NO_VIEW_ROW;            // the keyboard's row
            usize mCursorStart = NO_VIEW_ROW;       // the keyboard's row as the last frame left it
            usize mCursorDrawn = NO_VIEW_ROW;       // the row mCursorDrawnId belongs to
            usize mPage = 1;                        // the rows a Page Up or Down moves
            usize mPendingRow = NO_VIEW_ROW;        // FIRST_CHILD: the row whose child the next row may be
            usize mDragSource = NO_VIEW_ROW;        // the row being dragged from this view, where it was last drawn
            usize mDropTarget = NO_VIEW_ROW;        // where the dragged row would land if let go now
            usize mConvertRow = NO_VIEW_ROW;        // a drop after this expanded row may be before its first child
            usize mPreviewRow = NO_VIEW_ROW;        // preview_drop()'s row
            usize mMarkerBelowRow = NO_VIEW_ROW;    // the row under the marker's lower half, known once it is drawn
            usize mPreviousRow = NO_VIEW_ROW;       // the row drawn last
            u64 mDragKey = 0;                       // the dragged row's identity: its key (keyed) or its index
            drop_place mDropPlace = drop_place::BEFORE;
            drop_place mPreviewPlace = drop_place::BEFORE;
            rect mMarker = {};                      // the drop marker to paint over the rows (empty: none)
            rect mConvertFill = {};                 // the fill of mConvertRow
            u32 mId = 0;
            u32 mNavSeen = 0;                       // ImGui's focus as the last frame ended
            u32 mCursorStartId = 0;                 // the ImGui id of the keyboard's row as the last frame drew it
            u32 mCursorDrawnId = 0;                 // the ImGui id of the keyboard's row as this frame drew it
            u16 mConvertDepth = 0;
            pending_key mPendingKey = pending_key::NONE;
            key_move mKeyMove = key_move::NONE;
            bool mKeyExtend = false;                // the key move extends the range (Shift)
            bool mRenameStart = false;
            bool mStepped = false;
            bool mFinished = false;
            bool mDisabled = false;                 // inside a disabled_scope as the view opened
            bool mMarkerInside = false;             // the marker is an outline (INSIDE), not a line
            bool mMarkerAbove = false;              // the fill under the marker's upper half (an outline's row) is a
                                                    // selected row's: that half takes ACCENT_TEXT, not DROP_LINE
            bool mMarkerBelow = false;              // the same for the marker's lower half
            bool mPreviousSelected = false;         // the row drawn last is selected
            bool mNavPending = false;               // the keyboard moved the cursor: its row takes ImGui's focus
            bool mPreviewing = false;               // preview_drop() asked for a marker
            bool mDragging = false;                 // a row of this view is being dragged
            bool mDragSeen = false;                 // the dragged row was drawn this frame (mDragSource is current)
            bool mDropDelivered = false;            // the dragged row was let go over the spot in mDropTarget
            bool mConvertForDrop = false;           // mConvertRow is the drag's spot (false: the preview's)

        public:
            /// <summary>
            /// Opens the view's window at the layout cursor and reads the keyboard. Asserts without a key.
            /// </summary>
            tree_view(std::string_view key, const tree_view_props &props);

            /// <summary>
            /// Ends the rows (when the caller stopped early) and closes the view's window.
            /// </summary>
            ~tree_view();

            tree_view(const tree_view &) = delete;
            tree_view &operator=(const tree_view &) = delete;
            tree_view(tree_view &&) = delete;
            tree_view &operator=(tree_view &&) = delete;

        public:
            /// <summary>
            /// Scrolls the view so row 'row' shows (centred when it was outside) and makes it the keyboard's row: a
            /// selection made elsewhere (a pick in the Scene view). Before the first step(); nothing for NO_VIEW_ROW or
            /// a row past the end.
            /// </summary>
            void reveal(usize row);

            /// <summary>
            /// Shows row 'row' with a rename field over its name, editing 'text' (the caller's, kept across frames
            /// until events().rename reports it committed or cancelled). 'start' is true in the frame the rename
            /// begins: the field takes the keyboard with its text selected, and the row is revealed. Before the first
            /// step(), each frame of the rename, with the row's index in that frame (in a keyed tree the field is keyed
            /// by the row's key, so its edit goes on when rows above it come or go). A rename of a row past the end
            /// reports cancelled.
            /// </summary>
            void rename(usize row, std::string &text, bool start);

            /// <summary>
            /// Shows the marker of a drop at 'place' of row 'row' without a drag, as kit::state_preview_scope shows a
            /// state: the Widget gallery's sample of the look. INSIDE shows the row's outline; BEFORE and AFTER the
            /// insert line at the drop's depth (AFTER an expanded row, before its first child, as a drag shows it); END
            /// the line below the rows ('row' unused). A drag of a row shows its own marker instead, and nothing is
            /// reported. Before the first step(); nothing for a row past the end.
            /// </summary>
            void preview_drop(usize row, drop_place place);

            /// <summary>
            /// The next run of rows to draw: true while there is one (draw first() to last()), false once every shown
            /// row was drawn, when the view finishes its frame (the area below the rows, the drop marker).
            /// </summary>
            [[nodiscard]] bool step();

            /// <summary>
            /// The first row of the current run.
            /// </summary>
            [[nodiscard]] usize first() const noexcept;

            /// <summary>
            /// One past the last row of the current run.
            /// </summary>
            [[nodiscard]] usize last() const noexcept;

            /// <summary>
            /// Draws row 'index' of the current run (a TREE_ROW item keyed "row" under its index, or under its key in
            /// a keyed tree) and takes what the user did to it.
            /// </summary>
            void row(usize index, const tree_row &row);

            /// <summary>
            /// The row being dragged from this view, while one is: where the view last drew it (this frame's index once
            /// its row was drawn). In a keyed tree, mark the rows that may not take it by drag_key(), which rows coming
            /// or going above it do not change.
            /// </summary>
            [[nodiscard]] std::optional<usize> drag_source() const noexcept;

            /// <summary>
            /// The tree_row::key of the row being dragged from a keyed tree, while one is, known from construction:
            /// the caller marks the rows that may not take it (tree_row::drops NONE on its descendants) as it draws
            /// them. nullopt in a tree that is not keyed.
            /// </summary>
            [[nodiscard]] std::optional<u64> drag_key() const noexcept;

            /// <summary>
            /// Source for drop_tree_row. Only a keyed tree can send a row to a target outside the tree.
            /// </summary>
            [[nodiscard]] u32 source_id() const noexcept {
                return mProps.keyed ? mId : 0;
            }

            /// <summary>The last row's fill for a drop from another view.</summary>
            [[nodiscard]] rect last_fill() const noexcept {
                return mLastFill;
            }

            /// <summary>
            /// The keyboard's row (NO_VIEW_ROW before the view had one).
            /// </summary>
            [[nodiscard]] usize cursor() const noexcept {
                return mCursor;
            }

            /// <summary>
            /// True while the view has the keyboard, no rename is open and it is not disabled: the panel's own keys for
            /// the selection (Delete, F2) apply.
            /// </summary>
            [[nodiscard]] bool has_keyboard() const;

            /// <summary>
            /// What the user asked of the view this frame; complete once step() returned false.
            /// </summary>
            [[nodiscard]] const tree_view_events &events() const noexcept {
                return mEvents;
            }

        private:
            void begin_rows();
            void read_keys();
            [[nodiscard]] usize move_target(usize from) const noexcept;
            void move_cursor(usize target, bool extend);
            void follow_cursor(usize index);
            void resolve_key(usize index, const tree_row &row);
            void resolve_conversion(usize index, const tree_row &row, bool dragged);
            void take_pointer(usize index, const tree_row &row, const tree_row_parts &parts, const widget_scope &item);
            void take_drag(usize index, const tree_row &row, u64 identity);
            void take_drop(usize index, const tree_row &row, const tree_row_parts &parts);
            void place_marker(usize index, const tree_row &row, const rect &fill, drop_place place);
            void place_end_marker(const rect &area, const token_set &tokens);
            void paint_marker(const painter &paint) const;
            void finish();
    };

    /*-----------------------------------------------------------------------*/
    // Grid view

    /// <summary>
    /// How far a grid tile's fill reaches around its thumbnail and caption, in pixels at 100 %.
    /// </summary>
    inline constexpr f32 GRID_TILE_PADDING = 4.0f;

    /// <summary>
    /// The size of the asset type icon a tile without a thumbnail shows, in pixels at 100 %.
    /// </summary>
    inline constexpr f32 GRID_ICON = 32.0f;

    /// <summary>
    /// A banded grid's tiles (grid_view_props::bands), in pixels at 100 %: the band's height under the thumbnail
    /// square, the size of its filled asset icons and of the mark in the square's top right corner.
    /// </summary>
    inline constexpr f32 GRID_BAND = 4.0f;
    inline constexpr f32 GRID_ASSET_ICON = 58.0f;
    inline constexpr f32 GRID_MARK = 16.0f;

    /// <summary>
    /// The row key released over this target from the given tree. Popups and disabled items block delivery.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<u64> drop_tree_row(u32 source, const rect &area);

    /// <summary>
    /// The ImGui payload type a tile dragged from a grid view, or a row dragged from a table view, carries: its payload
    /// text (grid_tile::payload, table_row_props::payload: an asset's path or guid).
    /// </summary>
    inline constexpr std::string_view GRID_DRAG_PAYLOAD = "conjure.kit.tile";

    /// <summary>
    /// One tile of a grid (3.16.3, Thumbnail): a THUMBNAIL square (radius RADIUS_GROUP, sunken, a 1 px line edge)
    /// showing the asset's thumbnail where it has one, or its type icon (GRID_ICON, muted) centred where it has none,
    /// and its caption under it (CAPTION_WIDTH wide, CAPTION, one line with an ellipsis), on the tile's fill. A tile is
    /// a ghost as a tree row is: clear at rest, GHOST_HOVERED and GHOST_HELD; selected, ACCENT_SOFT and its steps with
    /// the caption in ACCENT_TEXT. A dimmed tile draws its caption and icon in DIMMED_TEXT.
    ///
    /// In a banded grid (grid_view_props::bands) the square stands on a GRID_BAND strip in the tile's band colour that
    /// follows its rounded corners (a tile without one: its square reaches down over the strip), and its icon is an
    /// asset icon, filled and large (GRID_ASSET_ICON, strong). A mark lies in the square's top right corner.
    ///
    /// In a grid with notes (grid_view_props::notes) a second line under the caption, in CAPTION muted, says where the
    /// tile's asset lies: a path too long for it loses its first folders to an ellipsis, not its last.
    /// </summary>
    struct grid_tile {
        std::string_view caption = {};
        std::string_view note = {};             // the line under the caption in a grid with notes (its folder)
        std::string_view icon = {};             // the asset type icon, shown without a thumbnail; empty: none
        std::string_view hint = {};             // a tooltip while the pointer rests on the tile (the asset's path)
        std::string_view payload = {};          // what a drag of the tile carries (GRID_DRAG_PAYLOAD); empty: it is
                                                // never dragged
        u64 thumbnail = 0;                      // an ImTextureID of the renderer; 0: none (the icon shows)
        math::vec2 uvMin = math::vec2(0.0f, 0.0f);
        math::vec2 uvMax = math::vec2(1.0f, 1.0f);
        u64 key = 0;                            // a keyed grid's identity of the tile (grid_view_props::keyed)
        colour_token band = colour_token::CLEAR;    // a banded grid's band under the square (BAND_SCENE); CLEAR: none
        std::string_view mark = {};             // an icon in the square's top right corner ("asset.problem"); empty:
                                                // none
        colour_token markColour = colour_token::WARNING;
        bool selected = false;
        bool dimmed = false;
        bool editing = false;                   // the caller supplies a field over the caption
    };

    /// <summary>
    /// Where a grid tile's parts land in its rectangle: its fill (the whole tile), the thumbnail square, the band's
    /// strip under it (empty in a grid without bands), the caption and the note under that (empty without notes).
    /// </summary>
    struct grid_tile_parts {
        rect fill = {};
        rect thumbnail = {};
        rect band = {};
        rect caption = {};
        rect note = {};

        [[nodiscard]] bool operator==(const grid_tile_parts &) const = default;
    };

    /// <summary>
    /// A grid tile's size: CAPTION_WIDTH and GRID_TILE_PADDING on each side across; GRID_TILE_PADDING, THUMBNAIL,
    /// GAP_ICON_TEXT, the caption's line and GRID_TILE_PADDING down (84 x 100 at 100 %), GRID_BAND more in a banded
    /// grid and another line in one with notes. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 grid_tile_size(
      const text_metrics &metrics,
      const token_set &tokens,
      bool bands = false,
      bool notes = false
    );

    /// <summary>
    /// Places a tile's parts in its rectangle: the thumbnail centred across at the padding's depth, the caption under
    /// it. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API grid_tile_parts arrange_grid_tile(
      const rect &tile,
      const text_metrics &metrics,
      const token_set &tokens,
      bool bands = false,
      bool notes = false
    );

    /// <summary>
    /// How many tiles a row of a grid 'width' pixels wide holds: tiles GAP_ROW apart, GAP_ROW in from each side, at
    /// least one. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API usize grid_columns(f32 width, const text_metrics &metrics, const token_set &tokens);

    /// <summary>
    /// The rectangle of tile 'index' of a grid of 'columns' whose rows start at 'origin' (the top left of its first
    /// row's band, GAP_ROW above the tiles): row index / columns, column index % columns, GAP_ROW apart. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API rect grid_tile_rect(
      usize index,
      usize columns,
      const math::vec2 &origin,
      const text_metrics &metrics,
      const token_set &tokens,
      bool bands = false,
      bool notes = false
    );

    /// <summary>
    /// What the user asked of a grid in one frame; each at most once a frame.
    /// </summary>
    struct grid_view_events {
        std::optional<tree_select> select = std::nullopt;   // a click or a key (a tile index; CLEAR below the tiles)
        std::optional<usize> activate = std::nullopt;       // a double click or Enter on a tile
        std::optional<usize> context = std::nullopt;        // the right button released where it went down: the tile,
                                                            // or NO_VIEW_ROW below the tiles
        math::vec2 contextAt = math::vec2(0.0f, 0.0f);      // where the right button was released for 'context'
        std::optional<usize> dragStarted = std::nullopt;    // the tile whose drag began this frame
    };

    /// <summary>
    /// A grid's tiles and behaviour ('size' as tree_view_props').
    /// </summary>
    struct grid_view_props {
        usize tiles = 0;
        math::vec2 size = math::vec2(0.0f, 0.0f);
        bool multiSelect = false;               // Ctrl and Shift ask for TOGGLE, RANGE and RANGE_ADD (false: REPLACE)
        bool dragSource = false;                // a tile with a payload is dragged out of the view (onto a drop target)
        bool keyed = false;                     // each tile's grid_tile::key is its identity: its ImGui id and the
                                                // keyboard's tile follow it when tiles before it come or go
        bool bands = false;                     // tiles of assets: a band under each square, filled icons (grid_tile)
        bool notes = false;                     // a second line under each caption (grid_tile::note)
        bool toTop = false;                     // the tiles go back to their top: they are other tiles than the last
                                                // frame's (another folder's)
    };

    /// <summary>
    /// A virtualised grid of tiles (3.16.5, the Assets panel's Tiles): rows of as many tiles as
    /// fit (grid_columns), GAP_ROW apart, through ImGui's list clipper over the rows, so the cost of a frame does not
    /// grow with the tiles outside the view. The caller draws the tiles the view asks for, by index, in the loop of
    /// tree_view.
    ///
    /// - The pointer: a click selects (Ctrl toggles, Shift asks for a range, with multiSelect), a double click
    ///   activates, the right button opens the caller's menu (events().context) and takes the keyboard to its tile,
    ///   a click below the tiles clears.
    /// - The keyboard, while the view has it: Left and Right move to the tile before or after, Up and Down a row, Home
    ///   and End to the first and last tile, Page Up and Page Down a page of rows (each selecting the tile, or
    ///   extending the range with Shift); Enter activates, once however long it is held. When the keyboard's tile
    ///   went, the first arrow selects the tile that took its place, and Enter opens nothing before that. The view
    ///   claims these keys from ImGui's navigation.
    /// - Drag (dragSource): a tile with a payload dragged out carries it as GRID_DRAG_PAYLOAD, a kit tooltip showing
    ///   its caption at the pointer; the dragged tile keeps its look at rest while it is carried. dragged_tile() reads
    ///   it at a drop target.
    /// - A tile's hint shows in a tooltip while the pointer rests on it.
    ///
    /// Inside a disabled_scope the view takes no pointer, no key and no drag. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API grid_view final {
        private:
            detail::view_frame *mFrame = nullptr;
            grid_view_props mProps = {};
            grid_view_events mEvents = {};
            grid_tile_parts mLastTile = {};
            usize mColumns = 1;
            usize mRows = 0;
            usize mReveal = NO_VIEW_ROW;            // a tile reveal() asked for
            usize mCursor = NO_VIEW_ROW;            // the keyboard's tile
            usize mCursorStart = NO_VIEW_ROW;       // the keyboard's tile as the last frame left it
            usize mCursorDrawn = NO_VIEW_ROW;       // the tile mCursorDrawnId belongs to
            usize mRunRow = 0;                      // the first row of the current run
            usize mDragTile = NO_VIEW_ROW;          // the tile being carried, where it was last drawn
            u64 mDragKey = 0;                       // the dragged tile's identity: its key (keyed) or its index
            f32 mRunTop = 0.0f;                     // the top of the current run's first row band
            f32 mLeft = 0.0f;                       // the left of the rows' band
            u32 mNavSeen = 0;                       // ImGui's focus as the last frame ended
            u32 mCursorStartId = 0;                 // the ImGui id of the keyboard's tile as the last frame drew it
            u32 mCursorDrawnId = 0;                 // the ImGui id of the keyboard's tile as this frame drew it
            bool mStepped = false;
            bool mFinished = false;
            bool mDisabled = false;                 // inside a disabled_scope as the view opened
            bool mNavPending = false;               // the keyboard moved the cursor: its tile takes ImGui's focus
            bool mCursorFound = false;              // this frame drew the tile of mCursorStartId
            bool mCursorMoved = false;              // the user or reveal() put the cursor somewhere this frame
            bool mCursorLost = false;               // the keyboard's tile went and nothing moved the cursor since
            bool mDragging = false;                 // a tile of this view is being dragged

        public:
            /// <summary>
            /// Opens the view's window at the layout cursor and reads the keyboard. Asserts without a key.
            /// </summary>
            grid_view(std::string_view key, const grid_view_props &props);

            /// <summary>
            /// Ends the tiles (when the caller stopped early) and closes the view's window.
            /// </summary>
            ~grid_view();

            grid_view(const grid_view &) = delete;
            grid_view &operator=(const grid_view &) = delete;
            grid_view(grid_view &&) = delete;
            grid_view &operator=(grid_view &&) = delete;

        public:
            /// <summary>
            /// Scrolls the view so tile 'tile' shows (its row centred when it was outside) and makes it the keyboard's
            /// tile. Before the first step(); nothing for a tile past the end.
            /// </summary>
            void reveal(usize tile);

            /// <summary>
            /// The next run of tiles to draw (tree_view::step).
            /// </summary>
            [[nodiscard]] bool step();

            /// <summary>
            /// The first tile of the current run.
            /// </summary>
            [[nodiscard]] usize first() const noexcept;

            /// <summary>
            /// One past the last tile of the current run.
            /// </summary>
            [[nodiscard]] usize last() const noexcept;

            /// <summary>
            /// Draws tile 'index' of the current run (a GRID_TILE item keyed "tile" under its index, or under its key
            /// in a keyed grid, recording its caption) and takes what the user did to it.
            /// </summary>
            void tile(usize index, const grid_tile &tile);

            /// <summary>
            /// How many tiles a row holds this frame.
            /// </summary>
            [[nodiscard]] usize columns() const noexcept {
                return mColumns;
            }

            /// <summary>
            /// The keyboard's tile (NO_VIEW_ROW before the view had one).
            /// </summary>
            [[nodiscard]] usize cursor() const noexcept {
                return mCursor;
            }

            /// <summary>
            /// True while the view has the keyboard and is not disabled: the panel's own keys for the selection
            /// (Delete, F2) apply.
            /// </summary>
            [[nodiscard]] bool has_keyboard() const;

            /// <summary>
            /// What the user asked of the view this frame; complete once step() returned false.
            /// </summary>
            [[nodiscard]] const grid_view_events &events() const noexcept {
                return mEvents;
            }

            /// <summary>The last tile's layout for an inline field or a drop from another view.</summary>
            [[nodiscard]] const grid_tile_parts &last_tile() const noexcept {
                return mLastTile;
            }

        private:
            void begin_rows();
            void read_keys();
            void move_cursor(usize target, bool extend);
            void take_pointer(usize index, const widget_scope &item);
            void take_drag(usize index, const grid_tile &tile, u64 identity);
            void finish();
    };

    /// <summary>
    /// The payload of the tile being dragged from a grid view, or of the row being dragged from a table view, while one
    /// is (a drop target shows that it takes it and reads it when it is let go): its grid_tile::payload or
    /// table_row_props::payload; nullopt while none is dragged. Valid until the drag ends.
    /// </summary>
    [[nodiscard]] CONJURE_API std::optional<std::string_view> dragged_tile();

    /*-----------------------------------------------------------------------*/
    // List view

    /// <summary>
    /// What a list view's rows are: LOG lines (the console: LOG_ROW 19 tall in LOG on the panel, columns time, level,
    /// category and message) or HISTORY entries (the undo history: ROW 22 tall in BODY on the panel, the label and the
    /// detail).
    /// </summary>
    enum class list_look : u8 {
        LOG = 0,
        HISTORY
    };

    /// <summary>
    /// "log", "history"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(list_look look) noexcept;

    /// <summary>
    /// A list's rows and behaviour ('size' as tree_view_props').
    /// </summary>
    struct list_view_props {
        usize rows = 0;
        list_look look = list_look::LOG;
        math::vec2 size = math::vec2(0.0f, 0.0f);
        bool follow = false;                    // auto-scroll: while the view is at its bottom it stays there as rows
                                                // are added; scrolled up, it stays where the user put it
        bool showTime = true;                   // LOG: the time column (false while the lines have no time)
        bool resizable = false;                 // LOG: the gaps after the time, level and category columns drag
                                                // their widths (list_view)
        std::string_view persistScope = {};     // resizable: the width store keeps them as "<scope>/time", "/level"
                                                // and "/category" (#352); empty: the session only
        std::optional<isize> rowShift = {};     // keep a row in place instead of following this frame. Its new
                                                // index minus its previous index, including zero on expansion
    };

    /// <summary>
    /// One console line (3.16.3, .log): its time, level, category and message.
    /// </summary>
    struct log_line {
        std::string_view time = {};
        std::string_view category = {};
        std::string_view message = {};
        core::log_level level = core::log_level::INFO;
        bool pressable = false;     // the line shows it is under the pointer and list_view::line tells of a click
        u64 sequence = 0;           // stable across reordering, 0 for a list keyed by row
        usize occurrences = 0;      // more than one shows a disclosure arrow and a count
        bool expanded = false;
        bool occurrence = false;    // nested timestamp and indented text only
        std::string_view diagnostic = {};   // full detail for a diagnostic row with location in category
        bool selected = false;              // persistent selection, e.g. the script Open Script will open
        std::string_view note = {};         // a short remark at the end of the line; the message gives way to it
    };

    /// <summary>
    /// Where a log line's columns land: time (12 cells of the LOG font's advance), level (40, at least 5 cells:
    /// "ERROR"), category (64, at least 9 cells: "scripting") and the message (the rest), GAP_LOG apart after
    /// PAD_CONTROL, to PAD_CONTROL before the end. 'time' is empty without the time column.
    /// </summary>
    struct log_line_columns {
        rect time = {};
        rect level = {};
        rect category = {};
        rect message = {};

        [[nodiscard]] bool operator==(const log_line_columns &) const = default;
    };

    /// <summary>
    /// The width of the LOG column of a time stamp: 12 cells ("12:02:41.118"), measured from the code font's own
    /// advance so any code font keeps the column (the metrics carry the scale). Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 log_time_width(const text_metrics &metrics);

    /// <summary>
    /// How many log columns a resizable list_view lets the user drag: time, level and category (the message takes the
    /// rest).
    /// </summary>
    inline constexpr usize LOG_RESIZABLE_COLUMNS = 3;

    /// <summary>
    /// Places a log line's columns in its rectangle. 'widths' (time, level, category, in pixels at 100 %: the tokens'
    /// scale applies) replaces a column's own width where an entry is above 0 and finite, never under
    /// TABLE_MIN_COLUMN; a missing or 0 entry keeps the column's own. Where the dragged widths would leave the message
    /// under TABLE_MIN_COLUMN (a list narrowed after a drag), the columns dragged wider than their own are placed
    /// narrower, each giving back in proportion to what it was widened by, down to its own width at most; 'widths'
    /// itself is unchanged, so they come back as the rectangle widens again. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API log_line_columns arrange_log_line(
      const rect &area,
      bool showTime,
      const text_metrics &metrics,
      const token_set &tokens,
      std::span<const f32> widths = {}
    );

    /// <summary>
    /// The width of a LOG row that shows 'message' whole: the columns arrange_log_line places before the message, the
    /// message as list_view draws it (for a message of several lines its first line, at most 512 bytes of it, then the
    /// ellipsis) and the padding after it, in whole pixels. A list as wide as its widest line cuts none of them. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 log_line_width(
      std::string_view message,
      bool showTime,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// A log level's colours (3.16.3): the level's label and the message. TRACE and DEBUG muted; INFO the accent and
    /// text; WARN the play colour and playText; ERR and FATAL error for both.
    /// </summary>
    struct log_level_colours {
        colour_token level = colour_token::ACCENT;
        colour_token message = colour_token::BODY_TEXT;

        [[nodiscard]] bool operator==(const log_level_colours &) const = default;
    };

    /// <summary>
    /// The colours of a log level (log_level_colours).
    /// </summary>
    [[nodiscard]] CONJURE_API log_level_colours colours_of(core::log_level level) noexcept;

    /// <summary>
    /// One undo history entry: its label and a detail (who made it), 'undone' for an entry after the stack's cursor
    /// (DIMMED_TEXT, muted on a stepped fill) and 'current' for the last one applied (the selected look).
    /// </summary>
    struct history_entry {
        std::string_view label = {};
        std::string_view detail = {};
        bool undone = false;
        bool current = false;
    };

    /// <summary>
    /// A virtualised list (3.16.5) of LOG lines or HISTORY entries, drawn as tree_view draws its rows (the clipper, the
    /// index loop). A log line is one line: a message too long for its column ends in an ellipsis, a message of several
    /// lines shows its first with an ellipsis after it, and either shows whole in a tooltip while the pointer rests on
    /// it. A resizable LOG list shows one unbroken 1 px line2 line down the gap after each of its time, level and
    /// category columns through the lines shown (line2 under the pointer and while dragged too, the pointer the
    /// horizontal resize arrows): dragging it from any line resizes the column (never under
    /// TABLE_MIN_COLUMN, nor so wide the message goes under TABLE_MIN_COLUMN; the message takes what is left and a cut
    /// text ends in an ellipsis; a list narrowed after a drag places the dragged columns narrower, as arrange_log_line
    /// says, and a drag there starts from the widths shown, as a table's), a double click gives the column its own
    /// width back. A click, or a wobble under the drag threshold, changes no width. The widths are kept for the session
    /// in the view's window state, as a table's, and take effect from the next frame. A history entry is a row that
    /// presses (the caller undoes or redoes to it). With 'follow' the view keeps to its bottom while it is there, a
    /// change of its height included. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API list_view final {
        private:
            detail::view_frame *mFrame = nullptr;
            list_view_props mProps = {};
            log_line_columns mColumns = {};         // LOG: the columns of the run's rows, at x
            bool mAtBottom = false;                 // the view was at its bottom as the frame began
            bool mStepped = false;
            bool mFinished = false;
            bool mLineActivated = false;            // LOG: the line drawn last was double clicked

        public:
            /// <summary>
            /// Opens the view's window at the layout cursor, clear over the panel. Asserts without a key.
            /// </summary>
            list_view(std::string_view key, const list_view_props &props);

            /// <summary>
            /// Ends the rows (when the caller stopped early), keeps a following view at its bottom and closes the
            /// view's window.
            /// </summary>
            ~list_view();

            list_view(const list_view &) = delete;
            list_view &operator=(const list_view &) = delete;
            list_view(list_view &&) = delete;
            list_view &operator=(list_view &&) = delete;

        public:
            /// <summary>
            /// Scrolls the view so row 'row' shows (centred when it was outside). Before the first step(); nothing for
            /// a row past the end.
            /// </summary>
            void reveal(usize row);

            /// <summary>
            /// The next run of rows to draw (tree_view::step).
            /// </summary>
            [[nodiscard]] bool step();

            /// <summary>
            /// The first row of the current run.
            /// </summary>
            [[nodiscard]] usize first() const noexcept;

            /// <summary>
            /// One past the last row of the current run.
            /// </summary>
            [[nodiscard]] usize last() const noexcept;

            /// <summary>
            /// First row in view, including a partly scrolled row. A run may start earlier for keyboard navigation.
            /// </summary>
            [[nodiscard]] usize first_visible() const noexcept;

            /// <summary>
            /// Draws log line 'index' of the current run (a passive LOG_ROW item keyed "row" under its index,
            /// recording the whole message). A pressable one takes the pointer: true in the frame it is clicked, once
            /// for a double click (never while disabled); false for every other line. Asserts on a HISTORY list.
            /// </summary>
            bool line(usize index, const log_line &line);

            /// <summary>
            /// True when the line drawn last was double clicked in this frame: line() told of the first click only.
            /// </summary>
            [[nodiscard]] bool line_activated() const noexcept {
                return mLineActivated;
            }

            /// <summary>
            /// Draws history entry 'index' of the current run (a HISTORY_ROW item keyed "row" under its index); true in
            /// the frame it is pressed (never while disabled). Asserts on a LOG list.
            /// </summary>
            [[nodiscard]] bool entry(usize index, const history_entry &entry);

            /// <summary>
            /// True while the view was at its bottom as the frame began (a following view then stays there).
            /// </summary>
            [[nodiscard]] bool at_bottom() const noexcept {
                return mAtBottom;
            }

        private:
            void finish();
            void resize_grips(const rect &firstRow);
    };

    /*-----------------------------------------------------------------------*/
    // Table view

    /// <summary>
    /// One column of a table: its header (CAPTION, faint), its track (FIXED or FIT pixels at 100 %, or FILL by weight
    /// with a least size at 100 %, as a column template's "150" and "1fr" give: row_layout::from_template), how its
    /// header and text cells align, and whether a click on its header sorts by it and a drag of its header's trailing
    /// edge resizes it (FIXED and FIT columns: a FILL column takes what the others leave, so a column after the FILL
    /// one is resized by its leading edge, the boundary that moves). 'least' is for a table too narrow for all its
    /// columns: on the FILL column the width the others leave it, on another column how narrow it gets for that.
    /// </summary>
    struct table_column {
        std::string_view header = {};
        slot track = {};
        text_align align = text_align::LEFT;
        bool sortable = false;
        bool resizable = false;
        f32 least = 0.0f;                       // pixels at 100 %; 0: a FILL column's is its track's or
                                                // TABLE_MIN_COLUMN, and another column never gives way
    };

    /// <summary>
    /// The width, in pixels at 100 %, the other columns leave the FILL column 'column' while they can: the most of its
    /// 'least', its track's size and TABLE_MIN_COLUMN.
    /// </summary>
    [[nodiscard]] CONJURE_API f32 fill_least(const table_column &column) noexcept;

    /// <summary>
    /// A sort order.
    /// </summary>
    enum class sort_direction : u8 {
        NONE = 0,
        ASCENDING,
        DESCENDING
    };

    /// <summary>
    /// "none", "ascending", "descending"; "" outside the enumeration.
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(sort_direction direction) noexcept;

    /// <summary>
    /// The column a table is sorted by and which way (NO_VIEW_ROW and NONE: unsorted).
    /// </summary>
    struct table_sort {
        usize column = NO_VIEW_ROW;
        sort_direction direction = sort_direction::NONE;

        [[nodiscard]] bool operator==(const table_sort &) const = default;
    };

    /// <summary>
    /// Where a table's columns land across 'width' from 'origin': PAD_CONTROL at both ends and GAP_LOG (10) between
    /// columns, each column its track at the tokens' scale, or its width in 'widths' (pixels at 100 %, one per column)
    /// where that is above 0: the width the user dragged it to. Where the dragged widths would leave a FILL column
    /// under its least (fill_least; a table narrowed after a drag), the columns dragged wider than their track are
    /// placed narrower, each giving back in proportion to what it was widened by, down to its track at most, until
    /// every FILL column has its least. Where that is not enough, the columns with a 'least' narrow to it, the last
    /// one first. 'widths' itself is unchanged, so they come back as the table widens again. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API row_arrangement arrange_columns(
      std::span<const table_column> columns,
      f32 origin,
      f32 width,
      const token_set &tokens,
      std::span<const f32> widths = {}
    );

    /// <summary>
    /// A table's columns and rows. 'sort' is the order a table starts with, before its header was clicked; 'size' as
    /// tree_view_props'. At most MAX_ROW_SLOTS columns.
    /// </summary>
    struct table_view_props {
        std::span<const table_column> columns = {};
        usize rows = 0;
        table_sort sort = {};
        math::vec2 size = math::vec2(0.0f, 0.0f);
        bool selectable = false;                // rows hover and press (a widget in a cell still takes its own clicks)
        bool dragSource = false;                // a selectable table's row with a payload is dragged out of the view
                                                // (onto a drop target), carrying GRID_DRAG_PAYLOAD as a tile does
        bool keyed = false;                     // each row's table_row_props::key is its identity: its ImGui id, and
                                                // with it the keyboard, follow it when rows before it come or go
        std::string_view persistScope = {};     // the width store keeps dragged widths as "<scope>/<header>" (#352;
                                                // a renamed header loses its width); empty: the session only
        bool toTop = false;                     // the rows go back to their top: they are other rows than the last
                                                // frame's (another folder's)
    };

    /// <summary>
    /// A virtualised table (3.16.5): a 24 px header row of kit-drawn cells over a scrolling window of 30 px rows, with
    /// a 1 px line rule under the header and under each row, the columns arranged by the pure arrange_columns(). A
    /// click on a sortable header sorts by its column (ascending, then descending; a chevron shows which); a drag of a
    /// resizable column's trailing edge (the gap after it, or before it for a column after the FILL one, where one
    /// unbroken 1 px line2 line runs from the header's top down through every row shown, selected ones included, line2
    /// under the pointer and while dragged too) resizes it so the edge follows the pointer, from
    /// the header or from any row's part of the gap (a click there selects no row), and a double click there gives it
    /// back its track. A drag never narrows a column under TABLE_MIN_COLUMN, nor widens it past what leaves the FILL
    /// column its least (TABLE_MIN_COLUMN, or its track's own where it is more), so the columns after it stay in view:
    /// there the edge stops and the pointer runs on. A table narrowed after a drag places its dragged columns narrower
    /// so the FILL column keeps its least (arrange_columns), keeping the widths dragged to for when it widens again: a
    /// click on an edge there changes no width, and once a drag there moves, every dragged column keeps the width it is
    /// shown at, so the edge follows the pointer from where it was. The order and the widths are kept for the session
    /// in the state of the window the table is drawn in, and take effect from the next frame. Rows are drawn through
    /// table_row in the index loop. A double click on a selectable table's row, or Enter on the row the keyboard is on,
    /// activates it (table_row::activated()); with dragSource a row with a payload dragged out carries it as
    /// GRID_DRAG_PAYLOAD, the kit's tooltip showing its dragLabel at the pointer and the row keeping its look at rest
    /// while it is carried. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API table_view final {
        private:
            detail::view_frame *mFrame = nullptr;
            table_view_props mProps = {};
            row_arrangement mColumns = {};          // the columns across the rows' window
            rect mHeader = {};                      // the header row, above the rows' window
            table_sort mSort = {};
            u32 mId = 0;
            bool mSortChanged = false;
            bool mFinished = false;

            /// <summary>
            /// A resizable column's divider strip down the rows (in the rows' window, before any row): its id and what
            /// the pointer does there this frame. The header's grip and it are one divider.
            /// </summary>
            struct rows_grip {
                u32 id = 0;
                bool hovered = false;
                bool held = false;
            };
            std::array<rows_grip, MAX_ROW_SLOTS> mRowsGrips = {};
            std::optional<painter> mRowsPaint = {}; // over the rows' window's draw list while it shows (the dividers')
            rect mRowsClip = {};                    // the rows' visible area, in screen pixels
            f32 mRowsBottom = 0.0f;                 // the last row's bottom, in screen pixels (the dividers' end)
            usize mCursor = 0;                      // the keyboard's row: where it is, or was when it went
            u32 mCursorId = 0;                      // its ImGui id, while the keyboard is on it; 0 otherwise
            bool mCursorFound = false;              // this frame drew it
            bool mCursorLost = false;               // it went (its file was deleted) and no key has moved on since
            bool mKeyMoved = false;                 // a key asked for a move in the last frame: this one lands

            friend class table_row;

        public:
            /// <summary>
            /// Takes the header's row at the layout cursor, reads the order and the column widths the header last
            /// left, and opens the rows' window below it. Asserts without a key or with more than MAX_ROW_SLOTS columns
            /// (a build without asserts uses the first MAX_ROW_SLOTS).
            /// </summary>
            table_view(std::string_view key, const table_view_props &props);

            /// <summary>
            /// Ends the rows (when the caller stopped early), closes the rows' window and draws the header over the
            /// rows' columns; a click or drag there takes effect from the next frame.
            /// </summary>
            ~table_view();

            table_view(const table_view &) = delete;
            table_view &operator=(const table_view &) = delete;
            table_view(table_view &&) = delete;
            table_view &operator=(table_view &&) = delete;

        public:
            /// <summary>
            /// Scrolls the rows so row 'row' shows (centred when it was outside). Before the first step(); nothing for
            /// a row past the end.
            /// </summary>
            void reveal(usize row);

            /// <summary>
            /// The next run of rows to draw (tree_view::step).
            /// </summary>
            [[nodiscard]] bool step();

            /// <summary>
            /// The first row of the current run.
            /// </summary>
            [[nodiscard]] usize first() const noexcept;

            /// <summary>
            /// One past the last row of the current run.
            /// </summary>
            [[nodiscard]] usize last() const noexcept;

            /// <summary>
            /// The order to show the rows in: props.sort until the header is first clicked, then the header's. Known
            /// from construction, so the caller sorts its rows before it draws them.
            /// </summary>
            [[nodiscard]] const table_sort &sort() const noexcept {
                return mSort;
            }

            /// <summary>
            /// True in the frame after a click on the header changed the order: the caller sorts its rows again.
            /// </summary>
            [[nodiscard]] bool sort_changed() const noexcept {
                return mSortChanged;
            }

            /// <summary>
            /// True while the view has the keyboard, no text is typed and it is not disabled: the panel's own keys for
            /// the selection (Delete) apply.
            /// </summary>
            [[nodiscard]] bool has_keyboard() const;

            /// <summary>
            /// The columns across the rows' window this frame (their boxes along x).
            /// </summary>
            [[nodiscard]] const row_arrangement &columns() const noexcept {
                return mColumns;
            }

        private:
            void finish();
            void begin_keyboard();
            void keep_keyboard();
            void rows_grips();
            void draw_header();
            void paint_divider(f32 left, f32 width, bool headerVisible) const;
    };

    /// <summary>
    /// A coloured run of text in a cell (a value before and after an edit).
    /// </summary>
    struct text_run {
        std::string_view text = {};
        colour_token colour = colour_token::BODY_TEXT;
    };

    /// <summary>
    /// How a table row looks.
    /// </summary>
    struct table_row_props {
        bool selected = false;
        std::string_view payload = {};          // what a drag of the row carries (GRID_DRAG_PAYLOAD, read with
                                                // dragged_tile()) in a table with dragSource; empty: never dragged
        std::string_view dragLabel = {};        // shown in the kit's tooltip at the pointer while the row is carried;
                                                // empty: the payload
        u64 key = 0;                            // a keyed table's identity of the row (a hash of what it stands for)
        bool allowOverlap = true;               // false for plain rows that need the first click without a hover frame
    };

    /// <summary>
    /// One row of a table_view while it is drawn (a TABLE_ROW item keyed "row" under its index, or under its key in a
    /// keyed table): its fill, its rule, and cells to draw texts or widgets in. With allowOverlap a cell's widget
    /// takes the pointer over the row. The layout cursor is put back under the row when it ends, whatever its cells
    /// submitted. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API table_row final {
        private:
            std::optional<id_scope> mScope = std::nullopt;     // the row's index or key on ImGui's id stack
            table_view *mTable = nullptr;
            rect mBounds = {};
            layout_state mAfter = {};
            u32 mRecordItem = NO_RECORD_ITEM;
            item_state_flags mLook = item_state_flags::NONE;
            bool mSelected = false;
            bool mDisabled = false;
            bool mPressed = false;
            bool mReached = false;
            bool mActivated = false;
            bool mOpen = false;

        public:
            /// <summary>
            /// Draws row 'index' of the table's current run.
            /// </summary>
            table_row(table_view &table, usize index, const table_row_props &props = {});

            /// <summary>
            /// Puts the layout cursor under the row and closes its id scope.
            /// </summary>
            ~table_row();

            table_row(const table_row &) = delete;
            table_row &operator=(const table_row &) = delete;
            table_row(table_row &&) = delete;
            table_row &operator=(table_row &&) = delete;

        public:
            /// <summary>
            /// The rectangle of cell 'column' (its column's box by the row's height, above the rule); empty past the
            /// last column.
            /// </summary>
            [[nodiscard]] rect cell(usize column) const noexcept;

            /// <summary>
            /// A text in cell 'column', centred vertically, aligned as its column, with an ellipsis where it does not
            /// fit. On a selected row it takes ACCENT_TEXT; faint turns muted on a stepped fill; disabled,
            /// DISABLED_TEXT.
            /// </summary>
            void text(
              usize column,
              std::string_view text,
              type_role role = type_role::BODY,
              colour_token colour = colour_token::BODY_TEXT
            ) const;

            /// <summary>
            /// Paints the icon in the first ICON pixels of the cell and returns the area after its gap. Use this
            /// for a rename field in place of the text. A dimmed icon uses DIMMED_TEXT for every paint, MUTED on a
            /// selected or stepped row.
            /// </summary>
            [[nodiscard]] rect draw_icon(usize column, std::string_view name, bool dimmed = false) const;

            /// <summary>
            /// An icon (ICON, in MUTED) at the left of cell 'column', then 'text' GAP_ROW after it. The colours
            /// follow text() except that DIMMED_TEXT dims both icon and name, in MUTED on a selected or stepped row.
            /// </summary>
            void icon_text(
              usize column,
              std::string_view icon,
              std::string_view text,
              type_role role = type_role::BODY,
              colour_token colour = colour_token::BODY_TEXT
            ) const;

            /// <summary>
            /// Runs of text one after another in cell 'column' in one role, from its left edge; the run that reaches
            /// the cell's end ends in an ellipsis and the rest are not drawn (each run's colour follows text()'s
            /// rules).
            /// </summary>
            void runs(usize column, std::span<const text_run> runs, type_role role = type_role::BODY) const;

            /// <summary>
            /// Shows 'text' in a tooltip while the pointer rests on cell 'column' (the whole of what the cell cuts with
            /// an ellipsis: a skipped pin's message): a passive item keyed "hint" under the column, over the cell,
            /// after which a widget in the cell takes the pointer again. Nothing for an empty text or past the last
            /// column.
            /// </summary>
            void hint(usize column, std::string_view text) const;

            /// <summary>
            /// True in the frame the row was pressed (a selectable table's; never while disabled).
            /// </summary>
            [[nodiscard]] bool pressed() const noexcept {
                return mPressed;
            }

            /// <summary>
            /// True in the frame the keyboard moved onto the row (the arrows, Page Up and Down, Home, End, Tab): a
            /// table whose selection follows the keyboard, as a tree's and a grid's do, selects it. Never because a
            /// window appeared or took the focus and ImGui put the keyboard on its first item. When the keyboard's row
            /// went, the first Up or Down reaches the row that took its place. A selectable table's row only, never
            /// while disabled.
            /// </summary>
            [[nodiscard]] bool reached() const noexcept {
                return mReached;
            }

            /// <summary>
            /// True in the frame the row was double-clicked (as the second click went down), or Enter (or the keypad's)
            /// went down while the keyboard is on the row: ImGui's activation while its keyboard cursor shows, or an
            /// Enter it left unclaimed while the row holds the focus a click gave it. A selectable table's row only,
            /// never while disabled. The caller opens what the row stands for.
            /// </summary>
            [[nodiscard]] bool activated() const noexcept {
                return mActivated;
            }

            /// <summary>
            /// The row's rectangle (the view's width by TABLE_ROW, its rule included).
            /// </summary>
            [[nodiscard]] const rect &bounds() const noexcept {
                return mBounds;
            }

        private:
            [[nodiscard]] colour_token ink(colour_token colour) const noexcept;
            [[nodiscard]] colour_token dimmed_ink() const noexcept;
    };

    /*-----------------------------------------------------------------------*/
    // Empty state

    /// <summary>
    /// What a view or panel shows when it has nothing to show: a centred icon (EMPTY_STATE_ICON, faint), one line
    /// (BODY, muted; wrapped into centred lines of whole words where it is wider than the area, so a hint is read
    /// whole in a narrow panel) and an optional action (a FRAMED button, CONTROL_SMALL tall).
    /// </summary>
    struct empty_state_props {
        std::string_view icon = {};
        std::string_view text = {};
        std::string_view action = {};
        colour_token colour = colour_token::MUTED;
    };

    /// <summary>
    /// Where an empty state's parts land, each empty when it has no such part.
    /// </summary>
    struct empty_state_parts {
        rect icon = {};
        rect text = {};
        rect action = {};

        [[nodiscard]] bool operator==(const empty_state_parts &) const = default;
    };

    /// <summary>
    /// The empty state's natural size: the widest part by the parts' heights with GAP_HEADER between them. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 measure(
      const empty_state_props &props,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /*-----------------------------------------------------------------------*/
    // Split view

    /// <summary>
    /// Two panes side by side. Widths in pixels at 100 %.
    /// </summary>
    struct split_view_props {
        f32 width = 190.0f;                     // the first pane's, until its divider is dragged
        f32 least = 100.0f;                     // the least the first pane keeps
        f32 leastSecond = 200.0f;               // the least the second pane keeps; where both do not fit, the first
                                                // gives way
        std::string_view persistScope = {};     // the width store keeps the dragged width as "<scope>/<key>" (#352);
                                                // empty: the session only
    };

    /// <summary>
    /// Two panes side by side over the space left in the window from the layout cursor (at a line's start), with a
    /// divider between them: one unbroken line2 line from top to bottom (the tables' divider, 3.16.12), whose strip
    /// drags the first pane's width under the resize pointer and gives it its default back on a double click. The
    /// caller draws the first pane first_width() wide, calls second(), and draws the second pane in the space left:
    ///
    ///   kit::split_view split("folders", {.persistScope = "split:assets"});
    ///   kit::tree_view tree("tree", {.rows = count, .size = {split.first_width(), 0.0f}}); ...
    ///   split.second();
    ///   kit::table_view table("files", props); ...
    ///
    /// The strip lies between the panes, over neither. A drag takes effect from the next frame. The dragged width is
    /// kept while a narrow window shows less of it. In a window too narrow for both panes first_width() is 0: draw no
    /// first pane then, as a view 0 wide takes all the width there is. Cannot be copied or moved.
    /// </summary>
    class CONJURE_API split_view final {
        private:
            layout_state mStart = {};               // the layout as the view opened
            f32 mHeight = 0.0f;
            f32 mFirst = 0.0f;                      // the first pane's width
            f32 mOffset = 0.0f;                     // from the first pane's left to the second's
            bool mSecond = false;                   // second() was called

        public:
            /// <summary>
            /// Takes the space left, draws the divider and reads its drag. Asserts without a key.
            /// </summary>
            explicit split_view(std::string_view key, const split_view_props &props = {});

            /// <summary>
            /// Puts the layout cursor under both panes.
            /// </summary>
            ~split_view();

            split_view(const split_view &) = delete;
            split_view &operator=(const split_view &) = delete;
            split_view(split_view &&) = delete;
            split_view &operator=(split_view &&) = delete;

        public:
            /// <summary>
            /// The first pane's width this frame, in screen pixels.
            /// </summary>
            [[nodiscard]] f32 first_width() const noexcept {
                return mFirst;
            }

            /// <summary>
            /// Moves the layout to the second pane's top left; its lines start there until the view ends. Once.
            /// </summary>
            void second();
    };

    /// <summary>
    /// The size of an empty state's line in an area 'width' wide: its natural size where it fits (or the width is not
    /// positive), else the widest of its lines wrapped at the width by their count of BODY line heights. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API math::vec2 empty_state_text_size(
      std::string_view text,
      f32 width,
      const text_metrics &metrics
    );

    /// <summary>
    /// Places an empty state's parts centred in 'area', one under the other; the line is at most as wide as the area,
    /// wrapped (empty_state_text_size) where it is wider, the block centred with its wrapped height. Pure.
    /// </summary>
    [[nodiscard]] CONJURE_API empty_state_parts arrange_empty_state(
      const empty_state_props &props,
      const rect &area,
      const text_metrics &metrics,
      const token_set &tokens
    );

    /// <summary>
    /// An empty state (widget_kind::EMPTY_STATE, passive, recording its line) centred in 'bounds', or in the space left
    /// in the window from the layout cursor; its action a button keyed "action" under 'key'. True in the frame the
    /// action is pressed.
    /// </summary>
    [[nodiscard]] CONJURE_API bool empty_state(
      std::string_view key,
      const empty_state_props &props,
      const std::optional<rect> &bounds = std::nullopt
    );
}
