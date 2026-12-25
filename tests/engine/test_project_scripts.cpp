#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/error.h"
#include "conjure/engine/project_scripts.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// Where a project's scripts, project file and build output lie today, and which files count as scripts.

using namespace conjure;
using namespace conjure::engine;

namespace {
    using path_list = std::vector<std::filesystem::path>;

    void write_file(const std::filesystem::path &file, std::string_view text = "// script\n") {
        std::filesystem::create_directories(file.parent_path());
        std::ofstream output(file, std::ios::binary);
        output << text;
        REQUIRE(output.good());
    }
}

TEST_SUITE("engine/project_scripts") {

    TEST_CASE("project_scripts - the scripts, their project file and the build lie in the project's scripts folder") {
        const std::filesystem::path root = "game";
        CHECK(scripts_folder(root) == root / "scripts");
        CHECK(game_project_file(root) == root / "scripts" / "Game.csproj");
        CHECK(script_build_folder(root, "Debug") == root / "scripts" / "bin" / "Debug");
        CHECK(built_game_assembly(root, "Release") == root / "scripts" / "bin" / "Release" / "Game.dll");
    }

    TEST_CASE("is_script_build_output - only what lies inside bin or obj at the top") {
        CHECK(is_script_build_output(std::filesystem::path("bin") / "Debug" / "Game.dll"));
        CHECK(is_script_build_output(std::filesystem::path("obj") / "Game.AssemblyInfo.cs"));
        CHECK_FALSE(is_script_build_output("bin"));
        CHECK_FALSE(is_script_build_output("obj.cs"));
        CHECK_FALSE(is_script_build_output(std::filesystem::path("enemies") / "bin" / "Slime.cs"));
        CHECK_FALSE(is_script_build_output({}));
    }

    TEST_CASE("find_scripts - every .cs file below the folder, sorted, without MSBuild's output") {
        const testing::temp_directory directory = {};
        const std::filesystem::path folder = directory.path() / "scripts";
        write_file(folder / "Swing.cs");
        write_file(folder / "Door.cs");
        write_file(folder / "enemies" / "Slime.cs");
        write_file(folder / "enemies" / "bin" / "Kept.cs");
        write_file(folder / "bin" / "Debug" / "Copied.cs");
        write_file(folder / "obj" / "Game.AssemblyInfo.cs");
        write_file(folder / "Game.csproj");
        write_file(folder / "notes.cs.txt");
        write_file(folder / "Loud.CS");
        std::filesystem::create_directories(folder / "Folder.cs");

        const core::result<path_list> found = find_scripts(folder);
        CONJURE_REQUIRE_OK(found);
        const path_list expected = {
          folder / "Door.cs",
          folder / "Swing.cs",
          folder / "enemies" / "Slime.cs",
          folder / "enemies" / "bin" / "Kept.cs"
        };
        CHECK(found.value().size() == expected.size());
        for (const std::filesystem::path &script : expected) {
            CAPTURE(script);
            CHECK(std::find(found.value().begin(), found.value().end(), script) != found.value().end());
        }
        CHECK(std::is_sorted(found.value().begin(), found.value().end()));
    }

    TEST_CASE("find_scripts - a linked folder is not followed") {
        const testing::temp_directory directory = {};
        const std::filesystem::path folder = directory.path() / "scripts";
        write_file(folder / "Swing.cs");
        write_file(directory.path() / "shared" / "Shared.cs");
        const std::string failure = testing::link_folder(directory.path() / "shared", folder / "linked");
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);

        const core::result<path_list> found = find_scripts(folder);
        CONJURE_REQUIRE_OK(found);
        CHECK(found.value() == path_list{folder / "Swing.cs"});
    }

    TEST_CASE("find_scripts - a project without the folder has no scripts") {
        const testing::temp_directory directory = {};
        const core::result<path_list> found = find_scripts(directory.path() / "scripts");
        CONJURE_REQUIRE_OK(found);
        CHECK(found.value().empty());

        write_file(directory.path() / "file");
        const core::result<path_list> file = find_scripts(directory.path() / "file");
        CONJURE_REQUIRE_OK(file);
        CHECK(file.value().empty());
    }

    TEST_CASE("find_scripts - a folder it may not list is refused, or left out when asked") {
        const testing::temp_directory directory = {};
        const std::filesystem::path folder = directory.path() / "scripts";
        const std::filesystem::path closed = folder / "closed";
        write_file(folder / "Swing.cs");
        write_file(closed / "Hidden.cs");
        std::error_code error = {};
        std::filesystem::permissions(closed, std::filesystem::perms::none, error);
        const std::filesystem::directory_iterator probe(closed, error);
        if (!error) {
            std::filesystem::permissions(closed, std::filesystem::perms::owner_all, error);
            MESSAGE("not exercised: this system or user lists a folder without permissions");
            return;
        }

        const core::result<path_list> refused = find_scripts(folder);
        const core::result<path_list> skipped = find_scripts(folder, unreadable_folders::SKIP);
        std::filesystem::permissions(closed, std::filesystem::perms::owner_all, error);
        CONJURE_CHECK_ERROR(refused, core::error_code::IO_FAILURE);
        CHECK(refused.get_error().message().find("scripts") != std::string::npos);
        CONJURE_REQUIRE_OK(skipped);
        CHECK(skipped.value() == path_list{folder / "Swing.cs"});
    }
}
