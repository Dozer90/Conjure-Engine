#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/json/document.h"
#include "conjure/engine/project.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>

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

        [[nodiscard]] std::string current() {
            const auto value = editor.ok("component.get", core::json::object({
              {"entity", sprite}, {"path", "sprite.texture"}
            }));
            return std::string(value.root()["value"].as_string());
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
        const auto revision = test.editor.context().revision();
        const auto preview = test.editor.ok("asset.delete", test.ask(""));
        CHECK(test.editor.context().revision() == revision);
        CHECK_FALSE(preview.root()["referenceRevision"].as_string().empty());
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
        CHECK_FALSE(kept.root()["ready"].as_bool());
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

    TEST_CASE("asset.delete - replacement patches live and prefab slots with exact repeatable Undo") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto stone = test.texture("stone.png");
        (void) editor.ok("prefab.create", core::json::object({{"entity", test.sprite}, {"path", "sky"}}));
        const auto file = test.assets / "sky.prefab.json";
        const auto original = editor_test::read_text_file(file);
        REQUIRE(original.find(test.sky) != std::string::npos);
        const auto before = editor.context().undo().cursor();
        (void) editor.ok("asset.delete", test.confirm(test.ask("replace", stone)));
        CHECK(editor.context().undo().cursor() == before + 1);
        for (int pass = 0; pass < 2; ++pass) {
            CHECK(test.current() == stone);
            CHECK(editor_test::read_text_file(file).find(stone) != std::string::npos);
            CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png"));
            (void) editor.ok("history.undo");
            CHECK(test.current() == test.sky);
            CHECK(editor_test::read_text_file(file) == original);
            CHECK(std::filesystem::exists(test.assets / "box/sky.png.meta"));
            (void) editor.ok("history.redo");
        }
        CHECK(test.current() == stone);
        editor_test::write_file_with_folders(file, original + " ");
        CHECK_FALSE(editor.send("history.undo").ok);
        CHECK(editor_test::read_text_file(file) == original + " ");
        CHECK(test.current() == stone);
    }

    TEST_CASE("asset.delete - Undo and Redo still work once the open scene was saved") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto stone = test.texture("stone.png");
        (void) editor.ok("scene.save");
        (void) editor.ok("asset.delete", test.confirm(test.ask("replace", stone)));
        // Saved with a later change in it, the file is no longer the one the deletion wrote.
        (void) editor.create_entity("Later");
        (void) editor.ok("scene.save");
        const auto name = std::string(editor.context().scene_path().substr(std::string_view("assets://").size()));
        const auto scene = test.assets / name;
        REQUIRE(editor_test::read_text_file(scene).find(stone) != std::string::npos);
        for (int pass = 0; pass < 2; ++pass) {
            (void) editor.ok("history.undo");
            (void) editor.ok("history.undo");
            CHECK(test.current() == test.sky);
            CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
            // The saved file still has the replacement, so the scene has something to save.
            CHECK(editor.context().scene_dirty());
            CHECK(editor_test::read_text_file(scene).find(stone) != std::string::npos);
            (void) editor.ok("scene.save");
            CHECK(editor_test::read_text_file(scene).find(test.sky) != std::string::npos);
            (void) editor.ok("history.redo");
            CHECK(test.current() == stone);
            CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png"));
            (void) editor.ok("history.redo");
            CHECK(editor.context().scene_dirty());
            (void) editor.ok("scene.save");
            CHECK(editor_test::read_text_file(scene).find(stone) != std::string::npos);
        }
    }

    TEST_CASE("asset.delete - a late user or changed source invalidates the preview") {
        resolution_fixture test;
        const auto earlier = test.confirm(test.ask("clear"));
        const auto other = test.editor.create_entity("Late");
        (void) test.editor.ok("component.add", core::json::object({
          {"entity", other}, {"type", "sprite"}, {"value", core::json::object({{"texture", test.sky}})}
        }));
        CHECK_FALSE(test.editor.send("asset.delete", earlier).ok);
        const auto next = test.confirm(test.ask("clear"));
        editor_test::write_file_with_folders(test.assets / "box/sky.png", "changed");
        CHECK_FALSE(test.editor.send("asset.delete", next).ok);
        CHECK(test.current() == test.sky);
        CHECK(editor_test::read_text_file(test.assets / "box/sky.png") == "changed");
    }

    TEST_CASE("asset.delete - permanent consent covers clearing references when Undo cannot fit") {
        resolution_fixture test;
        auto &editor = test.editor;
        editor.context().undo().set_size_limit(8);
        const auto args = test.confirm(test.ask("clear"));
        CHECK(editor.fail("asset.delete", args) == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(test.current() == test.sky);
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));

        protocol_request request = {};
        request.id = make_id(1);
        request.command = "asset.delete";
        request.args = args;
        request.clientId = editor.client_id();
        request.allowUnrecorded = true;
        const auto response = editor.context().dispatcher().dispatch(request);
        REQUIRE(response.has_value());
        REQUIRE(response->ok);
        CHECK(test.current().empty());
        CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png"));
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("asset.delete_folder - move one file out while removing the rest in one step") {
        resolution_fixture test;
        const auto plain = test.assets / "box/extra.txt";
        editor_test::write_file_with_folders(plain, "inside");
        const auto request = test.confirm(test.ask("move", "assets://", true));
        (void) test.editor.ok("asset.delete_folder", request);
        CHECK_FALSE(std::filesystem::exists(test.assets / "box"));
        CHECK(std::filesystem::exists(test.assets / "sky.png.meta"));
        CHECK(test.current() == test.sky);
        (void) test.editor.ok("history.undo");
        CHECK(editor_test::read_text_file(plain) == "inside");
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        editor_test::write_file_with_folders(plain, "outside");
        CHECK_FALSE(test.editor.send("history.redo").ok);
        CHECK(editor_test::read_text_file(plain) == "outside");
        editor_test::write_file_with_folders(plain, "inside");
        (void) test.editor.ok("history.redo");
        CHECK(std::filesystem::exists(test.assets / "sky.png"));
        CHECK_FALSE(std::filesystem::exists(test.assets / "box"));
    }

    TEST_CASE("asset.delete_folder - keeping an owner exposes its texture and clearing removes export roots") {
        resolution_fixture test;
        auto &editor = test.editor;
        (void) editor.ok("component.remove", core::json::object({{"entity", test.sprite}, {"type", "sprite"}}));
        const auto paint = test.assets / "box/paint.cmat";
        editor_test::write_file_with_folders(paint, "{\"textures\":{\"baseColour\":\"" + test.sky + "\"}}");
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "box/paint.cmat"}}));
        const auto id = imported.root()["uuid"].as_string();
        const auto list = core::json::array({"assets://box/paint.cmat", "assets://outside.bytes"});
        const auto assets = core::json::object({{"always_include", list}});
        (void) editor.ok("project.set_settings", core::json::object({
          {"settings", core::json::object({{"assets", assets}})}
        }));
        const auto file = editor.project_directory() / editor.context().project()->file_name();
        const auto before = editor_test::read_text_file(file);
        const auto command = "asset.delete_folder";
        auto args = test.ask("", "", true);
        const auto initial = editor.ok(command, args);
        REQUIRE(initial.root()["referenceRows"].size() == 1);
        CHECK(initial.root()["referenceRows"][0]["asset"].as_string() == id);
        args.set("resolutions", core::json::array({core::json::object({{"asset", id}, {"action", "keep"}})}));
        const auto kept = editor.ok(command, args);
        CHECK(kept.root()["referenceRows"].size() == 2);
        CHECK_FALSE(kept.root()["ready"].as_bool());
        // Changing the parent choice retires the child's decision too.
        args.set("resolutions", core::json::array({
          core::json::object({{"asset", id}, {"action", "clear"}}),
          core::json::object({{"asset", test.sky}, {"action", "keep"}})
        }));
        const auto clear = editor.ok(command, args);
        CHECK(clear.root()["referenceRows"].size() == 1);
        CHECK(clear.root()["deleteCount"].as_u64() == 2);
        (void) editor.ok(command, test.confirm(args));
        CHECK_FALSE(std::filesystem::exists(paint));
        const auto &roots = editor.context().project()->description().alwaysInclude;
        REQUIRE(roots.size() == 1);
        CHECK(roots.front() == "assets://outside.bytes");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(std::filesystem::exists(paint));
    }

    TEST_CASE("asset.delete - an unknown class vetoes guessing about a list of UUID strings") {
        resolution_fixture test;
        (void) test.editor.ok("prefab.create", core::json::object({{"entity", test.sprite}, {"path", "item"}}));
        const auto file = test.assets / "item.prefab.json";
        auto saved = core::json::document::parse_file(file);
        CONJURE_REQUIRE_OK(saved);
        const auto script = core::json::object({
          {"class", "Game.Unavailable"}, {"fields", core::json::object({{"values", core::json::array({test.sky})}})}
        });
        REQUIRE(saved.value().set_pointer(
          "/archive/entities/0/components/conjure.scripting.script_component",
          core::json::object({{"scripts", core::json::array({script})}})
        ));
        CONJURE_REQUIRE_OK(saved.value().write_file(file, true));
        const auto original = editor_test::read_text_file(file);
        const auto preview = test.editor.ok("asset.delete", test.ask(""));
        const auto row = preview.root()["referenceRows"][0];
        CHECK_FALSE(row["reason"].as_string().empty());
        CHECK_FALSE(test.editor.send("asset.delete", test.ask("clear")).ok);
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(test.current() == test.sky);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("asset.delete - a known script list in a prefab and the live scene leaves ordinary strings alone") {
        using kind = scripting::script_field_kind;
        resolution_fixture test;
        auto &editor = test.editor;
        auto &classes = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting()).classes_mutable();
        scripting::script_class_info type = {};
        type.fullName = "Game.Art";
        type.hash = scripting::script_name_hash(type.fullName);
        const auto add = [&](std::string_view name, kind fieldKind) {
            auto &field = type.fields.emplace_back();
            field.name = std::string(name);
            field.hash = scripting::script_name_hash(name);
            field.kind = fieldKind;
        };
        add("label", kind::STRING);
        add("icons", kind::LIST);
        type.fields.back().elementKind = kind::ASSET;
        classes.begin_staging();
        CONJURE_REQUIRE_OK(classes.stage_class(std::move(type)));
        classes.commit_staging();
        const auto fields = core::json::object({
          {"icons", core::json::array({"", test.sky})}, {"label", test.sky}
        });
        (void) editor.ok("script.attach", core::json::object({
          {"entity", test.sprite}, {"className", "Game.Art"}, {"fields", fields}
        }));
        (void) editor.ok("prefab.create", core::json::object({{"entity", test.sprite}, {"path", "banner"}}));
        const auto file = test.assets / "banner.prefab.json";
        const auto before = editor_test::read_text_file(file);
        const auto verify = [&](std::string_view expected) {
            const auto disk = core::json::document::parse_file(file);
            CONJURE_REQUIRE_OK(disk);
            const auto saved = disk.value().root().at_pointer(
              "/archive/entities/0/components/conjure.scripting.script_component/scripts/0/fields"
            );
            const auto live = editor.ok("component.get", core::json::object({
              {"entity", test.sprite}, {"path", "script"}
            }));
            for (const auto view : {saved, live.root()["value"]["scripts"][0]["fields"]}) {
                REQUIRE(view["icons"].size() == 2);
                CHECK(view["icons"][1].as_string() == expected);
                CHECK(view["label"].as_string() == test.sky);
            }
        };
        (void) editor.ok("asset.delete", test.confirm(test.ask("clear")));
        verify("");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
        verify(test.sky);
    }
