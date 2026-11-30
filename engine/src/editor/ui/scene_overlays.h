#pragma once

#include "conjure/editor/editor_camera.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/ui/gizmo_controller.h"

#include "conjure/core/math.h"
#include "conjure/core/math/ray.h"
#include "conjure/core/types.h"

#include <array>
#include <optional>
#include <span>
#include <string_view>

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
namespace conjure::renderer {
    struct render_stats;
}
#endif

// What the Scene view draws over its picture, as geometry and text (docs/design/04b_editor_widget_kit.md 3.16.3, the
// "Scene overlays" row): where a world point, a world segment, a selected entity's bounds or the game camera's frame
// land in the picture, the editor's grid (3.16.12: Grid, Bounds and Physics, code sweep F519), the view-axes disc's
// balls, the world point under the pointer, where the camera frame's label goes, and the stats and cursor chips'
// lines. Pure functions of matrices, cameras, rectangles and tokens: no ImGui, no editor context, nothing allocated
// (texts are written into the caller's buffers), so the panel draws them with the kit and the tests check them without
// a frame.
//
// Projections follow the editor camera's conventions (editor_camera.h): clip space from a clip-from-world matrix,
// normalised device y up, reverse-Z depth; the picture's top-left corner is normalised (-1, 1). A point at or behind a
// perspective camera's eye (clip w at or below PROJECTION_MIN_W) has no place in the picture.
//
// Private to conjure_editor_ui.

namespace conjure::editor::ui {

    /*-----------------------------------------------------------------------*/
    // Constants (pixels at 100 %, scaled as the kit's metrics are)

    /// <summary>
    /// The stats chip and the view-axes disc lie this far in from the picture's top corners (3.16.3: "at 12, 12",
    /// "top right 12").
    /// </summary>
    inline constexpr f32 SCENE_OVERLAY_INSET = 12.0f;

    /// <summary>
    /// The cursor chip and the play banner lie SCENE_OVERLAY_INSET in from the picture's sides and this far up from its
    /// bottom (3.16.3: "bottom left 12 / 10", "bottom right 12 / 10").
    /// </summary>
    inline constexpr f32 SCENE_OVERLAY_BOTTOM_INSET = 10.0f;

    /// <summary>
    /// The selection outline lies this far outside the selected entity's screen bounds (3.16.3: "4 px outside").
    /// </summary>
    inline constexpr f32 SELECTION_OUTLINE_GAP = 4.0f;

    /// <summary>
    /// The selection outline's corner radius at the mockup's rounding (3.16.3: "radius 7"); like the kit's radii it
    /// follows the theme's metrics.rounding (kit::MOCKUP_ROUNDING), so High contrast's corners are sharper.
    /// </summary>
    inline constexpr f32 SELECTION_OUTLINE_RADIUS = 7.0f;

    /// <summary>
    /// The most selected entities that get an outline in one frame: a selection of thousands draws the first ones
    /// (the gizmo and the Hierarchy still show the rest), so a frame's cost stays bounded.
    /// </summary>
    inline constexpr usize MAX_SELECTION_OUTLINES = 256;

    /// <summary>
    /// The most selected entities the outline looks at in one frame, outlined or not (a group or an empty has no
    /// bounds, a box behind the eye no place): a selection of thousands of them costs a bounded frame too, and the
    /// entities past it get no outline that frame.
    /// </summary>
    inline constexpr usize MAX_SELECTION_VISITS = MAX_SELECTION_OUTLINES * 4;

    /// <summary>
    /// The view-axes disc's diameter (3.16.3: "64 px"), filled with the overlay token.
    /// </summary>
    inline constexpr f32 VIEW_AXES_DIAMETER = 64.0f;

    /// <summary>
    /// How far a ball's centre lies from the disc's centre for an axis across the view: an axis that points at or away
    /// from the viewer is shorter, by the cosine of its angle to the view plane.
    /// </summary>
    inline constexpr f32 VIEW_AXES_REACH = 20.0f;

