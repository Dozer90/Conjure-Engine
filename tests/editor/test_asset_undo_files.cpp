#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/log_capture.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"
#include "editor/core/commands/command_support.h"
#include "editor/core/undo_payload_store.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// The asset commands with files too large for the undo history (docs/design/04_editor.md D3, F756): such a file is
// moved into the project's undo folder and back.

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr usize LARGE_BYTES = undo_payload_store::INLINE_LIMIT + 1;

    /// <summary>
    /// A material padded with spaces to 'size' bytes.
    /// </summary>
    std::string padded_material(f32 metallic, usize size = LARGE_BYTES) {
        std::string text = std::format(R"({{"name": "padded", "metallicFactor": {}}})", metallic);
        text.resize(size, ' ');
        return text;
    }

    void write_file(const std::filesystem::path &path, std::string_view text) {
        std::error_code ignored = {};
        std::filesystem::create_directories(path.parent_path(), ignored);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        REQUIRE(output.is_open());
        output << text;
    }

    std::filesystem::path asset_file(const editor_test::headless_editor &editor, std::string_view name) {
        return editor.project_directory() / "assets" / std::filesystem::path(std::string(name));
    }

    /// <summary>
    /// The files undo keeps for the project, in the order of their names.
    /// </summary>
    std::vector<std::filesystem::path> undo_files(const editor_test::headless_editor &editor) {
        std::vector<std::filesystem::path> files = {};
        std::error_code ignored = {};
        const std::filesystem::path root = editor.project_directory() / ".conjure" / "undo";
        for (const auto &entry : std::filesystem::recursive_directory_iterator(root, ignored)) {
            if (entry.path().extension() == ".tmp") {
                files.push_back(entry.path());
            }
        }
        std::sort(files.begin(), files.end());
        return files;
    }

    std::filesystem::path recovered_folder(const editor_test::headless_editor &editor) {
        return editor.project_directory() / ".conjure" / "recovered";
    }

    /// <summary>
    /// A request that fails before it changes anything, as a member of an undo or redo step.
    /// </summary>
    template<typename Request>
    Request failing_request() {
        Request request = {};
        request.name = "entity.rename";
        request.args = core::json::object({{"entity", core::uuid::generate().to_string()}, {"name", "x"}});
        return request;
    }

    /// <summary>
    /// Imports 'text' from outside the project's assets to 'name', over a file that is there.
    /// </summary>
    void import_text(editor_test::headless_editor &editor, std::string_view name, std::string_view text) {
        const std::filesystem::path source = editor.project_directory() / "incoming" / "source.cmat";
        write_file(source, text);
        (void) editor.ok("asset.import", core::json::object({
          {"source", source.generic_string()}, {"destination", name}, {"overwrite", true},
        }));
    }

    void delete_asset(editor_test::headless_editor &editor, std::string_view name) {
        (void) editor.ok("asset.delete", core::json::object({{"asset", name}}));
    }

    /// <summary>
    /// Sends the request with allowUnrecorded.
    /// </summary>
    protocol_response send_allowed(
      editor_test::headless_editor &editor,
      std::string_view command,
      core::json::document args
    ) {
        protocol_request request = {};
        request.id = make_id(1);
        request.command = std::string(command);
        request.args = std::move(args);
        request.clientId = editor.client_id();
        request.allowUnrecorded = true;
        std::optional<protocol_response> response = editor.context().dispatcher().dispatch(request);
        REQUIRE(response.has_value());
        return std::move(*response);
    }

    /// <summary>
    /// Whether a request of the latest undo step carries file contents in its arguments.
    /// </summary>
    bool latest_step_has_contents(editor_test::headless_editor &editor) {
        const undo_entry &entry = *editor.context().undo().entries().back();
        const auto holds = [](const auto &request) {
            return request.args.to_string().find("contentBase64") != std::string::npos;
        };
        return std::ranges::any_of(entry.undo, holds) || std::ranges::any_of(entry.redo, holds);
    }

    /// <summary>
    /// Makes the undo folder one that cannot be made: a file has its name.
    /// </summary>
    void block_undo_folder(const editor_test::headless_editor &editor) {
        write_file(editor.project_directory() / ".conjure" / "undo", "in the way");
    }
}

