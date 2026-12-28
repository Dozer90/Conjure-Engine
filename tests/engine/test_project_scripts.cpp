#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/project_scripts.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// Where a project's scripts, project file and build output lie today, which files count as scripts, and when a build
// still belongs to the files it was made from.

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

    [[nodiscard]] std::string read_text(const std::filesystem::path &file) {
        std::ifstream input(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), {});
    }

    /// <summary>
    /// A project with two scripts, a DLL its project file names, one from elsewhere, and a build with its note.
    /// </summary>
    struct built_project {
        testing::temp_directory directory = {};
        std::filesystem::path above = directory.path() / "games";
        std::filesystem::path root = above / "swing";
        std::filesystem::path assembly = built_game_assembly(root, "Debug");
        std::filesystem::path tool = root / "libs" / "Tool.dll";
        std::filesystem::path managed = directory.path() / "engine";
        std::filesystem::path engine = managed / "Conjure.Managed.dll";

        built_project() {
            write_file(folder() / "Swing.cs", "class Swing {}");
            write_file(folder() / "Door.cs", "class Door {}");
            write_file(game_project_file(root), "<Project/>");
            write_file(tool, "tool");
            write_file(engine, "engine");
            write_file(assembly, "game");
            note();
        }

        [[nodiscard]] std::filesystem::path folder() const {
            return default_scripts_folder(root / "assets");
        }

        [[nodiscard]] std::vector<script_build_input> scripts() const {
            const core::result<path_list> found = find_scripts(folder());
            CONJURE_REQUIRE_OK(found);
            const core::result<std::vector<script_build_input>> hashed = hash_script_build_inputs(found.value());
            CONJURE_REQUIRE_OK(hashed);
            return hashed.value();
        }

        [[nodiscard]] script_build_inputs inputs() const {
            script_build_inputs inputs = {};
            inputs.scripts = scripts();
            const auto projectFiles = hash_script_build_inputs(find_script_project_files(root));
            CONJURE_REQUIRE_OK(projectFiles);
            inputs.projectFiles = projectFiles.value();
            const auto references = hash_script_build_inputs(path_list{tool, engine});
            CONJURE_REQUIRE_OK(references);
            inputs.references = references.value();
            return inputs;
        }

        void note() const {
            CONJURE_REQUIRE_OK(write_script_build_note(root, assembly, inputs()));
        }

        [[nodiscard]] script_build_changes changes() const {
            return compare_script_build(root, assembly, scripts(), managed);
        }
    };
}

