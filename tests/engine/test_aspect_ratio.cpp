#include "conjure/testing/doctest.h"

#include "conjure/engine/aspect_ratio.h"

#include "conjure/core/error.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <array>
#include <string_view>

// aspect_ratio.h (issue 329): the spelling in project.json and where the picture goes in a surface.

using namespace conjure;
using namespace conjure::engine;

TEST_SUITE("engine/aspect_ratio") {

    TEST_CASE("aspect_ratio - fill and any two whole numbers are read and written back as they are") {
        CHECK(aspect_ratio{}.fills());
        CHECK(aspect_ratio{}.value() == 0.0f);
        CHECK(aspect_ratio{16, 10}.value() == 1.6f);
        for (const std::string_view text : {"fill", "16:9", "9:16", "32:18", "1:1", "10000:1", "1:10000"}) {
            CAPTURE(text);
            const core::result<aspect_ratio> parsed = parse_aspect_ratio(text);
            CONJURE_REQUIRE_OK(parsed);
            CHECK(to_string(parsed.value()) == text);
            CHECK(parsed.value().fills() == (text == "fill"));
        }
    }

    TEST_CASE("aspect_ratio - anything else is refused and the message says what is expected") {
        const std::array<std::string_view, 16> refused = {
            "", "Fill", "16", "16:", ":9", "16:9:1", "0:9", "16:0", "-16:9", "+16:9", "16.0:9", " 16:9", "16: 9",
            "16x9", "10001:1", "99999999999:1",
        };
        for (const std::string_view text : refused) {
            CAPTURE(text);
            const core::result<aspect_ratio> parsed = parse_aspect_ratio(text);
            CONJURE_CHECK_ERROR(parsed, core::error_code::INVALID_ARGUMENT);
            CHECK(parsed.get_error().message().find("16:9") != std::string_view::npos);
        }
    }

    TEST_CASE("framed_picture - the largest centred picture of the ratio, in whole pixels") {
        struct row {
            math::uvec2 surface = {};
            aspect_ratio ratio = {};
            math::urect picture = {};
        };
        const std::array<row, 14> rows = {{
          // Fills, and shapes that match.
          {{1280, 720}, {}, {0, 0, 1280, 720}},
          {{1280, 720}, {16, 9}, {0, 0, 1280, 720}},
          {{2560, 1440}, {32, 18}, {0, 0, 2560, 1440}},
          // Bars beside, and above and below.
          {{1280, 720}, {4, 3}, {160, 0, 960, 720}},
          {{1280, 720}, {21, 9}, {0, 85, 1280, 549}},
          {{1280, 720}, {9, 16}, {437, 0, 405, 720}},
          {{720, 1280}, {16, 9}, {0, 437, 720, 405}},
          // A spare pixel goes to the right or below.
          {{101, 50}, {1, 1}, {25, 0, 50, 50}},
          {{50, 101}, {1, 1}, {0, 25, 50, 50}},
          // One pixel left over makes no bar; two do.
          {{1366, 768}, {16, 9}, {0, 0, 1366, 768}},
          {{101, 100}, {1, 1}, {0, 0, 101, 100}},
          {{102, 100}, {1, 1}, {1, 0, 100, 100}},
          // Never thinner than a pixel, and exact at the limits of both numbers.
          {{100, 100}, {10000, 1}, {0, 49, 100, 1}},
          {{16384, 16384}, {9999, 10000}, {1, 0, 16382, 16384}},
        }};
        for (const row &expected : rows) {
            CAPTURE(expected.surface.x);
            CAPTURE(expected.surface.y);
            CAPTURE(to_string(expected.ratio));
            CHECK(framed_picture(expected.surface, expected.ratio) == expected.picture);
        }
        CHECK(framed_picture(math::uvec2(0, 720), {16, 9}) == math::urect{});
        CHECK(framed_picture(math::uvec2(1280, 0), {}) == math::urect{});
        CHECK(framed_picture(math::uvec2(1, 1), {16, 9}) == math::urect{0, 0, 1, 1});
    }
}
