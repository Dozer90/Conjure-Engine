#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"

#include "kit/support/kit_test_support.h"

#include "editor/ui/scene_overlays.h"

#include "conjure/core/math.h"
#include "conjure/core/math/ray.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/ui/gizmo_controller.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// editor/ui/scene_overlays.h (04b 3.16.3, the "Scene overlays" row): the geometry and texts the Scene view draws over
// its picture, without a frame: projection into the picture, the selection outline 4 px outside a box's screen bounds
// at radius 7 and 2 px, the view-axes disc 64 px at the top right 12 px in, the game camera's frame, the point under
// the pointer, the chips' lines, the room the overlays claim in the picture, and the editor's overlays (3.16.12):
// segments cut to the view, the grid's steps, stretch and fade, and the place of the camera frame's label.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    constexpr f32 TOLERANCE = 1.0e-3f;

    [[nodiscard]] bool close(const math::vec2 &actual, const math::vec2 &expected, f32 tolerance = TOLERANCE) noexcept {
        return std::abs(actual.x - expected.x) <= tolerance && std::abs(actual.y - expected.y) <= tolerance;
    }

    [[nodiscard]] bool close(const kit::rect &actual, const kit::rect &expected, f32 tolerance = TOLERANCE) noexcept {
        return close(actual.min, expected.min, tolerance) && close(actual.max, expected.max, tolerance);
    }

    /// <summary>
    /// An upright frame's corners in camera_frame's order: bottom left, bottom right, top right, top left.
    /// </summary>
    [[nodiscard]] std::array<math::vec2, 4> corners_of(const kit::rect &frame) noexcept {
        return {math::vec2(frame.min.x, frame.max.y), frame.max, math::vec2(frame.max.x, frame.min.y), frame.min};
    }

    [[nodiscard]] f32 from_line(const math::vec2 &point, const math::vec2 &start, const math::vec2 &end) noexcept {
        const math::vec2 along = end - start;
        const f32 length = glm::dot(along, along);
        const f32 at = length > 0.0f ? std::clamp(glm::dot(point - start, along) / length, 0.0f, 1.0f) : 0.0f;
        return glm::length(point - (start + along * at));
    }

    /// <summary>
    /// How far a frame's lines pass from an area: 0 for one that runs through it.
    /// </summary>
    [[nodiscard]] f32 from_frame(const kit::rect &area, std::span<const math::vec2, 4> frame) noexcept {
        const std::array<math::vec2, 4> around = corners_of(area);
        f32 nearest = std::numeric_limits<f32>::max();
        for (usize index = 0; index < frame.size(); ++index) {
            const math::vec2 &start = frame[index];
            const math::vec2 &end = frame[(index + 1) % frame.size()];
            // In steps under a pixel: a line that crosses the area has a point in it.
            const int steps = 1 + static_cast<int>(glm::length(end - start) * 2.0f);
            for (int step = 0; step <= steps; ++step) {
                const math::vec2 point = start + (end - start) * (static_cast<f32>(step) / static_cast<f32>(steps));
                const math::vec2 inside = glm::clamp(point, area.min, area.max);
                nearest = std::min(nearest, glm::length(point - inside));
            }
            for (const math::vec2 &corner : around) {
                nearest = std::min(nearest, from_line(corner, start, end));
            }
        }
        return nearest;
    }

    /// <summary>
    /// The 2D view's camera: orthographic, 10 units high, at (0, 0, 10) looking down -z at the origin.
    /// </summary>
    [[nodiscard]] editor_camera two_d_camera() {
        editor_camera camera = {};
        camera.set_orthographic(true);
        camera.set_orthographic_height(10.0f);
        camera.set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        return camera;
    }

    [[nodiscard]] math::mat4 clip_from_world(const editor_camera &camera, const kit::rect &picture) {
        return camera.projection_matrix(picture.width() / picture.height()) * camera.view_matrix();
    }

    [[nodiscard]] kit::token_set tokens_of(std::string_view theme, f32 scale) {
        return kit::make_token_set(kit_test::builtin(theme), scale);
    }
}

