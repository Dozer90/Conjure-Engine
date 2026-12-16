#include "conjure/testing/doctest.h"
#include "ui_paint_support.h"

#include "conjure/ui/handles.h"
#include "conjure/ui/value.h"
#include "ui/elements/elements.h"
#include "ui/layout.h"
#include "ui/model/program.h"

#include "conjure/text/text_layout.h"

#include <string>

// The element tree and step 4.7 (docs/design/19_ui_system.md 6.1, 11.1, 11.3, 11.5, 12.4): the root fills the
// surface, children place against their parent, a FIT label takes its measured text and grows from its pivot, a bound
// STRETCH end moves its element only, and a tree with no change is not laid out at all.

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
