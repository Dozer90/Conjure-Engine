#include "conjure/testing/doctest.h"

#include "ui/model/binding_compiler.h"
#include "ui/model/document.h"
#include "ui/model/program.h"

#include "conjure/ui/ui_registry.h"

#include <array>
#include <cmath>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::detail;

namespace {

    // A document with the properties Count (INT), Max (INT), Speed (FLOAT), Name (STRING), On (BOOL) and Tint
    // (COLOUR); a panel 1 (root, anchored by a stretch x axis), a label 2, an image 3 and a button 4; and 'bindings'.
    [[nodiscard]] std::string binding_document(std::string_view bindings) {
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 5,
"nextMemberId": 10,
"contract": {"name": "Bound", "properties": [
{"id": 1, "name": "Count", "kind": "INT", "default": 0},
{"id": 2, "name": "Max", "kind": "INT", "default": 10},
{"id": 3, "name": "Speed", "kind": "FLOAT", "default": 0},
{"id": 4, "name": "Name", "kind": "STRING", "default": ""},
{"id": 5, "name": "On", "kind": "BOOL", "default": false},
{"id": 6, "name": "Tint", "kind": "COLOUR", "default": [1, 1, 1, 1]}],
"events": [{"id": 7, "name": "Pressed"}]},
"root": {"id": 1, "type": "panel", "layout": {"x": {"anchor": [0, 1]}, "y": {"anchor": 0.5}}, "children": [
{"id": 2, "type": "label"}, {"id": 3, "type": "image"}, {"id": 4, "type": "button"}]},
"bindings": [
)";
        text += bindings;
        text += "\n]}";
        return text;
    }

    struct compiled {
        core::result<parsed_document> parsed;
        std::vector<ui_diagnostic> diagnostics = {};
    };

    [[nodiscard]] compiled compile(std::string_view bindings) {
        std::vector<ui_diagnostic> diagnostics = {};
        core::result<parsed_document> parsed = parse_document(binding_document(bindings), "bound.ui.json", diagnostics);
        return compiled{std::move(parsed), std::move(diagnostics)};
    }

    // The one diagnostic of the bindings the compiler refuses; the first binding is on line 14.
    [[nodiscard]] ui_diagnostic refused(std::string_view bindings) {
        compiled result = compile(bindings);
        REQUIRE_FALSE(result.parsed.has_value());
        REQUIRE(result.diagnostics.size() == 1);
        return result.diagnostics[0];
    }

    [[nodiscard]] std::vector<format_segment> pattern_of(std::string_view bindings) {
        compiled result = compile(bindings);
        REQUIRE_MESSAGE(result.parsed.has_value(), (result.diagnostics.empty() ? "" : result.diagnostics[0].message));
        const ui_program &program = result.parsed.value().program;
        REQUIRE(program.bindings.size() == 1);
        REQUIRE(program.bindings[0].converters.size() == 1);
        return program.bindings[0].converters[0].format;
    }
}

