#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/doctest.h"
#include "ui_paint_support.h"
#include "ui_test_support.h"

#include "conjure/ui/draw_data.h"
#include "conjure/ui/value.h"
#include "ui/elements/elements.h"
#include "ui/layout.h"
#include "ui/paint.h"

#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Containers, clipping and sliced images (docs/design/19_ui_system.md 11.2, 11.4, 13.1): what a stack, a grid, a wrap,
// an overlay, a scroll view, a safe area and a split make of their children's sizes, alignment and margins, what each
// takes when it is FIT itself, and what is left of a child, on the screen and under the pointer, past a clip.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

namespace {

    // A child of a container; 'x' and 'y' are the members of its axis objects, 'more' adds members to its layout.
    [[nodiscard]] std::string container_child(
      u32 id,
      std::string_view x,
      std::string_view y,
      std::string_view more = {},
      std::string_view type = "panel"
    ) {
        std::string text = "{\"id\": " + std::to_string(id) + R"(, "type": ")" + std::string(type);
        text += R"(", "colour": [1, 0, 0, 1], "layout": {"x": {)" + std::string(x) + R"(}, "y": {)" + std::string(y);
        return text + "}" + std::string(more) + "}}";
    }

    [[nodiscard]] std::string container_fixed(f32 value) {
        return R"("size": {"mode": "FIXED", "value": )" + std::to_string(value) + "}";
    }

    constexpr std::string_view CONTAINER_FILL = R"("size": {"mode": "FILL"})";
    constexpr math::vec4 CONTAINER_FITS = math::vec4(0.0f);         // a container at 0, FIT on both axes

    // Node 2, a container over 'place' (x, y, width, height), FIT on an axis whose size is 0; 'layout' adds members to
    // its layout.
    [[nodiscard]] std::string container_json(
      std::string_view type,
      std::string_view members,
      math::vec4 place,
      std::string_view children,
      std::string_view layout = {}
    ) {
        const auto axis = [](f32 position, f32 size) {
            const std::string sized = size > 0.0f ? container_fixed(size) : std::string(R"("size": {"mode": "FIT"})");
            return R"({"anchor": 0, "position": )" + std::to_string(position) + ", " + sized + "}";
        };
        std::string text = R"({"id": 2, "type": ")" + std::string(type) + R"(", )" + std::string(members);
        text += members.empty() ? "" : ", ";
        text += R"("layout": {"pivot": [0, 0], "x": )" + axis(place.x, place.z) + R"(, "y": )" + axis(place.y, place.w);
        return text + std::string(layout) + R"(}, "children": [)" + std::string(children) + "]}";
    }

    // A layout of the axis objects given; an axis without members is left out, so it keeps its default.
    [[nodiscard]] std::string container_layout_json(std::string_view x, std::string_view y) {
        std::string layout = x.empty() ? std::string() : R"("x": {)" + std::string(x) + "}";
        if (!y.empty()) {
            layout += (layout.empty() ? "" : ", ") + std::string(R"("y": {)") + std::string(y) + "}";
        }
        return R"("layout": {)" + layout + "}";
    }

    // A label whose axis objects hold 'x' and 'y'; 'more' adds members to the node.
    [[nodiscard]] std::string container_label(
      u32 id,
      std::string_view text,
      std::string_view x = {},
      std::string_view y = {},
      std::string_view more = {}
    ) {
        std::string label = "{\"id\": " + std::to_string(id) + R"(, "type": "label", "text": ")" + std::string(text);
        return label + R"(", "size": 20, )" + container_layout_json(x, y) + std::string(more) + "}";
    }

    // The test picture; 'more' adds members to the node.
    [[nodiscard]] std::string container_image(
      u32 id,
      std::string_view x = {},
      std::string_view y = {},
      std::string_view more = {}
    ) {
        std::string image = "{\"id\": " + std::to_string(id) + R"(, "type": "image", "image": "assets://ui/bar.png")";
        return image + std::string(more) + ", " + container_layout_json(x, y) + "}";
    }

    // The tree's elements from 'first' on stand where 'expected' says: start and end on x, then on y.
    void container_check(
      const detail::element_tree &tree,
      usize first,
      std::initializer_list<math::vec4> expected
    ) {
        REQUIRE(tree.elements().size() >= first + expected.size());
        for (const math::vec4 &place : expected) {
            CAPTURE(first);
            const math::rect rect = tree.elements()[first].rect;
            CHECK(rect.min.x == doctest::Approx(place.x));
            CHECK(rect.max.x == doctest::Approx(place.y));
            CHECK(rect.min.y == doctest::Approx(place.z));
            CHECK(rect.max.y == doctest::Approx(place.w));
            ++first;
        }
    }
}

