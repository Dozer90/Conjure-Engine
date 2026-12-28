#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/ui/panels/asset_drop.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/core/clock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/ui/panels/asset_browser_panel.h"
#include "conjure/editor/undo_stack.h"

#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// asset_drop.h (the Assets panel's drops, internal): the plan of a drop, the question's sentences, and the frame task
// that imports a planned drop over several frames as one undo step, its Cancel and its release with the engine.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    // One triangle with an embedded buffer (as test_commands_asset_prefab.cpp's): a model that reads no side file.
    constexpr std::string_view TRIANGLE_GLTF = R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0, "name": "triangle"}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 1}, "indices": 0}]}],
  "buffers": [{
    "uri": "data:application/octet-stream;base64,AAABAAIAAAAAAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAACAPwAAAAA=",
    "byteLength": 44
  }],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 6, "target": 34963},
    {"buffer": 0, "byteOffset": 8, "byteLength": 36, "target": 34962}
  ],
  "accessors": [
    {"bufferView": 0, "componentType": 5123, "count": 3, "type": "SCALAR", "max": [2], "min": [0]},
    {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3", "max": [1, 1, 0], "min": [0, 0, 0]}
  ]
})";

    std::string dropped_path(const std::filesystem::path &path) {
        const std::u8string text = path.u8string();
        return std::string(text.begin(), text.end());
    }

    /// <summary>
    /// The record of an asset path, nullopt when the database has none.
    /// </summary>
    [[nodiscard]] std::optional<assets::asset_record> record_of(
      editor_test::headless_editor &editor,
      std::string_view assetPath
    ) {
        const assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        const std::optional<assets::asset_id> id = database->find_by_path(assetPath);
        if (!id.has_value()) {
            return std::nullopt;
        }
        return database->find(*id);
    }

    /// <summary>
    /// Pack/ with three plain files (rank 0) and a glTF that reads none of them (rank 1, a data-URI buffer).
    /// </summary>
    std::filesystem::path write_pack(const testing::temp_directory &outside) {
        (void) editor_test::write_tiny_png(outside.path() / "Pack" / "art" / "a.png");
        (void) editor_test::write_tiny_png(outside.path() / "Pack" / "art" / "b.png");
        REQUIRE(outside.write_text("Pack/notes.txt", "read me").has_value());
        REQUIRE(outside.write_text("Pack/model/tri.gltf", TRIANGLE_GLTF).has_value());
        return outside.path() / "Pack";
    }

    /// <summary>
    /// A plan of 'files' files of 'size' bytes each, all copied in, for the question's sentences.
    /// </summary>
    [[nodiscard]] drop_plan made_up_plan(usize files, u64 size) {
        drop_plan plan = {};
        for (usize index = 0; index < files; ++index) {
            plan.files.push_back({.source = std::format("/x/{}.png", index),
                                  .assetPath = std::format("assets://x/{}.png", index),
                                  .size = size});
        }
        plan.copied = files;
        plan.bytes = files * size;
        plan.copiedBytes = files * size;
        return plan;
    }

    /// <summary>
    /// Ticks the task until it reports finished (at most 'limit' ticks); the ticks it took.
    /// </summary>
    usize tick_out(drop_import_task &task, editor_context &context, usize limit = 100) {
        usize ticks = 0;
        while (ticks < limit) {
            ++ticks;
            if (task.tick(context)) {
                break;
            }
        }
        return ticks;
    }
}

