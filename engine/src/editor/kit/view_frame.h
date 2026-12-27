#pragma once

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/views.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <imgui.h>

#include <array>
#include <optional>
#include <string_view>

// What the kit's data views share (views.h, docs/design/04b_editor_widget_kit.md 3.16.5): the scrolling child window a
// view lives in, its list clipper, the rows the clipper must not drop, the view's state across frames (in the child
// window's ImGui state storage) and the look of a row. Private to the kit. Main thread, inside an ImGui frame.

struct ImGuiWindow;

namespace conjure::editor::kit {
    class kit_context;
}

namespace conjure::editor::kit::detail {

    /// <summary>
    /// How many views can be open inside one another (a list in a table's cell, say): the frames are pooled.
    /// </summary>
    inline constexpr usize MAX_VIEW_DEPTH = 4;

    /// <summary>
    /// How many rows one view keeps from the clipper: a tree's keyboard row (also a revealed row) and the row after it
    /// (Right looks for its first child there), the renamed row, the dragged row, the row after the one under the
    /// pointer while a row is dragged (a drop after an expanded row looks for its first child there) and the row after
    /// a previewed drop's.
    /// </summary>
    inline constexpr usize MAX_VIEW_INCLUDES = 6;

    /// <summary>
    /// One open view's window and clipper for a frame. A view takes one from the pool when it opens and gives it back
    /// when it closes, so the clipper (whose type the public header cannot name) costs no allocation.
    /// </summary>
    struct view_frame {
        ImGuiListClipper clipper = {};
        std::array<usize, MAX_VIEW_INCLUDES> includes = {};
        kit_context *kit = nullptr;
        ImGuiWindow *window = nullptr;          // the view's child window while it is open
        rect bounds = {};                       // the child window's rectangle
        u32 id = 0;                             // the child's id in its parent: the view's key
        u32 recordItem = NO_RECORD_ITEM;        // the view's CONTAINER item
        usize includeCount = 0;
        usize rows = 0;
        f32 rowHeight = 0.0f;
        bool open = false;                      // BeginChild ran: EndChild is due
        bool visible = false;                   // BeginChild said the contents show
        bool clipping = false;                  // the clipper began and has not ended
        bool done = false;                      // the clipper ended: every row was stepped through
    };

    /// <summary>
    /// A frame from the pool, reset; nullptr (with an assert) past MAX_VIEW_DEPTH open views.
    /// </summary>
    [[nodiscard]] view_frame *acquire_view_frame();

    /// <summary>
    /// Gives the innermost frame back to the pool (the one acquire_view_frame() handed out last).
    /// </summary>
    void release_view_frame(view_frame *frame) noexcept;

    /// <summary>
    /// Opens the view's child window keyed 'key' at the layout cursor, 'size' as ImGui's child sizes (0 takes the space
    /// left, negative leaves that much), its 'background' painted under it in the parent's draw list (so the child's
    /// scrollbar stays on top; CLEAR paints none). The window has no padding and no item spacing, so rows of
    /// 'rowHeight' follow each other exactly; its navigation is flattened into the parent's (ImGui draws no cursor
    /// around it). Records the view as a CONTAINER. Returns whether its contents show. Asserts on an empty key (and
    /// then opens nothing). Every view scrolls under an overlay scrollbar (3.16.12): the rows keep the window's whole
    /// width, and the scrollbar's input runs here, before any row, so it takes the pointer over the rows it lies on
    /// (over its whole visible width, clear of a splitter's or border's hover padding at the panel's edge), and the
    /// scroll it applies moves the rows in the same frame. ImGui's own scrollbar beside the rows took the pointer only
    /// in its middle 2 px, which lay inside that padding at a panel's edge, and showed at rest (the v12 images).
    /// A following list starts at the bottom of this frame's rows until a scroll up leaves the last known bottom.
    /// </summary>
    bool open_view(
      view_frame &frame,
      std::string_view key,
      const math::vec2 &size,
      colour_token background,
      f32 rowHeight,
      usize rows,
      bool follow = false,
      std::optional<isize> rowShift = std::nullopt
    );

    /// <summary>
    /// Ends the clipper if it still runs, paints the overlay scrollbar's grab over the rows, and closes the child
    /// window (when open_view opened one).
    /// </summary>
    void close_view(view_frame &frame);

    /// <summary>
    /// How long an overlay scrollbar's grab stays after it was last in use, then how long it takes to fade out, in
    /// seconds: at rest it is hidden, as overlay scrollbars are (3.16.12).
    /// </summary>
    inline constexpr f64 OVERLAY_SCROLLBAR_LINGER = 1.0;
    inline constexpr f64 OVERLAY_SCROLLBAR_FADE = 0.3;

