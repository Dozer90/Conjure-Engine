#include "conjure/editor/kit/kit_context.h"

#include "editor/kit/edit_session.h"
#include "editor/kit/typography.h"

#include "conjure/editor/kit/popups.h"
#include "conjure/editor/log_category.h"

#include "conjure/core/assert.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>

// The kit context (docs/design/04b_editor_widget_kit.md 3.16.1, 3.16.7).

namespace conjure::editor::kit {

    namespace {
        kit_context *sCurrent = nullptr;

        // The keys that move ImGui's keyboard focus deliberately (its navigation moves and tabbing): the tooltip rule
        // shows the focused item's tooltip only after one of them took the focus there.
        constexpr std::array<ImGuiKey, 9> NAVIGATION_KEYS = {
            ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_Tab,
            ImGuiKey_Home, ImGuiKey_End, ImGuiKey_PageUp, ImGuiKey_PageDown,
        };

        // ImGui applies a navigation move in the NewFrame after the key went down, a Tab out of a field being typed in
        // as soon as an arrow's (test_popups.cpp measures both): a focus move up to this many kit frames after the key
        // is its move, one frame kept as a margin. A focus put on an item later than that (by code, as a window that
        // opens takes it) is not.
        constexpr u64 NAVIGATION_MOVE_FRAMES = 2;

        // The UI scale the global ImGui style is written at: none. Stock widgets (a legacy module panel's) draw with it
        // and with the editor's UI and code fonts, which the typography bakes at fonts.size without the UI scale; their
        // paddings must agree with their text. Kit widgets size themselves from the tokens, which take the UI scale.
        constexpr f32 GLOBAL_STYLE_UI_SCALE = 1.0f;

        /// <summary>
        /// A window's name as a log line shows it. A docked panel's window name starts with the dock chrome's spacer
        /// glyphs (private-use codepoints from CHROME_SPACER_FIRST, 3.16.8), which say nothing to a reader: such a name
        /// is shown from its "###" on, the window's identity.
        /// </summary>
        [[nodiscard]] std::string_view loggable_window_name(std::string_view name) noexcept {
            // CHROME_SPACER_FIRST (U+E000) up to CHROME_BLANK (U+E008) are 0xEE 0x80 0x80 to 0xEE 0x80 0x88 in UTF-8.
            static_assert(CHROME_SPACER_FIRST == 0xE000 && CHROME_BLANK < 0xE040, "the spacers' first two UTF-8 bytes");
            const bool spelt = name.size() >= 2 && static_cast<u8>(name[0]) == 0xEEu &&
              static_cast<u8>(name[1]) == 0x80u;
            const usize identity = name.find("###");
            if (!spelt || identity == std::string_view::npos) {
                return name;
            }
            return name.substr(identity);
        }

        // The canary's colour as ImGui packs it, alpha aside: a draw list holds it with alpha 254 at rest, less where
        // ImGui fades it (a disabled widget), never 255.
        constexpr ImU32 CANARY_RGB = IM_COL32(CANARY_COLOUR.r, CANARY_COLOUR.g, CANARY_COLOUR.b, 0);
        constexpr ImU32 RGB_MASK = IM_COL32(255, 255, 255, 0);

        [[nodiscard]] bool is_canary(ImU32 colour) noexcept {
            const u32 alpha = (colour >> IM_COL32_A_SHIFT) & 0xFFu;
            return (colour & RGB_MASK) == CANARY_RGB && alpha != 0 && alpha != 255;
        }

        [[nodiscard]] u32 count_canary(const ImDrawList *drawList) noexcept {
            if (drawList == nullptr) {
                return 0;
            }
            u32 count = 0;
            for (const ImDrawVert &vertex : drawList->VtxBuffer) {
                if (is_canary(vertex.col)) {
                    ++count;
                }
            }
            return count;
        }

        [[nodiscard]] const theme &midnight() {
            const theme *found = find_builtin_theme("Midnight");
            static const theme FALLBACK = theme{};
            return found != nullptr ? *found : FALLBACK;
        }
    }

    /// <summary>
    /// The typography's measurement as the text_metrics widgets take.
    /// </summary>
    class typography_metrics final : public text_metrics {
        private:
            const typography *mTypography = nullptr;

        public:
            explicit typography_metrics(const typography &type) noexcept :
                mTypography(&type) {}

            ~typography_metrics() override = default;

        public:
            [[nodiscard]] math::vec2 measure(type_role role, std::string_view text) const override {
                return mTypography->measure(role, text);
            }
    };

    /*===========================================================================*/
    /*===========================================================================*/
    // kit_context

