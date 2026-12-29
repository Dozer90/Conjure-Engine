#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_error.h"

#include <cmath>
#include <limits>
#include <string>

// editor_camera.h: the orbit camera that view.* commands and the viewport drive.

using namespace conjure;
using namespace conjure::editor;

TEST_SUITE("editor/editor_camera") {

    TEST_CASE("editor_camera - a close turn at a distant pole keeps a finite view and continues steering") {
        editor_camera camera = {};
        const math::vec3 eye(0.0f, 0.0f, 10000.0f);
        for (const auto sign : {1.0f, -1.0f}) {
            camera.set_look_at(eye, math::vec3(0.0f, 0.0f, 9999.984375f));
            camera.fly({.look = math::vec2(0.0f, sign * 4.0f)});
            CHECK(camera.position() == eye);
            CHECK(camera.forward().y * sign > 0.99f);
            const auto view = camera.view_matrix();
            const auto ray = camera.screen_ray(math::vec2(0.5f), 1.0f);
            for (glm::length_t axis = 0; axis < 3; ++axis) {
                CHECK(std::isfinite(ray.origin[axis]));
                CHECK(std::isfinite(ray.direction[axis]));
                for (glm::length_t column = 0; column < 4; ++column) {
                    CHECK(std::isfinite(view[column][axis]));
                }
            }
            CHECK(glm::dot(ray.direction, camera.forward()) > 0.99f);
            auto zoomed = camera;
            zoomed.zoom(0.9f);
            CHECK(std::isfinite(zoomed.view_matrix()[0][0]));
            camera.fly({.look = math::vec2(0.5f, 0.0f)});
            camera.fly({.look = math::vec2(0.0f, -sign * 1.5f)});
            CHECK(camera.forward().x > 0.4f);
            CHECK(camera.forward().z < -0.8f);
            CHECK(std::abs(camera.forward().y) < 0.1f);
        }
    }

    TEST_CASE("editor_camera - strafing follows the displayed right axis near a vertical view") {
        editor_camera camera = {};
        const math::vec3 eye(5.0f, 200.0f, 0.0f);
        camera.set_look_at(eye, math::vec3(0.0f));
        camera.set_orthographic(true);
        const auto view = camera.world_from_view();
        camera.fly({.axes = math::vec3(1.0f, 0.0f, 0.0f), .seconds = 0.1f, .speed = 10.0f});
        CONJURE_CHECK_APPROX(camera.position(), eye + math::vec3(view[0]));
        CONJURE_CHECK_APPROX(math::vec3(camera.world_from_view()[1]), math::vec3(view[1]));
    }

    TEST_CASE("editor_camera - low speed accumulates below one float step and reposition discards the remainder") {
        editor_camera camera = {};
        const math::vec3 distant(32768.0f, 0.0f, 0.0f);
        const math::vec3 aim(0.0f, 0.0f, -2.0f);
        camera.set_look_at(distant, distant + aim);
        const editor_camera::flight right = {
            .axes = math::vec3(1.0f, 0.0f, 0.0f), .seconds = 1.0f / 60.0f, .speed = 0.05f
        };
        for (int frame = 0; frame < 60; ++frame) {
            camera.fly(right);
        }
        CHECK(std::abs((camera.position().x - distant.x) - 0.05f) < 0.002f);
        CONJURE_CHECK_APPROX(camera.target() - camera.position(), aim);
        camera.set_look_at(math::vec3(0.0f), aim);
        camera.fly(right);
        CHECK(camera.position().x == doctest::Approx(0.05f / 60.0f));
    }

    TEST_CASE("editor_camera - translating a close target to coarser coordinates keeps its heading") {
        editor_camera camera = {};
        const math::vec3 eye(0.0f, 0.0f, 262143.984375f);
        camera.set_look_at(eye, eye - math::vec3(0.0f, 0.0f, 0.015625f));
        camera.fly({.axes = math::vec3(0.0f, 0.0f, -1.0f), .seconds = 0.1f, .speed = 0.78125f});
        CHECK(camera.position().z > 262144.0f);
        CHECK(camera.target().z < camera.position().z);
        CHECK(camera.forward().z < -0.99f);
        CHECK(std::isfinite(camera.view_matrix()[0][0]));
    }

    TEST_CASE("editor_camera - a flight turns about the eye, keeps the range and clamps the poles") {
        editor_camera camera = {};
        const math::vec3 eye(1.0f, 2.0f, 10.0f);
        camera.set_look_at(eye, eye - math::vec3(0.0f, 0.0f, 4.0f));
        camera.fly({.look = math::vec2(0.4f, 0.3f)});
        CHECK(camera.forward().x > 0.3f);
        CHECK(camera.forward().y > 0.2f);
        CONJURE_CHECK_APPROX(camera.position(), eye);
        CONJURE_CHECK_APPROX(glm::length(camera.target() - eye), 4.0f);
        camera.fly({.look = math::vec2(0.0f, 8.0f)});
        CHECK(camera.forward().y > 0.99f);
        CHECK(camera.forward().y < 1.0f);
        camera.fly({.look = math::vec2(0.0f, -9.0f)});
        CHECK(camera.forward().y < -0.99f);
        CHECK(camera.forward().y > -1.0f);
        CONJURE_CHECK_APPROX(camera.position(), eye);
    }

    TEST_CASE("editor_camera - flight follows the view, climbs vertically and limits combined speed and hitches") {
        editor_camera camera = {};
        const math::vec3 eye(0.0f, 0.0f, 0.0f);
        const math::vec3 target(0.0f, 3.0f, -4.0f);
        camera.set_look_at(eye, target);
        camera.set_orthographic(true);
        const math::vec3 forward(0.0f, 0.0f, 1.0f);
        camera.fly({.axes = forward, .seconds = 2.0f});
        const math::vec3 delta(0.0f, 0.3f, -0.4f);
        CONJURE_CHECK_APPROX(camera.position(), delta);
        CONJURE_CHECK_APPROX(camera.target(), target + delta);
        camera.fly({.axes = math::vec3(0.0f, -1.0f, 0.0f), .seconds = 0.1f, .boost = true});
        const math::vec3 lower = delta - math::vec3(0.0f, 1.5f, 0.0f);
        CONJURE_CHECK_APPROX(camera.position(), lower);
        const math::vec3 diagonal(1.0f, 1.0f, 1.0f);
        auto split = camera;
        camera.fly({.axes = diagonal, .seconds = 0.1f, .speed = 10.0f});
        split.fly({.axes = diagonal, .seconds = 0.05f, .speed = 10.0f});
        split.fly({.axes = diagonal, .seconds = 0.05f, .speed = 10.0f});
        CONJURE_CHECK_APPROX(camera.position(), split.position());
        CONJURE_CHECK_APPROX(glm::length(camera.position() - lower), 1.0f);
        CHECK(camera.position().x > lower.x);
        CHECK(camera.is_orthographic());
        const math::vec3 last = camera.position();
        camera.fly({.axes = forward, .seconds = -1.0f});
        camera.fly({.axes = forward, .seconds = std::numeric_limits<f32>::quiet_NaN()});
        camera.fly({.axes = forward});
        CONJURE_CHECK_APPROX(camera.position(), last);
    }

    TEST_CASE("editor_camera - flight speed scales continuously with the wheel and saturates") {
        CHECK(editor_camera::DEFAULT_SPEED == 5.0f);
        CONJURE_CHECK_APPROX(editor_camera::wheel_speed(5.0f, 1.0f), 6.0f);
        CONJURE_CHECK_APPROX(editor_camera::wheel_speed(6.0f, -1.0f), 5.0f);
        const f32 half = editor_camera::wheel_speed(5.0f, 0.5f);
        CONJURE_CHECK_APPROX(editor_camera::wheel_speed(half, 0.5f), 6.0f);
        CHECK(editor_camera::wheel_speed(5.0f, 500.0f) == 5000.0f);
        CHECK(editor_camera::wheel_speed(5.0f, -500.0f) == 0.05f);
        CHECK(editor_camera::wheel_speed(7.0f, std::numeric_limits<f32>::infinity()) == 7.0f);
    }

    TEST_CASE("editor_camera - wheel steps keep four significant digits without rounding a stationary speed") {
        const f32 first = editor_camera::wheel_speed(5.0f, 1.0f);
        CHECK(editor_camera::wheel_speed(first, 1.0f) == 7.2f);
        CHECK(editor_camera::wheel_speed(5.0f, 2.0f) == 7.2f);
        CHECK(editor_camera::wheel_speed(5.0f, -1.0f) == 4.167f);
        CHECK(editor_camera::wheel_speed(5.0f, 4.0f) == 10.37f);
        CHECK(editor_camera::wheel_speed(1.23456f, 0.0f) == 1.23456f);
    }

    TEST_CASE("editor_camera - automatic reach is finite, temporary and never overrides explicit planes") {
        editor_camera camera = {};
        camera.fit_far(3200.0);
        CHECK(camera.far_plane() > 3200.0f);
        CHECK(camera.to_json().root()["far"].as_f32() == 1000.0f);
        camera.fit_far(1.0e10);
        CHECK(camera.far_plane() == 65504.0f);
        camera.fit_far(std::numeric_limits<f64>::infinity());
        CHECK(camera.far_plane() == 1000.0f);
        camera.fit_far(-1.0);
        CHECK(camera.far_plane() == 1000.0f);
        camera.set_planes(0.5f, 400.0f);
        camera.fit_far(70000.0);
        CHECK(camera.far_plane() == 400.0f);
        CHECK(camera.near_plane() == 0.5f);
        camera.set_planes(0.5f, 90000.0f);
        camera.fit_far(0.0);
        CHECK(camera.far_plane() == 90000.0f);
    }

    TEST_CASE("editor_camera - the centre screen ray follows the forward direction") {
        editor_camera camera = {};
        camera.set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        const math::ray ray = camera.screen_ray(math::vec2(0.5f, 0.5f), 16.0f / 9.0f);
        CONJURE_CHECK_APPROX(ray.direction, camera.forward());
        CONJURE_CHECK_APPROX(ray.direction, math::vec3(0.0f, 0.0f, -1.0f));
        // The origin lies on the near plane in front of the camera.
        CHECK(ray.origin.z < 10.0f);
        CHECK(ray.origin.z > 9.0f);
        // The top-left corner points up and left.
        const math::ray corner = camera.screen_ray(math::vec2(0.0f, 0.0f), 1.0f);
        CHECK(corner.direction.x < 0.0f);
        CHECK(corner.direction.y > 0.0f);
    }

    TEST_CASE("editor_camera - focus frames the bounds in front of the camera") {
        editor_camera camera = {};
        camera.set_look_at(math::vec3(5.0f, 5.0f, 5.0f), math::vec3(0.0f));
        math::aabb bounds = {};
        bounds.min = math::vec3(9.0f, -1.0f, -1.0f);
        bounds.max = math::vec3(11.0f, 1.0f, 1.0f);
        camera.focus(bounds);
        CONJURE_CHECK_APPROX(camera.target(), math::vec3(10.0f, 0.0f, 0.0f));
        const f32 distance = glm::length(camera.position() - camera.target());
        CHECK(distance > glm::length(bounds.extents()));
        // The direction is kept: the camera still looks along the old forward vector.
        const math::vec3 expectedDirection = glm::normalize(math::vec3(0.0f) - math::vec3(5.0f, 5.0f, 5.0f));
        CONJURE_CHECK_APPROX(camera.forward(), expectedDirection);
        // Every corner projects inside the viewport.
        const math::mat4 clipFromWorld = camera.projection_matrix(1.0f) * camera.view_matrix();
        for (const math::vec3 corner : {bounds.min, bounds.max}) {
            math::vec4 clip = clipFromWorld * math::vec4(corner, 1.0f);
            clip /= clip.w;
            CHECK(std::abs(clip.x) <= 1.0f);
            CHECK(std::abs(clip.y) <= 1.0f);
        }
        math::aabb invalid = {};
        camera.focus(invalid);
        CONJURE_CHECK_APPROX(camera.target(), math::vec3(10.0f, 0.0f, 0.0f));
    }

    TEST_CASE("editor_camera - axis turns ease on a sphere by elapsed time and restart at the current pose") {
        editor_camera camera = {};
        const math::vec3 axisX(1.0f, 0.0f, 0.0f);
        const math::vec3 axisY(0.0f, 1.0f, 0.0f);
        const math::vec3 target(3.0f, 2.0f, 1.0f);
        camera.set_look_at(target + math::vec3(0.0f, 0.0f, 0.5f), target);
        camera.start_axis_turn(axisX, false, true, true);
        editor_camera split = camera;
        camera.advance_axis_turn(0.075f);
        const auto offset = camera.position() - target;
        CHECK(glm::length(offset) == doctest::Approx(0.5f));
        CHECK(offset.x == doctest::Approx(0.5f * std::sin(0.15625f * math::HALF_PI)));
        CHECK_FALSE(camera.is_orthographic());
        split.advance_axis_turn(0.025f);
        split.advance_axis_turn(0.05f);
        CONJURE_CHECK_APPROX(split.position(), camera.position());
        camera.start_axis_turn(axisY, false, true, false);
        CONJURE_CHECK_APPROX(camera.position(), split.position());
        camera.advance_axis_turn(0.3f);
        CONJURE_CHECK_APPROX(camera.position(), target + axisY * 0.5f);
        CHECK_FALSE(camera.is_orthographic());
        split.advance_axis_turn(0.25f);
        CONJURE_CHECK_APPROX(split.position(), target + axisX * 0.5f);
        CHECK(split.is_orthographic());
    }

    TEST_CASE("editor_camera - the opposite view keeps world up at the side and screen right at a pole") {
        editor_camera camera = {};
        for (const auto axis : {math::vec3(1.0f, 0.0f, 0.0f), math::vec3(0.0f, 1.0f, 0.0f)}) {
            camera.start_axis_turn(axis, false, false, false);
            const auto eye = camera.position();
            const auto fixed = axis.y == 0.0f ? 1 : 0;
            const auto direction = glm::transpose(camera.view_matrix())[fixed];
            camera.start_axis_turn(axis, true, true, false);
            camera.advance_axis_turn(0.15f);
            CHECK(std::abs(glm::dot(camera.forward(), axis)) < 0.0001f);
            CONJURE_CHECK_APPROX(glm::transpose(camera.view_matrix())[fixed], direction);
            camera.advance_axis_turn(0.15f);
            CONJURE_CHECK_APPROX(camera.position(), -eye);
            camera.start_axis_turn(axis, true, false, false);
            CONJURE_CHECK_APPROX(camera.position(), eye);
        }
    }

    TEST_CASE("editor_camera - manual camera changes and a new scene stop an unfinished axis turn") {
        editor_camera camera = {};
        camera.start_axis_turn({1.0f, 0.0f, 0.0f}, false, true, true);
        camera.advance_axis_turn(0.1f);
        SUBCASE("pan") {
            camera.pan({1.0f, 0.0f});
        }
        SUBCASE("zoom") {
            camera.zoom(1.2f);
        }
        SUBCASE("flight") {
            camera.fly({.axes = {0.0f, 0.0f, 1.0f}, .seconds = 0.1f});
        }
        SUBCASE("orbit") {
            camera.orbit(0.2f, 0.0f);
        }
        SUBCASE("focus") {
            camera.focus({.min = math::vec3(-2.0f), .max = math::vec3(2.0f)});
        }
        SUBCASE("a settings-only view.set_camera") {
            CONJURE_REQUIRE_OK(camera.apply_json(core::json::object({{"fov", 45.0}}).root()));
        }
        SUBCASE("new scene") {
            camera.forget_scene();
        }
        const auto at = camera.position();
        camera.advance_axis_turn(1.0f);
        CHECK(camera.position() == at);
        CHECK_FALSE(camera.is_orthographic());
    }

    TEST_CASE("editor_camera - only automatic ortho returns on rotation and both changes keep the focal size") {
        editor_camera camera = {};
        const math::vec3 side(1.0f, 0.0f, 0.0f);
        const f32 before = camera.world_units_per_pixel(600.0f);
        camera.start_axis_turn(side, false, false, true);
        REQUIRE(camera.is_orthographic());
        CONJURE_CHECK_APPROX(camera.world_units_per_pixel(600.0f), before);
        camera.pan({1.0f, 0.0f});
        camera.zoom(0.5f);
        camera.fly({.axes = {0.0f, 0.0f, 1.0f}, .seconds = 0.1f});
        CHECK(camera.is_orthographic());
        camera.focus({.min = math::vec3(-2.0f), .max = math::vec3(2.0f)});
        CHECK(camera.is_orthographic());
        const f32 after = camera.world_units_per_pixel(600.0f);
        auto looking = camera;
        looking.fly({.look = {0.2f, 0.0f}});
        CHECK_FALSE(looking.is_orthographic());
        CONJURE_CHECK_APPROX(looking.world_units_per_pixel(600.0f), after);
        auto manual = camera;
        CONJURE_REQUIRE_OK(manual.apply_json(core::json::object({{"orthographic", true}}).root()));
        manual.orbit(0.1f, 0.2f);
        CHECK(manual.is_orthographic());
        camera.orbit(0.1f, 0.2f);
        CHECK_FALSE(camera.is_orthographic());
        CONJURE_CHECK_APPROX(camera.world_units_per_pixel(600.0f), after);
        camera.set_orthographic(true);
        camera.start_axis_turn(side, false, false, true);
        camera.orbit(0.1f, 0.2f);
        CHECK(camera.is_orthographic());
    }

    TEST_CASE("editor_camera - an off-centre focus stays in place through orbit until out of view or forgotten") {
        editor_camera camera = {};
        camera.set_look_at({0.0f, 0.0f, 10.0f}, math::vec3(0.0f));
        camera.focus({.min = math::vec3(-1.0f), .max = math::vec3(1.0f)});
        const auto focus = camera.target();
        camera.pan({0.3f, 0.2f});
        camera.zoom(1.3f);
        camera.fly({.look = {0.05f, 0.03f}, .axes = {1.0f, 0.0f, 0.0f}, .seconds = 0.05f});
        REQUIRE(camera.orbit_pivot(1.0f) == focus);
        const auto screen = [&] {
            const auto clip = camera.projection_matrix(1.0f) * camera.view_matrix() * math::vec4(focus, 1.0f);
            return math::vec2(clip) / clip.w;
        };
        const auto initial = screen();
        REQUIRE(glm::length(initial) > 0.1f);
        camera.orbit_around(focus, 0.001f, 0.001f);
        CHECK(glm::length(screen() - initial) < 0.00001f);
        camera.orbit_around(focus, 0.7f, -0.6f);
        CHECK(glm::length(screen() - initial) < 0.00001f);
        auto away = camera;
        away.pan({100.0f, 0.0f});
        CHECK(away.orbit_pivot(1.0f) == away.target());
        camera.forget_scene();
        CHECK(camera.orbit_pivot(1.0f) == camera.target());
    }

    TEST_CASE("editor_camera - orbit, pan and zoom keep the target relationship sane") {
        editor_camera camera = {};
        camera.set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        const f32 before = glm::length(camera.position() - camera.target());
        camera.orbit(math::radians(90.0f), 0.0f);
        CONJURE_CHECK_APPROX(glm::length(camera.position() - camera.target()), before);
        CHECK(std::abs(camera.position().z) < 0.01f);
        camera.zoom(0.5f);
        CONJURE_CHECK_APPROX(glm::length(camera.position() - camera.target()), before * 0.5f);
        const math::vec3 target = camera.target();
        camera.pan(math::vec2(1.0f, 0.0f));
        CHECK(glm::length(camera.target() - target) > 0.0f);
        camera.set_orthographic(true);
        camera.set_orthographic_height(4.0f);
        CHECK(camera.is_orthographic());
        camera.zoom(2.0f);
        CONJURE_CHECK_APPROX(camera.orthographic_height(), 8.0f);
    }

    TEST_CASE("regression - F518 editor_camera world_units_per_pixel spans the visible height across the viewport") {
        editor_camera camera = {};
        camera.set_orthographic(true);
        camera.set_orthographic_height(1000.0f);
        CHECK(camera.world_units_per_pixel(1600.0f) == doctest::Approx(0.625f));
        CHECK(camera.world_units_per_pixel(0.0f) == doctest::Approx(1000.0f));
        camera.set_orthographic(false);
        camera.set_vertical_fov(math::radians(90.0f));
        camera.set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        CHECK(camera.world_units_per_pixel(400.0f) == doctest::Approx(0.05f));
        // Zooming out doubles the distance and so the step a pixel of panning covers.
        camera.zoom(2.0f);
        CHECK(camera.world_units_per_pixel(400.0f) == doctest::Approx(0.1f));
        CHECK(camera.world_units_per_pixel(-5.0f) == doctest::Approx(40.0f));
    }

    TEST_CASE("editor_camera - projection is reverse-Z and respects the aspect ratio") {
        editor_camera camera = {};
        camera.set_planes(0.1f, 100.0f);
        const math::mat4 projection = camera.projection_matrix(2.0f);
        const math::vec4 nearPoint = projection * math::vec4(0.0f, 0.0f, -0.1f, 1.0f);
        const math::vec4 farPoint = projection * math::vec4(0.0f, 0.0f, -100.0f, 1.0f);
        CHECK(nearPoint.z / nearPoint.w > farPoint.z / farPoint.w);
        CONJURE_CHECK_APPROX(nearPoint.z / nearPoint.w, 1.0f);
        CHECK(std::abs(farPoint.z / farPoint.w) < 1.0e-4f);
        CHECK(projection[0][0] < projection[1][1]);
        CHECK(camera.near_plane() == doctest::Approx(0.1f));
        CHECK(camera.far_plane() == doctest::Approx(100.0f));
    }

    TEST_CASE("editor_camera - to_json and apply_json round trip and reject malformed members") {
        editor_camera camera = {};
        camera.set_look_at(math::vec3(1.0f, 2.0f, 3.0f), math::vec3(0.0f, 0.0f, -1.0f));
        camera.set_vertical_fov(math::radians(50.0f));
        const core::json::document json = camera.to_json();
        CHECK(json.root()["position"].size() == 3);
        CHECK(json.root()["target"].size() == 3);
        CHECK(json.root().contains("fov"));
        CHECK(json.root().contains("near"));
        editor_camera other = {};
        CONJURE_REQUIRE_OK(other.apply_json(json.root()));
        CONJURE_CHECK_APPROX(other.position(), camera.position());
        CONJURE_CHECK_APPROX(other.target(), camera.target());
        CHECK(other.vertical_fov() == doctest::Approx(camera.vertical_fov()));
        const core::json::document bad = core::json::object({{"position", "nope"}});
        CONJURE_CHECK_ERROR(other.apply_json(bad.root()), protocol_error_code::INVALID_ARGS);
        const core::json::document badFov = core::json::object({{"fov", -1.0}});
        CONJURE_CHECK_ERROR(other.apply_json(badFov.root()), protocol_error_code::INVALID_ARGS);
        const core::json::document notObject = core::json::array({1, 2, 3});
        CONJURE_CHECK_ERROR(other.apply_json(notObject.root()), protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("editor_camera - apply_json that fails leaves every member unchanged") {
        editor_camera camera = {};
        camera.set_look_at(math::vec3(1.0f, 2.0f, 3.0f), math::vec3(0.0f));
        const std::string before = camera.to_json().to_string();
        // Every member but the last is valid: the near/far check fails after fov, orthographic and the height.
        const core::json::document partial = core::json::object({
          {"position", core::json::array({4.0, 5.0, 6.0})},
          {"fov", 90.0},
          {"orthographic", true},
          {"orthographicHeight", 3.0},
          {"near", 5.0},
          {"far", 1.0},
        });
        CONJURE_CHECK_ERROR(camera.apply_json(partial.root()), protocol_error_code::INVALID_ARGS);
        CHECK(camera.to_json().to_string() == before);
        CHECK_FALSE(camera.is_orthographic());
        CONJURE_CHECK_APPROX(camera.position(), math::vec3(1.0f, 2.0f, 3.0f));
        // A bad member early in the object leaves the camera alone as well.
        const core::json::document badHeight = core::json::object({{"fov", 30.0}, {"orthographicHeight", -1.0}});
        CONJURE_CHECK_ERROR(camera.apply_json(badHeight.root()), protocol_error_code::INVALID_ARGS);
        CHECK(camera.to_json().to_string() == before);
    }

    TEST_CASE("editor_camera - apply_json refuses a position on top of the target") {
        editor_camera camera = {};
        camera.set_look_at(math::vec3(0.0f, 0.0f, 10.0f), math::vec3(0.0f));
        const std::string before = camera.to_json().to_string();
        const core::json::document coincident = core::json::object({
          {"position", core::json::array({1.0, 1.0, 1.0})},
          {"target", core::json::array({1.0, 1.0, 1.0})},
        });
        CONJURE_CHECK_ERROR(camera.apply_json(coincident.root()), protocol_error_code::INVALID_ARGS);
        CHECK(camera.to_json().to_string() == before);
        // A target alone that lands on the current position is refused too.
        const core::json::document ontoPosition = core::json::object({
          {"target", core::json::array({0.0, 0.0, 10.0})},
        });
        CONJURE_CHECK_ERROR(camera.apply_json(ontoPosition.root()), protocol_error_code::INVALID_ARGS);
        CHECK(camera.to_json().to_string() == before);
        // Points 0.02 apart (more than the 0.01 minimum) are still a direction.
        const core::json::document close = core::json::object({
          {"position", core::json::array({1.0, 1.0, 1.0})},
          {"target", core::json::array({1.0, 1.0, 0.98})},
        });
        CONJURE_REQUIRE_OK(camera.apply_json(close.root()));
        CONJURE_CHECK_APPROX(camera.target(), math::vec3(1.0f, 1.0f, 0.98f));
    }

    TEST_CASE("regression - the fov crosses the protocol in degrees, as the catalogue says") {
        editor_camera camera = {};
        CONJURE_REQUIRE_OK(camera.apply_json(core::json::object({{"fov", 60.0}}).root()));
        CHECK(camera.vertical_fov() == doctest::Approx(math::radians(60.0f)));
        CHECK(camera.to_json().root()["fov"].as_f32() == doctest::Approx(60.0f));
        CONJURE_REQUIRE_OK(camera.apply_json(core::json::object({{"fov", 1.0}}).root()));
        CHECK(camera.vertical_fov() == doctest::Approx(math::radians(1.0f)));
        // The radian-sized values an older client would send are still angles, just tiny ones; 180 and above
        // are not a perspective.
        CONJURE_CHECK_ERROR(
          camera.apply_json(core::json::object({{"fov", 180.0}}).root()),
          protocol_error_code::INVALID_ARGS
        );
        CONJURE_CHECK_ERROR(
          camera.apply_json(core::json::object({{"fov", 0.0}}).root()),
          protocol_error_code::INVALID_ARGS
        );
        CHECK(camera.vertical_fov() == doctest::Approx(math::radians(1.0f)));
    }

    TEST_CASE("editor_camera - orthographic_zoom is 1 at the default height, more closer in, less further out") {
        editor_camera camera = {};
        // The camera starts at the height view.set_mode 2d gives the 2D view: its 100 %.
        CHECK(editor_camera::DEFAULT_ORTHOGRAPHIC_HEIGHT == 10.0f);
        CHECK(camera.orthographic_height() == editor_camera::DEFAULT_ORTHOGRAPHIC_HEIGHT);
        CHECK(camera.orthographic_zoom() == doctest::Approx(1.0f));
        camera.set_orthographic(true);
        camera.set_orthographic_height(4.0f);
        CHECK(camera.orthographic_zoom() == doctest::Approx(2.5f));
        camera.set_orthographic_height(40.0f);
        CHECK(camera.orthographic_zoom() == doctest::Approx(0.25f));
        // The wheel's zoom scales the height, so the zoom by its inverse.
        camera.set_orthographic_height(editor_camera::DEFAULT_ORTHOGRAPHIC_HEIGHT);
        camera.zoom(0.5f);
        CHECK(camera.orthographic_zoom() == doctest::Approx(2.0f));
        // The height never reaches zero (zoom stops at a hundredth, set_orthographic_height refuses it): the zoom stays
        // finite.
        camera.zoom(1.0e-9f);
        CHECK(std::isfinite(camera.orthographic_zoom()));
        CHECK(camera.orthographic_zoom() == doctest::Approx(editor_camera::DEFAULT_ORTHOGRAPHIC_HEIGHT / 0.01f));
        camera.set_orthographic_height(0.0f);
        camera.set_orthographic_height(-1.0f);
        CHECK(std::isfinite(camera.orthographic_zoom()));
        // In perspective it still reads the height, which only the 2D view shows as a zoom.
        camera.set_orthographic(false);
        CHECK(camera.orthographic_zoom() == doctest::Approx(1000.0f));
    }

    TEST_CASE("regression - phase4b follow-3 an orthographic height is held to a range whose zoom stays finite") {
        // apply_json took any positive height: at 2e-38, 10 / height overflowed to infinity, which a JSON document
        // cannot hold (view.mode asserted in Debug and reported null in a release build).
        editor_camera camera = {};
        camera.set_orthographic(true);
        camera.set_orthographic_height(2.0e-38f);
        CHECK(camera.orthographic_height() == editor_camera::MIN_ORTHOGRAPHIC_HEIGHT);
        CHECK(std::isfinite(camera.orthographic_zoom()));
        camera.set_orthographic_height(3.0e38f);
        CHECK(camera.orthographic_height() == editor_camera::MAX_ORTHOGRAPHIC_HEIGHT);
        CHECK(std::isfinite(camera.orthographic_zoom()));
        CHECK(camera.orthographic_zoom() > 0.0f);
        // The wheel stops at the range's ends too.
        camera.set_orthographic_height(editor_camera::DEFAULT_ORTHOGRAPHIC_HEIGHT);
        for (int step = 0; step < 200; ++step) {
            camera.zoom(4.0f);
        }
        CHECK(camera.orthographic_height() == editor_camera::MAX_ORTHOGRAPHIC_HEIGHT);
        // Through view.set_camera's members.
        CONJURE_REQUIRE_OK(camera.apply_json(core::json::object({{"orthographicHeight", 2.0e-38f}}).root()));
        CHECK(camera.orthographic_height() == editor_camera::MIN_ORTHOGRAPHIC_HEIGHT);
        CONJURE_REQUIRE_OK(camera.apply_json(core::json::object({{"orthographicHeight", 1.0e30f}}).root()));
        CHECK(camera.orthographic_height() == editor_camera::MAX_ORTHOGRAPHIC_HEIGHT);
        CHECK(std::isfinite(camera.orthographic_zoom()));
    }
}
