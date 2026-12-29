#include "conjure/testing/doctest.h"

#include "../ui_test_support.h"
#include "ui/model/document.h"
#include "ui/model/program.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/register.h"
#include "conjure/ui/ui_registry.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::detail;
using namespace conjure::ui::testing;

namespace {

    // A minimal valid document with 'rootMembers' added to the root object and 'nodeMembers' to the root node.
    [[nodiscard]] std::string importer_document(std::string_view rootMembers = {}, std::string_view nodeMembers = {}) {
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 4,
"nextMemberId": 4,
"contract": {"name": "Menu", "properties": [{"id": 1, "name": "Title", "kind": "STRING", "default": "Menu"}],
"events": [{"id": 2, "name": "Closed"}]},
"root": {"id": 1, "type": "panel")";
        text += nodeMembers;
        text += "}";
        text += rootMembers;
        text += "}";
        return text;
    }

    [[nodiscard]] std::vector<ui_diagnostic> importer_problems(std::string_view text) {
        std::vector<ui_diagnostic> diagnostics = {};
        const core::result<parsed_document> parsed = parse_document(text, "assets://ui/menu.ui.json", diagnostics);
        CHECK(parsed.has_value() == diagnostics.empty());
        if (!parsed.has_value()) {
            CHECK(parsed.get_error().is(ui_error::DOCUMENT_INVALID));
        }
        return diagnostics;
    }

    // The one diagnostic of 'text'.
    [[nodiscard]] ui_diagnostic importer_problem(std::string_view text) {
        const std::vector<ui_diagnostic> diagnostics = importer_problems(text);
        REQUIRE_MESSAGE(diagnostics.size() == 1, "diagnostics: " << diagnostics.size());
        return diagnostics[0];
    }

    [[nodiscard]] ui_program importer_program(std::string_view text) {
        std::vector<ui_diagnostic> diagnostics = {};
        core::result<parsed_document> parsed = parse_document(text, "", diagnostics);
        REQUIRE_MESSAGE(parsed.has_value(), (diagnostics.empty() ? "" : diagnostics[0].message));
        return std::move(parsed).value().program;
    }
}

TEST_CASE("importer - the HUD fixture compiles to its node tree, routes and text nodes") {
    const ui_program program = importer_program(read_fixture("gameplay_hud.ui.json"));
    REQUIRE(program.nodes.size() == 5);
    const program_node &root = program.nodes[0];
    CHECK(root.name == "Root");
    CHECK(root.parent == PROGRAM_NONE);
    CHECK(root.firstChild == 1);
    CHECK(program.nodes[1].nextSibling == 2);
    CHECK(program.nodes[4].nextSibling == PROGRAM_NONE);
    for (usize index = 1; index < program.nodes.size(); ++index) {
        CHECK(program.nodes[index].parent == 0);
    }

    const program_node &label = program.nodes[1];
    CHECK(label.type == node_type::LABEL);
    CHECK(label.text == "HP");
    CHECK(label.size == 24.0f);
    CHECK(label.colour == std::array<f32, 4>{1.0f, 1.0f, 1.0f, 1.0f});
    CHECK(label.x.placement == axis_placement::mode::POINT);
    CHECK(label.x.position == 16.0f);
    CHECK(label.x.size == axis_placement::size_mode::FIT);
    CHECK(label.pivot == std::array<f32, 2>{0.0f, 0.0f});

    const program_node &bar = program.nodes[2];
    CHECK(bar.x.placement == axis_placement::mode::STRETCH);
    CHECK(bar.x.insetStart == 16.0f);
    CHECK(bar.x.insetEnd == 16.0f);
    CHECK(bar.y.size == axis_placement::size_mode::FIXED);
    CHECK(bar.y.sizeValue == 12.0f);
    CHECK(bar.image.text == "assets://ui/bar.png");

    const program_node &hint = program.nodes[4];
    CHECK_FALSE(hint.visible);
    CHECK(hint.size == 16.0f);
    CHECK(hint.font.text == "assets://fonts/ui.font.json");

    REQUIRE(program.routes.size() == 1);
    CHECK(program.routes[0].node == 3);
    REQUIRE(program.routes[0].actions.size() == 1);
    CHECK(program.routes[0].actions[0].event == 7);

    REQUIRE(program.textNodes.size() == 2);
    CHECK(program.textNodes[1].source == program_family_source::LITERAL);

    // The bar's binding reads Health and, through its ratio, MaxHealth: a write to either re-evaluates it.
    const auto bindings_of = [&program](u16 member) {
        const std::span<const u16> range = program.bindings_of(member);
        return std::vector<u16>(range.begin(), range.end());
    };
    CHECK(bindings_of(0) == std::vector<u16>{0, 1});
    CHECK(bindings_of(1) == std::vector<u16>{1});
}

