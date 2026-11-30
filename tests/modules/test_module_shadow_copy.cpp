#include "conjure/testing/doctest.h"

#include "conjure/testing/child_process.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "shared_fixtures.h"

#include "conjure/modules/module_error.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_types.h"

#include "conjure/core/clock.h"
#include "conjure/core/dynamic_library.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/log.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::modules;
using namespace conjure::modules::testing;

namespace {
    // A pid no process has: Windows pids are multiples of 4, Linux's pid_max is at most 4194304 and macOS's is far
    // lower. A folder planted with it is never this process's own, so cleanup decides by the lock alone.
    constexpr std::string_view FOREIGN_PID = "4294967295";

    constexpr std::string_view LOCK_FILE_NAME = "instance.lock";

    constexpr f64 CHILD_READY_TIMEOUT_SECONDS = 30.0;

    // The operating system releases a departed holder's lock, but Windows documents that it may take a moment, so
    // a case that waits for a dead folder to go polls this long before failing.
    constexpr f64 RELEASE_TIMEOUT_SECONDS = 5.0;

    struct instance_folder {
        std::string name = {};
        std::filesystem::path path = {};            // below the root as the test spelt it
        u32 pid = 0;
    };

    // The suite links conjure::shared, which does not export the module system's private helpers, so the
    // instance-folder pattern of engine/src/modules/shadow_copy.h is restated here.
    std::vector<instance_folder> instance_folders(const std::filesystem::path &root) {
        static const std::regex INSTANCE_NAME("^p([0-9]{1,10})-[0-9a-f]{8}$");
        std::vector<instance_folder> folders = {};
        std::error_code failure = {};
        std::filesystem::directory_iterator iterator(extended_length_path(root), failure);
        for (const std::filesystem::directory_iterator end = {}; !failure && iterator != end;
             iterator.increment(failure)) {
            const std::string name = iterator->path().filename().string();
            std::smatch match = {};
            std::error_code typeFailure = {};
            if (!iterator->is_directory(typeFailure) || !std::regex_match(name, match, INSTANCE_NAME)) {
                continue;
            }
            const std::string digits = match[1].str();
            u32 pid = 0;
            const std::from_chars_result parsed = std::from_chars(digits.data(), digits.data() + digits.size(), pid);
            if (parsed.ec != std::errc()) {
                continue;
            }
            folders.push_back({name, root / name, pid});
        }
        REQUIRE_MESSAGE(!failure, "cannot list " << root.string() << ": " << failure.message());
        std::sort(folders.begin(), folders.end(), [](const instance_folder &left, const instance_folder &right) {
            return left.name < right.name;
        });
        return folders;
    }

    // The one instance folder below 'root'; fails the case when there is none or more than one.
    std::filesystem::path only_instance(const std::filesystem::path &root) {
        const std::vector<instance_folder> folders = instance_folders(root);
        REQUIRE(folders.size() == 1);
        return folders.front().path;
    }

    std::vector<std::filesystem::path> files_under(const std::filesystem::path &directory) {
        std::vector<std::filesystem::path> files = {};
        std::error_code ignored = {};
        if (!std::filesystem::is_directory(directory, ignored)) {
            return files;
        }
        const std::filesystem::recursive_directory_iterator entries(directory, ignored);
        for (const std::filesystem::directory_entry &entry : entries) {
            if (entry.is_regular_file(ignored)) {
                files.push_back(entry.path());
            }
        }
        return files;
    }

    bool contains_file(const std::vector<std::filesystem::path> &files, std::string_view name) {
        for (const std::filesystem::path &file : files) {
            if (file.filename().generic_string() == name) {
                return true;
            }
        }
        return false;
    }

