#include "conjure/testing/doctest.h"

#include "editor_test_support.h"
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "gltf_test_builder.h"
#endif

#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/assets/asset_cache.h"
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_extension_desc.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/binary_asset.h"
#include "conjure/core/clock.h"
#include "conjure/core/executable_path.h"
#include "conjure/core/json/document.h"
#include "conjure/core/types.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/headless_runner.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/project.h"
#include "conjure/modules/module_context.h"
#include "conjure/modules/module_entry.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registrar.h"
#include "editor/core/asset_move_files.h"
#include "editor/core/undo_payload_store.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <span>
#include <sstream>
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

    // The saved index as a start after a crash would find it, read while a source is being imported. A case imports
    // one source at a time, which happens on the main thread.
    struct index_reading {
        std::filesystem::path file = {};
        std::vector<std::string> seen = {};
    };

    index_reading &probed_index() {
        static index_reading sReading = {};
        return sReading;
    }

    class index_probe_importer final : public assets::asset_importer {
        private:
            std::array<std::string_view, 1> mExtensions = {".probe"};

        public:
            index_probe_importer() {}
            ~index_probe_importer() override {}

            [[nodiscard]] std::string_view id() const noexcept override {
                return "test.asset_duplicate.probe";
            }
            [[nodiscard]] u32 version() const noexcept override {
                return 1;
            }
            [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override {
                return mExtensions;
            }
            [[nodiscard]] core::result<assets::import_output> import(assets::import_context &context) const override {
                if (!probed_index().file.empty()) {
                    probed_index().seen.push_back(read_text_file(probed_index().file));
                }
                assets::imported_asset cooked = {};
                cooked.type = assets::asset_type_traits<assets::binary_asset>::id();
                cooked.payload.assign(context.source_bytes().begin(), context.source_bytes().end());
                assets::import_output output = {};
                output.assets.push_back(std::move(cooked));
                return output;
            }
    };

    [[nodiscard]] std::unique_ptr<assets::asset_importer> create_index_probe() {
        return std::make_unique<index_probe_importer>();
    }

    modules::module_entry_status index_probe_entry(modules::module_context &context) {
        assets::importer_extension_desc importer = {};
        importer.id = "test.asset_duplicate.probe";
        importer.create = &create_index_probe;
        context.registrar().register_extension(importer);
        return modules::module_entry_status::OK;
    }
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

    TEST_CASE("asset.duplicate - completed local and remote copies wait outside a drag and keep their own Undo") {
        headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        write_file_with_folders(root / "Pack/a.txt", "stone");
        auto &context = editor.context();
        auto &history = context.undo();
        const usize before = history.size();
        editor_test::parked_client client(editor);
        const auto args = duplicate_args("assets://Pack");
        bool local = false;
        SUBCASE("editor copy during a gizmo drag") {
            local = true;
            protocol_request request = {};
            request.command = "asset.duplicate";
            request.args = args;
            REQUIRE_FALSE(context.dispatcher().dispatch(request).has_value());
            CONJURE_REQUIRE_OK(history.begin_transaction("Drag", 0));
        }
        SUBCASE("remote copy during a value drag") {
            REQUIRE_FALSE(client.dispatch("asset.duplicate", args).has_value());
            context.set_value_drag(true);
        }
        editor.pump(5);
        CHECK_FALSE(std::filesystem::exists(root / "Pack 2"));
        CHECK(history.size() == before);
        REQUIRE(context.undo_payloads().duplicate_progress() != nullptr);
        if (local) {
            CONJURE_REQUIRE_OK(context.end_transaction(0));
        } else {
            context.set_value_drag(false);
            REQUIRE(client.wait().ok);
        }
        editor.pump(3);
        CHECK(read_text_file(root / "Pack 2/a.txt") == "stone");
        REQUIRE(history.size() == before + 1);
        CHECK(history.entries().back()->label != "Drag");
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(root / "Pack 2"));
        CHECK(read_text_file(root / "Pack/a.txt") == "stone");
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

    TEST_CASE("asset.duplicate - recovery accepts each spelling of the assets folder that project.json can hold") {
        headless_editor editor = {};
        const auto project = editor.project_directory();
        const auto session = project / ".conjure/undo/interrupted";
        const std::string slot = "0000000000000001.tmp";
        auto folder = project / "assets/";
        std::string noted = "assets/";
        std::string copy = "assets/Copy.png";
        SUBCASE("a closing separator") {}
        SUBCASE("in the note alone") {
            folder = project / "assets";
        }
        SUBCASE("in the project alone") {
            noted = "assets";
        }
        SUBCASE("the project folder itself") {
            folder = project / "";
            noted = ".";
            copy = "Copy.png";
        }
        const auto live = project / copy;
        write_file_with_folders(session / slot / "0.meta", "meta");
        write_file_with_folders(live, "source");
        const auto id = moving::identity(live, false);
        CONJURE_REQUIRE_OK(id);
        const auto names = core::json::array({core::json::object({
          {"from", ".conjure/undo/interrupted/" + slot + "/0"}, {"to", copy}, {"dir", false}, {"id", id.value()}
        })});
        const auto note = core::json::object({
          {"assets", noted}, {"copySlot", slot}, {"moves", names}, {"documents", core::json::document::array()}
        });
        write_file_with_folders(session / "asset-move.json", note.to_string());
        std::vector<std::string> warnings = {};
        CONJURE_REQUIRE_OK(moving::recover({project, folder}, session, &warnings));
        CHECK(warnings.empty());
        CHECK_FALSE(moving::pending(session));
        CHECK_FALSE(std::filesystem::exists(live));
        CHECK(read_text_file(session / slot / "0") == "source");
    }

    TEST_CASE("asset.duplicate - a failed import leaves no copy, no record, and no interrupted move") {
        headless_editor editor = {};
        editor.log().allow_errors();   // The import of the copy fails on purpose.
        add_stone(editor);
        SUBCASE("the usual assets folder") {}
        SUBCASE("an assets folder written with a closing separator") {
            (void) editor.ok("project.set_settings", core::json::object({
              {"settings", core::json::object({{"assets_root", "assets/"}})}
            }));
        }
        auto &context = editor.context();
        const auto root = editor.project_directory() / "assets";
        write_file_with_folders(root / "Stone.png", "not a picture");
        const auto before = project_file_snapshot(editor.project_directory());
        CHECK_FALSE(editor.send("asset.duplicate", duplicate_args(STONE_PATH)).ok);
        CHECK(project_file_snapshot(editor.project_directory()) == before);
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        CHECK_FALSE(database.find_by_path(COPY_PATH).has_value());
        CHECK_FALSE(database.has_open_batch());
        const auto session = context.undo_payloads().move_session();
        CONJURE_REQUIRE_OK(session);
        CHECK_FALSE(moving::pending(session.value()));
        // An interrupted move would refuse every later one.
        write_file_with_folders(root / "Map.txt", "loose");
        (void) editor.ok("asset.duplicate", duplicate_args("assets://Map.txt"));
        CHECK(read_text_file(root / "Map 2.txt") == "loose");
    }

    static void make_pack(headless_editor &editor, usize count) {
        for (usize index = 0; index < count; ++index) {
            const auto path = std::format("Pack/{}.dat", index);
            write_file_with_folders(editor.project_directory() / "assets" / path, "one");
            (void) editor.ok("asset.import", core::json::object({{"source", path}}));
        }
    }

    TEST_CASE("asset.duplicate - loading a waiting copy works after a start with nothing deferred") {
        const editor_test::busy_clock busy = {};
        headless_editor editor(editor_test::one_worker_options());
        make_pack(editor, 6);
        auto &context = editor.context();
        context.imports().set_clock(&busy);
        // The frame that publishes the copies imports the first two of them.
        (void) editor.ok("asset.duplicate", duplicate_args("assets://Pack"));
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto copy = database.find_by_path("assets://Pack 2/5.dat");
        REQUIRE(copy.has_value());
        REQUIRE(database.is_import_deferred(*copy));
        auto &manager = CONJURE_REQUIRE_NOT_NULL(context.assets());
        const auto loaded = manager.load_blocking(*copy);
        CONJURE_REQUIRE_OK(loaded);
        CHECK_FALSE(database.is_import_deferred(*copy));
        CHECK(context.imports().progress().remaining == 3);
        context.imports().set_clock(nullptr);
    }

    TEST_CASE("asset.duplicate - a command file waits between large copies") {
        const editor_test::busy_clock busy = {};
        headless_editor editor(editor_test::one_worker_options());
        make_pack(editor, 12);
        editor.context().imports().set_clock(&busy);
        const auto requests = headless_runner::parse_command_file(R"([
          {"cmd":"asset.duplicate","args":{"assets":["assets://Pack"]}},
          {"cmd":"asset.duplicate","args":{"assets":["assets://Pack"]}}
        ])");
        CONJURE_REQUIRE_OK(requests);
        headless_runner runner = {};
        std::ostringstream out = {};
        const auto summary = runner.run_requests(editor.application(), requests.value(), out, false);
        CHECK(summary.succeeded == 2);
        CHECK(summary.failed == 0);
        CHECK(read_text_file(editor.project_directory() / "assets/Pack 3/11.dat") == "one");
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("asset.duplicate - only more than five sources start background imports") {
        // One source a frame in the background, so five of them could not be done when the command answers.
        const editor_test::busy_clock busy = {};
        headless_editor editor(editor_test::one_worker_options());
        editor.context().imports().set_clock(&busy);
        make_pack(editor, 5);
        const auto root = editor.project_directory() / "assets";
        write_file_with_folders(root / "Pack/extra.txt", "loose");
        (void) editor.ok("asset.duplicate", duplicate_args("assets://Pack"));
        CHECK_FALSE(editor.context().imports().running());
        CHECK(read_text_file(root / "Pack 2/extra.txt") == "loose");
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto copy = database.find_by_path("assets://Pack 2/4.dat");
        REQUIRE(copy.has_value());
        CHECK_FALSE(database.is_stale(*copy));
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("asset.duplicate - six copies import across frames and Undo takes the whole set back") {
        const editor_test::busy_clock busy = {};
        headless_editor editor(editor_test::one_worker_options());
        make_pack(editor, 6);
        auto &context = editor.context();
        auto &imports = context.imports();
        imports.set_clock(&busy);
        const auto cursor = context.undo().cursor();
        const auto root = editor.project_directory() / "assets";
        (void) editor.ok("asset.duplicate", duplicate_args("assets://Pack"));
        REQUIRE(imports.running());
        CHECK(imports.progress().total == 6);
        // The frame that publishes the copies imports the first two of them.
        CHECK(imports.progress().remaining == 4);
        CHECK(context.undo().cursor() == cursor + 1);
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const auto copy = database.find_by_path("assets://Pack 2/5.dat");
        REQUIRE(copy.has_value());
        CHECK(database.is_import_deferred(*copy));
        CHECK(editor.fail("asset.duplicate", duplicate_args("assets://Pack")) == protocol_error_code::BUSY);
        CHECK_FALSE(std::filesystem::exists(root / "Pack 3"));

        SUBCASE("in the frame that published them") {}
        SUBCASE("a frame later") {
            editor.pump(1);
            CHECK(imports.progress().remaining == 2);
        }
        SUBCASE("a refused Undo leaves every pending source alone") {
            const auto extra = root / "Pack 2/later.txt";
            write_file_with_folders(extra, "outside");
            CHECK_FALSE(editor.send("history.undo").ok);
            CHECK(read_text_file(extra) == "outside");
            CHECK(imports.progress().remaining == 4);
            REQUIRE(std::filesystem::remove(extra));
        }
        (void) editor.ok("history.undo");
        CHECK(context.undo().cursor() == cursor);
        CHECK_FALSE(imports.running());
        CHECK_FALSE(database.contains(*copy));
        CHECK_FALSE(std::filesystem::exists(root / "Pack 2"));
        CHECK(read_text_file(root / "Pack/0.dat") == "one");

        (void) editor.ok("history.redo");
        CHECK(database.find_by_path("assets://Pack 2/5.dat") == copy);
        CHECK(imports.progress().remaining == 6);
        editor.pump(3);
        CHECK_FALSE(imports.running());
        CHECK_FALSE(database.is_stale(*copy));
        (void) editor.ok("history.undo");
        CHECK_FALSE(database.contains(*copy));
        imports.set_clock(nullptr);
    }

    TEST_CASE("asset.duplicate - a client gets Busy and can undo without waiting for all the copies") {
        const editor_test::busy_clock busy = {};
        headless_editor editor(editor_test::one_worker_options());
        editor_test::loopback_session client(editor);
        (void) client.ok("session.hello", core::json::object({{"clientName", "copy"}}));
        make_pack(editor, 12);
        editor.context().imports().set_clock(&busy);
        (void) editor.ok("asset.duplicate", duplicate_args("assets://Pack"));
        const auto again = client.request("asset.duplicate", duplicate_args("assets://Pack"));
        REQUIRE_FALSE(again.ok);
        CHECK(again.errorCode == protocol_error_code::BUSY);
        REQUIRE(editor.context().imports().running());
        (void) client.ok("history.undo");
        CHECK_FALSE(editor.context().imports().running());
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets/Pack 2"));
        const auto log = read_text_file(editor.project_directory() / ".conjure/cache/import_log.txt");
        CHECK_FALSE(log.starts_with("imported 12 source(s)"));
        editor.context().imports().set_clock(nullptr);
    }

    TEST_CASE("asset.duplicate - a part listed in metadata alone still belongs to its copied source") {
        headless_editor editor(editor_test::one_worker_options());
        make_pack(editor, 6);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto original = database.find_by_path("assets://Pack/0.dat");
        REQUIRE(original.has_value());
        auto meta = database.read_meta(*original);
        CONJURE_REQUIRE_OK(meta);
        meta->subAssets.push_back({.subPath = "retired", .id = assets::asset_id::generate()});
        CONJURE_REQUIRE_OK(database.write_meta(*original, *meta));
        (void) editor.ok("asset.duplicate", duplicate_args("assets://Pack"));
        const auto copy = database.find_by_path("assets://Pack 2/0.dat");
        REQUIRE(copy.has_value());
        const auto copied = database.read_meta(*copy);
        CONJURE_REQUIRE_OK(copied);
        REQUIRE(copied->subAssets.size() == 1);
        const auto part = copied->subAssets.front().id;
        CHECK(part != meta->subAssets.front().id);
        REQUIRE(editor_test::pump_until(editor, [&]() { return !editor.context().imports().running(); }));
        CHECK_FALSE(database.contains(part));
        (void) editor.ok("history.undo");
        CHECK_FALSE(database.contains(*copy));
        (void) editor.ok("history.redo");
        CHECK(database.find_by_path("assets://Pack 2/0.dat") == copy);
        CHECK(database.contains(part));
    }

    TEST_CASE("asset.duplicate - a late failure keeps the copy its message and Undo") {
        // One source a frame, so the picture still waits when the command answers.
        const editor_test::busy_clock busy = {};
        headless_editor editor(editor_test::one_worker_options());
        editor.log().allow_errors();
        editor.context().imports().set_clock(&busy);
        make_pack(editor, 5);
        const auto root = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(root / "Pack/Stone.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "Pack/Stone.png"}}));
        write_file_with_folders(root / "Pack/Stone.png", "broken");
        (void) editor.ok("asset.duplicate", duplicate_args("assets://Pack"));
        REQUIRE(editor.context().imports().running());
        REQUIRE(editor_test::pump_until(editor, [&]() { return !editor.context().imports().running(); }));
        CHECK(read_text_file(root / "Pack 2/Stone.png") == "broken");
        const auto log = read_text_file(editor.project_directory() / ".conjure/cache/import_log.txt");
        CHECK(log.find("Pack 2/Stone.png") != std::string::npos);
        CHECK(log.find("1 failed") != std::string::npos);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(root / "Pack 2"));
        editor.context().imports().set_clock(nullptr);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("asset.duplicate - the model precedes its prefab and an imported part follows Undo and Redo") {
        headless_editor editor(editor_test::one_worker_options());
        make_pack(editor, 4);
        const auto root = editor.project_directory() / "assets";
        const auto writeModel = [](const std::filesystem::path &path, bool material) {
            using testing::gltf_builder::gltf_test_builder;
            gltf_test_builder builder = {};
            testing::gltf_builder::node_input tree = {};
            tree.name = "Tree";
            const auto mesh = material ? gltf_test_builder::quad(1.0f, builder.add_material({})) :
                                         gltf_test_builder::quad(1.0f);
            tree.mesh = builder.add_mesh(mesh);
            builder.add_node(tree);
            const auto glb = builder.build_glb();
            REQUIRE_FALSE(glb.empty());
            write_file_with_folders(path, std::string_view(reinterpret_cast<const char *>(glb.data()), glb.size()));
        };
        writeModel(editor.project_directory() / "incoming.glb", false);
        (void) editor.ok("asset.import", core::json::object({
          {"source", "incoming.glb"}, {"destination", "Pack/tree.glb"}
        }));
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        REQUIRE_FALSE(database.find_by_path("assets://Pack/tree.glb#material/0").has_value());
        writeModel(root / "Pack/tree.glb", true);   // Re-exported after the last import.
        // One source a frame, however long a frame takes, so the model still waits when the command answers.
        const editor_test::busy_clock busy = {};
        editor.context().imports().set_clock(&busy);
        (void) editor.ok("asset.duplicate", duplicate_args("assets://Pack"));
        const auto model = database.find_by_path("assets://Pack 2/tree.glb");
        const auto prefab = database.find_by_path("assets://Pack 2/tree.prefab.json");
        REQUIRE(model.has_value());
        REQUIRE(prefab.has_value());
        CHECK(database.is_import_deferred(*prefab));   // Not imported ahead of the model either.
        const auto first = database.next_deferred({.sources = 100});
        CHECK(std::find(first.begin(), first.end(), *model) != first.end());
        CHECK(std::find(first.begin(), first.end(), *prefab) == first.end());
        editor.context().imports().set_clock(nullptr);
        const auto wait = [&]() {
            REQUIRE(editor_test::pump_until(editor, [&]() { return !editor.context().imports().running(); }));
        };
        wait();
        const auto part = database.find_by_path("assets://Pack 2/tree.glb#material/0");
        REQUIRE(part.has_value());
        SUBCASE("the import alone") {}
        SUBCASE("outside changes to the completed sidecar still refuse") {
            const auto path = root / "Pack 2/tree.glb.meta";
            const auto contents = read_text_file(path);
            std::string edited = {};
            SUBCASE("extra whitespace") {
                edited = contents + " ";
            }
            SUBCASE("a new byte order mark") {
                edited = "\xef\xbb\xbf" + contents;
            }
            write_file_with_folders(path, edited);
            CHECK_FALSE(editor.send("history.undo").ok);
            CHECK(read_text_file(path) == edited);
            write_file_with_folders(path, contents);
        }
        (void) editor.ok("history.undo");
        CHECK_FALSE(database.contains(*part));
        CHECK_FALSE(std::filesystem::exists(root / "Pack 2"));
        (void) editor.ok("history.redo");
        wait();
        CHECK(database.find_by_path("assets://Pack 2/tree.glb#material/0") == part);
        (void) editor.ok("history.undo");
        CHECK_FALSE(database.contains(*part));
        CHECK_FALSE(std::filesystem::exists(root / "Pack 2"));
    }
#endif

    TEST_CASE("asset.duplicate - a full step over the limit leaves no records or waiting copies") {
        headless_editor editor(editor_test::one_worker_options());
        make_pack(editor, 6);
        const auto root = editor.project_directory() / "assets";
        u64 bytes = 0;
        for (const auto &file : std::filesystem::directory_iterator(root / "Pack")) {
            bytes += file.file_size();
        }
        // The plan holds just one root. The final step also holds six records and thirteen inventory entries.
        auto &context = editor.context();
        context.undo().set_size_limit(bytes + 1024);
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("asset.duplicate", duplicate_args("assets://Pack")).has_value());
        CHECK_FALSE(client.wait().ok);
        CHECK_FALSE(context.imports().running());
        const auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        CHECK_FALSE(database.find_by_path("assets://Pack 2/0.dat").has_value());
        CHECK_FALSE(std::filesystem::exists(root / "Pack 2"));
    }

    TEST_CASE("asset.duplicate - closing the project leaves the copies and detaches the old imports") {
        const editor_test::busy_clock busy = {};
        headless_editor editor(editor_test::one_worker_options());
        make_pack(editor, 12);
        const auto root = editor.project_directory();
        const auto other = root / "second";
        editor_test::write_project(other, "second");
        editor.trust_project(other);
        editor.context().imports().set_clock(&busy);
        (void) editor.ok("asset.duplicate", duplicate_args("assets://Pack"));
        REQUIRE(editor.context().imports().running());
        // 11.dat can already have had its turn. Remember the actual outstanding copies across the switch.
        std::vector<assets::asset_id> waiting = {};
        {
            const auto &before = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const auto &cache = CONJURE_REQUIRE_NOT_NULL(before.cache());
            waiting = before.next_deferred({.sources = 12});
            REQUIRE_FALSE(waiting.empty());
            for (const auto &id : waiting) {
                REQUIRE_FALSE(cache.contains(id));
            }
        }
        (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}}));
        editor.pump(1);
        REQUIRE(editor.context().project()->description().name == "second");
        CHECK_FALSE(editor.context().imports().running());
        CHECK(read_text_file(root / "assets/Pack 2/11.dat") == "one");
        editor.context().imports().set_clock(nullptr);
        editor.trust_project(root);
        (void) editor.ok("project.open", core::json::object({{"path", root.generic_string()}}));
        editor.pump(1);
        REQUIRE(editor.context().project()->description().name != "second");
        REQUIRE(editor_test::pump_until(editor, [&]() { return !editor.context().imports().running(); }));
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto copy = database.find_by_path("assets://Pack 2/11.dat");
        REQUIRE(copy.has_value());
        CHECK_FALSE(database.is_stale(*copy));
        const auto &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
        for (const auto &id : waiting) {
            REQUIRE(database.find(id).has_value());
            CHECK_FALSE(database.is_stale(id));
            CONJURE_REQUIRE_OK(cache.read(id));
        }
    }

    TEST_CASE("asset.duplicate - the files of a folder are imported together") {
        headless_editor editor = {};
        const auto root = editor.project_directory();
        for (const auto *name : {"a", "b", "c"}) {
            write_file_with_folders(root / std::format("assets/Pack/{}.dat", name), name);
            (void) editor.ok("asset.import", core::json::object({{"source", std::format("Pack/{}.dat", name)}}));
        }
        (void) editor.ok("asset.duplicate", duplicate_args("assets://Pack"));
        // The log holds the last import only.
        CHECK(read_text_file(root / ".conjure/cache/import_log.txt").starts_with("imported 3 source(s)"));
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        for (const auto *name : {"a", "b", "c"}) {
            const auto copy = database.find_by_path(std::format("assets://Pack 2/{}.dat", name));
            REQUIRE(copy.has_value());
            CHECK_FALSE(database.is_stale(*copy));
        }
    }

    TEST_CASE("asset.duplicate - the saved index names a copy only once the move is complete") {
        modules::static_module_desc desc = {};
        desc.identifier = "asset_duplicate_probe";
        desc.manifestJson =
          R"({"schema": 1, "name": "test.asset_duplicate_probe", "version": "1.0.0", "kind": "plugin", "engine": "*"})";
        desc.entry = modules::detail::static_entry<&index_probe_entry>();
        headless_editor editor = {};
        auto &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().modules());
        const auto added = manager.add_static_module(desc);
        CONJURE_REQUIRE_OK(added);
        CONJURE_REQUIRE_OK(manager.load(added.value()));
        write_file_with_folders(editor.project_directory() / "assets/Thing.probe", "thing");
        (void) editor.ok("asset.import", core::json::object({{"source", "Thing.probe"}}));
        const auto index = editor.project_directory() / ".conjure/cache/db.bin";
        probed_index() = {.file = index};
        const auto answer = editor.send("asset.duplicate", duplicate_args("assets://Thing.probe"));
        const auto seen = probed_index().seen;
        probed_index() = {};
        REQUIRE_MESSAGE(answer.ok, answer.errorMessage);
        REQUIRE_FALSE(seen.empty());
        CHECK(seen.front().find("Thing.probe") != std::string::npos);
        CHECK(seen.front().find("Thing 2.probe") == std::string::npos);
        CHECK(read_text_file(index).find("Thing 2.probe") != std::string::npos);
    }

    TEST_CASE("asset.duplicate - an assets folder that Undo can't reach refuses before anything is copied") {
        const testing::temp_directory temp("duplicate_assets");
        const auto project = temp.path() / "project";
        const auto shared = temp.path() / "shared";
        write_file_with_folders(shared / "Map.txt", "shared");
        std::string_view folder = "../shared";
        SUBCASE("outside the project") {}
        SUBCASE("a link") {
            folder = "assets";
            write_file_with_folders(project / "note.txt", "makes the project folder");
            const auto made = testing::link_folder(shared, project / "assets");
            REQUIRE_MESSAGE(made.empty(), made);
        }
        write_file_with_folders(project / "project.cnjr", std::format(
          R"({{"schema_version":1,"name":"External","assets_root":"{}"}})", folder
        ));
        headless_editor editor = {};
        editor.trust_project(project);
        (void) editor.ok("project.open", core::json::object({{"path", project.generic_string()}, {"discard", true}}));
        editor.pump(2);
        REQUIRE(editor.ok("project.info").root()["name"].as_string() == "External");
        editor_test::parked_client client(editor);
        const auto refused = client.dispatch("asset.duplicate", duplicate_args("assets://Map.txt"));
        REQUIRE(refused.has_value());
        CHECK_FALSE(refused->ok);
        CHECK(refused->errorMessage.find("assets folder") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(shared / "Map 2.txt"));
    }

    TEST_CASE("asset.duplicate - a read-only source gives a copy that can be written") {
        headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        write_file_with_folders(root / "Map.txt", "kept");
        constexpr auto WRITE = std::filesystem::perms::owner_write;
        std::error_code error = {};
        std::filesystem::permissions(root / "Map.txt", std::filesystem::perms::owner_read, error);
        REQUIRE_FALSE(error);
        const auto answer = editor.send("asset.duplicate", duplicate_args("assets://Map.txt"));
        std::filesystem::permissions(root / "Map.txt", WRITE, std::filesystem::perm_options::add, error);
        REQUIRE_FALSE(error);
        REQUIRE_MESSAGE(answer.ok, answer.errorMessage);
        CHECK(read_text_file(root / "Map 2.txt") == "kept");
        CHECK((std::filesystem::status(root / "Map 2.txt", error).permissions() & WRITE) == WRITE);
        // A copy that somebody protects since stays, and Undo names the reason.
        std::filesystem::permissions(root / "Map 2.txt", std::filesystem::perms::owner_read, error);
        REQUIRE_FALSE(error);
        const auto refused = editor.send("history.undo");
        std::filesystem::permissions(root / "Map 2.txt", WRITE, std::filesystem::perm_options::add, error);
        REQUIRE_FALSE(error);
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorMessage.find("'Map 2.txt' is read-only") != std::string::npos);
        CHECK(read_text_file(root / "Map 2.txt") == "kept");
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(root / "Map 2.txt"));
    }

    TEST_CASE("asset.duplicate - an unsaved open scene asks to be saved") {
        headless_editor editor = {};
        (void) editor.ok("scene.save");
        (void) editor.create_entity("Unsaved");
        const auto refused = editor.send("asset.duplicate", duplicate_args(editor_test::TEST_SCENE));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorMessage == "Save test before duplicating it.");
        (void) editor.ok("scene.save");
        (void) editor.ok("asset.duplicate", duplicate_args(editor_test::TEST_SCENE));
    }

    TEST_CASE("asset.duplicate - a broken UI document is named, and doesn't stop the copy of another") {
        headless_editor editor = {};
        editor.log().allow_errors();   // The watcher may import the broken document meanwhile.
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/hud"}, {"kind", "SCREEN"}}));
        (void) editor.ok("ui.create", core::json::object({{"path", "ui/old"}, {"kind", "SCREEN"}}));
        const auto root = editor.project_directory() / "assets/ui";
        write_file_with_folders(root / "old.ui.json", "{\n<<<<<<< ours\n}");
        (void) editor.ok("asset.duplicate", duplicate_args("assets://ui/hud.ui.json"));
        CHECK(std::filesystem::exists(root / "hud 2.ui.json"));
        const auto refused = editor.send("asset.duplicate", duplicate_args("assets://ui/old.ui.json"));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorMessage.find("ui/old.ui.json") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(root / "old 2.ui.json"));
    }

    TEST_CASE("asset.duplicate - a number taken in another letter case is skipped beyond ASCII too") {
        headless_editor editor = {};
        const auto root = editor.project_directory() / "assets";
        const std::string lower = "\xC3\xA9t\xC3\xA9";
        const std::string upper = "\xC3\x89t\xC3\xA9";
        write_file_with_folders(root / moving::native(lower + ".txt"), "source");
        write_file_with_folders(root / moving::native(upper + " 2.txt"), "keep");
        (void) editor.ok("asset.duplicate", duplicate_args("assets://" + lower + ".txt"));
        CHECK(read_text_file(root / moving::native(lower + " 3.txt")) == "source");
        CHECK(read_text_file(root / moving::native(upper + " 2.txt")) == "keep");
    }

    TEST_CASE("asset.duplicate - a font and its glyph list get the same free number") {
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
            write_file_with_folders(fonts / "title 2.glyphs.json", "held");
            std::error_code error = {};
            std::filesystem::copy_file(
              core::executable_directory() / "engine/fonts/inter/Inter-Regular.ttf", fonts / "face.ttf", error
            );
            REQUIRE_FALSE(error);
        };
        headless_editor editor(options);
        const auto fonts = editor.project_directory() / "assets/fonts";
        auto args = duplicate_args("assets://fonts/title.font.json");
        SUBCASE("the font alone") {}
        SUBCASE("both selected") {
            args = core::json::object({{"assets", core::json::array({
              "assets://fonts/title.font.json", "assets://fonts/title.glyphs.json"
            })}});
        }
        const auto copies = editor.ok("asset.duplicate", args);
        CHECK(copies.root()["files"].as_u64() == 2);
        CHECK(std::filesystem::exists(fonts / "title 3.font.json"));
        CHECK(read_text_file(fonts / "title 3.glyphs.json") == LIST);
        CHECK(read_text_file(fonts / "title 2.glyphs.json") == "held");
        CHECK_FALSE(std::filesystem::exists(fonts / "title 2.font.json"));
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(fonts / "title 3.font.json"));
        CHECK_FALSE(std::filesystem::exists(fonts / "title 3.glyphs.json"));
        CHECK(read_text_file(fonts / "title.glyphs.json") == LIST);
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
