#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/file_lock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "core/vfs/native_platform.h"
#include "engine/export_folder.h"

// A file that may not be written but be renamed needs a share mode that only the operating system's own call gives.
#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// export_folder.h: the folder an export is written to, its move into the chosen folder, the undo of that move and the
// repair after a kill. No engine runs here; test_export.cpp has the same through the pipeline.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    using folder_contents = std::map<std::string, std::string>;

    /// <summary>
    /// Every entry below 'folder': files with their text, folders (their name ends in '/') with none.
    /// </summary>
    [[nodiscard]] folder_contents contents_of(const std::filesystem::path &folder) {
        folder_contents contents = {};
        std::error_code error = {};
        std::filesystem::recursive_directory_iterator walker(folder, error);
        const std::filesystem::recursive_directory_iterator end = {};
        while (!error && walker != end) {
            const std::string name = walker->path().lexically_relative(folder).generic_string();
            if (walker->is_directory()) {
                contents[name + "/"] = "";
            } else {
                std::ifstream stream(walker->path(), std::ios::binary);
                contents[name] = std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
            }
            walker.increment(error);
        }
        REQUIRE_FALSE(error);
        return contents;
    }

    /// <summary>
    /// The chosen folder "out" of 'directory' with an earlier export and files that are not an export's.
    /// </summary>
    [[nodiscard]] std::filesystem::path write_earlier(const temp_directory &directory) {
        CONJURE_REQUIRE_OK(directory.write_text("out/project.json", "earlier project"));
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "earlier pack"));
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/old.bin", "earlier"));
        CONJURE_REQUIRE_OK(directory.write_text("out/managed/Game.dll", "earlier game"));
        CONJURE_REQUIRE_OK(directory.write_text("out/mods/mine.txt", "the player's"));
        CONJURE_REQUIRE_OK(directory.write_text("out/mods/shared.txt", "the player's too"));
        return directory.path() / "out";
    }

    /// <summary>
    /// The new export in 'written': it replaces the pack and the project file, joins mods/ and brings a new folder.
    /// </summary>
    void write_new(const temp_directory &directory, std::string_view written) {
        const std::string root(written);
        CONJURE_REQUIRE_OK(directory.write_text(root + "/project.json", "new project"));
        CONJURE_REQUIRE_OK(directory.write_text(root + "/cooked/content.cpak", "new pack"));
        CONJURE_REQUIRE_OK(directory.write_text(root + "/mods/shared.txt", "new shared"));
        CONJURE_REQUIRE_OK(directory.write_text(root + "/shaders/dx/a.dxil", "new shader"));
    }

    [[nodiscard]] std::vector<std::filesystem::path> earlier_entries() {
        return {"cooked", "managed"};
    }

    /// <summary>
    /// What "out" holds once the new export is in place.
    /// </summary>
    [[nodiscard]] folder_contents finished_contents() {
        return {
            {"project.json", "new project"},
            {"cooked/", ""},
            {"cooked/content.cpak", "new pack"},
            {"mods/", ""},
            {"mods/mine.txt", "the player's"},
            {"mods/shared.txt", "new shared"},
            {"shaders/", ""},
            {"shaders/dx/", ""},
            {"shaders/dx/a.dxil", "new shader"},
        };
    }

    [[nodiscard]] core::json::document list_of(const std::vector<std::filesystem::path> &paths) {
        core::json::document list = core::json::document::array();
        for (const std::filesystem::path &path : paths) {
            list.push_back(path.generic_string());
        }
        return list;
    }

    /// <summary>
    /// The file 'path' of a new export with the marks of the one at 'path' in 'folder'.
    /// </summary>
    [[nodiscard]] export_file marked_file(const std::filesystem::path &folder, std::string_view path) {
        core::vfs::native_file_system files(folder, true);
        const core::result<core::vfs::file_stat> info = files.stat(path);
        CONJURE_REQUIRE_OK(info);
        return {.path = path, .size = info.value().size, .writeTime = info.value().writeTimeNanoseconds};
    }

    [[nodiscard]] core::json::document list_of(const std::vector<export_file> &files) {
        core::json::document list = core::json::document::array();
        for (const export_file &file : files) {
            core::json::document entry = core::json::document::object();
            entry.set("path", file.path.generic_string());
            entry.set("size", file.size);
            entry.set("write_time", file.writeTime);
            list.push_back(entry);
        }
        return list;
    }

    /// <summary>
    /// 'contents' without .conjure_export.
    /// </summary>
    [[nodiscard]] folder_contents without_work_folder(folder_contents contents) {
        std::erase_if(contents, [](const auto &entry) {
            return entry.first.starts_with(".conjure_export");
        });
        return contents;
    }

    /// <summary>
    /// Writes the state.json of a move under way, as the export does before its first rename.
    /// </summary>
    void write_moving_state(const std::filesystem::path &folder, const export_move &move) {
        core::json::document state = core::json::document::object();
        state.set("schema", 1);
        state.set("phase", "moving");
        state.set("aside", list_of(move.aside));
        state.set("emptied", list_of(move.emptied));
        state.set("folders", list_of(move.folders));
        state.set("files", list_of(move.files));
        CONJURE_REQUIRE_OK(state.write_file(folder / ".conjure_export" / "state.json", true));
    }
}