TEST_CASE("importer - an absent axis stretches over the parent and an absent layout keeps the centre pivot") {
    const ui_program program = importer_program(importer_document());
    const program_node &root = program.nodes[0];
    CHECK(root.x == axis_placement{});
    CHECK(root.y == axis_placement{});
    CHECK(root.x.placement == axis_placement::mode::STRETCH);
    CHECK(root.x.anchorEnd == 1.0f);
    CHECK(root.pivot == std::array<f32, 2>{0.5f, 0.5f});
    CHECK(root.colour == std::array<f32, 4>{});
}

TEST_CASE("importer - a program survives encoding unchanged") {
    ui_import_fixture fixture;
    std::vector<ui_diagnostic> diagnostics = {};
    core::result<parsed_document> parsed = parse_document(read_fixture("gameplay_hud.ui.json"), "", diagnostics);
    REQUIRE(parsed.has_value());
    const asset_resolver resolver = [&fixture](std::string_view path) -> std::optional<core::uuid> {
        for (const auto &[known, id] : fixture.paths) {
            if (known == path) {
                return id;
            }
        }
        return std::nullopt;
    };
    core::result<ui_program> resolved = resolve_document(std::move(parsed).value(), resolver, "", diagnostics);
    REQUIRE(resolved.has_value());
    const ui_program &program = resolved.value();
    CHECK(program.nodes[2].image.asset == BAR_ID);
    CHECK(program.textNodes[1].family == FONT_ID);

    const core::result<ui_program> decoded = decode_program(encode_program(program));
    REQUIRE(decoded.has_value());
    CHECK(decoded.value() == program);
    CHECK(encode_program(decoded.value()) == encode_program(program));
}

TEST_CASE("importer - a pre-menu cooked document is rejected and its unchanged source imported again") {
    ui_import_fixture fixture = {};
    fixture.write("ui/menu.ui.json", importer_document());
    core::jobs::job_system jobs = {};
    core::jobs::job_system_desc desc = {};
    desc.workerCount = 0;
    CONJURE_REQUIRE_OK(jobs.start(desc));
    assets::asset_database database(fixture.fileSystem, fixture.importers, fixture.types);
    CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
    CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
    CONJURE_REQUIRE_OK(database.scan());
    CONJURE_REQUIRE_OK(database.import_stale(jobs));
    const auto id = database.find_by_path("assets://ui/menu.ui.json");
    REQUIRE(id.has_value());
    const auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
    auto saved = cache.read(*id);
    CONJURE_REQUIRE_OK(saved);
    auto &blob = saved.value();
    CONJURE_REQUIRE_OK(decode_program(blob.payload));
    REQUIRE(blob.payload.size() >= 8);
    // First test just the importer stamp, keeping the payload and its hash intact.
    blob.header.importerVersion = 1;
    CONJURE_REQUIRE_OK(cache.write(blob));
    CONJURE_REQUIRE_OK(database.scan());
    CHECK(database.is_stale(*id));
    // CUIP, little-endian version 2. An old program must be refused before its node layout is read.
    blob.header.typeVersion = 2;
    blob.payload[4] = std::byte{2};
    CONJURE_REQUIRE_OK(cache.write(blob));
    const auto old = cache.read(*id);
    CONJURE_REQUIRE_OK(old);
    const auto refused = decode_program(old.value().payload);
    REQUIRE_FALSE(refused.has_value());
    CONJURE_CHECK_ERROR(refused, ui_error::DOCUMENT_INVALID);
    CHECK(refused.get_error().message().find("cook it again") != std::string_view::npos);
    CONJURE_REQUIRE_OK(database.scan());
    REQUIRE(database.is_stale(*id));
    CONJURE_REQUIRE_OK(database.import_stale(jobs));
    CHECK_FALSE(database.is_stale(*id));
    const auto current = cache.read(*id);
    CONJURE_REQUIRE_OK(current);
    CHECK(current.value().header.importerVersion > 1);
    CHECK(current.value().header.typeVersion > 2);
    CONJURE_REQUIRE_OK(decode_program(current.value().payload));
}

TEST_CASE("importer - a damaged program fails to decode at every truncation") {
    const std::vector<std::byte> bytes = encode_program(importer_program(read_fixture("gameplay_hud.ui.json")));
    for (usize size = 0; size < bytes.size(); size += 7) {
        CAPTURE(size);
        CONJURE_CHECK_ERROR(decode_program(std::span<const std::byte>(bytes).first(size)), ui_error::DOCUMENT_INVALID);
    }
}