TEST_SUITE("editor/ui/panels/asset_drop") {

    TEST_CASE("import_rank - side-file readers after plain files, UI documents after them, registries last") {
        CHECK(import_rank("assets://a/b.png") == 0);
        CHECK(import_rank("assets://a/scene.bin") == 0);
        CHECK(import_rank("assets://a/notes.txt") == 0);
        CHECK(import_rank("assets://a/scene.gltf") == 1);
        CHECK(import_rank("assets://a/SCENE.GLB") == 1);
        CHECK(import_rank("assets://fonts/body.font.json") == 1);
        CHECK(import_rank("assets://ui/menu.ui.json") == 2);
        CHECK(import_rank("assets://ui/all.uiregistry.json") == 3);
        CHECK(import_rank("assets://a/plain.json") == 0);
    }

    TEST_CASE("question_for - asks past 200 files or 100 MiB, shows the count and size, and the undo hint") {
        constexpr usize THRESHOLD = asset_browser_panel::IMPORT_QUESTION_THRESHOLD;
        constexpr usize CAP = asset_browser_panel::IMPORT_COUNT_CAP;
        const drop_question few = question_for(made_up_plan(THRESHOLD, 10), CAP);
        CHECK_FALSE(few.needed);
        const drop_question many = question_for(made_up_plan(THRESHOLD + 1, 10), CAP);
        CHECK(many.needed);
        CHECK(many.canImport);
        REQUIRE_FALSE(many.lines.empty());
        CHECK(many.lines.front() == std::format(
          "Import {} files ({}) into the project's assets?",
          THRESHOLD + 1,
          "2 KB"
        ));
        CHECK(many.hint == "One undo removes the files it copies.");
        // Size alone: two files over 100 MiB.
        constexpr u64 HALF = asset_browser_panel::IMPORT_QUESTION_BYTES / 2;
        const drop_question large = question_for(made_up_plan(2, HALF + 1), CAP);
        CHECK(large.needed);
        CHECK(large.lines.front().find("100 MB") != std::string::npos);
        // Nothing copied (all in place): no hint.
        drop_plan inPlace = made_up_plan(THRESHOLD + 1, 1);
        for (drop_file &file : inPlace.files) {
            file.inPlace = true;
        }
        inPlace.copied = 0;
        inPlace.copiedBytes = 0;
        CHECK(question_for(inPlace, CAP).hint.empty());
        CHECK(question_for(inPlace, CAP).lines.front().ends_with(" already in the project's assets?"));
        // What is left out is said.
        drop_plan partial = made_up_plan(THRESHOLD + 1, 1);
        partial.taken = 3;
        partial.unreadable = {"/x/locked: access denied", "/x/other: access denied"};
        partial.folderLinks = {"/x/link"};
        const drop_question said = question_for(partial, CAP);
        CHECK(said.lines.size() == 4);
        CHECK(said.lines[1] == "3 files are left out: their names are already in the project or in this drop.");
        CHECK(said.lines[2] == "2 folders cannot be read and are left out.");
        CHECK(said.lines[3] == "1 folder link is left out: links are not followed.");
    }

    TEST_CASE("question_for - a small mixed drop asks before importing the remaining files") {
        drop_plan plan = made_up_plan(3, 1024);
        CHECK_FALSE(question_for(plan, 100).needed);
        SUBCASE("occupied") {
            plan.taken = 1;
            plan.takenNames = {"assets://cell_glow.png"};
        }
        SUBCASE("unavailable") {
            plan.unavailable = {"absent.png"};
        }
        SUBCASE("invalid path") {
            plan.unnamable = {"tile#1.png"};
        }
        SUBCASE("unreadable folder") {
            plan.unreadable = {"textures: access denied"};
        }
        SUBCASE("folder link") {
            plan.folderLinks = {"textures"};
        }
        const auto mixed = question_for(plan, 100);
        CHECK(mixed.needed);
        CHECK(mixed.canImport);
    }

    TEST_CASE("question_for - past the cap, or without the disk space, there is no Import") {
        drop_plan stopped = made_up_plan(3, 1);
        stopped.stopped = true;
        const drop_question capped = question_for(stopped, 10000);
        CHECK(capped.needed);
        CHECK_FALSE(capped.canImport);
        REQUIRE(capped.lines.size() == 1);
        CHECK(capped.lines.front() ==
              "This drop holds more than 10,000 files or folders. Drop smaller folders, a few at a time.");
        CHECK(capped.hint.empty());

        drop_plan full = made_up_plan(3, 4096);
        full.freeBytes = 1024;
        CHECK_FALSE(fits_on_disk(full));
        const drop_question noRoom = question_for(full, 10000);
        CHECK(noRoom.needed);
        CHECK_FALSE(noRoom.canImport);
        CHECK(noRoom.hint.empty());
        // The reason alone: no "Import ...?" beside a lone Close.
        REQUIRE(noRoom.lines.size() == 1);
        CHECK(noRoom.lines.back() == std::format(
          "The files need {} of disk space, and the project's drive has {} free.",
          "12 KB",
          "1 KB"
        ));
        full.freeBytes = 3 * 4096;
        CHECK(fits_on_disk(full));
        CHECK_FALSE(question_for(full, 10000).needed);
    }

    TEST_CASE("plan_drop - a folder's files by rank and path, its new folders outermost first, junk left out") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::filesystem::path pack = write_pack(outside);
        REQUIRE(outside.write_text("Pack/art/a.png.meta", "{}").has_value());
        REQUIRE(outside.write_text("Pack/.git/HEAD", "ref").has_value());
        REQUIRE(outside.write_text("Pack/Thumbs.db", "x").has_value());
        REQUIRE(outside.write_text("Pack/desktop.ini", "x").has_value());
        const std::array<std::string, 1> paths = {dropped_path(pack)};
        const drop_plan plan = plan_drop(editor.context(), paths, 100);
        CHECK_FALSE(plan.single);
        CHECK_FALSE(plan.stopped);
        REQUIRE(plan.files.size() == 4);
        CHECK(plan.files[0].assetPath == "assets://Pack/art/a.png");
        CHECK(plan.files[1].assetPath == "assets://Pack/art/b.png");
        CHECK(plan.files[2].assetPath == "assets://Pack/notes.txt");
        CHECK(plan.files[3].assetPath == "assets://Pack/model/tri.gltf");
        CHECK(plan.files[3].rank == 1);
        CHECK(plan.copied == 4);
        CHECK(plan.taken == 0);
        CHECK(plan.bytes == plan.copiedBytes);
        CHECK(plan.bytes == 2 * editor_test::tiny_png_bytes().size() + 7 + TRIANGLE_GLTF.size());
        CHECK(plan.freeBytes.has_value());
        const std::vector<std::string> folders = {"assets://Pack", "assets://Pack/art", "assets://Pack/model"};
        CHECK(plan.newFolders == folders);
        // Past the cap the listing stops.
        CHECK(plan_drop(editor.context(), paths, 2).stopped);
        // One file alone is a single import, nothing else worked out but its size and place.
        const std::array<std::string, 1> alone = {dropped_path(pack / "notes.txt")};
        const drop_plan single = plan_drop(editor.context(), alone, 100);
        CHECK(single.single);
        REQUIRE(single.files.size() == 1);
        CHECK(single.files.front().assetPath == "assets://notes.txt");
        CHECK(single.bytes == 7);
    }

    TEST_CASE("plan_drop - into a folder: every copy and new folder under it, and the question names it") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "art" / "there.png");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        drop_plan plan = plan_drop(editor.context(), paths, 100, "art");
        REQUIRE_FALSE(plan.files.empty());
        for (const drop_file &file : plan.files) {
            CHECK(file.assetPath.starts_with("assets://art/Pack/"));
        }
        REQUIRE_FALSE(plan.newFolders.empty());
        CHECK(plan.newFolders.front() == "assets://art/Pack");
        CHECK(question_for(plan, 100).lines.front().ends_with(" into assets/art?"));
        plan.folder.clear();
        CHECK(question_for(plan, 100).lines.front().ends_with(" into the project's assets?"));
        // A lone file whose name is taken there, not at the top.
        const std::array<std::string, 1> taken = {
          dropped_path(editor_test::write_tiny_png(outside.path() / "there.png")),
        };
        CHECK(plan_drop(editor.context(), taken, 100, "art").taken == 1);
        CHECK(plan_drop(editor.context(), taken, 100).taken == 0);
    }

    TEST_CASE("regression - a drop into an open folder with '#' in its name says why nothing is copied") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        std::filesystem::create_directories(assets / "C# art");
        (void) editor_test::write_tiny_png(assets / "Here" / "here.png");
        const std::array<std::string, 3> paths = {
          dropped_path(editor_test::write_tiny_png(outside.path() / "a.png")),
          dropped_path(write_pack(outside)),
          dropped_path(assets / "Here"),
        };
        const testing::log_capture logs;
        const drop_plan plan = plan_drop(editor.context(), paths, 100, "C# art");
        // What is in the project already imports where it is, whatever folder is open.
        REQUIRE(plan.files.size() == 1);
        CHECK(plan.files.front().assetPath == "assets://Here/here.png");
        CHECK(plan.newFolders.empty());
        CHECK(plan.reported);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "nothing is copied into 'C# art', the open folder"));
    }

    TEST_CASE("plan_drop - the blocked destination keeps every refused file and folder beside in-place imports") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const auto here = editor_test::write_tiny_png(editor.project_directory() / "assets/in/stays.png");
        const auto copy = editor_test::write_tiny_png(outside.path() / "pack/a.png");
        const std::array<std::string, 2> paths = {dropped_path(copy.parent_path()), dropped_path(here)};
        const auto plan = plan_drop(editor.context(), paths, 100, "C# art");
        REQUIRE(plan.files.size() == 1);
        CHECK(plan.files.front().inPlace);
        CHECK(plan.copied == 0);
        REQUIRE(plan.blockedFiles.size() == 1);
        CHECK(plan.blockedFiles.front() == "C# art/pack/a.png");
        REQUIRE(plan.blockedFolders.size() == 1);
        CHECK(plan.blockedFolders.front() == "C# art/pack");
        CHECK(question_for(plan, 100).needed);
    }

    TEST_CASE("spelled_asset_path - the part that exists as the disk spells it, everything else as typed") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const std::filesystem::path assets = editor.project_directory() / "assets";
        std::filesystem::create_directories(assets / "textures" / "ui");
        CHECK(spelled_asset_path(context, "textures/new.png") == "textures/new.png");
        CHECK(spelled_asset_path(context, "Brand/New") == "Brand/New");
        CHECK(spelled_asset_path(context, "") == "");
        CHECK(spelled_asset_path(context, "../outside") == "../outside");
        const std::string full = dropped_path(assets / "textures");
        CHECK(spelled_asset_path(context, full) == full);
        if (std::filesystem::exists(assets / "Textures")) {
            CHECK(spelled_asset_path(context, "Textures/UI/New.png") == "textures/ui/New.png");
            CHECK(spelled_asset_path(context, "assets://TEXTURES/stone.cmat") == "assets://textures/stone.cmat");
        }
    }

    TEST_CASE("import_destination - into the folder under the file's name, none where import's own choice is right") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("import");
        const std::string file = dropped_path(editor_test::write_tiny_png(outside.path() / "hero.png"));
        const std::filesystem::path assets = editor.project_directory() / "assets";
        const std::string inside = dropped_path(editor_test::write_tiny_png(assets / "here.png"));
        editor_context &context = editor.context();
        CHECK(import_destination(context, file, "art/ui") == std::optional<std::string>("art/ui/hero.png"));
        CHECK_FALSE(import_destination(context, file, "").has_value());
        CHECK_FALSE(import_destination(context, inside, "art").has_value());
        CHECK_FALSE(import_destination(context, "here.png", "art").has_value());
        CHECK_FALSE(import_destination(context, "assets://here.png", "art").has_value());
    }

    TEST_CASE("drop_import_task - one file a tick at budget 0, n of N, and one undo step only at the end") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        const usize steps = editor.context().undo().size();
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
        CHECK(progress->total == 4);
        CHECK(progress->phase == drop_phase::STARTING);
        // The first tick makes the folders and imports nothing.
        CHECK_FALSE(task.tick(editor.context()));
        CHECK(progress->phase == drop_phase::IMPORTING);
        CHECK(progress->done == 0);
        CHECK(std::filesystem::is_directory(editor.project_directory() / "assets" / "Pack" / "art"));
        for (usize expected = 1; expected < 4; ++expected) {
            CHECK_FALSE(task.tick(editor.context()));
            CHECK(progress->done == expected);
            CHECK(editor.context().undo().size() == steps);
        }
        CHECK(task.tick(editor.context()));
        CHECK(progress->phase == drop_phase::DONE);
        CHECK(progress->done == 4);
        CHECK(progress->copied == 4);
        REQUIRE(editor.context().undo().size() == steps + 1);
        const undo_entry *entry = editor.context().undo().entries().back();
        CHECK(entry->label == "Import 4 files");
        // The text file no importer reads is kept; the model imported after the plain files.
        const std::optional<assets::asset_record> notes = record_of(editor, "assets://Pack/notes.txt");
        REQUIRE(notes.has_value());
        CHECK(notes->importerId.empty());
        const std::optional<assets::asset_record> model = record_of(editor, "assets://Pack/model/tri.gltf");
        REQUIRE(model.has_value());
        CHECK(model->importerId == "conjure.renderer.gltf");
        // One undo takes back the files and the folders.
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "Pack"));
        (void) editor.ok("history.redo");
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "Pack" / "notes.txt"));
        CHECK(record_of(editor, "assets://Pack/notes.txt")->id == notes->id);
        CHECK(record_of(editor, "assets://Pack/model/tri.gltf")->id == model->id);
    }

    TEST_CASE("drop_import_task - Cancel while the plain files are copied, or while the model imports, keeps nothing") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        const usize steps = editor.context().undo().size();
        const usize records = editor.context().asset_database()->record_count();
        usize ticksBeforeCancel = 0;
        SUBCASE("during the copy of the plain files") {
            ticksBeforeCancel = 2;
        }
        SUBCASE("after the model imported, before the end") {
            ticksBeforeCancel = 4;
        }
        SUBCASE("before any file, as the progress shows") {
            ticksBeforeCancel = 1;
        }
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        drop_plan plan = plan_drop(editor.context(), paths, 100);
        // The model last: a cancel after four ticks lands with it imported.
        REQUIRE(plan.files.size() == 4);
        std::swap(plan.files[2], plan.files[3]);
        drop_import_task task(progress, std::move(plan), 0.0, clock);
        for (usize tick = 0; tick < ticksBeforeCancel; ++tick) {
            REQUIRE_FALSE(task.tick(editor.context()));
        }
        CHECK(progress->done == ticksBeforeCancel - 1);
        progress->cancelRequested = true;
        // The first tick only says so; then one step a tick (budget 0), newest first, until nothing is left.
        CHECK_FALSE(task.tick(editor.context()));
        CHECK(progress->phase == drop_phase::CANCELLING);
        CHECK(progress->running());
        const usize copied = progress->copied;
        const usize folders = 3;
        CHECK(tick_out(task, editor.context()) == copied + folders);
        CHECK(progress->phase == drop_phase::CANCELLED);
        CHECK(progress->done == 0);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "Pack"));
        CHECK(editor.context().undo().size() == steps);
        CHECK(editor.context().asset_database()->record_count() == records);
        // Finished: further ticks do nothing.
        CHECK(task.tick(editor.context()));
    }

    TEST_CASE("drop_import_task - release_engine while importing takes everything back, after the end keeps it") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        const std::filesystem::path pack = editor.project_directory() / "assets" / "Pack";
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        SUBCASE("while importing") {
            drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
            REQUIRE_FALSE(task.tick(editor.context()));
            REQUIRE_FALSE(task.tick(editor.context()));
            REQUIRE(progress->done == 1);
            task.release_engine(editor.context());
            CHECK(progress->phase == drop_phase::CANCELLED);
            CHECK_FALSE(std::filesystem::exists(pack));
            // Idempotent, and finished from the next tick.
            task.release_engine(editor.context());
            CHECK(task.tick(editor.context()));
        }
        SUBCASE("after the end") {
            drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
            CHECK(tick_out(task, editor.context()) == 5);
            REQUIRE(progress->phase == drop_phase::DONE);
            const usize steps = editor.context().undo().size();
            task.release_engine(editor.context());
            CHECK(progress->phase == drop_phase::DONE);
            CHECK(std::filesystem::is_regular_file(pack / "notes.txt"));
            CHECK(editor.context().undo().size() == steps);
        }
    }

    TEST_CASE("drop_import_task - each model prefab follows its source through a grouped drop or Cancel") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const testing::temp_directory outside("drop");
        REQUIRE(outside.write_text("a.gltf", TRIANGLE_GLTF).has_value());
        REQUIRE(outside.write_text("b.gltf", TRIANGLE_GLTF).has_value());
        const std::array<std::string, 2> paths = {
          dropped_path(outside.path() / "a.gltf"), dropped_path(outside.path() / "b.gltf")
        };
        const usize steps = context.undo().size();
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        drop_import_task task(progress, plan_drop(context, paths, 100), 0.0, clock);
        REQUIRE(progress->total == 2);
        REQUIRE_FALSE(task.tick(context));
        REQUIRE_FALSE(task.tick(context));
        REQUIRE(progress->done == 1);
        REQUIRE(record_of(editor, "assets://a.prefab.json").has_value());
        CHECK(context.undo().size() == steps);
        const auto check = [&](bool present) {
            for (const auto *name : {"a.gltf", "a.prefab.json", "b.gltf", "b.prefab.json"}) {
                CAPTURE(name);
                const auto path = std::format("assets://{}", name);
                CHECK(context.filesystem().exists(path) == present);
                CHECK(context.filesystem().exists(path + ".meta") == present);
                CHECK(record_of(editor, path).has_value() == present);
            }
        };
        SUBCASE("cancel after the first model") {
            progress->cancelRequested = true;
            (void) tick_out(task, context);
            CHECK(progress->phase == drop_phase::CANCELLED);
            CHECK(context.undo().size() == steps);
            check(false);
        }
        SUBCASE("finish both as one step") {
            REQUIRE(task.tick(context));
            REQUIRE(progress->phase == drop_phase::DONE);
            CHECK(progress->copied == 2);
            REQUIRE(context.undo().size() == steps + 1);
            CHECK(context.undo().entries().back()->label == "Import 2 files");
            check(true);
            (void) editor.ok("history.undo");
            check(false);
            (void) editor.ok("history.redo");
            check(true);
        }
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS && defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("import_single - only a fresh model copy starts with Exact and keeps it through Redo") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
        const testing::temp_directory outside("drop");
        REQUIRE(outside.write_text("room.gltf", TRIANGLE_GLTF).has_value());
        const auto source = dropped_path(outside.path() / "room.gltf");
        const std::array<std::string, 1> paths = {source};
        const auto plan = plan_drop(context, paths, 100);
        REQUIRE(plan.files.size() == 1);
        import_single(context, plan.files.front());
        const auto shape = database.find_by_path("assets://room.gltf#collision/0");
        REQUIRE(shape.has_value());
        const auto sibling = editor.project_directory() / "assets/room.prefab.json";
        const auto text = editor_test::read_text_file(sibling);
        CHECK(text.find("conjure.physics.mesh_collider") != std::string::npos);
        CHECK(text.find(shape->to_string()) != std::string::npos);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(sibling));
        CHECK_FALSE(database.contains(*shape));
        (void) editor.ok("history.redo");
        CHECK(database.find_by_path("assets://room.gltf#collision/0") == shape);
        CHECK(editor_test::read_text_file(sibling) == text);
        (void) editor.ok("asset.import", core::json::object({
          {"source", "room.gltf"}, {"options", core::json::object({{"collision", "none"}})}
        }));
        auto replacement = core::json::object({{"source", source}, {"destination", "room.gltf"}});
        seed_model_collision(context, replacement);
        CHECK_FALSE(replacement.root().contains("options"));
        auto existing = core::json::object({{"source", "room.gltf"}});
        seed_model_collision(context, existing);
        CHECK_FALSE(existing.root().contains("options"));
        auto fresh = core::json::object({{"source", "elsewhere/other.GLB"}});
        seed_model_collision(context, fresh);
        CHECK(fresh.root()["options"]["collision"].as_string() == "exact");
        // Use default in Properties goes back to the same value. Other settings are left out of the sidecar.
        const auto collision = default_import_value("conjure.renderer.gltf", "collision");
        CHECK(collision.root() == fresh.root()["options"]["collision"]);
        CHECK(default_import_value("conjure.renderer.gltf", "scale").root().is_null());
        CHECK(default_import_value("conjure.renderer.texture", "filter").root().is_null());
        REQUIRE(outside.write_text("other.gltf", TRIANGLE_GLTF).has_value());
        (void) editor.ok("asset.import", core::json::object({
          {"source", dropped_path(outside.path() / "other.gltf")}
        }));
        CHECK_FALSE(database.find_by_path("assets://other.gltf#collision/0").has_value());
    }

    TEST_CASE("drop_import_task - a grouped model gets Exact but an in-place model keeps None") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const testing::temp_directory outside("drop");
        const auto inside = editor.project_directory() / "assets/local.gltf";
        CONJURE_REQUIRE_OK(context.filesystem().write_text_file("assets://local.gltf", TRIANGLE_GLTF));
        const std::array<std::string, 2> paths = {dropped_path(write_pack(outside)), dropped_path(inside)};
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        drop_import_task task(progress, plan_drop(context, paths, 100), 0.0, clock);
        (void) tick_out(task, context);
        REQUIRE(progress->phase == drop_phase::DONE);
        CHECK(record_of(editor, "assets://Pack/model/tri.gltf#collision/0").has_value());
        CHECK(record_of(editor, "assets://local.gltf").has_value());
        CHECK_FALSE(record_of(editor, "assets://local.gltf#collision/0").has_value());
    }
