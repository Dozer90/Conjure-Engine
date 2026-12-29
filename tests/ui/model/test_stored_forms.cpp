#include "conjure/testing/doctest.h"

#include "../ui_test_support.h"
#include "ui/model/document.h"
#include "ui/model/program.h"

#include "conjure/ui/handles.h"
#include "conjure/ui/ui_registry.h"

#include <algorithm>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The forms a document may hold before the runtime runs them (docs/design/19_ui_system.md 18.8): what is wrong with one
// is reported by its own code, and only a right one is set aside as not yet supported.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::detail;
using namespace conjure::ui::testing;

namespace {

    // A document whose root panel has 'children'; 'extra' follows the root. The contract has Count (INT), Volume and
    // Fixed (FLOAT, Fixed an INPUT), Items (LIST of Entry), Columns (LIST of Column), Target (ANCHOR) and the event
    // Pressed.
    [[nodiscard]] std::string forms_document(std::string_view children, std::string_view extra = {}) {
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 50,
"nextMemberId": 20, "contract": {"name": "Menu", "enums": [
{"name": "Side", "values": ["START", "CENTRE", "END"]}, {"name": "Other", "values": ["START", "END"]}],
"records": [{"name": "Entry", "key": "Key", "fields": [{"id": 1, "name": "Key", "kind": "INT"},
{"id": 2, "name": "Parent", "kind": "INT"}, {"id": 3, "name": "Label", "kind": "STRING"}]},
{"name": "Column", "key": "Key", "fields": [{"id": 1, "name": "Key", "kind": "INT"},
{"id": 2, "name": "Width", "kind": "FLOAT"}, {"id": 3, "name": "Weight", "kind": "FLOAT"},
{"id": 4, "name": "Align", "kind": "ENUM", "enum": "Side"},
{"id": 5, "name": "Two", "kind": "ENUM", "enum": "Other"}]}],
"properties": [{"id": 1, "name": "Count", "kind": "INT", "default": 0},
{"id": 2, "name": "Volume", "kind": "FLOAT", "default": 0},
{"id": 3, "name": "Fixed", "kind": "FLOAT", "direction": "in", "default": 0},
{"id": 4, "name": "Items", "kind": "LIST", "row": "Entry", "maxRows": 8, "default": []},
{"id": 5, "name": "Columns", "kind": "LIST", "row": "Column", "maxRows": 8, "default": []},
{"id": 6, "name": "Target", "kind": "ANCHOR", "default": null}],
"events": [{"id": 7, "name": "Pressed"}]},
"root": {"id": 1, "type": "panel", "children": [)";
        text += children;
        text += "]}";
        text += extra;
        text += "}";
        return text;
    }

    struct outcome {
        std::vector<ui_diagnostic> problems = {};
        std::vector<ui_diagnostic> later = {};
        std::vector<ui_diagnostic> warnings = {};
    };

    [[nodiscard]] outcome read(
      std::string_view children,
      std::string_view extra = {},
      std::string_view kind = "SCREEN"
    ) {
        outcome result = {};
        std::string text = forms_document(children, extra);
        text.replace(text.find("SCREEN"), 6, kind);
        core::result<parsed_document> parsed = parse_document(text, "", result.problems);
        CHECK(parsed.has_value() == result.problems.empty());
        if (parsed.has_value()) {
            result.later = std::move(parsed.value().later);
            result.warnings = std::move(parsed.value().warnings);
        }
        return result;
    }

    // The code of the one problem, "" when the forms are right and set aside, "none" when nothing was read as one.
    [[nodiscard]] std::string code(
      std::string_view children,
      std::string_view extra = {},
      std::string_view kind = "SCREEN"
    ) {
        const outcome result = read(children, extra, kind);
        if (result.problems.empty()) {
            return result.later.empty() ? "none" : "";
        }
        CHECK_MESSAGE(result.problems.size() == 1, result.problems.back().message);
        return result.problems[0].code + " " + result.problems[0].pointer;
    }

    // The same of a WIDGET, whose events below EXPOSED reach the document that nests it.
    [[nodiscard]] std::string widget_code(std::string_view children, std::string_view extra) {
        return code(children, extra, "WIDGET");
    }

    // A panel, node 2, with 'member' among its own.
    [[nodiscard]] std::string panel(std::string_view member) {
        return R"({"id": 2, "type": "panel", )" + std::string(member) + "}";
    }

    // A button, node 9, then a popup, node 2, with 'fields' and a button, node 3, in it.
    [[nodiscard]] std::string popup(std::string_view fields) {
        return R"({"id": 9, "type": "button"}, {"id": 2, "type": "panel", "popup": {)" + std::string(fields) +
          R"(}, "children": [{"id": 3, "type": "button"}]})";
    }

    [[nodiscard]] std::string text_input(std::string_view fields) {
        return R"({"id": 2, "type": "text_input")" + std::string(fields) + "}";
    }

    // A track, node 2, with a thumb, node 3, that has 'fields' in its VALUE drag beside the ones it needs.
    [[nodiscard]] std::string thumb(std::string_view fields, std::string_view target = "Volume") {
        return R"({"id": 2, "type": "panel", "children": [{"id": 3, "type": "panel", "drag": {"mode": "VALUE", )"
               R"("axis": "X", "range": [0, 1], "target": ")" + std::string(target) + "\"" + std::string(fields) +
          R"(}}]}, {"id": 4, "type": "panel"})";
    }

    // A repeat over Items on a container of a scroll view; 'container' is the container's type and parameters.
    [[nodiscard]] std::string repeat(
      std::string_view options,
      std::string_view container = R"("stack", "axis": "COLUMN")",
      std::string_view siblings = {}
    ) {
        return R"({"id": 2, "type": "scroll_view", "axis": "COLUMN", "children": [{"id": 3, "type": )" +
          std::string(container) + R"(, "repeat": {"source": "Items", "key": "Key", "template": {"id": 4, )"
                                   R"("type": "button"})" + std::string(options) + "}}" + std::string(siblings) + "]}";
    }

    [[nodiscard]] std::string columns(std::string_view set) {
        return R"({"id": 2, "type": "stack", "axis": "COLUMN", "columns": )" + std::string(set) + "}";
    }

    [[nodiscard]] std::string routes(std::string_view route) {
        return R"(, "routes": [)" + std::string(route) + "]";
    }
}

TEST_CASE("stored forms - a popup's anchor, rows and place") {
    const std::string at = "/root/children/1/popup";
    CHECK(code(popup("")).empty());
    CHECK(code(popup(R"("anchor": 9, "side": "RIGHT", "align": "CENTRE", "flip": false, "offset": -2)")).empty());
    CHECK(code(popup(R"("anchor": "POINTER", "openOn": "CONTEXT")")).empty());
    CHECK(code(popup(R"("anchor": 40)")) == "UI_POPUP_ANCHOR_INVALID " + at + "/anchor");
    CHECK(code(popup(R"("anchor": 2)")) == "UI_POPUP_ANCHOR_INVALID " + at + "/anchor");
    CHECK(code(popup(R"("anchor": 3)")) == "UI_POPUP_ANCHOR_INVALID " + at + "/anchor");
    CHECK(code(popup(R"("dismiss": {"outside": "PASS", "passInside": 3})")) ==
          "UI_POPUP_ANCHOR_INVALID " + at + "/dismiss/passInside");
    CHECK(code(popup(R"("anchor": {"node": 9, "row": 0})")) == "UI_POPUP_ROW_INVALID " + at + "/anchor/node");
    CHECK(code(popup(R"("defaultFocus": {"node": 3, "row": "Count"})")) ==
          "UI_POPUP_ROW_INVALID " + at + "/defaultFocus/node");
    CHECK(code(popup(R"("defaultFocus": 41)")) == "UI_UNKNOWN_NODE " + at + "/defaultFocus");
    CHECK(code(popup(R"("side": "UNDER")")) == "UI_SCHEMA " + at + "/side");
    CHECK(code(popup(R"("side": "LEFT", "matchWidth": true)")) == "UI_SCHEMA " + at + "/matchWidth");
    CHECK(code(popup(R"("openOn": "HOVER", "delay": -1)")) == "UI_SCHEMA " + at + "/delay");
    CHECK(code(popup(R"("shape": "ROUND")")) == "UI_SCHEMA " + at + "/shape");

    // A row of an inline template, named from a popup beside the repeat.
    const std::string rows = repeat("") + R"(, {"id": 5, "type": "panel", "popup": {"focus": "NONE", )"
                                          R"("anchor": {"node": 4, "row": "Count"}}})";
    CHECK(code(rows).empty());
    std::string shut = rows;
    shut.replace(shut.find(R"("anchor")"), 8, R"("defaultFocus")");
    CHECK(code(shut).empty());
    shut.replace(shut.find(R"("type": "button")"), 16, R"("type": "button", "focusable": false)");
    CHECK(code(shut) == "UI_FOCUS_TARGET_NOT_FOCUSABLE /root/children/1/popup/defaultFocus/node");
    CHECK(code(R"({"id": 2, "type": "panel", "popup": {"focus": "NONE", "defaultFocus": 3}, "children": [)"
               R"({"id": 3, "type": "button", "focusable": false}]})") ==
          "UI_FOCUS_TARGET_NOT_FOCUSABLE /root/children/0/popup/defaultFocus");

    // The root of a screen is no popup, and only a popup is open.
    std::string root = forms_document("");
    root.replace(root.find(R"("type": "panel", "children")"), 15, R"("type": "panel", "popup": {"focus": "NONE"})");
    std::vector<ui_diagnostic> problems = {};
    CHECK_FALSE(parse_document(root, "", problems).has_value());
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].code == "UI_POPUP_ON_ROOT");
    CHECK(problems[0].pointer == "/root/popup");
    CHECK(code(panel(R"("open": true)")) == "UI_SCHEMA /root/children/0/open");
}

TEST_CASE("stored forms - a popup's own layout gives its size, and no place") {
    const auto laid = [](std::string_view y, std::string_view parent = R"("type": "panel")") {
        return R"({"id": 4, )" + std::string(parent) + R"(, "children": [{"id": 2, "type": "panel", "popup": )" +
          R"({"focus": "NONE"}, "layout": {"y": {)" + std::string(y) + "}}}]}";
    };
    const std::string at = "/root/children/0/children/0/layout/y";
    for (const std::string_view parent : {R"("type": "panel")", R"("type": "stack", "axis": "COLUMN")"}) {
        CAPTURE(parent);
        CHECK(code(laid(R"("size": {"mode": "FIT", "max": 360})", parent)).empty());
        CHECK(code(laid(R"("size": {"mode": "FIXED", "value": 40})", parent)).empty());
        CHECK(code(laid(R"("size": {"mode": "FILL"})", parent)) == "UI_LAYOUT_INVALID " + at + "/size/mode");
        CHECK(code(laid(R"("align": "END")", parent)) == "UI_LAYOUT_INVALID " + at + "/align");
        const outcome placed = read(laid(R"("anchor": [0, 1], "size": {"mode": "FIT"})", parent));
        CHECK(placed.problems.empty());
        REQUIRE(placed.warnings.size() == 1);
        CHECK(placed.warnings[0].code == "UI_PLACEMENT_UNUSED");
        CHECK(placed.warnings[0].pointer == at + "/anchor");
        CHECK(code(laid(R"("anchor": 2)", parent)) == "UI_LAYOUT_INVALID " + at + "/anchor");
    }
    const outcome margin = read(R"({"id": 3, "type": "stack", "axis": "ROW", "children": [{"id": 2, "type": "panel",
"popup": {"focus": "NONE"}, "layout": {"margin": [1, 1, 1, 1]}}]})");
    REQUIRE(margin.warnings.size() == 1);
    CHECK(margin.warnings[0].code == "UI_MARGIN_UNUSED");
}

TEST_CASE("stored forms - a popup that traps no focus or has a delay nobody waits for is a warning") {
    const auto warning = [](std::string_view children) {
        const outcome result = read(children);
        CHECK(result.problems.empty());
        return result.warnings.empty() ? std::string() : result.warnings[0].code;
    };
    CHECK(warning(popup("")).empty());
    CHECK(warning(panel(R"("popup": {})")) == "UI_POPUP_NO_FOCUS");
    CHECK(warning(panel(R"("popup": {"focus": "NONE"})")).empty());
    CHECK(warning(panel(R"("popup": {}, "children": [{"id": 3, "type": "text_input"}])")).empty());
    // The rows of another document may take the focus.
    CHECK(warning(panel(R"("popup": {}, "children": [{"id": 3, "type": "stack", "axis": "COLUMN", "repeat":
{"source": "Items", "key": "Key", "template": "assets://ui/row.ui.json"}}])")).empty());
    // What stands after the popup is not in it.
    CHECK(warning(panel(R"("popup": {}, "children": [{"id": 3, "type": "panel"}])") +
                  R"(, {"id": 4, "type": "panel", "children": [{"id": 5, "type": "button"}]})") ==
          "UI_POPUP_NO_FOCUS");
    CHECK(warning(panel(R"("popup": {}, "children": [{"id": 3, "type": "panel"}, {"id": 4, "type": "button"}])"))
            .empty());
    CHECK(warning(popup(R"("openOn": "PRESS", "delay": 0.5)")) == "UI_POPUP_DELAY_UNUSED");
    CHECK(warning(popup(R"("openOn": "HOVER", "delay": "Volume")")).empty());
}

