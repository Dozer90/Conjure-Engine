#include "conjure/testing/doctest.h"
#include "ui_test_support.h"

#include "conjure/ui/handles.h"
#include "conjure/ui/register.h"
#include "conjure/ui/ui_document.h"

#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/enum_flags.h"

#include <cstddef>
#include <string>
#include <vector>

using namespace conjure;
using namespace conjure::ui;
using namespace conjure::ui::testing;

TEST_CASE("register - both types cook only when an export reaches them and have no fallback") {
    ui_import_fixture fixture;
    for (const std::string_view name : {UI_DOCUMENT_TYPE_NAME, UI_REGISTRY_TYPE_NAME}) {
        CAPTURE(name);
        const assets::asset_type_desc *desc = fixture.types.find(name);
        REQUIRE(desc != nullptr);
        CHECK(desc->flags == assets::asset_type_flags::COOK_WHEN_REFERENCED);
        REQUIRE(desc->loader != nullptr);
        const core::result<assets::asset_payload> fallback = desc->loader->create_fallback();
        REQUIRE(fallback.has_value());
        CHECK(assets::payload_as<ui_document>(fallback.value()) == nullptr);
        CHECK(assets::payload_as<registry_asset>(fallback.value()) == nullptr);
    }
    CHECK(fixture.types.find(UI_DOCUMENT_TYPE_NAME)->id == assets::asset_type_traits<ui_document>::id());
    CHECK(fixture.types.find(UI_REGISTRY_TYPE_NAME)->id == assets::asset_type_traits<registry_asset>::id());
}

TEST_CASE("register - the importers claim their extensions, the longest suffix winning") {
    ui_import_fixture fixture;
    const assets::asset_importer *document = fixture.importers.find_for_path("assets://ui/hud.ui.json");
    REQUIRE(document != nullptr);
    CHECK(document->id() == UI_DOCUMENT_IMPORTER_ID);
    const assets::asset_importer *registry = fixture.importers.find_for_path("assets://project.uiregistry.json");
    REQUIRE(registry != nullptr);
    CHECK(registry->id() == UI_REGISTRY_IMPORTER_ID);
    CHECK(fixture.importers.find_for_path("assets://data/plain.json") == nullptr);
}

TEST_CASE("register - the generated code's contracts manifest is a source no pack holds") {
    ui_import_fixture fixture;
    const assets::asset_type_desc *manifest = fixture.types.find(UI_CONTRACTS_TYPE_NAME);
    REQUIRE(manifest != nullptr);
    CHECK(manifest->flags == assets::asset_type_flags::EXCLUDE_FROM_PACK);
    CHECK(manifest->loader == nullptr);
    const assets::asset_importer *importer = fixture.importers.find_for_path("scripts/Generated/UI/ui.contracts.json");
    REQUIRE(importer != nullptr);
    CHECK(importer->id() == UI_CONTRACTS_IMPORTER_ID);
    CHECK(importer->never_packed());
    CHECK(fixture.importers.find_for_path("contracts.json") == nullptr);
    CHECK_FALSE(fixture.importers.find(UI_DOCUMENT_IMPORTER_ID)->never_packed());

    // Its payload tells one text from another and holds none of it. The editor alone reads the file, so a text that is
    // no manifest is no failed import.
    const assets::imported_asset first = fixture.cook("ui.contracts.json", R"({"contracts": ["Hud"]})");
    CHECK(first.type == assets::make_asset_type_id(UI_CONTRACTS_TYPE_NAME));
    const std::string payload(reinterpret_cast<const char *>(first.payload.data()), first.payload.size());
    CHECK(payload.find("Hud") == std::string::npos);
    CHECK(fixture.cook("ui.contracts.json", "<<<<<<< ours").payload != first.payload);
}

TEST_CASE("register - registering twice fails") {
    ui_import_fixture fixture;
    CHECK_FALSE(register_asset_types(fixture.types, fixture.importers).has_value());
}

