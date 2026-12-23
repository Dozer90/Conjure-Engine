#include "conjure/testing/doctest.h"

#include "conjure/testing/child_process.h"
#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/result.h"

#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::core;
using conjure::testing::extended_length_path;
using conjure::testing::long_directory;
using conjure::testing::PAST_MAX_PATH;

namespace {
    /// <summary>
    /// 'root' followed by 'd' characters up to 'length' characters in all.
    /// </summary>
    std::filesystem::path filled(const std::string &root, usize length) {
        REQUIRE(root.size() < length);
        return std::filesystem::path(root + std::string(length - root.size(), 'd'));
    }

    /// <summary>
    /// canonical_path(), which must succeed.
    /// </summary>
    std::filesystem::path resolved(const std::filesystem::path &path) {
        std::error_code failure = {};
        const std::filesystem::path answer = canonical_path(path, failure);
        REQUIRE_MESSAGE(!failure, "canonical_path: " << failure.message());
        return answer;
    }

#if CONJURE_PLATFORM_WINDOWS
    /// <summary>
    /// A drive letter that stands for 'folder' for one scope (subst, which any account can run). letter() is 0 when no
    /// letter was free.
    /// </summary>
    class scoped_drive {
        private:
            char mLetter = 0;

        private:
            [[nodiscard]] static bool subst(std::vector<std::string> arguments) {
                process_desc desc = {};
                desc.executable = "subst";
                desc.arguments = std::move(arguments);
                desc.timeoutSeconds = 30.0;
                const result<process_result> ran = process::run(desc);
                return ran.has_value() && !ran->timedOut && ran->exitCode == 0;
            }

        public:
            explicit scoped_drive(const std::filesystem::path &folder) {
                for (char letter = 'Z'; letter > 'C' && mLetter == 0; --letter) {
                    const std::string drive = std::string(1, letter) + ":";
                    std::error_code failure = {};
                    // subst itself refuses a letter another program took in between.
                    if (!std::filesystem::exists(drive + "\\", failure)
                        && subst({drive, testing::utf8_argument(folder)})) {
                        mLetter = letter;
                    }
                }
            }

            ~scoped_drive() {
                if (mLetter != 0) {
                    (void) subst({std::string(1, mLetter) + ":", "/D"});
                }
            }

            scoped_drive(const scoped_drive &) = delete;
            scoped_drive &operator=(const scoped_drive &) = delete;

        public:
            [[nodiscard]] char letter() const noexcept {
                return mLetter;
            }
    };
#endif
}