TEST_CASE("binding_compiler - bindings compile to their node, property, source and converters") {
    compiled result = compile(R"(
{"node": 2, "prop": "text", "source": "Count", "convert": [{"fmt": "x{0}"}]},
{"node": 1, "prop": "layout.x.anchor.end", "source": "Count", "convert": [{"ratio": "Max"}]},
{"node": 3, "prop": "visible", "source": "On"},
{"node": 4, "prop": "colour", "source": "On", "convert": [{"select": {"true": [1, 0, 0, 1], "false": [0, 0, 0, 1]}}]},
{"node": 4, "prop": "enabled", "source": "On", "mode": "ONE_WAY", "notes": "greyed while off"},
{"node": 2, "prop": "colour", "source": "Tint"},
{"node": 3, "prop": "image", "source": "On", "convert": [{"select": {"true": "", "false": ""}}]})");
    REQUIRE_MESSAGE(result.parsed.has_value(), (result.diagnostics.empty() ? "" : result.diagnostics[0].message));
    const ui_program &program = result.parsed.value().program;
    REQUIRE(program.bindings.size() == 7);

    const program_binding &text = program.bindings[0];
    CHECK(text.node == 1);
    CHECK(text.property == node_property::LABEL_TEXT);
    CHECK(text.source == 0);
    REQUIRE(text.converters.size() == 1);
    CHECK(text.converters[0].operation == program_converter::op::FMT);

    const program_binding &bar = program.bindings[1];
    CHECK(bar.node == 0);
    CHECK(bar.property == node_property::ANCHOR_END_X);
    REQUIRE(bar.converters.size() == 1);
    CHECK(bar.converters[0].operation == program_converter::op::RATIO);
    CHECK(bar.converters[0].ratioMember == 1);

    const program_binding &tint = program.bindings[3];
    REQUIRE(tint.converters.size() == 1);
    CHECK(tint.converters[0].operation == program_converter::op::SELECT);
    CHECK(tint.converters[0].whenTrue.numbers == std::array<f32, 4>{1.0f, 0.0f, 0.0f, 1.0f});
    CHECK(tint.converters[0].whenFalse.numbers == std::array<f32, 4>{0.0f, 0.0f, 0.0f, 1.0f});

    CHECK(program.bindings[4].property == node_property::ENABLED);
    CHECK(program.bindings[5].converters.empty());
    CHECK(program.bindings[6].property == node_property::IMAGE);
}

TEST_CASE("binding_compiler - the reverse index lists each property's bindings in document order") {
    compiled result = compile(R"(
{"node": 3, "prop": "visible", "source": "On"},
{"node": 2, "prop": "text", "source": "Count", "convert": [{"fmt": "{0}"}]},
{"node": 4, "prop": "enabled", "source": "On"},
{"node": 1, "prop": "layout.x.anchor.end", "source": "Speed", "convert": [{"ratio": 2}]})");
    REQUIRE(result.parsed.has_value());
    const ui_program &program = result.parsed.value().program;
    CHECK(program.bindingStart.size() == program.contract.properties.size() + 1);
    const std::span<const u16> count = program.bindings_of(0);
    CHECK(std::vector<u16>(count.begin(), count.end()) == std::vector<u16>{1});
    const std::span<const u16> on = program.bindings_of(4);
    CHECK(std::vector<u16>(on.begin(), on.end()) == std::vector<u16>{0, 2});
    const std::span<const u16> speed = program.bindings_of(2);
    CHECK(std::vector<u16>(speed.begin(), speed.end()) == std::vector<u16>{3});
    CHECK(program.bindings_of(1).empty());
    CHECK(program.bindings_of(6).empty());          // an event
    CHECK(program.bindings_of(PROGRAM_NONE).empty());
}

TEST_CASE("binding_compiler - a ratio's maximum is in the reverse index too, once per binding") {
    compiled result = compile(R"(
{"node": 1, "prop": "layout.x.anchor.end", "source": "Count", "convert": [{"ratio": "Max"}]},
{"node": 4, "prop": "visible", "source": "On"},
{"node": 2, "prop": "text", "source": "Speed", "convert": [{"ratio": "Speed"}, {"fmt": "{0}"}]})");
    REQUIRE_MESSAGE(result.parsed.has_value(), (result.diagnostics.empty() ? "" : result.diagnostics[0].message));
    const ui_program &program = result.parsed.value().program;
    const auto bindings_of = [&program](u16 member) {
        const std::span<const u16> range = program.bindings_of(member);
        return std::vector<u16>(range.begin(), range.end());
    };
    CHECK(bindings_of(0) == std::vector<u16>{0});   // Count, the source
    CHECK(bindings_of(1) == std::vector<u16>{0});   // Max, the ratio's maximum
    CHECK(bindings_of(2) == std::vector<u16>{2});   // Speed, both source and maximum: once
    CHECK(bindings_of(4) == std::vector<u16>{1});
    CHECK(program.bindingsBySource.size() == 4);
}

TEST_CASE("binding_compiler - a document holds fewer bindings than the index limit") {
    std::string bindings = "{}";
    for (usize index = 1; index < PROGRAM_NONE; ++index) {
        bindings += ",{}";
    }
    const ui_diagnostic diagnostic = refused(bindings);
    CHECK(diagnostic.code == "UI_SCHEMA");
    CHECK(diagnostic.pointer == "/bindings");
}

