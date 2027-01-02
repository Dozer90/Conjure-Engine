#include "conjure/editor/kit/views.h"

#include "editor/kit/view_frame.h"
#include "editor/kit/widget_look.h"

#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"

#include "conjure/core/assert.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>

// The list view (views.h, docs/design/04b_editor_widget_kit.md 3.16.5): the console's log lines and the history's
// entries.

namespace conjure::editor::kit {

    namespace {
        constexpr std::string_view ROW_KEY = "row";
        constexpr std::string_view LOG_RESIZE_KEY = "resize";

        // A resizable LOG list's state in its window: each column's dragged width (pixels at 100 %, 0 for its own), the
        // width a drag started from, the most that drag can widen it to, and whether the pointer has moved (1) since
        // the grip held was pressed.
        constexpr std::string_view LOG_WIDTH_STATE = "log.width";
        constexpr std::string_view LOG_DRAG_STATE = "log.drag";
        constexpr std::string_view LOG_DRAG_MOST_STATE = "log.most";
        constexpr std::string_view LOG_DRAG_MOVED_STATE = "log.moved";

        // The start width a grip's drag takes after a double click gave the column its own width back: no drag until
        // the button comes up, so the frames the second press stays down cannot write the first click's width again
        // (as a table's grip).
        constexpr f32 LOG_DRAG_RESET = -1.0f;

        // A text is cut when it is wider than its column by more than this (painter::text_in's own tolerance).
        constexpr f32 CUT_TOLERANCE = 1.0f / 16.0f;

        // A dragged column shown narrower than its dragged width by more than this was narrowed by the layout (a panel
        // narrowed after the drag); less is the arithmetic of placing the row.
        constexpr f32 NARROWED_TOLERANCE = 1.0f / 16.0f;

        /// <summary>
        /// The longest start of 'text' of at most 'length' bytes that ends on a character boundary.
        /// </summary>
        [[nodiscard]] usize character_start(std::string_view text, usize length) noexcept {
            usize end = std::min(length, text.size());
            while (end > 0 && end < text.size() && (static_cast<u8>(text[end]) & 0xC0u) == 0x80u) {
                --end;
            }
            return end;
        }