TEST_CASE("importer - a program whose indices break the tree fails to decode") {
    ui_program program = importer_program(read_fixture("gameplay_hud.ui.json"));
    ui_program broken = program;
    broken.nodes[1].parent = 3;
    CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    broken = program;
    broken.bindings[0].source = 40;
    CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    broken = program;
    broken.routes[0].actions[0].event = 0;
    CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    broken = program;
    broken.nodes.clear();
    CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
}

TEST_CASE("importer - a program whose bindings, routes or text nodes break the compiler's rules fails to decode") {
    const ui_program program = importer_program(read_fixture("gameplay_hud.ui.json"));
    REQUIRE(decode_program(encode_program(program)).has_value());
    ui_program broken = program;
    broken.bindings[0].property = node_property::ENABLED;            // a label has no "enabled"
    CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    broken = program;
    broken.bindings[1].converters[0].ratioMember = 2;                // PlayerName, a STRING
    CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    broken = program;
    broken.bindings[0].converters.clear();                           // INT into a label's text
    CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    broken = program;
    broken.bindings[3].converters[0].whenTrue.kind = program_kind::BOOL;
    CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    broken = program;
    broken.routes[0].node = 1;                                       // a label
    CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
    broken = program;
    broken.textNodes[0].nodeId = 1;                                  // the root panel
    CONJURE_CHECK_ERROR(decode_program(encode_program(broken)), ui_error::DOCUMENT_INVALID);
}

TEST_CASE("importer - every diagnostic names the file, the JSON pointer and the line of its member") {
    const ui_diagnostic diagnostic = importer_problem(importer_document({}, R"(,
"colour": "red")"));
    CHECK(diagnostic.code == "UI_SCHEMA");
    CHECK(diagnostic.file == "assets://ui/menu.ui.json");
    CHECK(diagnostic.pointer == "/root/colour");
    CHECK(diagnostic.line == 6);
}

TEST_CASE("importer - all problems are reported, in line order") {
    const std::vector<ui_diagnostic> diagnostics = importer_problems(R"({"format": "conjure.ui", "version": 1,
"kind": "SCREEN", "nextNodeId": 3, "nextMemberId": 3,
"contract": {"name": "Menu", "properties": [
  {"id": 1, "name": "Title", "kind": "STRING", "default": 4},
  {"id": 1, "name": "Other", "kind": "BOOL", "default": false},
  {"id": 2, "name": "Title", "kind": "BOOL", "default": false}]},
"root": {"id": 1, "type": "panel", "children": [{"id": 1, "type": "label"}, {"id": 2, "type": "frame"}]}})");
    REQUIRE(diagnostics.size() == 5);
    CHECK(diagnostics[0].code == "UI_SCHEMA");
    CHECK(diagnostics[0].pointer == "/contract/properties/0/default");
    CHECK(diagnostics[0].line == 4);
    CHECK(diagnostics[1].code == "UI_DUPLICATE_ID");
    CHECK(diagnostics[1].pointer == "/contract/properties/1/id");
    CHECK(diagnostics[1].line == 5);
    CHECK(diagnostics[2].code == "UI_DUPLICATE_NAME");
    CHECK(diagnostics[2].pointer == "/contract/properties/2/name");
    CHECK(diagnostics[2].line == 6);
    CHECK(diagnostics[3].code == "UI_DUPLICATE_ID");
    CHECK(diagnostics[3].pointer == "/root/children/0/id");
    CHECK(diagnostics[4].code == "UI_SCHEMA");
    CHECK(diagnostics[4].pointer == "/root/children/1/type");
    CHECK(diagnostics[4].line == 7);
}

TEST_CASE("importer - text that is not JSON is UI_JSON_INVALID with the parser's line") {
    const ui_diagnostic diagnostic = importer_problem("{\n\"format\": \"conjure.ui\",\n\"version\": }");
    CHECK(diagnostic.code == "UI_JSON_INVALID");
    CHECK(diagnostic.line == 3);
}

TEST_CASE("importer - the header is checked before anything else") {
    CHECK(importer_problem(R"({"format": "conjure.ui_registry", "version": 1})").code == "UI_SCHEMA");
    const ui_diagnostic newer = importer_problem(R"({"format": "conjure.ui", "version": 2, "kind": "LATER"})");
    CHECK(newer.code == "UI_UNSUPPORTED_VERSION");
    CHECK(newer.pointer == "/version");
    CHECK(importer_problem(R"({"format": "conjure.ui", "version": 0})").code == "UI_SCHEMA");
    CHECK(importer_problem("[1, 2]").code == "UI_SCHEMA");
}