TEST_CASE("stored forms - hover waits 0 seconds or more") {
    CHECK(code(panel(R"("hover": {"delay": 0})")).empty());
    CHECK(code(panel(R"("hover": {"delay": "Volume"})")).empty());
    CHECK(code(panel(R"("hover": {"delay": -0.1})")) == "UI_SCHEMA /root/children/0/hover/delay");
    CHECK(code(panel(R"("hover": {})")) == "UI_SCHEMA /root/children/0/hover/delay");
}

TEST_CASE("stored forms - a text field refuses what contradicts itself") {
    const std::string at = "UI_TEXT_INPUT_INVALID /root/children/0/";
    CHECK(code(text_input("")).empty());
    CHECK(code(text_input(R"(, "mask": true)")).empty());
    CHECK(code(text_input(R"(, "mask": true, "multiline": true)")) == at + "mask");
    CHECK(code(text_input(R"(, "maxLength": 16384)")).empty());
    for (const std::string_view length : {"0", "16385", "2.5", "\"many\""}) {
        CAPTURE(length);
        CHECK(code(text_input(R"(, "maxLength": )" + std::string(length))) == at + "maxLength");
    }
    CHECK(code(text_input(R"(, "numeric": {"min": 1, "max": 1, "decimals": 6}, "filter": "DIGITS")")).empty());
    CHECK(code(text_input(R"(, "numeric": {"min": 2, "max": 1})")) == at + "numeric/min");
    CHECK(code(text_input(R"(, "numeric": {"min": 2, "max": "Volume"})")).empty());
    CHECK(code(text_input(R"(, "numeric": {"decimals": 7})")) == at + "numeric/decimals");
    CHECK(code(text_input(R"(, "numeric": {}, "filter": "ANY")")) == at + "numeric");
    CHECK(code(text_input(R"(, "value": 3)")) == at + "value");
    CHECK(code(text_input(R"(, "commit": "NEVER")")) == "UI_SCHEMA /root/children/0/commit");
    CHECK(code(text_input(R"(, "children": [])")) == "UI_SCHEMA /root/children/0/children");
}

TEST_CASE("stored forms - a VALUE drag writes a FLOAT member along a track that holds it") {
    const std::string at = "/root/children/0/children/0/drag";
    CHECK(code(thumb("")).empty());
    CHECK(code(thumb(R"(, "track": 2, "travel": "TRACK", "clamp": [0, "Volume"], "trackPress": "PAGE")")).empty());
    CHECK(code(thumb(R"(, "track": 3)")).empty());
    CHECK(code(thumb(R"(, "track": 4)")) == "UI_DRAG_TRACK_NOT_ANCESTOR " + at + "/track");
    CHECK(code(thumb(R"(, "track": 44)")) == "UI_UNKNOWN_NODE " + at + "/track");
    for (const std::string_view target : {"Count", "Fixed", "Pressed", "Nobody"}) {
        CAPTURE(target);
        CHECK(code(thumb("", target)) == "UI_DRAG_TARGET_KIND " + at + "/target");
    }
    CHECK(code(thumb(R"(, "clamp": [0])")) == "UI_SCHEMA " + at + "/clamp");
    CHECK(code(thumb(R"(, "bounds": "PARENT")")) == "UI_SCHEMA " + at + "/bounds");
    CHECK(code(panel(R"("drag": {"axis": "X"})")) == "UI_SCHEMA /root/children/0/drag/mode");
}

TEST_CASE("stored forms - a MOVE drag moves a node that anchors place") {
    CHECK(code(panel(R"("drag": {"mode": "MOVE"})")).empty());
    CHECK(code(panel(R"("drag": {"mode": "MOVE", "target": 44})")) == "UI_UNKNOWN_NODE /root/children/0/drag/target");
    CHECK(code(panel(R"("drag": {"mode": "MOVE", "target": 1})")) ==
          "UI_DRAG_TARGET_KIND /root/children/0/drag/target");
    const std::string inside = R"({"id": 2, "type": "overlay", "children": [{"id": 3, "type": "panel", )"
                               R"("drag": {"mode": "MOVE"}}]})";
    CHECK(code(inside) == "UI_DRAG_MOVE_IN_CONTAINER /root/children/0/children/0/drag");
    CHECK(code(panel(R"("raise": "ON_PRESS")")).empty());
    CHECK(code(panel(R"("raise": "ALWAYS")")) == "UI_SCHEMA /root/children/0/raise");
}

