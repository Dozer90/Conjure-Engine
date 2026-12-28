#include "conjure/testing/doctest.h"

#include "../ui_test_support.h"
#include "ui/model/document.h"
#include "ui/model/program.h"

#include "conjure/ui/handles.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_registry.h"

#include <array>
#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The layout model as documents write it (docs/design/19_ui_system.md 11.1 to 11.3, 18.8): placement in and out of a
// container, the containers' parameters, the render transform, opacity, clipping, 9-slice insets, the root's aspect
// frame and the properties of these that a binding writes.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::detail;
using namespace conjure::ui::testing;

namespace {

    using sides = std::array<f32, 4>;
    using pair = std::array<f32, 2>;

    // A document with the root node 'root' (its JSON without the braces and the id 1) and 'rootMembers' beside it. The
    // contract has At (FLOAT), Face (ASSET) and Count (INT); the root starts on line 5.
    [[nodiscard]] std::string layout_document(std::string_view root, std::string_view rootMembers = {}) {
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 10,
"nextMemberId": 10, "contract": {"name": "Menu", "properties": [
{"id": 1, "name": "At", "kind": "FLOAT", "default": 0.5}, {"id": 2, "name": "Face", "kind": "ASSET", "default": ""},
{"id": 3, "name": "Count", "kind": "INT", "default": 0}]},
"root": {"id": 1, )";
        text += root;
        text += "}";
        text += rootMembers;
        text += "}";
        return text;
    }

    [[nodiscard]] core::result<parsed_document> read(std::string_view text, std::vector<ui_diagnostic> &diagnostics) {
        return parse_document(text, "assets://ui/menu.ui.json", diagnostics);
    }

    [[nodiscard]] parsed_document accepted(std::string_view root, std::string_view rootMembers = {}) {
        std::vector<ui_diagnostic> diagnostics = {};
        core::result<parsed_document> parsed = read(layout_document(root, rootMembers), diagnostics);
        REQUIRE_MESSAGE(parsed.has_value(), (diagnostics.empty() ? "" : diagnostics[0].message));
        return std::move(parsed).value();
    }

    [[nodiscard]] ui_diagnostic refused(std::string_view root, std::string_view rootMembers = {}) {
        std::vector<ui_diagnostic> diagnostics = {};
        CONJURE_CHECK_ERROR(read(layout_document(root, rootMembers), diagnostics), ui_error::DOCUMENT_INVALID);
        REQUIRE_MESSAGE(diagnostics.size() == 1, "diagnostics: " << diagnostics.size());
        return diagnostics[0];
    }

    // 'child', a node without its braces, as node 2 of a parent of type 'parent' (its type and parameters).
    [[nodiscard]] std::string child_of(std::string_view parent, std::string_view child) {
        std::string root = R"("type": )";
        root += parent;
        root += R"(, "children": [{"id": 2, )";
        root += child;
        root += "}]";
        return root;
    }

    [[nodiscard]] std::string child_layout(std::string_view parent, std::string_view layout) {
        return child_of(parent, std::string(R"("type": "panel", "layout": )") + std::string(layout));
    }

    constexpr std::string_view PANEL = R"("panel")";
    constexpr std::string_view ROW_STACK = R"("stack", "axis": "ROW")";
    constexpr std::string_view OVERLAY = R"("overlay")";
}

TEST_CASE("layout forms - a child of a container needs no anchor and takes a share, an alignment and a margin") {
    const parsed_document parsed = accepted(child_layout(
      ROW_STACK,
      R"({"x": {"size": {"mode": "FILL", "weight": 2, "min": 10, "max": 90}}, "y": {"align": "CENTRE"},
"margin": [1, 2, 3, 4], "padding": [5, 6, 7, 8]})"
    ));
    const program_node &node = parsed.program.nodes[1];
    CHECK(node.x.size == axis_placement::size_mode::FILL);
    CHECK(node.x.weight == 2.0f);
    CHECK(node.x.sizeMin == 10.0f);
    CHECK(node.x.sizeMax == 90.0f);
    CHECK(node.x.align == child_align::INHERIT);
    CHECK(node.y.align == child_align::CENTRE);
    CHECK(node.y.size == axis_placement::size_mode::FIT);
    CHECK(node.margin == sides{1.0f, 2.0f, 3.0f, 4.0f});
    CHECK(node.padding == sides{5.0f, 6.0f, 7.0f, 8.0f});
    CHECK(parsed.warnings.empty());

    // The anchor a child has beside its size is read, so it stays when the node moves out of the container.
    const parsed_document anchored = accepted(child_layout(OVERLAY, R"({"x": {"anchor": 1, "position": -4}})"));
    CHECK(anchored.program.nodes[1].x.anchor == 1.0f);
    CHECK(refused(child_layout(OVERLAY, R"({"x": {"anchor": 2}})")).code == "UI_LAYOUT_INVALID");
    // It has no effect here, and neither has a position or insets, which are checked all the same.
    REQUIRE(anchored.warnings.size() == 1);
    CHECK(anchored.warnings[0].code == "UI_PLACEMENT_UNUSED");
    CHECK(anchored.warnings[0].pointer == "/root/children/0/layout/x/anchor");
    const parsed_document inset = accepted(child_layout(ROW_STACK, R"({"y": {"insets": [1, 2]}})"));
    REQUIRE(inset.warnings.size() == 1);
    CHECK(inset.warnings[0].pointer == "/root/children/0/layout/y/insets");
    CHECK(refused(child_layout(ROW_STACK, R"({"x": {"insets": 7}})")).pointer ==
          "/root/children/0/layout/x/insets");
    CHECK(refused(child_layout(ROW_STACK, R"({"x": {"position": "left"}})")).pointer ==
          "/root/children/0/layout/x/position");

    // A safe area only insets its content, so its children keep their anchors, as a panel's do.
    CHECK(refused(child_layout(R"("safe_area")", R"({"x": {"size": {"mode": "FIT"}}})")).pointer ==
          "/root/children/0/layout/x/anchor");
    CHECK(refused(child_layout(PANEL, R"({"x": {"size": {"mode": "FIT"}}})")).code == "UI_SCHEMA");
}