TEST_CASE("binding_compiler - a node that is not an id and notes that are not text are schema problems") {
    const ui_diagnostic node = refused(R"({"node": "3", "prop": "visible", "source": "On"})");
    CHECK(node.code == "UI_SCHEMA");
    CHECK(node.pointer == "/bindings/0/node");
    const ui_diagnostic notes = refused(R"({"node": 3, "prop": "visible", "source": "On", "notes": 1})");
    CHECK(notes.code == "UI_SCHEMA");
    CHECK(notes.pointer == "/bindings/0/notes");
}

TEST_CASE("binding_compiler - a document without bindings has an empty reverse index") {
    std::vector<ui_diagnostic> diagnostics = {};
    std::string text = binding_document("");
    text.replace(text.find(",\n\"bindings\""), std::string(",\n\"bindings\": [\n\n]").size(), "");
    const core::result<parsed_document> parsed = parse_document(text, "", diagnostics);
    REQUIRE_MESSAGE(parsed.has_value(), (diagnostics.empty() ? "" : diagnostics[0].message));
    CHECK(parsed.value().program.bindings.empty());
    CHECK(parsed.value().program.bindings_of(0).empty());
}

TEST_CASE("binding_compiler - fmt patterns compile to literal text and placeholders") {
    const std::vector<format_segment> plain = pattern_of(R"({"node": 2, "prop": "text", "source": "Count",)"
                                                         R"( "convert": [{"fmt": "HP {0} of {{max}}"}]})");
    REQUIRE(plain.size() == 3);
    CHECK(plain[0] == format_segment{.literal = "HP "});
    CHECK(plain[1] == format_segment{.placeholder = true});
    CHECK(plain[2] == format_segment{.literal = " of {max}"});

    const std::vector<format_segment> number = pattern_of(R"({"node": 2, "prop": "text", "source": "Speed",)"
                                                          R"( "convert": [{"fmt": "{0, number}"}]})");
    REQUIRE(number.size() == 1);
    CHECK(number[0] == format_segment{.placeholder = true, .number = true});

    const std::vector<format_segment> text = pattern_of(R"({"node": 2, "prop": "text", "source": "Name",)"
                                                        R"( "convert": [{"fmt": "Hi {0}!"}]})");
    CHECK(text.size() == 3);
}

TEST_CASE("binding_compiler - a malformed fmt pattern is UI_FORMAT_INVALID") {
    for (const std::string_view pattern : {"{1}", "{0", "a}b", "{name}", "{0, date}"}) {
        CAPTURE(pattern);
        const ui_diagnostic diagnostic = refused(
          std::string(R"({"node": 2, "prop": "text", "source": "Count", "convert": [{"fmt": ")") +
          std::string(pattern) + "\"}]}"
        );
        CHECK(diagnostic.code == "UI_FORMAT_INVALID");
        CHECK(diagnostic.pointer == "/bindings/0/convert/0/fmt");
        CHECK(diagnostic.line == 14);
    }
    CHECK(refused(R"({"node": 2, "prop": "text", "source": "Name", "convert": [{"fmt": "{0, number}"}]})").code ==
          "UI_FORMAT_INVALID");
}

TEST_CASE("binding_compiler - a chain that gives the wrong kind is UI_KIND_MISMATCH") {
    CHECK(refused(R"({"node": 2, "prop": "text", "source": "Count"})").code == "UI_KIND_MISMATCH");
    CHECK(refused(R"({"node": 2, "prop": "visible", "source": "Count"})").code == "UI_KIND_MISMATCH");
    CHECK(refused(R"({"node": 2, "prop": "text", "source": "Tint", "convert": [{"fmt": "{0}"}]})").code ==
          "UI_KIND_MISMATCH");
    CHECK(refused(R"({"node": 2, "prop": "text", "source": "Name", "convert": [{"ratio": 2}]})").code ==
          "UI_KIND_MISMATCH");
    CHECK(refused(R"({"node": 2, "prop": "text", "source": "Count", "convert": [{"select": {"true": "a",)"
                  R"( "false": "b"}}]})").code == "UI_KIND_MISMATCH");
    CHECK(refused(R"({"node": 1, "prop": "layout.x.anchor.end", "source": "Count", "convert": [{"ratio": "Name"}]})")
            .code == "UI_KIND_MISMATCH");
    const ui_diagnostic chain =
      refused(R"({"node": 3, "prop": "visible", "source": "Count", "convert": [{"ratio": 4}]})");
    CHECK(chain.code == "UI_KIND_MISMATCH");
    CHECK(chain.pointer == "/bindings/0");
}

