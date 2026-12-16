#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/editor_context.h"
#include "conjure/engine/project.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_registry.h"
#include "editor/core/game_ui/game_ui_codegen.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// editor/core/game_ui/game_ui_codegen.h (docs/design/19_ui_system.md 8.1, 8.2, 21.3).

using namespace conjure;
using namespace conjure::editor;

namespace {

    constexpr std::string_view HUD_PATH = "assets://ui/gameplay_hud.ui.json";
    constexpr std::string_view REGISTRY_PATH = "assets://ui/project.uiregistry.json";

    std::string fixture_text(std::string_view name) {
        return editor_test::read_text_file(std::filesystem::path(CONJURE_EDITOR_TEST_UI_FIXTURES_DIR) / name);
    }

    assets::asset_id fixed_id(u8 seed) {
        const std::optional<core::uuid> id =
          core::uuid::parse(std::format("{:02x}000000-0000-4000-8000-0000000000{:02x}", seed, seed));
        REQUIRE(id.has_value());
        return *id;
    }

    /// <summary>
    /// A document with one INT property and one event, under the given contract and member names.
    /// </summary>
    std::string small_document(
      std::string_view contract,
      std::string_view property = "Score",
      std::string_view event = "Paused"
    ) {
        return std::format(
          R"({{
  "format": "conjure.ui",
  "version": 1,
  "kind": "SCREEN",
  "nextNodeId": 2,
  "nextMemberId": 3,
  "contract": {{
    "name": "{}",
    "properties": [{{"id": 1, "name": "{}", "kind": "INT", "default": 0}}],
    "events": [{{"id": 2, "name": "{}", "payload": []}}]
  }},
  "root": {{"id": 1, "type": "panel", "name": "Root"}}
}}
)",
          contract,
          property,
          event
        );
    }

    game_ui::codegen_input fixture_input() {
        game_ui::codegen_input input = {};
        input.rootNamespace = game_ui::read_root_namespace(
          editor_test::read_text_file(std::filesystem::path(CONJURE_EDITOR_TEST_TEST_SCRIPTS_PROJECT))
        );
        input.documents.push_back({std::string(HUD_PATH), fixed_id(1), fixture_text("gameplay_hud.ui.json")});
        input.registry =
          game_ui::ui_registry_source{std::string(REGISTRY_PATH), fixture_text("project.uiregistry.json")};
        return input;
    }

    const game_ui::generated_file *find_file(const std::vector<game_ui::generated_file> &files, std::string_view name) {
        const auto found = std::find_if(files.begin(), files.end(), [name](const game_ui::generated_file &file) {
            return file.name == name;
        });
        return found == files.end() ? nullptr : &*found;
    }

    bool contains(std::string_view text, std::string_view part) {
        return text.find(part) != std::string_view::npos;
    }

    std::vector<std::string> codes_of(const std::vector<ui::ui_diagnostic> &diagnostics) {
        std::vector<std::string> codes = {};
        for (const ui::ui_diagnostic &diagnostic : diagnostics) {
            codes.push_back(diagnostic.code);
        }
        return codes;
    }

    /// <summary>
    /// Every regular file of a folder with its text, sorted by name.
    /// </summary>
    std::vector<game_ui::generated_file> folder_files(const std::filesystem::path &folder) {
        std::vector<game_ui::generated_file> files = {};
        for (const std::filesystem::directory_entry &entry : std::filesystem::directory_iterator(folder)) {
            if (entry.is_regular_file()) {
                files.push_back({entry.path().filename().string(), editor_test::read_text_file(entry.path())});
            }
        }
        std::sort(files.begin(), files.end(), [](const auto &left, const auto &right) {
            return left.name < right.name;
        });
        return files;
    }
}