TEST_CASE("stored forms - drag sources and drop targets") {
    const std::string source = "/root/children/0/dragSource";
    CHECK(code(panel(R"("dragSource": {"type": "Item", "payload": {"id": "Count", "from": 2}})")).empty());
    CHECK(code(panel(R"("dragSource": {"payload": {}})")) == "UI_SCHEMA " + source + "/type");
    CHECK(code(panel(R"("dragSource": {"type": "Item", "payload": {"id": [1]}})")) ==
          "UI_SCHEMA " + source + "/payload/id");
    CHECK(code(panel(R"("dragSource": {"type": "Item", "previewOpacity": 1.5})")) ==
          "UI_SCHEMA " + source + "/previewOpacity");
    CHECK(code(panel(R"("dragSource": {"type": "Item", "keyAction": "CONTEXT"})")).empty());
    CHECK(code(panel(R"("dragSource": {"type": "Item", "keyAction": "key:F"})")) ==
          "UI_NAME_INVALID " + source + "/keyAction");
    CHECK(code(panel(R"("dragSource": {"type": "Item", "preview": {"use": "assets://ui/ghost.ui.json"}})")) ==
          "UI_SPAWN_UNDECLARED " + source + "/preview/use");
    CHECK(code(panel(R"("dropTarget": {"accepts": ["Item"], "when": "drag.id > 0"})")).empty());
    CHECK(code(panel(R"("dropTarget": {"accepts": []})")) == "UI_SCHEMA /root/children/0/dropTarget/accepts");
    CHECK(code(panel(R"("dropTarget": {})")) == "UI_SCHEMA /root/children/0/dropTarget/accepts");
}

TEST_CASE("stored forms - a repeat shows a LIST, by a field of its rows") {
    const std::string at = "/root/children/0/repeat";
    const auto of = [](std::string_view form) {
        return R"({"id": 2, "type": "wrap", "repeat": )" + std::string(form) + "}";
    };
    CHECK(code(of(R"({"source": "Items", "key": "Key", "template": {"id": 3, "type": "panel"}})")).empty());
    CHECK(code(of(R"({"source": "input.prompts", "key": "Action", "template": "assets://ui/a.ui.json"})")).empty());
    CHECK(code(of(R"({"source": "Nobody", "key": "Key", "template": {"id": 3, "type": "panel"}})")) ==
          "UI_UNKNOWN_MEMBER " + at + "/source");
    CHECK(code(of(R"({"source": "Count", "key": "Key", "template": {"id": 3, "type": "panel"}})")) ==
          "UI_KIND_MISMATCH " + at + "/source");
    CHECK(code(of(R"({"source": "Items", "key": "Name", "template": {"id": 3, "type": "panel"}})")) ==
          "UI_UNKNOWN_MEMBER " + at + "/key");
    CHECK(code(of(R"({"source": "Items", "template": {"id": 3, "type": "panel"}})")) == "UI_SCHEMA " + at + "/key");
    // Another field than the one the record declares as its key, and one that could be none.
    CHECK(code(of(R"({"source": "Items", "key": "Parent", "template": {"id": 3, "type": "panel"}})")) ==
          "UI_SCHEMA " + at + "/key");
    CHECK(code(of(R"({"source": "Columns", "key": "Width", "template": {"id": 3, "type": "panel"}})")) ==
          "UI_SCHEMA " + at + "/key");
    CHECK(code(of(R"({"source": "input.prompts", "key": "Label", "template": "assets://ui/a.ui.json"})")) ==
          "UI_UNKNOWN_MEMBER " + at + "/key");
    CHECK(code(of(R"({"source": "Items", "key": "Key", "template": "row.ui.json"})")) ==
          "UI_ASSET_PATH_INVALID " + at + "/template");
    CHECK(code(of(R"({"source": "Items", "key": "Key", "template": {"id": 3, "type": "panel"}, "bind": {"A": 1}})")) ==
          "UI_SCHEMA " + at + "/bind");
    // An inline template's nodes are the document's: their ids and names are its own, and their problems are reported.
    CHECK(code(of(R"({"source": "Items", "key": "Key", "template": {"id": 2, "type": "panel"}})")) ==
          "UI_DUPLICATE_ID " + at + "/template/id");
    // Only a container repeats.
    CHECK(code(panel(R"("repeat": {})")) == "UI_SCHEMA /root/children/0/repeat");
}

TEST_CASE("stored forms - a virtual repeat fills a scroll view with rows of one size") {
    const std::string at = "/root/children/0/children/0/repeat/virtual";
    const std::string extent = R"(, "virtual": {"extent": 48})";
    constexpr std::string_view GRID = R"("grid", "cellSize": [64, 48])";
    CHECK(code(repeat(extent)).empty());
    CHECK(code(repeat(R"(, "virtual": {"overscan": 8})", GRID)).empty());
    CHECK(code(repeat(extent, GRID)) == "UI_VIRTUAL_EXTENT " + at + "/extent");
    for (const std::string_view bad : {"0", "4097", "\"big\"", "null"}) {
        CAPTURE(bad);
        CHECK(code(repeat(R"(, "virtual": {"extent": )" + std::string(bad) + "}")) ==
              "UI_VIRTUAL_EXTENT " + at + "/extent");
    }
    CHECK(code(repeat(R"(, "virtual": {})")) == "UI_VIRTUAL_EXTENT " + at + "/extent");
    CHECK(code(repeat(R"(, "virtual": {"extent": {"estimate": 40}})")) == "UI_NOT_YET_SUPPORTED " + at + "/extent");
    CHECK(code(repeat(R"(, "virtual": {"extent": 48, "overscan": 0})")) == "UI_VIRTUAL_EXTENT " + at + "/overscan");

    CHECK(code(repeat(extent, R"("stack", "axis": "ROW")")) == "UI_VIRTUAL_PLACEMENT " + at);
    CHECK(code(repeat(extent, R"("wrap")")) == "UI_VIRTUAL_PLACEMENT " + at);
    CHECK(code(repeat(R"(, "virtual": {})", R"("grid", "columns": 4)")) == "UI_VIRTUAL_PLACEMENT " + at);
    CHECK(code(repeat(extent, R"("stack", "axis": "COLUMN")", R"(, {"id": 5, "type": "panel"})")) ==
          "UI_VIRTUAL_PLACEMENT " + at);
    CHECK(code(repeat(extent, R"("stack", "axis": "COLUMN", "children": [{"id": 6, "type": "panel"}])")) ==
          "UI_VIRTUAL_PLACEMENT " + at);
    CHECK(code(R"({"id": 3, "type": "stack", "axis": "COLUMN", "repeat": {"source": "Items", "key": "Key", "template":
{"id": 4, "type": "panel"}, "virtual": {"extent": 48}}})") == "UI_VIRTUAL_PLACEMENT /root/children/0/repeat/virtual");
}

TEST_CASE("stored forms - a tree repeat stands on a column and names the parent's key") {
    const std::string at = "/root/children/0/children/0/repeat/tree";
    CHECK(code(repeat(R"(, "tree": {"parent": "Parent", "indent": 24, "expanded": true})")).empty());
    CHECK(code(repeat(R"(, "tree": {"parent": "Parent"})", R"("stack", "axis": "ROW")")) == "UI_TREE_PLACEMENT " + at);
    CHECK(code(repeat(R"(, "tree": {"parent": "Label"})")) == "UI_TREE_PARENT_FIELD " + at + "/parent");
    CHECK(code(repeat(R"(, "tree": {"parent": "Nobody"})")) == "UI_TREE_PARENT_FIELD " + at + "/parent");
    CHECK(code(repeat(R"(, "tree": {"parent": "Parent", "indent": 257})")) == "UI_SCHEMA " + at + "/indent");
    CHECK(code(repeat(R"(, "tree": {})")) == "UI_SCHEMA " + at + "/parent");
}

TEST_CASE("stored forms - column sets, from a list or from data, and the stacks that use them") {
    const std::string at = "/root/children/0/columns";
    CHECK(code(columns(R"({"list": [{"size": {"mode": "FILL"}}, {"size": {"mode": "FIXED", "value": 80}}]})")).empty());
    CHECK(code(columns(R"({"list": [{"size": {"mode": "FIT"}}]})")) == "UI_COLUMN_FIT " + at + "/list/0/size/mode");
    CHECK(code(columns(R"({"list": [{"size": {"mode": "FIXED"}}]})")) == "UI_SCHEMA " + at + "/list/0/size");
    CHECK(code(columns(R"({"list": [{"size": {"mode": "FILL", "weight": 0}}]})")) ==
          "UI_LAYOUT_INVALID " + at + "/list/0/size/weight");
    CHECK(code(columns(R"({"list": []})")) == "UI_SCHEMA " + at + "/list");
    CHECK(code(columns(R"({"gap": 8})")) == "UI_SCHEMA " + at);
    const auto many = [](usize count) {
        std::string list = R"({"list": [{"size": {"mode": "FILL"}})";
        for (usize index = 1; index < count; ++index) {
            list += R"(, {"size": {"mode": "FILL"}})";
        }
        return list + "]}";
    };
    CHECK(code(columns(many(1024))).empty());
    CHECK(code(columns(many(1025))) == "UI_SCHEMA " + at + "/list");
    CHECK(code(columns(R"({"gap": "s", "list": [{"size": {"mode": "FILL"}}]})")) ==
          "UI_NOT_YET_SUPPORTED " + at + "/gap");
    const auto data = [](std::string_view source, std::string_view width, std::string_view align) {
        return columns(
          R"({"source": ")" + std::string(source) + R"(", "width": ")" + std::string(width) +
          R"(", "weight": "Weight", "align": ")" + std::string(align) + "\"}"
        );
    };
    CHECK(code(data("Columns", "Width", "Align")).empty());
    CHECK(code(data("Items", "Width", "Align")) == "UI_COLUMNS_SOURCE " + at);
    CHECK(code(data("Nobody", "Width", "Align")) == "UI_COLUMNS_SOURCE " + at);
    CHECK(code(data("Columns", "Key", "Align")) == "UI_COLUMNS_SOURCE " + at);
    CHECK(code(data("Columns", "Width", "Two")) == "UI_COLUMNS_SOURCE " + at);

    CHECK(code(R"({"id": 2, "type": "stack", "axis": "ROW", "cells": true})").empty());
    CHECK(code(R"({"id": 2, "type": "stack", "axis": "COLUMN", "cells": true})") ==
          "UI_CELLS_NOT_ROW /root/children/0/cells");
    CHECK(code(panel(R"("cells": true)")) == "UI_CELLS_NOT_ROW /root/children/0/cells");
    CHECK(code(R"({"id": 2, "type": "scroll_view", "axis": "ROW", "paging": true})").empty());
    CHECK(code(R"({"id": 2, "type": "scroll_view", "axis": "ROW", "paging": false})") == "none");
}

TEST_CASE("stored forms - in-world panels and world anchors") {
    CHECK(code("", R"(, "world": {})").empty());
    CHECK(code("", R"(, "world": {"route": "DIRECT"})") == "UI_ROUTE_NOT_SUPPORTED /world/route");
    CHECK(code("", R"(, "world": {"engage": "ALWAYS"})") == "UI_SCHEMA /world/engage");
    std::string modal = forms_document("", R"(, "world": {})");
    modal.replace(modal.find("SCREEN"), 6, "MODAL");
    std::vector<ui_diagnostic> problems = {};
    CHECK_FALSE(parse_document(modal, "", problems).has_value());
    const bool named = std::any_of(problems.begin(), problems.end(), [](const ui_diagnostic &problem) {
        return problem.code == "UI_WORLD_NOT_SCREEN" && problem.pointer == "/world";
    });
    CHECK(named);

    const std::string at = "/root/children/0/worldAnchor";
    CHECK(code(panel(R"("worldAnchor": {"source": "Target", "distanceScale": null})")).empty());
    CHECK(code(panel(R"("worldAnchor": {"source": "Count"})")) == "UI_KIND_MISMATCH " + at + "/source");
    CHECK(code(panel(R"("worldAnchor": {"source": "Nobody"})")) == "UI_UNKNOWN_MEMBER " + at + "/source");
    CHECK(code(panel(R"("worldAnchor": {"source": "OWNER", "offsetM": [0, 1]})")) == "UI_SCHEMA " + at + "/offsetM");
    CHECK(code(panel(R"("worldAnchor": {"source": "OWNER", "distanceScale": {"near": 9, "far": 4, "min": 1}})")) ==
          "UI_SCHEMA " + at + "/distanceScale");
    CHECK(code(panel(R"("worldAnchor": {"source": "OWNER", "occlusion": {"occludedOpacity": 2}})")) ==
          "UI_SCHEMA " + at + "/occlusion/occludedOpacity");
    CHECK(code(panel(R"("occlusion": {"mode": "HIDE"})")) == "UI_OCCLUSION_NOT_ANCHORED /root/children/0/occlusion");
}

TEST_CASE("stored forms - routes take the events a node raises, and input actions by name") {
    const std::string nodes = repeat(R"(, "tree": {"parent": "Parent"})") +
      R"(, {"id": 10, "type": "panel", "children": [{"id": 11, "type": "panel",)"
      R"( "popup": {"openOn": "HOVER", "focus": "NONE"}}]}, {"id": 12, "type": "button"},)"
      R"( {"id": 13, "type": "text_input"})";
    const auto on = [&nodes](std::string_view node, std::string_view event) {
        return code(
          nodes,
          routes(R"({"node": )" + std::string(node) + R"(, "on": ")" + std::string(event) +
                 R"(", "do": [{"do": "emit", "event": "Pressed"}]})")
        );
    };
    const std::string wrong = "UI_ROUTE_INVALID /routes/0/on";
    CHECK(on("3", "row_focused").empty());
    CHECK(on("3", "row_expanded").empty());
    CHECK(on("12", "row_focused") == wrong);
    CHECK(on("11", "opened").empty());
    CHECK(on("10", "closed") == wrong);
    // The parent is the anchor of a popup that opens on hover, so it raises the hover events.
    CHECK(on("10", "hover_started").empty());
    CHECK(on("12", "hover_started") == wrong);
    CHECK(on("12", "group_changed") == wrong);
    CHECK(on("12", "context_requested").empty());
    CHECK(on("13", "submitted").empty());
    CHECK(on("12", "edit_ended") == wrong);
    CHECK(on("12", "dropped") == wrong);

    // So do the row a popup is anchored to and, for one at the pointer, the node that holds it.
    const auto hovered = [](std::string_view node, std::string_view anchor) {
        const std::string popups = repeat("") + R"(, {"id": 10, "type": "panel", "children": [{"id": 11, "type": )" +
          R"("panel", "popup": {"openOn": "HOVER", "focus": "NONE", "anchor": )" + std::string(anchor) + "}}]}";
        return code(popups, routes(R"({"node": )" + std::string(node) + R"(, "on": "hover_started", "do": []})"));
    };
    CHECK(hovered("4", R"({"node": 4, "row": 0})").empty());
    CHECK(hovered("10", R"("POINTER")").empty());
    CHECK(hovered("4", R"("POINTER")") == wrong);
    // Only a scroll view that pages has a value.
    const auto paged = [](std::string_view paging) {
        return code(R"({"id": 2, "type": "scroll_view", "axis": "ROW", "paging": )" + std::string(paging) + "}",
                    routes(R"({"node": 2, "on": "value_changed", "do": []})"));
    };
    CHECK(paged("true").empty());
    CHECK(paged("false") == wrong);

    CHECK(code(nodes, routes(R"({"action": "CONTEXT", "do": [{"do": "emit", "event": "Pressed"}]})")).empty());
    CHECK(code(nodes, routes(R"({"action": "pad:Y", "do": []})")) == "UI_NAME_INVALID /routes/0/action");
    CHECK(code(nodes, routes(R"({"action": "MENU", "node": 12, "do": []})")) == "UI_SCHEMA /routes/0/action");
    CHECK(code(nodes, routes(R"({"action": "MENU", "do": [{"do": "emit", "event": "Nobody"}]})")) ==
          "UI_UNKNOWN_EVENT /routes/0/do/0/event");
}

TEST_CASE("stored forms - scroll_to names a repeat and expand a tree") {
    const std::string at = "/routes/0/do/0";
    const auto act = [](std::string_view action, std::string_view options = {}) {
        return code(
          repeat(options) + R"(, {"id": 12, "type": "button"})",
          routes(R"({"node": 12, "on": "clicked", "do": [{"do": )" + std::string(action) + "}]}")
        );
    };
    constexpr std::string_view TREE = R"(, "tree": {"parent": "Parent"})";
    CHECK(act(R"("scroll_to", "node": 3, "key": "Count", "align": "CENTRE", "focus": false)").empty());
    CHECK(act(R"("scroll_to", "node": 12, "index": 0)") == "UI_ROUTE_INVALID " + at + "/node");
    CHECK(act(R"("scroll_to", "node": 44, "index": 0)") == "UI_UNKNOWN_NODE " + at + "/node");
    CHECK(act(R"("scroll_to", "node": 3)") == "UI_SCHEMA " + at);
    CHECK(act(R"("scroll_to", "node": 3, "key": 1, "index": 0)") == "UI_SCHEMA " + at);
    CHECK(act(R"("expand", "node": 3, "state": "TOGGLE", "descendants": true)", TREE).empty());
    CHECK(act(R"("expand", "node": 3, "state": true)") == "UI_ROUTE_INVALID " + at + "/node");
    CHECK(act(R"("expand", "node": 3)", TREE) == "UI_SCHEMA " + at + "/state");
}

TEST_CASE("stored forms - a pattern with a date, a time or a timespan suits its value's kind") {
    const auto bound = [](std::string_view kind, std::string_view fallback, std::string_view pattern) {
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 5,
"nextMemberId": 5, "contract": {"name": "Menu", "properties": [{"id": 1, "name": "Value", "kind": ")";
        text += kind;
        text += R"(", "default": )";
        text += fallback;
        text += R"(}]}, "root": {"id": 1, "type": "label"},
"bindings": [{"node": 1, "prop": "text", "source": "Value", "convert": [{"fmt": ")";
        text += pattern;
        text += "\"}]}]}";
        std::vector<ui_diagnostic> problems = {};
        const core::result<parsed_document> parsed = parse_document(text, "", problems);
        if (parsed.has_value()) {
            return parsed.value().later.empty() ? std::string("none") : std::string();
        }
        CHECK(problems.size() == 1);
        CHECK(problems[0].pointer == "/bindings/0/convert/0/fmt");
        return problems[0].code;
    };
    constexpr std::string_view DAY = R"("2026-12-08T20:30:00Z")";
    CHECK(bound("DATETIME", DAY, "{0, date, d MMM yyyy}, {0,time,HH:mm}").empty());
    CHECK(bound("INT", "0", "{0, timespan, [H:]mm:ss}").empty());
    CHECK(bound("DURATION", "0", "{0, timespan, mm:ss}").empty());
    CHECK(bound("INT", "0", "{0, date, d MMM yyyy}") == "UI_DATE_ARG_KIND");
    CHECK(bound("DATETIME", DAY, "{0, timespan, mm:ss}") == "UI_DATE_ARG_KIND");
    CHECK(bound("DATETIME", DAY, "{0, date, d MMM Q}") == "UI_DATE_PATTERN");
    CHECK(bound("DATETIME", DAY, "{0, date, short}") == "UI_DATE_STYLE_NEEDS_LOCALE");
    CHECK(bound("DATETIME", DAY, "{0, date}") == "UI_FORMAT_INVALID");
    CHECK(bound("DATETIME", DAY, "{1, date, d}") == "UI_FORMAT_INVALID");
    // The whole pattern is read, not only its dates, and a brace in apostrophes is text.
    CHECK(bound("INT", "0", "{0, timespan, mm:ss} of {0}").empty());
    CHECK(bound("INT", "0", "{0, timespan, mm:ss} of {1}") == "UI_FORMAT_INVALID");
    CHECK(bound("INT", "0", "{0, timespan, mm:ss} {0, nmber}") == "UI_FORMAT_INVALID");
    CHECK(bound("INT", "0", "{0, timespan, mm:ss} {") == "UI_FORMAT_INVALID");
    CHECK(bound("DATETIME", DAY, "{0, date, d} {") == "UI_FORMAT_INVALID");
    CHECK(bound("DATETIME", DAY, "{0, date, d '}' MMM}").empty());
    CHECK(bound("DATETIME", DAY, "{0, date, d ' MMM}") == "UI_DATE_PATTERN");
    // Braces that print are no placeholder.
    CHECK(bound("INT", "0", "{{0, date, d}}") == "none");
}

TEST_CASE("stored forms - only owners of navigation can answer Back") {
    constexpr std::string_view GO = R"({"id": 2, "type": "button"})";
    CHECK(code(GO, R"(, "back":{"emit":"Pressed"})") == "UI_SCHEMA /back");
    CHECK(code(GO, R"(, "navigation":"CAPTURE", "back":{"emit":"Pressed"})") == "none");
    CHECK(code(GO, R"(, "navigation":"CAPTURE", "closeOnBack":false)") == "UI_SCHEMA /closeOnBack");
    CHECK(code(GO, R"(, "closeOnBack":true)", "MODAL") == "none");
}

TEST_CASE("stored forms - what the root says of its screen, its members and its prompts") {
    constexpr std::string_view GO = R"({"id": 2, "type": "button"}, {"id": 3, "type": "button", "focusable": false})";
    const auto root = [&GO](std::string_view extra) { return code(GO, ", " + std::string(extra)); };
    CHECK(root(R"("navigation": "PASSIVE", "overlayLayer": "UNDER_MODALS", "defaultFocus": 2)").empty());
    CHECK(root(R"("navigation": "SOME")") == "UI_SCHEMA /navigation");
    CHECK(root(R"("closeOnBack": 1)") == "UI_SCHEMA /closeOnBack");
    CHECK(root(R"("exit": "NEVER")") == "UI_SCHEMA /exit");
    CHECK(root(R"("onReplaced": "DESTROY", "clock": "GAME")").empty());
    CHECK(root(R"("clock": "FAST")") == "UI_SCHEMA /clock");
    CHECK(root(R"("focusable": true)") == "UI_SCHEMA /focusable");
    std::string overlay = forms_document(GO, R"(, "focusable": true)");
    overlay.replace(overlay.find("SCREEN"), 6, "OVERLAY");
    std::vector<ui_diagnostic> kinds = {};
    CHECK_FALSE(parse_document(overlay, "", kinds).has_value());
    REQUIRE(kinds.size() == 1);
    CHECK(kinds[0].pointer == "/kind");
    CHECK(root(R"("defaultFocus": 40)") == "UI_UNKNOWN_NODE /defaultFocus");
    CHECK(root(R"("defaultFocus": 3)") == "UI_FOCUS_TARGET_NOT_FOCUSABLE /defaultFocus");
    CHECK(root(R"("back": {"emit": "Count"})") == "UI_UNKNOWN_EVENT /back/emit");
    CHECK(root(R"("back": {})") == "UI_SCHEMA /back/emit");
    CHECK(root(R"("script": {"class": "Menu Script"})") == "UI_NAME_INVALID /script/class");
    CHECK(root(R"("spawns": ["toast.ui.json"])") == "UI_ASSET_PATH_INVALID /spawns/0");
    CHECK(root(R"("prompts": {})") == "UI_SCHEMA /prompts");
    CHECK(root(R"("prompts": [{"action": "CONFIRM"}, {"action": "PAUSE", "hidden": true}])").empty());
    CHECK(root(R"("prompts": [{"action": "PAUSE"}])") == "UI_PROMPT_NO_LABEL /prompts/0");

    const auto members = [&root](std::string_view lists) { return root(R"("members": {)" + std::string(lists) + "}"); };
    CHECK(members(R"("properties": [{"id": 8, "name": "Open", "kind": "BOOL", "access": "PRIVATE"}])").empty());
    CHECK(members(R"("properties": [{"id": 8, "name": "Open", "kind": "BOOL", "access": "EXPOSED"}])") ==
          "UI_SCHEMA /members/properties/0/access");
    CHECK(members(R"("properties": [{"id": 7, "name": "Open", "kind": "BOOL"}])") ==
          "UI_DUPLICATE_ID /members/properties/0/id");
    CHECK(members(R"("events": [{"id": 8, "name": "Count"}])") == "UI_DUPLICATE_NAME /members/events/0/name");
    CHECK(members(R"("events": {})") == "UI_SCHEMA /members/events");
    CHECK(members(R"("events": [{"id": 20, "name": "Shut"}])") == "UI_ID_INVALID /members/events/0/id");
    CHECK(members(R"("events": [{"name": "Shut"}])") == "UI_SCHEMA /members/events/0/id");
    CHECK(members(R"("events": [{"id": 8}])") == "UI_SCHEMA /members/events/0/name");
    CHECK(members(R"("functions": [{"id": 8, "name": "Menu", "body": []}])") ==
          "UI_MEMBER_RESERVED_NAME /members/functions/0/name");
    CHECK(widget_code(R"({"id": 2, "type": "panel", "name": "Shut"})",
                      R"(, "members": {"events": [{"id": 8, "name": "Shut"}]})") ==
          "UI_DUPLICATE_NAME /root/children/0/name");
    CHECK(members(R"("functions": [{"id": 8, "name": "Close", "body": "SCRIPT"}])") ==
          "UI_SCHEMA /members/functions/0/body");
    CHECK(members(R"("functions": [{"id": 8, "name": "Close", "body": [{"do": "emit", "event": "Shut"}]}])") ==
          "UI_UNKNOWN_EVENT /members/functions/0/body/0/event");
    // What a function's body and a route emit may be an event below EXPOSED.
    CHECK(widget_code(GO, R"(, "members": {"events": [{"id": 8, "name": "Shut"}],
"functions": [{"id": 9, "name": "Close", "body": [{"do": "emit", "event": "Shut"}]}]}, "routes": [
{"node": 2, "on": "clicked", "do": [{"do": "emit", "event": "Shut"}]}], "script": {"class": "Menu"})").empty());
    const outcome emitted = read(GO, R"(, "members": {"events": [{"id": 8, "name": "Shut"}]}, "routes": [
{"node": 2, "on": "clicked", "do": [{"do": "emit", "event": "Shut"}]}])", "WIDGET");
    CHECK(std::any_of(emitted.later.begin(), emitted.later.end(), [](const ui_diagnostic &entry) {
        return entry.pointer == "/routes/0/do/0/event";
    }));
}

TEST_CASE("access levels - a member has a level that someone can use") {
    const auto members = [](std::string_view lists, std::string_view kind = "WIDGET") {
        return code(R"({"id": 2, "type": "button"})", R"(, "members": {)" + std::string(lists) + "}", kind);
    };
    const auto property = [&members](std::string_view more, std::string_view kind = "WIDGET") {
        const std::string text = R"("properties": [{"id": 8, "name": "Open", "kind": "BOOL")" + std::string(more);
        return members(text + "}]", kind);
    };
    const auto event = [&members](std::string_view more, std::string_view kind = "WIDGET") {
        return members(R"("events": [{"id": 8, "name": "Shut")" + std::string(more) + "}]", kind);
    };
    const auto function = [&members](std::string_view more, std::string_view kind = "WIDGET") {
        const std::string text = R"("functions": [{"id": 8, "name": "Close", "body": [])" + std::string(more);
        return members(text + "}]", kind);
    };
    const std::string refused = "UI_ACCESS_NOT_APPLICABLE /members/";
    for (const std::string_view level : {"PRIVATE", "PROTECTED", "PUBLIC"}) {
        CAPTURE(level);
        const std::string access = R"(, "access": ")" + std::string(level) + "\"";
        const bool low = level == "PRIVATE";
        CHECK(property(access).empty());
        CHECK(function(access).empty());
        CHECK(event(access) == (level == "PUBLIC" ? "" : refused + "events/0/access"));
        // Nothing nests or extends a screen.
        CHECK(property(access, "SCREEN") == (low ? "" : refused + "properties/0/access"));
        CHECK(function(access, "SCREEN") == (low ? "" : refused + "functions/0/access"));
        CHECK(event(access, "SCREEN") == refused + "events/0/access");
        CHECK(function(access + R"(, "overridable": true)") == (low ? refused + "functions/0/overridable" : ""));
    }
    CHECK(property({}).empty());
    CHECK(event({}).empty());
    CHECK(event({}, "SCREEN") == refused + "events/0");
    CHECK(function(R"(, "overridable": true)") == refused + "functions/0/overridable");
    CHECK(function(R"(, "overridable": true)", "SCREEN") == refused + "functions/0/overridable");
    CHECK(function(R"(, "overridable": false)", "SCREEN").empty());
    CHECK(property(R"(, "access": "PUBLIC", "overridable": true)") == refused + "properties/0/overridable");

    // The contract's members are EXPOSED, and say no level.
    for (const std::string_view named : {R"("name": "Volume")", R"("name": "Pressed")"}) {
        CAPTURE(named);
        std::string text = forms_document(R"({"id": 2, "type": "button"})");
        text.insert(text.find(named), R"("access": "PUBLIC", )");
        std::vector<ui_diagnostic> problems = {};
        CHECK_FALSE(parse_document(text, "", problems).has_value());
        REQUIRE(problems.size() == 1);
        CHECK(problems[0].code == "UI_ACCESS_NOT_APPLICABLE");
        CHECK(problems[0].pointer.ends_with("/access"));
    }
}

TEST_CASE("access levels - call_base stands in the body of an override, and Base is no member's name") {
    constexpr std::string_view GO = R"({"id": 2, "type": "button"})";
    CHECK(code(GO, routes(R"({"node": 2, "on": "clicked", "do": [{"do": "call_base"}]})")) ==
          "UI_CALL_BASE_NO_BASE /routes/0/do/0");
    CHECK(widget_code(GO, R"(, "members": {"functions": [{"id": 8, "name": "Close", "access": "PUBLIC",
"overridable": true, "body": [{"do": "call_base"}]}]})") == "UI_CALL_BASE_NO_BASE /members/functions/0/body/0");
    for (const std::string_view name : {"Base", "base", "BaseView", "baseView"}) {
        CAPTURE(name);
        CHECK(code(R"({"id": 2, "type": "button", "name": ")" + std::string(name) + "\"}") ==
              "UI_MEMBER_RESERVED_NAME /root/children/0/name");
        CHECK(code(GO, R"(, "members": {"properties": [{"id": 8, "kind": "BOOL", "name": ")" + std::string(name) +
                         "\"}]}") == "UI_MEMBER_RESERVED_NAME /members/properties/0/name");
    }
    CHECK(code(R"({"id": 2, "type": "button", "name": "Basement"})") == "none");
}

TEST_CASE("access levels - the public hash holds the contract and the PUBLIC members") {
    const auto hashes = [](std::string_view lists, std::string_view old = {}, std::string_view now = {}) {
        const std::string members = R"(, "members": {)" + std::string(lists) + "}";
        std::string text = forms_document(R"({"id": 2, "type": "button"})", members);
        text.replace(text.find("SCREEN"), 6, "WIDGET");
        if (!old.empty()) {
            text.replace(text.find(old), old.size(), now);
        }
        std::vector<ui_diagnostic> problems = {};
        const core::result<parsed_document> parsed = parse_document(text, "", problems);
        REQUIRE_MESSAGE(parsed.has_value(), (problems.empty() ? "" : problems[0].message));
        const ui_program &program = parsed.value().program;
        const core::result<ui_program> decoded = decode_program(encode_program(program));
        CONJURE_REQUIRE_OK(decoded);
        CHECK(decoded.value().publicHash == program.publicHash);
        return std::pair(program.contract.hash, program.publicHash);
    };
    const auto property = [&hashes](std::string_view text) {
        return hashes(R"("properties": [{"id": 8, )" + std::string(text) + "}]");
    };
    const auto none = hashes("");
    CHECK(none.first != none.second);
    // Below PUBLIC a member is no other document's business.
    CHECK(property(R"("name": "Open", "kind": "BOOL")") == none);
    CHECK(property(R"("name": "Open", "kind": "BOOL", "access": "PROTECTED")") == none);

    const auto open = property(R"("name": "Open", "kind": "BOOL", "access": "PUBLIC")");
    CHECK(open.first == none.first);
    CHECK(open.second != none.second);
    CHECK(property(R"("name": "Open", "kind": "BOOL", "access": "PUBLIC", "default": true)") == open);
    CHECK(property(R"("name": "Shut", "kind": "BOOL", "access": "PUBLIC")") != open);
    CHECK(property(R"("name": "Open", "kind": "INT", "access": "PUBLIC")") != open);

    constexpr std::string_view SIDE = R"("properties": [{"id": 8, "name": "At", "kind": "ENUM", "enum": "Side",
"access": "PUBLIC"}])";
    CHECK(hashes(SIDE).second != hashes(SIDE, "CENTRE", "MIDDLE").second);
    // Column also uses Side. Change just that field to Other so only the public property depends on Side.
    const auto isolated = [](std::string_view middle) {
        std::string text = forms_document(R"({"id": 2, "type": "button"})", R"(, "members": {
            "properties": [{"id": 8, "name": "At", "kind": "ENUM", "enum": "Side", "access": "PUBLIC"}]})");
        text.replace(text.find("SCREEN"), 6, "WIDGET");
        constexpr std::string_view FIELD = R"("enum": "Side")";
        text.replace(text.find(FIELD), FIELD.size(), R"("enum": "Other")");
        text.replace(text.find("CENTRE"), 6, middle);
        std::vector<ui_diagnostic> problems = {};
        const auto parsed = parse_document(text, "", problems);
        CONJURE_REQUIRE_OK(parsed);
        const auto &program = parsed.value().program;
        return std::pair(program.contract.hash, program.publicHash);
    };
    const auto centre = isolated("CENTRE");
    const auto middle = isolated("MIDDLE");
    CHECK(centre.first == middle.first);
    CHECK(centre.second != middle.second);
    const auto function = [&hashes](std::string_view more) {
        return hashes(R"("functions": [{"id": 8, "name": "Close", "body": [], "access": "PUBLIC")" +
                      std::string(more) + "}]").second;
    };
    CHECK(function({}) == function(R"(, "params": [], "overridable": true)"));
    CHECK(function({}) != function(R"(, "params": [{"name": "now", "kind": "BOOL"}])"));
    CHECK(function({}) != function(R"(, "completes": "Closed")"));
    const auto event = [&hashes](std::string_view more) {
        return hashes(R"("events": [{"id": 8, "name": "Closed", "access": "PUBLIC")" + std::string(more) + "}]").second;
    };
    CHECK(event({}) == event(R"(, "payload": [])"));
    CHECK(event({}) != event(R"(, "payload": [{"name": "now", "kind": "BOOL"}])"));
}

