#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/doctest.h"
#include "ui_paint_support.h"
#include "ui_test_support.h"

#include "conjure/ui/draw_data.h"
#include "ui/affine_2d.h"
#include "ui/elements/elements.h"
#include "ui/input_router.h"
#include "ui/paint.h"

#include "conjure/core/math.h"

#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// Render transforms (docs/design/19_ui_system.md 11.1, 11.4, 13.1, 14.2, D53): the arithmetic of a node's scale, skew,
// rotation and translation about its pivot, and what paint and the hit list make of it. A node takes its subtree along,
// layout does not notice, a translation or a whole scale stands on whole pixels, text keeps the glyphs of its layout
// size, a clip is the upright bounds, and a flat element is not there.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

namespace {

    using detail::affine_2d;
    using quad_corners = std::array<math::vec2, 4>;

    constexpr std::string_view TRANSFORM_RED = R"("colour": [1, 0, 0, 1])";
    constexpr std::string_view TRANSFORM_BAR = R"("image": "assets://ui/bar.png")";

    // A node laid out at the rectangle 'place' (left, top, width, height), whose pivot is the fraction 'pivot' of it.
    [[nodiscard]] std::string transform_node(
      u32 id,
      std::string_view type,
      math::vec4 place,
      math::vec2 pivot,
      std::string_view transform,
      std::string_view extra = {},
      std::string_view children = {}
    ) {
        const auto axis = [](f32 position, f32 size) {
            return R"({"anchor": 0, "position": )" + std::to_string(position) +
              R"(, "size": {"mode": "FIXED", "value": )" + std::to_string(size) + "}}";
        };
        std::string text = "{\"id\": " + std::to_string(id) + R"(, "type": ")" + std::string(type);
        text += R"(", "layout": {"pivot": [)" + std::to_string(pivot.x) + ", " + std::to_string(pivot.y);
        text += R"(], "x": )" + axis(place.x + pivot.x * place.z, place.z);
        text += R"(, "y": )" + axis(place.y + pivot.y * place.w, place.w) + "}";
        text += R"(, "renderTransform": {)" + std::string(transform) + "}";
        if (!extra.empty()) {
            text += ", " + std::string(extra);
        }
        if (!children.empty()) {
            text += R"(, "children": [)" + std::string(children) + "]";
        }
        return text + "}";
    }

    // A label as wide as its text, with its top left corner at 'position' and its pivot there.
    [[nodiscard]] std::string transform_label(
      u32 id,
      std::string_view text,
      math::vec2 position,
      std::string_view extra = {}
    ) {
        return "{\"id\": " + std::to_string(id) + R"(, "type": "label", "text": ")" + std::string(text) +
          R"(", "size": 20, "layout": {"pivot": [0, 0], "x": {"anchor": 0, "position": )" +
          std::to_string(position.x) + R"(}, "y": {"anchor": 0, "position": )" + std::to_string(position.y) + "}}" +
          std::string(extra) + "}";
    }

    // Where the 'quad'-th quad's corners are: top left, top right, bottom right and bottom left as laid out.
    [[nodiscard]] quad_corners transform_corners(const paint_rig &rig, usize quad) {
        REQUIRE(rig.out.vertices.size() >= quad * 4 + 4);
        quad_corners corners = {};
        for (usize corner = 0; corner < corners.size(); ++corner) {
            corners[corner] = rig.out.vertices[quad * 4 + corner].position;
        }
        return corners;
    }

    void transform_check(const quad_corners &corners, const quad_corners &expected) {
        for (usize corner = 0; corner < corners.size(); ++corner) {
            CAPTURE(corner);
            CHECK(corners[corner].x == doctest::Approx(expected[corner].x).epsilon(0.0001));
            CHECK(corners[corner].y == doctest::Approx(expected[corner].y).epsilon(0.0001));
        }
    }

    // The upright quad from (left, top) to (right, bottom).
    [[nodiscard]] quad_corners transform_upright(f32 left, f32 top, f32 right, f32 bottom) {
        return {{{left, top}, {right, top}, {right, bottom}, {left, bottom}}};
    }

