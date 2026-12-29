#include "conjure/testing/doctest.h"

#include "hlsl_shim_glm.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <utility>
#include <vector>

// The GTAO estimator compiled natively (docs/design/02_renderer.md R10, 3.7, 10): engine/shaders/shared/gtao.hlsli is
// included through the HLSL shim, so the very slice set-up, horizon search and visibility integral the GPU runs are
// checked here on analytic depth, on every platform and without a GPU: a floor seen from a standing eye height, alone
// or with a wall across it, ray-cast exactly at each depth texel centre the search asks for. The 16 rotations of
// the 4x4 pattern are averaged as the blur averages them.

#ifndef CONJURE_TEST_GTAO_HLSLI
    #error "CONJURE_TEST_GTAO_HLSLI must name engine/shaders/shared/gtao.hlsli"
#endif

namespace conjure::testing::hlsl {
    /// <summary>
    /// The depth hook gtao.hlsli calls: the view-space position of the depth texel centred on 'pixel', taken from
    /// the source the running case installed with position_source_scope.
    /// </summary>
    [[nodiscard]] float3 gtao_view_position(float2 pixel);
}

// C++ has no [unroll].
#define CONJURE_GTAO_UNROLL
CONJURE_HLSL_SOURCE_BEGIN

namespace conjure::testing::hlsl {
#include CONJURE_TEST_GTAO_HLSLI
}

CONJURE_HLSL_SOURCE_END

using namespace conjure;

namespace shader = conjure::testing::hlsl;

using shader::to_shader;

namespace {

    using position_source = std::function<shader::float3(shader::float2)>;

    class position_source_scope;

    position_source_scope *sActiveScope = nullptr;   // the scope gtao_view_position reads, one at a time

    /// <summary>
    /// Installs the positions gtao_view_position returns for the scope's lifetime and records every pixel the
    /// estimator asked for.
    /// </summary>
    class position_source_scope {
        private:
            position_source mSource = {};
            std::vector<shader::float2> mRequested = {};

        public:
            explicit position_source_scope(position_source source) :
                mSource(std::move(source)) {
                REQUIRE(sActiveScope == nullptr);
                sActiveScope = this;
            }

            ~position_source_scope() {
                sActiveScope = nullptr;
            }

            position_source_scope(const position_source_scope &) = delete;
            position_source_scope &operator=(const position_source_scope &) = delete;

        public:
            [[nodiscard]] shader::float3 position_at(shader::float2 pixel) {
                mRequested.push_back(pixel);
                return mSource(pixel);
            }

            [[nodiscard]] const std::vector<shader::float2> &requested() const noexcept {
                return mRequested;
            }

            void forget_requests() noexcept {
                mRequested.clear();
            }
    };

    constexpr f32 RADIUS = 1.0f;       // ssao_settings defaults
    constexpr f32 THICKNESS = 0.5f;
    constexpr u32 ROTATIONS = 16;      // the 4x4 pattern the blur averages over

    /// <summary>
    /// An eye 'eyeHeight' metres over the floor y = 0 at z = eyeZ, pitched down by 'pitchRadians', seeing a
    /// 640 x 360 target through a 60 degree vertical field of view, as the ssao_only golden scene does; with 'wall'
    /// a wall 3 m high faces the eye across the floor at z = wallZ.
    /// </summary>
    struct analytic_view {
        math::vec2 viewportSize = math::vec2(640.0f, 360.0f);
        f32 verticalFovRadians = math::PI / 3.0f;
        f32 eyeHeight = 1.6f;
        f32 eyeZ = 3.5f;
        f32 pitchRadians = math::PI / 18.0f;
        bool wall = false;
        f32 wallZ = -1.5f;
        f32 wallHeight = 3.0f;

        [[nodiscard]] f32 projection_scale_y() const {
            return 1.0f / std::tan(0.5f * verticalFovRadians);
        }

        [[nodiscard]] f32 projection_scale_x() const {
            return projection_scale_y() * viewportSize.y / viewportSize.x;
        }

        [[nodiscard]] math::vec3 eye() const {
            return math::vec3(0.0f, eyeHeight, eyeZ);
        }

        // The view basis in world space: +X right, +Y up and +Z back, the eye looking down -Z.
        [[nodiscard]] math::vec3 up() const {
            return math::vec3(0.0f, std::cos(pitchRadians), -std::sin(pitchRadians));
        }