TEST_CASE("stored forms - reactions, visual states and timers") {
    constexpr std::string_view GO = R"({"id": 2, "type": "button"})";
    const auto reaction = [&GO](std::string_view on, std::string_view action = R"({"do": "back"})") {
        return code(
          GO,
          R"(, "reactions": [{"id": 1, "on": )" + std::string(on) + R"(, "do": [)" + std::string(action) + "]}]"
        );
    };
    CHECK(reaction("[1, 7]").empty());
    CHECK(reaction("[1, 19]") == "UI_UNKNOWN_MEMBER /reactions/0/on/1");
    CHECK(reaction("[]") == "UI_SCHEMA /reactions/0/on");
    const auto repeated = [](std::string_view item, usize count) {
        std::string list(item);
        for (usize index = 1; index < count; ++index) {
            list += ", " + std::string(item);
        }
        return list;
    };
    CHECK(reaction("[" + repeated("1", 256) + "]").empty());
    CHECK(reaction("[" + repeated("1", 257) + "]") == "UI_SCHEMA /reactions/0/on");
    CHECK(reaction("[1]", repeated(R"({"do": "back"})", 4096)).empty());
    CHECK(reaction("[1]", repeated(R"({"do": "back"})", 4097)) == "UI_SCHEMA /reactions/0/do");
    CHECK(reaction(R"({"node": 2, "event": "clicked"})").empty());
    // An event the node does not raise, as for a route; what another document or a later form raises is not judged.
    CHECK(reaction(R"({"node": 2, "event": "clickd"})") == "UI_ROUTE_INVALID /reactions/0/on/event");
    CHECK(reaction(R"({"node": 1, "event": "clicked"})") == "UI_ROUTE_INVALID /reactions/0/on/event");
    CHECK(reaction(R"({"node": 2, "event": "hover_started"})") == "UI_ROUTE_INVALID /reactions/0/on/event");
    CHECK(reaction(R"({"node": 2, "event": "held"})").empty());
    CHECK(code(R"({"id": 2, "use": "assets://ui/row.ui.json"})",
               R"(, "reactions": [{"id": 1, "on": {"node": 2, "event": "Activated"}, "do": []}])").empty());
    CHECK(reaction(R"({"node": 9, "event": "clicked"})") == "UI_UNKNOWN_NODE /reactions/0/on/node");
    CHECK(reaction(R"({"action": "PAUSE", "focused": 9})") == "UI_FOCUSED_TRIGGER_NODE /reactions/0/on/focused");
    CHECK(reaction("[1]", R"({"do": "animate"})") == "UI_NOT_YET_SUPPORTED /reactions/0/do/0/do");
    CHECK(reaction("[1]", R"({"do": "explode"})") == "UI_SCHEMA /reactions/0/do/0/do");
    CHECK(reaction("[1]", R"({"do": "set_state", "node": 9, "state": "low"})") ==
          "UI_UNKNOWN_NODE /reactions/0/do/0/node");

    const auto timers = [&GO](std::string_view list) {
        return code(GO, R"(, "timers": [)" + std::string(list) + "]");
    };
    CHECK(timers(R"({"id": 1, "delay": "Volume", "do": []})").empty());
    CHECK(timers(R"({"id": 1, "delay": -1, "do": []})") == "UI_SCHEMA /timers/0/delay");
    CHECK(timers(R"({"id": 1, "delay": 1})") == "UI_SCHEMA /timers/0/do");
    CHECK(timers(R"({"id": 0, "delay": 1, "do": []})") == "UI_ID_INVALID /timers/0/id");
    CHECK(timers(R"({"id": 1, "delay": 1, "do": []}, {"id": 1, "delay": 1, "do": []})") ==
          "UI_DUPLICATE_ID /timers/1/id");
    std::string counted = R"({"id": 1, "delay": 1, "do": []})";
    for (u32 id = 2; id <= 1024; ++id) {
        counted += R"(, {"id": )" + std::to_string(id) + R"(, "delay": 1, "do": []})";
    }
    CHECK(timers(counted).empty());
    CHECK(timers(counted + R"(, {"id": 1025, "delay": 1, "do": []})") == "UI_SCHEMA /timers");
    CHECK(code(GO, R"(, "visualStates": [{"node": 2, "state": "low", "when": "Count < 3"}])").empty());
    CHECK(code(GO, R"(, "visualStates": [{"node": 2, "state": "new", "when": "Count < 3"}])").empty());
    CHECK(code(GO, R"(, "visualStates": [{"node": 2, "state": "low"}])") == "UI_SCHEMA /visualStates/0/when");
}

