#include "editor/kit/prompt_box.h"

#include "editor/kit/item_probe.h"
#include "editor/kit/view_frame.h"
#include "editor/kit/widget_look.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace conjure::editor::kit::detail {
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
        mOpen = open_view(*mView, "lines", {area.width(), shown}, colour_token::CLEAR, 1.0f, rows);
        if (mOpen) {
            mOrigin = {layout_cursor().x + inset.x, layout_cursor().y};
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
