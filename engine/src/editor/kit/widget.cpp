#include "conjure/editor/kit/widget.h"

#include "conjure/editor/kit/kit_context.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/item_probe.h"
#include "editor/kit/widget_look.h"

#include "conjure/core/assert.h"
#include "conjure/engine/imgui_layer.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <string>
#include <string_view>

// The widget authoring API (docs/design/04b_editor_widget_kit.md 3.16.1, 3.16.4).

namespace conjure::editor::kit {

    namespace {
        [[nodiscard]] ImGuiWindow *require_window() {
            CONJURE_ASSERT(ImGui::GetCurrentContext() != nullptr, "kit widgets are submitted inside an ImGui frame");
            // GetCurrentWindowRead: GetCurrentWindow marks the window written, and IsItemHovered() then says no for the
            // title bar or tab Begin() submitted (phase 0 memo, tabs correction 6). Reading the window and its draw
            // list never marks it. A widget_scope still marks it through ImGui's SetCursorScreenPos and
            // ButtonBehavior, which is harmless: by then its ItemAdd has made the widget the last item.
            ImGuiWindow *window = ImGui::GetCurrentWindowRead();
            CONJURE_ASSERT(window != nullptr, "kit widgets are submitted inside an ImGui window");
            return window;
        }

        [[nodiscard]] ImGuiButtonFlags button_flags(const widget_options &options) noexcept {
            ImGuiButtonFlags flags = ImGuiButtonFlags_None;
            if (options.pressOnClick) {
                flags |= ImGuiButtonFlags_PressedOnClick;
            }
            // No button is ImGui's default, the left one, so a widget always answers to at least one.
            if (has_flag(options.buttons, mouse_button_flags::LEFT)) {
                flags |= ImGuiButtonFlags_MouseButtonLeft;
            }
            if (has_flag(options.buttons, mouse_button_flags::RIGHT)) {
                flags |= ImGuiButtonFlags_MouseButtonRight;
            }
            if (has_flag(options.buttons, mouse_button_flags::MIDDLE)) {
                flags |= ImGuiButtonFlags_MouseButtonMiddle;
            }
            return flags;
        }