    std::string read_bytes(const std::filesystem::path &file) {
        std::ifstream stream(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    // True when 'folder' holds the copy number 'index' of 'original', byte for byte.
    bool holds_copy(const std::filesystem::path &folder, u32 index, const std::filesystem::path &original) {
        const std::filesystem::path copy = folder / "module_alpha" / std::to_string(index) / original.filename();
        std::error_code ignored = {};
        if (!std::filesystem::is_regular_file(copy, ignored)) {
            return false;
        }
        return read_bytes(copy) == read_bytes(original);
    }

    usize entry_count(const std::filesystem::path &directory) {
        std::error_code ignored = {};
        const std::filesystem::directory_iterator entries(directory, ignored);
        return static_cast<usize>(std::distance(std::filesystem::begin(entries), std::filesystem::end(entries)));
    }

    bool is_empty_directory(const std::filesystem::path &directory) {
        std::error_code failure = {};
        const bool empty = std::filesystem::is_empty(directory, failure);
        return !failure && std::filesystem::is_directory(directory, failure) && empty;
    }

    module_manager_desc shadow_desc(const std::filesystem::path &cache) {
        module_manager_desc desc = shared_desc();
        desc.shadowCopyBinaries = true;
        desc.shadowCopyDirectory = cache;
        return desc;
    }

    /// <summary>
    /// A private copy of the alpha fixture tree, so file-lock checks are not disturbed by other
    /// test processes that load the shared fixture binary at the same time. Returns the manifest.
    /// </summary>
    std::filesystem::path private_alpha(const conjure::testing::temp_directory &directory) {
        return copy_fixture(directory, "module_alpha") / MODULE_MANIFEST_FILE_NAME;
    }

    // Plants <root>/<name>/ as another instance would leave it: a file inside, and an unheld lock file when asked.
    void plant_folder(const conjure::testing::temp_directory &cache, std::string_view name, bool withLockFile) {
        CONJURE_REQUIRE_OK(cache.write_text(std::format("{}/module_alpha/1/stale.txt", name), "left over"));
        if (withLockFile) {
            CONJURE_REQUIRE_OK(cache.write_text(std::format("{}/{}", name, LOCK_FILE_NAME), ""));
        }
    }

    // Constructs managers on 'root' one after another until at most 'remaining' entries are left in it, at most
    // 'maxConstructions' times, and returns how many it made. One construction may stop deleting at the cleanup's
    // time cap, though every construction deletes at least one entry, so a case that plants more than one entry
    // waits for the result this way instead of asserting what a single construction removes.
    u32 construct_until(const std::filesystem::path &root, usize remaining, u32 maxConstructions) {
        u32 constructions = 0;
        while (constructions < maxConstructions && entry_count(root) > remaining) {
            const shared_host host(shadow_desc(root));
            ++constructions;
        }
        return constructions;
    }

    // Links 'link' to the folder 'target' the way a user or a tool might: a junction on Windows, which needs no
    // privilege (std::filesystem cannot make one, so cmd's mklink /J does), a symbolic link elsewhere. Returns
    // why the link could not be made, or an empty string.
    std::string link_folder(const std::filesystem::path &target, const std::filesystem::path &link) {
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            process_desc desc = {};
            desc.executable = "cmd";
            desc.arguments = {
                "/c",
                "mklink",
                "/J",
                std::filesystem::path(link).make_preferred().string(),
                std::filesystem::path(target).make_preferred().string(),
            };
            desc.mergeStderr = true;
            desc.timeoutSeconds = 30.0;
            const result<process_result> made = process::run(desc);
            if (!made.has_value()) {
                return made.get_error().message();
            }
            return made->exitCode == 0 ? std::string() : made->standardOutput;
        } else {
            std::error_code failure = {};
            std::filesystem::create_directory_symlink(target, link, failure);
            return failure ? failure.message() : std::string();
        }
    }

    bool is_absent(const std::filesystem::path &path) {
        std::error_code ignored = {};
        return std::filesystem::symlink_status(path, ignored).type() == std::filesystem::file_type::not_found;
    }
}

TEST_SUITE("modules/module_shadow_copy") {

    TEST_CASE("module_manager - a shadow copied module loads from the cache and leaves the original writable") {
        const conjure::testing::temp_directory source("modules_shadow_copy_source");
        const conjure::testing::temp_directory cache("modules_shadow_copy");
        shared_host host(shadow_desc(cache.path()));
        const module_id alpha = host.manager.add_manifest(private_alpha(source)).value();
        const std::filesystem::path original = host.manager.registry().binary_path(alpha);
        REQUIRE(std::filesystem::exists(original));

        CONJURE_REQUIRE_OK(host.manager.load(alpha));
        const std::filesystem::path instance = only_instance(cache.path());
        const std::vector<std::filesystem::path> copied = files_under(instance / "module_alpha" / "1");
        CHECK(contains_file(copied, original.filename().generic_string()));
        CHECK(host.manager.registry().binary_path(alpha) == original);
        CHECK(is_writable(original));

        std::filesystem::path pdb = original;
        pdb.replace_extension(".pdb");
        if (std::filesystem::exists(pdb)) {
            CHECK(contains_file(copied, pdb.filename().generic_string()));
        }

        CONJURE_REQUIRE_OK(host.manager.unload(alpha));
        CHECK_FALSE(std::filesystem::exists(instance / "module_alpha" / "1"));
    }

    TEST_CASE("module_manager - shadow copies go to a locked folder of their own below the root") {
        const conjure::testing::temp_directory cache("modules_shadow_copy_instance");
        shared_host host(shadow_desc(cache.path()));
        const module_id alpha = host.manager.add_manifest(fixture_manifest("module_alpha")).value();
        CONJURE_REQUIRE_OK(host.manager.load(alpha));

        const std::vector<instance_folder> folders = instance_folders(cache.path());
        REQUIRE(folders.size() == 1);
        CHECK(folders.front().pid == current_process_id());
        const std::filesystem::path lockPath = folders.front().path / LOCK_FILE_NAME;
        CHECK(std::filesystem::is_regular_file(lockPath));
        CHECK(std::filesystem::file_size(lockPath) == 0);
        CHECK(holds_copy(folders.front().path, 1, fixture_binary("module_alpha")));

        // The manager holds the lock: another try, even from this process, does not get it.
        const result<file_lock> probe = file_lock::try_acquire(lockPath, file_lock_open::EXISTING);
        CONJURE_REQUIRE_OK(probe);
        CHECK_FALSE(probe->held());

        // Every later copy of this manager goes to the same folder.
        CONJURE_REQUIRE_OK(host.manager.reload(alpha, reload_scope::FULL));
        CHECK(only_instance(cache.path()) == folders.front().path);
    }

    TEST_CASE("module_manager - no native load makes no instance folder") {
        const conjure::testing::temp_directory source("modules_shadow_copy_none_source");
        const conjure::testing::temp_directory cache("modules_shadow_copy_none");
        const std::filesystem::path root = cache.path() / "cache";
        conjure::testing::log_capture logs = {};
        logs.allow_errors();

        SUBCASE("a module without a binary") {
            shared_host host(shadow_desc(root));
            const module_id managed = host.manager.add_manifest(fixture_manifest("module_managed_only")).value();
            CONJURE_CHECK_OK(host.manager.load(managed));
        }
        SUBCASE("a binary that does not exist") {
            const std::filesystem::path manifest = private_alpha(source);
            shared_host host(shadow_desc(root));
            const module_id alpha = host.manager.add_manifest(manifest).value();
            REQUIRE(std::filesystem::remove(host.manager.registry().binary_path(alpha)));
            CONJURE_CHECK_ERROR(host.manager.load(alpha), module_error::BINARY_NOT_FOUND);
        }
        SUBCASE("a host that loads no shared library") {
            module_manager_desc desc = shadow_desc(root);
            desc.allowSharedLibraries = false;
            shared_host host(desc);
            const module_id alpha = host.manager.add_manifest(fixture_manifest("module_alpha")).value();
            CONJURE_CHECK_ERROR(host.manager.load(alpha), module_error::SHARED_LIBRARIES_DISABLED);
        }

        CHECK_FALSE(std::filesystem::exists(root));
    }

    TEST_CASE("module_manager - every load makes a fresh copy under the next index") {
        const conjure::testing::temp_directory cache("modules_shadow_copy_reload");
        shared_host host(shadow_desc(cache.path()));
        const module_id alpha = host.manager.add_manifest(fixture_manifest("module_alpha")).value();

        CONJURE_REQUIRE_OK(host.manager.load(alpha));
        const std::filesystem::path instance = only_instance(cache.path());
        CONJURE_REQUIRE_OK(host.manager.reload(alpha, reload_scope::FULL));
        CHECK_FALSE(std::filesystem::exists(instance / "module_alpha" / "1"));
        CHECK(std::filesystem::is_directory(instance / "module_alpha" / "2"));
        CHECK(host.manager.registry().load_count(alpha) == 2);

        CONJURE_REQUIRE_OK(host.manager.unload(alpha));
        const module_id again = host.manager.registry().find(string_id("module_alpha"));
        CONJURE_REQUIRE_OK(host.manager.load(again));
        CHECK(std::filesystem::is_directory(instance / "module_alpha" / "3"));
    }

    TEST_CASE("module_manager - keepBinariesResident keeps every earlier copy mapped until the manager goes away") {
        const conjure::testing::temp_directory source("modules_shadow_copy_resident_source");
        const conjure::testing::temp_directory cache("modules_shadow_copy_resident");
        module_manager_desc desc = shadow_desc(cache.path());
        desc.keepBinariesResident = true;
        const std::filesystem::path binaryName = fixture_binary("module_alpha").filename();
        std::filesystem::path instance = {};
        {
            shared_host host(desc);
            const module_id alpha = host.manager.add_manifest(private_alpha(source)).value();
            CONJURE_REQUIRE_OK(host.manager.load(alpha));
            instance = only_instance(cache.path());
            const std::filesystem::path firstCopy = instance / "module_alpha" / "1" / binaryName;
            const std::filesystem::path secondCopy = instance / "module_alpha" / "2" / binaryName;
            const std::filesystem::path thirdCopy = instance / "module_alpha" / "3" / binaryName;
            CONJURE_REQUIRE_OK(host.manager.reload(alpha, reload_scope::FULL));

            // A reload replaced the handle; the debug aid promises the first image stays mapped and
            // its copy stays on disk instead of being freed by the handle's move assignment.
            CHECK(std::filesystem::exists(firstCopy));
            CHECK(std::filesystem::exists(secondCopy));
            if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
                CHECK_FALSE(is_writable(firstCopy));
                CHECK_FALSE(is_writable(secondCopy));
            }

            CONJURE_REQUIRE_OK(host.manager.unload(alpha));
            CHECK(std::filesystem::exists(firstCopy));
            CHECK(std::filesystem::exists(secondCopy));
            if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
                CHECK_FALSE(is_writable(secondCopy));
            }

            const module_id again = host.manager.registry().find(string_id("module_alpha"));
            CONJURE_REQUIRE_OK(host.manager.load(again));
            CHECK(std::filesystem::exists(firstCopy));
            CHECK(std::filesystem::exists(secondCopy));
            CHECK(std::filesystem::exists(thirdCopy));
            if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
                CHECK_FALSE(is_writable(firstCopy));
                CHECK_FALSE(is_writable(secondCopy));
                CHECK_FALSE(is_writable(thirdCopy));
            }
            CHECK(host.manager.registry().load_count(again) == 3);
        }

        // The manager's destruction releases every resident handle before its instance folder goes: on Windows a
        // mapped copy could not be deleted, so the folder would stay.
        CHECK_FALSE(std::filesystem::exists(instance));
        CHECK(is_empty_directory(cache.path()));
        if constexpr (CONJURE_PLATFORM_WINDOWS != 1) {
            MESSAGE("a mapped copy can be deleted on this platform, so the folder check does not show that the "
                    "residents were unmapped before the instance folder went");
        }
    }

    TEST_CASE("module_manager - destruction removes its instance folder and keeps the root") {
        const conjure::testing::temp_directory cache("modules_shadow_copy_teardown");
        conjure::testing::log_capture logs = {};
        std::filesystem::path instance = {};
        {
            shared_host host(shadow_desc(cache.path()));
            const module_id alpha = host.manager.add_manifest(fixture_manifest("module_alpha")).value();
            CONJURE_REQUIRE_OK(host.manager.load(alpha));
            instance = only_instance(cache.path());
        }
        CHECK_FALSE(std::filesystem::exists(instance));
        CHECK(is_empty_directory(cache.path()));
        CHECK(logs.count(log_level::WARN) == 0);
    }

    TEST_CASE("module_manager - the cache is cleaned when the manager is constructed") {
        const conjure::testing::temp_directory cache("modules_shadow_copy_clean");
        CONJURE_REQUIRE_OK(cache.write_text("module_alpha/7/stale.txt", "left over"));
        CONJURE_REQUIRE_OK(cache.write_text("other/1/stale.txt", "left over"));
        CONJURE_REQUIRE_OK(cache.write_text("stray.txt", "left over"));
        conjure::testing::log_capture logs = {};
        const u32 constructions = construct_until(cache.path(), 0, 3);
        CAPTURE(constructions);
        CHECK(constructions >= 1);
        CHECK(is_empty_directory(cache.path()));
        CHECK(logs.count(log_level::WARN) == 0);

        // A cache directory that does not exist yet is simply created on the first copy.
        shared_host host(shadow_desc(cache.path() / "nested" / "cache"));
        const module_id alpha = host.manager.add_manifest(fixture_manifest("module_alpha")).value();
        CONJURE_REQUIRE_OK(host.manager.load(alpha));
        const std::filesystem::path instance = only_instance(cache.path() / "nested" / "cache");
        CHECK(std::filesystem::is_directory(instance / "module_alpha" / "1"));
    }

    TEST_CASE("module_manager - a locked cache entry is skipped with a warning where the platform locks files") {
        const conjure::testing::temp_directory cache("modules_shadow_copy_locked");
        const std::filesystem::path lockedDirectory = cache.path() / "module_alpha" / "3";
        std::filesystem::create_directories(lockedDirectory);
        const std::filesystem::path locked = lockedDirectory / fixture_binary("module_alpha").filename();
        std::filesystem::copy_file(fixture_binary("module_alpha"), locked);
        result<dynamic_library> holder = dynamic_library::load(locked);
        REQUIRE(holder.has_value());

        conjure::testing::log_capture logs = {};
        const shared_host host(shadow_desc(cache.path()));
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CHECK(std::filesystem::exists(locked));
            CHECK(logs.count(log_level::WARN) == 1);
            CHECK(logs.contains(log_level::WARN, "shadow copy cache"));
        } else {
            CHECK_FALSE(std::filesystem::exists(locked));
            CHECK(logs.count(log_level::WARN) == 0);
        }
        holder->unload();
    }

    TEST_CASE("module_manager - cleanup removes a dead instance folder and an empty lockless one") {
        const conjure::testing::temp_directory cache("modules_shadow_copy_dead");
        const std::string dead = std::format("p{}-deadbeef", FOREIGN_PID);
        const std::string empty = std::format("p{}-00000000", FOREIGN_PID);
        const std::string live = std::format("p{}-abcd0001", FOREIGN_PID);
        plant_folder(cache, dead, true);
        std::filesystem::create_directories(cache.path() / empty);

        // The control: a folder whose lock is held (here by this process, under another pid's name) stays, so the
        // case tells the lock-based cleanup from one that removes everything.
        plant_folder(cache, live, true);
        const result<file_lock> held =
          file_lock::try_acquire(cache.path() / live / LOCK_FILE_NAME, file_lock_open::EXISTING);
        CONJURE_REQUIRE_OK(held);
        REQUIRE(held->held());

        // A single construction suffices: the one deletion comes first under the cap, and empty folders are not
        // counted.
        conjure::testing::log_capture logs = {};
        const shared_host host(shadow_desc(cache.path()));
        CHECK_FALSE(std::filesystem::exists(cache.path() / dead));
        CHECK_FALSE(std::filesystem::exists(cache.path() / empty));
        CHECK(std::filesystem::exists(cache.path() / live / "module_alpha" / "1" / "stale.txt"));
        CHECK(entry_count(cache.path()) == 1);
        CHECK(logs.count(log_level::WARN) == 1);
        CHECK(logs.contains(log_level::WARN, "another running instance appears to use"));
    }

    TEST_CASE("module_manager - cleanup keeps a non-empty lockless folder and this process's own folders") {
        const conjure::testing::temp_directory cache("modules_shadow_copy_kept");
        const std::string lockless = std::format("p{}-11111111", FOREIGN_PID);
        const std::string own = std::format("p{}-22222222", current_process_id());
        plant_folder(cache, lockless, false);
        plant_folder(cache, own, true);

        conjure::testing::log_capture logs = {};
        const shared_host host(shadow_desc(cache.path()));
        CHECK(std::filesystem::exists(cache.path() / lockless / "module_alpha" / "1" / "stale.txt"));
        CHECK(std::filesystem::exists(cache.path() / own / "module_alpha" / "1" / "stale.txt"));
        CHECK(std::filesystem::exists(cache.path() / own / LOCK_FILE_NAME));
        CHECK(logs.count(log_level::WARN) == 1);
        CHECK(logs.contains(log_level::WARN, lockless + "' has no lock file"));
    }

    TEST_CASE("module_manager - cleanup keeps folders whose liveness it cannot read") {
        // try_acquire refuses a folder named like the lock file (PERMISSION_DENIED on every platform) without
        // entering it.
        const conjure::testing::temp_directory cache("modules_shadow_copy_unknown");
        const std::array<std::string, 2> folders = {
            std::format("p{}-33333333", FOREIGN_PID),
            std::format("p{}-44444444", FOREIGN_PID),
        };
        for (const std::string &name : folders) {
            CAPTURE(name);
            plant_folder(cache, name, false);
            std::filesystem::create_directories(cache.path() / name / LOCK_FILE_NAME);
        }

        conjure::testing::log_capture logs = {};
        const shared_host host(shadow_desc(cache.path()));
        for (const std::string &name : folders) {
            CAPTURE(name);
            CHECK(std::filesystem::exists(cache.path() / name / "module_alpha" / "1" / "stale.txt"));
            CHECK(std::filesystem::is_directory(cache.path() / name / LOCK_FILE_NAME));
        }
        CHECK(logs.count(log_level::WARN) == 1);
        CHECK(logs.contains(log_level::WARN, "kept 2 folder(s) whose instance may still run"));
    }

    TEST_CASE("regression - code sweep W3-SCL-L2 cleanup never follows a link in the root or a linked lock file") {
        const conjure::testing::temp_directory cache("modules_shadow_copy_link");
        const conjure::testing::temp_directory outside("modules_shadow_copy_link_target");
        conjure::testing::log_capture logs = {};

        SUBCASE("a link named like an instance folder") {
            // A junction on Windows: is_directory() follows it and is_symlink() does not report it, so a check
            // built on those two took the target for a dead instance and emptied it.
            CONJURE_REQUIRE_OK(outside.write_text("target/module_alpha/1/stale.txt", "outside the cache"));
            CONJURE_REQUIRE_OK(outside.write_text(std::format("target/{}", LOCK_FILE_NAME), ""));
            const std::filesystem::path link = cache.path() / std::format("p{}-0000000a", FOREIGN_PID);
            const std::string linkFailure = link_folder(outside.path() / "target", link);
            if (!linkFailure.empty()) {
                MESSAGE("cannot link a folder here (" << linkFailure << "): the subcase did not run");
                return;
            }

            const shared_host host(shadow_desc(cache.path()));
            CHECK(is_absent(link));
            CHECK(read_bytes(outside.path() / "target" / "module_alpha" / "1" / "stale.txt") == "outside the cache");
            CHECK(std::filesystem::is_regular_file(outside.path() / "target" / LOCK_FILE_NAME));
            CHECK(logs.count(log_level::WARN) == 0);
        }

        SUBCASE("an instance folder whose lock file is a symbolic link") {
            // The Windows open follows the link: the link's target was locked, taken for a dead instance's lock
            // file and deleted. The folder is now kept as one whose liveness cannot be read.
            const std::string name = std::format("p{}-55555555", FOREIGN_PID);
            plant_folder(cache, name, false);
            CONJURE_REQUIRE_OK(outside.write_text("target.lock", "not a lock file"));
            std::error_code linkError = {};
            std::filesystem::create_symlink(
              outside.file("target.lock"),
              cache.path() / name / LOCK_FILE_NAME,
              linkError
            );
            if (linkError) {
                MESSAGE("this account cannot create a symbolic link (" << linkError.message()
                                                                       << "): the subcase did not run");
                return;
            }

            const shared_host host(shadow_desc(cache.path()));
            CHECK(std::filesystem::exists(cache.path() / name / "module_alpha" / "1" / "stale.txt"));
            CHECK(read_bytes(outside.file("target.lock")) == "not a lock file");
            CHECK(logs.count(log_level::WARN) == 1);
            CHECK(logs.contains(log_level::WARN, "kept 1 folder(s) whose instance may still run"));
            CHECK(logs.contains(log_level::WARN, "is not a regular file"));
        }
    }

    TEST_CASE("module_manager - an instance folder that cannot be fully removed keeps its released lock file") {
        const conjure::testing::temp_directory cache("modules_shadow_copy_partial");
        const std::filesystem::path binaryName = fixture_binary("module_alpha").filename();
        conjure::testing::log_capture logs = {};

        SUBCASE("a dead folder found by the cleanup") {
            const std::string name = std::format("p{}-66666666", FOREIGN_PID);
            const std::filesystem::path folder = cache.path() / name;
            CONJURE_REQUIRE_OK(cache.write_text(std::format("{}/{}", name, LOCK_FILE_NAME), ""));
            std::filesystem::create_directories(folder / "module_alpha" / "1");
            const std::filesystem::path copy = folder / "module_alpha" / "1" / binaryName;
            std::filesystem::copy_file(fixture_binary("module_alpha"), copy);
            result<dynamic_library> holder = dynamic_library::load(copy);
            REQUIRE(holder.has_value());

            {
                const shared_host host(shadow_desc(cache.path()));
            }
            if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
                // The mapped copy stays, and so does the lock file, released: the next cleanup takes the folder
                // for dead again.
                CHECK(std::filesystem::exists(copy));
                CHECK(std::filesystem::is_regular_file(folder / LOCK_FILE_NAME));
                CHECK(logs.count(log_level::WARN) == 1);
                CHECK(logs.contains(log_level::WARN, "module cache: cannot remove"));
                {
                    const result<file_lock> probe =
                      file_lock::try_acquire(folder / LOCK_FILE_NAME, file_lock_open::EXISTING);
                    CONJURE_REQUIRE_OK(probe);
                    CHECK(probe->held());
                }

                holder->unload();
                const shared_host host(shadow_desc(cache.path()));
                CHECK_FALSE(std::filesystem::exists(folder));
            } else {
                holder->unload();
                CHECK_FALSE(std::filesystem::exists(folder));
                CHECK(logs.count(log_level::WARN) == 0);
                MESSAGE("a mapped copy can be deleted on this platform: the incomplete removal is not reached");
            }
        }

        SUBCASE("the manager's own folder at its destruction") {
            std::filesystem::path instance = {};
            std::optional<dynamic_library> holder = std::nullopt;
            {
                shared_host host(shadow_desc(cache.path()));
                const module_id alpha = host.manager.add_manifest(fixture_manifest("module_alpha")).value();
                CONJURE_REQUIRE_OK(host.manager.load(alpha));
                instance = only_instance(cache.path());
                result<dynamic_library> loaded = dynamic_library::load(instance / "module_alpha" / "1" / binaryName);
                REQUIRE(loaded.has_value());
                holder = std::move(loaded).value();
            }
            if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
                CHECK(std::filesystem::exists(instance / "module_alpha" / "1" / binaryName));
                CHECK(std::filesystem::is_regular_file(instance / LOCK_FILE_NAME));
                CHECK(logs.count(log_level::WARN) == 1);
                CHECK(logs.contains(log_level::WARN, "module cache: cannot remove"));
                {
                    const result<file_lock> probe =
                      file_lock::try_acquire(instance / LOCK_FILE_NAME, file_lock_open::EXISTING);
                    CONJURE_REQUIRE_OK(probe);
                    CHECK(probe->held());
                }

                // The folder carries this process's id, so only a construction in a later process removes it.
                holder->unload();
                const shared_host host(shadow_desc(cache.path()));
                CHECK(std::filesystem::is_directory(instance));
            } else {
                holder->unload();
                CHECK_FALSE(std::filesystem::exists(instance));
                CHECK(logs.count(log_level::WARN) == 0);
                MESSAGE("a mapped copy can be deleted on this platform: the incomplete removal is not reached");
            }
        }
    }

    TEST_CASE("module_manager - cleanup treats names outside the instance pattern as entries of an older build") {
        // Each folder holds a file and no lock file: taken for an instance folder it would be kept with a WARN,
        // taken for an older build's entry it is removed.
        const conjure::testing::temp_directory cache("modules_shadow_copy_names");
        const std::array<std::string_view, 7> names = {
            "p12-0BADF00D",             // uppercase hexadecimal
            "p12-0badf00d0",            // nine hexadecimal digits
            "p-0badf00d",               // no pid
            "p12345678901-0badf00d",    // eleven digits
            "p4294967296-0badf00d",     // past a u32
            "q12-0badf00d",             // another first letter
            "p12_0badf00d",             // no dash
        };
        for (const std::string_view name : names) {
            CAPTURE(name);
            plant_folder(cache, name, false);
        }
        // A file named like an instance folder is not one.
        const std::string instanceNamedFile = std::format("p{}-0badf00e", FOREIGN_PID);
        CONJURE_REQUIRE_OK(cache.write_text(instanceNamedFile, "a file"));

        // The control: a well-formed name planted the same way is an instance folder without a lock file, which is
        // kept. A pattern that rejected every name would remove it.
        const std::string control = std::format("p{}-0badf00d", FOREIGN_PID);
        plant_folder(cache, control, false);

        conjure::testing::log_capture logs = {};
        const u32 constructions = construct_until(cache.path(), 1, static_cast<u32>(names.size()) + 1);
        CAPTURE(constructions);
        for (const std::string_view name : names) {
            CAPTURE(name);
            CHECK_FALSE(std::filesystem::exists(cache.path() / std::string(name)));
        }
        CHECK_FALSE(std::filesystem::exists(cache.path() / instanceNamedFile));
        CHECK(std::filesystem::exists(cache.path() / control / "module_alpha" / "1" / "stale.txt"));
        CHECK(entry_count(cache.path()) == 1);

        // Every construction warns about the control once, and about nothing else.
        CHECK(logs.count(log_level::WARN) == constructions);
        for (const std::string &message : logs.messages(log_level::WARN)) {
            CAPTURE(message);
            CHECK(message.find(control + "' has no lock file") != std::string::npos);
        }
    }

    TEST_CASE("module_manager - cleanup deletes at most eight leftover folders per construction") {
        constexpr u32 PLANTED = 10;
        constexpr u32 MAX_REMOVALS = 8;
        const conjure::testing::temp_directory cache("modules_shadow_copy_cap");
        bool deadInstances = false;
        SUBCASE("dead instance folders") {
            deadInstances = true;
        }
        SUBCASE("entries of an older build") {}
        CAPTURE(deadInstances);
        for (u32 index = 0; index < PLANTED; ++index) {
            CAPTURE(index);
            if (deadInstances) {
                plant_folder(cache, std::format("p{}-{:08x}", FOREIGN_PID, index), true);
            } else {
                CONJURE_REQUIRE_OK(cache.write_text(std::format("module_{}/1/stale.txt", index), "left over"));
            }
        }

        // The time limit can only lower the count, so the checks are bounds.
        {
            conjure::testing::log_capture logs = {};
            const shared_host host(shadow_desc(cache.path()));
            CHECK(entry_count(cache.path()) >= PLANTED - MAX_REMOVALS);
            CHECK(logs.contains(log_level::INFO, "leftover folder(s) kept for a later start"));
        }

        // Every construction deletes at least one entry: only deletion time counts toward the cap.
        const u32 constructions = 1 + construct_until(cache.path(), 0, PLANTED - 1);
        CAPTURE(constructions);
        CHECK(is_empty_directory(cache.path()));
    }

    TEST_CASE("module_manager - cleanup keeps a folder another process locks and removes it once that process died") {
        const conjure::testing::temp_directory cache("modules_shadow_copy_held");
        const conjure::testing::temp_directory markers("modules_shadow_copy_held_markers");
        const std::string name = std::format("p{}-0badf00d", FOREIGN_PID);
        plant_folder(cache, name, false);
        const std::filesystem::path ready = markers.file("ready");
        const std::filesystem::path lockPath = cache.path() / name / LOCK_FILE_NAME;
        result<process> holder = process::start(conjure::testing::lock_hold_desc(
          CONJURE_MODULES_TEST_PROCESS_CHILD, lockPath, ready, markers.file("release")
        ));
        CONJURE_REQUIRE_OK(holder);
        REQUIRE(conjure::testing::wait_for_marker(ready, *holder, CHILD_READY_TIMEOUT_SECONDS));

        {
            conjure::testing::log_capture logs = {};
            const shared_host host(shadow_desc(cache.path()));
            CHECK(std::filesystem::exists(cache.path() / name / "module_alpha" / "1" / "stale.txt"));
            CHECK(logs.contains(log_level::WARN, "another running instance appears to use"));
        }

        holder->kill();
        CHECK(holder->wait().has_value());

        // Windows may release a dead holder's lock a moment late, so construction is repeated until it removes
        // the folder.
        conjure::testing::log_capture quiet = {};
        const u64 start = ticks_now();
        bool removed = false;
        while (!removed && conjure::testing::seconds_since(start) < RELEASE_TIMEOUT_SECONDS) {
            const shared_host host(shadow_desc(cache.path()));
            removed = !std::filesystem::exists(cache.path() / name);
            if (!removed) {
                std::this_thread::yield();
            }
        }
        CHECK_MESSAGE(removed, "'" << (cache.path() / name).string() << "' stays " << RELEASE_TIMEOUT_SECONDS
                                   << " s after its holder was killed");
    }

    TEST_CASE("regression - code sweep W3-SCL-L2 two managers on one root reload side by side") {
        // Before per-instance folders both managers copied to <root>/module_alpha/<n>/ from 1 on: on Windows the
        // second copy hit the first manager's loaded DLL (BINARY_COPY_FAILED), elsewhere the first reload removed
        // the second manager's live copy. Inside one process the own-pid rule keeps each folder from the other's
        // cleanup; across processes the lock does (the case above).
        const conjure::testing::temp_directory source("modules_shadow_copy_pair_source");
        const conjure::testing::temp_directory cache("modules_shadow_copy_pair");
        const std::filesystem::path manifest = private_alpha(source);

        shared_host first(shadow_desc(cache.path()));
        const module_id firstAlpha = first.manager.add_manifest(manifest).value();
        const std::filesystem::path original = first.manager.registry().binary_path(firstAlpha);
        CONJURE_REQUIRE_OK(first.manager.load(firstAlpha));
        const std::filesystem::path firstFolder = only_instance(cache.path());
        CHECK(holds_copy(firstFolder, 1, original));

        shared_host second(shadow_desc(cache.path()));
        CHECK(holds_copy(firstFolder, 1, original));
        const module_id secondAlpha = second.manager.add_manifest(manifest).value();
        CONJURE_REQUIRE_OK(second.manager.load(secondAlpha));
        const std::vector<instance_folder> folders = instance_folders(cache.path());
        REQUIRE(folders.size() == 2);
        const std::filesystem::path secondFolder =
          folders.front().path == firstFolder ? folders.back().path : folders.front().path;
        CHECK(holds_copy(firstFolder, 1, original));
        CHECK(holds_copy(secondFolder, 1, original));

        CONJURE_REQUIRE_OK(first.manager.reload(firstAlpha, reload_scope::FULL));
        CHECK_FALSE(std::filesystem::exists(firstFolder / "module_alpha" / "1"));
        CHECK(holds_copy(firstFolder, 2, original));
        CHECK(holds_copy(secondFolder, 1, original));

        CONJURE_REQUIRE_OK(second.manager.reload(secondAlpha, reload_scope::FULL));
        CHECK_FALSE(std::filesystem::exists(secondFolder / "module_alpha" / "1"));
        CHECK(holds_copy(secondFolder, 2, original));
        CHECK(holds_copy(firstFolder, 2, original));
        CHECK(instance_folders(cache.path()).size() == 2);
    }

    TEST_CASE("module_manager - shadow copying without a cache directory is BINARY_COPY_FAILED") {
        module_manager_desc desc = shared_desc();
        desc.shadowCopyBinaries = true;
        shared_host host(desc);
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const module_id alpha = host.manager.add_manifest(fixture_manifest("module_alpha")).value();
        const result<void> loaded = host.manager.load(alpha);
        CONJURE_CHECK_ERROR(loaded, module_error::BINARY_COPY_FAILED);
        CHECK(loaded.get_error().message().find("shadowCopyDirectory") != std::string::npos);
        CHECK(host.manager.registry().state(alpha) == module_state::FAILED);
    }

    TEST_CASE("module_manager - an instance folder that cannot be made is BINARY_COPY_FAILED") {
        const conjure::testing::temp_directory cache("modules_shadow_copy_root_file");
        CONJURE_REQUIRE_OK(cache.write_text("root", "a file where the cache should be"));
        const std::filesystem::path root = cache.path() / "root";
        shared_host host(shadow_desc(root));
        conjure::testing::log_capture logs = {};
        logs.allow_errors();
        const module_id alpha = host.manager.add_manifest(fixture_manifest("module_alpha")).value();

        const result<void> loaded = host.manager.load(alpha);
        CONJURE_CHECK_ERROR(loaded, module_error::BINARY_COPY_FAILED);
        CHECK(loaded.get_error().message().find(root.generic_string()) != std::string::npos);
        CHECK(host.manager.registry().state(alpha) == module_state::FAILED);
        CHECK(std::filesystem::is_regular_file(root));
        CHECK(read_bytes(root) == "a file where the cache should be");
    }

    TEST_CASE("module_manager - a directly loaded module keeps its binary locked only where the platform does") {
        const conjure::testing::temp_directory source("modules_shadow_copy_direct_source");
        shared_host host = {};
        const module_id alpha = host.manager.add_manifest(private_alpha(source)).value();
        const std::filesystem::path original = host.manager.registry().binary_path(alpha);
        CONJURE_REQUIRE_OK(host.manager.load(alpha));
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CHECK_FALSE(is_writable(original));
        }
        CONJURE_REQUIRE_OK(host.manager.unload(alpha));
        CHECK(is_writable(original));
    }

    TEST_CASE("regression - code sweep FU-LONGPATH shadow copies past MAX_PATH are made, loaded, cleaned and removed") {
        // The cache and the module lie past Windows' MAX_PATH (260), where its file calls and loader refuse the
        // classic form of a path; Linux and macOS have no such limit, and the case runs the same calls there.
        const conjure::testing::temp_directory source("ms_long_src");
        const conjure::testing::temp_directory cache("ms_long_cache");
        const std::filesystem::path deepCache = long_directory(cache, PAST_MAX_PATH);
        const std::filesystem::path deepSource = long_directory(source, PAST_MAX_PATH);
        const std::filesystem::path staleRelative = deepCache.lexically_relative(cache.path()) / "module_alpha" / "7";
        cache.write_file((staleRelative / "nested" / "stale.txt").generic_string(), "left over");
        const std::filesystem::path manifest =
          copy_fixture_to("module_alpha", deepSource / "module_alpha") / MODULE_MANIFEST_FILE_NAME;
        conjure::testing::log_capture logs = {};
        std::filesystem::path instance = {};
        {
            shared_host host(shadow_desc(deepCache));

            // The manager's construction cleaned the cache.
            CHECK_FALSE(std::filesystem::exists(extended_length_path(deepCache / "module_alpha" / "7")));
            CHECK(logs.count(log_level::WARN) == 0);

            const module_id alpha = host.manager.add_manifest(manifest).value();
            const std::filesystem::path original = host.manager.registry().binary_path(alpha);
            CHECK(original.native().size() > PAST_MAX_PATH);

            CONJURE_REQUIRE_OK(host.manager.load(alpha));
            instance = only_instance(deepCache);
            const std::filesystem::path firstCopy = instance / "module_alpha" / "1" / original.filename();
            const std::filesystem::path secondCopy = instance / "module_alpha" / "2" / original.filename();
            CHECK(firstCopy.native().size() > PAST_MAX_PATH);
            CHECK(std::filesystem::exists(extended_length_path(instance / LOCK_FILE_NAME)));
            CHECK(std::filesystem::exists(extended_length_path(firstCopy)));
            CHECK(is_writable(extended_length_path(original)));
            if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
                CHECK_FALSE(is_writable(extended_length_path(firstCopy)));
            }

            CONJURE_REQUIRE_OK(host.manager.reload(alpha, reload_scope::FULL));
            CHECK_FALSE(std::filesystem::exists(extended_length_path(firstCopy.parent_path())));
            CHECK(std::filesystem::exists(extended_length_path(secondCopy)));

            CONJURE_REQUIRE_OK(host.manager.unload(alpha));
            CHECK_FALSE(std::filesystem::exists(extended_length_path(secondCopy.parent_path())));
        }

        // The destruction removed the instance folder, lock file included.
        CHECK_FALSE(std::filesystem::exists(extended_length_path(instance)));
        CHECK(std::filesystem::is_directory(extended_length_path(deepCache)));
        CHECK(logs.count(log_level::WARN) == 0);
    }
}
