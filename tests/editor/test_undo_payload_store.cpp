#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/file_lock.h"
#include "conjure/core/log.h"
#include "conjure/core/process.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/editor_error.h"
#include "editor/core/undo_payload_store.h"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// undo_payload_store.h: the files undo keeps on disk, moved in and out, what is rescued and what is deleted, and the
// folders of sessions that are gone.

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr std::string_view STONE = "assets://props/stone.bin";

    std::vector<std::byte> bytes_of(std::string_view text) {
        const std::span<const std::byte> bytes = std::as_bytes(std::span(text.data(), text.size()));
        return std::vector<std::byte>(bytes.begin(), bytes.end());
    }

    std::string text_of(const std::filesystem::path &file) {
        std::ifstream stream(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    std::filesystem::path undo_root(const std::filesystem::path &project) {
        return project / ".conjure" / "undo";
    }

    /// <summary>
    /// The files the store keeps in the project's undo folder, the lock files apart.
    /// </summary>
    std::vector<std::filesystem::path> undo_files(const std::filesystem::path &project) {
        std::vector<std::filesystem::path> files = {};
        if (!std::filesystem::exists(undo_root(project))) {
            return files;
        }
        for (const auto &entry : std::filesystem::recursive_directory_iterator(undo_root(project))) {
            if (entry.path().extension() == ".tmp") {
                files.push_back(entry.path());
            }
        }
        return files;
    }

    std::filesystem::path recovered_file(const std::filesystem::path &project, std::string_view name) {
        return project / ".conjure" / "recovered" / std::filesystem::path(name);
    }

    bool is_io_error(const core::error &failure) {
        return failure.is(protocol_error_code::IO_ERROR);
    }
}

TEST_SUITE("editor/undo_payload_store") {

    TEST_CASE("undo_payload_store - a stored file is found by its name and leaves the folder with its last handle") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        CHECK_FALSE(payload->stored());
        CHECK(payload->byte_size() == 0);
        CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("the old bytes")));
        CHECK(payload->stored());
        CHECK(payload->byte_size() == 13);
        REQUIRE(undo_files(project.path()).size() == 1);
        CHECK(undo_files(project.path()).front().filename() == payload->name());
        CHECK(text_of(undo_files(project.path()).front()) == "the old bytes");
        const std::string name(payload->name());
        CHECK(store.find(name) == payload);
        CHECK(store.find("../" + name) == nullptr);
        CHECK(store.find("") == nullptr);
        payload.reset();
        CHECK(store.find(name) == nullptr);
        CHECK(undo_files(project.path()).empty());
    }

    TEST_CASE("undo_payload - a file nobody deleted is moved to the recovered folder under its own name") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        const testing::log_capture logs = {};
        for (const std::string_view contents : {"first", "second", "third"}) {
            const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
            CONJURE_REQUIRE_OK(store.store(*payload, bytes_of(contents)));
        }
        CHECK(undo_files(project.path()).empty());
        CHECK(text_of(recovered_file(project.path(), "stone.bin")) == "first");
        CHECK(text_of(recovered_file(project.path(), "stone (2).bin")) == "second");
        CHECK(text_of(recovered_file(project.path(), "stone (3).bin")) == "third");
        CHECK(logs.count(core::log_level::WARN) == 3);
        CHECK(logs.contains(core::log_level::WARN, "'.conjure/recovered/stone (2).bin'"));
    }

    TEST_CASE("undo_payload - only an act of its own deletes the file") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        const testing::log_capture logs = {};
        std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("stone")));
        SUBCASE("discard at once") {
            payload->discard();
            CHECK_FALSE(payload->stored());
        }
        SUBCASE("expire with the last handle") {
            payload->expire();
            CHECK(payload->stored());
            CHECK(undo_files(project.path()).size() == 1);
            payload.reset();
        }
        CHECK(undo_files(project.path()).empty());
        CHECK_FALSE(std::filesystem::exists(project.path() / ".conjure" / "recovered"));
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("undo_payload - a file another program changed is rescued as it is now") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("stone")));
        std::ofstream(undo_files(project.path()).front(), std::ios::binary) << "longer than it was";
        CHECK(store.state_of(*payload) == undo_file_state::CHANGED);
        payload.reset();
        CHECK(text_of(recovered_file(project.path(), "stone.bin")) == "longer than it was");
    }

    TEST_CASE("undo_payload - a second file for the same payload rescues the first") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::COPY, STONE);
        CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("first")));
        CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("second")));
        REQUIRE(undo_files(project.path()).size() == 1);
        CHECK(text_of(undo_files(project.path()).front()) == "second");
        CHECK(text_of(recovered_file(project.path(), "stone.bin")) == "first");
    }

    TEST_CASE("undo_move_scope - one WARN names what was rescued within it") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        const testing::log_capture logs = {};
        {
            const undo_move_scope outer(store);
            for (u32 index = 0; index < 7; ++index) {
                const undo_move_scope inner(store);
                const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
                CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("stone")));
            }
            CHECK(logs.count(core::log_level::WARN) == 0);
        }
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "7 files"));
        CHECK(logs.contains(core::log_level::WARN, "and 2 more"));
    }

    TEST_CASE("undo_payload_store - closing deletes the files, those of a payload that lives longer too") {
        const testing::temp_directory project("undo");
        std::shared_ptr<undo_payload> payload = {};
        {
            undo_payload_store store(project.path());
            payload = store.reserve(undo_payload_use::UNDO, STONE);
            CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("stone")));
        }
        CHECK(std::filesystem::is_empty(undo_root(project.path())));
        payload.reset();
        CHECK_FALSE(std::filesystem::exists(project.path() / ".conjure" / "recovered"));
    }

    TEST_CASE("undo_payload_store - a file that cannot be rescued stays, and a later start rescues it") {
        const testing::temp_directory project("undo");
        // A file where the folder belongs.
        (void) project.write_file(".conjure/recovered", "in the way");
        const testing::log_capture logs = {};
        {
            undo_payload_store store(project.path());
            std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
            CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("stone")));
            payload.reset();
            CHECK(undo_files(project.path()).size() == 1);
            CHECK(logs.contains(core::log_level::WARN, "could not move its file"));
        }
        REQUIRE(undo_files(project.path()).size() == 1);
        // The next start is another process: give the folder the name one that is gone had.
        const std::filesystem::path left = undo_files(project.path()).front().parent_path();
        std::filesystem::rename(left, undo_root(project.path()) / "s1-0badf00d");
        REQUIRE(std::filesystem::remove(project.path() / ".conjure" / "recovered"));
        const undo_payload_store next(project.path());
        CHECK(text_of(recovered_file(project.path(), "stone.bin")) == "stone");
        CHECK(std::filesystem::is_empty(undo_root(project.path())));
        CHECK(logs.contains(core::log_level::WARN, "'.conjure/recovered/stone.bin'"));
    }

    TEST_CASE("undo_payload_store - the state folder is one git leaves out, unless it says otherwise") {
        const testing::temp_directory project("undo");
        const std::filesystem::path ignore = project.path() / ".conjure" / ".gitignore";
        std::string expected = "*\n";
        SUBCASE("a new folder") {
        }
        SUBCASE("a folder the cache made") {
            std::filesystem::create_directories(project.path() / ".conjure" / "cache");
        }
        SUBCASE("a file of the user's own") {
            expected = "/cache/\n";
            (void) project.write_file(".conjure/.gitignore", expected);
        }
        CONJURE_REQUIRE_OK(make_state_folder(project.path()));
        CHECK(text_of(ignore) == expected);
        CONJURE_REQUIRE_OK(make_state_folder(project.path()));
        CHECK(text_of(ignore) == expected);
    }

    TEST_CASE("undo_payload_store - a deleted folder is made again, and a deleted lock file too") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> first = store.reserve(undo_payload_use::UNDO, STONE);
        CONJURE_REQUIRE_OK(store.store(*first, bytes_of("first")));
        const std::filesystem::path folder = undo_files(project.path()).front().parent_path();
        std::error_code error = {};
        SUBCASE("the folder") {
            std::filesystem::remove_all(folder, error);
        }
        SUBCASE("the lock file") {
            std::filesystem::remove(folder / "session.lock", error);
        }
        if (error) {
            return;     // Windows does not let anybody delete a lock file that is held
        }
        const std::shared_ptr<undo_payload> second = store.reserve(undo_payload_use::UNDO, STONE);
        CONJURE_REQUIRE_OK(store.store(*second, bytes_of("second")));
        const std::vector<std::filesystem::path> files = undo_files(project.path());
        REQUIRE_FALSE(files.empty());
        CHECK(text_of(files.back()) == "second");
        CHECK(std::filesystem::exists(files.back().parent_path() / "session.lock"));
    }

    TEST_CASE("undo_payload_store - state_of tells a file that is gone from a drive that does not answer") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        CHECK(store.state_of(*payload) == undo_file_state::GONE);
        CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("stone")));
        CHECK(store.state_of(*payload) == undo_file_state::INTACT);
        SUBCASE("gone") {
            REQUIRE(std::filesystem::remove(undo_files(project.path()).front()));
            CHECK(store.state_of(*payload) == undo_file_state::GONE);
        }
        SUBCASE("the folder is away") {
            // What an unplugged drive looks like: nothing on it is found, the session's folder neither.
            std::error_code error = {};
            const std::filesystem::path away = project.path() / ".conjure" / "away";
            std::filesystem::rename(undo_root(project.path()), away, error);
            if (error) {
                return;     // Windows does not let anybody rename a folder with an open file in it
            }
            CHECK(store.state_of(*payload) == undo_file_state::UNREACHABLE);
            std::filesystem::rename(away, undo_root(project.path()));
            CHECK(store.state_of(*payload) == undo_file_state::INTACT);
        }
    }

    TEST_CASE("undo_payload_store - a file given back is known again without reading it until something changes it") {
        const testing::temp_directory project("undo");
        (void) project.write_file("assets/stone.bin", "stone");
        const std::filesystem::path stone = project.path() / "assets" / "stone.bin";
        const core::vfs::native_file_system files(project.path() / "assets");
        core::vfs::native_file_system writable(project.path() / "assets");
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        const auto is_same = [&](bool strict) {
            const core::result<bool> same = is_placed_file(*payload, files, "stone.bin", strict);
            CONJURE_REQUIRE_OK(same);
            return same.value();
        };
        CHECK_FALSE(is_same(false));
        CONJURE_REQUIRE_OK(store.take(*payload, writable, "stone.bin"));
        CHECK_FALSE(is_same(false));
        CONJURE_REQUIRE_OK(store.give_back(*payload, writable, "stone.bin"));
        CHECK(is_same(false));
        CHECK(is_same(true));
        std::filesystem::last_write_time(stone, std::filesystem::last_write_time(stone) - std::chrono::hours(1));
        CHECK_FALSE(is_same(false));
        CHECK_FALSE(is_same(true));
    }

    TEST_CASE("undo_payload_store - nothing is created before the first file, and the folder goes with the store") {
        const testing::temp_directory project("undo");
        {
            undo_payload_store store(project.path());
            CHECK(store.available());
            const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::REDO, STONE);
            CHECK_FALSE(std::filesystem::exists(project.path() / ".conjure"));
            CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("x")));
            CHECK_FALSE(std::filesystem::is_empty(undo_root(project.path())));
        }
        CHECK(std::filesystem::is_empty(undo_root(project.path())));
    }

    TEST_CASE("undo_payload_store - a file is moved in and moved back, never copied, and again") {
        const testing::temp_directory project("undo");
        const std::filesystem::path assets = project.path() / "assets";
        (void) project.write_file("assets/art/stone.bin", "stone");
        core::vfs::native_file_system files(assets);
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::REDO, STONE);
        for (int round = 0; round < 2; ++round) {
            const core::result<bool> moved = store.take(*payload, files, "art/stone.bin");
            CONJURE_REQUIRE_OK(moved);
            CHECK(moved.value());
            CHECK_FALSE(std::filesystem::exists(assets / "art" / "stone.bin"));
            CHECK(payload->byte_size() == 5);
            // The folder it came from may be gone by the time it returns.
            REQUIRE(std::filesystem::remove(assets / "art"));
            CONJURE_REQUIRE_OK(store.give_back(*payload, files, "art/stone.bin"));
            CHECK(text_of(assets / "art" / "stone.bin") == "stone");
            CHECK_FALSE(payload->stored());
            CHECK(payload->byte_size() == 0);
            CHECK(undo_files(project.path()).empty());
        }
    }

    TEST_CASE("undo_payload_store - give_back replaces nothing, and the file stays in the undo folder") {
        const testing::temp_directory project("undo");
        (void) project.write_file("assets/stone.bin", "stone");
        core::vfs::native_file_system files(project.path() / "assets");
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        CONJURE_REQUIRE_OK(store.take(*payload, files, "stone.bin"));
        (void) project.write_file("assets/stone.bin", "somebody else's");
        const core::result<void> refused = store.give_back(*payload, files, "stone.bin");
        REQUIRE_FALSE(refused.has_value());
        CHECK(is_io_error(refused.get_error()));
        CHECK(text_of(project.path() / "assets" / "stone.bin") == "somebody else's");
        CHECK(payload->stored());
        CHECK(undo_files(project.path()).size() == 1);
        // Nor does the copy that stood in for the move stay beside it.
        CHECK(std::distance(
          std::filesystem::directory_iterator(project.path() / "assets"),
          std::filesystem::directory_iterator()
        ) == 1);
    }

    TEST_CASE("undo_payload_store - a COPY payload keeps its file through give_back and take") {
        const testing::temp_directory project("undo");
        (void) project.write_file("assets/stone.bin", "stone");
        core::vfs::native_file_system files(project.path() / "assets");
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::COPY, STONE);
        CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("first")));
        CONJURE_REQUIRE_OK(store.give_back(*payload, files, "back.bin"));
        CHECK(text_of(project.path() / "assets" / "back.bin") == "first");
        CHECK(payload->stored());
        const core::result<bool> moved = store.take(*payload, files, "stone.bin");
        CONJURE_REQUIRE_OK(moved);
        CHECK_FALSE(moved.value());
        CHECK(std::filesystem::exists(project.path() / "assets" / "stone.bin"));
        CHECK(text_of(undo_files(project.path()).front()) == "first");
    }

    TEST_CASE("undo_payload_store - a small file is remembered: given back without its file, and never over another") {
        const testing::temp_directory project("undo");
        (void) project.write_file("assets/taken.bin", "somebody else's");
        core::vfs::native_file_system files(project.path() / "assets");
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::REDO, STONE);
        CHECK_FALSE(payload->holds_contents());
        store.remember(payload, bytes_of("stone"));
        CHECK(payload->holds_contents());
        CHECK(store.is_intact(*payload));
        CHECK_FALSE(payload->stored());
        CHECK(payload->byte_size() == 0);
        CHECK(undo_files(project.path()).empty());
        CHECK_FALSE(store.give_back(*payload, files, "taken.bin").has_value());
        CHECK(text_of(project.path() / "assets" / "taken.bin") == "somebody else's");
        CONJURE_REQUIRE_OK(store.give_back(*payload, files, "stone.bin"));
        CHECK(text_of(project.path() / "assets" / "stone.bin") == "stone");
        CHECK(payload->holds_contents());
        const std::shared_ptr<undo_payload> large = store.reserve(undo_payload_use::REDO, STONE);
        store.remember(large, std::vector<std::byte>(undo_payload_store::REMEMBERED_FILE_LIMIT + 1));
        CHECK_FALSE(large->holds_contents());
    }

    TEST_CASE("undo_payload_store - only the files remembered last stay in memory") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        usize fileBytes = 0;
        usize stay = 0;
        SUBCASE("by their bytes") {
            fileBytes = undo_payload_store::REMEMBERED_FILE_LIMIT;
            stay = undo_payload_store::REMEMBERED_LIMIT / undo_payload_store::REMEMBERED_FILE_LIMIT;
        }
        SUBCASE("by their number") {
            fileBytes = 1;
            stay = undo_payload_store::REMEMBERED_COUNT;
        }
        std::vector<std::shared_ptr<undo_payload>> payloads = {};
        for (usize index = 0; index < stay + 2; ++index) {
            payloads.push_back(store.reserve(undo_payload_use::REDO, STONE));
            store.remember(payloads.back(), std::vector<std::byte>(fileBytes));
        }
        CHECK_FALSE(payloads[0]->holds_contents());
        CHECK_FALSE(payloads[1]->holds_contents());
        CHECK(payloads[2]->holds_contents());
        CHECK(payloads.back()->holds_contents());
        for (const std::shared_ptr<undo_payload> &payload : payloads) {
            CHECK(store.find(payload->name()) == payload);
        }
    }

    TEST_CASE("undo_payload_store - files of a file system that is no folder on disk are copied both ways") {
        const testing::temp_directory project("undo");
        core::vfs::memory_file_system files = {};
        CONJURE_REQUIRE_OK(files.write_file("stone.bin", bytes_of("stone")));
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        const core::result<bool> moved = store.take(*payload, files, "stone.bin");
        CONJURE_REQUIRE_OK(moved);
        CHECK_FALSE(moved.value());
        CHECK(files.exists("stone.bin"));
        CONJURE_REQUIRE_OK(files.remove("stone.bin"));
        CONJURE_REQUIRE_OK(store.give_back(*payload, files, "stone.bin"));
        CHECK(files.exists("stone.bin"));
        CHECK_FALSE(payload->stored());
        CHECK(undo_files(project.path()).empty());
    }

    TEST_CASE("undo_payload_store - the sweep removes a session that is gone and nothing else") {
        const testing::temp_directory project("undo");
        const std::filesystem::path root = undo_root(project.path());
        (void) project.write_file(".conjure/undo/s1-0badf00d/session.lock", "");
        (void) project.write_file(".conjure/undo/s1-0badf00d/0000000000000001.tmp", "left");
        (void) project.write_file(".conjure/undo/s1-0badf00e/session.lock", "");
        (void) project.write_file(".conjure/undo/s1-0badf00f/0000000000000001.tmp", "no lock file");
        (void) project.write_file(".conjure/undo/s1-0BADF00D0/session.lock", "");
        (void) project.write_file(".conjure/undo/notes/session.lock", "");
        (void) project.write_file(".conjure/undo/s1-0badf010", "a file");
        std::filesystem::create_directory(root / "s1-0badf011");
        const std::string own = std::format("s{}-0badf012", core::current_process_id());
        (void) project.write_file(".conjure/undo/" + own + "/session.lock", "");
        const core::result<core::file_lock> held = core::file_lock::try_acquire(
          root / "s1-0badf00e" / "session.lock",
          core::file_lock_open::EXISTING
        );
        CONJURE_REQUIRE_OK(held);
        REQUIRE(held.value().held());
        const testing::log_capture logs = {};
        const undo_payload_store store(project.path());
        CHECK_FALSE(std::filesystem::exists(root / "s1-0badf00d"));
        CHECK(logs.contains(core::log_level::INFO, "s1-0badf00d"));
        CHECK_FALSE(std::filesystem::exists(project.path() / ".conjure" / "recovered"));
        CHECK(std::filesystem::exists(root / "s1-0badf00e"));
        CHECK(std::filesystem::exists(root / "s1-0badf00f" / "0000000000000001.tmp"));
        CHECK(std::filesystem::exists(root / "s1-0BADF00D0"));
        CHECK(std::filesystem::exists(root / "notes"));
        CHECK(std::filesystem::exists(root / "s1-0badf010"));
        CHECK_FALSE(std::filesystem::exists(root / "s1-0badf011"));
        CHECK(std::filesystem::exists(root / own));
    }

    TEST_CASE("undo_payload_store - the sweep rescues what a session was moving when it ended") {
        const testing::temp_directory project("undo");
        (void) project.write_file(".conjure/undo/s1-0badf00d/session.lock", "");
        (void) project.write_file(".conjure/undo/s1-0badf00d/0000000000000001.tmp", "moving");
        (void) project.write_file(".conjure/undo/s1-0badf00d/0000000000000002.tmp", "history");
        (void) project.write_file(".conjure/undo/s1-0badf00d/0000000000000003.tmp", "outside");
        // A note may come with a project from anywhere: a name in it leads to no other folder.
        (void) project.write_file(
          ".conjure/undo/s1-0badf00d/moving.txt",
          "0000000000000001.tmp\tstone.bin\n../../../project.json\tevil.bin\n0000000000000003.tmp\t../../out.bin\n"
        );
        (void) project.write_file("project.json", "{}");
        const testing::log_capture logs = {};
        const undo_payload_store store(project.path());
        CHECK_FALSE(std::filesystem::exists(undo_root(project.path()) / "s1-0badf00d"));
        CHECK(text_of(recovered_file(project.path(), "stone.bin")) == "moving");
        CHECK(text_of(recovered_file(project.path(), "out.bin")) == "outside");
        CHECK(std::distance(
          std::filesystem::directory_iterator(project.path() / ".conjure" / "recovered"),
          std::filesystem::directory_iterator()
        ) == 2);
        CHECK(text_of(project.path() / "project.json") == "{}");
        CHECK(logs.contains(core::log_level::WARN, "'.conjure/recovered/stone.bin'"));
    }

    TEST_CASE("undo_payload_store - without a project nothing is available") {
        undo_payload_store store({});
        CHECK_FALSE(store.available());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        const core::result<void> stored = store.store(*payload, bytes_of("x"));
        REQUIRE_FALSE(stored.has_value());
        CHECK(is_io_error(stored.get_error()));
        CHECK_FALSE(payload->stored());
    }

    TEST_CASE("undo_payload_store - a file that changed its size or is gone is an IO_ERROR") {
        const testing::temp_directory project("undo");
        std::filesystem::create_directory(project.path() / "assets");
        core::vfs::native_file_system files(project.path() / "assets");
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        CHECK(is_io_error(store.give_back(*payload, files, "stone.bin").get_error()));
        CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("stone")));
        const std::filesystem::path kept = undo_files(project.path()).front();
        SUBCASE("another size") {
            std::ofstream(kept, std::ios::binary) << "ston";
        }
        SUBCASE("gone") {
            REQUIRE(std::filesystem::remove(kept));
        }
        const core::result<void> given = store.give_back(*payload, files, "stone.bin");
        REQUIRE_FALSE(given.has_value());
        CHECK(is_io_error(given.get_error()));
        CHECK_FALSE(std::filesystem::exists(project.path() / "assets" / "stone.bin"));
    }

    TEST_CASE("undo_payload_store - a folder that cannot be made is an IO_ERROR, and the next file tries again") {
        const testing::temp_directory project("undo");
        // A file where the folder belongs.
        (void) project.write_file(".conjure/undo", "in the way");
        (void) project.write_file("assets/stone.bin", "stone");
        core::vfs::native_file_system files(project.path() / "assets");
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        const core::result<bool> refused = store.take(*payload, files, "stone.bin");
        REQUIRE_FALSE(refused.has_value());
        CHECK(is_io_error(refused.get_error()));
        CHECK(refused.get_error().message().find("undo") != std::string_view::npos);
        CHECK(text_of(project.path() / "assets" / "stone.bin") == "stone");
        REQUIRE(std::filesystem::remove(undo_root(project.path())));
        const core::result<bool> moved = store.take(*payload, files, "stone.bin");
        CONJURE_REQUIRE_OK(moved);
        CHECK(moved.value());
    }
}
