#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"

#include "editor/core/view_range.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/picker.h"

#include <cmath>
#include <optional>

// editor/core/view_range.h (02_renderer.md R22): what the picture of the editor's camera still shows. The tools that
// ask it, each with a fixed Far: test_box_select.cpp, test_scene_view.cpp (icons and Bounds), and
// ui/panels/test_viewport_panel.cpp (drops, the box, colliders, and the grid).

using namespace conjure;
using namespace conjure::editor;

namespace {

    // At 10 on the z axis, looking down it, with a fixed Far.
    [[nodiscard]] editor_camera camera_with_far(f32 farPlane) {
        editor_camera camera = {};
        camera.set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        camera.set_planes(0.1f, farPlane);
        return camera;
    }

    [[nodiscard]] math::aabb box_of_half(const math::vec3 &half) {
        return math::aabb::from_center_extents(math::vec3(0.0f), half);
    }
}

TEST_SUITE("editor/view_range") {

    TEST_CASE("view_range - a perspective view ends at a distance from its eye, an orthographic one has no range") {
        editor_camera camera = camera_with_far(20.0f);
        const view_range range = view_range_of(camera);
        CHECK(range.reaches(math::vec3(0.0f, 0.0f, -9.9f)));
        CHECK_FALSE(range.reaches(math::vec3(0.0f, 0.0f, -10.1f)));
        // 16 straight ahead and 15 to the side: 21.93 from the eye.
        const math::vec3 aside(15.0f, 0.0f, -6.0f);
        CHECK_FALSE(range.reaches(aside));
        CHECK_FALSE(range.reaches(aside, 1.9f));
        CHECK(range.reaches(aside, 2.0f));
        CHECK(range.reaches(view_sphere{.centre = aside, .radius = 2.0f}));
        CHECK_FALSE(range.reaches(view_sphere{.centre = aside, .radius = 1.9f}));

        // Turning on the spot changes nothing.
        camera.set_look_at(camera.position(), aside);
        CHECK(view_range_of(camera) == range);

        camera.set_orthographic(true);
        CHECK(view_range_of(camera) == view_range{});
        CHECK(view_range{}.reaches(math::vec3(0.0f, 0.0f, -1.0e6f)));
    }

    TEST_CASE("picture_clip_from_world - in perspective nothing is cut far away, and all else is as the rays see it") {
        editor_camera camera = camera_with_far(20.0f);
        const math::vec4 distant(30.0f, 20.0f, -490.0f, 1.0f);
        const math::mat4 toTheRays = camera.projection_matrix(1.5f) * camera.view_matrix();
        const math::mat4 toThePicture = picture_clip_from_world(camera, 1.5f);
        const math::vec4 rays = toTheRays * distant;
        const math::vec4 picture = toThePicture * distant;
        CONJURE_CHECK_APPROX(math::vec2(picture), math::vec2(rays));
        CHECK(picture.w == doctest::Approx(500.0f));
        CHECK(rays.z < 0.0f);
        // The depth of an infinite reverse-Z projection: near over the view depth, once divided by w.
        CHECK(picture.z == doctest::Approx(0.1f));
        // Nearer than the near plane is still outside.
        const math::vec4 close = toThePicture * math::vec4(0.0f, 0.0f, 9.95f, 1.0f);
        CHECK(close.z > close.w);

        camera.set_orthographic(true);
        CHECK(picture_clip_from_world(camera, 1.5f) == camera.projection_matrix(1.5f) * camera.view_matrix());
    }

    TEST_CASE("sphere_of - a mesh by its upright box, a sprite by its longer diagonal, a mark by its position") {
        const math::mat4 turn = glm::rotate(math::mat4(1.0f), glm::radians(45.0f), math::vec3(0.0f, 0.0f, 1.0f));
        const math::mat4 placed = glm::translate(math::mat4(1.0f), math::vec3(3.0f, 4.0f, 5.0f)) * turn;
        pick_box box = {.local = box_of_half(math::vec3(1.0f)), .worldFromLocal = placed};
        const view_sphere mesh = sphere_of(box);
        CONJURE_CHECK_APPROX(mesh.centre, math::vec3(3.0f, 4.0f, 5.0f));
        CHECK(mesh.radius == doctest::Approx(std::sqrt(5.0f)));         // the box around it is 1.41 wide and high

        box.local = box_of_half(math::vec3(1.0f, 1.0f, 0.001f));
        box.sprite = true;
        const view_sphere sprite = sphere_of(box);
        CONJURE_CHECK_APPROX(sprite.centre, math::vec3(3.0f, 4.0f, 5.0f));
        CHECK(sprite.radius == doctest::Approx(std::sqrt(2.0f)));

        // Sheared to either side one diagonal is longer than the other.
        for (const f32 shear : {1.0f, -1.0f}) {
            CAPTURE(shear);
            box.worldFromLocal = math::mat4(1.0f);
            box.worldFromLocal[1].x = shear;
            CHECK(sphere_of(box).radius == doctest::Approx(std::sqrt(5.0f)));
        }

        const pick_box mark = {
          .local = box_of_half(math::vec3(0.25f)),
          .origin = math::vec3(1.0f, 2.0f, 3.0f),
          .drawn = false,
        };
        CONJURE_CHECK_APPROX(sphere_of(mark).centre, math::vec3(1.0f, 2.0f, 3.0f));
        CHECK(sphere_of(mark).radius == 0.0f);
    }

    TEST_CASE("view_range - the part of a line in range ends where the line leaves the sphere around the eye") {
        const view_range range = {.eye = math::vec3(1.0f, 0.0f, 0.0f), .distance = 5.0f};
        const auto part = [&range](const math::vec2 &from, const math::vec2 &to) {
            return range.part_in_range(range.eye + math::vec3(from, 0.0f), range.eye + math::vec3(to, 0.0f));
        };
        const std::optional<world_segment> across = part(math::vec2(-10.0f, 3.0f), math::vec2(10.0f, 3.0f));
        REQUIRE(across.has_value());
        CONJURE_CHECK_APPROX(across->from, math::vec3(-3.0f, 3.0f, 0.0f));
        CONJURE_CHECK_APPROX(across->to, math::vec3(5.0f, 3.0f, 0.0f));
        const std::optional<world_segment> outward = part(math::vec2(0.0f, 3.0f), math::vec2(10.0f, 3.0f));
        REQUIRE(outward.has_value());
        CONJURE_CHECK_APPROX(outward->from, math::vec3(1.0f, 3.0f, 0.0f));
        CONJURE_CHECK_APPROX(outward->to, math::vec3(5.0f, 3.0f, 0.0f));
        const std::optional<world_segment> inward = part(math::vec2(10.0f, 3.0f), math::vec2(0.0f, 3.0f));
        REQUIRE(inward.has_value());
        CONJURE_CHECK_APPROX(inward->from, math::vec3(5.0f, 3.0f, 0.0f));
        CONJURE_CHECK_APPROX(inward->to, math::vec3(1.0f, 3.0f, 0.0f));
        // All of it, bit for bit.
        const std::optional<world_segment> whole = part(math::vec2(-1.0f, 0.3f), math::vec2(2.0f, 0.7f));
        REQUIRE(whole.has_value());
        CHECK(whole->from == range.eye + math::vec3(-1.0f, 0.3f, 0.0f));
        CHECK(whole->to == range.eye + math::vec3(2.0f, 0.7f, 0.0f));

        CHECK_FALSE(part(math::vec2(-10.0f, 6.0f), math::vec2(10.0f, 6.0f)).has_value());       // beside the sphere
        CHECK_FALSE(part(math::vec2(6.0f, 0.0f), math::vec2(10.0f, 0.0f)).has_value());         // leading away from it
        CHECK_FALSE(part(math::vec2(6.0f, 0.0f), math::vec2(6.0f, 0.0f)).has_value());          // a point out of range
        const auto unlimited = view_range{}.part_in_range(math::vec3(-1.0e6f), math::vec3(1.0e6f));
        REQUIRE(unlimited.has_value());
        CHECK(unlimited->to == math::vec3(1.0e6f));
    }
}