TEST_CASE("importer - ids stay below their next id and names are names") {
    CHECK(importer_problem(importer_document(R"(, "nextNodeId": 1)")).code == "UI_SCHEMA");
    std::string text = importer_document();
    text.replace(text.find(R"("nextNodeId": 4)"), 15, R"("nextNodeId": 1)");
    const ui_diagnostic below = importer_problem(text);
    CHECK(below.code == "UI_ID_INVALID");
    CHECK(below.pointer == "/root/id");
    CHECK(below.message.find("no id is free") != std::string::npos);

    text = importer_document();
    text.replace(text.find(R"("nextMemberId": 4)"), 17, R"("nextMemberId": 16777217)");
    CHECK(importer_problem(text).code == "UI_ID_RANGE");

    CHECK(importer_problem(importer_document({}, R"(, "name": "9lives")")).code == "UI_NAME_INVALID");
    CHECK(importer_problem(importer_document({}, R"(, "name": "Title")")).code == "UI_DUPLICATE_NAME");
    CHECK(importer_problem(importer_document({}, R"(, "name": "Menu")")).code == "UI_DUPLICATE_NAME");
    text = importer_document();
    text.replace(text.find(R"("name": "Closed")"), 16, R"("name": "Menu")");
    CHECK(importer_problem(text).code == "UI_MEMBER_RESERVED_NAME");
}

TEST_CASE("importer - members take a typed default, a direction and a STRING capacity") {
    const auto with_property = [](std::string_view property) {
        std::string text = importer_document();
        const std::string_view title = R"({"id": 1, "name": "Title", "kind": "STRING", "default": "Menu"})";
        text.replace(text.find(title), title.size(), property);
        return text;
    };
    CHECK(importer_problem(with_property(R"({"id": 1, "name": "Title", "kind": "STRING"})")).code == "UI_SCHEMA");
    CHECK(importer_problem(with_property(R"({"id": 1, "name": "Title", "kind": "INT", "default": 1.5})")).code ==
          "UI_SCHEMA");
    CHECK(importer_problem(with_property(R"({"id": 1, "name": "Title", "kind": "INT", "default": 3000000000})"))
            .code == "UI_SCHEMA");
    CHECK(importer_problem(with_property(R"({"id": 1, "name": "Title", "kind": "COLOUR", "default": [1, 1, 1]})"))
            .code == "UI_SCHEMA");
    CHECK(importer_problem(with_property(R"({"id": 1, "name": "Title", "kind": "ASSET", "default": "ui/x.png"})"))
            .code == "UI_ASSET_PATH_INVALID");
    CHECK(importer_problem(with_property(R"({"id": 1, "name": "Title", "kind": "STRING", "default": "abc",)"
                                         R"( "maxBytes": 2})")).code == "UI_SCHEMA");
    CHECK(importer_problem(with_property(R"({"id": 1, "name": "Title", "kind": "BOOL", "default": true,)"
                                         R"( "maxBytes": 2})")).code == "UI_SCHEMA");
    CHECK(importer_problem(with_property(R"({"id": 1, "name": "Title", "kind": "BOOL", "default": true,)"
                                         R"( "direction": "both"})")).code == "UI_SCHEMA");
    CHECK(importer_problem(with_property(R"({"id": 1, "name": "Title", "kind": "WORD", "default": 1})")).code ==
          "UI_SCHEMA");
    CHECK(importer_problem(with_property(R"({"id": 1, "name": "Title", "kind": "BOOL", "default": true,)"
                                         R"( "colour": 1})")).code == "UI_SCHEMA");
}

TEST_CASE("importer - node members belong to their type") {
    CHECK(importer_problem(importer_document({}, R"(, "text": "x")")).code == "UI_SCHEMA");
    CHECK(importer_problem(importer_document({}, R"(, "children": [{"id": 2, "type": "label", "children": []}])"))
            .code == "UI_SCHEMA");
    CHECK(importer_problem(importer_document({}, R"(, "children": [{"id": 2, "type": "label", "size": 0}])")).code ==
          "UI_SCHEMA");
    CHECK(importer_problem(importer_document({}, R"(, "children": [{"id": 2}])")).code == "UI_SCHEMA");
    CHECK(importer_problem(importer_document({}, R"(, "visible": 1)")).code == "UI_SCHEMA");
    CHECK(importer_problem(importer_document({}, R"(, "children": [{"id": 2, "type": "image", "image": "x"}])"))
            .code == "UI_ASSET_PATH_INVALID");
}

