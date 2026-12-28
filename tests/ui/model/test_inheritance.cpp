#include "conjure/testing/doctest.h"

#include "../ui_test_support.h"
#include "ui/model/document.h"
#include "ui/model/inheritance.h"
#include "ui/model/program.h"

#include "conjure/ui/handles.h"
#include "conjure/ui/ui_document.h"

#include <algorithm>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Widget inheritance (docs/design/19_ui_system.md 18.9): a chain of WIDGET documents is read as the one document it
// stands for. The cases write the documents of a chain by their paths and read the last one.

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::detail;
using namespace conjure::ui::testing;

namespace {

    constexpr std::string_view CHAIN_BASE = "assets://ui/row.ui.json";
    constexpr std::string_view CHAIN_DERIVED = "assets://ui/slider_row.ui.json";

    // An options row: a title, a hint and the panel its control goes into.
    constexpr std::string_view CHAIN_ROW = R"({"format": "conjure.ui", "version": 1, "kind": "WIDGET",
"nextNodeId": 6, "nextMemberId": 6,
"contract": {"name": "OptionRow",
  "properties": [{"id": 1, "name": "Label", "kind": "STRING", "default": "Row"},
                 {"id": 3, "name": "Shown", "kind": "BOOL", "default": true}],
  "events": [{"id": 2, "name": "Activated"}]},
"root": {"id": 1, "type": "panel", "name": "Row", "children": [
  {"id": 2, "type": "label", "name": "Title", "text": "Title", "size": 20},
  {"id": 3, "type": "label", "name": "Hint", "text": "Hint", "layout": {"x": {"anchor": 0, "position": 4}}},
  {"id": 4, "type": "panel", "name": "Control", "children": [{"id": 5, "type": "button", "name": "Go"}]}]},
"bindings": [{"node": 2, "prop": "text", "source": "Label"}, {"node": 4, "prop": "visible", "source": "Shown"}],
"routes": [{"node": 5, "on": "clicked", "do": [{"do": "emit", "event": "Activated"}]}]})";

    // A document that extends 'base', with 'extra' after its contract.
    [[nodiscard]] std::string chain_document(
      std::string_view base,
      std::string_view extra = {},
      std::string_view name = "SliderRow"
    ) {
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "WIDGET", "extends": ")";
        text += base;
        text += R"(",
"nextNodeId": 9, "nextMemberId": 9,
"contract": {"name": ")";
        text += name;
        text += R"(", "properties": [{"id": 1, "name": "Value", "kind": "FLOAT", "default": 0.5}],
"events": [{"id": 2, "name": "Changed"}]})";
        text += extra;
        text += "}";
        return text;
    }

    using chain_files = std::map<std::string, std::string, std::less<>>;

    // What reading the document at 'path' gives.
    struct chain_outcome {
        std::vector<ui_diagnostic> problems = {};
        std::optional<parsed_document> parsed = std::nullopt;

        // The one problem as "<code> <pointer>", or "" for none.
        [[nodiscard]] std::string problem() const {
            REQUIRE_MESSAGE(problems.size() <= 1, problems[0].message << " / " << problems[1].message);
            return problems.empty() ? std::string() : problems[0].code + " " + problems[0].pointer;
        }

        [[nodiscard]] const ui_program &program() const {
            REQUIRE_MESSAGE(parsed.has_value(), (problems.empty() ? "" : problems[0].message));
            return parsed->program;
        }

        [[nodiscard]] const program_node &node(std::string_view name) const {
            const std::vector<program_node> &nodes = program().nodes;
            const auto found = std::find_if(nodes.begin(), nodes.end(), [name](const program_node &each) {
                return each.name == name;
            });
            REQUIRE_MESSAGE(found != nodes.end(), "no node " << name);
            return *found;
        }
    };

    [[nodiscard]] document_source chain_source(const chain_files &files) {
        return [&files](std::string_view path) -> core::result<std::string> {
            const auto found = files.find(path);
            if (found == files.end()) {
                return core::make_error(core::error_code::NOT_FOUND, "no such file");
            }
            return found->second;
        };
    }

    [[nodiscard]] chain_outcome read_chain(const chain_files &files, std::string_view path = CHAIN_DERIVED) {
        chain_outcome out = {};
        core::result<parsed_document> parsed =
          parse_document(files.find(path)->second, path, out.problems, chain_source(files));
        CHECK(parsed.has_value() == out.problems.empty());
        if (parsed.has_value()) {
            out.parsed = std::move(parsed).value();
        }
        return out;
    }

    // The row, extended by a document with 'extra'.
    [[nodiscard]] chain_outcome derive(std::string_view extra, std::string_view base = CHAIN_ROW) {
        return read_chain({
          {std::string(CHAIN_BASE), std::string(base)},
          {std::string(CHAIN_DERIVED), chain_document(CHAIN_BASE, extra)},
        });
    }

    [[nodiscard]] std::string chain_replace(std::string text, std::string_view old, std::string_view now) {
        const usize at = text.find(old);
        REQUIRE_MESSAGE(at != std::string::npos, "no " << old);
        return text.replace(at, old.size(), now);
    }

    // The row with one part of its text replaced.
    [[nodiscard]] std::string chain_row_with(std::string_view old, std::string_view now) {
        return chain_replace(std::string(CHAIN_ROW), old, now);
    }

    // The row with a list after its control: node 6 a scroll view, node 7 the stack whose repeat has the template 'row'
    // and 'options' after it. The template's own ids start at 8. 'more' stands at the root.
    [[nodiscard]] std::string chain_list(
      std::string_view row,
      std::string_view more = {},
      std::string_view options = {}
    ) {
        std::string text = chain_row_with(R"("nextNodeId": 6)", R"("nextNodeId": 20)");
        text = chain_replace(std::move(text), R"("default": true}],)", R"("default": true},
{"id": 4, "name": "Items", "kind": "LIST", "row": "Item", "default": []}],
"records": [{"name": "Item", "key": "Id", "fields": [{"id": 1, "name": "Id", "kind": "INT"},
{"id": 2, "name": "Text", "kind": "STRING"}]}],)");
        std::string list = R"("name": "Go"}]},
{"id": 6, "type": "scroll_view", "axis": "COLUMN", "children": [{"id": 7, "type": "stack", "axis": "COLUMN",
"name": "List", "repeat": {"source": "Items", "key": "Id", "template": )";
        list += row;
        list += options;
        list += "}}]}]}";
        text = chain_replace(std::move(text), R"("name": "Go"}]}]})", list);
        return chain_replace(std::move(text), R"("bindings": [)", std::string(more) + R"("bindings": [)");
    }

    // An override that gives the list the template 'row'.
    [[nodiscard]] std::string chain_new_row(std::string_view row = R"({"id": 1, "type": "label", "text": "New"})") {
        return R"({"node": "^7", "prop": "repeat", "value": {"template": )" + std::string(row) + "}}";
    }

    [[nodiscard]] std::vector<std::string> chain_children(const ui_program &program, std::string_view parent) {
        std::vector<std::string> names = {};
        for (const program_node &node : program.nodes) {
            if (node.parent != PROGRAM_NONE && program.nodes[node.parent].name == parent) {
                names.push_back(node.name);
            }
        }
        return names;
    }
}

TEST_CASE("inheritance - a derived widget is its base with what it changes") {
    const chain_outcome read = derive(R"(,
"overrides": [{"node": "^2", "prop": "size", "value": 30}, {"node": "^3", "prop": "layout.x.position", "value": 9},
  {"node": "^4", "prop": "layout.y.anchor", "value": 0},
  {"node": "^4", "prop": "layout.y.position", "value": 7}],
"add": [{"parent": "^4", "node": {"id": 1, "type": "button", "name": "Slider"}}],
"routes": [{"node": 1, "on": "clicked", "do": [{"do": "emit", "event": "Changed"}]}],
"bindings": [{"node": 1, "prop": "visible", "source": "Shown"}])");
    const ui_program &program = read.program();
    CHECK(program.widget);
    CHECK(chain_children(program, "Row") == std::vector<std::string>{"Title", "Hint", "Control"});
    CHECK(chain_children(program, "Control") == std::vector<std::string>{"Go", "Slider"});
    CHECK(read.node("Title").size == 30.0f);
    CHECK(read.node("Hint").x.position == 9.0f);
    CHECK(read.node("Hint").x.placement == axis_placement::mode::POINT);     // the inherited anchor stays
    CHECK(read.node("Control").y.position == 7.0f);                          // an object nobody wrote before

    // A base's ids are what they were; the document's own stand one level above.
    CHECK(read.node("Go").id == 5);
    CHECK(read.node("Slider").id == DOCUMENT_ID_LIMIT + 1);
    const program_contract &contract = program.contract;
    CHECK(contract.name == "SliderRow");
    REQUIRE(contract.properties.size() == 3);
    CHECK(contract.properties[0].name == "Label");
    CHECK(contract.properties[1].name == "Shown");
    CHECK(contract.properties[2].name == "Value");
    CHECK(contract.find("Activated") == 3);
    CHECK(contract.find("Changed") == 4);
    CHECK(program.routes.size() == 2);
    CHECK(program.bindings.size() == 3);

    const ui_program base = read_chain({{std::string(CHAIN_BASE), std::string(CHAIN_ROW)}}, CHAIN_BASE).program();
    CHECK(base.widget);
    CHECK(base.ancestors.empty());
    CHECK(program.ancestors ==
          std::vector{program_ancestor{.name = "OptionRow", .hash = base.contract.hash,
                                       .publicHash = base.publicHash, .properties = 2, .events = 1}});
    CHECK(base.publicHash != 0);
    CHECK(program.publicHash != base.publicHash);
    CHECK(contract.hash != base.contract.hash);

    const core::result<ui_program> decoded = decode_program(encode_program(program));
    CONJURE_REQUIRE_OK(decoded);
    CHECK(decoded.value() == program);
    ui_program broken = program;
    broken.ancestors[0].properties = 4;
    CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    broken.ancestors.assign(PROGRAM_MAX_ANCESTORS + 1, program.ancestors[0]);
    CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
}

TEST_CASE("inheritance - three levels put together, each naming the ones above it") {
    chain_files files = {
      {std::string(CHAIN_BASE), std::string(CHAIN_ROW)},
      {std::string(CHAIN_DERIVED),
       chain_document(CHAIN_BASE, R"(,
"add": [{"parent": "^4", "node": {"id": 1, "type": "panel", "name": "Track"}}],
"overrides": [{"node": "^2", "prop": "size", "value": 30}])")},
      {"assets://ui/volume_row.ui.json",
       R"({"format": "conjure.ui", "version": 1, "kind": "WIDGET", "extends": "assets://ui/slider_row.ui.json",
"nextNodeId": 3, "nextMemberId": 3, "contract": {"name": "VolumeRow", "events": [{"id": 1, "name": "Muted"}]},
"add": [{"parent": "^1", "node": {"id": 1, "type": "panel", "name": "Knob"}},
  {"parent": "^^1", "after": "^^2", "node": {"id": 2, "type": "label", "name": "Unit", "text": "%"}}],
"overrides": [{"node": "^^2", "prop": "size", "value": 40}],
"memberOverrides": [{"member": "^^1", "default": "Volume"}, {"member": "^1", "default": 0.25}]})"},
    };
    const chain_outcome read = read_chain(files, "assets://ui/volume_row.ui.json");
    const ui_program &program = read.program();
    CHECK(chain_children(program, "Row") == std::vector<std::string>{"Title", "Unit", "Hint", "Control"});
    CHECK(chain_children(program, "Track") == std::vector<std::string>{"Knob"});
    CHECK(read.node("Title").size == 40.0f);
    CHECK(read.node("Track").id == DOCUMENT_ID_LIMIT + 1);
    CHECK(read.node("Knob").id == 2 * DOCUMENT_ID_LIMIT + 1);
    REQUIRE(program.ancestors.size() == 2);
    CHECK(program.ancestors[0].name == "SliderRow");
    CHECK(program.ancestors[0].hash == read_chain(files).program().contract.hash);
    CHECK(program.ancestors[1].name == "OptionRow");
    CHECK(program.contract.find("Muted") == 5);

    // Defaults leave the hash, a member of a base does not.
    const u64 hash = program.contract.hash;
    std::string &row = files.find(CHAIN_BASE)->second;
    row = chain_row_with(R"("default": "Row")", R"("default": "Line")");
    CHECK(read_chain(files, "assets://ui/volume_row.ui.json").program().contract.hash == hash);
    row = chain_row_with(R"("name": "Activated"})", R"("name": "Activated"}, {"id": 5, "name": "Closed"})");
    CHECK(read_chain(files, "assets://ui/volume_row.ui.json").program().contract.hash != hash);
}

TEST_CASE("inheritance - only widgets extend, four at most, in no circle and not across projects") {
    const std::string derived(CHAIN_DERIVED);
    const auto extends = [&derived](std::string_view base, chain_files others) {
        others.emplace(derived, chain_document(base));
        const chain_outcome read = read_chain(others);
        REQUIRE(read.problems.size() == 1);
        CHECK(read.problems[0].file == CHAIN_DERIVED);
        CHECK(read.problems[0].line == 1);
        return read.problem();
    };
    const std::string row(CHAIN_ROW);
    CHECK(extends("row.ui.json", {}) == "UI_ASSET_PATH_INVALID /extends");
    CHECK(extends("assets://ui/row.json", {{"assets://ui/row.json", row}}) == "UI_ASSET_PATH_INVALID /extends");
    CHECK(extends("assets://ui/gone.ui.json", {}) == "UI_EXTENDS_BASE_FAILED /extends");
    CHECK(extends(CHAIN_BASE, {{std::string(CHAIN_BASE), "[]"}}) == "UI_EXTENDS_BASE_FAILED /extends");
    CHECK(extends(CHAIN_BASE, {{std::string(CHAIN_BASE), chain_row_with("WIDGET", "SCREEN")}}) ==
          "UI_EXTENDS_KIND /extends");
    CHECK(extends(CHAIN_DERIVED, {}) == "UI_EXTENDS_CYCLE /extends");
    CHECK(extends(CHAIN_BASE, {{std::string(CHAIN_BASE), chain_document(CHAIN_DERIVED)}}) ==
          "UI_EXTENDS_CYCLE /extends");
    // The base would hold the document that is built on it.
    const std::string nesting =
      chain_row_with(R"("type": "button", "name": "Go")", R"("use": "assets://ui/slider_row.ui.json")");
    CHECK(extends(CHAIN_BASE, {{std::string(CHAIN_BASE), nesting}}) == "UI_EXTENDS_CYCLE /extends");
    // A row template nests too, as a path or with a "use" in it, and also one that a level between gives.
    constexpr std::string_view SELF = R"("assets://ui/slider_row.ui.json")";
    const std::string inner =
      R"({"id": 8, "type": "panel", "children": [{"id": 9, "use": )" + std::string(SELF) + "}]}";
    for (const std::string &nested : {std::string(SELF), inner}) {
        CAPTURE(nested);
        CHECK(extends(CHAIN_BASE, {{std::string(CHAIN_BASE), chain_list(nested)}}) == "UI_EXTENDS_CYCLE /extends");
        const std::string between =
          chain_document(CHAIN_BASE, R"(, "overrides": [)" + chain_new_row(nested) + "]", "Between");
        CHECK(extends("assets://ui/between.ui.json", {
          {std::string(CHAIN_BASE), chain_list(R"({"id": 8, "type": "label"})")},
          {"assets://ui/between.ui.json", between},
        }) == "UI_EXTENDS_CYCLE /extends");
    }
    CHECK(extends("game://row.ui.json", {{"game://row.ui.json", row}}) == "UI_EXTENDS_MOUNT /extends");
    const std::string library = "engine://ui/library/row.ui.json";
    CHECK(extends(library, {{library, chain_document(CHAIN_BASE, {}, "Library")}, {std::string(CHAIN_BASE), row}}) ==
          "UI_EXTENDS_MOUNT /extends");
    CHECK(read_chain({{derived, chain_document(library)}, {library, row}}).problem().empty());

    std::string screen = chain_document(CHAIN_BASE);
    screen.replace(screen.find("WIDGET"), 6, "SCREEN");
    CHECK(read_chain({{derived, screen}, {std::string(CHAIN_BASE), row}}).problem() == "UI_EXTENDS_KIND /extends");

    const auto deep_path = [](u32 level) { return "assets://" + std::to_string(level) + ".ui.json"; };
    chain_files deep = {{deep_path(0), row}};
    for (u32 level = 1; level <= 4; ++level) {
        const std::string below = deep_path(level - 1);
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "WIDGET", "extends": ")" + below;
        text += R"(", "nextNodeId": 1, "nextMemberId": 1, "contract": {"name": "Level)";
        text += std::to_string(level) + "\"}}";
        deep.emplace(deep_path(level), std::move(text));
    }
    CHECK(read_chain(deep, deep_path(3)).program().ancestors.size() == 3);
    CHECK(read_chain(deep, deep_path(4)).problem() == "UI_EXTENDS_DEPTH /extends");
}

TEST_CASE("inheritance - a malformed kind or extends is refused where it is written") {
    const auto kind = [](std::string_view written) {
        return read_chain({{std::string(CHAIN_BASE), chain_row_with(R"("WIDGET")", written)}}, CHAIN_BASE).problem();
    };
    CHECK(kind(R"("WIDGET")").empty());
    CHECK(kind(R"("widget")") == "UI_SCHEMA /kind");
    CHECK(kind(R"("WIDGETS")") == "UI_SCHEMA /kind");
    CHECK(kind("3") == "UI_SCHEMA /kind");

    const auto extends = [](std::string_view written) {
        std::string text = chain_document("BASE");
        text.replace(text.find(R"("BASE")"), 6, written);
        return read_chain({
          {std::string(CHAIN_BASE), std::string(CHAIN_ROW)},
          {std::string(CHAIN_DERIVED), std::move(text)},
        }).problem();
    };
    CHECK(extends(R"("assets://ui/row.ui.json")").empty());
    for (const std::string_view written :
         {"3", "null", R"("")", R"(["assets://ui/row.ui.json"])", R"("../row.ui.json")"}) {
        CAPTURE(written);
        CHECK(extends(written) == "UI_ASSET_PATH_INVALID /extends");
    }

    // A SCREEN that extends, and a WIDGET that extends and has a root of its own.
    const std::string whole =
      chain_row_with(R"("nextNodeId")", R"("extends": "assets://ui/base.ui.json", "nextNodeId")");
    const std::string base(CHAIN_ROW);
    std::string screen = whole;
    screen.replace(screen.find("WIDGET"), 6, "SCREEN");
    CHECK(read_chain({{"assets://ui/base.ui.json", base}, {std::string(CHAIN_DERIVED), screen}}).problem() ==
          "UI_EXTENDS_KIND /extends");
    std::string widget = whole;
    widget.replace(widget.find("OptionRow"), 9, "SliderRow");
    CHECK(read_chain({{"assets://ui/base.ui.json", base}, {std::string(CHAIN_DERIVED), widget}}).problem() ==
          "UI_SCHEMA /root");
}

TEST_CASE("inheritance - a base's own problem is told once, as the base's") {
    const chain_outcome read = derive({}, chain_row_with(R"("size": 20)", R"("sise": 20)"));
    CHECK(read.problem() == "UI_EXTENDS_BASE_FAILED /extends");
    const std::string &message = read.problems[0].message;
    CHECK(message.find("'assets://ui/row.ui.json' has a problem of its own") != std::string::npos);
    CHECK(message.find("assets://ui/row.ui.json:8: UI_SCHEMA at '/root/children/0/sise'") != std::string::npos);

    // Without a way to read other documents there is no base.
    std::vector<ui_diagnostic> problems = {};
    CHECK_FALSE(parse_document(chain_document(CHAIN_BASE), CHAIN_DERIVED, problems).has_value());
    REQUIRE(problems.size() == 1);
    CHECK(problems[0].code == "UI_EXTENDS_BASE_FAILED");
}

TEST_CASE("inheritance - what an override, an addition or a member's override names must be there") {
    const auto overridden = [](std::string_view entry) {
        return derive(R"(, "overrides": [)" + std::string(entry) + "]").problem();
    };
    CHECK(overridden(R"({"node": "^9", "prop": "size", "value": 1})") == "UI_EXTENDS_TARGET_MISSING /overrides/0/node");
    CHECK(overridden(R"({"node": 2, "prop": "size", "value": 1})") == "UI_EXTENDS_TARGET_MISSING /overrides/0/node");
    CHECK(overridden(R"({"node": "^^2", "prop": "size", "value": 1})") == "UI_SCHEMA /overrides/0/node");
    CHECK(overridden(R"({"node": "^2", "value": 1})") == "UI_SCHEMA /overrides/0");
    CHECK(overridden(R"({"node": "^2", "prop": "size", "to": 1, "value": 1})") == "UI_SCHEMA /overrides/0/to");
    CHECK(overridden("4") == "UI_SCHEMA /overrides/0");
    CHECK(derive(R"(, "overrides": {})").problem() == "UI_SCHEMA /overrides");
    for (const std::string_view fixed : {"id", "type", "name", "children", "use"}) {
        CAPTURE(fixed);
        CHECK(overridden(R"({"node": "^2", "prop": ")" + std::string(fixed) + R"(", "value": 1})") ==
              "UI_EXTENDS_NOT_OVERRIDABLE /overrides/0/prop");
    }
    CHECK(overridden(R"({"node": "^2", "prop": "size.value", "value": 1})") == "UI_SCHEMA /overrides/0/prop");

    const auto added = [](std::string_view entry) {
        return derive(R"(, "add": [)" + std::string(entry) + "]").problem();
    };
    CHECK(added(R"({"parent": "^9", "node": {"id": 1, "type": "panel"}})") ==
          "UI_EXTENDS_TARGET_MISSING /add/0/parent");
    CHECK(added(R"({"parent": "^4"})") == "UI_SCHEMA /add/0/node");
    CHECK(added(R"({"node": {"id": 1, "type": "panel"}})") == "UI_SCHEMA /add/0/parent");
    CHECK(derive(R"(, "root": {"id": 1, "type": "panel"})").problem() == "UI_SCHEMA /root");

    const auto member = [](std::string_view entry, std::string_view base = CHAIN_ROW) {
        return derive(R"(, "memberOverrides": [)" + std::string(entry) + "]", base).problem();
    };
    CHECK(member(R"({"member": "^9", "default": 1})") == "UI_EXTENDS_TARGET_MISSING /memberOverrides/0/member");
    CHECK(member(R"({"member": 1, "default": 1})") == "UI_EXTENDS_TARGET_MISSING /memberOverrides/0/member");
    CHECK(member(R"({"member": "^1"})") == "UI_SCHEMA /memberOverrides/0");
    CHECK(member(R"({"member": "^1", "default": "", "body": []})") == "UI_SCHEMA /memberOverrides/0");
    CHECK(member(R"({"member": "^2", "default": 1})") == "UI_EXTENDS_NOT_OVERRIDABLE /memberOverrides/0/member");
    CHECK(member(R"({"member": "^1", "name": "Text"})") == "UI_EXTENDS_NOT_OVERRIDABLE /memberOverrides/0/name");
    CHECK(member(R"({"member": "^1", "default": "Volume"})").empty());

    const auto with_function = [](std::string_view flag) {
        return chain_row_with(
          R"("routes")",
          R"("members": {"functions": [{"id": 4, "name": "Reset", "access": "PROTECTED")" + std::string(flag) +
            R"(, "body": [{"do": "emit", "event": "Activated"}]}]}, "routes")"
        );
    };
    constexpr std::string_view BODY = R"({"member": "^4", "body": [{"do": "emit", "event": "Changed"}]})";
    CHECK(member(BODY, with_function({})) == "UI_EXTENDS_NOT_OVERRIDABLE /memberOverrides/0/member");
    CHECK(member(BODY, with_function(R"(, "overridable": true)")).empty());
}

TEST_CASE("inheritance - names are used once in a chain, contract names too") {
    chain_files files = {
      {std::string(CHAIN_BASE), std::string(CHAIN_ROW)},
      {std::string(CHAIN_DERIVED), chain_document(CHAIN_BASE, {}, "OptionRow")},
    };
    CHECK(read_chain(files).problem() == "UI_EXTENDS_CONTRACT_NAME /contract/name");
    CHECK(derive(R"(, "add": [{"parent": "^4", "node": {"id": 1, "type": "panel", "name": "Title"}}])").problem() ==
          "UI_DUPLICATE_NAME /add/0/node/name");
    const std::string taken = chain_row_with(R"("name": "Activated"}])", R"("name": "Activated"},
{"id": 4, "name": "Value"}])");
    // Read before the base's event, and still the one that is wrong, as are the others below.
    const auto wrong = [](const chain_outcome &read) {
        REQUIRE(read.problems.size() == 1);
        CHECK(read.problems[0].file == CHAIN_DERIVED);
        return read.problem();
    };
    CHECK(wrong(derive({}, taken)) == "UI_DUPLICATE_NAME /contract/properties/0/name");
    CHECK(wrong(derive(R"(, "add": [{"parent": "^1", "after": "^2",
"node": {"id": 1, "type": "panel", "name": "Control"}}])")) == "UI_DUPLICATE_NAME /add/0/node/name");
    // A binding and a route of the base use these, and what the clash does to them is not told beside it.
    files.insert_or_assign(std::string(CHAIN_DERIVED), chain_document(CHAIN_BASE, {}, "Shown"));
    CHECK(wrong(read_chain(files)) == "UI_MEMBER_RESERVED_NAME /contract/name");
    files.insert_or_assign(
      std::string(CHAIN_DERIVED),
      chain_replace(chain_document(CHAIN_BASE), R"("name": "Value")", R"("name": "Activated")")
    );
    CHECK(wrong(read_chain(files)) == "UI_DUPLICATE_NAME /contract/properties/0/name");
    // Within one document the second use is the wrong one, as ever.
    CHECK(wrong(derive(R"(, "add": [{"parent": "^4", "node": {"id": 1, "type": "panel", "name": "Changed"}}])")) ==
          "UI_DUPLICATE_NAME /add/0/node/name");
}

TEST_CASE("inheritance - a binding on the same property replaces the inherited one, and null removes it") {
    const auto sources = [](const chain_outcome &read, std::string_view node) {
        const ui_program &program = read.program();
        return std::count_if(program.bindings.begin(), program.bindings.end(), [&](const program_binding &binding) {
            return program.nodes[binding.node].name == node;
        });
    };
    const chain_outcome kept = derive({});
    CHECK(sources(kept, "Title") == 1);
    CHECK(sources(kept, "Control") == 1);

    const chain_outcome removed = derive(R"(, "bindings": [{"node": "^4", "prop": "visible", "source": null}])");
    CHECK(sources(removed, "Title") == 1);
    CHECK(sources(removed, "Control") == 0);

    const chain_outcome replaced = derive(R"(, "bindings": [{"node": "^2", "prop": "text", "source": "Value",
"convert": [{"fmt": "{0}"}]}])");
    CHECK(sources(replaced, "Title") == 1);
    CHECK(replaced.program().bindings_of(0).empty());       // Label is read no more
    CHECK(replaced.program().bindings_of(2).size() == 1);

    CHECK(derive(R"(, "bindings": [{"node": "^3", "prop": "text", "source": null}])").problem() ==
          "UI_EXTENDS_TARGET_MISSING /bindings/0");
}

TEST_CASE("inheritance - a value a binding hides and a sibling that is gone are warnings") {
    const auto warning = [](const chain_outcome &read) {
        REQUIRE(read.parsed.has_value());
        REQUIRE(read.parsed->warnings.size() == 1);
        return read.parsed->warnings[0];
    };
    const ui_diagnostic shadowed = warning(derive(R"(,
"overrides": [{"node": "^2", "prop": "text", "value": "Mine"}])"));
    CHECK(shadowed.code == "UI_EXTENDS_OVERRIDE_SHADOWED");
    CHECK(shadowed.file == CHAIN_DERIVED);
    CHECK(shadowed.pointer == "/overrides/0/prop");
    CHECK(shadowed.line == 5);

    const chain_outcome read = derive(R"(,
"add": [{"parent": "^1", "after": "^5", "node": {"id": 1, "type": "panel", "name": "Extra"}}])");
    const ui_diagnostic anchor = warning(read);
    CHECK(anchor.code == "UI_EXTENDS_ANCHOR_MISSING");
    CHECK(anchor.pointer == "/add/0/after");
    CHECK(chain_children(read.program(), "Row") == std::vector<std::string>{"Title", "Hint", "Control", "Extra"});
}

TEST_CASE("inheritance - a problem names the file, the pointer and the line it is written at") {
    const auto only = [](const chain_outcome &read) {
        REQUIRE(read.problems.size() == 1);
        return read.problems[0];
    };
    // The value of an override is read as the node's.
    const ui_diagnostic value = only(derive(R"(,
"overrides": [
  {"node": "^2", "prop": "size", "value": "big"}])"));
    CHECK(value.file == CHAIN_DERIVED);
    CHECK(value.pointer == "/overrides/0/value");
    CHECK(value.line == 6);

    const ui_diagnostic child = only(derive(R"(,
"add": [{"parent": "^4", "node": {"id": 1, "type": "panel", "children": [
  {"id": 2, "type": "panel", "colour": 4}]}}])"));
    CHECK(child.pointer == "/add/0/node/children/0/colour");
    CHECK(child.line == 6);

    const chain_outcome gone = derive(R"(,
"add": [{"parent": "^4", "node": {"id": 9, "type": "panel"}}])");
    CHECK(gone.problem() == "UI_ID_INVALID /add/0/node/id");
    CHECK(gone.problems[0].line == 5);

    // What is told at the line of the list or the object that holds the entry stands at the entry.
    const auto placed = [&only](const chain_outcome &read) {
        const ui_diagnostic problem = only(read);
        return problem.file + ":" + std::to_string(problem.line) + " " + problem.pointer;
    };
    const std::string at(CHAIN_DERIVED);
    CHECK(placed(derive(R"(,
"add": [
  {"parent": "^4", "node": {"id": 1}}])")) == at + ":6 /add/0/node/type");
    CHECK(placed(derive(R"(,
"add": [
  {"parent": "^3", "node": {"id": 1, "type": "panel"}}])")) == at + ":6 /add/0");
    const std::string sized = chain_list(R"({"id": 8, "type": "label"})", {}, R"(, "virtual": {"extent": 20})");
    CHECK(derive({}, sized).problem().empty());
    CHECK(placed(derive(R"(,
"overrides": [{"node": "^7", "prop": "repeat", "value": {"template": {"id": 1, "type": "label"},
  "virtual": {"extent": 0}}}])", sized)) == at + ":6 /overrides/0/value/virtual/extent");
    CHECK(placed(read_chain({
      {std::string(CHAIN_BASE), std::string(CHAIN_ROW)},
      {at, chain_document(CHAIN_BASE, {}, "OptionRow")},
    })) == at + ":3 /contract/name");
}

TEST_CASE("inheritance - what a derived document breaks in its base is told in the derived document") {
    std::string base = chain_replace(std::string(CHAIN_ROW), R"("nextNodeId": 6)", R"("nextNodeId": 9)");
    base = chain_replace(std::move(base), R"("name": "Go"}]}]})", R"("name": "Go"}]},
{"id": 6, "type": "split", "axis": "ROW", "children": [{"id": 7, "type": "panel"}, {"id": 8, "type": "panel"}]}]})");
    CHECK(derive({}, base).problem().empty());
    const chain_outcome read = derive(R"(, "add": [{"parent": "^6", "node": {"id": 1, "type": "panel"}}])", base);
    CHECK(read.problem() == "UI_SPLIT_CHILDREN /extends");
    CHECK(read.problems[0].file == CHAIN_DERIVED);
    CHECK(read.problems[0].line == 1);
    CHECK(read.problems[0].message.find("assets://ui/row.ui.json:11 is wrong at '/root/children/3/children'") !=
          std::string::npos);
}

TEST_CASE("inheritance - a derived document says its own header, ids and contract") {
    const auto without = [](std::string_view part) {
        return read_chain({
          {std::string(CHAIN_BASE), std::string(CHAIN_ROW)},
          {std::string(CHAIN_DERIVED), chain_replace(chain_document(CHAIN_BASE), part, "")},
        }).problem();
    };
    CHECK(without(R"("format": "conjure.ui", )") == "UI_SCHEMA /format");
    CHECK(without(R"("version": 1, )") == "UI_SCHEMA /version");
    CHECK(without(R"("nextNodeId": 9, )") == "UI_SCHEMA /nextNodeId");
    CHECK(without(R"("nextMemberId": 9,)") == "UI_SCHEMA /nextMemberId");
    CHECK(without(R"("name": "SliderRow", )") == "UI_SCHEMA /contract/name");
    const auto alone = [](std::string_view version) {
        const std::string text = R"({"format": "conjure.ui", "version": )" + std::string(version) +
          R"(, "kind": "WIDGET", "extends": "assets://ui/row.ui.json", "nextNodeId": 1, "nextMemberId": 1})";
        return read_chain({
          {std::string(CHAIN_BASE), std::string(CHAIN_ROW)},
          {std::string(CHAIN_DERIVED), text},
        }).problem();
    };
    CHECK(alone("1") == "UI_SCHEMA /contract");
    CHECK(alone("2") == "UI_UNSUPPORTED_VERSION /version");     // before anything else is judged
}

TEST_CASE("inheritance - a member written twice is told, wherever the documents are put together") {
    const std::string phone = chain_row_with(R"("bindings")", R"("profiles": [{"profile": "Phone"}], "bindings")");
    CHECK(derive(R"(, "overrides": [], "overrides": [])").problem() == "UI_SCHEMA /overrides");
    CHECK(derive(R"(, "spawns": [], "spawns": [])").problem() == "UI_SCHEMA /spawns");
    CHECK(derive(R"(, "members": {"events": [], "events": []})").problem() == "UI_SCHEMA /members/events");
    CHECK(derive(R"(, "profiles": [{"profile": "Phone", "set": [], "set": []}])", phone).problem() ==
          "UI_SCHEMA /profiles/0/set");
    CHECK(derive(R"(, "overrides": [{"node": "^7", "prop": "repeat", "value": {"template": {"id": 1, "type": "label"},
"template": {"id": 2, "type": "label"}}}])", chain_list(R"({"id": 8, "type": "label"})")).problem() ==
          "UI_SCHEMA /overrides/0/value/template");
    const std::string twice =
      chain_replace(chain_document(CHAIN_BASE), R"("events": [{"id": 2)", R"("properties": [], "events": [{"id": 2)");
    CHECK(read_chain({
      {std::string(CHAIN_BASE), std::string(CHAIN_ROW)},
      {std::string(CHAIN_DERIVED), twice},
    }).problem() == "UI_SCHEMA /contract/properties");
}

TEST_CASE("inheritance - an aspect frame takes the place of the inherited one, whichever form each has") {
    const std::string phone = chain_row_with(
      R"("bindings")",
      R"("aspect": {"ratio": 1.5}, "profiles": [{"profile": "Phone", "aspect": {"ratio": 1.5}}], "bindings")"
    );
    const chain_outcome read = derive(R"(, "maxAspect": 2, "profiles": [{"profile": "Phone", "maxAspect": 2}])", phone);
    CHECK(read.problem().empty());
    CHECK(read.program().aspectMin == 0.0f);
    CHECK(read.program().aspectMax == 2.0f);
    CHECK(derive({}, phone).program().aspectMin == 1.5f);
    CHECK(derive(R"(, "maxAspect": 2, "aspect": {"ratio": 1})", phone).problem().starts_with("UI_ASPECT_INVALID /"));
    CHECK(derive(R"(, "profiles": [{"profile": "Phone", "maxAspect": 2, "aspect": {"ratio": 1}}])", phone)
            .problem().starts_with("UI_ASPECT_INVALID /profiles/0"));
}

TEST_CASE("inheritance - a SCRIPT body needs a script in the document that writes it") {
    const std::string scripted = chain_row_with(R"("routes")", R"("script": {"class": "RowScript"},
"members": {"functions": [{"id": 4, "name": "Reset", "access": "PROTECTED", "overridable": true, "body": "SCRIPT"}]},
"routes")");
    constexpr std::string_view OVERRIDE = R"(, "memberOverrides": [{"member": "^4", "body": "SCRIPT"}])";
    constexpr std::string_view OWN =
      R"(, "members": {"functions": [{"id": 3, "name": "Clear", "access": "PUBLIC", "body": "SCRIPT"}]})";
    constexpr std::string_view CLASS = R"(, "script": {"class": "SliderRowScript"})";
    CHECK(derive({}, scripted).problem().empty());
    CHECK(derive(OVERRIDE, scripted).problem() == "UI_SCHEMA /memberOverrides/0/body");
    CHECK(derive(OWN, scripted).problem() == "UI_SCHEMA /members/functions/0/body");
    CHECK(derive(std::string(OVERRIDE) + std::string(CLASS), scripted).problem().empty());
    CHECK(derive(std::string(OWN) + std::string(CLASS), scripted).problem().empty());
}

TEST_CASE("inheritance - an inherited repeat takes another template, with its bind and extent") {
    const std::string list = chain_list(R"({"id": 8, "type": "label", "name": "Old", "text": "Old"})");
    CHECK(derive({}, list).problem().empty());

    const auto repeated = [&list](std::string_view prop, std::string_view value) {
        std::string text = R"(, "overrides": [{"node": "^7", "prop": ")" + std::string(prop);
        text += R"(", "value": )" + std::string(value) + "}]";
        return derive(text, list);
    };
    const chain_outcome read = repeated("repeat", R"({"template": {"id": 1, "type": "label", "name": "New"}})");
    CHECK(read.problem().empty());
    CHECK(chain_children(read.program(), "List") == std::vector<std::string>{"New"});
    // What stands in the new template is checked where it is written.
    CHECK(repeated("repeat", R"({"template": {"id": 1, "type": "label", "sise": 4}})").problem() ==
          "UI_SCHEMA /overrides/0/value/template/sise");
    const std::string refused = "UI_REPEAT_OVERRIDE /overrides/0/value";
    CHECK(repeated("repeat", R"({"template": {"id": 1, "type": "panel"}, "source": "Items"})").problem() == refused);
    CHECK(repeated("repeat", R"({"template": {"id": 1, "type": "panel"}, "notes": "Ours"})").problem() == refused);
    CHECK(repeated("repeat", R"({"bind": {}})").problem() == refused);
    CHECK(repeated("repeat.key", R"("Text")").problem() == refused);
    const chain_outcome none = derive(R"(,
"overrides": [{"node": "^2", "prop": "repeat", "value": {"template": {"id": 1, "type": "panel"}}}])");
    CHECK(none.problem() == refused);
}

TEST_CASE("inheritance - what a base has on the nodes of a replaced template goes with them") {
    constexpr std::string_view ROW = R"({"id": 8, "type": "panel", "children": [{"id": 9, "type": "button"}]})";
    std::string base = chain_list(ROW, R"("reactions": [
{"id": 1, "on": {"node": 9, "event": "clicked"}, "do": [{"do": "back"}]},
{"id": 2, "on": {"action": "PAUSE", "focused": 9}, "do": [{"do": "back"}]},
{"id": 3, "on": [1], "do": [{"do": "back"}]}],
"visualStates": [{"node": 8, "state": "low", "when": "Shown"}],
"timers": [{"id": 1, "node": 8, "delay": 1, "do": []}, {"id": 2, "delay": 1, "do": []}],
"profiles": [{"profile": "Phone", "set": [{"node": 9, "prop": "visible", "value": false},
  {"node": 3, "prop": "visible", "value": false}]}],
)");
    base = chain_replace(std::move(base), R"("bindings": [)",
      R"("bindings": [{"node": 9, "prop": "visible", "source": "Shown"}, )");
    base = chain_replace(std::move(base), R"("routes": [)",
      R"("routes": [{"node": 9, "on": "clicked", "do": [{"do": "emit", "event": "Activated"}]}, )");
    const chain_outcome kept = derive({}, base);
    CHECK(kept.problem().empty());
    CHECK(kept.program().bindings.size() == 3);
    CHECK(kept.program().routes.size() == 2);
    const std::string replace = R"(, "overrides": [)" + chain_new_row() + "]";
    const chain_outcome read = derive(replace, base);
    CHECK(read.problem().empty());
    CHECK(read.program().bindings.size() == 2);
    CHECK(read.program().routes.size() == 1);

    // Another reference stays, and the override is refused until the document changes that as well.
    struct reference {
        std::string base = {};
        std::string_view pointer = {};
        std::string changed = {};       // what the document says then; "" for one that it cannot change
    };
    const auto with_override = [](std::string_view entry) {
        return R"(, "overrides": [)" + chain_new_row() + ", " + std::string(entry) + "]";
    };
    const std::string plain = chain_list(ROW);
    const std::vector<reference> references = {
      {
        .base = chain_list(ROW, R"("reactions": [{"id": 1, "on": [1], "do": [{"do": "focus", "node": 9}]}], )"),
        .pointer = "/reactions/0/do/0/node",
      },
      {
        .base = chain_list(ROW, R"("defaultFocus": 9, )"),
        .pointer = "/defaultFocus",
        .changed = replace + R"(, "defaultFocus": "^5")",
      },
      {
        .base = chain_replace(plain, R"("name": "Go")", R"("name": "Go", "nav": {"down": 9})"),
        .pointer = "/root/children/2/children/0/nav/down",
        .changed = with_override(R"({"node": "^5", "prop": "nav.down", "value": null})"),
      },
      {
        .base = chain_replace(plain, R"({"id": 6, "type": "scroll_view")", R"({"id": 10, "type": "panel",
"popup": {"focus": "NONE", "dismiss": {"outside": "PASS", "passInside": 9}}}, {"id": 6, "type": "scroll_view")"),
        .pointer = "/root/children/3/popup/dismiss/passInside",
        .changed = with_override(R"({"node": "^10", "prop": "popup.dismiss.passInside", "value": "^5"})"),
      },
      {
        .base = chain_list(ROW, R"("members": {"functions": [{"id": 5, "name": "Reset", "access": "PROTECTED",
"overridable": true, "body": [{"do": "focus", "node": 9}]}]}, )"),
        .pointer = "/members/functions/0/body/0/node",
        .changed = replace + R"(, "memberOverrides": [{"member": "^5", "body": []}])",
      },
    };
    for (const reference &each : references) {
        CAPTURE(each.pointer);
        CHECK(derive({}, each.base).problem().empty());
        const chain_outcome stuck = derive(replace, each.base);
        CHECK(stuck.problem() == "UI_REPEAT_OVERRIDE /overrides/0/value");
        const std::string named =
          std::string(CHAIN_BASE) + " still names node 9 of the replaced template, at '" + std::string(each.pointer);
        CHECK(stuck.problems[0].message.find(named) != std::string::npos);
        CHECK(stuck.problems[0].file == CHAIN_DERIVED);
        if (!each.changed.empty()) {
            CHECK(derive(each.changed, each.base).problem().empty());
        }
    }

    // The document's own entries on a node it replaces are its mistake, in whichever order they stand.
    const auto own = [&base](std::string_view extra) {
        const chain_outcome told = derive(extra, base);
        REQUIRE(told.problems.size() == 1);
        CHECK(told.problems[0].file == CHAIN_DERIVED);
        return told.problem();
    };
    CHECK(own(replace + R"(, "bindings": [{"node": "^8", "prop": "visible", "source": "Shown"}])") ==
          "UI_UNKNOWN_NODE /bindings/0/node");
    CHECK(own(replace + R"(, "bindings": [{"node": "^9", "prop": "visible", "source": null}])") ==
          "UI_EXTENDS_TARGET_MISSING /bindings/0");
    constexpr std::string_view SIZE = R"({"node": "^8", "prop": "opacity", "value": 0.5})";
    CHECK(own(R"(, "overrides": [)" + chain_new_row() + ", " + std::string(SIZE) + "]") ==
          "UI_EXTENDS_TARGET_MISSING /overrides/1/node");
    CHECK(own(R"(, "overrides": [)" + std::string(SIZE) + ", " + chain_new_row() + "]") ==
          "UI_EXTENDS_TARGET_MISSING /overrides/0/node");
}

