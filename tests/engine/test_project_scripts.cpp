#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/error.h"
#include "conjure/core/hash.h"
#include "conjure/engine/project_scripts.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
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
            write_file(scripts_folder(root) / "Swing.cs", "class Swing {}");
            write_file(scripts_folder(root) / "Door.cs", "class Door {}");
            write_file(game_project_file(root), "<Project/>");
            write_file(tool, "tool");
            write_file(engine, "engine");
            write_file(assembly, "game");
            note();
        }

        [[nodiscard]] std::vector<script_build_input> scripts() const {
            const core::result<path_list> found = find_scripts(scripts_folder(root));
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
        const std::filesystem::path script = scripts_folder(project.root) / "Swing.cs";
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
        const std::filesystem::path scripts = scripts_folder(project.root);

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
        const core::result<path_list> found = find_scripts(scripts_folder(moved));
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
        const std::filesystem::path script = scripts_folder(project.root) / "Swing.cs";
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