    /// <summary>
    /// How far inside the frame it is given ImGui's ScrollbarEx draws and hit-tests its grab, at most (its inset is
    /// (width - 2) / 2 truncated, held to 0 to this): an overlay scrollbar hands it its strip grown by this much on
    /// every side, so the grab ImGui moves is the whole visible strip, never its middle 2 px.
    /// </summary>
    inline constexpr f32 SCROLLBAR_GRAB_INSET = 3.0f;

    /// <summary>
    /// The visible strip of an overlay scrollbar in a view's window or a flush body: ImGui's scrollbar size wide at the
    /// window's right edge over its inner height, kept the style's WindowBorderHoverPadding inside the right and bottom
    /// edges of the window's root (a panel's window: a dock splitter or a floating panel's resize border hit-tests
    /// that far inside them) and above a resize grip in a corner of the root or of the floating dock node it is docked
    /// in, so no splitter, border or grip takes the pointer from any part of it. Empty while the contents fit (nothing
    /// to scroll).
    /// </summary>
    [[nodiscard]] rect overlay_scrollbar_frame(const ImGuiWindow &window);

    /// <summary>
    /// Runs the overlay scrollbar of a window begun with ImGuiWindowFlags_NoScrollbar (a view's window, a flush panel
    /// body) as ImGui runs its own in Begin: ScrollbarEx over overlay_scrollbar_frame() grown by
    /// SCROLLBAR_GRAB_INSET (so the whole strip takes the pointer) with its colours clear, the scroll it applies
    /// written back, and the layout Begin made from the old scroll moved to the new one. It also notes whether the bar
    /// is in use this frame (the pointer over the window or a window inside it, the grab hovered or held, the scroll
    /// moved since the last frame, unless the view moved it to its bottom to follow new rows: note_follow_scroll),
    /// which overlay_scrollbar_opacity() reads. Call it right after the window begins,
    /// before its contents, so it takes the pointer where it lies over them (ImGui gives the hover to the first item
    /// under the pointer that does not let others overlap it); paint its grab with paint_overlay_scrollbar() once the
    /// contents are drawn. Nothing while the contents fit.
    /// </summary>
    void run_overlay_scrollbar(ImGuiWindow &window);

    /// <summary>
    /// Remembers where a following view reached its bottom. Moving to the next bottom does not count as use of its
    /// overlay scrollbar, so a log that keeps growing keeps its bar hidden at rest.
    /// </summary>
    void note_follow_scroll(ImGuiWindow &window);

    /// <summary>
    /// The opacity of an overlay scrollbar's grab this frame: 1 while it is in use and OVERLAY_SCROLLBAR_LINGER seconds
    /// after, then falling to 0 over OVERLAY_SCROLLBAR_FADE; 0 at rest (never in use, or long ago).
    /// </summary>
    [[nodiscard]] f32 overlay_scrollbar_opacity(const ImGuiWindow &window);

    /// <summary>
    /// Paints an overlay scrollbar's grab over everything the window drew, the whole strip wide, at its opacity
    /// (nothing at rest or while the contents fit).
    /// </summary>
    void paint_overlay_scrollbar(ImGuiWindow &window);

    /// <summary>
    /// Paints the grab of a window's scrollbar along an axis (0 across, 1 down) whose frame is 'frame', placed as
    /// ImGui's ScrollbarEx places it (its inset, its length for the visible share of the contents, its place for the
    /// scroll, its fade on a short vertical bar), in the scrollbar style colour of its state (PRIMITIVE, 3.16.7). A
    /// popup's scrollbars and a view's overlay scrollbar, whose input ImGui ran without drawing the grab. 'opacity'
    /// multiplies the colour's (an overlay scrollbar fading out).
    /// </summary>
    void paint_scrollbar_grab(ImGuiWindow &window, int axis, const rect &frame, f32 opacity = 1.0f);

    /// <summary>
    /// Keeps row 'row' from being clipped this frame (before the first step_rows); nothing past the rows or past
    /// MAX_VIEW_INCLUDES.
    /// </summary>
    void include_row(view_frame &frame, usize row) noexcept;

    /// <summary>
    /// Scrolls the view so row 'row' shows from the next frame, centred when it lies outside; nothing when it shows.
    /// </summary>
    void scroll_to_row(const view_frame &frame, usize row);

    /// <summary>
    /// The next run of rows: begins the clipper on the first call (with the included rows), then steps it. False once
    /// every run was given, or when the view does not show.
    /// </summary>
    [[nodiscard]] bool step_rows(view_frame &frame);

    /// <summary>
    /// The current run's first row and one past its last.
    /// </summary>
    [[nodiscard]] usize run_first(const view_frame &frame) noexcept;
    [[nodiscard]] usize run_last(const view_frame &frame) noexcept;