TEST_CASE("inheritance - a repeat inside a replaced template goes with it") {
    const std::string base = chain_replace(
      chain_list(R"({"id": 8, "type": "stack", "axis": "COLUMN", "repeat": {"source": "Items", "key": "Id",
"template": {"id": 9, "type": "label"}}})"),
      R"("bindings": [)",
      R"("bindings": [{"node": 9, "prop": "visible", "source": "Shown"}, )"
    );
    CHECK(derive({}, base).problem().empty());
    const std::string outer = chain_new_row();
    const auto overrides = [&base](const std::string &list, std::string_view more = {}) {
        return derive(R"(, "overrides": [)" + list + "]" + std::string(more), base).problem();
    };
    CHECK(overrides(outer).empty());
    CHECK(overrides(outer + R"(, {"node": "^9", "prop": "size", "value": 12})") ==
          "UI_EXTENDS_TARGET_MISSING /overrides/1/node");
    CHECK(overrides(outer, R"(, "add": [{"parent": "^9", "node": {"id": 2, "type": "panel"}}])") ==
          "UI_EXTENDS_TARGET_MISSING /add/0/parent");
    // The inner one replaced as well is lost with the outer one.
    const std::string inner = R"({"node": "^8", "prop": "repeat", "value": {"template": {"id": 2, "type": "label"}}})";
    CHECK(overrides(inner).empty());
    CHECK(overrides(inner + ", " + outer) == "UI_EXTENDS_TARGET_MISSING /overrides/0/node");
    CHECK(overrides(outer + ", " + inner) == "UI_EXTENDS_TARGET_MISSING /overrides/1/node");
}

