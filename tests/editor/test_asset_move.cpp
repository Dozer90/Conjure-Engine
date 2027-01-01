#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/executable_path.h"
#include "conjure/core/hash.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/project.h"
#include "conjure/scene/scene_manager.h"
#include "editor/core/asset_move_files.h"
#include "editor/core/scene_autosave.h"

#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace conjure;
using namespace conjure::editor;

namespace {
    using editor_test::headless_editor;
    using editor_test::read_text_file;
    using editor_test::write_file_with_folders;

    core::json::document move_args(std::string_view from, std::string_view to) {
        auto moves = core::json::document::array();
        moves.push_back(core::json::object({{"from", from}, {"to", to}}));
        return core::json::object({{"moves", moves}});
    }

    core::json::document update_paths(headless_editor &editor, core::json::document args) {
        args.set("dryRun", true);
        const auto preview = editor.ok("asset.move", args);
        args.set("expected", preview.root()["expected"].as_string());
        args.set("dryRun", false);
        args.set("updateScripts", true);
        return editor.ok("asset.move", args);
    }

    void move_stored_widget(std::string_view child, std::string_view members = {}) {
        headless_editor editor = {};
        const auto assets = editor.project_directory() / "assets";
        constexpr std::string_view SLOT = "assets://ui/slot.ui.json";
        constexpr std::string_view MOVED = "assets://ui/other.ui.json";
        (void) editor.ok("ui.create", core::json::object({{"path", "assets://ui/hud.ui.json"}, {"kind", "SCREEN"}}));
        write_file_with_folders(assets / "ui/slot.ui.json",
          R"({"format":"conjure.ui","version":1,"kind":"WIDGET","nextNodeId":2,"nextMemberId":1,)"
          R"("contract":{"name":"Slot"},"root":{"id":1,"type":"panel"}})");
        (void) editor.ok("asset.import", core::json::object({{"source", "ui/slot.ui.json"}}));
        // An author can store a form ahead of import support. Even two mentions must follow the same Move.
        const auto path = assets / "ui/hud.ui.json";
        const auto source = std::format(
          R"({{"format":"conjure.ui","version":1,"kind":"SCREEN","nextNodeId":3,"nextMemberId":1,)"
          R"("contract":{{"name":"Hud"}},"root":{{"id":1,"type":"panel","children":[{{"id":2,{}}}]}}{}}})",
          child, members
        );
        write_file_with_folders(path, source);
        auto expected = source;
        for (auto at = expected.find(SLOT); at != std::string::npos; at = expected.find(SLOT, at + MOVED.size())) {
            expected.replace(at, SLOT.size(), MOVED);
        }
        REQUIRE(expected != source);
        const auto result = editor.ok("asset.move", move_args(SLOT, MOVED));
        CHECK(result.root()["scripts"].size() == 0);
        CHECK(read_text_file(path) == expected);
        (void) editor.ok("history.undo");
        CHECK(read_text_file(path) == source);
        (void) editor.ok("history.redo");
        CHECK(read_text_file(path) == expected);
    }

    editor_test::headless_editor_options with_scripts(std::string_view doors) {
        editor_test::headless_editor_options options = {};
        options.beforeStart = [source = std::string(doors)](const std::filesystem::path &project) {
            const auto root = project / "assets";
            (void) editor_test::write_tiny_png(root / "Art/Stone.png");
            write_file_with_folders(root / "Doors.cs", source);
            write_file_with_folders(root / "Plain.cs", "class Plain {}\n");
        };
        return options;
    }
}