TEST_SUITE("editor/game_ui/game_ui_codegen") {

    TEST_CASE("game_ui_codegen - committed test facades match the generator") {
        std::vector<ui::ui_diagnostic> diagnostics = {};
        const core::result<std::vector<game_ui::generated_file>> generated =
          game_ui::generate_game_ui(fixture_input(), diagnostics);
        CONJURE_REQUIRE_OK(generated);

        const std::filesystem::path folder = std::filesystem::path(CONJURE_EDITOR_TEST_UI_FACADES_DIR);
        std::vector<std::string> expected = {};
        for (const game_ui::generated_file &file : generated.value()) {
            if (!file.name.ends_with(game_ui::GENERATED_SOURCE_SUFFIX)) {
                continue;
            }
            expected.push_back(file.name);
            const std::filesystem::path committed = folder / file.name;
            if (testing::environment().updateGoldens) {
                std::filesystem::create_directories(folder);
                std::ofstream output(committed, std::ios::binary | std::ios::trunc);
                REQUIRE(output.is_open());
                output << file.text;
                MESSAGE("wrote " << committed.generic_string());
            }
            REQUIRE_MESSAGE(std::filesystem::exists(committed), committed.generic_string() << " is missing");
            CHECK_MESSAGE(
              editor_test::read_text_file(committed) == file.text,
              committed.generic_string() << " is stale: rerun this case with --conjure-update-golden and commit it"
            );
        }
        // No committed facade is left that the generator no longer writes.
        std::vector<std::string> present = {};
        for (const game_ui::generated_file &file : folder_files(folder)) {
            present.push_back(file.name);
        }
        std::sort(expected.begin(), expected.end());
        CHECK(present == expected);
        CHECK(expected == std::vector<std::string>{"GameplayHud.g.cs", "GlobalUsings.g.cs", "UiInstances.g.cs"});
    }

    TEST_CASE("game_ui_codegen - a facade has a property per exposed property and an event per declared event") {
        std::vector<ui::ui_diagnostic> diagnostics = {};
        const core::result<std::vector<game_ui::generated_file>> generated =
          game_ui::generate_game_ui(fixture_input(), diagnostics);
        CONJURE_REQUIRE_OK(generated);
        const game_ui::generated_file *facade = find_file(generated.value(), "GameplayHud.g.cs");
        REQUIRE(facade != nullptr);
        const std::string_view text = facade->text;

        CHECK(contains(text, "namespace Conjure.TestScripts;\n"));
        CHECK(contains(
          text,
          "public readonly partial struct GameplayHud : global::Conjure.IUiContract<GameplayHud>\n"
        ));
        // The hash ui::parse_ui_contract gives the fixture (pinned in tests/ui/test_contract.cpp).
        CHECK(contains(text, "public const ulong ContractHash = 0x9CE0E54439DDE6A1UL;\n"));
        CHECK(contains(text, "public bool IsValid => _instance.Matches(ContractHash);\n"));

        // Each kind with its accessor, at its member index (the properties in member-id order).
        CHECK(contains(text, "public int Health\n    {\n        get => _instance.GetInt32(ContractHash, 0);\n"
                             "        set => _instance.SetInt32(ContractHash, 0, value);\n    }\n"));
        CHECK(contains(text, "public int MaxHealth\n"));
        CHECK(contains(
          text,
          "public string PlayerName\n    {\n        get => _instance.GetString(ContractHash, 2);\n"
        ));
        CHECK(contains(text, "public bool ShowHint\n    {\n        get => _instance.GetBoolean(ContractHash, 3);\n"));
        CHECK(contains(text, "public global::Conjure.AssetId Portrait\n    {\n"
                             "        get => _instance.GetAsset(ContractHash, 5);\n"));
        CHECK(contains(text, "public float Speed\n    {\n        get => _instance.GetSingle(ContractHash, 6);\n"));
        // An "out" property is the UI's to write: no setter.
        CHECK(contains(text, "public global::Conjure.Color Tint => _instance.GetColor(ContractHash, 4);\n"));
        CHECK_FALSE(contains(text, "SetColor"));

        // The event takes the index after the properties, with its argument type nested in the facade.
        CHECK(contains(text, "public global::Conjure.UiEvent<PauseClickedArgs> PauseClicked => "
                             "new(_instance, ContractHash, 7);\n"));
        CHECK(contains(text, "    public readonly struct PauseClickedArgs : "
                             "global::Conjure.IUiEventArgs<PauseClickedArgs>\n"));
        CHECK(text.ends_with("    }\n}\n"));
        CHECK_FALSE(contains(text, "\r"));

        // An asset path in the XML documentation text is escaped.
        game_ui::codegen_input input = {};
        input.documents.push_back({"assets://ui/a&<b>.ui.json", fixed_id(2), small_document("Hud")});
        const core::result<std::vector<game_ui::generated_file>> escaped =
          game_ui::generate_game_ui(input, diagnostics);
        CONJURE_REQUIRE_OK(escaped);
        CHECK(contains(escaped.value()[0].text, "/// The Hud contract of assets://ui/a&amp;&lt;b&gt;.ui.json.\n"));
    }

    TEST_CASE("game_ui_codegen - UiInstances, GlobalUsings and the manifest follow the registry and the documents") {
        std::vector<ui::ui_diagnostic> diagnostics = {};
        const core::result<std::vector<game_ui::generated_file>> generated =
          game_ui::generate_game_ui(fixture_input(), diagnostics);
        CONJURE_REQUIRE_OK(generated);
        const std::vector<game_ui::generated_file> &files = generated.value();
        REQUIRE(files.size() == 4);
        CHECK(files[0].name == "GameplayHud.g.cs");
        CHECK(files[1].name == game_ui::INSTANCES_FILE_NAME);
        CHECK(files[2].name == game_ui::GLOBAL_USINGS_FILE_NAME);
        CHECK(files[3].name == game_ui::MANIFEST_FILE_NAME);

        // One extension property per registration, in registry order; two registrations of one document.
        const std::string_view instances = files[1].text;
        const usize hud = instances.find(
          "public global::Conjure.TestScripts.GameplayHud Hud =>\n"
          "            instances.Get<global::Conjure.TestScripts.GameplayHud>(\"Hud\"u8);\n"
        );
        const usize second = instances.find(
          "public global::Conjure.TestScripts.GameplayHud SecondHud =>\n"
          "            instances.Get<global::Conjure.TestScripts.GameplayHud>(\"SecondHud\"u8);\n"
        );
        CHECK(hud != std::string_view::npos);
        CHECK(second != std::string_view::npos);
        CHECK(hud < second);
        CHECK(contains(instances, "    extension(global::Conjure.UiInstances instances)\n"));

        CHECK(contains(files[2].text, "\nglobal using Conjure.TestScripts;\n"));

        const core::result<core::json::document> manifest = core::json::document::parse(files[3].text);
        CONJURE_REQUIRE_OK(manifest);
        const core::json::value root = manifest.value().root();
        CHECK(root["format"].as_string() == "conjure.ui_contracts");
        CHECK(root["version"].as_u64() == 1);
        REQUIRE(root["contracts"].size() == 1);
        const core::json::value entry = root["contracts"][0];
        CHECK(entry["asset"].as_string() == fixed_id(1).to_string());
        CHECK(entry["contract"].as_string() == "GameplayHud");
        CHECK(entry["hash"].as_string() == "0x9CE0E54439DDE6A1");
        CHECK(entry["file"].as_string() == "GameplayHud.g.cs");

        // Without a registry the instances class lists nothing; the documents are sorted by contract name.
        game_ui::codegen_input input = {};
        input.documents.push_back({"assets://ui/z.ui.json", fixed_id(2), small_document("Alpha")});
        input.documents.push_back({"assets://ui/a.ui.json", fixed_id(3), small_document("Beta")});
        const core::result<std::vector<game_ui::generated_file>> plain = game_ui::generate_game_ui(input, diagnostics);
        CONJURE_REQUIRE_OK(plain);
        REQUIRE(plain.value().size() == 5);
        CHECK(plain.value()[0].name == "Alpha.g.cs");
        CHECK(plain.value()[1].name == "Beta.g.cs");
        CHECK(contains(plain.value()[0].text, "namespace Game;\n"));
        CHECK_FALSE(contains(plain.value()[2].text, "extension("));
        CHECK(contains(plain.value()[2].text, "public static class GeneratedUiInstances\n{\n}\n"));
    }

    TEST_CASE("game_ui_codegen - two documents with one contract name fail ui.generate naming both files") {
        game_ui::codegen_input input = {};
        input.documents.push_back({"assets://ui/b.ui.json", fixed_id(2), small_document("Hud")});
        input.documents.push_back({"assets://ui/a.ui.json", fixed_id(3), small_document("Hud")});
        // Names that differ only in case are one name: their facades would share a file on Windows.
        input.documents.push_back({"assets://ui/c.ui.json", fixed_id(4), small_document("HUD")});
        std::vector<ui::ui_diagnostic> diagnostics = {};
        const core::result<std::vector<game_ui::generated_file>> generated =
          game_ui::generate_game_ui(input, diagnostics);
        REQUIRE_FALSE(generated.has_value());
        CHECK(generated.get_error().is(ui::ui_error::DOCUMENT_INVALID));
        REQUIRE(diagnostics.size() == 2);
        for (const ui::ui_diagnostic &diagnostic : diagnostics) {
            CHECK(diagnostic.code == game_ui::CONTRACT_NAME_TAKEN);
            CHECK(diagnostic.pointer == "/contract/name");
            // The later document carries the diagnostic, which names the first.
            CHECK(contains(diagnostic.message, "assets://ui/a.ui.json"));
        }
        CHECK(diagnostics[0].file == "assets://ui/b.ui.json");
        CHECK(diagnostics[1].file == "assets://ui/c.ui.json");
        // The generator's own diagnostics have no line, so the message names none.
        CHECK(contains(generated.get_error().message(), "assets://ui/b.ui.json: UI_CONTRACT_NAME_TAKEN at "));
    }

    TEST_CASE("game_ui_codegen - a contract named UiLibrary, or like a generated file or type, is refused") {
        for (const std::string_view name : {"UiLibrary", "uilibrary", "UiInstances", "GlobalUsings", "UiProfiles",
                                            "GeneratedUiInstances", "Con", "nul", "COM1", "Lpt9"}) {
            CAPTURE(name);
            REQUIRE(game_ui::reserved_contract_name_reason(name).has_value());
            game_ui::codegen_input input = {};
            input.documents.push_back({"assets://ui/a.ui.json", fixed_id(2), small_document(name)});
            std::vector<ui::ui_diagnostic> diagnostics = {};
            CHECK_FALSE(game_ui::generate_game_ui(input, diagnostics).has_value());
            CHECK(codes_of(diagnostics) == std::vector<std::string>{std::string(game_ui::CONTRACT_NAME_TAKEN)});
        }
        CHECK(contains(*game_ui::reserved_contract_name_reason("UiLibrary"), "UI library"));
        CHECK_FALSE(game_ui::reserved_contract_name_reason("GameplayHud").has_value());
        CHECK_FALSE(game_ui::reserved_contract_name_reason("UiLibraryPanel").has_value());
        CHECK_FALSE(game_ui::reserved_contract_name_reason("Console").has_value());
    }

    TEST_CASE("game_ui_codegen - a contract named like a Conjure SDK type or namespace is refused naming it") {
        // A facade named Log in namespace Game would turn every Log.Info of the project's scripts into CS0117.
        for (const std::string_view name : {"Log", "Time", "Color", "UI", "Light", "EntityNotAliveException",
                                            "Conjure", "System"}) {
            CAPTURE(name);
            const std::optional<std::string> reason = game_ui::reserved_contract_name_reason(name);
            REQUIRE(reason.has_value());
            CHECK(contains(*reason, std::format("'{}'", name)));
            game_ui::codegen_input input = {};
            input.documents.push_back({"assets://ui/a.ui.json", fixed_id(2), small_document(name)});
            std::vector<ui::ui_diagnostic> diagnostics = {};
            CHECK_FALSE(game_ui::generate_game_ui(input, diagnostics).has_value());
            REQUIRE(diagnostics.size() == 1);
            CHECK(diagnostics[0].code == game_ui::CONTRACT_NAME_TAKEN);
            CHECK(diagnostics[0].pointer == "/contract/name");
            CHECK(diagnostics[0].file == "assets://ui/a.ui.json");
            // ui.edit cannot rename a contract, so the diagnostic says where the name is changed.
            CHECK(contains(diagnostics[0].message, "contract.name"));
        }
        CHECK(contains(*game_ui::reserved_contract_name_reason("Log"), "Conjure SDK type Conjure.Log,"));
        CHECK(contains(*game_ui::reserved_contract_name_reason("Light"), "Conjure.Components.Light"));
        CHECK(contains(*game_ui::reserved_contract_name_reason("Conjure"), "namespace Conjure"));
        CHECK(contains(*game_ui::reserved_contract_name_reason("System"), "namespace System"));
        // C# names are case-sensitive, a nested type is reached through its outer type, a longer name is another, and
        // a type is looked up with its number of type parameters, so a facade named AssetRef leaves AssetRef<T> usable.
        for (const std::string_view name :
             {"LOG", "log", "Draw", "Inject", "Registry", "CombatLog", "TimeBar", "AssetRef", "UiEvent", "SYSTEM"}) {
            CAPTURE(name);
            CHECK_FALSE(game_ui::reserved_contract_name_reason(name).has_value());
        }
    }

    TEST_CASE("game_ui_codegen - every public top-level non-generic type of csharp_api.json is refused naming it") {
        // The C# API model is checked against the built Conjure.Managed.dll and Conjure.Ui.dll, so a type added to
        // the SDK fails this case until the editor refuses its name. A generic type ("AssetRef<T>") is not hidden by
        // a facade of its name.
        const std::string text = editor_test::read_text_file(std::filesystem::path(CONJURE_EDITOR_TEST_CSHARP_API));
        const core::result<core::json::document> model = core::json::document::parse(text);
        CONJURE_REQUIRE_OK(model);
        usize checked = 0;
        for (const core::json::value type : model.value().root()["types"]) {
            const std::string_view name = type["name"].as_string();
            if (type["declaring_type"].is_valid() || contains(name, "<")) {
                continue;
            }
            const std::string fullName = std::format("{}.{}", type["namespace"].as_string(), name);
            CAPTURE(fullName);
            // UiInstances is refused earlier, as a name the generated code takes.
            const std::optional<std::string> reason = game_ui::reserved_contract_name_reason(name);
            REQUIRE(reason.has_value());
            CHECK(contains(*reason, std::format("'{}'", name)));
            ++checked;
        }
        CHECK(checked > 100);
    }

    TEST_CASE("game_ui_codegen - a member named like a facade member or an event's argument type is refused") {
        // The facade's own members and field, and the members it inherits from System.ValueType.
        for (const std::string_view name : {"IsValid", "Instance", "ContractHash", "_instance", "ToString", "Equals",
                                            "GetHashCode", "GetType", "MemberwiseClone", "PausedArgs"}) {
            CAPTURE(name);
            game_ui::codegen_input input = {};
            input.documents.push_back({"assets://ui/a.ui.json", fixed_id(2), small_document("Hud", name)});
            std::vector<ui::ui_diagnostic> diagnostics = {};
            CHECK_FALSE(game_ui::generate_game_ui(input, diagnostics).has_value());
            REQUIRE(diagnostics.size() == 1);
            CHECK(diagnostics[0].code == "UI_MEMBER_RESERVED_NAME");
            CHECK(diagnostics[0].pointer == "/contract/properties/0/name");
        }
        game_ui::codegen_input eventInput = {};
        eventInput.documents.push_back(
          {"assets://ui/a.ui.json", fixed_id(2), small_document("Hud", "Score", "IsValid")}
        );
        std::vector<ui::ui_diagnostic> eventDiagnostics = {};
        CHECK_FALSE(game_ui::generate_game_ui(eventInput, eventDiagnostics).has_value());
        REQUIRE(eventDiagnostics.size() == 1);
        CHECK(eventDiagnostics[0].pointer == "/contract/events/0/name");
        // An event whose argument type would take the contract's own name.
        game_ui::codegen_input input = {};
        input.documents.push_back(
          {"assets://ui/a.ui.json", fixed_id(2), small_document("ClosedArgs", "Score", "Closed")}
        );
        std::vector<ui::ui_diagnostic> diagnostics = {};
        CHECK_FALSE(game_ui::generate_game_ui(input, diagnostics).has_value());
        CHECK(codes_of(diagnostics) == std::vector<std::string>{"UI_MEMBER_RESERVED_NAME"});
    }

    TEST_CASE("game_ui_codegen - a broken document, a registration naming no document and a bad namespace fail it") {
        game_ui::codegen_input input = fixture_input();
        input.documents.push_back({"assets://ui/broken.ui.json", fixed_id(2), "{\"format\": \"conjure.ui\"}"});
        input.registry->text = R"({
  "format": "conjure.ui_registry",
  "version": 1,
  "instances": [
    {"name": "Hud", "asset": "assets://ui/gameplay_hud.ui.json", "create": "STARTUP"},
    {"name": "Menu", "asset": "assets://ui/menu.ui.json", "create": "STARTUP"},
    {"name": "Broken", "asset": "assets://ui/broken.ui.json", "create": "STARTUP"}
  ]
}
)";
        input.rootNamespace = "My-Game";
        std::vector<ui::ui_diagnostic> diagnostics = {};
        CHECK_FALSE(game_ui::generate_game_ui(input, diagnostics).has_value());
        const std::vector<std::string> codes = codes_of(diagnostics);
        CHECK(std::count(codes.begin(), codes.end(), "UI_ROOT_NAMESPACE_INVALID") == 1);
        // The broken document's own problems, and no second one for the registration that names it.
        CHECK(std::count_if(diagnostics.begin(), diagnostics.end(), [](const ui::ui_diagnostic &diagnostic) {
            return diagnostic.file == "assets://ui/broken.ui.json";
        }) >= 1);
        REQUIRE(std::count(codes.begin(), codes.end(), "UI_ASSET_NOT_FOUND") == 1);
        const auto missing = std::find(codes.begin(), codes.end(), "UI_ASSET_NOT_FOUND");
        const ui::ui_diagnostic &notFound = diagnostics[static_cast<usize>(missing - codes.begin())];
        CHECK(notFound.file == REGISTRY_PATH);
        CHECK(notFound.pointer == "/instances/1/asset");

        // A registry that fails to read fails the generation with its own diagnostics.
        game_ui::codegen_input badRegistry = fixture_input();
        badRegistry.registry->text = "{\"format\": \"conjure.ui_registry\", \"version\": 1}";
        CHECK_FALSE(game_ui::generate_game_ui(badRegistry, diagnostics).has_value());
        REQUIRE_FALSE(diagnostics.empty());
        CHECK(diagnostics[0].file == REGISTRY_PATH);
    }

    TEST_CASE("game_ui_codegen - a registration named like a member of UiInstances is refused") {
        for (const std::string_view name : {"Get", "ToString", "Equals", "GetHashCode", "GetType"}) {
            CAPTURE(name);
            game_ui::codegen_input input = fixture_input();
            input.registry->text = std::format(
              R"({{"format": "conjure.ui_registry", "version": 1, "instances": [)"
              R"({{"name": "{}", "asset": "assets://ui/gameplay_hud.ui.json", "create": "STARTUP"}}]}})",
              name
            );
            std::vector<ui::ui_diagnostic> diagnostics = {};
            CHECK_FALSE(game_ui::generate_game_ui(input, diagnostics).has_value());
            REQUIRE(diagnostics.size() == 1);
            CHECK(diagnostics[0].code == "UI_MEMBER_RESERVED_NAME");
            CHECK(diagnostics[0].file == REGISTRY_PATH);
            CHECK(diagnostics[0].pointer == "/instances/0/name");
        }
    }

    TEST_CASE("game_ui_codegen - the root namespace comes from Game.csproj, Game when it names none") {
        CHECK(game_ui::read_root_namespace("<Project><PropertyGroup><RootNamespace>Arena</RootNamespace>") == "Arena");
        CHECK(game_ui::read_root_namespace("<RootNamespace>\n  Studio.Arena \n</RootNamespace>") == "Studio.Arena");
        CHECK(game_ui::read_root_namespace("<Project><PropertyGroup></PropertyGroup></Project>") == "Game");
        CHECK(game_ui::read_root_namespace("<RootNamespace></RootNamespace>") == "Game");
        CHECK(game_ui::read_root_namespace("<RootNamespace>Unclosed") == "Game");
        CHECK(game_ui::read_root_namespace(
          editor_test::read_text_file(std::filesystem::path(CONJURE_EDITOR_TEST_GAME_PROJECT_TEMPLATE))
        ) == game_ui::DEFAULT_ROOT_NAMESPACE);
    }

    TEST_CASE("game_ui_codegen - one generation is one undo entry: its returned state puts every file back") {
        testing::temp_directory directory = {};
        const std::filesystem::path folder = directory.path() / "Generated" / "UI";
        // A facade of a document that is gone, an unchanged file, a file the generator does not own and a subfolder.
        CONJURE_REQUIRE_OK(directory.write_text("Generated/UI/Removed.g.cs", "// stale\n"));
        CONJURE_REQUIRE_OK(directory.write_text("Generated/UI/GlobalUsings.g.cs", "global using Game;\n"));
        CONJURE_REQUIRE_OK(directory.write_text("Generated/UI/notes.txt", "mine\n"));
        CONJURE_REQUIRE_OK(directory.write_text("Generated/UI/UiLibrary/Kept.g.cs", "// kept\n"));
        const std::vector<game_ui::generated_file> before = folder_files(folder);

        const std::vector<game_ui::generated_file> files = {
            {"Hud.g.cs", "// hud\n"},
            {"GlobalUsings.g.cs", "global using Game;\n"},
            {"ui_contracts.json", "{}\n"}
        };
        const core::result<std::vector<game_ui::generated_file_state>> written =
          game_ui::write_generated_files(folder, files);
        CONJURE_REQUIRE_OK(written);
        // Only what changed is recorded, in the order it changed: the removed facade, then two new files.
        CHECK(written.value() == std::vector<game_ui::generated_file_state>{
          {"Removed.g.cs", std::string("// stale\n")},
          {"Hud.g.cs", std::nullopt},
          {"ui_contracts.json", std::nullopt}
        });
        const std::vector<game_ui::generated_file> after = folder_files(folder);
        CHECK(after == std::vector<game_ui::generated_file>{
          {"GlobalUsings.g.cs", "global using Game;\n"},
          {"Hud.g.cs", "// hud\n"},
          {"notes.txt", "mine\n"},
          {"ui_contracts.json", "{}\n"}
        });
        CHECK(editor_test::read_text_file(folder / "UiLibrary" / "Kept.g.cs") == "// kept\n");

        // The undo step's arguments are JSON; one apply puts the whole folder back, and its result redoes it.
        const core::json::document undoArgs = game_ui::generated_states_to_json(written.value());
        const core::result<std::vector<game_ui::generated_file_state>> undo =
          game_ui::generated_states_from_json(undoArgs.root());
        CONJURE_REQUIRE_OK(undo);
        CHECK(undo.value() == written.value());
        const core::result<std::vector<game_ui::generated_file_state>> redo =
          game_ui::apply_generated_files(folder, undo.value());
        CONJURE_REQUIRE_OK(redo);
        CHECK(folder_files(folder) == before);
        CONJURE_REQUIRE_OK(game_ui::apply_generated_files(folder, redo.value()));
        CHECK(folder_files(folder) == after);

        // Writing the same files again changes nothing and records nothing.
        const core::result<std::vector<game_ui::generated_file_state>> again =
          game_ui::write_generated_files(folder, files);
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value().empty());
    }

    TEST_CASE("game_ui_codegen - a facade renamed only in case is written once and undone in one step") {
        testing::temp_directory directory = {};
        const std::filesystem::path folder = directory.path() / "UI";
        CONJURE_REQUIRE_OK(directory.write_text("UI/HUD.g.cs", "// old\n"));
        const std::vector<game_ui::generated_file> files = {{"Hud.g.cs", "// new\n"}};
        const core::result<std::vector<game_ui::generated_file_state>> written =
          game_ui::write_generated_files(folder, files);
        CONJURE_REQUIRE_OK(written);
        CHECK(folder_files(folder) == std::vector<game_ui::generated_file>{{"Hud.g.cs", "// new\n"}});
        CONJURE_REQUIRE_OK(game_ui::apply_generated_files(folder, written.value()));
        CHECK(folder_files(folder) == std::vector<game_ui::generated_file>{{"HUD.g.cs", "// old\n"}});
    }

    TEST_CASE("game_ui_codegen - a write or an undo that fails part way leaves the folder as it was") {
        testing::temp_directory directory = {};
        const std::filesystem::path folder = directory.path() / "UI";
        CONJURE_REQUIRE_OK(directory.write_text("UI/Old.g.cs", "// old\n"));
        // A folder where a generated file goes: the change to it fails after the others.
        CONJURE_REQUIRE_OK(directory.write_text("UI/Zed.g.cs/inside.txt", "x\n"));
        const std::vector<game_ui::generated_file> before = folder_files(folder);

        const std::vector<game_ui::generated_file> files = {{"Hud.g.cs", "// hud\n"}, {"Zed.g.cs", "// zed\n"}};
        const core::result<std::vector<game_ui::generated_file_state>> written =
          game_ui::write_generated_files(folder, files);
        REQUIRE_FALSE(written.has_value());
        CHECK(written.get_error().is(core::error_code::IO_FAILURE));
        CHECK(contains(written.get_error().message(), "Zed.g.cs"));
        CHECK(contains(written.get_error().message(), "were put back"));
        CHECK(folder_files(folder) == before);

        // States apply last first: Hud.g.cs changes, then Zed.g.cs fails.
        const std::vector<game_ui::generated_file_state> states = {
            {"Zed.g.cs", std::string("// zed\n")},
            {"Hud.g.cs", std::string("// hud\n")}
        };
        const core::result<std::vector<game_ui::generated_file_state>> applied =
          game_ui::apply_generated_files(folder, states);
        REQUIRE_FALSE(applied.has_value());
        CHECK(applied.get_error().is(core::error_code::IO_FAILURE));
        CHECK(folder_files(folder) == before);

        // A name the generator does not own changes nothing, not even the names before it.
        const std::vector<game_ui::generated_file_state> foreign = {
            {"notes.txt", std::string("x\n")},
            {"Hud.g.cs", std::string("// hud\n")}
        };
        const core::result<std::vector<game_ui::generated_file_state>> refused =
          game_ui::apply_generated_files(folder, foreign);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.get_error().is(core::error_code::INVALID_ARGUMENT));
        CHECK(folder_files(folder) == before);
    }

    TEST_CASE("game_ui_codegen - an undo state names only the generator's own files") {
        for (const std::string_view name : {"../Game.csproj", "Sub/Hud.g.cs", "notes.txt", "", ".g.cs", "C:Hud.g.cs"}) {
            CAPTURE(name);
            core::json::document json = core::json::document::array();
            json.push_back(core::json::object({{"name", name}, {"text", "x"}}));
            const core::result<std::vector<game_ui::generated_file_state>> states =
              game_ui::generated_states_from_json(json.root());
            REQUIRE_FALSE(states.has_value());
            CHECK(states.get_error().is(core::error_code::INVALID_ARGUMENT));
        }
        CHECK_FALSE(game_ui::generated_states_from_json(core::json::document::object().root()).has_value());
        core::json::document wrongText = core::json::document::array();
        wrongText.push_back(core::json::object({{"name", "Hud.g.cs"}, {"text", 3}}));
        CHECK_FALSE(game_ui::generated_states_from_json(wrongText.root()).has_value());

        testing::temp_directory directory = {};
        const std::vector<game_ui::generated_file_state> outside = {{"../escape.g.cs", std::string("x")}};
        const core::result<std::vector<game_ui::generated_file_state>> escaped =
          game_ui::apply_generated_files(directory.path(), outside);
        REQUIRE_FALSE(escaped.has_value());
        CHECK(escaped.get_error().is(core::error_code::INVALID_ARGUMENT));
        CHECK_FALSE(std::filesystem::exists(directory.path().parent_path() / "escape.g.cs"));
    }

    TEST_CASE("game_ui_codegen - a project's sources are its assets documents, its registry and its RootNamespace") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        options.extraProjectJson = R"("ui": {"registry": "assets://ui/project.uiregistry.json"})";
        editor_test::headless_editor editor(options);
        const std::filesystem::path root = editor.project_directory();
        std::filesystem::create_directories(root / "assets" / "ui");
        const auto write = [](const std::filesystem::path &file, std::string_view text) {
            std::ofstream output(file, std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << text;
        };
        write(root / "assets" / "ui" / "gameplay_hud.ui.json", fixture_text("gameplay_hud.ui.json"));
        write(root / "assets" / "ui" / "project.uiregistry.json", fixture_text("project.uiregistry.json"));
        write(root / "assets" / "ui" / "readme.json", "{}");
        write(root / "scripts" / "Game.csproj", "<RootNamespace>Arena</RootNamespace>");
        // A document in a mount other than the project's assets, as the engine's content is, is not the project's.
        std::filesystem::create_directories(root / "packs" / "ui");
        write(root / "packs" / "ui" / "other.ui.json", small_document("Other"));
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        CONJURE_REQUIRE_OK(database->add_mount("packs", "packs"));
        CONJURE_REQUIRE_OK(database->scan());
        REQUIRE(database->find_by_path("packs://ui/other.ui.json").has_value());
        REQUIRE(editor.context().project() != nullptr);

        std::vector<ui::ui_diagnostic> diagnostics = {};
        const core::result<game_ui::codegen_input> collected = game_ui::collect_project_sources(
          *database,
          editor.context().project()->description(),
          root / "scripts",
          diagnostics
        );
        CONJURE_REQUIRE_OK(collected);
        CHECK(collected.value().rootNamespace == "Arena");
        REQUIRE(collected.value().documents.size() == 1);
        const game_ui::ui_document_source &document = collected.value().documents[0];
        CHECK(document.assetPath == HUD_PATH);
        CHECK(document.text == fixture_text("gameplay_hud.ui.json"));
        const std::optional<assets::asset_id> id = database->find_by_path(HUD_PATH);
        REQUIRE(id.has_value());
        CHECK(document.id == *id);
        REQUIRE(collected.value().registry.has_value());
        CHECK(collected.value().registry->assetPath == REGISTRY_PATH);

        const core::result<std::vector<game_ui::generated_file>> generated =
          game_ui::generate_game_ui(collected.value(), diagnostics);
        CONJURE_REQUIRE_OK(generated);
        CHECK(contains(generated.value()[0].text, "namespace Arena;\n"));

        // A registry project.json names but the project does not hold.
        engine::project_description missing = editor.context().project()->description();
        missing.ui.registry = "assets://ui/other.uiregistry.json";
        const core::result<game_ui::codegen_input> refused =
          game_ui::collect_project_sources(*database, missing, root / "scripts", diagnostics);
        REQUIRE_FALSE(refused.has_value());
        CHECK(codes_of(diagnostics) == std::vector<std::string>{"UI_ASSET_NOT_FOUND"});
        CHECK(diagnostics[0].pointer == "/ui/registry");
    }
}