TEST_CASE("importer - anchors place an axis as a point or a stretch") {
    const auto layout_problem = [](std::string_view layout) {
        return importer_problem(importer_document({}, std::string(R"(, "layout": )") + std::string(layout)));
    };
    CHECK(layout_problem(R"({"x": {"position": 4}})").code == "UI_SCHEMA");
    CHECK(layout_problem(R"({"x": {"anchor": 2}})").code == "UI_LAYOUT_INVALID");
    CHECK(layout_problem(R"({"x": {"anchor": [0.5, 0.5]}})").code == "UI_LAYOUT_INVALID");
    CHECK(layout_problem(R"({"x": {"anchor": [0, 1], "position": 3}})").code == "UI_LAYOUT_INVALID");
    CHECK(layout_problem(R"({"x": {"anchor": 0, "insets": [1, 1]}})").code == "UI_LAYOUT_INVALID");
    CHECK(layout_problem(R"({"x": {"anchor": [0, 1], "size": {"mode": "FIT"}}})").code == "UI_LAYOUT_INVALID");
    const ui_diagnostic fill = layout_problem(R"({"x": {"anchor": 0, "size": {"mode": "FILL"}}})");
    CHECK(fill.code == "UI_LAYOUT_INVALID");
    CHECK(fill.pointer == "/root/layout/x/size/mode");
    CHECK(layout_problem(R"({"x": {"anchor": 0, "size": {"mode": "FIXED"}}})").code == "UI_SCHEMA");
    CHECK(layout_problem(R"({"x": {"anchor": 0, "size": {"value": 3}}})").code == "UI_LAYOUT_INVALID");
    CHECK(layout_problem(R"({"x": {"anchor": 0, "size": {"min": 5, "max": 4}}})").code == "UI_LAYOUT_INVALID");
    CHECK(layout_problem(R"({"x": {"anchor": 0, "size": {"min": -1}}})").code == "UI_LAYOUT_INVALID");
    CHECK(layout_problem(R"({"pivot": [0.5, 2]})").code == "UI_LAYOUT_INVALID");
    CHECK(layout_problem(R"({"x": {"anchor": 0, "align": "START"}})").code == "UI_LAYOUT_INVALID");

    const ui_program stretch = importer_program(importer_document({}, R"(, "layout": {"y": {"anchor": [0.25, 0.75],)"
                                                                      R"( "insets": [2, 3], "size": {"min": 10}}})"));
    const axis_placement &axis = stretch.nodes[0].y;
    CHECK(axis.placement == axis_placement::mode::STRETCH);
    CHECK(axis.anchor == 0.25f);
    CHECK(axis.anchorEnd == 0.75f);
    CHECK(axis.insetStart == 2.0f);
    CHECK(axis.insetEnd == 3.0f);
    CHECK(axis.sizeMin == 10.0f);
}

TEST_CASE("importer - routes emit declared events from buttons") {
    const std::string button = R"(, "children": [{"id": 2, "type": "button"}, {"id": 3, "type": "label"}])";
    const auto route_problem = [&button](std::string_view route) {
        return importer_problem(importer_document(std::string(R"(, "routes": [)") + std::string(route) + "]", button));
    };
    CHECK(route_problem(R"({"node": 2, "on": "clicked", "do": [{"do": "emit", "event": "Opened"}]})").code ==
          "UI_UNKNOWN_EVENT");
    CHECK(route_problem(R"({"node": 2, "on": "clicked", "do": [{"do": "emit", "event": "Title"}]})").code ==
          "UI_UNKNOWN_EVENT");
    CHECK(route_problem(R"({"node": 3, "on": "clicked", "do": [{"do": "emit", "event": "Closed"}]})").code ==
          "UI_ROUTE_INVALID");
    CHECK(route_problem(R"({"node": 9, "on": "clicked", "do": [{"do": "emit", "event": "Closed"}]})").code ==
          "UI_UNKNOWN_NODE");
    CHECK(route_problem(R"({"node": 2, "on": "clicked", "do": [{"do": "dance"}]})").code == "UI_SCHEMA");
    CHECK(route_problem(R"({"node": 2, "on": "clicked"})").code == "UI_SCHEMA");
    CHECK(route_problem(R"({"node": 2, "on": "clicked", "do": [{"do": "emit"}]})").code == "UI_SCHEMA");
    CHECK(route_problem(R"({"node": "2", "on": "clicked", "do": [{"do": "emit", "event": "Closed"}]})").code ==
          "UI_SCHEMA");
    CHECK(route_problem(R"({"node": 2, "on": "clicked", "do": [{"do": "emit", "event": "Closed"}], "notes": [1]})")
            .code == "UI_SCHEMA");

    const ui_program program = importer_program(importer_document(
      R"(, "routes": [{"node": 2, "on": "clicked", "do": [{"do": "emit", "event": "Closed"},)"
      R"( {"do": "emit", "event": "Closed"}], "notes": "twice"}])",
      button
    ));
    REQUIRE(program.routes.size() == 1);
    CHECK(program.routes[0].node == 1);
    CHECK(program.routes[0].actions.size() == 2);
}