    /// <summary>
    /// The diameter of an axis's ball, which carries its letter in AXIS (AXIS_WIDGET_TEXT on the axis colour).
    /// </summary>
    inline constexpr f32 VIEW_AXES_BALL = 14.0f;

    /// <summary>
    /// The diameter of the dot an axis becomes when it points at or away from the viewer, where its ball would cover
    /// the disc's centre (the mockup's blue Z dot in a 2D view): no line, no letter.
    /// </summary>
    inline constexpr f32 VIEW_AXES_END_DOT = 8.0f;

    /// <summary>
    /// The width of the line from the disc's centre to a ball.
    /// </summary>
    inline constexpr f32 VIEW_AXES_LINE = 2.0f;

    /// <summary>
    /// The smallest clip w a point may have and still land in the picture (in front of a perspective camera's eye).
    /// </summary>
    inline constexpr f32 PROJECTION_MIN_W = 1.0e-6f;

    /// <summary>
    /// The largest characters one overlay line holds (a buffer of the caller's): far more than any line needs.
    /// </summary>
    inline constexpr usize OVERLAY_TEXT_CAPACITY = 64;

    /// <summary>
    /// The padding inside an overlay card (x across, y down), as kit::overlay_look gives it: CARD for the stats chip
    /// (3.16.3: "padding 8 10"), CHIP for the cursor chip ("padding 4 8").
    /// </summary>
    inline constexpr math::vec2 CARD_PADDING = math::vec2(10.0f, 8.0f);
    inline constexpr math::vec2 CHIP_PADDING = math::vec2(8.0f, 4.0f);

    /// <summary>
    /// The Scene view's overlays that compete for the picture's room, in the order of their claim: the play banner
    /// (play mode is never hidden), the view-axes disc, the stats chip, the cursor chip.
    /// </summary>
    enum class scene_overlay : u8 {
        PLAY_BANNER = 0,
        VIEW_AXES,
        STATS,
        CURSOR,
        COUNT
    };

    inline constexpr usize SCENE_OVERLAY_COUNT = static_cast<usize>(scene_overlay::COUNT);

    /// <summary>
    /// The most lines the Bounds or the Physics overlay is handed in one frame (editor/core/overlay_shapes.h), painted
    /// or cut away by the view alike: the rest of a huge scene's boxes and collision shapes are left out that frame
    /// (the stats chip says so), so its cost stays bounded however many of its lines the view cuts away.
    /// </summary>
    inline constexpr u32 MAX_OVERLAY_LINES = 16384;

    /*-----------------------------------------------------------------------*/
    // Projection

    /// <summary>
    /// Where a world point lands in the picture, in screen pixels; nullopt at or behind a perspective camera's eye, or
    /// for a matrix or point that gives no finite place.
    /// </summary>
    [[nodiscard]] std::optional<math::vec2> project_to_picture(
      const math::mat4 &clipFromWorld,
      const math::vec3 &point,
      const kit::rect &picture
    ) noexcept;

    /// <summary>
    /// The screen rectangle a world box covers in the picture: the bounding rectangle of its eight corners; nullopt for
    /// a box that is not valid or has a corner without a place (behind the eye).
    /// </summary>
    [[nodiscard]] std::optional<kit::rect> screen_bounds(
      const math::aabb &bounds,
      const math::mat4 &clipFromWorld,
      const kit::rect &picture
    ) noexcept;

    /// <summary>
    /// Where a selection outline goes: its rectangle, SELECTION_OUTLINE_GAP outside the bounds with its stroke inside
    /// it (the stroke's outer edge on the rectangle's edge), its radius and its stroke's width (OVERLINE, 2 px).
    /// </summary>
    struct selection_outline {
        kit::rect area = {};
        f32 radius = 0.0f;
        f32 thickness = 0.0f;

        [[nodiscard]] bool operator==(const selection_outline &) const = default;
    };