TEST_CASE("stored forms - profiles change nodes of the document, and no popup") {
    const auto profile = [](std::string_view fields) {
        return code(R"({"id": 2, "type": "button"})", R"(, "profiles": [{)" + std::string(fields) + "}]");
    };
    const auto entry = [&profile](std::string_view fields) {
        return profile(R"("profile": "Gameplay", "set": [{)" + std::string(fields) + "}]");
    };
    CHECK(profile(R"("profile": "Gameplay.Vehicle.Full", "maxAspect": 1.78)").empty());
    CHECK(profile(R"("profile": "Gameplay", "aspect": {"max": 2.39})").empty());
    CHECK(profile(R"("profile": "Gameplay", "aspect": {"min": 2, "max": 1})") ==
          "UI_ASPECT_INVALID /profiles/0/aspect/min");
    CHECK(profile(R"("profile": "Gameplay", "aspect": {"max": 2}, "maxAspect": 2)") ==
          "UI_ASPECT_INVALID /profiles/0/maxAspect");
    CHECK(profile(R"("profile": "Gameplay", "maxAspect": 0)") == "UI_ASPECT_INVALID /profiles/0/maxAspect");
    CHECK(profile(R"("profile": "Gameplay..Full")") == "UI_NAME_INVALID /profiles/0/profile");
    CHECK(profile(R"("profile": "gameplay")") == "UI_NAME_INVALID /profiles/0/profile");
    CHECK(profile(R"("profile": "A.B.C.D.E.F.G")") == "UI_NAME_INVALID /profiles/0/profile");
    CHECK(profile(R"("set": [])") == "UI_SCHEMA /profiles/0/profile");
    CHECK(entry(R"("node": 2, "prop": "visible", "value": false)").empty());
    CHECK(entry(R"("node": 9, "prop": "visible", "value": false)") == "UI_UNKNOWN_NODE /profiles/0/set/0/node");
    CHECK(entry(R"("node": 2, "prop": "visible")") == "UI_SCHEMA /profiles/0/set/0/value");
    CHECK(entry(R"("node": 2, "prop": "popup.side", "value": "LEFT")") == "UI_POPUP_PROFILED /profiles/0/set/0/prop");

    std::string many = R"("node": 2, "prop": "opacity", "value": 1)";
    for (u32 index = 1; index < 1024; ++index) {
        many += R"(}, {"node": 2, "prop": "opacity", "value": 1)";
    }
    CHECK(entry(many).empty());
    CHECK(entry(many + R"(}, {"node": 2, "prop": "opacity", "value": 1)") == "UI_SCHEMA /profiles");
    CHECK(code("", R"(, "profileTransition": {"duration": 0.2, "curve": "BOUNCE"})") ==
          "UI_SCHEMA /profileTransition/curve");
}

