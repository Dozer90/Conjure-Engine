#include "conjure/testing/doctest.h"
#include "ui_paint_support.h"

#include "conjure/ui/handles.h"
#include "conjure/ui/value.h"
#include "ui/elements/elements.h"
#include "ui/input_router.h"

#include "conjure/core/math.h"
#include "conjure/platform/button_action.h"
#include "conjure/platform/event.h"
#include "conjure/platform/mouse_button.h"

#include <array>
#include <string>

// Step 1's pointer routing (docs/design/19_ui_system.md 4.2, 14.2, D41, D97) against the hit list paint builds: the
// topmost element under the pointer decides, a label on a button runs the button, a hidden or disabled button takes
// nothing, a press on a button is consumed and its release over the same button is the click (a button hidden in
// between cancels it), and the pointer is captured exactly while it is over a button, at any surface size.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

namespace {

    using platform::button_action;

    // A red button at reference (1700, 950), 200 x 100, holding a label; a panel beside it at (1400, 950).
    [[nodiscard]] std::string input_router_test_corner(std::string_view buttonExtra = {}) {
        std::string extra = R"("colour": [1, 0, 0, 1])";
        if (!buttonExtra.empty()) {
            extra += ", ";
            extra += buttonExtra;
        }
        const std::string label = fixed_node(3, "label", {10.0f, 10.0f, 100.0f, 40.0f}, R"("text": "a0")");
        return fixed_node(2, "button", {1700.0f, 950.0f, 200.0f, 100.0f}, extra, label) + ", " +
          fixed_node(4, "panel", {1400.0f, 950.0f, 200.0f, 100.0f}, R"("colour": [0, 0, 1, 1])");
    }

    [[nodiscard]] element_handle input_router_test_button(const paint_rig &rig) {
        return rig.trees[0].handle_of(1);
    }

    [[nodiscard]] detail::route_outcome input_router_test_move(paint_rig &rig, f32 x, f32 y) {
        return rig.router.route(pointer_at(x, y));
    }
}

