#include "conjure/testing/doctest.h"

#include "conjure/core/types.h"
#include "conjure/editor/theme.h"
#include "editor/core/theme_colour_math.h"

#include <array>
#include <cmath>
#include <optional>
#include <string_view>

// The colour science behind the theme rules (engine/src/editor/core/theme_colour_math.h): the WCAG examples, CIELAB
// reference values and the 34 CIEDE2000 test pairs Sharma, Wu and Dalal (2005) published with the formula.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::colour_math;

namespace {
    [[nodiscard]] theme_colour colour(std::string_view text) {
        const std::optional<theme_colour> parsed = parse_theme_colour(text);
        REQUIRE_MESSAGE(parsed.has_value(), text);
        return *parsed;
    }

    /// <summary>
    /// One row of the Sharma, Wu and Dalal table: two CIELAB colours and their CIEDE2000 difference to four places.
    /// </summary>
    struct sharma_pair {
        cielab first = {};
        cielab second = {};
        f64 difference = 0.0;
    };

    constexpr std::array<sharma_pair, 34> SHARMA_PAIRS = {{
        {{50.0000, 2.6772, -79.7751}, {50.0000, 0.0000, -82.7485}, 2.0425},
        {{50.0000, 3.1571, -77.2803}, {50.0000, 0.0000, -82.7485}, 2.8615},
        {{50.0000, 2.8361, -74.0200}, {50.0000, 0.0000, -82.7485}, 3.4412},
        {{50.0000, -1.3802, -84.2814}, {50.0000, 0.0000, -82.7485}, 1.0000},
        {{50.0000, -1.1848, -84.8006}, {50.0000, 0.0000, -82.7485}, 1.0000},
        {{50.0000, -0.9009, -85.5211}, {50.0000, 0.0000, -82.7485}, 1.0000},
        {{50.0000, 0.0000, 0.0000}, {50.0000, -1.0000, 2.0000}, 2.3669},
        {{50.0000, -1.0000, 2.0000}, {50.0000, 0.0000, 0.0000}, 2.3669},
        {{50.0000, 2.4900, -0.0010}, {50.0000, -2.4900, 0.0009}, 7.1792},
        {{50.0000, 2.4900, -0.0010}, {50.0000, -2.4900, 0.0010}, 7.1792},
        {{50.0000, 2.4900, -0.0010}, {50.0000, -2.4900, 0.0011}, 7.2195},
        {{50.0000, 2.4900, -0.0010}, {50.0000, -2.4900, 0.0012}, 7.2195},
        {{50.0000, -0.0010, 2.4900}, {50.0000, 0.0009, -2.4900}, 4.8045},
        {{50.0000, -0.0010, 2.4900}, {50.0000, 0.0010, -2.4900}, 4.8045},
        {{50.0000, -0.0010, 2.4900}, {50.0000, 0.0011, -2.4900}, 4.7461},
        {{50.0000, 2.5000, 0.0000}, {50.0000, 0.0000, -2.5000}, 4.3065},
        {{50.0000, 2.5000, 0.0000}, {73.0000, 25.0000, -18.0000}, 27.1492},
        {{50.0000, 2.5000, 0.0000}, {61.0000, -5.0000, 29.0000}, 22.8977},
        {{50.0000, 2.5000, 0.0000}, {56.0000, -27.0000, -3.0000}, 31.9030},
        {{50.0000, 2.5000, 0.0000}, {58.0000, 24.0000, 15.0000}, 19.4535},
        {{50.0000, 2.5000, 0.0000}, {50.0000, 3.1736, 0.5854}, 1.0000},
        {{50.0000, 2.5000, 0.0000}, {50.0000, 3.2972, 0.0000}, 1.0000},
        {{50.0000, 2.5000, 0.0000}, {50.0000, 1.8634, 0.5757}, 1.0000},
        {{50.0000, 2.5000, 0.0000}, {50.0000, 3.2592, 0.3350}, 1.0000},
        {{60.2574, -34.0099, 36.2677}, {60.4626, -34.1751, 39.4387}, 1.2644},
        {{63.0109, -31.0961, -5.8663}, {62.8187, -29.7946, -4.0864}, 1.2630},
        {{61.2901, 3.7196, -5.3901}, {61.4292, 2.2480, -4.9620}, 1.8731},
        {{35.0831, -44.1164, 3.7933}, {35.0232, -40.0716, 1.5901}, 1.8645},
        {{22.7233, 20.0904, -46.6940}, {23.0331, 14.9730, -42.5619}, 2.0373},
        {{36.4612, 47.8580, 18.3852}, {36.2715, 50.5065, 21.2231}, 1.4146},
        {{90.8027, -2.0831, 1.4410}, {91.1528, -1.6435, 0.0447}, 1.4441},
        {{90.9257, -0.5406, -0.9208}, {88.6381, -0.8985, -0.7239}, 1.5381},
        {{6.7747, -0.2908, -2.4247}, {5.8714, -0.0985, -2.2286}, 0.6377},
        {{2.0776, 0.0795, -1.1350}, {0.9033, -0.0636, -0.5514}, 0.9082},
    }};
}