TEST_SUITE("editor/asset_move") {

    TEST_CASE("asset.move - only whole arguments of the three recognised calls follow the folder") {
        const std::string keep =
          "MyScene.Load(\"assets://Art/Stone.png\");\n"
          "Other.Prefab.Find(@\"assets://Art/Stone.png\");\n"
          "Alias.Conjure.Scene.Load(\"assets://Art/Stone.png\");\n"
          "AssetRef<T> value = Other<T>.Find(\"assets://Art/Stone.png\");\n"
          "MyAssetRef<T>.Find(\"assets://Art/Stone.png\");\n"
          "Scene.Load(\"assets://Art\" /* part */ + suffix);\n"
          "Prefab.Find(@\"assets://Art\".ToString());\n";
        const auto calls = [](std::string_view folder) {
            return std::format(
              "return Scene.Load(\"assets://{0}/Stone.png\" /* ok */, true);\n"
              "Conjure . Prefab . Find(@\"assets://{0}/Stone.png\");\n"
              "global::Conjure.AssetRef<Conjure.Texture>.Find(\"\"\"assets://{0}/Stone.png\"\"\");\n",
              folder
            );
        };
        headless_editor editor(with_scripts(keep + calls("Art")));
        const auto moved = update_paths(editor, move_args("assets://Art", "assets://Wall"));
        const auto messages = moved.root()["scripts"];
        REQUIRE(messages.size() == 5);
        CHECK(moved.root()["scriptPaths"].as_u64() == 3);
        CHECK(messages[0].as_string() == "Doors.cs, line 10, loads Stone.png by its path.");
        CHECK(messages[1].as_string() == "Doors.cs, line 6, builds a path from Art. Change it by hand.");
        CHECK(messages[2].as_string() == "Doors.cs, line 7, builds a path from Art. Change it by hand.");
        CHECK(read_text_file(editor.project_directory() / "assets/Doors.cs") == keep + calls("Wall"));
    }

    TEST_CASE("asset.move - named path arguments are users and move with their files") {
        const auto source = [](std::string_view folder) {
            return std::format(
              "Scene.Load(path /* keep */ : \"assets://{0}/Stone.png\", additive: true);\n"
              "Conjure.Prefab.Find(path: @\"assets://{0}/Stone.png\");\n"
              "global::Conjure.AssetRef<Texture>.Find(path: \"\"\"assets://{0}/Stone.png\"\"\");\n"
              "Scene.Load(additive: Check(1, 2), path: \"assets://{0}/Stone.png\");\n"
              "Other.Scene.Load(path: \"assets://Art/Stone.png\");\n"
              "Scene.Load(flag ? path : \"assets://Art/Stone.png\");\n",
              folder
            );
        };
        headless_editor editor(with_scripts(source("Art")));
        const auto file = editor.project_directory() / "assets/Doors.cs";
        const auto preview = editor.ok("asset.delete", core::json::object({
          {"asset", "assets://Art/Stone.png"}, {"dryRun", true}, {"resolutions", core::json::document::array()}
        }));
        const auto rows = preview.root()["referenceRows"];
        REQUIRE(rows.size() == 1);
        CHECK(rows[0]["reason"].as_string() == "A source file needs this path. Keep it or move it safely.");
        CHECK_FALSE(rows[0]["canReplace"].as_bool(true));
        const auto moved = update_paths(editor, move_args("assets://Art", "assets://Wall"));
        CHECK(moved.root()["scriptPaths"].as_u64() == 4);
        CHECK(read_text_file(file) == source("Wall"));
        (void) editor.ok("history.undo");
        CHECK(read_text_file(file) == source("Art"));
    }

    TEST_CASE("asset.move - tracked scene paths follow Move, Undo and Redo in either named order") {
        const auto source = [](std::string_view folder) {
            return std::format(
              "Scene.Load(request: out _, path: \"assets://{0}/Stone.png\");\n"
              "global::Conjure.Scene.Load(@request: out var load, additive: Check(1, 2), @path: "
              "@\"assets://{0}/Stone.png\");\n"
              "Scene.Load(additive: Check(1, 2), request: out _, path: \"assets://{0}/Stone.png\");\n"
              "Scene.Load(\"assets://{0}/Stone.png\", out _);\n"
              "Other.Scene.Load(request: out _, path: \"assets://Art/Stone.png\");\n"
              "Scene.Load(request: out _, flag ? path : \"assets://Art/Stone.png\");\n",
              folder
            );
        };
        headless_editor editor(with_scripts(source("Art")));
        const auto file = editor.project_directory() / "assets/Doors.cs";
        const auto moved = update_paths(editor, move_args("assets://Art", "assets://Wall"));
        CHECK(moved.root()["scriptPaths"].as_u64() == 4);
        CHECK(read_text_file(file) == source("Wall"));
        (void) editor.ok("history.undo");
        CHECK(read_text_file(file) == source("Art"));
        (void) editor.ok("history.redo");
        CHECK(read_text_file(file) == source("Wall"));
    }

    TEST_CASE("asset.move - replay ignores a read-only bystander and a new script at the recorded path") {
        const std::string before = "Scene.Load(\"assets://Art/Stone.png\");\n";
        const std::string after = "Scene.Load(\"assets://Wall/Stone.png\");\n";
        headless_editor editor(with_scripts(before));
        const auto assets = editor.project_directory() / "assets";
        const auto doors = assets / "Doors.cs";
        const auto plain = assets / "Plain.cs";
        (void) update_paths(editor, move_args("assets://Art", "assets://Wall"));
        REQUIRE(read_text_file(doors) == after);
        std::error_code error = {};
        SUBCASE("a script the move never touched can acquire a reference and become read-only") {
            write_file_with_folders(plain, after);
            const auto mode = std::filesystem::status(plain, error).permissions();
            REQUIRE_FALSE(error);
            std::filesystem::permissions(plain, std::filesystem::perms::owner_read, error);
            REQUIRE_FALSE(error);
            const auto undone = editor.send("history.undo");
            std::filesystem::permissions(plain, mode, error);
            REQUIRE_FALSE(error);
            REQUIRE_MESSAGE(undone.ok, undone.errorMessage);
            CHECK(read_text_file(doors) == before);
            CHECK(read_text_file(plain) == after);
        }
        SUBCASE("a replacement with the very same bytes has its own identity") {
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const auto id = database.find_by_path("assets://Doors.cs");
            REQUIRE(id.has_value());
            REQUIRE(std::filesystem::remove(assets / "Doors.cs.meta", error));
            REQUIRE_FALSE(error);
            CONJURE_REQUIRE_OK(database.scan());
            const auto changed = database.find_by_path("assets://Doors.cs");
            REQUIRE(changed.has_value());
            REQUIRE(changed != id);
            (void) editor.ok("history.undo");
            CHECK(std::filesystem::exists(assets / "Art/Stone.png"));
            CHECK(read_text_file(doors) == after);
            write_file_with_folders(doors, before);
            (void) editor.ok("history.redo");
            CHECK(read_text_file(doors) == before);
        }
    }

    TEST_CASE("asset.move - both preview answers cover the same four literals and keep every other byte") {
        const auto script = [](bool moved) {
            const auto path = moved ? "assets://Art/Old Stone.png" : "assets://Art/Stone.png";
            const auto escaped = moved ? path : "assets://Art/St\\u006fne.png";
            return std::format(
              "\xEF\xBB\xBF// Scene.Load(\"assets://Art/Stone.png\")\r\n"
              "/* Prefab.Find(\"assets://Art/Stone.png\")\r\n */\r\n"
              "Scene.Load(\"{0}\");\r\n"
              "Prefab.Find(@\"{0}\");\r\n"
              "AssetRef<Texture>.Find(\"\"\"{0}\"\"\"); Log.Info(\"assets://Art/Stone.png\");\r\n"
              "Scene.Load(\"{1}\"); Scene.Load(\"assets://other.png\");\r\n",
              path, escaped
            );
        };
        const auto before = script(false);
        const auto after = script(true);
        headless_editor editor(with_scripts(before));
        const auto root = editor.project_directory() / "assets";
        const auto source = root / "Doors.cs";
        const auto meta = read_text_file(root / "Art/Stone.png.meta");
        auto args = move_args("assets://Art/Stone.png", "assets://Art/Old Stone.png");
        const usize cursor = editor.context().undo().cursor();
        args.set("dryRun", true);
        const auto preview = editor.ok("asset.move", args);
        args.set("updateScripts", true);
        const auto update = editor.ok("asset.move", args);
        const auto token = preview.root()["expected"].as_string();
        REQUIRE_FALSE(token.empty());
        REQUIRE(token == update.root()["expected"].as_string());
        REQUIRE(preview.root()["scriptPaths"].as_u64() == 4);
        REQUIRE(update.root()["scriptPaths"].as_u64() == 4);
        const auto warnings = preview.root()["scripts"];
        REQUIRE(warnings.size() == 4);
        for (usize i = 0; i < warnings.size(); ++i) {
            CHECK(warnings[i].as_string() == std::format("Doors.cs, line {}, loads Stone.png by its path.", i + 4));
        }
        CHECK(preview.root()["documents"].as_u64() == 0);
        CHECK(update.root()["documents"].as_u64() == 1);
        args.set("dryRun", false);
        CHECK(editor.fail("asset.move", args) == protocol_error_code::STALE_STATE);
        CHECK(editor.context().undo().cursor() == cursor);
        CHECK(read_text_file(source) == before);
        CHECK(std::filesystem::exists(root / "Art/Stone.png"));
        args.set("expected", token);
        SUBCASE("leave scripts alone") {
            args.set("updateScripts", false);
            (void) editor.ok("asset.move", args);
            CHECK(read_text_file(source) == before);
            CHECK(read_text_file(root / "Art/Old Stone.png.meta") == meta);
            (void) editor.ok("history.undo");
            CHECK(read_text_file(source) == before);
            CHECK(read_text_file(root / "Art/Stone.png.meta") == meta);
        }
        SUBCASE("update scripts in the same step") {
            (void) editor.ok("asset.move", args);
            CHECK(editor.context().undo().cursor() == cursor + 1);
            CHECK(read_text_file(source) == after);
            CHECK(read_text_file(root / "Art/Old Stone.png.meta") == meta);
            (void) editor.ok("history.undo");
            CHECK(editor.context().undo().cursor() == cursor);
            CHECK(read_text_file(source) == before);
            CHECK(read_text_file(root / "Art/Stone.png.meta") == meta);
            (void) editor.ok("history.redo");
            CHECK(read_text_file(source) == after);
            CHECK(read_text_file(root / "Art/Old Stone.png.meta") == meta);
        }
        SUBCASE("same warning lines but different script bytes") {
            write_file_with_folders(source, before + "// edited outside\r\n");
            CHECK(editor.fail("asset.move", args) == protocol_error_code::STALE_STATE);
            CHECK(read_text_file(source) == before + "// edited outside\r\n");
            CHECK(read_text_file(root / "Art/Stone.png.meta") == meta);
        }
        SUBCASE("same script bytes but a different asset ID") {
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(root / "Doors.cs.meta", error));
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            CONJURE_REQUIRE_OK(database.scan());
            CHECK(editor.fail("asset.move", args) == protocol_error_code::STALE_STATE);
            CHECK(read_text_file(source) == before);
            CHECK(read_text_file(root / "Art/Stone.png.meta") == meta);
        }
    }

    TEST_CASE("asset.move - a moved script keeps outside edits on Undo and Redo of both folders") {
        const std::string before = "Scene.Load(\"assets://Art/Stone.png\");\n";
        const std::string moved = "Scene.Load(\"assets://Wall/Stone.png\");\n";
        editor_test::headless_editor_options options = {};
        options.beforeStart = [&](const std::filesystem::path &project) {
            (void) editor_test::write_tiny_png(project / "assets/Art/Stone.png");
            write_file_with_folders(project / "assets/Code/Doors.cs", before);
        };
        headless_editor editor(options);
        const auto root = editor.project_directory() / "assets";
        auto args = move_args("assets://Art", "assets://Wall");
        auto moves = core::json::document::from_value(args.root()["moves"]);
        moves.push_back(core::json::object({{"from", "assets://Code"}, {"to", "assets://Source"}}));
        args.set("moves", moves);
        (void) update_paths(editor, args);
        CHECK(read_text_file(root / "Source/Doors.cs") == moved);
        write_file_with_folders(root / "Source/Doors.cs", "// added\n" + moved);
        (void) editor.ok("history.undo");
        CHECK(read_text_file(root / "Code/Doors.cs") == "// added\n" + before);
        write_file_with_folders(root / "Code/Doors.cs", "// added\n" + before + "// and kept\n");
        (void) editor.ok("history.redo");
        CHECK(read_text_file(root / "Source/Doors.cs") == "// added\n" + moved + "// and kept\n");
        CHECK(std::filesystem::exists(root / "Wall/Stone.png"));
    }

    TEST_CASE("asset.move - recovery reunites a split pair and restores only the script the move wrote") {
        headless_editor editor = {};
        const auto project = editor.project_directory();
        const auto assets = project / "assets";
        const auto session = project / ".conjure/undo/interrupted";
        const auto original = session / "asset-move-0.original";
        const auto script = assets / "Doors.cs";
        const std::string before = "Scene.Load(\"assets://Art/Stone.png\");\r\n";
        const std::string after = "Scene.Load(\"assets://Stone.png\");\r\n";
        const auto digest = [](std::string_view value) {
            return std::format("{:016x}", core::hash::fnv1a64(value));
        };
        write_file_with_folders(original, before);
        write_file_with_folders(script, after);
        write_file_with_folders(assets / "Stone.png.meta", "sidecar");
        std::string current = "Art/Stone.png";
        bool outside = false;
        SUBCASE("power lost after just the sidecar moved") {
            REQUIRE_FALSE(std::filesystem::exists(assets / "Stone.png"));
        }
        SUBCASE("power lost after both moves and the old parent has disappeared") {
            current = "Stone.png";
        }
        SUBCASE("another program edited the script before startup") {
            outside = true;
            write_file_with_folders(script, after + "// keep");
        }
        write_file_with_folders(assets / current, "source");
        const auto names = core::json::array({
          core::json::object({{"from", "Art/Stone.png.meta"}, {"to", "Stone.png.meta"}, {"dir", false}}),
          core::json::object({{"from", "Art/Stone.png"}, {"to", "Stone.png"}, {"dir", false}}),
        });
        const auto documents = core::json::array({core::json::object({
          {"name", "Doors.cs"}, {"before", digest(before)}, {"after", digest(after)},
        })});
        const auto note = core::json::object({{"assets", "assets"}, {"moves", names}, {"documents", documents}});
        write_file_with_folders(session / "asset-move.json", note.to_string());
        REQUIRE(moving::pending(session));
        std::vector<std::string> warnings = {};
        CONJURE_REQUIRE_OK(moving::recover({project, assets}, session, &warnings));
        CHECK_FALSE(moving::pending(session));
        CHECK(read_text_file(assets / "Art/Stone.png") == "source");
        CHECK(read_text_file(assets / "Art/Stone.png.meta") == "sidecar");
        CHECK_FALSE(std::filesystem::exists(assets / "Stone.png.meta"));
        CHECK_FALSE(std::filesystem::exists(assets / "Stone.png"));
        CHECK(moving::disputed(session) == outside);
        if (outside) {
            CHECK(read_text_file(script) == after + "// keep");
            CHECK(read_text_file(original) == before);
            REQUIRE(warnings.size() == 1);
            CHECK(warnings.front().find("Doors.cs") != std::string::npos);
            CHECK(warnings.front().find("asset-move-0.original") != std::string::npos);
        } else {
            CHECK(read_text_file(script) == before);
            CHECK(warnings.empty());
        }
    }

    TEST_CASE("asset.move - recovery follows a project file that got its new name after the interruption") {
        headless_editor editor = {};
        const auto project = editor.project_directory();
        const auto assets = project / "assets";
        const auto session = project / ".conjure/undo/interrupted";
        const auto original = session / "asset-move-0.original";
        const auto file = project / "project.cnjr";
        REQUIRE_FALSE(std::filesystem::exists(project / "project.json"));
        const auto before = read_text_file(file);
        const auto after = before + "\n";
        const auto digest = [](std::string_view value) {
            return std::format("{:016x}", core::hash::fnv1a64(value));
        };
        write_file_with_folders(original, before);
        write_file_with_folders(file, after);
        write_file_with_folders(assets / "Stone.png", "source");
        bool several = false;
        SUBCASE("the folder holds one project file") {}
        SUBCASE("two could be the one, so neither changes") {
            several = true;
            write_file_with_folders(project / "other.cnjr", after);
        }
        // An older editor left the project file's name out.
        const auto note = core::json::object({
          {"assets", "assets"},
          {"moves", core::json::array({
            core::json::object({{"from", "Art/Stone.png"}, {"to", "Stone.png"}, {"dir", false}}),
          })},
          {"documents", core::json::array({core::json::object({
            {"name", ""}, {"before", digest(before)}, {"after", digest(after)},
          })})},
        });
        write_file_with_folders(session / "asset-move.json", note.to_string());
        std::vector<std::string> warnings = {};
        CONJURE_REQUIRE_OK(moving::recover({project, assets}, session, &warnings));
        CHECK_FALSE(moving::pending(session));
        CHECK(read_text_file(assets / "Art/Stone.png") == "source");
        CHECK(moving::disputed(session) == several);
        CHECK(warnings.empty() != several);
        CHECK(read_text_file(file) == (several ? after : before));
        if (several) {
            CHECK(read_text_file(project / "other.cnjr") == after);
            CHECK(read_text_file(original) == before);
        }
    }

    TEST_CASE("asset.move - save and Undo follow a case-only rename of the open scene without clearing edits") {
        headless_editor editor = {};
        const auto projectFile = editor.project_directory() / "project.cnjr";
        (void) editor.ok("scene.save");
        auto &context = editor.context();
        const auto before = read_text_file(projectFile);
        const auto path = "assets://scenes/Test.scene.json";
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto id = database.find_by_path(editor_test::TEST_SCENE);
        REQUIRE(id.has_value());
        const auto wrong = move_args(editor_test::TEST_SCENE, "assets://scenes/Test.json");
        CHECK_FALSE(editor.send("asset.move", wrong).ok);
        const auto args = move_args(editor_test::TEST_SCENE, path);
        (void) editor.ok("asset.move", args);
        CHECK(context.scene_path() == path);
        CHECK(database.find_by_path(path) == id);
        const auto &project = CONJURE_REQUIRE_NOT_NULL(context.project());
        CHECK(project.description().startupScene == "scenes/Test.scene.json");
        CHECK(editor.ok("scene.save").root()["path"].as_string() == path);
        context.set_scene_dirty(true);
        (void) editor.ok("history.undo");
        CHECK(context.scene_dirty());
        CHECK(context.scene_path() == editor_test::TEST_SCENE);
        CHECK(database.find_by_path(editor_test::TEST_SCENE) == id);
        CHECK(read_text_file(projectFile) == before);
        (void) editor.ok("history.redo");
        CHECK(context.scene_dirty());
        CHECK(context.scene_path() == path);
        CHECK(project.description().startupScene == "scenes/Test.scene.json");
    }

    TEST_CASE("asset.move - scripts and a recovery copy know the open scene by its new name and by its old one again") {
        constexpr std::string_view RENAMED = "assets://scenes/renamed.scene.json";
        headless_editor editor = {};
        auto &context = editor.context();
        const auto load = [&](std::string_view path) {
            (void) editor.ok("scene.open", core::json::object({{"path", path}, {"discard", true}}));
        };
        // What scripts read as Scene.ActivePath.
        const auto active = [&] {
            const auto loaded = context.scene_manager().loaded_scenes();
            REQUIRE(loaded.size() == 1);
            return loaded.front().path;
        };
        (void) editor.ok("scene.save");
        load(editor_test::TEST_SCENE);
        scene_autosave::begin(context);
        REQUIRE(active() == editor_test::TEST_SCENE);
        (void) editor.ok("asset.move", move_args(editor_test::TEST_SCENE, RENAMED));
        CHECK(active() == RENAMED);
        (void) editor.create_entity("Saved");
        (void) editor.ok("scene.save");
        // Without the saved entity the scene has an unsaved change again, and the move can be undone below it.
        (void) editor.ok("history.undo");
        REQUIRE(context.scene_dirty());
        CONJURE_REQUIRE_NOT_NULL(scene_autosave::get(context)).tick(context, true);
        (void) editor.ok("history.undo");
        auto name = editor_test::TEST_SCENE;
        SUBCASE("after Undo") {}
        SUBCASE("after Redo") {
            (void) editor.ok("history.redo");
            name = RENAMED;
        }
        REQUIRE(context.scene_path() == name);
        CHECK(context.scene_dirty());
        CHECK(active() == name);
        // A crash leaves the copy as it is on disk now.
        (void) scene_autosave::detach(context);
        load(name);
        scene_autosave::begin(context);
        auto &autosave = CONJURE_REQUIRE_NOT_NULL(scene_autosave::get(context));
        CHECK(CONJURE_REQUIRE_NOT_NULL(autosave.offer()).path == name);
        CONJURE_REQUIRE_OK(autosave.open_copy(context));
        CHECK(context.scene_path() == name);
    }

    TEST_CASE("asset.move - Undo of a move leaves no recovery copy of a scene that is as it was saved") {
        headless_editor editor = {};
        auto &context = editor.context();
        (void) editor.ok("scene.save");
        scene_autosave::begin(context);
        (void) editor.ok("asset.move", move_args(editor_test::TEST_SCENE, "assets://scenes/renamed.scene.json"));
        (void) editor.create_entity("Unsaved");
        CONJURE_REQUIRE_NOT_NULL(scene_autosave::get(context)).tick(context, true);
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        REQUIRE(context.scene_path() == editor_test::TEST_SCENE);
        CHECK_FALSE(context.scene_dirty());
        (void) scene_autosave::detach(context);
        scene_autosave::begin(context);
        CHECK(CONJURE_REQUIRE_NOT_NULL(scene_autosave::get(context)).offer() == nullptr);
    }

    TEST_CASE("asset.move - dirty scenes and Play refuse a move before changing files or history") {
        headless_editor editor = {};
        (void) editor.ok("scene.save");
        SUBCASE("unsaved scene") {
            (void) editor.create_entity("unsaved");
        }
        SUBCASE("playing") {
            (void) editor.ok("play.start");
        }
        SUBCASE("paused") {
            (void) editor.ok("play.start");
            (void) editor.ok("play.pause");
        }
        const auto before = editor_test::project_file_snapshot(editor.project_directory());
        const auto cursor = editor.context().undo().cursor();
        const auto refused = editor.send("asset.move", move_args("assets://scenes", "assets://Levels"));
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(editor_test::project_file_snapshot(editor.project_directory()) == before);
        CHECK(editor.context().undo().cursor() == cursor);
    }

    TEST_CASE("asset.move - a folder absorbs selected children and moves 2000 files in one history step") {
        headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        constexpr u32 COUNT = 2000;
        for (u32 i = 0; i < COUNT; ++i) {
            write_file_with_folders(root / "Box/nested" / std::format("{}.txt", i), std::to_string(i));
        }
        const auto args = core::json::object({{"moves", core::json::array({
          core::json::object({{"from", "assets://Box/nested"}, {"to", "assets://Orphan"}}),
          core::json::object({{"from", "assets://Box"}, {"to", "assets://Packed"}}),
        })}});
        auto &history = editor.context().undo();
        const usize cursor = history.cursor();
        std::vector<editor_context::asset_folder_moves> notifications = {};
        const auto watch = editor.context().on_asset_folders_moved().subscribe([&](const auto &moved) {
            notifications.push_back(moved);
        });
        const auto result = editor.ok("asset.move", args);
        CHECK(result.root()["files"].as_u64() == COUNT);
        REQUIRE(result.root()["moves"].size() == 1);
        CHECK(history.cursor() == cursor + 1);
        CHECK_FALSE(std::filesystem::exists(root / "Box"));
        CHECK_FALSE(std::filesystem::exists(root / "Orphan"));
        const auto check = [&](std::string_view folder) {
            for (u32 i = 0; i < COUNT; ++i) {
                CHECK(read_text_file(root / folder / "nested" / std::format("{}.txt", i)) == std::to_string(i));
            }
        };
        check("Packed");
        write_file_with_folders(root / "Packed/new.txt", "outside");
        (void) editor.ok("history.undo");
        CHECK(history.cursor() == cursor);
        check("Box");
        CHECK(read_text_file(root / "Box/new.txt") == "outside");
        (void) editor.ok("history.redo");
        CHECK(history.cursor() == cursor + 1);
        check("Packed");
        CHECK(read_text_file(root / "Packed/new.txt") == "outside");
        REQUIRE(notifications.size() == 3);
        CHECK(notifications[0] == editor_context::asset_folder_moves{{"Box", "Packed"}});
        CHECK(notifications[1] == editor_context::asset_folder_moves{{"Packed", "Box"}});
        CHECK(notifications[2] == notifications[0]);
    }

    TEST_CASE("asset.move - preflight refuses unsafe sources and occupied destinations without a partial move") {
        headless_editor editor = {};
        const auto assets = editor.project_directory() / "assets";
        const auto file = editor_test::write_tiny_png(assets / "Box/Stone.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "Box/Stone.png"}}));
        const auto from = "assets://Box/Stone.png";
        const auto to = "assets://Gem.png";
        auto args = move_args(from, to);
        std::error_code error = {};
        SUBCASE("missing sidecar") {
            REQUIRE(std::filesystem::remove(assets / "Box/Stone.png.meta", error));
        }
        SUBCASE("an occupant at the sidecar name") {
            write_file_with_folders(assets / "Gem.png.meta", "owned by another tool");
        }
        SUBCASE("taken visible destination") {
            write_file_with_folders(assets / "Gem.png", "outside");
        }
        SUBCASE("source renamed outside the editor") {
            std::filesystem::rename(file, assets / "other.png", error);
            REQUIRE_FALSE(error);
        }
        SUBCASE("reserved device") {
            args = move_args(from, "assets://CON.png");
        }
        SUBCASE("folder into its descendant") {
            args = move_args("assets://Box", "assets://Box/More");
        }
        SUBCASE("a copy given its owner's sidecar") {
            (void) editor_test::write_tiny_png(assets / "Copy.png");
            write_file_with_folders(assets / "Copy.png.meta", read_text_file(assets / "Box/Stone.png.meta"));
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            editor.log().allow_errors();   // The scan diagnoses the duplicate.
            CONJURE_REQUIRE_OK(database.scan());
            const auto copy = database.find_by_path("assets://Copy.png");
            REQUIRE(copy.has_value());
            REQUIRE(database.status_of(*copy) == assets::asset_record_status::DUPLICATE_UUID);
            args = move_args("assets://Copy.png", to);
            args.set("dryRun", true);
        }
        SUBCASE("same source twice") {
            const auto first = core::json::object({{"from", from}, {"to", to}});
            const auto second = core::json::object({{"from", from}, {"to", "assets://Other.png"}});
            args.set("moves", core::json::array({first, second}));
        }
        SUBCASE("different mount") {
            args = move_args(from, "engine://Gem.png");
        }
        const auto before = editor_test::project_file_snapshot(editor.project_directory());
        const usize cursor = editor.context().undo().cursor();
        const auto refused = editor.send("asset.move", args);
        CHECK_FALSE(refused.ok);
        if (args.root()["dryRun"].as_bool()) {
            CHECK(refused.errorMessage.find("Copy.png") != std::string::npos);
        }
        if (args.root()["moves"][0]["to"].as_string() == "assets://CON.png") {
            CHECK(refused.errorMessage.find("reserved name") != std::string::npos);
        }
        CHECK(editor.context().undo().cursor() == cursor);
        CHECK(editor_test::project_file_snapshot(editor.project_directory()) == before);
    }

    TEST_CASE("asset.move - redirecting the destination folder after preview never writes outside Assets") {
        headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto target = root / "assets/Target";
        const auto outside = root / "Outside";
        write_file_with_folders(outside / "keep", "outside");
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "Target"}}));
        (void) editor_test::write_tiny_png(root / "assets/Stone.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "Stone.png"}}));
        auto args = move_args("assets://Stone.png", "assets://Target/Stone.png");
        args.set("dryRun", true);
        const auto preview = editor.ok("asset.move", args);
        args.set("expected", preview.root()["expected"]);
        args.set("dryRun", false);
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(target, error));
        const auto made = testing::link_folder(outside, target);
        REQUIRE_MESSAGE(made.empty(), made);
        const auto result = editor.send("asset.move", args);
        CHECK_FALSE(result.ok);
        CHECK(result.errorCode == protocol_error_code::STALE_STATE);
        CHECK(read_text_file(outside / "keep") == "outside");
        CHECK_FALSE(std::filesystem::exists(outside / "Stone.png"));
        CHECK_FALSE(std::filesystem::exists(outside / "Stone.png.meta"));
        CHECK(std::filesystem::exists(root / "assets/Stone.png"));
        CHECK(std::filesystem::exists(root / "assets/Stone.png.meta"));
    }

    TEST_CASE("asset.move - Properties or a lost write permission stops a confirmed move until cleared") {
        headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        const auto file = editor_test::write_tiny_png(root / "Box/Stone.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "Box/Stone.png"}}));
        std::string pending = "assets://Boxes/Stone.png";
        const auto query = std::make_shared<editor_context::pending_import_query>(
          [&](editor_context &) { return pending; }
        );
        editor.context().set_pending_import_query(query);
        auto args = move_args("assets://Box", "assets://Bag");
        args.set("dryRun", true);
        const auto preview = editor.ok("asset.move", args);
        args.set("expected", preview.root()["expected"]);
        args.set("dryRun", false);
        SUBCASE("pending import edit under the moved folder") {
            pending += ", assets://Box/Stone.png";
            const auto response = editor.send("asset.move", args);
            CHECK_FALSE(response.ok);
            CHECK(response.errorMessage.find("Apply or Revert") != std::string::npos);
            pending.clear();
        }
        SUBCASE("read-only source after preview") {
            std::error_code error = {};
            const auto mode = std::filesystem::status(file, error).permissions();
            REQUIRE_FALSE(error);
            std::filesystem::permissions(file, std::filesystem::perms::owner_read, error);
            REQUIRE_FALSE(error);
            const auto response = editor.send("asset.move", args);
            std::filesystem::permissions(file, mode, error);
            REQUIRE_FALSE(error);
            CHECK_FALSE(response.ok);
            CHECK(response.errorMessage.find("read-only") != std::string::npos);
        }
        CHECK(std::filesystem::exists(file));
        CHECK_FALSE(std::filesystem::exists(root / "Bag"));
        (void) editor.ok("asset.move", move_args("assets://Box", "assets://Bag"));
        CHECK(std::filesystem::exists(root / "Bag/Stone.png"));
    }

    TEST_CASE("asset.move - a held source restores the sidecar and permits another attempt") {
        headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        const auto file = editor_test::write_tiny_png(root / "Box/Stone.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "Box/Stone.png"}}));
        const auto before = read_text_file(root / "Box/Stone.png.meta");
        const auto cursor = editor.context().undo().cursor();
        const auto args = move_args("assets://Box/Stone.png", "assets://Stone.png");
        {
            const editor_test::replace_blocker hold(file);
            if (!hold.active()) {
                return;
            }
            CHECK_FALSE(editor.send("asset.move", args).ok);
        }
        CHECK(std::filesystem::exists(file));
        CHECK(read_text_file(root / "Box/Stone.png.meta") == before);
        CHECK_FALSE(std::filesystem::exists(root / "Stone.png.meta"));
        CHECK(editor.context().undo().cursor() == cursor);
        (void) editor.ok("asset.move", args);
        CHECK(read_text_file(root / "Stone.png.meta") == before);
    }

    TEST_CASE("asset.move - a stored nested widget follows its source") {
        move_stored_widget(R"("use":"assets://ui/slot.ui.json")");
    }

    TEST_CASE("asset.move - a stored spawn list follows its source") {
        move_stored_widget(R"("type":"panel")", R"(,"spawns":["assets://ui/slot.ui.json"])");
    }

    TEST_CASE("asset.move - a stored repeat template follows its source") {
        move_stored_widget(
          R"("type":"wrap","repeat":{"source":"input.prompts","key":"Action","template":"assets://ui/slot.ui.json"})"
        );
    }

    TEST_CASE("asset.move - a stored drag preview follows its source") {
        move_stored_widget(
          R"("type":"panel","dragSource":{"type":"Item","preview":{"use":"assets://ui/slot.ui.json"}})",
          R"(,"spawns":["assets://ui/slot.ui.json"])"
        );
    }

    TEST_CASE("asset.move - a stored spawn action follows its source") {
        move_stored_widget(
          R"("type":"button")",
          R"(,"spawns":["assets://ui/slot.ui.json"],"routes":[{"node":2,"on":"clicked",)"
          R"("do":[{"do":"spawn","use":"assets://ui/slot.ui.json","into":1}]}])"
        );
    }

    TEST_CASE("asset.move - a widget follows its base without inheriting edits to a caption") {
        headless_editor editor = {};
        const auto assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "ui/Stone.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "ui/Stone.png"}}));
        const std::string base = R"({
          "format":"conjure.ui","version":1,"kind":"WIDGET","nextNodeId":2,"nextMemberId":2,
          "contract":{"name":"Row","properties":[
            {"id":1,"name":"Picture","kind":"ASSET","default":"assets://ui/Stone.png"}]},
          "root":{"id":1,"type":"panel"}
        })";
        // In the two source files, /contract/properties/0/default means two different things.
        const std::string derived = R"({
          "format":"conjure.ui","version":1,"kind":"WIDGET","extends":"assets://ui/row.ui.json",
          "nextNodeId":1,"nextMemberId":3,"contract":{"name":"FancyRow","properties":[
            {"id":1,"name":"Caption","kind":"STRING","default":"assets://ui/Stone.png"},
            {"id":2,"name":"Portrait","kind":"ASSET","default":"assets://ui/Stone.png"}]}
        })";
        write_file_with_folders(assets / "ui/row.ui.json", base);
        (void) editor.ok("asset.import", core::json::object({{"source", "ui/row.ui.json"}}));
        write_file_with_folders(assets / "fancy.ui.json", derived);
        (void) editor.ok("asset.import", core::json::object({{"source", "fancy.ui.json"}}));

        const auto id = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database()).find_by_path(
          "assets://ui/row.ui.json"
        );
        REQUIRE(id.has_value());
        auto ask = core::json::object({
          {"asset", id->to_string()}, {"dryRun", true}, {"resolutions", core::json::document::array()}
        });
        const auto preview = editor.ok("asset.delete", ask);
        const auto rows = preview.root()["referenceRows"];
        REQUIRE(rows.size() == 1);
        CHECK_FALSE(rows[0]["reason"].as_string().empty());
        CHECK(rows[0]["reason"].as_string() == "A source file needs this path. Keep it or move it safely.");
        CHECK_FALSE(rows[0]["canReplace"].as_bool());
        ask.set("resolutions", core::json::array({
          core::json::object({{"asset", id->to_string()}, {"action", "clear"}})
        }));
        CHECK_FALSE(editor.send("asset.delete", ask).ok);

        const auto other = editor.context().asset_database()->find_by_path("assets://fancy.ui.json");
        REQUIRE(other.has_value());
        ask.set("resolutions", core::json::array({
          core::json::object({{"asset", id->to_string()}, {"action", "replace"}, {"to", other->to_string()}})
        }));
        CHECK_FALSE(editor.send("asset.delete", ask).ok);
        CHECK(read_text_file(assets / "fancy.ui.json") == derived);
        (void) editor.ok("asset.move", move_args("assets://ui", "assets://screens"));
        for (int pass = 0; pass < 2; ++pass) {
            const auto parent = core::json::document::parse(read_text_file(assets / "screens/row.ui.json"));
            const auto child = core::json::document::parse(read_text_file(assets / "fancy.ui.json"));
            CONJURE_REQUIRE_OK(parent);
            CONJURE_REQUIRE_OK(child);
            CHECK(parent.value().root()["contract"]["properties"][0]["default"].as_string() ==
              "assets://screens/Stone.png");
            CHECK(child.value().root()["extends"].as_string() == "assets://screens/row.ui.json");
            const auto properties = child.value().root()["contract"]["properties"];
            CHECK(properties[0]["default"].as_string() == "assets://ui/Stone.png");
            CHECK(properties[1]["default"].as_string() == "assets://screens/Stone.png");
            (void) editor.ok("history.undo");
            CHECK(read_text_file(assets / "ui/row.ui.json") == base);
            CHECK(read_text_file(assets / "fancy.ui.json") == derived);
            (void) editor.ok("history.redo");
        }
    }

    TEST_CASE("asset.move - UI registry, default font, project icon and export roots follow one move and guard Redo") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        options.extraProjectJson = R"("ui":{"default_font":"assets://fonts/game.font.json"},)"
          R"("assets":{"always_include":["assets://ui/Stone.png"]},"icon":"assets://ui/Stone.png")";
        options.beforeStart = [](const std::filesystem::path &project) {
            const auto fonts = project / "assets/fonts";
            write_file_with_folders(
              fonts / "game.font.json",
              R"({"format":"conjure.font","version":1,"faces":{"regular":"game.ttf"},"render":{"mode":"DYNAMIC"}})"
            );
            std::error_code error = {};
            std::filesystem::copy_file(
              core::executable_directory() / "engine/fonts/inter/Inter-Regular.ttf", fonts / "game.ttf", error
            );
            REQUIRE_FALSE(error);
            (void) editor_test::write_tiny_png(project / "assets/ui/Stone.png");
        };
        headless_editor editor(options);
        constexpr std::string_view HUD = "assets://ui/hud.ui.json";
        const auto created = editor.ok("ui.create", core::json::object({{"path", HUD}, {"kind", "SCREEN"}}));
        const auto ops = core::json::document::parse(R"([
          {"op":"add_node","parent":"Root","node":{"type":"image","name":"Icon"}},
          {"op":"set","node":"Icon","prop":"image","value":"assets://ui/Stone.png"}
        ])");
        CONJURE_REQUIRE_OK(ops);
        (void) editor.ok("ui.edit", core::json::object({
          {"path", HUD}, {"expectedRevision", created.root()["documentRevision"].as_string()}, {"ops", ops.value()}
        }));
        // ui.create starts with an empty registry. Register this screen before moving its folder.
        const auto folder = editor.project_directory() / "assets";
        write_file_with_folders(folder / "ui/project.uiregistry.json", R"({
          "format":"conjure.ui_registry","version":1,
          "instances":[{"name":"Hud","asset":"assets://ui/hud.ui.json","create":"STARTUP"}]
        })");
        (void) editor.ok("asset.reimport", core::json::object({{"asset", "assets://ui/project.uiregistry.json"}}));
        const auto before = editor_test::project_file_snapshot(editor.project_directory());
        const auto &project = CONJURE_REQUIRE_NOT_NULL(editor.context().project());
        const auto args = core::json::object({{"moves", core::json::array({
          core::json::object({{"from", "assets://ui"}, {"to", "assets://screens"}}),
          core::json::object({{"from", "assets://fonts/game.font.json"}, {"to", "assets://fonts/body.font.json"}}),
        })}});
        const auto moved = editor.ok("asset.move", args);
        CHECK(moved.root()["documents"].as_u64() == 3);
        CHECK(project.description().ui.defaultFont == "assets://fonts/body.font.json");
        CHECK(project.description().ui.registry == "assets://screens/project.uiregistry.json");
        REQUIRE(project.description().alwaysInclude.size() == 1);
        CHECK(project.description().alwaysInclude.front() == "assets://screens/Stone.png");
        CHECK(project.description().icon == "assets://screens/Stone.png");
        const auto registry = read_text_file(folder / "screens/project.uiregistry.json");
        CHECK(registry.find("assets://screens/hud.ui.json") != std::string::npos);
        const auto text = read_text_file(folder / "screens/hud.ui.json");
        CHECK(text.find("assets://screens/Stone.png") != std::string::npos);
        (void) editor.ok("history.undo");
        CHECK(editor_test::project_file_snapshot(editor.project_directory()) == before);
        CHECK(project.description().ui.defaultFont == "assets://fonts/game.font.json");
        CHECK(project.description().ui.registry == "assets://ui/project.uiregistry.json");
        CHECK(project.description().icon == "assets://ui/Stone.png");
        const auto hud = folder / "ui/hud.ui.json";
        const auto outside = read_text_file(hud) + "\n";
        write_file_with_folders(hud, outside);
        CHECK_FALSE(editor.send("history.redo").ok);
        CHECK(read_text_file(hud) == outside);
        CHECK_FALSE(std::filesystem::exists(folder / "screens"));
        CHECK(std::filesystem::exists(folder / "fonts/game.font.json"));
        CHECK(project.description().ui.registry == "assets://ui/project.uiregistry.json");
    }

    TEST_CASE("asset.move - an icon that is another tool's names no asset, even one with that name") {
        constexpr std::string_view FILE = "project.cnjr";
        constexpr std::string_view LOGO = "assets://logo.png";
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("icon":"logo.png")";
        options.beforeStart = [](const std::filesystem::path &project) {
            (void) editor_test::write_tiny_png(project / "assets/logo.png");
        };
        headless_editor editor(options);
        const auto file = editor.project_directory() / FILE;
        const auto before = read_text_file(file);
        REQUIRE(before.find(R"("icon":"logo.png")") != std::string::npos);
        // Nothing uses the picture, so a deletion asks about nobody.
        const auto asked = editor.ok("asset.delete", core::json::object({
          {"asset", LOGO}, {"dryRun", true}, {"resolutions", core::json::document::array()}
        }));
        REQUIRE(asked.root()["referenceRows"].is_array());
        CHECK(asked.root()["referenceRows"].size() == 0);
        const auto moved = editor.ok("asset.move", core::json::object({{"moves", core::json::array({
          core::json::object({{"from", LOGO}, {"to", "assets://art.png"}}),
        })}}));
        CHECK(moved.root()["documents"].as_u64(1) == 0);
        CHECK(read_text_file(file) == before);
    }

    TEST_CASE("asset.move - a renamed font takes its glyph list along, and Undo brings both back") {
        constexpr std::string_view LIST =
          R"({"format":"conjure.font_glyphs","version":1,"characters":[97],"sizesPx":[16],"outlinesPx":[]})";
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        options.beforeStart = [&](const std::filesystem::path &project) {
            const auto fonts = project / "assets/fonts";
            write_file_with_folders(
              fonts / "title.font.json",
              R"({"format":"conjure.font","version":1,"faces":{"regular":"face.ttf"},"render":{"mode":"DYNAMIC"}})"
            );
            write_file_with_folders(fonts / "title.glyphs.json", LIST);
            std::error_code error = {};
            std::filesystem::copy_file(
              core::executable_directory() / "engine/fonts/inter/Inter-Regular.ttf", fonts / "face.ttf", error
            );
            REQUIRE_FALSE(error);
        };
        headless_editor editor(options);
        const auto fonts = editor.project_directory() / "assets/fonts";
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto list = database.find_by_path("assets://fonts/title.glyphs.json");
        REQUIRE(list.has_value());
        const auto before = editor_test::project_file_snapshot(editor.project_directory());
        auto args = move_args("assets://fonts/title.font.json", "assets://fonts/heading.font.json");
        // The step counts what was asked for, not what comes along.
        std::string_view label = "Rename 'title.font.json'";
        SUBCASE("the font alone") {}
        SUBCASE("both in one request") {
            label = "Move 2 items";
            args = core::json::object({{"moves", core::json::array({
              core::json::object({
                {"from", "assets://fonts/title.font.json"}, {"to", "assets://fonts/heading.font.json"}
              }),
              core::json::object({
                {"from", "assets://fonts/title.glyphs.json"}, {"to", "assets://fonts/heading.glyphs.json"}
              }),
            })}});
        }
        const auto moved = editor.ok("asset.move", args);
        CHECK(moved.root()["files"].as_u64() == 2);
        const auto steps = editor.context().undo().entries();
        REQUIRE_FALSE(steps.empty());
        CHECK(steps.back()->label == label);
        CHECK(std::filesystem::exists(fonts / "heading.font.json"));
        CHECK(read_text_file(fonts / "heading.glyphs.json") == LIST);
        CHECK_FALSE(std::filesystem::exists(fonts / "title.glyphs.json"));
        CHECK(database.find_by_path("assets://fonts/heading.glyphs.json") == list);
        (void) editor.ok("history.undo");
        CHECK(editor_test::project_file_snapshot(editor.project_directory()) == before);
        (void) editor.ok("history.redo");
        CHECK(read_text_file(fonts / "heading.glyphs.json") == LIST);
        // The list without its font would be lost to it.
        CHECK_FALSE(editor.send(
          "asset.move", move_args("assets://fonts/heading.glyphs.json", "assets://fonts/other.glyphs.json")
        ).ok);
    }

    TEST_CASE("asset.move - a glyph list in another letter case follows its font and Undo keeps its spelling") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        options.beforeStart = [](const std::filesystem::path &project) {
            const auto fonts = project / "assets/fonts";
            write_file_with_folders(
              fonts / "title.font.json",
              R"({"format":"conjure.font","version":1,"faces":{"regular":"face.ttf"},"render":{"mode":"DYNAMIC"}})"
            );
            write_file_with_folders(
              fonts / "Title.glyphs.json",
              R"({"format":"conjure.font_glyphs","version":1,"characters":[97],"sizesPx":[16],"outlinesPx":[]})"
            );
            std::error_code error = {};
            std::filesystem::copy_file(
              core::executable_directory() / "engine/fonts/inter/Inter-Regular.ttf", fonts / "face.ttf", error
            );
            REQUIRE_FALSE(error);
        };
        headless_editor editor(options);
        const auto root = editor.project_directory();
        const auto before = editor_test::project_file_snapshot(root);
        REQUIRE(before.contains("assets/fonts/Title.glyphs.json"));
        if (!std::filesystem::exists(root / "assets/fonts/title.glyphs.json")) {
            MESSAGE("This volume tells letter case apart, so the list is not this font's.");
            return;
        }
        std::string font = "heading.font.json";
        std::string list = "heading.glyphs.json";
        SUBCASE("the font gets another name") {}
        SUBCASE("only the letter case of the font changes, to that of its list") {
            font = "Title.font.json";
            list = "Title.glyphs.json";
        }
        (void) editor.ok("asset.move", move_args("assets://fonts/title.font.json", "assets://fonts/" + font));
        for (int pass = 0; pass < 2; ++pass) {
            const auto moved = editor_test::project_file_snapshot(root);
            CHECK(moved.size() == before.size());
            CHECK(moved.contains("assets/fonts/" + font));
            CHECK(moved.contains("assets/fonts/" + list));
            (void) editor.ok("history.undo");
            CHECK(editor_test::project_file_snapshot(root) == before);
            (void) editor.ok("history.redo");
        }
    }

    TEST_CASE("asset.move - a broken UI file outside the selection warns but moving it is refused") {
        headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        constexpr std::string_view HUD = "assets://ui/hud.ui.json";
        (void) editor.ok("ui.create", core::json::object({{"path", HUD}, {"kind", "SCREEN"}}));
        (void) editor_test::write_tiny_png(root / "one.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "one.png"}}));
        write_file_with_folders(root / "ui/hud.ui.json", "{");
        const auto before = editor.context().undo().cursor();
        auto args = move_args("assets://one.png", "assets://two.png");
        args.set("dryRun", true);
        const auto result = editor.ok("asset.move", args);
        CHECK(result.root()["scriptPaths"].as_u64() == 0);
        REQUIRE(result.root()["scripts"].size() == 1);
        CHECK(result.root()["scripts"][0].as_string().find("hud.ui.json") != std::string::npos);
        // Walking away from the preview is enough to cancel. A move of the damaged file itself cannot proceed.
        auto broken = move_args(HUD, "assets://ui/menu.ui.json");
        broken.set("dryRun", true);
        CHECK_FALSE(editor.send("asset.move", broken).ok);
        CHECK(editor.context().undo().cursor() == before);
        CHECK(read_text_file(root / "ui/hud.ui.json") == "{");
        CHECK(std::filesystem::exists(root / "one.png"));
        CHECK_FALSE(std::filesystem::exists(root / "two.png"));
    }
}
