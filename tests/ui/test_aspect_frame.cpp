#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/doctest.h"
#include "ui_paint_support.h"
#include "ui_test_support.h"

#include "conjure/ui/context.h"
#include "conjure/ui/draw_data.h"
#include "ui/elements/elements.h"
#include "ui/input_router.h"
#include "ui/layout.h"

#include "conjure/core/math.h"
#include "conjure/platform/button_action.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

// The aspect frame of a document's root (docs/design/19_ui_system.md 11.3, D169): "aspect" and "maxAspect" keep a UI's
// shape when the surface has another one. The root stands in the largest rectangle of an allowed shape in the middle
// of the surface, scaled to it; layout, clipping, paint and the pointer agree on it, and only a "fullBleed" node goes
// past.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

namespace {

    constexpr std::string_view ASPECT_RED = R"("colour": [1, 0, 0, 1])";
    constexpr std::string_view ASPECT_WIDE = R"("aspect": {"ratio": 1.7778})";

    // screen_json with members of the document beside its root ("\"maxAspect\": 2.39").
    [[nodiscard]] std::string aspect_screen(std::string_view members, std::string_view children) {
        std::string text = screen_json(children);
        const std::string_view kind = R"("kind": "SCREEN", )";
        text.insert(text.find(kind) + kind.size(), std::string(members) + ", ");
        return text;
    }

    // A node over the whole of what places it; 'inset' in reference units.
    [[nodiscard]] std::string aspect_cover(
      u32 id,
      std::string_view type,
      std::string_view extra,
      std::string_view children = {},
      std::string_view inset = "0"
    ) {
        const std::string insets = std::string(inset) + ", " + std::string(inset);
        const std::string axis = R"({"anchor": [0, 1], "insets": [)" + insets + "]}";
        std::string text = "{\"id\": " + std::to_string(id) + R"(, "type": ")" + std::string(type);
        text += R"(", "layout": {"x": )" + axis + R"(, "y": )" + axis + "}, " + std::string(extra);
        if (!children.empty()) {
            text += R"(, "children": [)" + std::string(children) + "]";
        }
        return text + "}";
    }

    [[nodiscard]] math::rect aspect_rect(i32 left, i32 top, i32 width, i32 height) {
        const math::vec2 corner = {static_cast<f32>(left), static_cast<f32>(top)};
        return {.min = corner, .max = corner + math::vec2(static_cast<f32>(width), static_cast<f32>(height))};
    }

    void aspect_check(const math::rect &actual, const math::rect &expected) {
        CHECK(actual.min.x == doctest::Approx(expected.min.x));
        CHECK(actual.min.y == doctest::Approx(expected.min.y));
        CHECK(actual.max.x == doctest::Approx(expected.max.x));
        CHECK(actual.max.y == doctest::Approx(expected.max.y));
    }
}