TEST_CASE("importer - the forbidden corpus admits the slider and refuses the remaining forms") {
    usize files = 0;
    for (const std::filesystem::directory_entry &entry :
         std::filesystem::directory_iterator(std::string(CONJURE_UI_TEST_DATA_DIR) + "/forbidden")) {
        const std::string name = entry.path().filename().string();
        CAPTURE(name);
        if (name == "node_type_slider.ui.json") {
            const auto program = importer_program(read_fixture("forbidden/" + name));
            REQUIRE(program.nodes.size() == 3);
            REQUIRE(program.nodes[2].slider.has_value());
            CHECK(program.nodes[2].slider->step == 0.0f);
            CHECK(program.nodes[2].slider->keyStep == 0.05f);
            ++files;
            continue;
        }
        const std::vector<ui_diagnostic> diagnostics = importer_problems(read_fixture("forbidden/" + name));
        REQUIRE(diagnostics.size() == 1);
        CHECK(diagnostics[0].code == "UI_NOT_YET_SUPPORTED");
        CHECK(diagnostics[0].message.find("not supported in this version of the engine") != std::string::npos);
        CHECK(diagnostics[0].line > 0);
        ++files;
    }
    CHECK(files >= 20);
}

TEST_CASE("importer - an asset path no asset has is UI_ASSET_NOT_FOUND at its pointer and line") {
    ui_import_fixture fixture;
    std::vector<ui_diagnostic> diagnostics = {};
    core::result<parsed_document> parsed = parse_document(
      importer_document({}, R"(, "children": [
{"id": 2, "type": "image", "image": "assets://ui/missing.png"},
{"id": 3, "type": "image", "image": "assets://ui/bar.png"}])"),
      "",
      diagnostics
    );
    REQUIRE(parsed.has_value());
    const asset_resolver resolver = [](std::string_view path) -> std::optional<core::uuid> {
        if (path == "assets://ui/bar.png") {
            return BAR_ID;
        }
        return std::nullopt;
    };
    const core::result<ui_program> resolved = resolve_document(
      std::move(parsed).value(),
      resolver,
      "assets://ui/menu.ui.json",
      diagnostics
    );
    CONJURE_CHECK_ERROR(resolved, ui_error::DOCUMENT_INVALID);
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics[0].code == "UI_ASSET_NOT_FOUND");
    CHECK(diagnostics[0].file == "assets://ui/menu.ui.json");
    CHECK(diagnostics[0].pointer == "/root/children/0/image");
    CHECK(diagnostics[0].line == 6);

    // Through the importer, the failure names the file and the line.
    fixture.write("ui/menu.ui.json", importer_document({}, R"(, "children": [
{"id": 2, "type": "image", "image": "assets://ui/missing.png"}])"));
    const core::result<assets::import_output> imported = fixture.import("ui/menu.ui.json");
    CONJURE_CHECK_ERROR(imported, ui_error::DOCUMENT_INVALID);
    CHECK(imported.get_error().message().find("assets://ui/menu.ui.json:6: UI_ASSET_NOT_FOUND") != std::string::npos);
}

TEST_CASE("importer - slider bounds and two way writes are validated before cooking") {
    const auto source = [](std::string_view attributes, std::string_view direction = "shared",
                          std::string_view kind = "FLOAT") {
        return std::format(R"({{"format":"conjure.ui","version":1,"kind":"SCREEN","nextNodeId":3,
"nextMemberId":2,"contract":{{"name":"Mixer","properties":[
{{"id":1,"name":"Volume","kind":"{}","default":0,"direction":"{}"}}]}},
"root":{{"id":1,"type":"panel","children":[{{"id":2,"type":"slider",{}}}]}},
"bindings":[{{"node":2,"prop":"value","mode":"TWO_WAY","source":"Volume"}}]}})", kind, direction, attributes);
    };
    CHECK(importer_problem(source(R"("min":1,"max":1)")).pointer == "/root/children/0/max");
    CHECK(importer_problem(source(R"("step":-1)")).pointer == "/root/children/0/step");
    CHECK(importer_problem(source(R"("keyStep":0)")).pointer == "/root/children/0/keyStep");
    CHECK(importer_problem(source(R"("step":0)", "in")).code == "UI_WRITE_TO_INPUT");
    CHECK(importer_problem(source(R"("step":0)", "shared", "INT")).code == "UI_KIND_MISMATCH");
    const auto program = importer_program(source(R"("step":0.1,"keyStep":0.2)", "out"));
    REQUIRE(program.bindings.size() == 1);
    CHECK(program.bindings[0].twoWay);
    REQUIRE(program.nodes.size() == 2);
    REQUIRE(program.nodes[1].slider.has_value());
    CHECK(program.nodes[1].slider->keyStep == 0.2f);
    CONJURE_REQUIRE_OK(decode_program(encode_program(program)));
    auto damaged = program;
    damaged.contract.properties[0].direction = program_direction::INPUT;
    CONJURE_CHECK_ERROR(decode_program(encode_program(damaged)), ui_error::DOCUMENT_INVALID);
    damaged = program;
    damaged.nodes[1].slider->maximum = damaged.nodes[1].slider->minimum;
    CONJURE_CHECK_ERROR(decode_program(encode_program(damaged)), ui_error::DOCUMENT_INVALID);
}

