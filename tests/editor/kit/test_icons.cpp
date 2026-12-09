#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/soft_raster.h"

#include "kit/support/kit_test_support.h"

#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/icons.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/widget.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// icons.h (docs/design/04b_editor_widget_kit.md 3.16.6): the strict SVG subset with its problems by path, the built-in
// icons, and the registry's meshes drawn through a headless ImGui frame.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    [[nodiscard]] icon_parse_result parse_body(std::string_view body, std::string_view root = {}) {
        const std::string text = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16\"" + std::string(root) +
          ">" + std::string(body) + "</svg>";
        return parse_icon_svg(text);
    }

    [[nodiscard]] std::string describe(const std::vector<icon_problem> &problems) {
        std::string text = {};
        for (const icon_problem &problem : problems) {
            text += to_string(problem) + "\n";
        }
        return text;
    }

    [[nodiscard]] bool has_problem(const icon_parse_result &parsed, std::string_view path, std::string_view fragment) {
        for (const icon_problem &problem : parsed.problems) {
            if (problem.path == path && problem.message.find(fragment) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool near(const math::vec2 &left, const math::vec2 &right, f32 tolerance = 1.0e-3f) noexcept {
        return std::abs(left.x - right.x) <= tolerance && std::abs(left.y - right.y) <= tolerance;
    }

    /// <summary>
    /// The end point of a command (its point for MOVE and LINE, its last for CUBIC).
    /// </summary>
    [[nodiscard]] math::vec2 end_of(const icon_command &command) noexcept {
        return command.kind == icon_command_kind::CUBIC ? command.points[2] : command.points[0];
    }

    constexpr theme_colour WHITE = {255, 255, 255, 255};

    /// <summary>
    /// An icon file with a 16-unit square viewBox around 'body'.
    /// </summary>
    [[nodiscard]] std::string square_icon(std::string_view body) {
        return "<svg viewBox=\"0 0 16 16\">" + std::string(body) + "</svg>";
    }

    /// <summary>
    /// The vertices one draw of an icon wrote with its square at the origin, in a frame of its own.
    /// </summary>
    [[nodiscard]] std::vector<ImDrawVert> drawn_vertices(
      kit_test::kit_test_frame &frame,
      std::string_view name,
      f32 pixelSize,
      const theme_colour &colour = WHITE,
      icon_tint tint = icon_tint::OWN
    ) {
        std::vector<ImDrawVert> vertices = {};
        (void) frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            const int first = drawList.VtxBuffer.Size;
            const token_set &tokens = frame.kit().tokens();
            (void) frame.kit().icons().draw(drawList, name, math::vec2(0.0f, 0.0f), pixelSize, colour, tokens, tint);
            vertices.assign(drawList.VtxBuffer.Data + first, drawList.VtxBuffer.Data + drawList.VtxBuffer.Size);
        });
        return vertices;
    }

    /// <summary>
    /// The vertices as sorted (x, y, colour) keys, positions in thousandths of a pixel: two meshes that cover the same
    /// shape with the same fringes have equal keys whatever order their vertices and triangles came in.
    /// </summary>
    [[nodiscard]] std::vector<std::array<i64, 3>> vertex_keys(const std::vector<ImDrawVert> &vertices) {
        std::vector<std::array<i64, 3>> keys = {};
        for (const ImDrawVert &vertex : vertices) {
            keys.push_back({
              static_cast<i64>(std::lround(vertex.pos.x * 1000.0f)),
              static_cast<i64>(std::lround(vertex.pos.y * 1000.0f)),
              static_cast<i64>(vertex.col)
            });
        }
        std::sort(keys.begin(), keys.end());
        return keys;
    }

    /// <summary>
    /// The bounds of the vertices whose alpha is at least 'minimumAlpha' (every vertex by default).
    /// </summary>
    [[nodiscard]] rect bounds_of(const std::vector<ImDrawVert> &vertices, u32 minimumAlpha = 0) {
        rect bounds{
          math::vec2(std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()),
          math::vec2(std::numeric_limits<f32>::lowest(), std::numeric_limits<f32>::lowest())
        };
        for (const ImDrawVert &vertex : vertices) {
            if (((vertex.col >> IM_COL32_A_SHIFT) & 0xFFu) < minimumAlpha) {
                continue;
            }
            bounds.min = math::vec2(std::min(bounds.min.x, vertex.pos.x), std::min(bounds.min.y, vertex.pos.y));
            bounds.max = math::vec2(std::max(bounds.max.x, vertex.pos.x), std::max(bounds.max.y, vertex.pos.y));
        }
        return bounds;
    }

    /// <summary>
    /// The vertices of one exact colour.
    /// </summary>
    [[nodiscard]] usize count_colour(const std::vector<ImDrawVert> &vertices, const theme_colour &colour) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        return static_cast<usize>(std::count_if(vertices.begin(), vertices.end(), [packed](const ImDrawVert &vertex) {
            return vertex.col == packed;
        }));
    }

    /// <summary>
    /// True when the parse reported a problem anywhere whose message contains 'fragment'.
    /// </summary>
    [[nodiscard]] bool has_message(const icon_parse_result &parsed, std::string_view fragment) {
        return std::any_of(parsed.problems.begin(), parsed.problems.end(), [fragment](const icon_problem &problem) {
            return problem.message.find(fragment) != std::string::npos;
        });
    }

    /// <summary>
    /// 'count' nested groups around 'inner', as group elements.
    /// </summary>
    [[nodiscard]] std::string nested_groups(usize count, std::string_view inner) {
        std::string text = {};
        for (usize index = 0; index < count; ++index) {
            text += "<g>";
        }
        text += inner;
        for (usize index = 0; index < count; ++index) {
            text += "</g>";
        }
        return text;
    }

    // The mockup's icons, plus check.tick: the checkbox's tick (3.16.12), the kit's one glyph the mockup does not
    // draw, shown to the owner in the Widget gallery.
    // editor UX round 2, UPDATE and items 2, 3, 7 and 12: the owner's three icons (space.global, space.local,
    // snap.magnet) and the house icons of the Scene view's options strip and the Inspector's settings button.
    constexpr std::array<std::string_view, 45> SPEC_NAMES = {
        "window.minimise", "window.maximise", "window.close", "tool.select", "tool.move", "tool.rotate", "tool.scale",
        "tool.rect", "snap.grid", "play.play", "play.pause", "play.step", "play.stop", "persist.pin",
        "persist.pin.outline", "history.undo", "history.redo", "chevron.down", "action.add", "action.remove", "search",
        "entity.scene", "entity.camera", "entity.script", "entity.group", "entity.prefab", "tab.scene", "tab.game",
        "component.transform", "component.sprite", "component.script", "check.tick",
        "space.global", "space.local", "snap.magnet", "view.2d", "view.orthographic", "view.shading", "view.grid",
        "view.bounds", "view.physics", "view.gizmos", "view.info", "view.focus", "action.more",
    };

    // The owner's icons (editor UX round 2, UPDATE), shipped as his path data.
    constexpr std::array<std::string_view, 3> OWNER_ICONS = {"space.global", "space.local", "snap.magnet"};
}

