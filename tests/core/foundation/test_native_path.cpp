#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"

#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"

#include <filesystem>
#include <string>
#include <system_error>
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

    TEST_CASE("native_path - Windows gets the extended-length form from the limit on, other systems the path as it is") {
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
