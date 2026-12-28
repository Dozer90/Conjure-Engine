#include "conjure/engine/imgui_layer.h"

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR

#include "conjure/engine/application.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/log_category.h"
#include "conjure/engine/ui_event_router.h"

#include "conjure/core/log.h"
#include "conjure/platform/input.h"
#include "conjure/platform/key.h"
#include "conjure/platform/mouse_button.h"
#include "conjure/platform/window.h"
#include "conjure/ui/ui_runtime.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/imgui_renderer.h"
    #include "conjure/renderer/renderer.h"
#endif

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>

using namespace conjure;
using namespace conjure::engine;

namespace {

    [[nodiscard]] ImGuiKey to_imgui_key(platform::key code) noexcept {
        using platform::key;
        const u32 value = static_cast<u32>(code);
        if (value >= static_cast<u32>(key::A) && value <= static_cast<u32>(key::Z)) {
            return static_cast<ImGuiKey>(ImGuiKey_A + (value - static_cast<u32>(key::A)));
        }
        if (value >= static_cast<u32>(key::NUM_0) && value <= static_cast<u32>(key::NUM_9)) {
            return static_cast<ImGuiKey>(ImGuiKey_0 + (value - static_cast<u32>(key::NUM_0)));
        }
        if (value >= static_cast<u32>(key::F1) && value <= static_cast<u32>(key::F24)) {
            return static_cast<ImGuiKey>(ImGuiKey_F1 + (value - static_cast<u32>(key::F1)));
        }
        if (value >= static_cast<u32>(key::KP_0) && value <= static_cast<u32>(key::KP_9)) {
            return static_cast<ImGuiKey>(ImGuiKey_Keypad0 + (value - static_cast<u32>(key::KP_0)));
        }
        switch (code) {
            case key::SPACE:
                return ImGuiKey_Space;
            case key::APOSTROPHE:
                return ImGuiKey_Apostrophe;
            case key::COMMA:
                return ImGuiKey_Comma;
            case key::MINUS:
                return ImGuiKey_Minus;
            case key::PERIOD:
                return ImGuiKey_Period;
            case key::SLASH:
                return ImGuiKey_Slash;
            case key::SEMICOLON:
                return ImGuiKey_Semicolon;
            case key::EQUAL:
                return ImGuiKey_Equal;
            case key::LEFT_BRACKET:
                return ImGuiKey_LeftBracket;
            case key::BACKSLASH:
                return ImGuiKey_Backslash;
            case key::RIGHT_BRACKET:
                return ImGuiKey_RightBracket;
            case key::GRAVE_ACCENT:
                return ImGuiKey_GraveAccent;
            case key::ESCAPE:
                return ImGuiKey_Escape;
            case key::ENTER:
                return ImGuiKey_Enter;
            case key::TAB:
                return ImGuiKey_Tab;
            case key::BACKSPACE:
                return ImGuiKey_Backspace;
            case key::INSERT:
                return ImGuiKey_Insert;
            case key::DEL:
                return ImGuiKey_Delete;
            case key::RIGHT:
                return ImGuiKey_RightArrow;
            case key::LEFT:
                return ImGuiKey_LeftArrow;
            case key::DOWN:
                return ImGuiKey_DownArrow;
            case key::UP:
                return ImGuiKey_UpArrow;
            case key::PAGE_UP:
                return ImGuiKey_PageUp;
            case key::PAGE_DOWN:
                return ImGuiKey_PageDown;
            case key::HOME:
                return ImGuiKey_Home;
            case key::END:
                return ImGuiKey_End;
            case key::CAPS_LOCK:
                return ImGuiKey_CapsLock;
            case key::SCROLL_LOCK:
                return ImGuiKey_ScrollLock;
            case key::NUM_LOCK:
                return ImGuiKey_NumLock;
            case key::PRINT_SCREEN:
                return ImGuiKey_PrintScreen;
            case key::PAUSE:
                return ImGuiKey_Pause;
            case key::KP_DECIMAL:
                return ImGuiKey_KeypadDecimal;
            case key::KP_DIVIDE:
                return ImGuiKey_KeypadDivide;
            case key::KP_MULTIPLY:
                return ImGuiKey_KeypadMultiply;
            case key::KP_SUBTRACT:
                return ImGuiKey_KeypadSubtract;
            case key::KP_ADD:
                return ImGuiKey_KeypadAdd;
            case key::KP_ENTER:
                return ImGuiKey_KeypadEnter;
            case key::KP_EQUAL:
                return ImGuiKey_KeypadEqual;
            case key::LEFT_SHIFT:
                return ImGuiKey_LeftShift;
            case key::LEFT_CONTROL:
                return ImGuiKey_LeftCtrl;
            case key::LEFT_ALT:
                return ImGuiKey_LeftAlt;
            case key::LEFT_SUPER:
                return ImGuiKey_LeftSuper;
            case key::RIGHT_SHIFT:
                return ImGuiKey_RightShift;
            case key::RIGHT_CONTROL:
                return ImGuiKey_RightCtrl;
            case key::RIGHT_ALT:
                return ImGuiKey_RightAlt;
            case key::RIGHT_SUPER:
                return ImGuiKey_RightSuper;
            case key::MENU:
                return ImGuiKey_Menu;
            default:
                break;
        }
        return ImGuiKey_None;
    }

