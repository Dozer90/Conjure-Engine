#include "conjure/testing/doctest.h"

#include "conjure/scripting/script_assets.h"

#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/assets/asset_types.h"
#include "conjure/assets/assets_error.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/value.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

// script_assets.h (#424): a project's C# files as assets. The type is a source that no pack holds, the importer claims
// ".cs" in any letter case, and what it keeps of a file is its hash and how many lines it has, never its text.

using namespace conjure;
using namespace conjure::scripting;

namespace {

    /// <summary>
    /// What the script importer keeps of a file with this text, as the text of the payload.
    /// </summary>
    [[nodiscard]] std::string payload_of(std::string_view source) {
        assets::asset_type_registry types = {};
        assets::importer_registry importers = {};
        CONJURE_REQUIRE_OK(register_asset_types(types, importers));
        const assets::asset_importer *importer = importers.find(SCRIPT_SOURCE_IMPORTER_ID);
        REQUIRE(importer != nullptr);
        core::vfs::memory_file_system files = {};
        assets::sub_asset_table subAssets = {};
        const core::uuid id = core::uuid(1, 2);
        assets::import_context context(
          files,
          "assets://enemies/Slime.cs",
          "assets/enemies/Slime.cs",
          std::as_bytes(std::span<const char>(source)),
          {},
          "windows",
          id,
          subAssets,
          [](std::string_view) -> std::optional<assets::asset_id> { return std::nullopt; }
        );
        const core::result<assets::import_output> imported = importer->import(context);
        CONJURE_REQUIRE_OK(imported);
        REQUIRE(imported.value().assets.size() == 1);
        const assets::imported_asset &script = imported.value().assets[0];
        CHECK(script.displayName == "Slime");
        CHECK(script.type == assets::make_asset_type_id(SCRIPT_SOURCE_TYPE_NAME));
        CHECK(script.subPath.empty());
        CHECK(script.dependencies.empty());
        CHECK(context.side_files().empty());
        return std::string(reinterpret_cast<const char *>(script.payload.data()), script.payload.size());
    }

    [[nodiscard]] core::json::document facts_of(std::string_view source) {
        core::result<core::json::document> facts = core::json::document::parse(payload_of(source));
        CONJURE_REQUIRE_OK(facts);
        return std::move(facts).value();
    }
}

TEST_SUITE("scripting/script_assets") {

    TEST_CASE("script_assets - a .cs file is a source no pack holds, in any letter case") {
        assets::asset_type_registry types = {};
        assets::importer_registry importers = {};
        CONJURE_REQUIRE_OK(register_asset_types(types, importers));
        const assets::asset_type_desc *script = types.find(SCRIPT_SOURCE_TYPE_NAME);
        REQUIRE(script != nullptr);
        CHECK(script->flags == assets::asset_type_flags::EXCLUDE_FROM_PACK);
        CHECK(script->loader == nullptr);
        for (const std::string_view path : {"Swing.cs", "scripts/enemies/Slime.CS", "Hud.g.cs"}) {
            CAPTURE(path);
            const assets::asset_importer *importer = importers.find_for_path(path);
            REQUIRE(importer != nullptr);
            CHECK(importer->id() == SCRIPT_SOURCE_IMPORTER_ID);
            CHECK(importer->never_packed());
        }
        for (const std::string_view path : {"notes.cs.txt", "Game.csproj", ".cs", "macs"}) {
            CAPTURE(path);
            CHECK(importers.find_for_path(path) == nullptr);
        }
        CONJURE_CHECK_ERROR(register_asset_types(types, importers), assets::assets_error::TYPE_DUPLICATE);
    }

    TEST_CASE("script_assets - the payload has a script's hash and line count, never its text") {
        const std::string payload = payload_of("class Slime {\n    string secret = \"Mucus\";\n}\n");
        CHECK(payload.find("Slime") == std::string::npos);
        CHECK(payload.find("Mucus") == std::string::npos);
        const core::json::document facts = facts_of("class Slime {\n    string secret = \"Mucus\";\n}\n");
        CHECK(facts.root().size() == 2);
        CHECK(facts.root()["lines"].as_i64() == 3);
        CHECK(facts.root()["hash"].as_string().size() == 16);
        // The hash tells two texts of the same length and line count apart.
        CHECK(payload_of("class A {}\n") != payload_of("class B {}\n"));
        CHECK(payload_of("class A {}\n") == payload_of("class A {}\n"));
    }

    TEST_CASE("script_assets - lines are counted as a text editor counts them, a last one without an end too") {
        CHECK(facts_of("").root()["lines"].as_i64() == 0);
        CHECK(facts_of("class A {}").root()["lines"].as_i64() == 1);
        CHECK(facts_of("class A {}\n").root()["lines"].as_i64() == 1);
        CHECK(facts_of("class A {\r\n}\r\n").root()["lines"].as_i64() == 2);
        CHECK(facts_of("class A {\n}").root()["lines"].as_i64() == 2);
        CHECK(facts_of("\n\n").root()["lines"].as_i64() == 2);
    }
}
