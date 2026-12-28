#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/core/project_rename.h"

#include "conjure/core/error.h"
#include "conjure/core/platform_detect.h"
#include "conjure/engine/project.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// project_rename.h: which old projects the window offers to rename, and the rename of project.json itself.

using namespace conjure;
using namespace conjure::editor;

namespace {
    using perms = std::filesystem::perms;

    constexpr std::string_view OLD_PROJECT = R"({"name":"Older Game"})";
    constexpr std::string_view NEW_NAME = "Older Game.cnjr";
    constexpr auto WRITE = perms::owner_write | perms::group_write | perms::others_write;

    /// <summary>
    /// A folder nobody may write in for one scope: no write bits on POSIX, the read-only attribute on Windows.
    /// </summary>
    class read_only_folder {
        private:
            std::filesystem::path mFolder = {};
            perms mBefore = perms::none;

        public:
            explicit read_only_folder(std::filesystem::path folder);
            ~read_only_folder();

            read_only_folder(const read_only_folder &) = delete;
            read_only_folder &operator=(const read_only_folder &) = delete;
    };

    read_only_folder::read_only_folder(std::filesystem::path folder) :
        mFolder(std::move(folder)) {
        std::error_code error = {};
        mBefore = std::filesystem::status(mFolder, error).permissions();
        REQUIRE_FALSE(error);
        std::filesystem::permissions(mFolder, WRITE, std::filesystem::perm_options::remove, error);
        REQUIRE_FALSE(error);
        REQUIRE((std::filesystem::status(mFolder, error).permissions() & WRITE) == perms::none);
    }

    read_only_folder::~read_only_folder() {
        std::error_code ignored = {};
        std::filesystem::permissions(mFolder, mBefore, std::filesystem::perm_options::replace, ignored);
    }

    /// <summary>
    /// The names of everything in a folder, sorted.
    /// </summary>
    std::vector<std::string> names_in(const std::filesystem::path &folder) {
        std::vector<std::string> names = {};
        for (const auto &entry : std::filesystem::directory_iterator(folder)) {
            names.push_back(entry.path().filename().string());
        }
        std::ranges::sort(names);
        return names;
    }
}