TEST_CASE("layout forms - sizes, weights, alignments and sides are checked where they are written") {
    CHECK(refused(child_layout(ROW_STACK, R"({"x": {"size": {"mode": "BIG", "value": 3}}})")).message ==
          "\"mode\" must be FIT, FIXED or FILL, not 'BIG'");
    CHECK(refused(child_layout(ROW_STACK, R"({"x": {"size": {"mode": "FILL", "weight": 0}}})")).pointer ==
          "/root/children/0/layout/x/size/weight");
    for (const std::string_view weight : {"1e37", "1000001", "1e-38", "0.0000009"}) {
        CAPTURE(weight);
        const std::string size = R"({"x": {"size": {"mode": "FILL", "weight": )" + std::string(weight) + "}}}";
        CHECK(refused(child_layout(ROW_STACK, size)).message == "a \"weight\" is from 0.000001 to 1000000");
    }
    for (const std::string_view weight : {"1000000", "0.000001"}) {
        CAPTURE(weight);
        const std::string size = R"({"x": {"size": {"mode": "FILL", "weight": )" + std::string(weight) + "}}}";
        CHECK(accepted(child_layout(ROW_STACK, size)).warnings.empty());
    }
    CHECK(refused(child_layout(ROW_STACK, R"({"x": {"size": {"weight": 2}}})")).message ==
          "only a FILL size has a \"weight\"");
    CHECK(refused(child_layout(ROW_STACK, R"({"x": {"weight": 2}})")).code == "UI_SCHEMA");
    CHECK(refused(child_layout(PANEL, R"({"x": {"anchor": 0, "size": {"mode": "FILL", "weight": 2}}})")).code ==
          "UI_LAYOUT_INVALID");
    CHECK(refused(child_layout(ROW_STACK, R"({"y": {"align": "MIDDLE"}})")).code == "UI_SCHEMA");

    // A stack, a wrap and a scroll view align across the axis they run along only; an overlay on both.
    const ui_diagnostic along = refused(child_layout(ROW_STACK, "{\n\"x\":\n{\"align\": \"END\"}}"));
    CHECK(along.code == "UI_LAYOUT_INVALID");
    CHECK(along.pointer == "/root/children/0/layout/x/align");
    CHECK(along.line == 7);
    CHECK(refused(child_layout(R"("wrap")", R"({"x": {"align": "END"}})")).pointer ==
          "/root/children/0/layout/x/align");
    CHECK(accepted(child_layout(R"("wrap")", R"({"y": {"align": "END"}})")).program.nodes[1].y.align ==
          child_align::END);
    CHECK(refused(child_layout(R"("scroll_view", "axis": "COLUMN")", R"({"y": {"align": "END"}})")).message ==
          "a scroll_view lays its children out along y and aligns them on x");
    CHECK(refused(child_layout(R"("stack", "axis": "COLUMN")", R"({"y": {"align": "END"}})")).pointer ==
          "/root/children/0/layout/y/align");
    const parsed_document both = accepted(child_layout(OVERLAY, R"({"x": {"align": "END"}, "y": {"align": "START"}})"));
    CHECK(both.program.nodes[1].x.align == child_align::END);
    CHECK(both.program.nodes[1].y.align == child_align::START);
    CHECK(refused(child_layout(PANEL, R"({"x": {"anchor": 0, "align": "END"}})")).code == "UI_LAYOUT_INVALID");

    CHECK(refused(child_layout(PANEL, R"({"padding": 4})")).message ==
          "\"padding\" must be [left, top, right, bottom]");
    CHECK(refused(child_layout(PANEL, R"({"padding": [1, 2, 3]})")).code == "UI_SCHEMA");
    CHECK(refused(child_layout(PANEL, R"({"padding": [0, 0, -1, 0]})")).code == "UI_LAYOUT_INVALID");
    CHECK(refused(child_layout(PANEL, R"({"padding": ["s", 0, 0, 0]})")).code == "UI_NOT_YET_SUPPORTED");
}