TEST_SUITE("editor/asset_undo_files") {
    TEST_CASE("asset.delete_folder - an unavailable slot or a size limit requires explicit permanent consent") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "assets/box/item";
        write_file(file, "keep until confirmed");
        SUBCASE("no undo folder") {
            block_undo_folder(editor);
        }
        SUBCASE("size limit") {
            editor.context().undo().set_size_limit(8);
        }
        auto args = core::json::object({{"path", "box"}, {"dryRun", true}});
        const auto preview = editor.ok("asset.delete_folder", args);
        REQUIRE(preview.root()["permanent"].as_bool());
        CHECK_FALSE(preview.root()["reason"].as_string().empty());
        args.set("dryRun", false);
        args.set("force", true);
        args.set("expected", preview.root()["expected"]);
        CHECK(editor.fail("asset.delete_folder", args) == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(editor_test::read_text_file(file) == "keep until confirmed");
        const auto deleted = send_allowed(editor, "asset.delete_folder", args);
        REQUIRE(deleted.ok);
        CHECK(deleted.result.root()["unrecorded"].as_bool());
        CHECK_FALSE(std::filesystem::exists(file.parent_path()));
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("asset.delete_folder - a folder deleted in Play can be restored after Stop") {
        editor_test::headless_editor editor = {};
        const auto file = editor.project_directory() / "assets/box/loose";
        write_file(file, "held");
        (void) editor.ok("play.start");
        (void) editor.ok("asset.delete_folder", core::json::object({{"path", "box"}}));
        CHECK_FALSE(std::filesystem::exists(file));
        (void) editor.ok("play.stop");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == "held");
    }

    TEST_CASE("regression - F756 a large import keeps the earlier undo steps") {
        editor_test::headless_editor editor = {};
        editor.context().undo().set_byte_budget(64 * KIB);
        for (const std::string_view folder : {"one", "two", "three"}) {
            (void) editor.ok("asset.create_folder", core::json::object({{"path", folder}}));
        }
        import_text(editor, "large.cmat", padded_material(0.5f));
        CHECK(editor.context().undo().size() == 4);
        for (usize step = 0; step < 4; ++step) {
            (void) editor.ok("history.undo");
        }
        CHECK_FALSE(std::filesystem::exists(asset_file(editor, "one")));
        CHECK_FALSE(std::filesystem::exists(asset_file(editor, "large.cmat")));
    }

    TEST_CASE("regression - F756 a large import has no contents in its undo step, and undo and redo move the file") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.5f);
        import_text(editor, "large.cmat", text);
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        const std::string meta = editor_test::read_text_file(asset_file(editor, "large.cmat.meta"));
        CHECK_FALSE(latest_step_has_contents(editor));
        CHECK(undo_files(editor).empty());

        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(file));
        REQUIRE(undo_files(editor).size() == 1);
        CHECK(std::filesystem::file_size(undo_files(editor).front()) == LARGE_BYTES);
        CHECK(editor.context().undo().can_redo());

        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == text);
        CHECK(editor_test::read_text_file(asset_file(editor, "large.cmat.meta")) == meta);
        CHECK(undo_files(editor).empty());

        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK(undo_files(editor).size() == 1);
    }

    TEST_CASE("regression - F756 an import of any size has no contents in its undo step, and redo keeps its uuid") {
        editor_test::headless_editor editor = {};
        usize size = 0;
        SUBCASE("small") {
            size = 64;
        }
        SUBCASE("above what is remembered") {
            size = undo_payload_store::REMEMBERED_FILE_LIMIT + 1;
        }
        const std::string text = padded_material(0.5f, size);
        import_text(editor, "stone.cmat", text);
        const std::filesystem::path file = asset_file(editor, "stone.cmat");
        const std::string uuid(editor.ok(
          "asset.info", core::json::object({{"asset", "stone.cmat"}})
        ).root()["uuid"].as_string());
        CHECK_FALSE(latest_step_has_contents(editor));
        CHECK(undo_files(editor).empty());
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK(undo_files(editor).size() == 1);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == text);
        CHECK(editor.ok(
          "asset.info", core::json::object({{"asset", "stone.cmat"}})
        ).root()["uuid"].as_string() == uuid);
        CHECK(undo_files(editor).empty());
    }

    TEST_CASE("history.undo - an import whose file was deleted outside the editor can be redone when it was small") {
        editor_test::headless_editor editor = {};
        usize size = 0;
        bool redoable = false;
        SUBCASE("small: undo remembers its contents") {
            size = undo_payload_store::REMEMBERED_FILE_LIMIT;
            redoable = true;
        }
        SUBCASE("larger: redo ends there, and the answer says so") {
            size = undo_payload_store::REMEMBERED_FILE_LIMIT + 1;
        }
        const std::string text = padded_material(0.5f, size);
        import_text(editor, "stone.cmat", text);
        const std::filesystem::path file = asset_file(editor, "stone.cmat");
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        const core::json::document undone = editor.ok("history.undo");
        CHECK(undone.root()["canRedo"].as_bool(!redoable) == redoable);
        CHECK(undone.root().contains("message") == !redoable);
        if (redoable) {
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == text);
        }
    }

    TEST_CASE("regression - F756 asset.delete moves a large file to the undo folder, and undo moves it back") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.5f);
        import_text(editor, "large.cmat", text);
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        const std::string meta = editor_test::read_text_file(asset_file(editor, "large.cmat.meta"));
        // A second name of the same file shows whether it was moved or copied.
        const std::filesystem::path twin = editor.project_directory() / "twin.bin";
        std::error_code error = {};
        std::filesystem::create_hard_link(file, twin, error);
        REQUIRE_FALSE(error);

        delete_asset(editor, "large.cmat");
        CHECK_FALSE(latest_step_has_contents(editor));
        CHECK_FALSE(std::filesystem::exists(file));
        std::vector<std::filesystem::path> kept = undo_files(editor);
        REQUIRE(kept.size() == 1);
        CHECK(std::filesystem::equivalent(kept.front(), twin));

        (void) editor.ok("history.undo");
        REQUIRE(std::filesystem::exists(file));
        CHECK(std::filesystem::equivalent(file, twin));
        CHECK(editor_test::read_text_file(file) == text);
        CHECK(editor_test::read_text_file(asset_file(editor, "large.cmat.meta")) == meta);
        CHECK(undo_files(editor).empty());

        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(file));
        kept = undo_files(editor);
        REQUIRE(kept.size() == 1);
        CHECK(std::filesystem::equivalent(kept.front(), twin));

        (void) editor.ok("history.clear");
        CHECK(undo_files(editor).empty());
    }

    TEST_CASE("asset.delete - a selection keeps the files past the inline limit on disk, and undo restores them all") {
        editor_test::headless_editor editor = {};
        const std::vector<std::string> names = {"first.cmat", "second.cmat", "third.cmat"};
        const std::string text = padded_material(0.5f, 500 * KIB);
        core::json::document list = core::json::document::array();
        for (const std::string &name : names) {
            import_text(editor, name, text);
            list.push_back(name);
        }
        (void) editor.ok("asset.delete", core::json::object({{"assets", list}}));
        CHECK(undo_files(editor).size() == 1);      // two fit into the request together
        (void) editor.ok("history.undo");
        for (const std::string &name : names) {
            CAPTURE(name);
            REQUIRE(std::filesystem::exists(asset_file(editor, name)));
            CHECK(editor_test::read_text_file(asset_file(editor, name)) == text);
        }
        CHECK(undo_files(editor).empty());
        (void) editor.ok("history.redo");
        CHECK(undo_files(editor).size() == 1);
        for (const std::string &name : names) {
            CHECK_FALSE(std::filesystem::exists(asset_file(editor, name)));
        }
    }

    TEST_CASE("regression - F756 an import over another file goes back and forth between the two") {
        editor_test::headless_editor editor = {};
        std::string before = "";
        std::string after = "";
        usize keptNow = 0;
        usize keptUndone = 0;
        SUBCASE("large over large") {
            before = padded_material(0.25f);
            after = padded_material(0.75f);
            keptNow = 1;
            keptUndone = 1;
        }
        SUBCASE("large over small") {
            before = padded_material(0.25f, 64);
            after = padded_material(0.75f);
            keptUndone = 1;
        }
        SUBCASE("small over large") {
            before = padded_material(0.25f);
            after = padded_material(0.75f, 64);
            keptNow = 1;
            keptUndone = 1;
        }
        import_text(editor, "stone.cmat", before);
        import_text(editor, "stone.cmat", after);
        const std::filesystem::path file = asset_file(editor, "stone.cmat");
        CHECK(editor_test::read_text_file(file) == after);
        CHECK(undo_files(editor).size() == keptNow);
        for (usize round = 0; round < 2; ++round) {
            CAPTURE(round);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == before);
            CHECK(undo_files(editor).size() == keptUndone);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == after);
            CHECK(undo_files(editor).size() == keptNow);
        }
        // Nothing that was set aside for a moment stays beside the asset.
        const std::filesystem::path folder = editor.project_directory() / "assets";
        for (const auto &entry : std::filesystem::directory_iterator(folder)) {
            CHECK(entry.path().filename().string().find(".tmp") == std::string::npos);
        }
    }

    TEST_CASE("asset.set - a large file is put back byte for byte") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.25f);
        import_text(editor, "large.cmat", text);
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        (void) editor.ok("asset.set", core::json::object({
          {"asset", "large.cmat"}, {"path", "metallicFactor"}, {"value", 0.75},
        }));
        CHECK_FALSE(latest_step_has_contents(editor));
        const std::string edited = editor_test::read_text_file(file);
        REQUIRE(edited != text);
        for (usize round = 0; round < 2; ++round) {
            CAPTURE(round);
            CHECK(undo_files(editor).size() == 1);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == text);
            CHECK(undo_files(editor).size() == 1);      // the file changes in place, so undo keeps a copy
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == edited);
        }
    }

    TEST_CASE("asset.delete - a large file the undo folder cannot take is deleted, and undo restores it from memory") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.5f);
        import_text(editor, "large.cmat", text);
        block_undo_folder(editor);
        const testing::log_capture logs = {};
        delete_asset(editor, "large.cmat");
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "large.cmat"));
        CHECK(latest_step_has_contents(editor));
        CHECK_FALSE(std::filesystem::exists(asset_file(editor, "large.cmat")));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(asset_file(editor, "large.cmat")) == text);
    }

    TEST_CASE("history.undo - a large import whose file cannot be kept is undone and cannot be redone") {
        editor_test::headless_editor editor = {};
        import_text(editor, "large.cmat", padded_material(0.5f));
        block_undo_folder(editor);
        const core::json::document undone = editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(asset_file(editor, "large.cmat")));
        CHECK_FALSE(undone.root()["canRedo"].as_bool(true));
        CHECK(undone.root()["redoDropped"].as_u64() == 1);
        CHECK(undone.root()["message"].as_string().find("cannot be redone") != std::string_view::npos);
    }

    TEST_CASE("regression - F756 asset.delete of a file too large to undo is refused before anything is removed") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.5f, 100 * KIB);
        import_text(editor, "stone.cmat", text);
        import_text(editor, "large.cmat", padded_material(0.5f));
        editor.context().undo().set_size_limit(64 * KIB);
        const usize steps = editor.context().undo().size();
        CHECK(steps == 2);
        core::json::document args = {};
        bool stoneStays = false;
        SUBCASE("held in memory") {
            args = core::json::object({{"asset", "stone.cmat"}});
        }
        SUBCASE("held on disk") {
            args = core::json::object({{"asset", "large.cmat"}});
            stoneStays = true;
        }
        SUBCASE("a selection") {
            args = core::json::object({{"assets", core::json::array({"stone.cmat", "large.cmat"})}});
        }
        const protocol_response refused = editor.send("asset.delete", args);
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(refused.errorDetails.root()["limit"].as_string() == "size");
        CHECK(refused.errorDetails.root()["allowable"].as_bool());
        CHECK(editor_test::read_text_file(asset_file(editor, "stone.cmat")) == text);
        CHECK(std::filesystem::exists(asset_file(editor, "large.cmat")));
        CHECK(undo_files(editor).empty());
        CHECK(editor.context().undo().size() == steps);

        // Allowed, it goes for good: no copy is kept and the history starts new.
        editor.clear_events();
        const protocol_response deleted = send_allowed(editor, "asset.delete", args);
        REQUIRE(deleted.ok);
        CHECK(deleted.result.root()["unrecorded"].as_bool());
        CHECK(undo_files(editor).empty());
        CHECK(editor.context().undo().size() == 0);
        CHECK(editor.warnings("UNDO_HISTORY_RESET").size() == 1);
        CHECK(std::filesystem::exists(asset_file(editor, "stone.cmat")) == stoneStays);
    }

    TEST_CASE("asset.delete - an open scene too large to undo is deleted and closed when allowed") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string scene = std::string(editor.context().scene_path());
        editor.context().undo().set_size_limit(64);
        const core::json::document args = core::json::object({
          {"asset", std::string_view(scene)}, {"closeOpenScene", true},
        });
        CHECK(editor.fail("asset.delete", args) == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(editor.context().has_scene());
        CHECK(editor.context().filesystem().exists(scene));
        const protocol_response deleted = send_allowed(editor, "asset.delete", args);
        REQUIRE(deleted.ok);
        CHECK(deleted.result.root()["unrecorded"].as_bool());
        CHECK(deleted.result.root()["closedScene"].as_bool());
        CHECK_FALSE(editor.context().has_scene());
        CHECK_FALSE(editor.context().filesystem().exists(scene));
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("asset.delete - Continue without undo does not drop what the open scene got while the question was up") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string scene = std::string(editor.context().scene_path());
        editor.context().undo().set_size_limit(64);
        editor.context().set_unrecorded_prompt_enabled(true);
        protocol_request request = {};
        request.command = "asset.delete";
        request.args = core::json::object({{"asset", std::string_view(scene)}, {"closeOpenScene", true}});
        std::optional<protocol_response> answer = editor.context().dispatcher().dispatch(request);
        REQUIRE(answer.has_value());
        REQUIRE(answer->asked);
        bool goes = false;
        SUBCASE("nothing came") {
            goes = true;
        }
        SUBCASE("a client changed the scene") {
            editor.context().undo().set_size_limit(4 * u64{MIB});
            (void) editor.create_entity("Meanwhile");
            editor.context().undo().set_size_limit(64);
            REQUIRE(editor.context().scene_dirty());
        }
        const std::optional<protocol_request> allowed = editor.context().take_unrecorded_prompt();
        REQUIRE(allowed.has_value());
        answer = editor.context().dispatcher().dispatch(*allowed);
        REQUIRE(answer.has_value());
        CHECK(answer->ok == goes);
        CHECK(editor.context().has_scene() == !goes);
        CHECK(editor.context().filesystem().exists(scene) == !goes);
    }

    TEST_CASE("regression - F756 a file too large to keep is replaced or changed only when that is allowed") {
        editor_test::headless_editor editor = {};
        const std::string before = padded_material(0.25f, 100 * KIB);
        const std::string after = padded_material(0.75f, 64);
        import_text(editor, "stone.cmat", before);
        const std::filesystem::path source = editor.project_directory() / "incoming" / "after.cmat";
        write_file(source, after);
        editor.context().undo().set_size_limit(64 * KIB);
        std::string_view command = "";
        core::json::document args = {};
        SUBCASE("asset.import") {
            command = "asset.import";
            args = core::json::object({
              {"source", source.generic_string()}, {"destination", "stone.cmat"}, {"overwrite", true},
            });
        }
        SUBCASE("asset.restore") {
            command = "asset.restore";
            args = core::json::object({
              {"path", "assets://stone.cmat"},
              {"contentBase64", support::base64_encode(std::as_bytes(std::span(after)))},
            });
        }
        SUBCASE("asset.set") {
            command = "asset.set";
            args = core::json::object({{"asset", "stone.cmat"}, {"path", "metallicFactor"}, {"value", 0.75}});
        }
        CAPTURE(command);
        const std::filesystem::path file = asset_file(editor, "stone.cmat");
        const usize steps = editor.context().undo().size();
        CHECK(editor.fail(command, args) == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(editor.context().undo().size() == steps);

        const protocol_response allowed = send_allowed(editor, command, args);
        REQUIRE(allowed.ok);
        CHECK(allowed.result.root()["unrecorded"].as_bool());
        const std::string now = editor_test::read_text_file(file);
        CHECK(now != before);
        if (command != "asset.set") {
            CHECK(now == after);
        }
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("asset.import - a new file never asks, however small the undo limit is") {
        editor_test::headless_editor editor = {};
        editor.context().undo().set_size_limit(64 * KIB);
        import_text(editor, "large.cmat", padded_material(0.5f));
        CHECK(editor.context().undo().size() == 1);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(asset_file(editor, "large.cmat")));
    }

    TEST_CASE("asset commands - a file whose undo copy can be kept nowhere needs the permission") {
        editor_test::headless_editor editor = {};
        const std::string before = padded_material(0.25f);
        import_text(editor, "large.cmat", before);
        const std::filesystem::path source = editor.project_directory() / "incoming" / "after.cmat";
        write_file(source, padded_material(0.75f, 64));
        block_undo_folder(editor);
        editor.context().undo().set_byte_budget(64 * KIB);
        std::string_view command = "";
        core::json::document args = {};
        SUBCASE("asset.delete") {
            command = "asset.delete";
            args = core::json::object({{"asset", "large.cmat"}});
        }
        SUBCASE("asset.import") {
            command = "asset.import";
            args = core::json::object({
              {"source", source.generic_string()}, {"destination", "large.cmat"}, {"overwrite", true},
            });
        }
        SUBCASE("asset.set") {
            command = "asset.set";
            args = core::json::object({{"asset", "large.cmat"}, {"path", "metallicFactor"}, {"value", 0.75}});
        }
        CAPTURE(command);
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        const usize steps = editor.context().undo().size();
        const protocol_response refused = editor.send(command, args);
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(refused.errorDetails.root()["limit"].as_string() == "copy");
        // The system's own message may end in a full stop (F756).
        CHECK_MESSAGE(refused.errorMessage.find("..") == std::string::npos, refused.errorMessage);
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(editor.context().undo().size() == steps);

        const protocol_response allowed = send_allowed(editor, command, args);
        REQUIRE(allowed.ok);
        CHECK(allowed.result.root()["unrecorded"].as_bool());
        CHECK(editor.context().undo().size() == 0);
        if (command == "asset.delete") {
            CHECK_FALSE(std::filesystem::exists(file));
        } else {
            CHECK(editor_test::read_text_file(file) != before);
        }
        // Nothing that was set aside for a moment stays beside the asset.
        for (const auto &entry : std::filesystem::directory_iterator(file.parent_path())) {
            CHECK(entry.path().filename().string().find(".tmp") == std::string::npos);
        }
    }

    TEST_CASE("regression - F756 a large file deleted for good together with the open scene is not kept") {
        editor_test::headless_editor editor = {};
        import_text(editor, "large.cmat", padded_material(0.5f));
        (void) editor.create_entity("Kept");
        (void) editor.ok("scene.save");
        const std::string scene = std::string(editor.context().scene_path());
        editor.context().undo().set_size_limit(64 * KIB);
        const core::json::document args = core::json::object({
          {"assets", core::json::array({std::string_view(scene), "large.cmat"})}, {"closeOpenScene", true},
        });
        const testing::log_capture logs = {};
        const protocol_response deleted = send_allowed(editor, "asset.delete", args);
        REQUIRE_MESSAGE(deleted.ok, deleted.errorMessage);
        CHECK(deleted.result.root()["unrecorded"].as_bool());
        CHECK_FALSE(editor.context().has_scene());
        CHECK_FALSE(std::filesystem::exists(asset_file(editor, "large.cmat")));
        CHECK(undo_files(editor).empty());
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "Kept for you"));
    }

    TEST_CASE("asset.delete - too large while playing is refused, and allowed takes the session's file edits along") {
        editor_test::headless_editor editor = {};
        import_text(editor, "stone.cmat", padded_material(0.5f, 100 * KIB));
        editor.context().undo().set_size_limit(64 * KIB);
        (void) editor.ok("play.start");
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "folder"}}));
        CHECK(editor.context().play().kept_file_edits() == 1);
        const core::json::document args = core::json::object({{"asset", "stone.cmat"}});
        CHECK(editor.fail("asset.delete", args) == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(editor.context().play().kept_file_edits() == 1);
        REQUIRE(send_allowed(editor, "asset.delete", args).ok);
        CHECK(editor.context().play().kept_file_edits() == 0);
        (void) editor.ok("play.stop");
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("play.stop - file edits too large for one step become one step each") {
        editor_test::headless_editor editor = {};
        import_text(editor, "first.cmat", padded_material(0.5f, 36 * KIB));
        import_text(editor, "second.cmat", padded_material(0.5f, 36 * KIB));
        editor.context().undo().set_size_limit(64 * KIB);
        (void) editor.ok("play.start");
        delete_asset(editor, "first.cmat");
        delete_asset(editor, "second.cmat");
        editor.clear_events();
        (void) editor.ok("play.stop");
        CHECK(editor.warnings("UNDO_STEP_SPLIT").size() == 1);
        // As base64 each takes 48 KiB, so there is room for one.
        REQUIRE(editor.context().undo().size() == 1);
        CHECK(editor.context().undo().entries().front()->label == "File changes during play (2 of 2)");
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(asset_file(editor, "second.cmat")));
        CHECK_FALSE(std::filesystem::exists(asset_file(editor, "first.cmat")));
    }

    TEST_CASE("asset commands - only history may name undo files") {
        editor_test::headless_editor editor = {};
        import_text(editor, "large.cmat", padded_material(0.5f));
        delete_asset(editor, "large.cmat");
        const std::string name = undo_files(editor).front().filename().string();
        CHECK(editor.fail("asset.restore", core::json::object({
          {"path", "assets://large.cmat"}, {"contentFile", name},
        })) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("asset.restore", core::json::object({
          {"path", "assets://large.cmat"}, {"contentFile", name}, {"contentBase64", ""},
        })) == protocol_error_code::INVALID_ARGS);
        import_text(editor, "other.cmat", padded_material(0.5f, 64));
        CHECK(editor.fail("asset.delete", core::json::object({
          {"asset", "other.cmat"}, {"keepFiles", core::json::document::object()},
        })) == protocol_error_code::INVALID_ARGS);
        CHECK(undo_files(editor).size() == 1);
        CHECK_FALSE(std::filesystem::exists(asset_file(editor, "large.cmat")));
    }

    TEST_CASE("history.undo - a step whose undo file is gone is discarded, not kept for a retry") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        import_text(editor, "large.cmat", padded_material(0.5f));
        delete_asset(editor, "large.cmat");
        const usize steps = editor.context().undo().size();
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(undo_files(editor).front(), error));
        CHECK(editor.fail("history.undo") == protocol_error_code::INTERNAL);
        CHECK(editor.context().undo().size() == steps - 1);
        CHECK_FALSE(std::filesystem::exists(asset_file(editor, "large.cmat")));
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));
    }

    TEST_CASE("history.undo - an undo file of another size is not written back, and it is rescued") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        import_text(editor, "large.cmat", padded_material(0.5f));
        delete_asset(editor, "large.cmat");
        const std::string changed = padded_material(0.5f, LARGE_BYTES + 100);
        write_file(undo_files(editor).front(), changed);
        CHECK(editor.fail("history.undo") == protocol_error_code::INTERNAL);
        CHECK_FALSE(std::filesystem::exists(asset_file(editor, "large.cmat")));
        CHECK(undo_files(editor).empty());
        CHECK(editor_test::read_text_file(recovered_folder(editor) / "large.cmat") == changed);
    }

    TEST_CASE("history.undo - a step that fails halfway is taken back, and skipping it rescues its file") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.5f);
        import_text(editor, "large.cmat", text);
        command_request deletion = {};
        deletion.name = "asset.delete";
        deletion.args = core::json::object({{"asset", "large.cmat"}});
        undo_entry step = {};
        step.label = "Two changes";
        // Undone last, so the file is back when it fails.
        step.undo.push_back(failing_request<command_inverse>());
        step.redo.push_back(failing_request<command_request>());
        CONJURE_REQUIRE_OK(editor.context().dispatcher().run_step(deletion, step));
        REQUIRE(step.undo.size() == 2);
        editor.context().undo().push(std::move(step));
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        const usize steps = editor.context().undo().size();
        const testing::log_capture logs = {};

        const protocol_response refused = editor.send("history.undo");
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorDetails.root()["willSkip"].as_bool());
        CHECK(editor.context().undo().size() == steps);
        CHECK(editor.context().undo().cursor() == steps);
        CHECK_FALSE(std::filesystem::exists(file));
        REQUIRE(undo_files(editor).size() == 1);
        CHECK(editor_test::read_text_file(undo_files(editor).front()) == text);
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));

        // Asked again, history skips the step. Nobody deleted the file, so it is kept.
        const core::json::document undone = editor.ok("history.undo");
        CHECK(undone.root()["skipped"].size() == 1);
        CHECK(undo_files(editor).empty());
        CHECK(editor_test::read_text_file(recovered_folder(editor) / "large.cmat") == text);
        CHECK(logs.contains(core::log_level::WARN, "'.conjure/recovered/large.cmat'"));
    }

    TEST_CASE("history.redo - a step that fails halfway is taken back and stays") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.5f);
        import_text(editor, "first.cmat", text);
        import_text(editor, "second.cmat", text);
        undo_entry step = {};
        step.label = "Three changes";
        for (const std::string_view name : {"first.cmat", "second.cmat"}) {
            command_request deletion = {};
            deletion.name = "asset.delete";
            deletion.args = core::json::object({{"asset", name}});
            CONJURE_REQUIRE_OK(editor.context().dispatcher().run_step(deletion, step));
        }
        // Undo has nothing to do for the third, and its redo cannot work.
        step.undo.push_back({"editor.state", core::json::document::object()});
        step.redo.push_back(failing_request<command_request>());
        editor.context().undo().push(std::move(step));
        (void) editor.ok("history.undo");
        REQUIRE(undo_files(editor).empty());
        const usize cursor = editor.context().undo().cursor();

        const protocol_response refused = editor.send("history.redo");
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorDetails.root()["willSkip"].as_bool());
        CHECK(editor.context().undo().cursor() == cursor);
        CHECK(editor.context().undo().can_redo());
        CHECK(editor_test::read_text_file(asset_file(editor, "first.cmat")) == text);
        CHECK(editor_test::read_text_file(asset_file(editor, "second.cmat")) == text);
        CHECK(undo_files(editor).empty());
    }

    TEST_CASE("history - a step that fails halfway and cannot be taken back is dropped, and what ran of it stays") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::string entity = editor.create_entity("Before");
        const core::json::document rename = core::json::object({{"entity", entity}, {"name", "Changed"}});
        bool undo = true;
        SUBCASE("undo") {
        }
        SUBCASE("redo") {
            undo = false;
        }
        undo_entry step = {};
        step.label = "Two changes";
        if (undo) {
            // The rename is undone first, then the other one fails, and so does the way back.
            step.undo.push_back(failing_request<command_inverse>());
            step.undo.push_back({"entity.rename", rename});
            step.redo.push_back(failing_request<command_request>());
            step.redo.push_back(failing_request<command_request>());
        } else {
            step.redo.push_back({"entity.rename", rename});
            step.redo.push_back(failing_request<command_request>());
            step.undo.push_back(failing_request<command_inverse>());
            step.undo.push_back({"editor.state", core::json::document::object()});
        }
        undo_stack &stack = editor.context().undo();
        const usize steps = stack.size();
        stack.push(std::move(step));
        if (!undo) {
            REQUIRE(stack.pop_for_undo().has_value());
        }
        editor.context().set_scene_dirty(false);
        testing::log_capture logs = {};
        logs.allow_errors();

        const protocol_response failed = editor.send(undo ? "history.undo" : "history.redo");
        REQUIRE_FALSE(failed.ok);
        CHECK(failed.errorCode == protocol_error_code::INTERNAL);
        CHECK_FALSE(failed.errorDetails.root().contains("willSkip"));
        const core::json::document renamed = editor.ok("entity.get", core::json::object({{"entity", entity}}));
        CHECK(renamed.root()["name"].as_string() == "Changed");
        CHECK(stack.size() == steps);
        CHECK(stack.cursor() == steps);
        CHECK(editor.context().scene_dirty());
        CHECK(logs.contains(core::log_level::ERR, "Taking back a part of the step"));
    }

    TEST_CASE("history.redo - a deletion of a large file that is held stays a step and works once it is free") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.5f);
        import_text(editor, "large.cmat", text);
        delete_asset(editor, "large.cmat");
        (void) editor.ok("history.undo");
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        const usize cursor = editor.context().undo().cursor();
        {
            const editor_test::replace_blocker blocker(file);
            if (!blocker.active()) {
                return;
            }
            CHECK(editor.fail("history.redo") == protocol_error_code::IO_ERROR);
        }
        CHECK(editor.context().undo().cursor() == cursor);
        CHECK(editor.context().undo().can_redo());
        CHECK(editor_test::read_text_file(file) == text);
        CHECK(undo_files(editor).empty());
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK(undo_files(editor).size() == 1);
    }

    TEST_CASE("history.redo - a large file that changed after its undo is left alone") {
        editor_test::headless_editor editor = {};
        import_text(editor, "large.cmat", padded_material(0.5f));
        delete_asset(editor, "large.cmat");
        (void) editor.ok("history.undo");
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        const std::string edited = padded_material(0.75f);
        const std::filesystem::file_time_type written = std::filesystem::last_write_time(file);
        write_file(file, edited);
        std::filesystem::last_write_time(file, written + std::chrono::seconds(2));
        const testing::log_capture logs = {};
        (void) editor.ok("history.redo");
        REQUIRE(std::filesystem::exists(file));
        CHECK(editor_test::read_text_file(file) == edited);
        CHECK(logs.contains(core::log_level::WARN, "large.cmat"));
    }

    TEST_CASE("history.undo - a deletion something else blocks stays a step, whatever happens to the redo steps") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.5f);
        import_text(editor, "large.cmat", text);
        delete_asset(editor, "large.cmat");
        (void) editor.ok("asset.create_folder", core::json::object({{"path", "later"}}));
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        write_file(file, "somebody else's");
        (void) editor.ok("history.undo");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == "somebody else's");
        CHECK(editor.context().undo().cursor() == 1);
        REQUIRE(undo_files(editor).size() == 1);
        usize later = 0;        // steps after the deletion
        SUBCASE("a new edit") {
            (void) editor.ok("asset.create_folder", core::json::object({{"path", "new"}}));
            later = 1;
        }
        SUBCASE("a redo tail that goes") {
            CHECK(editor.context().undo().drop_redo_tail() == 2);
        }
        CHECK_FALSE(editor.context().undo().can_redo());
        CHECK(editor.context().undo().cursor() == 2 + later);
        CHECK(undo_files(editor).size() == 1);
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));

        // The place is free again: the undo brings the file back.
        REQUIRE(std::filesystem::remove(file));
        for (usize step = 0; step < later + 1; ++step) {
            (void) editor.ok("history.undo");
        }
        CHECK(editor_test::read_text_file(file) == text);
        CHECK(undo_files(editor).empty());
    }

    TEST_CASE("regression - F756 undo brings a replaced large file back when the new one was deleted outside") {
        editor_test::headless_editor editor = {};
        const std::string before = padded_material(0.25f);
        const std::string after = padded_material(0.75f, 64);
        import_text(editor, "large.cmat", before);
        import_text(editor, "large.cmat", after);
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        REQUIRE(std::filesystem::remove(file));
        const testing::log_capture logs = {};
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(undo_files(editor).empty());
        CHECK(logs.count(core::log_level::WARN) == 0);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == after);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));
    }

    TEST_CASE("regression - F756 a large file an undo could not bring back stays for a later undo") {
        editor_test::headless_editor editor = {};
        const std::string before = padded_material(0.25f);
        import_text(editor, "large.cmat", before);
        import_text(editor, "large.cmat", padded_material(0.75f, 64));
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        write_file(file, "somebody else's");
        {
            const testing::log_capture logs = {};
            (void) editor.ok("history.undo");
            CHECK(logs.contains(core::log_level::WARN, "Move it away"));
        }
        CHECK(editor_test::read_text_file(file) == "somebody else's");
        CHECK(editor.context().undo().cursor() == 1);
        REQUIRE(undo_files(editor).size() == 1);
        usize undos = 1;
        SUBCASE("after a redo, as the message says") {
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == "somebody else's");
        }
        SUBCASE("after a new edit") {
            (void) editor.ok("asset.create_folder", core::json::object({{"path", "new"}}));
            undos = 2;
        }
        CHECK(undo_files(editor).size() == 1);
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));
        REQUIRE(std::filesystem::remove(file));
        for (usize step = 0; step < undos; ++step) {
            (void) editor.ok("history.undo");
        }
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(undo_files(editor).empty());
    }

    TEST_CASE("regression - F756 two undos and two redos delete a large file again, whatever wrote it in between") {
        editor_test::headless_editor editor = {};
        // asset.set writes the file without the padding, so its own members have to be as long.
        const std::string original =
          std::format(R"({{"name": "{}", "metallicFactor": 0.25}})", std::string(LARGE_BYTES + 512 * KIB, 'n'));
        import_text(editor, "large.cmat", original);
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        SUBCASE("asset.set") {
            (void) editor.ok("asset.set", core::json::object({
              {"asset", "large.cmat"}, {"path", "metallicFactor"}, {"value", 0.75},
            }));
        }
        SUBCASE("asset.import over it") {
            import_text(editor, "large.cmat", padded_material(0.75f));
        }
        const std::string changed = editor_test::read_text_file(file);
        REQUIRE(changed != original);
        REQUIRE(changed.size() >= LARGE_BYTES);
        delete_asset(editor, "large.cmat");
        const testing::log_capture logs = {};
        for (usize round = 0; round < 2; ++round) {
            CAPTURE(round);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == changed);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == original);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == changed);
            (void) editor.ok("history.redo");
            CHECK_FALSE(std::filesystem::exists(file));
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));
    }

    TEST_CASE("regression - F756 a deletion of a large file renamed on disk can be redone") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.5f);
        import_text(editor, "large.cmat", text);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        std::string name = "large.cmat";
        for (const std::string_view next : {"second.cmat", "third.cmat", "fourth.cmat"}) {
            CAPTURE(next);
            const std::string renamed(next);
            std::filesystem::rename(asset_file(editor, name), asset_file(editor, renamed));
            std::filesystem::rename(asset_file(editor, name + ".meta"), asset_file(editor, renamed + ".meta"));
            CONJURE_REQUIRE_OK(database.scan());
            name = renamed;
            const std::filesystem::path file = asset_file(editor, name);
            const testing::log_capture logs = {};
            delete_asset(editor, name);
            for (usize round = 0; round < 2; ++round) {
                CAPTURE(round);
                (void) editor.ok("history.undo");
                CHECK(editor_test::read_text_file(file) == text);
                (void) editor.ok("history.redo");
                CHECK_FALSE(std::filesystem::exists(file));
            }
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == text);
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));
    }

    TEST_CASE("regression - F756 a change that failed leaves a large file the one an earlier step knows") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        // In the project before the editor saw it, so nothing but a deletion has given it a number.
        const std::string text = padded_material(0.25f);
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        write_file(file, text);
        (void) editor.ok("asset.import", core::json::object({{"source", "large.cmat"}}));
        delete_asset(editor, "large.cmat");
        (void) editor.ok("history.undo");
        REQUIRE(editor_test::read_text_file(file) == text);
        SUBCASE("an import over it") {
            const std::filesystem::path source = editor.project_directory() / "incoming" / "broken.cmat";
            write_file(source, R"({"name": "broken", "alphaMode": "sideways"})");
            REQUIRE_FALSE(editor.send("asset.import", core::json::object({
              {"source", source.generic_string()}, {"destination", "large.cmat"}, {"overwrite", true},
            })).ok);
        }
        SUBCASE("asset.set") {
            REQUIRE_FALSE(editor.send("asset.set", core::json::object({
              {"asset", "large.cmat"}, {"path", "alphaMode"}, {"value", "sideways"},
            })).ok);
        }
        SUBCASE("a batch that had changed it") {
            const core::json::document change = core::json::object({
              {"asset", "large.cmat"}, {"path", "metallicFactor"}, {"value", 0.75},
            });
            const core::json::document commands = core::json::array({
              core::json::object({{"cmd", "asset.set"}, {"args", change}}),
              core::json::object({
                {"cmd", "asset.delete"}, {"args", core::json::object({{"asset", "nothing.cmat"}})},
              }),
            });
            REQUIRE_FALSE(editor.send("editor.batch", core::json::object({{"commands", commands}})).ok);
        }
        CHECK(editor_test::read_text_file(file) == text);
        REQUIRE(editor.context().undo().can_redo());
        const testing::log_capture logs = {};
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(file));
        CHECK(undo_files(editor).size() == 1);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == text);
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));
    }

    TEST_CASE("regression - F756 a redo of an import over a large file that failed can be tried again") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::string before = padded_material(0.25f);
        const std::string after = padded_material(0.75f);
        import_text(editor, "large.cmat", before);
        import_text(editor, "large.cmat", after);
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        (void) editor.ok("history.undo");
        const usize cursor = editor.context().undo().cursor();
        {
            // On Windows the asset can be replaced and its .meta cannot. On POSIX neither can.
            const editor_test::replace_blocker blocker(asset_file(editor, "large.cmat.meta"));
            if (!blocker.active()) {
                return;
            }
            CHECK(editor.fail("history.redo") == protocol_error_code::IO_ERROR);
        }
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(editor.context().undo().cursor() == cursor);
        const testing::log_capture logs = {};
        for (usize round = 0; round < 2; ++round) {
            CAPTURE(round);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == after);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == before);
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));
    }

    TEST_CASE("regression - F756 an undo of an import whose asset was moved says to move it back") {
        editor_test::headless_editor editor = {};
        const std::string before = padded_material(0.25f);
        const std::string after = padded_material(0.75f, 64);
        import_text(editor, "large.cmat", before);
        import_text(editor, "large.cmat", after);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto move = [&](std::string_view from, std::string_view to) {
            for (const std::string_view extension : {"", ".meta"}) {
                std::filesystem::rename(
                  asset_file(editor, std::format("{}{}", from, extension)),
                  asset_file(editor, std::format("{}{}", to, extension))
                );
            }
            CONJURE_REQUIRE_OK(database.scan());
        };
        move("large.cmat", "moved.cmat");
        {
            const testing::log_capture logs = {};
            (void) editor.ok("history.undo");
            CHECK(logs.contains(core::log_level::WARN, "Move it back to 'assets://large.cmat'"));
            CHECK_FALSE(logs.contains(core::log_level::WARN, "Move it away"));
        }
        CHECK(editor_test::read_text_file(asset_file(editor, "moved.cmat")) == after);
        CHECK(undo_files(editor).size() == 1);
        // What the message says.
        move("moved.cmat", "large.cmat");
        (void) editor.ok("history.redo");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(asset_file(editor, "large.cmat")) == before);
        REQUIRE(undo_files(editor).size() == 1);        // the one a redo needs
        CHECK(editor_test::read_text_file(undo_files(editor).front()) == after);
    }

    TEST_CASE("asset.restore - a file undo brings back never replaces one that came to its place") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.5f);
        import_text(editor, "large.cmat", text);
        delete_asset(editor, "large.cmat");
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        write_file(file, "somebody else's");
        // Without the guard: the file came after history had looked.
        command_inverse restore = editor.context().undo().entries().back()->undo.front();
        restore.fileEdit = nullptr;
        bool unchanged = false;
        const core::result<void> refused = editor.context().dispatcher().dispatch_inverses(
          std::span<const command_inverse>(&restore, 1), editor.client_id(), &unchanged
        );
        REQUIRE_FALSE(refused.has_value());
        CHECK(unchanged);
        CHECK(refused.get_error().message().find("another file has its place") != std::string_view::npos);
        CHECK(editor_test::read_text_file(file) == "somebody else's");
        REQUIRE(undo_files(editor).size() == 1);
        CHECK(editor_test::read_text_file(undo_files(editor).front()) == text);
    }

    TEST_CASE("asset.import - two imports over a large file with one key stay two steps, back to the original") {
        editor_test::headless_editor editor = {};
        const std::string original = padded_material(0.25f, 2 * MIB);
        import_text(editor, "stone.cmat", original);
        const std::filesystem::path file = asset_file(editor, "stone.cmat");
        const std::vector<std::string> versions = {original, padded_material(0.5f, 64), padded_material(0.75f, 64)};
        const std::filesystem::path source = editor.project_directory() / "incoming" / "source.cmat";
        for (usize version = 1; version < versions.size(); ++version) {
            write_file(source, versions[version]);
            protocol_request request = {};
            request.id = make_id(1);
            request.command = "asset.import";
            request.args = core::json::object({
              {"source", source.generic_string()}, {"destination", "stone.cmat"}, {"overwrite", true},
            });
            request.clientId = editor.client_id();
            request.coalesceKey = 7;
            const std::optional<protocol_response> response = editor.context().dispatcher().dispatch(request);
            REQUIRE(response.has_value());
            REQUIRE_MESSAGE(response->ok, response->errorMessage);
        }
        CHECK(editor.context().undo().size() == 3);
        for (usize round = 0; round < 2; ++round) {
            CAPTURE(round);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == versions[1]);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == original);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == versions[1]);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == versions[2]);
        }
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));
    }

    TEST_CASE("asset commands - the acts that end undo steps delete the files, and nothing is rescued") {
        editor_test::headless_editor editor = {};
        import_text(editor, "large.cmat", padded_material(0.5f));
        SUBCASE("history.clear") {
            delete_asset(editor, "large.cmat");
            (void) editor.ok("history.clear");
        }
        SUBCASE("another scene") {
            delete_asset(editor, "large.cmat");
            (void) editor.ok("scene.new", core::json::object({{"name", "Other"}, {"discard", true}}));
        }
        SUBCASE("a new edit after an undo") {
            (void) editor.ok("history.undo");
            CHECK(undo_files(editor).size() == 1);
            (void) editor.ok("asset.create_folder", core::json::object({{"path", "new"}}));
        }
        SUBCASE("the size limit") {
            delete_asset(editor, "large.cmat");
            editor.context().undo().set_size_limit(64 * KIB);
        }
        CHECK(undo_files(editor).empty());
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));
    }

    TEST_CASE("editor_context - an open project's state folder is left out of git") {
        const editor_test::headless_editor editor = {};
        CHECK(editor_test::read_text_file(editor.project_directory() / ".conjure" / ".gitignore") == "*\n");
    }

    TEST_CASE("history.undo - a large file that cannot be written back keeps its step and its undo file") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::string before = padded_material(0.25f);
        const std::string after = padded_material(0.75f);
        import_text(editor, "large.cmat", before);
        import_text(editor, "large.cmat", after);
        const std::filesystem::path file = asset_file(editor, "large.cmat");
        const usize steps = editor.context().undo().size();
        {
            const editor_test::replace_blocker blocker(file);
            if (!blocker.active()) {
                return;
            }
            CHECK(editor.fail("history.undo") == protocol_error_code::IO_ERROR);
        }
        CHECK(editor.context().undo().size() == steps);
        CHECK(editor.context().undo().can_undo());
        CHECK(undo_files(editor).size() == 1);
        CHECK(editor_test::read_text_file(file) == after);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
    }

    TEST_CASE("play.stop - a large file deleted while playing is put back by the undo") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.5f);
        import_text(editor, "large.cmat", text);
        (void) editor.ok("play.start");
        delete_asset(editor, "large.cmat");
        (void) editor.ok("play.stop");
        CHECK(undo_files(editor).size() == 1);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(asset_file(editor, "large.cmat")) == text);
        CHECK(undo_files(editor).empty());
    }

    TEST_CASE("editor.batch - a failing child brings large files back and leaves no undo file") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.5f);
        import_text(editor, "large.cmat", text);
        const std::filesystem::path source = editor.project_directory() / "incoming" / "new.cmat";
        write_file(source, padded_material(0.75f));
        const auto child = [](std::string_view command, const core::json::document &args) {
            return core::json::object({{"cmd", command}, {"args", args}});
        };
        CHECK(editor.fail("editor.batch", core::json::object({{"commands", core::json::array({
          child("asset.delete", core::json::object({{"asset", "large.cmat"}})),
          child("asset.import", core::json::object({
            {"source", source.generic_string()}, {"destination", "new.cmat"},
          })),
          child("asset.delete", core::json::object({{"asset", "nothing.cmat"}})),
        })}})) == protocol_error_code::ASSET_NOT_FOUND);
        CHECK(editor_test::read_text_file(asset_file(editor, "large.cmat")) == text);
        CHECK_FALSE(std::filesystem::exists(asset_file(editor, "new.cmat")));
        CHECK(undo_files(editor).empty());
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));     // its source is still where it was
    }

    TEST_CASE("regression - F756 taking back a change to a large file leaves no copy of it") {
        editor_test::headless_editor editor = {};
        const std::string text = padded_material(0.25f);
        import_text(editor, "large.cmat", text);
        const core::json::document change = core::json::object({
          {"asset", "large.cmat"}, {"path", "metallicFactor"}, {"value", 0.75},
        });
        const testing::log_capture logs = {};
        SUBCASE("a batch that fails later") {
            const core::json::document commands = core::json::array({
              core::json::object({{"cmd", "asset.set"}, {"args", change}}),
              core::json::object({
                {"cmd", "asset.delete"}, {"args", core::json::object({{"asset", "nothing.cmat"}})},
              }),
            });
            CHECK(editor.fail("editor.batch", core::json::object({{"commands", commands}})) ==
              protocol_error_code::ASSET_NOT_FOUND);
        }
        SUBCASE("an undone step that is dropped") {
            (void) editor.ok("asset.set", change);
            REQUIRE(undo_files(editor).size() == 1);
            (void) editor.ok("history.undo");
            CHECK(editor.context().undo().drop_redo_tail() == 1);
        }
        CHECK(editor_test::read_text_file(asset_file(editor, "large.cmat")) == text);
        CHECK(undo_files(editor).empty());
        CHECK_FALSE(std::filesystem::exists(recovered_folder(editor)));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "Kept for you"));
    }
}