TEST_CASE("binding_compiler - select is the last converter and its values take the target's kind") {
    CHECK(refused(R"({"node": 2, "prop": "text", "source": "On", "convert": [{"select": {"true": "a", "false": "b"}},)"
                  R"( {"fmt": "{0}"}]})").code == "UI_SCHEMA");
    const ui_diagnostic value = refused(R"({"node": 2, "prop": "text", "source": "On",)"
                                        R"( "convert": [{"select": {"true": 1, "false": "b"}}]})");
    CHECK(value.code == "UI_SCHEMA");
    CHECK(value.pointer == "/bindings/0/convert/0/select/true");
    CHECK(refused(R"({"node": 2, "prop": "text", "source": "On", "convert": [{"select": {"true": "a"}}]})").code ==
          "UI_SCHEMA");
    CHECK(refused(R"({"node": 2, "prop": "text", "source": "On", "convert": [{"select": {"true": "a", "false": "b",)"
                  R"( "maybe": "c"}}]})").code == "UI_SCHEMA");
}

TEST_CASE("binding_compiler - ratio takes a number property or a number above 0") {
    CHECK(refused(R"({"node": 1, "prop": "layout.x.anchor.end", "source": "Count", "convert": [{"ratio": 0}]})")
            .code == "UI_SCHEMA");
    CHECK(refused(R"({"node": 1, "prop": "layout.x.anchor.end", "source": "Count", "convert": [{"ratio": "Nope"}]})")
            .code == "UI_UNKNOWN_MEMBER");
    CHECK(refused(R"({"node": 1, "prop": "layout.x.anchor.end", "source": "Count",)"
                  R"( "convert": [{"ratio": "Pressed"}]})").code == "UI_UNKNOWN_MEMBER");
}

TEST_CASE("binding_compiler - targets and sources are checked") {
    CHECK(refused(R"({"node": 9, "prop": "visible", "source": "On"})").code == "UI_UNKNOWN_NODE");
    CHECK(refused(R"({"node": 3, "prop": "text", "source": "Name"})").code == "UI_BIND_TARGET_INVALID");
    CHECK(refused(R"({"node": 2, "prop": "enabled", "source": "On"})").code == "UI_BIND_TARGET_INVALID");
    CHECK(refused(R"({"node": 2, "prop": "size", "source": "Speed"})").code == "UI_BIND_TARGET_INVALID");
    // The root's y axis is a point: only a stretch axis has an anchor end.
    CHECK(refused(R"({"node": 1, "prop": "layout.y.anchor.end", "source": "Speed"})").code == "UI_BIND_TARGET_INVALID");
    CHECK(refused(R"({"node": 1, "prop": "layout.x.anchor", "source": "Speed"})").code == "UI_BIND_TARGET_INVALID");
    CHECK(refused(R"({"node": 1, "prop": "scroll.x.position", "source": "Speed"})").code == "UI_NOT_YET_SUPPORTED");
    CHECK(refused(R"({"node": 2, "prop": "font", "source": "Name"})").code == "UI_KIND_MISMATCH");
    CHECK(refused(R"({"node": 2, "prop": "visible", "source": "Missing"})").code == "UI_UNKNOWN_MEMBER");
    CHECK(refused(R"({"node": 2, "prop": "visible", "source": "Pressed"})").code == "UI_UNKNOWN_MEMBER");
    CHECK(refused(R"({"node": 2, "prop": "visible", "source": "Child.On"})").code == "UI_NOT_YET_SUPPORTED");
    CHECK(refused(R"({"node": 2, "prop": "visible", "source": "On", "mode": "TWO_WAY"})").code ==
          "UI_NOT_YET_SUPPORTED");
    CHECK(refused(R"({"node": 2, "prop": "visible", "source": "On", "mode": "SOMETIMES"})").code == "UI_SCHEMA");
    CHECK(refused(R"({"node": 2, "prop": "visible", "source": "On", "counter": "Count"})").code ==
          "UI_NOT_YET_SUPPORTED");

    const ui_diagnostic twice = refused(R"({"node": 2, "prop": "visible", "source": "On"},
{"node": 2, "prop": "visible", "source": "On"})");
    CHECK(twice.code == "UI_DUPLICATE_BINDING");
    CHECK(twice.pointer == "/bindings/1/prop");
    CHECK(twice.line == 15);
}

