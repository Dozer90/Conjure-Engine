#include "conjure/testing/doctest.h"
#include "ui_test_support.h"

#include "conjure/ui/contract.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/store.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/value.h"

#include "conjure/assets/asset_types.h"

#include <cstddef>
#include <string>
#include <vector>

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

TEST_CASE("ui_document - the asset type is declared under its schema name") {
    CHECK(assets::asset_type_traits<ui_document>::NAME == "conjure.ui.document");
    CHECK(UI_DOCUMENT_FORMAT == "conjure.ui");
    CHECK(UI_DOCUMENT_VERSION == 1);
    CHECK(UI_DOCUMENT_EXTENSION == ".ui.json");
}

TEST_CASE("ui_document - a loaded document has its contract, member layouts and text nodes") {
    ui_import_fixture fixture;
    const ui_document document = fixture.hud();

    CHECK(document.id() == HUD_ID);
    REQUIRE(document.program() != nullptr);
    const contract &hud = document.contract();
    CHECK(hud.name == "GameplayHud");
    REQUIRE(hud.properties.size() == 7);
    REQUIRE(hud.events.size() == 1);
    CHECK(document.contract_hash() == hud.hash);

    // Properties in member-id order take the first indices, events the next.
    const char *const names[] = {"Health", "MaxHealth", "PlayerName", "ShowHint", "Tint", "Portrait", "Speed"};
    for (usize index = 0; index < hud.properties.size(); ++index) {
        CHECK(hud.properties[index].name == names[index]);
        CHECK(hud.properties[index].index == index);
    }
    CHECK(hud.events[0].name == "PauseClicked");
    CHECK(hud.events[0].id == 5);
    CHECK(hud.events[0].index == 7);

    const std::span<const member_layout> members = document.members();
    REQUIRE(members.size() == 7);
    CHECK(members[0].defaultValue.as_int() == 100);
    CHECK(members[0].direction == member_direction::INPUT);
    CHECK(members[2].defaultValue.as_string() == "Player");
    CHECK(members[2].capacity == 32);
    CHECK(members[3].defaultValue.as_bool() == false);
    CHECK(members[3].direction == member_direction::SHARED);
    CHECK(members[4].defaultValue.as_colour() == math::vec4(1.0f, 1.0f, 1.0f, 1.0f));
    CHECK(members[4].direction == member_direction::OUTPUT);
    CHECK(members[5].defaultValue.as_asset() == PORTRAIT_ID);
    CHECK(members[6].defaultValue.as_float() == 1.5f);

    const std::span<const text_node> textNodes = document.text_nodes();
    REQUIRE(textNodes.size() == 2);
    CHECK(
      textNodes[0] == text_node{.nodeId = 2, .name = "HealthLabel", .source = text_family_source::NONE, .family = {}}
    );
    CHECK(
      textNodes[1] == text_node{.nodeId = 5, .name = "Hint", .source = text_family_source::LITERAL, .family = FONT_ID}
    );
}

TEST_CASE("ui_document - the cooked document depends on every asset it names, sorted and once") {
    ui_import_fixture fixture;
    const assets::imported_asset cooked = fixture.cook("gameplay_hud.ui.json", read_fixture("gameplay_hud.ui.json"));
    CHECK(cooked.subPath.empty());
    CHECK(cooked.displayName == "GameplayHud");
    CHECK(cooked.type == assets::asset_type_traits<ui_document>::id());
    CHECK(cooked.dependencies == std::vector<assets::asset_id>{BAR_ID, PORTRAIT_ID, FONT_ID});
}

TEST_CASE("ui_document - copies share the program and its string defaults outlive the original") {
    ui_import_fixture fixture;
    ui_document copy = {};
    {
        const ui_document original = fixture.hud();
        copy = original;
        CHECK(copy.program() == original.program());
    }
    CHECK(copy.members()[2].defaultValue.as_string() == "Player");
    CHECK(ui_document().program() == nullptr);
}