TEST_CASE("layout forms - a margin nobody uses is a warning, and the document imports") {
    const std::string anchored = child_layout(PANEL, R"({"x": {"anchor": 0}, "margin": [4, 0, 0, 0]})");
    const parsed_document parsed = accepted(anchored);
    REQUIRE(parsed.warnings.size() == 1);
    CHECK(parsed.warnings[0].code == "UI_MARGIN_UNUSED");
    CHECK(parsed.warnings[0].pointer == "/root/children/0/layout/margin");
    CHECK(parsed.warnings[0].line == 5);
    CHECK(accepted(child_layout(PANEL, R"({"margin": [0, 0, 0, 0]})")).warnings.empty());
    for (const std::string_view container : {R"("grid", "columns": 2)", R"("wrap")", R"("overlay")"}) {
        CAPTURE(container);
        CHECK(accepted(child_layout(container, R"({"margin": [4, 0, 0, 0]})")).warnings.empty());
    }
    const std::string_view scroll = R"("scroll_view", "axis": "ROW")";
    const parsed_document scrolled = accepted(child_layout(scroll, R"({"margin": [4, 0, 0, 0]})"));
    REQUIRE(scrolled.warnings.size() == 1);
    CHECK(scrolled.warnings[0].message.ends_with("the \"padding\" of the scroll_view insets this node"));

    // The author reads it in the import report.
    ui_import_fixture fixture;
    fixture.write("ui/menu.ui.json", layout_document(anchored));
    CONJURE_CHECK_OK(fixture.import("ui/menu.ui.json"));
    REQUIRE(fixture.warnings.size() == 1);
    CHECK(fixture.warnings[0].starts_with("5: UI_MARGIN_UNUSED at '/root/children/0/layout/margin': "));
}

TEST_CASE("layout forms - each container takes its own parameters") {
    const parsed_document stack = accepted(
      R"("type": "stack", "axis": "COLUMN", "gap": 8, "alignItems": "STRETCH", "justify": "SPACE_BETWEEN")"
    );
    const program_node &root = stack.program.nodes[0];
    CHECK(root.type == node_type::PANEL);
    CHECK(root.colour == std::array<f32, 4>{});
    CHECK(root.container.kind == container_kind::STACK);
    CHECK(root.container.axis == container_axis::COLUMN);
    CHECK(root.container.gap == 8.0f);
    CHECK(root.container.alignItems == child_align::STRETCH);
    CHECK(root.container.justify == container_justify::SPACE_BETWEEN);
    const container_layout plain = accepted(R"("type": "stack", "axis": "ROW")").program.nodes[0].container;
    CHECK(plain.alignItems == child_align::STRETCH);
    CHECK(plain.justify == container_justify::START);
    CHECK(plain.gap == 0.0f);

    const container_layout grid = accepted(R"("type": "grid", "columns": 8, "spacing": 4)").program.nodes[0].container;
    CHECK(grid.kind == container_kind::GRID);
    CHECK(grid.columns == 8);
    CHECK(grid.gap == 4.0f);
    const container_layout cells = accepted(R"("type": "grid", "cellSize": [128, 152])").program.nodes[0].container;
    CHECK(cells.columns == 0);
    CHECK(cells.cellSize == pair{128.0f, 152.0f});
    CHECK(accepted(R"("type": "wrap", "gap": 6)").program.nodes[0].container.gap == 6.0f);
    CHECK(accepted(R"("type": "scroll_view", "axis": "COLUMN")").program.nodes[0].container.kind ==
          container_kind::SCROLL_VIEW);
    CHECK(accepted(R"("type": "safe_area")").program.nodes[0].container.kind == container_kind::SAFE_AREA);

    CHECK(refused(R"("type": "stack")").pointer == "/root/axis");
    CHECK(refused(R"("type": "stack", "axis": "X")").message == "\"axis\" must be ROW or COLUMN, not 'X'");
    CHECK(refused(R"("type": "stack", "axis": "ROW", "gap": -1)").code == "UI_LAYOUT_INVALID");
    CHECK(refused(R"("type": "stack", "axis": "ROW", "gap": "s")").code == "UI_NOT_YET_SUPPORTED");
    CHECK(refused(R"("type": "stack", "axis": "ROW", "justify": "STRETCH")").code == "UI_SCHEMA");
    CHECK(refused(R"("type": "wrap", "justify": "START")").message ==
          "'justify' is not a member of a node of type 'wrap'");
    CHECK(refused(R"("type": "stack", "axis": "ROW", "colour": [1, 1, 1, 1])").code == "UI_SCHEMA");
    CHECK(refused(R"("type": "panel", "axis": "ROW")").code == "UI_SCHEMA");
    CHECK(refused(R"("type": "grid")").code == "UI_SCHEMA");
    CHECK(refused(R"("type": "grid", "columns": 2, "cellSize": [8, 8])").pointer == "/root/cellSize");
    CHECK(refused(R"("type": "grid", "columns": 0)").pointer == "/root/columns");
    CHECK(refused(R"("type": "grid", "cellSize": [8, 0])").code == "UI_LAYOUT_INVALID");
    // Forms of a later version on a container that runs: refused by the reader, or set aside.
    CHECK(accepted(R"("type": "grid", "cellSize": [8, 8], "columns": {"list": [{"size": {"mode": "FILL"}}]})")
            .later.size() == 1);
    // A column set gives a grid no columns of its own, and is held to its own rules there as on a stack.
    CHECK(refused(R"("type": "grid", "columns": {"list": [{"size": {"mode": "FILL"}}]})").pointer ==
          "/root/columns");
    CHECK(refused(R"("type": "grid", "cellSize": [8, 8], "columns": {"gap": 8, "list": []})").pointer ==
          "/root/columns/list");
    CHECK(refused(R"("type": "grid", "cellSize": [8, 8], "columns": {"list": [{"size": {"mode": "FIT"}}]})").code ==
          "UI_COLUMN_FIT");
    CHECK(accepted(R"("type": "scroll_view", "axis": "ROW", "paging": true)").later.size() == 1);
}