TEST_SUITE("editor/project_rename") {

    TEST_CASE("project_rename - the read-only mark of a Windows folder stops no rename, missing write bits do") {
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("marked/project.json", OLD_PROJECT));
        const auto root = directory.path() / "marked";
        const read_only_folder marked(root);
        const auto found = project_rename::inspect(root / "project.json");
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CONJURE_REQUIRE_OK(found);
            REQUIRE(found.value() != nullptr);
            CONJURE_REQUIRE_OK(found.value()->commit());
            CHECK(editor_test::read_text_file(root / NEW_NAME) == OLD_PROJECT);
            CHECK_FALSE(std::filesystem::exists(root / "project.json"));
        } else {
            CONJURE_CHECK_ERROR(found, core::error_code::IO_FAILURE);
            CHECK(editor_test::read_text_file(root / "project.json") == OLD_PROJECT);
        }
    }

    TEST_CASE("project_rename - an old project is renamed through a link to its folder") {
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("real/project.json", OLD_PROJECT));
        const auto real = directory.path() / "real";
        const auto link = directory.path() / "link";
        const std::string refused = testing::link_folder(real, link);
        REQUIRE_MESSAGE(refused.empty(), "cannot link a folder: " << refused);
        const auto selected = engine::project::locate(link);
        CONJURE_REQUIRE_OK(selected);
        const auto found = project_rename::inspect(selected.value());
        CONJURE_REQUIRE_OK(found);
        REQUIRE(found.value() != nullptr);
        CHECK(found.value()->target == link / NEW_NAME);
        CONJURE_REQUIRE_OK(found.value()->commit());
        CHECK(editor_test::read_text_file(real / NEW_NAME) == OLD_PROJECT);
        CHECK_FALSE(std::filesystem::exists(real / "project.json"));
    }

    TEST_CASE("project_rename - a drive whose file numbers may change goes by size, write time, and bytes") {
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("project.json", OLD_PROJECT));
        const auto found = project_rename::inspect(directory.path() / "project.json");
        CONJURE_REQUIRE_OK(found);
        REQUIRE(found.value() != nullptr);
        // What a FAT drive leaves of an inspection by the time of the rename: numbers that name something else.
        project_rename request = *found.value();
        request.folder.stableFileNumber = false;
        request.folder.file = {1, 2};
        request.file.stableFileNumber = false;
        request.file.file = {3, 4};
        request.file.changeTime = 0;
        CONJURE_REQUIRE_OK(request.verify());
        SUBCASE("the same file is renamed") {
            CONJURE_REQUIRE_OK(request.commit());
            CHECK(editor_test::read_text_file(directory.path() / NEW_NAME) == OLD_PROJECT);
            CHECK_FALSE(std::filesystem::exists(directory.path() / "project.json"));
        }
        SUBCASE("other text of the same length is not") {
            constexpr std::string_view EDITED = R"({"name":"Other Game"})";
            CONJURE_REQUIRE_OK(directory.write_text("project.json", EDITED));
            CONJURE_CHECK_ERROR(request.commit(), core::error_code::IO_FAILURE);
            CHECK(editor_test::read_text_file(directory.path() / "project.json") == EDITED);
            CHECK_FALSE(std::filesystem::exists(directory.path() / NEW_NAME));
        }
    }

    TEST_CASE("project_rename - with stable file numbers another file of the same text is not renamed") {
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("project.json", OLD_PROJECT));
        const auto found = project_rename::inspect(directory.path() / "project.json");
        CONJURE_REQUIRE_OK(found);
        REQUIRE(found.value() != nullptr);
        if (!found.value()->file.stableFileNumber) {
            MESSAGE("this drive gives files no stable numbers: the case did not run");
            return;
        }
        project_rename request = *found.value();
        request.file.file[0] += 1;
        CONJURE_CHECK_ERROR(request.verify(), core::error_code::IO_FAILURE);
        request = *found.value();
        request.folder.file[0] += 1;
        CONJURE_CHECK_ERROR(request.commit(), core::error_code::IO_FAILURE);
        CHECK(editor_test::read_text_file(directory.path() / "project.json") == OLD_PROJECT);
    }

    TEST_CASE("project_rename - a rename keeps every byte, and looking at the project first creates nothing") {
        const testing::temp_directory directory = {};
        const std::string before = "{\r\n\t\"name\": \"Older Game\",\r\n\t\"of_a_later_version\": [1, 2]\r\n}";
        CONJURE_REQUIRE_OK(directory.write_text("project.json", before));
        const auto found = project_rename::inspect(directory.path() / "project.json");
        CONJURE_REQUIRE_OK(found);
        REQUIRE(found.value() != nullptr);
        CHECK(names_in(directory.path()) == std::vector<std::string>{"project.json"});
        CONJURE_REQUIRE_OK(found.value()->commit());
        CHECK(names_in(directory.path()) == std::vector<std::string>{std::string(NEW_NAME)});
        CHECK(editor_test::read_text_file(directory.path() / NEW_NAME) == before);
        const auto opened = engine::project::load(directory.path());
        CONJURE_REQUIRE_OK(opened);
        CHECK(opened.value().game_name() == "Older Game");
    }

    TEST_CASE("project_rename - a .cnjr file and an exported game are left as they are") {
        const testing::temp_directory directory = {};
        std::string_view name = "";
        SUBCASE("a .cnjr file") {
            name = "Game.cnjr";
            CONJURE_REQUIRE_OK(directory.write_text(name, OLD_PROJECT));
        }
        SUBCASE("an exported game") {
            name = "project.json";
            CONJURE_REQUIRE_OK(directory.write_text(name, R"({"name":"Game","cooked":true,"cooked_root":"cooked"})"));
        }
        const auto found = project_rename::inspect(directory.path() / name);
        CONJURE_REQUIRE_OK(found);
        CHECK(found.value() == nullptr);
        CHECK(names_in(directory.path()) == std::vector<std::string>{std::string(name)});
    }

    TEST_CASE("project_rename - a folder that changed after the question keeps every file as it is") {
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("project.json", OLD_PROJECT));
        const auto found = project_rename::inspect(directory.path() / "project.json");
        CONJURE_REQUIRE_OK(found);
        REQUIRE(found.value() != nullptr);
        std::string text = std::string(OLD_PROJECT);
        std::vector<std::string> names = {"project.json"};
        SUBCASE("the new name was taken") {
            CONJURE_REQUIRE_OK(directory.write_text(NEW_NAME, "taken"));
            names.insert(names.begin(), std::string(NEW_NAME));
        }
        SUBCASE("another project came to it") {
            CONJURE_REQUIRE_OK(directory.write_text("Another.cnjr", "another"));
            names.insert(names.begin(), "Another.cnjr");
        }
        SUBCASE("the project was edited") {
            text = R"({"name":"Older Game","version":"2"})";
            CONJURE_REQUIRE_OK(directory.write_text("project.json", text));
        }
        CONJURE_CHECK_ERROR(found.value()->commit(), core::error_code::IO_FAILURE);
        CHECK(names_in(directory.path()) == names);
        CHECK(editor_test::read_text_file(directory.path() / "project.json") == text);
        if (names.front() == NEW_NAME) {
            CHECK(editor_test::read_text_file(directory.path() / NEW_NAME) == "taken");
        }
    }

    TEST_CASE("project_rename - a read-only project file and a taken name are refused before anybody is asked") {
        const testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("project.json", OLD_PROJECT));
        const auto file = directory.path() / "project.json";
        SUBCASE("read-only") {
            std::error_code error = {};
            std::filesystem::permissions(file, WRITE, std::filesystem::perm_options::remove, error);
            REQUIRE_FALSE(error);
            CONJURE_CHECK_ERROR(project_rename::inspect(file), core::error_code::IO_FAILURE);
            std::filesystem::permissions(file, perms::owner_write, std::filesystem::perm_options::add, error);
            CHECK_FALSE(error);
            CHECK(names_in(directory.path()) == std::vector<std::string>{"project.json"});
        }
        SUBCASE("a taken name") {
            CONJURE_REQUIRE_OK(directory.write_text(NEW_NAME, "taken"));
            CONJURE_CHECK_ERROR(project_rename::inspect(file), core::error_code::IO_FAILURE);
            CHECK(editor_test::read_text_file(directory.path() / NEW_NAME) == "taken");
        }
        CHECK(editor_test::read_text_file(file) == OLD_PROJECT);
    }
}
