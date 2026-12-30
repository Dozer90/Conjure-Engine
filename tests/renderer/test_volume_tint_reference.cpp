#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"

#include "hlsl_shim_glm.h"

#include "conjure/renderer/render_scene.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <cmath>
#include <initializer_list>

// The tint of a Post Process Volume in the Scene view, compiled natively (docs/design/02_renderer.md 10):
// engine/shaders/shared/volume_tint.hlsli is included through the HLSL shim and held to region_weight(), the strength
// the volume's effects really have at a point, so the picture in the Scene view cannot tell another story than the
// effects do. The nearest point of a view ray is held to a search along the ray, never to the shader's own steps.

#ifndef CONJURE_TEST_VOLUME_TINT_HLSLI
    #error "CONJURE_TEST_VOLUME_TINT_HLSLI must name engine/shaders/shared/volume_tint.hlsli"
#endif

CONJURE_HLSL_SOURCE_BEGIN

namespace conjure::testing::hlsl {
#include CONJURE_TEST_VOLUME_TINT_HLSLI
}

CONJURE_HLSL_SOURCE_END

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;

namespace shader = conjure::testing::hlsl;

using shader::to_shader;

namespace {

    const math::vec3 HALF_SIZE(2.0f, 1.0f, 1.5f);

    constexpr f32 RADIUS = 1.5f;
    constexpr f32 FAR_AWAY = 100.0f;

    [[nodiscard]] post_process_shape box_with(f32 fade) {
        post_process_shape shape = {};
        shape.halfSize = HALF_SIZE;
        shape.fadeDistance = fade;
        return shape;
    }

    [[nodiscard]] post_process_shape sphere_with(f32 fade) {
        post_process_shape shape = {};
        shape.radius = RADIUS;
        shape.fadeDistance = fade;
        return shape;
    }

    [[nodiscard]] f32 weight(const post_process_shape &shape, const math::vec3 &point) {
        return shader::volume_weight(to_shader(point), to_shader(shape.halfSize), shape.radius, shape.fadeDistance);
    }

    /// <summary>
    /// What the tint counts on the ray from 'eye' through 'target', which ends on a surface 'stop' metres away.
    /// </summary>
    [[nodiscard]] f32 crossings(
      const post_process_shape &shape,
      const math::vec3 &eye,
      const math::vec3 &target,
      f32 stop = FAR_AWAY
    ) {
        return shader::volume_crossings(
          to_shader(eye),
          to_shader(glm::normalize(target - eye)),
          stop,
          to_shader(shape.halfSize),
          shape.radius,
          shape.fadeDistance
        );
    }

    /// <summary>
    /// The same for a flat view, whose rays all run along -Z.
    /// </summary>
    [[nodiscard]] f32 flat_crossings(const post_process_shape &shape, const math::vec3 &eye, f32 stop = FAR_AWAY) {
        return shader::volume_crossings_flat(
          to_shader(eye),
          to_shader(math::vec3(0.0f, 0.0f, -1.0f)),
          stop,
          to_shader(shape.halfSize),
          shape.radius,
          shape.fadeDistance
        );
    }

    [[nodiscard]] f32 distance_to_box(const math::vec3 &point) {
        return glm::length(glm::max(glm::abs(point) - HALF_SIZE, math::vec3(0.0f)));
    }

    /// <summary>
    /// The least distance between a line and the box. The distance is convex along a line, so thirds find it.
    /// </summary>
    [[nodiscard]] f32 searched_distance(const math::vec3 &origin, const math::vec3 &ray) {
        f32 low = -20.0f;
        f32 high = 20.0f;
        for (u32 step = 0; step < 48; ++step) {
            const f32 third = (high - low) / 3.0f;
            if (distance_to_box(origin + ray * (low + third)) <= distance_to_box(origin + ray * (high - third))) {
                high -= third;
            } else {
                low += third;
            }
        }
        return distance_to_box(origin + ray * ((low + high) * 0.5f));
    }
}

