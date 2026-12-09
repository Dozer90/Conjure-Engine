#include "conjure/testing/doctest.h"

#include "conjure/testing/assert_capture.h"

#include "hlsl_shim_glm.h"

#include "renderer/gpu_types.h"
#include "renderer/shadows/local_light_projection.h"

#include "conjure/renderer/light.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <cmath>
#include <initializer_list>
#include <utility>
#include <vector>

// Where a local light's shadow is read, compiled natively (docs/design/02_renderer.md R9, 3.4, 10):
// engine/shaders/shared/shadow_lookup.hlsli is included through the HLSL shim and fed the very tile matrices the
// renderer builds (renderer/shadows/local_light_projection.h), so the face a point light's receiver reads, the
// face a filter tap crosses into, the PCSS blocker depth carried across faces and the half-texel inset inside an
// atlas tile are checked on every platform and without a GPU. Expected points come from glm (projection and its
// inverse), never from the shader's own helpers.

#ifndef CONJURE_TEST_SHADOW_LOOKUP_HLSLI
    #error "CONJURE_TEST_SHADOW_LOOKUP_HLSLI must name engine/shaders/shared/shadow_lookup.hlsli"
#endif

namespace conjure::testing::hlsl {
    /// <summary>
    /// The tile hook shadow_lookup.hlsli calls: the clip-from-world matrix of a shadow tile, taken from the tiles
    /// the running case installed with tile_scope.
    /// </summary>
    [[nodiscard]] float4x4 shadow_tile_clip_from_world(uint tileIndex);
}

CONJURE_HLSL_SOURCE_BEGIN

namespace conjure::testing::hlsl {
#include CONJURE_TEST_SHADOW_LOOKUP_HLSLI
}

CONJURE_HLSL_SOURCE_END

using namespace conjure;
using namespace conjure::renderer;

namespace shader = conjure::testing::hlsl;

using shader::from_shader;
using shader::to_shader;

namespace {

    class tile_scope;

    tile_scope *sActiveTiles = nullptr;   // the tiles shadow_tile_clip_from_world reads, one set at a time

    /// <summary>
    /// Installs the tile matrices shadow_tile_clip_from_world returns for the scope's lifetime.
    /// </summary>
    class tile_scope {
        private:
            std::vector<math::mat4> mTiles = {};

        public:
            explicit tile_scope(std::vector<math::mat4> tiles) :
                mTiles(std::move(tiles)) {
                REQUIRE(sActiveTiles == nullptr);
                sActiveTiles = this;
            }

            ~tile_scope() {
                sActiveTiles = nullptr;
            }

            tile_scope(const tile_scope &) = delete;
            tile_scope &operator=(const tile_scope &) = delete;

        public:
            [[nodiscard]] const math::mat4 &tile(u32 index) const {
                REQUIRE(index < mTiles.size());
                return mTiles[index];
            }
    };

    // The point light of the shadows_spot_point_soft golden scene: its floor shadow crosses the -Y face's edges
    // with +X (x = 0) and -Z (z = -1). Its six tiles start at FIRST_TILE, so a face index that forgot the light's
    // first tile reads the wrong matrix.
    constexpr u32 FIRST_TILE = 2;
    constexpr f32 TILE_SIZE = 1024.0f;
    constexpr f32 NORMAL_OFFSET_TEXELS = 1.5f;           // the scene's shadows.normalOffsetTexels
    constexpr f32 UV_TOLERANCE = 1.0e-5f;
    constexpr f32 DEPTH_TOLERANCE = 1.0e-6f;
    constexpr u32 FACE_POSITIVE_X = 0;
    constexpr u32 FACE_NEGATIVE_Y = 3;
    constexpr u32 FACE_NEGATIVE_Z = 5;

    [[nodiscard]] light golden_point_light() {
        light value = {};
        value.type = light_type::POINT;
        value.position = math::vec3(-2.5f, 2.5f, 1.5f);
        value.range = 12.0f;
        value.castsShadows = true;
        return value;
    }

    // World size of a point-light texel per unit of distance (renderer.cpp: 2 tan(fov / 2) / tile size).
    [[nodiscard]] f32 point_texel_per_distance() {
        return 2.0f * std::tan(math::HALF_PI * 0.5f) / TILE_SIZE;
    }

