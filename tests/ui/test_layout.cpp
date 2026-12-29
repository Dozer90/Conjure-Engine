#include "conjure/testing/doctest.h"
#include "ui_paint_support.h"

#include "conjure/ui/handles.h"
#include "conjure/ui/value.h"
#include "ui/elements/elements.h"
#include "ui/layout.h"
#include "ui/model/program.h"

#include "conjure/text/text_layout.h"

#include <array>
#include <limits>
#include <string>
#include <vector>

// The element tree and step 4.7 (docs/design/19_ui_system.md 6.1, 11.1, 11.3, 11.5, 12.4): the root fills the
// surface, children place against their parent less its padding, a FIT element takes what it holds and grows from its
// pivot, a bound anchor moves its element only, and a tree with no change is not laid out at all.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

namespace {

    // A label of the default family at size 'size', FIT on x, anchored at the parent's right edge with pivot [1, 0].
    [[nodiscard]] std::string layout_test_label(u32 id, std::string_view text) {
        return "{\"id\": " + std::to_string(id) + R"(, "type": "label", "name": "Score", "text": ")" +
          std::string(text) +
          R"(", "size": 20, "layout": {"pivot": [1, 0], "x": {"anchor": 1, "position": -10},
              "y": {"anchor": 0, "position": 10}}})";
    }

    [[nodiscard]] f32 layout_test_width(
      paint_rig &rig,
      std::string_view text,
      f32 sizePx,
      const text::font_family &family
    ) {
        const core::result<text::text_metrics> metrics =
          text::measure(rig.layouts, {.text = text, .style = {.family = family, .sizePx = sizePx}});
        REQUIRE(metrics.has_value());
        return metrics.value().size.x;
    }

    [[nodiscard]] f32 layout_test_width(paint_rig &rig, std::string_view text, f32 sizePx) {
        return layout_test_width(rig, text, sizePx, rig.fonts.family);
    }

    // Node 2, a panel whose x is FIT with 'size' beside the mode, 100 high, at the surface's left edge.
    [[nodiscard]] std::string layout_test_fit(
      std::string_view children,
      std::string_view size = {},
      std::string_view layout = {},
      std::string_view pivot = "[0, 0]"
    ) {
        return R"({"id": 2, "type": "panel", "layout": {"pivot": )" + std::string(pivot) +
          R"(, "x": {"anchor": 0, "position": 500, "size": {"mode": "FIT")" + std::string(size) +
          R"(}}, "y": {"anchor": 0, "size": {"mode": "FIXED", "value": 100}})" + std::string(layout) +
          R"(}, "children": [)" + std::string(children) + "]}";
    }

    // A panel with a placement on x and, over the whole height, on y.
    [[nodiscard]] std::string layout_test_panel(u32 id, std::string_view x, std::string_view children = {}) {
        return "{\"id\": " + std::to_string(id) + R"(, "type": "panel", "layout": {"x": )" + std::string(x) +
          R"(, "y": {"anchor": [0, 1]}}, "children": [)" + std::string(children) + "]}";
    }
}

