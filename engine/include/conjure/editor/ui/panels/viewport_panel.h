#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/ui/editor_panel.h"
#include "conjure/editor/ui/gizmo_controller.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// The Scene panel (docs/design/04_editor.md 3.8, 3.9, 3.10, 3.14; registry name "viewport", so a saved layout keeps
// it), drawn with the widget kit alone (04b 3.16.3, the "View-options strip" and "Scene overlays" rows): the 32 px
// options strip, then the scene through the editor camera, drawn into an off-screen target the size of the picture and
// shown with kit::picture (code sweep F104), with the input surface over it: the gizmo for the selection, click picking
// through view.pick, right-drag look, middle-drag pan and wheel zoom of the editor camera. The picture, the pick ray
// and the gizmo all use the editor camera and the picture's rectangle, so what is clicked is what is seen. The gizmo's
// tools (operation, space, snapping) are driven from the workspace's toolbar through gizmo(); Q, W, E and R pick the
// operation (Select, Move, Rotate, Scale) while the panel is focused or hovered, no text field has the keyboard and
// no gizmo drag is open. A click picks in every tool, Select included (it draws no handles). With Select a press
// picks nothing yet: let go where it was, it is a click; moved past ImGui's drag threshold it draws a box from where
// it began, also over an object, and letting go selects what the box takes in the user's style
// (editor_user_settings::boxSelection, editor/core/box_select.h; #381). Shift adds to the selection, Ctrl switches
// each entity taken, both as held on letting go. While the box is drawn, the outlines are those of the selection it
// would make. It stops at the picture's edge and goes on when the pointer leaves the panel; Escape, another
// application taking the keyboard, another scene or the panel being hidden give it up with the selection as it was.
// Over a gizmo handle the left button is the gizmo's, while the wheel, F and a right or middle drag still move the
// camera. In 3D, Alt with left or right drag orbits the last visible focus or the current target. Without Alt,
// right turns in place, WASD and E/Q fly, Shift boosts and the wheel sets speed. A drag continues outside the
// picture. A right click without navigation opens the shared object
// menu on release, or offers creation at the asset drop point on a miss.
//
// The options strip holds the controls whose features exist, each an icon with its name in its tooltip, but the first,
// which says 2D or 3D, the view it is in: the 2D and Orthographic toggles (view.set_mode; the 3D camera's projection,
// view.set_camera), Shaded (an icon button with a dropdown arrow, whose menu chooses the Scene view's shading mode, Lit
// or Ambient occlusion, through view.set_debug_view; its accessible name and tooltip name the mode, and the picture is
// drawn in it, apply_debug_view), and the Grid, Bounds, Physics, Icons, Gizmos and Info toggles
// (view.debug_draw). Fly speed sits before Grid. F focuses and sets the orbit point. Grid, Bounds and Physics are
// the editor's overlays (04b 3.16.12, code sweep F519), painted into this panel alone with the kit,
// so the Game view, no screenshot (the editor camera's included) and no exported game show them: Grid draws the theme's
// grid and gridMajor lines behind the scene (2D on the XY plane at the camera's scale step, 3D on the ground fading
// with the distance from the eye, an orthographic eye's as a perspective one showing the same height would), Bounds
// each entity's world bounds (muted, a selected one's in the accent), Physics each body's collision shape as the
// physics world builds it (in script, a trigger's dashed, a convex collider's hull, a character's capsule), each only
// where the view may show it; while either leaves shapes out (more than a frame draws) the stats card says so in a line
// of its own, shown with Info off too (that line alone), so a missing shape is never silent. The Scene picture alone
// outlines the silhouettes of the selection, grouping each selected subtree. Selection and box preview ring
// each selected icon, leaving just the ring with Icons off. A loading mesh or sprite can have a fallback box.
// Over the picture are the orthographic camera's frame and name, the view-axes disc (click a ball to turn in 3D,
// centre dot to reverse, triangle for View Options) and, with Info on, the stats card (frame, time, CPU and GPU time
// of this view's passes where a GPU timed them and the draw calls the renderer recorded for it, the scene's sprites and
// entities) and the cursor chip (the world point under the pointer, and in 2D the view's zoom: 100 % at the height
// view.set_mode 2d sets). While playing or paused the play outline frames the picture, drawn last so it is closed on
// all four sides above the picture, the marks, the gizmo and every overlay; no banner is shown. With Gizmos off the
// transform gizmo and the game camera's frame are not drawn (a gizmo drag in progress ends with its transaction); the
// selection outline still is.
//
// The picture is submitted in update(), before any panel draws, every frame the panel is open, also while its tab is
// hidden behind another one: the editor camera's view is then always the first view the renderer draws (after a
// screenshot's), so the per-view state the renderer keeps by view index (auto-exposure history, the shadow atlas's
// importance, measured from the first view) never passes to the Game panel's camera and back when the user switches
// tabs. Without a window there is no ImGui renderer: the view is still drawn when a renderer exists (tests on the null
// device), and nothing is shown. Without a current kit context (no editor layer) the panel draws nothing and counts as
// hidden.

