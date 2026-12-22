#include "conjure/testing/doctest.h"

#include "platform/monitor_work_area.h"

#include "conjure/core/math.h"

using namespace conjure;
using namespace conjure::platform;

TEST_SUITE("platform/monitor_work_area") {

    TEST_CASE("regression - code sweep F279 a work area left of or above the primary keeps its negative position") {
        // On Windows and macOS the desktop's origin is the primary monitor's corner, so a monitor to its left or
        // above it lies at negative coordinates. The work area's position was stored unsigned and became 0: a
        // window placed by it landed on the primary monitor instead.
        const detail::monitor_work_area left = detail::work_area_of(-1920, 0, 1920, 1040);
        CHECK(left.position == math::ivec2(-1920, 0));
        CHECK(left.size == math::uvec2(1920, 1040));

        const detail::monitor_work_area above = detail::work_area_of(320, -1440, 2560, 1400);
        CHECK(above.position == math::ivec2(320, -1440));
        CHECK(above.size == math::uvec2(2560, 1400));

        const detail::monitor_work_area both = detail::work_area_of(-2560, -200, 2560, 1440);
        CHECK(both.position == math::ivec2(-2560, -200));
    }

    TEST_CASE("monitor work area - a usual area passes through and a negative size becomes 0") {
        // A task bar at the top moves the area down; one at the left moves it right.
        const detail::monitor_work_area primary = detail::work_area_of(64, 40, 1856, 1040);
        CHECK(primary.position == math::ivec2(64, 40));
        CHECK(primary.size == math::uvec2(1856, 1040));

        const detail::monitor_work_area empty = detail::work_area_of(0, 0, -1, -1);
        CHECK(empty.position == math::ivec2(0));
        CHECK(empty.size == math::uvec2(0));

        const detail::monitor_work_area unset = {};
        CHECK(unset.position == math::ivec2(0));
        CHECK(unset.size == math::uvec2(0));
    }
}