TEST_SUITE("ui/input_router") {

    TEST_CASE("input_router - the pointer is captured over a button, at its reference place on any surface") {
        struct surface_row {
            f32 width = 0.0f;
            f32 height = 0.0f;
            f32 scale = 0.0f;
        };
        const std::array<surface_row, 3> surfaces = {{
          {1280.0f, 720.0f, 2.0f / 3.0f},
          {1920.0f, 1080.0f, 1.0f},
          {3440.0f, 1440.0f, 4.0f / 3.0f},
        }};
        for (const surface_row &surface : surfaces) {
            CAPTURE(surface.width);
            paint_rig rig = {};
            static_cast<void>(rig.show(screen_json(input_router_test_corner())));
            rig.frame(surface.width, surface.height);
            REQUIRE(rig.context.scale() == doctest::Approx(surface.scale));
            const f32 scale = rig.context.scale();

            CHECK_FALSE(rig.router.captures_pointer());     // no pointer seen yet
            static_cast<void>(input_router_test_move(rig, 1800.0f * scale, 1000.0f * scale));
            CHECK(rig.router.captures_pointer());
            // Over the label on the button.
            static_cast<void>(input_router_test_move(rig, 1720.0f * scale, 970.0f * scale));
            CHECK(rig.router.captures_pointer());
            // The panel takes no pointer.
            static_cast<void>(input_router_test_move(rig, 1500.0f * scale, 1000.0f * scale));
            CHECK_FALSE(rig.router.captures_pointer());
            // Just left of the button.
            static_cast<void>(input_router_test_move(rig, 1690.0f * scale, 1000.0f * scale));
            CHECK_FALSE(rig.router.captures_pointer());
            static_cast<void>(input_router_test_move(rig, 1890.0f * scale, 1040.0f * scale));
            CHECK(rig.router.captures_pointer());

            const platform::event left = platform::cursor_enter_event{.entered = false};
            static_cast<void>(rig.router.route(left));
            CHECK_FALSE(rig.router.captures_pointer());
        }
    }

    TEST_CASE("input_router - a press on a button is consumed and its release over the button is the click") {
        paint_rig rig = {};
        static_cast<void>(rig.show(screen_json(input_router_test_corner())));
        rig.frame();

        CHECK_FALSE(input_router_test_move(rig, 1800.0f, 1000.0f).consumed);
        const detail::route_outcome press = rig.router.route(left_button(button_action::PRESS));
        CHECK(press.consumed);
        CHECK_FALSE(press.clicked.is_valid());
        CHECK(rig.router.pressed() == input_router_test_button(rig));

        const detail::route_outcome release = rig.router.route(left_button(button_action::RELEASE));
        CHECK_FALSE(release.consumed);
        CHECK(release.clicked == input_router_test_button(rig));
        CHECK_FALSE(rig.router.pressed().is_valid());

        // A press on the label inside the button runs the button.
        static_cast<void>(input_router_test_move(rig, 1720.0f, 970.0f));
        CHECK(rig.router.route(left_button(button_action::PRESS)).consumed);
        CHECK(rig.router.route(left_button(button_action::RELEASE)).clicked == input_router_test_button(rig));
    }

    TEST_CASE("input_router - a release off the pressed button, or after focus is lost, clicks nothing") {
        paint_rig rig = {};
        static_cast<void>(rig.show(screen_json(input_router_test_corner())));
        rig.frame();

        static_cast<void>(input_router_test_move(rig, 1800.0f, 1000.0f));
        CHECK(rig.router.route(left_button(button_action::PRESS)).consumed);
        static_cast<void>(input_router_test_move(rig, 1500.0f, 1000.0f));
        const detail::route_outcome away = rig.router.route(left_button(button_action::RELEASE));
        CHECK_FALSE(away.clicked.is_valid());
        CHECK_FALSE(away.consumed);

        // A press off the button and a release over it is no click either.
        CHECK_FALSE(rig.router.route(left_button(button_action::PRESS)).consumed);
        static_cast<void>(input_router_test_move(rig, 1800.0f, 1000.0f));
        CHECK_FALSE(rig.router.route(left_button(button_action::RELEASE)).clicked.is_valid());

        // Dragging off and back onto the pressed button before the release still clicks.
        CHECK(rig.router.route(left_button(button_action::PRESS)).consumed);
        static_cast<void>(input_router_test_move(rig, 1500.0f, 1000.0f));
        static_cast<void>(input_router_test_move(rig, 1800.0f, 1000.0f));
        CHECK(rig.router.route(left_button(button_action::RELEASE)).clicked == input_router_test_button(rig));

        CHECK(rig.router.route(left_button(button_action::PRESS)).consumed);
        static_cast<void>(rig.router.route(platform::focus_event{.focused = false}));
        CHECK_FALSE(rig.router.route(left_button(button_action::RELEASE)).clicked.is_valid());
    }

    TEST_CASE("input_router - a press whose button is hidden before the release clicks nothing") {
        paint_rig rig = {};
        detail::element_tree &tree = rig.show(screen_json(input_router_test_corner()));
        rig.frame();

        static_cast<void>(input_router_test_move(rig, 1800.0f, 1000.0f));
        CHECK(rig.router.route(left_button(button_action::PRESS)).consumed);
        REQUIRE(tree.apply(1, detail::node_property::VISIBLE, value_view::of_bool(false)).has_value());
        rig.frame();
        CHECK_FALSE(rig.router.pressed().is_valid());

        REQUIRE(tree.apply(1, detail::node_property::VISIBLE, value_view::of_bool(true)).has_value());
        rig.frame();
        const detail::route_outcome release = rig.router.route(left_button(button_action::RELEASE));
        CHECK_FALSE(release.clicked.is_valid());
        CHECK_FALSE(release.consumed);

        // A frame that keeps the button keeps its press.
        CHECK(rig.router.route(left_button(button_action::PRESS)).consumed);
        rig.frame();
        CHECK(rig.router.route(left_button(button_action::RELEASE)).clicked == input_router_test_button(rig));
    }

    TEST_CASE("input_router - other buttons and a press off every button pass through") {
        paint_rig rig = {};
        static_cast<void>(rig.show(screen_json(input_router_test_corner())));
        rig.frame();

        static_cast<void>(input_router_test_move(rig, 1800.0f, 1000.0f));
        const platform::event right = platform::mouse_button_event{
          .button = platform::mouse_button::RIGHT, .action = button_action::PRESS
        };
        CHECK_FALSE(rig.router.route(right).consumed);
        CHECK_FALSE(rig.router.pressed().is_valid());

        // Over the root panel only.
        static_cast<void>(input_router_test_move(rig, 100.0f, 100.0f));
        CHECK_FALSE(rig.router.route(left_button(button_action::PRESS)).consumed);
        CHECK_FALSE(rig.router.route(left_button(button_action::RELEASE)).clicked.is_valid());
    }

    TEST_CASE("input_router - a hidden or disabled button, or one inside a disabled button, takes no pointer") {
        for (const char *extra : {R"("visible": false)", R"("enabled": false)"}) {
            CAPTURE(extra);
            paint_rig rig = {};
            static_cast<void>(rig.show(screen_json(input_router_test_corner(extra))));
            rig.frame();
            static_cast<void>(input_router_test_move(rig, 1800.0f, 1000.0f));
            CHECK_FALSE(rig.router.captures_pointer());
            CHECK_FALSE(rig.router.route(left_button(button_action::PRESS)).consumed);
        }

        paint_rig rig = {};
        const std::string inner = fixed_node(3, "button", {0.0f, 0.0f, 50.0f, 50.0f});
        const std::string outer =
          fixed_node(2, "button", {100.0f, 100.0f, 200.0f, 200.0f}, R"("enabled": false)", inner);
        detail::element_tree &tree = rig.show(screen_json(outer));
        rig.frame();
        static_cast<void>(input_router_test_move(rig, 120.0f, 120.0f));
        CHECK_FALSE(rig.router.captures_pointer());

        REQUIRE(tree.apply(1, detail::node_property::ENABLED, value_view::of_bool(true)).has_value());
        rig.frame();
        CHECK(rig.router.captures_pointer());
    }

    TEST_CASE("input_router - the topmost element decides: a panel over a button blocks it, a later instance wins") {
        paint_rig rig = {};
        const std::string nodes = fixed_node(2, "button", {0.0f, 0.0f, 100.0f, 100.0f}) + ", " +
          fixed_node(3, "panel", {50.0f, 0.0f, 100.0f, 100.0f}, R"("colour": [0, 0, 1, 1])");
        static_cast<void>(rig.show(screen_json(nodes)));
        rig.frame();

        static_cast<void>(input_router_test_move(rig, 25.0f, 50.0f));
        CHECK(rig.router.captures_pointer());
        static_cast<void>(input_router_test_move(rig, 75.0f, 50.0f));
        CHECK_FALSE(rig.router.captures_pointer());

        static_cast<void>(rig.show(screen_json(fixed_node(2, "button", {60.0f, 0.0f, 10.0f, 10.0f}))));
        rig.frame();
        static_cast<void>(input_router_test_move(rig, 65.0f, 5.0f));
        CHECK(rig.router.route(left_button(button_action::PRESS)).consumed);
        CHECK(rig.router.pressed() == rig.trees[1].handle_of(1));
    }

    TEST_CASE("hit_list - entries are tested topmost first") {
        detail::hit_list hits = {};
        const element_handle lower = {.instance = rig_instance(0), .element = 1};
        const element_handle upper = {.instance = rig_instance(0), .element = 2};
        hits.add({.rect = {.min = {0.0f, 0.0f}, .max = {10.0f, 10.0f}}, .element = lower, .target = lower});
        hits.add({.rect = {.min = {5.0f, 5.0f}, .max = {15.0f, 15.0f}}, .element = upper});

        REQUIRE(hits.topmost_at({7.0f, 7.0f}) != nullptr);
        CHECK(hits.topmost_at({7.0f, 7.0f})->element == upper);
        CHECK(hits.topmost_at({2.0f, 2.0f})->element == lower);
        CHECK(hits.topmost_at({20.0f, 20.0f}) == nullptr);
        // The left and the upper edge belong to the rectangle, the right and the lower one do not.
        CHECK(hits.topmost_at({0.0f, 0.0f})->element == lower);
        CHECK(hits.topmost_at({5.0f, 5.0f})->element == upper);
        CHECK(hits.topmost_at({10.0f, 2.0f}) == nullptr);
        CHECK(hits.topmost_at({2.0f, 10.0f}) == nullptr);
        CHECK(hits.topmost_at({15.0f, 7.0f}) == nullptr);
        CHECK(hits.topmost_at({7.0f, 15.0f}) == nullptr);
        hits.clear();
        CHECK(hits.entries().empty());
        CHECK(hits.topmost_at({2.0f, 2.0f}) == nullptr);
    }
}