TEST_CASE("layout forms - a split has two panes") {
    constexpr std::string_view TWO = R"(, "children": [{"id": 2, "type": "panel"}, {"id": 3, "type": "panel"}])";
    const container_layout split = accepted(
      std::string(R"("type": "split", "axis": "ROW", "ratio": 0.65, "minFirst": 480, "minSecond": 320)") +
      std::string(TWO)
    ).program.nodes[0].container;
    CHECK(split.kind == container_kind::SPLIT);
    CHECK(split.ratio == 0.65f);
    CHECK(split.minFirst == 480.0f);
    CHECK(split.minSecond == 320.0f);
    CHECK(split.divider == 8.0f);

    for (const std::string_view children : {
           "", R"(, "children": [])", R"(, "children": [{"id": 2, "type": "panel"}])",
           R"(, "children": [{"id": 2, "type": "panel"}, {"id": 3, "type": "panel"}, {"id": 4, "type": "panel"}])"
         }) {
        CAPTURE(children);
        const ui_diagnostic problem = refused(std::string(R"("type": "split", "axis": "ROW")") + std::string(children));
        CHECK(problem.code == "UI_SPLIT_CHILDREN");
        CHECK(problem.pointer == "/root/children");
    }
    CHECK(refused(std::string(R"("type": "split", "axis": "ROW", "ratio": 1.5)") + std::string(TWO)).pointer ==
          "/root/ratio");
}

TEST_CASE("layout forms - the render transform, opacity, clip, slice and fullBleed") {
    const parsed_document parsed = accepted(child_of(
      PANEL,
      R"("type": "image", "opacity": 0.25, "clip": true, "fullBleed": true, "slice": [1, 2, 3, 4],
"renderTransform": {"translate": [10, -5], "rotate": 30, "scale": [2, 0.5], "skew": [-80, 80]})"
    ));
    const program_node &node = parsed.program.nodes[1];
    CHECK(node.opacity == 0.25f);
    CHECK(node.clip);
    CHECK(node.fullBleed);
    CHECK(node.slice == std::array<u16, 4>{1, 2, 3, 4});
    CHECK(node.transform.translate == pair{10.0f, -5.0f});
    CHECK(node.transform.rotate == 30.0f);
    CHECK(node.transform.scale == pair{2.0f, 0.5f});
    CHECK(node.transform.skew == pair{-80.0f, 80.0f});

    const program_node &plain = parsed.program.nodes[0];
    CHECK(plain.opacity == 1.0f);
    CHECK_FALSE(plain.clip);
    CHECK_FALSE(plain.fullBleed);
    CHECK(plain.transform == render_transform{});
    CHECK(plain.transform.scale == pair{1.0f, 1.0f});

    const ui_diagnostic steep = refused(R"("type": "panel", "renderTransform": {"skew": [0, 80.5]})");
    CHECK(steep.code == "UI_SKEW_RANGE");
    CHECK(steep.pointer == "/root/renderTransform/skew");
    CHECK(steep.message == "a skew is from -80 to 80 degrees");
    CHECK(refused(R"("type": "panel", "renderTransform": {"scale": 2})").code == "UI_SCHEMA");
    CHECK(refused(R"("type": "panel", "renderTransform": {"offset": [1, 1]})").code == "UI_SCHEMA");
    CHECK(refused(R"("type": "panel", "renderTransform": [])").code == "UI_SCHEMA");
    CHECK(refused(R"("type": "panel", "opacity": 1.5)").pointer == "/root/opacity");
    CHECK(refused(R"("type": "panel", "clip": 1)").code == "UI_SCHEMA");
    for (const std::string_view slice : {"4", "[1, 2, 3]", "[1, 2, 3, -4]", "[1, 2, 3, 4.5]", "[1, 2, 3, 65536]"}) {
        CAPTURE(slice);
        CHECK(refused(std::string(R"("type": "image", "slice": )") + std::string(slice)).pointer == "/root/slice");
    }
    CHECK(refused(R"("type": "label", "slice": [1, 1, 1, 1])").code == "UI_SCHEMA");
}