    /// <summary>
    /// The outline around an entity's screen bounds at the tokens' scale and rounding, on whole pixels.
    /// </summary>
    [[nodiscard]] selection_outline outline_around(const kit::rect &bounds, const kit::token_set &tokens) noexcept;

    /// <summary>
    /// The part of a world segment the camera shows, in the picture's pixels: its ends after clip_segment cut it, and
    /// where along the segment each lies (0 at its start, 1 at its end), so a colour that changes along it follows.
    /// </summary>
    struct picture_segment {
        math::vec2 from = math::vec2(0.0f);
        math::vec2 to = math::vec2(0.0f);
        f32 fromAt = 0.0f;
        f32 toAt = 1.0f;
    };

    /// <summary>
    /// A world segment cut to what the camera shows, in clip space before the divide (so a segment that passes behind a
    /// perspective camera's eye keeps its part in front): clip w at least PROJECTION_MIN_W, between the near and far
    /// planes (reverse-Z: 0 to w) and inside the picture's four sides. Nullopt for a segment wholly outside, a matrix
    /// or an end that gives no finite place.
    /// </summary>
    [[nodiscard]] std::optional<picture_segment> clip_segment(
      const math::mat4 &clipFromWorld,
      const math::vec3 &from,
      const math::vec3 &to,
      const kit::rect &picture
    ) noexcept;

    /// <summary>
    /// False when a world box lies wholly outside one of the planes clip_segment cuts by (in front of a perspective
    /// eye, the near and far planes, the picture's four sides), so nothing in it can show; true otherwise, a box that
    /// passes by a corner of the view included (the test is conservative). False for a box that is not valid or not
    /// finite, or a matrix that gives no finite place.
    /// </summary>
    [[nodiscard]] bool box_in_view(const math::mat4 &clipFromWorld, const math::aabb &bounds) noexcept;

    /*-----------------------------------------------------------------------*/
    // The grid (3.16.12: the Scene view's Grid)

    /// <summary>
    /// The smallest cell the grid's finer lines may have, in pixels at 100 % (at the camera's target): the finer lines'
    /// step is the smallest power of ten whose cells are at least this big, the camera's scale step.
    /// </summary>
    inline constexpr f32 GRID_MIN_CELL = 12.0f;

    /// <summary>
    /// Cells at least this big (pixels at 100 %) show the finer lines whole; smaller ones fade them out towards
    /// GRID_MIN_CELL, so zooming out never pops a level of lines away at once.
    /// </summary>
    inline constexpr f32 GRID_FULL_CELL = 36.0f;

    /// <summary>
    /// Every this many finer lines one is a major line (gridMajor), the next power of ten.
    /// </summary>
    inline constexpr i64 GRID_MAJOR_EVERY = 10;

    /// <summary>
    /// The 3D grid fades with the distance from the eye, from this many times the camera's distance to its target
    /// (whole up to there) to GRID_FADE_END times it (gone).
    /// </summary>
    inline constexpr f32 GRID_FADE_START = 1.25f;
    inline constexpr f32 GRID_FADE_END = 4.0f;

    /// <summary>
    /// The 3D grid's finer lines reach at most this many of their cells from the point under the eye, fading out by
    /// then, so a camera close to the ground draws at most twice this many lines across.
    /// </summary>
    inline constexpr i64 GRID_MINOR_REACH = 50;

    /// <summary>
    /// The most lines a level of the grid draws along one axis: a finer level that would draw more is left out (a
    /// picture tens of thousands of pixels wide), and a major level, the grid.
    /// </summary>
    inline constexpr i64 GRID_MAX_LINES = 1024;

    /// <summary>
    /// The pieces the part of a 3D grid line the view shows is drawn in, each shaded from its ends' fade, so the fade
    /// follows the distance.
    /// </summary>
    inline constexpr u32 GRID_SEGMENTS = 8;

