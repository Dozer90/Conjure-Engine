#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/ui/editor_panel.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <memory>
#include <string_view>

// The Game panel (docs/design/04_editor.md 3.10, 3.14; docs/design/04b_editor_widget_kit.md 3.16.11; registry name
// "game"), drawn with the widget kit: what the player would see. Every frame the panel is visible it draws the camera
// the engine shows first (the camera engine::find_main_camera names: an enabled camera, a main one before any other,
// then the highest priority, then world order; view.screenshot's camera "game") into a render target of its own at the
// picture's pixel size, with that camera's post-processing and the debug lines the game draws. Free Aspect uses
// the whole panel as the player's screen. A ratio fits a screen of that shape in the panel. A pixel preview shows
// the chosen screen scaled to fit. The project's window.aspect_ratio frames the picture within that screen, centred
// between black bars as in the exported game (engine::framed_picture). The panel shows it as a kit::picture over black,
// with no scrolling, gizmo, picking, or editor overlays.
// Playing or paused, the panel has the play border at its edge. While neither a camera nor a running game's UI draws,
// the panel shows an empty state that says why, on its own background.
//
// While playing, the game gets the input the panel receives: the mouse while the cursor is over the picture or the bars
// beside it (or a press that began there is held) and the keyboard while the panel has focus. Over a bar that is what
// the exported game's window gives it: moves and releases, but no press or scroll unless the game holds the cursor
// (engine::game_picture::framed). A press in a bar still focuses the panel. The panel gives the input layer the
// picture for the next pump, so a normal pointer can move onto it and press before ImGui reports the hover.
// While the game holds the cursor (DISABLED or CAPTURED) and the panel has focus, the mouse is the game's wherever
// the cursor is said to be. A hidden, held cursor (DISABLED) then reaches no other panel (engine::imgui_layer).
// A visible one (CAPTURED) still does. The picture is the game's screen
// (engine::application::set_game_picture): the panel hands over its place in the window and its size in pixels every
// frame it is open, also while editing and behind another tab. Scripts, camera picking, and the game UI measure
// in the picture's pixels from the first frame on. Resizing changes only the scale of a fixed pixel preview.
// A closed panel's last picture stays the game's screen. A game shares the editor's window, so a cursor
// mode it sets (input_set_cursor_mode: hidden, captured, disabled) applies to the editor too: the panel puts the cursor
// back to NORMAL when play stops or pauses and when the game stops getting the panel's input (another panel takes the
// focus while the game holds the cursor or the cursor is off the picture, or the panel is hidden), each time that
// happens.
//
// Shift+F1 (Play > Release mouse) takes the mouse back from a game that holds it while the game goes on
// (engine::application::release_game_cursor), and so does a pause: the cursor shows, and the panel leaves no mouse
// event to the game, over the picture either, whatever cursor mode the game asks for meanwhile, in a Step too. A click
// on the picture of the playing game gives it back in the mode the game asked for last; the game does not see that
// click. The keyboard stays the game's while the panel has focus. When such a game stops getting the panel's input, as
// above, its mode is kept and a click brings it back in the same way, but until then a hover over the picture is the
// game's, as it is any game's. HIDDEN does not hold the mouse. After release the picture still gets a normal
// pointer, and a new focus or a click restores HIDDEN without taking the click from the game.
//
// Playing or paused, the picture is the game UI's GAME surface (docs/design/19_ui_system.md 14.8, 6.5): every frame
// the panel draws, it gives the application (engine::application::set_game_ui_surface) the picture's rectangle in
// window coordinates, the map from there to the pixels of the picture's target and that target
// (game_ui_surface::pictureTarget), which the game UI draws into. Paused, the game UI still draws and protocol input
// still reaches it, while a person's input stays with the editor. Stopped, hidden, closed or with no area, the
// surface is empty (engine::game_ui_surface::hidden()). With no camera the panel keeps a target at its size while a
// game runs (it makes one for a game that starts without a camera) and the game UI draws on it, cleared to black (19
// 13.18): the panel shows the picture whenever the game UI drew onto it in the last frame
// (engine::application::game_ui_has_list), and the notice only when it did not. The status stays NO_CAMERA, so the
// two cases can be told apart.
//
// The picture is queued while the panel draws, after the Scene panel's (which queues in update()), so the game
// camera is always the second view the renderer draws: its per-view state (auto-exposure history) stays its own
// when the user switches between the Scene and Game tabs. A hidden tab draws nothing.

namespace conjure::editor::ui {

    class scene_picture;
    class game_preview_menu;

    /// <summary>
    /// What the Game panel found to show in its last frame.
    /// </summary>
    enum class game_view_status : u8 {
        NO_SCENE = 0,       // no scene is open
        NO_CAMERA,          // the scene has no enabled camera
        CAMERA              // the game camera resolved
    };