    [[nodiscard]] int to_imgui_mouse_button(platform::mouse_button button) noexcept {
        const int index = static_cast<int>(button);
        return index < ImGuiMouseButton_COUNT ? index : -1;
    }

    // Queue each snapshot before its key or button. A remapped key's release on X11 or Wayland can still carry
    // the old modifier, and a click may be the first event to report that it is up (#375).
    void feed_imgui_modifiers(ImGuiIO &io, platform::key_modifier_flags modifiers) {
        io.AddKeyEvent(ImGuiMod_Ctrl, has_flag(modifiers, platform::key_modifier_flags::CONTROL));
        io.AddKeyEvent(ImGuiMod_Shift, has_flag(modifiers, platform::key_modifier_flags::SHIFT));
        io.AddKeyEvent(ImGuiMod_Alt, has_flag(modifiers, platform::key_modifier_flags::ALT));
        io.AddKeyEvent(ImGuiMod_Super, has_flag(modifiers, platform::key_modifier_flags::SUPER));
    }

    // Hands one platform event to ImGui's input queue; the caller has already decided it is not held.
    void feed_imgui(ImGuiIO &io, const platform::event &event) {
        if (const platform::key_event *key = platform::event_as<platform::key_event>(event); key != nullptr) {
            feed_imgui_modifiers(io, key->modifiers);
            const ImGuiKey mapped = to_imgui_key(key->keyCode);
            if (mapped != ImGuiKey_None) {
                io.AddKeyEvent(mapped, key->action != platform::button_action::RELEASE);
            }
        } else if (const platform::text_event *text = platform::event_as<platform::text_event>(event);
                   text != nullptr) {
            io.AddInputCharacter(text->codepoint);
        } else if (const platform::mouse_move_event *move = platform::event_as<platform::mouse_move_event>(event);
                   move != nullptr) {
            io.AddMousePosEvent(move->position.x, move->position.y);
        } else if (const platform::mouse_button_event *button = platform::event_as<platform::mouse_button_event>(event);
                   button != nullptr) {
            feed_imgui_modifiers(io, button->modifiers);
            const int index = to_imgui_mouse_button(button->button);
            if (index >= 0) {
                io.AddMouseButtonEvent(index, button->action != platform::button_action::RELEASE);
            }
        } else if (const platform::mouse_scroll_event *scroll = platform::event_as<platform::mouse_scroll_event>(event);
                   scroll != nullptr) {
            io.AddMouseWheelEvent(scroll->offset.x, scroll->offset.y);
        } else if (const platform::cursor_enter_event *enter = platform::event_as<platform::cursor_enter_event>(event);
                   enter != nullptr) {
            if (!enter->entered) {
                io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            }
        } else if (const platform::focus_event *focus = platform::event_as<platform::focus_event>(event);
                   focus != nullptr) {
            io.AddFocusEvent(focus->focused);
        }
    }