TEST_CASE("layout forms - the root's aspect frame is bounds, a ratio or a maximum") {
    const auto frame = [](std::string_view rootMembers) {
        const parsed_document parsed = accepted(R"("type": "panel")", rootMembers);
        return pair{parsed.program.aspectMin, parsed.program.aspectMax};
    };
    CHECK(frame("") == pair{0.0f, 0.0f});
    CHECK(frame(R"(, "aspect": {"min": 1.25, "max": 2.5})") == pair{1.25f, 2.5f});
    CHECK(frame(R"(, "aspect": {"min": 1.25})") == pair{1.25f, 0.0f});
    CHECK(frame(R"(, "aspect": {"max": 2.5})") == pair{0.0f, 2.5f});
    CHECK(frame(R"(, "aspect": {"min": 2, "max": 2})") == pair{2.0f, 2.0f});
    CHECK(frame(R"(, "aspect": {"ratio": 1.75})") == pair{1.75f, 1.75f});
    CHECK(frame(R"(, "aspect": {"ratio": 1.75, "fit": "CONTAIN"})") == pair{1.75f, 1.75f});
    CHECK(frame(R"(, "maxAspect": 2.5)") == pair{0.0f, 2.5f});

    struct refusal {
        std::string_view members = {};
        std::string_view pointer = {};
        std::string_view message = {};
    };
    constexpr std::string_view POSITIVE = "must be a number above 0, width over height";
    for (const refusal &entry : {
           refusal{R"(, "aspect": {})", "/aspect", "needs \"min\", \"max\" or \"ratio\""},
           refusal{R"(, "aspect": {"min": 0})", "/aspect/min", POSITIVE},
           refusal{R"(, "aspect": {"max": -1})", "/aspect/max", POSITIVE},
           refusal{R"(, "aspect": {"max": "wide"})", "/aspect/max", POSITIVE},
           refusal{R"(, "aspect": {"ratio": 0})", "/aspect/ratio", POSITIVE},
           refusal{R"(, "aspect": {"min": 2, "max": 1})", "/aspect/min", "\"min\" is above \"max\""},
           refusal{R"(, "aspect": {"ratio": 2, "max": 3})", "/aspect/ratio", "not both"},
           refusal{R"(, "aspect": {"max": 3, "fit": "CONTAIN"})", "/aspect/fit", "goes with \"ratio\""},
           refusal{R"(, "aspect": {"ratio": 2, "fit": "COVER"})", "/aspect/fit", "must be CONTAIN"},
           refusal{R"(, "maxAspect": 0)", "/maxAspect", POSITIVE},
           refusal{R"(, "maxAspect": 2, "aspect": {"max": 2})", "/maxAspect", "not both"},
         }) {
        CAPTURE(entry.members);
        const ui_diagnostic problem = refused(R"("type": "panel")", entry.members);
        CHECK(problem.code == "UI_ASPECT_INVALID");
        CHECK(problem.pointer == entry.pointer);
        CHECK_MESSAGE(problem.message.find(entry.message) != std::string::npos, problem.message);
    }
    CHECK(refused(R"("type": "panel")", R"(, "aspect": 1.75)").code == "UI_SCHEMA");
    CHECK(refused(R"("type": "panel")", R"(, "aspect": {"width": 16})").code == "UI_SCHEMA");
}

TEST_CASE("layout forms - a node's own aspect is checked, then refused until layout runs it") {
    const parsed_document parsed = accepted(child_layout(
      PANEL,
      R"({"x": {"anchor": 0, "size": {"mode": "FIXED", "value": 320}}, "y": {"anchor": 0, "size": {"mode": "FIT"}},
"aspect": {"ratio": 1.5}})"
    ));
    REQUIRE(parsed.later.size() == 1);
    CHECK(parsed.later[0].code == "UI_NOT_YET_SUPPORTED");
    CHECK(parsed.later[0].pointer == "/root/children/0/layout/aspect");
    REQUIRE(parsed.warnings.size() == 1);
    CHECK(parsed.warnings[0].code == "UI_ASPECT_SIZE_IGNORED");
    CHECK(accepted(child_layout(
      PANEL,
      R"({"y": {"anchor": 0, "size": {"mode": "FIXED", "value": 9}}, "aspect": {"ratio": "At", "follow": "HEIGHT"}})"
    )).warnings.empty());

    CHECK(refused(child_layout(PANEL, R"({"aspect": {"follow": "WIDTH"}})")).pointer ==
          "/root/children/0/layout/aspect/ratio");
    CHECK(refused(child_layout(PANEL, R"({"aspect": {"ratio": 0}})")).code == "UI_LAYOUT_INVALID");
    CHECK(refused(child_layout(PANEL, R"({"aspect": {"ratio": 2, "follow": "DEPTH"}})")).code == "UI_SCHEMA");

    std::vector<ui_diagnostic> diagnostics = {};
    const std::string text = layout_document(child_layout(PANEL, R"({"aspect": {"ratio": 2}})"));
    CONJURE_CHECK_ERROR(parse_ui_contract(text, "assets://ui/menu.ui.json", diagnostics), ui_error::DOCUMENT_INVALID);
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics[0].code == "UI_NOT_YET_SUPPORTED");
    CHECK(diagnostics[0].file == "assets://ui/menu.ui.json");
}