TEST_CASE("stored forms - actions name nodes, events and widgets there are") {
    const std::string at = "/routes/0/do/0";
    const auto act = [](std::string_view action, std::string_view extra = {}) {
        return code(
          R"({"id": 2, "type": "button"})",
          routes(R"({"node": 2, "on": "clicked", "do": [{"do": )" + std::string(action) + "}]}") + std::string(extra)
        );
    };
    CHECK(act(R"("set", "target": "Count", "value": 1)").empty());
    CHECK(act(R"("set", "target": "Count")") == "UI_SCHEMA " + at + "/value");
    CHECK(act(R"("set", "target": "Counts", "value": 1)") == "UI_UNKNOWN_MEMBER " + at + "/target");
    CHECK(act(R"("set", "target": "Pressed", "value": 1)") == "UI_UNKNOWN_MEMBER " + at + "/target");
    CHECK(act(R"("set", "target": "Fixed", "value": 1)") == "UI_WRITE_TO_INPUT " + at + "/target");
    CHECK(act(R"("set", "target": "Bar.Value", "value": 1)").empty());
    CHECK(act(R"("set", "target": "Count", "node": 2, "prop": "opacity", "value": 1)") == "UI_SCHEMA " + at);
    CHECK(act(R"("set", "node": 2, "value": 1)") == "UI_SCHEMA " + at);
    CHECK(act(R"("focus", "node": 2)").empty());
    CHECK(act(R"("focus", "node": 9)") == "UI_UNKNOWN_NODE " + at + "/node");
    CHECK(act(R"("push")") == "UI_SCHEMA " + at + "/instance");
    CHECK(act(R"("back", "now": true)") == "UI_SCHEMA " + at + "/now");
    CHECK(act(R"("call", "function": "Go", "args": [1])") == "UI_SCHEMA " + at + "/args");
    CHECK(act(R"("call", "function": "Go", "args": {"text": {"key": "go.now"}, "tint": [1, 0, 0, 1], "rows": []})")
            .empty());
    CHECK(act(R"("call_base", "args": {"text": [1, 2]})") == "UI_SCHEMA " + at + "/args/text");
    CHECK(act(R"("call_base", "args": {"text": null})") == "UI_SCHEMA " + at + "/args/text");
    CHECK(act(R"("call_base", "args": {"text": "A", "text": "B"})") == "UI_SCHEMA " + at + "/args/text");
    CHECK(act(R"("play_transition", "node": 2, "name": "checked")").empty());
    CHECK(act(R"("play_transition", "node": 2, "name": "2nd")") == "UI_NAME_INVALID " + at + "/name");
    CHECK(act(R"("play_sound")") == "UI_NOT_YET_SUPPORTED " + at + "/do");

    constexpr std::string_view SPAWNS = R"(, "spawns": ["assets://ui/toast.ui.json"])";
    CHECK(act(R"("spawn", "use": "assets://ui/toast.ui.json", "into": 1)", SPAWNS).empty());
    CHECK(act(R"("spawn", "use": "assets://ui/note.ui.json", "into": 1)", SPAWNS) ==
          "UI_SPAWN_UNDECLARED " + at + "/use");
    CHECK(act(R"("spawn", "use": "assets://ui/toast.ui.json", "kind": "label", "into": 1)", SPAWNS) ==
          "UI_SCHEMA " + at);
    CHECK(act(R"("spawn", "kind": "stack", "into": 1)") == "UI_SCHEMA " + at + "/kind");
    CHECK(code(R"({"id": 2, "type": "button"}, {"id": 3, "type": "label"})",
               routes(R"({"node": 2, "on": "clicked", "do": [{"do": "spawn", "kind": "label", "into": 3}]})")) ==
          "UI_NOT_A_PARENT " + at + "/into");
    const auto exposed = [&](std::string_view what, std::string_view form) {
        return act(R"("spawn", )" + std::string(what) + R"(, "into": 1, "expose": )" + std::string(form), SPAWNS);
    };
    constexpr std::string_view TOAST = R"("use": "assets://ui/toast.ui.json")";
    constexpr std::string_view TITLE =
      R"({"widget": "Toast", "properties": [{"member": "Title", "as": "ToastTitle"}]})";
    CHECK(exposed(TOAST, TITLE).empty());
    CHECK(exposed(TOAST, R"({"widget": true})").empty());
    CHECK(exposed(TOAST, R"({"widget": 3})") == "UI_SCHEMA " + at + "/expose/widget");
    CHECK(exposed(TOAST, R"({"properties": [{"member": "Title"}]})") == "UI_SCHEMA " + at + "/expose/properties/0/as");
    CHECK(exposed(TOAST, "{}") == "UI_EXPOSE_EMPTY " + at + "/expose");
    CHECK(exposed(R"("kind": "label")", R"({"widget": "Line"})").empty());
    CHECK(exposed(R"("kind": "label")", TITLE) == "UI_EXPOSE_BUILTIN_PROPERTY " + at + "/expose/properties");
    CHECK(act(R"("remove", "target": "SELF")").empty());
    CHECK(act(R"("remove", "target": 2)") == "UI_REMOVE_AUTHORED " + at + "/target");
    CHECK(act(R"("remove", "into": 1)") == "UI_SCHEMA " + at);
    CHECK(act(R"("remove", "into": 1, "which": "OLDEST", "keep": -1)") == "UI_SCHEMA " + at + "/keep");

    const auto route = [](std::string_view trigger) {
        return code(
          R"({"id": 2, "type": "button"})",
          routes("{" + std::string(trigger) + R"(, "do": [{"do": "back"}]})")
        );
    };
    CHECK(route(R"("action": "PAUSE", "focused": 2, "prompt": {"label": "Count"})").empty());
    CHECK(route(R"("action": "PAUSE", "focused": 9)") == "UI_FOCUSED_TRIGGER_NODE /routes/0/focused");
    CHECK(route(R"("action": "PAUSE", "prompt": {})") == "UI_PROMPT_NO_LABEL /routes/0/prompt");
    CHECK(route(R"("action": "CANCEL", "prompt": {})").empty());
    CHECK(route(R"("node": 2, "on": "clicked", "focused": 2)") == "UI_SCHEMA /routes/0/focused");
}

TEST_CASE("stored forms - interaction states need a control and containers have no fill") {
    for (std::string_view name : {"hovered", "focused", "pressed"}) {
        const auto seen = read(std::format(R"({{"id":2,"type":"panel","states":{{"{}":{{"opacity":0.5}}}}}})", name));
        REQUIRE(seen.later.size() == 1);
        CHECK(seen.later.front().code == "UI_NOT_YET_SUPPORTED");
        CHECK(seen.later.front().pointer == "/root/children/0/states/" + std::string(name));
    }
    CHECK(code(R"({"id":2,"type":"stack","axis":"ROW","states":{"normal":{"fill":"#ffffff"}}})") ==
      "UI_STYLE_PROPERTY_NOT_STYLEABLE /root/children/0/states/normal/fill");
    CHECK(code(R"({"id":2,"type":"panel","states":{"normal":{},"disabled":{},"selected":{"opacity":0.5}}})") ==
      "none");
}

TEST_CASE("stored forms - state properties reject wrong kinds and out of range opacity") {
    const std::string at = "/root/children/0/states/focused/";
    CHECK(code(R"({"id":2,"type":"panel","states":{"focused":{"outline":"#ffffff"}}})") ==
      "UI_STYLE_PROPERTY_NOT_STYLEABLE " + at + "outline");
    CHECK(code(R"({"id":2,"type":"image","states":{"focused":{"fill":"#ffffff"}}})") ==
      "UI_STYLE_PROPERTY_NOT_STYLEABLE " + at + "fill");
    CHECK(code(R"({"id":2,"type":"button","states":{"focused":{"opacity":1.1}}})") == "UI_SCHEMA " + at + "opacity");
    CHECK(code(R"({"id":2,"type":"button","states":{"focused":{"fill":"#12345G"}}})") == "UI_SCHEMA " + at + "fill");
}

TEST_CASE("stored forms - focus, navigation and the ways of input") {
    const std::string at = "/root/children/0";
    const auto button = [](std::string_view member) {
        return code(R"({"id": 2, "type": "button", )" + std::string(member) + "}");
    };
    CHECK(button(R"("focusable": true)") == "none");
    CHECK(button(R"("focusable": false)") == "none");
    CHECK(button(R"("nav": {"up": 1, "left": null})") == "none");
    CHECK(button(R"("nav": {"up": 9})") == "UI_UNKNOWN_NODE " + at + "/nav/up");
    CHECK(button(R"("holdRepeat": {"delay": 0.01})") == "UI_HOLD_REPEAT_RANGE " + at + "/holdRepeat/delay");
    CHECK(button(R"("holdRepeat": {"startRate": 31})") == "UI_HOLD_REPEAT_RANGE " + at + "/holdRepeat/startRate");
    CHECK(button(R"("hitTest": "ALL")") == "UI_SCHEMA " + at + "/hitTest");
    CHECK(button(R"("a11y": {"name": {"bind": "Count"}})").empty());
    CHECK(button(R"("a11y": {"name": 3})").starts_with("UI_"));
    CHECK(button(R"("a11y": {"name": {"key": "menu.start"}, "role": "switch"})").empty());
    CHECK(button(R"("a11y": {"name": "Start game"})").ends_with(at + "/a11y/name"));
    CHECK(button(R"("a11y": {"role": "buton"})") == "UI_SCHEMA " + at + "/a11y/role");
    CHECK(button(R"("states": {"checked": {}, "new": {}})").empty());
    CHECK(button(R"("states": {"low": {}, "high": {}, "low": {}})") == "UI_SCHEMA " + at + "/states/low");
    CHECK(button(R"("states": {"hovered": 1})") == "UI_SCHEMA " + at + "/states/hovered");
    CHECK(button(R"("states": {"very low": {}})") == "UI_NAME_INVALID " + at + "/states/very low");
    CHECK(button(R"("showForInput": ["GAMEPAD"])") == "UI_SHOW_FOR_INPUT_NOT_CONTAINER " + at + "/showForInput");
    CHECK(code(panel(R"("holdRepeat": {})")) == "UI_HOLD_REPEAT_NOT_BUTTON " + at + "/holdRepeat");
    CHECK(button(R"("richText": true)") == "UI_RICH_TEXT_NOT_TEXT " + at + "/richText");

    CHECK(code(panel(R"("showForInput": ["GAMEPAD"])")).empty());
    CHECK(code(panel(R"("showForInput": [])")) == "UI_SHOW_FOR_INPUT_EMPTY " + at + "/showForInput");
    CHECK(code(panel(R"("showForInput": ["TOUCH"])")) == "UI_SCHEMA " + at + "/showForInput/0");

    const auto scope = [](std::string_view fields) {
        return code(
          R"({"id": 2, "type": "stack", "axis": "ROW", "focusScope": {)" + std::string(fields) +
          R"(}, "children": [{"id": 3, "type": "button", "focusable": false}, {"id": 4, "type": "button"}]})"
        );
    };
    CHECK(scope(R"("enter": "DEFAULT", "default": 4, "trap": true)") == "none");
    CHECK(scope(R"("enter": "FIRST")") == "UI_SCHEMA " + at + "/focusScope/enter");
    CHECK(scope(R"("default": 3)") == "UI_FOCUS_TARGET_NOT_FOCUSABLE " + at + "/focusScope/default");
    CHECK(code(panel(R"("focusScope": {"enter": "LAST"})")) == "none");
    CHECK(button(R"("focusScope": {"enter": "LAST"})") == "UI_SCHEMA " + at + "/focusScope");

    std::vector<ui_diagnostic> issues = {};
    const auto parsed = parse_document(forms_document(
      R"({"id": 2, "type": "stack", "axis": "ROW", "focusScope": {"enter": "LAST", "default": 4, "trap": true},)"
      R"("children":[{"id": 3, "type": "button", "focusable": false},)"
      R"({"id": 4, "type": "button", "nav":{"up":1,"left":null}}]})"
    ), "", issues);
    CONJURE_REQUIRE_OK(parsed);
    const auto &nodes = parsed.value().program.nodes;
    REQUIRE(nodes.size() == 4);
    CHECK(nodes[1].lastFocus);
    CHECK(nodes[1].trapFocus);
    CHECK(nodes[1].focusDefault == 4);
    CHECK_FALSE(nodes[2].focusable);
    CHECK(nodes[3].nav[0] == 1);
    CHECK(nodes[3].nav[2] == ~0u);
}

TEST_CASE("stored forms - toggle groups, switchers, scale boxes and nested widgets") {
    const std::string at = "/root/children/0";
    const auto group = [](std::string_view children, std::string_view fields = R"("mode": "RADIO")") {
        return code(
          R"({"id": 2, "type": "stack", "axis": "ROW", "toggleGroup": {)" + std::string(fields) +
          R"(}, "children": [)" + std::string(children) + "]}"
        );
    };
    constexpr std::string_view INNER = R"({"id": 4, "type": "stack", "axis": "ROW", "toggleGroup": {}})";
    CHECK(group("").empty());
    CHECK(group("", R"("limit": -1)") == "UI_SCHEMA " + at + "/toggleGroup/limit");
    CHECK(group("", R"("member": "is on")") == "UI_NAME_INVALID " + at + "/toggleGroup/member");
    CHECK(group(R"({"id": 3, "type": "toggle", "children": [)" + std::string(INNER) + "]}") ==
          "UI_GROUP_NESTED " + at + "/children/0");
    CHECK(group(R"({"id": 3, "type": "toggle"})") == "UI_NOT_YET_SUPPORTED " + at + "/children/0/type");
    // A panel is no member of the group, so it may hold a group of its own.
    CHECK(group(R"({"id": 3, "type": "panel", "children": [)" + std::string(INNER) + "]}").empty());

    CHECK(code(R"({"id": 2, "type": "switcher", "index": "Count"})").empty());
    CHECK(code(R"({"id": 2, "type": "switcher"})") == "UI_SCHEMA " + at + "/index");
    const auto box = [](std::string_view member) {
        return code(R"({"id": 2, "type": "scale_box", )" + std::string(member) + "}");
    };
    CHECK(box(R"("children": [{"id": 3, "type": "panel"}])").empty());
    CHECK(box(R"("children": [{"id": 3, "type": "panel"}, {"id": 4, "type": "panel"}])") ==
          "UI_SCALE_BOX_CHILDREN " + at + "/children");
    CHECK(box(R"("fit": "FILL")") == "UI_SCHEMA " + at + "/fit");

    const auto widget = [](std::string_view members) {
        return code(R"({"id": 2, "use": "assets://ui/toast.ui.json")" + std::string(members) + "}");
    };
    CHECK(widget(R"(, "set": {"Text": "Hi"}, "bind": {"Open": {"source": "Count", "mode": "TWO_WAY"}})").empty());
    CHECK(widget(R"(, "bind": {"Open": {"source": "Count", "mode": "REPORT"}})") ==
          "UI_SCHEMA " + at + "/bind/Open/mode");
    CHECK(widget(R"(, "bind": {"Open": {}})") == "UI_SCHEMA " + at + "/bind/Open/source");
    CHECK(widget(R"(, "bind": {"Open": "Count", "Open": "Volume"})") == "UI_SCHEMA " + at + "/bind/Open");
    CHECK(widget(R"(, "set": {"Hint": {"key": "options.fov.hint"}, "Tint": [1, 0, 0, 1], "Rows": [{"Key": 1}]})")
            .empty());
    CHECK(widget(R"(, "set": {"Tint": [1, 0, 0]})") == "UI_SCHEMA " + at + "/set/Tint");
    CHECK(widget(R"(, "children": [])") == "UI_SCHEMA " + at + "/children");
    CHECK(code(R"({"id": 2, "use": "toast"})") == "UI_ASSET_PATH_INVALID " + at + "/use");
    CHECK(code(R"({"id": 2})") == "UI_SCHEMA " + at + "/type");

    CHECK(code(R"({"id": 2, "type": "scroll_view", "axis": "ROW", "fling": false})") == "none");
    CHECK(code(R"({"id": 2, "type": "scroll_view", "axis": "ROW", "fling": true})").empty());
}

TEST_CASE("stored forms - a label's overflow is cooked, and a marquee is set aside") {
    const std::string at = "/root/children/0";
    const auto label = [](std::string_view members) {
        return R"({"id": 2, "type": "label", )" + std::string(members) + "}";
    };
    const auto node = [&label](std::string_view members) {
        std::vector<ui_diagnostic> problems = {};
        const core::result<parsed_document> parsed = parse_document(forms_document(label(members)), "", problems);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().later.empty());
        const core::result<ui_program> decoded = decode_program(encode_program(parsed.value().program));
        CONJURE_REQUIRE_OK(decoded);
        return decoded.value().nodes[1];
    };
    const program_node plain = node(R"("text": "A")");
    CHECK(plain.overflow == text_overflow::CLIP);
    CHECK_FALSE(plain.wrap);
    CHECK(plain.maxLines == 0);
    CHECK(plain.minScale == 0.75f);
    const program_node shrinks = node(R"("overflow": "SHRINK", "wrap": true, "maxLines": 3, "minScale": 0.5)");
    CHECK(shrinks.overflow == text_overflow::SHRINK);
    CHECK(shrinks.wrap);
    CHECK(shrinks.maxLines == 3);
    CHECK(shrinks.minScale == 0.5f);
    CHECK(node(R"("overflow": "ELLIPSIS")").overflow == text_overflow::ELLIPSIS);

    CHECK(code(label(R"("overflow": "FADE")")) == "UI_SCHEMA " + at + "/overflow");
    CHECK(code(label(R"("maxLines": 65536)")) == "UI_SCHEMA " + at + "/maxLines");
    CHECK(code(label(R"("minScale": 0)")) == "UI_SCHEMA " + at + "/minScale");
    CHECK(code(label(R"("minScale": 1.5)")) == "UI_SCHEMA " + at + "/minScale");
    CHECK(code(label(R"("overflow": "MARQUEE", "marquee": {"gap": 12})")).empty());
    CHECK(code(label(R"("overflow": "MARQUEE", "wrap": true)")) == "UI_MARQUEE_WRAPS " + at + "/overflow");
    CHECK(code(label(R"("marquee": {"speed": -1})")) == "UI_SCHEMA " + at + "/marquee/speed");

    // The decoder holds a label's numbers to the same rules.
    std::vector<ui_diagnostic> problems = {};
    const core::result<parsed_document> parsed = parse_document(forms_document(label(R"("text": "A")")), "", problems);
    CONJURE_REQUIRE_OK(parsed);
    for (const f32 scale : {0.0f, 1.5f, std::numeric_limits<f32>::quiet_NaN()}) {
        ui_program broken = parsed.value().program;
        broken.nodes[1].minScale = scale;
        CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    }
}

TEST_CASE("stored forms - a binding to a member below EXPOSED is set aside") {
    const auto bound = [](std::string_view source) {
        return code(
          R"({"id": 2, "type": "panel"})",
          R"(, "members": {"properties": [{"id": 8, "name": "Open", "kind": "BOOL"}]}, "bindings": [
{"node": 2, "prop": "visible", "source": ")" + std::string(source) + "\"}]"
        );
    };
    CHECK(bound("Open").empty());
    CHECK(bound("Shut") == "UI_UNKNOWN_MEMBER /bindings/0/source");

    // The other forms that name a member see those below EXPOSED too, and hold them to the same kinds.
    constexpr std::string_view OWN = R"(, "members": {"properties": [{"id": 8, "name": "Low", "kind": "FLOAT"},
{"id": 9, "name": "Rows", "kind": "LIST", "row": "Entry"}, {"id": 10, "name": "Place", "kind": "ANCHOR"},
{"id": 11, "name": "Sizes", "kind": "LIST", "row": "Column"}]})";
    const std::string drag = "/root/children/0/children/0/drag/target";
    CHECK(code(thumb("", "Low"), OWN).empty());
    CHECK(code(thumb("", "Rows"), OWN) == "UI_DRAG_TARGET_KIND " + drag);
    const auto rows = [&OWN](std::string_view source, std::string_view key) {
        return code(
          R"({"id": 2, "type": "wrap", "repeat": {"source": ")" + std::string(source) + R"(", "key": ")" +
            std::string(key) + R"(", "template": {"id": 3, "type": "panel"}}})",
          OWN
        );
    };
    CHECK(rows("Rows", "Key").empty());
    CHECK(rows("Rows", "Label") == "UI_SCHEMA /root/children/0/repeat/key");
    CHECK(rows("Low", "Key") == "UI_KIND_MISMATCH /root/children/0/repeat/source");
    CHECK(code(panel(R"("worldAnchor": {"source": "Place"})"), OWN).empty());
    CHECK(code(panel(R"("worldAnchor": {"source": "Low"})"), OWN) ==
          "UI_KIND_MISMATCH /root/children/0/worldAnchor/source");
    const auto sized = [&OWN](std::string_view source) {
        return code(columns(R"({"width": "Width", "weight": "Weight", "align": "Align", "source": ")" +
                            std::string(source) + "\"}"), OWN);
    };
    CHECK(sized("Sizes").empty());
    CHECK(sized("Rows") == "UI_COLUMNS_SOURCE /root/children/0/columns");
    const std::string write =
      routes(R"({"node": 2, "on": "clicked", "do": [{"do": "set", "target": "Low", "value": 1}]})");
    CHECK(code(R"({"id": 2, "type": "button"})", std::string(OWN) + write).empty());

    const auto ratio = [&OWN](std::string_view maximum) {
        return code(
          R"({"id": 2, "type": "panel"})",
          std::string(OWN) + R"(, "bindings": [{"node": 2, "prop": "opacity", "source": "Volume", "convert": [
{"ratio": ")" + std::string(maximum) + "\"}]}]"
        );
    };
    CHECK(ratio("Low").empty());
    CHECK(ratio("Place") == "UI_KIND_MISMATCH /bindings/0/convert/0/ratio");
    CHECK(ratio("Nobody") == "UI_UNKNOWN_MEMBER /bindings/0/convert/0/ratio");
}

TEST_CASE("stored forms - a value of another type is named where it stands") {
    struct wrong {
        std::string children = {};
        std::string extra = {};
        std::string_view pointer = {};
    };
    const std::string at = "/root/children/0";
    const std::string go = R"({"id": 2, "type": "button"})";
    const auto listed = [&go](std::string_view list, std::string_view value, std::string_view pointer) {
        const std::string extra = ", \"" + std::string(list) + "\": [" + std::string(value) + "]";
        return wrong{.children = go, .extra = extra, .pointer = pointer};
    };
    const std::vector<wrong> cases = {
      {panel(R"("popup": 1)"), "", "/root/children/0/popup"},
      {panel(R"("popup": {"focus": "NONE", "anchor": "HERE"})"), "", "/root/children/0/popup/anchor"},
      {panel(R"("popup": {"focus": "NONE", "anchor": {"node": 1}})"), "", "/root/children/0/popup/anchor"},
      {panel(R"("hover": {"delay": true})"), "", "/root/children/0/hover/delay"},
      {panel(R"("states": [])"), "", "/root/children/0/states"},
      {text_input(R"(, "size": 0)"), "", "/root/children/0/size"},
      {columns(R"({"list": [1]})"), "", "/root/children/0/columns/list/0"},
      {panel(R"("worldAnchor": {"source": "OWNER", "occlusion": {"radius": -1}})"), "",
       "/root/children/0/worldAnchor/occlusion/radius"},
      {R"({"id": 2, "type": "wrap", "repeat": {"source": "Items", "key": "Key", "template": 3}})", "",
       "/root/children/0/repeat/template"},
      {R"({"id": 2, "use": "assets://ui/a.ui.json", "bind": []})", "", "/root/children/0/bind"},
      listed("reactions", "1", "/reactions/0"),
      listed("reactions", R"({"id": 1, "on": [1], "do": [{"to": "back"}]})", "/reactions/0/do/0"),
      listed("profiles", R"({"profile": "Gameplay", "set": {}})", "/profiles/0/set"),
      listed("prompts", R"({"action": "CONFIRM", "order": 1.5})", "/prompts/0/order"),
      {repeat("") + ", " + R"({"id": 12, "type": "button"})",
       routes(R"({"node": 12, "on": "clicked", "do": [{"do": "scroll_to", "node": 3, "key": true}]})"),
       "/routes/0/do/0/key"},
      {go, R"(, "spawns": ["assets://ui/a.ui.json"], "reactions": [{"id": 1, "on": [1], "do": [)"
           R"({"do": "spawn", "use": "assets://ui/a.ui.json", "into": 1, "style": 4}]}])",
       "/reactions/0/do/0/style"},
    };
    for (const wrong &entry : cases) {
        CAPTURE(entry.pointer);
        CHECK(code(entry.children, entry.extra) == "UI_SCHEMA " + std::string(entry.pointer));
    }
    CHECK(code(columns(R"({"gap": -1, "list": [{"size": {"mode": "FILL"}}]})")) ==
          "UI_LAYOUT_INVALID " + at + "/columns/gap");
    CHECK(code(panel(R"("popup": {"focus": "NONE", "anchor": {"node": 44, "row": 0}})")) ==
          "UI_POPUP_ANCHOR_INVALID " + at + "/popup/anchor/node");
}

TEST_CASE("stored forms - a node of a row binds to the row's fields and its place") {
    const auto bound = [](std::string_view source, std::string_view prop, std::string_view options = {},
                          std::string_view node = "5") {
        const std::string row = R"({"id": 4, "type": "panel", "children": [{"id": 5, "type": "label"}]})";
        return code(
          R"({"id": 3, "type": "stack", "axis": "COLUMN", "repeat": {"source": "Items", "key": "Key", "template": )" +
            row + std::string(options) + R"(}}, {"id": 6, "type": "label"})",
          R"(, "bindings": [{"node": )" + std::string(node) + R"(, "prop": ")" + std::string(prop) +
            R"(", "source": ")" + std::string(source) + "\"}]"
        );
    };
    constexpr std::string_view TREE = R"(, "tree": {"parent": "Parent"})";
    CHECK(bound("Label", "text").empty());
    CHECK(bound("Volume", "opacity").empty());
    CHECK(bound("Nobody", "text") == "UI_UNKNOWN_MEMBER /bindings/0/source");
    // The field's kind is held to the property's, as a member's is.
    CHECK(bound("Label", "visible") == "UI_KIND_MISMATCH /bindings/0");
    CHECK(bound("index", "text") == "UI_KIND_MISMATCH /bindings/0");
    CHECK(bound("expanded", "visible", TREE).empty());
    CHECK(bound("hasChildren", "visible", TREE).empty());
    CHECK(bound("expanded", "visible") == "UI_UNKNOWN_MEMBER /bindings/0/source");
    // Outside the row there is none.
    CHECK(bound("Label", "text", "", "6") == "UI_UNKNOWN_MEMBER /bindings/0/source");

    const auto prompt = [](std::string_view source) {
        return code(
          R"({"id": 3, "type": "stack", "axis": "ROW", "repeat": {"source": "input.prompts", "key": "Action",
"template": {"id": 4, "type": "label"}}})",
          R"(, "bindings": [{"node": 4, "prop": "text", "source": ")" + std::string(source) + "\"}]"
        );
    };
    CHECK(prompt("Label").empty());
    CHECK(prompt("Action").empty());
    CHECK(prompt("Glyph") == "UI_UNKNOWN_MEMBER /bindings/0/source");
}

