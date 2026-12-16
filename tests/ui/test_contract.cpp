#include "conjure/testing/doctest.h"
#include "ui_test_support.h"

#include "conjure/ui/contract.h"
#include "conjure/ui/ui_document.h"

#include <string>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

namespace {

    // A document whose contract has 'name' and then 'members' (the rest of "contract", "" for none).
    [[nodiscard]] std::string contract_document(std::string_view name, std::string_view members) {
        std::string text = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 2,
"nextMemberId": 100, "contract": {"name": ")";
        text += name;
        text += "\"";
        if (!members.empty()) {
            text += ", ";
            text += members;
        }
        text += R"(}, "root": {"id": 1, "type": "panel"}})";
        return text;
    }

    [[nodiscard]] u64 contract_hash_of(std::string_view name, std::string_view members) {
        std::vector<ui_diagnostic> diagnostics = {};
        const core::result<contract> parsed = parse_ui_contract(contract_document(name, members), "", diagnostics);
        REQUIRE_MESSAGE(parsed.has_value(), (parsed.has_value() ? "" : parsed.get_error().message()));
        return parsed.value().hash;
    }

    constexpr std::string_view CONTRACT_BASE =
      R"("properties": [{"id": 1, "name": "Health", "kind": "INT", "direction": "in", "default": 100},)"
      R"( {"id": 3, "name": "Title", "kind": "STRING", "default": "", "maxBytes": 64}],)"
      R"( "events": [{"id": 2, "name": "Closed"}])";
}

TEST_CASE("contract - members are found by name with their member index") {
    ui_import_fixture fixture;
    const ui_document document = fixture.hud();
    const contract &hud = document.contract();

    const contract_property *health = hud.find_property("Health");
    REQUIRE(health != nullptr);
    CHECK(health->id == 1);
    CHECK(health->kind == value_kind::INT);
    CHECK(health->direction == member_direction::INPUT);
    CHECK(health->index == 0);
    CHECK(health->maxBytes == 0);

    const contract_property *name = hud.find_property("PlayerName");
    REQUIRE(name != nullptr);
    CHECK(name->kind == value_kind::STRING);
    CHECK(name->maxBytes == 32);

    const contract_event *pause = hud.find_event("PauseClicked");
    REQUIRE(pause != nullptr);
    CHECK(pause->index == hud.properties.size());

    CHECK(hud.find_property("PauseClicked") == nullptr);
    CHECK(hud.find_event("Health") == nullptr);
    CHECK(hud.find_property("health") == nullptr);
}

TEST_CASE("contract - a STRING without maxBytes reserves the default capacity") {
    std::vector<ui_diagnostic> diagnostics = {};
    const core::result<contract> parsed = parse_ui_contract(
      contract_document("Plain", R"("properties": [{"id": 1, "name": "Title", "kind": "STRING", "default": ""}])"),
      "",
      diagnostics
    );
    REQUIRE(parsed.has_value());
    CHECK(parsed.value().properties[0].maxBytes == DEFAULT_STRING_CAPACITY);
}

TEST_CASE("contract - the HUD fixture's hash is pinned") {
    // The generated C# facade bakes this value: a change here is a contract change for every game that has one.
    ui_import_fixture fixture;
    CHECK(fixture.hud().contract_hash() == 0x9CE0E54439DDE6A1ull);
}

TEST_CASE("contract - the hash covers the contract's name") {
    CHECK(contract_hash_of("Panel", CONTRACT_BASE) != contract_hash_of("Window", CONTRACT_BASE));
}

TEST_CASE("contract - the hash covers each member's id, name, kind, direction and category") {
    const u64 base = contract_hash_of("Panel", CONTRACT_BASE);
    const auto with = [](std::string_view from, std::string_view to) {
        std::string members(CONTRACT_BASE);
        const usize at = members.find(from);
        REQUIRE(at != std::string::npos);
        members.replace(at, from.size(), to);
        return contract_hash_of("Panel", members);
    };
    CHECK(with(R"("id": 1,)", R"("id": 4,)") != base);
    CHECK(with(R"("name": "Health")", R"("name": "Hp")") != base);
    CHECK(with(R"("kind": "INT")", R"("kind": "FLOAT")") != base);
    CHECK(with(R"("direction": "in")", R"("direction": "out")") != base);
    CHECK(with(R"("name": "Closed")", R"("name": "Opened")") != base);
    // An event and a property of one id and name differ by their category.
    CHECK(contract_hash_of("Panel", R"("properties": [{"id": 1, "name": "Ping", "kind": "BOOL", "default": false}])") !=
          contract_hash_of("Panel", R"("events": [{"id": 1, "name": "Ping"}])"));
}

TEST_CASE("contract - defaults, maxBytes, notes and the order members are written in leave the hash") {
    const u64 base = contract_hash_of("Panel", CONTRACT_BASE);
    CHECK(contract_hash_of("Panel", R"("properties": [{"id": 1, "name": "Health", "kind": "INT", "direction": "in",)"
                                    R"( "default": 5, "notes": "hit points"}, {"id": 3, "name": "Title",)"
                                    R"( "kind": "STRING", "default": "Hello", "maxBytes": 16}],)"
                                    R"( "events": [{"id": 2, "name": "Closed", "payload": []}])") == base);
    const u64 reordered = contract_hash_of(
      "Panel",
      R"("properties": [{"id": 3, "name": "Title", "kind": "STRING", "default": "", "maxBytes": 64},)"
      R"( {"id": 1, "name": "Health", "kind": "INT", "direction": "in", "default": 100}],)"
      R"( "events": [{"id": 2, "name": "Closed"}])"
    );
    CHECK(reordered == base);
}

TEST_CASE("contract - a member is added or removed only with a hash change") {
    const u64 base = contract_hash_of("Panel", CONTRACT_BASE);
    std::string added(CONTRACT_BASE);
    added.replace(added.find("}]"), 2, R"(}, {"id": 9, "name": "Extra", "kind": "BOOL", "default": true}])");
    CHECK(contract_hash_of("Panel", added) != base);
    CHECK(contract_hash_of("Panel", R"("properties": [], "events": [])") == contract_hash_of("Panel", ""));
    CHECK(contract_hash_of("Panel", "") != base);
}
