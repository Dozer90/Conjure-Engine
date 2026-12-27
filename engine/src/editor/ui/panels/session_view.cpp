#include "editor/ui/panels/session_view.h"

#include "editor/kit/action_list.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/ui/panels/ai_session_panel.h"

#include <algorithm>
#include <cmath>

namespace conjure::editor::ui {

    namespace {
        using kit::colour_token;
        using kit::metric;
        using kit::rect;
        using kit::type_role;

        constexpr f32 SESSION_ROW = 24.0f;
        constexpr f32 CODE_LINE = 17.0f;

        [[nodiscard]] f32 px(const kit::token_set &tokens, f32 value) {
            return std::round(tokens.scale * value);
        }

        [[nodiscard]] f32 box_left(const kit::token_set &tokens, f32 width, bool nested) {
            return std::min(px(tokens, nested ? 124.0f : 100.0f), width * 0.32f);
        }

        [[nodiscard]] f32 box_width(const kit::token_set &tokens, f32 width, bool nested) {
            return std::max(0.0f, (width - box_left(tokens, width, nested)) * 0.5f - tokens.px(metric::PAD_CONTROL));
        }

        // Token boundaries include the quotes. Wrap a long token on code point boundaries, including an error
        // message or an entire line of base64. Copy reads the wire string, never these spans.
        [[nodiscard]] usize token_end(std::string_view line, usize start, colour_token &colour) {
            const char first = line[start];
            if (first == '"') {
                usize end = start + 1;
                while (end < line.size()) {
                    const char ch = line[end++];
                    if (ch == '"') {
                        break;
                    }
                    if (ch == '\\' && end < line.size()) {
                        ++end;
                    }
                }
                colour = end < line.size() && line[end] == ':' ? colour_token::ACCENT : colour_token::PLAY;
                return end;
            }
            if ((first >= '0' && first <= '9') || first == '-' || first == 'n' || first == 't' || first == 'f') {
                colour = colour_token::WARNING;
                return std::min(line.size(), line.find_first_of(", \n]}", start));
            }
            colour = colour_token::BODY_TEXT;
            return start + 1;
        }

        [[nodiscard]] f32 wrap_preview(
          std::vector<session_span> &spans,
          std::string_view text,
          f32 width,
          f32 advance,
          f32 lineHeight
        ) {
            constexpr usize MAX_LINES = 32;
            const usize columns = static_cast<usize>(std::max(1.0f, std::floor(width / advance)));
            usize column = 0;
            usize line = 0;
            usize offset = 0;
            while (offset < text.size()) {
                if (line == MAX_LINES - 1) {
                    spans.push_back({"...", colour_token::MUTED, 0.0f, lineHeight * static_cast<f32>(line)});
                    break;
                }
                if (text[offset] == '\n' || column == columns) {
                    if (text[offset] == '\n') {
                        ++offset;
                    }
                    ++line;
                    column = 0;
                    continue;
                }
                if (text[offset] == ' ') {
                    ++offset;
                    ++column;
                    continue;
                }
                colour_token ink = colour_token::BODY_TEXT;
                const usize end = token_end(text, offset, ink);
                while (offset < end && line < MAX_LINES - 1) {
                    if (column == columns) {
                        ++line;
                        column = 0;
                        continue;
                    }
                    const usize begin = offset;
                    const f32 x = static_cast<f32>(column) * advance;
                    while (offset < end && column < columns) {
                        ++offset;
                        while (offset < end && (static_cast<u8>(text[offset]) & 0xC0u) == 0x80u) {
                            ++offset;
                        }
                        ++column;
                    }
                    spans.push_back({text.substr(begin, offset - begin), ink, x, lineHeight * static_cast<f32>(line)});
                }
            }
            return lineHeight * static_cast<f32>(line + 1);
        }