    /// <summary>
    /// An orthographic 3D view's grid fades as a perspective view of 60 degrees would that shows the same height at the
    /// target: from an eye this many times the orthographic height back from the target along the view (1 / (2 tan 30
    /// degrees)). Its own eye may lie anywhere along the view without changing the picture, and its zoom changes the
    /// height alone, never that distance.
    /// </summary>
    inline constexpr f32 GRID_ORTHOGRAPHIC_EYE = 0.8660254f;

    /// <summary>
    /// The plane the grid lies on: the 2D view's XY plane (z = 0, u along x and v along y) or the 3D view's ground,
    /// the XZ plane (y = 0, u along x and v along z).
    /// </summary>
    enum class grid_plane : u8 {
        XY = 0,
        XZ
    };

    /// <summary>
    /// One level of the grid's lines: lines of constant u at first[0] * step to last[0] * step, running along v from
    /// low.y to high.y, and lines of constant v at first[1] * step to last[1] * step, running along u from low.x to
    /// high.x. 'opacity' scales the level's colour; with a fadeEnd above zero each point also fades with its distance
    /// from the eye, whole up to fadeStart and gone from fadeEnd. A level whose first lies past its last has no lines.
    /// </summary>
    struct grid_level {
        f32 step = 0.0f;
        std::array<i64, 2> first = {0, 0};
        std::array<i64, 2> last = {-1, -1};
        math::vec2 low = math::vec2(0.0f);
        math::vec2 high = math::vec2(0.0f);
        f32 opacity = 1.0f;
        f32 fadeStart = 0.0f;
        f32 fadeEnd = 0.0f;

        /// <summary>
        /// The level's lines along one axis (0: constant u, 1: constant v); 0 when it has none.
        /// </summary>
        [[nodiscard]] i64 line_count(usize axis) const noexcept {
            return axis < first.size() && last[axis] >= first[axis] ? last[axis] - first[axis] + 1 : 0;
        }
    };

    /// <summary>
    /// The grid for one view: its plane, the eye the 3D grid fades from (an orthographic camera's at
    /// GRID_ORTHOGRAPHIC_EYE), the finer lines (minor, in the theme's grid; those of its lines a major line covers are
    /// skipped) and the major lines (gridMajor, GRID_MAJOR_EVERY times as far apart).
    /// </summary>
    struct grid_layout {
        grid_plane plane = grid_plane::XY;
        math::vec3 eye = math::vec3(0.0f);
        grid_level minor = {};
        grid_level major = {};
    };

    /// <summary>
    /// The grid the editor camera shows in a picture. The finer lines' step is the smallest power of ten whose cells
    /// are GRID_MIN_CELL (at the tokens' scale) across at the camera's target, faded in up to GRID_FULL_CELL. 2D: the
    /// XY plane, the lines spanning what the picture shows of it (where the picture's corners meet the plane), unfaded.
    /// 3D: the ground, the lines spanning the part of it within GRID_FADE_END times the camera's distance to its target
    /// from the eye, fading with the distance, the finer ones within GRID_MINOR_REACH cells. An orthographic 3D camera
    /// fades from an eye GRID_ORTHOGRAPHIC_EYE times its height back from its target along its view, so its grid
    /// follows its zoom as a perspective camera's follows its distance. Nullopt for an empty picture, a camera that
    /// gives no finite scale, or a ground that lies wholly beyond the fade.
    /// </summary>
    [[nodiscard]] std::optional<grid_layout> arrange_grid(
      const editor_camera &camera,
      bool twoD,
      const kit::rect &picture,
      const kit::token_set &tokens
    ) noexcept;

    /// <summary>
    /// The world point at (u, v) on a grid plane: (u, v, 0) on XY, (u, 0, v) on XZ.
    /// </summary>
    [[nodiscard]] math::vec3 grid_point(grid_plane plane, f32 u, f32 v) noexcept;