#endif

    TEST_CASE("import_single - the model prefab counts towards the size limit of the drop's undo") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const testing::temp_directory outside("drop");
        REQUIRE(outside.write_text("a.gltf", TRIANGLE_GLTF).has_value());
        const std::array<std::string, 1> paths = {dropped_path(outside.path() / "a.gltf")};
        const auto plan = plan_drop(context, paths, 100);
        REQUIRE(plan.single);
        import_single(context, plan.files.front());
        undo_stack &stack = context.undo();
        REQUIRE(stack.size() == 1);
        CHECK(stack.disk_size() == 0);      // both files are in the project, and nowhere else
        const auto prefab = context.filesystem().read_file("assets://a.prefab.json");
        CONJURE_REQUIRE_OK(prefab);
        const usize model = TRIANGLE_GLTF.size();
        const usize generated = prefab.value().size();
        REQUIRE(generated > 16);

        // The undo adds both files. With room for both it can be redone.
        const auto held = stack.total_size();
        stack.set_size_limit(held + model + generated + 1024);
        (void) editor.ok("history.undo");
        CHECK_FALSE(context.filesystem().exists("assets://a.gltf"));
        CHECK_FALSE(context.filesystem().exists("assets://a.prefab.json"));
        CHECK(stack.disk_size() == model + generated);
        REQUIRE(stack.can_redo());
        (void) editor.ok("history.redo");
        CHECK(stack.disk_size() == 0);
        REQUIRE(record_of(editor, "assets://a.prefab.json").has_value());

        // Only the prefab takes it over a limit that has room for the model.
        stack.set_size_limit(stack.total_size() + model + generated / 2);
        (void) editor.ok("history.undo");
        CHECK_FALSE(context.filesystem().exists("assets://a.gltf"));
        CHECK_FALSE(context.filesystem().exists("assets://a.prefab.json"));
        CHECK_FALSE(stack.can_redo());
        CHECK(stack.disk_size() == 0);
    }

    TEST_CASE("drop_import_task - a budget of time imports several files a tick, at least one") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        auto progress = std::make_shared<drop_progress>();
        // The manual clock never moves: a whole second's budget is never used up, so the second tick takes all.
        core::manual_clock clock = {};
        drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 1.0, clock);
        CHECK_FALSE(task.tick(editor.context()));
        CHECK(task.tick(editor.context()));
        CHECK(progress->done == 4);
    }

    TEST_CASE("drop_import_task - nothing copied and no folder made pushes no step, a folder made is one") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        core::manual_clock clock = {};
        {
            auto progress = std::make_shared<drop_progress>();
            drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
            (void) tick_out(task, editor.context());
            REQUIRE(progress->copied == 4);
        }
        const usize steps = editor.context().undo().size();
        const testing::log_capture logs;
        const drop_plan again = plan_drop(editor.context(), paths, 100);
        CHECK(again.files.empty());
        CHECK(again.taken == 4);
        CHECK(again.copied == 0);
        CHECK(again.newFolders.empty());
        CHECK(logs.contains(core::log_level::WARN, "already exist"));
        CHECK(question_for(again, 100).hint.empty());
        CHECK_FALSE(question_for(again, 100).canImport);
        // A plan whose copies are all refused when they run (the names taken since) still makes its folders: a step.
        drop_plan stale = made_up_plan(0, 0);
        stale.files.push_back({.source = dropped_path(outside.path() / "Pack" / "notes.txt"),
                               .assetPath = "assets://Pack/notes.txt",
                               .size = 7});
        stale.newFolders = {"assets://Fresh"};
        stale.copied = 1;
        auto progress = std::make_shared<drop_progress>();
        drop_import_task task(progress, std::move(stale), 0.0, clock);
        (void) tick_out(task, editor.context());
        CHECK(progress->phase == drop_phase::DONE);
        CHECK(progress->copied == 0);
        REQUIRE(editor.context().undo().size() == steps + 1);
        CHECK(editor.context().undo().entries().back()->label == "Create folder 'assets://Fresh'");
        CHECK(std::filesystem::is_directory(editor.project_directory() / "assets" / "Fresh"));
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "Fresh"));
    }

    TEST_CASE("drop_import_task - a drop too large for the undo limit is one step that cannot be redone") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        (void) editor.create_entity("Before");
        const usize steps = editor.context().undo().size();
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
        (void) tick_out(task, editor.context());
        REQUIRE(progress->phase == drop_phase::DONE);
        const undo_entry *entry = editor.context().undo().entries().back();
        CHECK(entry->label == "Import 4 files");
        CHECK(entry->undo.size() == 7);
        CHECK(editor.context().undo().size() == steps + 1);
        // What the history holds now fits; the four files, which the undo adds, do not.
        editor.context().undo().set_size_limit(editor.context().undo().total_size());
        const core::json::document undone = editor.ok("history.undo");
        CHECK(undone.root()["redoDropped"].as_u64() == 1);
        CHECK_FALSE(undone.root()["canRedo"].as_bool(true));
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "Pack"));
        // The step before it still undoes.
        CHECK(editor.context().undo().can_undo());
    }

    TEST_CASE("regression - F756 a drop whose undo passes the size limit is undone, keeps older steps and ends redo") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        (void) editor.create_entity("Before");
        const usize steps = editor.context().undo().size();
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
        (void) tick_out(task, editor.context());
        REQUIRE(progress->phase == drop_phase::DONE);
        undo_stack &stack = editor.context().undo();
        CHECK(stack.size() == steps + 1);
        CHECK(stack.disk_size() == 0);      // the files are in the project, and nowhere else
        // What the history holds now fits. The undo adds the four files, which do not.
        stack.set_size_limit(stack.total_size());
        const core::json::document undone = editor.ok("history.undo");
        CHECK(undone.root()["applied"].as_u64() == 1);
        CHECK(undone.root()["redoDropped"].as_u64() == 1);
        CHECK_FALSE(undone.root()["canRedo"].as_bool(true));
        CHECK(undone.root()["message"].as_string().find("cannot be redone") != std::string_view::npos);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "Pack"));
        CHECK(stack.size() == steps);
        CHECK(stack.disk_size() == 0);
    }

    TEST_CASE("drop_import_task - the undo of a drop goes on past what it cannot remove, names it and ends redo") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
        (void) tick_out(task, editor.context());
        REQUIRE(progress->phase == drop_phase::DONE);
        const std::filesystem::path pack = editor.project_directory() / "assets" / "Pack";
        const usize records = editor.context().asset_database()->record_count();
        std::error_code removed = {};
        SUBCASE("a file deleted outside the editor: its record and .meta go too, and nothing stays") {
            REQUIRE(std::filesystem::remove(pack / "art" / "a.png", removed));
            const core::json::document undone = editor.ok("history.undo");
            CHECK(undone.root()["applied"].as_u64() == 1);
            CHECK_FALSE(undone.root().contains("message"));
            CHECK_FALSE(std::filesystem::exists(pack));
            CHECK(editor.context().asset_database()->record_count() < records);
            CHECK_FALSE(record_of(editor, "assets://Pack/art/a.png").has_value());
            CHECK(undone.root()["canRedo"].as_bool());
        }
        SUBCASE("a folder something else wrote into stays, the ones beside it go, and one WARN names it") {
            // A file of its own (as a scene saved there), then a step undone into the redo tail.
            std::ofstream(pack / "model" / "mine.txt", std::ios::binary) << "kept";
            REQUIRE(std::filesystem::is_regular_file(pack / "model" / "mine.txt"));
            (void) editor.create_entity("Later");
            (void) editor.ok("history.undo");
            REQUIRE(editor.context().undo().can_redo());
            const testing::log_capture logs;
            const core::json::document undone = editor.ok("history.undo");
            CHECK(undone.root()["redoDropped"].as_u64() == 2);
            CHECK(undone.root()["message"].as_string().find("assets://Pack/model") != std::string_view::npos);
            CHECK(logs.count(core::log_level::WARN) == 1);
            CHECK(logs.contains(core::log_level::WARN, "'Import 4 files' is undone except for what could not be"));
            CHECK_FALSE(std::filesystem::exists(pack / "notes.txt"));
            CHECK_FALSE(std::filesystem::exists(pack / "art"));
            CHECK_FALSE(std::filesystem::exists(pack / "model" / "tri.gltf"));
            CHECK(std::filesystem::is_regular_file(pack / "model" / "mine.txt"));
            CHECK_FALSE(editor.context().undo().can_redo());
        }
    }

    TEST_CASE("regression - F756 a drop that cannot be redone deletes no file somebody changed after it") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
        (void) tick_out(task, editor.context());
        REQUIRE(progress->phase == drop_phase::DONE);
        const std::filesystem::path project = editor.project_directory();
        const std::filesystem::path pack = project / "assets" / "Pack";
        const std::filesystem::path changed = pack / "notes.txt";
        std::ofstream(changed, std::ios::binary) << "changed by a person";
        // This one makes the redo impossible.
        std::ofstream(pack / "model" / "mine.txt", std::ios::binary) << "kept";

        const core::json::document undone = editor.ok("history.undo");
        CHECK(undone.root()["redoDropped"].as_u64() == 1);
        CHECK_FALSE(editor.context().undo().can_redo());
        CHECK(editor_test::read_text_file(changed) == "changed by a person");
        CHECK(editor_test::read_text_file(pack / "model" / "mine.txt") == "kept");
        CHECK_FALSE(std::filesystem::exists(pack / "art"));
        // What the undo took out for the redo alone is gone with it.
        CHECK(editor.context().undo().disk_size() == 0);
        CHECK_FALSE(std::filesystem::exists(project / ".conjure" / "recovered"));
    }

    TEST_CASE("drop_import_task - a file a protocol client deletes during the import does not stop the drop's undo") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
        REQUIRE_FALSE(task.tick(editor.context()));
        REQUIRE_FALSE(task.tick(editor.context()));
        REQUIRE(record_of(editor, "assets://Pack/art/a.png").has_value());
        (void) editor.ok("asset.delete", core::json::object({{"asset", "Pack/art/a.png"}}));
        const testing::log_capture logs;
        SUBCASE("the undo of the finished drop") {
            (void) tick_out(task, editor.context());
            REQUIRE(progress->phase == drop_phase::DONE);
            (void) editor.ok("history.undo");
        }
        SUBCASE("Cancel") {
            progress->cancelRequested = true;
            (void) tick_out(task, editor.context());
            REQUIRE(progress->phase == drop_phase::CANCELLED);
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "Pack"));
    }

    TEST_CASE("regression - Cancel and undo of a drop leave a .meta that was there without its file as it was") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        const testing::temp_directory outside("drop");
        (void) editor_test::write_tiny_png(outside.path() / "hero.png");
        (void) editor_test::write_tiny_png(outside.path() / "other.png");
        // hero.png imported, then deleted outside the editor: its .meta holds the uuid the scenes name.
        (void) editor_test::write_tiny_png(assets / "hero.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "hero.png"}}));
        const auto meta_text = [&] {
            std::ifstream stream(assets / "hero.png.meta", std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
        };
        const std::string meta = meta_text();
        REQUIRE_FALSE(meta.empty());
        const core::uuid id = record_of(editor, "assets://hero.png")->id;
        std::error_code removed = {};
        REQUIRE(std::filesystem::remove(assets / "hero.png", removed));
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        REQUIRE(record_of(editor, "assets://hero.png")->status == assets::asset_record_status::MISSING_SOURCE);

        const auto check_as_before = [&] {
            CHECK_FALSE(std::filesystem::exists(assets / "hero.png"));
            CHECK(meta_text() == meta);
            const std::optional<assets::asset_record> record = record_of(editor, "assets://hero.png");
            REQUIRE(record.has_value());
            CHECK(record->id == id);
            CHECK(record->status == assets::asset_record_status::MISSING_SOURCE);
        };
        const std::array<std::string, 2> paths = {
          dropped_path(outside.path() / "hero.png"),
          dropped_path(outside.path() / "other.png"),
        };
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        SUBCASE("Cancel") {
            drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
            REQUIRE_FALSE(task.tick(editor.context()));
            REQUIRE_FALSE(task.tick(editor.context()));
            REQUIRE(std::filesystem::is_regular_file(assets / "hero.png"));
            CHECK(record_of(editor, "assets://hero.png")->id == id);
            progress->cancelRequested = true;
            (void) tick_out(task, editor.context());
            REQUIRE(progress->phase == drop_phase::CANCELLED);
            check_as_before();
        }
        SUBCASE("undo, redo and undo again") {
            drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
            (void) tick_out(task, editor.context());
            REQUIRE(progress->phase == drop_phase::DONE);
            (void) editor.ok("history.undo");
            check_as_before();
            (void) editor.ok("history.redo");
            CHECK(std::filesystem::is_regular_file(assets / "hero.png"));
            CHECK(record_of(editor, "assets://hero.png")->id == id);
            CHECK(record_of(editor, "assets://hero.png")->status == assets::asset_record_status::OK);
            (void) editor.ok("history.undo");
            check_as_before();
        }
        SUBCASE("a typed import, and its undo") {
            (void) editor.ok("asset.import", core::json::object({{"source", std::string_view(paths.front())}}));
            CHECK(std::filesystem::is_regular_file(assets / "hero.png"));
            (void) editor.ok("history.undo");
            check_as_before();
        }
    }

    TEST_CASE("regression - a folder deleted outside the editor and dropped again takes its assets up, uuids kept") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        const std::filesystem::path pack = editor.project_directory() / "assets" / "Pack";
        core::manual_clock clock = {};
        const auto drop = [&] {
            auto progress = std::make_shared<drop_progress>();
            drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
            (void) tick_out(task, editor.context());
            REQUIRE(progress->phase == drop_phase::DONE);
            CHECK(progress->copied == 4);
        };
        drop();
        constexpr std::array<std::string_view, 3> IMPORTED = {
          "assets://Pack/art/a.png",
          "assets://Pack/art/b.png",
          "assets://Pack/model/tri.gltf",
        };
        std::vector<core::uuid> ids = {};
        for (const std::string_view path : IMPORTED) {
            ids.push_back(record_of(editor, path)->id);
        }
        // The model's own mesh keeps its uuid too: scenes name it.
        const auto sub_assets = [&] {
            std::vector<core::uuid> found = {};
            for (const assets::asset_record &record : editor.context().asset_database()->records()) {
                if (record.parentId == ids.back()) {
                    found.push_back(record.id);
                }
            }
            std::sort(found.begin(), found.end());
            return found;
        };
        const std::vector<core::uuid> subs = sub_assets();
        REQUIRE_FALSE(subs.empty());
        std::error_code removed = {};
        SUBCASE("the whole folder, its .meta files too") {
            REQUIRE(std::filesystem::remove_all(pack, removed) > 0);
        }
        SUBCASE("the files alone") {
            for (const std::string_view path : {"art/a.png", "art/b.png", "model/tri.gltf", "notes.txt"}) {
                REQUIRE(std::filesystem::remove(pack / path, removed));
            }
        }
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        for (const std::string_view path : IMPORTED) {
            REQUIRE(record_of(editor, path)->status == assets::asset_record_status::MISSING_SOURCE);
        }
        const testing::log_capture logs;
        drop();
        CHECK(logs.count(core::log_level::ERR) == 0);
        CHECK(logs.count(core::log_level::WARN) == 0);
        for (usize index = 0; index < IMPORTED.size(); ++index) {
            CAPTURE(IMPORTED[index]);
            const std::optional<assets::asset_record> record = record_of(editor, IMPORTED[index]);
            REQUIRE(record.has_value());
            CHECK(record->status == assets::asset_record_status::OK);
            CHECK(record->id == ids[index]);
        }
        CHECK(sub_assets() == subs);
        CHECK(record_of(editor, "assets://Pack/notes.txt")->status == assets::asset_record_status::NO_IMPORTER);
        CHECK(std::filesystem::is_regular_file(pack / "art" / "a.png.meta"));
        // And again by the next start's scan.
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        CHECK(record_of(editor, IMPORTED.front())->status == assets::asset_record_status::OK);
    }

    TEST_CASE("asset.import - a file that comes back damaged is refused, and its record waits for the file again") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "hero.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "hero.png"}}));
        const core::uuid id = record_of(editor, "assets://hero.png")->id;
        std::error_code removed = {};
        REQUIRE(std::filesystem::remove(assets / "hero.png", removed));
        REQUIRE(std::filesystem::remove(assets / "hero.png.meta", removed));
        CONJURE_REQUIRE_OK(editor.context().asset_database()->scan());
        REQUIRE(record_of(editor, "assets://hero.png")->status == assets::asset_record_status::MISSING_SOURCE);
        REQUIRE(outside.write_text("hero.png", "not a picture").has_value());
        editor.log().allow_errors();
        const std::string source = dropped_path(outside.path() / "hero.png");
        const protocol_response refused = editor.send(
          "asset.import",
          core::json::object({{"source", std::string_view(source)}})
        );
        CHECK_FALSE(refused.ok);
        CHECK_FALSE(std::filesystem::exists(assets / "hero.png"));
        CHECK_FALSE(std::filesystem::exists(assets / "hero.png.meta"));
        REQUIRE(record_of(editor, "assets://hero.png").has_value());
        CHECK(record_of(editor, "assets://hero.png")->id == id);
        CHECK(record_of(editor, "assets://hero.png")->status == assets::asset_record_status::MISSING_SOURCE);
    }

    TEST_CASE("history.undo - with a count, the message names what each step left") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        core::manual_clock clock = {};
        for (const std::string_view name : {"One", "Two"}) {
            (void) editor_test::write_tiny_png(outside.path() / name / "a.png");
            const std::array<std::string, 1> paths = {dropped_path(outside.path() / name)};
            auto progress = std::make_shared<drop_progress>();
            drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
            (void) tick_out(task, editor.context());
            std::ofstream(assets / name / "mine.txt", std::ios::binary) << "kept";
        }
        const testing::log_capture logs;
        const core::json::document undone = editor.ok("history.undo", core::json::object({{"count", 2}}));
        CHECK(undone.root()["applied"].as_u64() == 2);
        const std::string_view message = undone.root()["message"].as_string();
        CHECK(message.find("assets://One") != std::string_view::npos);
        CHECK(message.find("assets://Two") != std::string_view::npos);
        CHECK(logs.count(core::log_level::WARN) == 2);
    }

    TEST_CASE("regression - #379 extra drop undo and Cancel protect outside edits and moves") {
        for (const bool cancel : {false, true}) {
            for (const bool move : {false, true}) {
                CAPTURE(cancel);
                CAPTURE(move);
                editor_test::headless_editor editor = {};
                const testing::temp_directory outside("drop");
                auto &context = editor.context();
                auto &files = context.filesystem();
                auto &database = CONJURE_REQUIRE_NOT_NULL(context.asset_database());
                std::vector<std::string> paths = {};
                for (const auto *name : {"a.png", "b.png", "c.png"}) {
                    paths.push_back(dropped_path(editor_test::write_tiny_png(outside.path() / name)));
                }
                auto plan = plan_drop(context, paths, 100);
                REQUIRE(plan.files.size() == 3);
                const std::string first = plan.files[0].assetPath;
                const std::string second = plan.files[1].assetPath;
                const std::string last = plan.files[2].assetPath;
                const usize steps = context.undo().size();
                auto progress = std::make_shared<drop_progress>();
                core::manual_clock clock = {};
                drop_import_task task(progress, std::move(plan), 0.0, clock);
                // Start and copy two files. Leave one pending so Cancel rolls back the first two.
                for (usize tick = 0; tick < 3; ++tick) {
                    REQUIRE_FALSE(task.tick(context));
                }
                REQUIRE(progress->done == 2);
                if (!cancel) {
                    REQUIRE(task.tick(context));
                    REQUIRE(context.undo().size() == steps + 1);
                }
                const auto id = database.find_by_path(first);
                REQUIRE(id.has_value());
                const std::string kept = move ? "assets://moved.png" : first;
                if (move) {
                    CONJURE_REQUIRE_OK(files.rename(first, kept));
                    CONJURE_REQUIRE_OK(files.rename(first + ".meta", kept + ".meta"));
                    CONJURE_REQUIRE_OK(database.add_file(kept));
                } else {
                    CONJURE_REQUIRE_OK(files.write_text_file(kept, "outside"));
                }
                const auto original = files.read_file(kept);
                const auto meta = files.read_file(kept + ".meta");
                CONJURE_REQUIRE_OK(original);
                CONJURE_REQUIRE_OK(meta);
                const testing::log_capture logs = {};
                if (cancel) {
                    progress->cancelRequested = true;
                    (void) tick_out(task, context);
                    CHECK(progress->phase == drop_phase::CANCELLED);
                    CHECK(context.undo().size() == steps);
                } else {
                    (void) editor.ok("history.undo");
                }
                for (const auto &removed : {second, last}) {
                    CHECK_FALSE(files.exists(removed));
                    CHECK_FALSE(files.exists(removed + ".meta"));
                    CHECK_FALSE(database.find_by_path(removed).has_value());
                }
                const auto check = [&]() {
                    const auto content = files.read_file(kept);
                    const auto sidecar = files.read_file(kept + ".meta");
                    CONJURE_REQUIRE_OK(content);
                    CONJURE_REQUIRE_OK(sidecar);
                    CHECK(content.value() == original.value());
                    CHECK(sidecar.value() == meta.value());
                    CHECK(database.find_by_path(kept) == id);
                    if (move) {
                        CHECK_FALSE(files.exists(first));
                        CHECK_FALSE(files.exists(first + ".meta"));
                    }
                };
                check();
                CHECK(logs.contains(core::log_level::WARN, first));
                if (!cancel) {
                    (void) editor.ok("history.redo");
                    CHECK(files.exists(second));
                    CHECK(files.exists(last));
                    check();
                }
            }
        }
    }

    TEST_CASE("regression - #379 extra redo leaves an orphan sidecar edited since the drop was undone") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const auto hero = editor_test::write_tiny_png(outside.path() / "hero.png");
        auto &context = editor.context();
        auto &files = context.filesystem();
        constexpr std::string_view SOURCE = "assets://hero.png";
        constexpr std::string_view META = "assets://hero.png.meta";
        assets::asset_meta orphan = {};
        orphan.id = core::uuid::generate();
        orphan.importerId = "conjure.renderer.texture";
        orphan.settings.set("srgb", true);
        CONJURE_REQUIRE_OK(assets::write_asset_meta(files, META, orphan));
        const auto plan = plan_drop(context, std::array<std::string, 1>{dropped_path(hero)}, 100);
        REQUIRE(plan.single);
        import_single(context, plan.files.front());
        REQUIRE(record_of(editor, SOURCE).has_value());
        (void) editor.ok("history.undo");
        REQUIRE_FALSE(files.exists(SOURCE));
        REQUIRE_FALSE(record_of(editor, SOURCE).has_value());
        const auto restored = files.read_text_file(META);
        CONJURE_REQUIRE_OK(restored);
        CHECK(restored.value() == assets::serialize_asset_meta(orphan));

        orphan.settings.set("srgb", false);
        CONJURE_REQUIRE_OK(assets::write_asset_meta(files, META, orphan));
        const testing::log_capture logs = {};
        (void) editor.ok("history.redo");
        CHECK_FALSE(files.exists(SOURCE));
        CHECK_FALSE(record_of(editor, SOURCE).has_value());
        const auto after = files.read_text_file(META);
        CONJURE_REQUIRE_OK(after);
        CHECK(after.value() == assets::serialize_asset_meta(orphan));
        CHECK(logs.contains(core::log_level::WARN, SOURCE));
    }

    TEST_CASE("regression - an orphan .meta the database has no record of comes back byte for byte") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        const testing::temp_directory outside("drop");
        const std::filesystem::path hero = editor_test::write_tiny_png(outside.path() / "hero.png");
        // The .meta of another project's import, its image never committed.
        (void) editor_test::write_tiny_png(assets / "hero.png");
        (void) editor.ok("asset.import", core::json::object({{"source", "hero.png"}}));
        std::ifstream stream(assets / "hero.png.meta", std::ios::binary);
        const std::string meta((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
        stream.close();
        (void) editor.ok("asset.delete", core::json::object({{"asset", "hero.png"}}));
        std::ofstream(assets / "hero.png.meta", std::ios::binary) << meta;
        REQUIRE_FALSE(record_of(editor, "assets://hero.png").has_value());
        drop_plan plan = plan_drop(editor.context(), std::array<std::string, 1>{dropped_path(hero)}, 100);
        REQUIRE(plan.single);
        import_single(editor.context(), plan.files.front());
        REQUIRE(record_of(editor, "assets://hero.png").has_value());
        (void) editor.ok("history.undo");
        CHECK_FALSE(record_of(editor, "assets://hero.png").has_value());
        CHECK_FALSE(std::filesystem::exists(assets / "hero.png"));
        std::ifstream after(assets / "hero.png.meta", std::ios::binary);
        CHECK(std::string((std::istreambuf_iterator<char>(after)), std::istreambuf_iterator<char>()) == meta);
    }

    TEST_CASE("regression - loose files leave .meta files and hidden names behind, and one undo takes the drop back") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        (void) editor_test::write_tiny_png(outside.path() / "bark.png");
        REQUIRE(outside.write_text("tree.gltf", TRIANGLE_GLTF).has_value());
        constexpr std::string_view SIDECAR = R"({"uuid": "74fcd624-2d0f-5f74-99c9-c4b8a9ed367d"})";
        REQUIRE(outside.write_text("tree.gltf.meta", SIDECAR).has_value());
        REQUIRE(outside.write_text(".hidden", "x").has_value());
        REQUIRE(outside.write_text("Thumbs.db", "x").has_value());
        std::vector<std::string> paths = {};
        for (const std::string_view name : {"bark.png", "tree.gltf", "tree.gltf.meta", ".hidden", "Thumbs.db"}) {
            paths.push_back(dropped_path(outside.path() / name));
        }
        const usize records = editor.context().asset_database()->record_count();
        drop_plan plan = plan_drop(editor.context(), paths, 100);
        REQUIRE(plan.files.size() == 2);
        CHECK(plan.taken == 0);
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        drop_import_task task(progress, std::move(plan), 0.0, clock);
        (void) tick_out(task, editor.context());
        const std::filesystem::path assets = editor.project_directory() / "assets";
        CHECK(std::filesystem::is_regular_file(assets / "tree.gltf"));
        CHECK_FALSE(std::filesystem::exists(assets / "tree.gltf.meta.meta"));
        (void) editor.ok("history.undo");
        CHECK(editor.context().asset_database()->record_count() == records);
        CHECK_FALSE(std::filesystem::exists(assets / "bark.png"));
        CHECK_FALSE(std::filesystem::exists(assets / "tree.gltf"));
        CHECK_FALSE(std::filesystem::exists(assets / "tree.gltf.meta"));
    }

    TEST_CASE("regression - a name with '#' is left out of a drop and named, and asset.import writes nothing for it") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(outside.path() / "Pack" / "a#1.png");
        (void) editor_test::write_tiny_png(outside.path() / "Pack" / "b.png");
        (void) editor_test::write_tiny_png(outside.path() / "C# art" / "c.png");
        const std::array<std::string, 2> paths = {
          dropped_path(outside.path() / "Pack"),
          dropped_path(outside.path() / "C# art"),
        };
        const testing::log_capture logs;
        drop_plan plan = plan_drop(editor.context(), paths, 100);
        REQUIRE(plan.files.size() == 1);
        CHECK(plan.newFolders == std::vector<std::string>{"assets://Pack"});
        CHECK(plan.unnamable.size() == 2);
        CHECK(logs.contains(core::log_level::WARN, "Pack/a#1.png"));
        CHECK(logs.contains(core::log_level::WARN, "'C# art'"));
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        drop_import_task task(progress, std::move(plan), 0.0, clock);
        (void) tick_out(task, editor.context());
        CHECK(std::filesystem::is_regular_file(assets / "Pack" / "b.png"));
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(assets / "Pack"));
        CHECK_FALSE(std::filesystem::exists(assets / "C# art"));
        const std::string source = dropped_path(outside.path() / "Pack" / "a#1.png");
        CHECK(editor.fail("asset.import", core::json::object({{"source", std::string_view(source)}})) ==
              protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(std::filesystem::exists(assets / "a#1.png"));
    }

    TEST_CASE("regression - a large file dropped alone keeps the older undo steps and cannot be redone") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        REQUIRE(outside.write_text("tri.gltf", std::string(TRIANGLE_GLTF) + std::string(6000, ' ')).has_value());
        (void) editor.create_entity("Before");
        const usize steps = editor.context().undo().size();
        drop_plan plan = plan_drop(
          editor.context(),
          std::array<std::string, 1>{dropped_path(outside.path() / "tri.gltf")},
          100
        );
        REQUIRE(plan.single);
        import_single(editor.context(), plan.files.front());
        CHECK(std::filesystem::is_regular_file(assets / "tri.gltf"));
        REQUIRE(editor.context().undo().size() == steps + 1);
        CHECK(editor.context().undo().entries().back()->label == "Import 'assets://tri.gltf'");
        // What the history holds now fits; the file, which the undo adds, does not.
        editor.context().undo().set_size_limit(editor.context().undo().total_size());
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(assets / "tri.gltf"));
        CHECK(editor.context().undo().can_undo());
        CHECK_FALSE(editor.context().undo().can_redo());
    }

    TEST_CASE("regression - plan_drop leaves out a lone dropped file whose name is taken: no copy, space or hint") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::filesystem::path assets = editor.project_directory() / "assets";
        std::ofstream(assets / "large.bin", std::ios::binary) << "the project's own";
        REQUIRE(std::filesystem::is_regular_file(assets / "large.bin"));
        const std::filesystem::path large = outside.write_file("large.bin", "x");
        std::filesystem::resize_file(large, asset_browser_panel::IMPORT_QUESTION_BYTES + 1);
        const testing::log_capture logs;
        const std::array<std::string, 1> paths = {dropped_path(large)};
        const drop_plan plan = plan_drop(editor.context(), paths, 100);
        CHECK(plan.files.empty());
        CHECK(plan.taken == 1);
        CHECK(plan.copied == 0);
        CHECK(plan.copiedBytes == 0);
        CHECK(plan.bytes == 0);
        CHECK_FALSE(plan.single);
        CHECK(logs.contains(core::log_level::WARN, "'assets://large.bin' already exists"));
        const drop_question question = question_for(plan, 100);
        CHECK_FALSE(question.needed);
        CHECK(question.hint.empty());
        CHECK_FALSE(question.canImport);
        // A free name is still one file, copied, its size charged.
        const std::filesystem::path fresh = outside.write_file("fresh.bin", "1234");
        const std::array<std::string, 1> freshPaths = {dropped_path(fresh)};
        const drop_plan freshPlan = plan_drop(editor.context(), freshPaths, 100);
        REQUIRE(freshPlan.files.size() == 1);
        CHECK(freshPlan.single);
        CHECK(freshPlan.copied == 1);
        CHECK(freshPlan.copiedBytes == 4);
    }

    TEST_CASE("drop_import_task - a drop while playing ends in the file edits pushed at Stop") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory outside("drop");
        const std::array<std::string, 1> paths = {dropped_path(write_pack(outside))};
        (void) editor.ok("play.start");
        REQUIRE(editor.context().undo().frozen());
        auto progress = std::make_shared<drop_progress>();
        core::manual_clock clock = {};
        drop_import_task task(progress, plan_drop(editor.context(), paths, 100), 0.0, clock);
        (void) tick_out(task, editor.context());
        REQUIRE(progress->phase == drop_phase::DONE);
        CHECK(editor.context().play().kept_file_edits() == 7);
        const usize steps = editor.context().undo().size();
        (void) editor.ok("play.stop");
        REQUIRE(editor.context().undo().size() == steps + 1);
        CHECK(editor.context().undo().entries().back()->label == play_controller::FILE_EDITS_LABEL);
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "Pack" / "notes.txt"));
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "assets" / "Pack"));
    }
}