    // The node index of the topmost element at a point, 0 for the root.
    [[nodiscard]] u64 transform_node_at(const paint_rig &rig, math::vec2 point) {
        const detail::hit_entry *hit = rig.router.hits().topmost_at(point);
        REQUIRE(hit != nullptr);
        for (u16 node = 0; node < rig.trees[0].elements().size(); ++node) {
            if (hit->element == rig.trees[0].handle_of(node)) {
                return node;
            }
        }
        return detail::PROGRAM_NONE;
    }
}

TEST_SUITE("ui/render_transform") {

    TEST_CASE("affine_2d - scale, then skew, then a clockwise turn, then a move, all about the pivot") {
        const math::rect rect = {.min = {10.0f, 20.0f}, .max = {110.0f, 70.0f}};
        struct row {
            const char *what = "";
            detail::render_transform transform = {};
            std::array<f32, 2> pivot = {};
            math::vec2 from = math::vec2(0.0f);
            math::vec2 to = math::vec2(0.0f);
        };
        const std::array<row, 11> rows = {{
          {"scale about the centre", {.scale = {2.0f, 3.0f}}, {0.5f, 0.5f}, {110.0f, 70.0f}, {160.0f, 120.0f}},
          {"a quarter turn is clockwise", {.rotate = 90.0f}, {}, {110.0f, 20.0f}, {10.0f, 120.0f}},
          {"and takes the left edge up", {.rotate = 90.0f}, {}, {10.0f, 70.0f}, {-40.0f, 20.0f}},
          {"past a whole turn, the other way", {.rotate = -450.0f}, {}, {110.0f, 20.0f}, {10.0f, -80.0f}},
          {"skew x leans the upright edges", {.skew = {45.0f, 0.0f}}, {}, {10.0f, 70.0f}, {60.0f, 70.0f}},
          {"skew y leans the level edges", {.skew = {0.0f, 45.0f}}, {}, {110.0f, 20.0f}, {110.0f, 120.0f}},
          {"a move is in reference units", {.translate = {6.0f, -4.0f}}, {}, {10.0f, 20.0f}, {19.0f, 14.0f}},
          {"skew after scale",
           {.scale = {1.0f, 2.0f}, .skew = {45.0f, 0.0f}},
           {},
           {10.0f, 70.0f},
           {110.0f, 120.0f}},
          {"the turn after skew",
           {.skew = {45.0f, 0.0f}, .rotate = 90.0f},
           {},
           {10.0f, 70.0f},
           {-40.0f, 70.0f}},
          {"the turn after scale",
           {.scale = {2.0f, 1.0f}, .rotate = 90.0f},
           {},
           {110.0f, 20.0f},
           {10.0f, 220.0f}},
          {"the move last",
           {.translate = {4.0f, 0.0f}, .scale = {2.0f, 1.0f}, .rotate = 90.0f},
           {},
           {110.0f, 20.0f},
           {16.0f, 220.0f}},
        }};
        for (const row &each : rows) {
            CAPTURE(each.what);
            const affine_2d map = detail::element_transform(each.transform, each.pivot, rect, 1.5f);
            const math::vec2 to = map.apply(each.from);
            CHECK(to.x == doctest::Approx(each.to.x));
            CHECK(to.y == doctest::Approx(each.to.y));
            const math::vec2 centre = rect.min + math::vec2(each.pivot[0], each.pivot[1]) * rect.size();
            const math::vec2 moved = map.apply(centre) - centre;
            CHECK(moved.x == doctest::Approx(each.transform.translate[0] * 1.5f).epsilon(0.0001));
            CHECK(moved.y == doctest::Approx(each.transform.translate[1] * 1.5f).epsilon(0.0001));
        }
        // Quarter turns are exact, so an upright rectangle stays one.
        const affine_2d quarter = detail::element_transform({.rotate = 90.0f}, {}, rect, 1.0f);
        CHECK(quarter.keeps_rectangles());
        CHECK(quarter.apply({110.0f, 20.0f}) == math::vec2(10.0f, 120.0f));
        CHECK(detail::element_transform({.rotate = 720.0f}, {}, rect, 1.0f) == affine_2d{});
        // A move is the move itself, wherever the element stands: half a pixel rounds the same for all of them.
        for (const f32 width : {120.0f, 157.04f, 157.05f, 157.11f}) {
            CAPTURE(width);
            const math::rect label = {.min = {45.0f, 10.0f}, .max = {45.0f + width, 30.0f}};
            const affine_2d half = detail::element_transform({.translate = {5.0f, 0.0f}}, {0.5f, 0.5f}, label, 1.5f);
            CHECK(half.origin == math::vec2(7.5f, 0.0f));
        }
    }

    TEST_CASE("affine_2d - a turn and its opposite are a plain move again, and a scale close to whole is not") {
        const math::rect outer = {.min = {100.0f, 100.0f}, .max = {200.0f, 200.0f}};
        const math::rect inner = {.min = {120.3f, 130.6f}, .max = {171.9f, 151.2f}};
        for (i32 angle = 1; angle < 180; ++angle) {
            CAPTURE(angle);
            const f32 turn = static_cast<f32>(angle);
            const affine_2d both = detail::element_transform({.rotate = turn}, {0.5f, 0.5f}, outer, 1.0f)
              .after(detail::element_transform({.rotate = -turn}, {0.5f, 0.5f}, inner, 1.0f));
            const affine_2d settled = both.with_whole_steps();
            CHECK(settled.keeps_pixels());
            CHECK(settled.stepX == math::vec2(1.0f, 0.0f));
            CHECK(settled.stepY == math::vec2(0.0f, 1.0f));
            CHECK(settled.origin == both.origin);
        }
        const affine_2d close = {.stepX = {1.001f, 0.0f}};
        CHECK(close.with_whole_steps() == close);
        const affine_2d half = {.stepX = {1.0f, 0.0f}, .stepY = {0.5f, 0.99999994f}};
        CHECK(half.with_whole_steps() == half);     // all of them or none
    }

    TEST_CASE("affine_2d - the way back returns every point, and a flat or endless map has none") {
        const math::rect rect = {.min = {1200.0f, 700.0f}, .max = {1500.0f, 900.0f}};
        const affine_2d outer = detail::element_transform(
          {.translate = {40.0f, -8.0f}, .scale = {-1.5f, 0.75f}, .skew = {30.0f, -10.0f}, .rotate = 33.0f},
          {0.5f, 0.5f},
          rect,
          1.0f
        );
        const affine_2d inner = detail::element_transform({.scale = {3.0f, 0.25f}}, {0.0f, 1.0f}, rect, 1.0f);
        const affine_2d both = outer.after(inner);
        const math::vec2 point = {1234.5f, 777.25f};
        const math::vec2 one = both.apply(point);
        const math::vec2 other = outer.apply(inner.apply(point));
        CHECK(one.x == doctest::Approx(other.x));
        CHECK(one.y == doctest::Approx(other.y));

        const std::optional<affine_2d> back = both.inverse();
        REQUIRE(back.has_value());
        const math::vec2 returned = back->apply(one);
        CHECK(returned.x == doctest::Approx(point.x));
        CHECK(returned.y == doctest::Approx(point.y));
        CHECK(affine_2d{}.inverse() == affine_2d{});

        CHECK_FALSE(detail::element_transform({.scale = {0.0f, 1.0f}}, {}, rect, 1.0f).inverse().has_value());
        CHECK_FALSE(detail::element_transform({.scale = {1.0f, 0.0f}}, {}, rect, 1.0f).inverse().has_value());
        const f32 most = math::F32_MAX;
        CHECK_FALSE(detail::element_transform({.scale = {most, most}}, {}, rect, 1.0f).inverse().has_value());
        CHECK_FALSE(detail::element_transform({.translate = {most, 0.0f}}, {}, rect, 4.0f).inverse().has_value());
        const f32 least = std::numeric_limits<f32>::denorm_min();
        CHECK_FALSE(affine_2d{.stepX = {least, 0.0f}}.inverse().has_value());
    }

    TEST_CASE("affine_2d - what keeps whole pixels, and what keeps rectangles upright") {
        struct row {
            detail::render_transform transform = {};
            bool pixels = false;
            bool rectangles = false;
        };
        const std::array<row, 8> rows = {{
          {{.translate = {0.5f, 0.0f}}, true, true},
          {{.scale = {2.0f, -1.0f}}, true, true},
          {{.rotate = 180.0f}, true, true},
          {{.scale = {1.5f, 1.0f}}, false, true},
          {{.rotate = -90.0f}, false, true},
          {{.rotate = 1.0f}, false, false},
          {{.skew = {5.0f, 0.0f}}, false, false},
          {{.skew = {0.0f, 5.0f}}, false, false},
        }};
        for (usize index = 0; index < rows.size(); ++index) {
            CAPTURE(index);
            const math::rect rect = {.min = {10.0f, 10.0f}, .max = {30.0f, 20.0f}};
            const affine_2d map = detail::element_transform(rows[index].transform, {0.5f, 0.5f}, rect, 1.0f);
            CHECK(map.keeps_pixels() == rows[index].pixels);
            CHECK(map.keeps_rectangles() == rows[index].rectangles);
        }
        // A rectangle without an area has none under any map, so nothing shows through an empty clip.
        const affine_2d turned = detail::element_transform({.rotate = 45.0f}, {}, {}, 1.0f);
        CHECK(turned.bounds({.min = {5.0f, 5.0f}, .max = {5.0f, 90.0f}}).is_empty());
    }

    TEST_CASE("render transform - a turned panel takes what it holds along, and no element is laid out elsewhere") {
        const auto show = [](paint_rig &rig, std::string_view transform) {
            const std::string child = fixed_node(3, "panel", {10.0f, 10.0f, 20.0f, 20.0f}, TRANSFORM_RED);
            const std::string panel = transform_node(
              2, "panel", {100.0f, 100.0f, 200.0f, 100.0f}, {0.5f, 0.5f}, transform, TRANSFORM_RED, child
            );
            const std::string beside = fixed_node(4, "panel", {400.0f, 100.0f, 50.0f, 50.0f}, TRANSFORM_RED);
            static_cast<void>(rig.show(screen_json(panel + ", " + beside)));
            rig.frame();
        };
        paint_rig rest = {};
        show(rest, "");
        paint_rig turned = {};
        show(turned, R"("rotate": 90)");

        transform_check(transform_corners(rest, 0), transform_upright(100.0f, 100.0f, 300.0f, 200.0f));
        const quad_corners panel = {{{250.0f, 50.0f}, {250.0f, 250.0f}, {150.0f, 250.0f}, {150.0f, 50.0f}}};
        transform_check(transform_corners(turned, 0), panel);
        const quad_corners child = {{{240.0f, 60.0f}, {240.0f, 80.0f}, {220.0f, 80.0f}, {220.0f, 60.0f}}};
        transform_check(transform_corners(turned, 1), child);
        transform_check(transform_corners(turned, 2), transform_corners(rest, 2));
        for (usize index = 0; index < rest.trees[0].elements().size(); ++index) {
            CAPTURE(index);
            CHECK(turned.trees[0].elements()[index].rect == rest.trees[0].elements()[index].rect);
        }
        // The corners are on the surface already, so quads turned in different ways are one draw.
        REQUIRE(turned.out.commands.size() == 1);
        CHECK(turned.out.commands[0].indexCount == 18);
    }

    TEST_CASE("render transform - a move or a whole scale stands on whole pixels, any other is drawn where it falls") {
        const auto corners = [](std::string_view transform, math::vec4 place, math::vec2 pivot, math::vec2 surface) {
            paint_rig rig = {};
            const std::string panel = transform_node(2, "panel", place, pivot, transform, TRANSFORM_RED);
            static_cast<void>(rig.show(screen_json(panel)));
            rig.frame(surface.x, surface.y);
            return transform_corners(rig, 0);
        };
        const math::vec2 full = {1920.0f, 1080.0f};
        // At two thirds the move is 6.67 and -2.67 pixels.
        const quad_corners moved =
          corners(R"("translate": [10, -4])", {90.0f, 90.0f, 30.0f, 30.0f}, {0.0f, 0.0f}, {1280.0f, 720.0f});
        CHECK(moved == transform_upright(67.0f, 57.0f, 87.0f, 77.0f));
        const math::vec4 between = {10.4f, 20.0f, 51.0f, 50.0f};
        const math::vec2 centre = {0.5f, 0.5f};
        CHECK(corners(R"("scale": [2, 2])", between, centre, full) == transform_upright(-16.0f, -5.0f, 86.0f, 95.0f));
        const math::vec2 corner = {0.0f, 0.0f};
        transform_check(
          corners(R"("scale": [1.5, 1])", between, corner, full), transform_upright(10.4f, 20.0f, 86.9f, 70.0f)
        );
    }

    TEST_CASE("render transform - moves add up before they are rounded") {
        paint_rig rig = {};
        const std::string half = R"("translate": [0.5, 0])";
        const std::string child =
          transform_node(3, "panel", {10.0f, 10.0f, 20.0f, 20.0f}, {0.5f, 0.5f}, half, TRANSFORM_RED);
        const std::string parent = transform_node(
          2, "panel", {10.0f, 10.0f, 100.0f, 100.0f}, {0.5f, 0.5f}, R"("translate": [10.5, 0])", TRANSFORM_RED, child
        );
        static_cast<void>(rig.show(screen_json(parent)));
        rig.frame();
        CHECK(transform_corners(rig, 0) == transform_upright(21.0f, 10.0f, 121.0f, 110.0f));
        CHECK(transform_corners(rig, 1) == transform_upright(31.0f, 20.0f, 51.0f, 40.0f));
    }

    TEST_CASE("render transform - a mirrored or quarter-turned element is found on the pixels it covers") {
        paint_rig rig = {};
        const math::vec2 centre = {0.5f, 0.5f};
        const std::string mirrored =
          transform_node(2, "image", {100.0f, 0.0f, 64.0f, 32.0f}, centre, R"("scale": [-1, 1])", TRANSFORM_BAR);
        const std::string turned =
          transform_node(3, "panel", {100.0f, 100.0f, 200.0f, 100.0f}, centre, R"("rotate": 90)");
        static_cast<void>(rig.show(screen_json(mirrored + ", " + turned)));
        rig.frame();
        // The picture's left edge is drawn on the right.
        CHECK(rig.out.vertices[0].position == math::vec2(164.0f, 0.0f));
        CHECK(rig.out.vertices[0].uv == math::vec2(0.0f, 0.0f));
        CHECK(rig.out.vertices[1].position == math::vec2(100.0f, 0.0f));
        CHECK(rig.out.vertices[1].uv == math::vec2(1.0f, 0.0f));

        CHECK(transform_node_at(rig, {100.0f, 0.0f}) == 1);
        CHECK(transform_node_at(rig, {163.0f, 31.0f}) == 1);
        CHECK(transform_node_at(rig, {164.0f, 0.0f}) == 0);
        CHECK(transform_node_at(rig, {150.0f, 50.0f}) == 2);
        CHECK(transform_node_at(rig, {249.0f, 249.0f}) == 2);
        CHECK(transform_node_at(rig, {250.0f, 100.0f}) == 0);
        CHECK(transform_node_at(rig, {200.0f, 250.0f}) == 0);
        CHECK(transform_node_at(rig, {290.0f, 150.0f}) == 0);       // where it was laid out
    }

    TEST_CASE("render transform - a mirrored or half-turned element covers the very pixels it covers at rest") {
        const auto covered = [](math::vec4 place, std::string_view transform, math::vec2 surface) {
            paint_rig rig = {};
            static_cast<void>(rig.show(
              screen_json(transform_node(2, "image", place, {0.5f, 0.5f}, transform, TRANSFORM_BAR))
            ));
            rig.frame(surface.x, surface.y);
            const quad_corners corners = transform_corners(rig, 0);
            math::rect bounds = {.min = corners[0], .max = corners[0]};
            for (const math::vec2 &corner : corners) {
                bounds.expand(corner);
            }
            CHECK(rig.router.hits().entries().back().rect == bounds);
            return bounds;
        };
        // Edges on whole pixels, and at a third and two thirds of one: 333.33 and 533.33 at 1280 x 720.
        for (const math::vec2 &surface : {math::vec2(1920.0f, 1080.0f), math::vec2(1280.0f, 720.0f),
                                          math::vec2(2560.0f, 1440.0f)}) {
            for (const f32 place : {100.0f, 400.0f, 500.0f, 501.0f}) {
                CAPTURE(surface.x);
                CAPTURE(place);
                const math::vec4 half = {place, place * 0.5f, 300.0f, 65.0f};
                const math::rect rest = covered(half, "", surface);
                CHECK(covered(half, R"("scale": [-1, 1])", surface) == rest);
                CHECK(covered(half, R"("scale": [1, -1])", surface) == rest);
                CHECK(covered(half, R"("rotate": 180)", surface) == rest);
            }
        }
        const math::vec4 right = {500.0f, 0.0f, 300.0f, 30.0f};
        const math::rect drawn = covered(right, R"("scale": [-1, 1])", {1280.0f, 720.0f});
        CHECK(drawn == math::rect{.min = {333.0f, 0.0f}, .max = {533.0f, 20.0f}});
    }

    TEST_CASE("render transform - what is kept upright in a turned parent stands on whole pixels") {
        for (const char *angle : {"10", "30", "45", "135"}) {
            CAPTURE(angle);
            paint_rig rig = {};
            const std::string upright = R"(, "renderTransform": {"rotate": -)" + std::string(angle) + "}";
            const std::string dial = transform_node(
              2, "panel", {300.0f, 300.0f, 200.0f, 200.0f}, {0.5f, 0.5f}, R"("rotate": )" + std::string(angle), {},
              transform_label(3, "a0x", {40.3f, 77.8f}, upright)
            );
            static_cast<void>(rig.show(screen_json(dial)));
            rig.frame();
            REQUIRE(rig.quads_of(draw_material::COVERAGE_TEXT) == 3);
            for (const draw_vertex &vertex : rig.out.vertices) {
                CHECK(vertex.position.x == std::round(vertex.position.x));
                CHECK(vertex.position.y == std::round(vertex.position.y));
            }
        }
    }

    TEST_CASE("render transform - an upright clip is the pixels its element fills, not one more") {
        const auto clip_of = [](math::vec4 place, std::string_view transform) {
            paint_rig rig = {};
            const std::string child = fixed_node(3, "panel", {-400.0f, -400.0f, 1200.0f, 1200.0f}, TRANSFORM_RED);
            static_cast<void>(rig.show(screen_json(
              transform_node(2, "panel", place, {0.5f, 0.5f}, transform, R"("clip": true)", child)
            )));
            rig.frame();
            REQUIRE(rig.out.commands.size() == 1);
            return rig.out.commands[0].clip;
        };
        // From 97 to 223 across, which f32 puts a hair below 97; and at 90.6 the first pixel filled is 91.
        const math::rect scaled = clip_of({100.0f, 200.0f, 120.0f, 100.0f}, R"("scale": [1.05, 1])");
        CHECK(scaled == math::rect{.min = {97.0f, 200.0f}, .max = {223.0f, 300.0f}});
        const math::rect fraction = clip_of({100.0f, 200.0f, 94.0f, 100.0f}, R"("scale": [1.2, 1])");
        CHECK(fraction == math::rect{.min = {91.0f, 200.0f}, .max = {203.0f, 300.0f}});
        // Half a pixel, as a quarter turn of an odd width often has: 125.5 to 175.5 fills the pixels 125 to 174.
        const math::rect turned = clip_of({100.0f, 100.0f, 101.0f, 50.0f}, R"("rotate": 90)");
        CHECK(turned == math::rect{.min = {125.0f, 74.0f}, .max = {175.0f, 175.0f}});
    }

    TEST_CASE("render transform - text keeps the glyphs of its layout size and moves in one piece") {
        const math::vec2 position = {100.4f, 200.6f};
        paint_rig rest = {};
        static_cast<void>(rest.show(screen_json(transform_label(2, "a0 Zx", position))));
        rest.frame();
        paint_rig turned = {};
        const std::string transform = R"(, "renderTransform": {"rotate": 30, "scale": [1.7, 1.7]})";
        static_cast<void>(turned.show(screen_json(transform_label(2, "a0 Zx", position, transform))));
        turned.frame();

        CHECK(turned.pool.stats().glyphsRasterised == rest.pool.stats().glyphsRasterised);
        REQUIRE(rest.out.vertices.size() > 3 * 4);          // three glyphs, and what stands for the missing 'Z'
        REQUIRE(turned.out.vertices.size() == rest.out.vertices.size());
        const math::rect rect = turned.trees[0].elements()[1].rect;
        const affine_2d map =
          detail::element_transform({.scale = {1.7f, 1.7f}, .rotate = 30.0f}, {0.0f, 0.0f}, rect, 1.0f);
        // At rest the text snapped to (100, 201); turned, it stands where it was laid out.
        const math::vec2 laid = rect.min - math::vec2(100.0f, 201.0f);
        for (usize index = 0; index < rest.out.vertices.size(); ++index) {
            CAPTURE(index);
            CHECK(turned.out.vertices[index].uv == rest.out.vertices[index].uv);
            const math::vec2 expected = map.apply(rest.out.vertices[index].position + laid);
            CHECK(turned.out.vertices[index].position.x == doctest::Approx(expected.x).epsilon(0.0001));
            CHECK(turned.out.vertices[index].position.y == doctest::Approx(expected.y).epsilon(0.0001));
        }
    }

    TEST_CASE("render transform - baked text has the edge and the sampling of the size it is drawn at") {
        const math::rect box = {.min = {0.0f, 0.0f}, .max = {10.0f, 10.0f}};
        const text_effect effect = {.softness = 1.0f, .edgeGain = 0.25f};
        const auto drawn = [&](const affine_2d &transform) {
            draw_data out = {};
            detail::draw_writer writer(out, box);
            writer.set_transform(transform);
            writer.quad(box, {}, 0xFFFFFFFFu, draw_material::SDF_TEXT, {}, {}, &effect);
            writer.quad(box, {}, 0xFFFFFFFFu, draw_material::COVERAGE_TEXT, {}, {.nearest = true});
            REQUIRE(out.effects.size() == 1);
            REQUIRE(out.commands.size() == 2);
            CHECK(out.effects[0].softness == 1.0f);
            return std::pair(out.effects[0].edgeGain, out.commands[1].glyphs.nearest);
        };
        CHECK(drawn({}) == std::pair(0.25f, true));
        CHECK(drawn({.stepX = {2.0f, 0.0f}, .stepY = {0.0f, 2.0f}}) == std::pair(0.5f, true));
        CHECK(drawn({.stepX = {0.5f, 0.0f}, .stepY = {0.0f, 0.5f}}) == std::pair(0.125f, false));
        const std::pair<f32, bool> turned = drawn({.stepX = {0.6f, 0.8f}, .stepY = {-0.8f, 0.6f}});
        CHECK(turned.first == doctest::Approx(0.25f));
        CHECK_FALSE(turned.second);
        // However large, the renderer takes it.
        CHECK(drawn({.stepX = {1.0e9f, 0.0f}, .stepY = {0.0f, 1.0e9f}}).first == 65536.0f);
    }

    TEST_CASE("render transform - the glyphs that show after the move are the ones looked up") {
        const auto glyphs = [](math::vec2 position, std::string_view transform) {
            paint_rig rig = {};
            const std::string extra = R"(, "renderTransform": {)" + std::string(transform) + "}";
            static_cast<void>(rig.show(screen_json(transform_label(2, "a0", position, extra))));
            rig.frame();
            CHECK(rig.pool.stats().glyphsRasterised == rig.quads_of(draw_material::COVERAGE_TEXT));
            return rig.quads_of(draw_material::COVERAGE_TEXT);
        };
        CHECK(glyphs({-500.0f, 100.0f}, "") == 0);
        CHECK(glyphs({-500.0f, 100.0f}, R"("translate": [600, 0])") == 2);
        CHECK(glyphs({100.0f, 100.0f}, R"("translate": [5000, 0])") == 0);
        CHECK(glyphs({100.0f, -600.0f}, R"("translate": [0, 900], "rotate": 45)") == 2);
    }

    TEST_CASE("render transform - a turned clip cuts to its upright bounds, on the screen and under the pointer") {
        paint_rig rig = {};
        const std::string child = fixed_node(3, "panel", {-200.0f, -200.0f, 500.0f, 500.0f}, TRANSFORM_RED);
        const std::string clips = std::string(TRANSFORM_RED) + R"(, "clip": true)";
        const std::string turn = R"("rotate": 45)";
        const math::vec2 centre = {0.5f, 0.5f};
        const std::string held = fixed_node(5, "panel", {-50.0f, 0.0f, 100.0f, 100.0f}, TRANSFORM_RED);
        const std::string nodes =
          transform_node(2, "panel", {100.0f, 100.0f, 100.0f, 100.0f}, centre, turn, clips, child) + ", " +
          transform_node(4, "panel", {400.0f, 100.0f, 0.0f, 100.0f}, centre, turn, clips, held);
        static_cast<void>(rig.show(screen_json(nodes)));
        rig.frame();

        // Half the diagonal is 70.7 pixels: the clip is every whole pixel the bounds touch. The panel without a width
        // leaves its child nothing.
        REQUIRE(rig.out.commands.size() == 2);
        CHECK(rig.out.commands[1].clip == math::rect{.min = {79.0f, 79.0f}, .max = {221.0f, 221.0f}});
        CHECK(rig.out.commands[1].indexCount == 6);
        CHECK(transform_node_at(rig, {85.0f, 85.0f}) == 2);         // the child, past the panel's own slanted edge
        CHECK(transform_node_at(rig, {60.0f, 150.0f}) == 0);        // the child, past the clip
        CHECK(transform_node_at(rig, {400.0f, 150.0f}) == 0);
    }

    TEST_CASE("render transform - at a scale of 0 an element and its children draw nothing and take no pointer") {
        for (const char *transform : {R"("scale": [0, 1])", R"("scale": [1, 0])"}) {
            CAPTURE(transform);
            paint_rig rig = {};
            const std::string children = fixed_node(3, "button", {0.0f, 0.0f, 50.0f, 50.0f}, TRANSFORM_RED) + ", " +
              transform_label(4, "a0", {0.0f, 0.0f});
            const std::string flat = transform_node(
              2, "panel", {100.0f, 100.0f, 100.0f, 100.0f}, {0.5f, 0.5f}, transform, TRANSFORM_RED, children
            );
            static_cast<void>(rig.show(screen_json(flat)));
            rig.frame();
            CHECK(rig.out.commands.empty());
            CHECK(rig.router.hits().entries().size() == 1);         // the root
            CHECK(rig.pool.stats().glyphsRasterised == 0);
        }
    }

    TEST_CASE("render transform - a steady frame allocates nothing") {
        paint_rig rig = {};
        const std::string slanted = transform_node(
          2, "button", {100.0f, 100.0f, 200.0f, 100.0f}, {0.5f, 0.5f}, R"("skew": [20, 0], "rotate": 10)",
          TRANSFORM_RED, transform_label(3, "a0x", {10.0f, 10.0f})
        );
        static_cast<void>(rig.show(screen_json(slanted)));
        rig.frame();
        rig.frame();
        CONJURE_CHECK_NO_ALLOCATIONS(rig.frame());
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 3);
    }
}
