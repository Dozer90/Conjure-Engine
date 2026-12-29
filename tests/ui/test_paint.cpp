#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "ui_paint_support.h"

#include "conjure/ui/draw_data.h"
#include "conjure/ui/value.h"
#include "ui/elements/elements.h"
#include "ui/paint.h"

#include "conjure/core/log.h"
#include "conjure/text/glyph_pool.h"
#include "conjure/text/text_layout.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

// Step 4.8 (docs/design/19_ui_system.md 13.1, 12.1.7, 12.1.8, 11.3, 21.5): boxes, images and DYNAMIC text into
// ui::draw_data in tree order on whole pixels, adjacent quads merged; a glyph asked for in a frame is drawn in that
// frame, and a write before step 4 shows in that frame's paint (acceptance 19's paint half); a glyph the font lacks,
// the rasteriser refuses or the full pool turns away draws the tofu box as solid quads; past the frame's rasterise
// budget a glyph draws scaled from a cached size; small text is keyed by its pen's quarter pixel; glyphs outside the
// surface are never looked up; a steady frame allocates nothing.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

namespace {

    constexpr math::vec4 PAINT_TEST_RED = {1.0f, 0.0f, 0.0f, 1.0f};

    detail::element_tree &paint_test_button(paint_rig &rig, std::string_view extra) {
        auto &tree = rig.show(screen_json(fixed_node(2, "button", {10.0f, 20.0f, 100.0f, 50.0f}, extra)));
        rig.frame();
        return tree;
    }

    // Repaint the laid-out tree with the targets the router and navigation would supply.
    void paint_test_controls(paint_rig &rig, const detail::control_targets &controls) {
        const detail::paint_frame frame = {.surface = rig.context.surface(), .controls = controls};
        const detail::paint_services services = {.layouts = &rig.layouts, .pool = &rig.pool, .fonts = &rig.fonts};
        rig.painter.paint(rig.presented, frame, services, rig.out, rig.router.hits());
    }

    void paint_test_rgb(u32 packed, u32 rgb) {
        const auto near_channel = [](u32 actual, u32 expected) {
            return std::abs(static_cast<i32>(actual & 255u) - static_cast<i32>(expected & 255u)) <= 2;
        };
        CHECK(near_channel(packed, rgb >> 16));
        CHECK(near_channel(packed >> 8, rgb >> 8));
        CHECK(near_channel(packed >> 16, rgb));
        CHECK((packed >> 24) == 255u);
    }

    [[nodiscard]] std::string paint_test_label(
      u32 id,
      std::string_view text,
      f32 size,
      math::vec2 position = {10.0f, 10.0f}
    ) {
        return "{\"id\": " + std::to_string(id) + R"(, "type": "label", "name": "L)" + std::to_string(id) +
          R"(", "text": ")" + std::string(text) + R"(", "size": )" + std::to_string(size) +
          R"(, "layout": {"pivot": [0, 0], "x": {"anchor": 0, "position": )" + std::to_string(position.x) +
          R"(}, "y": {"anchor": 0, "position": )" + std::to_string(position.y) + "}}}";
    }

    // Every quad of the coverage commands has the size of its page rectangle: glyphs are drawn at their pixel size.
    void paint_test_check_glyph_quads(const paint_rig &rig) {
        for (const draw_command &command : rig.commands_of(draw_material::COVERAGE_TEXT)) {
            CHECK(command.glyphs.from == glyph_page_ref::source::DYNAMIC_POOL);
            for (u32 index = command.firstIndex; index < command.firstIndex + command.indexCount; index += 6) {
                const math::rect quad = rig.quad_rect(index);
                const math::rect uv = rig.quad_uv(index);
                CHECK(quad.width() == doctest::Approx(uv.width() * static_cast<f32>(text::GLYPH_POOL_PAGE_SIZE)));
                CHECK(quad.height() == doctest::Approx(uv.height() * static_cast<f32>(text::GLYPH_POOL_PAGE_SIZE)));
            }
        }
    }

    // One coverage quad: where it is drawn and the page rectangle it samples.
    struct paint_test_glyph_quad {
        math::rect rect = {};
        math::rect uv = {};
    };

    [[nodiscard]] std::vector<paint_test_glyph_quad> paint_test_glyph_quads(const paint_rig &rig) {
        std::vector<paint_test_glyph_quad> quads = {};
        for (const draw_command &command : rig.commands_of(draw_material::COVERAGE_TEXT)) {
            for (u32 index = command.firstIndex; index < command.firstIndex + command.indexCount; index += 6) {
                quads.push_back({.rect = rig.quad_rect(index), .uv = rig.quad_uv(index)});
            }
        }
        return quads;
    }

    // The pixel row a label's glyphs stand on: its snapped top plus the line's baseline.
    [[nodiscard]] f32 paint_test_baseline(
      paint_rig &rig,
      const detail::element &label,
      std::string_view text,
      f32 size
    ) {
        const core::result<text::text_metrics> metrics =
          text::measure(rig.layouts, {.text = text, .style = {.family = rig.fonts.family, .sizePx = size}});
        REQUIRE(metrics.has_value());
        return std::round(std::round(label.rect.min.y) + metrics.value().baseline);
    }

    // The placement the pool holds for a label's 'index'-th glyph at 'size' and 'phase' (cached this frame).
    [[nodiscard]] text::glyph_placement paint_test_cached(
      paint_rig &rig,
      std::string_view text,
      f32 size,
      usize index,
      u8 phase
    ) {
        const core::result<text::laid_out_text> laid =
          text::layout(rig.layouts, {.text = text, .style = {.family = rig.fonts.family, .sizePx = size}});
        REQUIRE(laid.has_value());
        const text::glyph_key key = {
          .family = rig.fonts.family.identity(),
          .sizeQuarterPx = static_cast<u16>(std::lround(size * 4.0f)),
          .glyph = laid.value().glyphs[index].glyph,
          .phase = phase,
        };
        const text::glyph_lookup found = rig.pool.lookup(rig.fonts.family, key);
        REQUIRE(found.status == text::glyph_lookup_status::CACHED);
        return found.placement;
    }

    // The pen of a label's 'index'-th glyph from the label's left edge.
    [[nodiscard]] f32 paint_test_pen(paint_rig &rig, std::string_view text, f32 size, usize index) {
        const core::result<text::laid_out_text> laid =
          text::layout(rig.layouts, {.text = text, .style = {.family = rig.fonts.family, .sizePx = size}});
        REQUIRE(laid.has_value());
        return laid.value().glyphs[index].penX;
    }
}