TEST_CASE("inheritance - a base's PRIVATE member is named by the base alone") {
    const std::string base = chain_row_with(R"("bindings": [)", R"("members": {
"properties": [{"id": 4, "name": "pulse", "kind": "FLOAT", "default": 0},
  {"id": 5, "name": "Selected", "kind": "BOOL", "access": "PROTECTED"}],
"functions": [{"id": 6, "name": "Beat", "body": [{"do": "set", "target": "pulse", "value": 1}]},
  {"id": 7, "name": "Reset", "access": "PROTECTED", "overridable": true,
    "body": [{"do": "call", "function": "Beat"}]}]},
"reactions": [{"id": 1, "on": [4], "do": [{"do": "call", "function": "Beat"}]}],
"bindings": [{"node": 3, "prop": "opacity", "source": "pulse"}, )");
    std::string row = base;
    row.replace(row.find(R"("nextMemberId": 6)"), 17, R"("nextMemberId": 8)");
    const auto denied = [&row](std::string_view extra) {
        const chain_outcome read = derive(extra, row);
        const std::string problem = read.problem();
        if (problem.starts_with("UI_ACCESS_DENIED")) {
            CHECK(read.problems[0].file == CHAIN_DERIVED);
            CHECK(read.problems[0].message.find("is PRIVATE to assets://ui/row.ui.json") != std::string::npos);
            return problem.substr(problem.find(' ') + 1);
        }
        return problem.empty() ? std::string() : "not denied: " + problem;
    };
    CHECK(denied({}).empty());      // the base's own bindings, reactions and bodies name it still
    const auto bound = [&denied](std::string_view binding) {
        return denied(R"(, "bindings": [{"node": "^4", )" + std::string(binding) + "}]");
    };
    CHECK(bound(R"("prop": "opacity", "source": "pulse")") == "/bindings/0/source");
    CHECK(bound(R"("prop": "opacity", "source": "Value", "convert": [{"ratio": "pulse"}])") ==
          "/bindings/0/convert/0/ratio");
    CHECK(bound(R"("prop": "visible", "source": "Selected")").empty());

    const auto reaction = [&denied](std::string_view on, std::string_view action) {
        return denied(R"(, "reactions": [{"id": 1, "on": [)" + std::string(on) + R"(], "do": [{"do": )" +
                      std::string(action) + "}]}]");
    };
    constexpr std::string_view RAISE = R"("emit", "event": "Changed")";
    CHECK(reaction(R"("^4")", RAISE) == "/reactions/0/on/0");
    CHECK(reaction(R"("^5")", RAISE).empty());
    CHECK(reaction("1", R"("set", "target": "pulse", "value": 1)") == "/reactions/0/do/0/target");
    CHECK(reaction("1", R"("set", "target": "Selected", "value": true)").empty());
    CHECK(reaction("1", R"("call", "function": "Beat")") == "/reactions/0/do/0/function");
    CHECK(reaction("1", R"("call", "function": "Reset")").empty());
    CHECK(reaction("1", R"("call_base")") == "not denied: UI_CALL_BASE_NO_BASE /reactions/0/do/0");

    const auto member = [&denied](std::string_view entry) {
        return denied(R"(, "memberOverrides": [)" + std::string(entry) + "]");
    };
    CHECK(member(R"({"member": "^4", "default": 1})") == "/memberOverrides/0/member");
    CHECK(member(R"({"member": "^6", "body": []})") == "/memberOverrides/0/member");
    CHECK(member(R"({"member": "^5", "default": true})").empty());
    CHECK(member(R"({"member": "^7", "body": [{"do": "call_base"}, {"do": "emit", "event": "Changed"}]})").empty());
    // Its name is taken all the same.
    CHECK(denied(R"(, "members": {"properties": [{"id": 3, "name": "pulse", "kind": "INT"}]})") ==
          "not denied: UI_DUPLICATE_NAME /members/properties/0/name");
}