        void draw_box(
          bool sent,
          const session_payload &payload,
          const std::vector<session_span> &spans,
          const rect &area
        ) {
            if (area.empty()) {
                return;
            }
            const auto &tokens = kit::require_kit().tokens();
            const f32 radius = tokens.px(metric::RADIUS_CONTROL);
            const f32 pad = tokens.px(metric::PAD_CONTROL);
            const f32 header = tokens.px(metric::TABLE_ROW);
            const f32 top = area.min.y + header;
            kit::widget_scope box(sent ? "sent" : "received", area,
              {.kind = kit::widget_kind::CONTAINER, .interactive = false, .hoverable = false, .focusable = false});
            if (!box.visible()) {
                return;
            }
            const auto paint = box.paint();
            box.describe(colour_token::SUNKEN, colour_token::LINE, colour_token::BODY_TEXT, type_role::MONO);
            paint.fill(area, colour_token::SUNKEN, radius);
            paint.stroke(area, colour_token::LINE, radius);
            paint.line({area.min.x, top}, {area.max.x, top}, colour_token::LINE2);

            const f32 buttonHeight = tokens.px(metric::CONTROL_TINY);
            const kit::button_props copy = {.label = "Copy", .height = kit::control_height::TINY};
            const f32 natural = kit::measure(copy, kit::require_kit().metrics(), tokens).x;
            const f32 buttonWidth = std::min(natural, area.width() * 0.5f);
            const f32 left = area.max.x - tokens.px(metric::PAD_FIELD) - buttonWidth;
            const f32 buttonTop = kit::centre_in(area.min.y, header, buttonHeight);
            const rect title{{area.min.x + pad, area.min.y}, {left, top}};
            paint.text_in(type_role::BODY, title, colour_token::MUTED, sent ? "Sent" : "Received");
            const rect button = rect::at({left, buttonTop}, {buttonWidth, buttonHeight});
            {
                const kit::disabled_scope unavailable(payload.text.empty());
                if (kit::button(sent ? "copy_sent" : "copy_received", copy, button)) {
                    kit::set_clipboard_text(payload.text);
                }
            }
            const math::vec2 start(area.min.x + pad, top + tokens.px(metric::GAP_HEADER));
            const kit::clip_scope clip(paint, {start, area.max});
            for (const auto &span : spans) {
                (void) paint.text(type_role::MONO, start + math::vec2(span.x, span.y), span.colour, span.text);
            }
        }

        void draw_boxes(const session_layout &entry, const rect &header, f32 height) {
            const auto &tokens = kit::require_kit().tokens();
            const f32 left = header.min.x + box_left(tokens, header.width(), entry.nested);
            const f32 width = box_width(tokens, header.width(), entry.nested);
            const f32 top = header.max.y + tokens.px(metric::GAP_SEGMENT);
            const f32 bottom = header.min.y + height - tokens.px(metric::GAP_HEADER);
            const rect sent{{left, top}, {left + width, bottom}};
            const f32 right = sent.max.x + tokens.px(metric::PAD_CONTROL);
            const rect received{{right, top}, {right + width, bottom}};
            draw_box(true, entry.row->sent, entry.sent, sent);
            draw_box(false, entry.row->received, entry.received, received);
        }

        void copy_menu(const session_action &row) {
            const kit::context_menu menu(ai_session_panel::LINE_MENU_KEY);
            if (!menu.open()) {
                return;
            }
            const auto &line = row.received.text.empty() ? row.sent.text : row.received.text;
            if (kit::menu_item(ai_session_panel::COPY_LINE_ITEM, {.label = "Copy line"})) {
                kit::set_clipboard_text(line);
            }
            // The open batch shows its children in place of two more boxes. Keep both envelopes available.
            if (!row.children.empty() && kit::menu_item("batch_sent", {.label = "Copy Sent"})) {
                kit::set_clipboard_text(row.sent.text);
            }
        }

        [[nodiscard]] bool draw_header(const session_layout &entry, const rect &bounds) {
            const auto &row = *entry.row;
            const bool expandable = !row.sent.text.empty() || !row.received.text.empty();
            kit::widget_scope item("action", bounds,
              {.kind = kit::widget_kind::LOG_ROW, .interactive = expandable, .focusable = expandable});
            if (!item.visible()) {
                return false;
            }
            const auto &kitContext = kit::require_kit();
            const auto &tokens = kitContext.tokens();
            const auto &metrics = kitContext.metrics();
            const auto paint = item.paint();
            const auto fill = item.hovered() ? colour_token::ROW_HOVERED : colour_token::CLEAR;
            const auto ink = row.failure.empty() ? colour_token::STRONG : colour_token::ERR;
            item.describe(fill, colour_token::CLEAR, ink, type_role::BODY);
            if (item.hovered()) {
                paint.fill(bounds, fill);
            }
            const f32 pad = tokens.px(metric::PAD_CONTROL);
            const f32 gap = tokens.px(metric::GAP_HEADER);
            const f32 icon = tokens.px(metric::ICON_TINY);
            const f32 right = bounds.max.x - pad;
            const f32 top = bounds.min.y;
            const f32 bottom = bounds.max.y;
            f32 x = bounds.min.x + pad;
            const f32 timeWidth = px(tokens, 62.0f);
            if (!entry.nested) {
                const rect time{{x, top}, {std::min(x + timeWidth, right), bottom}};
                paint.text_in(type_role::MONO, time, colour_token::FAINT, row.time);
            }
            x += timeWidth + gap + (entry.nested ? px(tokens, SESSION_ROW) : 0.0f);
            if (expandable) {
                const math::vec2 point(x, kit::centre_in(top, bounds.height(), icon));
                const auto turn = row.open ? kit::icon_turn::NONE : kit::icon_turn::QUARTER;
                paint.icon("chevron.down", point, icon, colour_token::MUTED, turn);
            }
            x += icon + gap;
            bool clipped = false;
            const auto write = [&](std::string_view text, type_role role, colour_token colour, f32 space) {
                if (text.empty()) {
                    return;
                }
                if (x >= right) {
                    clipped = true;
                    return;
                }
                const auto line = text.substr(0, text.find_first_of("\r\n"));
                const f32 width = metrics.measure(role, line).x;
                clipped = clipped || line.size() != text.size() || kit::cuts_text(width, right - x);
                const f32 end = std::min(right, x + width);
                paint.text_in(role, rect{{x, top}, {end, bottom}}, colour, line);
                x = end + space;
            };
            write(row.title, type_role::CONTROL, colour_token::STRONG, gap);
            const auto subjectInk = row.level == core::log_level::WARN ? colour_token::WARNING : colour_token::MUTED;
            write(row.subject, type_role::BODY, subjectInk, gap);
            write(row.outcome(), type_role::BODY, colour_token::MUTED, px(tokens, 3.0f));
            const std::string_view failure = row.failure;
            const auto first = failure.substr(0, failure.find_first_of("\r\n"));
            write(first, type_role::BODY, colour_token::ERR, gap);
            if (item.hovered()) {
                if (clipped) {
                    (void) kit::tooltip(row.details);
                } else if (failure.find_first_not_of("\r\n", first.size()) != std::string_view::npos) {
                    (void) kit::tooltip(failure);
                }
            }
            return item.pressed();
        }
    }