        [[nodiscard]] math::vec3 back() const {
            return math::vec3(0.0f, std::sin(pitchRadians), std::cos(pitchRadians));
        }

        [[nodiscard]] math::vec3 to_world(const math::vec3 &direction) const {
            return math::vec3(1.0f, 0.0f, 0.0f) * direction.x + up() * direction.y + back() * direction.z;
        }

        [[nodiscard]] math::vec3 to_view(const math::vec3 &direction) const {
            return math::vec3(direction.x, glm::dot(direction, up()), glm::dot(direction, back()));
        }
    };

    /// <summary>
    /// What the ray through a pixel centre hits: the view-space position and normal; a ray that misses ends 10 km
    /// away, where no sample of a 1 m radius reaches.
    /// </summary>
    struct surface_hit {
        math::vec3 position = math::vec3(0.0f);
        math::vec3 normal = math::vec3(0.0f, 0.0f, 1.0f);
    };

    [[nodiscard]] surface_hit cast_ray(const analytic_view &view, shader::float2 pixel) {
        const f32 ndcX = pixel.x / view.viewportSize.x * 2.0f - 1.0f;
        const f32 ndcY = 1.0f - pixel.y / view.viewportSize.y * 2.0f;
        const math::vec3 direction =
          glm::normalize(math::vec3(ndcX / view.projection_scale_x(), ndcY / view.projection_scale_y(), -1.0f));
        const math::vec3 worldDirection = view.to_world(direction);

        f32 nearest = 1.0e4f;
        math::vec3 worldNormal = -worldDirection;
        if (worldDirection.y < 0.0f) {
            nearest = -view.eyeHeight / worldDirection.y;
            worldNormal = math::vec3(0.0f, 1.0f, 0.0f);
        }
        if (view.wall && worldDirection.z < 0.0f) {
            const f32 distance = (view.wallZ - view.eyeZ) / worldDirection.z;
            const f32 height = view.eyeHeight + worldDirection.y * distance;
            if (height >= 0.0f && height <= view.wallHeight && distance < nearest) {
                nearest = distance;
                worldNormal = math::vec3(0.0f, 0.0f, 1.0f);
            }
        }
        surface_hit hit = {};
        hit.position = direction * nearest;
        hit.normal = view.to_view(worldNormal);
        return hit;
    }

    /// <summary>
    /// The depth texel centre the world point 'world' projects into.
    /// </summary>
    [[nodiscard]] shader::float2 pixel_of(const analytic_view &view, const math::vec3 &world) {
        const math::vec3 position = view.to_view(world - view.eye());
        const f32 ndcX = view.projection_scale_x() * position.x / -position.z;
        const f32 ndcY = view.projection_scale_y() * position.y / -position.z;
        const f32 x = (ndcX + 1.0f) * 0.5f * view.viewportSize.x;
        const f32 y = (1.0f - ndcY) * 0.5f * view.viewportSize.y;
        return shader::float2(std::floor(x) + 0.5f, std::floor(y) + 0.5f);
    }

    [[nodiscard]] position_source analytic_source(const analytic_view &view) {
        return [view](shader::float2 pixel) {
            return to_shader(cast_ray(view, pixel).position);
        };
    }

    /// <summary>
    /// gtao_visibility at 'pixel' of 'view' for each of the pattern's 16 rotations.
    /// </summary>
    [[nodiscard]] std::array<f32, ROTATIONS> rotations_at(const analytic_view &view, shader::float2 pixel) {
        const surface_hit hit = cast_ray(view, pixel);
        const shader::float2 viewportSize(view.viewportSize.x, view.viewportSize.y);
        const shader::float2 halfSize(std::floor(view.viewportSize.x * 0.5f), std::floor(view.viewportSize.y * 0.5f));
        std::array<f32, ROTATIONS> values = {};
        for (u32 rotation = 0; rotation < ROTATIONS; ++rotation) {
            const f32 noise = (static_cast<f32>(rotation) + 0.5f) / static_cast<f32>(ROTATIONS);
            values[rotation] = shader::gtao_visibility(
              pixel,
              viewportSize,
              halfSize,
              to_shader(hit.position),
              to_shader(hit.normal),
              view.projection_scale_y(),
              RADIUS,
              THICKNESS,
              noise,
              false
            );
        }
        return values;
    }