#endif

    TEST_CASE("asset.delete - removing a texture clears both material slots and preserves neighbouring bytes") {
        resolution_fixture test;
        const std::string original = "{ \"textures\" : { \"normal\":\"" + test.sky +
          "\", \"baseColour\":\"" + test.sky + "\" }, \"metallicFactor\": 0.5000 }\n";
        const auto file = test.assets / "paint.cmat";
        editor_test::write_file_with_folders(file, original);
        (void) test.editor.ok("asset.import", core::json::object({{"source", "paint.cmat"}}));
        (void) test.editor.ok("asset.delete", test.confirm(test.ask("clear")));
        CHECK(editor_test::read_text_file(file) ==
          "{ \"textures\" : { \"normal\":null, \"baseColour\":null }, \"metallicFactor\": 0.5000 }\n");
        (void) test.editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
    }

    TEST_CASE("asset.delete - an outside edit to the proposed replacement cancels consent") {
        resolution_fixture test;
        const auto stone = test.texture("stone.png");
        const auto request = test.confirm(test.ask("replace", stone));
        editor_test::write_file_with_folders(test.assets / "stone.png.meta", "outside");
        CHECK_FALSE(test.editor.send("asset.delete", request).ok);
        CHECK(test.current() == test.sky);
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        CHECK(editor_test::read_text_file(test.assets / "stone.png.meta") == "outside");
    }

    TEST_CASE("asset.delete - a late live conflict puts files and records back and leaves Undo retryable") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto stone = test.texture("stone.png");
        const auto other = test.texture("other.png");
        (void) editor.ok("prefab.create", core::json::object({{"entity", test.sprite}, {"path", "item"}}));
        const auto file = test.assets / "item.prefab.json";
        const auto before = editor_test::read_text_file(file);
        (void) editor.ok("asset.delete", test.confirm(test.ask("replace", stone)));
        const auto replaced = editor_test::read_text_file(file);
        const auto cursor = editor.context().undo().cursor();
        const auto change = [&](const std::string &id) {
            // Simulate a change to the live owner without appending another history entry.
            const command_request edit{"component.set", core::json::object({
              {"entity", test.sprite}, {"path", "sprite.texture"}, {"value", id}
            })};
            CONJURE_REQUIRE_OK(editor.context().dispatcher().dispatch_replays(std::span(&edit, 1), 0));
        };
        change(other);
        REQUIRE_FALSE(editor.send("history.undo").ok);
        CHECK(editor.context().undo().cursor() == cursor);
        CHECK(editor_test::read_text_file(file) == replaced);
        CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png"));
        CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png.meta"));
        CHECK_FALSE(editor.context().asset_database()->find_by_path("assets://box/sky.png").has_value());
        change(stone);
        (void) editor.ok("history.undo");
        CHECK(test.current() == test.sky);
        CHECK(editor_test::read_text_file(file) == before);
    }

    TEST_CASE("asset.delete - Redo rechecks the replacement before writing any references") {
        resolution_fixture test;
        const auto stone = test.texture("stone.png");
        (void) test.editor.ok("asset.delete", test.confirm(test.ask("replace", stone)));
        (void) test.editor.ok("history.undo");
        const auto file = test.assets / "stone.png";
        std::filesystem::rename(file, test.assets / "away.png");
        CHECK_FALSE(test.editor.send("history.redo").ok);
        CHECK(test.current() == test.sky);
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        std::filesystem::rename(test.assets / "away.png", file);
        (void) test.editor.ok("history.redo");
        CHECK(test.current() == stone);
    }

    TEST_CASE("asset.delete - a new user outside the editor blocks Redo until restored") {
        resolution_fixture test;
        const auto stone = test.texture("stone.png");
        const auto file = test.assets / "paint.cmat";
        const auto owner = [](const std::string &id) {
            return "{\"textures\":{\"baseColour\":\"" + id + "\"}}";
        };
        editor_test::write_file_with_folders(file, owner(stone));
        (void) test.editor.ok("asset.import", core::json::object({{"source", "paint.cmat"}}));
        (void) test.editor.ok("asset.delete", test.confirm(test.ask("clear")));
        (void) test.editor.ok("history.undo");
        editor_test::write_file_with_folders(file, owner(test.sky));
        CHECK_FALSE(test.editor.send("history.redo").ok);
        CHECK(test.current() == test.sky);
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        editor_test::write_file_with_folders(file, owner(stone));
        (void) test.editor.ok("history.redo");
        CHECK(test.current().empty());
    }

    TEST_CASE("asset.delete - Play cannot apply edits approved in the editor") {
        resolution_fixture test;
        const auto request = test.confirm(test.ask("clear"));
        (void) test.editor.ok("play.start");
        CHECK_FALSE(test.editor.send("asset.delete", request).ok);
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        (void) test.editor.ok("play.stop");
        CHECK(test.current() == test.sky);
    }

    TEST_CASE("asset.delete - a returning source and sidecar both invalidate missing consent") {
        resolution_fixture test;
        const auto path = test.assets / "box/sky.png";
        const auto meta = test.assets / "box/sky.png.meta";
        REQUIRE(std::filesystem::remove(path));
        REQUIRE(std::filesystem::remove(meta));
        const auto request = test.confirm(test.ask("clear"));
        SUBCASE("the source returned") {
            editor_test::write_file_with_folders(path, "new");
        }
        SUBCASE("another owner supplied metadata") {
            editor_test::write_file_with_folders(meta, "new");
        }
        CHECK_FALSE(test.editor.send("asset.delete", request).ok);
        CHECK(test.current() == test.sky);
        const auto &returned = std::filesystem::exists(path) ? path : meta;
        CHECK(editor_test::read_text_file(returned) == "new");
    }

    TEST_CASE("asset.delete - clearing a missing record never recreates the missing source") {
        resolution_fixture test;
        const auto path = test.assets / "box/sky.png";
        REQUIRE(std::filesystem::remove(path));
        (void) test.editor.ok("asset.delete", test.confirm(test.ask("clear")));
        CHECK(test.current().empty());
        (void) test.editor.ok("history.undo");
        CHECK(test.current() == test.sky);
        CHECK_FALSE(std::filesystem::exists(path));
    }
}
