#include "conjure/testing/doctest.h"

#include "conjure/testing/raster_draw_list.h"
#include "conjure/testing/soft_raster.h"

#include "hlsl_shim.h"

#include "conjure/core/image.h"
#include "conjure/core/types.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <vector>

// The game UI's text coverage compiled natively (docs/design/19_ui_system.md 13.3, 13.5):
// engine/shaders/shared/ui_coverage.hlsli, the expressions ui.hlsl evaluates, is included through the HLSL shim and
// held to the CPU rasteriser the UI goldens draw with (tests/support/engine soft_raster, linked into this binary), so
// the GPU's coverage and the goldens' cannot drift apart without a failure on every build. The rasteriser evaluates
// the same expressions in fixed point and rounds the coverage to a byte once; the shader's coverage, rounded the same
// way, must land within one step of it (13.5's tolerance) for every distance byte and every edge gain of the grid
// (SDF_TEXT), and for every coverage byte (COVERAGE_TEXT).

#ifndef CONJURE_TEST_UI_COVERAGE_HLSLI
    #error "CONJURE_TEST_UI_COVERAGE_HLSLI must name engine/shaders/shared/ui_coverage.hlsli"
#endif

CONJURE_HLSL_SOURCE_BEGIN

namespace conjure::testing::hlsl {
#include CONJURE_TEST_UI_COVERAGE_HLSLI
}

CONJURE_HLSL_SOURCE_END

using namespace conjure;
using namespace conjure::testing;

namespace {

    constexpr u64 PAGE_ID = 7;
    constexpr u32 PAGE_SIZE = 4;
    constexpr u32 TARGET_SIZE = 4;

    /// <summary>
    /// The coverage byte soft_raster draws for a page of 'material' (SDF or COVERAGE) that holds 'pageByte'
    /// everywhere: a white, opaque quad over the whole target on transparent black, whose alpha is then the coverage
    /// itself (the blend adds nothing to an empty pixel). Every pixel samples the same byte, so any one tells.
    /// </summary>
    [[nodiscard]] u32 raster_coverage(u8 pageByte, f32 edgeGain, raster_material material = raster_material::SDF) {
        const std::vector<u8> page(PAGE_SIZE * PAGE_SIZE, pageByte);
        soft_raster raster(TARGET_SIZE, TARGET_SIZE);
        raster.add_texture({PAGE_ID, PAGE_SIZE, PAGE_SIZE, page.data(), raster_texture_format::R8});
        raster.clear(core::rgba8{0, 0, 0, 0});
        const u32 white = pack_raster_colour(255, 255, 255, 255);
        const f32 size = static_cast<f32>(TARGET_SIZE);
        raster_draw_list list = {};
        list.vertices = {
          {0.0f, 0.0f, 0.0f, 0.0f, white},
          {size, 0.0f, 1.0f, 0.0f, white},
          {size, size, 1.0f, 1.0f, white},
          {0.0f, size, 0.0f, 1.0f, white},
        };
        list.indices = {0, 1, 2, 0, 2, 3};
        raster_command command = {};
        command.clip = {0.0f, 0.0f, size, size};
        command.texture = PAGE_ID;
        command.indexCount = 6;
        command.edgeGain = edgeGain;
        command.material = material;
        list.commands.push_back(command);
        const raster_stats stats = raster.draw(list);
        REQUIRE(stats.rejectedCommands == 0);
        REQUIRE(stats.unknownTextures == 0);
        const core::rgba8 pixel = raster.pixel(1, 2);
        // Straight alpha over transparent black: a white source leaves its alpha in every colour channel too.
        CHECK(pixel.r == pixel.a);
        return pixel.a;
    }

    /// <summary>
    /// The shader's coverage as the target stores it: rounded to the nearest byte.
    /// </summary>
    [[nodiscard]] u32 shader_coverage(f32 distanceByte, f32 edgeGain) {
        const f32 coverage = testing::hlsl::ui_sdf_coverage(distanceByte, edgeGain);
        return static_cast<u32>(std::lround(coverage * 255.0f));
    }

    /// <summary>
    /// Edge gains as the paint step computes them (sdf_edge_gain of the bake's spread, the bake-to-target scale and the
    /// softness), from a ramp many bytes wide to one a fraction of a byte wide, plus the degenerate 0 (a flat 0.5).
    /// </summary>
    [[nodiscard]] std::vector<f32> edge_gains() {
        std::vector<f32> gains = {0.0f};
        const std::array<f32, 3> spreads = {4.0f, 6.0f, 8.0f};
        const std::array<f32, 4> sizes = {8.0f, 16.0f, 48.0f, 160.0f};
        const std::array<f32, 3> softnesses = {0.5f, 1.0f, 3.0f};
        for (const f32 spread : spreads) {
            for (const f32 size : sizes) {
                for (const f32 softness : softnesses) {
                    const f32 pxPerBakePx = sdf_target_pixels_per_bake_pixel(size, 1.0f, 32.0f);
                    gains.push_back(sdf_edge_gain(spread, pxPerBakePx, softness));
                }
            }
        }
        gains.push_back(sdf_edge_gain(6.0f, sdf_target_pixels_per_bake_pixel(24.0f, 2.5f, 64.0f), 1.0f));
        gains.push_back(4096.0f);   // far narrower than a byte: a hard edge
        return gains;
    }
}