TEST_CASE("layout forms - bindings write anchors, opacity, a label's font and a split's ratio") {
    const auto bound = [](std::string_view root, std::string_view prop, std::string_view source) {
        const std::string bindings = std::string(R"(, "bindings": [{"node": 2, "prop": ")") + std::string(prop) +
          R"(", "source": ")" + std::string(source) + "\"}]";
        std::vector<ui_diagnostic> diagnostics = {};
        core::result<parsed_document> parsed = read(layout_document(root, bindings), diagnostics);
        CHECK(diagnostics.size() <= 1);
        return std::pair(std::move(parsed), diagnostics.empty() ? std::string() : diagnostics[0].code);
    };
    const auto property_of = [&bound](std::string_view root, std::string_view prop, std::string_view source) {
        const auto result = bound(root, prop, source);
        REQUIRE_MESSAGE(result.first.has_value(), result.second);
        REQUIRE(result.first.value().program.bindings.size() == 1);
        return result.first.value().program.bindings[0].property;
    };
    const auto code_of = [&bound](std::string_view root, std::string_view prop, std::string_view source) {
        return bound(root, prop, source).second;
    };

    const std::string placed = child_layout(PANEL, R"({"x": {"anchor": 0}, "y": {"anchor": [0, 1]}})");
    CHECK(property_of(placed, "layout.x.anchor", "At") == node_property::ANCHOR_X);
    CHECK(property_of(placed, "layout.y.anchor.start", "At") == node_property::ANCHOR_START_Y);
    CHECK(property_of(placed, "layout.y.anchor.end", "At") == node_property::ANCHOR_END_Y);
    CHECK(property_of(placed, "opacity", "At") == node_property::OPACITY);
    CHECK(code_of(placed, "layout.x.anchor.start", "At") == "UI_BIND_TARGET_INVALID");
    CHECK(code_of(placed, "layout.y.anchor", "At") == "UI_BIND_TARGET_INVALID");
    CHECK(code_of(placed, "opacity", "Count") == "UI_KIND_MISMATCH");
    CHECK(code_of(placed, "ratio", "At") == "UI_BIND_TARGET_INVALID");
    CHECK(code_of(placed, "font", "Face") == "UI_BIND_TARGET_INVALID");
    CHECK(code_of(placed, "scroll.y.position", "At") == "UI_NOT_YET_SUPPORTED");

    // A container places its children, so their anchors take no binding.
    const std::string arranged = child_layout(ROW_STACK, R"({"x": {"anchor": 0}, "y": {"anchor": [0, 1]}})");
    CHECK(code_of(arranged, "layout.x.anchor", "At") == "UI_BIND_TARGET_INVALID");
    CHECK(code_of(arranged, "layout.y.anchor.end", "At") == "UI_BIND_TARGET_INVALID");
    CHECK(property_of(arranged, "opacity", "At") == node_property::OPACITY);
    // A container draws no box, so it has no colour to bind.
    CHECK(code_of(child_of(PANEL, R"("type": "overlay")"), "visible", "At") == "UI_KIND_MISMATCH");
    CHECK(code_of(child_of(PANEL, R"("type": "overlay")"), "colour", "At") == "UI_BIND_TARGET_INVALID");

    const std::string split = child_of(PANEL, R"("type": "split", "axis": "ROW",
"children": [{"id": 3, "type": "panel"}, {"id": 4, "type": "panel"}])");
    CHECK(property_of(split, "ratio", "At") == node_property::SPLIT_RATIO);

    // A property that says which asset it holds is bound where that one belongs.
    const auto typed = [](std::string_view type, std::string_view node, std::string_view prop) {
        std::string text = layout_document(
          child_of(PANEL, node),
          std::string(R"(, "bindings": [{"node": 2, "prop": ")") + std::string(prop) + R"(", "source": "Face"}])"
        );
        const std::string_view plain = R"("name": "Face", "kind": "ASSET")";
        const std::string named = std::string(plain) + R"(, "assetType": ")" + std::string(type) + "\"";
        text.replace(text.find(plain), plain.size(), named);
        std::vector<ui_diagnostic> diagnostics = {};
        const core::result<parsed_document> parsed = read(text, diagnostics);
        return parsed.has_value() ? std::string() : diagnostics[0].code;
    };
    CHECK(typed("font", R"("type": "label")", "font").empty());
    CHECK(typed("image", R"("type": "label")", "font") == "UI_KIND_MISMATCH");
    CHECK(typed("image", R"("type": "image")", "image").empty());
    CHECK(typed("font", R"("type": "image")", "image") == "UI_KIND_MISMATCH");

    // A bound font is its own family source: the value may be no font, which draws in the default one.
    const auto label = bound(child_of(PANEL, R"("type": "label")"), "font", "Face");
    REQUIRE_MESSAGE(label.first.has_value(), label.second);
    const ui_program &program = label.first.value().program;
    REQUIRE(program.bindings.size() == 1);
    CHECK(program.bindings[0].property == node_property::FONT);
    REQUIRE(program.textNodes.size() == 1);
    CHECK(program.textNodes[0].source == program_family_source::BOUND);
}

