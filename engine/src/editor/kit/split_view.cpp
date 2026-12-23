#include "conjure/editor/kit/views.h"

#include "editor/kit/widget_look.h"

#include "conjure/editor/kit/kit_context.h"

#include "conjure/core/assert.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

// The split view (views.h): two panes side by side with one divider, which drags and keeps its width as a table's
// column dividers do.

namespace conjure::editor::kit {

    namespace {
        constexpr std::string_view SPLIT_GRIP_KEY = "divider";

        // The strip left of the divider's line that drags it, in pixels at 100 %. The line lies at the strip's right
        // edge, against the second pane, so a table's rules there meet it.
        constexpr f32 SPLIT_GRIP_WIDTH = 6.0f;

        // The view's state in the window it is drawn in, under its id: the dragged width (pixels at 100 %, 0: the
        // default), the width a drag started from and whether the pointer has moved since the strip was pressed.
        constexpr const char *SPLIT_WIDTH_STATE = "#split.width";
        constexpr const char *SPLIT_DRAG_STATE = "#split.drag";
        constexpr const char *SPLIT_MOVED_STATE = "#split.moved";

        // The start width after a double click gave the default back: no drag until the button comes up, so the frames
        // the second press stays down cannot write the first click's width again.
        constexpr f32 SPLIT_DRAG_RESET = -1.0f;
    }

    split_view::split_view(std::string_view key, const split_view_props &props) {
        CONJURE_ASSERT(!key.empty(), "a split_view needs a key");
        const kit_context &kit = require_kit();
        const token_set &tokens = kit.tokens();
        mStart = save_layout_state();
        const ImVec2 available = ImGui::GetContentRegionAvail();
        mHeight = std::max(0.0f, available.y);
        const f32 scale = std::max(tokens.scale, MIN_KIT_SCALE);
        const f32 line = tokens.px(metric::LINE_WIDTH);
        const f32 strip = view_px(SPLIT_GRIP_WIDTH, tokens) + line;
        const id_scope scope(key);
        const u32 id = widget_id(SPLIT_GRIP_KEY);
        ImGuiStorage &state = *ImGui::GetStateStorage();
        const detail::kept_width kept = {ImHashStr(SPLIT_WIDTH_STATE, 0, id), props.persistScope, key};
        const ImGuiID dragKey = ImHashStr(SPLIT_DRAG_STATE, 0, id);
        const ImGuiID movedKey = ImHashStr(SPLIT_MOVED_STATE, 0, id);
        detail::seed_width(kept);
        const f32 dragged = state.GetFloat(kept.width, 0.0f);
        const f32 wanted = std::isfinite(dragged) && dragged > 0.0f ? dragged : props.width;
        // The second pane keeps its least before the first does, so what the panel lists stays readable.
        const f32 most = std::max(0.0f, available.x - strip - view_px(props.leastSecond, tokens));
        const f32 least = std::min(view_px(props.least, tokens), most);
        mFirst = std::floor(std::clamp(view_px(wanted, tokens), least, most));
        mOffset = mFirst + strip;
        if (!(mHeight > 0.0f)) {
            return;
        }

        const rect grip = rect::at(mStart.cursor + math::vec2(mFirst, 0.0f), math::vec2(strip, mHeight));
        widget_options options = {};
        options.kind = widget_kind::SEPARATOR;
        options.focusable = false;
        {
            widget_scope item(SPLIT_GRIP_KEY, grip, options);
            const ImGuiContext &context = *ImGui::GetCurrentContext();
            if (item.hovered() || item.held()) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            }
            const bool pressed = item.held() && context.ActiveIdIsJustActivated && context.ActiveId == item.id();
            const bool reset = item.hovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            if (reset) {
                state.SetFloat(kept.width, 0.0f);
                state.SetFloat(dragKey, SPLIT_DRAG_RESET);
            } else if (item.held()) {
                if (pressed) {
                    state.SetFloat(dragKey, mFirst / scale);
                    state.SetBool(movedKey, false);
                }
                // Nothing is written until the pointer passes the drag threshold (a click keeps the width), nor while
                // its position is not known.
                if (detail::drag_past_threshold()) {
                    state.SetBool(movedKey, true);
                }
                const f32 start = state.GetFloat(dragKey, mFirst / scale);
                if (start >= 0.0f && ImGui::IsMousePosValid() && state.GetBool(movedKey, false)) {
                    const f32 moved =
                      (context.IO.MousePos.x - context.IO.MouseClickedPos[ImGuiMouseButton_Left].x) / scale;
                    state.SetFloat(kept.width, std::clamp(start + moved, least / scale, most / scale));
                }
            }
            detail::track_width(kept, reset, pressed, item.held(), state.GetBool(movedKey, false));
            // line2 at rest, under the pointer and while dragged, as every divider (the owner's round 5 look).
            item.describe(colour_token::CLEAR, colour_token::LINE2, colour_token::CLEAR, type_role::BODY);
            if (item.visible()) {
                item.paint().fill(rect{math::vec2(grip.max.x - line, grip.min.y), grip.max}, colour_token::LINE2);
            }
        }
        restore_layout_state(mStart);
    }

    split_view::~split_view() {
        if (mSecond) {
            ImGui::Unindent(mOffset);
        }
        restore_layout_state(mStart);
        ImGui::ItemSize(ImVec2(0.0f, mHeight), 0.0f);
    }

    void split_view::second() {
        CONJURE_ASSERT(!mSecond, "split_view::second is called once");
        if (mSecond) {
            return;
        }
        mSecond = true;
        restore_layout_state(mStart);
        if (mOffset > 0.0f) {
            // An indent, so every line of the pane starts at its left (a table's rows under its header).
            ImGui::Indent(mOffset);
        }
    }
}