    /// <summary>
    /// The rectangle of the row at the layout cursor: the window's working width by the view's row height.
    /// </summary>
    [[nodiscard]] rect next_row(const view_frame &frame);

    /// <summary>
    /// The rectangle below the rows to the window's bottom (where a click clears and a drop goes to the end), at the
    /// layout cursor once the clipper ended, at least 'leastHeight' tall: a tree's is a row, so a drop at the end has
    /// room under rows that fill the view; a grid takes no drop, and its area ends at the window's bottom (a tile row
    /// of blank room would let rows that fit scroll by it).
    /// </summary>
    [[nodiscard]] rect area_below_rows(const view_frame &frame, f32 leastHeight);

    /// <summary>
    /// A value the view keeps across frames in its window's state storage, under 'name'.
    /// </summary>
    [[nodiscard]] i64 read_state(const view_frame &frame, std::string_view name, i64 fallback);
    void write_state(view_frame &frame, std::string_view name, i64 value);
    [[nodiscard]] f32 read_state(const view_frame &frame, std::string_view name, usize index, f32 fallback);
    void write_state(view_frame &frame, std::string_view name, usize index, f32 value);
    [[nodiscard]] u32 state_id(const view_frame &frame, std::string_view name, usize index);

    /// <summary>
    /// An ImGui id the view keeps across frames under 'name' (0 when none was kept).
    /// </summary>
    [[nodiscard]] u32 read_id_state(const view_frame &frame, std::string_view name);
    void write_id_state(view_frame &frame, std::string_view name, u32 id);

    /// <summary>
    /// True while the view's window has ImGui's keyboard focus (it is ImGui's navigation window).
    /// </summary>
    [[nodiscard]] bool has_focus(const view_frame &frame);

    /// <summary>Carry the last item to another view as a grid drag payload.</summary>
    [[nodiscard]] bool carry_row(std::string_view payload, std::string_view label);

    /// <summary>
    /// How a row is drawn: its fill and edge, and the colour each of its contents takes (ink()).
    /// </summary>
    struct row_look {
        colour_token fill = colour_token::CLEAR;
        colour_token line = colour_token::CLEAR;
        bool selected = false;
        bool stepped = false;
        bool disabled = false;

        /// <summary>
        /// The colour a content of 'colour' takes on the row: DISABLED_TEXT while disabled, ACCENT_TEXT on a selected
        /// row (the one ink its family keeps readable), muted for faint and DIMMED_TEXT on a stepped fill (which they
        /// do not read on: Midnight's faint has 2.7:1 on GHOST_HOVERED), else its own.
        /// </summary>
        [[nodiscard]] colour_token ink(colour_token colour) const noexcept;
    };

    /// <summary>
    /// The look of a row that is 'selected' (or not) in a widget's look: a ghost (clear, GHOST_HOVERED, GHOST_HELD) or
    /// the selected family (ACCENT_SOFT, SELECTED_HOVERED, SELECTED_HELD); disabled, no fill (CONTROL with a
    /// DISABLED_LINE edge for a selected row, as a toggle that is on).
    /// </summary>
    [[nodiscard]] row_look look_of_row(bool selected, item_state_flags look, bool disabled) noexcept;

    /// <summary>
    /// A row's fill: its rectangle inset VIEW_ROW_INSET on the left and right.
    /// </summary>
    [[nodiscard]] rect fill_of_row(const rect &row, const token_set &tokens) noexcept;

    /// <summary>
    /// The ellipsis a LOG row ends the first line of a message of several lines with (U+2026, baked for every role).
    /// </summary>
    inline constexpr std::string_view LOG_ELLIPSIS = "\xE2\x80\xA6";

    /// <summary>
    /// The most bytes of a message's first line a LOG row draws before that ellipsis: more than any column shows, so a
    /// longer first line is cut by its column before the bytes run out.
    /// </summary>
    inline constexpr usize LOG_FIRST_LINE_BYTES = 512;

    /// <summary>
    /// Room for what a LOG row shows of a message of several lines: its first line's bytes and the ellipsis.
    /// </summary>
    using log_line_buffer = std::array<char, LOG_FIRST_LINE_BYTES + LOG_ELLIPSIS.size()>;

    /// <summary>
    /// What a LOG row shows of 'message' (list_view::line draws it, log_line_width measures it): a message of one line
    /// whole; of several, its first line, at most LOG_FIRST_LINE_BYTES ending on a character boundary, then
    /// LOG_ELLIPSIS, written into 'buffer', which the view returned points into.
    /// </summary>
    [[nodiscard]] std::string_view shown_log_message(std::string_view message, log_line_buffer &buffer) noexcept;
}