TEST_CASE("stored forms - a popup's open and a text field's own properties are bound") {
    const auto bound = [](std::string_view node, std::string_view prop, std::string_view source) {
        return code(
          popup("") + R"(, {"id": 4, "type": "text_input"}, {"id": 5, "type": "panel"})",
          R"(, "members": {"properties": [{"id": 8, "name": "Open", "kind": "BOOL"},
{"id": 9, "name": "Name", "kind": "STRING"}]}, "bindings": [{"node": )" + std::string(node) + R"(, "prop": ")" +
            std::string(prop) + R"(", "source": ")" + std::string(source) + "\"}]"
        );
    };
    CHECK(bound("2", "open", "Open").empty());
    CHECK(bound("2", "open", "Name") == "UI_KIND_MISMATCH /bindings/0");
    CHECK(bound("5", "open", "Open") == "UI_BIND_TARGET_INVALID /bindings/0/prop");
    CHECK(bound("4", "text", "Name").empty());
    CHECK(bound("4", "value", "Volume").empty());
    CHECK(bound("4", "maxLength", "Count").empty());
    CHECK(bound("4", "filter", "Name").empty());
    for (const std::string_view flag : {"mask", "readOnly", "enabled"}) {
        CAPTURE(flag);
        CHECK(bound("4", flag, "Open").empty());
    }
    CHECK(bound("4", "text", "Nobody") == "UI_UNKNOWN_MEMBER /bindings/0/source");
    CHECK(bound("4", "commit", "Open") == "UI_BIND_TARGET_INVALID /bindings/0/prop");
    CHECK(bound("5", "text", "Name") == "UI_BIND_TARGET_INVALID /bindings/0/prop");
}