    /// <summary>
    /// The mean over the 16 rotations: what the blur leaves on a surface that is flat over the 4x4 block.
    /// </summary>
    [[nodiscard]] f32 blurred_visibility(const analytic_view &view, shader::float2 pixel) {
        const std::array<f32, ROTATIONS> values = rotations_at(view, pixel);
        f32 sum = 0.0f;
        for (const f32 value : values) {
            sum += value;
        }
        return sum / static_cast<f32>(ROTATIONS);
    }

    /// <summary>
    /// The cosine-weighted visibility of a slice between horizon angles 'negative' and 'positive' for a normal at
    /// angle 'normalAngle' in the slice plane, integrated numerically (the |sin| is the slice's projected
    /// solid angle): the reference gtao_slice_visibility's closed form must equal.
    /// </summary>
    [[nodiscard]] f32 integrated_visibility(f32 normalAngle, f32 negative, f32 positive) {
        constexpr u32 STEPS = 20000;
        const f64 width = (static_cast<f64>(positive) - static_cast<f64>(negative)) / STEPS;
        f64 sum = 0.0;
        for (u32 step = 0; step < STEPS; ++step) {
            const f64 angle = static_cast<f64>(negative) + (static_cast<f64>(step) + 0.5) * width;
            sum += std::cos(angle - static_cast<f64>(normalAngle)) * std::fabs(std::sin(angle)) * width;
        }
        return static_cast<f32>(sum);
    }

    [[nodiscard]] shader::gtao_slice slice_with_normal_angle(f32 normalAngle) {
        const shader::gtao_slice slice = {normalAngle, std::cos(normalAngle), 1.0f, 1.0f};
        return slice;
    }
}

shader::float3 conjure::testing::hlsl::gtao_view_position(float2 pixel) {
    REQUIRE(sActiveScope != nullptr);
    return sActiveScope->position_at(pixel);
}