    // Whether the current context's input queue still holds a pointer move. ImGui applies queued events in order
    // and, behind a button, wheel, key or text change of the same frame, keeps a move for the next frame (its
    // trickle), so a move can outlast the NewFrame after it was queued.
    [[nodiscard]] bool imgui_move_queued() {
        const ImGuiContext *context = ImGui::GetCurrentContext();
        for (const ImGuiInputEvent &queued : context->InputEventsQueue) {
            if (queued.Type == ImGuiInputEventType_MousePos) {
                return true;
            }
        }
        return false;
    }

    // The layer picks the pointer's shape while the pointer shows: in NORMAL, and in CAPTURED, which only confines a
    // visible pointer (the window keeps drawing the last shape set, so a stale editor hand would stay over the game).
    // In HIDDEN and DISABLED the pointer is the game's.
    [[nodiscard]] bool owns_cursor(const platform::window *window, const ImGuiIO &io) noexcept {
        if (window == nullptr || (io.ConfigFlags & ImGuiConfigFlags_NoMouseCursorChange) != 0) {
            return false;
        }
        const platform::cursor_mode mode = window->current_cursor_mode();
        return mode == platform::cursor_mode::NORMAL || mode == platform::cursor_mode::CAPTURED;
    }

    [[nodiscard]] platform::cursor_shape requested_cursor(const ImGuiIO &io, platform::cursor_mode mode) noexcept {
        using platform::cursor_shape;
        // ImGuiMouseCursor_ order. GLFW has no Wait or Progress shape.
        constexpr std::array SHAPES = {
          cursor_shape::ARROW, cursor_shape::I_BEAM, cursor_shape::RESIZE_ALL, cursor_shape::RESIZE_NS,
          cursor_shape::RESIZE_EW, cursor_shape::RESIZE_NESW, cursor_shape::RESIZE_NWSE, cursor_shape::POINTING_HAND,
          cursor_shape::ARROW, cursor_shape::ARROW, cursor_shape::NOT_ALLOWED
        };
        static_assert(SHAPES.size() == ImGuiMouseCursor_COUNT);
        const ImGuiMouseCursor cursor = ImGui::GetMouseCursor();
        if (io.MouseDrawCursor || cursor == ImGuiMouseCursor_None) {
            // Hidden only in NORMAL. A game that captures the pointer chose to show it, so it gets the arrow, as
            // the exported player shows it, rather than an editor that hides it behind the game's back. With
            // MouseDrawCursor (no engine code sets it) ImGui's drawn cursor then shows beside the arrow: accepted.
            return mode == platform::cursor_mode::NORMAL ? cursor_shape::NONE : cursor_shape::ARROW;
        }
        const usize index = static_cast<usize>(cursor);
        return index < SHAPES.size() ? SHAPES[index] : cursor_shape::ARROW;
    }

    // ImGui 1.91: the clipboard hooks receive the context; the layer travels in Platform_ClipboardUserData.
    [[nodiscard]] const char *clipboard_get(ImGuiContext *context) {
        CONJURE_UNUSED(context);
        imgui_layer *layer = static_cast<imgui_layer *>(ImGui::GetPlatformIO().Platform_ClipboardUserData);
        return layer != nullptr ? layer->clipboard_text() : "";
    }

    void clipboard_set(ImGuiContext *context, const char *text) {
        CONJURE_UNUSED(context);
        imgui_layer *layer = static_cast<imgui_layer *>(ImGui::GetPlatformIO().Platform_ClipboardUserData);
        if (layer != nullptr && text != nullptr) {
            layer->set_clipboard_text(text);
        }
    }
}

