#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/folder_link.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/clock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/project.h"
#include "editor/core/asset_move_files.h"
#include "editor/core/undo_payload_store.h"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using namespace conjure;
using namespace conjure::editor;

namespace {
    using editor_test::headless_editor;
    using editor_test::project_file_snapshot;
    using editor_test::read_text_file;
    using editor_test::write_file_with_folders;

    core::json::document duplicate_args(std::string_view path) {
        return core::json::object({{"assets", core::json::array({path})}});
    }

    void add_stone(headless_editor &editor) {
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets/Stone.png");
        (void) editor.ok("asset.import", core::json::object({
          {"source", "Stone.png"}, {"options", core::json::object({{"generateMips", false}})}
        }));
    }

    // A copy of the text, empty while nothing is duplicated.
    std::string progress_text(const undo_payload_store &store) {
        const auto text = store.duplicate_progress();
        return text != nullptr ? *text : std::string{};
    }

    constexpr std::string_view STONE_PATH = "assets://Stone.png";
    constexpr std::string_view COPY_PATH = "assets://Stone 2.png";
}

TEST_SUITE("editor/asset_duplicate") {

    TEST_CASE("asset.duplicate - a sibling gets independent settings and the same copy comes back on Redo") {
        headless_editor editor = {};
        add_stone(editor);
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto root = editor.project_directory() / "assets";
        const auto id = database.find_by_path(STONE_PATH);
        REQUIRE(id.has_value());
        const auto original = read_text_file(root / "Stone.png");
        const auto originalMeta = read_text_file(root / "Stone.png.meta");
        const auto cursor = context.undo().cursor();
        const auto copies = editor.ok("asset.duplicate", duplicate_args(STONE_PATH));
        REQUIRE(copies.root()["copies"].size() == 1);
        CHECK(copies.root()["copies"][0]["to"].as_string() == COPY_PATH);
        CHECK(context.undo().cursor() == cursor + 1);
        const auto copy = database.find_by_path(COPY_PATH);
        REQUIRE(copy.has_value());
        CHECK(copy != id);
        const auto meta = database.read_meta(*copy);
        CONJURE_REQUIRE_OK(meta);
        CHECK_FALSE(meta.value().settings.root()["generateMips"].as_bool(true));
        const auto copiedMeta = read_text_file(root / "Stone 2.png.meta");
        CHECK(read_text_file(root / "Stone 2.png") == original);
        CHECK(read_text_file(root / "Stone.png.meta") == originalMeta);
        (void) editor.ok("history.undo");
        CHECK(context.undo().cursor() == cursor);
        CHECK_FALSE(database.contains(*copy));
        CHECK_FALSE(std::filesystem::exists(root / "Stone 2.png"));
        CHECK_FALSE(std::filesystem::exists(root / "Stone 2.png.meta"));
        write_file_with_folders(root / "Stone.png", "changed outside");
        (void) editor.ok("history.redo");
        CHECK(database.find_by_path(COPY_PATH) == copy);
        CHECK(read_text_file(root / "Stone 2.png") == original);
        CHECK(read_text_file(root / "Stone 2.png.meta") == copiedMeta);
        CHECK(read_text_file(root / "Stone.png") == "changed outside");
        CHECK(database.find_by_path(STONE_PATH) == id);
    }

    TEST_CASE("asset.duplicate - compound extensions skip occupied sources and sidecars without changing startup") {
        headless_editor editor = {};
        (void) editor.create_entity("Stone");
        (void) editor.ok("scene.save");
        const auto root = editor.project_directory() / "assets/scenes";
        const auto source = read_text_file(root / "test.scene.json");
        const auto project = read_text_file(editor.project_directory() / "project.cnjr");
        write_file_with_folders(root / "test 2.scene.json.meta", "held");
        const auto args = duplicate_args(editor_test::TEST_SCENE);
        (void) editor.ok("asset.duplicate", args);
        (void) editor.ok("asset.duplicate", args);
        CHECK(read_text_file(root / "test 2.scene.json.meta") == "held");
        CHECK(read_text_file(root / "test 3.scene.json") == source);
        CHECK(read_text_file(root / "test 4.scene.json") == source);
        CHECK(read_text_file(editor.project_directory() / "project.cnjr") == project);
        CHECK(editor.context().scene_path() == editor_test::TEST_SCENE);
        CHECK_FALSE(editor.context().scene_dirty());
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(root / "test 4.scene.json"));
        CHECK(read_text_file(root / "test 3.scene.json") == source);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(root / "test 3.scene.json"));
        CHECK(read_text_file(root / "test.scene.json") == source);
    }

    TEST_CASE("asset.duplicate - mixed numbered folders and files skip occupied suffixes and keep extension") {
        headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        write_file_with_folders(root / "Stone 2/block.txt", "copy");
        write_file_with_folders(root / "Stone 3/held.txt", "keep");
        write_file_with_folders(root / "Stone 4.meta", "orphan");
        write_file_with_folders(root / "Map9.txt", "identifier");
        write_file_with_folders(root / "Block 18446744073709551615.txt", "wide");
        const auto args = core::json::object({{"assets", core::json::array({
          "assets://Stone 2", "assets://Map9.txt", "assets://Block 18446744073709551615.txt"
        })}});
        (void) editor.ok("asset.duplicate", args);
        CHECK(read_text_file(root / "Stone 5/block.txt") == "copy");
        CHECK(read_text_file(root / "Stone 3/held.txt") == "keep");
        CHECK(read_text_file(root / "Stone 4.meta") == "orphan");
        CHECK(read_text_file(root / "Map9 2.txt") == "identifier");
        CHECK(read_text_file(root / "Block 18446744073709551616.txt") == "wide");
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(root / "Stone 5"));
        CHECK_FALSE(std::filesystem::exists(root / "Block 18446744073709551616.txt"));
        (void) editor.ok("history.redo");
        CHECK(read_text_file(root / "Stone 5/block.txt") == "copy");
    }

    TEST_CASE("asset.duplicate - a numbered UI copy skips a taken contract independently of its path") {
        headless_editor editor = {};
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        (void) editor.ok("ui.create", core::json::object({
          {"path", "ui/other"}, {"kind", "SCREEN"}, {"contract", "Hud3"}
        }));
        (void) editor.ok("asset.duplicate", duplicate_args("assets://ui/hud.ui.json"));
        (void) editor.ok("asset.duplicate", duplicate_args("assets://ui/hud 2.ui.json"));
        const auto root = editor.project_directory() / "assets/ui";
        const auto third = core::json::document::parse(read_text_file(root / "hud 3.ui.json"));
        CONJURE_REQUIRE_OK(third);
        CHECK(third.value().root()["contract"]["name"].as_string() == "Hud4");
        CHECK_FALSE(std::filesystem::exists(root / "hud 2 2.ui.json"));
    }

    TEST_CASE("asset.duplicate - mixed roots collapse descendants and refuse extra files before Undo") {
        headless_editor editor = {};
        add_stone(editor);
        (void) editor.ok("asset.create_material", core::json::object({{"path", "Art/Sky"}}));
        const auto root = editor.project_directory() / "assets";
        write_file_with_folders(root / "Art/docs/readme.txt", "hello");
        const auto cursor = editor.context().undo().cursor();
        const auto args = core::json::object({{"assets", core::json::array({
          "assets://Art/Sky.cmat", STONE_PATH, "assets://Art"
        })}});
        const auto copy = editor.ok("asset.duplicate", args);
        CHECK(copy.root()["copies"].size() == 2);
        CHECK(copy.root()["files"].as_u64() == 3);
        CHECK(editor.context().undo().cursor() == cursor + 1);
        CHECK(read_text_file(root / "Art 2/docs/readme.txt") == "hello");
        CHECK(std::filesystem::exists(root / "Art 2/Sky.cmat.meta"));
        CHECK(std::filesystem::exists(root / "Stone 2.png"));
        write_file_with_folders(root / "Art 2/added.txt", "new work");
        const auto before = project_file_snapshot(editor.project_directory());
        CHECK_FALSE(editor.send("history.undo").ok);
        CHECK(project_file_snapshot(editor.project_directory()) == before);
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(root / "Art 2/added.txt", error));
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(root / "Art 2"));
        CHECK_FALSE(std::filesystem::exists(root / "Stone 2.png"));
        (void) editor.ok("history.redo");
        CHECK(read_text_file(root / "Art 2/docs/readme.txt") == "hello");
        CHECK(std::filesystem::exists(root / "Stone 2.png"));
    }

    TEST_CASE("asset.duplicate - history leaves outside edits and a new occupant alone") {
        headless_editor editor = {};
        add_stone(editor);
        const auto root = editor.project_directory() / "assets";
        (void) editor.ok("asset.duplicate", duplicate_args(STONE_PATH));
        bool redo = false;
        SUBCASE("changed source") {
            write_file_with_folders(root / "Stone 2.png", "other image");
        }
        SUBCASE("changed sidecar") {
            write_file_with_folders(root / "Stone 2.png.meta", "other settings");
        }
        SUBCASE("name reclaimed during Undo") {
            (void) editor.ok("history.undo");
            redo = true;
            write_file_with_folders(root / "Stone 2.png", "new work");
        }
        const auto before = project_file_snapshot(editor.project_directory());
        CHECK_FALSE(editor.send(redo ? "history.redo" : "history.undo").ok);
        CHECK(project_file_snapshot(editor.project_directory()) == before);
    }

    TEST_CASE("asset.duplicate - preflight rejects script classes even below a selected folder") {
        headless_editor editor = {};
        add_stone(editor);
        const auto root = editor.project_directory() / "assets";
        write_file_with_folders(root / "Code/Door.cs", "namespace Game; public class Door {}\n");
        const auto before = project_file_snapshot(editor.project_directory());
        for (const auto *path : {"assets://Code/Door.cs", "assets://Code"}) {
            const auto refused = editor.send("asset.duplicate", core::json::object({
              {"assets", core::json::array({STONE_PATH, path})}
            }));
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorMessage.find("Door.cs") != std::string::npos);
            CHECK(refused.errorMessage.find("class") != std::string::npos);
            CHECK(project_file_snapshot(editor.project_directory()) == before);
        }
    }

    TEST_CASE("asset.duplicate - Play, pending imports, links, no history space and unsaved scenes refuse") {
        headless_editor editor = {};
        add_stone(editor);
        (void) editor.ok("scene.save");
        auto &context = editor.context();
        auto args = duplicate_args(STONE_PATH);
        const auto pending = std::make_shared<editor_context::pending_import_query>(
          [](editor_context &) { return std::string(STONE_PATH); }
        );
        SUBCASE("Properties") {
            context.set_pending_import_query(pending);
        }
        SUBCASE("small history") {
            context.undo().set_size_limit(8);
        }
        SUBCASE("Play") {
            (void) editor.ok("play.start");
        }
        SUBCASE("unsaved scene") {
            (void) editor.create_entity("Unsaved");
            args = duplicate_args(editor_test::TEST_SCENE);
        }
        SUBCASE("link under a selected folder") {
            const auto root = editor.project_directory();
            write_file_with_folders(root / "Outside/note", "kept");
            const auto made = testing::link_folder(root / "Outside", root / "assets/prefabs/link");
            REQUIRE_MESSAGE(made.empty(), made);
            args = duplicate_args("assets://prefabs");
        }
        const auto before = project_file_snapshot(editor.project_directory());
        const auto cursor = context.undo().cursor();
        CHECK_FALSE(editor.send("asset.duplicate", args).ok);
        CHECK(project_file_snapshot(editor.project_directory()) == before);
        CHECK(context.undo().cursor() == cursor);
    }

    TEST_CASE("asset.duplicate - after dispatch an outside rename or new occupant stops publication") {
        headless_editor editor = {};
        add_stone(editor);
        const auto assets = editor.project_directory() / "assets";
        editor_test::parked_client client(editor);
        const auto cursor = editor.context().undo().cursor();
        REQUIRE_FALSE(client.dispatch("asset.duplicate", duplicate_args(STONE_PATH)).has_value());
        SUBCASE("outside rename") {
            std::error_code error = {};
            std::filesystem::rename(assets / "Stone.png", assets / "outside.png", error);
            REQUIRE_FALSE(error);
        }
        SUBCASE("outside occupant") {
            write_file_with_folders(assets / "Stone 2.png.meta", "other owner");
        }
        const auto before = project_file_snapshot(editor.project_directory());
        CHECK_FALSE(client.wait().ok);
        CHECK(project_file_snapshot(editor.project_directory()) == before);
        CHECK(editor.context().undo().cursor() == cursor);
    }

    TEST_CASE("asset.duplicate - progress formats both sizes and counts seconds and files") {
        core::manual_clock clock = {};
        headless_editor editor = {};
        editor.context().imports().set_clock(&clock);
        const auto root = editor.project_directory() / "assets/Pack";
        bool single = true;
        SUBCASE("one file") {
            write_file_with_folders(root / "a.txt", std::string(3 * MIB, 'a'));
        }
        SUBCASE("two files") {
            single = false;
            write_file_with_folders(root / "a.txt", std::string(2 * MIB, 'a'));
            write_file_with_folders(root / "b.txt", std::string(2 * MIB, 'b'));
        }
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("asset.duplicate", duplicate_args("assets://Pack")).has_value());
        auto &store = editor.context().undo_payloads();
        clock.advance(single ? 1.0 : 2.0);
        editor.pump(1);
        REQUIRE(store.duplicate_progress() != nullptr);
        const auto expected = single ? "Copying 2 MB of 3 MB (about 1 second left)" :
          "Copying 2 MB of 4 MB (about 2 seconds left)";
        CHECK(progress_text(store) == expected);
        editor.pump(1);
        REQUIRE(store.duplicate_progress() != nullptr);
        CHECK(progress_text(store) == (single ? "Importing 1 file" : "Importing 2 files"));
        REQUIRE(client.wait().ok);
        CHECK(store.duplicate_progress() == nullptr);
    }

    TEST_CASE("asset.duplicate - a large loose file is staged across frames before import and publication") {
        headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        const std::string large(3 * 1024 * 1024, 'Z');
        write_file_with_folders(root / "Pack/a.txt", large);
        editor_test::parked_client client(editor);
        const auto args = duplicate_args("assets://Pack");
        REQUIRE_FALSE(client.dispatch("asset.duplicate", args).has_value());
        auto &store = editor.context().undo_payloads();
        editor.pump(1);
        REQUIRE(store.duplicate_progress() != nullptr);
        CHECK(progress_text(store).starts_with("Copying"));
        CHECK_FALSE(std::filesystem::exists(root / "Pack 2"));
        editor.pump(1);
        REQUIRE(store.duplicate_progress() != nullptr);
        CHECK(progress_text(store).starts_with("Importing"));
        CHECK_FALSE(std::filesystem::exists(root / "Pack 2"));
        REQUIRE(client.wait().ok);
        CHECK(store.duplicate_progress() == nullptr);
        CHECK(read_text_file(root / "Pack 2/a.txt") == large);
    }

    TEST_CASE("asset.duplicate - recovery puts a split copy back in its slot and preserves a replaced file") {
        headless_editor editor = {};
        const auto project = editor.project_directory();
        const auto assets = project / "assets";
        const auto session = project / ".conjure/undo/interrupted";
        const std::string slot = "0000000000000001.tmp";
        const auto live = assets / "Copy.png.meta";
        write_file_with_folders(session / slot / "0", "source");
        write_file_with_folders(live, "meta");
        const auto id = moving::identity(live, false);
        CONJURE_REQUIRE_OK(id);
        const auto from = ".conjure/undo/interrupted/" + slot + "/0.meta";
        const auto names = core::json::array({core::json::object({
          {"from", from}, {"to", "assets/Copy.png.meta"}, {"dir", false}, {"id", id.value()}
        })});
        const auto note = core::json::object({
          {"assets", "assets"}, {"copySlot", slot}, {"moves", names}, {"documents", core::json::document::array()}
        });
        write_file_with_folders(session / "asset-move.json", note.to_string());
        bool edited = false;
        SUBCASE("after the first rename") {
            REQUIRE_FALSE(std::filesystem::exists(session / slot / "0.meta"));
        }
        SUBCASE("outside work") {
            edited = true;
            write_file_with_folders(live, "different settings");
        }
        std::vector<std::string> warnings = {};
        CONJURE_REQUIRE_OK(moving::recover({project, assets}, session, &warnings));
        CHECK_FALSE(moving::pending(session));
        CHECK(moving::disputed(session) == edited);
        CHECK(warnings.empty() == !edited);
        CHECK(read_text_file(session / slot / "0") == "source");
        if (edited) {
            CHECK(read_text_file(live) == "different settings");
        } else {
            CHECK_FALSE(std::filesystem::exists(live));
            CHECK(read_text_file(session / slot / "0.meta") == "meta");
        }
    }

    TEST_CASE("asset.duplicate - the UI copy has a unique contract and the original stays intact") {
        headless_editor editor = {};
        constexpr std::string_view HUD = "assets://ui/hud.ui.json";
        (void) editor.ok("ui.create", core::json::object({{"path", HUD}, {"kind", "SCREEN"}}));
        const auto root = editor.project_directory() / "assets/ui";
        const auto before = read_text_file(root / "hud.ui.json");
        const auto args = duplicate_args(HUD);
        (void) editor.ok("asset.duplicate", args);
        (void) editor.ok("asset.duplicate", args);
        CHECK(read_text_file(root / "hud.ui.json") == before);
        const auto second = core::json::document::parse(read_text_file(root / "hud 2.ui.json"));
        const auto third = core::json::document::parse(read_text_file(root / "hud 3.ui.json"));
        CONJURE_REQUIRE_OK(second);
        CONJURE_REQUIRE_OK(third);
        CHECK(second.value().root()["contract"]["name"].as_string() == "Hud2");
        CHECK(third.value().root()["contract"]["name"].as_string() == "Hud3");
    }
}