    /// <summary>
    /// How opaque a level's line is at a world point: its opacity, times its fade with the distance from 'eye' (linear
    /// from 1 at fadeStart to 0 at fadeEnd) where it fades. Between 0 and 1.
    /// </summary>
    [[nodiscard]] f32 grid_opacity(const grid_level &level, const math::vec3 &eye, const math::vec3 &point) noexcept;

    /*-----------------------------------------------------------------------*/
    // The camera frame's label

    /// <summary>
    /// Where the game camera's frame label of 'size' goes (3.16.12): above the top-left corner of 'frame' (the
    /// rectangle around the frame, screen pixels), 'gap' over it; where the frame's top lies too near the picture's top
    /// for that, inside the frame, 'gap' in from that corner. A frame corner left of the picture counts as 'gap' in
    /// from its left edge, one above its top as its top, and a corner too near the picture's right edge for the label
    /// moves left until the label ends 'gap' in from it. A place that meets one of 'taken' (the overlays shown this
    /// frame: the stats chip, the view-axes disc) moves 'gap' right of that overlay, else 'gap' below it. The place is
    /// wholly inside the picture and meets no taken rectangle, so the label and the overlays never cover each other at
    /// any width; nullopt where there is none (the label is left out that frame) and for a frame that does not reach
    /// into the picture.
    /// </summary>
    [[nodiscard]] std::optional<kit::rect> place_frame_label(
      const kit::rect &frame,
      const math::vec2 &size,
      f32 gap,
      std::span<const kit::rect> taken,
      const kit::rect &picture
    ) noexcept;

    /*-----------------------------------------------------------------------*/
    // Room for the overlays

    /// <summary>
    /// A padding or gap of an overlay (pixels at 100 %) at the tokens' scale, rounded to whole pixels as the kit's
    /// overlays round theirs.
    /// </summary>
    [[nodiscard]] math::vec2 overlay_px(const math::vec2 &base, const kit::token_set &tokens) noexcept;

    /// <summary>
    /// The rectangle an overlay card or anchored banner of these spans takes at its anchor: kit::arrange_overlay with
    /// 'padding' and 'lineGap' (at the tokens' scale already: overlay_px, kit::banner_padding), placed by
    /// kit::place_overlay. What the kit's container will draw, known before it is drawn.
    /// </summary>
    [[nodiscard]] kit::rect overlay_bounds(
      std::span<const kit::overlay_span> spans,
      const math::vec2 &padding,
      f32 lineGap,
      const kit::overlay_anchor &anchor,
      const kit::text_metrics &metrics,
      const kit::token_set &tokens
    );

    /// <summary>
    /// Which overlays show: each wanted one (a rectangle) in scene_overlay order, when it lies wholly inside the
    /// picture and meets none shown before it. An overlay past the picture's edge would push its window's content past
    /// the window (a scrollbar, and the wheel scrolling instead of zooming), and one over another would hide it.
    /// </summary>
    [[nodiscard]] std::array<bool, SCENE_OVERLAY_COUNT> choose_overlays(
      std::span<const std::optional<kit::rect>, SCENE_OVERLAY_COUNT> wanted,
      const kit::rect &picture
    ) noexcept;

    /*-----------------------------------------------------------------------*/
    // The view-axes disc

    /// <summary>
    /// One axis of the disc: where its ball's centre lies, how much it points at the viewer (the z of its direction in
    /// view space: 1 at the viewer, -1 away), and whether it is seen end on (a dot at the centre instead of a ball).
    /// </summary>
    struct view_axis {
        gizmo_axis axis = gizmo_axis::X;
        math::vec2 tip = math::vec2(0.0f);
        f32 towardViewer = 0.0f;
        bool endOn = false;
    };

    /// <summary>
    /// The disc at its place, its axes and the order to draw them in (farthest from the viewer first, so the nearest
    /// ball lies on top).
    /// </summary>
    struct view_axes_layout {
        kit::rect disc = {};
        math::vec2 centre = math::vec2(0.0f);
        f32 ball = 0.0f;
        f32 endDot = 0.0f;
        f32 line = 0.0f;
        std::array<view_axis, 3> axes = {};
        std::array<u8, 3> drawOrder = {0, 1, 2};
    };