TEST_SUITE("ui/layout") {

    TEST_CASE("layout - the root fills the surface and children place against their parent") {
        paint_rig rig = {};
        const std::string inner = R"({"id": 3, "type": "panel", "name": "Bar", "layout": {
            "x": {"anchor": [0, 1], "insets": [24, 24]}, "y": {"anchor": [0.5, 1], "insets": [0, 0]}}})";
        const std::string outer = fixed_node(2, "panel", {100.0f, 50.0f, 400.0f, 200.0f}, {}, inner);
        detail::element_tree &tree = rig.show(screen_json(outer));
        rig.frame(1920.0f, 1080.0f);

        CHECK(tree.elements()[0].rect == math::rect{.min = {0.0f, 0.0f}, .max = {1920.0f, 1080.0f}});
        CHECK(tree.elements()[1].rect == math::rect{.min = {100.0f, 50.0f}, .max = {500.0f, 250.0f}});
        CHECK(tree.elements()[2].rect == math::rect{.min = {124.0f, 150.0f}, .max = {476.0f, 250.0f}});

        // At 1280 x 720 (scale 2/3) the reference lengths shrink with the surface.
        rig.frame(1280.0f, 720.0f);
        CHECK(tree.elements()[1].rect.min.x == doctest::Approx(100.0f * 2.0f / 3.0f));
        CHECK(tree.elements()[2].rect.size().x == doctest::Approx(352.0f * 2.0f / 3.0f));
    }

    TEST_CASE("layout - each axis places by its anchor, its position or insets, its size and its pivot") {
        struct placement {
            std::string_view axis = {};
            f32 pivot = 0.0f;
            f32 start = 0.0f;
            f32 size = 0.0f;
        };
        // On an axis of 1000, at a scale of 1.
        constexpr std::array<placement, 14> PLACEMENTS = {{
          {R"({"anchor": 0, "position": 10, "size": {"mode": "FIXED", "value": 100}})", 0.0f, 10.0f, 100.0f},
          {R"({"anchor": 0.5, "size": {"mode": "FIXED", "value": 100}})", 0.5f, 450.0f, 100.0f},
          {R"({"anchor": 1, "position": -24, "size": {"mode": "FIXED", "value": 100}})", 1.0f, 876.0f, 100.0f},
          {R"({"anchor": 1, "size": {"mode": "FIXED", "value": 100}})", 0.0f, 1000.0f, 100.0f},
          {R"({"anchor": 0.25, "size": {"mode": "FIXED", "value": 100, "min": 200}})", 0.5f, 150.0f, 200.0f},
          {R"({"anchor": 0.25, "size": {"mode": "FIXED", "value": 100, "max": 40}})", 0.5f, 230.0f, 40.0f},
          {R"({"anchor": 0, "position": 10, "size": {"mode": "FIT", "min": 30}})", 0.0f, 10.0f, 30.0f},
          {R"({"anchor": [0, 1]})", 0.5f, 0.0f, 1000.0f},
          {R"({"anchor": [0, 1], "insets": [24, 6]})", 0.5f, 24.0f, 970.0f},
          {R"({"anchor": [0.25, 0.75], "insets": [-10, 0]})", 0.5f, 240.0f, 510.0f},
          {R"({"anchor": [0, 1], "size": {"max": 400}})", 0.5f, 300.0f, 400.0f},
          {R"({"anchor": [0, 1], "size": {"max": 400}})", 1.0f, 600.0f, 400.0f},
          {R"({"anchor": [0, 0.1], "size": {"min": 300}})", 0.0f, 0.0f, 300.0f},
          {R"({"anchor": [0, 0.1], "insets": [80, 80]})", 0.0f, 80.0f, 0.0f},
        }};
        for (const placement &expected : PLACEMENTS) {
            CAPTURE(expected.axis);
            CAPTURE(expected.pivot);
            paint_rig rig = {};
            // A parent of 1000 by 1000, so that both axes show the same.
            const std::string pivot = std::to_string(expected.pivot);
            const std::string child = R"({"id": 3, "type": "panel", "layout": {"pivot": [)" + pivot + ", " + pivot +
              R"(], "x": )" + std::string(expected.axis) + R"(, "y": )" + std::string(expected.axis) + "}}";
            detail::element_tree &tree =
              rig.show(screen_json(fixed_node(2, "panel", {0.0f, 0.0f, 1000.0f, 1000.0f}, {}, child)));
            rig.frame();
            const math::rect placed = tree.elements()[2].rect;
            CHECK(placed.min.x == doctest::Approx(expected.start));
            CHECK(placed.width() == doctest::Approx(expected.size));
            CHECK(placed.min.y == doctest::Approx(expected.start));
            CHECK(placed.height() == doctest::Approx(expected.size));
        }
    }

    TEST_CASE("layout - padding insets what an element holds, on every side, and never turns it inside out") {
        paint_rig rig = {};
        const std::string child = layout_test_panel(3, R"({"anchor": [0, 1], "insets": [1, 0]})");
        const std::string outer = fixed_node(2, "panel", {100.0f, 50.0f, 400.0f, 200.0f}, {}, child);
        const auto padded = [&outer](std::string_view padding) {
            std::string text = outer;
            const std::string_view layout = R"("layout": {)";
            text.insert(text.find(layout) + layout.size(), R"("padding": )" + std::string(padding) + ", ");
            return screen_json(text);
        };
        const detail::element_tree &tree = rig.show(padded("[10, 20, 30, 40]"));
        rig.frame(1920.0f, 1080.0f);
        CHECK(tree.elements()[1].rect == math::rect{.min = {100.0f, 50.0f}, .max = {500.0f, 250.0f}});
        CHECK(tree.elements()[1].inner == math::rect{.min = {110.0f, 70.0f}, .max = {470.0f, 210.0f}});
        CHECK(tree.elements()[2].rect == math::rect{.min = {111.0f, 70.0f}, .max = {470.0f, 210.0f}});
        // Padding is in reference units.
        rig.frame(960.0f, 540.0f);
        CHECK(tree.elements()[1].inner == math::rect{.min = {55.0f, 35.0f}, .max = {235.0f, 105.0f}});

        paint_rig tight = {};
        const detail::element_tree &closed = tight.show(padded("[300, 0, 300, 500]"));
        tight.frame();
        CHECK(closed.elements()[1].inner.min.x == doctest::Approx(400.0f));
        CHECK(closed.elements()[1].inner.width() == 0.0f);
        CHECK(closed.elements()[1].inner.height() == 0.0f);
        CHECK(closed.elements()[2].rect.width() == 0.0f);
    }

    TEST_CASE("layout - a label and an image have their padding around their content, and draw inside it") {
        paint_rig rig = {};
        const assets::asset_id picture = BAR_ID;
        rig.images.known = {{picture, {.width = 64, .height = 32}}};
        const std::string nodes = R"({"id": 2, "type": "image", "image": "assets://ui/bar.png", "layout": {
            "pivot": [0, 0], "x": {"anchor": 0, "position": 100}, "y": {"anchor": 0, "position": 200},
            "padding": [1, 2, 3, 4]}},
            {"id": 3, "type": "label", "text": "a0", "size": 20, "layout": {"pivot": [0, 0], "padding": [5, 6, 7, 8],
            "x": {"anchor": 0, "position": 300}, "y": {"anchor": 0, "position": 400}}})";
        const detail::element_tree &tree = rig.show(screen_json(nodes));
        rig.frame();
        CHECK(tree.elements()[1].rect == math::rect{.min = {100.0f, 200.0f}, .max = {168.0f, 238.0f}});
        const std::vector<draw_command> images = rig.commands_of(draw_material::IMAGE);
        REQUIRE(images.size() == 1);
        CHECK(rig.quad_rect(images[0].firstIndex) == math::rect{.min = {101.0f, 202.0f}, .max = {165.0f, 234.0f}});
        const detail::element &label = tree.elements()[2];
        CHECK(label.rect.width() == doctest::Approx(layout_test_width(rig, "a0", 20.0f) + 12.0f));
        CHECK(label.inner.min.x == doctest::Approx(305.0f));
        // The first glyph's pen is at the content's edge, not at the element's.
        const std::vector<draw_command> glyphs = rig.commands_of(draw_material::COVERAGE_TEXT);
        REQUIRE_FALSE(glyphs.empty());
        CHECK(rig.quad_rect(glyphs[0].firstIndex).min.x >= 304.0f);
        CHECK(rig.quad_rect(glyphs[0].firstIndex).min.y >= 405.0f);
    }

    TEST_CASE("layout - a FIT panel takes the largest that its children ask for, with its padding") {
        const auto width_of = [](std::string_view children, std::string_view size = {}, std::string_view layout = {}) {
            paint_rig rig = {};
            const detail::element_tree &tree = rig.show(screen_json(layout_test_fit(children, size, layout)));
            rig.frame();
            CHECK(tree.elements()[1].rect.min.x == doctest::Approx(500.0f));
            return tree.elements()[1].rect.width();
        };
        const std::string narrow = layout_test_panel(3, R"({"anchor": 0, "size": {"mode": "FIXED", "value": 40}})");
        const std::string wide = layout_test_panel(4, R"({"anchor": 0, "size": {"mode": "FIXED", "value": 90}})");
        CHECK(width_of("") == 0.0f);
        CHECK(width_of(narrow + ", " + wide) == doctest::Approx(90.0f));
        CHECK(width_of(wide, "", R"(, "padding": [5, 0, 7, 0])") == doctest::Approx(102.0f));
        CHECK(width_of(narrow, R"(, "min": 60)") == doctest::Approx(60.0f));
        CHECK(width_of(wide, R"(, "max": 60)") == doctest::Approx(60.0f));
        // A position or insets are room beside the child, whichever way they push it.
        for (const std::string_view place : {
               R"({"anchor": 0, "position": 12, "size": {"mode": "FIXED", "value": 40}})",
               R"({"anchor": 1, "position": -12, "size": {"mode": "FIXED", "value": 40}})",
               R"({"anchor": [0, 1], "insets": [8, 4], "size": {"min": 40}})",
             }) {
            CAPTURE(place);
            CHECK(width_of(layout_test_panel(3, place)) == doctest::Approx(52.0f));
        }
        // A stretched child asks for what it holds, down to a FIT one's own.
        const std::string deep = layout_test_panel(5, R"({"anchor": [0, 1], "insets": [1, 2]})", wide);
        CHECK(width_of(deep) == doctest::Approx(93.0f));
        const std::string nested = layout_test_panel(6, R"({"anchor": 0, "size": {"mode": "FIT", "max": 50}})", deep);
        CHECK(width_of(nested) == doctest::Approx(50.0f));
    }

    TEST_CASE("layout - a picture stretched behind a FIT panel's text follows the panel, a FIT one is its pixels") {
        const auto width_of = [](std::string_view picture) {
            paint_rig rig = {};
            rig.images.known = {{BAR_ID, {.width = 512, .height = 512}}};
            const std::string children = R"({"id": 3, "type": "image", "image": "assets://ui/bar.png",
                "layout": {"x": )" + std::string(picture) + R"(}},
                {"id": 4, "type": "label", "text": "a0", "size": 20})";
            const detail::element_tree &tree =
              rig.show(screen_json(layout_test_fit(children, {}, R"(, "padding": [8, 0, 8, 0])")));
            rig.frame();
            CHECK(tree.elements()[1].inner.width() == doctest::Approx(tree.elements()[1].rect.width() - 16.0f));
            CHECK(rig.quads_of(draw_material::IMAGE) == 1);
            // The rest of the panel's width, over the text's.
            return tree.elements()[1].rect.width() - 16.0f - layout_test_width(rig, "a0", 20.0f);
        };
        CHECK(width_of(R"({"anchor": [0, 1]})") == doctest::Approx(0.0f));
        CHECK(width_of(R"({"anchor": [0, 1], "insets": [-8, -8]})") == doctest::Approx(0.0f));
        CHECK(width_of(R"({"anchor": [0, 1], "size": {"min": 300}})") > 200.0f);
        CHECK(width_of(R"({"anchor": 0})") > 400.0f);
    }

    TEST_CASE("layout - a FIT panel holds a stretched label at its text's width and grows from its pivot") {
        paint_rig rig = {};
        const std::string text = R"({"id": 3, "type": "label", "text": "a0", "size": 20})";
        detail::element_tree &tree =
          rig.show(screen_json(layout_test_fit(text, R"(, "min": 20)", R"(, "padding": [6, 0, 6, 0])", "[1, 0]")));
        const auto check_at = [&](std::string_view shown) {
            rig.frame();
            const f32 width = layout_test_width(rig, shown, 20.0f);
            CHECK(tree.elements()[1].rect.width() == doctest::Approx(width + 12.0f));
            CHECK(tree.elements()[1].rect.max.x == doctest::Approx(500.0f));
            CHECK(tree.elements()[2].rect.width() == doctest::Approx(width));
            CHECK(tree.elements()[2].rect.min.x == doctest::Approx(500.0f - 6.0f - width));
        };
        check_at("a0");
        REQUIRE(tree.apply(2, detail::node_property::LABEL_TEXT, value_view::of_string("a0x.a0x")).has_value());
        check_at("a0x.a0x");

        // Every glyph draws, on surfaces whose scale leaves no edge on a whole pixel too.
        paint_rig alone = {};
        alone.show(screen_json(layout_test_label(2, "a0x.a0x")));
        for (const math::vec2 surface : {math::vec2(1920.0f, 1080.0f), math::vec2(1366.0f, 768.0f),
                                         math::vec2(1111.0f, 777.0f), math::vec2(2560.0f, 1440.0f)}) {
            CAPTURE(surface.x);
            alone.frame(surface.x, surface.y);
            rig.frame(surface.x, surface.y);
            CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == alone.quads_of(draw_material::COVERAGE_TEXT));
            CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) > 0);
        }
    }

    TEST_CASE("layout - a FIT label keeps its last glyph within a sixty-fourth of a pixel") {
        paint_rig rig = {};
        // The text ends at 20.004. The panel is 0.013 narrower, but rounding its width to 1/64 gives
        // 19.984375, more than 1/64 short. A second, bounded layout would lose the last glyph.
        const f32 width = layout_test_width(rig, "a0", 20.0f);
        REQUIRE(width > 0.0f);
        const f32 size = 20.0f * 20.004f / width;
        const std::string label = R"({"id": 3, "type": "label", "text": "a0", "size": )" +
          std::to_string(size) + "}";
        const auto &tree = rig.show(screen_json(layout_test_fit(label, R"(, "max": 19.991)")));
        rig.frame();
        CHECK(tree.elements()[2].content.x == doctest::Approx(20.004f));
        CHECK(tree.elements()[2].inner.width() == doctest::Approx(19.991f));
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 2);
    }

    TEST_CASE("layout - a FIT label's maximum cuts its text at the last glyph that fits") {
        paint_rig rig = {};
        const std::string text = R"({"id": 2, "type": "label", "text": "aaaaaaaa", "size": 20, "layout": {
            "pivot": [0, 0], "x": {"anchor": 0, "size": {"mode": "FIT", "max": 30}}, "y": {"anchor": 0}}})";
        const detail::element_tree &tree = rig.show(screen_json(text));
        rig.frame();
        REQUIRE(layout_test_width(rig, "aaaaaaaa", 20.0f) > 30.0f);
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(30.0f));
        const u32 glyphs = static_cast<u32>(30.0f / layout_test_width(rig, "a", 20.0f));
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == glyphs);
    }

    TEST_CASE("layout - a hidden child takes no room, and showing it lays out only where a size follows it") {
        paint_rig rig = {};
        const std::string wide = layout_test_panel(3, R"({"anchor": 0, "size": {"mode": "FIXED", "value": 90}})");
        const std::string loose = fixed_node(4, "panel", {0.0f, 0.0f, 10.0f, 10.0f});
        detail::element_tree &tree = rig.show(screen_json(layout_test_fit(wide) + ", " + loose));
        const auto show = [&](u16 node, bool shown) {
            REQUIRE(tree.apply(node, detail::node_property::VISIBLE, value_view::of_bool(shown)).has_value());
            const u32 before = rig.layoutsRun;
            rig.frame();
            return rig.layoutsRun - before;
        };
        rig.frame();
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(90.0f));
        CHECK(show(2, false) == 1);
        CHECK(tree.elements()[1].rect.width() == 0.0f);
        CHECK(show(2, true) == 1);
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(90.0f));
        // The root has the surface's size, whatever stands in it.
        CHECK(show(3, false) == 0);
        CHECK(show(1, false) == 0);
    }

    TEST_CASE("layout - a FIT parent's size does not follow a child's bound anchor") {
        paint_rig rig = {};
        const std::string handle =
          layout_test_panel(3, R"({"anchor": 0, "position": 10, "size": {"mode": "FIXED", "value": 40}})");
        const std::string fill = layout_test_panel(4, R"({"anchor": [0, 1], "size": {"min": 70}})");
        detail::element_tree &tree = rig.show(screen_json(layout_test_fit(handle + ", " + fill)));
        rig.frame();
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(70.0f));
        REQUIRE(tree.apply(2, detail::node_property::ANCHOR_X, value_view::of_float(1.0f)).has_value());
        REQUIRE(tree.apply(3, detail::node_property::ANCHOR_END_X, value_view::of_float(0.01f)).has_value());
        rig.frame();
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(70.0f));
        CHECK(tree.elements()[2].rect.min.x == doctest::Approx(500.0f + 70.0f + 10.0f - 20.0f));
    }

    TEST_CASE("layout - a FIT panel reserves a child's offset on either side of its anchor") {
        for (const std::string_view offset : {"-10", "10"}) {
            CAPTURE(offset);
            paint_rig rig = {};
            const std::string child = layout_test_panel(3, std::string(R"({"anchor": 0, "position": )") +
              std::string(offset) + R"(, "size": {"mode": "FIXED", "value": 40}})");
            const auto &tree = rig.show(screen_json(layout_test_fit(child)));
            rig.frame();
            CHECK(tree.elements()[1].rect.width() == doctest::Approx(50.0f));
        }
    }

    TEST_CASE("layout - a FIT label takes its measured text and grows from its pivot when the text changes") {
        paint_rig rig = {};
        detail::element_tree &tree = rig.show(screen_json(layout_test_label(2, "a0")));
        rig.frame();

        const math::rect before = tree.elements()[1].rect;
        CHECK(before.width() == doctest::Approx(layout_test_width(rig, "a0", 20.0f)));
        CHECK(before.max.x == doctest::Approx(1910.0f));
        CHECK(before.min.y == doctest::Approx(10.0f));

        REQUIRE(tree.apply(1, detail::node_property::LABEL_TEXT, value_view::of_string("a0x.a0x")).has_value());
        rig.frame();
        const math::rect after = tree.elements()[1].rect;
        CHECK(after.width() == doctest::Approx(layout_test_width(rig, "a0x.a0x", 20.0f)));
        CHECK(after.width() > before.width());
        CHECK(after.max.x == doctest::Approx(1910.0f));
    }

    TEST_CASE("layout - a new scale measures FIT labels again at the new text size") {
        paint_rig rig = {};
        detail::element_tree &tree = rig.show(screen_json(layout_test_label(2, "a0x")));
        rig.frame(1920.0f, 1080.0f);
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(layout_test_width(rig, "a0x", 20.0f)));

        rig.frame(960.0f, 540.0f);
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(layout_test_width(rig, "a0x", 10.0f)));
        CHECK(tree.elements()[1].rect.max.x == doctest::Approx(955.0f));
    }

    TEST_CASE("layout - a steady tree is not laid out, a colour change only repaints, a text change lays out") {
        paint_rig rig = {};
        detail::element_tree &tree = rig.show(screen_json(layout_test_label(2, "a0")));
        rig.frame();
        CHECK(rig.layoutsRun == 1);
        CHECK_FALSE(tree.needs_paint());

        rig.frame();
        CHECK(rig.layoutsRun == 1);

        const value_view red = value_view::of_colour({1.0f, 0.0f, 0.0f, 1.0f});
        REQUIRE(tree.apply(1, detail::node_property::COLOUR, red).has_value());
        CHECK(tree.needs_paint());
        rig.frame();
        CHECK(rig.layoutsRun == 1);

        // An equal write changes nothing.
        REQUIRE(tree.apply(1, detail::node_property::LABEL_TEXT, value_view::of_string("a0")).has_value());
        CHECK_FALSE(tree.needs_paint());
        CHECK_FALSE(tree.needs_layout(rig.context.layout_surface(), rig.context.scale()));

        REQUIRE(tree.apply(1, detail::node_property::LABEL_TEXT, value_view::of_string("x")).has_value());
        CHECK(tree.needs_layout(rig.context.layout_surface(), rig.context.scale()));
        rig.frame();
        CHECK(rig.layoutsRun == 2);

        // A new surface lays out again.
        rig.frame(1280.0f, 720.0f);
        CHECK(rig.layoutsRun == 3);
    }

    TEST_CASE("layout - a FIT label is measured again when its family resolves") {
        paint_rig rig = {};
        rig.fonts.resolves = false;
        detail::element_tree &tree = rig.show(screen_json(layout_test_label(2, "a0x.a0x")));
        rig.frame();

        const text::font_family tofu = {};
        const f32 tofuWidth = layout_test_width(rig, "a0x.a0x", 20.0f, tofu);
        const f32 realWidth = layout_test_width(rig, "a0x.a0x", 20.0f);
        REQUIRE(tofuWidth != doctest::Approx(realWidth));
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(tofuWidth));
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 0);

        // The family finished loading: the engine drops the measures, and the label takes the family's width.
        rig.fonts.resolves = true;
        tree.invalidate_content();
        rig.frame();
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(realWidth));
        CHECK(tree.elements()[1].rect.max.x == doctest::Approx(1910.0f));
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) > 0);
    }

    TEST_CASE("layout - a layout run for another change also measures a label whose family changed") {
        paint_rig rig = {};
        rig.fonts.resolves = false;
        const std::string other = R"({"id": 3, "type": "label", "name": "Other", "text": "x", "size": 20,
            "layout": {"pivot": [0, 0], "x": {"anchor": 0, "position": 10}, "y": {"anchor": 0, "position": 50}}})";
        detail::element_tree &tree = rig.show(screen_json(layout_test_label(2, "a0x.a0x") + ", " + other));
        rig.frame();
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(layout_test_width(rig, "a0x.a0x", 20.0f, {})));

        rig.fonts.resolves = true;
        REQUIRE(tree.apply(2, detail::node_property::LABEL_TEXT, value_view::of_string("xx")).has_value());
        rig.frame();
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(layout_test_width(rig, "a0x.a0x", 20.0f)));
    }

    TEST_CASE("layout - a bound STRETCH end resizes its element alone, clamped to its start and 1") {
        paint_rig rig = {};
        const std::string bar = R"({"id": 2, "type": "panel", "name": "Fill", "layout": {
            "x": {"anchor": [0.2, 1], "insets": [0, 0]}, "y": {"anchor": [0, 1], "insets": [0, 0]}}})";
        detail::element_tree &tree = rig.show(screen_json(bar));
        rig.frame(1000.0f, 1000.0f);
        CHECK(tree.elements()[1].rect.width() == doctest::Approx(800.0f));

        const auto end_at = [&](f32 end) {
            REQUIRE(tree.apply(1, detail::node_property::ANCHOR_END_X, value_view::of_float(end)).has_value());
            rig.frame(1000.0f, 1000.0f);
            return tree.elements()[1].rect;
        };
        CHECK(end_at(0.5f).width() == doctest::Approx(300.0f));
        CHECK(end_at(3.0f).width() == doctest::Approx(800.0f));
        const math::rect closed = end_at(0.1f);
        CHECK(closed.width() == 0.0f);
        CHECK(closed.min.x == doctest::Approx(200.0f));
        CHECK(tree.elements()[0].rect.width() == doctest::Approx(1000.0f));
    }

    TEST_CASE("layout - a bound anchor moves a POINT element, and a bound start resizes a STRETCH one") {
        paint_rig rig = {};
        const std::string handle = R"({"id": 2, "type": "panel", "name": "Handle", "layout": {"pivot": [0.5, 0],
            "x": {"anchor": 0, "size": {"mode": "FIXED", "value": 100}}, "y": {"anchor": [0.2, 0.8]}}})";
        detail::element_tree &tree = rig.show(screen_json(handle));
        const auto place = [&](detail::node_property property, f32 at) {
            REQUIRE(tree.apply(1, property, value_view::of_float(at)).has_value());
            rig.frame(1000.0f, 1000.0f);
            return tree.elements()[1].rect;
        };
        const math::rect centred = place(detail::node_property::ANCHOR_X, 0.5f);
        CHECK((centred.min.x + centred.max.x) * 0.5f == doctest::Approx(500.0f));
        CHECK(centred.height() == doctest::Approx(600.0f));
        const math::rect past = place(detail::node_property::ANCHOR_X, 4.0f);
        CHECK((past.min.x + past.max.x) * 0.5f == doctest::Approx(1000.0f));

        const math::rect shorter = place(detail::node_property::ANCHOR_START_Y, 0.5f);
        CHECK(shorter.min.y == doctest::Approx(500.0f));
        CHECK(shorter.max.y == doctest::Approx(800.0f));
        // A start past the end stops there, and an end before the start at the start: the element is empty.
        const math::rect closed = place(detail::node_property::ANCHOR_START_Y, 0.9f);
        CHECK(closed.height() == 0.0f);
        CHECK(closed.min.y == doctest::Approx(800.0f));
        // No number counts as 0, so the element stays where it can be seen and pressed.
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        CHECK(place(detail::node_property::ANCHOR_START_Y, nan).min.y == doctest::Approx(0.0f));
        const math::rect lost = place(detail::node_property::ANCHOR_X, nan);
        CHECK((lost.min.x + lost.max.x) * 0.5f == doctest::Approx(0.0f));
        REQUIRE(tree.apply(1, detail::node_property::ANCHOR_START_Y, value_view::of_float(0.2f)).has_value());
        const math::rect ended = place(detail::node_property::ANCHOR_END_Y, nan);
        CHECK(ended.height() == 0.0f);
        CHECK(ended.min.y == doctest::Approx(200.0f));
    }

    TEST_CASE("element_tree - opacity and a split's ratio are kept from 0 to 1, and a font change measures again") {
        paint_rig rig = {};
        const std::string split = R"({"id": 3, "type": "split", "name": "Panes", "axis": "ROW", "opacity": 0.5,
            "ratio": 0.25, "children": [{"id": 4, "type": "panel"}, {"id": 5, "type": "panel"}]})";
        detail::element_tree &tree = rig.show(screen_json(layout_test_label(2, "a0") + ", " + split));
        rig.frame();
        const detail::element &panes = tree.elements()[2];
        CHECK(panes.opacity == 0.5f);
        CHECK(panes.splitRatio == 0.25f);

        // Opacity only repaints; the ratio lays out.
        REQUIRE(tree.apply(2, detail::node_property::OPACITY, value_view::of_float(3.0f)).has_value());
        CHECK(panes.opacity == 1.0f);
        CHECK(tree.needs_paint());
        CHECK_FALSE(tree.needs_layout(rig.context.layout_surface(), rig.context.scale()));
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        REQUIRE(tree.apply(2, detail::node_property::OPACITY, value_view::of_float(nan)).has_value());
        CHECK(panes.opacity == 0.0f);
        REQUIRE(tree.apply(2, detail::node_property::SPLIT_RATIO, value_view::of_float(-1.0f)).has_value());
        CHECK(panes.splitRatio == 0.0f);
        CHECK(tree.needs_layout(rig.context.layout_surface(), rig.context.scale()));
        rig.frame();

        const assets::asset_id face(5, 6);
        REQUIRE(tree.apply(1, detail::node_property::FONT, value_view::of_asset(face)).has_value());
        CHECK(tree.elements()[1].font == face);
        CHECK_FALSE(tree.elements()[1].contentValid);
        CHECK(tree.needs_layout(rig.context.layout_surface(), rig.context.scale()));
    }

    TEST_CASE("element_tree - each node's element has a handle that names it in its own instance only") {
        paint_rig rig = {};
        static_cast<void>(rig.show(screen_json(fixed_node(2, "button", {0.0f, 0.0f, 10.0f, 10.0f}))));
        static_cast<void>(rig.show(screen_json(fixed_node(2, "button", {0.0f, 0.0f, 10.0f, 10.0f}))));
        const detail::element_tree &first = rig.trees[0];
        const detail::element_tree &second = rig.trees[1];

        const element_handle button = first.handle_of(1);
        CHECK(button.is_valid());
        CHECK(button.instance == first.instance());
        REQUIRE(first.node_of(button).has_value());
        CHECK(first.node_of(button).value() == 1);

        CONJURE_CHECK_ERROR(second.node_of(button), ui_error::ELEMENT_NOT_ALIVE);

        element_handle forged = button;
        forged.element = (u64{1} << 32) | 99u;
        CHECK_FALSE(first.node_of(forged).has_value());
        CHECK_FALSE(first.node_of(element_handle{}).has_value());
    }
}
