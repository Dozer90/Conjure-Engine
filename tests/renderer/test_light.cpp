#include "conjure/testing/doctest.h"

#include "hlsl_shim.h"

#include "conjure/testing/approx.h"

#include "conjure/renderer/camera.h"
#include "conjure/renderer/light.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <initializer_list>
#include <string_view>

CONJURE_HLSL_SOURCE_BEGIN
namespace conjure::testing::hlsl {
#include CONJURE_TEST_TILE_HLSLI
}
CONJURE_HLSL_SOURCE_END

// light.h (docs/design/02_renderer.md 2.4): the extraction contract's light record, glTF units and
// the atlas tile size rounding.

using namespace conjure;
using namespace conjure::renderer;
using namespace conjure::testing;

namespace {
    [[nodiscard]] hlsl::float4x4 shader_projection(const camera &view, f32 aspect) {
        const math::mat4 projection = clip_from_view(view, aspect);
        hlsl::float4x4 clip = {};
        for (int index = 0; index < 4; ++index) {
            const math::vec4 column = projection[index];
            clip.rows[index] = hlsl::float4(column.x, column.y, column.z, column.w);
        }
        return clip;
    }
}

TEST_SUITE("renderer/light") {

    TEST_CASE("light - an off-axis orthographic tile keeps its four sides at every depth") {
        camera view = {};
        view.projection = projection_type::ORTHOGRAPHIC;
        view.orthographicHeight = 20.0f;
        view.farPlane = 100.0f;
        const auto clip = shader_projection(view, 2.0f);
        // The tile spans x = 5..7.5 and y = -2.5..0. All four edges cut through spheres at the same
        // places close to the eye and near the far plane.
        const auto tile = hlsl::light_tile_planes(clip, hlsl::float2(0.25f, 0.0f), hlsl::float2(0.375f, -0.25f));
        for (const f32 z : {-2.0f, -90.0f}) {
            CAPTURE(z);
            const auto inside = [&](f32 x, f32 y) {
                for (const auto &side : tile.sides) {
                    if (!hlsl::sphere_inside(side, hlsl::float3(x, y, z), 0.5f)) {
                        return false;
                    }
                }
                return true;
            };
            CHECK(inside(6.0f, -1.0f));
            CHECK(inside(4.6f, -1.0f));
            CHECK_FALSE(inside(4.4f, -1.0f));
            CHECK_FALSE(inside(8.1f, -1.0f));
            CHECK_FALSE(inside(6.0f, 0.6f));
            CHECK_FALSE(inside(6.0f, -3.1f));
        }
    }

    TEST_CASE("light - a perspective tile widens with depth and admits a sphere across its sloping side") {
        camera view = {};
        view.projection = projection_type::PERSPECTIVE;
        view.verticalFovRadians = math::PI * 0.5f;
        const auto clip = shader_projection(view, 1.0f);
        const auto tile = hlsl::light_tile_planes(clip, hlsl::float2(0.5f, 0.25f), hlsl::float2(0.75f, -0.25f));
        // The left side is x + z / 2 = 0. Its distance from (0, 0, -2) is 0.894 m.
        CHECK(hlsl::sphere_inside(tile.sides[0], hlsl::float3(0, 0, -2), 0.9f));
        CHECK_FALSE(hlsl::sphere_inside(tile.sides[0], hlsl::float3(0, 0, -2), 0.89f));
        CHECK_FALSE(hlsl::sphere_inside(tile.sides[1], hlsl::float3(3, 0, -2), 0.1f));
        for (const auto &side : tile.sides) {
            CHECK(hlsl::sphere_inside(side, hlsl::float3(3, 0, -5), 0.1f));
        }
    }

    TEST_CASE("light - off-centre tile planes keep skew and jitter through the full projection") {
        // In view space clip X = 2x + y + z + 1, Y = -x + 3y - z - 2 and W = x + 2y - z + 1.
        // Use a skewed frustum so neither the screen axes nor W can drop a term.
        hlsl::float4x4 clip = {};
        clip.rows[0] = hlsl::float4(2, -1, 0, 1);
        clip.rows[1] = hlsl::float4(1, 3, 0, 2);
        clip.rows[2] = hlsl::float4(1, -1, 0, -1);
        clip.rows[3] = hlsl::float4(1, -2, 1, 1);
        const auto tile = hlsl::light_tile_planes(clip, hlsl::float2(-0.5f, 0.75f), hlsl::float2(0.5f, -0.25f));
        // Substitute the four edges into the clip inequalities, clearing fractions before normalising.
        const auto check = [&](int index, math::vec3 normal, f32 offset) {
            CAPTURE(index);
            const auto &plane = tile.sides[index];
            const f32 scale = glm::length(normal);
            CONJURE_CHECK_APPROX(math::vec3(plane.x, plane.y, plane.z), normal / scale);
            CHECK(plane.w == doctest::Approx(offset / scale));
        };
        check(0, math::vec3(5, 4, 1), 3.0f);       // 2X + W
        check(1, math::vec3(-3, 0, -3), -1.0f);    // W - 2X
        check(2, math::vec3(7, -6, 1), 11.0f);     // 3W - 4Y
        check(3, math::vec3(-3, 14, -5), -7.0f);   // 4Y + W
    }

    TEST_CASE("light - the defaults are a 10 candela white point light without shadows") {
        const light value = {};
        CHECK(value.type == light_type::POINT);
        CONJURE_CHECK_APPROX(value.position, math::vec3(0.0f));
        CONJURE_CHECK_APPROX(value.direction, math::vec3(0.0f, -1.0f, 0.0f));
        CONJURE_CHECK_APPROX(value.colour, math::vec3(1.0f));
        CHECK(value.intensity == doctest::Approx(10.0f));
        CHECK(value.range == doctest::Approx(10.0f));
        CHECK(value.innerConeRadians == doctest::Approx(0.4f));
        CHECK(value.outerConeRadians == doctest::Approx(0.6f));
        CHECK(value.sourceRadius == doctest::Approx(0.05f));
        CHECK_FALSE(value.castsShadows);
        CHECK(value.filter == shadow_filter::DEFAULT);
        CHECK(value.shadowResolution == 512);
        CHECK(value == light());
    }

    TEST_CASE("light - clamp_shadow_resolution rounds to the nearest of 256, 512 and 1024") {
        CHECK(clamp_shadow_resolution(0) == 256);
        CHECK(clamp_shadow_resolution(1) == 256);
        CHECK(clamp_shadow_resolution(256) == 256);
        CHECK(clamp_shadow_resolution(300) == 256);
        CHECK(clamp_shadow_resolution(383) == 256);
        CHECK(clamp_shadow_resolution(400) == 512);
        CHECK(clamp_shadow_resolution(512) == 512);
        CHECK(clamp_shadow_resolution(700) == 512);
        CHECK(clamp_shadow_resolution(900) == 1024);
        CHECK(clamp_shadow_resolution(1024) == 1024);
        CHECK(clamp_shadow_resolution(4096) == 1024);
        CHECK(clamp_shadow_resolution(65535) == 1024);
        CHECK(MIN_SHADOW_TILE_SIZE == 256);
        CHECK(MAX_SHADOW_TILE_SIZE == 1024);
    }

    TEST_CASE("light - to_string names every light type and shadow filter") {
        CHECK(to_string(light_type::DIRECTIONAL) == "DIRECTIONAL");
        CHECK(to_string(light_type::POINT) == "POINT");
        CHECK(to_string(light_type::SPOT) == "SPOT");
        CHECK(to_string(shadow_filter::DEFAULT) == "DEFAULT");
        CHECK(to_string(shadow_filter::HARD) == "HARD");
        CHECK(to_string(shadow_filter::PCF) == "PCF");
        CHECK(to_string(shadow_filter::PCSS) == "PCSS");
        CHECK_FALSE(to_string(static_cast<light_type>(200)).empty());
        CHECK_FALSE(to_string(static_cast<shadow_filter>(200)).empty());
    }

    TEST_CASE("light - equality covers every field") {
        light a = {};
        light b = a;
        CHECK(a == b);
        b.shadowResolution = 1024;
        CHECK_FALSE(a == b);
        b = a;
        b.filter = shadow_filter::PCSS;
        CHECK_FALSE(a == b);
        b = a;
        b.direction.x = 0.1f;
        CHECK_FALSE(a == b);
        b = a;
        b.entityId = 7;
        CHECK_FALSE(a == b);
        CHECK(light().entityId == 0);
    }
}