    kit_context::kit_context() :
        mTokens(make_token_set(midnight(), 1.0f)),
        mTypography(std::make_unique<typography>()),
        mIcons(std::make_unique<icon_registry>()),
        mEdits(std::make_unique<edit_session>()),
        mCanary(CONJURE_DEBUG != 0) {
        mTypographyMetrics = std::make_unique<typography_metrics>(*mTypography);
        (void) mIcons->register_builtins();
    }

    kit_context::~kit_context() {
        if (sCurrent == this) {
            sCurrent = nullptr;
        }
    }

    void kit_context::apply_theme(const theme &value, f32 uiScale) {
        const token_set tokens = make_token_set(value, uiScale);
        if (tokens.scale != mTokens.scale) {
            mIcons->drop_meshes();
        }
        mTokens = tokens;
        mTheme = value;
        mUiScale = uiScale;
        if (ImGui::GetCurrentContext() != nullptr) {
            apply_stock_style(value, GLOBAL_STYLE_UI_SCALE, mStockStyle, ImGui::GetStyle());
        }
    }

    typography &kit_context::type() noexcept {
        return *mTypography;
    }

    const typography &kit_context::type() const noexcept {
        return *mTypography;
    }

    icon_registry &kit_context::icons() noexcept {
        return *mIcons;
    }

    const icon_registry &kit_context::icons() const noexcept {
        return *mIcons;
    }

    edit_session &kit_context::edits() noexcept {
        return *mEdits;
    }

    const text_metrics &kit_context::metrics() const noexcept {
        if (mMetricsOverride != nullptr) {
            return *mMetricsOverride;
        }
        return *mTypographyMetrics;
    }

    void kit_context::begin_frame() {
        // A container or preview left open would place or colour the next frame's widgets: they are scopes, so a
        // frame that ends normally has closed them all.
        CONJURE_ASSERT(mHost == nullptr && mSplitterDepth == 0, "a kit container is still open at begin_frame");
        CONJURE_ASSERT(mPreviewLook == item_state_flags::NONE, "a state_preview_scope is still open at begin_frame");
        ++mFrame;
        mRecord.begin_frame(mFrame);
        note_tooltip_input();
    }

    void kit_context::refuse_drag(std::string_view reason) {
        mDragRefusal.assign(reason);
        mDragRefusalFrame = mFrame;
    }

    std::string_view kit_context::drag_refusal() const noexcept {
        return mFrame - mDragRefusalFrame <= 1 ? std::string_view(mDragRefusal) : std::string_view();
    }

    bool kit_context::tooltip_allowed(u32 item, bool keyboard) const {
        if (ImGui::GetCurrentContext() == nullptr) {
            return false;
        }
        if (keyboard) {
            const bool waited = ImGui::GetTime() - mKeyboardTooltipSince >= KEYBOARD_TOOLTIP_DELAY;
            return item != 0 && item == mKeyboardTooltipId && waited;
        }
        return !mPointerTooltipsHeld;
    }

    void kit_context::note_tooltip_input() {
        const ImGuiContext *context = ImGui::GetCurrentContext();
        if (context == nullptr) {
            return;
        }
        const ImGuiIO &io = context->IO;
        // A popup or menu that closed since the last frame (one of ImGui's open popups is gone): the item the pointer
        // rests on and the item the keyboard's focus went back to were not chosen to be explained.
        const bool closed = context->OpenPopupStack.Size < mPopupsSeen;
        mPopupsSeen = context->OpenPopupStack.Size;
        if (closed) {
            mPointerTooltipsHeld = true;
            mPointerHeldX = io.MousePos.x;
            mPointerHeldY = io.MousePos.y;
            mKeyboardTooltipsHeld = true;
            mKeyboardTooltipId = 0;
        }
        // A press asks for no explanation either (the real window: a held checkbox showed its tooltip after ImGui's
        // delay): while a button is down the pointer shows no tooltip, and where the press leaves it resting none
        // until it moves. The held place follows the pointer while a button is down, so a drag never releases it.
        if (ImGui::IsAnyMouseDown()) {
            mPointerTooltipsHeld = true;
            mPointerHeldX = io.MousePos.x;
            mPointerHeldY = io.MousePos.y;
        }
        if (mPointerTooltipsHeld && (io.MousePos.x != mPointerHeldX || io.MousePos.y != mPointerHeldY)) {
            mPointerTooltipsHeld = false;
        }
        bool navigated = false;
        for (const ImGuiKey key : NAVIGATION_KEYS) {
            navigated = navigated || ImGui::IsKeyPressed(key, true);
        }
        if (navigated) {
            mNavKeyFrame = mFrame;
            mKeyboardTooltipsHeld = false;
        }
        if (context->NavId == mNavIdSeen) {
            return;
        }
        mNavIdSeen = context->NavId;
        const bool keyMoved = mNavKeyFrame != 0 && mFrame - mNavKeyFrame <= NAVIGATION_MOVE_FRAMES;
        mKeyboardTooltipId = keyMoved && !mKeyboardTooltipsHeld ? context->NavId : 0;
        mKeyboardTooltipSince = ImGui::GetTime();
    }