    /// <summary>
    /// The wire name of a status ("no_scene", "no_camera", "camera").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(game_view_status status) noexcept;

    class CONJURE_API game_panel final : public editor_panel {
        friend class editor_workspace;

        private:
            // The off-screen picture (engine/src/editor/ui/scene_picture.h); it dies with the panel, which the
            // editor layer destroys before the renderer goes.
            std::unique_ptr<scene_picture> mPicture{};
            std::unique_ptr<game_preview_menu> mPreviews{};
            u64 mPicturesDrawn = 0;
            math::vec2 mRectMin = math::vec2(0.0f);
            math::vec2 mRectSize = math::vec2(1.0f);
            game_view_status mStatus = game_view_status::NO_SCENE;
            bool mMouseToGame = false;      // the last frame asked ImGui to leave the mouse to the engine
            bool mKeyboardToGame = false;   // the last frame asked ImGui to leave the keyboard to the engine
            bool mFocusTaken = false;       // the last frame lost the focus while the game held the cursor
            bool mHoldPicture = false;   // a Model tab owns extraction this frame
            bool mDrawnSinceUpdate = false; // draw_contents ran since the last update()
            bool mGameHadInput = false;     // update() found that the game had the panel's input
            bool mShowSaveWarned = false;
            bool mHoverToGame = false;      // only the focus took a held mouse: a hover is still the game's
            bool mPictureHeld = false;      // the last frame's picture had a button down that began on it
            bool mPressedReleased = false;  // that button went down while the editor had the game's mouse

        public:
            game_panel();
            ~game_panel() override;

            /// <summary>Flips and remembers the same preference from the tab bar and its menu.</summary>
            void toggle_show_on_play(editor_context &context);

            /// <summary>Opens the shape menu even on a Game tab too narrow for its dropdown.</summary>
            void request_previews();

        public:
            /// <summary>
            /// The body begins at the window's edges and never scrolls (kit::panel_shell::set_flush,
            /// set_scrollable): the picture fills the panel.
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// Behind another tab, the picture's place and size are those it has once its tab shows.
            /// </summary>
            void skip_contents(editor_context &context, const kit::panel_shell &shell) override;

            /// <summary>
            /// Runs every frame, open or not, before the panels draw. Gives the window's cursor back to the editor
            /// (cursor mode NORMAL) when play leaves PLAYING or the game stops getting the panel's input (see the
            /// header comment); a game's cursor mode stays while the game has the input. Empties the GAME surface
            /// when no game runs (editing) or when the panel was not drawn since the last update().
            /// </summary>
            void update(editor_context &context) override;

            /// <summary>
            /// What the last frame the panel drew found to show.
            /// </summary>
            [[nodiscard]] game_view_status status() const noexcept {
                return mStatus;
            }

            /// <summary>
            /// Frames in which the panel showed the game picture: the game camera's, or the game UI's alone when no
            /// camera shows the game. Stays 0 where no ImGui renderer exists to show it (headless, the null device).
            /// </summary>
            [[nodiscard]] u64 pictures_drawn() const noexcept {
                return mPicturesDrawn;
            }

            /// <summary>
            /// Frames for which the game camera's view was queued with the renderer; 0 without a renderer.
            /// </summary>
            [[nodiscard]] u64 views_submitted() const noexcept;

            /// <summary>
            /// The ImGui texture id of the picture (scene_picture::shown_texture): what the panel draws over its black
            /// backdrop while it shows the game picture (the game camera's, or the game UI's alone when no camera
            /// shows the game); 0 while there is none to draw (no ImGui renderer, no target).
            /// </summary>
            [[nodiscard]] u64 shown_texture() const noexcept;

            /// <summary>
            /// The picture's rectangle of the last frame (screen pixels).
            /// </summary>
            [[nodiscard]] const math::vec2 &rect_min() const noexcept {
                return mRectMin;
            }

            [[nodiscard]] const math::vec2 &rect_size() const noexcept {
                return mRectSize;
            }

            /// <summary>
            /// True when the last frame left the mouse to the game: playing, cursor over the picture or the bars
            /// beside it, or a press that began there still held; wherever the cursor is while the game holds it and
            /// the panel has focus. Never after Shift+F1 or a pause took the mouse of a game that holds it, until a
            /// click on the picture.
            /// </summary>
            [[nodiscard]] bool routes_mouse_to_game() const noexcept {
                return mMouseToGame;
            }

            /// <summary>
            /// True when the last frame left the keyboard to the game (playing, panel focused).
            /// </summary>
            [[nodiscard]] bool routes_keyboard_to_game() const noexcept {
                return mKeyboardToGame;
            }
    };
}
