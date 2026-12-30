#include "conjure/testing/doctest.h"

#include "conjure/core/error.h"
#include "conjure/ui/ui_registry.h"

#include <string>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::ui;

namespace {

    constexpr std::string_view REGISTRY_TEST_TWO_HUDS = R"({
  "format": "conjure.ui_registry",
  "version": 1,
  "instances": [
    { "name": "Gameplay", "asset": "assets://ui/gameplay_hud.ui.json", "create": "STARTUP" },
    { "name": "PlayerTwoHud", "asset": "assets://ui/gameplay_hud.ui.json" }
  ]
}
)";

    std::string registry_test_document(std::string_view instances) {
        const std::string_view head = R"({"format": "conjure.ui_registry", "version": 1, "instances": [)";
        return std::string(head) + std::string(instances) + "]}";
    }

    std::vector<ui_diagnostic> registry_test_fail(std::string_view json) {
        std::vector<ui_diagnostic> diagnostics = {};
        const core::result<registry_document> parsed = parse_registry_document(json, diagnostics);
        CHECK(testing::has_error(parsed, ui_error::DOCUMENT_INVALID));
        CHECK_FALSE(diagnostics.empty());
        return diagnostics;
    }
}

TEST_SUITE("ui/ui_registry") {

    TEST_CASE("ui_registry - reads STARTUP entries in file order, one document under two names") {
        std::vector<ui_diagnostic> diagnostics = {};
        const core::result<registry_document> parsed = parse_registry_document(REGISTRY_TEST_TWO_HUDS, diagnostics);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(diagnostics.empty());
        const registry_document &document = parsed.value();
        REQUIRE(document.instances.size() == 2);
        CHECK(document.instances[0].name == "Gameplay");
        CHECK(document.instances[0].asset == "assets://ui/gameplay_hud.ui.json");
        CHECK(document.instances[0].create == registry_create::STARTUP);
        CHECK(document.instances[1].name == "PlayerTwoHud");
        CHECK(document.instances[1].asset == document.instances[0].asset);
        CHECK(document.instances[1].create == registry_create::STARTUP);
        CHECK(document.find("PlayerTwoHud") == &document.instances[1]);
        CHECK(document.find("Missing") == nullptr);
    }

    TEST_CASE("ui_registry - a start name survives a round trip even when its screen is missing") {
        std::vector<ui_diagnostic> diagnostics = {};
        registry_document document = {};
        document.startScreen = "Inventory";
        const auto parsed = parse_registry_document(write_registry_document(document), diagnostics);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value() == document);
        CHECK(diagnostics.empty());
    }

    TEST_CASE("ui_registry - an empty registry is valid") {
        std::vector<ui_diagnostic> diagnostics = {};
        const core::result<registry_document> parsed = parse_registry_document(registry_test_document(""), diagnostics);
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().instances.empty());
    }

    TEST_CASE("ui_registry - the canonical text reads back equal and writes the same bytes") {
        std::vector<ui_diagnostic> diagnostics = {};
        const core::result<registry_document> parsed = parse_registry_document(REGISTRY_TEST_TWO_HUDS, diagnostics);
        CONJURE_REQUIRE_OK(parsed);
        const std::string text = write_registry_document(parsed.value());
        CHECK(text ==
              "{\n"
              "  \"format\": \"conjure.ui_registry\",\n"
              "  \"version\": 1,\n"
              "  \"instances\": [\n"
              "    {\n"
              "      \"name\": \"Gameplay\",\n"
              "      \"asset\": \"assets://ui/gameplay_hud.ui.json\",\n"
              "      \"create\": \"STARTUP\"\n"
              "    },\n"
              "    {\n"
              "      \"name\": \"PlayerTwoHud\",\n"
              "      \"asset\": \"assets://ui/gameplay_hud.ui.json\",\n"
              "      \"create\": \"STARTUP\"\n"
              "    }\n"
              "  ]\n"
              "}\n");
        const core::result<registry_document> again = parse_registry_document(text, diagnostics);
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value() == parsed.value());
        CHECK(write_registry_document(again.value()) == text);
        CHECK(write_registry_document({}) ==
              "{\n  \"format\": \"conjure.ui_registry\",\n  \"version\": 1,\n  \"instances\": []\n}\n");
    }

    TEST_CASE("ui_registry - MANUAL creation is not yet supported") {
        const std::vector<ui_diagnostic> diagnostics = registry_test_fail(
          registry_test_document(R"({"name": "Pause", "asset": "assets://ui/pause.ui.json", "create": "MANUAL"})"));
        REQUIRE(diagnostics.size() == 1);
        CHECK(diagnostics[0].code == "UI_NOT_YET_SUPPORTED");
        CHECK(diagnostics[0].pointer == "/instances/0/create");
        CHECK(diagnostics[0].line == 1);
    }

    TEST_CASE("ui_registry - profiles and drag types are not yet supported") {
        const std::vector<ui_diagnostic> diagnostics = registry_test_fail(
          R"({"format": "conjure.ui_registry", "version": 1, "instances": [], "profiles": {}, "dragTypes": []})");
        REQUIRE(diagnostics.size() == 2);
        CHECK(diagnostics[0].code == "UI_NOT_YET_SUPPORTED");
        CHECK(diagnostics[0].pointer == "/profiles");
        CHECK(diagnostics[1].code == "UI_NOT_YET_SUPPORTED");
        CHECK(diagnostics[1].pointer == "/dragTypes");
    }

    TEST_CASE("ui_registry - a name used twice is reported at the second use, with its line") {
        const std::string json = "{\n"
                                 "  \"format\": \"conjure.ui_registry\",\n"
                                 "  \"version\": 1,\n"
                                 "  \"instances\": [\n"
                                 "    {\"name\": \"Hud\", \"asset\": \"assets://ui/a.ui.json\"},\n"
                                 "    {\"name\": \"Other\", \"asset\": \"assets://ui/b.ui.json\"},\n"
                                 "    {\"name\": \"Hud\", \"asset\": \"assets://ui/c.ui.json\"}\n"
                                 "  ]\n"
                                 "}\n";
        const std::vector<ui_diagnostic> diagnostics = registry_test_fail(json);
        REQUIRE(diagnostics.size() == 1);
        CHECK(diagnostics[0].code == "UI_DUPLICATE_NAME");
        CHECK(diagnostics[0].pointer == "/instances/2/name");
        CHECK(diagnostics[0].line == 7);
        CHECK(diagnostics[0].message.find("Hud") != std::string::npos);
    }

    TEST_CASE("ui_registry - a name repeated after an entry refused for another reason is still reported") {
        const std::string json = registry_test_document(
          R"({"name": "Hud", "asset": "not a path"}, {"name": "Hud", "asset": "assets://ui/b.ui.json"})");
        const std::vector<ui_diagnostic> diagnostics = registry_test_fail(json);
        REQUIRE(diagnostics.size() == 2);
        CHECK(diagnostics[0].code == "UI_ASSET_PATH_INVALID");
        CHECK(diagnostics[0].pointer == "/instances/0/asset");
        CHECK(diagnostics[1].code == "UI_DUPLICATE_NAME");
        CHECK(diagnostics[1].pointer == "/instances/1/name");
    }

    TEST_CASE("ui_registry - names Game code cannot use are refused") {
        for (const std::string_view name : {"", "9Lives", "has space", "dash-name", "caf\xC3\xA9", "class", "int"}) {
            CAPTURE(name);
            const std::string entry = std::string(R"({"name": ")") + std::string(name) +
              R"(", "asset": "assets://ui/hud.ui.json"})";
            const std::vector<ui_diagnostic> diagnostics = registry_test_fail(registry_test_document(entry));
            REQUIRE(diagnostics.size() == 1);
            CHECK(diagnostics[0].code == "UI_REGISTRATION_NAME_INVALID");
            CHECK(diagnostics[0].pointer == "/instances/0/name");
        }
        CHECK(is_registration_name("_Hud2"));
        CHECK(is_registration_name("Class"));
        CHECK(is_registration_name("value"));       // a contextual keyword is a valid property name
        CHECK(is_registration_name(std::string(64, 'a')));
        CHECK_FALSE(is_registration_name(std::string(65, 'a')));
    }

    TEST_CASE("ui_registry - asset paths must be mount paths without empty or dot segments") {
        for (const std::string_view path : {"ui/hud.ui.json", "assets:/ui/hud.ui.json", "://ui/hud.ui.json",
               "Assets://ui/hud.ui.json", "assets://", "assets://ui//hud.ui.json", "assets://ui/../hud.ui.json",
               "assets://./hud.ui.json", "assets://ui\\\\hud.ui.json", "assets://ui/"}) {
            CAPTURE(path);
            const std::string entry = std::string(R"({"name": "Hud", "asset": ")") + std::string(path) + R"("})";
            const std::vector<ui_diagnostic> diagnostics = registry_test_fail(registry_test_document(entry));
            REQUIRE(diagnostics.size() == 1);
            CHECK(diagnostics[0].code == "UI_ASSET_PATH_INVALID");
            CHECK(diagnostics[0].pointer == "/instances/0/asset");
        }
    }

    TEST_CASE("ui_registry - schema problems name their member") {
        struct schema_case {
            std::string_view json;
            std::string_view pointer;
        };
        const std::vector<schema_case> cases = {
          {R"({"version": 1, "instances": []})", "/format"},
          {R"({"format": "conjure.ui", "version": 1, "instances": []})", "/format"},
          {R"({"format": "conjure.ui_registry", "instances": []})", "/version"},
          {R"({"format": "conjure.ui_registry", "version": 2, "instances": []})", "/version"},
          {R"({"format": "conjure.ui_registry", "version": "1", "instances": []})", "/version"},
          {R"({"format": "conjure.ui_registry", "version": 1})", "/instances"},
          {R"({"format": "conjure.ui_registry", "version": 1, "instances": {}})", "/instances"},
          {R"({"format": "conjure.ui_registry", "version": 1, "instances": [], "extra": 0})", "/extra"},
          {R"({"format": "conjure.ui_registry", "version": 1, "instances": [], "a/b~c": 0})", "/a~1b~0c"},
          {R"({"format": "conjure.ui_registry", "version": 1, "version": 1, "instances": []})", "/version"},
          {R"({"format": "conjure.ui_registry", "version": 1, "instances": [3]})", "/instances/0"},
          {R"({"format": "conjure.ui_registry", "version": 1, "instances": [{"asset": "assets://ui/a.json"}]})",
           "/instances/0/name"},
          {R"({"format": "conjure.ui_registry", "version": 1, "instances": [{"name": "Hud"}]})", "/instances/0/asset"},
          {R"({"format": "conjure.ui_registry", "version": 1, "instances": [{"name": 4, "asset": "assets://a"}]})",
           "/instances/0/name"},
          {R"({"format": "conjure.ui_registry", "version": 1, "instances": [{"name": "A", "asset": "assets://a",
              "create": "LATER"}]})", "/instances/0/create"},
          {R"({"format": "conjure.ui_registry", "version": 1, "instances": [{"name": "A", "asset": "assets://a",
              "order": 1}]})", "/instances/0/order"},
          {R"([])", ""},
        };
        for (const schema_case &entry : cases) {
            CAPTURE(entry.json);
            const std::vector<ui_diagnostic> diagnostics = registry_test_fail(entry.json);
            REQUIRE_FALSE(diagnostics.empty());
            CHECK(diagnostics[0].code == "UI_SCHEMA");
            CHECK(diagnostics[0].pointer == entry.pointer);
        }
    }

    TEST_CASE("ui_registry - text that is not JSON is reported with its line") {
        const std::string_view json = "{\n  \"format\": \"conjure.ui_registry\",\n  oops\n}";
        const std::vector<ui_diagnostic> diagnostics = registry_test_fail(json);
        REQUIRE(diagnostics.size() == 1);
        CHECK(diagnostics[0].code == "UI_JSON_INVALID");
        CHECK(diagnostics[0].pointer.empty());
        CHECK(diagnostics[0].line == 3);
        CHECK(registry_test_fail("").front().code == "UI_JSON_INVALID");
    }

    TEST_CASE("ui_registry - every problem is reported, and the error names the first") {
        std::vector<ui_diagnostic> diagnostics = {{.code = "STALE"}};
        const core::result<registry_document> parsed = parse_registry_document(registry_test_document(
          R"({"name": "1st", "asset": "assets://a"}, {"name": "Ok", "asset": "bad"})"), diagnostics);
        REQUIRE_FALSE(parsed.has_value());
        CHECK(parsed.get_error().is(ui_error::DOCUMENT_INVALID));
        REQUIRE(diagnostics.size() == 2);
        CHECK(diagnostics[0].code == "UI_REGISTRATION_NAME_INVALID");
        CHECK(diagnostics[1].code == "UI_ASSET_PATH_INVALID");
        CHECK(parsed.get_error().message().find("UI_REGISTRATION_NAME_INVALID") != std::string::npos);
    }

    TEST_CASE("ui_registry - problems are reported in line order") {
        const std::string_view json = "{\n  \"version\": 1,\n  \"extra\": 0,\n  \"instances\": []\n}\n";
        const std::vector<ui_diagnostic> diagnostics = registry_test_fail(json);
        REQUIRE(diagnostics.size() == 2);
        CHECK(diagnostics[0].pointer == "/format");
        CHECK(diagnostics[0].line == 1);
        CHECK(diagnostics[1].pointer == "/extra");
        CHECK(diagnostics[1].line == 3);
    }

    TEST_CASE("ui_registry - every diagnostic and the error name the file") {
        std::vector<ui_diagnostic> diagnostics = {};
        const core::result<registry_document> parsed = parse_registry_document(
          "{\n  \"format\": \"conjure.ui_registry\",\n  \"version\": 1,\n  \"instances\": 4\n}\n",
          diagnostics,
          "assets://project.uiregistry.json"
        );
        REQUIRE_FALSE(parsed.has_value());
        REQUIRE(diagnostics.size() == 1);
        CHECK(diagnostics[0].file == "assets://project.uiregistry.json");
        CHECK(diagnostics[0].line == 4);
        CHECK(parsed.get_error().message().find("assets://project.uiregistry.json:4: UI_SCHEMA at '/instances'") !=
              std::string::npos);

        CHECK(registry_test_fail(registry_test_document("4")).front().file.empty());
    }
}
