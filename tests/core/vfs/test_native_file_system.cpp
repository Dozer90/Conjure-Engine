#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "vfs_test_helpers.h"

#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/native_file_system.h"
#include "core/vfs/native_platform.h"
#include "core/vfs/vfs_internal.h"

// The ACL case denies access to a file through the operating system directly: std::filesystem::permissions only
// toggles the read-only attribute on Windows, which never refuses a read.
#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>

    #include <AclAPI.h>
#elif CONJURE_PLATFORM_LINUX
    #include <sys/stat.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <ostream>
#include <span>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::core;
using namespace conjure::core::vfs;
using namespace conjure::testing::vfs_helpers;

namespace {
    // Every write bit: removed, the read-only attribute on Windows, no write permission for anyone on POSIX.
    constexpr std::filesystem::perms ANY_WRITE =
      std::filesystem::perms::owner_write | std::filesystem::perms::group_write | std::filesystem::perms::others_write;

    // The answer of is_file_in_use, which must give one.
    [[nodiscard]] bool in_use(const std::filesystem::path &path) {
        const result<bool> asked = is_file_in_use(path);
        CONJURE_REQUIRE_OK(asked);
        return asked.value();
    }

    // Takes every write bit from a file for one scope and gives them back when the scope ends, a failed REQUIRE
    // included: Windows refuses to delete a read-only file, so the temporary folder could not remove it.
    class scoped_read_only_file {
        private:
            std::filesystem::path mPath = {};

        public:
            explicit scoped_read_only_file(std::filesystem::path path)
                : mPath(std::move(path)) {
                std::error_code failure = {};
                std::filesystem::permissions(mPath, ANY_WRITE, std::filesystem::perm_options::remove, failure);
                REQUIRE_FALSE(failure);
            }

            ~scoped_read_only_file() {
                std::error_code ignored = {};
                std::filesystem::permissions(mPath, ANY_WRITE, std::filesystem::perm_options::add, ignored);
            }

            scoped_read_only_file(const scoped_read_only_file &) = delete;
            scoped_read_only_file &operator=(const scoped_read_only_file &) = delete;
    };

    std::vector<std::string> native_entries(const std::filesystem::path &directory) {
        std::vector<std::string> names = {};
        std::error_code ignored = {};
        for (const std::filesystem::directory_entry &entry : std::filesystem::directory_iterator(directory, ignored)) {
            const std::u8string name = entry.path().filename().u8string();
            names.emplace_back(reinterpret_cast<const char *>(name.data()), name.size());
        }
        return names;
    }

    std::string read_native(const std::filesystem::path &path) {
        std::ifstream stream(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    /// <summary>
    /// True when the volume of 'directory' can restrict a file to its owner. Where it cannot (FAT, exFAT, a
    /// mount whose permissions are fixed) a MESSAGE says that the calling case did not run.
    /// </summary>
    bool private_files_supported(const std::filesystem::path &directory) {
        const std::filesystem::path probe = directory / "private_probe.tmp";
        const result<void> written = write_private_file(probe, {});
        std::error_code ignored = {};
        std::filesystem::remove(probe, ignored);
        if (code_of(written) != error_code::UNSUPPORTED) {
            return true;
        }
        MESSAGE("no owner-only files on this volume (" << written.get_error().message() << "): the case did not run");
        return false;
    }

#if CONJURE_PLATFORM_WINDOWS
    // Gives a file a protected, empty DACL, which grants nothing, for one scope. The owner keeps WRITE_DAC, so the
    // destructor can hand the file back its inherited entries (an unprotected empty DACL) before the folder goes.
    class scoped_denied_file {
        private:
            std::wstring mPath = {};
            ACL mEmpty = {};

        public:
            explicit scoped_denied_file(const std::filesystem::path &path)
                : mPath(path.native()) {
                REQUIRE(InitializeAcl(&mEmpty, sizeof(mEmpty), ACL_REVISION) != 0);
                const SECURITY_INFORMATION deny = DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION;
                REQUIRE(SetNamedSecurityInfoW(mPath.data(), SE_FILE_OBJECT, deny, nullptr, nullptr, &mEmpty, nullptr)
                        == ERROR_SUCCESS);
            }

            ~scoped_denied_file() {
                const SECURITY_INFORMATION inherit = DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION;
                SetNamedSecurityInfoW(mPath.data(), SE_FILE_OBJECT, inherit, nullptr, nullptr, &mEmpty, nullptr);
            }

            scoped_denied_file(const scoped_denied_file &) = delete;
            scoped_denied_file &operator=(const scoped_denied_file &) = delete;
    };
#endif
}

TEST_SUITE("core/native_file_system") {

    TEST_CASE("native_file_system - a short staged write names its destination and the system reason") {
        class short_output final : public std::streambuf {
            public:
                bool reportFull = false;

            protected:
                std::streamsize xsputn(const char *, std::streamsize count) override {
                    if (reportFull) {
                        errno = ENOSPC;
                    }
                    return count - 1;
                }
        };
        short_output output = {};
        std::ostream stream(&output);
        const auto bytes = to_bytes("more");
        std::error_code expected = {};
        SUBCASE("the device is full") {
            output.reportFull = true;
            expected = std::error_code(ENOSPC, std::generic_category());
        }
        SUBCASE("a stream that reports no number must not inherit a previous error") {
            expected = std::make_error_code(std::errc::io_error);
            errno = EACCES;
        }
        const auto written = internal::write_copy_piece(stream, bytes, "game.bin");
        CONJURE_CHECK_ERROR(written, error_code::IO_FAILURE);
        REQUIRE_FALSE(written.has_value());
        CHECK(written.get_error().message() == "cannot write 'game.bin': " + system_error_message(expected));
    }

    TEST_CASE("native_file_system - the final copy piece reports delayed errors when flushed") {
        class full_buffer final : public std::streambuf {
            protected:
                std::streamsize xsputn(const char *, std::streamsize count) override {
                    return count;
                }

                int sync() override {
                    errno = ENOSPC;
                    return -1;
                }
        };
        full_buffer buffer = {};
        std::ostream stream(&buffer);
        const auto bytes = to_bytes("last");
        CONJURE_REQUIRE_OK(internal::write_copy_piece(stream, bytes, "game.bin", false));
#if CONJURE_PLATFORM_WINDOWS
        (void) _set_doserrno(ERROR_NOT_READY);   // a stale Windows reason must not win
#endif
        const auto flushed = internal::write_copy_piece(stream, bytes, "game.bin", true);
        CONJURE_CHECK_ERROR(flushed, error_code::IO_FAILURE);
        REQUIRE_FALSE(flushed.has_value());
        const std::error_code full(ENOSPC, std::generic_category());
        CHECK(flushed.get_error().message() == "cannot write 'game.bin': " + system_error_message(full));
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("native_file_system - the device error wins over the C runtime permission error") {
        class not_ready final : public std::streambuf {
            protected:
                std::streamsize xsputn(const char *, std::streamsize) override {
                    (void) _set_doserrno(ERROR_NOT_READY);
                    errno = EACCES;
                    return 0;
                }
        };
        not_ready buffer = {};
        std::ostream stream(&buffer);
        const auto bytes = to_bytes("gone");
        const auto result = internal::write_copy_piece(stream, bytes, "drive.bin");
        CONJURE_CHECK_ERROR(result, error_code::IO_FAILURE);
        REQUIRE_FALSE(result.has_value());
        const std::error_code device(ERROR_NOT_READY, std::system_category());
        CHECK(result.get_error().message() == "cannot write 'drive.bin': " + system_error_message(device));
    }
#endif

    TEST_CASE("native_file_system - a failed staged close keeps a reason without inheriting a stale error") {
        std::ofstream stream = {};
        errno = EACCES;
        const auto closed = internal::close_copy(stream, "stage.bin");
        CONJURE_CHECK_ERROR(closed, error_code::IO_FAILURE);
        REQUIRE_FALSE(closed.has_value());
        const auto message = closed.get_error().message();
        constexpr std::string_view PREFIX = "cannot finish writing 'stage.bin': ";
        CHECK(message.starts_with(PREFIX));
        CHECK(message.size() > PREFIX.size());
        CHECK(message.find(system_error_message(std::error_code(EACCES, std::generic_category()))) ==
          std::string::npos);
    }

    TEST_CASE("native_file_system - a staged open names the destination and reason") {
        testing::temp_directory folder("copy_open");
        CONJURE_REQUIRE_OK(folder.write_text("source", std::string(MIB + 1, 'x')));
        const auto failed = copy_native_file_in_pieces(folder.path() / "source", folder.path() / "gone/out", {});
        CONJURE_CHECK_ERROR(failed, error_code::IO_FAILURE);
        REQUIRE_FALSE(failed.has_value());
        const auto message = failed.get_error().message();
        CHECK(message.find("cannot open") != std::string::npos);
        const auto path = message.find("gone/out': ");
        REQUIRE(path != std::string::npos);
        CHECK(message.size() > path + std::string_view("gone/out': ").size());
    }

    TEST_CASE("native_file_system - a staged copy can stop at a MiB and resume from a clean start") {
        testing::temp_directory folder("native_copy");
        const std::string text(2 * MIB + 19, 'q');
        CONJURE_REQUIRE_OK(folder.write_text("payload", text));
        const auto source = folder.path() / "payload";
        const auto staged = folder.path() / "staged";
        std::vector<u64> amounts = {};
        const auto copy = [&](bool stop) {
            amounts.clear();
            return copy_native_file_in_pieces(source, staged, [&](u64 done, u64 total) {
                CHECK(total == text.size());
                amounts.push_back(done);
                return !stop || done < MIB;
            });
        };
        CONJURE_CHECK_ERROR(copy(true), error_code::CANCELLED);
        CHECK(amounts == std::vector<u64>{0, MIB});
        native_file_system files(folder.path());
        const auto partial = files.stat("staged");
        CONJURE_REQUIRE_OK(partial);
        CHECK(partial->size == MIB);
        CONJURE_REQUIRE_OK(copy(false));
        CHECK(amounts == std::vector<u64>{0, MIB, 2 * MIB, text.size()});
        const auto data = files.read_text_file("staged");
        CONJURE_REQUIRE_OK(data);
        CHECK(*data == text);
        CONJURE_CHECK_ERROR(copy_native_file_in_pieces(source, source, {}), error_code::IO_FAILURE);
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("regression - code sweep F752 a Windows file error retains its code when no system text exists") {
        // A customer-defined code has no Windows message, even when all the installed messages are ASCII.
        constexpr int CUSTOM_CODE = 0x2000F752;
        const std::error_code code(CUSTOM_CODE, std::system_category());
        const error failure = internal::io_error("read", "scene.json", code);
        CHECK(failure.generic_code() == error_code::IO_FAILURE);
        CHECK(failure.message() == "read 'scene.json': Win32 error " + std::to_string(CUSTOM_CODE));
    }
#endif

    TEST_CASE("native_file_system - root is stored normalised without a trailing separator") {
        const native_file_system plain(std::filesystem::path("some") / "root");
        CHECK(plain.root() == std::filesystem::path("some") / "root");

        const native_file_system trailing(std::filesystem::path("some/root/"));
        CHECK(trailing.root() == std::filesystem::path("some") / "root");

        const native_file_system dotted(std::filesystem::path("some/./other/../root"));
        CHECK(dotted.root() == std::filesystem::path("some") / "root");

        CHECK_FALSE(plain.is_read_only());
        CHECK(native_file_system("x", true).is_read_only());
    }

    TEST_CASE("native_file_system - to_native maps relative paths under the root") {
        const std::filesystem::path root = std::filesystem::path("base") / "root";
        const native_file_system fileSystem(root);

        CHECK(fileSystem.to_native("").value() == root);
        CHECK(fileSystem.to_native("/").value() == root);
        CHECK(fileSystem.to_native(".").value() == root);
        CHECK(fileSystem.to_native("a/b.txt").value() == root / "a" / "b.txt");
        CHECK(fileSystem.to_native("/a/b.txt").value() == root / "a" / "b.txt");
        CHECK(fileSystem.to_native(".\\a\\\\b.txt").value() == root / "a" / "b.txt");
        CHECK(fileSystem.to_native("a/../b.txt").value() == root / "b.txt");
        CHECK(fileSystem.to_native("a/b/../..").value() == root);
        // A dot-dot segment is no escape in itself, and neither is a name that merely starts with dots.
        CHECK(fileSystem.to_native("a/..b/c").value() == root / "a" / "..b" / "c");
        // A name made of dots is no escape either. It is not a portable name, so on Windows it maps in the
        // extended-length form, the only one that addresses such an entry; elsewhere that form is the path itself.
        CHECK(fileSystem.to_native("...").value() == native_walk_root(root) / "...");
    }

    TEST_CASE("native_file_system - to_native is lexical: a missing path and a read-only instance map too") {
        testing::temp_directory directory("core_vfs_native");
        const native_file_system writable(directory.path() / "not" / "there");
        const native_file_system readOnly(directory.path() / "not" / "there", true);

        const result<std::filesystem::path> missing = writable.to_native("no/such/file.bin");
        REQUIRE(missing);
        CHECK(*missing == directory.path() / "not" / "there" / "no" / "such" / "file.bin");
        CHECK_FALSE(std::filesystem::exists(directory.path() / "not"));

        const result<std::filesystem::path> fromReadOnly = readOnly.to_native("no/such/file.bin");
        REQUIRE(fromReadOnly);
        CHECK(*fromReadOnly == *missing);
        CHECK(readOnly.to_native("").value() == readOnly.root());
    }

    TEST_CASE("regression - code sweep F241: to_native rejects a path that leaves the root") {
        // to_native mapped any spelling without the check every file method applies, so "../outside.txt" came
        // back as a usable path above the root: an unchecked hole in a class that advertises a sandbox, for
        // any caller that hands the result to a process or a dynamic library. It now returns what the file
        // methods resolve, so an escape is PERMISSION_DENIED and names the offending path.
        testing::temp_directory directory("core_vfs_native");
        directory.write_file("outside.txt", "secret");
        native_file_system fileSystem(directory.path() / "root");
        REQUIRE(fileSystem.write_file("inside.txt", to_bytes("x")));

        constexpr std::array<std::string_view, 12> ESCAPES = {
            "..",
            "../outside.txt",
            "/../outside.txt",
            "..\\outside.txt",
            "inside.txt/../../outside.txt",
            "a/../../outside.txt",
            "./../outside.txt",
            "C:/outside.txt",
            "c:outside.txt",
            "./C:/outside.txt",
            "//server/share/outside.txt",
            "\\\\server\\share\\outside.txt",
        };
        for (const std::string_view escape : ESCAPES) {
            CAPTURE(escape);
            const result<std::filesystem::path> mapped = fileSystem.to_native(escape);
            CHECK(code_of(mapped) == error_code::PERMISSION_DENIED);
            if (!mapped.has_value()) {
                CHECK(mapped.get_error().message().find(escape) != std::string::npos);
            }
        }

        // The absolute path of a file inside the very root. On Windows it starts with a drive letter (or a UNC
        // prefix) and is still an escape. A POSIX absolute path starts with one separator, which means "from
        // the backend root": it is no escape and maps below the root like any relative path.
        const result<std::filesystem::path> inside = fileSystem.to_native("inside.txt");
        REQUIRE(inside);
        CHECK(read_native(*inside) == "x");
        const std::u8string absoluteUtf8 = std::filesystem::absolute(*inside).u8string();
        const std::string absolute(reinterpret_cast<const char *>(absoluteUtf8.data()), absoluteUtf8.size());
        const result<std::filesystem::path> fromAbsolute = fileSystem.to_native(absolute);
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CHECK(code_of(fromAbsolute) == error_code::PERMISSION_DENIED);
        } else {
            REQUIRE(fromAbsolute);
            const std::filesystem::path below = fileSystem.root() / internal::path_from_utf8(absolute).relative_path();
            CHECK(fromAbsolute->lexically_normal() == below.lexically_normal());
        }

        // A read-only instance checks the same way: the denial is about the root, not about writing.
        const native_file_system readOnly(directory.path() / "root", true);
        CHECK(code_of(readOnly.to_native("../outside.txt")) == error_code::PERMISSION_DENIED);
        CHECK(readOnly.to_native("inside.txt").value() == *inside);
    }

    TEST_CASE("native_file_system - to_native beyond the classic Windows limit opens with the standard library") {
        // The mapping comes back in the form the operating system accepts whatever the length (the
        // extended-length form on Windows), so the caller can open what the file system wrote.
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        std::string deep = {};
        const usize rootLength = directory.path().native().size();
        while (rootLength + deep.size() < 200) {
            deep += "a_directory_name_that_is_long_enough_to_matter/";
        }
        const std::string file = deep + "payload_with_a_file_name_long_enough_to_pass_the_classic_limit.bin";
        CHECK(rootLength + deep.size() < 248);
        CHECK(rootLength + file.size() > 262);
        REQUIRE(fileSystem.write_file(file, to_bytes("deep")));

        const result<std::filesystem::path> mapped = fileSystem.to_native(file);
        REQUIRE(mapped);
        CHECK(read_native(*mapped) == "deep");
        REQUIRE(fileSystem.remove(file));
    }

    TEST_CASE("native_file_system - the root directory is created by the first write") {
        testing::temp_directory directory("core_vfs_native");
        const std::filesystem::path root = directory.path() / "not" / "yet" / "there";
        native_file_system fileSystem(root);

        CHECK_FALSE(std::filesystem::exists(root));
        CHECK(code_of(fileSystem.stat("")) == error_code::NOT_FOUND);
        CHECK_FALSE(fileSystem.exists(""));

        REQUIRE(fileSystem.write_file("file.txt", to_bytes("x")));
        CHECK(std::filesystem::is_directory(root));
        CHECK(fileSystem.stat("").value().isDirectory);
    }

    TEST_CASE("native_file_system - files land where to_native says and are readable by the standard library") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());

        REQUIRE(fileSystem.write_file("dir/file.txt", to_bytes("on disk")));

        CHECK(read_native(directory.path() / "dir" / "file.txt") == "on disk");
        CHECK(fileSystem.to_native("dir/file.txt").value() == directory.path() / "dir" / "file.txt");
    }

    TEST_CASE("native_file_system - files written by the standard library are visible") {
        testing::temp_directory directory("core_vfs_native");
        directory.write_file("external/data.txt", "external");
        native_file_system fileSystem(directory.path());

        CHECK(fileSystem.read_text_file("external/data.txt").value() == "external");
        CHECK(enumerate_all(fileSystem, "", enumerate_flags::RECURSIVE).value().paths
              == std::vector<std::string>{"external", "external/data.txt"});
    }

    TEST_CASE("native_file_system - root escapes are rejected even when the target exists on disk") {
        testing::temp_directory directory("core_vfs_native");
        directory.write_file("outside.txt", "secret");
        native_file_system fileSystem(directory.path() / "root");
        REQUIRE(fileSystem.write_file("inside.txt", to_bytes("x")));

        CHECK(code_of(fileSystem.read_file("../outside.txt")) == error_code::PERMISSION_DENIED);
        CHECK(code_of(fileSystem.read_file("/../outside.txt")) == error_code::PERMISSION_DENIED);
        CHECK(code_of(fileSystem.read_file("inside.txt/../../outside.txt")) == error_code::PERMISSION_DENIED);
        CHECK(code_of(fileSystem.stat("..")) == error_code::PERMISSION_DENIED);
        CHECK(code_of(fileSystem.write_file("../written.txt", to_bytes("y"))) == error_code::PERMISSION_DENIED);
        CHECK(code_of(fileSystem.remove("../outside.txt")) == error_code::PERMISSION_DENIED);
        CHECK_FALSE(std::filesystem::exists(directory.path() / "written.txt"));
        CHECK(read_native(directory.path() / "outside.txt") == "secret");

        // The absolute path of a file inside the very same root never reads that file. On Windows its drive
        // letter (or UNC prefix) makes it an escape; a POSIX absolute path starts with one separator, which
        // means "from the backend root", so it names an entry below the root that does not exist.
        const result<std::filesystem::path> inside = fileSystem.to_native("inside.txt");
        REQUIRE(inside);
        const std::u8string absoluteUtf8 = std::filesystem::absolute(*inside).u8string();
        const std::string absolute(reinterpret_cast<const char *>(absoluteUtf8.data()), absoluteUtf8.size());
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CHECK(code_of(fileSystem.read_file(absolute)) == error_code::PERMISSION_DENIED);
        } else {
            CHECK(code_of(fileSystem.read_file(absolute)) == error_code::NOT_FOUND);
        }
    }