        // A log column's width as the width store keeps it (#352): "<scope>/time", "/level" or "/category".
        [[nodiscard]] detail::kept_width kept_log(const detail::view_frame &view, std::string_view scope, usize index) {
            constexpr std::array<std::string_view, LOG_RESIZABLE_COLUMNS> NAMES = {"time", "level", "category"};
            return {detail::state_id(view, LOG_WIDTH_STATE, index), scope, NAMES[index]};
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    list_view::list_view(std::string_view key, const list_view_props &props) :
        mProps(props) {
        CONJURE_ASSERT(!key.empty(), "a list_view needs a key");
        mFrame = detail::acquire_view_frame();
        if (mFrame == nullptr) {
            return;
        }
        const token_set &tokens = require_kit().tokens();
        const bool log = props.look == list_look::LOG;
        // Both looks show the panel behind their rows: a log too, as the owner's render of the console does (3.16.12).
        // The rows run the view's whole width under an overlay scrollbar, as the tree's: ImGui's own one took the
        // pointer only in its middle 2 px, inside a dock splitter's or floating border's hover padding at a panel's
        // edge, and showed its thumb at rest (the v12 images).
        const f32 rowHeight = tokens.px(log ? metric::LOG_ROW : metric::ROW);
        if (!detail::open_view(
              *mFrame, key, props.size, colour_token::CLEAR, rowHeight, props.rows, props.follow, props.rowShift
            )) {
            return;
        }
        // Both the wheel and the overlay scrollbar have had their turn.
        const ImGuiWindow &window = *mFrame->window;
        mAtBottom = window.ScrollMax.y <= 0.0f || window.Scroll.y >= window.ScrollMax.y - 1.0f;
    }

    list_view::~list_view() {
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

    void list_view::reveal(usize row) {
        CONJURE_ASSERT(!mStepped, "list_view::reveal comes before the first step()");
        if (mFrame == nullptr || mStepped || row >= mProps.rows) {
            return;
        }
        detail::include_row(*mFrame, row);
        detail::scroll_to_row(*mFrame, row);
    }

    bool list_view::step() {
        if (mFrame == nullptr || mFinished) {
            return false;
        }
        if (!mStepped) {
            mStepped = true;
            if (mFrame->visible && mProps.look == list_look::LOG) {
                // Every line has the same columns: arranged once a frame, moved down to each line.
                const kit_context &kit = *mFrame->kit;
                std::array<f32, LOG_RESIZABLE_COLUMNS> widths = {};
                if (mProps.resizable) {
                    for (usize column = 0; column < widths.size(); ++column) {
                        detail::seed_width(kept_log(*mFrame, mProps.persistScope, column));
                        widths[column] = detail::read_state(*mFrame, LOG_WIDTH_STATE, column, 0.0f);
                    }
                }
                const rect firstRow = detail::next_row(*mFrame);
                mColumns = arrange_log_line(firstRow, mProps.showTime, kit.metrics(), kit.tokens(), widths);
                if (mProps.resizable) {
                    resize_grips(firstRow);
                }
            }
        }
        if (detail::step_rows(*mFrame)) {
            return true;
        }
        finish();
        return false;
    }

    usize list_view::first() const noexcept {
        return mFrame != nullptr ? detail::run_first(*mFrame) : 0;
    }

    usize list_view::last() const noexcept {
        return mFrame != nullptr ? detail::run_last(*mFrame) : 0;
    }

    usize list_view::first_visible() const noexcept {
        if (mFrame == nullptr || !mFrame->visible) {
            return 0;
        }
        return static_cast<usize>(mFrame->window->Scroll.y / mFrame->rowHeight);
    }

    bool list_view::line(usize index, const log_line &line) {
        CONJURE_ASSERT(mProps.look == list_look::LOG, "list_view::line draws the lines of a LOG list");
        CONJURE_ASSERT(mFrame == nullptr || mFrame->clipping, "list_view::line draws the rows of a step()");
        if (mFrame == nullptr || !mFrame->clipping || mProps.look != list_look::LOG || index >= mProps.rows) {
            return false;
        }
        mLineActivated = false;
        kit_context &kit = *mFrame->kit;
        const rect bounds = detail::next_row(*mFrame);
        // A new line arriving during the press can move a different group under the pointer.
        const u64 key = line.sequence == 0 ? static_cast<u64>(index) :
          (line.sequence << 1) | static_cast<u64>(line.occurrence);
        const id_scope scope(key);
        widget_options options = {};
        options.kind = widget_kind::LOG_ROW;
        options.interactive = line.pressable;
        options.focusable = false;
        widget_scope item(ROW_KEY, bounds, options);

        const log_level_colours colours = colours_of(line.level);
        const bool disabled = item.disabled();
        const auto ink = [disabled](colour_token colour) {
            return disabled ? colour_token::DISABLED_TEXT : colour;
        };
        const detail::row_look look = detail::look_of_row(line.selected, item.look(), disabled);
        const colour_token fill = line.pressable ? look.fill : colour_token::CLEAR;
        // The colours of the levels and the quiet greys are hard to read on a selected row.
        const auto rowInk = [&](colour_token colour) {
            return line.pressable ? look.ink(colour) : ink(colour);
        };
        const colour_token messageInk = rowInk(line.occurrence ? colour_token::MUTED : colours.message);
        item.describe(fill, colour_token::CLEAR, messageInk, type_role::LOG);
        if (!item.visible()) {
            return item.pressed();
        }
        // The columns of the frame's first line, moved down to this one.
        const f32 offset = bounds.min.y - mColumns.level.min.y;
        const auto moved = [offset](const rect &column) {
            return rect{column.min + math::vec2(0.0f, offset), column.max + math::vec2(0.0f, offset)};
        };
        const painter paint = item.paint();
        if (fill != colour_token::CLEAR) {
            paint.fill(detail::fill_of_row(bounds, kit.tokens()), fill, kit.tokens().px(metric::RADIUS_FIELD));
        }
        if (!line.diagnostic.empty()) {
            // A compact location keeps the message in view. Hover and accessible text keep the compiler detail.
            const auto &tokens = kit.tokens();
            const f32 gap = tokens.px(metric::GAP_LOG);
            const f32 pad = tokens.px(metric::PAD_CONTROL);
            const f32 end = std::max(bounds.min.x + pad, bounds.max.x - pad);
            f32 x = bounds.min.x + pad;
            const auto column = [&](f32 width) {
                const f32 stop = std::min(end, x + width);
                const rect area{{x, bounds.min.y}, {stop, bounds.max.y}};
                x = std::min(end, stop + gap);
                return area;
            };
            const auto severity = line.level == core::log_level::ERR ? "Error" : "Warning";
            paint.text_in(type_role::BODY, column(52.0f * tokens.scale), rowInk(colours.level), severity);
            if (paint.draw_list() != nullptr) {
                const painter text(*paint.draw_list(), kit);
                const f32 location = 170.0f * tokens.scale;
                text.text_in(type_role::LOG, column(location), rowInk(colour_token::MUTED), line.category);
                detail::log_line_buffer first = {};
                text.text_in(type_role::BODY, column(bounds.width()), rowInk(colour_token::STRONG),
                  detail::shown_log_message(line.message, first));
            }
            kit.record().append_text(item.record_index(), line.diagnostic);
            (void) tooltip(line.diagnostic);
            return line.pressable && item.pressed() && ImGui::GetIO().MouseClickedLastCount[ImGuiMouseButton_Left] == 1;
        }
        if (mProps.showTime) {
            paint.text_in(type_role::LOG, moved(mColumns.time), rowInk(colour_token::FAINT), line.time);
        }
        rect message = moved(mColumns.message);
        if (line.occurrence) {
            message.min.x = std::min(message.max.x, message.min.x + 26.0f * kit.tokens().scale);
        } else {
            paint.text_in(type_role::LOG, moved(mColumns.level), rowInk(colours.level), core::to_string(line.level));
            paint.text_in(type_role::LOG, moved(mColumns.category), rowInk(colour_token::MUTED), line.category);
        }
        if (line.occurrences > 1) {
            const f32 size = kit.tokens().px(metric::ICON_TINY);
            const f32 scale = kit.tokens().scale;
            const colour_token text = rowInk(colour_token::BODY_TEXT);
            if (message.width() >= size) {
                const math::vec2 at(message.min.x, centre_in(message.min.y, message.height(), size));
                const icon_turn turn = line.expanded ? icon_turn::NONE : icon_turn::QUARTER;
                paint.icon("chevron.down", at, size, text, turn);
            }
            std::array<char, 24> buffer = {'('};
            const auto result = std::to_chars(buffer.data() + 1, buffer.data() + buffer.size() - 1, line.occurrences);
            *result.ptr = ')';
            const std::string_view count(buffer.data(), static_cast<usize>(result.ptr - buffer.data()) + 1);
            message.min.x = std::min(message.max.x, message.min.x + size + 5.0f * scale);
            const f32 width = kit.metrics().measure(type_role::LOG, count).x;
            paint.text_in(type_role::LOG, message, text, count);
            message.min.x = std::min(message.max.x, message.min.x + width + 7.0f * scale);
        }
        if (!line.note.empty()) {
            // Clear of the overlay scrollbar.
            const f32 end = std::max(message.min.x, message.max.x - kit.tokens().px(metric::GAP_LOG));
            const f32 width = std::min(kit.metrics().measure(type_role::BODY, line.note).x, end - message.min.x);
            const rect area{math::vec2(end - width, message.min.y), math::vec2(end, message.max.y)};
            paint.text_in(type_role::BODY, area, rowInk(colour_token::STRONG), line.note);
            message.max.x = std::max(message.min.x, area.min.x - kit.tokens().px(metric::GAP_LOG));
        }
        // A log line is one line (the clipper's rows are even): a message of several shows its first, ending in an
        // ellipsis, drawn without recording it, so the record and the tooltip keep the message whole.
        const bool several = line.message.find_first_of("\r\n") != std::string_view::npos;
        detail::log_line_buffer firstLine = {};
        const std::string_view shown = detail::shown_log_message(line.message, firstLine);
        if (paint.draw_list() != nullptr) {
            painter(*paint.draw_list(), kit).text_in(type_role::LOG, message, messageInk, shown);
        }
        kit.record().append_text(item.record_index(), line.message);
        // A message cut by its column, or of several lines, shows whole while the pointer rests on its line (measured
        // only then).
        if (item.hovered() && !line.message.empty() &&
            (several || kit.metrics().measure(type_role::LOG, line.message).x > message.width() + CUT_TOLERANCE)) {
            (void) tooltip(line.message);
        }
        // Once for a double click: its second release does not tell again, line_activated() does.
        const bool pressed = line.pressable && item.pressed();
        const int clicks = pressed ? ImGui::GetIO().MouseClickedLastCount[ImGuiMouseButton_Left] : 0;
        mLineActivated = clicks == 2;
        return clicks == 1;
    }

    bool list_view::entry(usize index, const history_entry &entry) {
        CONJURE_ASSERT(mProps.look == list_look::HISTORY, "list_view::entry draws the entries of a HISTORY list");
        CONJURE_ASSERT(mFrame == nullptr || mFrame->clipping, "list_view::entry draws the rows of a step()");
        if (mFrame == nullptr || !mFrame->clipping || mProps.look != list_look::HISTORY || index >= mProps.rows) {
            return false;
        }
        const kit_context &kit = *mFrame->kit;
        const token_set &tokens = kit.tokens();
        const rect bounds = detail::next_row(*mFrame);
        const id_scope scope(static_cast<u64>(index));
        widget_options options = {};
        options.kind = widget_kind::HISTORY_ROW;
        widget_scope item(ROW_KEY, bounds, options);

        const detail::row_look look = detail::look_of_row(entry.current, item.look(), item.disabled());
        const colour_token label = look.ink(entry.undone ? colour_token::DIMMED_TEXT : colour_token::BODY_TEXT);
        item.describe(look.fill, look.line, label, type_role::BODY);
        if (item.visible()) {
            const painter paint = item.paint();
            const rect fill = detail::fill_of_row(bounds, tokens);
            const f32 radius = tokens.px(metric::RADIUS_FIELD);
            paint.fill(fill, look.fill, radius);
            if (look.line != colour_token::CLEAR) {
                paint.stroke(fill, look.line, radius);
            }
            // The label from the tree's indent, the detail right-aligned before the padding (at most half the row),
            // a gap between them.
            const f32 start = fill.min.x + tokens.px(metric::TREE_INDENT_BASE);
            const f32 end = std::max(start, fill.max.x - view_px(VIEW_ROW_PADDING, tokens));
            rect detailArea = {};
            f32 labelEnd = end;
            if (!entry.detail.empty()) {
                const f32 natural = kit.metrics().measure(type_role::BODY, entry.detail).x;
                const f32 width = std::min(natural, (end - start) * 0.5f);
                detailArea = rect{math::vec2(end - width, bounds.min.y), math::vec2(end, bounds.max.y)};
                labelEnd = std::max(start, detailArea.min.x - tokens.px(metric::GAP_ROW));
            }
            const rect text{math::vec2(start, bounds.min.y), math::vec2(labelEnd, bounds.max.y)};
            paint.text_in(type_role::BODY, text, label, entry.label);
            if (!entry.detail.empty()) {
                // An undone entry's detail dims with its label (the one dim rule): muted beside a dimmed label read
                // brighter than the label it explains (the v11 images, 6.05 to 6.86:1 against 3.42 to 3.94:1).
                const colour_token detailInk = look.ink(entry.undone ? colour_token::DIMMED_TEXT : colour_token::MUTED);
                paint.text_in(type_role::BODY, detailArea, detailInk, entry.detail, text_align::RIGHT);
            }
            detail::focus_ring(paint, item.look(), fill, radius);
        }
        return item.pressed();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void list_view::finish() {
        if (mFinished) {
            return;
        }
        mFinished = true;
        if (mFrame == nullptr || !mFrame->visible) {
            return;
        }
        if (mFrame->clipping) {
            mFrame->clipper.End();
            mFrame->clipping = false;
        }
        // Remember the actual bottom so a scroll up next frame can be told from a change of height or row count.
        if (mProps.follow && mAtBottom) {
            detail::note_follow_scroll(*mFrame->window);
        }
    }

    void list_view::resize_grips(const rect &firstRow) {
        // Before the first line, so a grip takes the left button over the lines it lies on (ImGui gives the hover to
        // the first item under it); the line there is hovered too, for its tooltip and right-click menu
        // (share_hover). Its rule runs through the lines shown, not the empty view below them.
        const kit_context &kit = *mFrame->kit;
        const token_set &tokens = kit.tokens();
        const ImGuiWindow &window = *mFrame->window;
        const f32 top = std::max(firstRow.min.y, window.InnerClipRect.Min.y);
        const f32 bottom =
          std::min(firstRow.min.y + static_cast<f32>(mProps.rows) * mFrame->rowHeight, window.InnerClipRect.Max.y);
        if (bottom <= top) {
            return;
        }
        const layout_guard layout;
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const f32 gap = tokens.px(metric::GAP_LOG);
        const f32 scale = std::max(tokens.scale, MIN_KIT_SCALE);
        // What the message can give up before it comes to TABLE_MIN_COLUMN: the most a drag widens a column by, so
        // the message keeps its least and the grips stay inside the view, where they can be found again (#327). A
        // list narrowed after a drag is arrange_log_line's: it places the dragged columns narrower, so a drag starts
        // from the width shown.
        const f32 room = std::max(0.0f, mColumns.message.width() - view_px(TABLE_MIN_COLUMN, tokens));
        const std::array<const rect *, LOG_RESIZABLE_COLUMNS> columns = {
            &mColumns.time,
            &mColumns.level,
            &mColumns.category,
        };
        const usize first = mProps.showTime ? 0 : 1;
        // As a drag of column 'pressed' first moves: each other column dragged to a width the list shows narrower (a
        // list narrowed after the drag) takes the width shown as its dragged width, so the line fits as it is shown
        // and the pressed column alone changes as the pointer moves (#327). Columns shown at their dragged width are
        // left as they are.
        const auto keep_shown_widths = [&](usize pressed) {
            for (usize other = first; other < columns.size(); ++other) {
                const f32 dragged = detail::read_state(*mFrame, LOG_WIDTH_STATE, other, 0.0f);
                if (other == pressed || !std::isfinite(dragged) || !(dragged > 0.0f)) {
                    continue;
                }
                const f32 shown = columns[other]->width();
                if (shown < view_px(std::max(dragged, TABLE_MIN_COLUMN), tokens) - NARROWED_TOLERANCE) {
                    detail::write_state(*mFrame, LOG_WIDTH_STATE, other, shown / scale);
                }
            }
        };
        for (usize column = first; column < columns.size(); ++column) {
            const rect &box = *columns[column];
            const rect grip{math::vec2(box.max.x, top), math::vec2(box.max.x + std::max(line, gap), bottom)};
            const id_scope scope(static_cast<u64>(column));
            widget_options handle = {};
            handle.kind = widget_kind::SEPARATOR;
            handle.focusable = false;
            widget_scope item(LOG_RESIZE_KEY, grip, handle);
            detail::share_hover(item);
            if (item.hovered() || item.held()) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }
            const bool reset = item.hovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            if (reset) {
                detail::write_state(*mFrame, LOG_WIDTH_STATE, column, 0.0f);
                detail::write_state(*mFrame, LOG_DRAG_STATE, column, LOG_DRAG_RESET);
            } else if (item.held()) {
                // The bounds are taken as the drag starts, from the columns the press saw.
                const f32 width = box.width() / scale;
                const f32 widest = (box.width() + room) / scale;
                if (context.ActiveIdIsJustActivated && context.ActiveId == item.id()) {
                    detail::write_state(*mFrame, LOG_DRAG_STATE, column, width);
                    detail::write_state(*mFrame, LOG_DRAG_MOST_STATE, column, widest);
                    detail::write_state(*mFrame, LOG_DRAG_MOVED_STATE, i64{0});
                }
                const f32 start = detail::read_state(*mFrame, LOG_DRAG_STATE, column, width);
                const f32 moved =
                  (context.IO.MousePos.x - context.IO.MouseClickedPos[ImGuiMouseButton_Left].x) / scale;
                // Nothing is written until the pointer moves past the drag threshold, so a click, and its wobble of
                // a pixel or two, keeps the widths dragged to. As it first moves, the other dragged columns take the
                // widths shown, so the grip follows the pointer from where the press saw it; past the threshold the
                // width takes the whole movement, so the line catches up with the pointer. A pointer whose position
                // is not known (outside every window, on some backends) writes nothing.
                const bool known = ImGui::IsMousePosValid();
                if (start >= 0.0f && known && detail::read_state(*mFrame, LOG_DRAG_MOVED_STATE, i64{0}) == 0 &&
                    detail::drag_past_threshold()) {
                    detail::write_state(*mFrame, LOG_DRAG_MOVED_STATE, i64{1});
                    keep_shown_widths(column);
                }
                if (start >= 0.0f && known && detail::read_state(*mFrame, LOG_DRAG_MOVED_STATE, i64{0}) != 0) {
                    const f32 most =
                      std::max(TABLE_MIN_COLUMN, detail::read_state(*mFrame, LOG_DRAG_MOST_STATE, column, widest));
                    detail::write_state(
                      *mFrame,
                      LOG_WIDTH_STATE,
                      column,
                      std::clamp(start + moved, TABLE_MIN_COLUMN, most)
                    );
                }
            }
            const bool pressed = item.held() && context.ActiveIdIsJustActivated && context.ActiveId == item.id();
            const bool dragMoved = detail::read_state(*mFrame, LOG_DRAG_MOVED_STATE, i64{0}) != 0;
            detail::track_width(kept_log(*mFrame, mProps.persistScope, column), reset, pressed, item.held(), dragMoved);
            // One unbroken 1 px line down the middle of the gap through every line shown, line2 at rest, so it can be
            // found, under the pointer and while dragged (the owner's round 5 look: "Keep the line using the dark
            // accent colour, I don't like the changing hovered or clicked."), as a table's and a property section's
            // dividers; the resize pointer shows it can be dragged.
            item.describe(colour_token::CLEAR, colour_token::LINE2, colour_token::CLEAR, type_role::LOG);
            if (item.visible()) {
                const f32 middle = std::floor(grip.centre().x);
                const rect edge{math::vec2(middle, grip.min.y), math::vec2(middle + line, grip.max.y)};
                item.paint().fill(edge, colour_token::LINE2);
            }
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // What a LOG row shows

    namespace detail {
        std::string_view shown_log_message(std::string_view message, log_line_buffer &buffer) noexcept {
            const usize lineBreak = message.find_first_of("\r\n");
            if (lineBreak == std::string_view::npos) {
                return message;
            }
            const usize length = character_start(message, std::min(lineBreak, LOG_FIRST_LINE_BYTES));
            std::memcpy(buffer.data(), message.data(), length);
            std::memcpy(buffer.data() + length, LOG_ELLIPSIS.data(), LOG_ELLIPSIS.size());
            return std::string_view(buffer.data(), length + LOG_ELLIPSIS.size());
        }
    }
}