TEST_CASE("importer - slider dimensions survive cooking independently of the contract") {
    const auto source = importer_document({}, R"(, "children":[
{"id":2,"type":"slider","knobWidth":14.5,"trackHeight":28},
{"id":3,"type":"slider","trackHeight":12.25}])");
    const auto program = importer_program(source);
    const auto decoded = decode_program(encode_program(program));
    CONJURE_REQUIRE_OK(decoded);
    CHECK(decoded.value() == program);
    REQUIRE(program.nodes.size() == 3);
    REQUIRE(program.nodes[1].slider.has_value());
    REQUIRE(program.nodes[2].slider.has_value());
    CHECK(program.nodes[1].slider->knobWidth == 14.5f);
    CHECK(program.nodes[1].slider->trackHeight == 28.0f);
    CHECK_FALSE(program.nodes[2].slider->knobWidth.has_value());
    CHECK(program.nodes[2].slider->trackHeight == 12.25f);
    CHECK(program.contract.hash == importer_program(importer_document()).contract.hash);
}

TEST_CASE("importer - the slider size format invalidates old cooked UI documents") {
    ui_import_fixture fixture = {};
    const auto *type = fixture.types.find(UI_DOCUMENT_TYPE_NAME);
    const auto *importer = fixture.importers.find_for_path("assets://ui/menu.ui.json");
    REQUIRE(type != nullptr);
    REQUIRE(importer != nullptr);
    CHECK(type->version > 3);
    CHECK(importer->version() > 2);
    auto old = encode_program(importer_program(importer_document()));
    old[4] = std::byte{3};
    CONJURE_CHECK_ERROR(decode_program(old), ui_error::DOCUMENT_INVALID);
}

TEST_CASE("importer - corrupt cooked slider dimensions are refused") {
    auto program = importer_program(importer_document({}, R"(, "children":[{"id":2,"type":"slider"}])"));
    REQUIRE(program.nodes.size() == 2);
    auto &slider = program.nodes[1].slider;
    REQUIRE(slider.has_value());
    for (const f32 bad : {0.0f, -1.0f, std::numeric_limits<f32>::infinity(), std::numeric_limits<f32>::quiet_NaN()}) {
        slider->knobWidth = bad;
        CONJURE_CHECK_ERROR(decode_program(encode_program(program)), ui_error::DOCUMENT_INVALID);
        slider->knobWidth.reset();
        slider->trackHeight = bad;
        CONJURE_CHECK_ERROR(decode_program(encode_program(program)), ui_error::DOCUMENT_INVALID);
        slider->trackHeight.reset();
    }
}

TEST_CASE("importer - invalid knob widths name the slider and property") {
    for (const auto *value : {"0", "-1", "1e100", "1e-100", R"("14")"}) {
        const auto source = importer_document({}, std::format(
          R"(, "children":[{{"id":2,"type":"slider","name":"Music","knobWidth":{}}}])", value
        ));
        const auto problem = importer_problem(source);
        CHECK(problem.code == "UI_SCHEMA");
        CHECK(problem.pointer == "/root/children/0/knobWidth");
        CHECK(problem.message.find("Music") != std::string::npos);
        CHECK(problem.message.find("knobWidth") != std::string::npos);
    }
}

TEST_CASE("importer - invalid track heights name an unnamed slider by its id") {
    for (const auto *value : {"0", "-2", "1e100", "false"}) {
        const auto source = importer_document({}, std::format(
          R"(, "children":[{{"id":3,"type":"slider","trackHeight":{}}}])", value
        ));
        const auto problem = importer_problem(source);
        CHECK(problem.code == "UI_SCHEMA");
        CHECK(problem.pointer == "/root/children/0/trackHeight");
        CHECK(problem.message.find("3") != std::string::npos);
        CHECK(problem.message.find("trackHeight") != std::string::npos);
    }
}

