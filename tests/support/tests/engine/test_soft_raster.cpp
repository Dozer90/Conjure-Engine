#include "conjure/testing/doctest.h"

#include "conjure/testing/raster_draw_list.h"
#include "conjure/testing/soft_raster.h"

#include "conjure/core/image.h"
#include "conjure/core/types.h"

#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <utility>
#include <vector>

// soft_raster.h's core (docs/design/19_ui_system.md 13.5): draw(const raster_draw_list &), which builds and runs in
// every tree, ImGui or not. Hand-built lists pin coverage by the top-left rule, blending, the scissor, bilinear
// sampling, the four materials (SDF coverage by 13.3's formula with exact values), the counters of what is not drawn,
// and the bytes themselves: the hash pinned for the hand-built draw data below is the one the rasteriser gave for the
// same triangles fed through ImGui before its core was split out (test_soft_raster_imgui.cpp pins it there too).

using namespace conjure;
using namespace conjure::testing;

namespace {
    constexpr core::rgba8 BLACK = {0, 0, 0, 255};
    constexpr core::rgba8 RED = {255, 0, 0, 255};
    constexpr core::rgba8 GREEN = {0, 255, 0, 255};
    constexpr u32 RED_VERTEX = pack_raster_colour(255, 0, 0, 255);
    constexpr u32 GREEN_VERTEX = pack_raster_colour(0, 255, 0, 255);
    constexpr u32 WHITE_VERTEX = pack_raster_colour(255, 255, 255, 255);

    // Hand-made textures: one white texel, and two texels side by side (black, white).
    constexpr u64 WHITE_ID = 7;
    constexpr u64 ACROSS_ID = 8;
    constexpr std::array<u8, 4> WHITE_TEXEL = {255, 255, 255, 255};
    constexpr std::array<u8, 8> BLACK_THEN_WHITE = {0, 0, 0, 255, 255, 255, 255, 255};

    // A 64 x 48 target and the clip rectangle that covers it.
    constexpr raster_clip WHOLE_TARGET = {0.0f, 0.0f, 64.0f, 48.0f};

    /// <summary>
    /// A draw list built command by command.
    /// </summary>
    class list_builder {
        private:
            raster_draw_list mList = {};

        public:
            /// <summary>
            /// One command drawing the corners three by three as triangles.
            /// </summary>
            void add_triangles(
              const raster_clip &clip,
              u64 texture,
              raster_material material,
              f32 edgeGain,
              std::initializer_list<raster_vertex> corners
            ) {
                raster_command command = {
                  .clip = clip,
                  .texture = texture,
                  .vertexOffset = 0,
                  .firstIndex = static_cast<u32>(mList.indices.size()),
                  .indexCount = static_cast<u32>(corners.size()),
                  .edgeGain = edgeGain,
                  .material = material
                };
                for (const raster_vertex &corner : corners) {
                    mList.indices.push_back(static_cast<u32>(mList.vertices.size()));
                    mList.vertices.push_back(corner);
                }
                mList.commands.push_back(command);
            }

            /// <summary>
            /// One command drawing the rectangle as two triangles over its four corners (ImGui's PrimRectUV order).
            /// </summary>
            void add_rect(
              const raster_clip &clip,
              u64 texture,
              raster_material material,
              f32 edgeGain,
              const std::array<f32, 4> &box,
              const std::array<f32, 4> &uvBox,
              u32 colour
            ) {
                const raster_vertex topLeft = {box[0], box[1], uvBox[0], uvBox[1], colour};
                const raster_vertex topRight = {box[2], box[1], uvBox[2], uvBox[1], colour};
                const raster_vertex bottomRight = {box[2], box[3], uvBox[2], uvBox[3], colour};
                const raster_vertex bottomLeft = {box[0], box[3], uvBox[0], uvBox[3], colour};
                add_triangles(
                  clip,
                  texture,
                  material,
                  edgeGain,
                  {topLeft, topRight, bottomRight, topLeft, bottomRight, bottomLeft}
                );
            }

            /// <summary>
            /// A rectangle filled with one colour through the white texture (WHITE_ID).
            /// </summary>
            void add_fill(const raster_clip &clip, const std::array<f32, 4> &box, u32 colour) {
                add_rect(clip, WHITE_ID, raster_material::TEXTURE, 0.0f, box, {0.5f, 0.5f, 0.5f, 0.5f}, colour);
            }

