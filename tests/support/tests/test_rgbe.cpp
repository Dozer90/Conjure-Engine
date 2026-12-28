#include "conjure/testing/doctest.h"

#include "conjure/testing/rgbe.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <vector>

using namespace conjure;
using namespace conjure::testing;

TEST_SUITE("testing/rgbe") {

    TEST_CASE("rgbe - a flat scanline stores black and the shared exponent in pixel order") {
        const std::array<rgbe_pixel, 2> pixels = {
          to_rgbe(math::vec3(0.0f)), to_rgbe(math::vec3(2.0f, 1.0f, 0.5f))
        };
        std::vector<u8> bytes = {};
        append_flat_scanline(bytes, pixels);
        const std::vector<u8> expected = {0, 0, 0, 0, 128, 64, 32, 130};
        CHECK(bytes == expected);
    }

    TEST_CASE("rgbe - the golden sky keeps one 128-byte literal per channel even for a constant row") {
        CHECK(radiance_header(128, 64) == "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 64 +X 128\n");
        // The ground colour in sky_radiance, with 2^-3 as the shared scale.
        constexpr rgbe_pixel GROUND = {245, 204, 163, 125};
        const std::vector<rgbe_pixel> row(128, to_rgbe(math::vec3(0.12f, 0.1f, 0.08f)));
        std::vector<u8> bytes = {};
        append_run_length_scanline(bytes, row, rgbe_runs::LITERALS_ONLY);
        std::vector<u8> expected = {2, 2, 0, 128};
        for (const u8 channel : GROUND) {
            expected.push_back(128);
            expected.insert(expected.end(), 128, channel);
        }
        CHECK(bytes == expected);

        // A repeat can hold only 127 bytes. The last byte of this row needs its own literal.
        std::vector<u8> compressed = {};
        append_run_length_scanline(compressed, row);
        const std::vector<u8> runs = {
          2, 2, 0, 128, 255, 245, 1, 245, 255, 204, 1, 204, 255, 163, 1, 163, 255, 125, 1, 125
        };
        CHECK(compressed == runs);
    }
}
