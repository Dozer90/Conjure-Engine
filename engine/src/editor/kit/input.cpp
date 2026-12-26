#include "conjure/editor/kit/input.h"
#include "conjure/editor/kit/popups.h"

#include "conjure/engine/imgui_layer.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>

// The pointer and the keyboard of the current ImGui frame (docs/design/04b_editor_widget_kit.md 3.16.4): ImGui's io and
// its window queries, read without exposing ImGui to the panels that use them.

namespace conjure::editor::kit {

    namespace {
        [[nodiscard]] ImGuiMouseButton imgui_button_of(mouse_button button) noexcept {
            switch (button) {
                case mouse_button::LEFT:
                    return ImGuiMouseButton_Left;
                case mouse_button::RIGHT:
                    return ImGuiMouseButton_Right;
                case mouse_button::MIDDLE:
                    return ImGuiMouseButton_Middle;
            }
            return ImGuiMouseButton_Left;
        }

        /// <summary>
        /// The ImGui key the engine's ImGui layer forwards the key as (kit::shortcut's mapping); ImGuiKey_None for a
        /// key ImGui has none for.
        /// </summary>
        [[nodiscard]] ImGuiKey imgui_key(platform::key key) noexcept {
            return static_cast<ImGuiKey>(engine::imgui_key_of(key));
        }

        [[nodiscard]] f32 positive_scale(f32 value) noexcept {
            return std::isfinite(value) && value > 0.0f ? value : 1.0f;
        }
    }

    std::string_view to_string(mouse_button button) noexcept {
        switch (button) {
            case mouse_button::LEFT:
                return "left";
            case mouse_button::RIGHT:
                return "right";
            case mouse_button::MIDDLE:
                return "middle";
            default:
                return {};
        }
    }

    bool frame_is_open() noexcept {
        const ImGuiContext *current = ImGui::GetCurrentContext();
        if (current == nullptr) {
            return false;
        }
        const ImFontAtlas *atlas = current->IO.Fonts;
        return current->WithinFrameScope && atlas != nullptr && atlas->IsBuilt();
    }

    std::optional<math::vec2> mouse_position() noexcept {
        if (ImGui::GetCurrentContext() == nullptr || !ImGui::IsMousePosValid()) {
            return std::nullopt;
        }
        const ImVec2 position = ImGui::GetIO().MousePos;
        return math::vec2(position.x, position.y);
    }

    math::vec2 mouse_delta() noexcept {
        if (ImGui::GetCurrentContext() == nullptr) {
            return math::vec2(0.0f, 0.0f);
        }
        // ImGui keeps the delta at zero while the pointer is nowhere and in the frame it comes back.
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        return math::vec2(delta.x, delta.y);
    }

    f32 mouse_wheel() noexcept {
        if (ImGui::GetCurrentContext() == nullptr) {
            return 0.0f;
        }
        return ImGui::GetIO().MouseWheel;
    }

    bool mouse_down(mouse_button button) noexcept {
        return ImGui::GetCurrentContext() != nullptr && ImGui::IsMouseDown(imgui_button_of(button));
    }

    bool mouse_clicked(mouse_button button) noexcept {
        return ImGui::GetCurrentContext() != nullptr && ImGui::IsMouseClicked(imgui_button_of(button));
    }

    bool mouse_released(mouse_button button) noexcept {
        return ImGui::GetCurrentContext() != nullptr && ImGui::IsMouseReleased(imgui_button_of(button));
    }

    bool mouse_dragging(mouse_button button) noexcept {
        return ImGui::GetCurrentContext() != nullptr && ImGui::IsMouseDragging(imgui_button_of(button));
    }

    platform::key_modifier_flags modifiers_held() noexcept {
        using platform::key_modifier_flags;
        if (ImGui::GetCurrentContext() == nullptr) {
            return key_modifier_flags::NONE;
        }
        const ImGuiIO &io = ImGui::GetIO();
        key_modifier_flags held = key_modifier_flags::NONE;
        if (io.KeyCtrl) {
            held |= key_modifier_flags::CONTROL;
        }
        if (io.KeyShift) {
            held |= key_modifier_flags::SHIFT;
        }
        if (io.KeyAlt) {
            held |= key_modifier_flags::ALT;
        }
        if (io.KeySuper) {
            held |= key_modifier_flags::SUPER;
        }
        return held;
    }

    bool key_pressed(platform::key key, bool repeat) noexcept {
        const ImGuiKey imguiKey = imgui_key(key);
        if (ImGui::GetCurrentContext() == nullptr || imguiKey == ImGuiKey_None) {
            return false;
        }
        return ImGui::IsKeyPressed(imguiKey, repeat);
    }

    bool key_down(platform::key key) noexcept {
        const ImGuiKey code = imgui_key(key);
        return ImGui::GetCurrentContext() != nullptr && code != ImGuiKey_None && ImGui::IsKeyDown(code);
    }

