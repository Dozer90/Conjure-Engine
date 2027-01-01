#include "conjure/editor/ui/panels/game_panel.h"

#include "editor/core/game_shapes.h"
#include "editor/core/scene_view.h"
#include "editor/ui/panels/game_preview_menu.h"
#include "editor/ui/scene_picture.h"
#include "editor/ui/ui_common.h"

#include "conjure/editor/kit/kit.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/engine/application.h"
#include "conjure/engine/aspect_ratio.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/imgui_layer.h"
#include "conjure/engine/layer_stack.h"
#include "conjure/engine/ui_event_router.h"
#include "conjure/platform/input.h"
#include "conjure/platform/input_state.h"
#include "conjure/platform/mouse_button.h"
#include "conjure/platform/window.h"

#include <algorithm>
#include <string_view>
#include <utility>

namespace conjure::editor::ui {

    namespace {
        constexpr std::string_view SURFACE_KEY = "game_surface";
        constexpr std::string_view BARS_KEY = "game_bars";
        constexpr std::string_view BORDER_KEY = "game_border";
        constexpr std::string_view STATUS_KEY = "game_status";

        constexpr platform::cursor_mode EDITOR_CURSOR_MODE = platform::cursor_mode::NORMAL;

        [[nodiscard]] bool holds_mouse(platform::cursor_mode mode) noexcept {
            return mode == platform::cursor_mode::DISABLED || mode == platform::cursor_mode::CAPTURED;
        }