        // Pushed around the item's registration, so ItemAdd stores them in the item's data, where ButtonBehavior and
        // the passive hover test (ItemHoverable) both read them.
        [[nodiscard]] ImGuiItemFlags item_flags(const widget_options &options) noexcept {
            ImGuiItemFlags flags = ImGuiItemFlags_None;
            if (!options.focusable) {
                flags |= ImGuiItemFlags_NoNav;
            }
            if (options.allowOverlap) {
                flags |= ImGuiItemFlags_AllowOverlap;
            }
            if (options.repeat) {
                flags |= ImGuiItemFlags_ButtonRepeat;
            }
            if (options.typed) {
                flags |= ImGuiItemFlags_Inputable;
            }
            return flags;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Ids and layout

    u32 widget_id(std::string_view key) {
        (void) require_window();
        // ImGui reads an empty (begin, end) range as a zero-terminated string, which would hash whatever follows the
        // view (or read through a null pointer); an empty key is the id a widget_scope gives it, none.
        if (key.empty()) {
            return 0;
        }
        return ImGui::GetID(key.data(), key.data() + key.size());
    }

    u64 drag_of_frame() noexcept {
        kit_context *kit = current();
        return kit != nullptr && ImGui::GetCurrentContext() != nullptr ? kit->edits().drag_of_frame() : 0;
    }

    void report_drag(bool starts) noexcept {
        kit_context *kit = current();
        if (kit != nullptr && ImGui::GetCurrentContext() != nullptr) {
            kit->edits().report_drag(starts);
        }
    }

    u32 field_id(std::string_view key) {
        return widget_id(detail::hidden_label(key).view());
    }

    math::vec2 layout_cursor() {
        (void) require_window();
        const ImVec2 cursor = ImGui::GetCursorScreenPos();
        return math::vec2(cursor.x, cursor.y);
    }

    f32 available_width() {
        (void) require_window();
        return ImGui::GetContentRegionAvail().x;
    }

    math::vec2 available_size() {
        (void) require_window();
        const ImVec2 available = ImGui::GetContentRegionAvail();
        return math::vec2(available.x, available.y);
    }

    layout_state save_layout_state() {
        const ImGuiWindowTempData &layout = require_window()->DC;
        layout_state state = {};
        state.cursor = math::vec2(layout.CursorPos.x, layout.CursorPos.y);
        state.previousLine = math::vec2(layout.CursorPosPrevLine.x, layout.CursorPosPrevLine.y);
        state.previousLineSize = math::vec2(layout.PrevLineSize.x, layout.PrevLineSize.y);
        state.currentLineSize = math::vec2(layout.CurrLineSize.x, layout.CurrLineSize.y);
        state.previousBaseline = layout.PrevLineTextBaseOffset;
        state.currentBaseline = layout.CurrLineTextBaseOffset;
        state.sameLine = layout.IsSameLine;
        state.setPosition = layout.IsSetPos;
        return state;
    }

    void restore_layout_state(const layout_state &state) {
        // The fields themselves, not SetCursorScreenPos: that marks the position as set by hand, and ImGui then
        // asserts at End() when it lies past the content an item validated (ItemSpacing below the last item).
        ImGuiWindowTempData &layout = require_window()->DC;
        layout.CursorPos = ImVec2(state.cursor.x, state.cursor.y);
        layout.CursorPosPrevLine = ImVec2(state.previousLine.x, state.previousLine.y);
        layout.PrevLineSize = ImVec2(state.previousLineSize.x, state.previousLineSize.y);
        layout.CurrLineSize = ImVec2(state.currentLineSize.x, state.currentLineSize.y);
        layout.PrevLineTextBaseOffset = state.previousBaseline;
        layout.CurrLineTextBaseOffset = state.currentBaseline;
        layout.IsSameLine = state.sameLine;
        layout.IsSetPos = state.setPosition;
    }

    layout_guard::layout_guard() :
        mState(save_layout_state()) {}

    layout_guard::~layout_guard() {
        restore_layout_state(mState);
    }

    kit_context &require_kit() {
        kit_context *kit = current();
        CONJURE_ASSERT(kit != nullptr, "kit widgets need a current kit_context (set_current, current_kit_scope)");
        return *kit;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // widget_scope

    widget_scope::widget_scope(std::string_view key, const math::vec2 &size, const widget_options &options) {
        (void) require_window();
        const math::vec2 extent(std::max(0.0f, size.x), std::max(0.0f, size.y));
        if (layout_host *host = require_kit().host(); host != nullptr) {
            const rect placed = host->place(extent);
            ImGui::SetCursorScreenPos(ImVec2(placed.min.x, placed.min.y));
            open(key, placed, options);
            return;
        }
        const ImVec2 cursor = ImGui::GetCursorScreenPos();
        open(key, rect::at(math::vec2(cursor.x, cursor.y), extent), options);
    }

    widget_scope::widget_scope(std::string_view key, const rect &bounds, const widget_options &options) {
        (void) require_window();
        ImGui::SetCursorScreenPos(ImVec2(bounds.min.x, bounds.min.y));
        open(key, bounds, options);
    }

    widget_scope::~widget_scope() {
        if (mRecordItem == NO_RECORD_ITEM) {
            return;
        }
        record_item item = {};
        item.kind = mKind;
        item.id = mId;
        item.bounds = mBounds;
        item.state = mState;
        item.fill = mFill;
        item.line = mLine;
        item.text = mText;
        item.role = mRole;
        mKit->record().update(mRecordItem, item);
    }

    void widget_scope::open(std::string_view key, const rect &bounds, const widget_options &options) {
        mKit = &require_kit();
        mBounds = bounds;
        mKind = options.kind;
        CONJURE_ASSERT(!options.interactive || !key.empty(), "an interactive kit widget needs a key");

        ImGuiContext &context = *ImGui::GetCurrentContext();
        const ImRect box(ImVec2(bounds.min.x, bounds.min.y), ImVec2(bounds.max.x, bounds.max.y));
        mId = widget_id(key);
        const bool disabled = (context.CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;

        // The kit's own submission: the stock-item counter does not count it.
        detail::enter_kit_submission();
        ImGui::ItemSize(box.GetSize());
        const ImGuiItemFlags flags = item_flags(options);
        if (flags != ImGuiItemFlags_None) {
            ImGui::PushItemFlag(flags, true);
        }
        const bool visible = ImGui::ItemAdd(box, mId);
        if (visible) {
            mState |= item_state_flags::VISIBLE;
        }
        if (visible && options.interactive && mId != 0) {
            mState |= item_state_flags::INTERACTIVE;
            if (disabled) {
                // A disabled widget never acts. ButtonBehavior presses on a navigation activation (Space, Enter,
                // ActivateItemByID) whatever the disabled flag, so it is not run. The hover test alone still claims
                // ImGui's hovered id, as any disabled ImGui item does (nothing under it takes the hover), and reports
                // no hover. An item that was held when it became disabled lets go.
                (void) ImGui::ItemHoverable(box, mId, context.LastItemData.ItemFlags);
                if (context.ActiveId == mId) {
                    ImGui::ClearActiveID();
                }
            } else {
                bool hovered = false;
                bool held = false;
                const bool pressed = ImGui::ButtonBehavior(box, mId, &hovered, &held, button_flags(options));
                if (hovered) {
                    mState |= item_state_flags::HOVERED;
                }
                if (held) {
                    mState |= item_state_flags::HELD;
                }
                if (pressed) {
                    mState |= item_state_flags::PRESSED;
                }
            }
        } else if (visible && !options.interactive && options.hoverable) {
            if (ImGui::ItemHoverable(box, mId, context.LastItemData.ItemFlags)) {
                mState |= item_state_flags::HOVERED;
            }
        }
        if (flags != ImGuiItemFlags_None) {
            ImGui::PopItemFlag();
        }
        detail::leave_kit_submission();

        if (mId != 0 && context.NavId == mId && context.NavCursorVisible) {
            mState |= item_state_flags::FOCUSED;
        }
        if (disabled) {
            mState |= item_state_flags::DISABLED;
        }
        // A previewed state shows only on a widget that is drawn, and never on a disabled one, which has no hover.
        mLook = mState;
        if (visible && (mState & item_state_flags::DISABLED) == item_state_flags::NONE) {
            mLook |= mKit->preview_look() & PREVIEWABLE_STATES;
        }

        record_item item = {};
        item.kind = mKind;
        item.id = mId;
        item.bounds = mBounds;
        item.state = mState;
        mRecordItem = mKit->record().add(item, key);
    }

    painter widget_scope::paint() const {
        return painter(*require_window()->DrawList, *mKit, mRecordItem);
    }

    void widget_scope::describe(colour_token fill, colour_token line, colour_token text, type_role role) noexcept {
        mFill = fill;
        mLine = line;
        mText = text;
        mRole = role;
    }

    const token_set &widget_scope::tokens() const noexcept {
        return mKit->tokens();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Layout hosts and previews

    layout_host::layout_host() = default;

    layout_host::~layout_host() = default;

    state_preview_scope::state_preview_scope(item_state_flags look) {
        kit_context &kit = require_kit();
        mPrevious = kit.preview_look();
        kit.set_preview_look(mPrevious | (look & PREVIEWABLE_STATES));
    }

    state_preview_scope::~state_preview_scope() {
        if (kit_context *kit = current(); kit != nullptr) {
            kit->set_preview_look(mPrevious);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Scopes

    id_scope::id_scope(std::string_view key) {
        const ImGuiWindow *window = require_window();
        CONJURE_ASSERT(!key.empty(), "an id_scope needs a key");
        if (key.empty()) {
            // Not ImGui's (begin, end) hashing, which reads an empty range as a zero-terminated string. ImGui's own
            // empty label hashes to the current seed, so that is what an empty key pushes.
            ImGui::PushOverrideID(window->IDStack.back());
            return;
        }
        ImGui::PushID(key.data(), key.data() + key.size());
    }

    id_scope::id_scope(u64 index) {
        const ImGuiWindow *window = require_window();
        // The index's eight bytes hash as data, not as a label: a label's hash restarts after "###", so indices with
        // three 0x23 bytes in a row would share an id.
        ImGui::PushOverrideID(ImHashData(&index, sizeof(index), window->IDStack.back()));
    }

    id_scope::~id_scope() {
        ImGui::PopID();
    }

    disabled_scope::disabled_scope(bool disabled) :
        mDisabled(disabled) {
        if (!mDisabled) {
            return;
        }
        // DisabledAlpha 1: ImGui does not dim; the kit's widgets draw their disabled look themselves (3.16.2).
        ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, 1.0f);
        ImGui::BeginDisabled(true);
    }

    disabled_scope::~disabled_scope() {
        if (!mDisabled) {
            return;
        }
        ImGui::EndDisabled();
        ImGui::PopStyleVar();
    }

    bool is_disabled() {
        const ImGuiContext *context = ImGui::GetCurrentContext();
        return context != nullptr && (context->CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The clipboard and the window's state

    void set_clipboard_text(std::string_view text) {
        if (ImGui::GetCurrentContext() == nullptr) {
            return;
        }
        // ImGui takes a zero-terminated text.
        const std::string terminated(text);
        ImGui::SetClipboardText(terminated.c_str());
    }

    std::string clipboard_text() {
        if (ImGui::GetCurrentContext() == nullptr) {
            return {};
        }
        const char *text = ImGui::GetClipboardText();
        return text != nullptr ? std::string(text) : std::string();
    }

    f32 stored_f32(std::string_view key, f32 fallback) {
        const u32 id = widget_id(key);
        if (id == 0) {
            return fallback;
        }
        return require_window()->StateStorage.GetFloat(id, fallback);
    }

    void store_f32(std::string_view key, f32 value) {
        const u32 id = widget_id(key);
        if (id == 0) {
            return;
        }
        require_window()->StateStorage.SetFloat(id, value);
    }

    bool stored_bool(std::string_view key, bool fallback) {
        const u32 id = widget_id(key);
        if (id == 0) {
            return fallback;
        }
        return require_window()->StateStorage.GetBool(id, fallback);
    }

    void store_bool(std::string_view key, bool value) {
        const u32 id = widget_id(key);
        if (id == 0) {
            return;
        }
        require_window()->StateStorage.SetBool(id, value);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Keyboard shortcuts

    std::string_view to_string(shortcut_route route) noexcept {
        switch (route) {
            case shortcut_route::FOCUSED:
                return "focused";
            case shortcut_route::GLOBAL:
                return "global";
            default:
                return {};
        }
    }

    bool shortcut(platform::key key, platform::key_modifier_flags modifiers, shortcut_route route) {
        // The key ImGui receives for it from the engine's ImGui layer, so a shortcut names the key the user pressed.
        const ImGuiKey imguiKey = static_cast<ImGuiKey>(engine::imgui_key_of(key));
        if (ImGui::GetCurrentContext() == nullptr || imguiKey == ImGuiKey_None) {
            return false;
        }
        using platform::key_modifier_flags;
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
        const ImGuiInputFlags flags = route == shortcut_route::GLOBAL ? ImGuiInputFlags_RouteGlobal :
          ImGuiInputFlags_RouteFocused;
        return ImGui::Shortcut(chord, flags);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Pointer shapes

    void detail::pointer_cursor(const widget_scope &scope, bool clickable) {
        // AllowWhenDisabled: a disabled widget's hover test claims the hover without reporting it (widget_scope::open),
        // and its forbidden sign says why a click does nothing. IsItemHovered says no under another window and while
        // another item holds the mouse.
        constexpr ImGuiHoveredFlags FLAGS = ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_NoNavOverride;
        if (!scope.visible() || ImGui::GetMouseCursor() != ImGuiMouseCursor_Arrow || !ImGui::IsItemHovered(FLAGS)) {
            return;
        }
        if (scope.disabled()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_NotAllowed);
        } else if (clickable) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Lists that light one row

    detail::row_reach detail::reach_row(const widget_scope &row, bool first, bool wasPointed) {
        ImGuiContext &context = *ImGui::GetCurrentContext();
        if (first) {
            // ImGui takes it only in the frame the window appears in.
            ImGui::SetItemDefaultFocus();
        }
        row_reach reach = {};
        // ImGui calls the keyboard's row hovered while keys move the focus, and lets the pointer hover nothing until
        // it moves again.
        reach.pointed = row.hovered() && !context.NavHighlightItemUnderNav;
        const bool here = row.id() != 0 && context.NavId == row.id();
        // Home, End and the page keys take the row they go to even where the keyboard already is: they are no step.
        const bool steps = context.NavMoveSubmitted && context.NavMoveDir != ImGuiDir_None &&
          (context.NavMoveFlags & ImGuiNavMoveFlags_AllowCurrentNavId) == 0;
        if (reach.pointed && !(here && context.NavCursorVisible)) {
            ImGui::SetFocusID(row.id(), ImGui::GetCurrentWindow());
            // SetFocusID leaves both as the last press had them, a key's or the pointer's.
            context.NavCursorVisible = true;
            context.NavHighlightItemUnderNav = false;
        } else if (here && wasPointed && !reach.pointed && !context.NavHighlightItemUnderNav) {
            context.NavCursorVisible = false;
        } else if (here && steps && !context.NavCursorVisible) {
            ImGui::NavMoveRequestCancel();
            context.NavCursorVisible = true;
            context.NavHighlightItemUnderNav = true;
        }
        reach.focused = row.id() != 0 && context.NavId == row.id() && context.NavCursorVisible;
        return reach;
    }

    void detail::hide_keyboard_focus() {
        ImGui::GetCurrentContext()->NavCursorVisible = false;
    }

    bool detail::has_keyboard_focus(u32 id) noexcept {
        const ImGuiContext *context = ImGui::GetCurrentContext();
        return context != nullptr && id != 0 && context->NavId == id && context->NavCursorVisible;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Drags

    bool detail::drag_past_threshold() {
        const ImGuiIO &io = ImGui::GetIO();
        if (!ImGui::IsMousePosValid()) {
            return false;
        }
        // Across only: a press that slips up or down on a divider is still a click, and stores no width.
        const f32 threshold = io.MouseDragThreshold * DRAG_THRESHOLD_FACTOR;
        const f32 across = std::abs(io.MousePos.x - io.MouseClickedPos[ImGuiMouseButton_Left].x);
        return io.MouseDragMaxDistanceAbs[ImGuiMouseButton_Left].x >= threshold || across >= threshold;
    }

    void detail::seed_width(const kept_width &kept) {
        const width_store &store = require_kit().widths();
        ImGuiStorage &state = *ImGui::GetStateStorage();
        const ImGuiID seeded = ImHashStr("#width_seeded", 0, kept.width);
        if (!store.find || kept.scope.empty() || kept.name.empty() || state.GetBool(seeded)) {
            return;
        }
        state.SetBool(seeded, true);
        if (const std::optional<f32> width = store.find(std::format("{}{}{}", kept.scope, kept.separator, kept.name))) {
            state.SetFloat(kept.width, *width);
        }
    }

    void detail::track_width(const kept_width &kept, bool reset, bool pressed, bool held, bool moved) {
        ImGuiStorage &state = *ImGui::GetStateStorage();
        const ImGuiID holding = ImHashStr("#width_held", 0, kept.width);
        if (reset) {
            keep_width(kept, std::nullopt);
        } else if (pressed) {
            state.SetBool(holding, true);
        } else if (!held && state.GetBool(holding)) {
            state.SetBool(holding, false);
            if (moved) {
                keep_width(kept, state.GetFloat(kept.width));
            }
        }
    }

    void detail::keep_width(const kept_width &kept, std::optional<f32> width) {
        const width_store &store = require_kit().widths();
        if (store.remember && !kept.scope.empty() && !kept.name.empty()) {
            store.remember(std::format("{}{}{}", kept.scope, kept.separator, kept.name), width);
        }
    }

    void detail::share_hover(const widget_scope &scope) {
        // ImGui gives the hover to the first item under the pointer and keeps it from later ones that do not overlap
        // it; with the id given back, the row submitted next takes it (its press does not: a left press makes the
        // strip active in that frame, which keeps the hover from every other item).
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        if (scope.id() != 0 && !scope.held() && context.HoveredId == scope.id()) {
            ImGui::SetHoveredID(0);
        }
    }
}
