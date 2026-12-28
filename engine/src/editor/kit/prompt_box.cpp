#include "editor/kit/prompt_box.h"

#include "editor/kit/item_probe.h"
#include "editor/kit/view_frame.h"
#include "editor/kit/widget_look.h"

#include "conjure/editor/kit/popups.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace conjure::editor::kit::detail {
    prompt_box::prompt_box(
      f32 height,
      f32 shown,
      const math::vec2 &inset,
      f32 radius,
      bool follow,
      std::optional<f32> start
    ) :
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
        mOpen = open_view(*mView, "lines", {area.width(), shown}, colour_token::CLEAR, 1.0f, rows, follow);
        if (mOpen) {
            mOrigin = {layout_cursor().x + inset.x, layout_cursor().y};
            f32 &moved = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("start"), -1.0f);
            if (start && std::exchange(moved, *start) != *start) {
                ImGui::SetScrollY(*start);
            }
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

    void sliding_text(std::string_view key, std::string_view text, const rect &area) {
        const auto &kit = require_kit();
        const math::vec2 size = kit.metrics().measure(type_role::BODY, text);
        const f32 most = std::max(0.0f, std::ceil(size.x - area.width()));
        const f32 top = area.min.y + (area.height() - size.y) * 0.5f;
        widget_options options = {};
        options.kind = widget_kind::LABEL;
        options.interactive = most > 0.0f;
        options.focusable = false;
        widget_scope scope(key, area, options);
        scope.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::STRONG, type_role::BODY);
        f32 &shift = *ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("shift"), 0.0f);
        if (most > 0.0f) {
            const auto &io = ImGui::GetIO();
            if (scope.held()) {
                shift -= io.MouseDelta.x;
            } else if (scope.hovered()) {
                shift -= (io.MouseWheel + io.MouseWheelH) * popup_px(40.0f, kit.tokens());
            }
        }
        shift = std::clamp(shift, 0.0f, most);
        constexpr std::string_view DOTS = "...";
        const f32 dots = kit.metrics().measure(type_role::BODY, DOTS).x;
        rect shown = area;
        const auto &paint = scope.paint();
        if (shift > 0.0f) {
            paint.text(type_role::BODY, {area.min.x, top}, colour_token::MUTED, DOTS);
            shown.min.x += dots;
        }
        if (shift < most) {
            paint.text(type_role::BODY, {area.max.x - dots, top}, colour_token::MUTED, DOTS);
            shown.max.x -= dots;
        }
        const clip_scope clip(paint, shown);
        paint.text(type_role::BODY, {area.min.x - shift, top}, colour_token::STRONG, text);
    }

    void show_link_pointer() {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }

    void running_mark(const rect &area, std::string_view number) {
        constexpr f64 PERIOD = 1.4;
        constexpr f64 TURN = 6.283185307179586;
        const auto &kit = require_kit();
        const auto swell = static_cast<f32>(0.5 - 0.5 * std::cos(ImGui::GetTime() * TURN / PERIOD));
        widget_scope scope("running", area, frame_options(widget_kind::LABEL));
        scope.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::STRONG, type_role::HEADING);
        theme_colour halo = kit.tokens().colour(colour_token::ACCENT);
        halo.a = static_cast<u8>(190.0f - 140.0f * swell);
        const f32 size = popup_px(14.0f + 6.0f * swell, kit.tokens());
        scope.paint().dot(area.centre(), size, halo);
        scope.paint().text_in(type_role::HEADING, area, colour_token::STRONG, number, text_align::CENTRE);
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