TEST_SUITE("editor/kit/icons") {
    TEST_CASE("builtin_icon_names - the mockup's icons under the names of 3.16.6, and the checkbox's tick") {
        const std::span<const std::string_view> names = builtin_icon_names();
        const std::set<std::string_view> embedded(names.begin(), names.end());
        CHECK(embedded.size() == names.size());
        const std::set<std::string_view> expected(SPEC_NAMES.begin(), SPEC_NAMES.end());
        CHECK(embedded == expected);
    }

    TEST_CASE("icon_registry - every built-in parses and registers") {
        testing::log_capture log;
        icon_registry registry;
        CHECK(registry.register_builtins() == builtin_icon_names().size());
        CHECK(registry.size() == builtin_icon_names().size());
        for (const std::string_view name : builtin_icon_names()) {
            CAPTURE(name);
            const icon_definition *icon = registry.find(name);
            REQUIRE(icon != nullptr);
            CHECK_FALSE(icon->elements.empty());
            CHECK(icon->viewBox.width() > 0.0f);
        }
        // The paints the mockup gives: snap.grid strokes in accent, the script icon in the script role.
        const icon_definition *snap = registry.find("snap.grid");
        REQUIRE(snap != nullptr);
        CHECK(snap->elements.front().stroke == icon_paint{icon_paint_kind::TOKEN, colour_token::ACCENT, {}});
        CHECK(registry.find("entity.script")->elements.front().stroke.token == colour_token::SCRIPT);
        CHECK(registry.find("play.play")->elements.front().fill.kind == icon_paint_kind::CURRENT_COLOUR);
        CHECK(registry.find("tool.rect")->elements.front().dashes == std::vector<f32>{2.0f, 1.5f});
        CHECK(registry.find("tool.select")->elements.front().join == icon_line_join::ROUND);
    }

    TEST_CASE("parse_icon_svg - path commands, relative and absolute, with implicit repetition") {
        const icon_parse_result parsed = parse_body("<path d=\"M1 2h3v4H2V5l1 1 1-1L6 7m1 1l-.5.5-1.5.5zM0 0\"/>");
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        REQUIRE(parsed.value.elements.size() == 1);
        const std::vector<icon_command> &path = parsed.value.elements.front().path;
        std::vector<math::vec2> ends = {};
        for (const icon_command &command : path) {
            if (command.kind != icon_command_kind::CLOSE) {
                ends.push_back(end_of(command));
            }
        }
        const std::vector<math::vec2> expected = {
            math::vec2(1.0f, 2.0f), math::vec2(4.0f, 2.0f), math::vec2(4.0f, 6.0f), math::vec2(2.0f, 6.0f),
            math::vec2(2.0f, 5.0f), math::vec2(3.0f, 6.0f), math::vec2(4.0f, 5.0f), math::vec2(6.0f, 7.0f),
            math::vec2(7.0f, 8.0f), math::vec2(6.5f, 8.5f), math::vec2(5.0f, 9.0f), math::vec2(0.0f, 0.0f),
        };
        REQUIRE(ends.size() == expected.size());
        for (usize index = 0; index < ends.size(); ++index) {
            CAPTURE(index);
            CHECK(near(ends[index], expected[index]));
        }
        CHECK(path[11].kind == icon_command_kind::CLOSE);
    }

    TEST_CASE("parse_icon_svg - numbers as SVG writes them: signs and dots start numbers, exponents count") {
        const icon_parse_result parsed = parse_body("<path d=\"M.5-.5l1.5.5 2e1-1E-1\"/>");
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        const std::vector<icon_command> &path = parsed.value.elements.front().path;
        REQUIRE(path.size() == 3);
        CHECK(near(end_of(path[0]), math::vec2(0.5f, -0.5f)));
        CHECK(near(end_of(path[1]), math::vec2(2.0f, 0.0f)));
        CHECK(near(end_of(path[2]), math::vec2(22.0f, -0.1f)));
    }

    TEST_CASE("parse_icon_svg - curves become cubics that end where SVG says") {
        const icon_parse_result parsed = parse_body(
          "<path d=\"M0 0C1 2 3 4 5 6S9 10 11 12Q13 14 15 16T19 20c1 1 2 2 3 3s1 1 2 2q1 1 2 2t2 2\"/>"
        );
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        const std::vector<icon_command> &path = parsed.value.elements.front().path;
        REQUIRE(path.size() == 9);
        for (usize index = 1; index < path.size(); ++index) {
            CHECK(path[index].kind == icon_command_kind::CUBIC);
        }
        CHECK(near(end_of(path[2]), math::vec2(11.0f, 12.0f)));
        // S reflects the previous control point (3, 4) about the current point (5, 6).
        CHECK(near(path[2].points[0], math::vec2(7.0f, 8.0f)));
        // Q's control point (13, 14) from (11, 12): the cubic's first control point lies 2/3 of the way.
        CHECK(near(path[3].points[0], math::vec2(11.0f + 2.0f * 2.0f / 3.0f, 12.0f + 2.0f * 2.0f / 3.0f)));
        CHECK(near(end_of(path[4]), math::vec2(19.0f, 20.0f)));
        CHECK(near(end_of(path[8]), math::vec2(28.0f, 29.0f)));
    }

    TEST_CASE("parse_icon_svg - an arc ends at its end point and bulges the way its flags say") {
        // tool.rotate's arc: three quarters of a circle of radius 5 around (8, 8), counter-clockwise.
        const icon_parse_result parsed = parse_body("<path d=\"M13 8a5 5 0 1 1-1.5-3.6\"/>");
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        const std::vector<icon_command> &path = parsed.value.elements.front().path;
        REQUIRE(path.size() >= 3);
        CHECK(near(end_of(path.back()), math::vec2(11.5f, 4.4f), 1.0e-3f));
        for (usize index = 1; index < path.size(); ++index) {
            CHECK(path[index].kind == icon_command_kind::CUBIC);
            // Every piece ends on the circle.
            const math::vec2 end = end_of(path[index]);
            const f32 radius = std::sqrt((end.x - 8.0f) * (end.x - 8.0f) + (end.y - 8.0f) * (end.y - 8.0f));
            CHECK(radius == doctest::Approx(5.0f).epsilon(0.02));
        }
        // A zero radius is a straight line; the same start and end draw nothing.
        const icon_parse_result flat = parse_body("<path d=\"M0 0A0 4 0 0 1 4 4M5 5a3 3 0 0 0 0 0\"/>");
        REQUIRE_MESSAGE(flat.ok(), describe(flat.problems));
        CHECK(flat.value.elements.front().path[1].kind == icon_command_kind::LINE);
        CHECK(flat.value.elements.front().path.size() == 3);
        // Radii too small to reach are scaled up: a half circle from (0, 0) to (10, 0).
        const icon_parse_result small = parse_body("<path d=\"M0 0A1 1 0 0 1 10 0\"/>");
        REQUIRE_MESSAGE(small.ok(), describe(small.problems));
        CHECK(near(end_of(small.value.elements.front().path.back()), math::vec2(10.0f, 0.0f)));
    }

    TEST_CASE("parse_icon_svg - the basic shapes as paths") {
        const icon_parse_result parsed = parse_body(
          "<rect x=\"1\" y=\"2\" width=\"4\" height=\"3\"/>"
          "<rect x=\"0\" y=\"0\" width=\"10\" height=\"10\" rx=\"2\"/>"
          "<circle cx=\"5\" cy=\"5\" r=\"3\"/>"
          "<ellipse cx=\"5\" cy=\"5\" rx=\"3\" ry=\"2\"/>"
          "<line x1=\"0\" y1=\"1\" x2=\"5\" y2=\"6\"/>"
          "<polyline points=\"0,0 1,1 2,0\"/>"
          "<polygon points=\"0 0 4 0 2 3\"/>"
          "<rect width=\"0\" height=\"5\"/>"
        );
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        // The empty rect renders nothing, so it adds no element.
        REQUIRE(parsed.value.elements.size() == 7);
        const std::vector<icon_element> &shapes = parsed.value.elements;
        CHECK(shapes[0].path.size() == 5);
        CHECK(shapes[0].path.back().kind == icon_command_kind::CLOSE);
        usize cubics = 0;
        for (const icon_command &command : shapes[1].path) {
            cubics += command.kind == icon_command_kind::CUBIC ? 1 : 0;
        }
        CHECK(cubics == 4);
        CHECK(shapes[2].path.size() == 6);
        CHECK(near(end_of(shapes[2].path[1]), math::vec2(5.0f, 8.0f)));
        CHECK(near(end_of(shapes[3].path[1]), math::vec2(5.0f, 7.0f)));
        CHECK(shapes[4].path.size() == 2);
        CHECK(shapes[5].path.size() == 3);
        CHECK(shapes[5].path.back().kind == icon_command_kind::LINE);
        CHECK(shapes[6].path.back().kind == icon_command_kind::CLOSE);
    }

    TEST_CASE("parse_icon_svg - styles inherit, groups translate and scale") {
        const icon_parse_result parsed = parse_body(
          "<g transform=\"translate(2 3) scale(2)\" stroke=\"var(--accent)\" opacity=\"0.5\">"
          "<path d=\"M1 1L2 2\" stroke-width=\"2\" fill=\"none\"/>"
          "<g stroke-dasharray=\"1\" stroke-linecap=\"round\"><path d=\"M0 0h1\" stroke-opacity=\"0.5\"/></g>"
          "</g>"
          "<path d=\"M0 0h1\" fill=\"#ef5b4f\" fill-opacity=\"0.25\"/>",
          " fill=\"currentColor\" stroke=\"currentColor\" stroke-width=\"1.5\" stroke-linejoin=\"bevel\""
        );
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        REQUIRE(parsed.value.elements.size() == 3);
        const icon_element &first = parsed.value.elements[0];
        CHECK(near(end_of(first.path[0]), math::vec2(4.0f, 5.0f)));
        CHECK(near(end_of(first.path[1]), math::vec2(6.0f, 7.0f)));
        CHECK(first.stroke == icon_paint{icon_paint_kind::TOKEN, colour_token::ACCENT, {}});
        CHECK(first.fill.kind == icon_paint_kind::NONE);
        CHECK(first.strokeWidth == doctest::Approx(4.0f));
        CHECK(first.strokeOpacity == doctest::Approx(0.5f));
        CHECK(first.join == icon_line_join::BEVEL);
        const icon_element &second = parsed.value.elements[1];
        CHECK(second.fill.kind == icon_paint_kind::CURRENT_COLOUR);
        CHECK(second.strokeWidth == doctest::Approx(3.0f));
        CHECK(second.dashes == std::vector<f32>{2.0f, 2.0f});     // an odd list repeats, scaled with the group
        CHECK(second.cap == icon_line_cap::ROUND);
        CHECK(second.strokeOpacity == doctest::Approx(0.25f));
        const icon_element &third = parsed.value.elements[2];
        CHECK(third.fill.kind == icon_paint_kind::LITERAL);
        CHECK(third.fill.literal == theme_colour{0xef, 0x5b, 0x4f, 0xff});
        CHECK(third.fillOpacity == doctest::Approx(0.25f));
        CHECK(third.strokeWidth == doctest::Approx(1.5f));
    }

    TEST_CASE("parse_icon_svg - fill-rule on the root, a group and a path, inherited and overridden, a bad value "
      "refused by its path") {
        SUBCASE("nonzero is SVG's initial value") {
            const icon_parse_result parsed = parse_body("<path d=\"M0 0h4v4z\"/>");
            REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
            REQUIRE(parsed.value.elements.size() == 1);
            CHECK(parsed.value.elements.front().fillRule == icon_fill_rule::NONZERO);
        }
        SUBCASE("the root's rule is inherited, a group overrides it for its descendants, a path for itself") {
            const icon_parse_result parsed = parse_body(
              "<path d=\"M0 0h4v4z\"/>"
              "<g fill-rule=\"nonzero\"><path d=\"M0 0h4v4z\"/><path d=\"M0 0h4v4z\" fill-rule=\"evenodd\"/>"
              "<g><path d=\"M0 0h4v4z\"/></g></g>"
              "<path d=\"M0 0h4v4z\"/>",
              " fill-rule=\"evenodd\""
            );
            REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
            REQUIRE(parsed.value.elements.size() == 5);
            CHECK(parsed.value.elements[0].fillRule == icon_fill_rule::EVENODD);     // from the root
            CHECK(parsed.value.elements[1].fillRule == icon_fill_rule::NONZERO);     // the group's own rule
            CHECK(parsed.value.elements[2].fillRule == icon_fill_rule::EVENODD);     // the path's own rule
            CHECK(parsed.value.elements[3].fillRule == icon_fill_rule::NONZERO);     // through a nested group
            CHECK(parsed.value.elements[4].fillRule == icon_fill_rule::EVENODD);     // the group's rule ends with it
        }
        SUBCASE("a value other than nonzero or evenodd is refused by its path; clip-rule stays outside the subset") {
            const icon_parse_result parsed = parse_body(
              "<path d=\"M0 0h4v4z\" fill-rule=\"inherit\"/><g fill-rule=\"EvenOdd\"><path d=\"M0 0h4v4z\"/></g>"
              "<path d=\"M0 0h4v4z\" fill-rule=\"\"/><path d=\"M0 0h4v4z\" clip-rule=\"evenodd\"/>",
              " fill-rule=\"odd\""
            );
            CHECK(has_problem(parsed, "svg.fill-rule", "expected nonzero or evenodd"));
            CHECK(has_problem(parsed, "svg.path[0].fill-rule", "expected nonzero or evenodd"));
            CHECK(has_problem(parsed, "svg.g[0].fill-rule", "expected nonzero or evenodd"));
            CHECK(has_problem(parsed, "svg.path[1].fill-rule", "expected nonzero or evenodd"));
            CHECK(has_problem(parsed, "svg.path[2].clip-rule", "unsupported attribute"));
            CHECK(parsed.problems.size() == 5);
            const std::string printed = describe(parsed.problems);
            CHECK(printed.find("svg.path[0].fill-rule: expected nonzero or evenodd\n") != std::string::npos);
        }
    }

    TEST_CASE("parse_icon_svg - the owner's three icons load through the kit's SVG subset") {
        testing::log_capture log;
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const theme_colour error = frame.kit().tokens().colour(colour_token::ERR);
        for (const std::string_view name : OWNER_ICONS) {
            CAPTURE(name);
            const icon_definition *icon = icons.find(name);
            REQUIRE(icon != nullptr);
            // One path each, painted in the colour the widget passes (his files filled white through a class).
            REQUIRE(icon->elements.size() == 1);
            const icon_element &element = icon->elements.front();
            CHECK(element.fill.kind == icon_paint_kind::CURRENT_COLOUR);
            CHECK(element.stroke.kind == icon_paint_kind::NONE);
            CHECK(element.fillRule == (name == "space.local" ? icon_fill_rule::EVENODD : icon_fill_rule::NONZERO));
            if (name == "space.global") {
                CHECK(icon->viewBox == rect{math::vec2(0.0f, 0.0f), math::vec2(30.0f, 30.0f)});
                const auto subpaths = std::count_if(
                  element.path.begin(),
                  element.path.end(),
                  [](const icon_command &command) {
                      return command.kind == icon_command_kind::MOVE;
                  }
                );
                CHECK(subpaths == 17);
            } else {
                CHECK(icon->viewBox == rect{math::vec2(0.0f, 0.0f), math::vec2(32.0f, 32.0f)});
            }
            // Drawn through the registry at the toolbar's sizes: a mesh, never the crossed box of a refused icon. The
            // two with holes draw solid until the hole mesher lands, and with their holes after: either way a mesh.
            for (const f32 size : {16.0f, 18.0f, 24.0f}) {
                CAPTURE(size);
                const std::vector<ImDrawVert> vertices = drawn_vertices(frame, name, size);
                CHECK_FALSE(vertices.empty());
                CHECK(count_colour(vertices, error) == 0);
            }
        }
        CHECK(log.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("parse_icon_svg - SVG's initial values: fill black, no stroke, a comment and a declaration skipped") {
        const icon_parse_result parsed = parse_icon_svg(
          "\xEF\xBB\xBF<?xml version=\"1.0\"?>\n<!-- an icon -->\n<svg viewBox=\"0 0 8 8\" width=\"8\" height=\"8\">"
          "<!-- a shape --><path d=\"M0 0h8v8z\"/>\n</svg>\n<!-- done -->"
        );
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        REQUIRE(parsed.value.elements.size() == 1);
        const icon_paint black = {icon_paint_kind::LITERAL, colour_token::CLEAR, theme_colour{0, 0, 0, 255}};
        CHECK(parsed.value.elements.front().fill == black);
        CHECK(parsed.value.elements.front().stroke.kind == icon_paint_kind::NONE);
        CHECK(parsed.value.viewBox == rect{math::vec2(0.0f, 0.0f), math::vec2(8.0f, 8.0f)});
    }

    TEST_CASE("parse_icon_svg - refuses what is outside the subset, by path") {
        SUBCASE("an unknown element, skipped with its content") {
            const icon_parse_result parsed = parse_body("<text x=\"1\">A<tspan>b</tspan></text><path d=\"M0 0h1\"/>");
            CHECK(has_problem(parsed, "svg.text[0]", "unsupported element <text>"));
            CHECK(parsed.value.elements.size() == 1);
        }
        SUBCASE("an unknown attribute") {
            const icon_parse_result parsed = parse_body("<path d=\"M0 0h1\" stroke-miterlimit=\"4\"/>");
            CHECK(has_problem(parsed, "svg.path[0].stroke-miterlimit", "unsupported attribute"));
        }
        SUBCASE("the second path of a group is counted by its tag") {
            const icon_parse_result parsed = parse_body("<g><path d=\"M0 0h1\"/><rect/><path d=\"M0 0x\"/></g>");
            CHECK(has_problem(parsed, "svg.g[0].rect[0]", "width and height"));
            CHECK(has_problem(parsed, "svg.g[0].path[1].d", "offset"));
        }
        SUBCASE("paints that are not in the subset") {
            const icon_parse_result parsed = parse_body(
              "<path d=\"M0 0h1\" fill=\"red\"/><path d=\"M0 0h1\" stroke=\"var(--nope)\"/>"
              "<path d=\"M0 0h1\" stroke=\"#ff000080\"/><path d=\"M0 0h1\" fill=\"url(#gradient)\"/>"
            );
            CHECK(has_problem(parsed, "svg.path[0].fill", "not a paint"));
            CHECK(has_problem(parsed, "svg.path[1].stroke", "not a paint"));
            CHECK(has_problem(parsed, "svg.path[2].stroke", "not a paint"));
            CHECK(has_problem(parsed, "svg.path[3].fill", "not a paint"));
        }
        SUBCASE("a transform that rotates, and transforms outside groups") {
            const icon_parse_result parsed = parse_body(
              "<g transform=\"rotate(45)\"/><path d=\"M0 0h1\" transform=\"scale(2)\"/><g transform=\"\"/>"
            );
            CHECK(has_problem(parsed, "svg.g[0].transform", "translate"));
            CHECK(has_problem(parsed, "svg.path[0].transform", "unsupported attribute"));
            CHECK(has_problem(parsed, "svg.g[1].transform", "translate"));
        }
        SUBCASE("bad presentation values") {
            const icon_parse_result parsed = parse_body(
              "<path d=\"M0 0h1\" stroke-width=\"-1\" opacity=\"2\" stroke-linecap=\"pointy\" "
              "stroke-linejoin=\"sharp\" stroke-dasharray=\"0 0\"/>"
            );
            CHECK(has_problem(parsed, "svg.path[0].stroke-width", "non-negative"));
            CHECK(has_problem(parsed, "svg.path[0].opacity", "0 to 1"));
            CHECK(has_problem(parsed, "svg.path[0].stroke-linecap", "butt"));
            CHECK(has_problem(parsed, "svg.path[0].stroke-linejoin", "miter"));
            CHECK(has_problem(parsed, "svg.path[0].stroke-dasharray", "positive sum"));
        }
        SUBCASE("shapes with bad geometry") {
            const icon_parse_result parsed = parse_body(
              "<rect width=\"-1\" height=\"2\"/><circle r=\"-2\"/><polyline points=\"1 2 3\"/><path/>"
              "<line x1=\"a\"/><path d=\"L1 1\"/><path d=\"M0 0A1 1 0 2 1 3 3\"/>"
            );
            CHECK(has_problem(parsed, "svg.rect[0]", "negative"));
            CHECK(has_problem(parsed, "svg.circle[0]", "non-negative radii"));
            CHECK(has_problem(parsed, "svg.polyline[0].points", "two coordinate pairs"));
            CHECK(has_problem(parsed, "svg.path[0].d", "missing"));
            CHECK(has_problem(parsed, "svg.line[0].x1", "not a number"));
            CHECK(has_problem(parsed, "svg.path[1].d", "moveto"));
            CHECK(has_problem(parsed, "svg.path[2].d", "large-arc-flag"));
            CHECK(parsed.value.elements.empty());
        }
        SUBCASE("text content, entities, a twice-given attribute and children of a shape") {
            const icon_parse_result parsed = parse_body(
              "hello<path d=\"M0 0h1\" d=\"M1 1\"/><path fill=\"&amp;\" d=\"M0 0\"/><path d=\"M0 0h1\"><g/></path>"
            );
            CHECK(has_problem(parsed, "svg", "text content"));
            CHECK(has_problem(parsed, "svg.path[0].d", "twice"));
            CHECK(has_problem(parsed, "svg.path[1].fill", "entities"));
            CHECK(has_problem(parsed, "svg.path[2]", "takes no children"));
        }
        SUBCASE("the root") {
            CHECK(has_problem(parse_icon_svg("<g/>"), "", "root element must be <svg>"));
            CHECK(has_problem(parse_icon_svg("<svgx viewBox=\"0 0 1 1\"/>"), "", "root element must be <svg>"));
            CHECK(has_problem(parse_icon_svg("<svg/>"), "svg.viewBox", "missing"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 0 4\"/>"), "svg.viewBox", "positive size"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4\"/>"), "svg.viewBox", "four numbers"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\" id=\"a\"/>"), "svg.id", "unsupported"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"/><g/>"), "", "content after the root"));
            CHECK(has_problem(parse_icon_svg(""), "", "root element must be <svg>"));
        }
        SUBCASE("malformed markup stops the scan") {
            const std::string_view unclosed = "<svg viewBox=\"0 0 4 4\"><path d=\"M0 0h1\"/>";
            CHECK(has_problem(parse_icon_svg(unclosed), "svg", "missing </svg>"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"><path d=\"M0"), "svg.path[0].d", "not closed"));
            const std::string_view unquoted = "<svg viewBox=\"0 0 4 4\"><path d=M0/></svg>";
            CHECK(has_problem(parse_icon_svg(unquoted), "svg.path[0].d", "quoted"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"><path d/></svg>"), "svg.path[0].d", "'='"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"></g>"), "svg", "expected </svg>"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"><!-- open"), "", "comment is not closed"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"><!DOCTYPE x></svg>"), "svg", "doctypes"));
            CHECK(has_problem(parse_icon_svg("<?xml version=\"1.0\""), "", "declaration is not closed"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"><path @/></svg>"), "svg.path[0]", "unexpected"));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 4 4\"><>"), "svg", "element name"));
        }
    }

    TEST_CASE("icon_problem - prints with its path, or alone for the document") {
        CHECK(to_string(icon_problem{"svg.path[0].d", "bad"}) == "svg.path[0].d: bad");
        CHECK(to_string(icon_problem{"", "not an icon"}) == "not an icon");
    }

    TEST_CASE("icon_registry - add, find, remove and the failures of add") {
        icon_registry registry;
        CHECK(registry.size() == 0);
        const std::string_view dot = "<svg viewBox=\"0 0 4 4\"><circle cx=\"2\" cy=\"2\" r=\"2\"/></svg>";
        CONJURE_REQUIRE_OK(registry.add("my.dot", dot));
        CHECK(registry.contains("my.dot"));
        CHECK(registry.find("my.dot")->elements.size() == 1);
        CONJURE_CHECK_ERROR(registry.add("my.dot", "<svg viewBox=\"0 0 4 4\"/>"), core::error_code::ALREADY_EXISTS);
        CONJURE_CHECK_ERROR(registry.add("", "<svg viewBox=\"0 0 4 4\"/>"), core::error_code::INVALID_ARGUMENT);
        const core::result<void> bad = registry.add("my.bad", "<svg viewBox=\"0 0 4 4\"><text/><use/></svg>");
        REQUIRE_FALSE(bad.has_value());
        CHECK(bad.get_error().is(core::error_code::INVALID_ARGUMENT));
        CHECK(bad.get_error().message().find("svg.text[0]") != std::string::npos);
        CHECK(bad.get_error().message().find("svg.use[0]") != std::string::npos);
        CHECK_FALSE(registry.contains("my.bad"));
        CHECK(registry.remove("my.dot"));
        CHECK_FALSE(registry.remove("my.dot"));
        CHECK(registry.find("my.dot") == nullptr);
    }

    TEST_CASE("icon_registry - draws a mesh in the icon's square, cached per pixel size") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const token_set &tokens = frame.kit().tokens();
        const theme_colour colour = {200, 100, 50, 255};
        u32 written = 0;
        usize first = 0;
        const ImGuiWindow *window = frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            first = static_cast<usize>(drawList.VtxBuffer.Size);
            written = icons.draw(drawList, "play.play", math::vec2(40.4f, 30.6f), 14.0f, colour, tokens);
        });
        CHECK(written > 0);
        CHECK(icons.cached_meshes() == 1);
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        // The fill and its anti-aliasing fringe stay within the square at the rounded position (40, 31), give or take
        // the fringe's half pixel.
        const rect bounds = kit_test::vertex_bounds_from(drawList, first);
        CHECK(bounds.min.x >= 40.0f - 1.0f);
        CHECK(bounds.min.y >= 31.0f - 1.0f);
        CHECK(bounds.max.x <= 54.0f + 1.0f);
        CHECK(bounds.max.y <= 45.0f + 1.0f);
        CHECK(kit_test::count_vertices(drawList, colour) > 0);

        // Again at the same size: the cached mesh. Another size: a second mesh.
        (void) frame.frame([&] {
            (void) icons.draw(*ImGui::GetWindowDrawList(), "play.play", math::vec2(0.0f, 0.0f), 14.0f, colour, tokens);
            (void) icons.draw(*ImGui::GetWindowDrawList(), "play.play", math::vec2(0.0f, 0.0f), 21.0f, colour, tokens);
        });
        CHECK(icons.cached_meshes() == 2);
        icons.drop_meshes();
        CHECK(icons.cached_meshes() == 0);
        // Removing an icon drops its meshes.
        (void) frame.frame([&] {
            (void) icons.draw(*ImGui::GetWindowDrawList(), "play.stop", math::vec2(0.0f, 0.0f), 14.0f, colour, tokens);
        });
        CHECK(icons.cached_meshes() == 1);
        CHECK(icons.remove("play.stop"));
        CHECK(icons.cached_meshes() == 0);
        // Nothing for a size that is not positive.
        (void) frame.frame([&] {
            ImDrawList &liveList = *ImGui::GetWindowDrawList();
            CHECK(icons.draw(liveList, "play.play", math::vec2(0.0f, 0.0f), 0.0f, colour, tokens) == 0);
        });
    }

    TEST_CASE("icon_registry - currentColor takes the caller's colour, var(--token) the theme's") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const token_set &tokens = frame.kit().tokens();
        const theme_colour requested = {10, 20, 30, 255};
        const ImGuiWindow *window = frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            (void) icons.draw(drawList, "snap.grid", math::vec2(0.0f, 0.0f), 14.0f, requested, tokens);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(kit_test::count_vertices(drawList, tokens.colour(colour_token::ACCENT)) > 0);
        CHECK(kit_test::count_vertices(drawList, requested) == 0);

        // A translucent caller colour fades the whole icon.
        const theme_colour faded = {10, 20, 30, 128};
        const ImGuiWindow *second = frame.frame([&] {
            (void) icons.draw(*ImGui::GetWindowDrawList(), "play.stop", math::vec2(0.0f, 0.0f), 14.0f, faded, tokens);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(second), faded) > 0);
    }

    TEST_CASE("icon_registry - every built-in draws at the sizes the kit uses") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const token_set &tokens = frame.kit().tokens();
        (void) frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            for (const std::string_view name : builtin_icon_names()) {
                for (const f32 size : {10.0f, 12.0f, 14.0f, 16.0f, 24.0f}) {
                    CAPTURE(name);
                    CAPTURE(size);
                    const u32 written = icons.draw(drawList, name, math::vec2(0.0f, 0.0f), size, WHITE, tokens);
                    CHECK(written > 0);
                }
            }
        });
        CHECK(icons.cached_meshes() == builtin_icon_names().size() * 5);
    }

    TEST_CASE("icon_registry - a missing icon draws a crossed box in the error colour and warns once") {
        testing::log_capture log;
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const token_set &tokens = frame.kit().tokens();
        const ImGuiWindow *window = frame.frame([&] {
            ImDrawList &drawList = *ImGui::GetWindowDrawList();
            for (u32 repeat = 0; repeat < 3; ++repeat) {
                const u32 written = icons.draw(drawList, "no.such.icon", math::vec2(4.0f, 4.0f), 12.0f, {}, tokens);
                CHECK(written > 0);
            }
            (void) icons.draw(drawList, "another.icon", math::vec2(4.0f, 4.0f), 12.0f, theme_colour{}, tokens);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(window), tokens.colour(colour_token::ERR)) > 0);
        CHECK(log.count(core::log_level::WARN) == 2);
        CHECK(log.contains(core::log_level::WARN, "no.such.icon"));
        CHECK(icons.missing_warnings() == 2);
    }

    TEST_CASE("icon_registry - the mesh cuts dashes, shapes caps, maps opacity to alpha and centres the viewBox") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const std::string_view stroke = "fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\"";
        SUBCASE("dashes are cut where the pattern says, with butt ends") {
            const std::string body = std::format("<path d=\"M0 8H16\" {} stroke-dasharray=\"4 4\"/>", stroke);
            CONJURE_REQUIRE_OK(icons.add("test.dashed", square_icon(body)));
            std::set<i64> ends = {};
            for (const ImDrawVert &vertex : drawn_vertices(frame, "test.dashed", 16.0f)) {
                ends.insert(std::lround(vertex.pos.x * 100.0f));
            }
            CHECK(ends == std::set<i64>{0, 400, 800, 1200});
        }
        SUBCASE("butt caps end at the points, square caps half the width beyond, round caps a disc beyond") {
            for (const std::string_view cap : {"butt", "square", "round"}) {
                const std::string body = std::format("<path d=\"M4 8H12\" {} stroke-linecap=\"{}\"/>", stroke, cap);
                CONJURE_REQUIRE_OK(icons.add(std::format("test.{}", cap), square_icon(body)));
            }
            const rect butt = bounds_of(drawn_vertices(frame, "test.butt", 16.0f));
            CHECK(butt.min.x == doctest::Approx(4.0f));
            CHECK(butt.max.x == doctest::Approx(12.0f));
            const rect square = bounds_of(drawn_vertices(frame, "test.square", 16.0f));
            CHECK(square.min.x == doctest::Approx(3.0f));
            CHECK(square.max.x == doctest::Approx(13.0f));
            // A disc of radius 1 and its fringe, which reaches less than a pixel further.
            const rect round = bounds_of(drawn_vertices(frame, "test.round", 16.0f));
            CHECK(round.min.x <= 3.0f);
            CHECK(round.min.x >= 2.0f);
            CHECK(round.max.x >= 13.0f);
            CHECK(round.max.x <= 14.0f);
        }
        SUBCASE("a zero-length subpath shows only its caps") {
            for (const std::string_view cap : {"butt", "round"}) {
                const std::string body = std::format("<path d=\"M8 8h0\" {} stroke-linecap=\"{}\"/>", stroke, cap);
                CONJURE_REQUIRE_OK(icons.add(std::format("test.dot.{}", cap), square_icon(body)));
            }
            CHECK(drawn_vertices(frame, "test.dot.butt", 16.0f).empty());
            const rect dot = bounds_of(drawn_vertices(frame, "test.dot.round", 16.0f));
            CHECK(dot.min.x >= 8.0f - 2.0f);
            CHECK(dot.max.x <= 8.0f + 2.0f);
            CHECK(dot.width() >= 2.0f);
        }
        SUBCASE("fill and stroke opacity become the vertices' alpha") {
            const std::string_view square = "x=\"2\" y=\"2\" width=\"12\" height=\"12\"";
            const std::string filled = std::format("<rect {} fill=\"currentColor\" fill-opacity=\"0.5\"/>", square);
            const std::string stroked = std::format("<rect {} {} stroke-opacity=\"0.25\"/>", square, stroke);
            CONJURE_REQUIRE_OK(icons.add("test.filled", square_icon(filled)));
            CONJURE_REQUIRE_OK(icons.add("test.stroked", square_icon(stroked)));
            const auto most_alpha = [](const std::vector<ImDrawVert> &vertices) {
                u32 most = 0;
                for (const ImDrawVert &vertex : vertices) {
                    most = std::max(most, (vertex.col >> IM_COL32_A_SHIFT) & 0xFFu);
                }
                return most;
            };
            CHECK(most_alpha(drawn_vertices(frame, "test.filled", 16.0f)) == 128);
            CHECK(most_alpha(drawn_vertices(frame, "test.stroked", 16.0f)) == 64);
        }
        SUBCASE("a fill and a stroke are separate runs, the fill first") {
            const std::string_view body =
              "<rect x=\"2\" y=\"2\" width=\"12\" height=\"12\" fill=\"var(--accent)\" stroke=\"currentColor\"/>";
            CONJURE_REQUIRE_OK(icons.add("test.both", square_icon(body)));
            const theme_colour requested = {10, 20, 30, 255};
            const theme_colour accent = frame.kit().tokens().colour(colour_token::ACCENT);
            const std::vector<ImDrawVert> vertices = drawn_vertices(frame, "test.both", 16.0f, requested);
            const ImU32 accentPacked = IM_COL32(accent.r, accent.g, accent.b, accent.a);
            const ImU32 requestedPacked = IM_COL32(requested.r, requested.g, requested.b, requested.a);
            const auto first_of = [&vertices](ImU32 colour) {
                return std::find_if(vertices.begin(), vertices.end(), [colour](const ImDrawVert &vertex) {
                    return vertex.col == colour;
                });
            };
            REQUIRE(first_of(accentPacked) != vertices.end());
            REQUIRE(first_of(requestedPacked) != vertices.end());
            CHECK(first_of(accentPacked) < first_of(requestedPacked));
        }
        SUBCASE("a viewBox that is not square is centred along its shorter side") {
            const std::string_view svg = "<svg viewBox=\"0 0 20 10\"><rect width=\"20\" height=\"10\"/></svg>";
            CONJURE_REQUIRE_OK(icons.add("test.wide", svg));
            // The opaque edge sits half a pixel inside the filled rectangle, which spans y 5 to 15 of the 20 px square.
            const rect inner = bounds_of(drawn_vertices(frame, "test.wide", 20.0f), 255);
            CHECK(kit_test::near(inner, rect{math::vec2(0.5f, 5.5f), math::vec2(19.5f, 14.5f)}, 0.01f));
        }
    }

    TEST_CASE("regression - icons-4 a counter-clockwise fill gets its fringe outside, as a clockwise one does") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        // The same triangle wound both ways: (2, 2), (14, 8), (2, 14) runs clockwise on screen.
        const std::string clockwise = square_icon("<path d=\"M2 2L14 8L2 14z\" fill=\"currentColor\"/>");
        const std::string counter = square_icon("<path d=\"M2 2L2 14L14 8z\" fill=\"currentColor\"/>");
        CONJURE_REQUIRE_OK(icons.add("test.clockwise", clockwise));
        CONJURE_REQUIRE_OK(icons.add("test.counter", counter));
        const std::vector<ImDrawVert> clockwiseMesh = drawn_vertices(frame, "test.clockwise", 16.0f);
        const std::vector<ImDrawVert> counterMesh = drawn_vertices(frame, "test.counter", 16.0f);
        REQUIRE_FALSE(clockwiseMesh.empty());
        CHECK(vertex_keys(counterMesh) == vertex_keys(clockwiseMesh));
        // The opaque edge sits half a pixel inside the left edge (x = 2), the transparent fringe half a pixel outside.
        for (const std::vector<ImDrawVert> *mesh : {&clockwiseMesh, &counterMesh}) {
            CHECK(bounds_of(*mesh, 255).min.x == doctest::Approx(2.5f).epsilon(0.001));
            CHECK(bounds_of(*mesh).min.x == doctest::Approx(1.5f).epsilon(0.001));
        }
        // play.play runs counter-clockwise in its file: its opaque core stays inside the triangle, x 3 to 12.
        const rect play = bounds_of(drawn_vertices(frame, "play.play", 14.0f), 255);
        CHECK(play.min.x >= 3.0f);
        CHECK(play.max.x <= 12.0f);
    }

    TEST_CASE("regression - icons-5 a command after z starts a new subpath at the closed one's start") {
        const icon_parse_result parsed = parse_body("<path d=\"M0 0h4v4zl2 2\"/>");
        REQUIRE_MESSAGE(parsed.ok(), describe(parsed.problems));
        const std::vector<icon_command> &path = parsed.value.elements.front().path;
        const std::array<icon_command_kind, 6> kinds = {
            icon_command_kind::MOVE, icon_command_kind::LINE, icon_command_kind::LINE, icon_command_kind::CLOSE,
            icon_command_kind::MOVE, icon_command_kind::LINE,
        };
        REQUIRE(path.size() == kinds.size());
        for (usize index = 0; index < kinds.size(); ++index) {
            CAPTURE(index);
            CHECK(path[index].kind == kinds[index]);
        }
        CHECK(near(end_of(path[4]), math::vec2(0.0f, 0.0f)));
        CHECK(near(end_of(path[5]), math::vec2(2.0f, 2.0f)));

        // Filled, the triangle stays a triangle: the line after it is a subpath of its own, too thin to fill.
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const std::string closedSvg = square_icon("<path d=\"M0 0h8v8z\" fill=\"currentColor\"/>");
        const std::string reopenedSvg = square_icon("<path d=\"M0 0h8v8zl0 8\" fill=\"currentColor\"/>");
        CONJURE_REQUIRE_OK(icons.add("test.closed", closedSvg));
        CONJURE_REQUIRE_OK(icons.add("test.reopened", reopenedSvg));
        const std::vector<ImDrawVert> closed = drawn_vertices(frame, "test.closed", 16.0f);
        CHECK(vertex_keys(drawn_vertices(frame, "test.reopened", 16.0f)) == vertex_keys(closed));
    }

    TEST_CASE("regression - icons-7 an icon in a disabled scope takes the caller's colour for every paint") {
        kit_test::kit_test_frame frame;
        const token_set &tokens = frame.kit().tokens();
        const theme_colour accent = tokens.colour(colour_token::ACCENT);
        const theme_colour faint = tokens.colour(colour_token::FAINT);
        // snap.grid strokes in var(--accent): live, the painter keeps the token; disabled, it is faint like the label.
        const ImGuiWindow *live = frame.frame([&] {
            painter::window().icon("snap.grid", math::vec2(0.0f, 0.0f), 14.0f, colour_token::FAINT);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(live), accent) > 0);
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(live), faint) == 0);
        const ImGuiWindow *disabled = frame.frame([&] {
            const disabled_scope scope(true);
            painter::window().icon("snap.grid", math::vec2(0.0f, 0.0f), 14.0f, colour_token::FAINT);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(disabled), accent) == 0);
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(disabled), faint) > 0);

        // The registry's switch overrides a literal paint as well.
        const std::string literal = square_icon("<rect width=\"8\" height=\"8\" fill=\"#ef5b4f\"/>");
        CONJURE_REQUIRE_OK(frame.kit().icons().add("test.literal", literal));
        const theme_colour red = {0xef, 0x5b, 0x4f, 0xff};
        const theme_colour requested = {10, 20, 30, 255};
        const std::vector<ImDrawVert> own = drawn_vertices(frame, "test.literal", 16.0f, requested);
        const icon_tint everything = icon_tint::CALLER;
        const std::vector<ImDrawVert> caller = drawn_vertices(frame, "test.literal", 16.0f, requested, everything);
        CHECK(count_colour(own, red) > 0);
        CHECK(count_colour(own, requested) == 0);
        CHECK(count_colour(caller, red) == 0);
        CHECK(count_colour(caller, requested) > 0);
    }

    TEST_CASE("regression - icons-1 groups nested deeper than the limit are refused without recursing into them") {
        const std::string_view shape = "<path d=\"M0 0h1\"/>";
        const std::string message = std::format("nested deeper than {}", ICON_MAX_GROUP_DEPTH);
        const icon_parse_result deepest = parse_body(nested_groups(ICON_MAX_GROUP_DEPTH, shape));
        REQUIRE_MESSAGE(deepest.ok(), describe(deepest.problems));
        CHECK(deepest.value.elements.size() == 1);

        std::string tooDeepPath = "svg";
        for (usize index = 0; index <= ICON_MAX_GROUP_DEPTH; ++index) {
            tooDeepPath += ".g[0]";
        }
        const icon_parse_result tooDeep = parse_body(nested_groups(ICON_MAX_GROUP_DEPTH + 1, shape));
        CHECK(has_problem(tooDeep, tooDeepPath, message));
        CHECK(tooDeep.value.elements.empty());

        // Far deeper than a stack could recurse: one problem, the nesting skipped, and the sibling after it still read.
        const icon_parse_result hostile = parse_body(nested_groups(20000, shape) + std::string(shape));
        CHECK(hostile.problems.size() == 1);
        CHECK(has_problem(hostile, tooDeepPath, message));
        CHECK(hostile.value.elements.size() == 1);
    }

    TEST_CASE("regression - icons-14 a file with more elements or attributes than the limits is refused") {
        std::string atLimit = {};
        for (usize index = 0; index < ICON_MAX_ELEMENTS; ++index) {
            atLimit += "<path d=\"M0 0h1\"/>";
        }
        const icon_parse_result full = parse_body(atLimit);
        CHECK(full.ok());
        CHECK(full.value.elements.size() == ICON_MAX_ELEMENTS);

        // Distinct names, each scanned against the ones before: the scan stops at the first element over the limit.
        std::string distinct = {};
        for (usize index = 0; index <= ICON_MAX_ELEMENTS; ++index) {
            distinct += std::format("<x{}/>", index);
        }
        const icon_parse_result tooMany = parse_body(distinct);
        CHECK(has_problem(tooMany, "svg", std::format("more than {} elements", ICON_MAX_ELEMENTS)));
        CHECK(tooMany.problems.size() == ICON_MAX_ELEMENTS + 1);

        // d and then unknown attributes, each reported until the tag holds more than the limit.
        std::string attributes = {};
        for (usize index = 1; index < ICON_MAX_ATTRIBUTES; ++index) {
            attributes += std::format(" a{}=\"\"", index);
        }
        const std::string limitMessage = std::format("more than {} attributes", ICON_MAX_ATTRIBUTES);
        const icon_parse_result most = parse_body("<path d=\"M0 0h1\"" + attributes + "/>");
        CHECK(most.problems.size() == ICON_MAX_ATTRIBUTES - 1);
        CHECK_FALSE(has_message(most, limitMessage));
        const icon_parse_result over = parse_body("<path d=\"M0 0h1\"" + attributes + " extra=\"\"/>");
        CHECK(has_problem(over, "svg.path[0]", limitMessage));
    }

    TEST_CASE("regression - icons-6 an icon with more path commands than the limit is refused") {
        // A moveto, then lines back and forth: 'commands' commands in all.
        const auto back_and_forth = [](usize commands) {
            std::string data = "M0 0";
            for (usize index = 1; index < commands; ++index) {
                data += index % 2 == 1 ? "h1" : "h-1";
            }
            return data;
        };
        const std::string full = std::format("<path d=\"{}\"/>", back_and_forth(ICON_MAX_COMMANDS));
        const icon_parse_result atLimit = parse_body(full);
        REQUIRE_MESSAGE(atLimit.ok(), describe(atLimit.problems));
        CHECK(atLimit.value.elements.front().path.size() == ICON_MAX_COMMANDS);

        // Counted over the whole icon: the second path has the last command and one more, and the scan stops there.
        const std::string body = std::format(
          "<path d=\"{}\"/><path d=\"{}\"/><text/>",
          back_and_forth(ICON_MAX_COMMANDS - 1),
          back_and_forth(2)
        );
        const icon_parse_result over = parse_body(body);
        const std::string limitMessage = std::format("more than {} path commands", ICON_MAX_COMMANDS);
        CHECK(has_problem(over, "svg.path[1].d", limitMessage));
        CHECK_FALSE(has_problem(over, "svg.text[0]", "unsupported"));
        CHECK(over.value.elements.size() == 1);
        // A closepath is a command too, also as the last one.
        const std::string closed = std::format("<path d=\"{}z\"/>", back_and_forth(ICON_MAX_COMMANDS));
        CHECK(has_problem(parse_body(closed), "svg.path[0].d", limitMessage));
    }

    TEST_CASE("regression - icons-6 an icon beyond the mesh limits at a size draws a crossed box and warns once") {
        testing::log_capture log;
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const theme_colour error = frame.kit().tokens().colour(colour_token::ERR);

        // Points: 70 cubics looping over the box, 9 chords each at 16 px and the full 64 at the largest size.
        std::string loops = "M8 0";
        for (usize index = 0; index < 35; ++index) {
            loops += "c16 0 16 16 0 16c-16 0-16-16 0-16";
        }
        const std::string points = std::format("<path d=\"{}\" fill=\"none\" stroke=\"currentColor\"/>", loops);
        CONJURE_REQUIRE_OK(icons.add("test.points", square_icon(points)));
        const std::vector<ImDrawVert> small = drawn_vertices(frame, "test.points", 16.0f);
        CHECK_FALSE(small.empty());
        CHECK(count_colour(small, error) == 0);
        const std::vector<ImDrawVert> refusedPoints = drawn_vertices(frame, "test.points", ICON_MAX_PIXEL_SIZE);
        CHECK(count_colour(refusedPoints, error) > 0);
        CHECK(refusedPoints.size() < 64);
        CHECK(log.contains(core::log_level::WARN, "test.points"));

        // Vertices: 700 sharp round joins of a stroke as wide as the box, each a disc of about two hundred vertices at
        // the largest size, more than 16-bit indices reach.
        std::string zigzag = "M0 0";
        for (usize index = 1; index <= 700; ++index) {
            const f32 x = index % 2 == 1 ? 16.0f : 0.0f;
            zigzag += std::format("L{} {}", x, 16.0f * static_cast<f32>(index) / 700.0f);
        }
        const std::string wide = std::format(
          "<path d=\"{}\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"16\" stroke-linejoin=\"round\"/>",
          zigzag
        );
        CONJURE_REQUIRE_OK(icons.add("test.vertices", square_icon(wide)));
        const std::vector<ImDrawVert> refusedVertices = drawn_vertices(frame, "test.vertices", ICON_MAX_PIXEL_SIZE);
        CHECK(count_colour(refusedVertices, error) > 0);
        CHECK(refusedVertices.size() < 64);
        // The refusal is cached with the mesh: drawn again, it warns no more.
        (void) drawn_vertices(frame, "test.vertices", ICON_MAX_PIXEL_SIZE);
        CHECK(log.count(core::log_level::WARN) == 2);
        CHECK(icons.cached_meshes() == 3);

        // A size above the largest, or not a number, draws nothing.
        CHECK(drawn_vertices(frame, "play.play", ICON_MAX_PIXEL_SIZE * 2.0f).empty());
        CHECK(drawn_vertices(frame, "play.play", std::numeric_limits<f32>::quiet_NaN()).empty());
        CHECK(icons.cached_meshes() == 3);
    }

    TEST_CASE("regression - icons-3 numbers that would overflow the mesh are refused when the icon is parsed") {
        SUBCASE("points far outside the viewBox") {
            const icon_parse_result huge = parse_body("<path d=\"M0 0C1e20 0 -1e20 0 1 1\"/>");
            CHECK(has_problem(huge, "svg.path[0].d", "outside the viewBox"));
            CHECK(huge.value.elements.empty());
            const std::string_view enlarged = "<g transform=\"scale(1e30)\"><rect width=\"1\" height=\"1\"/></g>";
            const icon_parse_result scaled = parse_body(enlarged);
            CHECK(has_problem(scaled, "svg.g[0].rect[0]", "outside the viewBox"));
            // The margin is the viewBox's longer side on every side: (-16, -16) to (32, 32) here.
            CHECK(parse_body("<path d=\"M-16-16L32 32\"/>").ok());
            CHECK(has_problem(parse_body("<path d=\"M-16.5 0\"/>"), "svg.path[0].d", "outside the viewBox"));
        }
        SUBCASE("arcs whose radii overflow or underflow when squared") {
            const icon_parse_result tiny = parse_body("<path d=\"M0 0A1e-30 1e-30 0 0 1 4 4\"/>");
            CHECK(has_problem(tiny, "svg.path[0].d", "radii are out of range"));
            CHECK_FALSE(parse_body("<path d=\"M0 0A1e30 1e30 0 0 1 4 4\"/>").ok());
            CHECK_FALSE(parse_body("<path d=\"M0 0A1 1 0 0 1 3e38 3e38\"/>").ok());
        }
        SUBCASE("a viewBox too small, too large, too far away or lost to rounding") {
            const std::string_view message = "positive size";
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 1e-38 1e-38\"/>"), "svg.viewBox", message));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"0 0 2e6 16\"/>"), "svg.viewBox", message));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"2e6 0 16 16\"/>"), "svg.viewBox", message));
            CHECK(has_problem(parse_icon_svg("<svg viewBox=\"1e6 0 0.001 16\"/>"), "svg.viewBox", message));
            CHECK(parse_icon_svg("<svg viewBox=\"-1e6 -1e6 1e6 1e6\"/>").ok());
            CHECK(parse_icon_svg("<svg viewBox=\"0 0 0.001 0.001\"/>").ok());
        }
        SUBCASE("a stroke wider than the viewBox, or with a dash that overflows") {
            const std::string_view widest = "<path d=\"M0 0h1\" stroke=\"currentColor\" stroke-width=\"1e38\"/>";
            CHECK(has_problem(parse_body(widest), "svg.path[0]", "wider than"));
            const std::string_view doubled =
              "<g transform=\"scale(2)\" stroke=\"currentColor\"><path d=\"M0 0h1\" stroke-width=\"9\"/></g>";
            const icon_parse_result scaled = parse_body(doubled);
            CHECK(has_problem(scaled, "svg.g[0].path[0]", "wider than"));
            CHECK(parse_body("<path d=\"M0 0h1\" stroke=\"currentColor\" stroke-width=\"16\"/>").ok());
            // A dash of 1e38 is a float, twenty times it is not.
            const std::string_view overflowing =
              "<g transform=\"scale(20)\"><path d=\"M0 0h.5\" stroke=\"currentColor\" stroke-width=\".1\" "
              "stroke-dasharray=\"1e38\"/></g>";
            CHECK(has_problem(parse_body(overflowing), "svg.g[0].path[0]", "dash length is out of range"));
        }
        SUBCASE("the wildest curve allowed still draws at the largest size") {
            kit_test::kit_test_frame frame;
            const std::string_view wild =
              "<path d=\"M-16-16C32-16-16 32 32 32\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"16\"/>";
            CONJURE_REQUIRE_OK(frame.kit().icons().add("test.wild", square_icon(wild)));
            CHECK_FALSE(drawn_vertices(frame, "test.wild", ICON_MAX_PIXEL_SIZE).empty());
        }
    }

    TEST_CASE("regression - icons-2 a dash pattern too fine to see is stroked solid, and a huge length is refused") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const std::string line = "<path d=\"M2 8H14\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\"";
        CONJURE_REQUIRE_OK(icons.add("test.solid", square_icon(line + "/>")));
        CONJURE_REQUIRE_OK(icons.add("test.fine", square_icon(line + " stroke-dasharray=\"0.0001\"/>")));
        const std::vector<ImDrawVert> solid = drawn_vertices(frame, "test.solid", 16.0f);
        CHECK(vertex_keys(drawn_vertices(frame, "test.fine", 16.0f)) == vertex_keys(solid));

        // Half the limit is still cut: 512 dashes along 12 px.
        const f32 dash = 12.0f / static_cast<f32>(ICON_MAX_DASHES);
        CONJURE_REQUIRE_OK(icons.add("test.cut", square_icon(line + std::format(" stroke-dasharray=\"{}\"/>", dash))));
        CHECK(drawn_vertices(frame, "test.cut", 16.0f).size() > solid.size() * 256);

        // A segment too long for float steps never reaches the dash walk: the parser refuses it.
        const std::string_view endless = "<path d=\"M0 0H1e20\" stroke=\"currentColor\" stroke-dasharray=\"1\"/>";
        CHECK(has_problem(parse_body(endless), "svg.path[0].d", "outside the viewBox"));
    }

    TEST_CASE("regression - icons-8 a repeated point does not widen the stroke") {
        // A pill's radii take its whole width: no zero-length straight edge is left between its arcs.
        const icon_parse_result pill = parse_body("<rect x=\"5\" y=\"2\" width=\"4\" height=\"12\" rx=\"2\"/>");
        REQUIRE_MESSAGE(pill.ok(), describe(pill.problems));
        const std::vector<icon_command> &path = pill.value.elements.front().path;
        for (usize index = 1; index < path.size(); ++index) {
            CAPTURE(index);
            if (path[index].kind == icon_command_kind::LINE) {
                CHECK_FALSE(near(end_of(path[index]), end_of(path[index - 1])));
            }
        }

        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const std::string_view style = "fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.5\"";
        CONJURE_REQUIRE_OK(icons.add("test.once", square_icon(std::format("<path d=\"M2 8H8H14\" {}/>", style))));
        CONJURE_REQUIRE_OK(icons.add("test.twice", square_icon(std::format("<path d=\"M2 8H8H8H14\" {}/>", style))));
        const std::vector<ImDrawVert> once = drawn_vertices(frame, "test.once", 16.0f);
        CHECK(vertex_keys(drawn_vertices(frame, "test.twice", 16.0f)) == vertex_keys(once));

        // Stroked, the pill reaches half the width and the fringe beyond its ends, 1.75 px, and no further.
        const std::string stroked = std::format("<rect x=\"5\" y=\"2\" width=\"4\" height=\"12\" rx=\"2\" {}/>", style);
        CONJURE_REQUIRE_OK(icons.add("test.pill", square_icon(stroked)));
        const rect bounds = bounds_of(drawn_vertices(frame, "test.pill", 16.0f));
        CHECK(bounds.min.y >= 2.0f - 1.75f - 0.01f);
        CHECK(bounds.max.y <= 14.0f + 1.75f + 0.01f);
    }

    TEST_CASE("regression - icons-9 bevel and round joins cut the corner, and miters stop at SVG's limit") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        // A 1.5 px stroke over a peak at (8, 2): its outline reaches no more than half the width and a pixel of fringe
        // above the peak, unless a miter juts out.
        const auto top_of = [&](std::string_view name, std::string_view data, std::string_view join) {
            const std::string body = std::format(
              "<path d=\"{}\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"1.5\" stroke-linejoin=\"{}\"/>",
              data,
              join
            );
            CONJURE_REQUIRE_OK(icons.add(name, square_icon(body)));
            return bounds_of(drawn_vertices(frame, name, 16.0f)).min.y;
        };
        const f32 reach = 2.0f - 0.75f - 1.0f;
        const f32 bevel = top_of("test.bevel", "M2 14L8 2L14 14", "bevel");
        // The bevel's edge lies half the width x cos(half the turn) above the peak (cos = sqrt(0.2) here), its fringe
        // half a pixel beyond.
        CHECK(bevel == doctest::Approx(2.0f - 0.75f * std::sqrt(0.2f) - 0.5f).epsilon(0.01));
        CHECK(top_of("test.round", "M2 14L8 2L14 14", "round") >= reach);
        // A miter within the limit (2.24 widths here) is kept; a sharper one (6.7 widths) becomes a bevel.
        CHECK(top_of("test.miter", "M2 14L8 2L14 14", "miter") < reach);
        CHECK(top_of("test.sharp", "M2 14L8 2L6 14", "miter") >= reach);
    }

    TEST_CASE("regression - icons-11 a rebuilt font atlas rebuilds the cached meshes in place") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        const token_set &tokens = frame.kit().tokens();
        // A one-pixel line: ImGui draws it with the baked line texture.
        const std::string_view hairline = "<path d=\"M2 8H14\" fill=\"none\" stroke=\"currentColor\"/>";
        CONJURE_REQUIRE_OK(icons.add("test.hairline", square_icon(hairline)));

        struct atlas_draw {
            std::vector<ImDrawVert> fill = {};
            std::vector<ImDrawVert> line = {};
            ImVec2 whitePixel = ImVec2(0.0f, 0.0f);
            ImVec4 lines = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
        };
        const auto draw = [&]() {
            atlas_draw result = {};
            (void) frame.frame([&] {
                ImDrawList &drawList = *ImGui::GetWindowDrawList();
                result.whitePixel = drawList._Data->TexUvWhitePixel;
                result.lines = drawList._Data->TexUvLines[1];
                int first = drawList.VtxBuffer.Size;
                (void) icons.draw(drawList, "play.play", math::vec2(0.0f, 0.0f), 14.0f, WHITE, tokens);
                result.fill.assign(drawList.VtxBuffer.Data + first, drawList.VtxBuffer.Data + drawList.VtxBuffer.Size);
                first = drawList.VtxBuffer.Size;
                (void) icons.draw(drawList, "test.hairline", math::vec2(0.0f, 0.0f), 16.0f, WHITE, tokens);
                result.line.assign(drawList.VtxBuffer.Data + first, drawList.VtxBuffer.Data + drawList.VtxBuffer.Size);
            });
            return result;
        };
        const auto uses_white = [](const atlas_draw &drawn) {
            const auto white = [&drawn](const ImDrawVert &vertex) {
                return vertex.uv.x == drawn.whitePixel.x && vertex.uv.y == drawn.whitePixel.y;
            };
            return !drawn.fill.empty() && std::all_of(drawn.fill.begin(), drawn.fill.end(), white);
        };
        const auto uses_lines = [](const atlas_draw &drawn) {
            const auto line = [&drawn](const ImDrawVert &vertex) {
                const bool start = vertex.uv.x == drawn.lines.x && vertex.uv.y == drawn.lines.y;
                const bool end = vertex.uv.x == drawn.lines.z && vertex.uv.y == drawn.lines.w;
                return start || end;
            };
            return !drawn.line.empty() && std::all_of(drawn.line.begin(), drawn.line.end(), line);
        };

        const atlas_draw before = draw();
        CHECK(uses_white(before));
        CHECK(uses_lines(before));
        CHECK(icons.cached_meshes() == 2);

        // A wider texture moves every custom rectangle of the atlas, the white pixel and the lines included.
        ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
        atlas.TexDesiredWidth = atlas.TexWidth * 2;
        REQUIRE(atlas.Build());
        const atlas_draw rebuilt = draw();
        REQUIRE((rebuilt.whitePixel.x != before.whitePixel.x || rebuilt.whitePixel.y != before.whitePixel.y));
        CHECK(uses_white(rebuilt));
        CHECK(uses_lines(rebuilt));
        CHECK(icons.cached_meshes() == 2);

        // Only the lines moved, the white pixel did not: the meshes are rebuilt all the same.
        const f32 texel = 1.0f / static_cast<f32>(atlas.TexWidth);
        atlas.TexUvLines[1] = ImVec4(
          rebuilt.lines.x + texel,
          rebuilt.lines.y,
          rebuilt.lines.z + texel,
          rebuilt.lines.w
        );
        const atlas_draw shifted = draw();
        REQUIRE(shifted.whitePixel.x == rebuilt.whitePixel.x);
        REQUIRE(shifted.lines.x != rebuilt.lines.x);
        CHECK(uses_lines(shifted));
        CHECK(icons.cached_meshes() == 2);
    }

    TEST_CASE("regression - verifyC-1 a shape with no stroke is not bounded by an inherited stroke width or dash") {
        // SVG's initial stroke width of 1 is wider than this viewBox, but the square has no stroke.
        const std::string_view small = "<svg viewBox=\"0 0 .5 .5\"><rect width=\".5\" height=\".5\"/></svg>";
        const icon_parse_result smallParsed = parse_icon_svg(small);
        REQUIRE_MESSAGE(smallParsed.ok(), describe(smallParsed.problems));
        // An enlarging group scales the width the square inherits to 20 and its dash past the largest float.
        const std::string_view enlarged =
          "<g transform=\"scale(20)\" stroke-dasharray=\"1e38\"><rect width=\".5\" height=\".5\"/></g>";
        const icon_parse_result enlargedParsed = parse_body(enlarged);
        REQUIRE_MESSAGE(enlargedParsed.ok(), describe(enlargedParsed.problems));

        // Both draw their fill, its opaque edge half a pixel inside the square: the whole icon, or 10 px of it.
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        CONJURE_REQUIRE_OK(icons.add("test.small", small));
        CONJURE_REQUIRE_OK(icons.add("test.enlarged", square_icon(enlarged)));
        const rect smallCore = bounds_of(drawn_vertices(frame, "test.small", 16.0f), 255);
        CHECK(kit_test::near(smallCore, rect{math::vec2(0.5f, 0.5f), math::vec2(15.5f, 15.5f)}, 0.01f));
        const rect enlargedCore = bounds_of(drawn_vertices(frame, "test.enlarged", 16.0f), 255);
        CHECK(kit_test::near(enlargedCore, rect{math::vec2(0.5f, 0.5f), math::vec2(9.5f, 9.5f)}, 0.01f));

        // Stroked, the same shapes are refused as before.
        const std::string_view smallStroked =
          "<svg viewBox=\"0 0 .5 .5\" stroke=\"currentColor\"><rect width=\".5\" height=\".5\"/></svg>";
        CHECK(has_problem(parse_icon_svg(smallStroked), "svg.rect[0]", "wider than"));
        const std::string_view enlargedStroked =
          "<g transform=\"scale(20)\" stroke-dasharray=\"1e38\" stroke=\"currentColor\" stroke-width=\".1\">"
          "<rect width=\".5\" height=\".5\"/></g>";
        CHECK(has_problem(parse_body(enlargedStroked), "svg.g[0].rect[0]", "dash length is out of range"));
    }

    TEST_CASE("regression - verifyC-2 a lone moveto draws nothing, a zero-length subpath draws its caps") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        // Registers a stroke two units wide along the path data, with more attributes, and returns what it draws.
        const auto draw_path = [&](const std::string &name, std::string_view data, std::string_view more) {
            const std::string body = std::format(
              "<path d=\"{}\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" {}/>",
              data,
              more
            );
            CONJURE_REQUIRE_OK(icons.add(name, square_icon(body)));
            return drawn_vertices(frame, name, 16.0f);
        };

        SUBCASE("a moveto with nothing drawn after it adds nothing, before a subpath, after one or alone") {
            for (const std::string_view cap : {"round", "square"}) {
                CAPTURE(cap);
                const std::string style = std::format("stroke-linecap=\"{}\"", cap);
                const std::vector<ImDrawVert> line = draw_path(std::format("test.line.{}", cap), "M5 5L9 9", style);
                REQUIRE_FALSE(line.empty());
                const std::string leading = std::format("test.leading.{}", cap);
                CHECK(vertex_keys(draw_path(leading, "M0 0M5 5L9 9", style)) == vertex_keys(line));
                const std::string trailing = std::format("test.trailing.{}", cap);
                CHECK(vertex_keys(draw_path(trailing, "M5 5L9 9M14 14", style)) == vertex_keys(line));
                CHECK(draw_path(std::format("test.lone.{}", cap), "M8 8", style).empty());
            }
        }
        SUBCASE("a moveto followed by a closepath or by segments that go nowhere shows its caps, dashed or not") {
            const std::array<std::string_view, 4> zeroLength = {"M8 8z", "M8 8L8 8", "M8 8h0z", "M8 8c0 0 0 0 0 0"};
            for (const std::string_view cap : {"butt", "round", "square"}) {
                CAPTURE(cap);
                const std::string style = std::format("stroke-linecap=\"{}\"", cap);
                const std::string dashed = style + " stroke-dasharray=\"2 2\"";
                const std::vector<ImDrawVert> dot = draw_path(std::format("test.dot.{}", cap), "M8 8h0", style);
                for (usize index = 0; index < zeroLength.size(); ++index) {
                    CAPTURE(zeroLength[index]);
                    const std::string name = std::format("test.zero.{}.{}", cap, index);
                    CHECK(vertex_keys(draw_path(name, zeroLength[index], style)) == vertex_keys(dot));
                    CHECK(vertex_keys(draw_path(name + ".dashed", zeroLength[index], dashed)) == vertex_keys(dot));
                }
            }
            // The caps: none for butt, a disc around the point for round, a square as wide as the stroke for square.
            CHECK(drawn_vertices(frame, "test.dot.butt", 16.0f).empty());
            const rect disc = bounds_of(drawn_vertices(frame, "test.dot.round", 16.0f));
            CHECK(near(math::vec2((disc.min.x + disc.max.x) * 0.5f, (disc.min.y + disc.max.y) * 0.5f), {8.0f, 8.0f}));
            CHECK(disc.width() >= 2.0f);
            const rect square = bounds_of(drawn_vertices(frame, "test.dot.square", 16.0f));
            CHECK(kit_test::near(square, rect{math::vec2(7.0f, 7.0f), math::vec2(9.0f, 9.0f)}, 0.001f));
        }
    }

    TEST_CASE("regression - icons-open-1 a disc is round at every size, and one under half a pixel still draws") {
        kit_test::kit_test_frame frame;
        icon_registry &icons = frame.kit().icons();
        // A round dot as wide as the stroke at the middle of a 16-unit box, alone in its mesh: ImGui's anti-aliased
        // fill of a polygon, whose transparent fringe vertices sit half a pixel outside each corner along its normal.
        const auto dot_of = [&](f32 width, f32 pixelSize) {
            const std::string name = std::format("test.dot.{}.{}", width, pixelSize);
            if (!icons.contains(name)) {
                const std::string body = std::format(
                  "<path d=\"M8 8h0\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"{}\" "
                  "stroke-linecap=\"round\"/>",
                  width
                );
                CONJURE_REQUIRE_OK(icons.add(name, square_icon(body)));
            }
            return drawn_vertices(frame, name, pixelSize);
        };

        // From a radius of half a pixel to the widest stroke at the largest size.
        struct dot_case {
            f32 width = 0.0f;               // in viewBox units
            f32 pixelSize = 0.0f;
        };
        const std::array<dot_case, 8> cases = {{
            {1.0f, 16.0f}, {1.5f, 16.0f}, {2.0f, 16.0f}, {4.0f, 16.0f}, {8.0f, 16.0f}, {16.0f, 16.0f}, {16.0f, 64.0f},
            {16.0f, ICON_MAX_PIXEL_SIZE},
        }};
        usize previousSides = 0;
        for (const dot_case &dot : cases) {
            CAPTURE(dot.width);
            CAPTURE(dot.pixelSize);
            const f32 unit = dot.pixelSize / 16.0f;
            const f32 radius = dot.width * unit * 0.5f;
            const math::vec2 centre(8.0f * unit, 8.0f * unit);
            const std::vector<ImDrawVert> vertices = dot_of(dot.width, dot.pixelSize);
            std::vector<f32> fringe = {};
            for (const ImDrawVert &vertex : vertices) {
                if (((vertex.col >> IM_COL32_A_SHIFT) & 0xFFu) == 0) {
                    fringe.push_back(std::hypot(vertex.pos.x - centre.x, vertex.pos.y - centre.y));
                }
            }
            REQUIRE(fringe.size() >= 3);
            // One fringe vertex per side, all as far from the dot: a regular polygon around it.
            const f32 nearest = *std::min_element(fringe.begin(), fringe.end());
            const f32 furthest = *std::max_element(fringe.begin(), fringe.end());
            CHECK(furthest - nearest <= 2.0e-3f);
            // At least 12 sides however small it is (no corner turns by more than 30 degrees), more as it grows.
            const usize sides = fringe.size();
            CHECK(sides >= 12);
            CHECK(sides >= previousSides);
            previousSides = sides;
            // Its outline is the circle of the stroke's half width, no side further from it than a flattened curve.
            const f32 halfTurn = std::numbers::pi_v<f32> / static_cast<f32>(sides);
            const f32 outline = furthest - 0.5f / std::cos(halfTurn);
            CHECK(std::abs(outline - radius) <= 2.0e-3f);
            CHECK(outline * (1.0f - std::cos(halfTurn)) <= ICON_FLATTEN_TOLERANCE);
            // A corner lies on the axis, so the cap at the end of a level stroke reaches exactly as far as it should.
            const bool onAxis = std::any_of(vertices.begin(), vertices.end(), [&](const ImDrawVert &vertex) {
                return std::abs(vertex.pos.y - centre.y) <= 2.0e-3f &&
                  std::abs(vertex.pos.x - centre.x - furthest) <= 2.0e-3f;
            });
            CHECK(onAxis);
        }
        CHECK(previousSides > 12);

        // ImGui strokes a line thinner than a pixel one pixel wide, and drops a circle under half a pixel's radius:
        // the dot of a half-unit stroke is the dot of a one-unit stroke, not nothing.
        const std::vector<ImDrawVert> thin = dot_of(0.5f, 16.0f);
        CHECK_FALSE(thin.empty());
        CHECK(vertex_keys(thin) == vertex_keys(dot_of(1.0f, 16.0f)));
    }

    TEST_CASE("regression - phase3b v8 entity.group reads as four outlined squares at 12, 14 and 16 px") {
        // Drawn white on the test window and rasterised: each square's middle and the gaps between the squares stay
        // dark, each square's sides light. The first drawing's squares lay 0.8 units apart with their strokes centred
        // on whole units, so at 14 px the gaps filled in grey and the four read as one block with dark dots.
        kit_test::kit_test_frame frame(math::vec2(64.0f, 64.0f));
        const math::vec2 corner(16.0f, 16.0f);
        for (const f32 size : {12.0f, 14.0f, 16.0f}) {
            CAPTURE(size);
            (void) frame.frame([&] {
                const token_set &tokens = frame.kit().tokens();
                ImDrawList &drawList = *ImGui::GetWindowDrawList();
                (void) frame.kit().icons().draw(drawList, "entity.group", corner, size, WHITE, tokens, icon_tint::OWN);
            });
            ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
            unsigned char *pixels = nullptr;
            int width = 0;
            int height = 0;
            atlas.GetTexDataAsRGBA32(&pixels, &width, &height);
            testing::soft_raster raster(64, 64);
            raster.add_texture(testing::raster_texture{
              static_cast<u64>(atlas.TexID),
              static_cast<u32>(width),
              static_cast<u32>(height),
              pixels
            });
            raster.clear(core::rgba8{0, 0, 0, 255});
            REQUIRE(ImGui::GetDrawData() != nullptr);
            (void) raster.draw(*ImGui::GetDrawData());
            // How far a pixel is from the window's own background towards the icon's white.
            const f32 background = static_cast<f32>(raster.pixel(2, 2).r);
            const auto coverage = [&](f32 x, f32 y) {
                const f32 level = static_cast<f32>(raster.pixel(static_cast<u32>(x), static_cast<u32>(y)).r);
                return (level - background) / (255.0f - background);
            };
            // In viewBox units (14 a side) to pixels.
            const f32 unit = size / 14.0f;
            const auto at = [&](f32 units) {
                return std::floor(corner.x + units * unit);
            };
            // The least coverage of the pixels whose centres lie strictly between two places along a line.
            const auto darkest_between = [&](f32 fromUnits, f32 toUnits, f32 acrossUnits, bool horizontal) {
                f32 least = 1.0f;
                for (f32 along = at(fromUnits); along <= at(toUnits); along += 1.0f) {
                    const f32 x = horizontal ? along : at(acrossUnits);
                    const f32 y = horizontal ? at(acrossUnits) : along;
                    least = std::min(least, coverage(x, y));
                }
                return least;
            };
            constexpr f32 DARK = 0.35f;
            constexpr f32 LIGHT = 0.6f;
            for (const f32 row : {3.5f, 10.5f}) {
                CAPTURE(row);
                // The gap between the left and right squares, and the middle of each square.
                CHECK(darkest_between(6.0f, 8.0f, row, true) <= DARK);
                CHECK(darkest_between(2.5f, 4.5f, row, true) <= DARK);
                CHECK(darkest_between(9.5f, 11.5f, row, true) <= DARK);
                // The squares' left and right sides.
                for (const f32 side : {1.5f, 5.5f, 8.5f, 12.5f}) {
                    CAPTURE(side);
                    CHECK(coverage(at(side), at(row)) >= LIGHT);
                }
                // The gap between the top and bottom squares, down the same column.
                CHECK(darkest_between(6.0f, 8.0f, row, false) <= DARK);
            }
        }
    }
}