TEST_CASE("layout forms - a container's children stretch across it unless the document says otherwise") {
    // 18.1's HUD: the health bar gives no height, and its fill has no content to take one from. It is as high as the
    // row, or nothing would show.
    const parsed_document hud = accepted(
      R"("type": "panel", "children": [{"id": 2, "type": "stack", "axis": "ROW", "gap": 12,
"layout": {"x": {"anchor": [0, 1]}, "y": {"anchor": 0, "size": {"mode": "FIXED", "value": 72}}}, "children": [
{"id": 3, "type": "panel", "layout": {"x": {"size": {"mode": "FIXED", "value": 320}}}, "children": [
 {"id": 4, "type": "panel", "layout": {"x": {"anchor": [0, 1]}, "y": {"anchor": [0, 1]}}}]}]}])"
    );
    CHECK(hud.program.nodes[1].container.alignItems == child_align::STRETCH);
    CHECK(hud.program.nodes[2].y.align == child_align::INHERIT);
    for (const std::string_view container : {
           R"("overlay")", R"("grid", "columns": 2)", R"("scroll_view", "axis": "COLUMN")", R"("wrap")"
         }) {
        CAPTURE(container);
        const parsed_document parsed = accepted(child_of(container, R"("type": "panel")"));
        CHECK(parsed.program.nodes[0].container.alignItems == child_align::STRETCH);
        CHECK(parsed.program.nodes[1].x.align == child_align::INHERIT);
    }
}