TEST_SUITE("renderer/ui_coverage_reference") {

    TEST_CASE("ui_coverage_reference - the shader's SDF coverage matches the goldens' rasteriser within one step") {
        u32 compared = 0;
        u32 largestDifference = 0;
        for (const f32 gain : edge_gains()) {
            for (u32 byte = 0; byte <= 255; ++byte) {
                const u32 expected = raster_coverage(static_cast<u8>(byte), gain);
                const u32 actual = shader_coverage(static_cast<f32>(byte), gain);
                const u32 difference = expected > actual ? expected - actual : actual - expected;
                largestDifference = std::max(largestDifference, difference);
                if (difference > 1) {
                    CAPTURE(gain);
                    CAPTURE(byte);
                    CHECK(actual == expected);
                }
                ++compared;
            }
        }
        CHECK(compared == static_cast<u32>(edge_gains().size()) * 256);
        CHECK(largestDifference <= 1);
    }

    TEST_CASE("ui_coverage_reference - the shader's COVERAGE_TEXT coverage matches the goldens' rasteriser") {
        u32 largestDifference = 0;
        for (u32 byte = 0; byte <= 255; ++byte) {
            const u32 expected = raster_coverage(static_cast<u8>(byte), 0.0f, raster_material::COVERAGE);
            const f32 coverage = testing::hlsl::ui_r8_coverage(static_cast<f32>(byte) / 255.0f);
            const u32 actual = static_cast<u32>(std::lround(coverage * 255.0f));
            const u32 difference = expected > actual ? expected - actual : actual - expected;
            largestDifference = std::max(largestDifference, difference);
            if (difference > 1) {
                CAPTURE(byte);
                CHECK(actual == expected);
            }
        }
        CHECK(largestDifference <= 1);
        // The page's sample is the coverage, clamped to [0, 1].
        CHECK(testing::hlsl::ui_r8_coverage(0.0f) == 0.0f);
        CHECK(testing::hlsl::ui_r8_coverage(1.0f) == 1.0f);
        CHECK(testing::hlsl::ui_r8_coverage(0.25f) == 0.25f);
        CHECK(testing::hlsl::ui_r8_coverage(1.5f) == 1.0f);
    }

    TEST_CASE("ui_coverage_reference - the coverage is a half on the edge byte and saturates away from it") {
        CHECK(testing::hlsl::ui_sdf_coverage(128.0f, 0.25f) == doctest::Approx(0.5f));
        CHECK(testing::hlsl::ui_sdf_coverage(128.0f, 0.0f) == doctest::Approx(0.5f));
        CHECK(testing::hlsl::ui_sdf_coverage(255.0f, 0.25f) == 1.0f);
        CHECK(testing::hlsl::ui_sdf_coverage(0.0f, 0.25f) == 0.0f);
        CHECK(testing::hlsl::CONJURE_UI_SDF_EDGE_BYTE == 128.0f);
    }

    TEST_CASE("ui_coverage_reference - the ramp is 'softness' target pixels wide and linear in the distance") {
        // A bake with a 6-pixel spread at 32 px per em drawn at 16 px: half a target pixel per bake pixel, so one
        // target pixel is 2 bake pixels, 2 * 128 / 6 bytes of distance. A softness of 1 then ramps from 0 to 1
        // across exactly one target pixel of distance.
        const f32 pxPerBakePx = sdf_target_pixels_per_bake_pixel(16.0f, 1.0f, 32.0f);
        const f32 gain = sdf_edge_gain(6.0f, pxPerBakePx, 1.0f);
        const f32 bytesPerTargetPixel = 128.0f / (6.0f * pxPerBakePx);
        CHECK(testing::hlsl::ui_sdf_coverage(128.0f + bytesPerTargetPixel * 0.5f, gain) == doctest::Approx(1.0f));
        CHECK(testing::hlsl::ui_sdf_coverage(128.0f - bytesPerTargetPixel * 0.5f, gain) == doctest::Approx(0.0f));
        CHECK(testing::hlsl::ui_sdf_coverage(128.0f + bytesPerTargetPixel * 0.25f, gain) == doctest::Approx(0.75f));
        // Fractional samples (the bilinear sum is not rounded) move the coverage continuously.
        const f32 below = testing::hlsl::ui_sdf_coverage(130.25f, gain);
        const f32 above = testing::hlsl::ui_sdf_coverage(130.5f, gain);
        CHECK(above > below);
        CHECK(above - below == doctest::Approx(0.25f * gain));
    }
}