namespace conjure::renderer {
    struct render_view;
}

namespace conjure::editor {
    class convex_hull_cache;
    class scene_view_items;
}

namespace conjure::editor::ui {

    struct box_drag;
    struct scene_navigation;
    class light_handles;
    class scene_picture;
    class viewport_outlines;
    class viewport_particles;

    class CONJURE_API viewport_panel final : public editor_panel {
        friend class editor_workspace;
        friend class prefab_screen;

        public:
            // The kit keys of the panel's widgets (the frame record and the tests find them by these).
            static constexpr std::string_view STRIP_KEY = "options";
            static constexpr std::string_view TWO_D_KEY = "2d";
            static constexpr std::string_view ORTHOGRAPHIC_KEY = "orthographic";
            static constexpr std::string_view SHADED_KEY = "shaded";
            static constexpr std::string_view SHADED_MENU_KEY = "shaded_menu";
            static constexpr std::string_view LIT_ITEM = "Lit";
            static constexpr std::string_view AMBIENT_OCCLUSION_ITEM = "Ambient occlusion";
            static constexpr std::string_view GRID_KEY = "grid";
            static constexpr std::string_view BOUNDS_KEY = "bounds";
            static constexpr std::string_view PHYSICS_KEY = "physics";
            static constexpr std::string_view ICONS_KEY = "icons";
            static constexpr std::string_view GIZMOS_KEY = "gizmos";
            static constexpr std::string_view INFO_KEY = "info";
            static constexpr std::string_view SPEED_KEY = "fly.speed";
            static constexpr std::string_view PICTURE_KEY = "picture";
            static constexpr std::string_view SURFACE_KEY = "surface";
            static constexpr std::string_view STATS_KEY = "stats";
            static constexpr std::string_view CURSOR_KEY = "cursor";
            static constexpr std::string_view VIEW_AXES_KEY = "view_axes";
            static constexpr std::string_view CAMERA_FRAME_KEY = "camera_frame";
            static constexpr std::string_view NO_SCENE_KEY = "no_scene";
            static constexpr std::string_view SELECTION_BOX_KEY = "selection_box";

            /// <summary>
            /// How many frames the stats chip's CPU time averages over (half a second at 60 Hz), so it reads steadily.
            /// </summary>
            static constexpr usize CPU_FRAMES = 30;

            /// <summary>
            /// The longest camera frame label kept between the frame's drawing and its placement among the overlays, in
            /// bytes (the overlays' text capacity: format_camera_label cuts a longer name with an ellipsis).
            /// </summary>
            static constexpr usize CAMERA_LABEL_CAPACITY = 64;

        private:
            /// <summary>
            /// Right flies (pans in 2D), middle pans, Alt with left or right orbits.
            /// </summary>
            enum class camera_drag : u8 {
                NONE = 0,
                RIGHT_BUTTON,
                ORBIT,
                MIDDLE_BUTTON
            };

            /// <summary>
            /// The right button's press that may still turn out to be a click, which opens the menu.
            /// </summary>
            struct right_press {
                math::vec2 point = math::vec2(0.0f);
                bool closesPopup = false;       // pressed beside an open menu, which goes with the press
                bool released = false;          // let go in the last frame, before the picture could be hovered
            };