// Each list is as long as a hostile file may make it, and one nested value makes yyjson walk to an entry by its index
// from the front: a loop over indices would run for minutes here, and the reader ends in a moment.
TEST_CASE("stored forms - a long list of anything is read once" * doctest::timeout(60)) {
    const auto mixed_of = [](usize count) {
        std::string list = "[0]";
        for (usize index = 0; index < count; ++index) {
            list += ",\"a\"";
        }
        return list;
    };
    const std::string mixed = mixed_of(100000);
    const auto first = [](std::string_view children, std::string_view extra) {
        std::vector<ui_diagnostic> problems = {};
        CHECK_FALSE(parse_document(forms_document(children, extra), "", problems).has_value());
        return problems.empty() ? std::string() : problems[0].code + " " + problems[0].pointer;
    };
    constexpr std::string_view GO = R"({"id": 2, "type": "button"})";
    CHECK(first(columns(R"({"list": [)" + mixed + "]}"), "") == "UI_SCHEMA /root/children/0/columns/list");
    CHECK(first(panel(R"("dropTarget": {"accepts": [)" + mixed_of(400000) + "]}"), "") ==
          "UI_SCHEMA /root/children/0/dropTarget/accepts");
    CHECK(first(GO, R"(, "reactions": [{"id": 1, "on": [)" + mixed + R"(], "do": []}])") ==
          "UI_SCHEMA /reactions/0/on");
    CHECK(first(GO, R"(, "bindings": [{"node": 2, "prop": "visible", "source": "Target", "convert": [)" + mixed +
                     "]}]") == "UI_SCHEMA /bindings/0/convert");
    // Each spawn looks its widget up in "spawns".
    std::string spawn = R"({"do": "spawn", "use": "assets://ui/a.ui.json", "into": 1})";
    std::string spawns = spawn;
    for (u32 index = 1; index < 4096; ++index) {
        spawns += "," + spawn;
    }
    CHECK(first(GO, R"(, "spawns": [)" + mixed + R"(], "reactions": [{"id": 1, "on": [1], "do": [)" + spawns + "]}]") ==
          "UI_ASSET_PATH_INVALID /spawns/0");
}

namespace {

    // A document with the elements 'elements' over node 1, a panel "Root"; 2, a button "Go"; 3, a stack "Rows"; 4, a
    // label "Title"; 5, a text field; 6, a button in the template of 3's rows; and 7, an image.
    [[nodiscard]] std::string elements_document(std::string_view elements, std::string_view extra = {}) {
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 9,
"nextMemberId": 9, "contract": {"name": "Menu", "records": [{"name": "Entry", "key": "Key", "fields": [
{"id": 1, "name": "Key", "kind": "INT"}]}], "properties": [{"id": 6, "name": "Count", "kind": "INT", "default": 0},
{"id": 7, "name": "Items", "kind": "LIST", "row": "Entry", "default": []}],
"events": [{"id": 2, "name": "Pressed"}], "elements": )";
        text += elements;
        text += R"(}, "root": {"id": 1, "type": "panel", "name": "Root", "children": [
{"id": 2, "type": "button", "name": "Go"}, {"id": 3, "type": "stack", "axis": "ROW", "name": "Rows",
"repeat": {"source": "Items", "key": "Key", "template": {"id": 6, "type": "button"}}},
{"id": 4, "type": "label", "name": "Title"}, {"id": 5, "type": "text_input"}, {"id": 7, "type": "image"}]})";
        text += extra;
        text += "}";
        return text;
    }

    // As code() does, for one element's members; "" also when only the forms beside it are set aside.
    [[nodiscard]] std::string element_code(std::string_view element, std::string_view extra = {}) {
        std::vector<ui_diagnostic> problems = {};
        const std::string text = elements_document("[{" + std::string(element) + "}]", extra);
        if (parse_document(text, "", problems).has_value()) {
            return {};
        }
        CHECK_MESSAGE(problems.size() == 1, problems.back().message);
        return problems[0].code + " " + problems[0].pointer;
    }
}

TEST_CASE("exposed elements - a slider value is recognised but cannot yet be exposed") {
    std::string text = elements_document(R"([{"id":3,"name":"Volume","node":2,"members":["value"]}])");
    text.replace(text.find("\"button\""), 8, "\"slider\"");
    std::vector<ui_diagnostic> problems = {};
    const auto parsed = parse_document(text, "", problems);
    CONJURE_REQUIRE_OK(parsed);
    CHECK(std::any_of(parsed.value().later.begin(), parsed.value().later.end(), [](const ui_diagnostic &entry) {
        return entry.pointer == "/contract/elements/0/members/0" && entry.code == "UI_NOT_YET_SUPPORTED";
    }));
}

TEST_CASE("exposed elements - an element names a node and the members it has") {
    const std::string at = "/contract/elements/0";
    CHECK(element_code(R"("id": 3, "name": "Go", "node": 2, "members": ["visible", "enabled", "colour"])").empty());
    CHECK(element_code(R"("id": 3, "name": "Start", "node": 2)").empty());
    CHECK(element_code(R"("id": 3, "name": "Title", "node": 4, "members": ["text"])").empty());
    CHECK(element_code(R"("id": 3, "name": "Icon", "node": 7, "members": ["image"], "notes": "The flag")").empty());

    CHECK(element_code(R"("name": "Go", "node": 2)") == "UI_SCHEMA " + at + "/id");
    CHECK(element_code(R"("id": 2, "name": "Go", "node": 2)") == "UI_DUPLICATE_ID " + at + "/id");
    CHECK(element_code(R"("id": 9, "name": "Go", "node": 2)") == "UI_ID_INVALID " + at + "/id");
    CHECK(element_code(R"("id": 3, "node": 2)") == "UI_SCHEMA " + at + "/name");
    CHECK(element_code(R"("id": 3, "name": "go now", "node": 2)") == "UI_NAME_INVALID " + at + "/name");
    CHECK(element_code(R"("id": 3, "name": "Count", "node": 2)") == "UI_DUPLICATE_NAME " + at + "/name");
    // Another node's name would mislead; its own is the usual one.
    CHECK(element_code(R"("id": 3, "name": "Title", "node": 2)") == "UI_DUPLICATE_NAME " + at + "/name");
    CHECK(element_code(R"("id": 3, "name": "Menu", "node": 2)") == "UI_MEMBER_RESERVED_NAME " + at + "/name");
    CHECK(element_code(R"("id": 3, "name": "Go")") == "UI_SCHEMA " + at + "/node");
    CHECK(element_code(R"("id": 3, "name": "Go", "node": 8)") == "UI_UNKNOWN_NODE " + at + "/node");
    CHECK(element_code(R"("id": 3, "name": "Cell", "node": 6)") == "UI_SCHEMA " + at + "/node");
    CHECK(element_code(R"("id": 3, "name": "Go", "node": 2}, {"id": 4, "name": "Start", "node": 2)") ==
          "UI_SCHEMA /contract/elements/1/node");
    CHECK(element_code(R"("id": 3, "name": "Go", "node": 2, "access": "PUBLIC")") == "UI_SCHEMA " + at + "/access");

    CHECK(element_code(R"("id": 3, "name": "Go", "node": 2, "members": "visible")") == "UI_SCHEMA " + at + "/members");
    CHECK(element_code(R"("id": 3, "name": "Go", "node": 2, "members": ["size"])") ==
          "UI_SCHEMA " + at + "/members/0");
    CHECK(element_code(R"("id": 3, "name": "Go", "node": 2, "members": ["visible", "visible"])") ==
          "UI_SCHEMA " + at + "/members/1");
    CHECK(element_code(R"("id": 3, "name": "Title", "node": 4, "members": ["enabled"])") ==
          "UI_SCHEMA " + at + "/members/0");
    CHECK(element_code(R"("id": 3, "name": "Rows", "node": 3, "members": ["colour"])") ==
          "UI_SCHEMA " + at + "/members/0");
    CHECK(element_code(R"("id": 3, "name": "Go", "node": 2, "members": ["value"])") ==
          "UI_SCHEMA " + at + "/members/0");
    // A member below EXPOSED shares neither an element's id nor its name.
    constexpr std::string_view OWN = R"(, "members": {"properties": [{"id": 3, "name": "Open", "kind": "BOOL"}]})";
    CHECK(element_code(R"("id": 3, "name": "Go", "node": 2)", OWN) == "UI_DUPLICATE_ID " + at + "/id");
    CHECK(element_code(R"("id": 4, "name": "Open", "node": 2)", OWN) == "UI_DUPLICATE_NAME " + at + "/name");

    std::vector<ui_diagnostic> problems = {};
    CHECK_FALSE(parse_document(elements_document("{}"), "", problems).has_value());
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].pointer == "/contract/elements");
}

TEST_CASE("exposed elements - they are cooked in id order, their listed members before the events") {
    const auto read_elements = [](std::string_view elements) {
        std::vector<ui_diagnostic> problems = {};
        core::result<parsed_document> parsed = parse_document(elements_document(elements), "", problems);
        CONJURE_REQUIRE_OK(parsed);
        return std::move(parsed).value();
    };
    const auto set_aside = [](const parsed_document &document, std::string_view pointer) {
        return std::any_of(document.later.begin(), document.later.end(), [pointer](const ui_diagnostic &entry) {
            return entry.pointer == pointer;
        });
    };
    const parsed_document document = read_elements(
      R"([{"id": 5, "name": "Rows", "node": 3, "members": ["visible"]},
{"id": 4, "name": "Go", "node": 2, "members": ["enabled", "visible"]}])"
    );
    const std::vector<program_element> &elements = document.program.contract.elements;
    REQUIRE(elements.size() == 2);
    CHECK(elements[0].name == "Go");
    CHECK(document.program.nodes[elements[0].node].id == 2);
    CHECK(elements[0].members == std::vector{element_member::VISIBLE, element_member::ENABLED});
    CHECK(document.program.nodes[elements[1].node].id == 3);
    CHECK_FALSE(set_aside(document, "/contract/elements"));
    // Two properties, then the three members listed.
    CHECK(document.program.contract.first_event() == 5);
    CHECK(document.program.contract.find("Pressed") == 5);
    CHECK(document.find_member("Pressed") == 5);
    CHECK(document.find_member("Items") == 1);
    CHECK(document.find_member("Go") == PROGRAM_NONE);
    CHECK(read_elements("[]").find_member("Pressed") == 2);

    // What a later version gives a node is set aside and is not in the program.
    const parsed_document later = read_elements(
      R"([{"id": 3, "name": "Go", "node": 2, "members": ["text", "image"]},
{"id": 4, "name": "Search", "node": 5, "members": ["text", "value"]}])"
    );
    CHECK(set_aside(later, "/contract/elements/0/members/0"));
    CHECK(set_aside(later, "/contract/elements/0/members/1"));
    CHECK(set_aside(later, "/contract/elements/1/members/1"));
    CHECK(later.program.contract.elements[0].members.empty());

    const core::result<ui_program> decoded = decode_program(encode_program(document.program));
    CONJURE_REQUIRE_OK(decoded);
    CHECK(decoded.value() == document.program);
    const auto broken = [&document](auto damage) {
        ui_program copy = document.program;
        damage(copy.contract.elements);
        CONJURE_CHECK_ERROR(decode_program(encode_program(copy)), ui_error::DOCUMENT_INVALID);
    };
    using element_list = std::vector<program_element>;
    broken([](element_list &list) { list[0].node = 40; });
    broken([](element_list &list) { list[0].node = list[1].node; });
    broken([](element_list &list) { list[0].id = list[1].id; });
    broken([](element_list &list) { std::swap(list[0].members[0], list[0].members[1]); });
    broken([](element_list &list) { list[0].members[1] = list[0].members[0]; });
    broken([](element_list &list) { list[1].members[0] = element_member::COLOUR; });
}

TEST_CASE("exposed elements - the hash holds each element's id, name, type and members") {
    const auto hash_of = [](std::string_view elements, std::string_view kind = "button") {
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 9,
"nextMemberId": 9, "contract": {"name": "Menu", "properties": [{"id": 6, "name": "Count", "kind": "INT",
"default": 0}], "events": [{"id": 2, "name": "Pressed"}], "elements": [)";
        text += elements;
        text += R"(]}, "root": {"id": 1, "type": "stack", "axis": "ROW", "children": [{"id": 2, "type": ")";
        text += kind;
        text += "\"}]}}";
        std::vector<ui_diagnostic> problems = {};
        const core::result<parsed_document> parsed = parse_document(text, "", problems);
        CONJURE_REQUIRE_OK(parsed);
        return parsed.value().program.contract.hash;
    };
    constexpr std::string_view ROWS = R"(, {"id": 5, "name": "Rows", "node": 1, "members": ["visible"]})";
    const std::string go = R"({"id": 4, "name": "Go", "node": 2, "members": ["visible", "enabled"]})";
    // The bytes are contract.cpp's; the number was computed apart from it.
    CHECK(hash_of(go + std::string(ROWS)) == 0x74B4F943166DCB3ull);
    CHECK(hash_of(R"({"id": 4, "name": "Go", "node": 2, "members": ["enabled", "visible"]})") == hash_of(go));
    CHECK(hash_of(R"({"id": 4, "name": "Go", "node": 2, "members": ["visible"]})") != hash_of(go));
    constexpr std::string_view BARE = R"({"id": 4, "name": "Go", "node": 2})";
    CHECK(hash_of(BARE) != hash_of(BARE, "label"));
    CHECK(hash_of("") != hash_of(go));
}