TEST_SUITE("core/native_path") {

    TEST_CASE("native_path - a path below the limit, and an empty one, come back unchanged") {
        const std::vector<std::filesystem::path> unchanged = {
            std::filesystem::path(),
            std::filesystem::path("project.json"),
            std::filesystem::path("a/../b/./project.json"),
            std::filesystem::path("C:/Games/../demo/project.json"),
            std::filesystem::path(u8"projekt_ü_λ_日本/project.json"),
            filled("C:/", EXTENDED_PATH_THRESHOLD - 1),
        };
        for (const std::filesystem::path &path : unchanged) {
            CAPTURE(path.u8string().size());
            CHECK(native_path(path).native() == path.native());
        }
        CHECK(native_walk_root(std::filesystem::path()).empty());
    }

    TEST_CASE("native_path - Windows gets the extended-length form from the limit on, other systems the path as is") {
        struct row {
            std::filesystem::path given = {};
            std::string extended = {};
        };
        const std::string tail(PAST_MAX_PATH, 'd');
        const std::vector<row> rows = {
            {filled("C:/", EXTENDED_PATH_THRESHOLD),
              R"(\\?\C:\)" + std::string(EXTENDED_PATH_THRESHOLD - 3, 'd')},
            {"C:/one/../two/./" + tail, R"(\\?\C:\two\)" + tail},
            {"//server/share/" + tail, R"(\\?\UNC\server\share\)" + tail},
            // Forms Windows takes literally are only normalised, whatever their length.
            {R"(\\?\C:\one/two)", R"(\\?\C:\one\two)"},
            {R"(\\?\C:\one\..\..\two)", R"(\\?\C:\two)"},
            {R"(\\.\pipe\conjure)", R"(\\.\pipe\conjure)"},
        };
        for (const row &entry : rows) {
            CAPTURE(entry.extended);
            if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
                CHECK(native_path(entry.given).native() == std::filesystem::path(entry.extended).native());
                CHECK(native_walk_root(entry.given).native() == std::filesystem::path(entry.extended).native());
            } else {
                CHECK(native_path(entry.given).native() == entry.given.native());
                CHECK(native_walk_root(entry.given).native() == entry.given.native());
            }
        }
    }

    TEST_CASE("native_path - the absolute form counts, not the text of a relative path") {
        const std::filesystem::path relative(std::string(EXTENDED_PATH_THRESHOLD - 4, 'd'));
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            std::error_code failure = {};
            const std::filesystem::path absolute = std::filesystem::absolute(relative, failure);
            REQUIRE_FALSE(failure);
            CHECK(native_path(relative).native() == extended_length_path(absolute).native());
        } else {
            CHECK(native_path(relative).native() == relative.native());
        }
    }

    TEST_CASE("native_walk_root - a walk from a short root reaches an entry past MAX_PATH") {
        const testing::temp_directory directory("core_native_path");
        const std::filesystem::path deep = long_directory(directory, PAST_MAX_PATH);
        CONJURE_REQUIRE_OK(directory.write_text(
          deep.lexically_relative(directory.path()).generic_string() + "/leaf.txt",
          "leaf"
        ));

        std::error_code failure = {};
        bool found = false;
        std::filesystem::recursive_directory_iterator walker(native_walk_root(directory.path()), failure);
        const std::filesystem::recursive_directory_iterator end = {};
        while (!failure && walker != end) {
            found = found || display_path(walker->path()) == deep / "leaf.txt";
            walker.increment(failure);
        }
        CHECK_FALSE(failure);
        CHECK(found);
        CHECK(std::filesystem::is_regular_file(native_path(deep / "leaf.txt"), failure));
    }

    TEST_CASE("canonical_path - a path that is not there yet keeps its missing part, short and past the limit") {
        const testing::temp_directory directory("core_canonical_path");
        const std::filesystem::path root = resolved(directory.path());
        const std::filesystem::path deep = directory.deep();
        const std::filesystem::path deepRoot = root / deep.lexically_relative(directory.path());
        CHECK(resolved(deep).native() == deepRoot.native());
        CHECK(resolved(extended_length_path(deep)).native() == deepRoot.native());

        CHECK(resolved(directory.path() / "new" / "a.txt").native() == (root / "new" / "a.txt").native());
        CHECK(resolved(deep / "new" / "a.txt").native() == (deepRoot / "new" / "a.txt").native());
        // Nothing past the short folder exists, and the whole is past the limit.
        const std::filesystem::path longName = std::filesystem::path(std::string(120, 'n')) / std::string(120, 'm');
        CHECK(resolved(directory.path() / longName).native() == (root / longName).native());
        CHECK(resolved(deep / "new" / ".." / "b.txt").native() == (deepRoot / "b.txt").native());

        std::error_code failure = std::make_error_code(std::errc::io_error);
        CHECK(canonical_path({}, failure).empty());
        CHECK_FALSE(failure);
        CHECK(resolved("canonical_path_missing").is_absolute());
    }

    TEST_CASE("canonical_path - follows a link in a folder past MAX_PATH to a file that is not there yet") {
        const testing::temp_directory directory("core_canonical_path");
        const std::filesystem::path outside = directory.path() / "outside";
        std::error_code failure = {};
        REQUIRE(std::filesystem::create_directory(outside, failure));
        const std::filesystem::path link = directory.deep() / "link";
        const std::string refused = testing::link_folder_at_any_depth(directory, outside, link);
        REQUIRE_MESSAGE(refused.empty(), "cannot link a folder: " << refused);

        CHECK(resolved(link).native() == resolved(outside).native());
        CHECK(resolved(link / "new.txt").native() == (resolved(outside) / "new.txt").native());
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("canonical_path - spells a folder past MAX_PATH as the disk does, whatever letter case it was given") {
        const testing::temp_directory directory("core_canonical_path");
        const std::filesystem::path deep = directory.deep();
        std::wstring upper = deep.native();
        for (wchar_t &letter : upper) {
            letter = letter >= L'a' && letter <= L'z' ? static_cast<wchar_t>(letter - L'a' + L'A') : letter;
        }
        REQUIRE(upper != deep.native());
        CHECK(resolved(upper).native() == resolved(deep).native());
        CHECK(resolved(std::filesystem::path(upper) / "New.txt").native() == (resolved(deep) / "New.txt").native());
    }

    TEST_CASE("canonical_path - a long new file on a drive that stands for a folder lies in that folder") {
        // The library's weakly_canonical went on from "X:", the current folder of the drive, and failed.
        const testing::temp_directory directory("core_canonical_path");
        const scoped_drive drive(directory.path());
        if (drive.letter() == 0) {
            MESSAGE("no drive letter could be given to a folder: the case did not run");
            return;
        }
        const std::filesystem::path name = std::filesystem::path(std::string(130, 'n')) / std::string(130, 'm');
        const std::filesystem::path given = std::filesystem::path(std::string(1, drive.letter()) + ":\\") / name;
        CHECK(resolved(given).native() == (resolved(directory.path()) / name).native());
    }
#endif

    TEST_CASE("display_path - takes the extended-length prefix off and leaves every other path alone") {
        struct row {
            std::filesystem::path given = {};
            std::filesystem::path shown = {};
        };
        const std::vector<row> rows = {
            {R"(\\?\C:\Games\demo)", R"(C:\Games\demo)"},
            {R"(\\?\UNC\server\share\demo)", R"(\\server\share\demo)"},
            {R"(\\.\pipe\conjure)", R"(\\.\pipe\conjure)"},
            // A volume's name has no other form.
            {R"(\\?\Volume{00000000-0000-0000-0000-000000000000}\demo)",
              R"(\\?\Volume{00000000-0000-0000-0000-000000000000}\demo)"},
            {"C:/Games/demo", "C:/Games/demo"},
            {"relative/demo", "relative/demo"},
            {"", ""},
        };
        for (const row &entry : rows) {
            CAPTURE(entry.given.string());
            const std::filesystem::path &expected = CONJURE_PLATFORM_WINDOWS == 1 ? entry.shown : entry.given;
            CHECK(display_path(entry.given).native() == expected.native());
        }
    }
}
