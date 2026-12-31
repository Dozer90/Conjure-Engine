#include "conjure/testing/doctest.h"
#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/file_lock.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/editor_error.h"
#include "editor/core/undo_payload_store.h"

#include <algorithm>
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
    /// The files the store keeps in the project's undo folder: those of its payloads, and those it could not rescue.
    /// </summary>
    std::vector<std::filesystem::path> undo_files(const std::filesystem::path &project) {
        std::vector<std::filesystem::path> files = {};
        if (!std::filesystem::exists(undo_root(project))) {
            return files;
        }
        for (const auto &entry : std::filesystem::recursive_directory_iterator(undo_root(project))) {
            const bool isStuck = entry.path().filename().string().starts_with("kept-");
            if (entry.path().extension() == ".tmp" || isStuck) {
                files.push_back(entry.path());
            }
        }
        return files;
    }

    /// <summary>
    /// Gives the folder of a session that has ended the name of one of another process: the next start is one. No
    /// system gives a process the number 2147483647 (2^31 - 1), so nothing with it runs.
    /// </summary>
    std::filesystem::path rename_session(const std::filesystem::path &project, const std::filesystem::path &session) {
        const std::filesystem::path other = undo_root(project) / "s2147483647-0badf00d";
        std::filesystem::rename(session, other);
        return other;
    }

    /// <summary>
    /// A file system in memory whose stat can fail, as on a drive that stops answering.
    /// </summary>
    class failing_file_system final : public core::vfs::file_system {
        private:
            core::vfs::memory_file_system mFiles = {};
            bool mFailing = false;

        public:
            void set_failing(bool failing) noexcept {
                mFailing = failing;
            }

            [[nodiscard]] core::result<std::vector<std::byte>> read_file(std::string_view path) override {
                return mFiles.read_file(path);
            }

            [[nodiscard]] core::result<void> write_file(
              std::string_view path,
              std::span<const std::byte> data
            ) override {
                return mFiles.write_file(path, data);
            }

            [[nodiscard]] core::result<void> write_file_atomic(
              std::string_view path,
              std::span<const std::byte> data
            ) override {
                return mFiles.write_file_atomic(path, data);
            }

            [[nodiscard]] core::result<core::vfs::file_stat> stat(std::string_view path) override {
                if (mFailing) {
                    return core::make_error(core::error_code::IO_FAILURE, "the drive does not answer");
                }
                return mFiles.stat(path);
            }

            [[nodiscard]] core::result<void> enumerate(
              std::string_view directory,
              core::vfs::enumerate_flags flags,
              const core::vfs::enumerate_callback &callback
            ) override {
                return mFiles.enumerate(directory, flags, callback);
            }

            [[nodiscard]] core::result<void> rename(std::string_view from, std::string_view to) override {
                return mFiles.rename(from, to);
            }

            [[nodiscard]] core::result<void> remove(std::string_view path) override {
                return mFiles.remove(path);
            }

            [[nodiscard]] core::result<void> create_directories(std::string_view path) override {
                return mFiles.create_directories(path);
            }

            [[nodiscard]] core::result<std::unique_ptr<core::vfs::file>> open_read(std::string_view path) override {
                return mFiles.open_read(path);
            }
    };

    std::filesystem::path recovered_file(const std::filesystem::path &project, std::string_view name) {
        return project / ".conjure" / "recovered" / std::filesystem::path(name);
    }

    bool is_io_error(const core::error &failure) {
        return failure.is(protocol_error_code::IO_ERROR);
    }
}