    TEST_CASE("native_file_system - UTF-8 file names round-trip through the native file system") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        const std::string name = "d\xC3\xA9j\xC3\xA0 vu/\xE6\x97\xA5\xE6\x9C\xAC.txt";

        REQUIRE(fileSystem.write_file(name, to_bytes("unicode")));

        CHECK(fileSystem.read_text_file(name).value() == "unicode");
        CHECK(enumerate_all(fileSystem, "", enumerate_flags::RECURSIVE).value().paths
              == std::vector<std::string>{"d\xC3\xA9j\xC3\xA0 vu", name});
        CHECK(native_entries(directory.path()) == std::vector<std::string>{"d\xC3\xA9j\xC3\xA0 vu"});
        CHECK(read_native(directory.path() / std::filesystem::path(std::u8string_view(
          reinterpret_cast<const char8_t *>(name.data()),
          name.size()
        ))) == "unicode");
    }

    TEST_CASE("regression - wave4-integration: paths beyond the classic Windows limit are read and written") {
        // A project cache under a deep temporary root crossed 260 characters on Windows and every write
        // failed with "open for writing failed" (MAX_PATH); the native backend now takes the extended-length
        // form for such paths. The directories below stay under the classic directory limit (248, so the
        // recursive enumeration and the fixture's clean-up still walk them) while the file names push the
        // full path past 260 characters wherever the temporary root lives.
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        std::string deep = {};
        const usize rootLength = directory.path().native().size();
        while (rootLength + deep.size() < 200) {
            deep += "a_directory_name_that_is_long_enough_to_matter/";
        }
        const std::string file = deep + "payload_with_a_file_name_long_enough_to_pass_the_classic_limit.bin";
        CHECK(rootLength + deep.size() < 248);
        CHECK(rootLength + file.size() > 262);

        REQUIRE(fileSystem.write_file(file, to_bytes("deep")));
        CHECK(fileSystem.exists(file));
        const result<std::string> read = fileSystem.read_text_file(file);
        REQUIRE(read);
        CHECK(*read == "deep");
        REQUIRE(fileSystem.write_file_atomic(file, to_bytes("deeper")));
        const result<std::string> replaced = fileSystem.read_text_file(file);
        REQUIRE(replaced);
        CHECK(*replaced == "deeper");
        const result<file_stat> info = fileSystem.stat(file);
        REQUIRE(info);
        CHECK(info->size == 6);

        const enumerate_flags allFiles = enumerate_flags::RECURSIVE | enumerate_flags::FILES;
        const result<enumeration> files = enumerate_all(fileSystem, "", allFiles);
        REQUIRE(files);
        CHECK(files->paths.size() == 1);
        REQUIRE(fileSystem.remove(file));
        CHECK_FALSE(fileSystem.exists(file));
    }

    TEST_CASE("regression - review4: a root already in extended-length form serves nested paths") {
        // On Windows the file system used a path carrying the \\?\ prefix as it was, so the forward
        // slashes of the VFS-relative part reached Win32, which takes the extended form literally: every stat,
        // read and write under such a root failed with not-found, however short the path. Elsewhere the prefix
        // does not exist and the case is a plain nested round trip.
        testing::temp_directory directory("core_vfs_native");
        (void) directory.write_file("nested/inner/file.txt", "payload");
        std::filesystem::path root = std::filesystem::absolute(directory.path()).lexically_normal().make_preferred();
#if CONJURE_PLATFORM_WINDOWS
        root = std::filesystem::path(L"\\\\?\\" + root.native());
#endif
        native_file_system fileSystem(root);
        CHECK(fileSystem.exists("nested/inner/file.txt"));
        const result<std::string> read = fileSystem.read_text_file("nested/inner/file.txt");
        REQUIRE(read);
        CHECK(*read == "payload");
        const result<file_stat> info = fileSystem.stat("nested/inner");
        REQUIRE(info);
        CHECK(info->isDirectory);
        REQUIRE(fileSystem.write_file("nested/inner/other.txt", to_bytes("other")));
        CHECK(read_native(directory.path() / "nested" / "inner" / "other.txt") == "other");
        REQUIRE(fileSystem.write_file_atomic("nested/inner/other.txt", to_bytes("replaced")));
        CHECK(read_native(directory.path() / "nested" / "inner" / "other.txt") == "replaced");
    }

    TEST_CASE("regression - review4: a failed write beyond the classic Windows limit names the VFS path") {
        // write_bytes derived its display path with lexically_relative(root); for a native path in extended-length
        // form the root names differ and the result was empty, so every error of the long-path branch read
        // "write '': ...". The display path is now the caller's VFS path on every platform.
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        std::string deep = {};
        const usize rootLength = directory.path().native().size();
        while (rootLength + deep.size() < 200) {
            deep += "a_directory_name_that_is_long_enough_to_matter/";
        }
        const std::string blocker = deep + "a_file_standing_where_a_directory_is_needed_and_long_enough_to_pass.bin";
        CHECK(rootLength + blocker.size() > 262);
        REQUIRE(fileSystem.write_file(blocker, to_bytes("x")));

        const std::string child = blocker + "/child.bin";
        const result<void> written = fileSystem.write_file(child, to_bytes("y"));
        REQUIRE_FALSE(written);
        const std::string &message = written.get_error().message();
        CHECK_MESSAGE(message.find(child) != std::string::npos, message);
        CHECK_MESSAGE(message.find("''") == std::string::npos, message);
        const result<void> atomic = fileSystem.write_file_atomic(child, to_bytes("y"));
        REQUIRE_FALSE(atomic);
        CHECK_MESSAGE(atomic.get_error().message().find(child) != std::string::npos, atomic.get_error().message());
        REQUIRE(fileSystem.remove(blocker));
    }

    TEST_CASE("regression - perf-round: an atomic write whose temporary alone crosses the classic Windows limit") {
        // write_file_atomic builds "<target>.tmp-<uuid>" (41 characters more than the target) after the
        // destination was resolved: a target of 219-247 characters (below the 248-character classic limit)
        // stayed in the classic form while its temporary reached 260 and could not be opened. The
        // integration tests hit it as soon as their
        // build directory was four characters longer. The target below is built to sit just under the
        // limit wherever the temporary root lives; the directory stays under the classic directory limit.
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        constexpr usize TARGET_LENGTH = 247;
        constexpr std::string_view FILE_NAME = "target.bin";
        const usize rootLength = directory.path().native().size();
        REQUIRE(rootLength + 1 + 1 + 1 + FILE_NAME.size() < TARGET_LENGTH);
        const std::string directoryName(TARGET_LENGTH - rootLength - 1 - 1 - FILE_NAME.size(), 'd');
        const std::string file = directoryName + "/" + std::string(FILE_NAME);
        CHECK(rootLength + 1 + file.size() == TARGET_LENGTH);
        CHECK(rootLength + 1 + file.size() + 41 > 262);

        REQUIRE(fileSystem.write_file_atomic(file, to_bytes("first")));
        REQUIRE(fileSystem.write_file_atomic(file, to_bytes("second")));
        const result<std::string> read = fileSystem.read_text_file(file);
        REQUIRE(read);
        CHECK(*read == "second");
        CHECK(native_entries(directory.path() / directoryName) == std::vector<std::string>{std::string(FILE_NAME)});
    }

    TEST_CASE("native_file_system - write_file_atomic leaves exactly the target behind") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        REQUIRE(fileSystem.write_file("out/target.bin", to_bytes("old")));

        REQUIRE(fileSystem.write_file_atomic("out/target.bin", to_bytes("new contents")));

        CHECK(native_entries(directory.path() / "out") == std::vector<std::string>{"target.bin"});
        CHECK(read_native(directory.path() / "out" / "target.bin") == "new contents");
    }

    TEST_CASE("native_file_system - a failed atomic write removes its temporary file") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        REQUIRE(fileSystem.write_file("out/blocker", to_bytes("x")));

        // The parent of the destination is a file, so the temporary cannot even be created.
        CHECK(code_of(fileSystem.write_file_atomic("out/blocker/target.bin", to_bytes("y"))) == error_code::IO_FAILURE);
        CHECK(native_entries(directory.path() / "out") == std::vector<std::string>{"blocker"});
    }

    TEST_CASE("regression - code sweep F243: write_file_atomic flushes the new contents before the swap") {
        // The temporary was written through a stream that was only closed, so its data could still sit in
        // the system cache when the rename reached the disk: a power cut in between left an empty or torn
        // file under the target's name, with the old contents gone. Every atomic write now goes through the
        // platform writer, which flushes the file and counts the files it flushed.
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        const u64 before = internal::flushed_file_count();

        REQUIRE(fileSystem.write_file_atomic("out/save.bin", to_bytes("first")));
        CHECK(internal::flushed_file_count() == before + 1);
        CHECK(read_native(directory.path() / "out" / "save.bin") == "first");

        REQUIRE(fileSystem.write_file_atomic("out/save.bin", to_bytes("second, replacing the first")));
        CHECK(internal::flushed_file_count() == before + 2);
        CHECK(read_native(directory.path() / "out" / "save.bin") == "second, replacing the first");

        REQUIRE(fileSystem.write_file_atomic("out/empty.bin", {}));
        CHECK(internal::flushed_file_count() == before + 3);
        CHECK(fileSystem.stat("out/empty.bin").value().size == 0);

        std::vector<std::string> entries = native_entries(directory.path() / "out");
        std::sort(entries.begin(), entries.end());
        CHECK(entries == std::vector<std::string>{"empty.bin", "save.bin"});
    }

    TEST_CASE("native_file_system - only write_file_atomic pays for a flush") {
        // write_file is for output that can be made again; it keeps the speed of a cached write.
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        REQUIRE(fileSystem.write_file_atomic("kept.bin", to_bytes("kept")));
        const u64 before = internal::flushed_file_count();

        REQUIRE(fileSystem.write_file("scratch.bin", to_bytes("scratch")));
        REQUIRE(fileSystem.write_text_file("scratch.txt", "scratch"));
        REQUIRE(fileSystem.create_directories("made/here"));
        REQUIRE(fileSystem.rename("scratch.bin", "kept.bin"));
        REQUIRE(fileSystem.rename("scratch.txt", "made/here/moved.txt"));
        REQUIRE(fileSystem.remove("kept.bin"));
        CHECK(fileSystem.read_text_file("made/here/moved.txt").value() == "scratch");

        CHECK(internal::flushed_file_count() == before);
    }

    TEST_CASE("native_file_system - a refused atomic write flushes nothing and leaves nothing behind") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        native_file_system readOnly(directory.path(), true);
        REQUIRE(fileSystem.create_directories("out/directory"));
        REQUIRE(fileSystem.write_file("out/blocker", to_bytes("x")));
        const u64 before = internal::flushed_file_count();

        CHECK(code_of(fileSystem.write_file_atomic("out/directory", to_bytes("y"))) == error_code::INVALID_ARGUMENT);
        CHECK(code_of(fileSystem.write_file_atomic("out/blocker/below.bin", to_bytes("y"))) == error_code::IO_FAILURE);
        CHECK(code_of(fileSystem.write_file_atomic("out/bad:name", to_bytes("y"))) == error_code::INVALID_ARGUMENT);
        CHECK(code_of(fileSystem.write_file_atomic("../outside.bin", to_bytes("y"))) == error_code::PERMISSION_DENIED);
        CHECK(code_of(readOnly.write_file_atomic("out/new.bin", to_bytes("y"))) == error_code::PERMISSION_DENIED);

        CHECK(internal::flushed_file_count() == before);
        std::vector<std::string> entries = native_entries(directory.path() / "out");
        std::sort(entries.begin(), entries.end());
        CHECK(entries == std::vector<std::string>{"blocker", "directory"});
        CHECK(read_native(directory.path() / "out" / "blocker") == "x");
    }

    TEST_CASE("native_file_system - a large atomic write arrives whole and a shorter one replaces all of it") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        constexpr usize LARGE_SIZE = 3 * 1024 * 1024 + 17;
        std::vector<std::byte> large(LARGE_SIZE);
        for (usize index = 0; index < large.size(); ++index) {
            large[index] = static_cast<std::byte>((index * 31 + 7) & 0xFF);
        }

        REQUIRE(fileSystem.write_file_atomic("big.bin", large));
        const result<std::vector<std::byte>> read = fileSystem.read_file("big.bin");
        REQUIRE(read);
        CHECK(read->size() == LARGE_SIZE);
        CHECK((*read == large));

        REQUIRE(fileSystem.write_file_atomic("big.bin", to_bytes("small")));
        CHECK(fileSystem.stat("big.bin").value().size == 5);
        CHECK(read_native(directory.path() / "big.bin") == "small");
        CHECK(native_entries(directory.path()) == std::vector<std::string>{"big.bin"});
    }

    TEST_CASE("native_file_system - the flushing writer creates and truncates, and a failure names the VFS path") {
        testing::temp_directory directory("core_vfs_native");
        const std::filesystem::path target = directory.path() / "direct.bin";

        REQUIRE(internal::write_file_flushed(target, to_bytes("a much longer first version"), "vfs/direct.bin"));
        CHECK(read_native(target) == "a much longer first version");
        REQUIRE(internal::write_file_flushed(target, to_bytes("short"), "vfs/direct.bin"));
        CHECK(read_native(target) == "short");
        REQUIRE(internal::write_file_flushed(target, {}, "vfs/direct.bin"));
        CHECK(std::filesystem::file_size(target) == 0);

        // It never creates directories (the file system does that first) and cannot write over one.
        const u64 before = internal::flushed_file_count();
        const result<void> orphan =
          internal::write_file_flushed(directory.path() / "missing" / "orphan.bin", to_bytes("x"), "vfs/orphan.bin");
        REQUIRE_FALSE(orphan);
        CHECK(orphan.get_error().generic_code() == error_code::IO_FAILURE);
        CHECK_MESSAGE(
          orphan.get_error().message().find("open for writing 'vfs/orphan.bin'") != std::string::npos,
          orphan.get_error().message()
        );
        REQUIRE(std::filesystem::create_directory(directory.path() / "occupied"));
        CHECK(code_of(internal::write_file_flushed(directory.path() / "occupied", to_bytes("x"), "vfs/occupied"))
              == error_code::IO_FAILURE);
        CHECK(internal::flushed_file_count() == before);
        CHECK_FALSE(std::filesystem::exists(directory.path() / "missing"));
        CHECK(std::filesystem::is_directory(directory.path() / "occupied"));
    }

    TEST_CASE("native_file_system - only a volume that has no flush at all keeps an atomic write it could not flush") {
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            // ERROR_INVALID_FUNCTION and ERROR_NOT_SUPPORTED are a driver without a flush routine; access
            // denied, a CRC error, a full disk and a device error are flushes that were tried and failed.
            CHECK(internal::flush_is_unsupported(1));
            CHECK(internal::flush_is_unsupported(50));
            CHECK_FALSE(internal::flush_is_unsupported(0));
            CHECK_FALSE(internal::flush_is_unsupported(5));
            CHECK_FALSE(internal::flush_is_unsupported(23));
            CHECK_FALSE(internal::flush_is_unsupported(112));
            CHECK_FALSE(internal::flush_is_unsupported(1117));
        } else {
            CHECK(internal::flush_is_unsupported(static_cast<u32>(EINVAL)));
            CHECK(internal::flush_is_unsupported(static_cast<u32>(ENOTSUP)));
            CHECK_FALSE(internal::flush_is_unsupported(0));
            CHECK_FALSE(internal::flush_is_unsupported(static_cast<u32>(EIO)));
            CHECK_FALSE(internal::flush_is_unsupported(static_cast<u32>(ENOSPC)));
            CHECK_FALSE(internal::flush_is_unsupported(static_cast<u32>(EROFS)));
        }
    }

    TEST_CASE("native_file_system - a volume that cannot flush is reported once per process, not on every save") {
        // The report is latched for the life of the process and cannot be taken back, so the case asks
        // whether an earlier case of a direct run of this executable (an atomic write on a volume
        // without a flush) already used it up; under CTest every case is a process of its own.
        const bool reportedBefore = internal::unflushable_volume_reported();
        const u32 expectedLines = reportedBefore ? 0 : 1;
        testing::log_capture logs = {};

        internal::note_unflushable_volume("project://saves/slot1.bin");
        internal::note_unflushable_volume("project://saves/slot2.bin");
        internal::note_unflushable_volume("project://settings.json");

        CHECK(internal::unflushable_volume_reported());
        CHECK(logs.count(log_level::WARN) == expectedLines);
        CHECK(logs.count() == expectedLines);
        if (!reportedBefore) {
            CHECK(logs.contains(log_level::WARN, "'project://saves/slot1.bin' cannot flush"));
        }

        // Every later save on such a volume is silent, whoever made the first report.
        internal::note_unflushable_volume("project://saves/slot3.bin");
        internal::note_unflushable_volume("project://saves/slot1.bin");
        CHECK(logs.count() == expectedLines);
        CHECK(internal::unflushable_volume_reported());
    }

    TEST_CASE("native_file_system - entries with names that cannot be created are still read, moved and removed") {
        // Creation is strict (code sweep F753), everything else is not: a project made elsewhere, or by
        // another program, may hold such names and must stay readable and cleanable. Windows keeps a
        // trailing dot or space (and, before Windows 11, a device name inside a directory) only for a path in
        // the extended-length form, so the case makes the odd entries through that form of the directory
        // (elsewhere it is the directory itself).
        // The file system has to reach them whichever form its root was given in, so the case runs once
        // under the ordinary root and once under the extended one. Every odd entry is gone again before the
        // fixture cleans up, which it could not do itself.
        testing::temp_directory directory("core_vfs_native");
        const std::filesystem::path literalRoot = native_walk_root(directory.path());
        std::filesystem::path root = directory.path();
        SUBCASE("under an ordinary root") {}
        SUBCASE("under a root in the extended-length form") {
            root = literalRoot;
        }
        native_file_system fileSystem(root);
        const std::array<std::string_view, 4> oddNames = {"aux", "nul.txt", "trailing dot.", "trailing space "};
        for (const std::string_view name : oddNames) {
            CAPTURE(name);
            const std::filesystem::path oddName = internal::path_from_utf8(name);
            REQUIRE(std::filesystem::create_directories(literalRoot / "odd directory." / oddName));
            std::ofstream stream(literalRoot / oddName, std::ios::binary);
            stream << "odd " << name;
            REQUIRE(stream.good());
        }

        const result<enumeration> listing = enumerate_all(fileSystem, "", enumerate_flags::FILES);
        CHECK(code_of(listing) == error_code::NONE);
        const bool listed = listing.has_value()
                            && listing->paths
                                 == std::vector<std::string>{"aux", "nul.txt", "trailing dot.", "trailing space "};
        CHECK(listed);
        const result<enumeration> nested = enumerate_all(fileSystem, "odd directory.", enumerate_flags::DIRECTORIES);
        CHECK(code_of(nested) == error_code::NONE);
        CHECK((nested.has_value() && nested->paths.size() == oddNames.size()));

        for (const std::string_view name : oddNames) {
            CAPTURE(name);
            const std::string expected = "odd " + std::string(name);
            const result<std::string> text = fileSystem.read_text_file(name);
            CHECK((text.has_value() && *text == expected));
            const result<file_stat> info = fileSystem.stat(name);
            CHECK((info.has_value() && info->isRegular && info->size == expected.size()));
            const result<std::unique_ptr<file>> opened = fileSystem.open_read(name);
            CHECK((opened.has_value() && (*opened)->size() == expected.size()));

            // Written to, such a name is a new entry like any other and refused; nothing changes on disk.
            CHECK(code_of(fileSystem.write_file(name, to_bytes("rewritten"))) == error_code::INVALID_ARGUMENT);
            CHECK(code_of(fileSystem.write_file_atomic(name, to_bytes("rewritten"))) == error_code::INVALID_ARGUMENT);
            CHECK(code_of(fileSystem.create_directories(std::string(name) + "/below")) == error_code::INVALID_ARGUMENT);
        }

        // Cleaning up: move one to a portable name, remove the others, remove the directory tree.
        CHECK(code_of(fileSystem.rename("trailing dot.", "trailing dot.txt")) == error_code::NONE);
        const result<std::string> moved = fileSystem.read_text_file("trailing dot.txt");
        CHECK((moved.has_value() && *moved == "odd trailing dot."));
        CHECK(code_of(fileSystem.remove("aux")) == error_code::NONE);
        CHECK(code_of(fileSystem.remove("nul.txt")) == error_code::NONE);
        CHECK(code_of(fileSystem.remove("trailing space ")) == error_code::NONE);
        CHECK(code_of(fileSystem.remove("odd directory./aux")) == error_code::NONE);
        CHECK(code_of(fileSystem.remove_all("odd directory.")) == error_code::NONE);

        const result<enumeration> remaining = enumerate_all(fileSystem, "", enumerate_flags::RECURSIVE);
        CHECK(code_of(remaining) == error_code::NONE);
        CHECK((remaining.has_value() && remaining->paths == std::vector<std::string>{"trailing dot.txt"}));

        // Whatever the checks above found, nothing the fixture cannot remove stays behind.
        std::error_code ignored = {};
        std::filesystem::remove_all(literalRoot / "odd directory.", ignored);
        for (const std::string_view name : oddNames) {
            std::filesystem::remove(literalRoot / internal::path_from_utf8(name), ignored);
        }
    }

    TEST_CASE("regression - code sweep F753: a name Windows would rewrite reaches its own entry, not its neighbour") {
        // The reading and removing calls take any name (decision C12), but the native backend handed a short
        // path to Win32 in the classic form, where a trailing dot or space is dropped. Under an ordinary root
        // "report." therefore named its neighbour "report": stat, read_file and open_read described the wrong
        // file, rename moved it, to_native and enumerate("logs.") led to the neighbour as well, and
        // remove_all("logs.") took the directory "logs". Only a root given in the extended-length form worked.
        // A path with such a name now takes that form whatever its length. Elsewhere the names were always
        // separate entries and the case is a plain round trip.
        constexpr std::string_view DOTTED = "dotted report";
        testing::temp_directory directory("core_vfs_native");
        const std::filesystem::path literalRoot = native_walk_root(directory.path());
        native_file_system fileSystem(directory.path());
        const auto writeLiteral = [&literalRoot](std::string_view relative, std::string_view text) {
            std::filesystem::path target = literalRoot / internal::path_from_utf8(relative);
            std::ofstream stream(target.make_preferred(), std::ios::binary);
            stream << text;
            return stream.good();
        };
        REQUIRE(fileSystem.write_file("report", to_bytes("plain")));
        REQUIRE(fileSystem.write_file("logs/kept.txt", to_bytes("kept")));
        REQUIRE(writeLiteral("report.", DOTTED));
        REQUIRE(std::filesystem::create_directory(literalRoot / "logs."));
        REQUIRE(writeLiteral("logs./inner.txt", "inner"));

        // Each name is an entry of its own: the size, the contents and the on-disk mapping are the dotted one's.
        const result<enumeration> listing = enumerate_all(fileSystem, "", enumerate_flags::NONE);
        const std::vector<std::string> expectedListing = {"logs", "logs.", "report", "report."};
        CHECK((listing.has_value() && listing->paths == expectedListing));
        const result<file_stat> dotted = fileSystem.stat("report.");
        CHECK((dotted.has_value() && dotted->isRegular && dotted->size == DOTTED.size()));
        const result<std::string> dottedText = fileSystem.read_text_file("report.");
        CHECK((dottedText.has_value() && *dottedText == DOTTED));
        {
            const result<std::unique_ptr<file>> opened = fileSystem.open_read("report.");
            CHECK((opened.has_value() && (*opened)->size() == DOTTED.size()));
        }
        const result<std::filesystem::path> mapped = fileSystem.to_native("report.");
        CHECK((mapped.has_value() && read_native(*mapped) == DOTTED));
        const result<enumeration> nested = enumerate_all(fileSystem, "logs.", enumerate_flags::NONE);
        CHECK((nested.has_value() && nested->paths == std::vector<std::string>{"logs./inner.txt"}));
        const result<std::string> innerText = fileSystem.read_text_file("logs./inner.txt");
        CHECK((innerText.has_value() && *innerText == "inner"));

        // Moving and removing the dotted entries leaves the plain ones alone.
        CHECK(code_of(fileSystem.rename("report.", "moved.txt")) == error_code::NONE);
        CHECK_FALSE(fileSystem.exists("report."));
        CHECK(read_native(directory.path() / "report") == "plain");
        CHECK(read_native(directory.path() / "moved.txt") == DOTTED);

        CHECK(writeLiteral("report.", "a second dotted report"));
        CHECK(code_of(fileSystem.remove("report.")) == error_code::NONE);
        CHECK_FALSE(fileSystem.exists("report."));
        CHECK(read_native(directory.path() / "report") == "plain");

        CHECK(code_of(fileSystem.remove_all("logs.")) == error_code::NONE);
        CHECK(read_native(directory.path() / "logs" / "kept.txt") == "kept");
        std::vector<std::string> entries = native_entries(directory.path());
        std::sort(entries.begin(), entries.end());
        CHECK(entries == std::vector<std::string>{"logs", "moved.txt", "report"});

        // Whatever the checks above found, nothing the fixture cannot remove stays behind.
        std::error_code ignored = {};
        std::filesystem::remove(literalRoot / "report.", ignored);
        std::filesystem::remove_all(literalRoot / "logs.", ignored);
    }

    TEST_CASE("native_file_system - the write time changes when a file is rewritten") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        REQUIRE(fileSystem.write_file("clock.txt", to_bytes("one")));
        const u64 before = fileSystem.stat("clock.txt").value().writeTimeNanoseconds;
        REQUIRE(before != 0);

        // File systems stamp with clocks as coarse as two seconds (FAT); keep rewriting until the
        // stamp moves or a generous budget runs out, so the test is fast on NTFS and robust elsewhere.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        u64 after = before;
        while (after <= before && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            REQUIRE(fileSystem.write_file("clock.txt", to_bytes("two")));
            after = fileSystem.stat("clock.txt").value().writeTimeNanoseconds;
        }

        CHECK(after > before);
        CHECK(after - before < 60'000'000'000ull);
    }

    TEST_CASE("native_file_system - an unchanged file reports the same write time on every stat and enumerate") {
        // Asset and file watchers compare write times for equality. The libc++ conversion used to relate the
        // file clock to the system clock through two now() calls, so every stat of an untouched file differed.
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        REQUIRE(fileSystem.write_file("steady.txt", to_bytes("x")));
        const result<file_stat> first = fileSystem.stat("steady.txt");
        REQUIRE(first);

        int mismatches = 0;
        for (int index = 0; index < 100; ++index) {
            const result<file_stat> again = fileSystem.stat("steady.txt");
            if (!again.has_value() || again->writeTimeNanoseconds != first->writeTimeNanoseconds) {
                ++mismatches;
            }
        }
        const result<enumeration> listing = enumerate_all(fileSystem, "", enumerate_flags::FILES);
        REQUIRE(listing);
        REQUIRE(listing->stats.size() == 1);

        CHECK(mismatches == 0);
        CHECK(listing->stats[0].writeTimeNanoseconds == first->writeTimeNanoseconds);
    }

    TEST_CASE(
      "native_file_system - recursive enumerate and remove_all reach entries beyond the classic Windows path limit"
    ) {
        // The walk used to start from the classic form of a short root, so descending past MAX_PATH failed and
        // aborted the whole scan (and remove_all the same way). Four nested 60-character directories put the
        // file past 260 characters wherever the temporary root lives; the fixture's own clean-up cannot walk
        // that deep, so the case removes the tree through the file system, whatever the checks before found.
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        const std::string name(60, 'd');
        const std::string deep = name + "/" + name + "/" + name + "/" + name + "/deep.bin";
        CHECK(directory.path().native().size() + 1 + deep.size() > 262);
        REQUIRE(fileSystem.write_file(deep, to_bytes("deep")));

        const enumerate_flags allFiles = enumerate_flags::RECURSIVE | enumerate_flags::FILES;
        const result<enumeration> files = enumerate_all(fileSystem, "", allFiles);
        CHECK(code_of(files) == error_code::NONE);
        const bool listed = files.has_value() && files->paths == std::vector<std::string>{deep};
        CHECK(listed);

        CHECK(code_of(fileSystem.remove_all(name)) == error_code::NONE);
        CHECK_FALSE(fileSystem.exists(name));
    }

    TEST_CASE(
      "native_file_system - replace falls back to MoveFileExW for every error code that means no POSIX rename"
    ) {
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            // ERROR_INVALID_FUNCTION (SMB/NAS redirectors, some FAT/exFAT drivers), ERROR_NOT_SUPPORTED and
            // ERROR_INVALID_PARAMETER mean the volume has no POSIX rename; ERROR_ACCESS_DENIED is an ACL refusal
            // or a delete-pending target that MoveFileExW would refuse just the same.
            CHECK(core::vfs::internal::rename_falls_back_to_move(1));
            CHECK(core::vfs::internal::rename_falls_back_to_move(50));
            CHECK(core::vfs::internal::rename_falls_back_to_move(87));
            CHECK_FALSE(core::vfs::internal::rename_falls_back_to_move(5));
            CHECK_FALSE(core::vfs::internal::rename_falls_back_to_move(0));
        } else {
            CHECK_FALSE(core::vfs::internal::rename_falls_back_to_move(1));
        }
    }

    TEST_CASE("native_file_system - a held reader does not stop the standard library from seeing a replaced file") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        REQUIRE(fileSystem.write_file("held.txt", to_bytes("old")));
        const result<std::unique_ptr<file>> opened = fileSystem.open_read("held.txt");
        REQUIRE(opened);

        REQUIRE(fileSystem.write_file_atomic("held.txt", to_bytes("new contents")));
        CHECK(read_native(directory.path() / "held.txt") == "new contents");
        CHECK(native_entries(directory.path()) == std::vector<std::string>{"held.txt"});

        REQUIRE(fileSystem.remove("held.txt"));
        CHECK(native_entries(directory.path()).empty());

        std::array<std::byte, 3> buffer = {};
        REQUIRE((*opened)->read_at(0, buffer).value() == 3);
        CHECK(to_string(buffer) == "old");
    }

    TEST_CASE("native_file_system - read_file sees the bytes on disk even when the file changed since it was stat'ed") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        REQUIRE(fileSystem.write_file("grow.txt", to_bytes("short")));
        directory.write_file("grow.txt", "a longer replacement");

        CHECK(fileSystem.read_text_file("grow.txt").value() == "a longer replacement");
        CHECK(fileSystem.open_read("grow.txt").value()->size() == 20);
    }

    TEST_CASE("native_file_system - the write time is close to the system clock") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());

        const auto now = std::chrono::system_clock::now().time_since_epoch();
        const u64 nowNanoseconds = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
        REQUIRE(fileSystem.write_file("stamp.txt", to_bytes("x")));
        const u64 stamp = fileSystem.stat("stamp.txt").value().writeTimeNanoseconds;

        const u64 difference = stamp > nowNanoseconds ? stamp - nowNanoseconds : nowNanoseconds - stamp;
        CHECK(difference < 60'000'000'000ull);
    }

    TEST_CASE("native_file_system - enumerate reports entry stats and skips nothing in a mixed directory") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        REQUIRE(fileSystem.write_file("mixed/b.txt", to_bytes("bb")));
        REQUIRE(fileSystem.create_directories("mixed/a"));
        REQUIRE(fileSystem.write_file("mixed/c.txt", to_bytes("c")));

        const result<enumeration> listing = enumerate_all(fileSystem, "mixed", enumerate_flags::NONE);
        REQUIRE(listing);
        REQUIRE(listing->paths == std::vector<std::string>{"mixed/a", "mixed/b.txt", "mixed/c.txt"});
        CHECK(listing->stats[0].isDirectory);
        CHECK(listing->stats[1].size == 2);
        CHECK(listing->stats[1].writeTimeNanoseconds != 0);
        CHECK(listing->stats[2].size == 1);
    }

    TEST_CASE("native_file_system - read-only instances share the directory with writable ones") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system writable(directory.path());
        native_file_system readOnly(directory.path(), true);

        REQUIRE(writable.write_file("shared.txt", to_bytes("shared")));
        CHECK(readOnly.read_text_file("shared.txt").value() == "shared");
        CHECK(code_of(readOnly.write_file("shared.txt", to_bytes("x"))) == error_code::PERMISSION_DENIED);
        CHECK(code_of(readOnly.create_directories("dir")) == error_code::PERMISSION_DENIED);
        CHECK(readOnly.is_read_only());
        CHECK_FALSE(writable.is_read_only());
    }

    TEST_CASE("native_file_system - open_read handles see the size at open time and can be read concurrently") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());
        std::string contents = {};
        for (int index = 0; index < 1000; ++index) {
            contents += std::to_string(index % 10);
        }
        REQUIRE(fileSystem.write_file("big.bin", to_bytes(contents)));

        const result<std::unique_ptr<file>> opened = fileSystem.open_read("big.bin");
        REQUIRE(opened);
        file &handle = **opened;
        CHECK(handle.size() == 1000);

        std::atomic<int> failures = 0;
        std::vector<std::thread> threads = {};
        for (int threadIndex = 0; threadIndex < 4; ++threadIndex) {
            threads.emplace_back([&handle, &failures, threadIndex] {
                std::vector<std::byte> buffer(7);
                for (int iteration = 0; iteration < 200; ++iteration) {
                    const u64 offset = static_cast<u64>((threadIndex * 37 + iteration * 11) % 994);
                    const result<usize> read = handle.read_at(offset, buffer);
                    if (!read.has_value() || *read != 7) {
                        ++failures;
                        continue;
                    }
                    for (usize index = 0; index < 7; ++index) {
                        const char expected = static_cast<char>('0' + static_cast<int>((offset + index) % 10));
                        if (static_cast<char>(buffer[index]) != expected) {
                            ++failures;
                        }
                    }
                }
            });
        }
        for (std::thread &thread : threads) {
            thread.join();
        }
        CHECK(failures.load() == 0);
    }

    TEST_CASE("native_file_system - one instance serves many threads at once") {
        testing::temp_directory directory("core_vfs_native");
        native_file_system fileSystem(directory.path());

        std::atomic<int> failures = 0;
        std::vector<std::thread> threads = {};
        for (int threadIndex = 0; threadIndex < 4; ++threadIndex) {
            threads.emplace_back([&fileSystem, &failures, threadIndex] {
                for (int index = 0; index < 25; ++index) {
                    const std::string path = "t" + std::to_string(threadIndex) + "/f" + std::to_string(index) + ".txt";
                    const std::string payload = std::to_string(threadIndex * 1000 + index);
                    if (!fileSystem.write_file_atomic(path, to_bytes(payload))) {
                        ++failures;
                        continue;
                    }
                    const result<std::string> read = fileSystem.read_text_file(path);
                    if (!read.has_value() || *read != payload) {
                        ++failures;
                    }
                }
            });
        }
        for (std::thread &thread : threads) {
            thread.join();
        }

        CHECK(failures.load() == 0);
        const enumerate_flags allFiles = enumerate_flags::RECURSIVE | enumerate_flags::FILES;
        const result<enumeration> files = enumerate_all(fileSystem, "", allFiles);
        REQUIRE(files);
        CHECK(files->paths.size() == 100);
    }

    TEST_CASE("write_private_file - writes the data into a file only its owner may open") {
        const testing::temp_directory directory = {};
        const std::filesystem::path target = directory.path() / "secret.txt";
        if (!private_files_supported(directory.path())) {
            return;
        }

        CONJURE_REQUIRE_OK(write_private_file(target, to_bytes("the token\n")));
        CHECK(read_native(target) == "the token\n");
        const result<bool> isPrivate = is_private_file(target);
        CONJURE_REQUIRE_OK(isPrivate);
        CHECK(*isPrivate);
        // Only the target is left: the temporary took its place.
        CHECK(native_entries(directory.path()) == std::vector<std::string>{"secret.txt"});

        if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
            // The mode bits themselves, read without the engine: read and write for the owner, nothing else.
            // On Windows permissions() only mirrors the read-only attribute; there is_private_file above read
            // the access control list back from the file.
            std::error_code ignored = {};
            const std::filesystem::perms mode = std::filesystem::status(target, ignored).permissions();
            CHECK(mode == (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
        }
    }

    TEST_CASE("write_private_file - an empty payload and a large one both arrive whole and private") {
        const testing::temp_directory directory = {};
        if (!private_files_supported(directory.path())) {
            return;
        }
        const std::filesystem::path empty = directory.path() / "empty.bin";
        CONJURE_REQUIRE_OK(write_private_file(empty, {}));
        CHECK(std::filesystem::file_size(empty) == 0);
        CHECK(is_private_file(empty).value_or(false));

        const std::string payload(3 * 1024 * 1024 + 17, 'z');
        const std::filesystem::path large = directory.path() / "large.bin";
        CONJURE_REQUIRE_OK(write_private_file(large, to_bytes(payload)));
        CHECK(read_native(large) == payload);
        CHECK(is_private_file(large).value_or(false));
    }

    TEST_CASE("write_private_file - replaces a file that was open to others and keeps none of its permissions") {
        const testing::temp_directory directory = {};
        if (!private_files_supported(directory.path())) {
            return;
        }
        const std::filesystem::path target = directory.path() / "shared.txt";
        {
            std::ofstream stream(target, std::ios::binary);
            stream << "written by the standard library, a longer text than the replacement";
        }
        // Whatever the umask of the machine: the group and others may read the old file. (On Windows the call
        // changes nothing; an ordinary file there carries the entries its folder hands down.)
        std::error_code ignored = {};
        const std::filesystem::perms open = std::filesystem::perms::owner_all | std::filesystem::perms::group_read
                                            | std::filesystem::perms::others_read;
        std::filesystem::permissions(target, open, ignored);
        const result<bool> before = is_private_file(target);
        CONJURE_REQUIRE_OK(before);
        CHECK_FALSE(*before);

        CONJURE_REQUIRE_OK(write_private_file(target, to_bytes("new")));
        CHECK(read_native(target) == "new");
        CHECK(is_private_file(target).value_or(false));
        CHECK(native_entries(directory.path()) == std::vector<std::string>{"shared.txt"});

        // And again over the private file itself: a second session writes its own secret.
        CONJURE_REQUIRE_OK(write_private_file(target, to_bytes("newer")));
        CHECK(read_native(target) == "newer");
        CHECK(is_private_file(target).value_or(false));
    }

    TEST_CASE("write_private_file - a symbolic link at the path is replaced, and the file it named is not written") {
        const testing::temp_directory directory = {};
        if (!private_files_supported(directory.path())) {
            return;
        }
        const std::filesystem::path victim = directory.path() / "victim.txt";
        const std::filesystem::path link = directory.path() / "link.txt";
        {
            std::ofstream stream(victim, std::ios::binary);
            stream << "untouched";
        }
        std::error_code linkError = {};
        std::filesystem::create_symlink(victim, link, linkError);
        if (linkError) {
            // Windows creates symbolic links only for administrators or in developer mode.
            MESSAGE("this account cannot create a symbolic link (" << linkError.message() << "): the case did not run");
            return;
        }
        const result<bool> linkIsPrivate = is_private_file(link);
        CONJURE_REQUIRE_OK(linkIsPrivate);
        CHECK_FALSE(*linkIsPrivate);

        CONJURE_REQUIRE_OK(write_private_file(link, to_bytes("secret")));
        CHECK(read_native(victim) == "untouched");
        CHECK(read_native(link) == "secret");
        std::error_code ignored = {};
        CHECK_FALSE(std::filesystem::is_symlink(std::filesystem::symlink_status(link, ignored)));
        CHECK(is_private_file(link).value_or(false));
    }

    TEST_CASE("write_private_file - a directory at the path and a missing folder are refused, nothing is left behind") {
        const testing::temp_directory directory = {};
        const std::filesystem::path folder = directory.path() / "folder";
        std::filesystem::create_directories(folder);

        CHECK(code_of(write_private_file(folder, to_bytes("x"))) == error_code::INVALID_ARGUMENT);
        CHECK(std::filesystem::is_directory(folder));
        CHECK(native_entries(folder).empty());
        // No file name at all: an empty path, and a path that ends in a separator below a folder that exists.
        CHECK(code_of(write_private_file(std::filesystem::path(), to_bytes("x"))) == error_code::INVALID_ARGUMENT);
        CHECK(code_of(write_private_file(folder / "", to_bytes("x"))) == error_code::INVALID_ARGUMENT);
        CHECK(native_entries(folder).empty());

        const result<void> orphan = write_private_file(directory.path() / "missing" / "secret.txt", to_bytes("x"));
        CHECK(code_of(orphan) == error_code::IO_FAILURE);
        CHECK_FALSE(std::filesystem::exists(directory.path() / "missing"));
        CHECK(native_entries(directory.path()) == std::vector<std::string>{"folder"});
    }

    TEST_CASE("create_private_file - refuses a path that exists and leaves the entry as it was") {
        const testing::temp_directory directory = {};
        const std::filesystem::path existing = directory.path() / "existing.txt";
        {
            std::ofstream stream(existing, std::ios::binary);
            stream << "mine";
        }
        // The exclusive creation is what keeps a planted file or link from being written through.
        const result<void> refused = internal::create_private_file(existing, to_bytes("secret"), "existing.txt");
        CHECK(code_of(refused) == error_code::IO_FAILURE);
        CHECK(read_native(existing) == "mine");
        CHECK(native_entries(directory.path()) == std::vector<std::string>{"existing.txt"});
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("regression - ci-402cd23: a file its ACL refuses reads as IO_FAILURE, not NOT_FOUND") {
        // Windows also answers "access denied" while a file is being deleted. The backend told the two apart with a
        // zero-access open, which an empty DACL refuses too (CreateFileW adds SYNCHRONIZE), so a refused file read
        // as missing. The probe is now an attribute query, which the folder's list right answers; when it answers,
        // the lookup is tried again (another file may have taken a deleted name), and a refusal that repeats on
        // every attempt is reported as one.
        testing::temp_directory directory("core_vfs_native");
        if (!private_files_supported(directory.path())) {
            return;
        }
        native_file_system fileSystem(directory.path());
        REQUIRE(fileSystem.write_file("locked.bin", to_bytes("secret")));
        const scoped_denied_file denied(directory.path() / "locked.bin");

        const result<std::unique_ptr<file>> opened = fileSystem.open_read("locked.bin");
        CHECK(code_of(opened) == error_code::IO_FAILURE);
        CHECK(code_of(fileSystem.read_file("locked.bin")) == error_code::IO_FAILURE);
        CHECK(fileSystem.exists("locked.bin"));
    }
#endif

    TEST_CASE("is_private_file - a missing path is NOT_FOUND, a folder and an ordinary file are not private") {
        const testing::temp_directory directory = {};
        CHECK(code_of(is_private_file(directory.path() / "nothing.txt")) == error_code::NOT_FOUND);
        CHECK(code_of(is_private_file(directory.path() / "no_folder" / "nothing.txt")) == error_code::NOT_FOUND);

        const result<bool> folder = is_private_file(directory.path());
        CONJURE_REQUIRE_OK(folder);
        CHECK_FALSE(*folder);

        const std::filesystem::path ordinary = directory.path() / "ordinary.txt";
        {
            std::ofstream stream(ordinary, std::ios::binary);
            stream << "x";
        }
        std::error_code ignored = {};
        const std::filesystem::perms open = std::filesystem::perms::owner_all | std::filesystem::perms::others_read;
        std::filesystem::permissions(ordinary, open, ignored);
        const result<bool> plain = is_private_file(ordinary);
        CONJURE_REQUIRE_OK(plain);
        CHECK_FALSE(*plain);
    }

    TEST_CASE("write_native_file_atomic - replaces an on-disk file in one step and flushes it") {
        const testing::temp_directory directory("core_vfs_native");
        const std::filesystem::path target = directory.write_file("save.bin", "old contents, longer than the new");
        native_file_system fileSystem(directory.path());
        const result<std::unique_ptr<file>> held = fileSystem.open_read("save.bin");
        CONJURE_REQUIRE_OK(held);
        const u64 before = internal::flushed_file_count();

        CONJURE_REQUIRE_OK(write_native_file_atomic(target, to_bytes("new contents")));

        CHECK(internal::flushed_file_count() == before + 1);
        // The reader opened the old file, and the old file is what it still reads, all of it.
        std::vector<std::byte> oldBytes(static_cast<usize>(held.value()->size()));
        const result<usize> read = held.value()->read_at(0, oldBytes);
        CONJURE_REQUIRE_OK(read);
        CHECK(read.value() == oldBytes.size());
        CHECK(to_string(oldBytes) == "old contents, longer than the new");
        CHECK(read_native(target) == "new contents");
        CHECK(native_entries(directory.path()) == std::vector<std::string>{"save.bin"});
    }

    TEST_CASE(
      "write_native_file_atomic - an empty path or a directory at the path is INVALID_ARGUMENT, a file as parent is "
      "IO_FAILURE, and nothing is left behind"
    ) {
        const testing::temp_directory directory("core_vfs_native");
        const std::filesystem::path blocker = directory.write_file("blocker", "x");
        const std::filesystem::path folder = directory.path() / "folder";
        std::error_code ignored = {};
        REQUIRE(std::filesystem::create_directories(folder, ignored));
        const u64 before = internal::flushed_file_count();

        SUBCASE("an empty path") {
            const result<void> written = write_native_file_atomic(std::filesystem::path(), to_bytes("y"));
            CONJURE_CHECK_ERROR(written, error_code::INVALID_ARGUMENT);
        }
        SUBCASE("a path that ends in a separator") {
            CONJURE_CHECK_ERROR(write_native_file_atomic(folder / "", to_bytes("y")), error_code::INVALID_ARGUMENT);
            CONJURE_CHECK_ERROR(
              write_native_file_atomic(directory.path() / "new_folder" / "", to_bytes("y")),
              error_code::INVALID_ARGUMENT
            );
        }
        SUBCASE("a directory at the path") {
            const result<void> written = write_native_file_atomic(folder, to_bytes("y"));
            CONJURE_CHECK_ERROR(written, error_code::INVALID_ARGUMENT);
            CHECK(written.get_error().message().find("folder") != std::string::npos);
        }
        SUBCASE("a file as the parent") {
            const result<void> written = write_native_file_atomic(blocker / "below.bin", to_bytes("y"));
            CONJURE_CHECK_ERROR(written, error_code::IO_FAILURE);
            CHECK(written.get_error().message().find("below.bin") != std::string::npos);
        }
        SUBCASE("a file further up") {
            const result<void> written = write_native_file_atomic(blocker / "deeper" / "below.bin", to_bytes("y"));
            CONJURE_CHECK_ERROR(written, error_code::IO_FAILURE);
            CHECK(written.get_error().message().find("below.bin") != std::string::npos);
        }

        CHECK(internal::flushed_file_count() == before);
        std::vector<std::string> entries = native_entries(directory.path());
        std::sort(entries.begin(), entries.end());
        CHECK(entries == std::vector<std::string>{"blocker", "folder"});
        CHECK(native_entries(folder).empty());
        CHECK(read_native(blocker) == "x");
    }

    TEST_CASE("write_native_file_atomic - a relative path is resolved against the working directory") {
        const testing::temp_directory directory("core_vfs_native");
        const std::filesystem::path target = directory.path() / "nested" / "relative.bin";
        std::error_code failure = {};
        const std::filesystem::path workingDirectory = std::filesystem::current_path(failure);
        std::filesystem::path relativeFolder = {};
        if (!failure) {
            relativeFolder = std::filesystem::relative(directory.path(), workingDirectory, failure);
        }
        if (failure || relativeFolder.empty()) {
            // Windows only: no relative path leads from one drive to another.
            MESSAGE("the temporary folder is not reachable from the working directory by a relative path (another "
                    "drive): only the absolute path was written");
            CONJURE_REQUIRE_OK(write_native_file_atomic(target, to_bytes("absolute")));
            CHECK(read_native(target) == "absolute");
            CHECK(native_entries(target.parent_path()) == std::vector<std::string>{"relative.bin"});
            return;
        }
        REQUIRE(relativeFolder.is_relative());

        CONJURE_REQUIRE_OK(write_native_file_atomic(relativeFolder / "nested" / "relative.bin", to_bytes("relative")));

        CHECK(read_native(target) == "relative");
        CHECK(native_entries(target.parent_path()) == std::vector<std::string>{"relative.bin"});
        CHECK(native_entries(directory.path()) == std::vector<std::string>{"nested"});
    }

    TEST_CASE("regression - #214 an atomic replace refuses a read-only file and leaves both files as they were") {
        const testing::temp_directory directory("core_vfs_native");
        const std::filesystem::path target = directory.write_file("save.bin", "the kept contents");
        // No write bit for anyone: the read-only attribute on Windows, mode 0444 or less on POSIX.
        const scoped_read_only_file readOnly(target);
        native_file_system fileSystem(directory.path());
        std::vector<std::string> expected = {"save.bin"};
        result<void> refused = result<void>::success();
        bool supported = true;

        SUBCASE("write_file_atomic") {
            refused = fileSystem.write_file_atomic("save.bin", to_bytes("replaced"));
        }
        SUBCASE("write_native_file_atomic") {
            refused = write_native_file_atomic(target, to_bytes("replaced"));
        }
        SUBCASE("write_private_file") {
            supported = private_files_supported(directory.path());
            if (supported) {
                refused = write_private_file(target, to_bytes("replaced"));
            }
        }
        SUBCASE("rename over it") {
            directory.write_file("source.bin", "the moving contents");
            expected.push_back("source.bin");
            refused = fileSystem.rename("source.bin", "save.bin");
            CHECK(read_native(directory.path() / "source.bin") == "the moving contents");
        }

        if (!supported) {
            return;
        }
        CONJURE_CHECK_ERROR(refused, error_code::IO_FAILURE);
        if (!refused.has_value()) {
            CHECK(refused.get_error().message().find("read-only") != std::string::npos);
            CHECK(refused.get_error().message().find("save.bin") != std::string::npos);
        }
        CHECK(read_native(target) == "the kept contents");
        // The temporaries of the atomic writes are gone again.
        std::vector<std::string> entries = native_entries(directory.path());
        std::sort(entries.begin(), entries.end());
        CHECK(entries == expected);
    }

    TEST_CASE("regression - code sweep F190 a refused save in a folder past MAX_PATH names its files in the usual "
      "form") {
        const testing::temp_directory directory("core_vfs_native");
        const std::filesystem::path deep = directory.deep();
        const std::string relative = deep.lexically_relative(directory.path()).generic_string();
        CONJURE_REQUIRE_OK(directory.write_text(relative + "/save.bin", "the kept contents"));
        const std::filesystem::path target = deep / "save.bin";
        const scoped_read_only_file readOnly(testing::extended_length_path(target));
        result<void> refused = result<void>::success();

        SUBCASE("write_file_atomic") {
            native_file_system fileSystem(deep);
            refused = fileSystem.write_file_atomic("save.bin", to_bytes("replaced"));
        }
        SUBCASE("write_native_file_atomic") {
            refused = write_native_file_atomic(target, to_bytes("replaced"));
        }
        SUBCASE("write_private_file") {
            if (!private_files_supported(directory.path())) {
                return;
            }
            refused = write_private_file(target, to_bytes("replaced"));
        }

        CONJURE_CHECK_ERROR(refused, error_code::IO_FAILURE);
        REQUIRE_FALSE(refused.has_value());
        const std::string message = refused.get_error().message();
        CAPTURE(message);
        CHECK(message.find("read-only") != std::string::npos);
        CHECK(message.find(vfs::internal::path_to_utf8(target)) != std::string::npos);
        CHECK(message.find('?') == std::string::npos);
        CHECK(read_native(testing::extended_length_path(target)) == "the kept contents");
    }

    TEST_CASE("replace_file - any write bit lets a file be replaced, only a file with none is read-only") {
        const testing::temp_directory directory("core_vfs_native");
        const std::filesystem::path target = directory.write_file("target.bin", "old");
        // The owner's own write bit is gone but the group's is set: not read-only by the rule (on Windows the call
        // leaves the attribute clear, since a write bit remains).
        std::error_code ignored = {};
        std::filesystem::permissions(
          target,
          std::filesystem::perms::owner_read | std::filesystem::perms::group_write,
          std::filesystem::perm_options::replace,
          ignored
        );
        REQUIRE_FALSE(ignored);
        const std::filesystem::path source = directory.write_file("source.bin", "new");
        CONJURE_REQUIRE_OK(internal::replace_file(source, target));
        CHECK(read_native(target) == "new");
        CHECK(native_entries(directory.path()) == std::vector<std::string>{"target.bin"});

        // The replacement is a new file with its own mode; take every write bit from it and try again.
        const scoped_read_only_file readOnly(target);
        const std::filesystem::path second = directory.write_file("second.bin", "newer");
        CONJURE_CHECK_ERROR(internal::replace_file(second, target), error_code::IO_FAILURE);
        CHECK(read_native(target) == "new");
        CHECK(read_native(second) == "newer");
    }

    TEST_CASE("replace_file - a symbolic link to a read-only file is replaced, and the file it named is kept") {
        // The link is judged by itself (lstat on POSIX, the link's own attributes on Windows), never by the file it
        // names, so the replace goes through and the read-only file stays as it was.
        const testing::temp_directory directory("core_vfs_native");
        const std::filesystem::path victim = directory.write_file("victim.bin", "untouched");
        const scoped_read_only_file readOnly(victim);
        const std::filesystem::path link = directory.path() / "link.bin";
        std::error_code linkError = {};
        std::filesystem::create_symlink(victim, link, linkError);
        if constexpr (CONJURE_PLATFORM_WINDOWS != 0) {
            if (linkError) {
                // Windows creates symbolic links only for administrators or in developer mode.
                MESSAGE("this account cannot create a symbolic link (" << linkError.message()
                                                                         << "): the case did not run");
                return;
            }
        }
        REQUIRE_FALSE(linkError);

        CONJURE_REQUIRE_OK(write_native_file_atomic(link, to_bytes("in place of the link")));
        std::error_code ignored = {};
        CHECK_FALSE(std::filesystem::is_symlink(std::filesystem::symlink_status(link, ignored)));
        CHECK(read_native(link) == "in place of the link");
        CHECK(read_native(victim) == "untouched");
    }

    TEST_CASE("list_native_directory - each entry comes with its own kind and a link is never followed") {
        const testing::temp_directory directory("core_vfs_list_native");
        CONJURE_REQUIRE_OK(directory.write_text("listed/file.txt", "file"));
        CONJURE_REQUIRE_OK(directory.write_text("listed/folder/inner.txt", "inner"));
        CONJURE_REQUIRE_OK(directory.write_text("target/keep.txt", "target"));
        const std::filesystem::path listed = directory.file("listed");
        const std::string failure = testing::link_folder(directory.file("target"), listed / "link");
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);

        const result<std::vector<native_entry>> entries = list_native_directory(listed);

        CONJURE_REQUIRE_OK(entries);
        REQUIRE(entries->size() == 3);
        const auto kind_of = [&entries](const std::filesystem::path &path) {
            const auto same = [&path](const native_entry &entry) {
                return entry.path == path;
            };
            const auto found = std::find_if(entries->begin(), entries->end(), same);
            REQUIRE(found != entries->end());
            return found->kind;
        };
        CHECK(kind_of(listed / "file.txt") == native_entry_kind::REGULAR_FILE);
        CHECK(kind_of(listed / "folder") == native_entry_kind::DIRECTORY);
        CHECK(kind_of(listed / "link") == native_entry_kind::LINK);
    }

    TEST_CASE("list_native_directory - a missing folder is NOT_FOUND and a file is IO_FAILURE naming it") {
        const testing::temp_directory directory("core_vfs_list_native_refused");
        CONJURE_REQUIRE_OK(directory.write_text("file.txt", "file"));

        CHECK(code_of(list_native_directory(directory.file("missing"))) == error_code::NOT_FOUND);
        const result<std::vector<native_entry>> file = list_native_directory(directory.file("file.txt"));
        CONJURE_CHECK_ERROR(file, error_code::IO_FAILURE);
        if (!file.has_value()) {
            CHECK(file.get_error().message().find("file.txt") != std::string::npos);
        }
    }

    TEST_CASE("regression - F756 a file that came to the place in the last moment is not replaced by a move") {
        const testing::temp_directory directory("core_vfs_move_onto");
        CONJURE_REQUIRE_OK(directory.write_text("source.txt", "source"));
        CONJURE_REQUIRE_OK(directory.write_text("target.txt", "somebody else's"));
        const std::filesystem::path source = directory.file("source.txt");
        const std::filesystem::path target = directory.file("target.txt");
        // Past the check of move_native_entry, which saw a free place.
        const result<void> refused = internal::move_entry(source, target, "source.txt");
        CHECK(code_of(refused) == error_code::ALREADY_EXISTS);
        CHECK(read_native(source) == "source");
        CHECK(read_native(target) == "somebody else's");
        CONJURE_REQUIRE_OK(remove_native_entry(target));
        CONJURE_REQUIRE_OK(internal::move_entry(source, target, "source.txt"));
        CHECK(read_native(target) == "source");
        CHECK_FALSE(std::filesystem::exists(source));
    }

    TEST_CASE("remove_native_entry_below - cleanup stays in the opened tree and never follows its links") {
        const testing::temp_directory project("undo_tree");
        const testing::temp_directory outside("other");
        const auto root = project.path();
        CONJURE_REQUIRE_OK(project.write_text("session/files/inner", "kept"));
        CONJURE_REQUIRE_OK(outside.write_text("important", "unrelated"));
        const auto link = root / "session/files/link";
        const auto made = testing::link_folder(outside.path(), link);
        REQUIRE_MESSAGE(made.empty(), made);
        for (const auto mode : {native_cleanup::ENTRY, native_cleanup::TREE}) {
            CONJURE_CHECK_ERROR(
              remove_native_entry_below(root, "session/files/link/important", mode), error_code::INVALID_ARGUMENT
            );
        }
        CHECK_FALSE(remove_native_entry_below(root, "session/files", native_cleanup::ENTRY).has_value());
        CHECK(read_native(root / "session/files/inner") == "kept");
        std::error_code error = {};
        std::filesystem::permissions(
          root / "session/files/inner",
          std::filesystem::perms::owner_write,
          std::filesystem::perm_options::remove,
          error
        );
        REQUIRE_FALSE(error);
        CONJURE_REQUIRE_OK(remove_native_entry_below(root, "session/files", native_cleanup::TREE));
        CHECK_FALSE(std::filesystem::exists(root / "session/files"));
        CONJURE_REQUIRE_OK(remove_native_entry_below(root, "session", native_cleanup::ENTRY));
        CHECK_FALSE(std::filesystem::exists(root / "session"));
        CHECK(read_native(outside.file("important")) == "unrelated");
    }

    TEST_CASE("move_native_entry_below - a bind mount can have its parent's device number") {
        const internal::mount_info unknown = {};
        const internal::mount_info parent = {.id = 21, .known = true};
        CHECK(internal::mount_boundary({.root = true}, unknown));
        CHECK(internal::mount_boundary({.id = 22, .known = true}, parent));
        CHECK_FALSE(internal::mount_boundary({.id = 21, .known = true}, parent));
        CHECK_FALSE(internal::mount_boundary(unknown, parent));
        CHECK_FALSE(internal::mount_boundary(parent, unknown));
        CHECK_FALSE(internal::mount_boundary(unknown, unknown));
    }

    TEST_CASE("mount_boundary - use device numbers only without a pair of mount ids") {
        const internal::mount_info owner = {.device = 1, .id = 55, .known = true};
        CHECK_FALSE(internal::mount_boundary({.device = 2, .id = 55, .known = true}, owner));
        CHECK(internal::mount_boundary({.device = 2}, owner));
        CHECK(internal::mount_boundary({.device = 1, .id = 56, .known = true}, owner));
    }

    TEST_CASE("walk_entry_parents - a dead session on another device stops before its payload") {
        using info = internal::mount_info;
        const info parent = {.device = 3};
        const info session = {.device = 4};
        CHECK_FALSE(internal::mount_boundary(parent, parent));
        CHECK(internal::mount_boundary(session, parent));
        CHECK(internal::mount_boundary(session, {.device = 3, .id = 1, .known = true}));
        const std::filesystem::path root("project");
        std::filesystem::path last = {};
        const auto inspected = internal::walk_entry_parents(
          root, ".conjure/undo/dead/payload.tmp",
          [&](const auto &owner, const auto &entry) -> result<bool> {
              last = entry;
              CHECK(entry.parent_path() == owner);
              const auto facts = entry.filename() == "dead" ? session : parent;
              if (internal::mount_boundary(facts, parent)) {
                  return make_error(error_code::IO_FAILURE, "crossed a device");
              }
              return true;
          }
        );
        CONJURE_CHECK_ERROR(inspected, error_code::IO_FAILURE);
        CHECK(last == root / ".conjure/undo/dead");
    }

    TEST_CASE("walk_entry_parents - a bind mount above the selected folder stops the route there") {
        using info = internal::mount_info;
        const info project = {.device = 8, .id = 10, .known = true};
        const info vendor = {.device = 8, .id = 11, .known = true};
        const std::filesystem::path root("project");
        for (const auto &boundary : {root / "assets", root / "assets/vendor"}) {
            CAPTURE(boundary.string());
            std::vector<std::filesystem::path> visited = {};
            const auto checked = internal::walk_entry_parents(
              root, "assets/vendor/nested/box",
              [&](const auto &owner, const auto &entry) -> result<bool> {
                  visited.push_back(entry);
                  CHECK(entry.parent_path() == owner);
                  if (internal::mount_boundary(entry == boundary ? vendor : project, project)) {
                      return make_error(error_code::IO_FAILURE, entry.generic_string());
                  }
                  return true;
              }
            );
            CONJURE_CHECK_ERROR(checked, error_code::IO_FAILURE);
            REQUIRE_FALSE(visited.empty());
            CHECK(visited.front() == root / "assets");
            CHECK(visited.back() == boundary);
            REQUIRE_FALSE(checked.has_value());
            CHECK(checked.get_error().message() == boundary.generic_string());
        }
    }

#if CONJURE_PLATFORM_LINUX
    TEST_CASE("move_native_entry_below - a real mount above a payload stops moves and both removal modes") {
        struct stat parent = {};
        struct stat child = {};
        if (::stat("/dev", &parent) != 0 || ::stat("/dev/shm", &child) != 0 || parent.st_dev == child.st_dev) {
            MESSAGE("/dev/shm is not available as a separate device here");
            return;
        }
        const std::filesystem::path root("/dev");
        const auto name = "conjure-" + uuid::generate().to_string();
        const auto folder = std::filesystem::path("shm") / name;
        REQUIRE(std::filesystem::create_directory(root / folder));
        const auto source = folder / "payload";
        const auto target = folder / "other";
        native_file_system files(root / folder);
        CONJURE_REQUIRE_OK(files.write_file("payload", to_bytes("preserved")));
        const auto refused = [&](const result<void> &attempt) {
            CHECK_FALSE(attempt.has_value());
            if (!attempt.has_value()) {
                CHECK(attempt.get_error().message().find("/dev/shm") != std::string_view::npos);
            }
            CHECK(read_native(root / source) == "preserved");
            CHECK_FALSE(std::filesystem::exists(root / target));
        };
        refused(move_native_entry_below(root, source, target, native_move::CHECK));
        refused(move_native_entry_below(root, source, target, native_move::STORE));
        refused(remove_native_entry_below(root, source, native_cleanup::ENTRY));
        refused(remove_native_entry_below(root, source, native_cleanup::TREE));
        // The mount itself can be a trusted root. Only our disposable file is in scope.
        const auto trusted = root / "shm";
        CONJURE_CHECK_OK(move_native_entry_below(trusted, source.lexically_relative("shm"),
          target.lexically_relative("shm"), native_move::STORE));
        CHECK(read_native(root / target) == "preserved");
        CONJURE_CHECK_OK(remove_native_entry_below(trusted, target.lexically_relative("shm"), native_cleanup::ENTRY));
        CHECK_FALSE(std::filesystem::exists(root / target));
        CHECK(std::filesystem::remove(root / folder));
    }
#endif

    TEST_CASE("move_native_entry_below - checked store names and real folders allow a plain rename") {
        using policy = internal::move_policy;
        CHECK(internal::may_rename_after_check(policy::ALLOW_FALLBACK, false));
        CHECK(internal::may_rename_after_check(policy::EXCLUSIVE, true));
        CHECK_FALSE(internal::may_rename_after_check(policy::EXCLUSIVE, false));
        CHECK_FALSE(internal::may_rename_after_check(policy::CHECK_VOLUME, true));
        const testing::temp_directory project("undo_move");
        const auto root = project.path();
        CONJURE_REQUIRE_OK(project.write_text("slot", "save"));
        CONJURE_REQUIRE_OK(project.write_text("other", "occupied"));
        CONJURE_CHECK_ERROR(
          move_native_entry_below(root, "slot", "other", native_move::STORE), error_code::ALREADY_EXISTS
        );
        CHECK(read_native(root / "other") == "occupied");
        CONJURE_REQUIRE_OK(move_native_entry_below(root, "slot", "kept", native_move::STORE));
        CHECK(read_native(root / "kept") == "save");
    }

    TEST_CASE("move_native_entry_below - recovery refuses a link and never replaces a competing copy") {
        const testing::temp_directory project("undo_moves");
        const testing::temp_directory outside("other");
        const auto root = project.path();
        CONJURE_REQUIRE_OK(project.write_text("session/file", "kept"));
        CONJURE_REQUIRE_OK(outside.write_text("important", "unrelated"));
        const auto made = testing::link_folder(outside.path(), root / "unsafe");
        REQUIRE_MESSAGE(made.empty(), made);
        CONJURE_CHECK_ERROR(
          move_native_entry_below(root, "session/file", "unsafe/new"), error_code::INVALID_ARGUMENT
        );
        CONJURE_CHECK_ERROR(
          move_native_entry_below(root, "unsafe/important", "session/new"), error_code::INVALID_ARGUMENT
        );
        CHECK_FALSE(std::filesystem::exists(outside.file("new")));
        CHECK(read_native(outside.file("important")) == "unrelated");
        CONJURE_REQUIRE_OK(project.write_text("recovered/name", "first"));
        CONJURE_CHECK_ERROR(
          move_native_entry_below(root, "session/file", "recovered/name"), error_code::ALREADY_EXISTS
        );
        CHECK(read_native(root / "recovered/name") == "first");
        CONJURE_REQUIRE_OK(move_native_entry_below(root, "session/file", "recovered/next"));
        CHECK(read_native(root / "recovered/next") == "kept");
        CONJURE_REQUIRE_OK(remove_native_entry(root / "unsafe"));
    }

    TEST_CASE("remove_native_entry - a link to a folder is removed as a link and what it points at stays") {
        const testing::temp_directory directory("core_vfs_remove_link");
        CONJURE_REQUIRE_OK(directory.write_text("target/keep.txt", "kept"));
        CONJURE_REQUIRE_OK(directory.write_text("removed/file.txt", "removed"));
        const std::filesystem::path target = directory.file("target");
        const std::filesystem::path topLink = directory.file("top_link");
        const std::filesystem::path removed = directory.file("removed");
        const std::string top = testing::link_folder(target, topLink);
        REQUIRE_MESSAGE(top.empty(), "cannot link a folder: " << top);
        const std::string nested = testing::link_folder(target, removed / "nested_link");
        REQUIRE_MESSAGE(nested.empty(), "cannot link a folder: " << nested);

        // The link itself, then a folder that holds one: neither walks into the target.
        CONJURE_REQUIRE_OK(remove_native_entry(topLink));
        CONJURE_REQUIRE_OK(remove_native_entry(removed));

        std::error_code ignored = {};
        CHECK_FALSE(std::filesystem::exists(std::filesystem::symlink_status(topLink, ignored)));
        CHECK_FALSE(std::filesystem::exists(std::filesystem::symlink_status(removed, ignored)));
        CHECK(read_native(target / "keep.txt") == "kept");
    }

    TEST_CASE("remove_native_entry - a broken link is listed as a link and removed") {
        const testing::temp_directory directory("core_vfs_remove_broken_link");
        CONJURE_REQUIRE_OK(directory.write_text("target/gone.txt", "gone"));
        CONJURE_REQUIRE_OK(directory.write_text("holder/file.txt", "file"));
        const std::filesystem::path holder = directory.file("holder");
        const std::filesystem::path link = holder / "broken";
        const std::string failure = testing::link_folder(directory.file("target"), link);
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        std::error_code error = {};
        std::filesystem::remove_all(directory.file("target"), error);
        REQUIRE_FALSE(error);

        const result<std::vector<native_entry>> entries = list_native_directory(holder);
        CONJURE_REQUIRE_OK(entries);
        const auto isLink = [&link](const native_entry &entry) {
            return entry.path == link && entry.kind == native_entry_kind::LINK;
        };
        CHECK(std::any_of(entries->begin(), entries->end(), isLink));

        CONJURE_REQUIRE_OK(remove_native_entry(link));
        CHECK_FALSE(std::filesystem::exists(std::filesystem::symlink_status(link, error)));
        CHECK(read_native(holder / "file.txt") == "file");
    }

    TEST_CASE("remove_native_entry - a nested folder goes whole, nothing there is success, no name is refused") {
        const testing::temp_directory directory("core_vfs_remove_nested");
        CONJURE_REQUIRE_OK(directory.write_text("tree/a.txt", "a"));
        CONJURE_REQUIRE_OK(directory.write_text("tree/one/b.txt", "b"));
        CONJURE_REQUIRE_OK(directory.write_text("tree/one/two/three/c.txt", "c"));
        CONJURE_REQUIRE_OK(directory.write_text("tree/empty/.keep", ""));
        CONJURE_REQUIRE_OK(directory.write_text("beside.txt", "beside"));
        CONJURE_REQUIRE_OK(directory.write_text("file.txt", "file"));
        CONJURE_REQUIRE_OK(directory.write_text("dotdot/x/inner.txt", "inner"));
        const std::filesystem::path tree = directory.file("tree");
        const std::filesystem::path dotdot = directory.file("dotdot");

        CONJURE_REQUIRE_OK(remove_native_entry(tree));
        CONJURE_REQUIRE_OK(remove_native_entry(directory.file("file.txt")));

        std::error_code ignored = {};
        CHECK_FALSE(std::filesystem::exists(std::filesystem::symlink_status(tree, ignored)));
        CHECK_FALSE(std::filesystem::exists(std::filesystem::symlink_status(directory.file("file.txt"), ignored)));
        CHECK(read_native(directory.file("beside.txt")) == "beside");
        CONJURE_CHECK_OK(remove_native_entry(tree));
        CHECK(code_of(remove_native_entry(std::filesystem::path())) == error_code::INVALID_ARGUMENT);
        CHECK(code_of(remove_native_entry(directory.path() / "")) == error_code::INVALID_ARGUMENT);
        // A last "." or ".." names no entry of its own: refused, and nothing under it goes.
        CHECK(code_of(remove_native_entry(dotdot / "x" / "..")) == error_code::INVALID_ARGUMENT);
        CHECK(code_of(remove_native_entry(dotdot / ".")) == error_code::INVALID_ARGUMENT);
        CHECK(read_native(dotdot / "x" / "inner.txt") == "inner");
        CHECK(std::filesystem::is_directory(directory.path()));
    }

    TEST_CASE("list_native_directory and remove_native_entry - entries beyond the classic Windows limit") {
        // Four nested 60-character folders put the deepest folder and its file past 260 characters wherever the
        // temporary root lives; the listing and the removal take the extended-length form for such paths.
        const testing::temp_directory directory("core_vfs_native_entry_long");
        native_file_system fileSystem(directory.path());
        const std::string name(60, 'e');
        REQUIRE(fileSystem.write_file(name + "/" + name + "/" + name + "/" + name + "/deep.bin", to_bytes("deep")));
        const std::filesystem::path top = directory.path() / name;
        const std::filesystem::path deepFolder = top / name / name / name;
        CHECK(deepFolder.native().size() > 260);

        const result<std::vector<native_entry>> entries = list_native_directory(deepFolder);
        CONJURE_CHECK_OK(entries);
        const bool listed = entries.has_value() && entries->size() == 1;
        CHECK(listed);
        if (listed) {
            CHECK(entries->front().path == deepFolder / "deep.bin");
            CHECK(entries->front().kind == native_entry_kind::REGULAR_FILE);
        }

        CONJURE_CHECK_OK(remove_native_entry(top));
        CHECK_FALSE(fileSystem.exists(name));
    }

    TEST_CASE("remove_native_entry - an entry that cannot be removed ends the removal, named in the error") {
        // Windows: a reader that does not share deletion holds the file. POSIX: its folder is read and execute only,
        // which stops the removal of a name for every account but root.
        const testing::temp_directory directory("core_vfs_remove_locked");
        CONJURE_REQUIRE_OK(directory.write_text("tree/inner/held.bin", "held"));
        const std::filesystem::path tree = directory.file("tree");
        const std::filesystem::path held = tree / "inner" / "held.bin";
        result<void> removed = result<void>::success();
        std::error_code error = {};
        if constexpr (CONJURE_PLATFORM_WINDOWS != 0) {
            // A stream of Microsoft's standard library shares its file for reading and writing, never for deletion.
            std::ifstream holder(held, std::ios::binary);
            REQUIRE(holder.is_open());
            removed = remove_native_entry(tree);
        } else {
            const std::filesystem::perm_options replace = std::filesystem::perm_options::replace;
            const std::filesystem::perms readOnly =
              std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec;
            std::filesystem::permissions(held.parent_path(), readOnly, replace, error);
            REQUIRE_FALSE(error);
            removed = remove_native_entry(tree);
            // Restored before anything can stop the case, so the temporary folder can be removed again.
            std::filesystem::permissions(held.parent_path(), std::filesystem::perms::owner_all, replace, error);
            REQUIRE_FALSE(error);
            if (removed.has_value()) {
                MESSAGE("this process removes files from a folder without write permission (root): the failure of a "
                        "removal is not exercised");
                return;
            }
        }

        CONJURE_CHECK_ERROR(removed, error_code::IO_FAILURE);
        REQUIRE_FALSE(removed.has_value());
        const std::string message = removed.get_error().message();
        CAPTURE(message);
        CHECK(message.find("remove '" + internal::path_to_utf8(held) + "'") != std::string::npos);
        CHECK(read_native(held) == "held");
        CHECK(std::filesystem::is_directory(tree, error));

        // Once nothing holds it, the same call removes the rest.
        CONJURE_REQUIRE_OK(remove_native_entry(tree));
        CHECK_FALSE(std::filesystem::exists(std::filesystem::symlink_status(tree, error)));
    }

    TEST_CASE("remove_native_entry - removes a tree with a read-only file when told to") {
        // Whether Windows refuses to delete such a file without being told depends on its version.
        const testing::temp_directory directory("core_vfs_remove_read_only");
        CONJURE_REQUIRE_OK(directory.write_text("tree/inner/kept.dll", "kept"));
        const std::filesystem::path tree = directory.file("tree");
        const std::filesystem::path file = tree / "inner" / "kept.dll";
        const scoped_read_only_file readOnly(file);
        CONJURE_REQUIRE_OK(remove_native_entry(tree, read_only_files::REMOVE));
        std::error_code ignored = {};
        CHECK_FALSE(std::filesystem::exists(std::filesystem::symlink_status(tree, ignored)));
    }

#if !CONJURE_PLATFORM_WINDOWS
    TEST_CASE("remove_native_entry - removes what is in a folder without write permission when told to") {
        const testing::temp_directory directory("core_vfs_remove_locked_folder");
        CONJURE_REQUIRE_OK(directory.write_text("tree/inner/kept.so", "kept"));
        const std::filesystem::path tree = directory.file("tree");
        const std::filesystem::perm_options replace = std::filesystem::perm_options::replace;
        std::error_code error = {};
        SUBCASE("one that can be read") {
            const std::filesystem::perms readOnly =
              std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec;
            std::filesystem::permissions(tree / "inner", readOnly, replace, error);
        }
        SUBCASE("one that cannot") {
            std::filesystem::permissions(tree / "inner", std::filesystem::perms::none, replace, error);
        }
        REQUIRE_FALSE(error);
        const result<void> removed = remove_native_entry(tree, read_only_files::REMOVE);
        // Given back before anything can stop the case, so the temporary folder can be removed.
        std::filesystem::permissions(tree / "inner", std::filesystem::perms::owner_all, replace, error);
        CONJURE_CHECK_OK(removed);
        CHECK_FALSE(std::filesystem::exists(std::filesystem::symlink_status(tree, error)));
    }
#endif

    TEST_CASE("flush_native_file - flushes a file somebody else wrote and leaves it as it was") {
        const testing::temp_directory directory("core_vfs_flush");
        CONJURE_REQUIRE_OK(directory.write_text("new.dll", "library"));
        const std::filesystem::path path = directory.file("new.dll");
        const std::filesystem::file_time_type written = std::filesystem::last_write_time(path);
        const u64 before = internal::flushed_file_count();
        CONJURE_CHECK_OK(flush_native_file(path));
        CHECK(internal::flushed_file_count() == before + 1);
        {
            // A copied file keeps the read-only mark of a build or a project kept in version control.
            const scoped_read_only_file readOnly(path);
            CONJURE_CHECK_OK(flush_native_file(path));
            CHECK(internal::flushed_file_count() == before + 2);
            CHECK((std::filesystem::status(path).permissions() & ANY_WRITE) == std::filesystem::perms::none);
        }
        CHECK(read_native(path) == "library");
        CHECK(std::filesystem::last_write_time(path) == written);
        CONJURE_CHECK_ERROR(flush_native_file(directory.file("missing.dll")), error_code::NOT_FOUND);
        CHECK(internal::flushed_file_count() == before + 2);
    }

    TEST_CASE("identify_native_file - a moved file stays the same one, and a write or another file shows") {
        const testing::temp_directory directory("core_vfs_identity");
        CONJURE_REQUIRE_OK(directory.write_text("stone.bin", "stone"));
        const std::filesystem::path path = directory.file("stone.bin");
        const result<native_file_identity> before = identify_native_file(path);
        CONJURE_REQUIRE_OK(before);
        CHECK(before.value().size == 5);
        const std::filesystem::path moved = directory.file("folder") / "moved.bin";
        CONJURE_REQUIRE_OK(move_native_entry(path, moved));
        const result<native_file_identity> after = identify_native_file(moved);
        CONJURE_REQUIRE_OK(after);
        CHECK(after.value().same_file_and_time(before.value()));

        const std::filesystem::file_time_type written = std::filesystem::last_write_time(moved);
        SUBCASE("other contents of the same size") {
            CONJURE_REQUIRE_OK(directory.write_text("folder/moved.bin", "spoon"));
            std::filesystem::last_write_time(moved, written + std::chrono::seconds(2));
        }
        SUBCASE("other contents of the same time") {
            CONJURE_REQUIRE_OK(directory.write_text("folder/moved.bin", "stones"));
            std::filesystem::last_write_time(moved, written);
        }
        SUBCASE("a copy with the same contents and the same time in its place") {
            const std::filesystem::path copy = directory.file("copy.bin");
            std::filesystem::copy_file(moved, copy);
            std::filesystem::last_write_time(copy, written);
            std::filesystem::rename(copy, moved);
        }
        const result<native_file_identity> now = identify_native_file(moved);
        CONJURE_REQUIRE_OK(now);
        CHECK_FALSE(now.value().same_file_and_time(before.value()));
    }

    TEST_CASE("identify_native_file - a write whose time was set back shows in the change time") {
        const testing::temp_directory directory("core_vfs_identity_time");
        CONJURE_REQUIRE_OK(directory.write_text("stone.bin", "stone"));
        const std::filesystem::path path = directory.file("stone.bin");
        const std::filesystem::file_time_type written = std::filesystem::last_write_time(path);
        const result<native_file_identity> before = identify_native_file(path);
        CONJURE_REQUIRE_OK(before);
        if (before.value().changeTime == 0) {
            MESSAGE("This volume keeps no change times. The case did not run.");
            return;
        }
        // The system's clock may stand still for some milliseconds, so one write can fall into the same instant.
        constexpr u32 MOST_WRITES = 100'000;
        native_file_identity now = before.value();
        for (u32 write = 0; write < MOST_WRITES && now.changeTime == before.value().changeTime; ++write) {
            CONJURE_REQUIRE_OK(directory.write_text("stone.bin", "spoon"));
            std::filesystem::last_write_time(path, written);
            const result<native_file_identity> seen = identify_native_file(path);
            CONJURE_REQUIRE_OK(seen);
            now = seen.value();
        }
        CHECK(now.same_file_and_time(before.value()));
        CHECK(now.changeTime != before.value().changeTime);
    }

    TEST_CASE("identify_native_file - nothing there is NOT_FOUND, and a folder is no file") {
        const testing::temp_directory directory("core_vfs_identity_none");
        CONJURE_CHECK_ERROR(identify_native_file(directory.file("missing.bin")), error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(identify_native_file(directory.path()), error_code::IO_FAILURE);
    }

    TEST_CASE("create_native_directory - makes one folder and never takes over what is there") {
        testing::temp_directory directory("core_vfs_native");
        const std::filesystem::path folder = directory.file("made");
        CONJURE_CHECK_OK(create_native_directory(folder));
        CHECK(native_kind_of(folder).value() == native_entry_kind::DIRECTORY);
        CONJURE_CHECK_ERROR(create_native_directory(folder), error_code::ALREADY_EXISTS);
        directory.write_file("file", "kept");
        CONJURE_CHECK_ERROR(create_native_directory(directory.file("file")), error_code::ALREADY_EXISTS);
        CHECK(read_native(directory.file("file")) == "kept");
        // One folder only: a missing parent is not made.
        CONJURE_CHECK_ERROR(create_native_directory(directory.file("missing") / "made"), error_code::IO_FAILURE);
        CHECK_FALSE(std::filesystem::exists(directory.file("missing")));
    }

    TEST_CASE("native_kind_of - says what an entry is by itself, and NOT_FOUND only for nothing") {
        const testing::temp_directory directory("core_vfs_kind");
        CONJURE_REQUIRE_OK(directory.write_text("folder/file.txt", "file"));
        const std::filesystem::path link = directory.file("link");
        const std::string failure = testing::link_folder(directory.file("folder"), link);
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        const auto kind = [](const std::filesystem::path &path) {
            const result<native_entry_kind> asked = native_kind_of(path);
            CONJURE_REQUIRE_OK(asked);
            return asked.value();
        };
        CHECK(kind(directory.file("folder")) == native_entry_kind::DIRECTORY);
        CHECK(kind(directory.file("folder") / "file.txt") == native_entry_kind::REGULAR_FILE);
        CHECK(kind(link) == native_entry_kind::LINK);
        CONJURE_CHECK_ERROR(native_kind_of(directory.file("missing")), error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(native_kind_of(directory.file("missing") / "file.txt"), error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(
          native_kind_of(directory.file("folder") / "file.txt" / "below"),
          error_code::NOT_FOUND
        );
        // Longer than a name can be: no answer about an entry.
        CONJURE_CHECK_ERROR(native_kind_of(directory.path() / std::string(400, 'n')), error_code::IO_FAILURE);

        std::error_code error = {};
        std::filesystem::rename(directory.file("folder"), directory.file("elsewhere"), error);
        REQUIRE_FALSE(error);
        CHECK(kind(link) == native_entry_kind::LINK);
    }

    TEST_CASE("move_native_entry - moves a file, a folder and a link as they are and creates the folders above") {
        const testing::temp_directory directory("core_vfs_move");
        CONJURE_REQUIRE_OK(directory.write_text("from/file.txt", "file"));
        CONJURE_REQUIRE_OK(directory.write_text("from/folder/inner.txt", "inner"));
        CONJURE_REQUIRE_OK(directory.write_text("target/there.txt", "there"));
        const std::filesystem::path from = directory.file("from");
        const std::filesystem::path to = directory.file("to") / "deep";
        const std::string failure = testing::link_folder(directory.file("target"), from / "link");
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        const std::string broken = testing::link_folder(directory.file("target"), from / "broken");
        REQUIRE_MESSAGE(broken.empty(), "cannot link a folder: " << broken);

        CONJURE_REQUIRE_OK(move_native_entry(from / "file.txt", to / "file.txt"));
        CONJURE_REQUIRE_OK(move_native_entry(from / "folder", to / "folder"));
        CONJURE_REQUIRE_OK(move_native_entry(from / "link", to / "link"));
        CHECK(read_native(to / "file.txt") == "file");
        CHECK(read_native(to / "folder" / "inner.txt") == "inner");
        CHECK(read_native(to / "link" / "there.txt") == "there");
        // A link that names nothing any more moves like any other.
        std::error_code error = {};
        std::filesystem::rename(directory.file("target"), directory.file("elsewhere"), error);
        REQUIRE_FALSE(error);
        CONJURE_REQUIRE_OK(move_native_entry(from / "broken", to / "broken"));
        CHECK(std::filesystem::exists(std::filesystem::symlink_status(to / "broken", error)));
        CHECK(std::filesystem::is_empty(from));
    }

    TEST_CASE("move_native_entry_below - preview and a whole folder move never replace an occupant") {
        const testing::temp_directory directory("core_move_below");
        const auto root = directory.path();
        CONJURE_REQUIRE_OK(directory.write_text("assets/tree/child/a", "kept"));
        CONJURE_REQUIRE_OK(move_native_entry_below(root, "assets/tree", "undo/slot", native_move::CHECK));
        CHECK_FALSE(std::filesystem::exists(root / "undo"));
        CHECK(read_native(root / "assets/tree/child/a") == "kept");
        CONJURE_REQUIRE_OK(directory.write_text("undo/slot", "occupied"));
        for (const auto mode : {native_move::CHECK, native_move::COMMIT}) {
            CONJURE_CHECK_ERROR(
              move_native_entry_below(root, "assets/tree", "undo/slot", mode), error_code::ALREADY_EXISTS
            );
        }
        CHECK(read_native(root / "undo/slot") == "occupied");
        // Also exercise the system call after the destination was checked and then occupied.
        CONJURE_REQUIRE_OK(directory.write_text("late", "late"));
        CONJURE_CHECK_ERROR(
          internal::move_entry(root / "late", root / "undo/slot", "late", internal::move_policy::EXCLUSIVE),
          error_code::ALREADY_EXISTS
        );
        CHECK(read_native(root / "late") == "late");
        CHECK(read_native(root / "undo/slot") == "occupied");
        CONJURE_REQUIRE_OK(remove_native_entry_below(root, "undo/slot"));
        CONJURE_REQUIRE_OK(move_native_entry_below(root, "assets/tree", "undo/slot"));
        CHECK_FALSE(std::filesystem::exists(root / "assets/tree"));
        CHECK(read_native(root / "undo/slot/child/a") == "kept");
        std::error_code error = {};
        REQUIRE(std::filesystem::create_directory(root / "assets/tree", error));
        CONJURE_CHECK_ERROR(
          move_native_entry_below(root, "undo/slot", "assets/tree"), error_code::ALREADY_EXISTS
        );
        CHECK(std::filesystem::is_empty(root / "assets/tree"));
        CHECK(read_native(root / "undo/slot/child/a") == "kept");
        CONJURE_REQUIRE_OK(remove_native_entry_below(root, "assets/tree"));
        CONJURE_REQUIRE_OK(move_native_entry_below(root, "undo/slot", "assets/tree"));
        CHECK(read_native(root / "assets/tree/child/a") == "kept");
        CONJURE_CHECK_ERROR(move_native_entry_below(root, "undo/slot", "spare"), error_code::NOT_FOUND);
    }

    TEST_CASE("move_native_entry_below - a held descendant follows the operating system's rename rule") {
        const testing::temp_directory directory("core_move_held");
        const auto root = directory.path();
        CONJURE_REQUIRE_OK(directory.write_text("tree/child", "held"));
        {
            const std::ifstream holder(root / "tree/child", std::ios::binary);
            REQUIRE(holder.is_open());
            const auto moved = move_native_entry_below(root, "tree", "slot");
#if CONJURE_PLATFORM_WINDOWS
            CONJURE_CHECK_ERROR(moved, error_code::IO_FAILURE);
            CHECK_FALSE(std::filesystem::exists(root / "slot"));
            CHECK(std::filesystem::exists(root / "tree/child"));
#else
            CONJURE_REQUIRE_OK(moved);
            CHECK_FALSE(std::filesystem::exists(root / "tree"));
#endif
        }
#if CONJURE_PLATFORM_WINDOWS
        CONJURE_REQUIRE_OK(move_native_entry_below(root, "tree", "slot"));
#endif
        CHECK(read_native(root / "slot/child") == "held");
    }

    TEST_CASE("remove_native_entry_below - moves and removals reject escapes and linked ancestors") {
        const testing::temp_directory directory("core_below_parent");
        const auto root = directory.file("project");
        CONJURE_REQUIRE_OK(directory.write_text("outside/a", "safe"));
        CONJURE_REQUIRE_OK(directory.write_text("project/b", "original"));
        const auto made = testing::link_folder(directory.file("outside"), root / "jump");
        REQUIRE_MESSAGE(made.empty(), made);
        for (const std::filesystem::path &path : std::vector<std::filesystem::path>{
          "", ".", "../outside/a", "jump/a", "jump/../b", directory.file("outside/a")
        }) {
            CAPTURE(path);
            CONJURE_CHECK_ERROR(remove_native_entry_below(root, path), error_code::INVALID_ARGUMENT);
            CONJURE_CHECK_ERROR(move_native_entry_below(root, path, "slot"), error_code::INVALID_ARGUMENT);
            CONJURE_CHECK_ERROR(move_native_entry_below(root, "b", path), error_code::INVALID_ARGUMENT);
        }
        CONJURE_CHECK_ERROR(move_native_entry_below(root, "b", "jump/new"), error_code::INVALID_ARGUMENT);
        CHECK_FALSE(std::filesystem::exists(directory.file("outside/new")));
        CHECK(read_native(directory.file("outside/a")) == "safe");
        CHECK(read_native(root / "b") == "original");
    }

    TEST_CASE("remove_native_entry_below - a folder link travels and is removed without its target") {
        const testing::temp_directory directory("core_below_links");
        const auto root = directory.path();
        CONJURE_REQUIRE_OK(directory.write_text("target/file", "safe"));
        CONJURE_REQUIRE_OK(directory.write_text("tree/item", "moved"));
        for (const auto &path : {root / "link", root / "tree/nested"}) {
            const auto made = testing::link_folder(root / "target", path);
            REQUIRE_MESSAGE(made.empty(), made);
        }
        CONJURE_REQUIRE_OK(move_native_entry_below(root, "link", "saved"));
        CONJURE_REQUIRE_OK(move_native_entry_below(root, "tree", "slot"));
        for (const auto &path : {root / "saved", root / "slot/nested"}) {
            const auto kind = native_kind_of(path);
            CONJURE_REQUIRE_OK(kind);
            CHECK(kind.value() == native_entry_kind::LINK);
        }
        CONJURE_REQUIRE_OK(remove_native_entry_below(root, "saved"));
        CONJURE_REQUIRE_OK(remove_native_entry_below(root, "slot"));
        CONJURE_REQUIRE_OK(remove_native_entry_below(root, "slot/nested"));
        CONJURE_CHECK_ERROR(native_kind_of(root / "saved"), error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(native_kind_of(root / "slot"), error_code::NOT_FOUND);
        CHECK(read_native(root / "target/file") == "safe");
    }

    TEST_CASE("move_native_entry - replaces nothing and says what is missing") {
        const testing::temp_directory directory("core_vfs_move_refused");
        CONJURE_REQUIRE_OK(directory.write_text("new.txt", "new"));
        CONJURE_REQUIRE_OK(directory.write_text("old.txt", "old"));
        CONJURE_CHECK_ERROR(
          move_native_entry(directory.file("new.txt"), directory.file("old.txt")),
          error_code::ALREADY_EXISTS
        );
        CHECK(read_native(directory.file("new.txt")) == "new");
        CHECK(read_native(directory.file("old.txt")) == "old");
        CONJURE_CHECK_ERROR(
          move_native_entry(directory.file("missing.txt"), directory.file("free.txt")),
          error_code::NOT_FOUND
        );
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("move_native_entry - a file held open without sharing deletion is named, and stays") {
        const testing::temp_directory directory("core_vfs_move_held");
        CONJURE_REQUIRE_OK(directory.write_text("held.bin", "held"));
        const std::filesystem::path held = directory.file("held.bin");
        result<void> moved = result<void>::success();
        {
            const std::ifstream holder(held, std::ios::binary);
            REQUIRE(holder.is_open());
            // The move is tried again for about half a second. A lower bound only: load can but lengthen it.
            const std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
            moved = move_native_entry(held, directory.file("moved.bin"));
            CHECK(std::chrono::steady_clock::now() - began >= std::chrono::milliseconds(300));
        }
        CONJURE_CHECK_ERROR(moved, error_code::IO_FAILURE);
        REQUIRE_FALSE(moved.has_value());
        CHECK(moved.get_error().message().find("held.bin") != std::string::npos);
        CHECK(read_native(held) == "held");
        CONJURE_CHECK_OK(move_native_entry(held, directory.file("moved.bin")));
    }

    TEST_CASE("flush_native_file - waits longer than a move for a file that is held, and names it") {
        const testing::temp_directory directory("core_vfs_flush_held");
        CONJURE_REQUIRE_OK(directory.write_text("held.bin", "held"));
        const std::filesystem::path held = directory.file("held.bin");
        const HANDLE holder =
          CreateFileW(held.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        REQUIRE(holder != INVALID_HANDLE_VALUE);
        // A scanner lets go of a file it has just seen written in about two seconds. A lower bound only, as above.
        const std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
        const result<void> flushed = flush_native_file(held);
        CHECK(std::chrono::steady_clock::now() - began >= std::chrono::milliseconds(1500));
        CloseHandle(holder);
        CONJURE_CHECK_ERROR(flushed, error_code::IO_FAILURE);
        REQUIRE_FALSE(flushed.has_value());
        CHECK(flushed.get_error().message().find("held.bin") != std::string::npos);
        CONJURE_CHECK_OK(flush_native_file(held));
    }
#endif

    TEST_CASE("is_file_in_use - a file somebody has open is in use on Windows, and free once it is closed") {
        const testing::temp_directory directory("core_vfs_in_use");
        CONJURE_REQUIRE_OK(directory.write_text("game/content.cpak", "content"));
        const std::filesystem::path path = directory.file("game") / "content.cpak";
        CHECK_FALSE(in_use(path));
        bool isReadOnly = false;
        SUBCASE("a file that can be written") {}
        SUBCASE("a read-only file") {
            isReadOnly = true;
        }
        std::unique_ptr<scoped_read_only_file> readOnly = nullptr;
        if (isReadOnly) {
            readOnly = std::make_unique<scoped_read_only_file>(path);
        }
        const std::filesystem::file_time_type written = std::filesystem::last_write_time(path);
        {
            // The file system's own handles share everything, deletion too: they are handles all the same.
            native_file_system fileSystem(directory.path());
            const result<std::unique_ptr<file>> reader = fileSystem.open_read("game/content.cpak");
            CONJURE_REQUIRE_OK(reader);
            CHECK(in_use(path) == (CONJURE_PLATFORM_WINDOWS != 0));
            // The folder is not in use for what is open inside it.
            CHECK_FALSE(in_use(path.parent_path()));
        }
        CHECK_FALSE(in_use(path));
        CHECK(read_native(path) == "content");
        CHECK(std::filesystem::last_write_time(path) == written);
    }

    TEST_CASE("is_file_in_use - a missing file is NOT_FOUND") {
        const testing::temp_directory directory("core_vfs_in_use_missing");
        CONJURE_CHECK_ERROR(is_file_in_use(directory.file("missing.bin")), error_code::NOT_FOUND);
        CONJURE_CHECK_ERROR(is_file_in_use(directory.file("missing") / "missing.bin"), error_code::NOT_FOUND);
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("is_file_in_use - a program that runs is in use although nobody has its file open") {
        // This test program: the loader mapped it and closed its own handle.
        std::wstring program(32'768, L'\0');
        const DWORD length = GetModuleFileNameW(nullptr, program.data(), static_cast<DWORD>(program.size()));
        REQUIRE(length > 0);
        REQUIRE(length < program.size());
        program.resize(length);
        CHECK(in_use(std::filesystem::path(program)));
    }
#endif
}
