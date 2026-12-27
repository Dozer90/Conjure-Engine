#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/editor/editor_error.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/json/document.h"

#include <filesystem>
#include <format>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::editor;

namespace {

    struct resolution_fixture {
        editor_test::headless_editor editor = {};
        std::filesystem::path assets = editor.project_directory() / "assets";
        std::string sky = texture("box/sky.png");
        std::string sprite = editor.create_entity("Sky");

        resolution_fixture() {
            (void) editor.ok("component.add", core::json::object({
              {"entity", sprite}, {"type", "sprite"}, {"value", core::json::object({{"texture", sky}})}
            }));
        }

        std::string texture(const std::string &name) {
            (void) editor_test::write_tiny_png(assets / name);
            const auto result = editor.ok("asset.import", core::json::object({{"source", name}}));
            return std::string(result.root()["uuid"].as_string());
        }

        [[nodiscard]] core::json::document ask(
          std::string_view how, std::string_view to = {}, bool folder = false
        ) {
            auto args = folder ? core::json::object({{"path", "assets://box"}}) :
              core::json::object({{"asset", sky}});
            auto choices = core::json::document::array();
            if (!how.empty()) {
                choices.push_back(core::json::object({{"asset", sky}, {"action", how}, {"to", to}}));
            }
            args.set("resolutions", choices);
            args.set("dryRun", true);
            return args;
        }

        [[nodiscard]] core::json::document confirm(core::json::document request) {
            const auto result = editor.ok(
              request.root().contains("path") ? "asset.delete_folder" : "asset.delete", request
            );
            request.set("expected", result.root()["expected"]);
            request.set("dryRun", false);
            return request;
        }
    };

}

TEST_SUITE("editor/asset_resolution") {

    TEST_CASE("asset.delete - only an explicit choice for each direct user enables removal") {
        resolution_fixture test;
        const auto preview = test.editor.ok("asset.delete", test.ask(""));
        const auto row = preview.root()["referenceRows"][0];
        CHECK(row["asset"].as_string() == test.sky);
        CHECK(row["users"].size() == 1);
        CHECK(row["action"].as_string().empty());
        CHECK_FALSE(preview.root()["ready"].as_bool());
        CHECK_FALSE(test.editor.send("asset.delete", test.confirm(test.ask(""))).ok);
        CHECK_FALSE(test.editor.send("asset.delete", test.ask("replace", test.sky)).ok);
        CHECK_FALSE(test.editor.send("asset.delete", test.ask("keep")).ok);
        CHECK(std::filesystem::is_regular_file(test.assets / "box/sky.png"));
    }

    TEST_CASE("asset.delete_folder - a kept or moved file never counts as a deletion") {
        resolution_fixture test;
        const auto plain = test.assets / "box" / "extra.txt";
        editor_test::write_file_with_folders(plain, "extra");
        const auto kept = test.editor.ok("asset.delete_folder", test.ask("keep", "", true));
        CHECK(kept.root()["deleteCount"].as_u64() == 1);
        CHECK(kept.root()["ready"].as_bool());
        REQUIRE(std::filesystem::remove(plain));
        const auto none = test.editor.ok("asset.delete_folder", test.ask("keep", "", true));
        CHECK_FALSE(none.root()["ready"].as_bool());
        const auto move = test.editor.ok("asset.delete_folder", test.ask("move", "assets://", true));
        CHECK(move.root()["deleteCount"].as_u64() == 0);
        CHECK(move.root()["moveCount"].as_u64() == 1);
        CHECK(move.root()["ready"].as_bool());
        CHECK_FALSE(test.editor.send("asset.delete_folder", test.ask("move", "assets://box", true)).ok);
        CHECK(std::filesystem::is_regular_file(test.assets / "box/sky.png"));
    }
}