    /// <summary>
    /// The disc in the picture's top-right corner, SCENE_OVERLAY_INSET in, and each world axis's ball turned by the
    /// view's rotation ('viewFromWorld', the camera's view matrix): x to the right, y up the screen. An axis whose
    /// ball would lie within the end dot's radius of the centre is seen end on. Sizes at the tokens' scale, the disc's
    /// corner on whole pixels.
    /// </summary>
    [[nodiscard]] view_axes_layout arrange_view_axes(
      const math::mat4 &viewFromWorld,
      const kit::rect &picture,
      const kit::token_set &tokens
    ) noexcept;

    /// <summary>
    /// The world direction of an axis (X (1, 0, 0), Y (0, 1, 0), Z (0, 0, 1)).
    /// </summary>
    [[nodiscard]] math::vec3 axis_direction(gizmo_axis axis) noexcept;

    /// <summary>
    /// The letter on an axis's ball: "X", "Y", "Z".
    /// </summary>
    [[nodiscard]] std::string_view axis_letter(gizmo_axis axis) noexcept;

    /// <summary>
    /// Where a camera at 'position' looking at 'target' goes to look along an axis from its positive side at the same
    /// distance (at least 1 unit), the target kept: a click on the axis's ball.
    /// </summary>
    [[nodiscard]] math::vec3 axis_view_position(
      const math::vec3 &position,
      const math::vec3 &target,
      gizmo_axis axis
    ) noexcept;

    /*-----------------------------------------------------------------------*/
    // The camera frame

    /// <summary>
    /// The four corners of an orthographic camera's view rectangle in the picture, in order around it (bottom left,
    /// bottom right, top right, top left of the camera's own view): its near plane unprojected through
    /// 'cameraWorldFromClip' and projected through the editor's 'clipFromWorld'. Nullopt when a corner has no place
    /// in the picture or a matrix gives no finite point.
    /// </summary>
    [[nodiscard]] std::optional<std::array<math::vec2, 4>> camera_frame(
      const math::mat4 &cameraWorldFromClip,
      const math::mat4 &clipFromWorld,
      const kit::rect &picture
    ) noexcept;

    /// <summary>
    /// The rectangle four corners make when they lie on one (within a hundredth of a pixel): a frame seen straight on,
    /// drawn with the painter's crisp dashed outline. Nullopt otherwise (a frame the projection turned).
    /// </summary>
    [[nodiscard]] std::optional<kit::rect> axis_aligned_frame(std::span<const math::vec2, 4> corners) noexcept;

    /*-----------------------------------------------------------------------*/
    // The point under the pointer

    /// <summary>
    /// Where a ray meets the plane through 'planePoint' with normal 'planeNormal', in front of its origin; nullopt for
    /// a ray along the plane, one that meets it behind its origin, or one that gives no finite point. The cursor chip's
    /// world point: the 2D view's plane through the camera's target, the 3D view's ground (y = 0).
    /// </summary>
    [[nodiscard]] std::optional<math::vec3> ray_plane_point(
      const math::ray &ray,
      const math::vec3 &planePoint,
      const math::vec3 &planeNormal
    ) noexcept;

    /*-----------------------------------------------------------------------*/
    // The renderer's numbers

    /// <summary>
    /// The Scene view's own share of the renderer's last frame, as the stats chip shows it: the GPU time of its passes
    /// where a GPU measured them, and its draw calls where the renderer drew it. Neither is ever made up: a value the
    /// renderer did not measure or count is empty, and its text is left out.
    /// </summary>
    struct picture_frame_stats {
        std::optional<f32> gpuMilliseconds = std::nullopt;
        std::optional<u32> drawCalls = std::nullopt;