i32 conjure::engine::imgui_key_of(platform::key code) noexcept {
    return static_cast<i32>(to_imgui_key(code));
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

imgui_layer::imgui_layer() :
    layer("imgui") {}

imgui_layer::~imgui_layer() {
    if (mContext != nullptr) {
        ImGui::DestroyContext(mContext);
        mContext = nullptr;
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::result<void> imgui_layer::on_attach(engine_context &context) {
    IMGUI_CHECKVERSION();
    mWindow = context.window;
    mContext = ImGui::CreateContext();
    ImGui::SetCurrentContext(mContext);

    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.BackendPlatformName = "conjure_engine";
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.DisplaySize = ImVec2(1.0f, 1.0f);
    io.DeltaTime = 1.0f / 60.0f;
    // ImGui's message for two widgets of one id ("Programmer error") is for whoever works on the engine: a Debug build
    // shows it, the editor people install never does. The editor's tests look for such ids in every frame they draw.
    io.ConfigDebugHighlightIdConflicts = CONJURE_DEBUG != 0;
    if (mWindow != nullptr) {
        io.BackendFlags |= ImGuiBackendFlags_HasMouseCursors;
        const math::uvec2 size = mWindow->window_size();
        io.DisplaySize = ImVec2(static_cast<f32>(std::max(size.x, 1u)), static_cast<f32>(std::max(size.y, 1u)));
    }
    io.Fonts->AddFontDefault();
    if (!io.Fonts->Build()) {
        CONJURE_LOG_WARN(LOG_ENGINE, "imgui: the default font atlas did not build");
    }

    ImGuiPlatformIO &platformIo = ImGui::GetPlatformIO();
    platformIo.Platform_ClipboardUserData = this;
    platformIo.Platform_GetClipboardTextFn = &clipboard_get;
    platformIo.Platform_SetClipboardTextFn = &clipboard_set;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // The renderer and its ImGui backend start before any layer attaches, so the backend could not declare its
    // name and capabilities in a context that did not exist yet: it does so now, before the first NewFrame.
    if (context.renderer != nullptr && context.renderer->imgui() != nullptr) {
        context.renderer->imgui()->attach_to_current_context();
    }
#endif

    mStats = {};
    mHidCursor = false;
    mHeld.clear();
    mGameWindow = 0;
    mButtonsDown = 0;
    mGesture = mouse_gesture::EDITOR;
    mHadGameWindow = false;
    mFocused = mWindow != nullptr && mWindow->is_focused();
    mMovePassed = false;
    mSentGameLeave = false;
    mHasPointer = false;
    mUnfocusedMove = false;
    mPlacePointer = false;
    mPointerMoved = false;
    mFrameOpen = false;
    return core::result<void>::success();
}

void imgui_layer::on_detach(engine_context &context) {
    CONJURE_UNUSED(context);
    if (mContext != nullptr) {
        // Release a hide we requested even if the game has since taken the pointer (HIDDEN or DISABLED). Its mode
        // stays in force.
        const bool hidden = mHidCursor && mWindow != nullptr &&
          mWindow->current_cursor_shape() == platform::cursor_shape::NONE;
        if (hidden || (owns_cursor(mWindow, mContext->IO) &&
            mWindow->current_cursor_shape() != platform::cursor_shape::ARROW)) {
            mWindow->set_cursor_shape(platform::cursor_shape::ARROW);
        }
        if (mFrameOpen) {
            ImGui::SetCurrentContext(mContext);
            ImGui::EndFrame();
            mFrameOpen = false;
        }
        ImGui::DestroyContext(mContext);
        mContext = nullptr;
    }
    mWindow = nullptr;
}

void imgui_layer::on_frame_begin(engine_context &context) {
    if (mContext == nullptr) {
        return;
    }
    ImGui::SetCurrentContext(mContext);
    ImGuiIO &io = ImGui::GetIO();
    if (mWindow != nullptr) {
        const math::uvec2 logical = mWindow->window_size();
        const math::uvec2 framebuffer = mWindow->framebuffer_size();
        // A minimised window reports no size (0 x 0 for the window, the framebuffer or both). ImGui moves
        // every window back inside the display it is told about, so a frame laid out for an empty display
        // would pile all of them into the top-left corner, where they stay after the restore. The last real
        // size is kept until the window has one again.
        const bool hasSize = logical.x > 0 && logical.y > 0 && framebuffer.x > 0 && framebuffer.y > 0;
        if (hasSize && !mWindow->is_minimised()) {
            io.DisplaySize = ImVec2(static_cast<f32>(logical.x), static_cast<f32>(logical.y));
            io.DisplayFramebufferScale = ImVec2(
              static_cast<f32>(framebuffer.x) / io.DisplaySize.x,
              static_cast<f32>(framebuffer.y) / io.DisplaySize.y
            );
        }
    }
    const f32 delta = context.time != nullptr ? context.time->unscaledDeltaTime : 1.0f / 60.0f;
    io.DeltaTime = std::max(delta, 1.0e-6f);
    ImGui::NewFrame();
    mFrameOpen = true;
    // NewFrame just applied the previous panel's request to leave the mouse to the game. Even if
    // this frame closes the panel, the next pump must still recognise that stale capture decision.
    mHadGameWindow = mGameWindow != 0;
    mGameWindow = 0;
    ++mStats.framesBegun;

    // The held events wait until ImGui has applied every pointer move queued before them; the frame after that
    // hovers the item under the pointer before the held press lands. Their order is kept, and ImGui's trickle puts
    // a release that follows a held press in a frame of its own.
    if (!imgui_move_queued()) {
        for (const platform::event &held : mHeld) {
            feed_imgui(io, held);
        }
        mHeld.clear();
    }
    mPointerMoved = imgui_move_queued();
}

void imgui_layer::on_imgui_end(engine_context &context) {
    if (mContext == nullptr || !mFrameOpen) {
        return;
    }
    ImGui::SetCurrentContext(mContext);
    ImGui::Render();
    mFrameOpen = false;
    if (!mHadGameWindow) {
        mPlacePointer = mGameWindow != 0 && (mHasPointer || mUnfocusedMove);
    }
    if (mGameWindow == 0) {
        mPlacePointer = false;
        if (mGesture == mouse_gesture::GAME) {
            // A pause or hidden panel can come and go between two real events. Preserve that loss
            // for the pump. A switch to mouse look or confinement keeps the game's ordinary input.
            const bool normal = mWindow != nullptr && mWindow->current_cursor_mode() == platform::cursor_mode::NORMAL;
            mGesture = normal ? mouse_gesture::CANCELLED : mouse_gesture::EDITOR;
        }
        mMovePassed = false;
    } else if (mFocused && (mHasPointer || mPlacePointer) && context.input != nullptr) {
        // A move before focus can seed a new picture. Focus gain alone never revives it during play.
        mHasPointer = true;
        mUnfocusedMove = false;
        const math::vec2 point(mPointerX, mPointerY);
        mMovePassed = context.input->snapshot().mousePosition == point;
        // A normal picture just took the mouse after Play or Resume. No move need follow before a
        // press. Place only the game pointer, using the same hit and occlusion checks as that press.
        if (mPlacePointer && mButtonsDown == 0 && game_takes_mouse(true)) {
            mPlacePointer = false;
            const platform::event move = platform::mouse_move_event{.position = point};
            // Through the router, as the pump sends one: the picture has its own pixels, and only the router maps
            // the window's to them.
            if (ui_event_router *router = context.app != nullptr ? context.app->current_ui_event_router() : nullptr) {
                (void) router->route_event(move);
            }
            context.input->skip_next_mouse_delta();
            context.input->apply(move);
            context.input->skip_next_mouse_delta();
            mMovePassed = true;
            mSentGameLeave = false;
        }
    }
    ++mStats.framesRendered;
    if (owns_cursor(mWindow, mContext->IO)) {
        const platform::cursor_shape shape = requested_cursor(mContext->IO, mWindow->current_cursor_mode());
        if (shape != mWindow->current_cursor_shape()) {
            mWindow->set_cursor_shape(shape);
            mHidCursor = shape == platform::cursor_shape::NONE;
        }
    }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (context.renderer != nullptr) {
        context.renderer->set_imgui_draw_data(ImGui::GetDrawData());
    }
#endif
}

void imgui_layer::set_game_mouse_area(const math::rect &picture) noexcept {
    if (!mFrameOpen || ImGui::GetCurrentContext() != mContext) {
        return;
    }
    const ImGuiWindow *window = ImGui::GetCurrentWindowRead();
    mGameWindow = window != nullptr ? window->ID : 0;
    mGamePicture = picture;
}

bool imgui_layer::game_takes_mouse(bool press) const noexcept {
    if (mGameWindow == 0 || !mFocused) {
        return false;
    }
    // The pump can contain the whole drag, before ImGui has seen even its first button.
    if (mButtonsDown != 0) {
        return mGesture == mouse_gesture::GAME;
    }
    const ImRect picture(mGamePicture.min.x, mGamePicture.min.y, mGamePicture.max.x, mGamePicture.max.y);
    const ImVec2 point(mPointerX, mPointerY);
    // A bar in the same window keeps its ordinary moves once ImGui yields the mouse, never a press.
    if (!mHasPointer || ((press || mContext->IO.WantCaptureMouse) && !picture.Contains(point)) ||
        mContext->MovingWindow != nullptr || mContext->DragDropActive || !mContext->OpenPopupStack.empty()) {
        return false;
    }
    // Before NewFrame, Active is the frame just drawn. FindHoveredWindowEx would use WasActive,
    // a frame older, and miss a panel just shown over the picture. Check front to back.
    for (int index = mContext->Windows.Size - 1; index >= 0; --index) {
        const ImGuiWindow *window = mContext->Windows[index];
        if (window->Active && !window->Hidden && (window->Flags & ImGuiWindowFlags_NoMouseInputs) == 0 &&
            window->OuterRectClipped.Contains(point)) {
            return window->ID == mGameWindow;
        }
    }
    return false;
}

bool imgui_layer::on_event(engine_context &context, const platform::event &event) {
    if (mContext == nullptr) {
        return false;
    }
    ImGui::SetCurrentContext(mContext);
    ImGuiIO &io = ImGui::GetIO();
    bool consumed = false;
    bool forwarded = true;
    bool holds = false;
    // DISABLED hides the pointer and reports places that are nowhere on the screen. While the mouse is the game's,
    // ImGui keeps the pointer where the game took it, which is where the window shows it again: a click of the game
    // must not land in whatever panel its hidden pointer is said to be over. Releases always pass.
    const bool gameHoldsMouse = !io.WantCaptureMouse && mWindow != nullptr
      && mWindow->current_cursor_mode() == platform::cursor_mode::DISABLED;

    // A normal Game picture owns the hit decision in both directions. ImGui's capture bit can still
    // describe an earlier hover after another window covered the picture or Play paused or stopped.
    // ImGui can still be yielding the mouse for a frame after Shift+F1 or Pause.
    const bool released = mGameWindow == 0 && context.app != nullptr && context.app->game_cursor_released();
    const bool gameMouse = (mGameWindow != 0 || mHadGameWindow || released) && mWindow != nullptr
      && mWindow->current_cursor_mode() == platform::cursor_mode::NORMAL;
    const bool playing = context.app != nullptr && context.app->current_simulation_mode() == simulation_mode::RUNNING;
    if (mGesture == mouse_gesture::CANCELLED || (mGesture == mouse_gesture::GAME && !playing)) {
        // Only the GAME surface lost focus. Cancel its armed button before a real release can click
        // at the old position. The window, ImGui and gameplay still get their original events.
        constexpr u32 LEFT = 1u << static_cast<u32>(platform::mouse_button::LEFT);
        if (context.ui != nullptr && (mButtonsDown & LEFT) != 0) {
            (void) context.ui->route_event(platform::focus_event{.focused = false});
        }
        mGesture = mouse_gesture::EDITOR;
    }

    if (const platform::key_event *key = platform::event_as<platform::key_event>(event); key != nullptr) {
        // A release always reaches the input state so a key pressed before ImGui took capture cannot stay
        // down; input ignores a release of a key that is already up.
        consumed = key->action != platform::button_action::RELEASE
          && ((mKeyClaim && mKeyClaim(*key)) || io.WantCaptureKeyboard);
    } else if (platform::event_as<platform::text_event>(event) != nullptr) {
        consumed = io.WantCaptureKeyboard;
    } else if (const platform::mouse_move_event *move = platform::event_as<platform::mouse_move_event>(event);
               move != nullptr) {
        forwarded = !gameHoldsMouse;
        if (forwarded) {
            mPointerMoved = mPointerMoved || !mHasPointer || move->position.x != mPointerX
              || move->position.y != mPointerY;
            mHasPointer = mFocused;
            mUnfocusedMove = !mFocused;
            mPointerX = move->position.x;
            mPointerY = move->position.y;
        }
        consumed = gameMouse ? !(playing && game_takes_mouse(false)) : io.WantCaptureMouse;
        mMovePassed = forwarded && !consumed;
        if (mMovePassed) {
            mPlacePointer = false;
        }
        if (!consumed) {
            // A real move puts the GAME pointer back inside on its own.
            mSentGameLeave = false;
        } else if (gameMouse && !mSentGameLeave && context.ui != nullptr) {
            // Crossing into the editor stays inside the OS window. Clear the GAME hover alone,
            // without forwarding an editor move to gameplay or releasing a held key.
            (void) context.ui->route_event(platform::cursor_enter_event{.entered = false});
            mSentGameLeave = true;
        }
    } else if (const platform::mouse_button_event *button = platform::event_as<platform::mouse_button_event>(event);
               button != nullptr) {
        const bool pressed = button->action != platform::button_action::RELEASE;
        forwarded = !pressed || !gameHoldsMouse;
        // A press behind a jump ImGui has not applied yet waits for the frame that applies it.
        holds = pressed && forwarded && mPointerMoved && to_imgui_mouse_button(button->button) >= 0;
        // A button has no position of its own. Only let it follow a move that reached the game.
        // ImGui may hold its copy for a hover frame, but the original travels through the pump once.
        const bool toGame = pressed && gameMouse && playing && mMovePassed && game_takes_mouse(true);
        if (toGame && mSentGameLeave && context.ui != nullptr) {
            // A covering window can go away without another move. The game still knows this exact
            // point (mMovePassed), so restore its hover before the original press reaches the HUD.
            (void) context.ui->route_event(platform::cursor_enter_event{.entered = true});
            mSentGameLeave = false;
        }
        if (platform::is_valid_mouse_button(button->button)) {
            const u32 bit = 1u << static_cast<u32>(button->button);
            if (pressed && mButtonsDown == 0) {
                mGesture = toGame ? mouse_gesture::GAME : mouse_gesture::EDITOR;
            }
            mButtonsDown = pressed ? mButtonsDown | bit : mButtonsDown & ~bit;
            if (mButtonsDown == 0) {
                mGesture = mouse_gesture::EDITOR;
            }
        }
        // As for keys: a release is never consumed, so a button cannot stay down in the input state.
        consumed = pressed && (gameMouse ? !toGame : io.WantCaptureMouse);
    } else if (platform::event_as<platform::mouse_scroll_event>(event) != nullptr) {
        forwarded = !gameHoldsMouse;
        consumed = released || io.WantCaptureMouse;
    } else if (const platform::cursor_enter_event *enter = platform::event_as<platform::cursor_enter_event>(event);
               enter != nullptr) {
        mSentGameLeave = false;
        consumed = released && enter->entered;
        if (!enter->entered) {
            mHasPointer = false;
            mUnfocusedMove = false;
            mPlacePointer = false;
            mPointerMoved = false;
            mMovePassed = false;
        }
    } else if (const auto *focus = platform::event_as<platform::focus_event>(event); focus != nullptr) {
        // Focus is forwarded and never consumed.
        mFocused = focus->focused;
        if (!mFocused) {
            mPlacePointer = false;
            mUnfocusedMove = false;
            // Focus loss cancels buttons, but both input and the HUD keep their last position.
            // A real leave or a move kept by the editor invalidates that position above.
            mButtonsDown = 0;
            mGesture = mouse_gesture::EDITOR;
        }
    } else {
        forwarded = false;
    }

    if (forwarded) {
        // Whatever follows a held press waits behind it, keys and focus too, so ImGui sees every event in the order
        // it came.
        if (holds || !mHeld.empty()) {
            mHeld.push_back(event);
        } else {
            feed_imgui(io, event);
        }
        ++mStats.eventsForwarded;
    }
    if (consumed) {
        ++mStats.eventsConsumed;
    }
    return consumed;
}

const char *imgui_layer::clipboard_text() {
    mClipboard.clear();
    if (mWindow != nullptr) {
        core::result<std::string> text = mWindow->clipboard_text();
        if (text.has_value()) {
            mClipboard = std::move(text).value();
        }
    }
    return mClipboard.c_str();
}

void imgui_layer::set_clipboard_text(std::string_view text) {
    mClipboard = std::string(text);
    if (mWindow != nullptr) {
        CONJURE_UNUSED(mWindow->set_clipboard_text(text));
    }
}

#endif