    void session_view::add(session_action &row, const kit::token_set &tokens, bool nested) {
        session_layout &entry = mLayout.emplace_back();
        entry.row = &row;
        entry.nested = nested;
        entry.top = mHeight;
        mHeight += px(tokens, SESSION_ROW);
        if (row.open && row.children.empty()) {
            const f32 width = box_width(tokens, mWidth, nested) - 2.0f * tokens.px(metric::PAD_CONTROL);
            const f32 line = px(tokens, CODE_LINE);
            const f32 sent = wrap_preview(entry.sent, row.sent.preview, width, mAdvance, line);
            const f32 received = wrap_preview(entry.received, row.received.preview, width, mAdvance, line);
            mHeight += tokens.px(metric::GAP_SEGMENT) + tokens.px(metric::TABLE_ROW) +
              tokens.px(metric::GAP_HEADER) * 3.0f + std::max(sent, received);
        }
        entry.bottom = mHeight;
        if (row.open) {
            for (auto &child : row.children) {
                add(child, tokens, true);
            }
        }
    }

    f32 session_view::layout(f32 width, const kit::token_set &tokens, f32 advance) {
        if (mRevision == actions.revision && mWidth == width && mScale == tokens.scale && mAdvance == advance) {
            return -1.0f;
        }
        mRevision = actions.revision;
        mWidth = width;
        mScale = tokens.scale;
        mAdvance = advance;
        mLayout.clear();
        mHeight = tokens.px(metric::RADIUS_FIELD);
        for (auto &row : actions.rows) {
            add(row, tokens, false);
        }
        mHeight += tokens.px(metric::RADIUS_FIELD);
        if (mAnchor != 0) {
            for (const auto &entry : mLayout) {
                if (entry.row->key == mAnchor) {
                    const f32 offset = std::min(mOffset, entry.bottom - entry.top - 1.0f);
                    const f32 restored = std::max(0.0f, entry.top + offset);
                    // Leave a wheel step untouched when the same row still starts at the same height.
                    return restored == mScroll ? -1.0f : restored;
                }
            }
            return 0.0f;
        }
        return -1.0f;
    }

    void session_view::draw(f32 height) {
        const auto &context = kit::require_kit();
        const auto &tokens = context.tokens();
        const f32 advance = std::max(1.0f, context.metrics().measure(type_role::MONO, "0").x);
        const f32 restore = layout(kit::available_width(), tokens, advance);
        kit::detail::action_list view(ai_session_panel::TRANSCRIPT_KEY, {0.0f, height}, mHeight, restore);
        if (view.bounds.empty()) {
            return;
        }
        const auto first = std::upper_bound(mLayout.begin(), mLayout.end(), view.scroll,
          [](f32 y, const session_layout &entry) { return y < entry.bottom; });
        const f32 rowHeight = px(tokens, SESSION_ROW);
        for (auto it = first; it != mLayout.end() && it->top < view.scroll + view.bounds.height(); ++it) {
            const kit::id_scope id(it->row->key);
            const f32 top = view.bounds.min.y + it->top - view.scroll;
            const rect header = rect::at({view.bounds.min.x, top}, {view.bounds.width(), rowHeight});
            if (header.max.y > view.bounds.min.y) {
                if (draw_header(*it, header)) {
                    it->row->open = !it->row->open;
                    ++actions.revision;
                    view.follow = false;
                }
                copy_menu(*it->row);
            }
            if (it->bottom - it->top > rowHeight) {
                draw_boxes(*it, header, it->bottom - it->top);
                view.follow = false;
            }
        }
        mAnchor = !view.follow && first != mLayout.end() ? first->row->key : 0;
        mScroll = view.scroll;
        mOffset = mAnchor == 0 ? 0.0f : view.scroll - first->top;
    }
}