TEST_CASE("importer - the unfilled track keeps its own linear channels through cooking") {
    const auto program = importer_program(importer_document({}, R"(, "children":[
{"id":2,"type":"slider","colour":[1,0,0,1],"trackColour":[0.25,0.5,1.25,0.75],"trackHeight":28},
{"id":3,"type":"slider"}])"));
    const auto bytes = encode_program(program);
    const auto decoded = decode_program(bytes);
    CONJURE_REQUIRE_OK(decoded);
    CHECK(decoded.value() == program);
    REQUIRE(decoded.value().nodes.size() == 3);
    const auto &music = decoded.value().nodes[1];
    REQUIRE(music.slider.has_value());
    REQUIRE(music.slider->trackColour.has_value());
    const std::array<f32, 4> channels = {0.25f, 0.5f, 1.25f, 0.75f};
    CHECK(*music.slider->trackColour == channels);
    CHECK(music.colour[0] == 1.0f);
    REQUIRE(decoded.value().nodes[2].slider.has_value());
    CHECK_FALSE(decoded.value().nodes[2].slider->trackColour.has_value());
    auto grey = program;
    grey.nodes[1].slider->trackColour.reset();
    CHECK(bytes.size() == encode_program(grey).size() + 4 * sizeof(f32));
}

TEST_CASE("importer - a bad track colour names the slider and accepts only the colour array form") {
    for (const auto *value : {R"("#2c3270")", "[1,0,0]", "[1,0,0,1,1]", "[1,0,true,1]", "[0,0,1,1e100]"}) {
        const auto source = importer_document({}, std::format(
          R"(, "children":[{{"id":2,"type":"slider","name":"Music","trackColour":{}}}])", value
        ));
        const auto problem = importer_problem(source);
        CHECK(problem.code == "UI_SCHEMA");
        CHECK(problem.pointer == "/root/children/0/trackColour");
        CHECK(problem.message.find("Music") != std::string::npos);
        CHECK(problem.message.find("trackColour") != std::string::npos);
    }
    const auto button = importer_document({}, R"(, "children":[{"id":2,"type":"button","trackColour":[0,0,1,1]}])");
    CHECK(importer_problem(button).pointer == "/root/children/0/trackColour");
}

TEST_CASE("importer - a nonfinite cooked slider track channel refuses the document") {
    auto program = importer_program(importer_document(
      {}, R"(, "children":[{"id":2,"type":"slider","trackColour":[0,0,0,1]}])"
    ));
    REQUIRE(program.nodes.size() == 2);
    REQUIRE(program.nodes[1].slider.has_value());
    auto &colour = program.nodes[1].slider->trackColour;
    REQUIRE(colour.has_value());
    for (auto &channel : *colour) {
        channel = std::numeric_limits<f32>::quiet_NaN();
        CONJURE_CHECK_ERROR(decode_program(encode_program(program)), ui_error::DOCUMENT_INVALID);
        channel = std::numeric_limits<f32>::infinity();
        CONJURE_CHECK_ERROR(decode_program(encode_program(program)), ui_error::DOCUMENT_INVALID);
        channel = 0.0f;
    }
}

TEST_CASE("importer - authored slider bar colour survives cooking and invalid states and routes do not") {
    const auto program = importer_program(importer_document(
      R"(, "routes":[{"node":2,"on":"value_changed","do":[{"do":"emit","event":"Closed"}]}])",
      R"(, "children":[{"id":2,"type":"slider","states":{"focused":{"fill":"#ff0000"}}}])"
    ));
    const auto decoded = decode_program(encode_program(program));
    CONJURE_REQUIRE_OK(decoded);
    REQUIRE(decoded.value().nodes[1].looks.size() == 1);
    const auto &look = decoded.value().nodes[1].looks.front();
    REQUIRE(look.fill.has_value());
    CHECK((*look.fill)[0] == 1.0f);
    CHECK((*look.fill)[1] == 0.0f);
    const auto rejected = [&program](auto change) {
        auto copy = program;
        change(copy);
        CONJURE_CHECK_ERROR(decode_program(encode_program(copy)), ui_error::DOCUMENT_INVALID);
    };
    rejected([&](ui_program &copy) { copy.nodes[1].looks.push_back(look); });
    rejected([](ui_program &copy) { copy.nodes[1].looks[0].opacity = 1.1f; });
    rejected([&](ui_program &copy) { copy.nodes[0].looks.push_back(look); });
    rejected([&](ui_program &copy) {
        copy.nodes[0].container.kind = container_kind::STACK;
        copy.nodes[0].looks.push_back(look);
        copy.nodes[0].looks.back().state = control_state::NORMAL;
    });
    REQUIRE(program.routes.size() == 1);
    rejected([](ui_program &copy) { copy.routes[0].trigger = route_trigger::CLICK; });
    rejected([](ui_program &copy) { copy.closeOnBack = true; });
    rejected([](ui_program &copy) { copy.backEvent = static_cast<u16>(copy.contract.first_event()); });
}