TEST_CASE("ui_document - a payload that is not a cooked document fails to load") {
    ui_import_fixture fixture;
    const assets::imported_asset cooked = fixture.cook("gameplay_hud.ui.json", read_fixture("gameplay_hud.ui.json"));

    CONJURE_CHECK_ERROR(ui_document::from_payload({}, bytes_of("not a program")), ui_error::DOCUMENT_INVALID);
    CONJURE_CHECK_ERROR(ui_document::from_payload({}, {}), ui_error::DOCUMENT_INVALID);

    std::vector<std::byte> truncated(cooked.payload.begin(), cooked.payload.end() - 1);
    CONJURE_CHECK_ERROR(ui_document::from_payload({}, truncated), ui_error::DOCUMENT_INVALID);

    std::vector<std::byte> trailing = cooked.payload;
    trailing.push_back(std::byte{0});
    CONJURE_CHECK_ERROR(ui_document::from_payload({}, trailing), ui_error::DOCUMENT_INVALID);

    std::vector<std::byte> newer = cooked.payload;
    REQUIRE(newer.size() > 4);
    (&CONJURE_REQUIRE_NOT_NULL(newer.data()))[4] = std::byte{0xFF};
    CONJURE_CHECK_ERROR(ui_document::from_payload({}, newer), ui_error::DOCUMENT_INVALID);

    // The loader has no fallback: a failed document creates no instance.
    CONJURE_CHECK_ERROR(fixture.load<ui_document>(truncated), ui_error::DOCUMENT_INVALID);
}

TEST_CASE("ui_document - parse_ui_contract reads the contract the loaded document has") {
    ui_import_fixture fixture;
    const ui_document document = fixture.hud();
    std::vector<ui_diagnostic> diagnostics = {};
    const core::result<contract> parsed = parse_ui_contract(
      read_fixture("gameplay_hud.ui.json"),
      "assets://ui/gameplay_hud.ui.json",
      diagnostics
    );
    REQUIRE(parsed.has_value());
    CHECK(diagnostics.empty());
    CHECK(parsed.value() == document.contract());
}

TEST_CASE("ui_document - parse_ui_contract reports every problem of the document with its file") {
    std::vector<ui_diagnostic> diagnostics = {};
    const std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 2,
"nextMemberId": 2, "contract": {"name": "Broken", "properties": [{"id": 1, "name": "class", "kind": "INT",
"default": 0}]}, "root": {"id": 1, "type": "panel", "style": {}}})";
    const core::result<contract> parsed = parse_ui_contract(text, "assets://ui/broken.ui.json", diagnostics);
    CONJURE_CHECK_ERROR(parsed, ui_error::DOCUMENT_INVALID);
    REQUIRE(diagnostics.size() == 2);
    CHECK(diagnostics[0].code == "UI_NAME_INVALID");
    CHECK(diagnostics[0].file == "assets://ui/broken.ui.json");
    CHECK(diagnostics[0].pointer == "/contract/properties/0/name");
    CHECK(diagnostics[0].line == 2);
    CHECK(diagnostics[1].code == "UI_NOT_YET_SUPPORTED");
    CHECK(diagnostics[1].pointer == "/root/style");
    CHECK(diagnostics[1].line == 3);
    CHECK(parsed.get_error().message().find("assets://ui/broken.ui.json:3: UI_NOT_YET_SUPPORTED") != std::string::npos);
}

TEST_CASE("ui_document - read_text_nodes reads a cooked document's text nodes without loading it") {
    ui_import_fixture fixture;
    const assets::imported_asset cooked = fixture.cook("gameplay_hud.ui.json", read_fixture("gameplay_hud.ui.json"));
    const core::result<std::vector<text_node>> nodes = read_text_nodes(cooked.payload);
    REQUIRE(nodes.has_value());
    const ui_document document = fixture.hud();
    CHECK(nodes.value() == std::vector<text_node>(document.text_nodes().begin(), document.text_nodes().end()));
    REQUIRE(nodes.value().size() == 2);
    CHECK(nodes.value()[0].name == "HealthLabel");
    CHECK(nodes.value()[1].name == "Hint");
    CONJURE_CHECK_ERROR(read_text_nodes(bytes_of("{}")), ui_error::DOCUMENT_INVALID);
}
