#include "editor/kit/prompt_box.h"

#include "editor/kit/item_probe.h"
#include "editor/kit/view_frame.h"
#include "editor/kit/widget_look.h"

#include "conjure/editor/kit/popups.h"

#include "conjure/core/math.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace conjure::editor::kit::detail {
    namespace {
        // Of the box around a step's output, at 100 %. The bars lie outside the text, closer to the box's edges.
        constexpr f32 LOG_INSET = 11.0f;
        constexpr f32 LOG_RIGHT = 5.0f;
        constexpr f32 LOG_BOTTOM = 7.0f;
        constexpr f32 LOG_RADIUS = 10.0f;
        constexpr f32 LOG_BAR = 4.0f;

        constexpr f32 TRIANGLE_LONG = 6.0f;
        constexpr f32 TRIANGLE_SHORT = 4.0f;
        constexpr f32 TRIANGLE_GAP = 5.0f;

        // ImGui draws a bar this much smaller than its strip on each side.
        [[nodiscard]] f32 log_bar_strip(const token_set &tokens) {
            return popup_px(LOG_BAR, tokens) + 2.0f * SCROLLBAR_GRAB_INSET;
        }

        [[nodiscard]] rect log_view(const rect &area) {
            const auto &tokens = require_kit().tokens();
            const f32 inset = popup_px(LOG_INSET, tokens);
            return {
                area.min + math::vec2(inset, inset),
                area.max - math::vec2(popup_px(LOG_RIGHT, tokens), popup_px(LOG_BOTTOM, tokens))
            };
        }

        // The keyboard stops at a box with more in it than it shows.
        [[nodiscard]] widget_options log_options(const rect &area, const math::vec2 &size) {
            const rect view = log_view(area);
            auto options = frame_options(widget_kind::CONTAINER);
            options.focusable = size.x > view.width() || size.y > view.height();
            return options;
        }

        // How far the keys scroll while the keyboard is on the item 'id'. They don't move on to another item then. A
        // key that is held asks ImGui for a move more often than it counts as pressed.
        [[nodiscard]] math::vec2 scroll_of_keys(u32 id, f32 row, f32 page) {
            constexpr f32 ROWS_SIDEWAYS = 3.0f;
            struct scroll_key {
                ImGuiKey key = ImGuiKey_None;
                math::vec2 by = {};
            };
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            math::vec2 by(0.0f, 0.0f);
            if (id == 0 || context.NavId != id || context.ActiveId != 0) {
                return by;
            }
            const std::array keys = {
                scroll_key{ImGuiKey_UpArrow, {0.0f, -row}},
                scroll_key{ImGuiKey_DownArrow, {0.0f, row}},
                scroll_key{ImGuiKey_LeftArrow, {-row * ROWS_SIDEWAYS, 0.0f}},
                scroll_key{ImGuiKey_RightArrow, {row * ROWS_SIDEWAYS, 0.0f}},
                scroll_key{ImGuiKey_PageUp, {0.0f, -page}},
                scroll_key{ImGuiKey_PageDown, {0.0f, page}},
            };
            for (const auto &item : keys) {
                if (ImGui::IsKeyDown(item.key)) {
                    ImGui::NavMoveRequestCancel();
                }
                if (ImGui::IsKeyPressed(item.key)) {
                    by = by + item.by;
                }
            }
            return by;
        }

        // Where a box with this content is scrolled to in this frame. ImGui has applied the wheel and the bars to
        // the last frame's scroll, and has kept it inside what there is now.
        [[nodiscard]] math::vec2 scroll_log(ImGuiWindow &window, const log_content &content, i32 state, u32 id) {
            const ImGuiID endKey = ImHashStr("end");
            const ImGuiID topKey = ImHashStr("top");
            const ImGuiID stateKey = ImHashStr("state");
            const ImGuiID numberKey = ImHashStr("number");
            const ImGuiID placeKey = ImHashStr("place");
            auto &storage = window.StateStorage;
            const f32 end = window.ScrollMax.y;
            const f32 view = window.InnerRect.GetHeight();
            const f32 lastEnd = storage.GetFloat(endKey, 0.0f);
            const f32 lastTop = storage.GetFloat(topKey, 0.0f);

            const auto keys = scroll_of_keys(id, content.row, std::max(content.row, view - content.row));
            const f32 asked = std::clamp(window.Scroll.y + keys.y, 0.0f, end);
            const f32 scrolled = asked - std::min(lastTop, end);
            const bool follows = scrolled == 0.0f ? lastTop >= lastEnd : asked >= std::min(lastEnd, end);
            math::vec2 scroll(std::clamp(window.Scroll.x + keys.x, 0.0f, window.ScrollMax.x), end);
            if (window.Appearing || storage.GetInt(stateKey, state) != state) {
                scroll.x = 0.0f;
            } else if (!follows) {
                // The line that was the last one in view may have moved up, as lines above it went.
                const auto number = static_cast<usize>(storage.GetInt(numberKey, 0));
                const auto kept = std::ranges::lower_bound(content.numbers, number);
                const f32 moved = kept == content.numbers.end() ? 0.0f :
                  content.tops[static_cast<usize>(kept - content.numbers.begin())] - storage.GetFloat(placeKey, 0.0f);
                scroll.y = std::clamp(lastTop + scrolled + moved, 0.0f, end);
            }

            if (!content.numbers.empty()) {
                // The oldest lines go first, so the last one in view stays the longest.
                const auto below = std::ranges::lower_bound(content.tops, scroll.y + view);
                const auto last = static_cast<usize>(std::max<isize>(below - content.tops.begin(), 1) - 1);
                storage.SetInt(numberKey, static_cast<int>(content.numbers[last]));
                storage.SetFloat(placeKey, content.tops[last]);
            }
            storage.SetFloat(endKey, end);
            storage.SetFloat(topKey, scroll.y);
            storage.SetInt(stateKey, state);
            return scroll;
        }
    }

    prompt_box::prompt_box(f32 height, f32 shown, const math::vec2 &inset, f32 radius) :
        mFrame(
          "content",
          math::vec2(std::max(1.0f, available_width()), std::min(height, shown) + 2.0f * inset.y),
          frame_options(widget_kind::CONTAINER)
        ) {
        mFrame.describe(colour_token::SUNKEN, colour_token::CLEAR, colour_token::STRONG, type_role::BODY);
        const rect area = mFrame.bounds();
        mFrame.paint().fill(area, colour_token::SUNKEN, radius);
        mOrigin = area.min + inset;
        if (height <= shown) {
            mOpen = true;
            return;
        }
        mView = acquire_view_frame();
        if (mView == nullptr) {
            return;
        }
        ImGui::SetCursorScreenPos({area.min.x, mOrigin.y});
        // Rows one pixel high: they only give the view its height, as the lines in it differ in theirs.
        const auto rows = static_cast<usize>(std::ceil(height));
        // Lines that are scrolled out are not submitted. Without the whole height ImGui would take the last line in
        // view for the end, and scroll no further.
        ImGui::SetNextWindowContentSize({0.0f, std::ceil(height)});
        mOpen = open_view(*mView, "lines", {area.width(), shown}, colour_token::CLEAR, 1.0f, rows, false);
        if (mOpen) {
            mOrigin = {layout_cursor().x + inset.x, layout_cursor().y};
            mScroll = std::max(0.0f, area.min.y + inset.y - mOrigin.y);
        }
    }

    prompt_box::~prompt_box() {
        if (mView != nullptr) {
            close_view(*mView);
            release_view_frame(mView);
        }
    }

    bool prompt_box::shows(const rect &area) {
        return ImGui::IsRectVisible({area.min.x, area.min.y}, {area.max.x, area.max.y});
    }

    void prompt_box::reveal(const rect &area) {
        const ImRect whole(area.min.x, area.min.y, area.max.x, area.max.y);
        ImGui::ScrollToRect(ImGui::GetCurrentWindow(), whole, ImGuiScrollFlags_KeepVisibleEdgeY);
    }

    log_box::log_box(const rect &area, const log_content &content, i32 state) :
        mFrame("content", area, log_options(area, content.size)) {
        const auto &tokens = mFrame.tokens();
        mFrame.describe(colour_token::SUNKEN, colour_token::CLEAR, colour_token::MUTED, type_role::LOG);
        mFrame.paint().fill(area, colour_token::SUNKEN, popup_px(LOG_RADIUS, tokens));
        focus_ring(mFrame.paint(), mFrame.look(), area, popup_px(LOG_RADIUS, tokens));
        const rect view = log_view(area);
        record_item item = {};
        item.kind = widget_kind::CONTAINER;
        item.id = widget_id("lines");
        item.bounds = view;
        item.state = item_state_flags::VISIBLE;
        (void) mFrame.kit().record().add(item, "lines");

        ImGui::SetCursorScreenPos({view.min.x, view.min.y});
        ImGui::SetNextWindowContentSize({std::ceil(content.size.x), std::ceil(content.size.y)});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, log_bar_strip(tokens));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, 0);
        // The window and its bars are the kit's own items, not stock ones.
        enter_kit_submission();
        mOpen = ImGui::BeginChild(
          item.id,
          {view.width(), view.height()},
          ImGuiChildFlags_NavFlattened,
          ImGuiWindowFlags_HorizontalScrollbar
        );
        leave_kit_submission();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        mOrigin = layout_cursor();
        if (!mOpen) {
            return;
        }
        // Not ImGui's own request, which waits for the next frame: the lines are there in this one.
        ImGuiWindow &window = *ImGui::GetCurrentWindowRead();
        const auto scroll = scroll_log(window, content, state, mFrame.id());
        mOrigin = mOrigin + math::vec2(window.Scroll.x - scroll.x, window.Scroll.y - scroll.y);
        window.Scroll = ImVec2(scroll.x, scroll.y);
    }

    log_box::~log_box() {
        enter_kit_submission();
        ImGui::EndChild();
        leave_kit_submission();
    }

    f32 log_box::height_for(f32 content) {
        const auto &tokens = require_kit().tokens();
        return popup_px(LOG_INSET, tokens) + content + log_bar_strip(tokens) + popup_px(LOG_BOTTOM, tokens);
    }

    f32 log_box::room(f32 width) {
        const auto &tokens = require_kit().tokens();
        return width - popup_px(LOG_INSET, tokens) - popup_px(LOG_RIGHT, tokens) - log_bar_strip(tokens);
    }

    void show_link_pointer() {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }

    void running_mark(const rect &area, std::string_view number, std::optional<f32> share) {
        constexpr f64 PERIOD = 1.4;
        constexpr f32 TOP = -0.5f * math::PI;
        constexpr f32 UNKNOWN = 0.75f;          // the arc's length while the share is not known
        constexpr int PIECES = 40;
        widget_scope scope("running", area, frame_options(widget_kind::LABEL));
        scope.describe(colour_token::SUNKEN, colour_token::ACCENT, colour_token::STRONG, type_role::HEADING);
        const auto &tokens = scope.tokens();
        const auto &paint = scope.paint();
        const f32 size = area.width();
        const f32 width = size * 0.18f;
        paint.dot(area.centre(), size, colour_token::SUNKEN);
        if (scope.visible() && paint.draw_list() != nullptr) {
            // The disc's own centre: dot() puts its corner on a whole pixel.
            const f32 half = size * 0.5f;
            const auto centre = area.centre();
            const ImVec2 middle(std::round(centre.x - half) + half, std::round(centre.y - half) + half);
            const f32 radius = half - width * 0.5f;
            const f32 length = math::TWO_PI * (share ? std::clamp(*share, 0.0f, 1.0f) : UNKNOWN);
            const f32 step = length / static_cast<f32>(PIECES);
            const auto spin = static_cast<f32>(std::fmod(ImGui::GetTime() / PERIOD, 1.0));
            const f32 tail = TOP + (share ? 0.0f : math::TWO_PI * spin);
            const auto from = tokens.colour(colour_token::SUNKEN);
            const auto to = tokens.colour(colour_token::ACCENT);
            auto &list = *paint.draw_list();
            for (int i = 0; i < PIECES && length > 0.0f; ++i) {
                // Each piece reaches under the next one, so no gap shows where they meet.
                const f32 start = tail + step * static_cast<f32>(i);
                const f32 end = start + step * (i + 1 == PIECES ? 1.0f : 1.5f);
                const auto colour = mix_theme_colours(from, to, static_cast<f32>(i + 1) / static_cast<f32>(PIECES));
                list.PathArcTo(middle, radius, start, end, 3);
                list.PathStroke(IM_COL32(colour.r, colour.g, colour.b, 255), 0, width);
            }
            const f32 head = tail + length;
            const ImVec2 tip(middle.x + radius * std::cos(head), middle.y + radius * std::sin(head));
            list.AddCircleFilled(tip, width * 0.5f, paint.packed(colour_token::ACCENT));
        }
        paint.text_in(type_role::HEADING, area, colour_token::STRONG, number, text_align::CENTRE);
    }

    f32 disclosure_width(std::string_view label) {
        const auto &kit = require_kit();
        const f32 text = std::ceil(kit.metrics().measure(type_role::BODY, label).x);
        return popup_px(TRIANGLE_LONG, kit.tokens()) + popup_px(TRIANGLE_GAP, kit.tokens()) + text;
    }

    bool disclosure(std::string_view key, std::string_view label, const rect &area, bool shown) {
        widget_scope scope(key, area, options_of(widget_kind::BUTTON));
        pointer_cursor(scope);
        const auto &tokens = scope.tokens();
        const bool pointed = scope.shows(item_state_flags::HOVERED) || scope.shows(item_state_flags::HELD);
        const auto colour = pointed ? colour_token::STRONG : colour_token::MUTED;
        scope.describe(colour_token::CLEAR, colour_token::CLEAR, colour, type_role::BODY);
        const auto &paint = scope.paint();
        const f32 room = popup_px(TRIANGLE_LONG, tokens);
        if (scope.visible() && paint.draw_list() != nullptr) {
            const f32 longHalf = room * 0.5f;
            const f32 shortHalf = popup_px(TRIANGLE_SHORT, tokens) * 0.5f;
            const ImVec2 middle(area.min.x + longHalf, std::floor(area.centre().y));
            // Clockwise, as ImGui's smooth edges want it.
            if (shown) {
                paint.draw_list()->AddTriangleFilled(
                  {middle.x - longHalf, middle.y - shortHalf},
                  {middle.x + longHalf, middle.y - shortHalf},
                  {middle.x, middle.y + shortHalf},
                  paint.packed(colour)
                );
            } else {
                paint.draw_list()->AddTriangleFilled(
                  {middle.x - shortHalf, middle.y - longHalf},
                  {middle.x + shortHalf, middle.y},
                  {middle.x - shortHalf, middle.y + longHalf},
                  paint.packed(colour)
                );
            }
        }
        const rect words{{area.min.x + room + popup_px(TRIANGLE_GAP, tokens), area.min.y}, area.max};
        paint.text_in(type_role::BODY, words, colour, label);
        focus_ring(paint, scope.look(), area, tokens.px(metric::RADIUS_CONTROL));
        return scope.pressed();
    }

    void set_line_gap(f32 gap) {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + gap - ImGui::GetStyle().ItemSpacing.y);
    }

    void ensure_line_gap() {
        const f32 missing = ImGui::GetItemRectMax().y + ImGui::GetStyle().ItemSpacing.y - ImGui::GetCursorScreenPos().y;
        if (missing > 0.0f) {
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + missing);
        }
    }
}