TEST_SUITE("ui/aspect_frame") {

    TEST_CASE("aspect_frame - the largest frame in the middle of the surface whose shape is allowed, on whole pixels") {
        struct frame_row {
            math::rect surface = {};
            f32 least = 0.0f;
            f32 most = 0.0f;
            math::rect frame = {};
        };
        const std::array<frame_row, 16> rows = {{
          // No bound, and a surface within the bounds.
          {aspect_rect(0, 0, 800, 900), 0.0f, 0.0f, aspect_rect(0, 0, 800, 900)},
          {aspect_rect(0, 0, 1600, 900), 1.0f, 2.0f, aspect_rect(0, 0, 1600, 900)},
          // Below the range and above it.
          {aspect_rect(0, 0, 800, 1000), 1.0f, 2.0f, aspect_rect(0, 100, 800, 800)},
          {aspect_rect(0, 0, 3000, 1000), 1.0f, 2.0f, aspect_rect(500, 0, 2000, 1000)},
          // One ratio; 16:9 written with four decimals is the whole of a 16:9 surface.
          {aspect_rect(0, 0, 1600, 900), 1.7778f, 1.7778f, aspect_rect(0, 0, 1600, 900)},
          {aspect_rect(0, 0, 800, 900), 1.7778f, 1.7778f, aspect_rect(0, 225, 800, 450)},
          {aspect_rect(0, 0, 3440, 1440), 1.7778f, 1.7778f, aspect_rect(440, 0, 2560, 1440)},
          // A maximum alone, as "maxAspect": the bar on the left is the smaller one of an odd rest.
          {aspect_rect(0, 0, 3840, 1080), 0.0f, 2.39f, aspect_rect(629, 0, 2581, 1080)},
          {aspect_rect(0, 0, 1024, 768), 0.0f, 2.39f, aspect_rect(0, 0, 1024, 768)},
          // A surface that is a part of the picture, a shape no pixel is wide enough for, and no surface.
          {aspect_rect(960, 10, 960, 1080), 2.0f, 2.0f, aspect_rect(960, 310, 960, 480)},
          {aspect_rect(0, 0, 100, 100), 1000.0f, 1000.0f, aspect_rect(0, 49, 100, 1)},
          {aspect_rect(5, 5, 0, 0), 2.0f, 2.0f, aspect_rect(5, 5, 0, 0)},
          // One pixel over makes no bar: a 16:9 screen, and a picture the project itself framed to 16:9.
          {aspect_rect(0, 0, 1366, 768), 1.7778f, 1.7778f, aspect_rect(0, 0, 1366, 768)},
          {aspect_rect(0, 0, 1000, 563), 1.7778f, 1.7778f, aspect_rect(0, 0, 1000, 563)},
          {aspect_rect(0, 0, 1000, 564), 1.7778f, 1.7778f, aspect_rect(0, 0, 1000, 564)},
          {aspect_rect(0, 0, 1000, 565), 1.7778f, 1.7778f, aspect_rect(0, 1, 1000, 562)},
        }};
        for (usize index = 0; index < rows.size(); ++index) {
            CAPTURE(index);
            CHECK(detail::aspect_frame(rows[index].surface, rows[index].least, rows[index].most) == rows[index].frame);
        }
    }

    TEST_CASE("aspect frame - a 16:9 screen keeps its shape when the surface is squashed, a free one follows it") {
        const std::string children = aspect_cover(3, "panel", R"("colour": [0, 0, 1, 0.5])", {}, "96") + ", " +
          fixed_node(2, "button", {960.0f, 540.0f, 192.0f, 108.0f}, ASPECT_RED);
        paint_rig framed = {};
        const detail::element_tree &kept = framed.show(aspect_screen(ASPECT_WIDE, children));
        framed.frame(1600.0f, 900.0f);
        aspect_check(kept.elements()[0].rect, aspect_rect(0, 0, 1600, 900));
        aspect_check(kept.elements()[1].rect, aspect_rect(80, 80, 1440, 740));
        aspect_check(kept.elements()[2].rect, aspect_rect(800, 450, 160, 90));

        // Half the width: half the size, in the middle. The change lays out once.
        const u32 layouts = framed.layoutsRun;
        framed.frame(800.0f, 900.0f);
        CHECK(framed.layoutsRun == layouts + 1);
        aspect_check(kept.elements()[0].rect, aspect_rect(0, 225, 800, 450));
        aspect_check(kept.elements()[1].rect, aspect_rect(40, 265, 720, 370));
        aspect_check(kept.elements()[2].rect, aspect_rect(400, 450, 80, 45));
        CHECK(framed.quad_rect(6) == aspect_rect(400, 450, 80, 45));
        CONJURE_CHECK_NO_ALLOCATIONS(framed.frame(800.0f, 900.0f));
        CHECK(framed.layoutsRun == layouts + 1);

        paint_rig open = {};
        const detail::element_tree &free = open.show(screen_json(children));
        open.frame(800.0f, 900.0f);
        aspect_check(free.elements()[0].rect, aspect_rect(0, 0, 800, 900));
        aspect_check(free.elements()[1].rect, aspect_rect(40, 40, 720, 820));

        // The pointer finds the button where it stands now, and nothing on the bars.
        const auto pressed_at = [&framed](f32 x, f32 y) {
            static_cast<void>(framed.route(pointer_at(x, y)));
            const bool taken = framed.route(left_button(platform::button_action::PRESS)).consumed;
            static_cast<void>(framed.route(left_button(platform::button_action::RELEASE)));
            return taken;
        };
        CHECK(pressed_at(440.0f, 470.0f));
        CHECK_FALSE(pressed_at(440.0f, 500.0f));
        CHECK(framed.router.hits().topmost_at({400.0f, 100.0f}) == nullptr);
        CHECK(framed.router.hits().topmost_at({400.0f, 700.0f}) == nullptr);
        CHECK(framed.router.hits().topmost_at({5.0f, 230.0f})->element == kept.handle_of(0));
    }

    TEST_CASE("aspect frame - every policy measures the frame, and so do text and pictures in it") {
        const auto scale_of = [](scale_policy policy, std::string_view members, math::vec2 surface) {
            paint_rig rig = {};
            const detail::element_tree &tree = rig.show(aspect_screen(members, fixed_node(2, "panel", {}, ASPECT_RED)));
            context_desc desc = {};
            desc.scalePolicy = policy;
            desc.contentScale = 1.25f;
            desc.surface = {.min = math::vec2(0.0f), .max = surface};
            const ui_context context(GAME_CONTEXT, desc);
            return detail::layout_frame_of(context, tree).scale;
        };
        const math::vec2 tall = {960.0f, 1080.0f};
        CHECK(scale_of(scale_policy::MATCH_MIN, ASPECT_WIDE, tall) == doctest::Approx(0.5f));
        CHECK(scale_of(scale_policy::MATCH_HEIGHT, ASPECT_WIDE, tall) == doctest::Approx(0.5f));
        CHECK(scale_of(scale_policy::PHYSICAL, ASPECT_WIDE, tall) == 1.25f);
        const math::vec2 wide = {3840.0f, 1080.0f};
        CHECK(scale_of(scale_policy::MATCH_MIN, R"("maxAspect": 1.0)", wide) == doctest::Approx(1080.0f / 1920.0f));
        CHECK(scale_of(scale_policy::MATCH_HEIGHT, R"("maxAspect": 1.0)", wide) == 1.0f);

        paint_rig rig = {};
        rig.images.known = {{BAR_ID, {.width = 40, .height = 20}}};
        const std::string sliced = R"("image": "assets://ui/bar.png", "slice": [10, 0, 10, 0])";
        static_cast<void>(
          rig.show(aspect_screen(ASPECT_WIDE, fixed_node(2, "image", {0.0f, 0.0f, 400.0f, 100.0f}, sliced)))
        );
        rig.frame(tall.x, tall.y);
        REQUIRE(rig.quads_of(draw_material::IMAGE) == 3);
        CHECK(rig.quad_rect(0) == aspect_rect(0, 270, 5, 50));       // a corner of 10 at half the scale
    }

    TEST_CASE("aspect frame - what runs out of the frame is neither drawn on the bars nor found there") {
        paint_rig rig = {};
        const std::string children = fixed_node(2, "button", {-200.0f, -200.0f, 4000.0f, 4000.0f}, ASPECT_RED) + ", " +
          R"({"id": 3, "type": "label", "text": "a0a0", "size": 40, "layout": {"pivot": [0, 0],
              "x": {"anchor": 0, "position": 0}, "y": {"anchor": 0, "position": -300}}})";
        const detail::element_tree &tree = rig.show(aspect_screen(ASPECT_WIDE, children));
        rig.frame(1920.0f, 2000.0f);
        const math::rect frame = aspect_rect(0, 460, 1920, 1080);
        REQUIRE(rig.out.commands.size() == 1);
        CHECK(rig.out.commands[0].clip == frame);
        CHECK(rig.pool.stats().glyphsRasterised == 0);              // the label stands on the bar
        CHECK(rig.out.viewport == math::urect{.x = 0, .y = 0, .width = 1920, .height = 2000});
        CHECK(rig.router.hits().topmost_at({100.0f, 459.0f}) == nullptr);
        REQUIRE(rig.router.hits().topmost_at({100.0f, 460.0f}) != nullptr);
        CHECK(rig.router.hits().topmost_at({100.0f, 460.0f})->target == tree.handle_of(1));
        CHECK(rig.router.hits().topmost_at({100.0f, 1540.0f}) == nullptr);
    }

    TEST_CASE("aspect frame - a full-bleed node fills the surface wherever it is, and only a clip cuts it") {
        paint_rig rig = {};
        const std::string bleed = std::string(ASPECT_RED) + R"(, "fullBleed": true)";
        const std::string inside = fixed_node(5, "button", {10.0f, 10.0f, 20.0f, 20.0f}, ASPECT_RED);
        const std::string children = aspect_cover(2, "button", bleed, inside) + ", " +
          fixed_node(3, "panel", {500.0f, 500.0f, 100.0f, 100.0f}, R"("clip": true)",
                     aspect_cover(4, "panel", bleed));
        const detail::element_tree &tree = rig.show(aspect_screen(ASPECT_WIDE, children));
        const math::rect surface = aspect_rect(0, 0, 1920, 2000);
        rig.frame(1920.0f, 2000.0f);
        aspect_check(tree.elements()[1].rect, surface);
        aspect_check(tree.elements()[2].rect, aspect_rect(10, 10, 20, 20));
        aspect_check(tree.elements()[4].rect, surface);
        REQUIRE(rig.out.commands.size() == 2);
        CHECK(rig.out.commands[0].clip == surface);
        CHECK(rig.out.commands[0].indexCount == 12);                // the background, and the button on its bar
        CHECK(rig.out.commands[1].clip == aspect_rect(500, 960, 100, 100));
        CHECK(rig.router.hits().topmost_at({900.0f, 5.0f})->target == tree.handle_of(1));
        CHECK(rig.router.hits().topmost_at({15.0f, 15.0f})->target == tree.handle_of(2));
    }

    TEST_CASE("aspect frame - a FIT panel does not follow its full-bleed child") {
        paint_rig rig = {};
        const std::string children = fixed_node(3, "panel", {0.0f, 0.0f, 60.0f, 30.0f}) + ", " +
          fixed_node(4, "panel", {0.0f, 0.0f, 700.0f, 500.0f}, R"("fullBleed": true)") + ", " +
          aspect_cover(5, "image", R"("image": "assets://ui/bar.png", "fullBleed": true)");
        const std::string fits = R"({"id": 2, "type": "panel", "layout": {"pivot": [0, 0], "x": {"anchor": 0,
            "position": 100}, "y": {"anchor": 0, "position": 100}}, "children": [)" + children + "]}";
        const detail::element_tree &tree = rig.show(screen_json(fits));
        rig.frame();
        aspect_check(tree.elements()[1].rect, aspect_rect(100, 100, 60, 30));
        aspect_check(tree.elements()[3].rect, aspect_rect(0, 0, 700, 500));
        aspect_check(tree.elements()[4].rect, aspect_rect(0, 0, 1920, 1080));
        // The surface gives the last one its size, so nothing it holds is measured for the FIT panel's sake.
        CHECK_FALSE(tree.elements()[4].measured[0]);
        CHECK_FALSE(tree.elements()[4].measured[1]);
        const u32 layouts = rig.layoutsRun;
        rig.frame();
        CHECK(rig.layoutsRun == layouts);
    }

    TEST_CASE("aspect frame - fullBleed on a container's child has no effect in layout or paint, and is a warning") {
        const auto rooted = [](std::string_view type, std::string_view children) {
            std::string text = aspect_screen(ASPECT_WIDE, children);
            const std::string_view panel = R"("id": 1, "type": "panel")";
            return text.replace(text.find(panel), panel.size(), R"("id": 1, "type": )" + std::string(type));
        };
        const math::rect frame = aspect_rect(440, 0, 2560, 1440);
        const auto check = [&frame](std::string_view json, const math::rect &placed) {
            paint_rig rig = {};
            const detail::element_tree &tree = rig.show(json);
            REQUIRE(rig.documents.warnings.size() == 1);
            CHECK(rig.documents.warnings[0].find("UI_PLACEMENT_UNUSED at '/root/children/0/fullBleed'") !=
                  std::string::npos);
            rig.frame(3440.0f, 1440.0f);
            aspect_check(tree.elements()[1].rect, placed);
            REQUIRE(rig.out.commands.size() == 1);
            CHECK(rig.out.commands[0].clip == frame);
            CHECK(rig.router.hits().topmost_at({439.0f, 20.0f}) == nullptr);
            CHECK(rig.router.hits().topmost_at({3001.0f, 20.0f}) == nullptr);
        };
        const std::string fill = R"({"size": {"mode": "FILL"}})";
        const std::string look = R"({"id": 2, "type": "panel", "fullBleed": true, )" + std::string(ASPECT_RED);
        check(rooted(R"("overlay")", look + R"(, "layout": {"x": )" + fill + R"(, "y": )" + fill + "}}"), frame);
        // One that runs out of its row is cut at the frame, as its neighbours are.
        const std::string wide = R"({"size": {"mode": "FIXED", "value": 4000}})";
        check(
          rooted(R"("stack", "axis": "ROW")", look + R"(, "layout": {"x": )" + wide + "}}"),
          {.min = {440.0f, 0.0f}, .max = {440.0f + 4000.0f * 1440.0f / 1080.0f, 1440.0f}}
        );

        // Beside the container it has its effect, and nobody is warned.
        paint_rig rig = {};
        static_cast<void>(rig.show(aspect_screen(ASPECT_WIDE, look + "}")));
        CHECK(rig.documents.warnings.empty());
    }

    TEST_CASE("aspect frame - a safe area counts from the surface's edges, not the frame's") {
        paint_rig rig = {};
        const std::string bleed = aspect_cover(4, "panel", R"("fullBleed": true)");
        const std::string area =
          aspect_cover(2, "safe_area", R"("name": "Safe")", aspect_cover(3, "panel", ASPECT_RED) + ", " + bleed);
        detail::element_tree &tree = rig.show(aspect_screen(ASPECT_WIDE, area));
        const detail::layout_services services = {.text = {&rig.layouts, &rig.fonts}, .images = &rig.images};
        context_desc desc = {};
        desc.surface = aspect_rect(0, 0, 1920, 1200);
        desc.safeArea = {.left = 48.0f, .top = 30.0f, .right = 0.0f, .bottom = 100.0f};
        const ui_context context(GAME_CONTEXT, desc);
        CHECK(detail::layout_tree(tree, detail::layout_frame_of(context, tree), services));
        // The bars of 60 already keep the 30 at the top clear, and 60 of the 100 at the bottom.
        aspect_check(tree.elements()[0].rect, aspect_rect(0, 60, 1920, 1080));
        aspect_check(tree.elements()[2].rect, aspect_rect(48, 60, 1872, 1040));
        aspect_check(tree.elements()[3].rect, aspect_rect(0, 0, 1920, 1200));
    }

    TEST_CASE("aspect frame - a FIT safe area asks for what the bars leave of an inset, and for all of it past them") {
        // At the bottom of what places it, around a panel of 100.
        const auto area = [](u32 id, std::string_view extra) {
            return "{\"id\": " + std::to_string(id) + R"(, "type": "safe_area", )" + std::string(extra) +
              R"("layout": {"pivot": [0, 1], "x": {"anchor": 0, "position": 0}, "y": {"anchor": 1, "position": 0}},
                 "children": [)" + fixed_node(id + 1, "panel", {0.0f, 0.0f, 100.0f, 100.0f}, ASPECT_RED) + "]}";
        };
        const auto laid = [](std::string_view children, f32 bottom, usize index) {
            paint_rig rig = {};
            detail::element_tree &tree = rig.show(aspect_screen(ASPECT_WIDE, children));
            const detail::layout_services services = {.text = {&rig.layouts, &rig.fonts}, .images = &rig.images};
            context_desc desc = {};
            desc.surface = aspect_rect(0, 0, 1920, 1200);       // bars of 60
            desc.safeArea = {.left = 0.0f, .top = 0.0f, .right = 0.0f, .bottom = bottom};
            const ui_context context(GAME_CONTEXT, desc);
            CHECK(detail::layout_tree(tree, detail::layout_frame_of(context, tree), services));
            // The area and its content stand on what is clear.
            const math::rect &rect = tree.elements()[index].rect;
            const math::rect &content = tree.elements()[index + 1].rect;
            CHECK(content.max.y == doctest::Approx(1200.0f - std::max(bottom, rect.max.y < 1200.0f ? 60.0f : 0.0f)));
            CHECK(content.min.y == doctest::Approx(rect.min.y));
            return rect.height();
        };
        CHECK(laid(area(2, ""), 60.0f, 1) == doctest::Approx(100.0f));
        CHECK(laid(area(2, ""), 90.0f, 1) == doctest::Approx(130.0f));
        CHECK(laid(area(2, R"("fullBleed": true, )"), 60.0f, 1) == doctest::Approx(160.0f));
        const std::string below = aspect_cover(5, "panel", R"("fullBleed": true)", area(2, ""));
        CHECK(laid(below, 60.0f, 2) == doctest::Approx(160.0f));
    }
}