    ImDrawListSplitter &kit_context::acquire_splitter() {
        if (mSplitterDepth == mSplitters.size()) {
            mSplitters.push_back(std::make_unique<ImDrawListSplitter>());
        }
        ImDrawListSplitter &splitter = *mSplitters[mSplitterDepth];
        ++mSplitterDepth;
        return splitter;
    }

    void kit_context::release_splitter() noexcept {
        CONJURE_ASSERT(mSplitterDepth > 0, "release_splitter without acquire_splitter");
        if (mSplitterDepth > 0) {
            --mSplitterDepth;
        }
    }

    canary_report kit_context::end_frame() {
        canary_report report = {};
        const ImGuiContext *context = ImGui::GetCurrentContext();
        if (!mCanary || context == nullptr) {
            return report;
        }
        const auto note = [&](u32 id, std::string_view name, u32 count) {
            if (count == 0) {
                return;
            }
            report.vertices += count;
            ++report.windows;
            if (std::find(mWarnedWindows.begin(), mWarnedWindows.end(), id) != mWarnedWindows.end()) {
                return;
            }
            mWarnedWindows.push_back(id);
            ++report.newWarnings;
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "the window '{}' draws {} vertices in stock ImGui widget colours (the kit's canary): a stock widget "
              "is used where a kit widget belongs",
              name,
              count
            );
        };
        // Only what this frame drew: a draw list is emptied when its window is begun or its list first used in a frame,
        // so a window not begun this frame (Active is false until the next NewFrame) and a foreground or background
        // list not used this frame still hold an earlier frame's vertices.
        for (const ImGuiWindow *window : context->Windows) {
            if (window->Active) {
                note(window->ID, loggable_window_name(window->Name), count_canary(window->DrawList));
            }
        }
        // The foreground and background lists have no window; they are reported under ids of their own.
        for (const ImGuiViewportP *viewport : context->Viewports) {
            if (viewport->BgFgDrawListsLastFrame[1] == context->FrameCount) {
                note(viewport->ID ^ 0x46u, "##Foreground", count_canary(viewport->BgFgDrawLists[1]));
            }
            if (viewport->BgFgDrawListsLastFrame[0] == context->FrameCount) {
                note(viewport->ID ^ 0x42u, "##Background", count_canary(viewport->BgFgDrawLists[0]));
            }
        }
        return report;
    }

    void kit_context::set_stock_style(stock_style style) {
        mStockStyle = style;
        if (mTheme.has_value() && ImGui::GetCurrentContext() != nullptr) {
            apply_stock_style(*mTheme, GLOBAL_STYLE_UI_SCALE, mStockStyle, ImGui::GetStyle());
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The current context

    kit_context *current() noexcept {
        return sCurrent;
    }

    void set_current(kit_context *context) noexcept {
        sCurrent = context;
    }

    current_kit_scope::current_kit_scope(kit_context &context) noexcept :
        mPrevious(sCurrent) {
        sCurrent = &context;
    }

    current_kit_scope::~current_kit_scope() {
        sCurrent = mPrevious;
    }

    stock_canary_scope::stock_canary_scope() {
        const kit_context *kit = current();
        if (kit == nullptr || !kit->canary_enabled() || ImGui::GetCurrentContext() == nullptr) {
            return;
        }
        const ImVec4 canary(
          static_cast<f32>(CANARY_COLOUR.r) / 255.0f,
          static_cast<f32>(CANARY_COLOUR.g) / 255.0f,
          static_cast<f32>(CANARY_COLOUR.b) / 255.0f,
          static_cast<f32>(CANARY_COLOUR.a) / 255.0f
        );
        for (const stock_colour &entry : stock_colours()) {
            if (entry.group == stock_group::STOCK_WIDGET) {
                ImGui::PushStyleColor(entry.index, canary);
                ++mPushed;
            }
        }
    }

    stock_canary_scope::~stock_canary_scope() {
        if (mPushed > 0) {
            ImGui::PopStyleColor(static_cast<int>(mPushed));
        }
    }
}