TEST_SUITE("editor/theme_colour_math") {

    TEST_CASE("colour_math::srgb_to_linear - follows IEC 61966-2-1 on both sides of the knee") {
        CHECK(srgb_to_linear(0.0) == doctest::Approx(0.0));
        CHECK(srgb_to_linear(1.0) == doctest::Approx(1.0));
        // The linear segment ends at 0.04045, where both pieces meet at 0.0031308.
        CHECK(srgb_to_linear(0.04045) == doctest::Approx(0.04045 / 12.92));
        CHECK(srgb_to_linear(0.04045) == doctest::Approx(0.0031308).epsilon(1e-4));
        CHECK(srgb_to_linear(0.5) == doctest::Approx(0.2140411).epsilon(1e-6));
        // 8-bit channels never fall between the WCAG knee (0.03928) and the IEC one: 10 and 11 sit on either side.
        CHECK(10.0 / 255.0 < 0.03928);
        CHECK(11.0 / 255.0 > 0.04045);
    }

    TEST_CASE("colour_math::relative_luminance - white is 1, black is 0, mid grey 0.2159") {
        CHECK(relative_luminance(colour("#ffffff")) == doctest::Approx(1.0));
        CHECK(relative_luminance(colour("#000000")) == doctest::Approx(0.0));
        CHECK(relative_luminance(colour("#808080")) == doctest::Approx(0.2158605).epsilon(1e-6));
        // The weights are the ones WCAG writes: pure primaries give them back.
        CHECK(relative_luminance(colour("#ff0000")) == doctest::Approx(0.2126));
        CHECK(relative_luminance(colour("#00ff00")) == doctest::Approx(0.7152));
        CHECK(relative_luminance(colour("#0000ff")) == doctest::Approx(0.0722));
    }

    TEST_CASE("colour_math::contrast_ratio - matches the WCAG examples and is symmetric") {
        CHECK(contrast_ratio(colour("#000000"), colour("#ffffff")) == doctest::Approx(21.0));
        CHECK(contrast_ratio(colour("#ffffff"), colour("#000000")) == doctest::Approx(21.0));
        CHECK(contrast_ratio(colour("#1d2026"), colour("#1d2026")) == doctest::Approx(1.0));
        // The grey pair the WCAG techniques quote either side of 4.5:1 on white.
        CHECK(contrast_ratio(colour("#767676"), colour("#ffffff")) == doctest::Approx(4.5422).epsilon(1e-4));
        CHECK(contrast_ratio(colour("#777777"), colour("#ffffff")) == doctest::Approx(4.4781).epsilon(1e-4));
        // Midnight's body text on its panel.
        CHECK(contrast_ratio(colour("#c9ced8"), colour("#1d2026")) == doctest::Approx(10.3382).epsilon(1e-4));
        // Alpha does not enter the ratio (the rules only pass opaque colours).
        CHECK(contrast_ratio(colour("#ffffff10"), colour("#000000")) == doctest::Approx(21.0));
    }

    TEST_CASE("colour_math::to_cielab - matches the D65 reference values") {
        const cielab white = to_cielab(colour("#ffffff"));
        CHECK(white.lightness == doctest::Approx(100.0).epsilon(1e-6));
        CHECK(white.a == doctest::Approx(0.0).epsilon(1e-4));
        CHECK(white.b == doctest::Approx(0.0).epsilon(1e-4));
        const cielab black = to_cielab(colour("#000000"));
        CHECK(black.lightness == doctest::Approx(0.0));
        CHECK(black.a == doctest::Approx(0.0));
        CHECK(black.b == doctest::Approx(0.0));

        struct reference {
            std::string_view hex = {};
            f64 lightness = 0.0;
            f64 a = 0.0;
            f64 b = 0.0;
        };
        constexpr std::array<reference, 5> REFERENCES = {{
            {"#ff0000", 53.2408, 80.0925, 67.2032},
            {"#00ff00", 87.7347, -86.1827, 83.1793},
            {"#0000ff", 32.2970, 79.1875, -107.8602},
            {"#808080", 53.5850, 0.0, 0.0},
            {"#4c8dff", 59.7103, 16.1584, -62.7925},
        }};
        for (const reference &expected : REFERENCES) {
            CAPTURE(expected.hex);
            const cielab lab = to_cielab(colour(expected.hex));
            CHECK(lab.lightness == doctest::Approx(expected.lightness).epsilon(1e-5));
            CHECK(std::abs(lab.a - expected.a) < 1e-3);
            CHECK(std::abs(lab.b - expected.b) < 1e-3);
        }
    }

    TEST_CASE("colour_math::ciede2000 - reproduces the 34 test pairs of Sharma, Wu and Dalal") {
        for (usize index = 0; index < SHARMA_PAIRS.size(); ++index) {
            CAPTURE(index + 1);
            const sharma_pair &pair = SHARMA_PAIRS[index];
            // The table gives four decimals; the formula must land within half a unit of the last one.
            CHECK(std::abs(ciede2000(pair.first, pair.second) - pair.difference) <= 0.00005 + 1e-9);
            CHECK(ciede2000(pair.second, pair.first) == doctest::Approx(ciede2000(pair.first, pair.second)));
        }
    }

    TEST_CASE("colour_math::ciede2000 - is zero for equal colours and handles colours without chroma") {
        const cielab grey = {53.585, 0.0, 0.0};
        CHECK(ciede2000(grey, grey) == doctest::Approx(0.0));
        const cielab accent = to_cielab(colour("#4c8dff"));
        CHECK(ciede2000(accent, accent) == doctest::Approx(0.0));
        // Two greys differ by lightness alone.
        const cielab darker = {43.585, 0.0, 0.0};
        CHECK(ciede2000(grey, darker) > 0.0);
        CHECK(ciede2000(grey, darker) == doctest::Approx(ciede2000(darker, grey)));
        // Midnight's accent and play lie far apart (the built-in passes the 20 of the rule with room).
        CHECK(ciede2000(accent, to_cielab(colour("#e8a23b"))) == doctest::Approx(55.23).epsilon(1e-3));
    }

    TEST_CASE("colour_math::pull_back_mix - the whole amount, the largest that measures enough, or the best") {
        const theme_colour black = colour("#000000");
        const theme_colour white = colour("#ffffff");
        // The measure here is the result's red channel, so each amount's result is easy to read.
        const auto red = [](const theme_colour &mixed) noexcept {
            return static_cast<f64>(mixed.r);
        };
        // Enough at the whole amount: the plain mix.
        CHECK(pull_back_mix(black, white, 0.5f, 100.0, red) == mix_theme_colours(black, white, 0.5f));
        // Too far: pulled back to the largest of amount * k / READABLE_MIX_STEPS that still measures enough (red 51
        // at 4 / 20 leaves 204, red 64 at 5 / 20 only 191).
        const auto dark = [](const theme_colour &mixed) noexcept {
            return 255.0 - static_cast<f64>(mixed.r);
        };
        const f32 step = 1.0f / static_cast<f32>(READABLE_MIX_STEPS);
        const theme_colour pulled = pull_back_mix(black, white, 1.0f, 200.0, dark);
        CHECK(pulled == mix_theme_colours(black, white, 4.0f * step));
        CHECK(dark(pulled) >= 200.0);
        CHECK(dark(mix_theme_colours(black, white, 5.0f * step)) < 200.0);
        // Never enough: the amount that measures highest, the largest of equals.
        const auto never = [](const theme_colour &mixed) noexcept {
            return -std::abs(static_cast<f64>(mixed.r) - 128.0);
        };
        CHECK(pull_back_mix(black, white, 1.0f, 1.0, never) == mix_theme_colours(black, white, 0.5f));
        // An amount out of range is clamped, and one that is not finite counts as none.
        CHECK(pull_back_mix(black, white, 2.0f, 0.0, red) == white);
        CHECK(pull_back_mix(black, white, std::nanf(""), 1.0, red) == black);
    }
}
