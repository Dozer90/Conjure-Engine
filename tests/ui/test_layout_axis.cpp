#include "conjure/testing/doctest.h"

#include "conjure/ui/layout_axis.h"

#include <cmath>
#include <initializer_list>
#include <limits>
#include <vector>

// layout_axis.h (docs/design/19_ui_system.md 11.1, 11.3): one axis of an anchored placement, as tables. POINT axes
// place the pivot at the anchor plus the position and take a FIXED or FIT size; STRETCH axes span their anchors less
// the insets; both clamp the size to [min, max] about the pivot, in pixels at the context's scale. Rows of items
// (11.2): FIXED, FIT and FILL items, a FILL's share on top of its minimum and up to its maximum, gaps, padding and
// overflow.

using namespace conjure;
using namespace conjure::ui;

namespace {

    constexpr axis_span LAYOUT_AXIS_PARENT = {.start = 100.0f, .size = 1000.0f};

    // One row: the rule, then the pivot, scale and content size it is arranged with, then the span expected.
    struct layout_axis_row {
        const char *what = "";
        axis_rule rule = {};
        f32 pivot = 0.0f;
        f32 scale = 1.0f;
        f32 content = 0.0f;
        axis_span expected = {};
    };

    void layout_axis_check(std::initializer_list<layout_axis_row> rows) {
        for (const layout_axis_row &row : rows) {
            CAPTURE(row.what);
            const axis_span placed = arrange_axis(row.rule, LAYOUT_AXIS_PARENT, row.pivot, row.scale, row.content);
            CHECK(placed.start == doctest::Approx(row.expected.start));
            CHECK(placed.size == doctest::Approx(row.expected.size));
        }
    }

    [[nodiscard]] constexpr axis_rule layout_axis_point(f32 anchor, f32 position, axis_size size, f32 value = 0.0f) {
        return axis_rule{
          .mode = axis_mode::POINT, .size = size, .anchor = anchor, .position = position, .sizeValue = value
        };
    }

    [[nodiscard]] constexpr axis_rule layout_axis_stretch(f32 start, f32 end, f32 insetStart, f32 insetEnd) {
        return axis_rule{
          .mode = axis_mode::STRETCH, .anchor = start, .anchorEnd = end, .insetStart = insetStart, .insetEnd = insetEnd
        };
    }

    [[nodiscard]] constexpr axis_rule layout_axis_clamped(axis_rule rule, f32 sizeMin, f32 sizeMax) {
        rule.sizeMin = sizeMin;
        rule.sizeMax = sizeMax;
        return rule;
    }

    [[nodiscard]] constexpr axis_item layout_axis_fill(f32 weight = 1.0f, f32 sizeMin = 0.0f, f32 sizeMax = 1.0e9f) {
        return axis_item{.size = axis_size::FILL, .weight = weight, .sizeMin = sizeMin, .sizeMax = sizeMax};
    }

    [[nodiscard]] constexpr axis_item layout_axis_fixed(f32 value) {
        return axis_item{.size = axis_size::FIXED, .value = value};
    }

    // A row placed from 100 over 'size': the size of each item. The items stand one after another, a gap apart.
    struct layout_axis_placed {
        std::vector<f32> sizes = {};
        f32 left = 0.0f;
    };

    [[nodiscard]] layout_axis_placed layout_axis_arrange(
      const std::vector<axis_item> &items,
      f32 size,
      const axis_row &row = {}
    ) {
        std::vector<axis_span> spans(items.size());
        layout_axis_placed placed = {};
        placed.left = arrange_axis(items, row, {.start = 100.0f, .size = size}, spans);
        f32 cursor = 100.0f + row.paddingStart;
        for (const axis_span &span : spans) {
            CHECK(span.start == doctest::Approx(cursor));
            cursor += span.size + row.gap;
            placed.sizes.push_back(span.size);
        }
        return placed;
    }

    void layout_axis_check_sizes(const layout_axis_placed &placed, const std::vector<f32> &sizes, f32 left) {
        REQUIRE(placed.sizes.size() == sizes.size());
        for (usize index = 0; index < sizes.size(); ++index) {
            CAPTURE(index);
            CHECK(placed.sizes[index] == doctest::Approx(sizes[index]));
        }
        CHECK(placed.left == doctest::Approx(left));
    }

    constexpr axis_rule LAYOUT_AXIS_FIT_START = layout_axis_point(0.0f, 0.0f, axis_size::FIT);
    constexpr axis_rule LAYOUT_AXIS_FIT_END = layout_axis_point(1.0f, 0.0f, axis_size::FIT);
    constexpr axis_rule LAYOUT_AXIS_WHOLE = layout_axis_stretch(0.0f, 1.0f, 0.0f, 0.0f);
}