TEST_SUITE("engine/project_scripts") {

    TEST_CASE("project_scripts - scripts lie in the assets, their project file at the root, a build in .conjure") {
        const std::filesystem::path root = "game";
        const std::filesystem::path artifacts = root / ".conjure" / "scripts";
        CHECK(default_scripts_folder(root / "content") == root / "content" / "scripts");
        CHECK(old_scripts_folder(root) == root / "scripts");
        CHECK(game_project_file(root) == root / "Game.csproj");
        CHECK(script_artifacts_folder(root) == artifacts);
        CHECK(script_build_folder(root, "Debug") == artifacts / "bin" / "Debug");
        CHECK(built_game_assembly(root, "Release") == artifacts / "bin" / "Release" / "Game.dll");
    }

    TEST_CASE("script_assets_folder - the folder project.json names, when it lies inside the project's folder") {
        const testing::temp_directory directory = {};
        const std::filesystem::path root = directory.path() / "swing";
        const auto folder_for = [&root](const std::filesystem::path &assetsRoot) {
            const core::result<std::string> folder = script_assets_folder(root, assetsRoot);
            CONJURE_REQUIRE_OK(folder);
            return folder.value();
        };
        CHECK(folder_for("assets") == "assets");
        CHECK(folder_for("content/game/") == "content/game");
        CHECK(folder_for("./assets/../data") == "data");
        CHECK(folder_for(root / "assets") == "assets");
        for (const char *outside : {"..", "../shared", ".", "assets/.."}) {
            CAPTURE(outside);
            const core::result<std::string> refused = script_assets_folder(root, outside);
            CONJURE_CHECK_ERROR(refused, core::error_code::INVALID_STATE);
            const std::string message = std::format(
              "Scripts need an assets folder inside the project folder. project.json sets assets_root to '{}'.",
              outside
            );
            CHECK(refused.get_error().message() == message);
        }
        CONJURE_CHECK_ERROR(script_assets_folder(root, directory.path() / "shared"), core::error_code::INVALID_STATE);
    }

    TEST_CASE("find_project_scripts - the C# files the asset database lists in the project's assets, in any folder") {
        const testing::temp_directory directory = {};
        const std::filesystem::path root = directory.path();
        const std::filesystem::path assets = root / "assets";
        for (const char *file : {
               "scripts/Swing.cs", "enemies/Slime.cs", "Door.cs", ".hidden/Ghost.cs", "scripts/bin/Debug/Copied.cs",
               "scripts/obj/Game.AssemblyInfo.cs", "bin.cs"
             }) {
            write_file(assets / file);
        }
        write_file(assets / "notes.cs.txt");
        write_file(assets / "Loud.CS");
        write_file(assets / "Gone.cs");
        write_file(root / "packs" / "Other.cs");
        core::vfs::native_file_system files(root);
        assets::importer_registry importers = {};
        assets::asset_type_registry types = {};
        assets::asset_database database(files, importers, types);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("packs", "packs"));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(database.scan());
        std::filesystem::remove(assets / "Gone.cs");
        CONJURE_REQUIRE_OK(database.scan());

        const std::vector<project_script> scripts = find_project_scripts(database, assets);
        std::vector<std::string> listed = {};
        for (const project_script &script : scripts) {
            CAPTURE(script.assetPath);
            CHECK(database.find_by_path(script.assetPath) == script.id);
            CHECK(std::filesystem::is_regular_file(script.file));
            const auto hashed = hash_script_build_inputs(path_list{script.file});
            CONJURE_REQUIRE_OK(hashed);
            CHECK(script.hash == hashed.value()[0].hash);
            listed.push_back(script.assetPath);
            const bool inBuildFolder = script.assetPath.find("/bin/") != std::string::npos ||
              script.assetPath.find("/obj/") != std::string::npos;
            const bool loud = script.assetPath == "assets://Loud.CS";
            script_use expected = inBuildFolder ? script_use::IN_BUILD_FOLDER : script_use::COMPILED;
#if !defined(_WIN32)
            expected = loud ? script_use::ENDING_NOT_LOWER_CASE : expected;
#endif
            CHECK((loud || script.file.extension() == ".cs"));
            CHECK(script.use == expected);
        }
        const std::vector<std::string> everything = {
          "assets://.hidden/Ghost.cs", "assets://Door.cs", "assets://Loud.CS", "assets://bin.cs",
          "assets://enemies/Slime.cs", "assets://scripts/Swing.cs", "assets://scripts/bin/Debug/Copied.cs",
          "assets://scripts/obj/Game.AssemblyInfo.cs"
        };
        CHECK(listed == everything);
    }

    TEST_CASE("find_stray_scripts - C# files in the project's folder itself and in its old scripts folder") {
        const testing::temp_directory directory = {};
        const std::filesystem::path root = directory.path() / "swing";
        write_file(root / "Foo.cs");
        write_file(root / "tools" / "Build.cs");
        write_file(root / "assets" / "Swing.cs");
        CHECK(find_stray_scripts(root, root / "assets") == path_list{root / "Foo.cs"});

        write_file(root / "scripts" / "Door.cs");
        write_file(root / "scripts" / "enemies" / "Slime.cs");
        write_file(root / "scripts" / "obj" / "Game.AssemblyInfo.cs");
        write_file(root / "scripts" / "bin" / "Debug" / "Copied.cs");
        const path_list strays = {
          root / "Foo.cs", root / "scripts" / "Door.cs", root / "scripts" / "enemies" / "Slime.cs"
        };
        CHECK(find_stray_scripts(root, root / "assets") == strays);

        // A project whose assets folder is that one, or lies in it.
        CHECK(find_stray_scripts(root, root / "scripts") == path_list{root / "Foo.cs"});
        const path_list beside = {root / "Foo.cs", root / "scripts" / "Door.cs"};
        CHECK(find_stray_scripts(root, root / "scripts" / "enemies") == beside);
        CHECK(find_stray_scripts(directory.path() / "none", directory.path() / "none" / "assets").empty());
    }

    TEST_CASE("find_stray_scripts - the old scripts folder kept what lies in a deeper bin or obj") {
        // Its project file left out those two at the top alone, so these were scripts of the game.
        const testing::temp_directory directory = {};
        const std::filesystem::path root = directory.path();
        write_file(root / "scripts" / "obj" / "Made.cs");
        write_file(root / "scripts" / "enemies" / "bin" / "Kept.cs");
        CHECK(find_stray_scripts(root, root / "assets") == path_list{root / "scripts" / "enemies" / "bin" / "Kept.cs"});
    }

    TEST_CASE("find_stray_scripts - an old scripts folder that is a link into the assets holds none") {
        const testing::temp_directory directory = {};
        const std::filesystem::path root = directory.path();
        write_file(root / "assets" / "scripts" / "Swing.cs");
        const std::string failure = testing::link_folder(root / "assets" / "scripts", root / "scripts");
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        CHECK(find_stray_scripts(root, root / "assets").empty());
    }

    TEST_CASE("find_project_scripts - a script whose .meta can't be read has the hash of its file") {
        const testing::temp_directory directory = {};
        const std::filesystem::path assets = directory.path() / "assets";
        const std::filesystem::path file = assets / "Swing.cs";
        write_file(file, "class Swing {}");
        write_file(assets / "Swing.cs.meta", "{ not json");
        core::vfs::native_file_system files(directory.path());
        assets::importer_registry importers = {};
        assets::asset_type_registry types = {};
        assets::asset_database database(files, importers, types);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.open(".conjure/cache", "test"));
        CONJURE_REQUIRE_OK(database.scan());
        const auto hash_of = [&file]() {
            const auto hashed = hash_script_build_inputs(path_list{file});
            CONJURE_REQUIRE_OK(hashed);
            return hashed.value()[0].hash;
        };
        const std::vector<project_script> before = find_project_scripts(database, assets);
        REQUIRE(before.size() == 1);
        CHECK(before[0].hash == hash_of());
        write_file(file, "class Swing { int n; }");
        const std::vector<project_script> after = find_project_scripts(database, assets);
        REQUIRE(after.size() == 1);
        CHECK(after[0].hash == hash_of());
        CHECK(after[0].hash != before[0].hash);
    }

    TEST_CASE("script_path_problem - names what can't be stored or listed, and what to do") {
        const auto problem = [](std::string_view path) {
            return script_path_problem(path, "content");
        };
        for (const char *usable : {"Swing.cs", "enemies/Slime.cs", ".hidden/Ghost.cs", "a b/It's.cs", "obj/Made.cs"}) {
            CAPTURE(usable);
            CHECK(problem(usable).empty());
        }
        CHECK(problem("C#/Player.cs") ==
              "content/C#/Player.cs has a name the project can't use: # isn't allowed. Rename the folder C#.");
        CHECK(problem("Boss?.cs") == "content/Boss?.cs has a name the project can't use: ? isn't allowed. Rename it.");
        CHECK(problem("a\\b.cs") == "content/a\\b.cs has a name the project can't use: \\ isn't allowed. Rename it.");
        CHECK(problem("Enemies./Slime.cs").find("a name can't end with a dot.") != std::string::npos);
        CHECK(problem("Enemies /Slime.cs").find("a name can't end with a space.") != std::string::npos);
        CHECK(problem("con/Slime.cs").find("Windows keeps the name con for itself.") != std::string::npos);
        CHECK(problem("a\nb.cs").find("it holds a control character.") != std::string::npos);
        CHECK(problem(".conjure/Made.cs").starts_with("The Assets panel doesn't show content/.conjure/Made.cs"));
        CHECK(problem("enemies/.conjure/Made.cs").empty());
        CHECK(problem("Swing.tmp-1.cs").starts_with("The Assets panel doesn't show content/Swing.tmp-1.cs"));
    }

    TEST_CASE("check_script_places - what the asset database can't list stops a build, three by name") {
        const testing::temp_directory directory = {};
        const std::filesystem::path assets = directory.path() / "assets";
        const std::filesystem::path shared = directory.path() / "shared";
        write_file(assets / "Swing.cs");
        write_file(assets / "C#" / "obj" / "Made.cs");      // no build takes it
        write_file(shared / "pictures" / "notes.txt");
        write_file(shared / "tools" / "deep" / "Tool.cs");
        const std::string pictures = testing::link_folder(shared / "pictures", assets / "pictures");
        REQUIRE_MESSAGE(pictures.empty(), "cannot link a folder: " << pictures);
        CONJURE_CHECK_OK(check_script_places(assets, "assets"));
        CONJURE_CHECK_OK(check_script_places(directory.path() / "none", "assets"));

        const std::string tools = testing::link_folder(shared / "tools", assets / "tools");
        REQUIRE_MESSAGE(tools.empty(), "cannot link a folder: " << tools);
        const core::result<void> linked = check_script_places(assets, "assets");
        CONJURE_CHECK_ERROR(linked, core::error_code::INVALID_STATE);
        CHECK(linked.get_error().message() ==
              "assets/tools is a link to another folder. Scripts in it don't compile. Put the files themselves into "
              "assets/.");

        for (const char *name : {"A#.cs", "B#.cs", "C#.cs", "D#.cs"}) {
            write_file(assets / name);
        }
        const core::result<void> many = check_script_places(assets, "assets");
        CONJURE_CHECK_ERROR(many, core::error_code::INVALID_STATE);
        const std::string message(many.get_error().message());
        CAPTURE(message);
        CHECK(message.find("assets/B#.cs") != std::string::npos);
        CHECK(message.find("assets/C#.cs") == std::string::npos);
        CHECK(message.ends_with(" The same goes for 2 more."));
    }

    TEST_CASE("check_script_places - a linked folder that leads back to one above it ends the search") {
        const testing::temp_directory directory = {};
        const std::filesystem::path assets = directory.path() / "assets";
        const std::filesystem::path shared = directory.path() / "shared";
        write_file(assets / "Swing.cs");
        write_file(shared / "notes.txt");
        // Two of them: each round doubles the ways through one another, so no limit of the system ends it in time.
        for (const std::string_view name : {"back", "again"}) {
            const std::string back = testing::link_folder(shared, shared / name);
            REQUIRE_MESSAGE(back.empty(), "cannot link a folder: " << back);
        }
        const std::string failure = testing::link_folder(shared, assets / "shared");
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        CONJURE_CHECK_OK(check_script_places(assets, "assets"));
    }

    TEST_CASE("check_script_places - a link to a script outside the assets stops a build, one inside does not") {
        const testing::temp_directory directory = {};
        const std::filesystem::path assets = directory.path() / "assets";
        write_file(assets / "Swing.cs");
        write_file(directory.path() / "shared" / "Tool.cs");
        std::error_code error = {};
        std::filesystem::create_symlink(assets / "Swing.cs", assets / "Same.cs", error);
        if (error) {
            MESSAGE("Cannot create a file symlink on this account: " << error.message());
            return;
        }
        CONJURE_CHECK_OK(check_script_places(assets, "assets"));
        std::filesystem::create_symlink(directory.path() / "shared" / "Tool.cs", assets / "Tool.cs", error);
        REQUIRE_FALSE(error);
        const core::result<void> outside = check_script_places(assets, "assets");
        CONJURE_CHECK_ERROR(outside, core::error_code::INVALID_STATE);
        CHECK(outside.get_error().message() ==
              "assets/Tool.cs is a link to a file outside assets/, so it doesn't compile. Put the file itself into "
              "assets/.");
    }

    TEST_CASE("stray_scripts_message - names the files a person looks for, however many there are") {
        path_list strays = {"game/Foo.cs"};
        CHECK(stray_scripts_message(strays, "assets") == "Foo.cs is outside assets, so it isn't compiled.");
        strays.push_back("game/scripts/Door.cs");
        const std::string two = stray_scripts_message(strays, "content/game");
        CHECK(two == "Foo.cs and Door.cs are outside content/game, so they aren't compiled.");
        CHECK(name_files({}).empty());

        // Every file is counted, whether it is named or not.
        for (usize count = 3; count < 12; ++count) {
            CAPTURE(count);
            strays.push_back(std::format("game/scripts/Extra{}.cs", count));
            const std::string names = name_files(strays);
            const usize named = static_cast<usize>(std::ranges::count(names, '.'));
            const std::string rest = std::format(" and {} more", count - named);
            CHECK(names.starts_with("Foo.cs, Door.cs"));
            CHECK(names.ends_with(rest) == (named < count));
            CHECK(names.find("and 1 more") == std::string::npos);
        }
    }

    TEST_CASE("script_use_reason - says why a build leaves a script out, and nothing for one it takes") {
        CHECK(script_use_reason(script_use::COMPILED).empty());
        CHECK(script_use_reason(script_use::IN_BUILD_FOLDER).find("bin or obj") != std::string_view::npos);
        CHECK(script_use_reason(script_use::ENDING_NOT_LOWER_CASE).find("lower case") != std::string_view::npos);
    }

    TEST_CASE("compare_compiled_scripts - what a build compiled against the scripts of the project") {
        const testing::temp_directory directory = {};
        const std::filesystem::path assets = directory.path() / "assets";
        for (const char *file : {"scripts/Swing.cs", "Door.cs", "enemies/New.cs", "scripts/obj/Made.cs"}) {
            write_file(assets / file);
        }
        const auto script = [&assets](const char *file, script_use use = script_use::COMPILED) {
            project_script made = {};
            made.assetPath = std::string("assets://") + file;
            made.file = assets / file;
            made.use = use;
            return made;
        };
        const std::vector<project_script> scripts = {
          script("Door.cs"), script("scripts/Swing.cs"), script("scripts/obj/Made.cs", script_use::IN_BUILD_FOLDER)
        };

        const std::filesystem::path made = assets / "scripts/obj/Made.cs";
        const auto files_of = [](const std::vector<project_script> &listed) {
            path_list files = {};
            for (const project_script &one : listed) {
                files.push_back(one.file);
            }
            return files;
        };

        SUBCASE("the same files") {
            const path_list compiled = {assets / "scripts" / ".." / "Door.cs", assets / "scripts" / "Swing.cs"};
            const auto difference = compare_compiled_scripts(compiled, scripts, assets, "assets");
            CONJURE_REQUIRE_OK(difference);
            CHECK(difference.value().unknown.empty());
            CHECK(files_of(difference.value().leftOut) == path_list{made});
            CHECK(difference.value().leftOut[0].use == script_use::IN_BUILD_FOLDER);
        }
        SUBCASE("one that only this project's file takes") {
            const path_list compiled = {assets / "Door.cs", assets / "scripts" / "Swing.cs", made};
            const auto difference = compare_compiled_scripts(compiled, scripts, assets, "assets");
            CONJURE_REQUIRE_OK(difference);
            CHECK(difference.value().unknown.empty());
            CHECK(difference.value().leftOut.empty());
        }
        SUBCASE("one the project file removes and one the project does not know yet") {
            const path_list compiled = {assets / "scripts" / "Swing.cs", assets / "enemies" / "New.cs"};
            const auto difference = compare_compiled_scripts(compiled, scripts, assets, "assets");
            CONJURE_REQUIRE_OK(difference);
            CHECK(difference.value().unknown == std::vector<std::string>{"assets://enemies/New.cs"});
            CHECK(files_of(difference.value().leftOut) == path_list{assets / "Door.cs", made});
            CHECK(difference.value().leftOut[0].use == script_use::COMPILED);
        }
        SUBCASE("one behind a link that leads out of the assets") {
            write_file(directory.path() / "shared" / "Shared.cs");
            const std::string failure = testing::link_folder(directory.path() / "shared", assets / "linked");
            REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
            const path_list compiled = {
              assets / "Door.cs", assets / "scripts" / "Swing.cs", assets / "linked" / "Shared.cs"
            };
            const auto difference = compare_compiled_scripts(compiled, scripts, assets, "assets");
            REQUIRE_FALSE(difference.has_value());
            CHECK(difference.get_error().is(core::error_code::INVALID_STATE));
            CHECK(difference.get_error().message().find("linked/Shared.cs") != std::string::npos);
            CHECK(difference.get_error().message().find("Door.cs") == std::string::npos);
        }
        SUBCASE("an assets folder that is a link itself") {
            const std::filesystem::path linked = directory.path() / "content";
            const std::string failure = testing::link_folder(assets, linked);
            REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
            const path_list compiled = {linked / "Door.cs", assets / "scripts" / "Swing.cs"};
            const auto difference = compare_compiled_scripts(compiled, scripts, linked, "content");
            CONJURE_REQUIRE_OK(difference);
            CHECK(difference.value().unknown.empty());
            CHECK(files_of(difference.value().leftOut) == path_list{made});
        }
    }

    TEST_CASE("game_project_text - the template compiles the project's assets folder by its own name") {
        const std::string usual = game_project_text("assets");
        CHECK(usual.find("<Compile Include=\"assets/**/*.cs\" Exclude=\"assets/**/bin/**;assets/**/obj/**\" />") !=
              std::string::npos);
        CHECK(usual.find("<EnableDefaultItems>false</EnableDefaultItems>") != std::string::npos);
        CHECK(usual.find("<Import Project=\".conjure/scripts/Conjure.props\"") != std::string::npos);

        const std::string named = game_project_text("con tent/g&d;$(x)");
        const std::string escaped = "con tent/g&amp;d%3B%24(x)";
        CHECK(named.find("Include=\"" + escaped + "/**/*.cs\"") != std::string::npos);
        CHECK(named.find("Exclude=\"" + escaped + "/**/bin/**;" + escaped + "/**/obj/**\"") != std::string::npos);
        CHECK(named.find("assets/**") == std::string::npos);
    }

    TEST_CASE("write_missing_game_project - writes the project file once and never over one that is there") {
        const testing::temp_directory directory = {};
        const std::filesystem::path root = directory.path();
        const core::result<bool> written = write_missing_game_project(root, "content");
        CONJURE_REQUIRE_OK(written);
        CHECK(written.value());
        CHECK(read_text(game_project_file(root)) == game_project_text("content"));

        write_file(game_project_file(root), "<Project/>");
        const core::result<bool> kept = write_missing_game_project(root, "content");
        CONJURE_REQUIRE_OK(kept);
        CHECK_FALSE(kept.value());
        CHECK(read_text(game_project_file(root)) == "<Project/>");
    }

    TEST_CASE("write_script_build_props - names the folder of Conjure's DLLs for a build outside the editor") {
        const testing::temp_directory directory = {};
        const std::filesystem::path file = script_artifacts_folder(directory.path()) / "Conjure.props";
        CONJURE_REQUIRE_OK(write_script_build_props(directory.path(), "tools/R&D 100%/managed"));
        CHECK(read_text(file).find(">tools/R&amp;D 100%25/managed</ConjureManagedDir>") != std::string::npos);

        const std::filesystem::file_time_type earlier = std::filesystem::last_write_time(file) - std::chrono::hours(1);
        std::filesystem::last_write_time(file, earlier);
        CONJURE_REQUIRE_OK(write_script_build_props(directory.path(), "tools/R&D 100%/managed"));
        CHECK(std::filesystem::last_write_time(file) == earlier);
        CONJURE_REQUIRE_OK(write_script_build_props(directory.path(), "other/managed"));
        CHECK(read_text(file).find(">other/managed</ConjureManagedDir>") != std::string::npos);
    }

    TEST_CASE("write_script_build_props - a moved project finds the new SDK and still allows a build override") {
        const testing::temp_directory directory = {};
        const std::filesystem::path first = directory.path() / "first";
        const std::filesystem::path moved = directory.path() / u8"Jeu de L\u00E9a";
        CONJURE_REQUIRE_OK(write_script_build_props(first, "old/managed"));
        std::filesystem::rename(first, moved);
        const std::filesystem::path managed = u8"J\u00F6rg's R&D 50%;$(x)@home/managed";
        CONJURE_REQUIRE_OK(write_script_build_props(moved, managed));

        const std::filesystem::path file = script_artifacts_folder(moved) / "Conjure.props";
        const std::string text = read_text(file);
        CHECK(text.find("Condition=\"'$(ConjureManagedDir)' == ''\"") != std::string::npos);
        CHECK(text.find(">J\xC3\xB6rg's R&amp;D 50%25%3B%24(x)%40home/managed</ConjureManagedDir>") !=
              std::string::npos);
        CHECK(text.find("old/managed") == std::string::npos);
        std::filesystem::remove(file);
        CONJURE_REQUIRE_OK(write_script_build_props(moved, managed));
        CHECK(read_text(file) == text);
    }

    TEST_CASE("write_script_build_props - upgrades only the earlier wrapper and keeps other warnings as errors") {
        const testing::temp_directory directory = {};
        const auto file = script_artifacts_folder(directory.path()) / "Conjure.props";
        const std::string previous =
          "<Project>\n"
          "  <!-- Written by the Conjure editor. Game.csproj reads it, so an IDE finds Conjure's DLLs. -->\n"
          "  <PropertyGroup Condition=\"'$(ConjureManagedDir)' == ''\">\n"
          "    <ConjureManagedDir>tools/R&amp;D%25</ConjureManagedDir>\n"
          "  </PropertyGroup>\n"
          "</Project>\n";
        constexpr std::string_view warning =
          "<WarningsNotAsErrors>$(WarningsNotAsErrors);CS0108;CS8981</WarningsNotAsErrors>";
        write_file(file, previous);
        SUBCASE("same path upgrades once even when the build supplies the SDK path") {
            CONJURE_REQUIRE_OK(write_script_build_props(directory.path(), "tools/R&D%"));
            const auto now = read_text(file);
            REQUIRE(now.starts_with(previous.substr(0, previous.find("</Project>"))));
            CHECK(now.find(std::string("  <PropertyGroup>\n    ") + std::string(warning)) != std::string::npos);
            CHECK(managed_build_targets().find(warning) != std::string_view::npos);
            const auto older = std::filesystem::last_write_time(file) - std::chrono::hours(1);
            std::filesystem::last_write_time(file, older);
            CONJURE_REQUIRE_OK(write_script_build_props(directory.path(), "tools/R&D%"));
            CHECK(std::filesystem::last_write_time(file) == older);
        }
        SUBCASE("an edited old wrapper stays untouched") {
            const auto custom = previous.substr(0, previous.find("</Project>")) + "  <!-- Mine -->\n</Project>\n";
            write_file(file, custom);
            CONJURE_CHECK_ERROR(write_script_build_props(directory.path(), "next"), core::error_code::IO_FAILURE);
            CHECK(read_text(file) == custom);
        }
        SUBCASE("a change to the warning list stays untouched") {
            CONJURE_REQUIRE_OK(write_script_build_props(directory.path(), "tools/R&D%"));
            auto custom = read_text(file);
            const auto code = custom.find("CS0108");
            REQUIRE(code != std::string::npos);
            custom.insert(code, "CS0168;");
            write_file(file, custom);
            CONJURE_CHECK_ERROR(write_script_build_props(directory.path(), "next"), core::error_code::IO_FAILURE);
            CHECK(read_text(file) == custom);
        }
    }

    TEST_CASE("write_script_build_props - upgrades the generated Enabled wrapper for lowercase types") {
        const testing::temp_directory directory = {};
        const auto file = script_artifacts_folder(directory.path()) / "Conjure.props";
        CONJURE_REQUIRE_OK(write_script_build_props(directory.path(), "sdk"));
        const auto current = read_text(file);
        auto previous = current;
        const auto code = previous.find(";CS8981");
        REQUIRE(code != std::string::npos);
        previous.erase(code, std::string_view(";CS8981").size());
        write_file(file, previous);
        CONJURE_REQUIRE_OK(write_script_build_props(directory.path(), "sdk"));
        CHECK(read_text(file) == current);
    }

    TEST_CASE("write_script_build_props - leaves an unfamiliar file and additions to a generated file intact") {
        const testing::temp_directory directory = {};
        const std::filesystem::path file = script_artifacts_folder(directory.path()) / "Conjure.props";
        CONJURE_REQUIRE_OK(write_script_build_props(directory.path(), "old/managed"));
        std::string previous = read_text(file);
        SUBCASE("an unrelated file") {
            previous = "<Project/>";
        }
        SUBCASE("another property under the same generated comment") {
            const usize end = previous.find("</ConjureManagedDir>");
            REQUIRE(end != std::string::npos);
            previous.insert(end, "</ConjureManagedDir><Mine>1</Mine><ConjureManagedDir>");
        }
        SUBCASE("a hard link to the original file") {
            std::error_code error = {};
            std::filesystem::create_hard_link(file, directory.path() / "mine.props", error);
            REQUIRE_MESSAGE(!error, "cannot link the props file: " << error.message());
        }
        write_file(file, previous);
        const auto changed = write_script_build_props(directory.path(), "new/managed");
        CONJURE_CHECK_ERROR(changed, core::error_code::IO_FAILURE);
        CHECK(read_text(file) == previous);
    }

    TEST_CASE("write_script_build_props - refuses a linked folder or destination") {
        const testing::temp_directory directory = {};
        const std::filesystem::path shared = directory.path() / "shared";
        const std::filesystem::path root = directory.path() / "game";
        std::filesystem::create_directories(shared);
        std::filesystem::path link = {};
        SUBCASE("the state folder") {
            link = root / ".conjure";
        }
        SUBCASE("the scripts folder") {
            link = script_artifacts_folder(root);
        }
        SUBCASE("the props file itself") {
            link = script_artifacts_folder(root) / "Conjure.props";
        }
        std::filesystem::create_directories(link.parent_path());
        const std::string failure = testing::link_folder(shared, link);
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        CONJURE_CHECK_ERROR(write_script_build_props(root, "engine/managed"), core::error_code::IO_FAILURE);
        CHECK(std::filesystem::is_empty(shared));
        const auto kind = core::vfs::native_kind_of(link);
        CONJURE_REQUIRE_OK(kind);
        CHECK(kind.value() == core::vfs::native_entry_kind::LINK);
    }

    TEST_CASE("find_scripts - every script a build takes, sorted, without MSBuild's output at any depth") {
        const testing::temp_directory directory = {};
        const std::filesystem::path folder = directory.path() / "scripts";
        write_file(folder / "Swing.cs");
        write_file(folder / "Door.cs");
        write_file(folder / "enemies" / "Slime.cs");
        write_file(folder / "enemies" / "bin" / "Made.cs");
        write_file(folder / "bin" / "Debug" / "Copied.cs");
        write_file(folder / "obj" / "Game.AssemblyInfo.cs");
        write_file(folder / "Game.csproj");
        write_file(folder / "notes.cs.txt");
        write_file(folder / "Loud.CS");
        std::filesystem::create_directories(folder / "Folder.cs");

        const core::result<path_list> found = find_scripts(folder);
        CONJURE_REQUIRE_OK(found);
        path_list expected = {folder / "Door.cs", folder / "Swing.cs", folder / "enemies" / "Slime.cs"};
#if defined(_WIN32)
        expected.push_back(folder / "Loud.CS");     // *.cs matches either case there
#endif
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

    TEST_CASE("compare_script_build - a build is current while nothing it was made from changed") {
        const built_project project = {};
        const script_build_changes changes = project.changes();
        CHECK(changes.hasNote);
        CHECK_FALSE(changes.assemblyChanged);
        CHECK(changes.changed.empty());
        CHECK(changes.added.empty());
        CHECK(changes.removed.empty());
        CHECK(changes.is_current());
    }

    TEST_CASE("compare_script_build - times alone never make a build outdated, and never keep it current") {
        const built_project project = {};
        const std::filesystem::path script = project.folder() / "Swing.cs";
        const std::filesystem::file_time_type written = std::filesystem::last_write_time(script);
        for (const std::filesystem::path &file :
             {script, game_project_file(project.root), project.tool, project.assembly}) {
            std::filesystem::last_write_time(file, written + std::chrono::hours(1));
        }
        CHECK(project.changes().is_current());

        // Another text of the same length with the time of the old one.
        write_file(script, "class Swung {}");
        std::filesystem::last_write_time(script, written);
        CHECK(project.changes().changed == path_list{script});
    }

    TEST_CASE("compare_script_build - any other input makes the build outdated, by name") {
        const built_project project = {};
        const std::filesystem::path scripts = project.folder();

        SUBCASE("a changed script") {
            write_file(scripts / "Swing.cs", "class Swing { int speed; }");
            CHECK(project.changes().changed == path_list{scripts / "Swing.cs"});
        }
        SUBCASE("a new script") {
            write_file(scripts / "enemies" / "Slime.cs");
            CHECK(project.changes().added == path_list{scripts / "enemies" / "Slime.cs"});
        }
        SUBCASE("a removed script") {
            std::filesystem::remove(scripts / "Door.cs");
            CHECK(project.changes().removed == path_list{scripts / "Door.cs"});
        }
        SUBCASE("a renamed script with the same text") {
            std::filesystem::rename(scripts / "Door.cs", scripts / "Gate.cs");
            CHECK(project.changes().added == path_list{scripts / "Gate.cs"});
            CHECK(project.changes().removed == path_list{scripts / "Door.cs"});
        }
        SUBCASE("the project file alone") {
            write_file(game_project_file(project.root), "<Project></Project>");
            CHECK(project.changes().changed == path_list{game_project_file(project.root)});
        }
        SUBCASE("a new Directory.Build.props in a folder above the project") {
            write_file(project.above / "Directory.Build.props", "<Project/>");
            CHECK(project.changes().added == path_list{project.above / "Directory.Build.props"});
        }
        SUBCASE("a changed and a removed file in a folder above the project") {
            write_file(project.above / "Directory.Build.targets", "<Project/>");
            write_file(project.above / "global.json", "{}");
            project.note();
            REQUIRE(project.changes().is_current());
            write_file(project.above / "Directory.Build.targets", "<Project></Project>");
            std::filesystem::remove(project.above / "global.json");
            CHECK(project.changes().changed == path_list{project.above / "Directory.Build.targets"});
            CHECK(project.changes().removed == path_list{project.above / "global.json"});
        }
        SUBCASE("a changed DLL the project uses, in the project and outside it") {
            write_file(project.tool, "newer tool");
            write_file(project.engine, "newer engine");
            path_list expected = {project.tool, project.engine};
            std::sort(expected.begin(), expected.end());
            CHECK(project.changes().changed == expected);
        }
        SUBCASE("a DLL that is gone") {
            std::filesystem::remove(project.tool);
            CHECK(project.changes().removed == path_list{project.tool});
        }
        SUBCASE("another assembly") {
            write_file(project.assembly, "not the build");
            CHECK(project.changes().assemblyChanged);
        }
        SUBCASE("no assembly") {
            std::filesystem::remove(project.assembly);
            CHECK(project.changes().assemblyChanged);
        }
        CHECK(project.changes().hasNote);
        CHECK_FALSE(project.changes().is_current());
    }

    TEST_CASE("compare_script_build - a build without a note that can be read is not current") {
        const built_project project = {};
        const std::filesystem::path note = project.assembly.parent_path() / "build.json";
        REQUIRE(std::filesystem::is_regular_file(note));

        SUBCASE("none") {
            std::filesystem::remove(note);
        }
        SUBCASE("a damaged one") {
            write_file(note, "{\"schema_version\": 1, \"assembly\": \"0");
        }
        SUBCASE("one of another version") {
            write_file(
              note,
              R"({"schema_version": 2, "assembly": "0", "scripts": {}, "project_files": {}, "references": {}})"
            );
        }
        SUBCASE("one without its references") {
            write_file(note, R"({"schema_version": 1, "assembly": "0", "scripts": {}, "project_files": {}})");
        }
        CHECK_FALSE(project.changes().hasNote);
        CHECK_FALSE(project.changes().is_current());
    }

    TEST_CASE("compare_script_build - a build stays current when the project's folder is moved") {
        const built_project project = {};
        const std::filesystem::path moved = project.above / std::filesystem::path(u8"J\u00F6rg's swing");
        std::filesystem::rename(project.root, moved);
        const core::result<path_list> found = find_scripts(default_scripts_folder(moved / "assets"));
        CONJURE_REQUIRE_OK(found);
        const auto scripts = hash_script_build_inputs(found.value());
        CONJURE_REQUIRE_OK(scripts);
        const script_build_changes changes =
          compare_script_build(moved, built_game_assembly(moved, "Debug"), scripts.value(), project.managed);
        CHECK(changes.is_current());
    }

    TEST_CASE("compare_script_build - Conjure's own DLLs are those of the editor in use, not those of the build") {
        // An update unpacked beside the old version, which is still there.
        const built_project project = {};
        const std::filesystem::path updated = project.directory.path() / "engine_2";
        const auto changes = [&project](const std::filesystem::path &managed) {
            return compare_script_build(project.root, project.assembly, project.scripts(), managed);
        };
        write_file(updated / "Conjure.Managed.dll", "newer engine");
        CHECK(changes(updated).changed == path_list{project.engine});
        CHECK_FALSE(changes(updated).is_current());
        write_file(updated / "Conjure.Managed.dll", "engine");
        CHECK(changes(updated).is_current());
        std::filesystem::remove(updated / "Conjure.Managed.dll");
        CHECK(changes(updated).removed == path_list{project.engine});
        // Without a folder in use the noted file is the one there is.
        CHECK(changes({}).is_current());

        // A copy the project keeps itself is compared where it lies: another build would take it again.
        const std::filesystem::path own = project.root / "libs" / "Conjure.Managed.dll";
        write_file(own, "own engine");
        script_build_inputs inputs = project.inputs();
        const auto references = hash_script_build_inputs(path_list{own});
        CONJURE_REQUIRE_OK(references);
        inputs.references = references.value();
        CONJURE_REQUIRE_OK(write_script_build_note(project.root, project.assembly, inputs));
        CHECK(changes(project.managed).is_current());
    }

    TEST_CASE("write_script_build_note - a build whose input was saved while it ran gets no note") {
        const built_project project = {};
        const std::filesystem::path script = project.folder() / "Swing.cs";
        const std::filesystem::path note = project.assembly.parent_path() / "build.json";
        std::filesystem::remove(note);
        const script_build_inputs inputs = project.inputs();
        const auto save_twice = [](const std::filesystem::path &file, std::string_view text) {
            const std::filesystem::file_time_type written = std::filesystem::last_write_time(file);
            write_file(file, "what the build read");
            write_file(file, text);
            std::filesystem::last_write_time(file, written + std::chrono::seconds(2));
        };
        std::filesystem::path touched = {};

        // The old text is back, so its hash says nothing.
        SUBCASE("a script") {
            touched = script;
            save_twice(script, "class Swing {}");
        }
        SUBCASE("the project file") {
            touched = game_project_file(project.root);
            save_twice(touched, "<Project/>");
        }
        SUBCASE("a DLL") {
            touched = project.tool;
            save_twice(touched, "tool");
        }
        SUBCASE("a script that is gone") {
            touched = script;
            std::filesystem::remove(script);
        }
        const core::result<void> written = write_script_build_note(project.root, project.assembly, inputs);
        REQUIRE_FALSE(written.has_value());
        CONJURE_CHECK_ERROR(written, core::error_code::INVALID_STATE);
        CHECK(written.get_error().message().find(touched.filename().string()) != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(note));

        // Taken anew they are noted; a hash from elsewhere, without a state, is noted as it is.
        write_file(script, "class Swing {}");
        script_build_inputs again = project.inputs();
        again.scripts.front().state = std::nullopt;
        CONJURE_CHECK_OK(write_script_build_note(project.root, project.assembly, again));
        CHECK(project.changes().is_current());
    }

    TEST_CASE("hash_used_references - a reference the last build had keeps the state from before the build") {
        const built_project project = {};
        const std::filesystem::path added = project.root / "libs" / "Added.dll";
        const std::vector<script_build_input> before = hash_noted_references(project.root, project.assembly);
        REQUIRE(before.size() == 2);
        write_file(project.tool, "newer tool");
        write_file(added, "added");
        const auto used = hash_used_references(path_list{added, project.tool, project.engine}, before);
        CONJURE_REQUIRE_OK(used);
        REQUIRE(used.value().size() == 3);
        CHECK(used.value()[0].path == added);
        CHECK(used.value()[0].hash == core::hash::fnv1a64("added"));
        CHECK(used.value()[1].hash == core::hash::fnv1a64("tool"));
        CHECK(used.value()[2].hash == core::hash::fnv1a64("engine"));
        script_build_inputs inputs = project.inputs();
        inputs.references = used.value();
        CONJURE_CHECK_ERROR(
          write_script_build_note(project.root, project.assembly, inputs),
          core::error_code::INVALID_STATE
        );

        CONJURE_CHECK_ERROR(
          hash_used_references(path_list{project.root / "Gone.dll"}, before),
          core::error_code::IO_FAILURE
        );
        std::filesystem::remove(project.tool);
        CHECK(hash_noted_references(project.root, project.assembly).size() == 1);
        std::filesystem::remove(project.assembly.parent_path() / "build.json");
        CHECK(hash_noted_references(project.root, project.assembly).empty());
    }

    TEST_CASE("find_script_project_files - the project file and what MSBuild and NuGet look for up to the root") {
        const testing::temp_directory directory = {};
        const std::filesystem::path root = directory.path() / "games" / "swing";
        const auto found_below = [&]() {
            path_list files = {};
            for (const std::filesystem::path &file : find_script_project_files(root)) {
                // The machine's own files above the temporary folder are found too.
                if (*file.lexically_relative(directory.path()).begin() != "..") {
                    files.push_back(file);
                }
            }
            return files;
        };
        CHECK(found_below().empty());

        const std::filesystem::path project = game_project_file(root);
        write_file(project);
        std::filesystem::path userFile = project;
        userFile += ".user";
        path_list expected = {
          project, userFile, project.parent_path() / "packages.lock.json", root / "Directory.Packages.props",
          root / "NuGet.config", directory.path() / "games" / "Directory.Build.rsp",
          directory.path() / "Directory.Build.targets"
        };
        for (const std::filesystem::path &file : expected) {
            write_file(file);
        }
        write_file(root / "Directory.Solution.props");
        std::filesystem::create_directories(root / "global.json");
        path_list found = found_below();
        std::sort(found.begin(), found.end());
        std::sort(expected.begin(), expected.end());
        CHECK(found == expected);
    }

    TEST_CASE("hash_script_build_inputs - hashes the bytes as the asset database does and names what it cannot read") {
        const testing::temp_directory directory = {};
        const std::filesystem::path script = directory.path() / "Swing.cs";
        write_file(script, "class Swing {}\r\n");
        const auto hashed = hash_script_build_inputs(path_list{script});
        CONJURE_REQUIRE_OK(hashed);
        REQUIRE(hashed.value().size() == 1);
        CHECK(hashed.value()[0].path == script);
        CHECK(hashed.value()[0].hash == core::hash::fnv1a64("class Swing {}\r\n"));

        const auto missing = hash_script_build_inputs(path_list{script, directory.path() / "Gone.cs"});
        CONJURE_CHECK_ERROR(missing, core::error_code::IO_FAILURE);
        CHECK(missing.get_error().message().find("Gone.cs") != std::string::npos);
    }

    TEST_CASE("read_script_build_list - the scripts and DLLs a build names") {
        const testing::temp_directory directory = {};
        const std::filesystem::path list = directory.path() / "build_list.txt";
        CONJURE_CHECK_ERROR(read_script_build_list(list), core::error_code::NOT_FOUND);

        write_file(
          list,
          "script /game/assets/It's J\xC3\xB6rg.cs\r\nreference /game/libs/Tool.dll\nscript /game/a b.cs\n"
        );
        const core::result<script_build_list> read = read_script_build_list(list);
        CONJURE_REQUIRE_OK(read);
        CHECK(read.value().scripts == path_list{u8"/game/assets/It's J\u00F6rg.cs", "/game/a b.cs"});
        CHECK(read.value().references == path_list{"/game/libs/Tool.dll"});

        write_file(list, "script /game/a.cs\nsomething else\n");
        CONJURE_CHECK_ERROR(read_script_build_list(list), core::error_code::PARSE_FAILURE);
    }

    TEST_CASE("write_managed_build_targets - writes the text once and again only when the file differs") {
        const testing::temp_directory directory = {};
        const std::filesystem::path file = directory.path() / ".conjure" / "scripts" / "managed_build.targets";
        CONJURE_REQUIRE_OK(write_managed_build_targets(file));
        const auto text_of = [&]() {
            std::ifstream stream(file, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(stream), {});
        };
        CHECK(text_of() == managed_build_targets());

        const std::filesystem::file_time_type before =
          std::filesystem::last_write_time(file) - std::chrono::hours(1);
        std::filesystem::last_write_time(file, before);
        const std::filesystem::file_time_type kept = std::filesystem::last_write_time(file);
        CONJURE_REQUIRE_OK(write_managed_build_targets(file));
        CHECK(std::filesystem::last_write_time(file) == kept);

        write_file(file, "<Project/>");
        CONJURE_REQUIRE_OK(write_managed_build_targets(file));
        CHECK(text_of() == managed_build_targets());
    }

    TEST_CASE("managed_build_targets - checks the scripts only for a build that names the assets folder") {
        // The same file goes into the export's publish and the prebuilt SDK, whose sources lie elsewhere.
        const std::string_view targets = managed_build_targets();
        for (const std::string_view name :
             {"ConjureRefuseProjectReferences", "ConjureCheckScripts", "ConjureCheckLateScripts"}) {
            CAPTURE(name);
            const usize start = targets.find("<Target Name=\"" + std::string(name) + "\"");
            REQUIRE(start != std::string_view::npos);
            const std::string_view head = targets.substr(start, targets.find('>', start) - start);
            CHECK(head.find("Condition=\"'$(ConjureAssetsDir)' != ''\"") != std::string_view::npos);
        }
    }
}