    /// <summary>
    /// The tile matrices of 'value' as the renderer builds them: two unrelated tiles, then the six faces of a
    /// point light (or its one tile for a spot, then nothing).
    /// </summary>
    [[nodiscard]] std::vector<math::mat4> light_tiles(const light &value, f32 fovRadians) {
        std::vector<math::mat4> tiles(FIRST_TILE, math::mat4(1.0f));
        const u32 count = value.type == light_type::POINT ? POINT_LIGHT_FACE_COUNT : 1u;
        for (u32 face = 0; face < count; ++face) {
            tiles.push_back(local_light_clip_from_world(value, face, fovRadians));
        }
        return tiles;
    }

    /// <summary>
    /// uv across a tile and reverse-Z depth of a world point, computed with glm.
    /// </summary>
    [[nodiscard]] math::vec3 project(const math::mat4 &clipFromWorld, const math::vec3 &position) {
        const math::vec4 clip = clipFromWorld * math::vec4(position, 1.0f);
        return math::vec3(clip.x / clip.w * 0.5f + 0.5f, 0.5f - clip.y / clip.w * 0.5f, clip.z / clip.w);
    }

    /// <summary>
    /// The world point at tile uv 'uv' and reverse-Z depth 'depth', through glm's inverse of the projection.
    /// </summary>
    [[nodiscard]] math::vec3 unproject(const math::mat4 &clipFromWorld, math::vec2 uv, f32 depth) {
        const math::vec4 ndc = math::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, depth, 1.0f);
        const math::vec4 world = glm::inverse(clipFromWorld) * ndc;
        return math::vec3(world) / world.w;
    }

    [[nodiscard]] bool inside_tile(const math::vec3 &projected) {
        return projected.x >= -UV_TOLERANCE && projected.x <= 1.0f + UV_TOLERANCE && projected.y >= -UV_TOLERANCE
               && projected.y <= 1.0f + UV_TOLERANCE && projected.z > 0.0f && projected.z <= 1.0f;
    }

    [[nodiscard]] shader::shadow_receiver point_receiver(const light &value, const math::vec3 &floorPoint) {
        return shader::local_shadow_receiver(
          true,
          FIRST_TILE,
          to_shader(value.position),
          to_shader(floorPoint),
          shader::float3(0.0f, 1.0f, 0.0f),
          point_texel_per_distance(),
          NORMAL_OFFSET_TEXELS
        );
    }

    /// <summary>
    /// Checks that a lookup reads the world point 'expected': it lies inside the lookup's tile, at the lookup's
    /// uv and depth.
    /// </summary>
    void check_reads_point(const tile_scope &tiles, const shader::shadow_lookup &lookup, const math::vec3 &expected) {
        const math::vec3 projected = project(tiles.tile(lookup.tile), expected);
        CAPTURE(lookup.tile);
        CAPTURE(projected.x);
        CAPTURE(projected.y);
        CAPTURE(projected.z);
        CHECK(inside_tile(projected));
        CHECK(std::fabs(lookup.uv.x - projected.x) <= UV_TOLERANCE);
        CHECK(std::fabs(lookup.uv.y - projected.y) <= UV_TOLERANCE);
        CHECK(std::fabs(lookup.depth - projected.z) <= DEPTH_TOLERANCE);
    }
}

shader::float4x4 conjure::testing::hlsl::shadow_tile_clip_from_world(uint tileIndex) {
    REQUIRE(sActiveTiles != nullptr);
    const math::mat4 &matrix = sActiveTiles->tile(tileIndex);
    float4x4 result = {};
    for (int row = 0; row < 4; ++row) {
        // Row-major layout (common.hlsli): HLSL row i is the i-th four floats of the glm memory, glm's column i.
        const math::vec4 &column = matrix[row];
        result.rows[row] = float4(column.x, column.y, column.z, column.w);
    }
    return result;
}