TEST_CASE("inheritance - call_base stays right in a middle widget when the last one replaces a template") {
    chain_files files = {
      {std::string(CHAIN_BASE),
       chain_list(R"({"id": 8, "type": "label"})", R"("members": {"functions": [{"id": 5, "name": "Reset",
"access": "PROTECTED", "overridable": true, "body": [{"do": "emit", "event": "Activated"}]}]}, )")},
      {std::string(CHAIN_DERIVED),
       chain_document(CHAIN_BASE, R"(, "memberOverrides": [{"member": "^5", "body": [{"do": "call_base"}]}])")},
    };
    CHECK(read_chain(files).problem().empty());
    std::string last = R"({"format": "conjure.ui", "version": 1, "kind": "WIDGET",
"extends": "assets://ui/slider_row.ui.json", "nextNodeId": 2, "nextMemberId": 1, "contract": {"name": "VolumeRow"},
"overrides": [)";
    last += chain_replace(chain_new_row(), "^7", "^^7") + "]}";
    files.emplace("assets://ui/volume_row.ui.json", std::move(last));
    CHECK(read_chain(files, "assets://ui/volume_row.ui.json").problem().empty());
}

TEST_CASE("inheritance - no widget spawns itself, by its own list or a base's") {
    CHECK(derive(R"(, "spawns": ["assets://ui/toast.ui.json"])").problem().empty());
    CHECK(derive(R"(, "spawns": ["assets://ui/slider_row.ui.json"])").problem() == "UI_SPAWN_CYCLE /spawns/0");
    const chain_outcome inherited =
      derive({}, chain_row_with(R"("routes")", R"("spawns": ["assets://ui/slider_row.ui.json"], "routes")"));
    CHECK(inherited.problem() == "UI_SPAWN_CYCLE /spawns/0");
    CHECK(inherited.problems[0].file == CHAIN_BASE);
}

TEST_CASE("inheritance - an import reads the bases as side files and loads the whole widget") {
    ui_import_fixture fixture = {};
    const std::string derived = chain_document(CHAIN_BASE, R"(,
"overrides": [{"node": "^2", "prop": "text", "value": "Mine"}],
"add": [{"parent": "^4", "node": {"id": 1, "type": "label", "text": "%"}}])");
    fixture.write("ui/slider_row.ui.json", derived);
    const core::result<assets::import_output> missing = fixture.import("ui/slider_row.ui.json");
    CONJURE_CHECK_ERROR(missing, ui_error::DOCUMENT_INVALID);
    CHECK(missing.get_error().message().find("UI_EXTENDS_BASE_FAILED") != std::string::npos);
    CHECK(fixture.sideFiles == std::vector<std::string>{std::string(CHAIN_BASE)});

    // There, but under no asset's path, as on Windows with another letter case.
    fixture.write("ui/row.ui.json", CHAIN_ROW);
    const core::result<assets::import_output> unknown = fixture.import("ui/slider_row.ui.json");
    CONJURE_CHECK_ERROR(unknown, ui_error::DOCUMENT_INVALID);
    CHECK(unknown.get_error().message().find("letter case") != std::string::npos);
    fixture.paths.emplace_back(CHAIN_BASE, core::uuid(0x1002, 1));
    const assets::imported_asset cooked = fixture.cook("slider_row.ui.json", derived);
    CHECK(fixture.sideFiles == std::vector<std::string>{std::string(CHAIN_BASE)});
    REQUIRE(fixture.warnings.size() == 1);
    CHECK(fixture.warnings[0].starts_with("5: UI_EXTENDS_OVERRIDE_SHADOWED"));

    const core::result<ui_document> document = fixture.load<ui_document>(cooked.payload);
    CONJURE_REQUIRE_OK(document);
    // Each text node by the id its document writes: two of the base, one of its own.
    const std::span<const text_node> labels = document.value().text_nodes();
    REQUIRE(labels.size() == 3);
    CHECK(labels[0] == text_node{.nodeId = 2, .levelsUp = 1, .name = "Title"});
    CHECK(labels[1] == text_node{.nodeId = 3, .levelsUp = 1, .name = "Hint"});
    CHECK(labels[2] == text_node{.nodeId = 1});
    const contract &read = document.value().contract();
    const chain_files files = {{std::string(CHAIN_BASE), std::string(CHAIN_ROW)}};
    const u64 base = read_chain(files, CHAIN_BASE).program().contract.hash;
    CHECK(read.ancestors == std::vector{contract_ancestor{.hash = base, .properties = 2, .events = 1}});
    // The base's members, by the base's indices and by the document's own.
    CHECK(read.own_index(base, 0) == 0);
    CHECK(read.own_index(base, 1) == 1);
    CHECK(read.own_index(base, 2) == 3);
    CHECK(read.own_index(base, 3) == NO_MEMBER);
    CHECK(read.own_index(read.hash, 4) == 4);
    CHECK(read.own_index(base ^ 1u, 0) == NO_MEMBER);

    // The facade generator reads the same contract.
    std::vector<ui_diagnostic> diagnostics = {};
    const core::result<contract> parsed =
      parse_ui_contract(derived, CHAIN_DERIVED, diagnostics, {}, chain_source(files));
    CONJURE_REQUIRE_OK(parsed);
    CHECK(parsed.value().hash == read.hash);
    CHECK(parsed.value().ancestors == read.ancestors);
    CONJURE_CHECK_ERROR(parse_ui_contract(derived, CHAIN_DERIVED, diagnostics), ui_error::DOCUMENT_INVALID);
}