TEST_SUITE("ui/layout_axis") {

    TEST_CASE("layout_axis - a POINT axis puts its pivot at the anchor plus the position") {
        layout_axis_check({
          {"fixed at the start", layout_axis_point(0.0f, 16.0f, axis_size::FIXED, 48.0f), 0.0f, 1.0f, 0.0f,
           {116.0f, 48.0f}},
          {"fixed at the end, pivot 1", layout_axis_point(1.0f, -16.0f, axis_size::FIXED, 48.0f), 1.0f, 1.0f, 0.0f,
           {1036.0f, 48.0f}},
          {"centred", layout_axis_point(0.5f, 0.0f, axis_size::FIXED, 200.0f), 0.5f, 1.0f, 0.0f, {500.0f, 200.0f}},
          {"fit takes the content", LAYOUT_AXIS_FIT_START, 0.0f, 1.0f, 73.0f, {100.0f, 73.0f}},
          {"fit grows from its pivot", LAYOUT_AXIS_FIT_END, 1.0f, 1.0f, 73.0f, {1027.0f, 73.0f}},
          {"fixed ignores the content", layout_axis_point(0.0f, 0.0f, axis_size::FIXED, 10.0f), 0.0f, 1.0f, 73.0f,
           {100.0f, 10.0f}},
          {"an anchor past 1 is clamped", layout_axis_point(2.0f, 0.0f, axis_size::FIXED, 10.0f), 0.0f, 1.0f, 0.0f,
           {1100.0f, 10.0f}},
        });
    }

    TEST_CASE("layout_axis - a STRETCH axis spans its anchors less the insets") {
        layout_axis_check({
          {"whole parent", LAYOUT_AXIS_WHOLE, 0.5f, 1.0f, 0.0f, {100.0f, 1000.0f}},
          {"inset both ends", layout_axis_stretch(0.0f, 1.0f, 24.0f, 24.0f), 0.5f, 1.0f, 0.0f, {124.0f, 952.0f}},
          {"right half", layout_axis_stretch(0.5f, 1.0f, 0.0f, 0.0f), 0.0f, 1.0f, 0.0f, {600.0f, 500.0f}},
          {"content is ignored", LAYOUT_AXIS_WHOLE, 0.0f, 1.0f, 73.0f, {100.0f, 1000.0f}},
          {"insets wider than the parent", layout_axis_stretch(0.0f, 1.0f, 600.0f, 600.0f), 0.5f, 1.0f, 0.0f,
           {700.0f, 0.0f}},
          {"meeting ends have no size", layout_axis_stretch(0.3f, 0.3f, 0.0f, 0.0f), 0.5f, 1.0f, 0.0f,
           {400.0f, 0.0f}},
          {"an end before the start is the start", layout_axis_stretch(0.3f, 0.1f, 0.0f, 0.0f), 0.5f, 1.0f, 0.0f,
           {400.0f, 0.0f}},
          {"an end past 1 is 1", layout_axis_stretch(0.5f, 3.0f, 0.0f, 0.0f), 0.0f, 1.0f, 0.0f, {600.0f, 500.0f}},
        });
    }

    TEST_CASE("layout_axis - the size is clamped to its minimum and maximum about the pivot") {
        layout_axis_check({
          {"fit below the minimum", layout_axis_clamped(LAYOUT_AXIS_FIT_START, 50.0f, 80.0f), 0.0f, 1.0f, 10.0f,
           {100.0f, 50.0f}},
          {"fit above the maximum, pivot 1", layout_axis_clamped(LAYOUT_AXIS_FIT_END, 0.0f, 80.0f), 1.0f, 1.0f, 200.0f,
           {1020.0f, 80.0f}},
          {"stretch capped, centred", layout_axis_clamped(LAYOUT_AXIS_WHOLE, 0.0f, 400.0f), 0.5f, 1.0f, 0.0f,
           {400.0f, 400.0f}},
          {"stretch capped, pivot 0", layout_axis_clamped(LAYOUT_AXIS_WHOLE, 0.0f, 400.0f), 0.0f, 1.0f, 0.0f,
           {100.0f, 400.0f}},
          {"stretch held open, pivot 1",
           layout_axis_clamped(layout_axis_stretch(0.0f, 1.0f, 600.0f, 600.0f), 100.0f, 400.0f), 1.0f, 1.0f, 0.0f,
           {600.0f, 100.0f}},
          {"a maximum below the minimum gives the minimum", layout_axis_clamped(LAYOUT_AXIS_FIT_START, 50.0f, 20.0f),
           0.0f, 1.0f, 30.0f, {100.0f, 50.0f}},
        });
    }

    TEST_CASE("layout_axis - reference lengths scale to pixels, fractions of the parent do not") {
        layout_axis_check({
          {"fixed point at 2/3", layout_axis_point(0.0f, 24.0f, axis_size::FIXED, 48.0f), 0.0f, 2.0f / 3.0f, 0.0f,
           {116.0f, 32.0f}},
          {"fit content is pixels already", LAYOUT_AXIS_FIT_START, 0.0f, 2.0f, 30.0f, {100.0f, 30.0f}},
          {"insets at 2", layout_axis_stretch(0.0f, 1.0f, 24.0f, 24.0f), 0.5f, 2.0f, 0.0f, {148.0f, 904.0f}},
          {"minimum at 2", layout_axis_clamped(LAYOUT_AXIS_FIT_START, 50.0f, 80.0f), 0.0f, 2.0f, 10.0f,
           {100.0f, 100.0f}},
        });
    }

    TEST_CASE("layout_axis - a row places fixed, fitting and filling items with its gaps and padding") {
        const axis_row row = {.gap = 6.0f, .paddingStart = 10.0f, .paddingEnd = 10.0f};
        const std::vector<axis_item> items = {
          layout_axis_fixed(6.0f), axis_item{.size = axis_size::FIT, .value = 78.0f}, layout_axis_fill(),
          layout_axis_fixed(20.0f)
        };
        CHECK(measure_axis(items, row) == doctest::Approx(142.0f));
        layout_axis_check_sizes(layout_axis_arrange(items, 340.0f, row), {6.0f, 78.0f, 198.0f, 20.0f}, 0.0f);
        // Too narrow by 42: every item has its least size.
        layout_axis_check_sizes(layout_axis_arrange(items, 100.0f, row), {6.0f, 78.0f, 0.0f, 20.0f}, -42.0f);

        CHECK(measure_axis({}, row) == doctest::Approx(20.0f));
        layout_axis_check_sizes(layout_axis_arrange({}, 50.0f, row), {}, 30.0f);
        // With nothing to fill it, the free space is left at the end.
        layout_axis_check_sizes(layout_axis_arrange({layout_axis_fixed(30.0f)}, 100.0f), {30.0f}, 70.0f);
    }

    TEST_CASE("layout_axis - filling items share by weight above their minimum, and pass on what they cannot take") {
        layout_axis_check_sizes(
          layout_axis_arrange({layout_axis_fill(1.0f), layout_axis_fill(3.0f, 10.0f)}, 110.0f), {25.0f, 85.0f}, 0.0f
        );
        // The first stops at 20 of its 100; the second then stops at 120 of its 140; the third has the rest.
        const std::vector<axis_item> capped = {
          layout_axis_fill(1.0f, 0.0f, 20.0f), layout_axis_fill(1.0f, 0.0f, 120.0f), layout_axis_fill(1.0f)
        };
        layout_axis_check_sizes(layout_axis_arrange(capped, 300.0f), {20.0f, 120.0f, 160.0f}, 0.0f);
        layout_axis_check_sizes(layout_axis_arrange(capped, 30.0f), {10.0f, 10.0f, 10.0f}, 0.0f);
        // All at their maximum: what no one takes is left over.
        const std::vector<axis_item> full = {
          layout_axis_fill(1.0f, 0.0f, 20.0f), layout_axis_fill(5.0f, 10.0f, 10.0f), layout_axis_fixed(5.0f)
        };
        layout_axis_check_sizes(layout_axis_arrange(full, 100.0f), {20.0f, 10.0f, 5.0f}, 65.0f);
    }

    TEST_CASE("layout_axis - weights and sizes past what an f32 multiplies end the sharing with sizes a row can have") {
        constexpr f32 MOST = std::numeric_limits<f32>::max();
        layout_axis_check_sizes(layout_axis_arrange({layout_axis_fill(1.0e37f, 0.0f, MOST)}, 300.0f), {300.0f}, 0.0f);
        const std::vector<axis_item> uneven = {
          layout_axis_fill(1.0e37f, 0.0f, MOST), layout_axis_fill(1.0e37f, 0.0f, 50.0f), layout_axis_fixed(100.0f)
        };
        layout_axis_check_sizes(layout_axis_arrange(uneven, 300.0f), {150.0f, 50.0f, 100.0f}, 0.0f);
        // A share that reaches the largest f32 stops there.
        const std::vector<f32> sizes = layout_axis_arrange({layout_axis_fill(1.0f, 0.0f, MOST)}, MOST).sizes;
        REQUIRE(sizes.size() == 1);
        CHECK(std::isfinite(sizes[0]));
    }

    TEST_CASE("layout_axis - a row's fixed and fitting items keep to their minimum and maximum") {
        const std::vector<axis_item> items = {
          axis_item{.size = axis_size::FIT, .value = 5.0f, .sizeMin = 40.0f},
          axis_item{.size = axis_size::FIT, .value = 90.0f, .sizeMax = 60.0f},
          axis_item{.size = axis_size::FIXED, .value = 30.0f, .sizeMin = 50.0f, .sizeMax = 20.0f}
        };
        CHECK(measure_axis(items, {}) == doctest::Approx(150.0f));
        layout_axis_check_sizes(layout_axis_arrange(items, 200.0f), {40.0f, 60.0f, 50.0f}, 50.0f);
    }
}