TEST_SUITE("editor/undo_payload_store") {

    TEST_CASE("undo_payload_store - checking folder creation removes only the empty directory it created") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        CONJURE_REQUIRE_OK(store.prepare());
        const auto session = std::filesystem::directory_iterator(undo_root(project.path()));
        REQUIRE(session != std::filesystem::directory_iterator());
        const auto probe = session->path() / "check.tmp";
        REQUIRE(std::filesystem::create_directory(probe));
        CHECK_FALSE(store.prepare_folder().has_value());
        CHECK(std::filesystem::is_directory(probe));
        REQUIRE(std::filesystem::remove(probe));
        CONJURE_REQUIRE_OK(store.prepare_folder());
        CHECK_FALSE(std::filesystem::exists(probe));
        CHECK(undo_files(project.path()).empty());
    }

    TEST_CASE("undo_payload_store - a single folder slot moves both ways and expires as a whole") {
        const testing::temp_directory project("undo_tree");
        undo_payload_store store(project.path());
        const auto payload = store.reserve(undo_payload_use::UNDO, "assets://box");
        CONJURE_REQUIRE_OK(project.write_text("assets/box/nested/item", "first"));
        CONJURE_REQUIRE_OK(store.check_folder("assets/box"));
        CHECK_FALSE(std::filesystem::exists(project.file(".conjure/undo")));
        CONJURE_REQUIRE_OK(store.move_folder(*payload, "assets/box", 5, false));
        CHECK(payload->stored());
        CHECK(payload->byte_size() == 5);
        CHECK_FALSE(std::filesystem::exists(project.file("assets/box")));
        CONJURE_REQUIRE_OK(project.write_text("assets/box", "occupied"));
        CHECK_FALSE(store.move_folder(*payload, "assets/box", 5, true).has_value());
        CHECK(payload->stored());
        CHECK(text_of(project.file("assets/box")) == "occupied");
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(project.file("assets/box"), error));
        CONJURE_REQUIRE_OK(store.move_folder(*payload, "assets/box", 5, true));
        CHECK_FALSE(payload->stored());
        CHECK(payload->byte_size() == 0);
        CHECK(text_of(project.file("assets/box/nested/item")) == "first");
        CONJURE_REQUIRE_OK(store.move_folder(*payload, "assets/box", 5, false));
        const auto slots = undo_files(project.path());
        REQUIRE(slots.size() == 1);
        const auto kept = slots.front();
        CHECK(text_of(kept.parent_path() / "moving.txt").find(payload->name()) != std::string::npos);
        payload->discard();
        CHECK_FALSE(std::filesystem::exists(kept));
    }

    TEST_CASE("undo_payload_store - a folder notes its slot both ways until the command ends") {
        const testing::temp_directory project("folder_restore");
        const testing::temp_directory outside("unrelated");
        undo_payload_store store(project.path());
        const auto payload = store.reserve(undo_payload_use::UNDO, "assets://box");
        CONJURE_REQUIRE_OK(project.write_text("assets/box/item", "kept"));
        {
            const undo_move_scope scope(store);
            CONJURE_REQUIRE_OK(store.move_folder(*payload, "assets/box", 4, false));
            const auto taken = undo_files(project.path());
            REQUIRE(taken.size() == 1);
            CHECK(text_of(taken.front().parent_path() / "moving.txt").find(payload->name()) != std::string::npos);
        }
        const auto files = undo_files(project.path());
        REQUIRE(files.size() == 1);
        const auto note = files.front().parent_path() / "moving.txt";
        CHECK_FALSE(std::filesystem::exists(note));
        SUBCASE("a redirected note refuses the restore") {
            const auto made = testing::link_folder(outside.path(), note);
            REQUIRE_MESSAGE(made.empty(), made);
            CHECK_FALSE(store.move_folder(*payload, "assets/box", 4, true).has_value());
            CHECK(text_of(files.front() / "item") == "kept");
            CHECK_FALSE(std::filesystem::exists(project.file("assets/box")));
            CHECK(std::filesystem::is_empty(outside.path()));
            CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(note));
        }
        SUBCASE("the session stays available") {}
        {
            const undo_move_scope scope(store);
            CONJURE_REQUIRE_OK(store.move_folder(*payload, "assets/box", 4, true));
            CHECK(text_of(note).find(payload->name()) != std::string::npos);
        }
        CHECK_FALSE(std::filesystem::exists(note));
        CHECK(text_of(project.file("assets/box/item")) == "kept");
    }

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

    TEST_CASE("undo_payload_store - a kept file is read where it is, and a lost or changed one is an error (#395)") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::COPY, STONE);
        CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("the old bytes")));
        const core::result<std::vector<std::byte>> read = store.read(*payload, STONE);
        CONJURE_REQUIRE_OK(read);
        CHECK(read.value() == bytes_of("the old bytes"));
        // Reading leaves the file with the store.
        REQUIRE(undo_files(project.path()).size() == 1);
        CHECK(payload->stored());

        const std::filesystem::path file = undo_files(project.path()).front();
        SUBCASE("another program changed it") {
            {
                std::ofstream changed(file, std::ios::binary | std::ios::trunc);
                changed << "other bytes, and more of them";
            }
            const core::result<std::vector<std::byte>> refused = store.read(*payload, STONE);
            REQUIRE_FALSE(refused.has_value());
            CHECK(std::string(refused.get_error().message()).find(STONE) != std::string::npos);
        }
        SUBCASE("it is gone") {
            std::filesystem::remove(file);
            const core::result<std::vector<std::byte>> refused = store.read(*payload, STONE);
            REQUIRE_FALSE(refused.has_value());
            CHECK(std::string(refused.get_error().message()).find(STONE) != std::string::npos);
        }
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

    TEST_CASE("undo_payload_store - an undo route redirected before startup stays untouched with one warning") {
        const testing::temp_directory project("undo");
        const testing::temp_directory outside("other");
        constexpr std::string_view NAME = "s2147483647-0badf00d";
        auto link = undo_root(project.path());
        std::string path = std::string(NAME);
        bool symbolic = false;
        SUBCASE("project state folder") {
            link = link.parent_path();
            path = "undo/" + path;
        }
        SUBCASE("undo root") {}
        SUBCASE("session") {
            link /= NAME;
            path.clear();
        }
        SUBCASE("explicit directory symbolic link when available") {
            symbolic = true;
        }
        const auto file = path.empty() ? std::string("sentinel") : path + "/sentinel";
        const auto lock = path.empty() ? std::string("session.lock") : path + "/session.lock";
        CONJURE_REQUIRE_OK(outside.write_text(file, "unrelated"));
        CONJURE_REQUIRE_OK(outside.write_text(lock, ""));
        std::error_code error = {};
        std::filesystem::create_directories(link.parent_path(), error);
        REQUIRE_FALSE(error);
        if (symbolic) {
            std::filesystem::create_directory_symlink(outside.path(), link, error);
            if (error && CONJURE_PLATFORM_WINDOWS != 0) {
                MESSAGE("Directory symlinks require Windows developer mode or privilege. Checking a junction instead.");
                symbolic = false;
            } else {
                REQUIRE_FALSE(error);
            }
        }
        if (!symbolic) {
            const auto made = testing::link_folder(outside.path(), link);
            REQUIRE_MESSAGE(made.empty(), made);
        }
        const testing::log_capture logs = {};
        {
            undo_payload_store store(project.path());
            if (link == undo_root(project.path()) || link == project.file(".conjure")) {
                CHECK_FALSE(store.prepare().has_value());
            }
        }
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "undo"));
        CHECK(text_of(outside.file(file)) == "unrelated");
        CHECK(std::filesystem::exists(outside.file(lock)));
        const auto kind = core::vfs::native_kind_of(link);
        CONJURE_REQUIRE_OK(kind);
        CHECK(kind.value() == core::vfs::native_entry_kind::LINK);
        CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(link));
    }

    TEST_CASE("undo_payload_store - a refused rescue is retried on close when the route returns") {
        const testing::temp_directory project("undo");
        const testing::temp_directory outside("other");
        CONJURE_REQUIRE_OK(outside.write_text("private", "unrelated"));
        const testing::log_capture logs = {};
        {
            undo_payload_store store(project.path());
            auto payload = store.reserve(undo_payload_use::UNDO, STONE);
            CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("only copy")));
            const auto kept = undo_files(project.path());
            REQUIRE(kept.size() == 1);
            // A redirected note blocks the session even on Windows, where a lock can prevent a folder rename.
            const auto note = kept.front().parent_path() / "moving.txt";
            const auto made = testing::link_folder(outside.path(), note);
            REQUIRE_MESSAGE(made.empty(), made);
            payload.reset();
            CHECK(logs.contains(core::log_level::WARN, "before you open the project again"));
            CHECK(text_of(kept.front()) == "only copy");
            CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(note));
        }
        CHECK(text_of(recovered_file(project.path(), "stone.bin")) == "only copy");
        CHECK(text_of(outside.file("private")) == "unrelated");
    }

    TEST_CASE("undo_payload_store - a refused rescue names the only copy through close or a later edit") {
        const testing::temp_directory project("undo");
        const testing::temp_directory outside("unrelated");
        CONJURE_REQUIRE_OK(outside.write_text("private", "not ours"));
        const testing::log_capture logs = {};
        std::filesystem::path kept = {};
        std::filesystem::path note = {};
        bool away = false;
        SUBCASE("route stays away until close") {
            away = true;
        }
        SUBCASE("one command after the route comes back") {}
        {
            undo_payload_store store(project.path());
            auto payload = store.reserve(undo_payload_use::UNDO, STONE);
            CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("irreplaceable")));
            const auto files = undo_files(project.path());
            REQUIRE(files.size() == 1);
            kept = files.front();
            note = kept.parent_path() / "moving.txt";
            const auto made = testing::link_folder(outside.path(), note);
            REQUIRE_MESSAGE(made.empty(), made);
            payload.reset();
            CHECK(logs.contains(core::log_level::WARN, STONE));
            CHECK(logs.contains(core::log_level::WARN, kept.filename().string()));
            CHECK(text_of(kept) == "irreplaceable");
            if (!away) {
                CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(note));
                {
                    const undo_move_scope scope(store);
                }
                CHECK(text_of(note) == kept.filename().string() + "\tstone.bin\n");
            }
        }
        if (away) {
            CHECK(logs.contains(core::log_level::WARN, "Closing leaves"));
            CHECK(text_of(kept) == "irreplaceable");
            CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(note));
        } else {
            CHECK(text_of(recovered_file(project.path(), "stone.bin")) == "irreplaceable");
        }
        CHECK(text_of(outside.file("private")) == "not ours");
    }

    TEST_CASE("undo_payload_store - every stuck file is protected if recovered becomes a link before close") {
        const testing::temp_directory project("undo");
        const testing::temp_directory outside("unrelated");
        CONJURE_REQUIRE_OK(outside.write_text("private", "not ours"));
        const auto recovery = project.file(".conjure/recovered");
        const testing::log_capture logs = {};
        {
            undo_payload_store store(project.path());
            auto first = store.reserve(undo_payload_use::UNDO, STONE);
            auto second = store.reserve(undo_payload_use::UNDO, "assets://leaf.bin");
            CONJURE_REQUIRE_OK(store.store(*first, bytes_of("stone")));
            CONJURE_REQUIRE_OK(store.store(*second, bytes_of("leaf")));
            const auto files = undo_files(project.path());
            REQUIRE(files.size() == 2);
            const auto note = files.front().parent_path() / "moving.txt";
            const auto made = testing::link_folder(outside.path(), note);
            REQUIRE_MESSAGE(made.empty(), made);
            first.reset();
            second.reset();
            CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(note));
            const auto redirect = testing::link_folder(outside.path(), recovery);
            REQUIRE_MESSAGE(redirect.empty(), redirect);
        }
        const auto files = undo_files(project.path());
        REQUIRE(files.size() == 2);
        for (const auto &file : files) {
            CHECK(file.filename().string().starts_with("kept-"));
            CHECK(logs.contains(core::log_level::WARN, file.filename().string()));
        }
        CHECK_FALSE(std::filesystem::exists(outside.file("stone.bin")));
        CHECK_FALSE(std::filesystem::exists(outside.file("leaf.bin")));
        CHECK(text_of(outside.file("private")) == "not ours");
        CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(recovery));
        (void) rename_session(project.path(), files.front().parent_path());
        const undo_payload_store reopened(project.path());
        CHECK(text_of(recovered_file(project.path(), "stone.bin")) == "stone");
        CHECK(text_of(recovered_file(project.path(), "leaf.bin")) == "leaf");
    }

    TEST_CASE("undo_payload_store - a redirected session cannot expire, rescue or clear another folder") {
        const testing::temp_directory project("undo");
        const testing::temp_directory outside("other");
        CONJURE_REQUIRE_OK(outside.write_text("private/item", "unrelated"));
        const testing::log_capture logs = {};
        std::filesystem::path route = {};
        std::shared_ptr<undo_payload> payload = {};
        std::string name = {};
        bool rescue = false;
        {
            undo_payload_store store(project.path());
            payload = store.reserve(undo_payload_use::UNDO, STONE);
            CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("stone")));
            name = std::string(payload->name());
            CONJURE_REQUIRE_OK(outside.write_text(name, "other"));
            const auto session = undo_files(project.path()).front().parent_path();
            route = session;
            bool expire = false;
            SUBCASE("closing after the session changed") {}
            SUBCASE("expiry before close") {
                expire = true;
            }
            SUBCASE("rescue before close") {
                rescue = true;
            }
            std::error_code error = {};
            std::filesystem::rename(route, project.file("saved"), error);
            if (error && CONJURE_PLATFORM_WINDOWS != 0) {
                // Windows normally denies this rename while session.lock is open.
                payload->expire();
                payload.reset();
                MESSAGE("The live lock prevented a session rename. Startup junctions are covered separately.");
                CHECK(std::filesystem::exists(session / "session.lock"));
                CHECK(text_of(outside.file(name)) == "other");
                return;
            }
            REQUIRE_FALSE(error);
            const auto made = testing::link_folder(outside.path(), route);
            REQUIRE_MESSAGE(made.empty(), made);
            if (expire || rescue) {
                if (expire) {
                    payload->expire();
                }
                payload.reset();
                CHECK(logs.count(core::log_level::WARN) == (rescue ? 2u : 1u));
                if (rescue) {
                    CHECK(logs.contains(core::log_level::WARN, STONE));
                    CHECK(logs.contains(core::log_level::WARN, name));
                }
            } else {
                CHECK(store.state_of(*payload) == undo_file_state::UNREACHABLE);
            }
            CHECK(text_of(outside.file(name)) == "other");
        }
        CHECK(logs.count(core::log_level::WARN) == (rescue ? 3u : 1u));
        if (rescue) {
            CHECK(logs.contains(core::log_level::WARN, "Closing leaves 'stone.bin'"));
        }
        CHECK(text_of(outside.file("private/item")) == "unrelated");
        CHECK(text_of(outside.file(name)) == "other");
        CHECK(text_of(project.file("saved") / name) == "stone");
        CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(route));
    }

    TEST_CASE("undo_payload_store - writing a kept copy refuses an occupied slot without changing it") {
        const testing::temp_directory project("undo");
        const testing::temp_directory outside("other");
        undo_payload_store store(project.path());
        CONJURE_REQUIRE_OK(store.prepare());
        const auto payload = store.reserve(undo_payload_use::UNDO, STONE);
        const auto folder = std::filesystem::directory_iterator(undo_root(project.path()));
        REQUIRE(folder != std::filesystem::directory_iterator());
        const auto slot = folder->path() / payload->name();
        CONJURE_REQUIRE_OK(outside.write_text("sentinel", "unrelated"));
        SUBCASE("a different copy") {
            std::ofstream(slot, std::ios::binary) << "first";
        }
        SUBCASE("a link") {
            std::error_code error = {};
            std::filesystem::create_symlink(outside.file("sentinel"), slot, error);
            if (error && CONJURE_PLATFORM_WINDOWS != 0) {
                MESSAGE("A file symlink requires Windows developer mode or privilege.");
                return;
            }
            REQUIRE_FALSE(error);
        }
        const auto occupied = text_of(slot);
        REQUIRE_FALSE(occupied.empty());
        CHECK_FALSE(store.store(*payload, bytes_of("new")).has_value());
        CHECK_FALSE(payload->stored());
        CHECK(text_of(slot) == occupied);
        CHECK(text_of(outside.file("sentinel")) == "unrelated");
        CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(slot));
        CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("new")));
        CHECK(text_of(slot) == "new");
        payload->expire();
    }

    TEST_CASE("undo_payload_store - a redirected recovery folder never receives a moving file") {
        const testing::temp_directory project("undo");
        const testing::temp_directory outside("other");
        CONJURE_REQUIRE_OK(outside.write_text("stone.bin", "unrelated"));
        const auto recovery = project.file(".conjure/recovered");
        const std::string session = ".conjure/undo/s2147483647-0badf00d/";
        const std::string name = "0000000000000001.tmp";
        const auto placeLink = [&] {
            const auto made = testing::link_folder(outside.path(), recovery);
            REQUIRE_MESSAGE(made.empty(), made);
        };
        const testing::log_capture logs = {};
        SUBCASE("startup") {
            CONJURE_REQUIRE_OK(project.write_text(session + "session.lock", ""));
            CONJURE_REQUIRE_OK(project.write_text(session + name, "moving"));
            CONJURE_REQUIRE_OK(project.write_text(session + "moving.txt", name + "\tstone.bin\n"));
            placeLink();
            const undo_payload_store store(project.path());
            CHECK(text_of(project.file(session + name)) == "moving");
            CHECK(text_of(project.file(session + "moving.txt")) == name + "\tstone.bin\n");
        }
        SUBCASE("live rescue") {
            undo_payload_store store(project.path());
            auto payload = store.reserve(undo_payload_use::UNDO, STONE);
            CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("moving")));
            placeLink();
            payload.reset();
        }
        CHECK(logs.count(core::log_level::WARN) == 2);
        CHECK(logs.contains(core::log_level::WARN, "Closing leaves 'stone.bin'"));
        CHECK(text_of(outside.file("stone.bin")) == "unrelated");
        CHECK_FALSE(std::filesystem::exists(outside.file("stone (2).bin")));
        REQUIRE(undo_files(project.path()).size() == 1);
        CHECK(text_of(undo_files(project.path()).front()) == "moving");
        CONJURE_REQUIRE_OK(core::vfs::remove_native_entry(recovery));
        const auto folder = undo_files(project.path()).front().parent_path();
        if (folder.filename() != "s2147483647-0badf00d") {
            (void) rename_session(project.path(), folder);
        }
        const undo_payload_store retry(project.path());
        CHECK(text_of(recovered_file(project.path(), "stone.bin")) == "moving");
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
        (void) rename_session(project.path(), undo_files(project.path()).front().parent_path());
        REQUIRE(std::filesystem::remove(project.path() / ".conjure" / "recovered"));
        const undo_payload_store next(project.path());
        CHECK(text_of(recovered_file(project.path(), "stone.bin")) == "stone");
        CHECK(std::filesystem::is_empty(undo_root(project.path())));
        CHECK(logs.contains(core::log_level::WARN, "'.conjure/recovered/stone.bin'"));
    }

    TEST_CASE("regression - F756 a stuck file is marked by its own name, which needs no room on the drive") {
        const testing::temp_directory project("undo");
        (void) project.write_file(".conjure/recovered", "in the way");
        const testing::log_capture logs = {};
        {
            undo_payload_store store(project.path());
            std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
            CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("stone")));
            // The note cannot be written, as on a full drive.
            const std::filesystem::path session = undo_files(project.path()).front().parent_path();
            std::error_code ignored = {};
            std::filesystem::remove(session / "moving.txt", ignored);
            std::filesystem::create_directories(session / "moving.txt" / "in the way");
            payload.reset();
            CHECK(logs.contains(core::log_level::WARN, "closing the project tries again"));
            std::filesystem::remove_all(session / "moving.txt");
        }
        REQUIRE(undo_files(project.path()).size() == 1);
        const std::filesystem::path stuck = undo_files(project.path()).front();
        CHECK(stuck.filename().string().ends_with("-stone.bin"));
        CHECK_FALSE(std::filesystem::exists(stuck.parent_path() / "moving.txt"));
        const std::filesystem::path session = rename_session(project.path(), stuck.parent_path());

        // Still in the way at the next start: it stays, whatever else goes.
        {
            const undo_payload_store next(project.path());
            CHECK(text_of(session / stuck.filename()) == "stone");
        }
        REQUIRE(std::filesystem::remove(project.path() / ".conjure" / "recovered"));
        const undo_payload_store last(project.path());
        CHECK(text_of(recovered_file(project.path(), "stone.bin")) == "stone");
        CHECK(std::filesystem::is_empty(undo_root(project.path())));
    }

    TEST_CASE("regression - F756 the sweep leaves a session whose note cannot be read") {
        const testing::temp_directory project("undo");
        (void) project.write_file(".conjure/undo/s2147483647-0badf00d/session.lock", "");
        (void) project.write_file(".conjure/undo/s2147483647-0badf00d/0000000000000001.tmp", "the only copy");
        std::filesystem::create_directory(undo_root(project.path()) / "s2147483647-0badf00d" / "moving.txt");
        const testing::log_capture logs = {};
        const undo_payload_store store(project.path());
        CHECK(text_of(undo_root(project.path()) / "s2147483647-0badf00d" / "0000000000000001.tmp") == "the only copy");
        CHECK(logs.contains(core::log_level::WARN, "s2147483647-0badf00d"));
    }

    TEST_CASE("regression - F756 the sweep leaves the sessions of other computers") {
        const testing::temp_directory project("undo");
        const std::string name = core::computer_name();
        REQUIRE_FALSE(name.empty());
        const auto add_session = [&project](std::string_view session, std::string_view computer) {
            const std::string folder = std::format(".conjure/undo/{}/", session);
            (void) project.write_file(folder + "session.lock", "");
            (void) project.write_file(folder + "computer.txt", computer);
            (void) project.write_file(folder + "0000000000000001.tmp", "left");
        };
        add_session("s2147483647-0badf00d", std::format("{} {}", CONJURE_PLATFORM_NAME, name));
        add_session("s2147483647-0badf00e", std::format("{} {}-other", CONJURE_PLATFORM_NAME, name));
        const undo_payload_store store(project.path());
        CHECK_FALSE(std::filesystem::exists(undo_root(project.path()) / "s2147483647-0badf00d"));
        CHECK(text_of(undo_root(project.path()) / "s2147483647-0badf00e" / "0000000000000001.tmp") == "left");
    }

    TEST_CASE("regression - F756 the folder of another computer is named, with its size, at every start") {
        const testing::temp_directory project("undo");
        std::string computer = "Linux another-computer\n";
        std::string shown = "the computer 'Linux another-computer'";
        SUBCASE("a plain name") {}
        SUBCASE("a name that is none") {
            computer = "Linux \x1b[31mred";
            shown = "an unknown computer";
        }
        const std::string folder = ".conjure/undo/s2147483647-0badf00d/";
        (void) project.write_file(folder + "session.lock", "");
        (void) project.write_file(folder + "computer.txt", computer);
        (void) project.write_file(folder + "0000000000000001.tmp", std::string(3 * MIB, 'x'));
        for (usize start = 0; start < 2; ++start) {
            CAPTURE(start);
            const testing::log_capture logs = {};
            const undo_payload_store store(project.path());
            CHECK(logs.count(core::log_level::INFO) == 1);
            CHECK(logs.count(core::log_level::WARN) == 0);
            CHECK(logs.contains(core::log_level::INFO, "s2147483647-0badf00d"));
            CHECK(logs.contains(core::log_level::INFO, shown));
            CHECK(logs.contains(core::log_level::INFO, "3.0 MiB"));
            CHECK(logs.contains(core::log_level::INFO, "Delete that folder"));
        }
        // A file its undo could not bring back.
        (void) project.write_file(folder + "kept-0000000000000002-stone.bin", "the only copy");
        const testing::log_capture logs = {};
        const undo_payload_store store(project.path());
        CHECK(logs.count(core::log_level::INFO) == 0);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "'kept-0000000000000002-stone.bin'"));
        CHECK(logs.contains(core::log_level::WARN, shown));
        CHECK(text_of(project.path() / std::filesystem::path(folder) / "kept-0000000000000002-stone.bin") ==
          "the only copy");
    }

    TEST_CASE("regression - F756 the sweep leaves a session whose process still runs, whatever its lock says") {
        const testing::temp_directory project("undo");
        // The first process of the system: it runs as long as this test does.
        const std::string session = std::format("s{}-0badf00d", CONJURE_PLATFORM_WINDOWS == 1 ? 4U : 1U);
        (void) project.write_file(std::format(".conjure/undo/{}/session.lock", session), "");
        (void) project.write_file(std::format(".conjure/undo/{}/0000000000000001.tmp", session), "in use");
        const undo_payload_store store(project.path());
        CHECK(text_of(undo_root(project.path()) / session / "0000000000000001.tmp") == "in use");
    }

    TEST_CASE("undo_payload_store - a session says which computer it is of") {
        const testing::temp_directory project("undo");
        undo_payload_store store(project.path());
        CONJURE_REQUIRE_OK(store.prepare());
        const std::filesystem::directory_iterator sessions(undo_root(project.path()));
        CHECK(text_of(sessions->path() / "computer.txt") ==
          std::format("{} {}", CONJURE_PLATFORM_NAME, core::computer_name()));
    }

    TEST_CASE("regression - F756 the sweep does not rescue a copy that was not complete") {
        const testing::temp_directory project("undo");
        (void) project.write_file(".conjure/undo/s2147483647-0badf00d/session.lock", "");
        (void) project.write_file(".conjure/undo/s2147483647-0badf00d/0000000000000001.part", "cut o");
        (void) project.write_file(".conjure/undo/s2147483647-0badf00d/moving.txt", "0000000000000001.tmp\tstone.bin\n");
        const undo_payload_store store(project.path());
        CHECK(std::filesystem::is_empty(undo_root(project.path())));
        CHECK_FALSE(std::filesystem::exists(project.path() / ".conjure" / "recovered"));
    }

    TEST_CASE("regression - F756 the undo file of a refused deletion goes only when its original is seen") {
        const testing::temp_directory project("undo");
        failing_file_system files = {};
        CONJURE_REQUIRE_OK(files.write_file("stone.bin", bytes_of("stone")));
        undo_payload_store store(project.path());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        bool goes = false;
        SUBCASE("a copy, its original there") {
            CONJURE_REQUIRE_OK(store.take(*payload, files, "stone.bin"));
            REQUIRE(payload->copied());
            goes = true;
        }
        SUBCASE("a copy, and the drive does not answer") {
            CONJURE_REQUIRE_OK(store.take(*payload, files, "stone.bin"));
            files.set_failing(true);
        }
        SUBCASE("a copy, and another file in its place") {
            CONJURE_REQUIRE_OK(store.take(*payload, files, "stone.bin"));
            CONJURE_REQUIRE_OK(files.write_file("stone.bin", bytes_of("somebody else's")));
        }
        SUBCASE("a file that was moved, and one of its size in its place") {
            (void) project.write_file("assets/stone.bin", "stone");
            core::vfs::native_file_system assets(project.path() / "assets");
            CONJURE_REQUIRE_OK(store.take(*payload, assets, "stone.bin"));
            REQUIRE_FALSE(payload->copied());
        }
        CHECK(discard_if_redundant(*payload, files, "stone.bin") == goes);
        CHECK(payload->stored() == !goes);
        CHECK(undo_files(project.path()).size() == (goes ? 0 : 1));
    }

    TEST_CASE("undo_payload_store - the contents of a file have one number until something writes it") {
        const testing::temp_directory project("undo");
        (void) project.write_file("assets/stone.bin", "stone");
        core::vfs::native_file_system files(project.path() / "assets");
        undo_payload_store store(project.path());
        const auto is_placed = [&](u64 contents) {
            const core::result<bool> placed = store.is_placed(files, "stone.bin", contents, false);
            CONJURE_REQUIRE_OK(placed);
            return placed.value();
        };
        const u64 first = store.contents_at(files, "stone.bin");
        CHECK(store.contents_at(files, "stone.bin") == first);
        CHECK(is_placed(first));
        (void) project.write_file("assets/stone.bin", "another stone");
        CHECK_FALSE(is_placed(first));
        const u64 second = store.contents_at(files, "stone.bin");
        CHECK(second != first);
        // The editor writes the first contents again, as an undo does.
        (void) project.write_file("assets/stone.bin", "stone");
        store.note_placed(files, "stone.bin", first);
        CHECK(is_placed(first));
        CHECK_FALSE(is_placed(second));
        // Under another name it is still the same file when an undo step takes it.
        CONJURE_REQUIRE_OK(files.rename("stone.bin", "aside.bin"));
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        CONJURE_REQUIRE_OK(store.take(*payload, files, "aside.bin"));
        CHECK(payload->contents() == first);
        CONJURE_REQUIRE_OK(store.give_back(*payload, files, "stone.bin"));
        CHECK(is_placed(first));
    }

    TEST_CASE("regression - F756 a file handed over with its number keeps it, whatever has its place by then") {
        const testing::temp_directory project("undo");
        (void) project.write_file("assets/stone.bin", "stone");
        core::vfs::native_file_system files(project.path() / "assets");
        undo_payload_store store(project.path());
        const u64 first = store.contents_at(files, "stone.bin");
        CONJURE_REQUIRE_OK(files.rename("stone.bin", "aside.bin"));
        (void) project.write_file("assets/stone.bin", "another stone");
        store.note_placed(files, "stone.bin", first + 1);
        CHECK_FALSE(store.noted_contents(files, "aside.bin").has_value());
        const std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
        payload->set_contents(first);
        CONJURE_REQUIRE_OK(store.take(*payload, files, "aside.bin"));
        CHECK(payload->contents() == first);
        CONJURE_REQUIRE_OK(files.remove("stone.bin"));
        CONJURE_REQUIRE_OK(store.give_back(*payload, files, "stone.bin"));
        CHECK(store.noted_contents(files, "stone.bin") == first);
    }

    TEST_CASE("regression - F756 a renamed file has one note, under the name it was seen with last") {
        const testing::temp_directory project("undo");
        (void) project.write_file("assets/a.bin", "stone");
        core::vfs::native_file_system files(project.path() / "assets");
        undo_payload_store store(project.path());
        store.note_placed(files, "a.bin", 1);
        CONJURE_REQUIRE_OK(files.rename("a.bin", "b.bin"));
        CHECK(store.noted_contents(files, "b.bin") == 1);
        store.note_placed(files, "b.bin", 2);
        CONJURE_REQUIRE_OK(files.rename("b.bin", "c.bin"));
        CHECK(store.noted_contents(files, "c.bin") == 2);
        // Back under its first name, nothing says 1 any more.
        CONJURE_REQUIRE_OK(files.rename("c.bin", "a.bin"));
        CHECK(store.noted_contents(files, "a.bin") == 2);
        const core::result<bool> stale = store.is_placed(files, "a.bin", 1, false);
        CONJURE_REQUIRE_OK(stale);
        CHECK_FALSE(stale.value());
    }

    TEST_CASE("undo_payload_store - a file with two names is noted under both") {
        const testing::temp_directory project("undo");
        (void) project.write_file("assets/a.bin", "stone");
        std::error_code failure = {};
        std::filesystem::create_hard_link(
          project.path() / "assets" / "a.bin", project.path() / "assets" / "b.bin", failure
        );
        if (failure) {
            return;     // this file system has no hard links
        }
        core::vfs::native_file_system files(project.path() / "assets");
        undo_payload_store store(project.path());
        store.note_placed(files, "a.bin", 1);
        store.note_placed(files, "b.bin", 2);
        CHECK(store.noted_contents(files, "a.bin") == 1);
        CHECK(store.noted_contents(files, "b.bin") == 2);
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
        // A folder lists its files in any order, and the first one is still there without its lock file.
        const auto kept = std::ranges::find_if(files, [&](const std::filesystem::path &file) {
            return file.filename() == second->name();
        });
        REQUIRE(kept != files.end());
        CHECK(text_of(*kept) == "second");
        CHECK(std::filesystem::exists(kept->parent_path() / "session.lock"));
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
        SUBCASE("the project's state folder is gone") {
            std::error_code ignored = {};
            std::filesystem::remove_all(project.path() / ".conjure", ignored);      // on Windows the lock file stays
            CHECK(store.state_of(*payload) == undo_file_state::GONE);
        }
        SUBCASE("the project is away") {
            // What an unplugged drive looks like: nothing on it is found, the project's folder neither.
            std::error_code error = {};
            std::filesystem::path away = project.path();
            away += "-away";
            std::filesystem::rename(project.path(), away, error);
            if (error) {
                return;     // Windows does not let anybody rename a folder with an open file in it
            }
            CHECK(store.state_of(*payload) == undo_file_state::UNREACHABLE);
            std::filesystem::rename(away, project.path());
            CHECK(store.state_of(*payload) == undo_file_state::INTACT);
        }
    }

    TEST_CASE("regression - F756 nothing is rescued, or said, of files deleted with the project's state folder") {
        const testing::temp_directory project("undo");
        const testing::log_capture logs = {};
        {
            undo_payload_store store(project.path());
            std::shared_ptr<undo_payload> payload = store.reserve(undo_payload_use::UNDO, STONE);
            CONJURE_REQUIRE_OK(store.store(*payload, bytes_of("stone")));
            std::error_code ignored = {};
            std::filesystem::remove_all(project.path() / ".conjure", ignored);      // on Windows the lock file stays
            payload.reset();
            CHECK_FALSE(std::filesystem::exists(project.path() / ".conjure" / "recovered"));
        }
        CHECK(logs.count(core::log_level::WARN) == 0);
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
            if (!payload->contents().has_value()) {
                return false;
            }
            const core::result<bool> same = store.is_placed(files, "stone.bin", *payload->contents(), strict);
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
        (void) project.write_file(".conjure/undo/s2147483647-0badf00d/session.lock", "");
        (void) project.write_file(".conjure/undo/s2147483647-0badf00d/0000000000000001.tmp", "left");
        (void) project.write_file(".conjure/undo/s2147483647-0badf00e/session.lock", "");
        (void) project.write_file(".conjure/undo/s2147483647-0badf00f/0000000000000001.tmp", "no lock file");
        (void) project.write_file(".conjure/undo/s2147483647-0BADF00D0/session.lock", "");
        (void) project.write_file(".conjure/undo/notes/session.lock", "");
        (void) project.write_file(".conjure/undo/s2147483647-0badf010", "a file");
        std::filesystem::create_directory(root / "s2147483647-0badf011");
        const std::string own = std::format("s{}-0badf012", core::current_process_id());
        (void) project.write_file(".conjure/undo/" + own + "/session.lock", "");
        const core::result<core::file_lock> held = core::file_lock::try_acquire(
          root / "s2147483647-0badf00e" / "session.lock",
          core::file_lock_open::EXISTING
        );
        CONJURE_REQUIRE_OK(held);
        REQUIRE(held.value().held());
        const testing::log_capture logs = {};
        const undo_payload_store store(project.path());
        CHECK_FALSE(std::filesystem::exists(root / "s2147483647-0badf00d"));
        CHECK(logs.contains(core::log_level::INFO, "s2147483647-0badf00d"));
        CHECK_FALSE(std::filesystem::exists(project.path() / ".conjure" / "recovered"));
        CHECK(std::filesystem::exists(root / "s2147483647-0badf00e"));
        CHECK(std::filesystem::exists(root / "s2147483647-0badf00f" / "0000000000000001.tmp"));
        CHECK(std::filesystem::exists(root / "s2147483647-0BADF00D0"));
        CHECK(std::filesystem::exists(root / "notes"));
        CHECK(std::filesystem::exists(root / "s2147483647-0badf010"));
        CHECK_FALSE(std::filesystem::exists(root / "s2147483647-0badf011"));
        CHECK(std::filesystem::exists(root / own));
    }

    TEST_CASE("undo_payload_store - the sweep rescues what a session was moving when it ended") {
        const testing::temp_directory project("undo");
        (void) project.write_file(".conjure/undo/s2147483647-0badf00d/session.lock", "");
        (void) project.write_file(".conjure/undo/s2147483647-0badf00d/0000000000000001.tmp", "moving");
        (void) project.write_file(".conjure/undo/s2147483647-0badf00d/0000000000000002.tmp", "history");
        (void) project.write_file(".conjure/undo/s2147483647-0badf00d/0000000000000003.tmp", "outside");
        // A note may come with a project from anywhere: a name in it leads to no other folder.
        (void) project.write_file(
          ".conjure/undo/s2147483647-0badf00d/moving.txt",
          "0000000000000001.tmp\tstone.bin\n../../../project.json\tevil.bin\n0000000000000003.tmp\t../../out.bin\n"
        );
        (void) project.write_file("project.json", "{}");
        const testing::log_capture logs = {};
        const undo_payload_store store(project.path());
        CHECK_FALSE(std::filesystem::exists(undo_root(project.path()) / "s2147483647-0badf00d"));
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