            gizmo_controller mGizmo = {};
            std::unique_ptr<scene_navigation> mNavigation{};
            std::unique_ptr<scene_view_items> mItems{};
            std::unique_ptr<light_handles> mLightHandles{};
            bool mGameKeys = false;
            bool mNavigationKeys = false;
            // The off-screen picture (engine/src/editor/ui/scene_picture.h); it dies with the panel, which the
            // editor layer destroys before the renderer goes.
            std::unique_ptr<scene_picture> mPicture{};
            // The Scene picture's selection and the marks still to draw over it (viewport_panel.cpp).
            std::unique_ptr<viewport_outlines> mSelection{};
            std::unique_ptr<viewport_particles> mParticles{};
            // The convex colliders' hulls the Physics overlay draws (engine/src/editor/core/overlay_shapes.h), built
            // once each.
            std::unique_ptr<convex_hull_cache> mHulls{};
            // The Select tool's press over the picture, until it is let go or given up (viewport_panel.cpp).
            std::unique_ptr<box_drag> mBox{};
            u64 mBoxGathers = 0;
            u64 mPicturesDrawn = 0;
            core::uuid mScriptHit = {};
            f32 mIconScale = 1.0f;
            math::vec2 mRectMin = math::vec2(0.0f);
            math::vec2 mRectSize = math::vec2(1.0f);
            u32 mPicks = 0;
            u32 mOutlines = 0;                  // selection boxes drawn over the last picture
            u32 mOutlineVisits = 0;             // selected entities considered for those boxes
            u32 mGridLines = 0;                 // grid lines drawn in the last frame
            u32 mBoundsDrawn = 0;               // entities whose bounds the last frame drew
            u32 mCollidersDrawn = 0;            // collision shapes the last frame drew
            u32 mObjectShapesDrawn = 0;         // lights and cameras whose shapes the last frame drew
            bool mBoundsPartial = false;        // the last frame's Bounds left entities out (overlay_walk::complete)
            bool mCollidersPartial = false;     // the last frame's Physics left shapes out
            bool mObjectShapesPartial = false;  // the last frame left lights' or cameras' shapes out
            std::vector<usize> mSelectedMarks = {};     // the icons this frame draws over the gizmo
            std::vector<core::uuid> mRinged = {};       // selected icon owners, sorted for bounds exclusion
            bool mExposureSaveWarned = false;
            bool mOptionsSaveWarned = false;
            bool mWorkspaceShortcuts = false;
            bool mSceneKeys = false;           // this draw gave the workspace F2 and Del for the Scene
            std::optional<right_press> mRightPress = std::nullopt;
            scene_moment mMenuMoment = {};
            core::uuid mMenuTarget = {};
            math::vec3 mMenuPosition = math::vec3(0.0f);
            bool mMenuSupported = false;
            kit::rect mMenuAnchor = {};
            bool mMenuOpen = false;
            bool mRequestRename = false;
            bool mRequestReveal = false;
            camera_drag mCameraDrag = camera_drag::NONE;    // pressed over the picture, held until released
            std::optional<math::vec3> mCursorPoint = std::nullopt;     // the world point under the pointer, last frame
            // The camera frame's label and the frame's corners in the picture, written where the frame is drawn (under
            // the gizmo) and placed with the overlays, once they have claimed their room.
            std::array<char, CAMERA_LABEL_CAPACITY> mCameraLabel = {};
            usize mCameraLabelLength = 0;
            std::array<math::vec2, 4> mCameraFrameCorners = {};
            bool mCameraFrame = false;          // the game camera's frame was drawn in the last frame
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            bool mHoldPicture = false;          // a Model tab owns extraction this frame
#endif
            bool mDrawnSinceUpdate = false;     // draw_contents ran since the last update()
            bool mShown = false;                // the window was visible in the last frame (decided in update())
            bool mSurfaceActive = false;        // the input surface held the mouse in the last frame