    f32 frame_seconds() noexcept {
        return ImGui::GetCurrentContext() == nullptr ? 0.0f : ImGui::GetIO().DeltaTime;
    }

    void capture_input() {
        if (ImGui::GetCurrentContext() != nullptr) {
            ImGui::SetNextFrameWantCaptureMouse(true);
            ImGui::SetNextFrameWantCaptureKeyboard(true);
            // Window scrolling checks the owner at the next NewFrame, before the panels draw.
            const ImGuiID owner = ImHashStr("##scene_navigation");
            ImGui::SetKeyOwner(ImGuiKey_MouseWheelX, owner);
            ImGui::SetKeyOwner(ImGuiKey_MouseWheelY, owner);
        }
    }

    void finish_text_input() {
        auto *context = ImGui::GetCurrentContext();
        if (context != nullptr && context->ActiveId != 0 && context->ActiveId == context->InputTextState.ID) {
            ImGui::ClearActiveID();
        }
    }

    void claim_alt_drag() {
        if (auto *context = ImGui::GetCurrentContext()) {
            context->NavWindowingToggleLayer = false;
        }
    }

    void restore_pointer(math::vec2 position) {
        if (ImGui::GetCurrentContext() != nullptr) {
            ImGui::GetIO().AddMousePosEvent(position.x, position.y);
        }
    }

    bool key_chord_pressed(platform::key key, platform::key_modifier_flags modifiers) noexcept {
        using platform::key_modifier_flags;
        const ImGuiKey imguiKey = imgui_key(key);
        if (ImGui::GetCurrentContext() == nullptr || imguiKey == ImGuiKey_None) {
            return false;
        }
        ImGuiKeyChord chord = imguiKey;
        if (has_flag(modifiers, key_modifier_flags::CONTROL)) {
            chord |= ImGuiMod_Ctrl;
        }
        if (has_flag(modifiers, key_modifier_flags::SHIFT)) {
            chord |= ImGuiMod_Shift;
        }
        if (has_flag(modifiers, key_modifier_flags::ALT)) {
            chord |= ImGuiMod_Alt;
        }
        if (has_flag(modifiers, key_modifier_flags::SUPER)) {
            chord |= ImGuiMod_Super;
        }
        // The public overload takes no route and no repeat: exactly the chord, in the frame its key went down.
        return ImGui::IsKeyChordPressed(chord);
    }

    f32 mouse_drag_threshold() noexcept {
        return ImGui::GetCurrentContext() != nullptr ? ImGui::GetIO().MouseDragThreshold : 0.0f;
    }

    bool application_focus_lost() noexcept {
        return ImGui::GetCurrentContext() != nullptr && ImGui::GetIO().AppFocusLost;
    }

    bool text_input_active() noexcept {
        return ImGui::GetCurrentContext() != nullptr && ImGui::GetIO().WantTextInput;
    }

    bool window_focused() noexcept {
        // ImGui asserts on a window query outside Begin and End.
        if (ImGui::GetCurrentContext() == nullptr || ImGui::GetCurrentWindowRead() == nullptr) {
            return false;
        }
        return ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    }

    void focus_window() noexcept {
        if (ImGui::GetCurrentContext() != nullptr && ImGui::GetCurrentWindowRead() != nullptr) {
            ImGui::SetWindowFocus();
        }
    }

    bool window_hovered() noexcept {
        if (ImGui::GetCurrentContext() == nullptr || ImGui::GetCurrentWindowRead() == nullptr) {
            return false;
        }
        return ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
    }

    bool window_hovered_for_context_press() noexcept {
        if (ImGui::GetCurrentContext() == nullptr || ImGui::GetCurrentWindowRead() == nullptr || any_modal_open()) {
            return false;
        }
        return ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup);
    }

    bool window_takes_drop() noexcept {
        if (ImGui::GetCurrentContext() == nullptr || ImGui::GetCurrentWindowRead() == nullptr) {
            return false;
        }
        // The flag lifts only the block of an active item (a text field still being edited); a modal still clears
        // the hover, and any popup open at any level (a menu, a context menu) refuses the drop.
        const bool hovered = ImGui::IsWindowHovered(
          ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem
        );
        return hovered && !any_popup_open();
    }

    math::vec2 framebuffer_scale() noexcept {
        if (ImGui::GetCurrentContext() == nullptr) {
            return math::vec2(1.0f, 1.0f);
        }
        const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
        return math::vec2(positive_scale(scale.x), positive_scale(scale.y));
    }

    void leave_input_to_engine(bool mouse, bool keyboard) noexcept {
        if (ImGui::GetCurrentContext() == nullptr) {
            return;
        }
        if (mouse) {
            ImGui::SetNextFrameWantCaptureMouse(false);
        }
        if (keyboard) {
            ImGui::SetNextFrameWantCaptureKeyboard(false);
        }
    }
}