        [[nodiscard]] bool operator==(const picture_frame_stats &) const = default;
    };

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    /// <summary>
    /// The numbers of the view rendered into 'target' (a render target's packed id; 0, the picture without a target,
    /// has none) in the renderer's last frame (render_stats::view_of, 02_renderer.md): its draw calls, and the GPU
    /// time of its passes only where a GPU measured them (view_stats::gpuTimed, never on the null device, in a
    /// Distribution build or before the first timings resolve). Both empty when no view was rendered there.
    /// </summary>
    [[nodiscard]] picture_frame_stats picture_frame_stats_of(const renderer::render_stats &stats, u64 target) noexcept;
#endif

    /*-----------------------------------------------------------------------*/
    // Texts

    /// <summary>
    /// The cursor chip's text: "cursor x, y" in the 2D view, "cursor x, y, z" in 3D, two decimals each, a value that
    /// rounds to zero written 0.00 (never -0.00). Written into 'buffer' (cut at its size); returns the text.
    /// </summary>
    [[nodiscard]] std::string_view format_cursor(std::span<char> buffer, const math::vec3 &point, bool twoD) noexcept;

    /// <summary>
    /// The 2D view's zoom after the cursor chip's point (the mockup's "zoom 100%", with the house style's space before
    /// the unit): 'zoom' a ratio (1 is 100 %, editor_camera::orthographic_zoom) as "zoom <percent> %", a whole percent
    /// from 1 % up ("zoom 250 %"), below it two decimals at most ("zoom 0.5 %"), and "zoom <0.01 %" for less. Empty
    /// for a zoom that is not a positive finite number (no zoom to show). Written into 'buffer'; returns the text.
    /// </summary>
    [[nodiscard]] std::string_view format_zoom(std::span<char> buffer, f32 zoom) noexcept;

    /// <summary>
    /// The stats chip's first line while playing or paused: "frame <simulation frame> sim <simulation time, two
    /// decimals> s". Written into 'buffer'; returns the text.
    /// </summary>
    [[nodiscard]] std::string_view format_simulation(std::span<char> buffer, u64 frame, f64 seconds) noexcept;

    /// <summary>
    /// "cpu <milliseconds, two decimals> ms". Written into 'buffer'; returns the text.
    /// </summary>
    [[nodiscard]] std::string_view format_cpu(std::span<char> buffer, f32 milliseconds) noexcept;

    /// <summary>
    /// "gpu <milliseconds, two decimals> ms", after the cpu on the stats chip's line. Written into 'buffer'; returns
    /// the text.
    /// </summary>
    [[nodiscard]] std::string_view format_gpu(std::span<char> buffer, f32 milliseconds) noexcept;

    /// <summary>
    /// "<label> <count>" ("sprites 66", "entities 67"). Written into 'buffer'; returns the text.
    /// </summary>
    [[nodiscard]] std::string_view format_count(std::span<char> buffer, std::string_view label, u64 count) noexcept;

    /// <summary>
    /// The stats chip's line while the Bounds or Physics overlay is partial (more entities, lines or hulls than one
    /// frame draws): "some bounds left out", "some colliders left out" or "some bounds and colliders left out"; empty
    /// while both are whole.
    /// </summary>
    [[nodiscard]] std::string_view partial_overlays_text(bool boundsPartial, bool collidersPartial) noexcept;

    /// <summary>
    /// The play banner's pin count, "<count> persisted". Written into 'buffer'; returns the text.
    /// </summary>
    [[nodiscard]] std::string_view format_persisted(std::span<char> buffer, usize count) noexcept;

    /// <summary>
    /// The camera frame's label: "<name>, orthographic <height> units" (the height in its shortest form up to two
    /// decimals: "10", "7.5"), or "Camera, ..." for an empty name. Written into 'buffer'; a name too long for it is cut
    /// at a character boundary and ends in the ellipsis, so the height and "units" stay whole. Returns the text.
    /// </summary>
    [[nodiscard]] std::string_view format_camera_label(
      std::span<char> buffer,
      std::string_view name,
      f32 orthographicHeight
    ) noexcept;
}