TEST_SUITE("renderer/shadow_lookup_reference") {
    /*===========================================================================*/
    /*===========================================================================*/
    // Tile projections

    TEST_CASE("local_light_clip_from_world - a point light's face past the last asserts and builds the -Z face") {
        const light value = golden_point_light();
        const math::mat4 lastFace = local_light_clip_from_world(value, POINT_LIGHT_FACE_COUNT - 1, math::HALF_PI);
        const u32 pastLast = POINT_LIGHT_FACE_COUNT;
        CONJURE_CHECK_ASSERTS(CHECK(local_light_clip_from_world(value, pastLast, math::HALF_PI) == lastFace));
    }

    TEST_CASE("local_light_clip_from_world - a spot's tile looks along its direction whatever the face") {
        light value = {};
        value.type = light_type::SPOT;
        value.position = math::vec3(2.5f, 4.0f, 2.0f);
        value.direction = glm::normalize(math::vec3(-0.48795f, -0.78072f, -0.39036f));
        value.range = 15.0f;
        const math::mat4 first = local_light_clip_from_world(value, 0, 1.25f);
        for (const u32 face : {1u, FACE_NEGATIVE_Z, POINT_LIGHT_FACE_COUNT, 100u}) {
            CAPTURE(face);
            CHECK(local_light_clip_from_world(value, face, 1.25f) == first);
        }
        // The tile's axis is the spot's direction: a point along it projects to the tile's centre.
        const math::vec3 centre = project(first, value.position + value.direction * 5.0f);
        CHECK(centre.x == doctest::Approx(0.5f));
        CHECK(centre.y == doctest::Approx(0.5f));
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Cube faces

    TEST_CASE("point_light_face - picks the signed axis of the largest component, x before y before z on a tie") {
        struct face_case {
            math::vec3 direction = math::vec3(0.0f);
            u32 face = 0;
        };
        const std::array<face_case, 10> cases = {{
          {math::vec3(2.0f, 1.0f, -1.0f), 0},
          {math::vec3(-2.0f, 1.0f, 1.5f), 1},
          {math::vec3(0.5f, 3.0f, -1.0f), 2},
          {math::vec3(0.5f, -3.0f, 1.0f), 3},
          {math::vec3(0.5f, 1.0f, 4.0f), 4},
          {math::vec3(-0.5f, 1.0f, -4.0f), 5},
          {math::vec3(1.0f, -1.0f, 0.0f), 0},
          {math::vec3(-1.0f, 0.0f, 1.0f), 1},
          {math::vec3(0.0f, -1.0f, -1.0f), 3},
          {math::vec3(1.0f, 1.0f, 1.0f), 0},
        }};
        for (const face_case &entry : cases) {
            CAPTURE(entry.direction.x);
            CAPTURE(entry.direction.y);
            CAPTURE(entry.direction.z);
            CHECK(shader::point_light_face(to_shader(entry.direction)) == entry.face);
        }
    }

    TEST_CASE("point_light_face - every direction projects inside the face the renderer built for it") {
        const light value = golden_point_light();
        const tile_scope tiles(light_tiles(value, math::HALF_PI));
        // Points on a cube of half-size 3 around the light, on a grid that includes every edge and corner, where the
        // pick is a tie.
        constexpr int STEPS = 8;
        for (u32 axis = 0; axis < 3; ++axis) {
            for (const f32 sign : {-1.0f, 1.0f}) {
                for (int i = -STEPS; i <= STEPS; ++i) {
                    for (int j = -STEPS; j <= STEPS; ++j) {
                        math::vec3 direction = math::vec3(0.0f);
                        direction[static_cast<math::vec3::length_type>(axis)] = 3.0f * sign;
                        direction[static_cast<math::vec3::length_type>((axis + 1) % 3)] =
                          3.0f * static_cast<f32>(i) / static_cast<f32>(STEPS);
                        direction[static_cast<math::vec3::length_type>((axis + 2) % 3)] =
                          3.0f * static_cast<f32>(j) / static_cast<f32>(STEPS);
                        CAPTURE(direction.x);
                        CAPTURE(direction.y);
                        CAPTURE(direction.z);
                        const u32 face = shader::point_light_face(to_shader(direction));
                        REQUIRE(face < POINT_LIGHT_FACE_COUNT);
                        CHECK(inside_tile(project(tiles.tile(FIRST_TILE + face), value.position + direction)));
                    }
                }
            }
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Receivers

    TEST_CASE(
      "regression - code sweep W5-POINT-SHADOW-SEAM a point light's receiver reads the face that holds its "
      "normal-offset point"
    ) {
        // The face was picked from the surface point but the projection read the point pushed along the normal: on a
        // floor a texel's width beside a face's edge the pushed point left the picked face, the lookup fell outside its
        // tile and the receiver came out lit, a 1-pixel light line through the shadow along the cube's edge.
        const light value = golden_point_light();
        const tile_scope tiles(light_tiles(value, math::HALF_PI));
        struct seam_case {
            const char *name = "";
            math::vec3 start = math::vec3(0.0f);
            math::vec3 step = math::vec3(0.0f);
            u32 faceBefore = 0;
            u32 faceAfter = 0;
        };
        const std::array<seam_case, 2> seams = {{
          {"-Y and +X at x = 0", math::vec3(-0.03f, 0.0f, -0.5f), math::vec3(0.0005f, 0.0f, 0.0f), FACE_NEGATIVE_Y,
           FACE_POSITIVE_X},
          {"-Y and -Z at z = -1", math::vec3(-1.0f, 0.0f, -0.97f), math::vec3(0.0f, 0.0f, -0.0005f), FACE_NEGATIVE_Y,
           FACE_NEGATIVE_Z},
        }};
        for (const seam_case &seam : seams) {
            SUBCASE(seam.name) {
                bool sawBefore = false;
                bool sawAfter = false;
                for (int index = 0; index <= 120; ++index) {
                    const math::vec3 floorPoint = seam.start + seam.step * static_cast<f32>(index);
                    CAPTURE(floorPoint.x);
                    CAPTURE(floorPoint.z);
                    const shader::shadow_receiver receiver = point_receiver(value, floorPoint);
                    const f32 distance = glm::length(floorPoint - value.position);
                    const f32 offset = point_texel_per_distance() * distance * NORMAL_OFFSET_TEXELS;
                    const math::vec3 pushed = floorPoint + math::vec3(0.0f, 1.0f, 0.0f) * offset;
                    CHECK(glm::length(from_shader(receiver.position) - pushed) <= 1.0e-6f);
                    REQUIRE(receiver.tile >= FIRST_TILE);
                    REQUIRE(receiver.tile < FIRST_TILE + POINT_LIGHT_FACE_COUNT);
                    sawBefore = sawBefore || receiver.tile == FIRST_TILE + seam.faceBefore;
                    sawAfter = sawAfter || receiver.tile == FIRST_TILE + seam.faceAfter;
                    const shader::shadow_lookup lookup = {receiver.tile, receiver.uv, receiver.depth};
                    check_reads_point(tiles, lookup, pushed);
                }
                // The walk crossed the edge: both faces were read.
                CHECK(sawBefore);
                CHECK(sawAfter);
            }
        }
    }

    TEST_CASE("local_shadow_receiver - a spot's receiver stays on the spot's tile, inside the cone or not") {
        light value = {};
        value.type = light_type::SPOT;
        value.position = math::vec3(2.5f, 4.0f, 2.0f);
        value.direction = glm::normalize(math::vec3(-0.48795f, -0.78072f, -0.39036f));
        value.range = 15.0f;
        const f32 fov = 1.25f;
        const tile_scope tiles(light_tiles(value, fov));
        constexpr u32 SPOT_TILE = FIRST_TILE;
        const f32 texelPerDistance = 2.0f * std::tan(fov * 0.5f) / TILE_SIZE;
        const auto receiver_at = [&](const math::vec3 &point) {
            return shader::local_shadow_receiver(
              false,
              SPOT_TILE,
              to_shader(value.position),
              to_shader(point),
              shader::float3(0.0f, 1.0f, 0.0f),
              texelPerDistance,
              NORMAL_OFFSET_TEXELS
            );
        };

        SUBCASE("inside the cone the receiver lies on the tile, in front of the far plane") {
            const math::vec3 point = value.position + value.direction * 5.0f;
            const shader::shadow_receiver receiver = receiver_at(point);
            CHECK(receiver.tile == SPOT_TILE);
            const math::vec3 projected = project(tiles.tile(SPOT_TILE), from_shader(receiver.position));
            CHECK(inside_tile(projected));
            CHECK(std::fabs(receiver.uv.x - projected.x) <= UV_TOLERANCE);
            CHECK(std::fabs(receiver.uv.y - projected.y) <= UV_TOLERANCE);
            CHECK(std::fabs(receiver.depth - projected.z) <= DEPTH_TOLERANCE);
        }

        SUBCASE("outside the cone the uv is left off the tile for the caller to treat as unshadowed") {
            const math::vec3 point = value.position + math::vec3(5.0f, -1.0f, 5.0f);
            const shader::shadow_receiver receiver = receiver_at(point);
            CHECK(receiver.tile == SPOT_TILE);
            CHECK_FALSE(shader::inside_unit_square(receiver.uv));
        }

        SUBCASE("past the range the depth is not above zero") {
            const math::vec3 point = value.position + value.direction * 20.0f;
            const shader::shadow_receiver receiver = receiver_at(point);
            CHECK(receiver.tile == SPOT_TILE);
            CHECK(receiver.depth <= 0.0f);
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Filter taps

    TEST_CASE("shadow_tap_position - moves by the uv offset and keeps the depth in the tile's projection") {
        const light value = golden_point_light();
        const tile_scope tiles(light_tiles(value, math::HALF_PI));
        const std::array<math::vec2, 4> offsets = {
          math::vec2(0.01f, 0.0f), math::vec2(0.0f, -0.02f), math::vec2(-0.03f, 0.015f), math::vec2(0.2f, 0.3f)};
        for (u32 face = 0; face < POINT_LIGHT_FACE_COUNT; ++face) {
            const math::mat4 &matrix = tiles.tile(FIRST_TILE + face);
            const math::vec3 position = value.position + CUBE_FACE_FORWARD[face] * 3.0f + math::vec3(0.4f, -0.3f, 0.2f);
            const math::vec3 before = project(matrix, position);
            for (const math::vec2 &offset : offsets) {
                CAPTURE(face);
                CAPTURE(offset.x);
                CAPTURE(offset.y);
                const shader::float3 moved = shader::shadow_tap_position(
                  shader::shadow_tile_clip_from_world(FIRST_TILE + face),
                  to_shader(position),
                  shader::float2(offset.x, offset.y)
                );
                const math::vec3 after = project(matrix, from_shader(moved));
                CHECK(std::fabs(after.x - (before.x + offset.x)) <= UV_TOLERANCE);
                CHECK(std::fabs(after.y - (before.y + offset.y)) <= UV_TOLERANCE);
                CHECK(std::fabs(after.z - before.z) <= DEPTH_TOLERANCE);
            }
        }
    }

    TEST_CASE(
      "regression - code sweep W5-POINT-SHADOW-SEAM a point light's filter tap past a face's edge reads the "
      "neighbouring face at the tap's point"
    ) {
        // A tap past the face's edge was clamped to the edge texel of the receiver's face, so the filter differed on
        // the two sides of the edge: a ridge along x = 0 and a step along z = -1 through the soft shadow.
        const light value = golden_point_light();
        const tile_scope tiles(light_tiles(value, math::HALF_PI));
        const f32 texel = 1.0f / TILE_SIZE;

        struct tap_case {
            const char *name = "";
            math::vec3 floorPoint = math::vec3(0.0f);
            bool crosses = false;
        };
        const std::array<tap_case, 3> cases = {{
          {"beside the +X edge", math::vec3(-0.02f, 0.0f, -0.5f), true},
          {"beside the -Z edge", math::vec3(-1.0f, 0.0f, -0.98f), true},
          {"well inside the face", math::vec3(-1.0f, 0.0f, 0.5f), false},
        }};
        for (const tap_case &entry : cases) {
            SUBCASE(entry.name) {
                const shader::shadow_receiver centre = point_receiver(value, entry.floorPoint);
                REQUIRE(centre.tile == FIRST_TILE + FACE_NEGATIVE_Y);
                const math::mat4 &centreMatrix = tiles.tile(centre.tile);
                bool crossed = false;
                for (int direction = 0; direction < 8; ++direction) {
                    const f32 angle = static_cast<f32>(direction) * math::PI * 0.25f;
                    const math::vec2 offset = math::vec2(std::cos(angle), std::sin(angle)) * (8.0f * texel);
                    CAPTURE(direction);
                    const shader::shadow_lookup tap = shader::local_shadow_tap(
                      true,
                      FIRST_TILE,
                      to_shader(value.position),
                      centre,
                      shader::float2(offset.x, offset.y)
                    );
                    const math::vec2 tapUv = math::vec2(centre.uv.x + offset.x, centre.uv.y + offset.y);
                    // The point the tap stands for: the centre's depth plane in its own face at the tap's uv.
                    const math::vec3 expected = unproject(centreMatrix, tapUv, centre.depth);
                    const bool leaves = tapUv.x < 0.0f || tapUv.x > 1.0f || tapUv.y < 0.0f || tapUv.y > 1.0f;
                    if (!leaves) {
                        CHECK(tap.tile == centre.tile);
                        CHECK(tap.uv.x == tapUv.x);
                        CHECK(tap.uv.y == tapUv.y);
                        CHECK(tap.depth == centre.depth);
                        continue;
                    }
                    crossed = true;
                    CHECK(tap.tile != centre.tile);
                    check_reads_point(tiles, tap, expected);
                }
                CHECK(crossed == entry.crosses);
            }
        }
    }

    TEST_CASE("local_shadow_tap - a tap past a cube corner reads the face that holds its point") {
        const light value = golden_point_light();
        const tile_scope tiles(light_tiles(value, math::HALF_PI));
        // A receiver facing the light just inside the -Y face's corner with +X and -Z.
        const math::vec3 surface = value.position + math::vec3(2.495f, -2.5f, -2.495f);
        const shader::shadow_receiver centre = shader::local_shadow_receiver(
          true,
          FIRST_TILE,
          to_shader(value.position),
          to_shader(surface),
          to_shader(glm::normalize(value.position - surface)),
          point_texel_per_distance(),
          0.0f
        );
        REQUIRE(centre.tile == FIRST_TILE + FACE_NEGATIVE_Y);
        const f32 texel = 1.0f / TILE_SIZE;
        for (const f32 du : {-8.0f * texel, 8.0f * texel}) {
            for (const f32 dv : {-8.0f * texel, 8.0f * texel}) {
                CAPTURE(du);
                CAPTURE(dv);
                const math::vec2 tapUv = math::vec2(centre.uv.x + du, centre.uv.y + dv);
                const shader::shadow_lookup tap =
                  shader::local_shadow_tap(true, FIRST_TILE, to_shader(value.position), centre, shader::float2(du, dv));
                check_reads_point(tiles, tap, unproject(tiles.tile(centre.tile), tapUv, centre.depth));
            }
        }
    }

    TEST_CASE("local_shadow_tap - a spot's tap keeps its tile and leaves the clamping to atlas_uv") {
        const shader::shadow_receiver centre = {
          shader::float3(1.0f, 2.0f, 3.0f), 7u, shader::float2(0.995f, 0.5f), 0.25f};
        const shader::shadow_lookup tap =
          shader::local_shadow_tap(false, 7u, shader::float3(0.0f, 0.0f, 0.0f), centre, shader::float2(0.01f, -0.02f));
        CHECK(tap.tile == 7u);
        CHECK(tap.uv.x == doctest::Approx(1.005f));
        CHECK(tap.uv.y == doctest::Approx(0.48f));
        CHECK(tap.depth == 0.25f);
    }

    TEST_CASE(
      "regression - code sweep W5-POINT-SHADOW-SEAM an atlas tap at a tile's edge stays half a texel inside it"
    ) {
        // The tile uv was clamped to the tile's border, where a bilinear comparison tap reads half of the neighbouring
        // tile, another face or another light.
        const shader::float4 rect = shader::float4(0.25f, 0.5f, 0.375f, 0.625f);
        const f32 texel = 1.0f / 128.0f;
        const f32 tileSize = 0.125f;
        const f32 inset = 0.5f * texel * tileSize;
        struct uv_case {
            const char *name = "";
            math::vec2 tileUv = math::vec2(0.0f);
            math::vec2 atlasUv = math::vec2(0.0f);
        };
        const std::array<uv_case, 5> cases = {{
          {"the top-left corner", math::vec2(0.0f, 0.0f), math::vec2(0.25f + inset, 0.5f + inset)},
          {"the bottom-right corner", math::vec2(1.0f, 1.0f), math::vec2(0.375f - inset, 0.625f - inset)},
          {"past the edges", math::vec2(-0.2f, 1.3f), math::vec2(0.25f + inset, 0.625f - inset)},
          {"the centre", math::vec2(0.5f, 0.5f), math::vec2(0.3125f, 0.5625f)},
          {"a texel centre inside", math::vec2(1.5f / 128.0f, 0.25f), math::vec2(0.25f + 3.0f * inset, 0.53125f)},
        }};
        for (const uv_case &entry : cases) {
            SUBCASE(entry.name) {
                const shader::float2 tileUv = shader::float2(entry.tileUv.x, entry.tileUv.y);
                const shader::float2 atlas = shader::atlas_uv(rect, tileUv, texel);
                CHECK(atlas.x == doctest::Approx(entry.atlasUv.x).epsilon(1.0e-6));
                CHECK(atlas.y == doctest::Approx(entry.atlasUv.y).epsilon(1.0e-6));
            }
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // PCSS depths

    TEST_CASE("reverse_local_depth - inverts linearise_local_depth from the near plane to the far plane") {
        const f32 nearPlane = gpu::LOCAL_SHADOW_NEAR_PLANE;
        const f32 farPlane = 12.0f;
        CHECK(shader::reverse_local_depth(nearPlane, nearPlane, farPlane) == doctest::Approx(1.0f));
        CHECK(shader::reverse_local_depth(farPlane, nearPlane, farPlane) == doctest::Approx(0.0f).epsilon(1.0e-6));
        for (const f32 distance : {0.05f, 0.3f, 1.0f, 3.7f, 11.9f}) {
            CAPTURE(distance);
            const f32 depth = shader::reverse_local_depth(distance, nearPlane, farPlane);
            const f32 linear = shader::linearise_local_depth(depth, nearPlane, farPlane);
            CHECK(linear == doctest::Approx(distance).epsilon(1.0e-5));
        }
    }

    TEST_CASE(
      "local_shadow_blocker_depth - a blocker read in another face is the depth the receiver's face holds for it"
    ) {
        const light value = golden_point_light();
        const tile_scope tiles(light_tiles(value, math::HALF_PI));
        const f32 nearPlane = gpu::LOCAL_SHADOW_NEAR_PLANE;
        const f32 farPlane = value.range;
        const shader::shadow_receiver centre = point_receiver(value, math::vec3(-0.02f, 0.0f, -0.5f));
        REQUIRE(centre.tile == FIRST_TILE + FACE_NEGATIVE_Y);

        SUBCASE("across the edge the blocker keeps its place on the tap's ray") {
            // +u runs toward -X in the -Y face (its right vector is -X), so the +X edge is at u = 0.
            const f32 offsetU = 8.0f / TILE_SIZE;
            const shader::float3 lightPosition = to_shader(value.position);
            const shader::float2 offset = shader::float2(-offsetU, 0.0f);
            const shader::shadow_lookup tap = shader::local_shadow_tap(true, FIRST_TILE, lightPosition, centre, offset);
            REQUIRE(tap.tile == FIRST_TILE + FACE_POSITIVE_X);
            const math::vec3 tapPoint = unproject(tiles.tile(tap.tile), math::vec2(tap.uv.x, tap.uv.y), tap.depth);
            for (const f32 fraction : {0.3f, 0.6f, 0.9f}) {
                CAPTURE(fraction);
                const math::vec3 blocker = value.position + (tapPoint - value.position) * fraction;
                const f32 stored = project(tiles.tile(tap.tile), blocker).z;
                const f32 expected = project(tiles.tile(centre.tile), blocker).z;
                const f32 converted = shader::local_shadow_blocker_depth(stored, tap, centre, nearPlane, farPlane);
                CHECK(converted == doctest::Approx(expected).epsilon(1.0e-4));
            }
        }

        SUBCASE("on the receiver's own tile the stored depth is returned unchanged") {
            const shader::shadow_lookup tap = {centre.tile, centre.uv, centre.depth};
            CHECK(shader::local_shadow_blocker_depth(0.0375f, tap, centre, nearPlane, farPlane) == 0.0375f);
        }
    }
}