TEST_CASE("layout forms - a container takes navigation and no picture") {
    CHECK(refused(R"("type": "overlay", "image": "assets://ui/bar.png")").code == "UI_SCHEMA");
    CHECK(refused(R"("type": "overlay", "slice": [1, 1, 1, 1])").code == "UI_SCHEMA");
    CHECK(refused(R"("type": "panel", "image": "assets://ui/bar.png")").code == "UI_NOT_YET_SUPPORTED");
    const parsed_document wraps = accepted(R"("type": "stack", "axis": "ROW", "wrap": true)");
    REQUIRE(wraps.later.empty());
    CHECK(wraps.program.nodes[0].wrapFocus);
    CHECK(accepted(R"("type": "stack", "axis": "ROW", "wrap": false)").later.empty());
    CHECK(refused(R"("type": "panel", "wrap": true)").code == "UI_SCHEMA");
}

TEST_CASE("layout forms - the layout survives encoding, and one that breaks its rules fails to decode") {
    const ui_program program = accepted(
      R"("type": "split", "axis": "COLUMN", "ratio": 0.25, "minFirst": 1, "minSecond": 2, "divider": 3, "opacity": 0.5,
"layout": {"x": {"anchor": [0.1, 0.9], "insets": [1, 2]}, "pivot": [0.2, 0.3], "padding": [1, 2, 3, 4]}, "children": [
{"id": 2, "type": "grid", "cellSize": [16, 24], "spacing": 5, "clip": true, "layout": {"margin": [5, 6, 7, 8]},
 "children": [{"id": 3, "type": "image", "slice": [9, 8, 7, 6], "fullBleed": true}]},
{"id": 4, "type": "stack", "axis": "COLUMN", "gap": 7, "alignItems": "END", "justify": "CENTRE",
 "renderTransform": {"translate": [1, 2], "rotate": 3, "scale": [4, 5], "skew": [6, 7]}, "children": [
 {"id": 5, "type": "label", "layout": {"x": {"align": "STRETCH"}, "y": {"size": {"mode": "FILL", "weight": 3}}}}]}])",
      R"(, "aspect": {"min": 1.5, "max": 2})"
    ).program;
    const core::result<ui_program> decoded = decode_program(encode_program(program));
    CONJURE_REQUIRE_OK(decoded);
    CHECK(decoded.value() == program);

    const auto broken = [&program](auto damage) {
        ui_program copy = program;
        damage(copy);
        CONJURE_CHECK_ERROR(decode_program(encode_program(copy)), ui_error::DOCUMENT_INVALID);
    };
    // One pane; a grid with columns and cells; no weight, too large a one and too small a one; a binding to an anchor
    // its container ignores.
    broken([](ui_program &copy) { copy.nodes[1].nextSibling = PROGRAM_NONE; });
    broken([](ui_program &copy) { copy.nodes[1].container.columns = 2; });
    broken([](ui_program &copy) { copy.nodes[1].container.cellSize = {}; });
    broken([](ui_program &copy) { copy.nodes[4].y.weight = 0.0f; });
    broken([](ui_program &copy) { copy.nodes[4].y.weight = 1.0e37f; });
    broken([](ui_program &copy) { copy.nodes[4].y.weight = 1.0e-38f; });
    broken([](ui_program &copy) { copy.nodes[3].container.alignItems = child_align::INHERIT; });
    broken([](ui_program &copy) {
        copy.bindings.push_back(program_binding{.node = 4, .property = node_property::ANCHOR_END_X, .source = 0});
    });
}

TEST_CASE("layout forms - the decoder holds a tree and its numbers to the reader's rules") {
    constexpr f32 ENDLESS = std::numeric_limits<f32>::infinity();
    constexpr f32 NOT_A_NUMBER = std::numeric_limits<f32>::quiet_NaN();
    // 0 a panel; 1 a stack with 2 and 3 in it; 4 an image beside it.
    const ui_program program = accepted(
      R"("type": "panel", "children": [{"id": 2, "type": "stack", "axis": "COLUMN", "children": [
{"id": 3, "type": "panel"}, {"id": 4, "type": "panel"}]}, {"id": 5, "type": "image"}])"
    ).program;
    CONJURE_REQUIRE_OK(decode_program(encode_program(program)));
    const auto broken = [&program](auto damage) {
        ui_program copy = program;
        damage(copy);
        CONJURE_CHECK_ERROR(decode_program(encode_program(copy)), ui_error::DOCUMENT_INVALID);
    };

    // The child links say what the parents say, so nothing that follows them meets a node twice or misses one.
    broken([](ui_program &copy) { copy.nodes[2].nextSibling = PROGRAM_NONE; });
    broken([](ui_program &copy) { copy.nodes[1].firstChild = 3; });
    broken([](ui_program &copy) { copy.nodes[2].firstChild = 3; });
    broken([](ui_program &copy) { copy.nodes[4].parent = 1; });
    const auto chain = [](u32 depth) {
        ui_program deep = {};
        for (u32 index = 0; index < depth; ++index) {
            program_node node = {};
            node.id = index + 1;
            node.parent = index == 0 ? PROGRAM_NONE : static_cast<u16>(index - 1);
            node.firstChild = index + 1 == depth ? PROGRAM_NONE : static_cast<u16>(index + 1);
            node.image.kind = program_kind::ASSET;
            node.font.kind = program_kind::ASSET;
            deep.nodes.push_back(std::move(node));
        }
        return decode_program(encode_program(deep)).has_value();
    };
    CHECK(chain(PROGRAM_MAX_DEPTH));
    CHECK_FALSE(chain(PROGRAM_MAX_DEPTH + 1));

    // A count the payload has no room for is refused before anything is reserved for it. A node takes 389 bytes, 30 of
    // them for menus: whether it takes focus, is a scope, traps, remembers, and wraps (5), its scope's default (4), its
    // four neighbours (16), whether it is a slider (1), and the count of its state looks (4).
    ui_program one = program;
    one.nodes.resize(1);
    one.nodes[0].firstChild = PROGRAM_NONE;
    ui_program two = one;
    two.nodes[0].firstChild = 1;
    two.nodes.push_back(program_node{.id = 2, .parent = 0});
    CHECK(encode_program(two).size() - encode_program(one).size() == 389);

    broken([](ui_program &copy) { copy.nodes[4].container.kind = container_kind::OVERLAY; });
    broken([](ui_program &copy) {
        copy.nodes[1].container = container_layout{.kind = container_kind::GRID};
        copy.nodes[1].container.columns = PROGRAM_MAX_GRID_COLUMNS + 1;
    });
    broken([](ui_program &copy) { copy.nodes[1].container.columns = 1; });
    broken([](ui_program &copy) { copy.nodes[2].y.align = child_align::END; });
    broken([](ui_program &copy) { copy.nodes[1].x.align = child_align::END; });
    broken([](ui_program &copy) { copy.nodes[1].x.size = axis_placement::size_mode::FILL; });
    broken([](ui_program &copy) { copy.nodes[1].x.anchor = copy.nodes[1].x.anchorEnd; });
    broken([](ui_program &copy) { copy.nodes[1].x.insetStart = NOT_A_NUMBER; });
    broken([](ui_program &copy) {
        copy.nodes[2].x.sizeMin = 5.0f;
        copy.nodes[2].x.sizeMax = 4.0f;
    });
    using member = f32 &(*)(ui_program &);
    const auto ranged = [&broken](member field, f32 low, f32 high) {
        broken([field, low](ui_program &copy) { field(copy) = low; });
        broken([field, high](ui_program &copy) { field(copy) = high; });
        broken([field](ui_program &copy) { field(copy) = NOT_A_NUMBER; });
    };
    ranged([](ui_program &copy) -> f32 & { return copy.nodes[1].opacity; }, -0.1f, 1.1f);
    ranged([](ui_program &copy) -> f32 & { return copy.nodes[1].container.ratio; }, -0.1f, 1.1f);
    ranged([](ui_program &copy) -> f32 & { return copy.nodes[1].pivot[1]; }, -0.1f, 1.1f);
    ranged([](ui_program &copy) -> f32 & { return copy.nodes[1].x.anchorEnd; }, -0.1f, 1.1f);
    ranged([](ui_program &copy) -> f32 & { return copy.nodes[1].transform.skew[0]; }, -80.5f, 80.5f);
    ranged([](ui_program &copy) -> f32 & { return copy.nodes[1].container.gap; }, -1.0f, ENDLESS);
    ranged([](ui_program &copy) -> f32 & { return copy.nodes[1].container.divider; }, -1.0f, ENDLESS);
    ranged([](ui_program &copy) -> f32 & { return copy.nodes[1].padding[3]; }, -1.0f, ENDLESS);
    ranged([](ui_program &copy) -> f32 & { return copy.nodes[1].margin[0]; }, -1.0f, ENDLESS);
    ranged([](ui_program &copy) -> f32 & { return copy.nodes[2].x.weight; }, 0.0f, ENDLESS);
    ranged([](ui_program &copy) -> f32 & { return copy.nodes[1].x.insetStart; }, -ENDLESS, ENDLESS);
    ranged([](ui_program &copy) -> f32 & { return copy.nodes[1].transform.rotate; }, -ENDLESS, ENDLESS);
    ranged([](ui_program &copy) -> f32 & { return copy.aspectMin; }, -1.0f, ENDLESS);
    ranged([](ui_program &copy) -> f32 & { return copy.aspectMax; }, -1.0f, ENDLESS);
    broken([](ui_program &copy) {
        copy.aspectMin = 3.0f;
        copy.aspectMax = 1.0f;
    });
}