TEST_SUITE("ui/containers") {

    TEST_CASE("containers - a stack places its children one after another, with gap, margins and what FILL takes") {
        paint_rig rig = {};
        const std::string capped = R"("size": {"mode": "FILL", "weight": 3, "max": 60})";
        const std::string children = container_child(3, container_fixed(50.0f), container_fixed(30.0f)) + ", " +
          container_child(4, CONTAINER_FILL, "", R"(, "margin": [5, 6, 7, 8])") + ", " +
          container_child(5, capped, R"("align": "END", )" + container_fixed(20.0f));
        const std::string stack = container_json(
          "stack",
          R"("axis": "ROW", "gap": 10)",
          {100.0f, 200.0f, 400.0f, 100.0f},
          children,
          R"(, "padding": [10, 0, 10, 0])"
        );
        const detail::element_tree &tree = rig.show(screen_json(stack));
        rig.frame();
        // 380 inside; 50, two gaps and the margins leave 298: the last stops at its 60, and the middle takes 238.
        container_check(
          tree,
          2,
          {{110.0f, 160.0f, 200.0f, 230.0f}, {175.0f, 413.0f, 206.0f, 292.0f}, {430.0f, 490.0f, 280.0f, 300.0f}}
        );
        // Lengths are reference units.
        rig.frame(960.0f, 540.0f);
        container_check(tree, 2, {{55.0f, 80.0f, 100.0f, 115.0f}, {87.5f, 206.5f, 103.0f, 146.0f}});
    }

    TEST_CASE("containers - a stack's children align across it, by its alignItems or their own align") {
        paint_rig rig = {};
        const std::string wide = container_fixed(40.0f);
        const std::string tall = container_fixed(10.0f);
        const auto aligned = [&](u32 id, std::string_view align) {
            return container_child(id, R"("align": ")" + std::string(align) + "\", " + wide, tall);
        };
        const std::string children = container_child(3, wide, tall) + ", " + aligned(4, "START") + ", " +
          aligned(5, "END") + ", " + aligned(6, "STRETCH") + ", " + container_child(7, R"("align": "STRETCH")", tall) +
          ", " + container_child(8, R"("align": "STRETCH", "size": {"max": 70})", tall) + ", " +
          container_child(9, R"("align": "CENTRE", "size": {"mode": "FILL", "max": 70})", tall);
        const std::string members = R"("axis": "COLUMN", "alignItems": "CENTRE")";
        const detail::element_tree &tree =
          rig.show(screen_json(container_json("stack", members, {0.0f, 0.0f, 100.0f, 200.0f}, children)));
        rig.frame();
        container_check(
          tree,
          2,
          {
            {30.0f, 70.0f, 0.0f, 10.0f},
            {0.0f, 40.0f, 10.0f, 20.0f},
            {60.0f, 100.0f, 20.0f, 30.0f},
            {0.0f, 40.0f, 30.0f, 40.0f},        // a FIXED size is not stretched
            {0.0f, 100.0f, 40.0f, 50.0f},
            {0.0f, 70.0f, 50.0f, 60.0f},        // stretched up to its maximum
            {15.0f, 85.0f, 60.0f, 70.0f},
          }
        );
    }

    TEST_CASE("containers - justify places a stack's children in what they leave, and is nothing when they overflow") {
        struct expectation {
            std::string_view justify = {};
            std::vector<f32> starts = {};
        };
        const std::vector<expectation> cases = {
          {"START", {0.0f, 25.0f, 60.0f}},
          {"CENTRE", {15.0f, 40.0f, 75.0f}},
          {"END", {30.0f, 55.0f, 90.0f}},
          {"SPACE_BETWEEN", {0.0f, 40.0f, 90.0f}},
        };
        const std::string children = container_child(3, container_fixed(20.0f), "") + ", " +
          container_child(4, container_fixed(30.0f), "") + ", " + container_child(5, container_fixed(10.0f), "");
        for (const expectation &expected : cases) {
            CAPTURE(expected.justify);
            const std::string members = R"("axis": "ROW", "gap": 5, "justify": ")" + std::string(expected.justify) +
              "\"";
            for (const f32 width : {100.0f, 40.0f}) {
                CAPTURE(width);
                paint_rig rig = {};
                const detail::element_tree &tree =
                  rig.show(screen_json(container_json("stack", members, {0.0f, 0.0f, width, 10.0f}, children)));
                rig.frame();
                const std::vector<f32> &starts = width < 70.0f ? cases[0].starts : expected.starts;
                for (usize child = 0; child < starts.size(); ++child) {
                    CHECK(tree.elements()[2 + child].rect.min.x == doctest::Approx(starts[child]));
                }
            }
        }
    }

    TEST_CASE("containers - a FIT stack takes its children, its gaps, their margins and its padding") {
        paint_rig rig = {};
        const std::string children =
          container_child(3, container_fixed(20.0f), container_fixed(15.0f), R"(, "margin": [1, 2, 3, 4])") + ", " +
          R"({"id": 4, "type": "label", "text": "a0", "size": 20, "layout": {"x": {"size": {"mode": "FILL"}}}})";
        const std::string stack = container_json(
          "stack",
          R"("axis": "ROW", "gap": 10)",
          {50.0f, 60.0f, 0.0f, 0.0f},
          children,
          R"(, "padding": [5, 6, 7, 8])"
        );
        detail::element_tree &tree = rig.show(screen_json(stack));
        rig.frame();
        const math::vec2 text = tree.elements()[3].content;
        REQUIRE(text.x > 0.0f);
        REQUIRE(text.y > 0.0f);
        // The filling label keeps its text's width: the row asks for what it holds.
        const f32 height = std::max(21.0f, text.y);
        container_check(
          tree,
          1,
          {
            {50.0f, 50.0f + 5.0f + 24.0f + 10.0f + text.x + 7.0f, 60.0f, 60.0f + 6.0f + height + 8.0f},
            {56.0f, 76.0f, 68.0f, 83.0f},
            {89.0f, 89.0f + text.x, 66.0f, 66.0f + height},
          }
        );
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 2);

        // A longer text grows the row; a hidden child leaves with its gap and its margins.
        REQUIRE(tree.apply(3, detail::node_property::LABEL_TEXT, value_view::of_string("a0a0")).has_value());
        REQUIRE(tree.apply(2, detail::node_property::VISIBLE, value_view::of_bool(false)).has_value());
        rig.frame();
        CHECK(tree.elements()[3].content.x > text.x);
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(tree.elements()[3].content.x + 12.0f));
        CHECK(tree.elements()[3].rect.min.x == doctest::Approx(55.0f));
    }

    TEST_CASE("containers - a FIT row or column gives every FILL child what it holds, by weight, minimum and maximum") {
        const auto filled = [](std::string_view more) {
            return R"("size": {"mode": "FILL")" + std::string(more) + "}";
        };
        // The FIT row's children on x, and what the two labels in it hold.
        struct placed_row {
            std::vector<f32> sizes = {};
            f32 row = 0.0f;
            f32 first = 0.0f;
            f32 second = 0.0f;
        };
        const auto place = [](const std::string &first, const std::string &second, std::string_view kind) {
            paint_rig rig = {};
            const std::string members = kind == "stack" ? R"("axis": "ROW", "gap": 10)" : R"("gap": 10)";
            const detail::element_tree &tree =
              rig.show(screen_json(container_json(kind, members, CONTAINER_FITS, first + ", " + second)));
            rig.frame();
            placed_row placed = {};
            for (const detail::element &each : tree.elements().subspan(2)) {
                placed.sizes.push_back(each.rect.width());
            }
            placed.row = tree.elements()[1].rect.width();
            placed.first = tree.elements()[2].content.x;
            placed.second = tree.elements()[3].content.x;
            return placed;
        };
        const std::string longText = "a0a0a0a0";
        // Both are as wide as the wider one.
        const std::string shorter = container_label(3, "a0", CONTAINER_FILL);
        const std::string longer = container_label(4, longText, CONTAINER_FILL);
        const std::string same = container_label(4, "a0", CONTAINER_FILL);
        const placed_row even = place(shorter, longer, "stack");
        REQUIRE(even.first > 0.0f);
        REQUIRE(even.second > even.first);
        CHECK(even.sizes[0] == doctest::Approx(even.second));
        CHECK(even.sizes[1] == doctest::Approx(even.second));
        CHECK(even.row == doctest::Approx(even.second * 2.0f + 10.0f));

        // By weight: the short one's third sets the share.
        const placed_row weighed =
          place(container_label(3, "a0", filled(R"(, "weight": 0.25)")), same, "stack");
        CHECK(weighed.sizes[0] == doctest::Approx(weighed.first));
        CHECK(weighed.sizes[1] == doctest::Approx(weighed.first * 4.0f));

        // A share comes on top of a minimum, and what an empty spacer cannot take stays out of the row.
        const placed_row held =
          place(container_child(3, filled(R"(, "min": 100)"), ""), same, "stack");
        CHECK(held.sizes[0] == doctest::Approx(100.0f + held.second));
        CHECK(held.sizes[1] == doctest::Approx(held.second));
        const placed_row capped =
          place(container_child(3, filled(R"(, "max": 5)"), ""), same, "stack");
        CHECK(capped.sizes[0] == doctest::Approx(5.0f));
        CHECK(capped.sizes[1] == doctest::Approx(capped.second));
        CHECK(capped.row == doctest::Approx(capped.second + 15.0f));

        // A FIT wrap is one line of what they hold.
        const placed_row line = place(shorter, longer, "wrap");
        CHECK(line.sizes[0] == doctest::Approx(line.first));
        CHECK(line.sizes[1] == doctest::Approx(line.second));

        // Down a column too.
        paint_rig rig = {};
        const std::string column = container_child(3, "", filled("")) + ", " + container_label(4, "a0", "", filled(""));
        const detail::element_tree &tree =
          rig.show(screen_json(container_json("stack", R"("axis": "COLUMN")", CONTAINER_FITS, column)));
        rig.frame();
        const f32 height = tree.elements()[3].content.y;
        REQUIRE(height > 0.0f);
        CHECK(tree.elements()[2].rect.height() == doctest::Approx(height));
        CHECK(tree.elements()[3].rect.height() == doctest::Approx(height));
        CHECK(tree.elements()[1].rect.height() == doctest::Approx(height * 2.0f));
    }

    TEST_CASE("containers - on a line of a wrap FILL children keep what they hold and share the rest") {
        paint_rig rig = {};
        const std::string children = container_label(3, "a0", CONTAINER_FILL) + ", " +
          container_label(4, "a0a0a0a0a0a0a0", CONTAINER_FILL) + ", " + container_child(5, container_fixed(290.0f), "");
        const detail::element_tree &tree =
          rig.show(screen_json(container_json("wrap", "", {0.0f, 0.0f, 300.0f, 0.0f}, children)));
        rig.frame();
        const detail::element &first = tree.elements()[2];
        const detail::element &second = tree.elements()[3];
        // An equal share would cut the second one.
        REQUIRE(second.content.x > 150.0f);
        REQUIRE(first.content.x + second.content.x < 300.0f);
        const f32 rest = 300.0f - first.content.x - second.content.x;
        CHECK(first.rect.width() == doctest::Approx(first.content.x + rest * 0.5f));
        CHECK(second.rect.width() == doctest::Approx(second.content.x + rest * 0.5f));
        CHECK(tree.elements()[4].rect.min.x == doctest::Approx(0.0f));      // on the next line
    }

    TEST_CASE("containers - a picture that follows its box leaves a FIT parent at its text or at its corners") {
        constexpr std::string_view SLICE = R"(, "slice": [12, 10, 14, 30])";
        struct expectation {
            std::string_view kind = {};
            std::string_view placement = {};
            std::string_view slice = {};
            math::vec2 corners = math::vec2(0.0f);
        };
        const std::vector<expectation> cases = {
          {"panel", "", "", {0.0f, 0.0f}},
          {"panel", "", SLICE, {26.0f, 40.0f}},
          {"overlay", CONTAINER_FILL, "", {0.0f, 0.0f}},
          {"overlay", CONTAINER_FILL, SLICE, {26.0f, 40.0f}},
        };
        for (const expectation &expected : cases) {
            CAPTURE(expected.kind);
            CAPTURE(expected.slice);
            paint_rig rig = {};
            rig.images.known = {{BAR_ID, {.width = 512, .height = 512}}};
            const std::string picture =
              container_image(3, expected.placement, expected.placement, expected.slice);
            const std::string children = picture + ", " + container_label(4, "a");
            const detail::element_tree &tree = rig.show(screen_json(
              container_json(expected.kind, "", CONTAINER_FITS, children, R"(, "padding": [8, 8, 8, 8])")
            ));
            rig.frame();
            const math::vec2 text = tree.elements()[3].content;
            REQUIRE(text.x > 0.0f);
            const math::vec2 size = glm::max(text, expected.corners);
            container_check(
              tree,
              1,
              {{0.0f, size.x + 16.0f, 0.0f, size.y + 16.0f}, {8.0f, 8.0f + size.x, 8.0f, 8.0f + size.y}}
            );
        }
    }

    TEST_CASE("containers - an image whose size is FIT, or that fills along its row, asks for its pixels") {
        paint_rig rig = {};
        rig.images.known = {{BAR_ID, {.width = 64, .height = 32}}};
        // A column of icons, which alignItems stretches across it.
        const std::string icons = container_image(3) + ", " + container_image(4);
        const detail::element_tree &column =
          rig.show(screen_json(container_json("stack", R"("axis": "COLUMN")", CONTAINER_FITS, icons)));
        rig.frame();
        container_check(
          column,
          1,
          {{0.0f, 64.0f, 0.0f, 64.0f}, {0.0f, 64.0f, 0.0f, 32.0f}, {0.0f, 64.0f, 32.0f, 64.0f}}
        );

        paint_rig along = {};
        along.images.known = rig.images.known;
        const detail::element_tree &row = along.show(
          screen_json(container_json("stack", R"("axis": "ROW")", CONTAINER_FITS, container_image(3, CONTAINER_FILL)))
        );
        along.frame();
        container_check(row, 1, {{0.0f, 64.0f, 0.0f, 32.0f}, {0.0f, 64.0f, 0.0f, 32.0f}});
    }

    TEST_CASE("containers - neighbours without a gap share one edge, so no line shows between them at any scale") {
        // 'fills': the last child ends at the container's own edge.
        const auto check_shared = [](const std::string &container, usize children, math::vec2 surface, bool fills) {
            paint_rig rig = {};
            const detail::element_tree &tree = rig.show(screen_json(container));
            rig.frame(surface.x, surface.y);
            REQUIRE(tree.elements().size() == children + 2);
            for (usize child = 2; child <= children; ++child) {
                CAPTURE(child);
                CHECK(tree.elements()[child].rect.max.x == tree.elements()[child + 1].rect.min.x);
            }
            CHECK((tree.elements().back().rect.max.x == tree.elements()[1].inner.max.x) == fills);
        };
        const auto panels = [](usize count, std::string_view x) {
            std::string children = container_child(3, x, "");
            for (usize index = 1; index < count; ++index) {
                children += ", " + container_child(static_cast<u32>(3 + index), x, "");
            }
            return children;
        };
        const auto grid = [&panels](usize columns, f32 position) {
            const std::string members = "\"columns\": " + std::to_string(columns) + ", \"spacing\": 0";
            return container_json("grid", members, {position, 0.0f, 500.0f, 50.0f}, panels(columns, ""));
        };
        // Two sums for one edge gave 362.49997 and 362.5 here, which snap to different pixels.
        check_shared(grid(4, 60.0f), 4, {1600.0f, 900.0f}, true);
        check_shared(grid(6, 40.0f), 6, {2400.0f, 1350.0f}, true);
        const std::string centred = R"("axis": "ROW", "justify": "CENTRE")";
        for (const f32 position : {0.0f, 6.0f, 90.0f}) {
            CAPTURE(position);
            const std::string row =
              container_json("stack", centred, {position, 0.0f, 220.0f, 50.0f}, panels(3, container_fixed(50.0f)));
            check_shared(row, 3, {1600.0f, 900.0f}, false);
            check_shared(row, 3, {2400.0f, 1350.0f}, false);
        }
        // Here the sum of the children and the container's edge fell on two sides of half a pixel.
        const std::string row = R"("axis": "ROW")";
        const std::string filled =
          container_json("stack", row, {10.0f, 0.0f, 280.0f, 50.0f}, panels(3, CONTAINER_FILL));
        check_shared(filled, 3, {2400.0f, 1350.0f}, true);
        const std::string fitting =
          container_json("stack", row, {5.0f, 0.0f, 0.0f, 50.0f}, panels(4, container_fixed(40.0f)));
        check_shared(fitting, 4, {1600.0f, 900.0f}, true);

        // Down the rows of a grid and the lines of a wrap that are as high as they need.
        std::string high = container_child(3, container_fixed(40.0f), container_fixed(40.0f));
        for (u32 id = 4; id <= 6; ++id) {
            high += ", " + container_child(id, container_fixed(40.0f), container_fixed(40.0f));
        }
        for (const auto &[kind, members] : {
               std::pair<std::string_view, std::string_view>("grid", R"("columns": 1, "spacing": 0)"),
               std::pair<std::string_view, std::string_view>("wrap", ""),
             }) {
            CAPTURE(kind);
            paint_rig rig = {};
            const detail::element_tree &tree =
              rig.show(screen_json(container_json(kind, members, {0.0f, 5.0f, 50.0f, 0.0f}, high)));
            rig.frame(1600.0f, 900.0f);
            CHECK(tree.elements()[2].rect.max.y == tree.elements()[3].rect.min.y);
            CHECK(tree.elements().back().rect.max.y == tree.elements()[1].inner.max.y);
        }
    }

    TEST_CASE("containers - a grid of columns shares its width, and each row is as high as its tallest child") {
        paint_rig rig = {};
        std::string children = container_child(8, "", "");
        for (u32 id = 7; id >= 3; --id) {
            const std::string height = container_fixed(static_cast<f32>(id) * 10.0f);
            children = container_child(id, "", height, R"(, "margin": [1, 1, 1, 1])") + ", " + children;
        }
        const std::string members = R"("columns": 3, "spacing": 10)";
        const detail::element_tree &tree =
          rig.show(screen_json(container_json("grid", members, {0.0f, 0.0f, 320.0f, 0.0f}, children)));
        rig.frame();
        container_check(
          tree,
          1,
          {
            {0.0f, 320.0f, 0.0f, 52.0f + 10.0f + 72.0f},
            {1.0f, 99.0f, 1.0f, 31.0f},
            {111.0f, 209.0f, 1.0f, 41.0f},
            {221.0f, 319.0f, 1.0f, 51.0f},
            {1.0f, 99.0f, 63.0f, 123.0f},
            {111.0f, 209.0f, 63.0f, 133.0f},
            {220.0f, 320.0f, 62.0f, 134.0f},    // stretched to its cell
          }
        );
    }

    TEST_CASE("containers - a grid of cells has as many columns as its width holds") {
        std::string children = container_child(7, "", "");
        for (u32 id = 6; id >= 3; --id) {
            children = container_child(id, "", "") + ", " + children;
        }
        // The grid, then its five children.
        const auto place = [&children](f32 width) {
            paint_rig rig = {};
            const std::string members = R"("cellSize": [40, 20], "spacing": 5)";
            const detail::element_tree &tree =
              rig.show(screen_json(container_json("grid", members, {0.0f, 0.0f, width, 0.0f}, children)));
            rig.frame();
            std::vector<math::rect> places = {};
            for (const detail::element &each : tree.elements().subspan(1)) {
                places.push_back(each.rect);
            }
            return places;
        };
        // Exactly three cells and their gaps.
        const std::vector<math::rect> three = place(130.0f);
        CHECK(three[0].height() == doctest::Approx(45.0f));
        CHECK(three[3].min.x == doctest::Approx(90.0f));
        CHECK(three[3].max.x == doctest::Approx(130.0f));
        CHECK(three[4].min.x == doctest::Approx(0.0f));
        CHECK(three[4].min.y == doctest::Approx(25.0f));
        CHECK(three[4].max.y == doctest::Approx(45.0f));
        CHECK(place(129.0f)[0].height() == doctest::Approx(70.0f));     // two columns, three rows
        CHECK(place(10.0f)[0].height() == doctest::Approx(120.0f));     // never fewer than one
        // A FIT grid is one row of them all.
        const std::vector<math::rect> row = place(0.0f);
        CHECK(row[0].width() == doctest::Approx(220.0f));
        CHECK(row[0].height() == doctest::Approx(20.0f));
        CHECK(row[5].min.x == doctest::Approx(180.0f));
    }

    TEST_CASE("containers - a wrap breaks its row where the width ends, and is as high as its lines") {
        const std::string children = container_child(3, container_fixed(40.0f), container_fixed(20.0f)) + ", " +
          container_child(4, container_fixed(30.0f), container_fixed(30.0f)) + ", " +
          container_child(5, container_fixed(50.0f), "") + ", " +
          container_child(6, container_fixed(20.0f), container_fixed(10.0f));
        const auto wrap = [&children](f32 width) {
            return screen_json(container_json("wrap", R"("gap": 5)", {0.0f, 0.0f, width, 0.0f}, children));
        };
        paint_rig rig = {};
        const detail::element_tree &tree = rig.show(wrap(75.0f));
        rig.frame();
        container_check(
          tree,
          1,
          {
            {0.0f, 75.0f, 0.0f, 45.0f},
            {0.0f, 40.0f, 0.0f, 20.0f},
            {45.0f, 75.0f, 0.0f, 30.0f},
            {0.0f, 50.0f, 35.0f, 45.0f},        // stretched to its line
            {55.0f, 75.0f, 35.0f, 45.0f},
          }
        );

        // A FIT wrap is one line.
        paint_rig wide = {};
        const detail::element_tree &line = wide.show(wrap(0.0f));
        wide.frame();
        container_check(line, 1, {{0.0f, 155.0f, 0.0f, 30.0f}});

        // A child wider than the wrap has a line of its own: 20, 30, 0 and 10 high.
        paint_rig narrow = {};
        const detail::element_tree &lines = narrow.show(wrap(35.0f));
        narrow.frame();
        container_check(
          lines,
          1,
          {{0.0f, 35.0f, 0.0f, 75.0f}, {0.0f, 40.0f, 0.0f, 20.0f}, {0.0f, 30.0f, 25.0f, 55.0f}}
        );
    }

    TEST_CASE("containers - an overlay lays every child in the same box") {
        const std::string children = container_child(3, "", "") + ", " +
          container_child(
            4,
            R"("align": "END", )" + container_fixed(20.0f),
            R"("align": "START", )" + container_fixed(10.0f),
            R"(, "margin": [0, 3, 4, 0])"
          ) + ", " + container_child(5, R"("align": "CENTRE", )" + container_fixed(50.0f), container_fixed(40.0f));
        paint_rig rig = {};
        const detail::element_tree &tree =
          rig.show(screen_json(container_json("overlay", "", {10.0f, 10.0f, 100.0f, 60.0f}, children)));
        rig.frame();
        container_check(
          tree,
          2,
          {{10.0f, 110.0f, 10.0f, 70.0f}, {86.0f, 106.0f, 13.0f, 23.0f}, {35.0f, 85.0f, 10.0f, 50.0f}}
        );

        paint_rig fitting = {};
        const detail::element_tree &fit =
          fitting.show(screen_json(container_json("overlay", "", {0.0f, 0.0f, 0.0f, 0.0f}, children)));
        fitting.frame();
        container_check(fit, 1, {{0.0f, 50.0f, 0.0f, 40.0f}, {0.0f, 50.0f, 0.0f, 40.0f}});
    }

    TEST_CASE("containers - a split shares its room by ratio between the minimums of its panes") {
        const std::string panes = container_child(3, "", "") + ", " + container_child(4, "", "");
        const auto split = [&panes](f32 width, std::string_view ratio) {
            const std::string members = R"("axis": "ROW", "minFirst": 60, "minSecond": 100, "divider": 8, "ratio": )" +
              std::string(ratio);
            return screen_json(container_json("split", members, {0.0f, 0.0f, width, 50.0f}, panes));
        };
        paint_rig rig = {};
        detail::element_tree &tree = rig.show(split(408.0f, "0.25"));
        rig.frame();
        container_check(tree, 2, {{0.0f, 100.0f, 0.0f, 50.0f}, {108.0f, 408.0f, 0.0f, 50.0f}});

        // The ratio is bindable, and each pane keeps its minimum.
        const auto first_at = [&](f32 ratio) {
            REQUIRE(tree.apply(1, detail::node_property::SPLIT_RATIO, value_view::of_float(ratio)).has_value());
            rig.frame();
            CHECK(tree.elements()[3].rect.min.x == doctest::Approx(tree.elements()[2].rect.max.x + 8.0f));
            CHECK(tree.elements()[3].rect.max.x == doctest::Approx(408.0f));
            return tree.elements()[2].rect.width();
        };
        CHECK(first_at(0.5f) == doctest::Approx(200.0f));
        CHECK(first_at(0.0f) == doctest::Approx(60.0f));
        CHECK(first_at(1.0f) == doctest::Approx(300.0f));

        // Without room for both minimums the first keeps its own; without room for that, it has what there is.
        paint_rig tight = {};
        const detail::element_tree &small = tight.show(split(128.0f, "0.9"));
        tight.frame();
        container_check(small, 2, {{0.0f, 60.0f, 0.0f, 50.0f}, {68.0f, 128.0f, 0.0f, 50.0f}});
        paint_rig tiny = {};
        const detail::element_tree &least = tiny.show(split(38.0f, "0.1"));
        tiny.frame();
        container_check(least, 2, {{0.0f, 30.0f, 0.0f, 50.0f}, {38.0f, 38.0f, 0.0f, 50.0f}});

        // A hidden pane leaves the other everything.
        REQUIRE(tree.apply(2, detail::node_property::VISIBLE, value_view::of_bool(false)).has_value());
        rig.frame();
        container_check(tree, 3, {{0.0f, 408.0f, 0.0f, 50.0f}});
    }

    TEST_CASE("containers - a FIT split takes the room in which its ratio gives both panes what they ask") {
        paint_rig rig = {};
        // Each pane is a panel that is stretched over it and FIT, round a child of a fixed size.
        const auto pane = [](u32 id, f32 width, f32 height) {
            return "{\"id\": " + std::to_string(id) + R"(, "type": "panel", "children": [)" +
              fixed_node(id + 10, "panel", {0.0f, 0.0f, width, height}) + "]}";
        };
        const std::string members = R"("axis": "ROW", "minFirst": 50, "minSecond": 40, "divider": 6)";
        const std::string panes = pane(3, 80.0f, 20.0f) + ", " + pane(4, 10.0f, 30.0f);
        detail::element_tree &tree = rig.show(screen_json(container_json("split", members, CONTAINER_FITS, panes)));
        const auto check_at = [&](f32 ratio, f32 first, f32 second) {
            CAPTURE(ratio);
            REQUIRE(tree.apply(1, detail::node_property::SPLIT_RATIO, value_view::of_float(ratio)).has_value());
            rig.frame();
            const f32 end = first + 6.0f + second;
            container_check(tree, 1, {{0.0f, end, 0.0f, 30.0f}, {0.0f, first, 0.0f, 30.0f}});
            container_check(tree, 4, {{first + 6.0f, end, 0.0f, 30.0f}});
        };
        // The first asks for 80, the second for its minimum of 40.
        check_at(0.5f, 80.0f, 80.0f);
        check_at(0.8f, 80.0f, 40.0f);
        check_at(0.25f, 80.0f, 240.0f);
        // At 0 and 1 a pane has its minimum, whatever it holds.
        check_at(0.0f, 50.0f, 40.0f);
        check_at(1.0f, 80.0f, 40.0f);
    }

    TEST_CASE("containers - a safe area keeps its children clear of the context's insets, where they reach it") {
        paint_rig rig = {};
        const std::string area = R"({"id": 2, "type": "safe_area", "layout": {"x": {"anchor": [0, 1]},
            "y": {"anchor": [0, 0.5]}, "padding": [10, 10, 10, 10]}, "children": [{"id": 3, "type": "panel",
            "layout": {"x": {"anchor": [0, 1]}, "y": {"anchor": [0, 1]}}}]})";
        detail::element_tree &tree = rig.show(screen_json(area));
        const detail::layout_services services = {.text = {&rig.layouts, &rig.fonts}, .images = &rig.images};
        detail::layout_frame frame = {};
        frame.surface = {.min = {100.0f, 0.0f}, .max = {1100.0f, 500.0f}};
        frame.scale = 1.0f;
        CHECK(detail::layout_tree(tree, frame, services));
        container_check(tree, 1, {{100.0f, 1100.0f, 0.0f, 250.0f}, {110.0f, 1090.0f, 10.0f, 240.0f}});

        // The area covers the upper half of the surface, so the bottom inset does not reach it.
        frame.safeArea = {.left = 50.0f, .top = 20.0f, .right = 30.0f, .bottom = 40.0f};
        CHECK(detail::layout_tree(tree, frame, services));
        container_check(tree, 1, {{100.0f, 1100.0f, 0.0f, 250.0f}, {160.0f, 1060.0f, 30.0f, 240.0f}});
        CHECK_FALSE(detail::layout_tree(tree, frame, services));
    }

    TEST_CASE("containers - a FIT safe area holds its content beside the context's insets") {
        paint_rig rig = {};
        detail::element_tree &tree =
          rig.show(screen_json(container_json("safe_area", "", CONTAINER_FITS, container_label(3, "a0"))));
        const detail::layout_services services = {.text = {&rig.layouts, &rig.fonts}, .images = &rig.images};
        detail::layout_frame frame = {};
        frame.surface = {.min = {0.0f, 0.0f}, .max = {1920.0f, 1080.0f}};
        frame.scale = 1.0f;
        CHECK(detail::layout_tree(tree, frame, services));
        const math::vec2 text = tree.elements()[2].content;
        REQUIRE(text.x > 0.0f);
        container_check(tree, 1, {{0.0f, text.x, 0.0f, text.y}, {0.0f, text.x, 0.0f, text.y}});

        // It stands in the corner, so the right and the bottom inset do not reach it, and leave their room free.
        frame.safeArea = {.left = 96.0f, .top = 54.0f, .right = 30.0f, .bottom = 10.0f};
        CHECK(detail::layout_tree(tree, frame, services));
        const math::vec2 end = text + math::vec2(126.0f, 64.0f);
        container_check(tree, 1, {{0.0f, end.x, 0.0f, end.y}, {96.0f, end.x, 54.0f, end.y}});
    }

    TEST_CASE("containers - a scroll view runs past its end, and clips what is drawn and what the pointer finds") {
        paint_rig rig = {};
        std::string children = container_child(7, "", container_fixed(30.0f), "", "button");
        for (u32 id = 6; id >= 3; --id) {
            children = container_child(id, "", container_fixed(30.0f), "", "button") + ", " + children;
        }
        const std::string members = R"("axis": "COLUMN")";
        const detail::element_tree &tree =
          rig.show(screen_json(container_json("scroll_view", members, {10.0f, 10.0f, 100.0f, 70.0f}, children)));
        rig.frame();
        container_check(tree, 2, {{10.0f, 110.0f, 10.0f, 40.0f}, {10.0f, 110.0f, 40.0f, 70.0f}});
        CHECK(tree.elements()[6].rect.max.y == doctest::Approx(160.0f));

        // Three of the five reach into the view, and its clip cuts the third.
        CHECK(rig.quads_of(draw_material::SOLID) == 3);
        const std::vector<draw_command> commands = rig.commands_of(draw_material::SOLID);
        REQUIRE(commands.size() == 1);
        CHECK(commands[0].clip == math::rect{.min = {10.0f, 10.0f}, .max = {110.0f, 80.0f}});
        const auto target_at = [&rig](math::vec2 point) {
            const detail::hit_entry *hit = rig.router.hits().topmost_at(point);
            return hit != nullptr ? hit->target : element_handle{};
        };
        CHECK(target_at({50.0f, 75.0f}) == tree.handle_of(4));
        CHECK(target_at({50.0f, 79.5f}) == tree.handle_of(4));
        CHECK_FALSE(target_at({50.0f, 80.0f}).is_valid());      // the first row of pixels past the clip
        CHECK_FALSE(target_at({50.0f, 85.0f}).is_valid());
    }

    TEST_CASE("containers - a FIT scroll view takes its content, up to its maximum") {
        const auto height_of = [](std::string_view maximum) {
            paint_rig rig = {};
            const std::string children =
              container_child(3, "", container_fixed(80.0f)) + ", " + container_child(4, "", container_fixed(50.0f));
            const std::string view = R"({"id": 2, "type": "scroll_view", "axis": "COLUMN", "layout": {
                "x": {"anchor": [0, 1]}, "y": {"anchor": 0, "size": {"mode": "FIT")" +
              std::string(maximum) + R"(}}}, "children": [)" + children + "]}";
            const detail::element_tree &tree = rig.show(screen_json(view));
            rig.frame();
            // A FIT parent sees the measure before the view's own placement gets another chance to cap it.
            CHECK(tree.elements()[1].measure.y == doctest::Approx(tree.elements()[1].rect.height()));
            return tree.elements()[1].rect.height();
        };
        CHECK(height_of("") == doctest::Approx(130.0f));
        CHECK(height_of(R"(, "max": 100)") == doctest::Approx(100.0f));
    }

    TEST_CASE("containers - clips intersect down the tree, and nothing is drawn or found past them") {
        paint_rig rig = {};
        const std::string deep =
          fixed_node(5, "button", {-50.0f, -50.0f, 500.0f, 500.0f}, R"("colour": [1, 0, 0, 1])");
        const std::string text = R"({"id": 6, "type": "label", "text": "a0a0a0a0a0a0a0a0", "size": 20, "layout": {
            "pivot": [0, 0], "x": {"anchor": 0, "position": 0}, "y": {"anchor": 0, "position": 0}}})";
        const std::string inner =
          fixed_node(4, "panel", {20.0f, 20.0f, 100.0f, 100.0f}, R"("clip": true)", deep + ", " + text);
        const std::string outer = fixed_node(2, "panel", {100.0f, 100.0f, 80.0f, 300.0f}, R"("clip": true)", inner);
        const std::string beside = fixed_node(3, "panel", {0.0f, 0.0f, 50.0f, 50.0f}, R"("colour": [0, 1, 0, 1])");
        const detail::element_tree &tree = rig.show(screen_json(outer + ", " + beside));
        rig.frame();
        const math::rect both = {.min = {120.0f, 120.0f}, .max = {180.0f, 220.0f}};
        const math::rect surface = {.min = {0.0f, 0.0f}, .max = {1920.0f, 1080.0f}};
        const std::vector<draw_command> boxes = rig.commands_of(draw_material::SOLID);
        REQUIRE(boxes.size() == 2);
        CHECK(boxes[0].clip == both);
        CHECK(boxes[1].clip == surface);
        const std::vector<draw_command> glyphs = rig.commands_of(draw_material::COVERAGE_TEXT);
        REQUIRE_FALSE(glyphs.empty());
        CHECK(glyphs[0].clip == both);
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) < 16);         // those far past the clip are not looked up

        const auto button_at = [&](math::vec2 point) {
            const detail::hit_entry *hit = rig.router.hits().topmost_at(point);
            return hit != nullptr && hit->target == tree.handle_of(3);
        };
        CHECK(button_at({175.0f, 215.0f}));
        CHECK_FALSE(button_at({185.0f, 215.0f}));
        CHECK_FALSE(button_at({175.0f, 225.0f}));
        CHECK_FALSE(button_at({115.0f, 150.0f}));
    }

    TEST_CASE("containers - a label's own clip cuts its text at its rectangle") {
        const auto clip_of = [](std::string_view more) {
            paint_rig rig = {};
            const std::string low = R"("anchor": 0, "position": 60, )" + container_fixed(16.0f);
            const std::string wide = R"("anchor": 0, "position": 150, )" + container_fixed(200.0f);
            const detail::element_tree &tree = rig.show(screen_json(container_label(2, "a0", wide, low, more)));
            rig.frame();
            const std::vector<draw_command> glyphs = rig.commands_of(draw_material::COVERAGE_TEXT);
            REQUIRE_FALSE(glyphs.empty());
            const math::rect shown = tree.elements()[1].rect;
            CHECK(shown.height() == doctest::Approx(16.0f));
            return std::pair<math::rect, math::rect>(glyphs[0].clip, detail::snap_rect(shown));
        };
        const auto [cut, rect] = clip_of(R"(, "clip": true)");
        CHECK(cut == rect);
        CHECK(clip_of("").first == math::rect{.min = {0.0f, 0.0f}, .max = {1920.0f, 1080.0f}});
    }

    TEST_CASE("containers - a subtree outside every clip draws nothing and asks the pool for nothing") {
        paint_rig rig = {};
        const std::string text = R"({"id": 4, "type": "label", "text": "a0", "size": 20, "layout": {
            "pivot": [0, 0], "x": {"anchor": 0, "position": 0}, "y": {"anchor": 0, "position": 0}}})";
        const std::string red = R"("clip": true, "colour": [1, 0, 0, 1])";
        const std::string inner = fixed_node(3, "panel", {200.0f, 0.0f, 50.0f, 50.0f}, red, text);
        const std::string outer = fixed_node(2, "panel", {0.0f, 0.0f, 100.0f, 100.0f}, R"("clip": true)", inner);
        static_cast<void>(rig.show(screen_json(outer)));
        rig.frame();
        CHECK(rig.out.commands.empty());
        CHECK(rig.pool.stats().glyphsRasterised == 0);
        CHECK(rig.router.hits().entries().size() == 2);         // the root and the outer panel
    }

    TEST_CASE("containers - a sliced image keeps its corners and stretches the rest") {
        paint_rig rig = {};
        rig.images.known = {{BAR_ID, {.width = 40, .height = 20}}};
        const std::string slice = R"("image": "assets://ui/bar.png", "slice": [10, 4, 20, 6])";
        static_cast<void>(rig.show(screen_json(fixed_node(2, "image", {100.0f, 100.0f, 200.0f, 100.0f}, slice))));
        rig.frame();
        const std::vector<draw_command> images = rig.commands_of(draw_material::IMAGE);
        REQUIRE(images.size() == 1);
        // The rectangle and the texture coordinates of one of the nine parts, row by row.
        const auto part = [&rig, start = images[0].firstIndex](u32 index) {
            const u32 first = start + index * 6;
            return std::pair<math::rect, math::rect>(rig.quad_rect(first), rig.quad_uv(first));
        };
        REQUIRE(rig.quads_of(draw_material::IMAGE) == 9);
        CHECK(part(0).first == math::rect{.min = {100.0f, 100.0f}, .max = {110.0f, 104.0f}});
        CHECK(part(0).second.max.x == doctest::Approx(0.25f));
        CHECK(part(0).second.max.y == doctest::Approx(0.2f));
        CHECK(part(4).first == math::rect{.min = {110.0f, 104.0f}, .max = {280.0f, 194.0f}});
        CHECK(part(4).second.max.x == doctest::Approx(0.5f));
        CHECK(part(4).second.max.y == doctest::Approx(0.7f));
        CHECK(part(8).first == math::rect{.min = {280.0f, 194.0f}, .max = {300.0f, 200.0f}});
        CHECK(part(8).second.min.x == doctest::Approx(0.5f));
        CHECK(part(8).second.max == math::vec2(1.0f, 1.0f));

        // The corners are the image's pixels at the scale.
        rig.frame(960.0f, 540.0f);
        CHECK(part(0).first == math::rect{.min = {50.0f, 50.0f}, .max = {55.0f, 52.0f}});
        CHECK(part(8).first == math::rect{.min = {140.0f, 97.0f}, .max = {150.0f, 100.0f}});
    }

    TEST_CASE("containers - equal insets of a sliced image are equally wide on both sides at a half-pixel scale") {
        const auto corners = [](std::string_view inset, math::vec2 surface) {
            paint_rig rig = {};
            rig.images.known = {{BAR_ID, {.width = 40, .height = 20}}};
            const std::string side(inset);
            const std::string slice = R"("image": "assets://ui/bar.png", "slice": [)" + side + ", " + side + ", " +
              side + ", " + side + "]";
            static_cast<void>(rig.show(screen_json(fixed_node(2, "image", {200.0f, 100.0f, 400.0f, 60.0f}, slice))));
            rig.frame(surface.x, surface.y);
            REQUIRE(rig.quads_of(draw_material::IMAGE) == 9);
            const u32 first = rig.commands_of(draw_material::IMAGE)[0].firstIndex;
            return std::pair<math::rect, math::rect>(rig.quad_rect(first), rig.quad_rect(first + 8 * 6));
        };
        for (const auto &[inset, surface, size] : {
               std::tuple("3", math::vec2(2880.0f, 1620.0f), 5.0f),
               std::tuple("1", math::vec2(960.0f, 540.0f), 1.0f),
             }) {
            CAPTURE(inset);
            const auto [start, end] = corners(inset, surface);
            CHECK(start.width() == size);
            CHECK(start.height() == size);
            CHECK(end.width() == size);
            CHECK(end.height() == size);
        }
    }

    TEST_CASE("containers - insets larger than the picture show the same share of it on both sides") {
        paint_rig rig = {};
        rig.images.known = {{BAR_ID, {.width = 48, .height = 48}}};
        const std::string slice = R"("image": "assets://ui/bar.png", "slice": [32, 60, 32, 20])";
        static_cast<void>(rig.show(screen_json(fixed_node(2, "image", {0.0f, 0.0f, 200.0f, 200.0f}, slice))));
        rig.frame();
        REQUIRE(rig.quads_of(draw_material::IMAGE) == 9);
        const u32 first = rig.commands_of(draw_material::IMAGE)[0].firstIndex;
        // 32 and 32 of 48 meet in the middle; 60 and 20 meet at three quarters.
        CHECK(rig.quad_uv(first).max.x == doctest::Approx(0.5f));
        CHECK(rig.quad_uv(first).max.y == doctest::Approx(0.75f));
        CHECK(rig.quad_uv(first + 8 * 6).min.x == doctest::Approx(0.5f));
        CHECK(rig.quad_uv(first + 8 * 6).min.y == doctest::Approx(0.75f));
        CHECK(rig.quad_rect(first).width() == 32.0f);
        CHECK(rig.quad_rect(first + 8 * 6).width() == 32.0f);
    }

    TEST_CASE("containers - only a size waits for an image: a sliced one is whole until its load measures it") {
        paint_rig rig = {};
        const std::string slice = R"("image": "assets://ui/bar.png", "slice": [10, 0, 20, 0])";
        detail::element_tree &tree =
          rig.show(screen_json(fixed_node(2, "image", {0.0f, 0.0f, 15.0f, 10.0f}, slice)));
        rig.frame();
        CHECK(rig.quads_of(draw_material::IMAGE) == 1);
        // An image that never loads keeps no steady screen laying out.
        const u32 steady = rig.layoutsRun;
        rig.frame();
        rig.frame();
        CHECK(rig.layoutsRun == steady);
        // One behind a FIT panel's text does not either; one whose size is its pixels does.
        const auto waits = [](const std::string &image) {
            paint_rig other = {};
            const std::string children = image + ", " + container_label(4, "a0");
            other.show(screen_json(container_json("panel", "", CONTAINER_FITS, children)));
            other.frame();
            const u32 before = other.layoutsRun;
            other.frame();
            return other.layoutsRun > before;
        };
        CHECK_FALSE(waits(container_image(3, "", "", R"(, "slice": [1, 1, 1, 1])")));
        CHECK(waits(container_image(3, R"("anchor": 0)", R"("anchor": 0)")));

        // The runtime invalidates the measures when a texture has loaded.
        rig.images.known = {{BAR_ID, {.width = 40, .height = 20}}};
        tree.invalidate_content();
        rig.frame();
        // 5 and 10 of the 15: nothing is left for the middle, and there is no top or bottom inset.
        REQUIRE(rig.quads_of(draw_material::IMAGE) == 2);
        const u32 first = rig.commands_of(draw_material::IMAGE)[0].firstIndex;
        CHECK(rig.quad_rect(first).width() == 5.0f);
        CHECK(rig.quad_rect(first + 6).width() == 10.0f);
        const u32 layouts = rig.layoutsRun;
        rig.frame();
        CHECK(rig.layoutsRun == layouts);
    }

    TEST_CASE("containers - laying a container out again allocates nothing") {
        paint_rig rig = {};
        const std::string children = container_child(3, CONTAINER_FILL, "") + ", " +
          container_child(4, container_fixed(30.0f), "") + ", " + container_child(5, CONTAINER_FILL, "");
        const std::string members = R"("axis": "ROW")";
        detail::element_tree &tree =
          rig.show(screen_json(container_json("stack", members, {0.0f, 0.0f, 300.0f, 50.0f}, children)));
        const auto show = [&](bool shown) {
            CHECK(tree.apply(3, detail::node_property::VISIBLE, value_view::of_bool(shown)).has_value());
            rig.frame();
        };
        show(false);
        show(true);
        CHECK(tree.elements()[2].rect.width() == doctest::Approx(135.0f));
        const u32 layouts = rig.layoutsRun;
        CONJURE_CHECK_NO_ALLOCATIONS(show(false));
        CHECK(rig.layoutsRun == layouts + 1);
        CHECK(tree.elements()[2].rect.width() == doctest::Approx(150.0f));
    }
}