TEST_SUITE("renderer/gtao_reference") {

    TEST_CASE("regression - code sweep W5-GTAO-FIX a slice's visibility is the cosine integral between its own two "
              "horizons") {
        // The horizon found along +direction bounds the positive side of the slice and the one along -direction
        // the negative side, the side the normal's signed angle also counts from. The two were swapped, so the
        // floor seen at a grazing angle, its normal tilted toward -direction, lost a wedge twice its tilt and read
        // grey everywhere, and an occluder's horizon landed on the side the clamp then discarded.
        struct slice_case {
            f32 normalAngle = 0.0f;
            f32 negative = 0.0f;   // horizon angles from the view vector
            f32 positive = 0.0f;
        };
        const std::array<slice_case, 6> cases = {{
          {0.0f, -0.5f * math::PI, 0.5f * math::PI},                // facing the eye, open
          {-1.2f, -1.2f - 0.5f * math::PI, -1.2f + 0.5f * math::PI},   // a floor seen at a grazing angle, open
          {0.7f, 0.7f - 0.5f * math::PI, 0.7f + 0.5f * math::PI},      // tilted the other way, open
          {-1.2f, -1.2f - 0.5f * math::PI, 0.1f},                       // an occluder on the positive side
          {-1.2f, -1.5f, -1.2f + 0.5f * math::PI},                      // an occluder on the negative side
          {0.3f, -0.4f, 0.9f},                                          // both sides occluded
        }};
        for (const slice_case &slice : cases) {
            CAPTURE(slice.normalAngle);
            CAPTURE(slice.negative);
            CAPTURE(slice.positive);
            const f32 expected = integrated_visibility(slice.normalAngle, slice.negative, slice.positive);
            const f32 actual = shader::gtao_slice_visibility(
              slice_with_normal_angle(slice.normalAngle),
              std::cos(slice.positive),
              std::cos(slice.negative)
            );
            CHECK(actual == doctest::Approx(expected).epsilon(1.0e-3));
        }
    }

    TEST_CASE("gtao_slice_visibility - horizons below the tangent plane count as the tangent plane") {
        for (const f32 normalAngle : {-1.2f, 0.0f, 0.7f}) {
            CAPTURE(normalAngle);
            const shader::gtao_slice slice = slice_with_normal_angle(normalAngle);
            const f32 open = shader::gtao_slice_visibility(
              slice,
              std::cos(normalAngle + 0.5f * math::PI),
              std::cos(normalAngle - 0.5f * math::PI)
            );
            const f32 lowest = shader::gtao_slice_visibility(slice, -1.0f, -1.0f);
            CHECK(lowest == doctest::Approx(open).epsilon(1.0e-4));
            // An unoccluded slice: cos n + n sin n, above 1 for a tilted normal, exactly 1 facing the eye.
            const f32 expected = std::cos(normalAngle) + normalAngle * std::sin(normalAngle);
            CHECK(open == doctest::Approx(expected).epsilon(1.0e-4));
        }
    }

    TEST_CASE("gtao_slice_visibility - a slice closed down to the normal sees nothing and scales with the projected "
              "normal") {
        // Facing the eye, both horizons straight toward it: nothing of the slice is visible.
        const f32 closed = shader::gtao_slice_visibility(slice_with_normal_angle(0.0f), 1.0f, 1.0f);
        CHECK(closed == doctest::Approx(0.0f).epsilon(1.0e-5));
        shader::gtao_slice half = slice_with_normal_angle(0.0f);
        half.projectedLength = 0.5f;
        CHECK(shader::gtao_slice_visibility(half, 0.0f, 0.0f) == doctest::Approx(0.5f));
    }

    TEST_CASE("regression - code sweep W5-GTAO-FIX the slice axis is unit length away from the screen centre") {
        // The axis the normal is projected along was the cross product of the view vector and the slice
        // direction made orthogonal to it, shorter than 1 wherever the view vector leaves the view axis: the
        // projection removed only part of the normal's out-of-plane component.
        const shader::float3 view = shader::normalize(shader::float3(0.5f, 0.3f, 1.0f));
        const shader::float3 sliceDirection(1.0f, 0.0f, 0.0f);
        const shader::float3 ortho = shader::normalize(sliceDirection - view * shader::dot(sliceDirection, view));
        const shader::float3 axis = shader::normalize(shader::cross(ortho, view));

        const shader::gtao_slice outOfPlane = shader::gtao_make_slice(axis, view, sliceDirection);
        CHECK(outOfPlane.projectedLength < 1.0e-3f);

        const shader::gtao_slice towardDirection = shader::gtao_make_slice(ortho, view, sliceDirection);
        CHECK(towardDirection.projectedLength == doctest::Approx(1.0f).epsilon(1.0e-5));
        CHECK(towardDirection.normalAngle == doctest::Approx(0.5f * math::PI).epsilon(1.0e-4));

        const shader::gtao_slice awayFromDirection = shader::gtao_make_slice(-ortho, view, sliceDirection);
        CHECK(awayFromDirection.normalAngle == doctest::Approx(-0.5f * math::PI).epsilon(1.0e-4));

        const shader::float3 tilted = shader::normalize(view + axis);
        const shader::gtao_slice halfOut = shader::gtao_make_slice(tilted, view, sliceDirection);
        CHECK(halfOut.projectedLength == doctest::Approx(std::sqrt(0.5f)).epsilon(1.0e-4));
        CHECK(halfOut.normalAngle == doctest::Approx(0.0f).epsilon(1.0e-4));
    }

    TEST_CASE("gtao_make_slice - the slice weight is 1 on the view axis and averages to 1 over the screen angles "
              "off it") {
        constexpr u32 ANGLES = 4096;
        const shader::float3 normal(0.0f, 0.0f, 1.0f);
        const std::array<shader::float3, 2> directions = {
          shader::float3(0.0f, 0.0f, 1.0f),
          shader::float3(0.6f, -0.35f, 1.0f),
        };
        for (const shader::float3 &direction : directions) {
            const shader::float3 view = shader::normalize(direction);
            CAPTURE(view.x);
            CAPTURE(view.y);
            f32 sum = 0.0f;
            f32 smallest = 1.0e9f;
            f32 largest = 0.0f;
            for (u32 index = 0; index < ANGLES; ++index) {
                const f32 angle = (static_cast<f32>(index) + 0.5f) / static_cast<f32>(ANGLES) * math::PI;
                const shader::float3 sliceDirection(std::cos(angle), -std::sin(angle), 0.0f);
                const f32 weight = shader::gtao_make_slice(normal, view, sliceDirection).weight;
                sum += weight;
                smallest = std::min(smallest, weight);
                largest = std::max(largest, weight);
            }
            CHECK(sum / static_cast<f32>(ANGLES) == doctest::Approx(1.0f).epsilon(1.0e-4));
            if (view.x == 0.0f) {
                CHECK(smallest == doctest::Approx(1.0f));
                CHECK(largest == doctest::Approx(1.0f));
            } else {
                CHECK(smallest < 0.95f);
                CHECK(largest > 1.05f);
            }
        }
    }

    TEST_CASE("gtao_horizon_cos - a step past the screen ends the search where the samples left the horizon") {
        const analytic_view view = {};
        position_source_scope scope(analytic_source(view));
        const shader::float2 viewportSize(view.viewportSize.x, view.viewportSize.y);
        const shader::float3 position(0.0f, -1.0f, -5.0f);
        const shader::float3 toEye = shader::normalize(-position);

        SUBCASE("the first step leaves the screen") {
            const f32 horizon = shader::gtao_horizon_cos(
              position, toEye, shader::float2(0.5f, 180.5f), shader::float2(-5.0f, 0.0f), viewportSize, 1.5f, -0.3f
            );
            CHECK(horizon == -0.3f);
            CHECK(scope.requested().empty());
        }
        SUBCASE("two steps stay on the screen, the third leaves it") {
            const f32 horizon = shader::gtao_horizon_cos(
              position, toEye, shader::float2(12.5f, 180.5f), shader::float2(-5.0f, 0.0f), viewportSize, 1.5f, -0.3f
            );
            CHECK(horizon >= -0.3f);
            REQUIRE(scope.requested().size() == 2);
            CHECK(scope.requested()[0].x == 7.5f);
            CHECK(scope.requested()[1].x == 2.5f);
        }
        SUBCASE("past the bottom right corner") {
            const f32 horizon = shader::gtao_horizon_cos(
              position, toEye, shader::float2(639.5f, 359.5f), shader::float2(3.0f, 3.0f), viewportSize, 1.5f, 0.2f
            );
            CHECK(horizon == 0.2f);
            CHECK(scope.requested().empty());
        }
    }

    TEST_CASE("regression - code sweep W5-GTAO-FIX the horizon search reads depth at texel centres") {
        // A sample read the depth of the texel its point fell in but rebuilt the position on the ray through the
        // point itself, off the texel's centre: on a floor seen at a grazing angle the rebuilt point left the
        // plane by up to half a texel's depth step, and samples lifted above it occluded the floor itself.
        analytic_view view = {};
        position_source_scope scope(analytic_source(view));
        const shader::float2 viewportSize(view.viewportSize.x, view.viewportSize.y);
        const shader::float2 pixel(321.5f, 301.5f);
        const surface_hit hit = cast_ray(view, pixel);
        for (const shader::float2 &step : {shader::float2(3.3f, 1.7f), shader::float2(-7.25f, 4.6f)}) {
            CAPTURE(step.x);
            CAPTURE(step.y);
            scope.forget_requests();
            const f32 lowHorizon = -0.9f;
            const f32 horizon = shader::gtao_horizon_cos(
              to_shader(hit.position), shader::normalize(to_shader(-hit.position)), pixel, step, viewportSize, 1.5f,
              lowHorizon
            );
            CHECK(horizon >= lowHorizon);
            REQUIRE(scope.requested().size() == CONJURE_GTAO_STEPS);
            for (const shader::float2 &sample : scope.requested()) {
                CAPTURE(sample.x);
                CAPTURE(sample.y);
                CHECK(sample.x - std::floor(sample.x) == 0.5f);
                CHECK(sample.y - std::floor(sample.y) == 0.5f);
            }
        }
    }

    TEST_CASE("regression - code sweep W5-GTAO-FIX a fading occluder lifts the horizon from the tangent plane") {
        // A sample fades with its distance toward the slice's tangent plane, the horizon of an unoccluded side.
        // It faded toward straight down (cosine -1), so how much a fading occluder counted depended on the angle
        // the surface was seen at rather than on the occluder's distance.
        const shader::float3 position(0.0f, 0.0f, -5.0f);
        const shader::float3 toEye(0.0f, 0.0f, 1.0f);
        const shader::float2 viewportSize(640.0f, 360.0f);
        const shader::float2 pixel(320.5f, 180.5f);
        const shader::float2 step(10.0f, 0.0f);
        constexpr f32 FALLOFF_RADIUS = 1.5f;
        constexpr f32 LOW_HORIZON = 0.0f;

        SUBCASE("an occluder at half the falloff radius lifts it halfway") {
            // The first sample lies straight toward the eye at 0.75 m; the others are 10 m away.
            position_source_scope scope([&](shader::float2 sample) {
                if (sample.x < 331.0f) {
                    return position + toEye * (0.5f * FALLOFF_RADIUS);
                }
                return position + shader::float3(10.0f, 0.0f, 0.0f);
            });
            const f32 horizon =
              shader::gtao_horizon_cos(position, toEye, pixel, step, viewportSize, FALLOFF_RADIUS, LOW_HORIZON);
            CHECK(horizon == doctest::Approx(0.5f).epsilon(1.0e-5));
        }
        SUBCASE("occluders past the falloff radius leave it on the tangent plane") {
            position_source_scope scope([&](shader::float2) {
                return position + toEye * (FALLOFF_RADIUS * 1.2f);
            });
            const f32 horizon =
              shader::gtao_horizon_cos(position, toEye, pixel, step, viewportSize, FALLOFF_RADIUS, LOW_HORIZON);
            CHECK(horizon == LOW_HORIZON);
        }
        SUBCASE("a sample at the pixel's own position is skipped") {
            position_source_scope scope([&](shader::float2) {
                return position;
            });
            const f32 horizon =
              shader::gtao_horizon_cos(position, toEye, pixel, step, viewportSize, FALLOFF_RADIUS, LOW_HORIZON);
            CHECK(horizon == LOW_HORIZON);
        }
    }

    TEST_CASE("gtao_radius_pixels - the radius projects inversely to depth and clamps at 128 half-resolution "
              "pixels") {
        const f32 scaleY = 1.0f / std::tan(math::PI / 6.0f);
        const f32 atFive = shader::gtao_radius_pixels(5.0f, scaleY, 360.0f, 1.0f);
        const f32 atTen = shader::gtao_radius_pixels(10.0f, scaleY, 360.0f, 1.0f);
        CHECK(atFive == doctest::Approx(scaleY * 360.0f * 0.5f / 5.0f * 0.5f));
        CHECK(atTen == doctest::Approx(0.5f * atFive));
        CHECK(shader::gtao_radius_pixels(0.2f, scaleY, 360.0f, 10.0f) == CONJURE_GTAO_MAX_RADIUS_PIXELS);
        // A depth of zero (or behind the eye) is measured at 1 mm rather than dividing by zero.
        CHECK(shader::gtao_radius_pixels(0.0f, scaleY, 360.0f, 0.0001f) == doctest::Approx(scaleY * 360.0f * 0.025f));
    }

    TEST_CASE("gtao_visibility - an orthographic metre covers the same samples at two and fifty metres") {
        // A 20 m high view occupies 320 pixels. Even at 50 m the search must reach 16 full-resolution
        // pixels in both directions. The flat surface faces the parallel sight lines off axis too.
        for (const f32 depth : {2.0f, 50.0f}) {
            CAPTURE(depth);
            position_source_scope scope([depth](shader::float2 pixel) {
                return shader::float3((pixel.x - 160.5f) / 16.0f, (160.5f - pixel.y) / 16.0f, -depth);
            });
            const f32 visibility = shader::gtao_visibility(
              shader::float2(256.5f, 160.5f),
              shader::float2(320.0f),
              shader::float2(160.0f),
              shader::float3(6.0f, 0.0f, -depth),
              shader::float3(0.0f, 0.0f, 1.0f),
              0.1f,
              RADIUS,
              THICKNESS,
              0.0f,
              true
            );
            CHECK(visibility == doctest::Approx(1.0f));
            REQUIRE(scope.requested().size() == 16);
            CHECK(scope.requested()[3].x == 272.5f);
            CHECK(scope.requested()[7].x == 240.5f);
        }
    }

    TEST_CASE("gtao_visibility - a surface whose radius projects under a pixel is unoccluded without a search") {
        analytic_view view = {};
        position_source_scope scope(analytic_source(view));
        const f32 visibility = shader::gtao_visibility(
          shader::float2(320.5f, 180.5f),
          shader::float2(640.0f, 360.0f),
          shader::float2(320.0f, 180.0f),
          shader::float3(0.0f, 0.0f, -500.0f),
          shader::float3(0.0f, 1.0f, 0.0f),
          view.projection_scale_y(),
          RADIUS,
          THICKNESS,
          0.25f,
          false
        );
        CHECK(visibility == 1.0f);
        CHECK(scope.requested().empty());
    }

    TEST_CASE("regression - code sweep W5-GTAO-FIX an open floor seen at a grazing angle averages to full visibility "
              "at the centre and the edges") {
        // The ssao_only golden render read open floor at 0.55 linear (sRGB 192-197) wherever it lay, from the
        // swapped horizons, and screen-space slice directions weighted equally overcounted slices off the screen's
        // centre: 1.1 at the left and right edges, 0.977 at the bottom. Rows from the far floor to the bottom of the
        // target, columns from edge to edge.
        analytic_view view = {};
        position_source_scope scope(analytic_source(view));
        for (const f32 y : {201.5f, 251.5f, 301.5f, 359.5f}) {
            for (const f32 x : {0.5f, 101.5f, 321.5f, 541.5f, 639.5f}) {
                CAPTURE(x);
                CAPTURE(y);
                const f32 visibility = blurred_visibility(view, shader::float2(x, y));
                CHECK(visibility > 0.99f);
                CHECK(visibility < 1.01f);
            }
        }
    }

    TEST_CASE("regression - code sweep W5-GTAO-FIX the estimate is not clamped before the blur averages it") {
        // An unoccluded tilted surface exceeds 1 in some rotations and falls below in others; clamping each
        // rotation to 1 before the blur's mean greyed open floor seen at a grazing angle, here by 5 %.
        analytic_view view = {};
        position_source_scope scope(analytic_source(view));
        const std::array<f32, ROTATIONS> values = rotations_at(view, shader::float2(101.5f, 251.5f));
        f32 largest = 0.0f;
        f32 smallest = 2.0f;
        f32 sum = 0.0f;
        f32 clampedSum = 0.0f;
        for (const f32 value : values) {
            largest = std::max(largest, value);
            smallest = std::min(smallest, value);
            sum += value;
            clampedSum += std::min(value, 1.0f);
        }
        CAPTURE(smallest);
        CAPTURE(largest);
        CHECK(largest > 1.1f);
        CHECK(smallest < 0.9f);
        CHECK(smallest >= 0.0f);
        CHECK(sum / static_cast<f32>(ROTATIONS) == doctest::Approx(1.0f).epsilon(0.01));
        CHECK(clampedSum / static_cast<f32>(ROTATIONS) < 0.97f);
    }

    TEST_CASE("regression - code sweep W5-GTAO-FIX the floor darkens toward its crease with a wall and the wall at its "
              "foot") {
        // With the horizons swapped the wall's horizon landed on the side the clamp discarded: no darkening where
        // the floor meets the wall, and the floor equally grey at every distance from it.
        analytic_view view = {};
        view.wall = true;
        position_source_scope scope(analytic_source(view));
        const auto floorAt = [&](f32 distanceFromWall) {
            const shader::float2 pixel = pixel_of(view, math::vec3(0.0f, 0.0f, view.wallZ + distanceFromWall));
            CAPTURE(distanceFromWall);
            REQUIRE(cast_ray(view, pixel).normal.y > 0.9f);   // the floor, not the wall
            return blurred_visibility(view, pixel);
        };
        const f32 crease = floorAt(0.05f);
        const f32 nearWall = floorAt(0.3f);
        const f32 open = floorAt(1.5f);
        CAPTURE(crease);
        CAPTURE(nearWall);
        CAPTURE(open);
        CHECK(crease < 0.8f);
        CHECK(nearWall > crease + 0.1f);
        CHECK(open > nearWall + 0.03f);
        CHECK(open > 0.99f);

        const shader::float2 wallFoot = pixel_of(view, math::vec3(0.0f, 0.05f, view.wallZ));
        const shader::float2 wallHigh = pixel_of(view, math::vec3(0.0f, 2.0f, view.wallZ));
        REQUIRE(cast_ray(view, wallFoot).normal.z > 0.9f);
        const f32 foot = blurred_visibility(view, wallFoot);
        const f32 high = blurred_visibility(view, wallHigh);
        CAPTURE(foot);
        CAPTURE(high);
        CHECK(foot < 0.9f);
        CHECK(high > 0.99f);
    }
}