TEST_SUITE("ui/paint") {

    TEST_CASE("paint - a light grey button brightens on hover and presses over selection and focus") {
        paint_rig rig = {};
        auto &tree = paint_test_button(rig, R"("colour":[0.7,0.7,0.7,1])");
        const auto button = tree.handle_of(1);
        REQUIRE(rig.out.vertices.size() == 4);
        paint_test_rgb(rig.out.vertices[0].colour, 0xdadadau);

        paint_test_controls(rig, {.hovered = button});
        REQUIRE(rig.out.vertices.size() == 20);
        paint_test_rgb(rig.out.vertices[0].colour, 0xffffffu);
        paint_test_rgb(rig.out.vertices[4].colour, 0x8eaecau);

        tree.elements()[1].selected = true;
        paint_test_controls(rig, {.hovered = button, .focused = {{button}}});
        REQUIRE(rig.out.vertices.size() == 20);       // the ring remains, the hover border does not
        paint_test_rgb(rig.out.vertices[0].colour, 0xc8d9eeu);
        CHECK(rig.out.vertices[4].colour == 0xff000000u);

        paint_test_controls(rig, {.focused = {{button}}, .held = {{button}}});
        REQUIRE(rig.out.vertices.size() == 20);
        paint_test_rgb(rig.out.vertices[0].colour, 0xc6c6c6u);
        CHECK(rig.out.vertices[4].colour == 0xff000000u);
        tree.elements()[1].selected = false;
        paint_test_controls(rig, {.hovered = button, .pressed = button});
        REQUIRE(rig.out.vertices.size() == 4);
        paint_test_rgb(rig.out.vertices[0].colour, 0xc6c6c6u);
    }

    TEST_CASE("paint - a light colour keeps its hue and alpha under an opacity-only hover") {
        paint_rig rig = {};
        // Green carries the most weight. The average of the channels here is below half.
        auto &tree = paint_test_button(rig, R"("colour":[0.2,0.8,0.4,0.5],"states":{"hovered":{"opacity":0.5}})");
        paint_test_controls(rig, {.hovered = tree.handle_of(1)});
        REQUIRE(rig.out.vertices.size() == 20);
        CHECK(rig.out.vertices[0].colour == pack_display_colour({0.25f, 1.0f, 0.5f, 0.25f}));
        CHECK(rig.out.vertices[4].colour == pack_display_colour({0.270f, 0.423f, 0.591f, 0.25f}));

        tree.elements()[1].selected = true;
        paint_test_controls(rig, {});
        REQUIRE(rig.out.vertices.size() == 4);
        const math::vec4 brighter = {0.2165f, 0.866f, 0.433f, 0.5f};
        const auto tint = math::vec4(0.15f, 0.5f, 1.0f, 0.5f);
        CHECK(rig.out.vertices[0].colour == pack_display_colour(brighter + (tint - brighter) * 0.35f));
    }

    TEST_CASE("paint - half luminance is light and a button just below it keeps the darker defaults") {
        paint_rig rig = {};
        auto &tree = paint_test_button(rig, R"("colour":[0.5,0.5,0.5,1])");
        const auto button = tree.handle_of(1);
        paint_test_controls(rig, {.hovered = button});
        REQUIRE(rig.out.vertices.size() == 20);
        CHECK(rig.out.vertices[0].colour == 0xffffffffu);

        const math::vec4 base = {0.4999f, 0.4999f, 0.4999f, 1.0f};
        REQUIRE(tree.apply(1, detail::node_property::COLOUR, value_view::of_colour(base)).has_value());
        paint_test_controls(rig, {.hovered = button});
        REQUIRE(rig.out.vertices.size() == 4);
        CHECK(rig.out.vertices[0].colour == pack_display_colour(base + (math::vec4(1.0f) - base) * 0.18f));
        paint_test_controls(rig, {.focused = {{button}}});
        REQUIRE(rig.out.vertices.size() == 20);
        CHECK(rig.out.vertices[0].colour == pack_display_colour(base));
        CHECK(rig.out.vertices[4].colour == 0xff000000u);
        paint_test_controls(rig, {.pressed = button});
        REQUIRE(rig.out.vertices.size() == 4);
        CHECK(rig.out.vertices[0].colour == pack_display_colour(base * math::vec4(0.67f, 0.67f, 0.67f, 1.0f)));
        tree.elements()[1].selected = true;
        paint_test_controls(rig, {});
        REQUIRE(rig.out.vertices.size() == 4);
        const auto tint = math::vec4(0.15f, 0.5f, 1.0f, 1.0f);
        CHECK(rig.out.vertices[0].colour == pack_display_colour(base + (tint - base) * 0.35f));
    }

    TEST_CASE("paint - focus draws the ring over the light border with the same transform and clip") {
        paint_rig rig = {};
        const auto child = fixed_node(
          3, "button", {10.0f, 10.0f, 60.0f, 30.0f}, R"("colour":[0.7,0.7,0.7,1],"renderTransform":{"scale":[2,2]})"
        );
        const auto panel = fixed_node(2, "panel", {20.0f, 40.0f, 110.0f, 80.0f}, R"("clip":true)", child);
        auto &tree = rig.show(screen_json(panel));
        rig.frame();
        REQUIRE(rig.router.hits().entries().size() == 3);
        const auto button = tree.handle_of(2);
        const auto hit = rig.router.hits().entries().back().rect;
        const auto layout = tree.elements()[2].rect;
        const detail::control_targets keys = {.focused = {{button}}};
        paint_test_controls(rig, keys);
        CONJURE_CHECK_NO_ALLOCATIONS(paint_test_controls(rig, keys));
        REQUIRE(rig.out.commands.size() == 1);
        CHECK(rig.out.commands[0].clip == math::rect{.min = {20.0f, 40.0f}, .max = {130.0f, 120.0f}});
        REQUIRE(rig.quads_of(draw_material::SOLID) == 9);
        CHECK(rig.out.vertices[0].colour == 0xffffffffu);
        CHECK(rig.quad_rect(0) == math::rect{.min = {30.0f, 50.0f}, .max = {150.0f, 110.0f}});
        // At twice the size the outer four pixels carry the ring and two more show the border.
        CHECK(rig.quad_rect(6) == math::rect{.min = {30.0f, 50.0f}, .max = {150.0f, 56.0f}});
        CHECK(rig.quad_rect(18) == math::rect{.min = {30.0f, 56.0f}, .max = {36.0f, 104.0f}});
        CHECK(rig.quad_rect(30) == math::rect{.min = {30.0f, 50.0f}, .max = {150.0f, 54.0f}});
        paint_test_rgb(rig.out.vertices[4].colour, 0x8eaecau);
        CHECK(rig.out.vertices[20].colour == 0xff000000u);
        CHECK(tree.elements()[2].rect == layout);
        REQUIRE(rig.router.hits().entries().size() == 3);
        CHECK(rig.router.hits().entries().back().rect == hit);

        paint_test_controls(rig, {.hovered = button, .focused = {{button}}});
        REQUIRE(rig.quads_of(draw_material::SOLID) == 9);
        CHECK(rig.out.vertices[20].colour == 0xff000000u);
    }

    TEST_CASE("paint - a focused state fill beats hover without adding a default border") {
        paint_rig rig = {};
        auto &tree = paint_test_button(rig, R"("colour":[0.7,0.7,0.7,1],"states":{
          "hovered":{"fill":"#ffff00"},"focused":{"fill":"#00ff00","outline":"#123456"}})");
        const auto button = tree.handle_of(1);
        paint_test_controls(rig, {.hovered = button});
        REQUIRE(rig.out.vertices.size() == 4);
        CHECK(rig.out.vertices[0].colour == 0xff00ffffu);
        paint_test_controls(rig, {.hovered = button, .focused = {{button}}});
        REQUIRE(rig.out.vertices.size() == 20);
        CHECK(rig.out.vertices[0].colour == 0xff00ff00u);
        CHECK(rig.out.vertices[4].colour == 0xff563412u);
    }

    TEST_CASE("paint - a bound light fill keeps its value and has no hover border") {
        paint_rig rig = {};
        std::string source = R"({"format":"conjure.ui","version":1,"kind":"SCREEN","nextNodeId":3,
          "nextMemberId":2,"contract":{"name":"Menu","properties":[
          {"id":1,"name":"Tint","kind":"COLOUR","default":[0.8,0.6,0.2,1]}]},
          "root":{"id":1,"type":"panel","children":[)";
        source += fixed_node(2, "button", {10.0f, 20.0f, 100.0f, 50.0f});
        source += R"(]},"bindings":[{"node":2,"prop":"colour","source":"Tint"}]})";
        auto &tree = rig.show(source);
        const math::vec4 bound = {0.8f, 0.6f, 0.2f, 1.0f};
        REQUIRE(tree.apply(1, detail::node_property::COLOUR, value_view::of_colour(bound)).has_value());
        rig.frame();
        paint_test_controls(rig, {.hovered = tree.handle_of(1)});
        REQUIRE(rig.out.vertices.size() == 4);
        CHECK(rig.out.vertices[0].colour == pack_display_colour(bound));
    }

    TEST_CASE("paint - transparent and disabled light buttons draw no hover border") {
        paint_rig rig = {};
        auto &tree = paint_test_button(rig, R"("colour":[1,1,1,0])");
        const auto button = tree.handle_of(1);
        paint_test_controls(rig, {.hovered = button});
        CHECK(rig.out.vertices.empty());
        REQUIRE(tree.apply(1, detail::node_property::COLOUR, value_view::of_colour(math::vec4(1.0f))).has_value());
        REQUIRE(tree.apply(1, detail::node_property::ENABLED, value_view::of_bool(false)).has_value());
        paint_test_controls(rig, {.hovered = button, .focused = {{button}}});
        REQUIRE(rig.out.vertices.size() == 4);
        CHECK(rig.out.vertices[0].colour == 0x80ffffffu);
    }

    TEST_CASE("paint - a slider with a light track keeps its track and thumb on hover") {
        paint_rig rig = {};
        const auto slider = fixed_node(
          2, "slider", {0.0f, 0.0f, 100.0f, 20.0f}, R"("colour":[0.5,0.5,0.5,1],"value":0.5)"
        );
        auto &tree = rig.show(screen_json(slider));
        rig.frame();
        paint_test_controls(rig, {.hovered = tree.handle_of(1)});
        REQUIRE(rig.out.vertices.size() == 12);
        CHECK(rig.out.vertices[4].colour == pack_display_colour({0.59f, 0.59f, 0.59f, 1.0f}));
        CHECK(rig.out.vertices[8].colour == 0xffffffffu);
    }

    TEST_CASE("paint - a box's fill is one SOLID quad on whole pixels and a transparent box draws nothing") {
        paint_rig rig = {};
        static_cast<void>(rig.show(screen_json(fixed_node(2, "panel", {10.4f, 20.6f, 100.0f, 50.0f},
                                                          R"("colour": [1, 0, 0, 1])"))));
        rig.frame();

        CHECK(rig.out.viewport == math::urect{.x = 0, .y = 0, .width = 1920, .height = 1080});
        REQUIRE(rig.out.commands.size() == 1);
        const draw_command &fill = rig.out.commands[0];
        CHECK(fill.material == draw_material::SOLID);
        CHECK(fill.indexCount == 6);
        CHECK(fill.clip == math::rect{.min = {0.0f, 0.0f}, .max = {1920.0f, 1080.0f}});
        CHECK(rig.quad_rect(0) == math::rect{.min = {10.0f, 21.0f}, .max = {110.0f, 71.0f}});
        CHECK(rig.out.vertices[0].colour == pack_display_colour(PAINT_TEST_RED));
        CHECK(rig.out.vertices.size() == 4);
    }

    TEST_CASE("paint - an image draws its texture in its tint, and white without an image") {
        paint_rig rig = {};
        const std::string bar = R"("image": "assets://ui/bar.png")";
        const std::string nodes = fixed_node(2, "image", {0.0f, 0.0f, 64.0f, 32.0f}, bar) + ", " +
          fixed_node(3, "image", {100.0f, 0.0f, 64.0f, 32.0f});
        static_cast<void>(rig.show(screen_json(nodes)));
        rig.frame();

        REQUIRE(rig.out.commands.size() == 2);
        CHECK(rig.out.commands[0].material == draw_material::IMAGE);
        CHECK(rig.out.commands[0].texture == BAR_ID);
        CHECK(rig.quad_uv(0) == math::rect{.min = {0.0f, 0.0f}, .max = {1.0f, 1.0f}});
        CHECK(rig.out.commands[1].material == draw_material::SOLID);
        CHECK(rig.out.vertices[4].colour == pack_display_colour({1.0f, 1.0f, 1.0f, 1.0f}));
    }

    TEST_CASE("paint - paint follows tree order and merges adjacent quads of one material") {
        paint_rig rig = {};
        const std::string red = R"("colour": [1, 0, 0, 1])";
        const std::string nodes = fixed_node(2, "panel", {0.0f, 0.0f, 10.0f, 10.0f}, red,
                                             fixed_node(3, "button", {5.0f, 5.0f, 10.0f, 10.0f}, red)) +
          ", " + fixed_node(4, "image", {50.0f, 0.0f, 10.0f, 10.0f}, R"("image": "assets://ui/bar.png")") + ", " +
          fixed_node(5, "panel", {80.0f, 0.0f, 10.0f, 10.0f}, red);
        static_cast<void>(rig.show(screen_json(nodes)));
        rig.frame();

        REQUIRE(rig.out.commands.size() == 3);
        CHECK(rig.out.commands[0].material == draw_material::SOLID);
        CHECK(rig.out.commands[0].indexCount == 12);
        CHECK(rig.quad_rect(6) == math::rect{.min = {5.0f, 5.0f}, .max = {15.0f, 15.0f}});
        CHECK(rig.out.commands[1].material == draw_material::IMAGE);
        CHECK(rig.out.commands[2].material == draw_material::SOLID);
        CHECK(rig.out.commands[2].firstIndex == 18);
    }

    TEST_CASE("paint - a label's glyphs are rasterised and drawn in the frame that first asks for them") {
        paint_rig rig = {};
        detail::element_tree &tree = rig.show(screen_json(paint_test_label(2, "a0x", 20.0f)));
        rig.frame();

        CHECK(rig.pool.stats().glyphsRasterised == 3);
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 3);
        paint_test_check_glyph_quads(rig);

        // Each glyph sits on the line: its top above the label's bottom, its left at or after the label's left.
        const math::rect box = tree.elements()[1].rect;
        const std::vector<draw_command> textCommands = rig.commands_of(draw_material::COVERAGE_TEXT);
        REQUIRE_FALSE(textCommands.empty());
        const draw_command text = textCommands[0];
        for (u32 index = text.firstIndex; index < text.firstIndex + text.indexCount; index += 6) {
            const math::rect glyph = rig.quad_rect(index);
            CHECK(glyph.min.x >= box.min.x);
            CHECK(glyph.min.y >= box.min.y);
            CHECK(glyph.min.y < box.max.y);
        }

        // A write before step 4 shows in that frame's paint; cached glyphs are not rasterised again.
        REQUIRE(tree.apply(1, detail::node_property::LABEL_TEXT, value_view::of_string("x.a0x")).has_value());
        rig.frame();
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 5);
        CHECK(rig.pool.stats().glyphsRasterised == 4);
        paint_test_check_glyph_quads(rig);
    }

    TEST_CASE("paint - a label laid out 0 pixels wide or less draws nothing and asks the pool for nothing") {
        // On the 1920-pixel surface: a FIXED width of 0, a STRETCH whose insets meet, and a STRETCH whose insets cross.
        const std::string fixed = R"({"id": 2, "type": "label", "name": "Fixed", "text": "a0x", "size": 20,
          "layout": {"pivot": [0, 0], "x": {"anchor": 0, "position": 10, "size": {"mode": "FIXED", "value": 0}},
          "y": {"anchor": 0, "position": 10}}})";
        const std::string collapsed = R"({"id": 3, "type": "label", "name": "Collapsed", "text": "a0x", "size": 20,
          "layout": {"pivot": [0, 0], "x": {"anchor": [0, 1], "insets": [960, 960]},
          "y": {"anchor": 0, "position": 40}}})";
        const std::string crossed = R"({"id": 4, "type": "label", "name": "Crossed", "text": "a0x", "size": 20,
          "layout": {"pivot": [0, 0], "x": {"anchor": [0, 1], "insets": [1000, 1000]},
          "y": {"anchor": 0, "position": 70}}})";
        paint_rig rig = {};
        detail::element_tree &tree = rig.show(screen_json(fixed + ", " + collapsed + ", " + crossed));
        rig.frame();

        REQUIRE(tree.elements().size() == 4);
        CHECK(tree.elements()[1].rect.width() == 0.0f);
        CHECK(tree.elements()[2].rect.width() == 0.0f);
        CHECK(tree.elements()[3].rect.width() == 0.0f);    // layout keeps a crossed stretch at 0 wide
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 0);
        CHECK(rig.quads_of(draw_material::SOLID) == 0);
        CHECK(rig.pool.stats().glyphsRasterised == 0);
        CHECK(rig.pool.stats().glyphsCached == 0);
    }

    TEST_CASE("paint - text that fits its label keeps its last character wherever the label is and at any scale") {
        // Four boxes of one em fill 64 units exactly. Snapped to pixels the label can be narrower than its text.
        paint_rig rig = {};
        rig.fonts.resolves = false;
        constexpr u32 LABELS = 40;
        std::string children = {};
        for (u32 index = 0; index < LABELS; ++index) {
            const math::vec4 place = {104.0f + static_cast<f32>(index), 20.0f * static_cast<f32>(index), 64.0f, 20.0f};
            children += index == 0 ? "" : ", ";
            children += fixed_node(2 + index, "label", place, R"("text": "aaaa", "size": 16)");
        }
        rig.show(screen_json(children));
        for (const math::vec2 surface : {math::vec2(1920.0f, 1080.0f), math::vec2(1366.0f, 768.0f)}) {
            CAPTURE(surface.y);
            rig.frame(surface.x, surface.y);
            CHECK(rig.context.scale() == doctest::Approx(surface.y / 1080.0f));
            CHECK(rig.quads_of(draw_material::SOLID) == LABELS * 4 * 4);
        }

        // A label that is too narrow is still cut at the last character that fits.
        rig.trees.clear();
        rig.show(screen_json(fixed_node(2, "label", {104.0f, 0.0f, 63.0f, 20.0f}, R"("text": "aaaa", "size": 16)")));
        rig.frame(1366.0f, 768.0f);
        CHECK(rig.quads_of(draw_material::SOLID) == 3 * 4);
    }

    TEST_CASE("paint - a missing character and a refused glyph draw the tofu box as solid quads, and a space nothing") {
        paint_rig rig = {};
        conjure::testing::log_capture logs = {};
        static_cast<void>(rig.show(screen_json(paint_test_label(2, "a Z!", 20.0f))));
        rig.frame();

        // 'a' from the pool; ' ' is empty; 'Z' is not in the font, and '!' is refused by the rasteriser: a box of four
        // sides for each.
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 1);
        CHECK(rig.quads_of(draw_material::SOLID) == 8);
        for (const draw_command &command : rig.commands_of(draw_material::SOLID)) {
            for (u32 index = command.firstIndex; index < command.firstIndex + command.indexCount; index += 6) {
                CHECK(rig.out.vertices[rig.out.indices[index]].colour == pack_display_colour({1.0f, 1.0f, 1.0f, 1.0f}));
            }
        }
    }

    TEST_CASE("paint - a label whose family does not resolve draws tofu boxes and asks the pool for nothing") {
        paint_rig rig = {};
        rig.fonts.resolves = false;
        static_cast<void>(rig.show(screen_json(paint_test_label(2, "a0x", 20.0f))));
        rig.frame();

        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 0);
        CHECK(rig.quads_of(draw_material::SOLID) == 12);
        CHECK(rig.pool.stats().glyphsRasterised == 0);
    }

    TEST_CASE("paint - a glyph the full pool turns away draws the tofu box in the same frame") {
        text::glyph_pool_desc desc = {};
        desc.pages = 1;
        paint_rig rig(desc);
        conjure::testing::log_capture logs = {};

        // At 600 px one fake glyph fills a page and the pool grows to four; the label asks for eight distinct ones.
        static_cast<void>(rig.show(screen_json(paint_test_label(2, "a0x.-=<>", 600.0f, {0.0f, 0.0f}))));
        rig.frame();

        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 4);
        CHECK(rig.quads_of(draw_material::SOLID) == 4 * 4);
        CHECK(rig.pool.stats().fullPoolTofu == 4);
        CHECK(logs.contains(core::log_level::WARN, "ui.text.dynamic_pool_pages"));
        paint_test_check_glyph_quads(rig);
    }

    TEST_CASE("paint - a title whose letters are larger than a glyph page draws them, not tofu boxes") {
        paint_rig rig = {};
        // 400 px, twice as large in a window of 3840 x 2160: the fake's image of such a glyph is 600 px high.
        static_cast<void>(rig.show(screen_json(paint_test_label(2, "a0", 400.0f, {0.0f, 0.0f}))));
        rig.frame(3840.0f, 2160.0f);

        CHECK(rig.quads_of(draw_material::SOLID) == 0);
        REQUIRE(rig.quads_of(draw_material::COVERAGE_TEXT) == 2);
        for (const paint_test_glyph_quad &quad : paint_test_glyph_quads(rig)) {
            CHECK(quad.rect.height() == doctest::Approx(600.0f));
        }
    }

    TEST_CASE("paint - past the frame's rasterise budget a glyph draws scaled from its nearest cached size") {
        text::glyph_pool_desc desc = {};
        desc.rasterisePerFrame = 1;
        paint_rig rig(desc);
        detail::element_tree &tree = rig.show(screen_json(paint_test_label(2, "a0x", 20.0f)));
        rig.frame(1920.0f, 1080.0f);
        const std::vector<paint_test_glyph_quad> cached = paint_test_glyph_quads(rig);
        REQUIRE(cached.size() == 3);
        const f32 cachedBaseline = paint_test_baseline(rig, tree.elements()[1], "a0x", 20.0f);

        // At 960 x 540 the label is 10 px: the budget rasterises one glyph, the other two draw from their 20 px
        // placements at half size, bearing included.
        const u64 fallbacksBefore = rig.pool.stats().budgetFallbacks;
        rig.frame(960.0f, 540.0f);
        CHECK(rig.pool.stats().budgetFallbacks - fallbacksBefore == 2);
        const f32 baseline = paint_test_baseline(rig, tree.elements()[1], "a0x", 10.0f);
        constexpr f32 PAGE = static_cast<f32>(text::GLYPH_POOL_PAGE_SIZE);
        u32 scaled = 0;
        for (const paint_test_glyph_quad &quad : paint_test_glyph_quads(rig)) {
            const paint_test_glyph_quad *from = nullptr;
            for (const paint_test_glyph_quad &candidate : cached) {
                from = candidate.uv == quad.uv ? &candidate : from;
            }
            if (from == nullptr) {
                CHECK(quad.rect.width() == doctest::Approx(quad.uv.width() * PAGE));
                CHECK(quad.rect.height() == doctest::Approx(quad.uv.height() * PAGE));
                continue;
            }
            ++scaled;
            CHECK(quad.rect.width() == doctest::Approx(from->rect.width() * 0.5f));
            CHECK(quad.rect.height() == doctest::Approx(from->rect.height() * 0.5f));
            CHECK(baseline - quad.rect.min.y == doctest::Approx((cachedBaseline - from->rect.min.y) * 0.5f));
        }
        CHECK(scaled == 2);
    }

    TEST_CASE("paint - below the family's subpixel size a glyph is keyed by its pen's quarter pixel") {
        // At 21 px the cell's advance is fractional, so the second glyph's pen falls between pixels.
        paint_rig rig = {};
        static_cast<void>(rig.show(screen_json(paint_test_label(2, "aa", 21.0f))));
        rig.frame();
        const f32 pen = 10.0f + paint_test_pen(rig, "aa", 21.0f, 1);
        const f32 fraction = pen - std::floor(pen);
        REQUIRE(fraction >= 0.125f);
        REQUIRE(fraction < 0.875f);
        const u8 phase = static_cast<u8>(std::lround(fraction * 4.0f));

        CHECK(rig.pool.stats().glyphsRasterised == 2);
        const std::vector<paint_test_glyph_quad> quads = paint_test_glyph_quads(rig);
        REQUIRE(quads.size() == 2);
        const text::glyph_placement first = paint_test_cached(rig, "aa", 21.0f, 0, 0);
        const text::glyph_placement second = paint_test_cached(rig, "aa", 21.0f, 1, phase);
        CHECK(first != second);
        CHECK(quads[0].rect.min.x == doctest::Approx(10.0f + static_cast<f32>(first.bearingX)));
        CHECK(quads[1].rect.min.x == doctest::Approx(std::floor(pen) + static_cast<f32>(second.bearingX)));

        // At or above the threshold one phase serves every pen.
        paint_rig large = {};
        static_cast<void>(large.show(screen_json(paint_test_label(2, "aa", 26.0f))));
        large.frame();
        const f32 largePen = paint_test_pen(large, "aa", 26.0f, 1);
        REQUIRE(largePen != std::floor(largePen));
        CHECK(large.pool.stats().glyphsRasterised == 1);
    }

    TEST_CASE("paint - only the glyphs a 64 KiB label shows on the surface are looked up") {
        paint_rig rig = {};
        detail::element_tree &tree = rig.show(screen_json(paint_test_label(2, "a", 20.0f, {-20000.0f, 10.0f})));
        std::string scrolled = {};
        while (scrolled.size() < 64u * 1024u) {
            scrolled += "a0x.";
        }
        REQUIRE(tree.apply(1, detail::node_property::LABEL_TEXT, value_view::of_string(scrolled)).has_value());
        rig.frame();

        // The cell is 12 pixels at 20 px, so 1920 pixels show 160 glyphs; a few more may overhang the edges.
        const u32 drawn = rig.quads_of(draw_material::COVERAGE_TEXT);
        CHECK(drawn >= 160);
        CHECK(drawn <= 166);
        CHECK(rig.pool.stats().glyphsRasterised <= 16);
        for (const draw_command &command : rig.commands_of(draw_material::COVERAGE_TEXT)) {
            for (u32 index = command.firstIndex; index < command.firstIndex + command.indexCount; index += 6) {
                const math::rect glyph = rig.quad_rect(index);
                CHECK(glyph.max.x > -24.0f);
                CHECK(glyph.min.x < 1944.0f);
            }
        }
    }

    TEST_CASE("paint - a hidden element and its children draw nothing and take no pointer") {
        paint_rig rig = {};
        const std::string red = R"("colour": [1, 0, 0, 1])";
        const std::string hidden = red + R"(, "visible": false)";
        const std::string nodes = fixed_node(2, "panel", {0.0f, 0.0f, 100.0f, 100.0f}, hidden,
                                             fixed_node(3, "button", {0.0f, 0.0f, 10.0f, 10.0f}, red)) +
          ", " + fixed_node(4, "panel", {200.0f, 0.0f, 10.0f, 10.0f}, red);
        detail::element_tree &tree = rig.show(screen_json(nodes));
        rig.frame();

        CHECK(rig.quads_of(draw_material::SOLID) == 1);
        CHECK(rig.router.hits().entries().size() == 2);       // the root and the shown panel

        REQUIRE(tree.apply(1, detail::node_property::VISIBLE, value_view::of_bool(true)).has_value());
        rig.frame();
        CHECK(rig.quads_of(draw_material::SOLID) == 3);
        CHECK(rig.router.hits().entries().size() == 4);
    }

    TEST_CASE("paint - opacity multiplies down the tree into the alpha of what is drawn, and changes no hit") {
        paint_rig rig = {};
        const std::string inner = fixed_node(3, "button", {0.0f, 0.0f, 50.0f, 50.0f}, R"("colour": [0, 1, 0, 0.5])");
        const std::string picture =
          fixed_node(6, "image", {60.0f, 0.0f, 20.0f, 20.0f}, R"("image": "assets://ui/bar.png")");
        const std::string frame = fixed_node(
          7, "image", {60.0f, 40.0f, 30.0f, 30.0f}, R"("image": "assets://ui/bar.png", "slice": [5, 5, 5, 5])"
        );
        const std::string outer = fixed_node(
          2, "panel", {0.0f, 0.0f, 100.0f, 100.0f}, R"("colour": [1, 0, 0, 1], "opacity": 0.5)",
          inner + ", " + paint_test_label(4, "a0", 20.0f) + ", " + picture + ", " + frame
        );
        rig.images.known = {{BAR_ID, {.width = 40, .height = 20}}};
        const std::string beside = fixed_node(5, "image", {200.0f, 0.0f, 10.0f, 10.0f});
        detail::element_tree &tree = rig.show(screen_json(outer + ", " + beside));
        rig.frame();
        const auto alphas = [&rig](draw_material material) {
            std::vector<u32> found = {};
            for (const draw_command &command : rig.commands_of(material)) {
                for (u32 index = command.firstIndex; index < command.firstIndex + command.indexCount; index += 6) {
                    found.push_back(rig.out.vertices[rig.out.indices[index]].colour >> 24);
                }
            }
            return found;
        };
        CHECK(alphas(draw_material::SOLID) == std::vector<u32>{128, 64, 255});
        CHECK(alphas(draw_material::IMAGE) == std::vector<u32>(10, 128));       // a whole one and nine parts
        const std::vector<u32> glyphs = alphas(draw_material::COVERAGE_TEXT);
        REQUIRE_FALSE(glyphs.empty());
        CHECK(std::all_of(glyphs.begin(), glyphs.end(), [](u32 alpha) { return alpha == 128; }));

        // A change paints and lays nothing out. At 0 nothing of the subtree is drawn or asked of the pool, and the
        // button still takes the pointer: an element is out of the way when it is hidden.
        const u32 layouts = rig.layoutsRun;
        REQUIRE(tree.apply(1, detail::node_property::OPACITY, value_view::of_float(0.0f)).has_value());
        REQUIRE(tree.apply(3, detail::node_property::LABEL_TEXT, value_view::of_string("x.x")).has_value());
        const u64 rasterised = rig.pool.stats().glyphsRasterised;
        rig.frame();
        CHECK(rig.layoutsRun == layouts + 1);           // the text's
        CHECK(alphas(draw_material::SOLID) == std::vector<u32>{255});
        CHECK(alphas(draw_material::COVERAGE_TEXT).empty());
        CHECK(alphas(draw_material::IMAGE).empty());
        CHECK(rig.pool.stats().glyphsRasterised == rasterised);
        const detail::hit_entry *hit = rig.router.hits().topmost_at({40.0f, 40.0f});
        REQUIRE(hit != nullptr);
        CHECK(hit->target == tree.handle_of(2));
        REQUIRE(tree.apply(1, detail::node_property::OPACITY, value_view::of_float(1.0f)).has_value());
        rig.frame();
        CHECK(rig.layoutsRun == layouts + 1);
        CHECK(alphas(draw_material::SOLID) == std::vector<u32>{255, 128, 255});
    }

    TEST_CASE("paint - instances paint in presentation order into one draw list") {
        paint_rig rig = {};
        const std::string red = R"("colour": [1, 0, 0, 1])";
        const std::string blue = R"("colour": [0, 0, 1, 1])";
        static_cast<void>(rig.show(screen_json(fixed_node(2, "panel", {0.0f, 0.0f, 10.0f, 10.0f}, red))));
        static_cast<void>(rig.show(screen_json(fixed_node(2, "panel", {5.0f, 0.0f, 10.0f, 10.0f}, blue))));
        rig.frame();

        REQUIRE(rig.out.commands.size() == 1);
        CHECK(rig.out.vertices[0].colour == pack_display_colour(PAINT_TEST_RED));
        CHECK(rig.out.vertices[4].colour == pack_display_colour({0.0f, 0.0f, 1.0f, 1.0f}));
        CHECK(rig.router.hits().entries().back().element.instance == rig.trees[1].instance());
    }

    TEST_CASE("paint - an empty surface draws nothing and leaves nothing to hit") {
        paint_rig rig = {};
        const std::string red = R"("colour": [1, 0, 0, 1])";
        static_cast<void>(rig.show(screen_json(fixed_node(2, "button", {0.0f, 0.0f, 10.0f, 10.0f}, red))));
        rig.frame();
        REQUIRE_FALSE(rig.out.empty());

        rig.frame(0.0f, 0.0f);
        CHECK(rig.out.empty());
        CHECK(rig.router.hits().entries().empty());
        CHECK_FALSE(rig.trees[0].needs_paint());
    }

    TEST_CASE("paint - an element takes the pointer only where the surface shows it") {
        paint_rig rig = {};
        const std::string nodes = fixed_node(2, "button", {-40.0f, -20.0f, 100.0f, 50.0f}, R"("colour": [1, 0, 0, 1])")
          + ", " + fixed_node(3, "button", {-90.0f, 200.0f, 80.0f, 50.0f}, R"("colour": [1, 0, 0, 1])");
        static_cast<void>(rig.show(screen_json(nodes)));
        rig.frame();
        const detail::hit_list &hits = rig.router.hits();
        const element_handle partly = rig.trees[0].handle_of(1);
        const detail::hit_entry &inside = CONJURE_REQUIRE_NOT_NULL(hits.topmost_at(math::vec2(5.0f, 5.0f)));
        CHECK(inside.element == partly);
        // Left of the surface, where the button would go on: the bar beside a framed picture.
        CHECK(hits.topmost_at(math::vec2(-5.0f, 5.0f)) == nullptr);
        CHECK(hits.topmost_at(math::vec2(5.0f, -5.0f)) == nullptr);
        CHECK(hits.topmost_at(math::vec2(-50.0f, 220.0f)) == nullptr);
    }

    TEST_CASE("paint - a steady frame allocates nothing") {
        paint_rig rig = {};
        const std::string nodes = paint_test_label(2, "a0x a0x", 20.0f) + ", " +
          fixed_node(3, "button", {0.0f, 100.0f, 50.0f, 20.0f}, R"("colour": [1, 0, 0, 1])") + ", " +
          fixed_node(4, "image", {0.0f, 200.0f, 50.0f, 20.0f}, R"("image": "assets://ui/bar.png")");
        static_cast<void>(rig.show(screen_json(nodes)));
        rig.frame();
        rig.frame();

        CONJURE_CHECK_NO_ALLOCATIONS(rig.frame());
        CHECK(rig.quads_of(draw_material::COVERAGE_TEXT) == 6);
    }
}
