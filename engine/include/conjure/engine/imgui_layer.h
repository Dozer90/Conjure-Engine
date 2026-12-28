#pragma once

#include "conjure/core/platform_detect.h"

// The Dear ImGui context owner (docs/design/06_engine_loop.md 2.8, R9): compiled only in editor builds
// (CONJURE_BUILD_EDITOR, never in Distribution); the header is empty otherwise so it still compiles alone.
// The layer creates the single ImGui context, feeds it the platform events, opens the frame in
// on_frame_begin (ImGui::NewFrame) and ends it in on_imgui_end (ImGui::Render +
// renderer::set_imgui_draw_data). renderer::imgui_renderer only draws; no module calls SetCurrentContext.

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR

#include "conjure/engine/engine_context.h"
#include "conjure/engine/layer.h"

#include "conjure/core/api.h"
#include "conjure/core/math/rect.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/platform/event.h"

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct ImGuiContext;

namespace conjure::engine {

    /// <summary>
    /// Counters of what the layer forwarded; read by the editor's diagnostics and the tests.
    /// </summary>
    struct imgui_layer_stats {
        u64 framesBegun = 0;
        u64 framesRendered = 0;
        u64 eventsForwarded = 0;
        u64 eventsConsumed = 0;

        [[nodiscard]] bool operator==(const imgui_layer_stats &) const = default;
    };

    class CONJURE_API imgui_layer final : public layer {
        private:
            enum class mouse_gesture : u8 {
                EDITOR,
                GAME,
                CANCELLED
            };

            ImGuiContext *mContext = nullptr;
            platform::window *mWindow = nullptr;        // clipboard, cursor and display size (never owned)
            imgui_layer_stats mStats = {};
            std::string mClipboard = {};
            std::vector<platform::event> mHeld = {};   // a held press and the ImGui events behind it, in order
            math::rect mGamePicture = {};
            u32 mGameWindow = 0;   // ImGui window id for one pump, zero without a playing picture
            u32 mButtonsDown = 0;
            mouse_gesture mGesture = mouse_gesture::EDITOR;
            bool mHadGameWindow = false;
            bool mFocused = false;
            bool mMovePassed = false;
            bool mSentGameLeave = false;
            f32 mPointerX = 0.0f;   // the last pointer position bound for ImGui (queued or held)
            f32 mPointerY = 0.0f;
            bool mHasPointer = false;
            bool mUnfocusedMove = false;   // only a new picture may adopt this position
            bool mPlacePointer = false;    // handover still awaits an unobscured picture
            bool mFrameOpen = false;
            bool mHidCursor = false;
            bool mPointerMoved = false;   // a pointer move ImGui has not yet applied, queued or held
            std::function<bool(const platform::key_event &)> mKeyClaim = {};

        public:
            imgui_layer();
            ~imgui_layer() override;

        public:
            /// <summary>
            /// Creates the context, builds the default font atlas, sizes the display from the window, wires
            /// the clipboard to the platform window and has the renderer's ImGui backend, when there is one,
            /// declare itself in the new context (renderer::imgui_renderer::attach_to_current_context).
            /// </summary>
            [[nodiscard]] core::result<void> on_attach(engine_context &context) override;

            /// <summary>
            /// Destroys the context.
            /// </summary>
            void on_detach(engine_context &context) override;

            /// <summary>
            /// Updates display size, framebuffer scale and delta time, then ImGui::NewFrame().
            /// </summary>
            void on_frame_begin(engine_context &context) override;

            /// <summary>
            /// ImGui::Render(), the editor cursor update and renderer::set_imgui_draw_data (when a renderer exists).
            /// </summary>
            void on_imgui_end(engine_context &context) override;

            /// <summary>
            /// During drawing, registers the current window's game picture in window coordinates for the
            /// next pump. A normal pointer can move and press there before ImGui recognises the hover.
            /// An editor window in front still takes the press even if ImGui just gave up capture.
            /// The host renews this every frame while playing. Losing the picture cancels an armed UI press.
            /// </summary>
            void set_game_mouse_area(const math::rect &picture) noexcept;

            /// <summary>
            /// Forwards keys, text, mouse, scroll and focus to the ImGui IO. Mouse events are consumed
            /// while ImGui wants the mouse, except as set_game_mouse_area describes. Key and text events
            /// are consumed while it wants the keyboard, as are presses named by set_key_claim.
            /// Key and mouse-button releases and window events
            /// are never consumed, so nothing pressed before ImGui took capture stays down in the
            /// engine's input state. A button press that arrives with a pointer
            /// jump ImGui has not applied yet (a pen, a touch screen or a remote desktop moves and presses in one
            /// message pump) is held back from ImGui, with every event behind it in order, until a frame opens
            /// with that jump applied: ImGui hovers the item under the pointer for one frame before the press,
            /// as items that allow overlap need. The engine's own input still gets every event at once.
            /// While the window's cursor mode is DISABLED and ImGui does not want the mouse, ImGui gets no move, press
            /// or scroll: the hidden pointer's position is no place on the screen, and stays for ImGui where the game
            /// took it.
            /// </summary>
            [[nodiscard]] bool on_event(engine_context &context, const platform::event &event) override;

            /// <summary>
            /// Names the key presses (repeats too) that stop at this layer even while ImGui leaves the keyboard to the
            /// engine: ImGui gets them, the engine's input does not. A host's shortcuts over a game that has the
            /// keyboard: the editor's Stop and Release mouse. Asked for each press; an empty function names none.
            /// </summary>
            void set_key_claim(std::function<bool(const platform::key_event &)> claim) {
                mKeyClaim = std::move(claim);
            }

            /// <summary>
            /// The context this layer owns (nullptr before on_attach / after on_detach).
            /// </summary>
            [[nodiscard]] ImGuiContext *context() const noexcept {
                return mContext;
            }

            /// <summary>
            /// True between on_frame_begin and on_imgui_end of the current frame.
            /// </summary>
            [[nodiscard]] bool is_frame_open() const noexcept {
                return mFrameOpen;
            }

            [[nodiscard]] const imgui_layer_stats &stats() const noexcept {
                return mStats;
            }

            /// <summary>
            /// The platform clipboard as ImGui reads it (the string stays valid until the next call).
            /// </summary>
            [[nodiscard]] const char *clipboard_text();

            /// <summary>
            /// Writes the platform clipboard (ImGui's copy path).
            /// </summary>
            void set_clipboard_text(std::string_view text);

        private:
            [[nodiscard]] bool game_takes_mouse(bool press) const noexcept;
    };

    /// <summary>
    /// ImGui's key (an ImGuiKey value) for a platform key: the one the layer forwards it as, which the widget kit's
    /// shortcuts bind too (docs/design/04b_editor_widget_kit.md 3.16.12). 0 (ImGuiKey_None) for key::UNKNOWN and the
    /// keys ImGui has none for (F25).
    /// </summary>
    [[nodiscard]] CONJURE_API i32 imgui_key_of(platform::key code) noexcept;
}

#endif