            [[nodiscard]] raster_draw_list &list() noexcept {
                return mList;
            }
    };

    /// <summary>
    /// A cleared 64 x 48 target that knows the hand-made textures.
    /// </summary>
    soft_raster hand_target() {
        soft_raster raster(64, 48);
        raster.add_texture(raster_texture{WHITE_ID, 1, 1, WHITE_TEXEL.data()});
        raster.add_texture(raster_texture{ACROSS_ID, 2, 1, BLACK_THEN_WHITE.data()});
        raster.clear(BLACK);
        return raster;
    }

    /// <summary>
    /// A grey of the level with full alpha, as white drawn at that alpha over opaque black shows.
    /// </summary>
    core::rgba8 grey(u8 level) {
        return core::rgba8{level, level, level, 255};
    }

    /// <summary>
    /// The SDF coverage byte of docs/design/19_ui_system.md 13.3 worked out in double precision from a sample and an
    /// edge gain, rounded to the nearest 1/255 (halves up): what the core's fixed point must give for samples and
    /// gains it represents exactly.
    /// </summary>
    u8 expected_coverage(f64 sample, f64 edgeGain) {
        const f64 coverage = std::fmin(std::fmax(0.5 + (sample - 128.0) * edgeGain, 0.0), 1.0);
        return static_cast<u8>(std::floor(coverage * 255.0 + 0.5));
    }
}