        /// <summary>
        /// Puts the window's cursor back to the editor's mode when a game left it hidden, captured or disabled. A game
        /// that held the mouse and has not ended gets it back with a click on the picture, as after Shift+F1.
        /// </summary>
        void restore_editor_cursor(editor_context &context) {
            const engine::engine_context &engineContext = context.engine_context();
            platform::window *window = engineContext.window;
            if (window != nullptr && window->current_cursor_mode() != EDITOR_CURSOR_MODE &&
                !context.play().is_editing()) {
                const core::result<void> released = context.engine().release_game_cursor();
                if (!released.has_value()) {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR, "{}",
                      support::failure_text("The game still has the mouse.", released.get_error().message())
                    );
                }
            }
            if (window == nullptr || window->current_cursor_mode() == EDITOR_CURSOR_MODE) {
                return;
            }
            // The OS repositions the cursor on a mode change; the editor camera must not read it as a jump.
            const core::result<void> restored =
              platform::change_cursor_mode(*window, engineContext.input, EDITOR_CURSOR_MODE);
            if (!restored.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text("Couldn't restore the editor cursor.", restored.get_error().message())
                );
            }
        }

        /// <summary>
        /// True while the editor has the mouse of a game that holds it (Shift+F1, or another panel took the focus). A
        /// click on the picture while the game plays ends that: the cursor is the game's again, in the mode it asked
        /// for last.
        /// </summary>
        [[nodiscard]] bool editor_has_mouse(editor_context &context, bool reclaim) {
            engine::application &app = context.engine();
            if (!app.game_cursor_released() || !reclaim || context.play().state() != play_state::PLAYING) {
                return app.game_cursor_released();
            }
            const core::result<void> returned = app.return_game_cursor();
            if (!returned.has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR, "{}",
                  support::failure_text(
                    "The game has the mouse again. Couldn't restore its cursor mode.",
                    returned.get_error().message()
                  )
                );
            }
            return false;
        }

        /// <summary>
        /// Gives the application the GAME surface the game UI lays out against and maps pointer events into
        /// (docs/design/19_ui_system.md 14.8, 6.5).
        /// </summary>
        void hand_over_game_surface(editor_context &context, const engine::game_ui_surface &surface) {
            engine::application *app = context.engine_context().app;
            if (app != nullptr) {
                app->set_game_ui_surface(surface);
            }
        }

        /// <summary>
        /// Makes the picture at 'area' (window coordinates), 'pixels' large, the game's screen
        /// (engine::application::set_game_picture). 'bars' tells that the game also has the mouse over the bars beside
        /// it, so its presses there are dropped. An area without extent leaves the last picture.
        /// </summary>
        void hand_over_game_picture(editor_context &context, const kit::rect &area, math::uvec2 pixels, bool bars) {
            engine::application *app = context.engine_context().app;
            const engine::game_picture picture = {
              .windowRect = math::rect{area.min, area.max},
              .pixels = pixels,
              .framed = bars,
            };
            if (app != nullptr && picture.has_area()) {
                app->set_game_picture(picture);
            }
        }

        // A move onto the picture and a press can arrive in the same pump, before ImGui reports
        // the hover. Give the input layer the picture while its window is still current.
        void hand_over_game_mouse(editor_context &context, const kit::rect &area) {
            for (const auto &entry : context.engine().layers().layers()) {
                if (auto *layer = dynamic_cast<engine::imgui_layer *>(entry.get()); layer != nullptr) {
                    layer->set_game_mouse_area(math::rect{area.min, area.max});
                    return;
                }
            }
        }

        struct game_preview {
            kit::rect area = {};
            math::uvec2 pixels = math::uvec2(0);
        };

        [[nodiscard]] kit::rect fit_picture(const kit::rect &area, math::uvec2 pixels, math::urect place) {
            if (math::uvec2(place.width, place.height) == pixels) {
                return area;
            }
            const math::vec2 units = (area.max - area.min) / math::vec2(pixels);
            const math::vec2 corner = area.min + math::vec2(math::uvec2(place.x, place.y)) * units;
            return kit::rect::at(corner, math::vec2(math::uvec2(place.width, place.height)) * units);
        }

        // Fit the simulated screen into the panel, then frame the game's picture in that screen, just
        // as the player does in its window. Only the inner picture is rendered and receives new presses.
        [[nodiscard]] game_preview picture_area(editor_context &context, const kit::rect &body) {
            auto &menu = context.user_settings().previews;
            const auto *shape = find_game_shape(menu, menu.selected);
            const auto panel = scene_picture::pixels_of(body.max - body.min);
            if (shape != nullptr) {
                if (const auto problem = game_shape_problem(context, *shape); !problem.empty()) {
                    CONJURE_LOG_WARN(LOG_EDITOR, "{} Using Free Aspect.", problem);
                    menu.selected = "free";
                    shape = nullptr;
                }
            }
            const auto ratio = game_aspect_ratio(context);
            if (shape == nullptr) {
                // Keep Free Aspect's original rounding, including on high-density displays.
                const auto area = fit_picture(body, panel, engine::framed_picture(panel, ratio));
                return {area, scene_picture::pixels_of(area.max - area.min)};
            }
            const auto outer = engine::framed_picture(panel, {shape->width, shape->height});
            const auto screen = fit_picture(body, panel, outer);
            const auto pixels = shape->pixels ? math::uvec2(shape->width, shape->height) :
              math::uvec2(outer.width, outer.height);
            const auto inner = engine::framed_picture(pixels, ratio);
            return {fit_picture(screen, pixels, inner), math::uvec2(inner.width, inner.height)};
        }

        /// <summary>
        /// True when the last frame drew the game UI onto the game picture (19 13.18): the panel shows the picture
        /// for it when no camera draws the game.
        /// </summary>
        [[nodiscard]] bool game_ui_drawn(editor_context &context) noexcept {
            return !context.play().is_editing() && context.engine().game_ui_has_list();
        }

        [[nodiscard]] std::string_view status_message(game_view_status status) noexcept {
            switch (status) {
                case game_view_status::NO_SCENE:
                    return "No scene is open";
                case game_view_status::NO_CAMERA:
                    return "No camera shows the game: give an enabled entity a camera component";
                case game_view_status::CAMERA:
                    return {};
            }
            return {};
        }
    }

    std::string_view to_string(game_view_status status) noexcept {
        switch (status) {
            case game_view_status::NO_SCENE:
                return "no_scene";
            case game_view_status::NO_CAMERA:
                return "no_camera";
            case game_view_status::CAMERA:
                return "camera";
        }
        return "no_scene";
    }

    game_panel::game_panel() :
        editor_panel("Game"),
        mPicture(std::make_unique<scene_picture>("Game panel", picture_format::RGBA8_UNORM)),
        mPreviews(std::make_unique<game_preview_menu>()) {}

    // Out of line: scene_picture is complete only here.
    game_panel::~game_panel() = default;

    u64 game_panel::views_submitted() const noexcept {
        return mPicture->views_submitted();
    }

    u64 game_panel::shown_texture() const noexcept {
        return mPicture->shown_texture();
    }

    void game_panel::update(editor_context &context) {
        // The game had the panel's input in the last frame only when the panel was drawn in it.
        const bool playing = context.play().state() == play_state::PLAYING;
        const bool gameHasInput = playing && mDrawnSinceUpdate && (mMouseToGame || mKeyboardToGame);
        // The GAME surface is the picture only while a game runs (playing or paused) and while the panel draws it;
        // a hidden or closed panel is never drawn, so only here is it seen to be gone. Empty, the game UI keeps its
        // last layout and ignores the pointer (19 6.5). A drawn frame in a game hands the picture over again.
        if (context.play().is_editing() || !mDrawnSinceUpdate) {
            hand_over_game_surface(context, engine::game_ui_surface::hidden());
            mKeyboardToGame = false;
        }
        mDrawnSinceUpdate = false;
        // The cursor is the editor's while a game pauses, including a Step, and again when a playing one
        // loses the panel's input (another panel took the focus, the tab was hidden): a game's "click to capture the
        // mouse" would otherwise leave the editor without a usable cursor. While a game plays only on that change,
        // never every frame: one that sets its mode in every update would have it switched back and forth.
        const bool lost = (mGameHadInput && !gameHasInput) || mFocusTaken;
        // A final cursor request can follow Stop when a previous Pause already took the input away.
        if ((lost || !playing) && !context.editor_holds_pointer()) {
            restore_editor_cursor(context);
        }
        mFocusTaken = false;
        const bool released = context.engine().game_cursor_released();
        mHoverToGame = playing && released && (lost || mHoverToGame);
        // Taken once: what the last frame still left to the game is no second loss.
        mGameHadInput = gameHasInput && !released;
    }

    void game_panel::decorate(editor_context &context, kit::panel_shell &shell) {
        (void) context;
        // The picture fills the panel to its edges and is the game's: the panel never scrolls under it.
        shell.set_flush(true);
        shell.set_scrollable(false);
    }

    void game_panel::toggle_show_on_play(editor_context &context) {
        const bool show = !context.user_settings().showOnPlay;
        context.user_settings().showOnPlay = show;
        if (!context.keeps_column_widths()) {
            return;
        }
        const auto &folder = context.user_config_directory();
        const auto result = update_user_settings(folder, [show](editor_user_settings &settings) {
            settings.showOnPlay = show;
        });
        if (!result.has_value() && !folder.empty() && !std::exchange(mShowSaveWarned, true)) {
            CONJURE_LOG_WARN(
              LOG_EDITOR, "{}",
              support::failure_text(
                "Couldn't save Show on Play.",
                result.get_error().message(),
                support::SESSION_CHOICE
              )
            );
        }
    }

    void game_panel::request_previews() {
        mPreviews->request();
    }

    void game_panel::draw_contents(editor_context &context, kit::panel_shell &shell) {
        if (shell.header_checkbox("show_on_play", "Show on Play", context.user_settings().showOnPlay)) {
            toggle_show_on_play(context);
        }
        mPreviews->draw(context, shell);
        mDrawnSinceUpdate = true;
        // A stock ImGui widget here would show the canary (04b 3.16.7): the Game view is drawn with the kit alone.
        const kit::stock_canary_scope canary;
        const math::vec2 available = kit::available_size();
        const kit::rect body =
          kit::rect::at(kit::layout_cursor(), math::vec2(std::max(available.x, 1.0f), std::max(available.y, 1.0f)));
        // Apply the project framing inside the preview before sizing the target.
        auto preview = picture_area(context, body);
        const auto setRectangle = [&] {
            mRectMin = preview.area.min;
            mRectSize = preview.area.max - preview.area.min;
            const bool fit = context.user_settings().previews.selected == "free";
            mPicture->set_rectangle(mRectMin, mRectSize, fit ? math::uvec2(0) : preview.pixels);
        };
        setRectangle();
        // The camera view.screenshot calls "game". The renderer derives the projection's aspect
        // from the target, including when the panel shows it at a different scale.
        mStatus = context.has_scene() ? game_view_status::NO_CAMERA : game_view_status::NO_SCENE;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
        if (context.has_scene()) {
            const auto view = resolve_camera_view(context, "game", {});
            if (view.has_value()) {
                mStatus = game_view_status::CAMERA;
            }
            // Without a camera the game UI draws alone on a cleared target while playing or paused.
            const auto render = [&] {
                return view.has_value() ? mPicture->render(context.renderer(), view.value()) :
                  context.play().is_editing() || mPicture->prepare(context.renderer());
            };
            auto &choice = context.user_settings().previews.selected;
            const bool holdCamera = mHoldPicture && view.has_value();
            if (!holdCamera && !render() && context.renderer() != nullptr && choice != "free") {
                // The driver can run out of memory below its dimension limit. prepare logged its reason.
                choice = "free";
                preview = picture_area(context, body);
                setRectangle();
                (void) render();
            }
        }
#endif
        const kit::rect area = preview.area;
        const bool framed = area.min != body.min || area.max != body.max;
        // The picture over black, the colour of game pixels nothing was drawn into (the runtime's window shows black
        // where its views drew nothing; game pixels are never themed, 04_editor.md 3.15), only a texture the picture
        // hands out. With no camera the game UI still draws on the picture, cleared to black (19 13.18), so the
        // picture shows whenever the game UI drew a list onto it; the notice shows only when nothing draws the game.
        // Playing or paused, the play border frames it: it is no game pixel. The picture is the input surface too: a
        // press in it never moves a floating window, and it tells where the game's mouse is; it is out of keyboard
        // navigation, so keys the game reads never activate it.
        const bool showsPicture = mStatus == game_view_status::CAMERA || game_ui_drawn(context);
        const u64 texture = showsPicture ? mPicture->shown_texture() : 0;
        // The bars show what an exported game's window does beside the picture, and are an input surface as it is: the
        // game's mouse goes on over them, and a press there moves no floating window. The picture lies over them, and
        // the play border stays at the panel's edge.
        const bool playBorder = !context.play().is_editing();
        kit::picture_reply barsReply = {};
        if (framed) {
            kit::picture_props bars = {};
            bars.backdrop = texture != 0 ? kit::picture_backdrop::BLACK : kit::picture_backdrop::NONE;
            bars.input = kit::picture_input::SURFACE;
            barsReply = kit::picture(BARS_KEY, bars, body);
        }
        kit::picture_props picture = {};
        picture.texture = texture;
        picture.backdrop = texture != 0 ? kit::picture_backdrop::BLACK : kit::picture_backdrop::NONE;
        picture.input = kit::picture_input::SURFACE;
        picture.playBorder = playBorder && !framed;
        const kit::picture_reply reply = kit::picture(SURFACE_KEY, picture, area);
        if (framed && playBorder) {
            kit::picture_props border = {};
            border.backdrop = kit::picture_backdrop::NONE;
            border.playBorder = true;
            (void) kit::picture(BORDER_KEY, border, body);
        }
        if (texture != 0) {
            ++mPicturesDrawn;
        }
        if (const std::string_view message = status_message(mStatus); !message.empty() && !showsPicture) {
            (void) kit::empty_state(STATUS_KEY, {.icon = icon(), .text = message}, body);
        }

        // While playing, the events the panel receives belong to the game, over the bars too, as in the exported
        // game's window: moves and releases reach it there, and the frame loop drops presses and scrolls against the
        // picture handed over below, unless the game holds the cursor (engine::game_picture::framed).
        // After Shift+F1 or a pause a held mouse is the editor's over the picture too. The click that returns it is the
        // editor's as well, so it fires nothing in the game. That click begins once the mouse is the editor's: letting
        // go of a button the game had is none. Where only the focus went to another panel, the game has the shown
        // pointer over its picture as any game has, and the click still brings its cursor mode back.
        const bool playing = context.play().state() == play_state::PLAYING && !context.editor_holds_pointer();
        if (reply.held && !mPictureHeld) {
            mPressedReleased = playing && context.engine().game_cursor_released();
        }
        mPictureHeld = reply.held;
        // HIDDEN never holds the mouse. Let the picture take a normal press, even while the editor
        // is showing the pointer. Shift+F1 on a focused Game waits for a new focus or a click.
        const bool hidden = context.engine().game_cursor_mode() == platform::cursor_mode::HIDDEN;
        const bool popup = kit::any_popup_open();
        const bool gainedFocus = hidden && !mKeyboardToGame && kit::window_focused() && !popup;
        const bool reclaim = !context.editor_holds_pointer() && (gainedFocus || (reply.pressed && mPressedReleased));
        const bool released = editor_has_mouse(context, reclaim) && !hidden && !mHoverToGame;
        const engine::engine_context &engineContext = context.engine_context();
        const platform::cursor_mode mode =
          engineContext.window != nullptr ? engineContext.window->current_cursor_mode() : EDITOR_CURSOR_MODE;
        const bool holdsCursor = holds_mouse(mode);
        // ImGui sees no press of a hidden, held cursor (engine::imgui_layer), so the panel takes the focus for it.
        const bool pressed = engineContext.input != nullptr
          && engineContext.input->snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT);
        if (playing && mode == platform::cursor_mode::DISABLED && pressed && mMouseToGame && !mKeyboardToGame) {
            kit::focus_window();
        }
        const bool focused = kit::window_focused();
        // A game that holds the cursor keeps the mouse wherever the pointer is said to be, until another panel takes
        // the focus from this one: update() then gives the cursor back.
        mFocusTaken = playing && (holdsCursor || hidden) && !focused && mKeyboardToGame;
        const bool overPanel = reply.hovered || reply.held || barsReply.hovered || barsReply.held;
        mMouseToGame = false;
        if (playing && !released) {
            mMouseToGame = overPanel || (holdsCursor && focused);
            if (mode == EDITOR_CURSOR_MODE && available.x > 0.0f && available.y > 0.0f) {
                hand_over_game_mouse(context, area);
            }
        }
        mKeyboardToGame = playing && focused && !popup;

        // Playing or paused, the picture is the GAME surface (19 14.8, 6.5): its rectangle in window coordinates,
        // the ones pointer events carry, onto the pixels of the target it shows, which the game UI draws into (19
        // 13.18). Use the target drawn this frame, or the one kept from an earlier frame, else the size the
        // picture would give one. Fixed sizes keep their pixel count through a splitter drag.
        // Paused, the surface stays, so the game UI keeps drawing (19 4.5); only a person's input stays with the
        // editor. A panel with no area has no surface, and outside a game there is none.
        const bool drawnInto = mStatus == game_view_status::CAMERA || !context.play().is_editing();
        const math::uvec2 pixels =
          drawnInto && mPicture->has_target() ? mPicture->target_size() : mPicture->pixel_size();
        if (available.x > 0.0f && available.y > 0.0f) {
            hand_over_game_picture(context, area, pixels, framed && mMouseToGame);
        }
        engine::game_ui_surface surface = engine::game_ui_surface::hidden();
        if (!context.play().is_editing() && available.x > 0.0f && available.y > 0.0f) {
            surface = engine::make_game_ui_surface(math::rect{mRectMin, mRectMin + mRectSize}, math::vec2(pixels));
            if (surface.mode == engine::game_ui_surface_mode::PICTURE) {
                // Keep input and layout live, but do not clear the held game's
                // colour target to paint the HUD alone over a missing camera.
                const bool holdCamera = mHoldPicture && mStatus == game_view_status::CAMERA;
                surface.pictureTarget = holdCamera ? 0 : mPicture->target_id();
            }
        }
        hand_over_game_surface(context, surface);

        // ImGui keeps seeing the game's events (the editor's shortcuts still work, a press still focuses the panel) but
        // stops consuming them, so they also reach the engine's input.
        kit::leave_input_to_engine(mMouseToGame, mKeyboardToGame);
    }

    void game_panel::skip_contents(editor_context &context, const kit::panel_shell &shell) {
        // A hidden tab cannot keep last frame's claim on the workspace's object shortcuts.
        mKeyboardToGame = false;
        const auto preview = picture_area(context, shell.body());
        hand_over_game_picture(context, preview.area, preview.pixels, false);
    }
}