        public:
            viewport_panel();
            ~viewport_panel() override;

        public:
            void draw_contents(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// Begins the window flush and fixed (panel_shell::set_flush, set_scrollable(false)): the options strip
            /// and the picture fill the panel to its edges (3.16.3), and the wheel is the camera's, never a scroll.
            /// </summary>
            void decorate(editor_context &context, kit::panel_shell &shell) override;

            /// <summary>
            /// Runs every frame, open or not, before the panels draw. Ends a gizmo drag (and its undo
            /// transaction) when the window was not visible in the last frame: a docked tab switched away or a
            /// closed panel cannot finish the drag itself. Queues the editor camera's picture for this frame, in the
            /// editor context's shading mode (current_shading_mode), while the panel is open and has been laid out
            /// once.
            /// </summary>
            void update(editor_context &context) override;

            /// <summary>Release a Scene pointer and finish any speed change before the workspace closes.</summary>
            void end_navigation(editor_context &context);

            /// <summary>
            /// The gizmo of this panel: the workspace's toolbar sets its operation, space and snapping.
            /// </summary>
            [[nodiscard]] gizmo_controller &gizmo() noexcept {
                return mGizmo;
            }

            /// <summary>
            /// The picture's rectangle of the last frame (screen pixels): below the options strip, to the window's
            /// bottom.
            /// </summary>
            [[nodiscard]] const math::vec2 &rect_min() const noexcept {
                return mRectMin;
            }

            [[nodiscard]] const math::vec2 &rect_size() const noexcept {
                return mRectSize;
            }

            [[nodiscard]] u32 pick_count() const noexcept {
                return mPicks;
            }

            /// <summary>
            /// Frames in which the panel showed the scene through the editor camera; stays 0 where no ImGui
            /// renderer exists to show it (headless, the null device).
            /// </summary>
            [[nodiscard]] u64 pictures_drawn() const noexcept {
                return mPicturesDrawn;
            }

            /// <summary>
            /// Frames for which the editor camera's view was queued with the renderer; 0 without a renderer.
            /// </summary>
            [[nodiscard]] u64 views_submitted() const noexcept;

            /// <summary>
            /// True when the window was visible in the frame before the last update() (an open panel whose tab
            /// is behind another one is not).
            /// </summary>
            [[nodiscard]] bool is_shown() const noexcept {
                return mShown;
            }

            /// <summary>
            /// The selection boxes drawn over the last picture, excluding silhouettes drawn into it.
            /// </summary>
            [[nodiscard]] u32 outline_count() const noexcept {
                return mOutlines;
            }

            /// <summary>
            /// The selected entities considered for boxes over the last picture, at most MAX_SELECTION_VISITS
            /// (scene_overlays.h). The silhouettes in the picture cover the whole selection.
            /// </summary>
            [[nodiscard]] u32 outline_visits() const noexcept {
                return mOutlineVisits;
            }

            /// <summary>
            /// The ImGui texture id the picture is shown with this frame (scene_picture::shown_texture): what
            /// kit::picture draws; 0 while there is none to draw (no ImGui renderer, no target yet).
            /// </summary>
            [[nodiscard]] u64 shown_texture() const noexcept;

            /// <summary>
            /// The world point the cursor chip showed in the last frame: where the pointer's ray met the 2D view's
            /// plane or the 3D view's ground; nullopt while Info was off (no cursor chip), the pointer was off the
            /// picture or met neither.
            /// </summary>
            [[nodiscard]] const std::optional<math::vec3> &cursor_point() const noexcept {
                return mCursorPoint;
            }

            /// <summary>
            /// True when the last frame drew the game camera's frame (an orthographic camera whose view lies in front
            /// of the editor camera).
            /// </summary>
            [[nodiscard]] bool camera_frame_drawn() const noexcept {
                return mCameraFrame;
            }

            /// <summary>
            /// The grid lines the last frame drew (Grid, with a scene): 0 with the flag off.
            /// </summary>
            [[nodiscard]] u32 grid_lines_drawn() const noexcept {
                return mGridLines;
            }

            /// <summary>
            /// The entities whose bounds the last frame drew whole (Bounds): 0 with the flag off.
            /// </summary>
            [[nodiscard]] u32 bounds_drawn() const noexcept {
                return mBoundsDrawn;
            }

            /// <summary>
            /// The bodies and characters whose collision shapes the last frame drew whole (Physics): 0 with the flag
            /// off.
            /// </summary>
            [[nodiscard]] u32 colliders_drawn() const noexcept {
                return mCollidersDrawn;
            }

            /// <summary>
            /// The lights and cameras whose shapes the last frame drew whole (Icons): 0 with the flag off.
            /// </summary>
            [[nodiscard]] u32 object_shapes_drawn() const noexcept {
                return mObjectShapesDrawn;
            }

            /// <summary>
            /// True while a box is drawn: a press with the Select tool that has moved, not yet let go.
            /// </summary>
            [[nodiscard]] bool is_drawing_box() const noexcept;

            /// <summary>
            /// Counts candidate gathers at the start of a drag, on preview refreshes, and on release. An ordinary
            /// preview reuses its candidates when only the pointer moves. A precise preview queries them again.
            /// </summary>
            [[nodiscard]] u64 box_gathers() const noexcept {
                return mBoxGathers;
            }

            /// <summary>
            /// Picks at a viewport position (0..1) and updates the selection; public so tests drive it.
            /// </summary>
            void pick_at(editor_context &context, const math::vec2 &viewportUv, bool additive);

        private:
            void project_marks(editor_context &context);
            void find_script_target(editor_context &context);
            void draw_scene_tools(editor_context &context, const kit::rect &picture);
            void clear_picture_input(editor_context &context);
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            void prepare_outline(editor_context &context, renderer::render_view &view);
#endif
            void draw_options_strip(editor_context &context, kit::rect &strip);
            void draw_shading_menu(editor_context &context);
            void draw_view_options(editor_context &context, const kit::rect &disc, bool twoD);
            bool slide_icon_size(u32 &size, const kit::rect &track, f32 start, f32 end);
            void draw_grid(editor_context &context, const kit::rect &picture);
            void draw_scene_marks(editor_context &context, const kit::rect &picture);
            void draw_scene_icon(const kit::rect &picture, usize mark, bool selected, bool show) const;
            void draw_selected_icons(editor_context &context, const kit::rect &picture);

            /// <summary>
            /// What each light reaches and each camera sees, around its icon and in the icon's colour: faint, and at
            /// full strength for a selected one. A point light's shows only then.
            /// </summary>
            void draw_object_shapes(editor_context &context, const kit::rect &picture);

            /// <summary>
            /// True for a selected entity, or one the box being drawn would select.
            /// </summary>
            [[nodiscard]] bool shows_selected(editor_context &context, const core::uuid &guid) const;
            void draw_editor_overlays(editor_context &context, const kit::rect &picture);
            [[nodiscard]] bool draw_gizmo(editor_context &context);
            [[nodiscard]] bool shows_light_handles(editor_context &context) const;
            [[nodiscard]] bool draw_light_handles(editor_context &context, const kit::rect &picture, bool canPress);
            [[nodiscard]] std::optional<math::vec2> update_box(editor_context &context, const kit::rect &picture);
            void finish_box(editor_context &context);
            void draw_box(const kit::rect &picture);
            void draw_camera_frame(editor_context &context, const kit::rect &picture);
            void draw_camera_label(const kit::rect &picture, std::span<const kit::rect> taken);
            void draw_overlays(editor_context &context, const kit::rect &picture, bool hovered);
            void draw_view_axes(editor_context &context, const kit::rect &picture);
            [[nodiscard]] std::optional<core::uuid> pick_target(
              editor_context &context, const math::vec2 &uv, bool projected = false
            );
            [[nodiscard]] std::optional<math::vec2> context_click(editor_context &context, bool hovered);
            void update_context_menu(editor_context &context, bool hovered);
            void handle_tool_shortcuts();
            void handle_camera_input(editor_context &context, bool hovered, bool surfaceActive);
            void begin_orbit(editor_context &context, bool right);
    };
}