TEST_SUITE("editor/ui/scene_overlays") {

    TEST_CASE("scene_overlays - a world point lands where the editor camera shows it, nowhere behind the eye") {
        // A 200 x 100 picture at (10, 20): the 2D camera shows 20 x 10 units, so a unit is 10 pixels.
        const kit::rect picture = kit::rect::at(math::vec2(10.0f, 20.0f), math::vec2(200.0f, 100.0f));
        const math::mat4 clipFromWorld = clip_from_world(two_d_camera(), picture);
        const std::optional<math::vec2> origin = project_to_picture(clipFromWorld, math::vec3(0.0f), picture);
        REQUIRE(origin.has_value());
        CHECK(close(*origin, math::vec2(110.0f, 70.0f)));
        // y up in the world is up the picture; the top-right corner of the view.
        const math::vec3 topRight(10.0f, 5.0f, 0.0f);
        const std::optional<math::vec2> corner = project_to_picture(clipFromWorld, topRight, picture);
        REQUIRE(corner.has_value());
        CHECK(close(*corner, math::vec2(210.0f, 20.0f)));

        // A perspective camera: in front of it a point has a place, at or behind its eye none.
        editor_camera perspective = {};
        perspective.set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        const math::mat4 perspectiveClip = clip_from_world(perspective, picture);
        CHECK(project_to_picture(perspectiveClip, math::vec3(0.0f), picture).has_value());
        CHECK_FALSE(project_to_picture(perspectiveClip, math::vec3(0.0f, 0.0f, 10.0f), picture).has_value());
        CHECK_FALSE(project_to_picture(perspectiveClip, math::vec3(0.0f, 0.0f, 20.0f), picture).has_value());
        // A point that is not finite has no place.
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        CHECK_FALSE(project_to_picture(clipFromWorld, math::vec3(nan, 0.0f, 0.0f), picture).has_value());
    }

    TEST_CASE("scene_overlays - a box's screen bounds cover its eight corners, none for an invalid box or one behind") {
        const kit::rect picture = kit::rect::at(math::vec2(10.0f, 20.0f), math::vec2(200.0f, 100.0f));
        const math::mat4 clipFromWorld = clip_from_world(two_d_camera(), picture);
        // A 4 x 4 sprite at the origin, as the Scene view's tests use: 40 x 40 pixels about the picture's centre.
        const math::aabb sprite{math::vec3(-2.0f, -2.0f, 0.0f), math::vec3(2.0f, 2.0f, 0.0f)};
        const std::optional<kit::rect> covered = screen_bounds(sprite, clipFromWorld, picture);
        REQUIRE(covered.has_value());
        CHECK(close(*covered, kit::rect{math::vec2(90.0f, 50.0f), math::vec2(130.0f, 90.0f)}));
        // An empty (invalid) box has none.
        CHECK_FALSE(screen_bounds(math::aabb{}, clipFromWorld, picture).has_value());
        // A box reaching behind a perspective camera's eye has none: its corners there have no place.
        editor_camera perspective = {};
        perspective.set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        const math::aabb through{math::vec3(-1.0f, -1.0f, -1.0f), math::vec3(1.0f, 1.0f, 12.0f)};
        CHECK_FALSE(screen_bounds(through, clip_from_world(perspective, picture), picture).has_value());
    }

    TEST_CASE("outline_around - 4 px outside the bounds, 2 px of stroke, radius 7 at the theme's rounding and scale") {
        const kit::rect bounds{math::vec2(100.2f, 100.0f), math::vec2(139.6f, 130.0f)};
        // Midnight at 100 %: the mockup's numbers, the rectangle on whole pixels around the bounds.
        const selection_outline midnight = outline_around(bounds, tokens_of("Midnight", 1.0f));
        CHECK(midnight.area == kit::rect{math::vec2(96.0f, 96.0f), math::vec2(144.0f, 134.0f)});
        CHECK(midnight.thickness == 2.0f);
        CHECK(midnight.radius == doctest::Approx(7.0f));
        // At 150 % every size grows.
        const selection_outline large = outline_around(bounds, tokens_of("Midnight", 1.5f));
        CHECK(large.area == kit::rect{math::vec2(94.0f, 94.0f), math::vec2(146.0f, 136.0f)});
        CHECK(large.thickness == 3.0f);
        CHECK(large.radius == doctest::Approx(10.5f));
        // High contrast rounds its corners at 2 where the mockup's are 5: sharper.
        const selection_outline sharp = outline_around(bounds, tokens_of("High contrast", 1.0f));
        CHECK(sharp.area == midnight.area);
        CHECK(sharp.radius == doctest::Approx(7.0f * 2.0f / 5.0f));
    }

    TEST_CASE("arrange_view_axes - 64 px at the top right 12 px in, X right and Y up in 2D with Z seen end on") {
        const kit::rect picture = kit::rect::at(math::vec2(263.0f, 130.0f), math::vec2(996.0f, 476.0f));
        const kit::token_set tokens = tokens_of("Midnight", 1.0f);
        const view_axes_layout layout = arrange_view_axes(two_d_camera().view_matrix(), picture, tokens);
        CHECK(layout.disc == kit::rect::at(math::vec2(1259.0f - 12.0f - 64.0f, 142.0f), math::vec2(64.0f, 64.0f)));
        CHECK(layout.centre == math::vec2(1215.0f, 174.0f));
        CHECK(layout.ball == 14.0f);
        CHECK(layout.endDot == 8.0f);
        CHECK(layout.line == 2.0f);
        const view_axis &x = layout.axes[0];
        const view_axis &y = layout.axes[1];
        const view_axis &z = layout.axes[2];
        CHECK(x.axis == gizmo_axis::X);
        CHECK(close(x.tip, layout.centre + math::vec2(VIEW_AXES_REACH, 0.0f)));
        CHECK_FALSE(x.endOn);
        CHECK(close(y.tip, layout.centre - math::vec2(0.0f, VIEW_AXES_REACH)));
        CHECK_FALSE(y.endOn);
        // Z points at the viewer: a dot at the centre, drawn last, on top.
        CHECK(z.endOn);
        CHECK(z.tip == layout.centre);
        CHECK(z.towardViewer == doctest::Approx(1.0f));
        CHECK(layout.drawOrder[2] == 2);
    }

    TEST_CASE("arrange_view_axes - a 3D view turns each axis by the camera, the farthest drawn first, sizes scale") {
        const kit::rect picture = kit::rect::at(math::vec2(0.0f, 0.0f), math::vec2(800.0f, 600.0f));
        // The editor camera's default place, (10, 10, 10) looking at the origin: every axis across the view.
        editor_camera camera = {};
        const view_axes_layout layout = arrange_view_axes(camera.view_matrix(), picture, tokens_of("Midnight", 1.0f));
        for (const view_axis &axis : layout.axes) {
            CAPTURE(to_string(axis.axis));
            CHECK_FALSE(axis.endOn);
            // Each axis's tip lies within the reach of the centre, inside the disc with its ball.
            const f32 reach = glm::length(axis.tip - layout.centre);
            CHECK(reach <= VIEW_AXES_REACH + TOLERANCE);
            CHECK(reach + layout.ball * 0.5f <= layout.disc.width() * 0.5f);
        }
        // Y points up the screen; X to the right and down, Z to the left and down.
        CHECK(layout.axes[1].tip.y < layout.centre.y);
        CHECK(layout.axes[0].tip.x > layout.centre.x);
        CHECK(layout.axes[2].tip.x < layout.centre.x);
        // All three point a little towards the viewer from this octant, equally: their order is stable.
        CHECK(layout.axes[0].towardViewer == doctest::Approx(layout.axes[1].towardViewer));
        // Looking along -X from +X (Y up): X is end on, Z points left.
        const kit::token_set tokens = tokens_of("Midnight", 1.0f);
        editor_camera side = {};
        side.set_look_at(math::vec3(10.0f, 0.0f, 0.0f), math::vec3(0.0f));
        const view_axes_layout fromSide = arrange_view_axes(side.view_matrix(), picture, tokens);
        CHECK(fromSide.axes[0].endOn);
        CHECK(close(fromSide.axes[2].tip, fromSide.centre - math::vec2(VIEW_AXES_REACH, 0.0f)));
        // Looking from -Z: Z points away, drawn first, under the others; X points left.
        editor_camera behind = {};
        behind.set_look_at(math::vec3(0.0f, 0.0f, -10.0f), math::vec3(0.0f));
        const view_axes_layout fromBehind = arrange_view_axes(behind.view_matrix(), picture, tokens);
        CHECK(fromBehind.axes[2].endOn);
        CHECK(fromBehind.drawOrder[0] == 2);
        CHECK(close(fromBehind.axes[0].tip, fromBehind.centre - math::vec2(VIEW_AXES_REACH, 0.0f)));
        // At 150 %: a 96 px disc 18 px in, the reach and the balls in proportion.
        const kit::token_set largeTokens = tokens_of("Midnight", 1.5f);
        const view_axes_layout large = arrange_view_axes(two_d_camera().view_matrix(), picture, largeTokens);
        CHECK(large.disc == kit::rect::at(math::vec2(800.0f - 18.0f - 96.0f, 18.0f), math::vec2(96.0f, 96.0f)));
        CHECK(large.ball == 21.0f);
        CHECK(large.endDot == 12.0f);
        CHECK(large.line == 3.0f);
        CHECK(close(large.axes[0].tip, large.centre + math::vec2(VIEW_AXES_REACH * 1.5f, 0.0f)));
    }

    TEST_CASE("scene_overlays - axis directions, letters and the place a ball's click sends the camera to") {
        CHECK(axis_direction(gizmo_axis::X) == math::vec3(1.0f, 0.0f, 0.0f));
        CHECK(axis_direction(gizmo_axis::Y) == math::vec3(0.0f, 1.0f, 0.0f));
        CHECK(axis_direction(gizmo_axis::Z) == math::vec3(0.0f, 0.0f, 1.0f));
        CHECK(axis_letter(gizmo_axis::X) == "X");
        CHECK(axis_letter(gizmo_axis::Y) == "Y");
        CHECK(axis_letter(gizmo_axis::Z) == "Z");
        // The same distance from the target, along the axis from its positive side; the target kept.
        const math::vec3 target(1.0f, 2.0f, 3.0f);
        const math::vec3 position = axis_view_position(target + math::vec3(3.0f, 4.0f, 0.0f), target, gizmo_axis::Y);
        CHECK(position.x == doctest::Approx(1.0f));
        CHECK(position.y == doctest::Approx(7.0f));
        CHECK(position.z == doctest::Approx(3.0f));
        // A camera on its target still moves a unit away, so the view has a direction.
        const math::vec3 away = axis_view_position(target, target, gizmo_axis::X);
        CHECK(away.x == doctest::Approx(2.0f));
    }

    TEST_CASE("camera_frame - an orthographic camera's view in the picture, a rectangle when seen straight on") {
        const kit::rect picture = kit::rect::at(math::vec2(0.0f, 0.0f), math::vec2(400.0f, 200.0f));
        // The editor's 2D camera, 20 units high over 200 pixels: 10 pixels a unit, the origin at (200, 100).
        editor_camera editor = two_d_camera();
        editor.set_orthographic_height(20.0f);
        // A game camera 10 units high at 2:1 sees 20 x 10 units about (2, 1).
        editor_camera game = two_d_camera();
        game.set_look_at(math::vec3(2.0f, 1.0f, 10.0f), math::vec3(2.0f, 1.0f, 0.0f));
        const math::mat4 gameClip = game.projection_matrix(2.0f) * game.view_matrix();
        const std::optional<std::array<math::vec2, 4>> corners =
          camera_frame(glm::inverse(gameClip), clip_from_world(editor, picture), picture);
        REQUIRE(corners.has_value());
        // Its own bottom left, bottom right, top right, top left.
        CHECK(close((*corners)[0], math::vec2(120.0f, 140.0f), 0.01f));
        CHECK(close((*corners)[1], math::vec2(320.0f, 140.0f), 0.01f));
        CHECK(close((*corners)[2], math::vec2(320.0f, 40.0f), 0.01f));
        CHECK(close((*corners)[3], math::vec2(120.0f, 40.0f), 0.01f));
        const std::optional<kit::rect> frame = axis_aligned_frame(*corners);
        REQUIRE(frame.has_value());
        CHECK(close(*frame, kit::rect{math::vec2(120.0f, 40.0f), math::vec2(320.0f, 140.0f)}, 0.01f));

        // Turned a quarter about the view, it is still a rectangle; turned an eighth, no longer.
        const std::array<math::vec2, 4> quarter = {
            math::vec2(10.0f, 10.0f), math::vec2(10.0f, 50.0f), math::vec2(90.0f, 50.0f), math::vec2(90.0f, 10.0f),
        };
        const kit::rect upright{math::vec2(10.0f), math::vec2(90.0f, 50.0f)};
        CHECK(axis_aligned_frame(quarter) == std::optional<kit::rect>(upright));
        const std::array<math::vec2, 4> eighth = {
            math::vec2(50.0f, 10.0f), math::vec2(90.0f, 50.0f), math::vec2(50.0f, 90.0f), math::vec2(10.0f, 50.0f),
        };
        CHECK_FALSE(axis_aligned_frame(eighth).has_value());

        // Behind a perspective editor camera's eye the frame has no place.
        editor_camera perspective = {};
        perspective.set_look_at(math::vec3(0.0f, 0.0f, -5.0f), math::vec3(0.0f, 0.0f, -20.0f));
        CHECK_FALSE(camera_frame(glm::inverse(gameClip), clip_from_world(perspective, picture), picture).has_value());
        // A matrix that gives no finite point has none either.
        CHECK_FALSE(camera_frame(math::mat4(0.0f), clip_from_world(editor, picture), picture).has_value());
    }

    TEST_CASE("ray_plane_point - where a ray meets a plane in front of it, nowhere along it or behind it") {
        const math::ray down{math::vec3(1.0f, 2.0f, 10.0f), math::vec3(0.0f, 0.0f, -1.0f)};
        const std::optional<math::vec3> met = ray_plane_point(down, math::vec3(0.0f), math::vec3(0.0f, 0.0f, 1.0f));
        REQUIRE(met.has_value());
        CHECK(*met == math::vec3(1.0f, 2.0f, 0.0f));
        // The ground plane, met from above at an angle.
        const math::ray slant{math::vec3(0.0f, 4.0f, 0.0f), glm::normalize(math::vec3(1.0f, -1.0f, 0.0f))};
        const std::optional<math::vec3> ground = ray_plane_point(slant, math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f));
        REQUIRE(ground.has_value());
        CHECK(ground->x == doctest::Approx(4.0f));
        CHECK(ground->y == doctest::Approx(0.0f).epsilon(1.0e-5));
        // Along the plane, or away from it: no point.
        const math::ray along{math::vec3(0.0f, 1.0f, 0.0f), math::vec3(1.0f, 0.0f, 0.0f)};
        CHECK_FALSE(ray_plane_point(along, math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f)).has_value());
        const math::ray up{math::vec3(0.0f, 1.0f, 0.0f), math::vec3(0.0f, 1.0f, 0.0f)};
        CHECK_FALSE(ray_plane_point(up, math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f)).has_value());
    }

    TEST_CASE("scene_overlays - the chips' lines, two decimals, never -0.00, cut at the buffer") {
        std::array<char, OVERLAY_TEXT_CAPACITY> buffer = {};
        CHECK(format_cursor(buffer, math::vec3(-1.25f, 0.75f, 3.0f), true) == "cursor -1.25, 0.75");
        CHECK(format_cursor(buffer, math::vec3(-1.25f, 0.0f, 0.5f), false) == "cursor -1.25, 0.00, 0.50");
        CHECK(format_cursor(buffer, math::vec3(-0.001f, -0.0f, 0.0f), true) == "cursor 0.00, 0.00");
        // -0.005f is the float -0.00499999988, which rounds to zero at two decimals: 0.00, never -0.00. The next float
        // away from zero rounds to -0.01.
        CHECK(format_cursor(buffer, math::vec3(-0.005f, 0.005f, -0.005f), false) == "cursor 0.00, 0.00, 0.00");
        const f32 past = std::nextafter(-0.005f, -1.0f);
        CHECK(format_cursor(buffer, math::vec3(past, 0.0f, 0.0f), true) == "cursor -0.01, 0.00");
        CHECK(format_simulation(buffer, 1284, 21.4) == "frame 1284 sim 21.40 s");
        CHECK(format_simulation(buffer, 0, std::numeric_limits<f64>::quiet_NaN()) == "frame 0 sim 0.00 s");
        CHECK(format_cpu(buffer, 1.214f) == "cpu 1.21 ms");
        CHECK(format_cpu(buffer, -3.0f) == "cpu 0.00 ms");
        CHECK(format_gpu(buffer, 0.384f) == "gpu 0.38 ms");
        CHECK(format_gpu(buffer, -1.0f) == "gpu 0.00 ms");
        CHECK(format_gpu(buffer, std::numeric_limits<f32>::infinity()) == "gpu 0.00 ms");
        CHECK(format_count(buffer, "draw calls", 3) == "draw calls 3");
        CHECK(format_count(buffer, "sprites", 66) == "sprites 66");
        CHECK(format_count(buffer, "entities", 67) == "entities 67");
        // editor UX round 2, item 11: the play banner's "<count> persisted" (format_persisted) is gone with the banner.
        // editor UX round 2, item 9: the camera frame's label is the camera's name alone, "Camera" for an empty one.
        CHECK(format_camera_label(buffer, "Game camera") == "Game camera");
        CHECK(format_camera_label(buffer, "Main") == "Main");
        CHECK(format_camera_label(buffer, "") == "Camera");
        // A buffer too small keeps what fits.
        std::array<char, 8> small = {};
        CHECK(format_count(small, "entities", 67) == "entities");
    }

    TEST_CASE("regression - prelanding the chips' texts are written without allocating, a frame after another") {
        // std::format of a floating-point value allocates in MSVC's library: every steady frame of the Scene view
        // allocated once for each number with decimals its chips showed (cpu, the session's time, the cursor's point,
        // the zoom). They are written with std::to_chars now, as std::format writes them.
        std::array<char, OVERLAY_TEXT_CAPACITY> buffer = {};
        // A first call may set up the library's own state once.
        (void) format_cpu(buffer, 1.0f);
        (void) format_zoom(buffer, 0.5f);
        std::string_view text = {};
        CONJURE_CHECK_NO_ALLOCATIONS(text = format_cpu(buffer, 6.93f));
        CHECK(text == "cpu 6.93 ms");
        CONJURE_CHECK_NO_ALLOCATIONS(text = format_gpu(buffer, 0.015f));
        CHECK(text == "gpu 0.01 ms");
        CONJURE_CHECK_NO_ALLOCATIONS(text = format_simulation(buffer, 8, 0.0849));
        CHECK(text == "frame 8 sim 0.08 s");
        CONJURE_CHECK_NO_ALLOCATIONS(text = format_cursor(buffer, math::vec3(-1.25f, 0.756f, -0.004f), false));
        CHECK(text == "cursor -1.25, 0.76, 0.00");
        CONJURE_CHECK_NO_ALLOCATIONS(text = format_zoom(buffer, 1.0f));
        CHECK(text == "zoom 100 %");
        CONJURE_CHECK_NO_ALLOCATIONS(text = format_zoom(buffer, 0.005f));
        CHECK(text == "zoom 0.5 %");
        // editor UX round 2, item 9: the name alone, written without allocating.
        CONJURE_CHECK_NO_ALLOCATIONS(text = format_camera_label(buffer, "Main camera"));
        CHECK(text == "Main camera");
        const std::string longName(100, 'n');
        CONJURE_CHECK_NO_ALLOCATIONS(text = format_camera_label(buffer, longName));
        CHECK(text.ends_with("\xE2\x80\xA6"));
        // The largest float still reads whole, its decimals after it.
        std::array<char, 64> wide = {};
        CHECK(format_cpu(wide, std::numeric_limits<f32>::max()).ends_with(".00 ms"));
    }

    TEST_CASE("format_zoom - the 2D view's zoom as \"zoom 100 %\": whole from 1 %, two decimals below") {
        std::array<char, OVERLAY_TEXT_CAPACITY> buffer = {};
        CHECK(format_zoom(buffer, 1.0f) == "zoom 100 %");
        CHECK(format_zoom(buffer, 2.5f) == "zoom 250 %");
        CHECK(format_zoom(buffer, 0.25f) == "zoom 25 %");
        CHECK(format_zoom(buffer, 1000.0f) == "zoom 100000 %");
        // Rounded half away from zero (std::format alone rounds half to even: 12.5 % would read 12 %).
        CHECK(format_zoom(buffer, 1.0f / 0.9f) == "zoom 111 %");
        CHECK(format_zoom(buffer, 0.125f) == "zoom 13 %");
        CHECK(format_zoom(buffer, 0.01f) == "zoom 1 %");
        // Below 1 % two decimals at most, without the zeros that end them; below a hundredth of one, that it is less.
        CHECK(format_zoom(buffer, 0.006f) == "zoom 0.6 %");
        CHECK(format_zoom(buffer, 0.005f) == "zoom 0.5 %");
        CHECK(format_zoom(buffer, 0.0025f) == "zoom 0.25 %");
        CHECK(format_zoom(buffer, 0.001f) == "zoom 0.1 %");
        CHECK(format_zoom(buffer, 0.00001f) == "zoom <0.01 %");
        // No zoom to show: not a positive finite number.
        CHECK(format_zoom(buffer, 0.0f).empty());
        CHECK(format_zoom(buffer, -1.0f).empty());
        CHECK(format_zoom(buffer, std::numeric_limits<f32>::infinity()).empty());
        CHECK(format_zoom(buffer, std::numeric_limits<f32>::quiet_NaN()).empty());
        // A buffer too small keeps what fits.
        std::array<char, 6> small = {};
        CHECK(format_zoom(small, 1.0f) == "zoom 1");
    }

    TEST_CASE("regression - phase4b follow-8 a zoom from 0.5 % to under 1 % reads its decimals, never 1 %") {
        // The whole-percent form was chosen on the rounded percent: 0.5 % to 0.99 % read "zoom 1 %", while the header
        // promised two decimals below 1 %, and 0.005f passed only as it is 0.00499999989.
        std::array<char, OVERLAY_TEXT_CAPACITY> buffer = {};
        CHECK(format_zoom(buffer, 0.0050001f) == "zoom 0.5 %");
        CHECK(format_zoom(buffer, 0.0075f) == "zoom 0.75 %");
        CHECK(format_zoom(buffer, 10.0f / 1333.0f) == "zoom 0.75 %");
        CHECK(format_zoom(buffer, 10.0f / 2000.0f) == "zoom 0.5 %");
        CHECK(format_zoom(buffer, 10.0f / 1999.0f) == "zoom 0.5 %");
        // From 1 % on, whole.
        CHECK(format_zoom(buffer, 0.0101f) == "zoom 1 %");
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("picture_frame_stats_of - the picture's view's draw calls, and its GPU time only where a GPU timed it") {
        const renderer::render_target_id picture = renderer::render_target_id::from_u64(0x0000000100000004ull);
        const renderer::render_target_id other = renderer::render_target_id::from_u64(0x0000000200000009ull);
        renderer::render_stats stats = {};
        // No view rendered into the picture's target: nothing, also for no target at all.
        CHECK(picture_frame_stats_of(stats, picture.to_u64()) == picture_frame_stats{});
        CHECK(picture_frame_stats_of(stats, 0) == picture_frame_stats{});

        renderer::view_stats game = {};
        game.target = other;
        game.drawCalls = 9;
        game.gpuMilliseconds = 2.0f;
        game.gpuTimed = true;
        renderer::view_stats scene = {};
        scene.target = picture;
        scene.drawCalls = 3;
        scene.gpuMilliseconds = 0.38f;
        stats.views.push_back(game);
        stats.views.push_back(scene);
        // Counted but not timed (the null device, a Distribution build, timings not resolved yet): the draw calls
        // alone, never a GPU time of 0.
        const picture_frame_stats counted = picture_frame_stats_of(stats, picture.to_u64());
        REQUIRE(counted.drawCalls.has_value());
        CHECK(*counted.drawCalls == 3);
        CHECK_FALSE(counted.gpuMilliseconds.has_value());
        // Timed by a GPU: its own time, not the other view's.
        stats.views[1].gpuTimed = true;
        const picture_frame_stats timed = picture_frame_stats_of(stats, picture.to_u64());
        REQUIRE(timed.gpuMilliseconds.has_value());
        CHECK(*timed.gpuMilliseconds == doctest::Approx(0.38f));
        CHECK(*timed.drawCalls == 3);
        // A view of the swapchain (no target) is never the picture's, even for a picture without a target.
        renderer::view_stats swapchain = {};
        swapchain.drawCalls = 40;
        stats.views.push_back(swapchain);
        CHECK(picture_frame_stats_of(stats, 0) == picture_frame_stats{});
        // A time that is not a number is no measurement.
        stats.views[1].gpuMilliseconds = std::numeric_limits<f32>::quiet_NaN();
        CHECK_FALSE(picture_frame_stats_of(stats, picture.to_u64()).gpuMilliseconds.has_value());
    }
#endif

    TEST_CASE("format_camera_label - a name too long is cut whole characters at a time, then the ellipsis") {
        // editor UX round 2, item 9: the label is the name alone (no ", orthographic <height> units" tail to keep
        // whole); a name longer than the buffer is still cut whole characters at a time and ends in the ellipsis.
        std::array<char, OVERLAY_TEXT_CAPACITY> buffer = {};
        const std::string_view ellipsis = "\xE2\x80\xA6";
        // 80 letters: cut to the buffer, the ellipsis last.
        const std::string letters(80, 'n');
        const std::string_view cut = format_camera_label(buffer, letters);
        CAPTURE(cut);
        CHECK(cut.size() == buffer.size());
        CHECK(cut.starts_with("nnnn"));
        CHECK(cut.ends_with(ellipsis));
        CHECK(core::str::is_valid_utf8(cut));
        // 22 three-byte characters (66 bytes): never split inside one.
        std::string wide = {};
        for (int character = 0; character < 22; ++character) {
            wide += "\xE6\xBC\xA2";
        }
        const std::string_view wideCut = format_camera_label(buffer, wide);
        CAPTURE(wideCut);
        CHECK(core::str::is_valid_utf8(wideCut));
        CHECK(wideCut.size() <= buffer.size());
        CHECK(wideCut.ends_with(ellipsis));
        // Its kept part is whole characters, then the ellipsis.
        CHECK((wideCut.size() - ellipsis.size()) % 3 == 0);
        // A name that fits is whole, without an ellipsis; one that only just fits too.
        const std::string fits(buffer.size(), 'f');
        CHECK(format_camera_label(buffer, fits) == fits);
        const std::string over(buffer.size() + 1, 'f');
        const std::string kept(buffer.size() - ellipsis.size(), 'f');
        CHECK(format_camera_label(buffer, over) == kept + std::string(ellipsis));
        // A buffer too small for the ellipsis keeps the whole characters that fit.
        std::array<char, 2> tiny = {};
        const std::string_view tinyCut = format_camera_label(tiny, wide);
        CHECK(tinyCut.empty());
        CHECK(format_camera_label(tiny, "Main") == "Ma");
    }

    TEST_CASE("overlay_bounds - the rectangle the kit's card and banner draw, known before they are drawn") {
        kit_test::kit_test_frame frame(math::vec2(1000.0f, 600.0f));
        const kit::rect picture = kit::rect::at(math::vec2(100.0f, 50.0f), math::vec2(800.0f, 500.0f));
        const std::array<kit::overlay_span, 4> stats = {{
            {.text = "frame 1284 sim 21.40 s"},
            {.text = "cpu 1.21 ms", .lineBreak = true},
            {.text = "sprites 66", .lineBreak = true},
            {.text = "entities 67", .lineBreak = true},
        }};
        const std::array<kit::overlay_span, 2> banner = {{
            {.text = "Play mode: changes are discarded on Stop, except", .role = kit::type_role::CAPTION},
            {.text = "4 persisted", .icon = "persist.pin", .role = kit::type_role::CAPTION},
        }};
        for (const f32 scale : {1.0f, 1.5f}) {
            CAPTURE(scale);
            frame.kit().apply_theme(kit_test::builtin("Midnight"), scale);
            const kit::token_set &tokens = frame.kit().tokens();
            const kit::overlay_anchor top = {picture, kit::overlay_corner::TOP_LEFT, math::vec2(12.0f, 12.0f)};
            const kit::overlay_anchor bottom = {picture, kit::overlay_corner::BOTTOM_RIGHT, math::vec2(12.0f, 10.0f)};
            (void) frame.frame([&] {
                {
                    kit::overlay_card card("stats", {.anchor = top, .look = kit::overlay_look::CARD});
                    for (const kit::overlay_span &span : stats) {
                        card.span(span);
                    }
                }
                {
                    kit::overlay_card chip("chip", {.anchor = top, .look = kit::overlay_look::CHIP});
                    chip.span(stats[0]);
                }
                kit::banner play("banner", {.emphasis = kit::tone::PLAY, .anchor = bottom});
                for (const kit::overlay_span &span : banner) {
                    play.span(span);
                }
            });
            const kit::frame_record &record = frame.kit().record();
            REQUIRE(record.find("stats") != nullptr);
            REQUIRE(record.find("chip") != nullptr);
            REQUIRE(record.find("banner") != nullptr);
            const kit::rect card = overlay_bounds(
              stats,
              overlay_px(CARD_PADDING, tokens),
              std::round(kit::OVERLAY_LINE_GAP * tokens.scale),
              top,
              frame.kit().metrics(),
              tokens
            );
            CHECK(card == record.find("stats")->bounds);
            const kit::rect chip = overlay_bounds(
              std::span(stats.data(), 1),
              overlay_px(CHIP_PADDING, tokens),
              0.0f,
              top,
              frame.kit().metrics(),
              tokens
            );
            CHECK(chip == record.find("chip")->bounds);
            const kit::rect played = overlay_bounds(
              banner,
              kit::banner_padding(kit::tone::PLAY, tokens),
              0.0f,
              bottom,
              frame.kit().metrics(),
              tokens
            );
            CHECK(played == record.find("banner")->bounds);
            // The mockup's corners: the card 12 / 12 from the top left, the banner 12 / 10 from the bottom right.
            CHECK(card.min == picture.min + math::vec2(std::round(12.0f * scale)));
            CHECK(played.max == picture.max - math::vec2(std::round(12.0f * scale), std::round(10.0f * scale)));
        }
    }

    TEST_CASE("choose_overlays - in order of claim, each inside the picture and clear of those before it") {
        // editor UX round 2, item 11: three overlays claim the room (the play banner is gone): the view-axes disc,
        // the stats card, the cursor chip.
        const kit::rect picture = kit::rect::at(math::vec2(0.0f, 0.0f), math::vec2(400.0f, 300.0f));
        using wanted_set = std::array<std::optional<kit::rect>, SCENE_OVERLAY_COUNT>;
        static_assert(SCENE_OVERLAY_COUNT == 3);
        const kit::rect axes = kit::rect::at(math::vec2(324.0f, 12.0f), math::vec2(64.0f, 64.0f));
        const kit::rect stats = kit::rect::at(math::vec2(12.0f, 12.0f), math::vec2(174.0f, 89.0f));
        const kit::rect cursor = kit::rect::at(math::vec2(12.0f, 266.0f), math::vec2(120.0f, 24.0f));
        // A picture with room for all three shows them all.
        CHECK(choose_overlays(wanted_set{axes, stats, cursor}, picture) == std::array<bool, 3>{true, true, true});
        // One not wanted is not shown.
        CHECK(choose_overlays(wanted_set{axes, stats, std::nullopt}, picture) ==
          std::array<bool, 3>{true, true, false});
        // A stats card under the disc gives way to it; a cursor chip under a tall stats card gives way to the card.
        const kit::rect wideStats = kit::rect::at(math::vec2(12.0f, 12.0f), math::vec2(330.0f, 89.0f));
        CHECK(choose_overlays(wanted_set{axes, wideStats, cursor}, picture) == std::array<bool, 3>{true, false, true});
        const kit::rect tallStats = kit::rect::at(math::vec2(12.0f, 12.0f), math::vec2(174.0f, 270.0f));
        CHECK(choose_overlays(wanted_set{axes, tallStats, cursor}, picture) == std::array<bool, 3>{true, true, false});
        // Edges that touch do not meet.
        const kit::rect touching = kit::rect::at(math::vec2(12.0f, 101.0f), math::vec2(120.0f, 24.0f));
        CHECK(choose_overlays(wanted_set{std::nullopt, stats, touching}, picture) ==
          std::array<bool, 3>{false, true, true});
        // Past the picture's edge nothing shows: the disc in a picture too short for it.
        const kit::rect shortPicture = kit::rect::at(math::vec2(0.0f, 0.0f), math::vec2(400.0f, 60.0f));
        CHECK(choose_overlays(wanted_set{axes, std::nullopt, std::nullopt}, shortPicture) ==
          std::array<bool, 3>{false, false, false});
        // An empty rectangle is never shown.
        CHECK(choose_overlays(wanted_set{kit::rect{}, std::nullopt, std::nullopt}, picture) ==
          std::array<bool, 3>{false, false, false});
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // The editor's overlays (3.16.12: Grid, Bounds and Physics)

    TEST_CASE("clip_segment - a segment the camera shows whole lands where its ends project, at 0 and 1") {
        const kit::rect picture = kit::rect::at(math::vec2(10.0f, 20.0f), math::vec2(200.0f, 100.0f));
        const math::mat4 clipFromWorld = clip_from_world(two_d_camera(), picture);
        const std::optional<picture_segment> cut =
          clip_segment(clipFromWorld, math::vec3(-2.0f, 1.0f, 0.0f), math::vec3(3.0f, -1.0f, 0.0f), picture);
        REQUIRE(cut.has_value());
        CHECK(close(cut->from, math::vec2(90.0f, 60.0f)));
        CHECK(close(cut->to, math::vec2(140.0f, 80.0f)));
        CHECK(cut->fromAt == 0.0f);
        CHECK(cut->toAt == 1.0f);
        // An end that is not finite has no place.
        const f32 huge = std::numeric_limits<f32>::infinity();
        CHECK_FALSE(clip_segment(clipFromWorld, math::vec3(huge, 0.0f, 0.0f), math::vec3(0.0f), picture).has_value());
    }

    TEST_CASE("clip_segment - cut at the picture's sides, the near and far planes, and in front of a perspective eye") {
        const kit::rect picture = kit::rect::at(math::vec2(10.0f, 20.0f), math::vec2(200.0f, 100.0f));
        const math::mat4 flat = clip_from_world(two_d_camera(), picture);
        // Across the whole view and past it on both sides: cut at the left and right edges, a quarter in from each end.
        const std::optional<picture_segment> across =
          clip_segment(flat, math::vec3(-20.0f, 0.0f, 0.0f), math::vec3(20.0f, 0.0f, 0.0f), picture);
        REQUIRE(across.has_value());
        CHECK(close(across->from, math::vec2(10.0f, 70.0f)));
        CHECK(close(across->to, math::vec2(210.0f, 70.0f)));
        CHECK(across->fromAt == doctest::Approx(0.25f));
        CHECK(across->toAt == doctest::Approx(0.75f));
        // Wholly outside, above the view: nothing.
        const math::vec3 above(-5.0f, 6.0f, 0.0f);
        CHECK_FALSE(clip_segment(flat, above, math::vec3(5.0f, 8.0f, 0.0f), picture).has_value());
        // Behind the near plane of an orthographic camera (it looks down -z from z 10), and beyond its far plane.
        const math::vec3 behind(0.0f, 0.0f, 11.0f);
        CHECK_FALSE(clip_segment(flat, behind, math::vec3(1.0f, 0.0f, 12.0f), picture).has_value());
        editor_camera camera = two_d_camera();
        camera.set_planes(0.1f, 100.0f);
        const math::mat4 shallow = clip_from_world(camera, picture);
        const math::vec3 farAway(0.0f, 0.0f, -95.0f);
        CHECK_FALSE(clip_segment(shallow, farAway, math::vec3(1.0f, 0.0f, -99.0f), picture).has_value());
        // A perspective camera at (0, 0, 10) looking down -z: a segment from in front of it to behind it keeps the part
        // in front, which ends where it leaves the view's side, and never folds over to the other side.
        editor_camera eye = {};
        eye.set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        const math::mat4 perspective = clip_from_world(eye, picture);
        const std::optional<picture_segment> through =
          clip_segment(perspective, math::vec3(0.0f, 0.0f, 0.0f), math::vec3(0.0f, 0.0f, 20.0f), picture);
        REQUIRE(through.has_value());
        CHECK(close(through->from, picture.centre()));
        CHECK(through->toAt < 0.5f);
        const std::optional<picture_segment> slanted =
          clip_segment(perspective, math::vec3(1.0f, 0.0f, 0.0f), math::vec3(1.0f, 0.0f, 20.0f), picture);
        REQUIRE(slanted.has_value());
        CHECK(slanted->from.x > picture.centre().x);
        CHECK(slanted->to.x <= picture.max.x + TOLERANCE);
        CHECK(slanted->to.x > slanted->from.x);
        CHECK(slanted->toAt < 0.5f);
    }

    TEST_CASE("box_in_view - a box the view may show, none wholly past a side, behind the eye or out of the planes") {
        const kit::rect picture = kit::rect::at(math::vec2(10.0f, 20.0f), math::vec2(200.0f, 100.0f));
        // The 2D camera: 10 units high and 20 wide about the origin, looking down -z from z 10.
        const math::mat4 flat = clip_from_world(two_d_camera(), picture);
        const auto box = [](const math::vec3 &low, const math::vec3 &high) {
            return math::aabb{low, high};
        };
        CHECK(box_in_view(flat, box(math::vec3(-1.0f), math::vec3(1.0f))));
        // Across an edge, or bigger than the whole view: shown.
        CHECK(box_in_view(flat, box(math::vec3(9.0f, -1.0f, -1.0f), math::vec3(12.0f, 1.0f, 1.0f))));
        CHECK(box_in_view(flat, box(math::vec3(-100.0f), math::vec3(100.0f))));
        // Wholly past each side: not.
        CHECK_FALSE(box_in_view(flat, box(math::vec3(11.0f, -1.0f, -1.0f), math::vec3(12.0f, 1.0f, 1.0f))));
        CHECK_FALSE(box_in_view(flat, box(math::vec3(-12.0f, -1.0f, -1.0f), math::vec3(-11.0f, 1.0f, 1.0f))));
        CHECK_FALSE(box_in_view(flat, box(math::vec3(-1.0f, 6.0f, -1.0f), math::vec3(1.0f, 7.0f, 1.0f))));
        CHECK_FALSE(box_in_view(flat, box(math::vec3(-1.0f, -7.0f, -1.0f), math::vec3(1.0f, -6.0f, 1.0f))));
        // Behind the near plane (the camera at z 10 looks down -z).
        CHECK_FALSE(box_in_view(flat, box(math::vec3(-1.0f, -1.0f, 11.0f), math::vec3(1.0f, 1.0f, 12.0f))));
        // Behind a perspective eye: not, even where its corners would project inside the picture.
        editor_camera eye = {};
        eye.set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        const math::mat4 perspective = clip_from_world(eye, picture);
        CHECK(box_in_view(perspective, box(math::vec3(-1.0f), math::vec3(1.0f))));
        CHECK_FALSE(box_in_view(perspective, box(math::vec3(-1.0f, -1.0f, 20.0f), math::vec3(1.0f, 1.0f, 30.0f))));
        // A box that passes by a corner of the view is shown: the test is conservative.
        CHECK(box_in_view(flat, box(math::vec3(9.5f, 4.5f, -1.0f), math::vec3(11.0f, 6.0f, 1.0f))));
        // A box that is not valid or not finite has nothing to show.
        CHECK_FALSE(box_in_view(flat, math::aabb{}));
        const f32 huge = std::numeric_limits<f32>::infinity();
        CHECK_FALSE(box_in_view(flat, box(math::vec3(-huge), math::vec3(1.0f))));
    }

    TEST_CASE("partial_overlays_text - the stats chip's line while Bounds or Physics leaves shapes out") {
        CHECK(partial_overlays_text(false, false, false).empty());
        CHECK(partial_overlays_text(true, false, false) == "some bounds left out");
        CHECK(partial_overlays_text(false, true, false) == "some colliders left out");
        CHECK(partial_overlays_text(true, true, false) == "some bounds and colliders left out");
        CHECK(partial_overlays_text(false, false, true) == "some light and camera shapes left out");
        CHECK(partial_overlays_text(true, false, true) == "some overlay shapes left out");
        CHECK(partial_overlays_text(false, true, true) == "some overlay shapes left out");
    }

    TEST_CASE("arrange_grid - the 2D view at 100 %: 1 unit steps across what the picture shows, majors every 10") {
        // The Scene view's picture at 100 % (3.16.3): 996 x 476, the 2D camera 10 units high, so a unit is 47.6 px.
        const kit::rect picture = kit::rect::at(math::vec2(263.0f, 130.0f), math::vec2(996.0f, 476.0f));
        const kit::token_set tokens = tokens_of("Midnight", 1.0f);
        const std::optional<grid_layout> grid = arrange_grid(two_d_camera(), true, picture, tokens);
        REQUIRE(grid.has_value());
        CHECK(grid->plane == grid_plane::XY);
        CHECK(grid->minor.step == 1.0f);
        CHECK(grid->minor.opacity == 1.0f);
        CHECK(grid->major.step == 10.0f);
        CHECK(grid->major.opacity == 1.0f);
        // What the picture shows: 20.92 x 10 units about the origin.
        const f32 halfWidth = 5.0f * 996.0f / 476.0f;
        for (const grid_level *level : {&grid->minor, &grid->major}) {
            CHECK(level->low.x == doctest::Approx(-halfWidth));
            CHECK(level->high.x == doctest::Approx(halfWidth));
            CHECK(level->low.y == doctest::Approx(-5.0f));
            CHECK(level->high.y == doctest::Approx(5.0f));
            CHECK(level->fadeEnd == 0.0f);
        }
        // Every whole unit across (x -10 to 10) and up (the lines at y -5 and 5 lie on the picture's edges).
        CHECK(grid->minor.first[0] == -10);
        CHECK(grid->minor.last[0] == 10);
        CHECK(grid->minor.line_count(0) == 21);
        CHECK(grid->minor.first[1] == static_cast<i64>(std::ceil(grid->minor.low.y)));
        CHECK(grid->minor.last[1] == static_cast<i64>(std::floor(grid->minor.high.y)));
        CHECK(grid->minor.line_count(1) >= 9);
        CHECK(grid->minor.line_count(1) <= 11);
        CHECK(grid->major.first == std::array<i64, 2>{-1, 0});
        CHECK(grid->major.last == std::array<i64, 2>{1, 0});
        // Unfaded: every point has the level's opacity.
        CHECK(grid_opacity(grid->minor, grid->eye, math::vec3(1000.0f, 0.0f, 0.0f)) == 1.0f);
        // Panned, the lines follow what is shown.
        editor_camera panned = two_d_camera();
        panned.set_look_at(math::vec3(100.5f, -40.25f, 10.0f), math::vec3(100.5f, -40.25f, 0.0f));
        const std::optional<grid_layout> moved = arrange_grid(panned, true, picture, tokens);
        REQUIRE(moved.has_value());
        CHECK(moved->minor.first == std::array<i64, 2>{91, -45});
        CHECK(moved->minor.last == std::array<i64, 2>{110, -36});
        CHECK(moved->major.first == std::array<i64, 2>{10, -4});
        CHECK(moved->major.last == std::array<i64, 2>{11, -4});
    }

    TEST_CASE("arrange_grid - the camera's scale step: a power of ten 12 px across or more, faded in up to 36 px") {
        const kit::rect picture = kit::rect::at(math::vec2(0.0f, 0.0f), math::vec2(200.0f, 100.0f));
        const kit::token_set tokens = tokens_of("Midnight", 1.0f);
        struct expectation {
            f32 height = 10.0f;
            f32 step = 1.0f;
            f32 opacity = 1.0f;
        };
        // 100 px tall: a unit is 100 / height px.
        const std::array<expectation, 6> cases = {{
            {10.0f, 10.0f, 1.0f},       // a unit is 10 px, under 12: the next power of ten, 100 px cells
            {8.0f, 1.0f, (12.5f - 12.0f) / 24.0f},
            {4.0f, 1.0f, (25.0f - 12.0f) / 24.0f},
            {2.0f, 1.0f, 1.0f},         // 50 px cells
            {0.5f, 0.1f, (20.0f - 12.0f) / 24.0f},
            {0.05f, 0.01f, (20.0f - 12.0f) / 24.0f},
        }};
        for (const expectation &expected : cases) {
            CAPTURE(expected.height);
            editor_camera camera = two_d_camera();
            camera.set_orthographic_height(expected.height);
            const std::optional<grid_layout> grid = arrange_grid(camera, true, picture, tokens);
            REQUIRE(grid.has_value());
            CHECK(grid->minor.step == doctest::Approx(expected.step));
            CHECK(grid->major.step == doctest::Approx(expected.step * 10.0f));
            CHECK(grid->minor.opacity == doctest::Approx(expected.opacity));
            // Never a cell under 12 px, and a tenth of the step would be.
            const f32 unitsPerPixel = camera.world_units_per_pixel(100.0f);
            CHECK(grid->minor.step / unitsPerPixel >= 12.0f - TOLERANCE);
            CHECK(grid->minor.step * 0.1f / unitsPerPixel < 12.0f);
        }
        // At 150 % the smallest cell is 18 px: a height of 6 in 100 px (16.7 px a unit) steps to 10 there only.
        editor_camera camera = two_d_camera();
        camera.set_orthographic_height(6.0f);
        const std::optional<grid_layout> plain = arrange_grid(camera, true, picture, tokens);
        const std::optional<grid_layout> scaled = arrange_grid(camera, true, picture, tokens_of("Midnight", 1.5f));
        REQUIRE(plain.has_value());
        REQUIRE(scaled.has_value());
        CHECK(plain->minor.step == 1.0f);
        CHECK(scaled->minor.step == 10.0f);
    }

    TEST_CASE("arrange_grid - the 3D ground fades from 1.25 to 4 times the target's distance, minor lines in 50") {
        const kit::rect picture = kit::rect::at(math::vec2(0.0f, 0.0f), math::vec2(996.0f, 476.0f));
        const kit::token_set tokens = tokens_of("Midnight", 1.0f);
        editor_camera camera = {};
        camera.set_look_at(math::vec3(3.0f, 10.0f, 10.0f), math::vec3(3.0f, 0.0f, 0.0f));
        const std::optional<grid_layout> grid = arrange_grid(camera, false, picture, tokens);
        REQUIRE(grid.has_value());
        CHECK(grid->plane == grid_plane::XZ);
        CHECK(grid->eye == camera.position());
        const f32 distance = std::sqrt(200.0f);
        CHECK(grid->major.fadeStart == doctest::Approx(1.25f * distance));
        CHECK(grid->major.fadeEnd == doctest::Approx(4.0f * distance));
        // The step from the scale at the target, as in 2D.
        const f32 unitsPerPixel = camera.world_units_per_pixel(476.0f);
        CHECK(grid->minor.step / unitsPerPixel >= 12.0f);
        CHECK(grid->minor.step * 0.1f / unitsPerPixel < 12.0f);
        CHECK(grid->major.step == doctest::Approx(grid->minor.step * 10.0f));
        // The major lines span the ground within the fade's end of the eye: a square about the point under it.
        const f32 across = std::sqrt(grid->major.fadeEnd * grid->major.fadeEnd - 100.0f);
        CHECK(grid->major.low.x == doctest::Approx(3.0f - across));
        CHECK(grid->major.high.x == doctest::Approx(3.0f + across));
        CHECK(grid->major.low.y == doctest::Approx(10.0f - across));
        CHECK(grid->major.high.y == doctest::Approx(10.0f + across));
        // The finer lines within 50 of their cells, fading out by then.
        const f32 reach = 50.0f * grid->minor.step;
        const f32 minorEnd = std::min(grid->major.fadeEnd, std::sqrt(reach * reach + 100.0f));
        CHECK(grid->minor.fadeEnd == doctest::Approx(minorEnd));
        CHECK(grid->minor.fadeStart <= grid->major.fadeStart);
        for (usize axis = 0; axis < 2; ++axis) {
            CAPTURE(axis);
            CHECK(grid->minor.line_count(axis) <= 2 * GRID_MINOR_REACH + 1);
            CHECK(grid->minor.line_count(axis) > 0);
            CHECK(grid->major.line_count(axis) > 0);
        }
        // Whole near the eye, half way through the fade half, gone past its end.
        const math::vec3 below(3.0f, 0.0f, 10.0f);
        CHECK(grid_opacity(grid->major, grid->eye, below) == 1.0f);
        const f32 middle = (grid->major.fadeStart + grid->major.fadeEnd) * 0.5f;
        const math::vec3 halfway = below + math::vec3(std::sqrt(middle * middle - 100.0f), 0.0f, 0.0f);
        CHECK(grid_opacity(grid->major, grid->eye, halfway) == doctest::Approx(0.5f).epsilon(1.0e-3));
        const math::vec3 beyond = below + math::vec3(grid->major.fadeEnd, 0.0f, 0.0f);
        CHECK(grid_opacity(grid->major, grid->eye, beyond) == 0.0f);
        CHECK(grid_point(grid_plane::XZ, 2.0f, -3.0f) == math::vec3(2.0f, 0.0f, -3.0f));
        CHECK(grid_point(grid_plane::XY, 2.0f, -3.0f) == math::vec3(2.0f, -3.0f, 0.0f));
    }

    TEST_CASE("regression - prelanding scene-1 an orthographic 3D grid follows its zoom, not its eye's distance") {
        // The review: an orthographic 3D camera took its grid's reach and fade from its eye's distance, which its
        // wheel never changes. Zoomed out to a height of 400 the grid was a patch of axes about the eye's foot; zoomed
        // in to 0.1 the major level needed more than GRID_MAX_LINES lines and no grid was drawn at all. It fades now
        // as a perspective view showing the same height would, from an eye that far back along the view.
        const kit::rect picture = kit::rect::at(math::vec2(263.0f, 130.0f), math::vec2(996.0f, 476.0f));
        const kit::token_set tokens = tokens_of("Midnight", 1.0f);
        for (const f32 height : {0.1f, 0.3f, 3.0f, 10.0f, 400.0f, 1.0e5f}) {
            CAPTURE(height);
            editor_camera camera = {};
            camera.set_look_at(math::vec3(10.0f, 10.0f, 10.0f), math::vec3(0.0f));
            camera.set_orthographic(true);
            camera.set_orthographic_height(height);
            const std::optional<grid_layout> grid = arrange_grid(camera, false, picture, tokens);
            REQUIRE(grid.has_value());
            // The eye it fades from: GRID_ORTHOGRAPHIC_EYE times the height back from the target along the view.
            const f32 distance = height * GRID_ORTHOGRAPHIC_EYE;
            const math::vec3 eye = camera.target() - camera.forward() * distance;
            CHECK(glm::length(grid->eye - eye) <= 1.0e-4f * std::max(distance, 1.0f));
            CHECK(grid->major.fadeEnd == doctest::Approx(GRID_FADE_END * distance));
            // Both levels cover the target, where the picture's centre lies, with lines on either side of it.
            for (const grid_level *level : {&grid->minor, &grid->major}) {
                CHECK(level->low.x < 0.0f);
                CHECK(level->high.x > 0.0f);
                CHECK(level->low.y < 0.0f);
                CHECK(level->high.y > 0.0f);
            }
            CHECK(grid->minor.line_count(0) >= 2);
            CHECK(grid->minor.line_count(1) >= 2);
            CHECK(grid->major.line_count(0) >= 1);
            CHECK(grid->major.line_count(0) <= GRID_MAX_LINES);
            // The target's point of the ground shows whole, as a perspective view's does.
            CHECK(grid_opacity(grid->major, grid->eye, math::vec3(0.0f)) == 1.0f);
            // The picture shows `height` units: the ground the major lines span reaches past them.
            CHECK(grid->major.high.x - grid->major.low.x > height);
        }
        // Perspective is as before: from the eye itself, at its distance.
        editor_camera perspective = {};
        perspective.set_look_at(math::vec3(10.0f, 10.0f, 10.0f), math::vec3(0.0f));
        const std::optional<grid_layout> plain = arrange_grid(perspective, false, picture, tokens);
        REQUIRE(plain.has_value());
        CHECK(plain->eye == perspective.position());
        CHECK(plain->major.fadeEnd == doctest::Approx(GRID_FADE_END * std::sqrt(300.0f)));
        // The 2D view, orthographic too, keeps its own: what the picture shows of its plane, unfaded.
        const std::optional<grid_layout> flat = arrange_grid(two_d_camera(), true, picture, tokens);
        REQUIRE(flat.has_value());
        CHECK(flat->minor.fadeEnd == 0.0f);
        CHECK(flat->eye == two_d_camera().position());
    }

    TEST_CASE("arrange_grid - flying up 100 metres widens the ground step and keeps the grid in reach") {
        editor_camera camera = {};
        const auto picture = kit::rect::at(math::vec2(0.0f), math::vec2(800.0f, 600.0f));
        const auto tokens = tokens_of("Midnight", 1.0f);
        const auto initial = arrange_grid(camera, false, picture, tokens);
        REQUIRE(initial.has_value());
        CHECK(initial->minor.step == 1.0f);
        camera.fly({.axes = math::vec3(0.0f, 1.0f, 0.0f), .seconds = 0.1f, .speed = 1000.0f});
        const auto high = arrange_grid(camera, false, picture, tokens);
        REQUIRE(high.has_value());
        CHECK(high->minor.step == 10.0f);
        CHECK(high->major.fadeEnd == doctest::Approx(440.0f));
    }

    TEST_CASE("arrange_grid - an empty picture, an invisible plane and a high eye with ground in reach") {
        const kit::rect picture = kit::rect::at(math::vec2(0.0f, 0.0f), math::vec2(200.0f, 100.0f));
        const kit::token_set tokens = tokens_of("Midnight", 1.0f);
        CHECK_FALSE(arrange_grid(two_d_camera(), true, kit::rect{}, tokens).has_value());
        // A 2D camera behind the XY plane, looking away from it.
        editor_camera away = two_d_camera();
        away.set_look_at(math::vec3(0.0f, 0.0f, -10.0f), math::vec3(0.0f, 0.0f, -20.0f));
        CHECK_FALSE(arrange_grid(away, true, picture, tokens).has_value());
        // At a height of 50 the grid reaches 200 units, even with a target only 10 away.
        editor_camera high = {};
        high.set_look_at(math::vec3(0.0f, 50.0f, 10.0f), math::vec3(0.0f, 50.0f, 0.0f));
        CHECK(arrange_grid(high, false, picture, tokens).has_value());
        // The lowest ray in this view reaches the ground at 50 / sin(5 degrees), over 570 units away.
        editor_camera flat = high;
        flat.set_vertical_fov(math::radians(10.0f));
        CHECK_FALSE(arrange_grid(flat, false, picture, tokens).has_value());
        // Looking down at the ground from 50 up, it is there.
        high.set_look_at(math::vec3(0.0f, 50.0f, 1.0f), math::vec3(0.0f));
        CHECK(arrange_grid(high, false, picture, tokens).has_value());
    }

    TEST_CASE("place_frame_label - above the frame's corner where there is room, else inside it under its top") {
        const kit::rect picture = kit::rect::at(math::vec2(263.0f, 130.0f), math::vec2(996.0f, 476.0f));
        const math::vec2 size(160.0f, 15.0f);
        // Room above: the label's bottom 4 px over the frame's top, its left on the frame's.
        const kit::rect inset{math::vec2(400.0f, 200.0f), math::vec2(1000.0f, 500.0f)};
        const std::optional<kit::rect> above = place_frame_label(corners_of(inset), size, 4.0f, {}, picture);
        REQUIRE(above.has_value());
        CHECK(close(*above, kit::rect::at(math::vec2(400.0f, 181.0f), size)));
        // The frame at 100 %, its top on the picture's (the game shows what the view does, 10 units): inside it, 4 px
        // in from its corner.
        const kit::rect whole{math::vec2(338.0f, 130.0f), math::vec2(1184.0f, 606.0f)};
        const std::optional<kit::rect> inside = place_frame_label(corners_of(whole), size, 4.0f, {}, picture);
        REQUIRE(inside.has_value());
        CHECK(close(*inside, kit::rect::at(math::vec2(342.0f, 134.0f), size)));
        // Larger than the picture (zoomed in): inside the picture's top-left corner.
        const kit::rect larger{math::vec2(100.0f, 50.0f), math::vec2(2000.0f, 900.0f)};
        const std::optional<kit::rect> cornered = place_frame_label(corners_of(larger), size, 4.0f, {}, picture);
        REQUIRE(cornered.has_value());
        CHECK(close(*cornered, kit::rect::at(math::vec2(267.0f, 134.0f), size)));
        // Left of the picture with room above: 4 px in from the picture's left edge.
        const kit::rect leftward{math::vec2(100.0f, 300.0f), math::vec2(700.0f, 500.0f)};
        const std::optional<kit::rect> shifted = place_frame_label(corners_of(leftward), size, 4.0f, {}, picture);
        REQUIRE(shifted.has_value());
        CHECK(close(*shifted, kit::rect::at(math::vec2(267.0f, 281.0f), size)));
        // A frame that does not reach into the picture has no label; nor has an empty label a place.
        const kit::rect outside{math::vec2(1300.0f, 200.0f), math::vec2(1500.0f, 300.0f)};
        CHECK_FALSE(place_frame_label(corners_of(outside), size, 4.0f, {}, picture).has_value());
        CHECK_FALSE(place_frame_label(corners_of(inset), math::vec2(0.0f), 4.0f, {}, picture).has_value());
    }

    TEST_CASE("regression - prelanding scene-8 a frame near the picture's right edge keeps its label, moved left") {
        // The review: the label went only at the frame's left edge, so a frame whose left edge lay within a label's
        // width of the picture's right edge lost its label, though the frame was in view and there was room.
        const kit::rect picture = kit::rect::at(math::vec2(263.0f, 130.0f), math::vec2(996.0f, 476.0f));
        const math::vec2 size(156.0f, 15.0f);
        // A narrow frame wholly in view, its left edge 100 px from the picture's right edge: above it, moved left
        // until it ends 4 px in from that edge.
        const kit::rect frame{math::vec2(1159.0f, 300.0f), math::vec2(1249.0f, 400.0f)};
        const std::optional<kit::rect> above = place_frame_label(corners_of(frame), size, 4.0f, {}, picture);
        REQUIRE(above.has_value());
        CHECK(close(*above, kit::rect::at(math::vec2(1099.0f, 281.0f), size)));
        // Its top on the picture's: inside, moved left the same way.
        const kit::rect high{math::vec2(1159.0f, 130.0f), math::vec2(1249.0f, 400.0f)};
        const std::optional<kit::rect> inside = place_frame_label(corners_of(high), size, 4.0f, {}, picture);
        REQUIRE(inside.has_value());
        CHECK(close(*inside, kit::rect::at(math::vec2(1099.0f, 134.0f), size)));
        // A frame running off the right edge, its left edge 60 px in: still labelled, inside the picture.
        const kit::rect running{math::vec2(1199.0f, 300.0f), math::vec2(1500.0f, 500.0f)};
        const std::optional<kit::rect> clear = place_frame_label(corners_of(running), size, 4.0f, {}, picture);
        REQUIRE(clear.has_value());
        CHECK(clear->max.x <= picture.max.x - 4.0f + TOLERANCE);
        CHECK(clear->min.x >= picture.min.x);
        // A frame far from the edge keeps its place at its corner.
        const kit::rect middle{math::vec2(600.0f, 300.0f), math::vec2(700.0f, 400.0f)};
        const std::optional<kit::rect> unmoved = place_frame_label(corners_of(middle), size, 4.0f, {}, picture);
        REQUIRE(unmoved.has_value());
        CHECK(close(*unmoved, kit::rect::at(math::vec2(600.0f, 281.0f), size)));
    }

    TEST_CASE("regression - prelanding the stats chip grew over the camera frame's label in the real window") {
        // The real window's chip had a GPU time beside its CPU time and reached x 454, over the label the frame's
        // corner at x 422 put under it. The label goes right of the chip, or below it, never under it.
        const kit::rect picture = kit::rect::at(math::vec2(263.0f, 130.0f), math::vec2(996.0f, 476.0f));
        const kit::rect chip{math::vec2(275.0f, 142.0f), math::vec2(454.0f, 230.0f)};
        const kit::rect disc = kit::rect::at(math::vec2(1183.0f, 142.0f), math::vec2(64.0f, 64.0f));
        const std::array<kit::rect, 2> taken = {chip, disc};
        const math::vec2 size(156.0f, 15.0f);
        const kit::rect frame{math::vec2(422.0f, 178.0f), math::vec2(1100.0f, 556.0f)};
        const std::optional<kit::rect> label = place_frame_label(corners_of(frame), size, 4.0f, taken, picture);
        REQUIRE(label.has_value());
        CHECK(close(*label, kit::rect::at(math::vec2(458.0f, 159.0f), size)));
        // At 100 % (the frame's top on the picture's), right of the chip inside the frame.
        const kit::rect whole{math::vec2(338.0f, 130.0f), math::vec2(1184.0f, 606.0f)};
        const std::optional<kit::rect> inside = place_frame_label(corners_of(whole), size, 4.0f, taken, picture);
        REQUIRE(inside.has_value());
        CHECK(close(*inside, kit::rect::at(math::vec2(458.0f, 134.0f), size)));
        // A picture too narrow for it right of the chip (the disc is in the way): below the chip.
        const kit::rect narrow = kit::rect::at(math::vec2(263.0f, 130.0f), math::vec2(420.0f, 476.0f));
        const kit::rect narrowDisc = kit::rect::at(math::vec2(607.0f, 142.0f), math::vec2(64.0f, 64.0f));
        const std::array<kit::rect, 2> narrowTaken = {chip, narrowDisc};
        const kit::rect narrowFrame{math::vec2(300.0f, 130.0f), math::vec2(680.0f, 606.0f)};
        const std::optional<kit::rect> below =
          place_frame_label(corners_of(narrowFrame), size, 4.0f, narrowTaken, narrow);
        REQUIRE(below.has_value());
        CHECK(close(*below, kit::rect::at(math::vec2(304.0f, 234.0f), size)));
    }

    TEST_CASE("regression - the camera frame's label stays at the frame when the view turns it") {
        // The hand check of Grid Sweeper: the label went by the upright rectangle around the frame, so in a view from
        // the side it hung in the air, as far above the frame's corner as the frame's far end reached.
        const kit::rect picture{math::vec2(0.0f), math::vec2(826.0f, 634.0f)};
        const math::vec2 size(30.0f, 11.0f);
        const auto placed = [&](const std::array<math::vec2, 4> &frame) {
            const std::optional<kit::rect> label = place_frame_label(frame, size, 4.0f, {}, picture);
            REQUIRE(label.has_value());
            CHECK(from_frame(*label, frame) == doctest::Approx(4.0f).epsilon(0.05));
            return *label;
        };
        const math::vec2 lowLeft(198.0f, 600.0f);
        const math::vec2 lowRight(705.0f, 620.0f);
        // The top falls away from its left end: over that end, as over an upright frame's corner.
        const std::array<math::vec2, 4> falling = {
            lowLeft, lowRight, math::vec2(700.0f, 300.0f), math::vec2(200.0f, 150.0f)
        };
        CHECK(close(placed(falling), kit::rect::at(math::vec2(200.0f, 135.0f), size)));
        // It rises: the label moves left as far as the edge would run into it, and stays by the corner.
        const std::array<math::vec2, 4> rising = {
            lowLeft, lowRight, math::vec2(700.0f, 150.0f), math::vec2(200.0f, 300.0f)
        };
        CHECK(close(placed(rising), kit::rect::at(math::vec2(182.746f, 281.0f), size), 0.01f));
        // The same frame seen from its other side, the camera's own top left on the right.
        const std::array<math::vec2, 4> behind = {rising[1], rising[0], rising[3], rising[2]};
        CHECK(close(placed(behind), placed(rising)));
        // Its corner left of the picture: over the part of the top edge the picture shows.
        const std::array<math::vec2, 4> running = {
            math::vec2(-200.0f, 600.0f), lowRight, math::vec2(700.0f, 200.0f), math::vec2(-200.0f, 380.0f)
        };
        const kit::rect over = placed(running);
        CHECK(over.min.x == doctest::Approx(4.0f));
        CHECK(over.max.y < 340.0f);
        // Its top above the picture: inside, right of the left edge where that edge is, not where the frame starts.
        const std::array<math::vec2, 4> tall = {
            math::vec2(100.0f, 500.0f), math::vec2(800.0f, 560.0f), math::vec2(760.0f, -300.0f),
            math::vec2(300.0f, -100.0f)
        };
        const kit::rect within = placed(tall);
        CHECK(within.min.y == doctest::Approx(4.0f));
        CHECK(within.min.x > 260.0f);
        CHECK(within.min.x < 275.0f);
        // Beside the picture, though the rectangle around it reaches in: no label.
        const std::array<math::vec2, 4> beside = {
            math::vec2(-300.0f, 400.0f), math::vec2(-60.0f, 900.0f), math::vec2(60.0f, 1000.0f),
            math::vec2(-200.0f, 300.0f)
        };
        CHECK_FALSE(place_frame_label(beside, size, 4.0f, {}, picture).has_value());
    }

    TEST_CASE("place_frame_label - all the way round a camera the label lies by the frame and never leaps") {
        const kit::rect picture{math::vec2(0.0f), math::vec2(826.0f, 634.0f)};
        const math::vec2 size(30.0f, 11.0f);
        // The game's camera: an orthographic box 10 units high, 16:9, that looks down -z.
        const kit::rect wide{math::vec2(0.0f), math::vec2(1600.0f, 900.0f)};
        const math::mat4 game = glm::inverse(clip_from_world(two_d_camera(), wide));
        usize placed = 0;
        usize tried = 0;
        for (const f32 height : {-12.0f, -3.0f, 0.0f, 3.0f, 4.0f, 4.9f, 5.1f, 6.0f, 15.0f}) {
            std::optional<kit::rect> last = std::nullopt;
            math::vec2 lastEnd(0.0f);
            for (int step = 0; step < 720; ++step) {
                const f32 angle = math::radians(0.5f * static_cast<f32>(step));
                CAPTURE(height);
                CAPTURE(step);
                editor_camera eye = {};
                eye.set_look_at(
                  math::vec3(34.0f * std::sin(angle), height, 10.0f + 34.0f * std::cos(angle)),
                  math::vec3(0.0f, 0.0f, 10.0f)
                );
                const std::optional<std::array<math::vec2, 4>> frame =
                  camera_frame(game, clip_from_world(eye, picture), picture);
                REQUIRE(frame.has_value());
                const std::optional<kit::rect> label = place_frame_label(*frame, size, 4.0f, {}, picture);
                ++tried;
                const math::vec2 end = (*frame)[2].x < (*frame)[3].x ? (*frame)[2] : (*frame)[3];
                if (label.has_value()) {
                    ++placed;
                    const f32 away = from_frame(*label, *frame);
                    CHECK(away >= 3.7f);
                    CHECK(away <= 4.1f);
                    if (last.has_value()) {
                        // Half a degree turns the frame by a few pixels, and the label goes with its end.
                        CHECK(glm::length(label->min - last->min) <= glm::length(end - lastEnd) + 8.0f);
                    }
                }
                last = label;
                lastEnd = end;
            }
        }
        CHECK(placed == tried);
    }

    TEST_CASE("place_frame_label - at any width the label lies in the picture, clear of the chip and the disc") {
        const math::vec2 size(156.0f, 15.0f);
        usize placed = 0;
        usize tried = 0;
        for (f32 width = 120.0f; width <= 2400.0f; width += 7.0f) {
            for (const f32 zoom : {0.5f, 0.8f, 1.0f, 1.25f, 3.0f}) {
                CAPTURE(width);
                CAPTURE(zoom);
                ++tried;
                const kit::rect picture = kit::rect::at(math::vec2(263.0f, 130.0f), math::vec2(width, 476.0f));
                const kit::rect chip = kit::rect::at(picture.min + math::vec2(12.0f), math::vec2(179.0f, 88.0f));
                const kit::rect disc =
                  kit::rect::at(math::vec2(picture.max.x - 76.0f, picture.min.y + 12.0f), math::vec2(64.0f, 64.0f));
                // The game's 16:9 frame at the editor's zoom, about the picture's centre.
                const math::vec2 frameSize(476.0f * zoom * 16.0f / 9.0f, 476.0f * zoom);
                const kit::rect frame = kit::rect::at(picture.centre() - frameSize * 0.5f, frameSize);
                const std::array<kit::rect, 2> taken = {chip, disc};
                const std::optional<kit::rect> label = place_frame_label(corners_of(frame), size, 4.0f, taken, picture);
                if (!label.has_value()) {
                    continue;
                }
                ++placed;
                CHECK(label->min.x >= picture.min.x);
                CHECK(label->min.y >= picture.min.y);
                CHECK(label->max.x <= picture.max.x);
                CHECK(label->max.y <= picture.max.y);
                for (const kit::rect &other : taken) {
                    const bool meets = label->min.x < other.max.x && other.min.x < label->max.x &&
                      label->min.y < other.max.y && other.min.y < label->max.y;
                    CHECK_FALSE(meets);
                }
            }
        }
        // Every width with room for the label somewhere has it; only the narrowest pictures go without.
        CHECK(placed > tried * 9 / 10);
    }
}