TEST_SUITE("engine/export_folder") {

    TEST_CASE("export_folder - the move replaces the earlier entries whole, joins other folders and leaves no trace") {
        const temp_directory directory("engine_export_folder_move");
        const std::filesystem::path out = write_earlier(directory);
        core::result<export_folder> created = export_folder::create(out);
        CONJURE_REQUIRE_OK(created);
        export_folder &folder = created.value();
        CHECK(folder.output() == out / ".conjure_export" / "new");
        CHECK(std::filesystem::is_directory(folder.output()));
        write_new(directory, "out/.conjure_export/new");

        const core::result<export_move> move = folder.plan_move(earlier_entries());
        CONJURE_REQUIRE_OK(move);
        std::vector<std::string> warnings = {};
        CONJURE_REQUIRE_OK(folder.move_into_place(move.value(), warnings));

        CHECK(warnings.empty());
        CHECK(contents_of(out) == finished_contents());
    }

    TEST_CASE("export_folder - an export that does not finish leaves the folder as it was") {
        const temp_directory directory("engine_export_folder_discard");
        const std::filesystem::path out = write_earlier(directory);
        const folder_contents before = contents_of(out);
        {
            core::result<export_folder> created = export_folder::create(out);
            CONJURE_REQUIRE_OK(created);
            write_new(directory, "out/.conjure_export/new");
            const export_folder moved = std::move(created).value();
            CHECK(std::filesystem::is_directory(moved.output()));
        }
        CHECK(contents_of(out) == before);
    }

    TEST_CASE("export_folder - a file and a folder of one name stop the move before anything changes") {
        const temp_directory directory("engine_export_folder_clash");
        const std::filesystem::path out = write_earlier(directory);
        std::string clash = {};
        SUBCASE("a folder where the export has a file") {
            CONJURE_REQUIRE_OK(directory.write_text("out/runtime/readme.txt", "x"));
            clash = "runtime";
        }
        SUBCASE("a file where the export has a folder") {
            CONJURE_REQUIRE_OK(directory.write_text("out/shaders", "x"));
            clash = "shaders";
        }
        const folder_contents before = contents_of(out);
        {
            core::result<export_folder> created = export_folder::create(out);
            CONJURE_REQUIRE_OK(created);
            write_new(directory, "out/.conjure_export/new");
            CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/new/runtime", "x"));
            const core::result<export_move> move = created.value().plan_move(earlier_entries());
            CONJURE_CHECK_ERROR(move, core::error_code::ALREADY_EXISTS);
            REQUIRE_FALSE(move.has_value());
            CHECK(move.get_error().message().find(clash + "' is a ") != std::string::npos);
        }
        CHECK(contents_of(out) == before);
    }

    TEST_CASE("export_folder - a move that fails is undone") {
        // The plan names a file the export did not write, after everything else has moved.
        log_capture logs = {};
        const temp_directory directory("engine_export_folder_undo");
        const std::filesystem::path out = write_earlier(directory);
        const folder_contents before = contents_of(out);
        {
            core::result<export_folder> created = export_folder::create(out);
            CONJURE_REQUIRE_OK(created);
            write_new(directory, "out/.conjure_export/new");
            core::result<export_move> move = created.value().plan_move(earlier_entries());
            CONJURE_REQUIRE_OK(move);
            move.value().files.push_back({.path = "missing.bin"});
            std::vector<std::string> warnings = {};
            const core::result<void> moved = created.value().move_into_place(move.value(), warnings);
            REQUIRE_FALSE(moved.has_value());
            CHECK(moved.get_error().message().find("missing.bin") != std::string::npos);
            CHECK(warnings.empty());
        }
        CHECK(contents_of(out) == before);
    }

    TEST_CASE("export_folder - an entry that is held when its turn comes ends the move, which gives all back") {
        // A program took it after the export had looked for files in use. Windows does not rename a file that a stream
        // has open, and POSIX gives no other parent to a folder that its owner may not write to.
        log_capture logs = {};
        const temp_directory directory("engine_export_folder_held");
        const std::filesystem::path out = write_earlier(directory);
        const folder_contents before = contents_of(out);
        {
            core::result<export_folder> created = export_folder::create(out);
            CONJURE_REQUIRE_OK(created);
            write_new(directory, "out/.conjure_export/new");
            const core::result<export_move> move = created.value().plan_move(earlier_entries());
            CONJURE_REQUIRE_OK(move);
            const std::vector<std::filesystem::path> &aside = move.value().aside;
            const auto last = std::find_if(aside.rbegin(), aside.rend(), [&out](const std::filesystem::path &entry) {
                return std::filesystem::is_directory(out / entry) != (CONJURE_PLATFORM_WINDOWS == 1);
            });
            REQUIRE(last != aside.rend());
            // Not the first: something has moved by then.
            const std::filesystem::path held = *last;
            REQUIRE(held != aside.front());
            std::vector<std::string> warnings = {};
#if CONJURE_PLATFORM_WINDOWS
            std::ifstream program(out / held, std::ios::binary);
            REQUIRE(program.is_open());
            const core::result<void> moved = created.value().move_into_place(move.value(), warnings);
            program.close();
#else
            std::error_code error = {};
            const std::filesystem::perm_options replace = std::filesystem::perm_options::replace;
            const std::filesystem::perms readOnly =
              std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec;
            std::filesystem::permissions(out / held, readOnly, replace, error);
            REQUIRE_FALSE(error);
            if (std::ofstream(out / held / "probe").is_open()) {
                MESSAGE("this process writes without permission (root): the case did not run");
                return;
            }
            const core::result<void> moved = created.value().move_into_place(move.value(), warnings);
            // Given back before anything can stop the case, so the temp directory can be removed.
            std::filesystem::permissions(out / held, std::filesystem::perms::owner_all, replace, error);
            REQUIRE_FALSE(error);
#endif
            CONJURE_CHECK_ERROR(moved, core::error_code::IO_FAILURE);
            REQUIRE_FALSE(moved.has_value());
            const std::string message = moved.get_error().message();
            CAPTURE(message);
            CHECK(message.find("out/" + held.generic_string() + "'") != std::string::npos);
            CHECK(warnings.empty());
        }
        CHECK(contents_of(out) == before);

        // Once nothing holds it, the next export takes the place of the earlier one.
        core::result<export_folder> again = export_folder::create(out);
        CONJURE_REQUIRE_OK(again);
        write_new(directory, "out/.conjure_export/new");
        const core::result<export_move> next = again.value().plan_move(earlier_entries());
        CONJURE_REQUIRE_OK(next);
        std::vector<std::string> warnings = {};
        CONJURE_REQUIRE_OK(again.value().move_into_place(next.value(), warnings));
        CHECK(warnings.empty());
        CHECK(contents_of(out) == finished_contents());
    }

    TEST_CASE("export_folder - nothing moves before the state says what will") {
        // A process that died during the renames would otherwise leave a state that knows of none, and the next export
        // would delete the earlier files. A folder in the place of state.json keeps the state from being written.
        const temp_directory directory("engine_export_folder_state_first");
        const std::filesystem::path out = write_earlier(directory);
        const folder_contents before = contents_of(out);
        {
            core::result<export_folder> created = export_folder::create(out);
            CONJURE_REQUIRE_OK(created);
            write_new(directory, "out/.conjure_export/new");
            const core::result<export_move> move = created.value().plan_move(earlier_entries());
            CONJURE_REQUIRE_OK(move);
            const std::filesystem::path work = out / ".conjure_export";
            REQUIRE(std::filesystem::remove(work / "state.json"));
            CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/state.json/file.txt", "in the way"));
            std::vector<std::string> warnings = {};
            CHECK_FALSE(created.value().move_into_place(move.value(), warnings).has_value());
            CHECK_FALSE(std::filesystem::exists(work / "previous"));
            CHECK(std::filesystem::exists(work / "new" / "project.json"));
            CHECK(without_work_folder(contents_of(out)) == before);
        }
        CHECK(contents_of(out) == before);
    }

    TEST_CASE("export_folder - the new files are on the storage device before the earlier ones go") {
        // Otherwise a power cut shortly after the export leaves the new names without their contents.
        log_capture logs = {};
        const temp_directory directory("engine_export_folder_flush");
        const std::filesystem::path out = write_earlier(directory);
        const folder_contents before = contents_of(out);
        core::result<export_folder> created = export_folder::create(out);
        CONJURE_REQUIRE_OK(created);
        write_new(directory, "out/.conjure_export/new");
        const core::result<export_move> move = created.value().plan_move(earlier_entries());
        CONJURE_REQUIRE_OK(move);
        std::vector<std::string> warnings = {};
        SUBCASE("each file, besides the state's two") {
            const u64 flushed = core::vfs::internal::flushed_file_count();
            CONJURE_REQUIRE_OK(created.value().move_into_place(move.value(), warnings));
            CHECK(core::vfs::internal::flushed_file_count() == flushed + move.value().files.size() + 2);
            CHECK(contents_of(out) == finished_contents());
        }
        SUBCASE("one that cannot be flushed ends the export, and nothing has moved") {
            // It could be renamed. Windows: a handle that shares all but writing. POSIX: a file nobody may open.
            const std::filesystem::path pack = out / ".conjure_export" / "new" / "cooked" / "content.cpak";
#if CONJURE_PLATFORM_WINDOWS
            const DWORD share = FILE_SHARE_READ | FILE_SHARE_DELETE;
            const HANDLE holder = CreateFileW(pack.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, 0, nullptr);
            REQUIRE(holder != INVALID_HANDLE_VALUE);
            const core::result<void> moved = created.value().move_into_place(move.value(), warnings);
            CloseHandle(holder);
#else
            std::error_code error = {};
            const std::filesystem::perms none = std::filesystem::perms::none;
            std::filesystem::permissions(pack, none, std::filesystem::perm_options::replace, error);
            REQUIRE_FALSE(error);
            if (std::ifstream(pack).is_open()) {
                MESSAGE("this process opens files without permission (root): the case did not run");
                return;
            }
            const core::result<void> moved = created.value().move_into_place(move.value(), warnings);
#endif
            CONJURE_CHECK_ERROR(moved, core::error_code::IO_FAILURE);
            REQUIRE_FALSE(moved.has_value());
            CHECK(moved.get_error().message().find("flush '") != std::string::npos);
            CHECK(moved.get_error().message().find("content.cpak") != std::string::npos);
            CHECK_FALSE(std::filesystem::exists(out / ".conjure_export" / "previous"));
            { const export_folder ended = std::move(created).value(); }
            CHECK(contents_of(out) == before);
        }
    }

    TEST_CASE("export_folder - a move that can neither end nor be undone keeps the earlier files and names every one") {
        // The plan names a folder the move is to create and a missing file. The folder holds something, so the undo
        // cannot take it back and stops before the earlier files are out of previous/.
        log_capture logs = {};
        const temp_directory directory("engine_export_folder_undo_fails");
        const std::filesystem::path out = write_earlier(directory);
        const folder_contents before = contents_of(out);
        CONJURE_REQUIRE_OK(directory.write_text("out/saves/slot1.sav", "save"));
        const std::filesystem::path work = out / ".conjure_export";
        export_move planned = {};
        {
            core::result<export_folder> created = export_folder::create(out);
            CONJURE_REQUIRE_OK(created);
            write_new(directory, "out/.conjure_export/new");
            core::result<export_move> move = created.value().plan_move(earlier_entries());
            CONJURE_REQUIRE_OK(move);
            planned = std::move(move).value();
            planned.folders.emplace_back("saves");
            planned.files.push_back({.path = "missing.bin"});
            std::vector<std::string> warnings = {};
            const core::result<void> moved = created.value().move_into_place(planned, warnings);
            REQUIRE_FALSE(moved.has_value());
            const std::string message = moved.get_error().message();
            CAPTURE(message);
            CHECK(message.find("missing.bin") != std::string::npos);
            CHECK(message.find("out/saves' is in the way") != std::string::npos);
            CHECK(message.find("out/.conjure_export/previous', keep them") != std::string::npos);
        }

        // A process that dies here leaves the same: the move wrote down everything it was going to do.
        CHECK(holds_interrupted_move(out));
        const core::result<core::json::document> state = core::json::document::parse_file(work / "state.json");
        CONJURE_REQUIRE_OK(state);
        const auto names = [&state](std::string_view key, const std::vector<std::filesystem::path> &expected) {
            const core::json::value list = state.value().root()[key];
            REQUIRE(list.size() == expected.size());
            for (usize index = 0; index < expected.size(); ++index) {
                CHECK(list[index].as_string() == expected[index].generic_string());
            }
        };
        names("aside", planned.aside);
        names("emptied", planned.emptied);
        names("folders", planned.folders);
        const core::json::value files = state.value().root()["files"];
        REQUIRE(files.size() == planned.files.size());
        for (usize index = 0; index < planned.files.size(); ++index) {
            CHECK(files[index]["path"].as_string() == planned.files[index].path.generic_string());
            CHECK(files[index]["size"].as_u64() == planned.files[index].size);
            CHECK(files[index]["write_time"].as_u64() == planned.files[index].writeTime);
        }
        for (const std::filesystem::path &entry : planned.aside) {
            CAPTURE(entry);
            CHECK(std::filesystem::exists(work / "previous" / entry));
        }

        const core::result<bool> refused = repair_interrupted_export(out);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.get_error().message().find("out/saves' is in the way") != std::string::npos);
        CHECK(std::filesystem::is_directory(work / "previous"));

        REQUIRE(std::filesystem::remove(out / "saves" / "slot1.sav"));
        const core::result<bool> repaired = repair_interrupted_export(out);
        CONJURE_REQUIRE_OK(repaired);
        CHECK(repaired.value());
        CHECK(contents_of(out) == before);
    }

    TEST_CASE("export_folder - links of the earlier export go with it, and come back from a move that fails") {
        // Each stands where a person put it for a file of the export: one names a file by a relative path, which means
        // something else from previous/, and one names nothing.
        log_capture logs = {};
        const temp_directory directory("engine_export_folder_links");
        const std::filesystem::path out = write_earlier(directory);
        std::error_code error = {};
        std::filesystem::create_symlink("mods/mine.txt", out / "relative", error);
        if (!error) {
            std::filesystem::create_symlink("nothing", out / "broken", error);
        }
        if (error) {
            MESSAGE("this account makes no symbolic links: the case did not run");
            return;
        }
        const auto isLink = [&out](std::string_view name) {
            std::error_code ignored = {};
            return std::filesystem::is_symlink(std::filesystem::symlink_status(out / name, ignored));
        };
        const std::filesystem::path previous = out / ".conjure_export" / "previous";
        bool isFinished = false;
        SUBCASE("a move that was killed") {
            std::filesystem::create_directories(previous);
            std::filesystem::rename(out / "relative", previous / "relative");
            std::filesystem::rename(out / "broken", previous / "broken");
            write_moving_state(out, {.aside = {"relative", "broken"}});
            CONJURE_REQUIRE_OK(repair_interrupted_export(out));
        }
        SUBCASE("a move that ends or fails") {
            SUBCASE("ends") {
                isFinished = true;
            }
            SUBCASE("fails") {}
            core::result<export_folder> created = export_folder::create(out);
            CONJURE_REQUIRE_OK(created);
            write_new(directory, "out/.conjure_export/new");
            const std::vector<std::filesystem::path> earlier = {"cooked", "managed", "relative", "broken"};
            core::result<export_move> move = created.value().plan_move(earlier);
            CONJURE_REQUIRE_OK(move);
            if (!isFinished) {
                move.value().files.push_back({.path = "missing.bin"});
            }
            std::vector<std::string> warnings = {};
            CHECK(created.value().move_into_place(move.value(), warnings).has_value() == isFinished);
        }
        CHECK_FALSE(std::filesystem::exists(previous));
        CHECK(isLink("relative") != isFinished);
        CHECK(isLink("broken") != isFinished);
        CHECK(contents_of(out).at("mods/mine.txt") == "the player's");
    }

    TEST_CASE("repair_interrupted_export - a renamed game and its receipt come back together") {
        log_capture logs = {};
        temp_directory directory("engine_export_renamed_game");
        const auto out = directory.path() / "out";
        CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/previous/First", "previous program"));
        CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/previous/cooked/program.json", "previous name"));
        CONJURE_REQUIRE_OK(directory.write_text("out/Next", "new program"));
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/program.json", "new name"));
        export_move move = {};
        move.aside = {"First", "cooked/program.json"};
        move.files = {marked_file(out, "Next"), marked_file(out, "cooked/program.json")};
        write_moving_state(out, move);
        CONJURE_REQUIRE_OK(repair_interrupted_export(out));
        const auto contents = contents_of(out);
        CHECK(contents.at("First") == "previous program");
        CHECK(contents.at("cooked/program.json") == "previous name");
        CHECK_FALSE(contents.contains("Next"));
    }

    TEST_CASE("repair_interrupted_export - a move killed after any of its steps gives the earlier files back") {
        // Every point at which the process can die: the renames done so far are made here by hand, in the move's order.
        log_capture logs = {};
        const temp_directory directory("engine_export_folder_killed");
        const std::filesystem::path out = write_earlier(directory);
        const folder_contents before = contents_of(out);
        export_move move = {};
        {
            core::result<export_folder> created = export_folder::create(out);
            CONJURE_REQUIRE_OK(created);
            write_new(directory, "out/.conjure_export/new");
            core::result<export_move> planned = created.value().plan_move(earlier_entries());
            CONJURE_REQUIRE_OK(planned);
            move = std::move(planned).value();
        }
#if CONJURE_PLATFORM_WINDOWS
        REQUIRE(move.aside.size() == 5);        // the files of cooked and managed, project.json and mods/shared.txt
        REQUIRE(move.emptied.size() == 2);      // cooked, managed
#else
        REQUIRE(move.aside.size() == 4);        // cooked, managed, and project.json and mods/shared.txt one by one
        REQUIRE(move.emptied.empty());
#endif
        REQUIRE(move.folders.size() == 3);      // cooked, shaders, shaders/dx
        REQUIRE(move.files.size() == 4);
        const usize stepCount = move.aside.size() + move.emptied.size() + move.folders.size() + move.files.size();
        bool isNewDeleted = false;
        SUBCASE("the folder stays as the move left it") {}
        SUBCASE("somebody deletes the unfinished export to free the drive") {
            isNewDeleted = true;
        }
        for (usize done = 0; done <= stepCount; ++done) {
            CAPTURE(done);
            write_new(directory, "out/.conjure_export/new");
            const std::filesystem::path work = out / ".conjure_export";
            for (export_file &file : move.files) {
                file = marked_file(work / "new", file.path.generic_string());
            }
            write_moving_state(out, move);
            usize left = done;
            for (usize index = 0; index < move.aside.size() && left > 0; ++index, --left) {
                std::filesystem::create_directories((work / "previous" / move.aside[index]).parent_path());
                std::filesystem::rename(out / move.aside[index], work / "previous" / move.aside[index]);
            }
            for (usize index = move.emptied.size(); index > 0 && left > 0; --index, --left) {
                REQUIRE(std::filesystem::remove(out / move.emptied[index - 1]));
            }
            for (usize index = 0; index < move.folders.size() && left > 0; ++index, --left) {
                REQUIRE(std::filesystem::create_directory(out / move.folders[index]));
            }
            for (usize index = 0; index < move.files.size() && left > 0; ++index, --left) {
                std::filesystem::rename(work / "new" / move.files[index].path, out / move.files[index].path);
            }
            if (isNewDeleted) {
                std::filesystem::remove_all(work / "new");
            }
            CHECK(holds_interrupted_move(out));
            // The runtime and the editor do not take such a folder for a game.
            CONJURE_CHECK_ERROR(project::load(out), engine_error::PROJECT_INVALID);

            const core::result<bool> repaired = repair_interrupted_export(out);

            CONJURE_REQUIRE_OK(repaired);
            CHECK(repaired.value());
            CHECK(contents_of(out) == before);
            CHECK_FALSE(holds_interrupted_move(out));
        }
    }

    TEST_CASE("repair_interrupted_export - gives the earlier files back when the new export's own folder is gone") {
        log_capture logs = {};
        const temp_directory directory("engine_export_folder_tidied");
        const std::filesystem::path out = directory.path() / "out";
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "new pack"));
        CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/previous/cooked/content.cpak", "earlier pack"));
        const export_file pack = marked_file(out, "cooked/content.cpak");
        write_moving_state(out, {.aside = {"cooked"}, .folders = {"cooked"}, .files = {pack}});
        const core::result<bool> repaired = repair_interrupted_export(out);
        CONJURE_REQUIRE_OK(repaired);
        CHECK(repaired.value());
        const folder_contents earlier = {{"cooked/", ""}, {"cooked/content.cpak", "earlier pack"}};
        CHECK(contents_of(out) == earlier);
    }

    TEST_CASE("repair_interrupted_export - takes back only the files the export wrote") {
        // The export was killed after its renames, and a person then put other files into the folder.
        log_capture logs = {};
        const temp_directory directory("engine_export_folder_by_hand");
        const std::filesystem::path out = directory.path() / "out";
        const std::filesystem::path work = out / ".conjure_export";
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", "new pack"));
        const export_file pack = marked_file(out, "cooked/content.cpak");
        std::string_view theirs = "earlier pack";
        SUBCASE("the earlier game, moved back by hand") {
            // Only its empty folder is left in previous/.
            std::filesystem::create_directories(work / "previous" / "cooked");
            write_moving_state(out, {.aside = {"cooked"}, .folders = {"cooked"}, .files = {pack}});
        }
        SUBCASE("another game's file of the same name and size") {
            theirs = "his pack";
            std::filesystem::create_directories(work);
            write_moving_state(out, {.folders = {"cooked"}, .files = {pack}});
        }
        CONJURE_REQUIRE_OK(directory.write_text("out/cooked/content.cpak", theirs));
        // As old as the game it came from.
        const std::filesystem::path placed = out / "cooked" / "content.cpak";
        std::filesystem::last_write_time(placed, std::filesystem::last_write_time(placed) - std::chrono::hours(1));

        for (int time = 0; time < 2; ++time) {
            CAPTURE(time);
            const core::result<bool> refused = repair_interrupted_export(out);
            CONJURE_CHECK_ERROR(refused, core::error_code::IO_FAILURE);
            REQUIRE_FALSE(refused.has_value());
            const std::string message = refused.get_error().message();
            CAPTURE(message);
            CHECK(message.find("out/cooked/content.cpak' is in the way") != std::string::npos);
            CHECK(message.find("out/.conjure_export', which can be removed") != std::string::npos);
            CHECK(contents_of(out).at("cooked/content.cpak") == theirs);
        }
        // What the message says to do ends it.
        std::filesystem::remove_all(work);
        CONJURE_CHECK_OK(repair_interrupted_export(out));
        const folder_contents after = {{"cooked/", ""}, {"cooked/content.cpak", std::string(theirs)}};
        CHECK(contents_of(out) == after);
    }

    TEST_CASE("repair_interrupted_export - a person who copied previous/ back gets the folder repaired") {
        log_capture logs = {};
        const temp_directory directory("engine_export_folder_copied_back");
        const std::filesystem::path out = write_earlier(directory);
        CONJURE_REQUIRE_OK(directory.write_text("out/managed/sub/old.txt", "only the earlier one has it"));
        const folder_contents before = contents_of(out);
        const std::filesystem::path work = out / ".conjure_export";
        core::result<export_folder> created = export_folder::create(out);
        CONJURE_REQUIRE_OK(created);
        write_new(directory, "out/.conjure_export/new");
        CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/new/managed/Game.dll", "new game"));
        const core::result<export_move> planned = created.value().plan_move(earlier_entries());
        CONJURE_REQUIRE_OK(planned);
        const export_move &move = planned.value();
        // The process dies after the last rename: every step of the move is done, and the state still says "moving".
        const std::filesystem::path kept = directory.path() / "kept";
        std::filesystem::rename(work / "new", kept);
        { const export_folder ended = std::move(created).value(); }
        std::filesystem::create_directories(work);
        std::filesystem::rename(kept, work / "new");
        for (const std::filesystem::path &entry : move.aside) {
            std::filesystem::create_directories((work / "previous" / entry).parent_path());
            std::filesystem::rename(out / entry, work / "previous" / entry);
        }
        for (const std::filesystem::path &entry : move.folders) {
            std::filesystem::create_directories(out / entry);
        }
        for (const export_file &file : move.files) {
            std::filesystem::rename(work / "new" / file.path, out / file.path);
        }
        write_moving_state(out, move);
        const std::filesystem::copy_options over =
          std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing;
        const auto copy_back = [&] {
            std::filesystem::copy(work / "previous", out, over);
            for (const auto &entry : contents_of(work / "previous")) {
                // A copy is as old as the moment it was made, on every system.
                if (!entry.first.ends_with('/')) {
                    const std::filesystem::path copy = out / entry.first;
                    std::filesystem::last_write_time(
                      copy,
                      std::filesystem::last_write_time(copy) + std::chrono::hours(1)
                    );
                }
            }
        };
        SUBCASE("all of it") {
            copy_back();
            const core::result<bool> repaired = repair_interrupted_export(out);
            CONJURE_REQUIRE_OK(repaired);
            CHECK(repaired.value());
            CHECK(contents_of(out) == before);
        }
        SUBCASE("a part of it") {
            std::filesystem::copy(work / "previous" / "managed", out / "managed", over);
            const core::result<bool> repaired = repair_interrupted_export(out);
            CONJURE_REQUIRE_OK(repaired);
            CHECK(contents_of(out) == before);
        }
        SUBCASE("and then changed two of them: both are named at once, and nothing is touched") {
            copy_back();
            CONJURE_REQUIRE_OK(directory.write_text("out/cooked/old.bin", "changed by hand"));
            CONJURE_REQUIRE_OK(directory.write_text("out/managed/Game.dll", "changed by hand too"));
            folder_contents held = contents_of(out);
            const core::result<bool> refused = repair_interrupted_export(out);
            CONJURE_CHECK_ERROR(refused, core::error_code::IO_FAILURE);
            REQUIRE_FALSE(refused.has_value());
            const std::string message = refused.get_error().message();
            CAPTURE(message);
            CHECK(message.find("out/cooked/old.bin'") != std::string::npos);
            CHECK(message.find("out/managed/Game.dll' are in the way") != std::string::npos);
            CHECK(message.find("content.cpak") == std::string::npos);
            // The look itself makes the lock.
            folder_contents after = contents_of(out);
            after.erase(".conjure_export/lock");
            held.erase(".conjure_export/lock");
            CHECK(after == held);
        }
    }

    TEST_CASE("repair_interrupted_export - a state that names something outside the folder moves and removes nothing") {
        // An export writes no such path: the folder came from somebody else, or the file was edited.
        const temp_directory directory("engine_export_folder_outside");
        const std::filesystem::path out = write_earlier(directory);
        CONJURE_REQUIRE_OK(directory.write_text("victim.txt", "somebody's"));
        CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/previous/cooked/content.cpak", "earlier"));
        const export_file victim = marked_file(directory.path(), "victim.txt");
        std::string path = "../victim.txt";
        SUBCASE("beside it") {}
        SUBCASE("through a folder of it") {
            path = "mods/../../victim.txt";
        }
        SUBCASE("a whole path") {
            path = (directory.path() / "victim.txt").generic_string();
        }
        SUBCASE("from the root of the drive") {
            path = "/victim.txt";
        }
        SUBCASE("the export's own folder") {
            path = ".conjure_export/previous/cooked/content.cpak";
        }
        SUBCASE("no path") {
            path = "";
        }
#if CONJURE_PLATFORM_WINDOWS
        SUBCASE("on a drive") {
            path = "C:victim.txt";
        }
        SUBCASE("on a share") {
            path = "//server/share/victim.txt";
        }
        SUBCASE("with a space Windows drops") {
            path = ".. /victim.txt";
        }
#endif
        for (const std::string_view list : {"files", "aside", "emptied", "folders"}) {
            CAPTURE(list);
            export_move move = {};
            if (list == "files") {
                move.files = {{.path = path, .size = victim.size, .writeTime = victim.writeTime}};
            } else {
                (list == "aside" ? move.aside : list == "emptied" ? move.emptied : move.folders) = {path};
            }
            write_moving_state(out, move);
            folder_contents before = contents_of(directory.path());

            const core::result<bool> refused = repair_interrupted_export(out);

            CONJURE_CHECK_ERROR(refused, core::error_code::PERMISSION_DENIED);
            REQUIRE_FALSE(refused.has_value());
            const std::string message = refused.get_error().message();
            CAPTURE(message);
            CHECK(message.find("state.json") != std::string::npos);
            CHECK(message.find("'" + path + "'") != std::string::npos);
            CHECK(message.find("out/.conjure_export/previous', keep them") != std::string::npos);
            // No later export can use that file either, so the message says what to do.
            CHECK(message.find("tries again") == std::string::npos);
            CHECK(message.find("then remove '" + (out / ".conjure_export").generic_string()) != std::string::npos);
            // The look itself makes the lock.
            folder_contents after = contents_of(directory.path());
            before.erase("out/.conjure_export/lock");
            after.erase("out/.conjure_export/lock");
            CHECK(after == before);
        }
    }

    TEST_CASE("repair_interrupted_export - removes what a killed export left, and nothing that is not an export's") {
        const temp_directory directory("engine_export_folder_leftover");
        const std::filesystem::path out = write_earlier(directory);
        const folder_contents before = contents_of(out);
        SUBCASE("a folder without leftovers") {
            CONJURE_REQUIRE_OK(repair_interrupted_export(out));
            CHECK(contents_of(out) == before);
        }
        SUBCASE("killed while it was written") {
            CONJURE_REQUIRE_OK(
              directory.write_text("out/.conjure_export/state.json", R"({"schema":1,"phase":"writing"})")
            );
            CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/new/cooked/content.cpak", "half"));
            const core::result<bool> repaired = repair_interrupted_export(out);
            CONJURE_REQUIRE_OK(repaired);
            CHECK_FALSE(repaired.value());
            CHECK(contents_of(out) == before);
        }
        SUBCASE("killed before it had written its state") {
            CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/lock", ""));
            CONJURE_REQUIRE_OK(repair_interrupted_export(out));
            CHECK(contents_of(out) == before);
        }
        SUBCASE("killed while it removed what the move had put aside: the new export stays") {
            CONJURE_REQUIRE_OK(
              directory.write_text("out/.conjure_export/state.json", R"({"schema":1,"phase":"moved"})")
            );
            CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/previous/cooked/content.cpak", "older"));
            const core::result<bool> repaired = repair_interrupted_export(out);
            CONJURE_REQUIRE_OK(repaired);
            CHECK_FALSE(repaired.value());
            CHECK(contents_of(out) == before);
        }
        SUBCASE("a folder of that name with somebody's files is refused and kept") {
            CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/notes.txt", "mine"));
            CONJURE_CHECK_ERROR(repair_interrupted_export(out), core::error_code::ALREADY_EXISTS);
            CONJURE_CHECK_ERROR(export_folder::create(out), core::error_code::ALREADY_EXISTS);
            CHECK(contents_of(out).at(".conjure_export/notes.txt") == "mine");
        }
        SUBCASE("killed while it removed that, on a drive that had no room for the state") {
            CONJURE_REQUIRE_OK(
              directory.write_text("out/.conjure_export/state.json.ended", R"({"schema":1,"phase":"moving"})")
            );
            CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/previous/cooked/content.cpak", "older"));
            const core::result<bool> repaired = repair_interrupted_export(out);
            CONJURE_REQUIRE_OK(repaired);
            CHECK_FALSE(repaired.value());
            CHECK(contents_of(out) == before);
        }
        SUBCASE("a first export killed while it moved: nothing was put aside, so nothing is said to be back") {
            const log_capture logs = {};
            CONJURE_REQUIRE_OK(directory.write_text("out/shaders/a.dxil", "new shader"));
            write_moving_state(out, {.folders = {"shaders"}, .files = {marked_file(out, "shaders/a.dxil")}});
            const core::result<bool> repaired = repair_interrupted_export(out);
            CONJURE_REQUIRE_OK(repaired);
            CHECK_FALSE(repaired.value());
            CHECK(logs.contains("the unfinished export was removed"));
            CHECK(contents_of(out) == before);
        }
        SUBCASE("files put aside that the state does not name are kept") {
            CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/previous/unnamed.bin", "earlier"));
            write_moving_state(out, {.aside = {"cooked/old.bin"}});
            const core::result<bool> repaired = repair_interrupted_export(out);
            REQUIRE_FALSE(repaired.has_value());
            CHECK(repaired.get_error().message().find("still holds files") != std::string::npos);
            CHECK(contents_of(out).at(".conjure_export/previous/unnamed.bin") == "earlier");
        }
        SUBCASE("a state that cannot be read is refused and kept") {
            CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/state.json", R"({"schema":1,)"));
            CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/previous/cooked/content.cpak", "earlier"));
            const core::result<bool> refused = repair_interrupted_export(out);
            CONJURE_CHECK_ERROR(refused, core::error_code::PARSE_FAILURE);
            REQUIRE_FALSE(refused.has_value());
            CHECK(refused.get_error().message().find("out/.conjure_export/previous', keep them") != std::string::npos);
            CHECK(refused.get_error().message().find("tries again") == std::string::npos);
            CHECK(contents_of(out).at(".conjure_export/previous/cooked/content.cpak") == "earlier");
        }
        SUBCASE("without its state, a folder with files put aside is not said to be free to remove") {
            CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/previous/cooked/content.cpak", "earlier"));
            const core::result<bool> refused = repair_interrupted_export(out);
            CONJURE_CHECK_ERROR(refused, core::error_code::NOT_FOUND);
            REQUIRE_FALSE(refused.has_value());
            const std::string message = refused.get_error().message();
            CAPTURE(message);
            CHECK(message.find("out/.conjure_export/previous' holds files") != std::string::npos);
            CHECK(message.find("remove") == std::string::npos);
            CHECK(contents_of(out).at(".conjure_export/previous/cooked/content.cpak") == "earlier");
        }
        SUBCASE("a state another version wrote is refused and kept") {
            CONJURE_REQUIRE_OK(
              directory.write_text("out/.conjure_export/state.json", R"({"schema":2,"phase":"moving"})")
            );
            CONJURE_CHECK_ERROR(repair_interrupted_export(out), core::error_code::UNSUPPORTED);
            CHECK(std::filesystem::exists(out / ".conjure_export" / "state.json"));
        }
        SUBCASE("the folder of an export that still runs is refused") {
            const core::result<export_folder> running = export_folder::create(out);
            CONJURE_REQUIRE_OK(running);
            CONJURE_CHECK_ERROR(repair_interrupted_export(out), core::error_code::INVALID_STATE);
            CHECK(std::filesystem::is_directory(running.value().output()));
        }
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("export_folder - a file whose name the new export writes in another case is one file") {
        // A Windows volume finds it by either name; the two spellings came from two toolchains' runtime libraries.
        log_capture logs = {};
        const temp_directory directory("engine_export_folder_case");
        const std::filesystem::path out = directory.path() / "out";
        CONJURE_REQUIRE_OK(directory.write_text("out/VCRUNTIME140.dll", "earlier library"));
        CONJURE_REQUIRE_OK(directory.write_text("out/modules/Extras/module.json", "earlier module"));
        const folder_contents before = contents_of(out);
        core::result<export_folder> created = export_folder::create(out);
        CONJURE_REQUIRE_OK(created);
        CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/new/vcruntime140.dll", "new library"));
        CONJURE_REQUIRE_OK(directory.write_text("out/.conjure_export/new/modules/extras/module.json", "new module"));
        const std::vector<std::filesystem::path> earlier = {"VCRUNTIME140.dll", "modules"};
        core::result<export_move> move = created.value().plan_move(earlier);
        CONJURE_REQUIRE_OK(move);
        std::vector<std::string> warnings = {};
        SUBCASE("the move ends") {
            CONJURE_REQUIRE_OK(created.value().move_into_place(move.value(), warnings));
            const folder_contents after = contents_of(out);
            CHECK(after.size() == 4);
            CHECK(after.at("VCRUNTIME140.dll") == "new library");
            CHECK(after.at("modules/Extras/module.json") == "new module");
        }
        SUBCASE("the move fails") {
            move.value().files.push_back({.path = "missing.bin"});
            CHECK_FALSE(created.value().move_into_place(move.value(), warnings).has_value());
            { const export_folder ended = std::move(created).value(); }
            CHECK(contents_of(out) == before);
        }
        SUBCASE("the move was killed at its start and the unfinished export deleted") {
            { const export_folder ended = std::move(created).value(); }
            write_moving_state(out, move.value());
            CONJURE_REQUIRE_OK(repair_interrupted_export(out));
            CHECK(contents_of(out) == before);
        }
    }
#endif

    TEST_CASE("find_file_in_use - finds a file that is open below an entry on Windows, and nothing elsewhere") {
        const temp_directory directory("engine_export_folder_in_use");
        const std::filesystem::path out = write_earlier(directory);
        const std::vector<std::filesystem::path> entries = {"project.json", "cooked", "missing"};
        CHECK_FALSE(find_file_in_use(out, entries).has_value());
        std::ifstream held(out / "cooked" / "old.bin", std::ios::binary);
        REQUIRE(held.is_open());
        const std::optional<std::filesystem::path> found = find_file_in_use(out, entries);
        if constexpr (CONJURE_PLATFORM_WINDOWS != 0) {
            REQUIRE(found.has_value());
            CHECK(*found == out / "cooked" / "old.bin");
        } else {
            CHECK_FALSE(found.has_value());
        }
        // Another entry is not asked about.
        const std::vector<std::filesystem::path> others = {"managed"};
        CHECK_FALSE(find_file_in_use(out, others).has_value());
    }

    TEST_CASE("check_free_space - says how much is missing") {
        const std::filesystem::path folder = "games/mine";
        CONJURE_CHECK_OK(check_free_space(1024, 1024, folder));
        const core::result<void> refused = check_free_space(u64{3} << 30, u64{1} << 30, folder);
        CONJURE_CHECK_ERROR(refused, core::error_code::IO_FAILURE);
        REQUIRE_FALSE(refused.has_value());
        const std::string message = refused.get_error().message();
        CAPTURE(message);
        CHECK(message.find("games/mine") != std::string::npos);
        CHECK(message.find("at least 3") != std::string::npos);
        CHECK(message.find("1.0") < message.find("are free"));
        CHECK(message.find("are missing") != std::string::npos);
    }

    TEST_CASE("size_on_disk - adds up the files of a folder and counts what is missing as nothing") {
        const temp_directory directory("engine_export_folder_size");
        CONJURE_REQUIRE_OK(directory.write_text("tree/a.bin", "12345"));
        CONJURE_REQUIRE_OK(directory.write_text("tree/deep/b.bin", "123"));
        CHECK(size_on_disk(directory.path() / "tree") == 8);
        CHECK(size_on_disk(directory.path() / "tree" / "a.bin") == 5);
        CHECK(size_on_disk(directory.path() / "missing") == 0);
    }
}