TEST_SUITE("testing/soft_raster") {
    TEST_CASE("soft_raster - a cleared target, its pixels, hash and image") {
        soft_raster raster(4, 3);
        CHECK(raster.width() == 4);
        CHECK(raster.height() == 3);
        CHECK(raster.pixels().size() == 4 * 3 * 4);
        CHECK(raster.pixel(0, 0) == core::rgba8{0, 0, 0, 0});
        const u64 empty = raster.pixel_hash();
        raster.clear(RED);
        CHECK(raster.pixel(3, 2) == RED);
        CHECK(raster.pixel(4, 0) == core::rgba8{0, 0, 0, 0});
        CHECK(raster.pixel_hash() != empty);
        const core::image image = raster.to_image();
        CHECK(image.width() == 4);
        CHECK(image.pixel(2, 1) == RED);
        const soft_raster nothing(0, 0);
        CHECK(nothing.to_image().is_empty());
        soft_raster moved = std::move(raster);
        CHECK(moved.pixel(1, 1) == RED);
    }

    TEST_CASE("soft_raster - the core fills exactly the pixel centres a triangle holds, each shared edge once") {
        list_builder hand = {};
        // Two rectangles side by side at half alpha: their shared edge and each one's diagonal blend once.
        hand.add_fill(WHOLE_TARGET, {0.0f, 0.0f, 20.0f, 20.0f}, pack_raster_colour(255, 255, 255, 128));
        hand.add_fill(WHOLE_TARGET, {20.0f, 0.0f, 40.0f, 20.0f}, pack_raster_colour(255, 255, 255, 128));
        hand.add_fill(WHOLE_TARGET, {10.0f, 25.0f, 20.0f, 30.0f}, RED_VERTEX);
        soft_raster raster = hand_target();
        const raster_stats stats = raster.draw(hand.list());
        CHECK(stats.commands == 3);
        CHECK(stats.triangles == 6);
        CHECK(stats.flatTriangles == 6);
        CHECK(stats.pixelsShaded == 20 * 20 * 2 + 10 * 5);
        CHECK(stats.unknownTextures == 0);
        CHECK(stats.rejectedCommands == 0);
        const core::rgba8 once = raster.pixel(5, 15);
        CHECK(once == grey(128));
        CHECK(raster.pixel(10, 10) == once);
        CHECK(raster.pixel(19, 3) == once);
        CHECK(raster.pixel(20, 3) == once);
        CHECK(raster.pixel(39, 19) == once);
        CHECK(raster.pixel(40, 19) == BLACK);
        CHECK(raster.pixel(10, 25) == RED);
        CHECK(raster.pixel(19, 29) == RED);
        CHECK(raster.pixel(20, 29) == BLACK);
        CHECK(raster.pixel(19, 30) == BLACK);
    }

    TEST_CASE("soft_raster - the core's scissor keeps a pixel a fractional clip edge cuts, a NaN clip none") {
        list_builder hand = {};
        hand.add_fill({0.0f, 0.0f, 14.5f, 48.0f}, {10.0f, 0.0f, 30.0f, 4.0f}, RED_VERTEX);
        hand.add_fill({10.75f, 0.0f, 64.0f, 48.0f}, {5.0f, 6.0f, 20.0f, 8.0f}, RED_VERTEX);
        hand.add_fill({30.2f, 20.0f, 30.6f, 48.0f}, {25.0f, 20.0f, 40.0f, 22.0f}, RED_VERTEX);
        // Beyond the target on every side: clamped to it.
        hand.add_fill({-5.0f, 40.0f, 200.0f, 200.0f}, {60.0f, 46.0f, 70.0f, 50.0f}, GREEN_VERTEX);
        const f32 notANumber = std::numeric_limits<f32>::quiet_NaN();
        hand.add_fill({notANumber, 0.0f, 64.0f, 48.0f}, {0.0f, 38.0f, 8.0f, 40.0f}, RED_VERTEX);
        soft_raster raster = hand_target();
        const raster_stats stats = raster.draw(hand.list());

        CHECK(raster.pixel(9, 1) == BLACK);
        CHECK(raster.pixel(14, 1) == RED);
        CHECK(raster.pixel(15, 1) == BLACK);
        CHECK(raster.pixel(9, 6) == BLACK);
        CHECK(raster.pixel(10, 6) == RED);
        CHECK(raster.pixel(29, 20) == BLACK);
        CHECK(raster.pixel(30, 20) == RED);
        CHECK(raster.pixel(31, 20) == BLACK);
        CHECK(raster.pixel(63, 47) == GREEN);
        CHECK(raster.pixel(4, 39) == BLACK);
        CHECK(stats.pixelsShaded == 5 * 4 + 10 * 2 + 1 * 2 + 4 * 2);
    }

    TEST_CASE("soft_raster - the core samples RGBA8 bilinearly at texel centres with clamped edges") {
        list_builder hand = {};
        // Four pixels across the two texels: a quarter texel left and right of each centre.
        hand.add_rect(
          WHOLE_TARGET,
          ACROSS_ID,
          raster_material::TEXTURE,
          0.0f,
          {0.0f, 0.0f, 4.0f, 1.0f},
          {0.0f, 0.0f, 1.0f, 1.0f},
          WHITE_VERTEX
        );
        // One pixel per coordinate: the first texel's centre, the midpoint, the second's centre, beyond either edge.
        const std::array<f32, 5> coordinates = {0.25f, 0.5f, 0.75f, -1.0f, 2.0f};
        for (usize index = 0; index < coordinates.size(); ++index) {
            const f32 left = static_cast<f32>(index);
            const f32 at = coordinates[index];
            hand.add_rect(
              WHOLE_TARGET,
              ACROSS_ID,
              raster_material::TEXTURE,
              0.0f,
              {left, 2.0f, left + 1.0f, 3.0f},
              {at, 0.5f, at, 0.5f},
              WHITE_VERTEX
            );
        }
        soft_raster raster = hand_target();
        (void) raster.draw(hand.list());
        CHECK(raster.pixel(0, 0) == grey(0));
        CHECK(raster.pixel(1, 0) == grey(64));
        CHECK(raster.pixel(2, 0) == grey(191));
        CHECK(raster.pixel(3, 0) == grey(255));
        const std::array<u8, 5> expected = {0, 128, 255, 0, 255};
        for (usize index = 0; index < expected.size(); ++index) {
            CAPTURE(index);
            CHECK(raster.pixel(static_cast<u32>(index), 2) == grey(expected[index]));
        }
    }

    TEST_CASE("soft_raster - the core gives the bytes pinned before its split from ImGui") {
        // The triangles of test_soft_raster_imgui.cpp's pinned case, mapped into target pixels as its adapter maps
        // them: DisplayPos (-3.5, 2.25) and FramebufferScale 1.5, in f32 in the same order, so the hash is the same.
        std::array<u8, 4 * 4 * 4> texels = {};
        for (u32 index = 0; index < 16; ++index) {
            texels[index * 4 + 0] = static_cast<u8>(index * 16);
            texels[index * 4 + 1] = static_cast<u8>(255 - index * 13);
            texels[index * 4 + 2] = static_cast<u8>((index * 71) % 256);
            texels[index * 4 + 3] = static_cast<u8>(128 + index * 8);
        }
        constexpr u64 TEXELS_ID = 10;
        const auto x = [](f32 value) {
            return (value - -3.5f) * 1.5f;
        };
        const auto y = [](f32 value) {
            return (value - 2.25f) * 1.5f;
        };

        list_builder hand = {};
        hand.add_triangles({x(-3.5f), y(2.25f), x(35.3f), y(30.1f)}, TEXELS_ID, raster_material::TEXTURE, 0.0f, {
          raster_vertex{x(-1.3f), y(4.7f), 0.1f, 0.2f, pack_raster_colour(255, 40, 40, 200)},
          raster_vertex{x(34.6f), y(9.9f), 0.9f, 0.35f, pack_raster_colour(40, 255, 40, 160)},
          raster_vertex{x(8.1f), y(32.3f), 0.4f, 1.3f, pack_raster_colour(40, 40, 255, 255)}
        });
        hand.add_fill(
          {x(1.7f), y(3.3f), x(20.45f), y(18.85f)},
          {x(0.25f), y(5.5f), x(27.75f), y(12.125f)},
          pack_raster_colour(250, 220, 10, 96)
        );
        soft_raster raster = hand_target();
        raster.add_texture(raster_texture{TEXELS_ID, 4, 4, texels.data()});
        raster.clear(core::rgba8{29, 32, 38, 255});
        const raster_stats stats = raster.draw(hand.list());

        CHECK(stats.triangles == 3);
        CHECK(stats.flatTriangles == 2);
        CHECK(stats.pixelsShaded == 1345);
        CHECK(raster.pixel_hash() == 0xFF934444B39A5F89ull);
    }

    TEST_CASE("soft_raster - SOLID draws the vertex colour and reads no texture") {
        list_builder hand = {};
        // Texture 99 is not registered: SOLID never looks it up.
        hand.add_rect(
          WHOLE_TARGET,
          99,
          raster_material::SOLID,
          0.0f,
          {0.0f, 0.0f, 4.0f, 4.0f},
          {0.0f, 0.0f, 1.0f, 1.0f},
          pack_raster_colour(10, 20, 30, 255)
        );
        hand.add_triangles(WHOLE_TARGET, 0, raster_material::SOLID, 0.0f, {
          raster_vertex{10.0f, 0.0f, 0.0f, 0.0f, pack_raster_colour(0, 0, 0, 255)},
          raster_vertex{30.0f, 0.0f, 0.0f, 0.0f, pack_raster_colour(255, 0, 0, 255)},
          raster_vertex{10.0f, 20.0f, 0.0f, 0.0f, pack_raster_colour(0, 0, 0, 255)}
        });
        soft_raster raster = hand_target();
        const raster_stats stats = raster.draw(hand.list());
        CHECK(stats.unknownTextures == 0);
        CHECK(raster.pixel(3, 3) == core::rgba8{10, 20, 30, 255});
        // A gradient: red grows along x.
        CHECK(raster.pixel(11, 1).r < raster.pixel(20, 1).r);
        CHECK(raster.pixel(20, 1).r < raster.pixel(26, 1).r);
    }

    TEST_CASE("soft_raster - COVERAGE multiplies the vertex alpha by the R8 texel, rounded to a byte") {
        constexpr u64 COVERAGE_ID = 20;
        constexpr std::array<u8, 4> COVERAGE_TEXELS = {0, 64, 128, 255};
        list_builder hand = {};
        // One pixel per texel, sampled at its centre: rows 0 (opaque white) and 2 (white at alpha 128).
        constexpr std::array<u8, 2> ALPHAS = {255, 128};
        for (usize band = 0; band < ALPHAS.size(); ++band) {
            const f32 row = static_cast<f32>(band * 2);
            hand.add_rect(
              WHOLE_TARGET,
              COVERAGE_ID,
              raster_material::COVERAGE,
              0.0f,
              {0.0f, row, 4.0f, row + 1.0f},
              {0.0f, 0.0f, 1.0f, 1.0f},
              pack_raster_colour(255, 255, 255, ALPHAS[band])
            );
        }
        soft_raster raster = hand_target();
        raster.add_texture(
          raster_texture{COVERAGE_ID, 4, 1, COVERAGE_TEXELS.data(), raster_texture_format::R8}
        );
        const raster_stats stats = raster.draw(hand.list());
        CHECK(stats.unknownTextures == 0);
        const std::array<u8, 4> opaque = {0, 64, 128, 255};
        const std::array<u8, 4> half = {0, 32, 64, 128};
        for (u32 column = 0; column < 4; ++column) {
            CAPTURE(column);
            CHECK(raster.pixel(column, 0) == grey(opaque[column]));
            CHECK(raster.pixel(column, 2) == grey(half[column]));
        }
    }

    TEST_CASE("soft_raster - SDF coverage is saturate(0.5 + (s - 128) * edgeGain) at texel centres") {
        // Five texels at distances around the edge: well outside, just outside, on the edge, just inside, well inside.
        constexpr u64 FIELD_ID = 21;
        constexpr std::array<u8, 5> FIELD = {0, 120, 128, 136, 255};
        // Edge gains a 6 px spread gives at 1, 2 and 4 target pixels per bake pixel and softness 1, and one at
        // softness 4: 0.046875, 0.09375, 0.1875 and 0.0234375, every one exact in 16 fraction bits.
        const std::array<f32, 4> gains = {
          sdf_edge_gain(6.0f, sdf_target_pixels_per_bake_pixel(16.0f, 1.0f, 16.0f), 1.0f),
          sdf_edge_gain(6.0f, sdf_target_pixels_per_bake_pixel(32.0f, 1.0f, 16.0f), 1.0f),
          sdf_edge_gain(6.0f, sdf_target_pixels_per_bake_pixel(32.0f, 2.0f, 16.0f), 1.0f),
          sdf_edge_gain(6.0f, sdf_target_pixels_per_bake_pixel(32.0f, 1.0f, 16.0f), 4.0f)
        };
        CHECK(gains[0] == 0.046875f);
        CHECK(gains[1] == 0.09375f);
        CHECK(gains[2] == 0.1875f);
        CHECK(gains[3] == 0.0234375f);
        list_builder hand = {};
        for (usize row = 0; row < gains.size(); ++row) {
            const f32 top = static_cast<f32>(row * 2);
            hand.add_rect(
              WHOLE_TARGET,
              FIELD_ID,
              raster_material::SDF,
              gains[row],
              {0.0f, top, 5.0f, top + 1.0f},
              {0.0f, 0.0f, 1.0f, 1.0f},
              WHITE_VERTEX
            );
        }
        soft_raster raster = hand_target();
        raster.add_texture(raster_texture{FIELD_ID, 5, 1, FIELD.data(), raster_texture_format::R8});
        const raster_stats stats = raster.draw(hand.list());
        CHECK(stats.unknownTextures == 0);
        CHECK(stats.rejectedCommands == 0);
        for (usize row = 0; row < gains.size(); ++row) {
            for (u32 column = 0; column < FIELD.size(); ++column) {
                CAPTURE(row);
                CAPTURE(column);
                const u8 coverage = expected_coverage(static_cast<f64>(FIELD[column]), static_cast<f64>(gains[row]));
                CHECK(raster.pixel(column, static_cast<u32>(row * 2)) == grey(coverage));
            }
        }
        // On the edge coverage is a half (128 of 255); far inside and outside it saturates.
        CHECK(raster.pixel(2, 0) == grey(128));
        CHECK(raster.pixel(0, 0) == grey(0));
        CHECK(raster.pixel(4, 0) == grey(255));
        // 8 bytes outside at 0.1875 a byte: 0.5 - 1.5 saturates to 0; 8 inside to 1.
        CHECK(raster.pixel(1, 4) == grey(0));
        CHECK(raster.pixel(3, 4) == grey(255));
    }

    TEST_CASE("soft_raster - an SDF ramp is 'softness' target pixels wide, centred on the edge") {
        // A field rising 16 a texel (a spread of 8 bake pixels in 128 steps), drawn at two target pixels a texel, so
        // the distance rises 8 a target pixel and crosses 128 between columns 16 and 17.
        constexpr u64 FIELD_ID = 22;
        std::array<u8, 16> field = {};
        for (u32 texel = 0; texel < 16; ++texel) {
            field[texel] = static_cast<u8>(texel * 16);
        }
        list_builder hand = {};
        const std::array<f32, 3> softness = {1.0f, 2.0f, 4.0f};
        for (usize row = 0; row < softness.size(); ++row) {
            const f32 top = static_cast<f32>(row * 2);
            hand.add_rect(
              WHOLE_TARGET,
              FIELD_ID,
              raster_material::SDF,
              sdf_edge_gain(8.0f, 2.0f, softness[row]),
              {0.0f, top, 32.0f, top + 1.0f},
              {0.0f, 0.0f, 1.0f, 1.0f},
              WHITE_VERTEX
            );
        }
        soft_raster raster = hand_target();
        raster.add_texture(raster_texture{FIELD_ID, 16, 1, field.data(), raster_texture_format::R8});
        (void) raster.draw(hand.list());

        // Coverage at column x is 0.5 + (x - 16.5) / softness: softness 1 steps from 0 to 1 between columns 16 and
        // 17; softness 2 passes 0.25 and 0.75 there; softness 4 passes 0.125, 0.375, 0.625 and 0.875 from column 15.
        CHECK(raster.pixel(16, 0) == grey(0));
        CHECK(raster.pixel(17, 0) == grey(255));
        CHECK(raster.pixel(15, 2) == grey(0));
        CHECK(raster.pixel(16, 2) == grey(64));
        CHECK(raster.pixel(17, 2) == grey(191));
        CHECK(raster.pixel(18, 2) == grey(255));
        CHECK(raster.pixel(14, 4) == grey(0));
        CHECK(raster.pixel(15, 4) == grey(32));
        CHECK(raster.pixel(16, 4) == grey(96));
        CHECK(raster.pixel(17, 4) == grey(159));
        CHECK(raster.pixel(18, 4) == grey(223));
        CHECK(raster.pixel(19, 4) == grey(255));
    }

    TEST_CASE("soft_raster - SDF keeps the bilinear distance unrounded where COVERAGE rounds it to a byte") {
        // Halfway between texels 128 and 129 the distance is 128.5. At a gain of 0.25 SDF covers 0.625 (159 of 255);
        // rounding the sample to 129 first would cover 0.75 (191). COVERAGE reads the same texels as 129.
        constexpr u64 FIELD_ID = 23;
        constexpr std::array<u8, 2> FIELD = {128, 129};
        list_builder hand = {};
        hand.add_rect(
          WHOLE_TARGET,
          FIELD_ID,
          raster_material::SDF,
          0.25f,
          {0.0f, 0.0f, 1.0f, 1.0f},
          {0.5f, 0.5f, 0.5f, 0.5f},
          WHITE_VERTEX
        );
        hand.add_rect(
          WHOLE_TARGET,
          FIELD_ID,
          raster_material::COVERAGE,
          0.0f,
          {0.0f, 2.0f, 1.0f, 3.0f},
          {0.5f, 0.5f, 0.5f, 0.5f},
          WHITE_VERTEX
        );
        soft_raster raster = hand_target();
        raster.add_texture(raster_texture{FIELD_ID, 2, 1, FIELD.data(), raster_texture_format::R8});
        const raster_stats stats = raster.draw(hand.list());
        CHECK(stats.flatTriangles == 4);
        CHECK(raster.pixel(0, 0) == grey(159));
        CHECK(raster.pixel(0, 2) == grey(129));
    }

    TEST_CASE("soft_raster - SDF coverage multiplies the vertex alpha after its rounding, colour unchanged") {
        // On the edge coverage is 128 of 255; a vertex alpha of 200 becomes round(200 * 128 / 255) = 100, and the
        // straight blend of (240, 80, 20) at 100 over opaque black gives round(c * 100 / 255).
        constexpr u64 FIELD_ID = 24;
        constexpr std::array<u8, 1> FIELD = {128};
        list_builder hand = {};
        hand.add_rect(
          WHOLE_TARGET,
          FIELD_ID,
          raster_material::SDF,
          0.5f,
          {0.0f, 0.0f, 2.0f, 2.0f},
          {0.5f, 0.5f, 0.5f, 0.5f},
          pack_raster_colour(240, 80, 20, 200)
        );
        soft_raster raster = hand_target();
        raster.add_texture(raster_texture{FIELD_ID, 1, 1, FIELD.data(), raster_texture_format::R8});
        (void) raster.draw(hand.list());
        CHECK(raster.pixel(1, 1) == core::rgba8{94, 31, 8, 255});
    }

    TEST_CASE("soft_raster - a TEXTURE command whose texture is missing or mismatched draws white and is counted") {
        constexpr u64 FIELD_ID = 25;
        constexpr std::array<u8, 1> FIELD = {255};
        list_builder hand = {};
        // Unregistered, then an R8 texture under TEXTURE: both draw the vertex colour, as the renderer's white
        // fallback does.
        hand.add_rect(
          WHOLE_TARGET,
          42,
          raster_material::TEXTURE,
          0.0f,
          {0.0f, 0.0f, 2.0f, 2.0f},
          {0.0f, 0.0f, 1.0f, 1.0f},
          GREEN_VERTEX
        );
        hand.add_rect(
          WHOLE_TARGET,
          FIELD_ID,
          raster_material::TEXTURE,
          0.0f,
          {4.0f, 0.0f, 6.0f, 2.0f},
          {0.0f, 0.0f, 1.0f, 1.0f},
          RED_VERTEX
        );
        soft_raster raster = hand_target();
        raster.add_texture(raster_texture{FIELD_ID, 1, 1, FIELD.data(), raster_texture_format::R8});
        const raster_stats stats = raster.draw(hand.list());
        CHECK(stats.unknownTextures == 2);
        CHECK(stats.commands == 2);
        CHECK(stats.triangles == 4);
        CHECK(stats.pixelsShaded == 8);
        CHECK(raster.pixel(1, 1) == GREEN);
        CHECK(raster.pixel(5, 1) == RED);
    }

    TEST_CASE("soft_raster - a COVERAGE command whose texture is missing or mismatched is not drawn and is counted") {
        list_builder hand = {};
        // Unregistered, then an RGBA8 texture under COVERAGE: a glyph page that is not ready draws nothing.
        hand.add_rect(
          WHOLE_TARGET,
          43,
          raster_material::COVERAGE,
          0.0f,
          {0.0f, 0.0f, 2.0f, 2.0f},
          {0.0f, 0.0f, 1.0f, 1.0f},
          WHITE_VERTEX
        );
        hand.add_rect(
          WHOLE_TARGET,
          WHITE_ID,
          raster_material::COVERAGE,
          0.0f,
          {4.0f, 0.0f, 6.0f, 2.0f},
          {0.0f, 0.0f, 1.0f, 1.0f},
          WHITE_VERTEX
        );
        soft_raster raster = hand_target();
        const u64 before = raster.pixel_hash();
        const raster_stats stats = raster.draw(hand.list());
        CHECK(stats.unknownTextures == 2);
        CHECK(stats.commands == 2);
        CHECK(stats.triangles == 0);
        CHECK(stats.pixelsShaded == 0);
        CHECK(stats.rejectedCommands == 0);
        CHECK(raster.pixel_hash() == before);
    }

    TEST_CASE("soft_raster - an SDF command whose texture is missing or mismatched is not drawn and is counted") {
        list_builder hand = {};
        // Unregistered, then an RGBA8 texture under SDF: a glyph page that is not ready draws nothing.
        hand.add_rect(
          WHOLE_TARGET,
          44,
          raster_material::SDF,
          0.5f,
          {0.0f, 0.0f, 2.0f, 2.0f},
          {0.0f, 0.0f, 1.0f, 1.0f},
          WHITE_VERTEX
        );
        hand.add_rect(
          WHOLE_TARGET,
          WHITE_ID,
          raster_material::SDF,
          0.5f,
          {4.0f, 0.0f, 6.0f, 2.0f},
          {0.0f, 0.0f, 1.0f, 1.0f},
          WHITE_VERTEX
        );
        soft_raster raster = hand_target();
        const u64 before = raster.pixel_hash();
        const raster_stats stats = raster.draw(hand.list());
        CHECK(stats.unknownTextures == 2);
        CHECK(stats.commands == 2);
        CHECK(stats.triangles == 0);
        CHECK(stats.pixelsShaded == 0);
        CHECK(stats.rejectedCommands == 0);
        CHECK(raster.pixel_hash() == before);
    }

    TEST_CASE("soft_raster - a command whose indices leave the list or whose edge gain is out of range is not drawn") {
        constexpr u64 FIELD_ID = 26;
        constexpr std::array<u8, 1> FIELD = {255};
        list_builder hand = {};
        hand.add_fill(WHOLE_TARGET, {0.0f, 0.0f, 4.0f, 4.0f}, RED_VERTEX);
        // An edge gain of 2^20 less a little still draws.
        hand.add_rect(
          WHOLE_TARGET,
          FIELD_ID,
          raster_material::SDF,
          1048575.0f,
          {10.0f, 0.0f, 12.0f, 2.0f},
          {0.5f, 0.5f, 0.5f, 0.5f},
          GREEN_VERTEX
        );
        raster_draw_list &list = hand.list();
        const raster_command good = list.commands.front();
        const u32 indexCount = static_cast<u32>(list.indices.size());

        // Past the end of the indices, a first index past it, and an index naming a vertex the list does not hold.
        raster_command longRange = good;
        longRange.firstIndex = indexCount - 3;
        longRange.indexCount = 6;
        raster_command farStart = good;
        farStart.firstIndex = 0xFFFFFFF0u;
        raster_command farVertex = good;
        farVertex.vertexOffset = static_cast<u32>(list.vertices.size()) - 3;
        list.commands.push_back(longRange);
        list.commands.push_back(farStart);
        list.commands.push_back(farVertex);

        // SDF edge gains that are not finite, negative, or 2^20 and more.
        const std::array<f32, 4> refused = {
          std::numeric_limits<f32>::quiet_NaN(),
          std::numeric_limits<f32>::infinity(),
          -0.5f,
          1048576.0f
        };
        for (const f32 gain : refused) {
            raster_command sdf = good;
            sdf.material = raster_material::SDF;
            sdf.texture = FIELD_ID;
            sdf.edgeGain = gain;
            list.commands.push_back(sdf);
        }

        soft_raster raster = hand_target();
        raster.add_texture(raster_texture{FIELD_ID, 1, 1, FIELD.data(), raster_texture_format::R8});
        const raster_stats stats = raster.draw(list);
        CHECK(stats.commands == 9);
        CHECK(stats.rejectedCommands == 7);
        CHECK(stats.pixelsShaded == 16 + 4);
        CHECK(raster.pixel(3, 3) == RED);
        CHECK(raster.pixel(11, 1) == GREEN);
    }

    TEST_CASE("soft_raster - the core refuses a triangle beyond the fixed-point range or not finite, and counts it") {
        const f32 notANumber = std::numeric_limits<f32>::quiet_NaN();
        list_builder hand = {};
        hand.add_fill(WHOLE_TARGET, {notANumber, 0.0f, 8.0f, 8.0f}, RED_VERTEX);
        hand.add_fill(WHOLE_TARGET, {0.0f, 20.0f, 2097152.0f, 24.0f}, RED_VERTEX);
        hand.add_rect(
          WHOLE_TARGET,
          WHITE_ID,
          raster_material::TEXTURE,
          0.0f,
          {0.0f, 32.0f, 8.0f, 36.0f},
          {0.5f, 0.5f, 3.0e6f, 0.5f},
          RED_VERTEX
        );
        hand.add_fill(WHOLE_TARGET, {40.0f, 42.0f, 2097151.0f, 46.0f}, GREEN_VERTEX);
        soft_raster raster = hand_target();
        const raster_stats stats = raster.draw(hand.list());
        CHECK(stats.outOfRangeTriangles == 6);
        CHECK(stats.triangles == 2);
        CHECK(stats.pixelsShaded == 24 * 4);
        CHECK(raster.pixel(4, 4) == BLACK);
        CHECK(raster.pixel(4, 22) == BLACK);
        CHECK(raster.pixel(4, 34) == BLACK);
        CHECK(raster.pixel(40, 42) == GREEN);
    }

    TEST_CASE("soft_raster - the core draws nothing on an empty list or a moved-from target") {
        soft_raster raster = hand_target();
        const u64 before = raster.pixel_hash();
        const raster_stats none = raster.draw(raster_draw_list{});
        CHECK(none.commands == 0);
        CHECK(raster.pixel_hash() == before);

        list_builder hand = {};
        hand.add_fill(WHOLE_TARGET, {0.0f, 0.0f, 4.0f, 3.0f}, GREEN_VERTEX);
        soft_raster moved = std::move(raster);
        // The moved-from object is read on purpose: it is an empty 0 x 0 target with no textures.
        REQUIRE(raster.width() == 0);
        const raster_stats emptyStats = raster.draw(hand.list());
        CHECK(emptyStats.commands == 1);
        CHECK(emptyStats.pixelsShaded == 0);
        const raster_stats movedStats = moved.draw(hand.list());
        CHECK(movedStats.unknownTextures == 0);
        CHECK(movedStats.pixelsShaded == 12);
        CHECK(moved.pixel(3, 2) == GREEN);
    }
}