TEST_SUITE("renderer/volume_tint") {
    TEST_CASE("volume_weight - the tint is as strong as the volume's effects at every point") {
        post_process_shape shape = {};
        SUBCASE("a box with a fade") {
            shape = box_with(1.25f);
        }
        SUBCASE("a box without a fade") {
            shape = box_with(0.0f);
        }
        SUBCASE("a sphere with a fade") {
            shape = sphere_with(1.25f);
        }
        SUBCASE("a sphere without a fade") {
            shape = sphere_with(0.0f);
        }
        f32 worst = 0.0f;
        math::vec3 where(0.0f);
        u32 full = 0;
        u32 none = 0;
        for (u32 index = 0; index < 22 * 22 * 22; ++index) {
            const math::vec3 cell(math::uvec3(index % 22, index / 22 % 22, index / 484));
            const math::vec3 point = cell * 0.37f - 4.0f;
            const f32 expected = region_weight(shape, point);
            const f32 difference = std::abs(weight(shape, point) - expected);
            if (difference > worst) {
                worst = difference;
                where = point;
            }
            full += expected == 1.0f ? 1u : 0u;
            none += expected == 0.0f ? 1u : 0u;
        }
        CAPTURE(where);
        CHECK(worst < 1.0e-4f);
        // The grid reaches the inside and the outside.
        CHECK(full > 100);
        CHECK(none > 1000);
    }

    TEST_CASE("volume_weight - falls smoothly from the solid outline to the dashed one") {
        const auto box = box_with(2.0f);
        const auto sphere = sphere_with(2.0f);
        const std::array<math::vec2, 6> expected = {{
          {-0.5f, 1.0f}, {0.0f, 1.0f}, {0.5f, 0.84375f}, {1.0f, 0.5f}, {1.5f, 0.15625f}, {2.0f, 0.0f},
        }};
        for (const auto &step : expected) {
            CAPTURE(step.x);
            CONJURE_CHECK_APPROX(weight(box, math::vec3(-HALF_SIZE.x - step.x, 0.0f, 0.0f)), step.y);
            CONJURE_CHECK_APPROX(weight(box, math::vec3(0.0f, 0.5f, HALF_SIZE.z + step.x)), step.y);
            CONJURE_CHECK_APPROX(weight(sphere, math::vec3(0.0f, -RADIUS - step.x, 0.0f)), step.y);
        }
    }

    TEST_CASE("volume_weight - the fade of a box is as wide past a corner as beside a face") {
        const auto box = box_with(2.0f);
        // 0.6 and 0.8 of a metre past an edge, and 2/3, 2/3, and 1/3 past a corner, are one metre away.
        CONJURE_CHECK_APPROX(weight(box, HALF_SIZE + math::vec3(0.6f, 0.8f, 0.0f)), 0.5f);
        CONJURE_CHECK_APPROX(weight(box, -HALF_SIZE - math::vec3(2.0f, 2.0f, 1.0f) / 3.0f), 0.5f);
        CHECK(weight(box, HALF_SIZE + math::vec3(1.5f, 1.5f, 0.0f)) == 0.0f);
    }

    TEST_CASE("volume_weight - without a fade the outline itself still belongs to the volume") {
        const auto box = box_with(0.0f);
        CHECK(weight(box, HALF_SIZE) == 1.0f);
        CHECK(weight(box, HALF_SIZE + math::vec3(0.0f, 0.001f, 0.0f)) == 0.0f);
        const auto sphere = sphere_with(0.0f);
        CHECK(weight(sphere, math::vec3(0.0f, 0.0f, RADIUS)) == 1.0f);
        CHECK(weight(sphere, math::vec3(0.0f, 0.0f, RADIUS + 0.001f)) == 0.0f);
    }

    TEST_CASE("closest_to_box - finds the nearest point of every line, through the box and past it") {
        constexpr std::array<f32, 4> PLACES = {-5.0f, -1.3f, 0.4f, 3.0f};
        constexpr std::array<f32, 4> SLOPES = {-1.0f, 0.0f, 0.35f, 0.8f};
        f32 worst = 0.0f;
        math::vec3 worstOrigin(0.0f);
        math::vec3 worstRay(0.0f);
        u32 through = 0;
        u32 past = 0;
        for (u32 index = 0; index < 64 * 64; ++index) {
            const math::vec3 origin(PLACES[index % 4], PLACES[index / 4 % 4], PLACES[index / 16 % 4]);
            const math::vec3 slope(SLOPES[index / 64 % 4], SLOPES[index / 256 % 4], SLOPES[index / 1024]);
            if (slope == math::vec3(0.0f)) {
                continue;
            }
            const math::vec3 ray = glm::normalize(slope);
            const f32 t = shader::closest_to_box(to_shader(origin), to_shader(ray), to_shader(HALF_SIZE));
            const f32 found = distance_to_box(origin + ray * t);
            const f32 excess = found - searched_distance(origin, ray);
            if (!(excess <= worst)) {
                worst = excess;
                worstOrigin = origin;
                worstRay = ray;
            }
            through += found == 0.0f ? 1u : 0u;
            past += found > 0.1f ? 1u : 0u;
        }
        CAPTURE(worstOrigin);
        CAPTURE(worstRay);
        CHECK(worst < 1.0e-3f);
        CHECK(through > 100);
        CHECK(past > 100);
    }

    TEST_CASE("volume_crossings - a surface inside is tinted once and one behind the whole shape twice") {
        post_process_shape shape = {};
        f32 fade = 0.0f;
        SUBCASE("a box without a fade") {
            shape = box_with(fade);
        }
        SUBCASE("a box with a fade") {
            fade = 1.0f;
            shape = box_with(fade);
        }
        SUBCASE("a sphere without a fade") {
            shape = sphere_with(fade);
        }
        SUBCASE("a sphere with a fade") {
            fade = 1.0f;
            shape = sphere_with(fade);
        }
        // Both shapes reach 1.5 m from their centre towards the eye.
        const math::vec3 eye(0.0f, 0.0f, 10.0f);
        const math::vec3 centre(0.0f);
        CHECK(crossings(shape, eye, centre, 5.0f) == 0.0f);
        CHECK(crossings(shape, eye, centre, 8.4f - fade) == 0.0f);
        CONJURE_CHECK_APPROX(crossings(shape, eye, centre, 9.0f), 1.0f);
        CONJURE_CHECK_APPROX(crossings(shape, eye, centre, 11.0f), 1.0f);
        CONJURE_CHECK_APPROX(crossings(shape, eye, centre, 12.0f + fade), 2.0f);
        CONJURE_CHECK_APPROX(crossings(shape, eye, centre), 2.0f);
        // A ray beside the shape and one that leaves it behind.
        CHECK(crossings(shape, eye, math::vec3(0.0f, 4.0f, 0.0f)) == 0.0f);
        CHECK(crossings(shape, eye, math::vec3(0.0f, 0.0f, 20.0f)) == 0.0f);
    }

    TEST_CASE("volume_crossings - surfaces in the fade and rays through its rim are tinted in part") {
        const math::vec3 eye(0.0f, 0.0f, 10.0f);
        const math::vec3 centre(0.0f);
        for (const auto &shape : {box_with(1.0f), sphere_with(1.0f)}) {
            CAPTURE(shape.radius);
            CONJURE_CHECK_APPROX(crossings(shape, eye, centre, 8.0f), 0.5f);
            CONJURE_CHECK_APPROX(crossings(shape, eye, centre, 12.0f), 1.5f);
        }
        // Beside the box, along its side and half way out: into the rim and out of it again.
        const math::vec3 beside(0.0f, HALF_SIZE.y + 0.5f, 10.0f);
        CONJURE_CHECK_APPROX(crossings(box_with(1.0f), beside, math::vec3(0.0f, beside.y, 0.0f)), 1.0f);
        const math::vec3 around(RADIUS + 0.5f, 0.0f, 10.0f);
        CONJURE_CHECK_APPROX(crossings(sphere_with(1.0f), around, math::vec3(around.x, 0.0f, 0.0f)), 1.0f);
    }

    TEST_CASE("volume_crossings - an eye inside sees no tint on the surfaces around it") {
        for (const auto &shape : {box_with(1.0f), sphere_with(1.0f), box_with(0.0f), sphere_with(0.0f)}) {
            CAPTURE(shape.radius);
            CAPTURE(shape.fadeDistance);
            CHECK(crossings(shape, math::vec3(0.5f, 0.0f, 0.0f), math::vec3(0.0f, 0.5f, -1.0f), 0.75f) == 0.0f);
        }
    }

    TEST_CASE("volume_crossings_flat - a flat view that starts inside sees the same tint as one from outside") {
        for (const auto &shape : {box_with(1.0f), sphere_with(1.0f), box_with(0.0f), sphere_with(0.0f)}) {
            CAPTURE(shape.radius);
            CAPTURE(shape.fadeDistance);
            const math::vec3 inside(0.0f, 0.0f, 1.0f);
            const math::vec3 outside(0.0f, 0.0f, 10.0f);
            CONJURE_CHECK_APPROX(flat_crossings(shape, inside), 2.0f);
            CONJURE_CHECK_APPROX(flat_crossings(shape, outside), 2.0f);
            // A wall in the middle of the shape.
            CONJURE_CHECK_APPROX(flat_crossings(shape, inside, 1.0f), 1.0f);
            CONJURE_CHECK_APPROX(flat_crossings(shape, outside, 10.0f), 1.0f);
            // Behind the camera, or beside the ray, nothing of the shape is seen.
            CHECK(flat_crossings(shape, math::vec3(0.0f, 0.0f, -10.0f)) == 0.0f);
            CHECK(flat_crossings(shape, math::vec3(0.0f, 6.0f, 0.0f)) == 0.0f);
        }
    }

    TEST_CASE("volume_crossings - a box without a fade has no holes at any slant") {
        const auto box = box_with(0.0f);
        const math::vec3 eye(7.3f, 4.1f, 8.9f);
        u32 holes = 0;
        math::vec3 where(0.0f);
        for (u32 index = 0; index < 20 * 20 * 20; ++index) {
            const math::vec3 cell(math::uvec3(index % 20, index / 20 % 20, index / 400));
            const math::vec3 target = (cell / 10.0f - 0.95f) * HALF_SIZE;
            if (!approx_equal(crossings(box, eye, target), 2.0f)) {
                ++holes;
                where = target;
            }
        }
        CAPTURE(where);
        CHECK(holes == 0);
    }

    TEST_CASE("volume_opacity - each boundary covers 15 percent of what lies behind it") {
        CHECK(shader::volume_opacity(0.0f) == 0.0f);
        CONJURE_CHECK_APPROX(shader::volume_opacity(1.0f), 0.15f);
        CONJURE_CHECK_APPROX(shader::volume_opacity(2.0f), 0.2775f);
    }
}