TEST_CASE("register - only a chosen start screen extends the original cooked bytes") {
    ui_import_fixture fixture;
    const auto old = fixture.cook("project.uiregistry.json", read_fixture("project.uiregistry.json"));
    REQUIRE(old.payload.size() == 12 + 2 * 21 + 3 + 9);
    CHECK(old.payload[4] == std::byte{1});
    const auto hidden = fixture.load<registry_asset>(old.payload);
    CONJURE_REQUIRE_OK(hidden);
    CHECK(hidden->startScreen.empty());

    std::string text = read_fixture("project.uiregistry.json");
    text.insert(text.find('{') + 1, R"("startScreen":"SecondHud",)");
    auto chosen = fixture.cook("project.uiregistry.json", text);
    const auto shown = fixture.load<registry_asset>(chosen.payload);
    CONJURE_REQUIRE_OK(shown);
    CHECK(shown->startScreen == "SecondHud");
    CHECK(shown->instances == hidden->instances);
    chosen.payload.pop_back();
    CONJURE_CHECK_ERROR(fixture.load<registry_asset>(chosen.payload), ui_error::DOCUMENT_INVALID);
}

TEST_CASE("register - a registry with two registrations of one document cooks one dependency and loads both") {
    ui_import_fixture fixture;
    fixture.write("project.uiregistry.json", read_fixture("project.uiregistry.json"));
    const core::result<assets::import_output> imported = fixture.import("project.uiregistry.json");
    REQUIRE(imported.has_value());
    REQUIRE(imported.value().assets.size() == 1);
    const assets::imported_asset &cooked = imported.value().assets[0];
    CHECK(cooked.type == assets::asset_type_traits<registry_asset>::id());
    CHECK(cooked.displayName == "project.uiregistry");
    CHECK(cooked.dependencies == std::vector<assets::asset_id>{HUD_ID});

    const core::result<registry_asset> loaded = fixture.load<registry_asset>(cooked.payload);
    REQUIRE(loaded.has_value());
    const registry_asset &registry = loaded.value();
    REQUIRE(registry.instances.size() == 2);
    CHECK(registry.instances[0] == registry_instance{.name = "Hud", .document = HUD_ID});
    CHECK(registry.instances[1] == registry_instance{.name = "SecondHud", .document = HUD_ID});
    REQUIRE(registry.find("SecondHud") != nullptr);
    CHECK(registry.find("SecondHud")->document == HUD_ID);
    CHECK(registry.find("Missing") == nullptr);
}

TEST_CASE("register - a registration naming no asset fails the import with its file, pointer and line") {
    ui_import_fixture fixture;
    fixture.write("project.uiregistry.json", R"({
  "format": "conjure.ui_registry",
  "version": 1,
  "instances": [
    {"name": "Hud", "asset": "assets://ui/gameplay_hud.ui.json"},
    {"name": "Menu",
     "asset": "assets://ui/menu.ui.json"},
    {"name": "Pause", "asset": "assets://ui/pause.ui.json"}
  ]
}
)");
    const core::result<assets::import_output> imported = fixture.import("project.uiregistry.json");
    CONJURE_CHECK_ERROR(imported, ui_error::DOCUMENT_INVALID);
    CHECK(imported.get_error().message().find(
            "assets://project.uiregistry.json:7: UI_ASSET_NOT_FOUND at '/instances/1/asset'"
          ) != std::string::npos);
    CHECK(imported.get_error().message().find(
            "assets://project.uiregistry.json:8: UI_ASSET_NOT_FOUND at '/instances/2/asset'"
          ) != std::string::npos);
}

TEST_CASE("register - a registry with a schema problem fails the import naming its file") {
    ui_import_fixture fixture;
    fixture.write("project.uiregistry.json", R"({"format": "conjure.ui_registry", "version": 1, "instances": [
  {"name": "class", "asset": "assets://ui/gameplay_hud.ui.json"}]})");
    const core::result<assets::import_output> imported = fixture.import("project.uiregistry.json");
    CONJURE_CHECK_ERROR(imported, ui_error::DOCUMENT_INVALID);
    CHECK(imported.get_error().message().find("assets://project.uiregistry.json:2: UI_REGISTRATION_NAME_INVALID") !=
          std::string::npos);
}

TEST_CASE("register - a cooked registry that is damaged fails to load") {
    ui_import_fixture fixture;
    fixture.write("project.uiregistry.json", read_fixture("project.uiregistry.json"));
    const core::result<assets::import_output> imported = fixture.import("project.uiregistry.json");
    REQUIRE(imported.has_value());
    std::vector<std::byte> payload = imported.value().assets[0].payload;
    payload.pop_back();
    CONJURE_CHECK_ERROR(fixture.load<registry_asset>(payload), ui_error::DOCUMENT_INVALID);
    CONJURE_CHECK_ERROR(fixture.load<registry_asset>(bytes_of("CUIR")), ui_error::DOCUMENT_INVALID);
}