TEST_CASE("binding_compiler - fmt writes values as the pattern says") {
    const std::vector<format_segment> plain = {
      format_segment{.literal = "<"}, format_segment{.placeholder = true}, format_segment{.literal = ">"}
    };
    const std::vector<format_segment> number = {format_segment{.placeholder = true, .number = true}};
    std::string out = "stale";

    format_bool(plain, true, out);
    CHECK(out == "<true>");
    format_int(plain, -1234567, out);
    CHECK(out == "<-1234567>");
    format_int(number, -1234567, out);
    CHECK(out == "-1,234,567");
    format_int(number, 999, out);
    CHECK(out == "999");
    format_int(number, std::numeric_limits<i32>::min(), out);
    CHECK(out == "-2,147,483,648");
    format_float(plain, 0.1f, out);
    CHECK(out == "<0.1>");
    format_float(number, 12345.6789f, out);
    CHECK(out == "12,345.679");
    format_float(number, 2.5f, out);
    CHECK(out == "2.5");
    format_float(number, -0.0001f, out);
    CHECK(out == "0");
    format_float(plain, -0.0f, out);
    CHECK(out == "<0>");
    format_float(plain, std::numeric_limits<f32>::infinity(), out);
    CHECK(out == "<Infinity>");
    format_float(plain, std::nanf(""), out);
    CHECK(out == "<NaN>");
    format_text(plain, "name", out);
    CHECK(out == "<name>");
}

TEST_CASE("binding_compiler - ratio divides, clamps to 0..1 and guards a zero maximum") {
    CHECK(apply_ratio(5.0f, 10.0f) == 0.5f);
    CHECK(apply_ratio(15.0f, 10.0f) == 1.0f);
    CHECK(apply_ratio(-1.0f, 10.0f) == 0.0f);
    CHECK(apply_ratio(5.0f, 0.0f) == 0.0f);
    CHECK(apply_ratio(5.0f, -2.0f) == 0.0f);
    CHECK(apply_ratio(std::nanf(""), 10.0f) == 0.0f);
    CHECK(apply_ratio(5.0f, std::numeric_limits<f32>::infinity()) == 0.0f);
}

TEST_CASE("binding_compiler - node properties take the kinds their nodes store") {
    CHECK(node_property_kind(node_property::VISIBLE) == program_kind::BOOL);
    CHECK(node_property_kind(node_property::ENABLED) == program_kind::BOOL);
    CHECK(node_property_kind(node_property::COLOUR) == program_kind::COLOUR);
    CHECK(node_property_kind(node_property::LABEL_TEXT) == program_kind::STRING);
    CHECK(node_property_kind(node_property::IMAGE) == program_kind::ASSET);
    CHECK(node_property_kind(node_property::FONT) == program_kind::ASSET);
    CHECK(node_property_kind(node_property::ANCHOR_X) == program_kind::FLOAT);
    CHECK(node_property_kind(node_property::ANCHOR_START_Y) == program_kind::FLOAT);
    CHECK(node_property_kind(node_property::OPACITY) == program_kind::FLOAT);
    CHECK(node_property_kind(node_property::SPLIT_RATIO) == program_kind::FLOAT);
    CHECK(node_property_kind(node_property::ANCHOR_END_X) == program_kind::FLOAT);
    CHECK(node_property_kind(node_property::ANCHOR_END_Y) == program_kind::FLOAT);
}
