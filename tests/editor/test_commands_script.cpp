#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_assets.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/null_script_host.h"
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

// script.* (docs/design/04_editor.md 4.4, R15): sources under <project>/scripts, the managed build and the
// script component. The null host stands in for .NET.

using namespace conjure;
using namespace conjure::editor;

namespace {
    void write_file(const std::filesystem::path &path, std::string_view text) {
        std::error_code ignored = {};
        std::filesystem::create_directories(path.parent_path(), ignored);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        REQUIRE(output.is_open());
        output << text;
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// dotnet build of the generated project against the SDK built with this tree (the way script.compile
    /// runs it, without going through the editor).
    /// </summary>
    core::process_result build_scripts(const std::filesystem::path &project) {
        core::process_desc desc = {};
        desc.executable = "dotnet";
        desc.arguments = {
            "build", project.generic_string(), "-c", "Debug", "--nologo", "-clp:NoSummary",
            "-p:ConjureManagedDir=" + editor_test::managed_directory().generic_string(),
        };
        desc.captureStdout = true;
        desc.captureStderr = true;
        desc.mergeStderr = true;
        desc.timeoutSeconds = 180.0;
        desc.environment = {{"DOTNET_CLI_TELEMETRY_OPTOUT", "1"}, {"DOTNET_NOLOGO", "1"}, {"MSBUILDNODEREUSE", "0"}};
        core::result<core::process_result> run = core::process::run(desc);
        REQUIRE_MESSAGE(run.has_value(), testing::describe_error(run));
        return std::move(run).value();
    }
#endif

    /// <summary>
    /// Every entry under 'folder' at any depth (files and folders) as its path relative to 'folder' in the generic
    /// form, sorted byte-wise, so a comparison shows a temporary left beside a script, or a folder a name was split
    /// into.
    /// </summary>
    [[nodiscard]] std::vector<std::string> tree_entries(const std::filesystem::path &folder) {
        std::vector<std::string> entries = {};
        std::error_code error = {};
        std::filesystem::recursive_directory_iterator iterator(folder, error);
        const std::filesystem::recursive_directory_iterator end = {};
        while (!error && iterator != end) {
            entries.push_back(iterator->path().lexically_relative(folder).generic_string());
            iterator.increment(error);
        }
        REQUIRE_MESSAGE(!error, error.message());
        std::sort(entries.begin(), entries.end());
        return entries;
    }

    /// <summary>
    /// How many times needle occurs in text, counting occurrences that do not overlap.
    /// </summary>
    usize count_occurrences(std::string_view text, std::string_view needle) {
        usize count = 0;
        usize position = text.find(needle);
        while (position != std::string_view::npos) {
            ++count;
            position = text.find(needle, position + needle.size());
        }
        return count;
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// Creates and returns a folder below 'directory' whose path has exactly 'length' characters.
    /// </summary>
    std::filesystem::path folder_of_length(const testing::temp_directory &directory, usize length) {
        const std::filesystem::path base = testing::long_directory(directory, 160);
        REQUIRE(base.native().size() + 2 < length);
        const std::filesystem::path folder = base / std::string(length - base.native().size() - 1, 'p');
        std::error_code failure = {};
        std::filesystem::create_directory(testing::extended_length_path(folder), failure);
        REQUIRE_FALSE(failure);
        return folder;
    }
#endif
}

TEST_SUITE("editor/commands_script") {

    TEST_CASE("script.create - writes the template and the project file, undo deletes the source") {
        editor_test::headless_editor editor = {};
        const core::json::document created = editor.ok(
          "script.create",
          core::json::object({{"name", "CellBehaviour"}})
        );
        CHECK(created.root()["path"].as_string() == "CellBehaviour.cs");
        CHECK(created.root()["className"].as_string() == "Game.CellBehaviour");
        const std::filesystem::path file = editor.project_directory() / "scripts" / "CellBehaviour.cs";
        CHECK(std::filesystem::is_regular_file(file));
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "scripts" / "Game.csproj"));
        const std::string source = editor_test::read_text_file(file);
        CHECK(source.find("class CellBehaviour : ScriptBehaviour") != std::string::npos);
        CHECK(source.find("namespace Game;") != std::string::npos);
        CHECK(source.find("{NAME}") == std::string::npos);
        const core::json::document empty = editor.ok(
          "script.create",
          core::json::object({{"name", "Marker"}, {"template", "Empty"}, {"namespace", "Sweeper"}})
        );
        CHECK(empty.root()["className"].as_string() == "Sweeper.Marker");
        CHECK(editor.fail(
          "script.create",
          core::json::object({{"name", "CellBehaviour"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "script.create",
          core::json::object({{"name", "1bad"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "script.create",
          core::json::object({{"name", "X"}, {"template", "Weird"}})
        ) == protocol_error_code::INVALID_ARGS);
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "scripts" / "Game.csproj"));
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(file));
        // The first script created the project file: its undo removes it with the last source.
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "scripts" / "Game.csproj"));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == source);
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "scripts" / "Game.csproj"));
        // A plain script.delete keeps the project file.
        (void) editor.ok("script.delete", core::json::object({{"path", "CellBehaviour.cs"}}));
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "scripts" / "Game.csproj"));
    }

    TEST_CASE("regression - #379 script.create and script.write keep code edited in an IDE") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        const std::filesystem::path file = scripts / "Mover.cs";
        SUBCASE("a new script from a template") {
            (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        }
        SUBCASE("a new script from a client") {
            (void) editor.ok("script.write", core::json::object({{"path", "Mover.cs"}, {"source", "// new"}}));
        }
        SUBCASE("an existing source edited after the write") {
            write_file(file, "// old");
            (void) editor.ok("script.write", core::json::object({{"path", "Mover.cs"}, {"source", "// new"}}));
        }
        const std::string project = editor_test::read_text_file(scripts / "Game.csproj");
        write_file(file, "// IDE");
        const testing::log_capture logs = {};
        for (std::string_view step : {"history.undo", "history.redo", "history.undo"}) {
            (void) editor.ok(step);
            CHECK(editor_test::read_text_file(file) == "// IDE");
            CHECK(editor_test::read_text_file(scripts / "Game.csproj") == project);
        }
        CHECK(logs.contains(core::log_level::WARN, "Mover.cs"));
        CHECK(logs.count(core::log_level::WARN) == 1);
    }

    TEST_CASE("regression - #379 script.create undo keeps an IDE edit in a project past MAX_PATH") {
        editor_test::headless_editor_options options = {};
        options.projectFolder = [](const testing::temp_directory &directory) { return directory.deep(); };
        editor_test::headless_editor editor(options);
        REQUIRE(editor.project_directory().native().size() >= testing::PAST_MAX_PATH);
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const auto scripts = editor.project_directory() / "scripts";
        const auto file = scripts / "Mover.cs";
        const auto projectFile = scripts / "Game.csproj";
        const auto project = editor_test::read_text_file(projectFile);
        REQUIRE_FALSE(project.empty());

        // First prove the guard can read the deep file and take it back while it is still unchanged.
        (void) editor.ok("history.undo");
        REQUIRE_FALSE(std::filesystem::exists(testing::extended_length_path(file)));
        REQUIRE_FALSE(std::filesystem::exists(testing::extended_length_path(projectFile)));
        (void) editor.ok("history.redo");
        std::string edited = editor_test::read_text_file(file);
        const auto name = edited.find("Mover");
        REQUIRE(name != std::string::npos);
        edited.at(name) = 'R';   // Same size, so undo must open the source and check its contents.
        write_file(testing::extended_length_path(file), edited);

        const testing::log_capture logs = {};
        CHECK(editor.ok("history.undo").root()["applied"].as_u64() == 1);
        CHECK(editor_test::read_text_file(file) == edited);
        CHECK(editor_test::read_text_file(projectFile) == project);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "Mover.cs"));
        CHECK_FALSE(logs.contains(core::log_level::WARN, "?"));
    }

    TEST_CASE("regression - #379 script.write redo keeps later code at both new and restored paths") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "scripts" / "Mover.cs";
        SUBCASE("a new file appeared") {
            REQUIRE_FALSE(std::filesystem::exists(file));
        }
        SUBCASE("the restored code changed") {
            write_file(file, "// old");
        }
        (void) editor.ok("script.write", core::json::object({{"path", "Mover.cs"}, {"source", "// new"}}));
        (void) editor.ok("history.undo");
        write_file(file, "// IDE");
        const testing::log_capture logs = {};
        (void) editor.ok("history.redo");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == "// IDE");
        CHECK(logs.contains(core::log_level::WARN, "Mover.cs"));
    }

    TEST_CASE("regression - #379 the last script takes back only an unchanged generated project") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        const std::filesystem::path project = scripts / "Game.csproj";
        write_file(project, "<Project />");
        const testing::log_capture logs = {};
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(scripts / "Mover.cs"));
        CHECK(editor_test::read_text_file(project) == "<Project />");
        CHECK(logs.contains(core::log_level::WARN, "Game.csproj"));
        (void) editor.ok("history.redo");
        CHECK(std::filesystem::exists(scripts / "Mover.cs"));
        CHECK(editor_test::read_text_file(project) == "<Project />");
    }

    TEST_CASE("regression - #379 script redo preserves a dangling project link") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        (void) editor.ok("history.undo");
        const auto scripts = editor.project_directory() / "scripts";
        const auto project = scripts / "Game.csproj";
        REQUIRE_FALSE(std::filesystem::exists(project));
        std::error_code error = {};
        std::filesystem::create_symlink(scripts / "missing.csproj", project, error);
        if (error) {
            MESSAGE("Cannot create a file symlink on this account: " << error.message());
            return;
        }
        (void) editor.ok("history.redo");
        CHECK(std::filesystem::is_symlink(project));
        CHECK_FALSE(std::filesystem::exists(scripts / "missing.csproj"));
        CHECK(std::filesystem::is_regular_file(scripts / "Mover.cs"));
    }

    TEST_CASE("regression - #379 a blocked script.delete undo can restore the source once the name is free") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "scripts" / "Mover.cs";
        write_file(file, "// old");
        (void) editor.ok("script.delete", core::json::object({{"path", "Mover.cs"}}));
        write_file(file, "// IDE");
        const testing::log_capture logs = {};
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == "// IDE");
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == "// IDE");
        CHECK(logs.contains(core::log_level::WARN, "Mover.cs"));
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == "// old");
        write_file(file, "// IDE");
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == "// IDE");
    }

    TEST_CASE("regression - #379 script history follows the resolved path when a link changes target") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        const std::filesystem::path link = scripts / "alias";
        const std::filesystem::path original = scripts / "first" / "Mover.cs";
        const std::filesystem::path other = scripts / "second" / "Mover.cs";
        write_file(original, "// old");
        write_file(other, "// IDE");
        const std::string linked = testing::link_folder(original.parent_path(), link);
        REQUIRE_MESSAGE(linked.empty(), linked);
        SUBCASE("write") {
            (void) editor.ok("script.write", core::json::object({{"path", "alias/Mover.cs"}, {"source", "// new"}}));
        }
        SUBCASE("delete") {
            (void) editor.ok("script.delete", core::json::object({{"path", "alias/Mover.cs"}}));
        }
        const bool deleted = !std::filesystem::exists(original);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(original) == "// old");
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(link, error));
        const std::string relinked = testing::link_folder(other.parent_path(), link);
        REQUIRE_MESSAGE(relinked.empty(), relinked);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(other) == "// IDE");
        if (deleted) {
            CHECK_FALSE(std::filesystem::exists(original));
        } else {
            CHECK(editor_test::read_text_file(original) == "// new");
        }
    }

    TEST_CASE("script.create - the generated Game.csproj leaves bin/ and obj/ out of the compile glob") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::filesystem::path projectFile = editor.project_directory() / "scripts" / "Game.csproj";
        const std::string project = editor_test::read_text_file(projectFile);
        CHECK(project.find("<Compile Include=\"**/*.cs\" Exclude=\"bin/**;obj/**\" />") != std::string::npos);
    }

    TEST_CASE(
      "regression - code sweep B3-DL3-SCRIPT-TEMPLATE-A script.create writes "
      "managed/Conjure.Templates/Game/Game.csproj byte for byte"
    ) {
        // The editor wrote Game.csproj from a copy of its own in commands_script.cpp, which had drifted from the
        // template the tests compile (another Compile item, comment and error text) with nothing to notice. The
        // template file is now the one copy, embedded at build time. Both commands that create the project file write
        // it; a project that already has one keeps it.
        const std::string expected =
          editor_test::read_text_file(std::filesystem::path(CONJURE_EDITOR_TEST_GAME_PROJECT_TEMPLATE));
        REQUIRE(expected.find("<Project Sdk=\"Microsoft.NET.Sdk\">") == 0);
        editor_test::headless_editor editor = {};
        const std::filesystem::path projectFile = editor.project_directory() / "scripts" / "Game.csproj";
        SUBCASE("script.create") {
            (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
            CHECK(editor_test::read_text_file(projectFile) == expected);
        }
        SUBCASE("script.write of the first script") {
            (void) editor.ok("script.write", editor_test::script_write_args("Sub/Marker.cs", "// marker"));
            CHECK(editor_test::read_text_file(projectFile) == expected);
        }
        SUBCASE("script.create in a project that has its own Game.csproj keeps it") {
            write_file(projectFile, "<Project />\n");
            (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
            CHECK(editor_test::read_text_file(projectFile) == "<Project />\n");
        }
    }

    TEST_CASE(
      "regression - code sweep B3-DL3-SCRIPT-TEMPLATE-B script.create writes the Behaviour and Empty templates of "
      "managed/Conjure.Templates/Scripts with the name and namespace substituted"
    ) {
        // The script templates were string constants in commands_script.cpp, which tests/engine could only rebuild by
        // parsing that source as text. They are now the .cs.template files, embedded at build time; the script
        // script.create writes is the file with {NAMESPACE} and {NAME} replaced, byte for byte.
        std::string_view name = "Mover";
        std::string_view ns = "Game";
        std::string_view templateFile = "Behaviour.cs.template";
        core::json::document args = core::json::object({{"name", "Mover"}});
        SUBCASE("Behaviour, the default template, in the default namespace") {}
        SUBCASE("Behaviour named explicitly") {
            args.set("template", "Behaviour");
        }
        SUBCASE("Empty in another namespace") {
            name = "Marker";
            ns = "Other";
            templateFile = "Empty.cs.template";
            args = core::json::object({{"name", "Marker"}, {"template", "Empty"}, {"namespace", "Other"}});
        }
        const std::string source = editor_test::read_text_file(
          std::filesystem::path(CONJURE_EDITOR_TEST_SCRIPT_TEMPLATES_DIR) / std::filesystem::path(templateFile)
        );
        REQUIRE(source.find("namespace {NAMESPACE};") != std::string::npos);
        REQUIRE(source.find("public sealed class {NAME} : ScriptBehaviour") != std::string::npos);
        const std::string expected =
          core::str::replace_all(core::str::replace_all(source, "{NAMESPACE}", ns), "{NAME}", name);
        editor_test::headless_editor editor = {};
        const core::json::document created = editor.ok("script.create", args);
        CHECK(created.root()["className"].as_string() == std::format("{}.{}", ns, name));
        const std::filesystem::path file =
          editor.project_directory() / "scripts" / std::filesystem::path(std::format("{}.cs", name));
        CHECK(editor_test::read_text_file(file) == expected);
    }

    TEST_CASE("regression - code sweep F778 script.create writes a Game.csproj that targets .NET 10") {
        // The engine's managed projects and managed/Conjure.Templates/Game/Game.csproj moved to net10.0; a game
        // project the editor generates must target the same framework as the Conjure.Managed it references.
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::string project = editor_test::read_text_file(editor.project_directory() / "scripts" / "Game.csproj");
        CHECK(project.find("<TargetFramework>net10.0</TargetFramework>") != std::string::npos);
        CHECK(project.find("net8.0") == std::string::npos);
    }

    TEST_CASE("script.create - the Behaviour template moves through Transform.Translate, not an assignment to a copy") {
        // ScriptBehaviour.Transform returns a struct: assigning its Position is CS1612, a method call is not. The
        // [dotnet][slow] case below compiles the templates.
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::string behaviour = editor_test::read_text_file(editor.project_directory() / "scripts" / "Mover.cs");
        CHECK(behaviour.find("Transform.Translate(") != std::string::npos);
        CHECK(behaviour.find("Transform.Position =") == std::string::npos);
        CHECK(behaviour.find("* 0.0f") == std::string::npos);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.create - the Behaviour and Empty templates compile against Conjure.Managed [dotnet][slow]"
      * doctest::timeout(600)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE_MESSAGE(editor_test::dotnet_available(), "no dotnet answers --version: the [dotnet] case cannot run");
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        (void) editor.ok("script.create", core::json::object({{"name", "Marker"}, {"template", "Empty"}}));
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        const core::process_result first = build_scripts(scripts / "Game.csproj");
        CHECK_FALSE(first.timedOut);
        CHECK_MESSAGE(first.exitCode == 0, first.standardOutput);
        // A second build sees the first one's obj/ output: the project must not compile it again (CS2002).
        const core::process_result second = build_scripts(scripts / "Game.csproj");
        CHECK_FALSE(second.timedOut);
        CHECK_MESSAGE(second.exitCode == 0, second.standardOutput);
        // MSBuild's output never counts as a script.
        const core::json::document list = editor.ok("script.list");
        CHECK(list.root()["scripts"].size() == 2);
    }
#endif

    TEST_CASE("script.create - the generated Game.csproj pins C# 14") {
        // managed/Directory.Build.props and the game template pin LangVersion 14 as well. MSBuild takes the last value
        // of a property, so the project file holds exactly one pin. The [dotnet][slow] case below compiles a script
        // that uses C# 14 in such a project.
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::string project = editor_test::read_text_file(editor.project_directory() / "scripts" / "Game.csproj");
        CHECK(project.find("<LangVersion>14</LangVersion>") != std::string::npos);
        CHECK(count_occurrences(project, "<LangVersion>") == 1);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.create - a script that uses C# 14 compiles in the generated Game.csproj [dotnet][slow]"
      * doctest::timeout(600)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE_MESSAGE(editor_test::dotnet_available(), "no dotnet answers --version: the [dotnet] case cannot run");
        // The probe of the test scripts (managed/Conjure.TestScripts/LanguageVersionProbe.cs) uses features of C# 14:
        // written into the project beside a template script, it compiles only under a pin of 14 or above.
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::filesystem::path probeFile(CONJURE_EDITOR_TEST_LANGUAGE_PROBE);
        const std::string probe = editor_test::read_text_file(probeFile);
        REQUIRE(probe.find("class LanguageVersionProbe") != std::string::npos);
        (void) editor.ok("script.write", editor_test::script_write_args("LanguageVersionProbe.cs", probe));
        const core::process_result built = build_scripts(editor.project_directory() / "scripts" / "Game.csproj");
        CHECK_FALSE(built.timedOut);
        CHECK_MESSAGE(
          built.exitCode == 0,
          "the C# 14 probe did not compile (is LangVersion below 14?):\n" << built.standardOutput
        );
    }
#endif

    TEST_CASE("script.write / read / delete - edit sources with undo and reject paths outside scripts/") {
        editor_test::headless_editor editor = {};
        const core::json::document written = editor.ok(
          "script.write",
          core::json::object({{"path", "Sub/New.cs"}, {"source", "// first"}})
        );
        CHECK(written.root()["created"].as_bool());
        CHECK(written.root()["bytes"].as_i64() == 8);
        CHECK(editor.ok(
          "script.read",
          core::json::object({{"path", "Sub/New.cs"}})
        ).root()["source"].as_string() == "// first");
        (void) editor.ok("script.write", core::json::object({{"path", "Sub/New.cs"}, {"source", "// second"}}));
        (void) editor.ok("history.undo");
        CHECK(editor.ok(
          "script.read",
          core::json::object({{"path", "Sub/New.cs"}})
        ).root()["source"].as_string() == "// first");
        (void) editor.ok("script.delete", core::json::object({{"path", "Sub/New.cs"}}));
        CHECK(editor.fail(
          "script.read",
          core::json::object({{"path", "Sub/New.cs"}})
        ) == protocol_error_code::PATH_NOT_FOUND);
        (void) editor.ok("history.undo");
        CHECK(editor.ok(
          "script.read",
          core::json::object({{"path", "Sub/New.cs"}})
        ).root()["source"].as_string() == "// first");
        CHECK(editor.fail(
          "script.write",
          core::json::object({{"path", "../escape.cs"}, {"source", "x"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "script.write",
          core::json::object({
            {"path", (editor.project_directory() / "assets" / "x.cs").generic_string()},
            {"source", "x"},
          })
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "script.write",
          core::json::object({{"path", "notes.txt"}, {"source", "x"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "script.delete",
          core::json::object({{"path", "Missing.cs"}})
        ) == protocol_error_code::PATH_NOT_FOUND);
        CHECK(editor.fail("script.read", core::json::object({{"path", ""}})) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - code sweep F656 script.read, script.write, script.delete and script.reload answer "
      "IO_ERROR for a path that exists but is not a file") {
        editor_test::headless_editor editor = {};
        // A directory named like a script: it exists, so it is not PATH_NOT_FOUND, and it cannot be read.
        const std::filesystem::path folder = editor.project_directory() / "scripts" / "Folder.cs";
        std::error_code ignored = {};
        REQUIRE(std::filesystem::create_directories(folder, ignored));
        const protocol_response read = editor.send("script.read", core::json::object({{"path", "Folder.cs"}}));
        REQUIRE_FALSE(read.ok);
        CHECK(read.errorCode == protocol_error_code::IO_ERROR);
        CHECK(read.errorMessage.find("not a regular file") != std::string::npos);
        CHECK(editor.fail(
          "script.delete",
          core::json::object({{"path", "Folder.cs"}})
        ) == protocol_error_code::IO_ERROR);
        // script.write reads what it replaces before it writes.
        CHECK(editor.fail(
          "script.write",
          editor_test::script_write_args("Folder.cs", "// x")
        ) == protocol_error_code::IO_ERROR);
        CHECK(std::filesystem::is_directory(folder));
        const protocol_response missing = editor.send("script.read", core::json::object({{"path", "Absent.cs"}}));
        REQUIRE_FALSE(missing.ok);
        CHECK(missing.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(missing.errorMessage.find("no such file") != std::string::npos);

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // script.reload: a directory where the assembly is expected exists, so it is not "run script.compile first".
        const protocol_response reload = editor.send(
          "script.reload",
          core::json::object({{"assembly", folder.generic_string()}})
        );
        REQUIRE_FALSE(reload.ok);
        CHECK(reload.errorCode == protocol_error_code::IO_ERROR);
        CHECK(reload.errorMessage.find("not a regular file") != std::string::npos);
        const protocol_response unbuilt = editor.send(
          "script.reload",
          core::json::object({{"assembly", (folder / "Game.dll").generic_string()}})
        );
        REQUIRE_FALSE(unbuilt.ok);
        CHECK(unbuilt.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(unbuilt.errorMessage.find("script.compile") != std::string::npos);
#endif
    }

    TEST_CASE("script.write - an absolute path differing only in drive-letter case is inside scripts/ and a symlink "
      "out of it is refused") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path project = editor.project_directory();
        // The extension test stays case-sensitive: script.list and MSBuild's glob on Linux see only ".cs".
        CHECK(editor.fail(
          "script.write",
          core::json::object({{"path", "Other.CS"}, {"source", "x"}})
        ) == protocol_error_code::INVALID_ARGS);

        // Drive letters exist only where paths have a root name such as "C:".
        const std::string rootName = project.root_name().generic_string();
        if (rootName.size() == 2 && rootName[1] == ':') {
            std::string flipped = (project / "scripts" / "Flipped.cs").generic_string();
            const unsigned char letter = static_cast<unsigned char>(flipped[0]);
            flipped[0] = static_cast<char>(std::islower(letter) ? std::toupper(letter) : std::tolower(letter));
            const core::json::document written = editor.ok(
              "script.write",
              core::json::object({{"path", flipped}, {"source", "// flipped"}})
            );
            CHECK(written.root()["path"].as_string() == "Flipped.cs");
            CHECK(std::filesystem::is_regular_file(project / "scripts" / "Flipped.cs"));
        } else {
            MESSAGE("no drive letter on this platform: the case half runs on Windows only");
        }

        std::error_code linkError = {};
        std::filesystem::create_directories(project / "outside", linkError);
        std::filesystem::create_directories(project / "scripts", linkError);
        std::filesystem::create_directory_symlink(project / "outside", project / "scripts" / "link", linkError);
        if (linkError) {
            MESSAGE("the OS refused a directory symlink (" << linkError.message() << "): the link half is skipped");
            return;
        }
        CHECK(editor.fail(
          "script.write",
          core::json::object({{"path", "link/x.cs"}, {"source", "x"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(std::filesystem::exists(project / "outside" / "x.cs"));
        // A link to a missing file outside: writing through it would create the target.
        std::filesystem::create_symlink(
          project / "outside" / "gone.cs",
          project / "scripts" / "dangling.cs",
          linkError
        );
        if (linkError) {
            MESSAGE("the OS refused a file symlink (" << linkError.message() << "): the dangling half is skipped");
            return;
        }
        CHECK(editor.fail(
          "script.write",
          core::json::object({{"path", "dangling.cs"}, {"source", "x"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(std::filesystem::exists(project / "outside" / "gone.cs"));
    }

    TEST_CASE("regression - code sweep F190 script commands work on a project past MAX_PATH and answer in the usual "
      "form") {
        editor_test::headless_editor_options options = {};
        options.projectFolder = [](const testing::temp_directory &directory) { return directory.deep(); };
        editor_test::headless_editor editor(options);
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        CHECK(std::filesystem::is_regular_file(testing::extended_length_path(scripts / "Game.csproj")));
        (void) editor.ok("script.write", core::json::object({{"path", "Sub/New.cs"}, {"source", "// first"}}));
        CHECK(editor_test::read_text_file(scripts / "Sub" / "New.cs") == "// first");

        const core::json::document list = editor.ok("script.list");
        REQUIRE(list.root()["scripts"].size() == 2);
        CHECK(list.root()["scripts"][0]["path"].as_string() == "Mover.cs");
        CHECK(list.root()["scripts"][1]["path"].as_string() == "Sub/New.cs");
        CHECK(list.root()["project"].as_string().find('?') == std::string::npos);
        const core::json::document read = editor.ok("script.read", core::json::object({{"path", "Sub/New.cs"}}));
        CHECK(read.root()["source"].as_string() == "// first");
        (void) editor.ok("script.delete", core::json::object({{"path", "Sub/New.cs"}}));
        CHECK_FALSE(std::filesystem::exists(testing::extended_length_path(scripts / "Sub" / "New.cs")));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(scripts / "Sub" / "New.cs") == "// first");
    }

    TEST_CASE("regression - code sweep F190 script.write in a project past MAX_PATH refuses a link out of scripts/ and "
      "takes its folder in another letter case") {
        editor_test::headless_editor_options options = {};
        options.projectFolder = [](const testing::temp_directory &directory) { return directory.deep(); };
        editor_test::headless_editor editor(options);
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));

        const testing::temp_directory directory("editor_script_deep_link");
        const std::filesystem::path outside = directory.path() / "outside";
        std::error_code failure = {};
        REQUIRE(std::filesystem::create_directory(outside, failure));
        const std::string refused = testing::link_folder_at_any_depth(directory, outside, scripts / "link");
        REQUIRE_MESSAGE(refused.empty(), "cannot link a folder: " << refused);
        CHECK(editor.fail(
          "script.write",
          core::json::object({{"path", "link/x.cs"}, {"source", "x"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(std::filesystem::exists(outside / "x.cs"));

        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            const std::string otherCase = core::str::to_upper(scripts.generic_string()) + "/Flipped.cs";
            const core::json::document written = editor.ok(
              "script.write",
              core::json::object({{"path", otherCase}, {"source", "// flipped"}})
            );
            CHECK(written.root()["path"].as_string() == "Flipped.cs");
            CHECK(editor_test::read_text_file(scripts / "Flipped.cs") == "// flipped");
        }
    }

    TEST_CASE("script.list - lists sources and the classes the null runtime knows") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Beta"}}));
        (void) editor.ok("script.create", core::json::object({{"name", "Alpha"}}));
        const core::json::document list = editor.ok("script.list");
        REQUIRE(list.root()["scripts"].size() == 2);
        REQUIRE(list.root()["scripts"][0]["classes"].size() == 1);
        CHECK(list.root()["scripts"][0]["classes"][0]["className"].as_string() == "Game.Alpha");
        CHECK(list.root()["scripts"][1]["path"].as_string() == "Beta.cs");
        REQUIRE(list.root()["scripts"][1]["classes"].size() == 1);
        CHECK(list.root()["scripts"][1]["classes"][0]["script"].as_bool());
        CHECK(list.root()["scripts"][1]["classes"][0]["fields"].is_array());
        CHECK(list.root()["loadedClasses"].is_array());
        CHECK(list.root()["project"].as_string().find("Game.csproj") != std::string::npos);
    }

    TEST_CASE("script.list - MSBuild's bin/ and obj/ output is not listed and does not keep the project file alive") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Alpha"}}));
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        write_file(scripts / "obj" / "Debug" / "Game.AssemblyInfo.cs", "// generated by MSBuild");
        write_file(scripts / "bin" / "Debug" / "Extra.cs", "// build output");
        const core::json::document list = editor.ok("script.list");
        REQUIRE(list.root()["scripts"].size() == 1);
        CHECK(list.root()["scripts"][0]["path"].as_string() == "Alpha.cs");
        const core::json::document deleted = editor.ok(
          "script.delete",
          core::json::object({{"path", "Alpha.cs"}, {"project", true}})
        );
        CHECK(deleted.root()["projectRemoved"].as_bool());
        CHECK_FALSE(std::filesystem::exists(scripts / "Game.csproj"));
        // A nested directory that merely happens to be called obj is source, not build output.
        write_file(scripts / "Sub" / "obj" / "Nested.cs", "// a script");
        CHECK(editor.ok("script.list").root()["scripts"].size() == 1);
        // Nor can a script be written into the output directories, where it would never build or show.
        CHECK(editor.fail(
          "script.write",
          core::json::object({{"path", "obj/X.cs"}, {"source", "// x"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "script.write",
          core::json::object({{"path", "bin/Debug/X.cs"}, {"source", "// x"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(std::filesystem::exists(scripts / "obj" / "X.cs"));
        (void) editor.ok("script.write", core::json::object({{"path", "Sub/obj/Y.cs"}, {"source", "// y"}}));
    }

    TEST_CASE("regression - script.list reads the namespace and class name from the source") {
        editor_test::headless_editor editor = {};
        (void) editor.ok(
          "script.create",
          core::json::object({{"name", "Marker"}, {"template", "Empty"}, {"namespace", "Sweeper"}})
        );
        // A hand-written file whose class name differs from the file stem, with a block-scoped namespace and a
        // comment that mentions another class.
        (void) editor.ok(
          "script.write",
          core::json::object({
            {"path", "misc/odd_file.cs"},
            {"source",
             "using Conjure;\n// derived from the base class in Shared\nnamespace Studio.Game\n{\n"
             "    public sealed class RealName : ScriptBehaviour\n    {\n    }\n}\n"},
          })
        );
        (void) editor.ok("script.write", core::json::object({{"path", "Bare.cs"}, {"source", "// nothing declared"}}));
        const core::json::document list = editor.ok("script.list");
        REQUIRE(list.root()["scripts"].size() == 3);
        CHECK(list.root()["scripts"][0]["path"].as_string() == "Bare.cs");
        CHECK(list.root()["scripts"][0]["classes"].is_array());
        CHECK(list.root()["scripts"][0]["classes"].size() == 0);
        CHECK(list.root()["scripts"][1]["path"].as_string() == "Marker.cs");
        CHECK(list.root()["scripts"][1]["classes"][0]["className"].as_string() == "Sweeper.Marker");
        CHECK(list.root()["scripts"][2]["path"].as_string() == "misc/odd_file.cs");
        CHECK(list.root()["scripts"][2]["classes"][0]["className"].as_string() == "Studio.Game.RealName");
    }

    TEST_CASE("script.list - every class of a file, with its line, whether it is partial and whether it is a script") {
        editor_test::headless_editor editor = {};
        (void) editor.ok(
          "script.write",
          editor_test::script_write_args(
            "Doors.cs",
            "using Conjure;\n"
            "namespace Game;\n"
            "// class Commented : ScriptBehaviour\n"
            "public abstract class Door : ScriptBehaviour { const string Text = \"class Quoted {\"; }\n"
            "public partial class Gate : Door { }\n"
            "public class Lock { }\n"
          )
        );
        // Its base class stands in the other file.
        (void) editor.ok(
          "script.write",
          editor_test::script_write_args("Hatch.cs", "namespace Game { class Hatch : Gate { } }")
        );
        const core::json::document list = editor.ok("script.list");
        REQUIRE(list.root()["scripts"].size() == 2);
        const core::json::value doors = list.root()["scripts"][0]["classes"];
        REQUIRE(doors.size() == 3);
        CHECK(doors[0]["className"].as_string() == "Game.Door");
        CHECK(doors[0]["line"].as_u64() == 4);
        CHECK_FALSE(doors[0]["script"].as_bool());
        CHECK_FALSE(doors[0]["partial"].as_bool());
        CHECK(doors[1]["className"].as_string() == "Game.Gate");
        CHECK(doors[1]["line"].as_u64() == 5);
        CHECK(doors[1]["script"].as_bool());
        CHECK(doors[1]["partial"].as_bool());
        CHECK(doors[2]["className"].as_string() == "Game.Lock");
        CHECK_FALSE(doors[2]["script"].as_bool());
        const core::json::value hatch = list.root()["scripts"][1]["classes"];
        REQUIRE(hatch.size() == 1);
        CHECK(hatch[0]["className"].as_string() == "Game.Hatch");
        CHECK(hatch[0]["script"].as_bool());
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.list - a class whose base comes from a library is a script once the runtime has loaded it") {
        editor_test::headless_editor editor = {};
        (void) editor.ok(
          "script.write",
          editor_test::script_write_args(
            "Swing.cs",
            "using Lib;\nnamespace Game;\npublic class Swing : LibBehaviour { }\npublic class Lock { }\n"
          )
        );
        const auto is_script = [&editor](usize index) {
            const core::json::document list = editor.ok("script.list");
            REQUIRE(list.root()["scripts"][0]["classes"].size() == 2);
            return list.root()["scripts"][0]["classes"][index]["script"].as_bool();
        };
        CHECK_FALSE(is_script(0));

        engine::engine_context &engine = editor.context().engine_context();
        REQUIRE(engine.scripting != nullptr);
        REQUIRE(engine.scripting->host().backend() == scripting::script_backend::NULL_HOST);
        scripting::script_class_info swing = {};
        swing.fullName = "Game.Swing";
        swing.hash = scripting::script_name_hash(swing.fullName);
        static_cast<scripting::null_script_host &>(engine.scripting->host()).add_fake_class(swing);
        CONJURE_REQUIRE_OK(engine.scripting->load_game_assembly({}));
        CHECK(is_script(0));
        CHECK_FALSE(is_script(1));
    }
#endif

#if defined(CONJURE_EDITOR_TEST_FEATURE_TEST_SCRIPTS) && defined(CONJURE_EDITOR_TEST_FEATURE_TEST_MANAGED)
    TEST_CASE("script.list - the sample's sources and its assembly name the same scripts [dotnet]"
      * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        std::filesystem::create_directories(scripts);
        for (const auto &entry : std::filesystem::directory_iterator(CONJURE_EDITOR_TEST_FEATURE_TEST_SCRIPTS)) {
            if (entry.path().extension() == ".cs") {
                std::filesystem::copy_file(entry.path(), scripts / entry.path().filename());
            }
        }
        const std::filesystem::path assembly =
          std::filesystem::path(CONJURE_EDITOR_TEST_FEATURE_TEST_MANAGED) / "Game.dll";
        const auto loaded_classes = [](const core::json::document &answer) {
            std::vector<std::string> classes = {};
            const core::json::value names = answer.root()["loadedClasses"];
            for (usize index = 0; index < names.size(); ++index) {
                classes.emplace_back(names[index].as_string());
            }
            std::sort(classes.begin(), classes.end());
            return classes;
        };
        // Before the sample's assembly is loaded: script.list counts a loaded class as a script whatever the sources
        // say.
        const core::json::document list = editor.ok("script.list");
        const std::vector<std::string> before = loaded_classes(list);
        (void) editor.ok("script.reload", core::json::object({{"assembly", assembly.generic_string()}}));
        const core::json::document reloaded = editor.ok("script.list");
        std::vector<std::string> listed = {};
        const core::json::value files = list.root()["scripts"];
        for (usize file = 0; file < files.size(); ++file) {
            const core::json::value classes = files[file]["classes"];
            for (usize index = 0; index < classes.size(); ++index) {
                if (classes[index]["script"].as_bool()) {
                    listed.emplace_back(classes[index]["className"].as_string());
                }
            }
        }
        const std::vector<std::string> loaded = loaded_classes(reloaded);
        std::sort(listed.begin(), listed.end());
        std::vector<std::string> known = {};
        std::ranges::set_intersection(listed, before, std::back_inserter(known));
        REQUIRE(known.empty());
        CHECK_FALSE(loaded.empty());
        CHECK(listed == loaded);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.compile - without a usable .NET SDK the reply is NOT_AVAILABLE naming the SDK and where to get "
      "it") {
        // Owner decision OWN-INSTALL: the message names the version global.json asks for and Microsoft's download
        // page, for a dotnet that cannot be started, for one that answers every command with an error, as a dotnet
        // without an SDK does (conjure_process_child answers build and --version with exit code 2), whose build
        // reports no compiler error, and for one with an older SDK only, whose build fails with NETSDK1045 (a copy
        // of conjure_process_child that replays that line for build and an older version for --version).
        editor_test::headless_editor editor = {};
        CHECK(editor.fail("script.compile") == protocol_error_code::PATH_NOT_FOUND);
        (void) editor.ok("script.create", core::json::object({{"name", "Compiled"}}));
        const testing::temp_directory tools("editor_script_compile_old_sdk");
        std::string found = {};
        SUBCASE("a dotnet that cannot be started") {
            found = std::format("'{}' could not be started", editor_test::missing_dotnet_executable());
        }
        SUBCASE("a dotnet without an SDK") {
            editor.context().set_dotnet_executable(CONJURE_EDITOR_TEST_PROCESS_CHILD);
            found = "--version' exited with 2";
        }
        SUBCASE("a dotnet with an older SDK only") {
            editor_test::use_fake_dotnet(
              editor,
              tools,
              "when build echo-exit 1 /sdk/Microsoft.NET.TargetFrameworkInference.targets(166,5): error NETSDK1045: "
              "The current .NET SDK does not support targeting .NET 10.0. [/project/scripts/Game.csproj]\n"
              "echo 8.0.100\n"
            );
            found = "--version' reports the SDK '8.0.100'";
        }
        const protocol_response response = editor.send("script.compile");
        REQUIRE_FALSE(response.ok);
        CAPTURE(response.errorMessage);
        CHECK(response.errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK(response.errorMessage.find(found) != std::string::npos);
        CHECK(response.errorMessage.find(std::string(engine::required_dotnet_sdk_version())) != std::string::npos);
        CHECK(response.errorMessage.find(engine::dotnet_sdk_download_page()) != std::string::npos);
        CHECK_FALSE(editor.context().script_compile_pending());
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - code sweep F193 script.compile in a scripts folder Windows starts no tool in says so and "
      "names no SDK") {
        // The project's own folder is short enough for a tool; scripts/, where dotnet runs, is not.
        editor_test::headless_editor_options options = {};
        options.projectFolder = [](const testing::temp_directory &directory) {
            return folder_of_length(directory, core::MAX_WINDOWS_WORKING_DIRECTORY - 4);
        };
        editor_test::headless_editor editor(options);
        REQUIRE(core::can_start_process_in(editor.project_directory()));
        (void) editor.ok("script.create", core::json::object({{"name", "Compiled"}}));

        const protocol_response response = editor.send("script.compile");
        REQUIRE_FALSE(response.ok);
        CAPTURE(response.errorMessage);
        CHECK(response.errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK_FALSE(editor.context().script_compile_pending());
        const bool namesSdk = response.errorMessage.find(engine::dotnet_sdk_download_page()) != std::string::npos;
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CHECK_FALSE(namesSdk);
            CHECK(response.errorMessage.find("project's scripts folder is 262 characters long") != std::string::npos);
            CHECK(response.errorMessage.find("Move the project to a shorter path") != std::string::npos);
        } else {
            CHECK(namesSdk);    // no such limit: the dotnet of these cases is not there
        }
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - code sweep F193 script.compile names the length of Game.csproj's path when dotnet refuses "
      "it without a diagnostic") {
        // dotnet starts in scripts/ (250 characters) but refuses the project file in it (262) on a PC where long paths
        // are not turned on. The stand-in replays what MSBuild prints there, so the case holds on every PC.
        editor_test::headless_editor_options options = {};
        options.projectFolder = [](const testing::temp_directory &directory) {
            return folder_of_length(directory, 242);
        };
        editor_test::headless_editor editor(options);
        (void) editor.ok("script.create", core::json::object({{"name", "Compiled"}}));
        const testing::temp_directory tools("editor_script_compile_long_path");
        editor_test::use_fake_dotnet(
          editor,
          tools,
          std::format(
            "when build echo-exit 1 Path: C:\\deep\\scripts\\Game.csproj exceeds the OS max path limit. The fully "
            "qualified file name must be less than 260 characters.\necho {}\n",
            engine::required_dotnet_sdk_version()
          )
        );

        const protocol_response response = editor.send("script.compile");
        REQUIRE_FALSE(response.ok);
        CAPTURE(response.errorMessage);
        CHECK(response.errorCode == protocol_error_code::COMPILE_FAILED);
        CHECK(response.errorMessage.starts_with("dotnet build exited with 1 (0 error(s))"));
        const bool namesLength =
          response.errorMessage.find("scripts/Game.csproj is 262 characters long") != std::string::npos;
        CHECK(namesLength == (CONJURE_PLATFORM_WINDOWS == 1));
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - code sweep F134 script.compile builds and probes the SDK with every worker busy") {
        // The build and the SDK probe run dotnet, which blocks for seconds, so they run on dedicated threads, never
        // on a worker. Every worker is held in a gate for the whole request: a build or probe queued as a LOW job
        // would never run (the main thread's waits take no LOW job they do not wait for), and the request would
        // time out instead of answering. conjure_process_child stands in for a dotnet without an SDK: its build
        // fails with no compiler error, which starts the probe, and the probe's --version exits with 2.
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Compiled"}}));
        editor.context().set_dotnet_executable(CONJURE_EDITOR_TEST_PROCESS_CHILD);
        core::jobs::job_system *jobs = editor.context().engine_context().jobs;
        REQUIRE(jobs != nullptr);
        REQUIRE(jobs->is_running());
        editor.context().dispatcher().set_async_timeout_seconds(20.0);

        struct worker_gates {
            core::jobs::job_system *jobs = nullptr;
            std::atomic<bool> open = false;
            std::atomic<u32> entered = 0;
            std::vector<core::jobs::job_handle> handles = {};

            // Opened on every way out, so the editor's shutdown never waits on a held worker.
            ~worker_gates() {
                open.store(true, std::memory_order_release);
                for (const core::jobs::job_handle &handle : handles) {
                    jobs->wait(handle);
                }
            }
        };
        worker_gates gates = {};
        gates.jobs = jobs;
        const u32 workers = jobs->worker_count();
        for (u32 index = 0; index < workers; ++index) {
            gates.handles.push_back(jobs->schedule([&gates] {
                gates.entered.fetch_add(1, std::memory_order_acq_rel);
                while (!gates.open.load(std::memory_order_acquire)) {
                    std::this_thread::yield();
                }
            }));
        }
        // No frame runs until every worker holds a gate: a frame's wait could otherwise take a queued gate itself.
        const bool held = editor_test::step_until([] { std::this_thread::yield(); }, [&gates, workers] {
            return gates.entered.load(std::memory_order_acquire) == workers;
        });
        if (!held) {
            gates.open.store(true, std::memory_order_release);
        }
        REQUIRE(held);

        const protocol_response response = editor.send("script.compile");
        REQUIRE_FALSE(response.ok);
        CAPTURE(response.errorMessage);
        CHECK(response.errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK(response.errorMessage.find("--version' exited with 2") != std::string::npos);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - code sweep OWN-INSTALL script.compile builds and asks dotnet for its SDK in the scripts "
      "root") {
        // dotnet picks its SDK through the global.json in or above the directory it runs in. The build used to run in
        // the editor's current directory and the probe in the scripts root, so the probe could find an SDK the failed
        // build could not use and the reply was a COMPILE_FAILED without diagnostics. The fake dotnet fails the build
        // without a diagnostic and answers --version with its current directory, which the message quotes.
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Compiled"}}));
        const testing::temp_directory tools("editor_script_compile_probe_directory");
        editor_test::use_fake_dotnet(editor, tools, "when build exit 1\ncwd\n");

        const protocol_response response = editor.send("script.compile");
        REQUIRE_FALSE(response.ok);
        CAPTURE(response.errorMessage);
        CHECK(response.errorCode == protocol_error_code::NOT_AVAILABLE);
        const std::string_view opening = "reports the SDK '";
        const usize start = response.errorMessage.find(opening);
        REQUIRE(start != std::string::npos);
        const usize first = start + opening.size();
        const usize end = response.errorMessage.find('\'', first);
        REQUIRE(end != std::string::npos);
        const std::filesystem::path probed(response.errorMessage.substr(first, end - first));
        std::error_code error = {};
        CHECK(std::filesystem::equivalent(probed, editor.project_directory() / "scripts", error));
        CHECK_FALSE(error);
        CHECK_FALSE(editor.context().script_compile_pending());
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.compile - an editor configured with no managed directory uses the SDK next to the executable") {
        // Code sweep F084: the editor is configured with no managed directory, as a shipped one is, so the SDK
        // script.compile builds against is the one next to the executable, which for this test executable is the
        // build's bin/managed. The [dotnet][slow] case below runs the real build against it.
        editor_test::headless_editor editor = {};
        const engine::application *app = editor.context().engine_context().app;
        REQUIRE(app != nullptr);
        CHECK(app->desc().config.scripting.managedDirectory.empty());
        CHECK(app->managed_directory().is_absolute());
        std::error_code error = {};
        const std::filesystem::path used = std::filesystem::weakly_canonical(app->managed_directory(), error);
        REQUIRE_FALSE(error);
        const std::filesystem::path built = std::filesystem::weakly_canonical(editor_test::managed_directory(), error);
        REQUIRE_FALSE(error);
        CHECK(used == built);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - code sweep F084 script.compile builds against the managed SDK next to the executable "
      "[dotnet][slow]" * doctest::timeout(600)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE_MESSAGE(editor_test::dotnet_available(), "no dotnet answers --version: the [dotnet] case cannot run");
        std::error_code probe = {};
        editor_test::headless_editor editor = {};
        editor.context().set_dotnet_executable("dotnet");
        // The editor is configured with no managed directory, as a shipped one is: the SDK is the one next to
        // the executable, which for this test executable is the build's bin/managed.
        const engine::application *app = editor.context().engine_context().app;
        REQUIRE(app != nullptr);
        REQUIRE(app->desc().config.scripting.managedDirectory.empty());
        REQUIRE(std::filesystem::equivalent(app->managed_directory(), editor_test::managed_directory(), probe));

        (void) editor.ok("script.create", core::json::object({{"name", "Compiled"}}));
        (void) editor.ok("script.create", core::json::object({{"name", "Marker"}, {"template", "Empty"}}));
        const protocol_response response = editor.send("script.compile");
        // The build used to get ConjureManagedDir=managed, which MSBuild resolved against <project>/scripts,
        // and so answered COMPILE_FAILED whatever the scripts said.
        REQUIRE_MESSAGE(response.ok, response.errorMessage << " " << response.errorDetails.to_string());
        CHECK(response.result.root()["succeeded"].as_bool(false));
        CHECK(response.result.root()["errors"].as_i64(-1) == 0);
        CHECK(response.result.root()["exitCode"].as_i64(-1) == 0);
        CHECK(response.result.root()["diagnostics"].is_array());
        // Where script.reload looks for it, whatever the environment says: under a Visual Studio developer
        // prompt (which CTest runs in when tools/build.py starts it) Platform=x64 is set, and MSBuild left to
        // itself then writes bin/x64/Debug/Game.dll.
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        CHECK(std::filesystem::is_regular_file(scripts / "bin" / "Debug" / "Game.dll"));
        CHECK_FALSE(std::filesystem::exists(scripts / "bin" / "x64", probe));

        // A source that does not compile is still the build's verdict, with its diagnostics.
        (void) editor.ok(
          "script.write",
          core::json::object({{"path", "Broken.cs"}, {"source", "namespace Game; public class Broken { int x = ; }"}})
        );
        editor.log().allow_errors();
        const protocol_response broken = editor.send("script.compile");
        REQUIRE_FALSE(broken.ok);
        CHECK(broken.errorCode == protocol_error_code::COMPILE_FAILED);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.compile - a Game.csproj made before Conjure.Ui gains its reference before the build, once") {
        // The project file script.create wrote before Conjure.Ui existed references Conjure.Managed.dll alone: a
        // script that names Color or catches an engine exception no longer compiled against it. script.compile adds
        // the reference before it builds, even when the build then fails (here: no dotnet), and records no undo entry.
        editor_test::headless_editor editor = {};
        editor.context().set_dotnet_executable(editor_test::missing_dotnet_executable());
        const std::filesystem::path project = editor.project_directory() / "scripts" / "Game.csproj";
        const std::string old =
          editor_test::read_text_file(testing::repo_asset("legacy/pre_ui_scripts/Game.csproj"));
        REQUIRE(old.find("Conjure.Ui") == std::string::npos);
        write_file(project, old);
        const core::result<std::optional<std::string>> expected = engine::game_project_with_ui_reference(old);
        CONJURE_REQUIRE_OK(expected);
        REQUIRE(expected.value().has_value());
        const usize entries = editor.context().undo().size();

        const protocol_response first = editor.send("script.compile");
        CHECK_FALSE(first.ok);
        CHECK(first.errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK(editor_test::read_text_file(project) == *expected.value());
        CHECK(editor.context().undo().size() == entries);

        // An updated project, as one the template wrote, is not written again.
        const std::filesystem::file_time_type written = std::filesystem::last_write_time(project);
        const protocol_response second = editor.send("script.compile");
        CHECK_FALSE(second.ok);
        CHECK(editor_test::read_text_file(project) == *expected.value());
        CHECK(std::filesystem::last_write_time(project) == written);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.compile - a project made before Conjure.Ui compiles its scripts that use Color and catch engine "
              "exceptions [dotnet][slow]" * doctest::timeout(600)) {
        // tests/assets/legacy/pre_ui_scripts: the Game.csproj script.create wrote before Conjure.Ui existed
        // and PreUiProbe.cs, which holds a Color, draws through Diagnostics.Draw and catches EntityNotAliveException.
        // Against that project file alone the build failed with CS1070 and CS0012.
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE_MESSAGE(editor_test::dotnet_available(), "no dotnet answers --version: the [dotnet] case cannot run");
        editor_test::headless_editor editor = {};
        editor.context().set_dotnet_executable("dotnet");
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        for (const std::string_view name : {"Game.csproj", "PreUiProbe.cs"}) {
            const std::string text = editor_test::read_text_file(
              testing::repo_asset(std::format("legacy/pre_ui_scripts/{}", name))
            );
            write_file(scripts / name, text);
        }

        const protocol_response response = editor.send("script.compile");
        REQUIRE_MESSAGE(response.ok, response.errorMessage << " " << response.errorDetails.to_string());
        CHECK(response.result.root()["succeeded"].as_bool(false));
        CHECK(response.result.root()["errors"].as_i64(-1) == 0);
        CHECK(std::filesystem::is_regular_file(scripts / "bin" / "Debug" / "Game.dll"));
        CHECK(editor_test::read_text_file(scripts / "Game.csproj").find("<Reference Include=\"Conjure.Ui\">") !=
              std::string::npos);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.attach - adds the script component with fields, undo removes it or restores the previous set") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Scripted");
        const editor_test::editor_snapshot bare = editor_test::capture_snapshot(editor);
        const core::json::document attached = editor.ok(
          "script.attach",
          core::json::object({
            {"entity", guid},
            {"className", "Game.CellBehaviour"},
            {"fields", core::json::object({{"mines", 10}})},
          })
        );
        CHECK(attached.root()["className"].as_string() == "Game.CellBehaviour");
        CHECK(attached.root()["scripts"]["scripts"].size() == 1);
        CHECK(attached.root()["scripts"]["scripts"][0]["fields"]["mines"].as_i64() == 10);
        const core::json::document info = editor.ok("entity.get", core::json::object({{"entity", guid}}));
        CHECK(info.root()["components"].contains("conjure.scripting.script_component"));
        const editor_test::editor_snapshot one = editor_test::capture_snapshot(editor);
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Timer"}}));
        CHECK(editor.ok(
          "component.get",
          core::json::object({{"entity", guid}, {"path", "script"}})
        ).root()["value"]["scripts"].size() == 2);
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot backToOne = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(one == backToOne, editor_test::describe_difference(one, backToOne));
        (void) editor.ok("history.undo");
        const editor_test::editor_snapshot backToBare = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(bare == backToBare, editor_test::describe_difference(bare, backToBare));
        CHECK(editor.fail(
          "script.attach",
          core::json::object({{"entity", guid}, {"className", ""}})
        ) == protocol_error_code::INVALID_ARGS);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - code sweep W5-FEATURE-TEST-I script.attach entityRefs author entity fields that survive a "
              "save and an open under the null host") {
        // The null host has no class metadata: the fields entityRefs mark are the only way the scene writer and reader
        // know that a number is an entity.
        editor_test::headless_editor editor = {};
        const std::string sunGuid = editor.create_entity("Sun");
        const std::string zooGuid = editor.create_entity("FieldZoo");
        const auto packed_id = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value()).to_u64();
        };
        const core::json::document refs = core::json::document::parse(std::format(
          R"([{{"pointer":"/Link","guid":"{0}"}},{{"pointer":"/Links/0","guid":"{0}"}},)"
          R"({{"pointer":"/Links/1","guid":null}}])",
          sunGuid
        )).value();
        core::json::document args = core::json::object({
          {"entity", zooGuid},
          {"className", "Game.FieldZoo"},
          {"fields", core::json::document::parse(R"({"Link":0,"Links":[0,0],"Count":7})").value()},
        });
        args.set("entityRefs", refs);
        const core::json::document attached = editor.ok("script.attach", std::move(args));
        const core::json::value entry = attached.root()["scripts"]["scripts"][0];
        REQUIRE(entry["entityFields"].size() == 2);
        CHECK(entry["entityFields"][0].as_string() == "Link");
        CHECK(entry["entityFields"][1].as_string() == "Links");
        CHECK(entry["fields"]["Link"].as_u64() == packed_id(sunGuid));
        CHECK(entry["fields"]["Links"][0].as_u64() == packed_id(sunGuid));
        CHECK(entry["fields"]["Links"][1].as_u64() == ecs::NULL_ENTITY.to_u64());
        CHECK(entry["fields"]["Count"].as_i64() == 7);

        const auto zoo_fields = [&editor, &zooGuid]() {
            const core::json::document value = editor.ok(
              "component.get",
              core::json::object({{"entity", zooGuid}, {"path", "script"}})
            );
            return core::json::document::from_value(value.root()["value"]["scripts"][0]["fields"]);
        };

        SUBCASE("the saved file holds archive-local ids and an open resolves them to the entity with the guid") {
            (void) editor.ok("scene.save");
            const std::string saved = editor_test::read_text_file(editor_test::test_scene_file(editor));
            CHECK(saved.find(R"("entityFields":["Link","Links"])") != std::string::npos);
            CHECK(saved.find(std::format(R"("Link":{},)", packed_id(sunGuid))) == std::string::npos);
            (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
            const core::json::document fields = zoo_fields();
            CHECK(fields.root()["Link"].as_u64() == packed_id(sunGuid));
            CHECK(fields.root()["Links"][0].as_u64() == packed_id(sunGuid));
            CHECK(fields.root()["Links"][1].as_u64() == ecs::NULL_ENTITY.to_u64());
            CHECK(fields.root()["Count"].as_i64() == 7);
        }
        SUBCASE("a redo resolves the guid again, onto the entity that exists then") {
            // The destroy and its undo give Sun a new id; the redo of the attach finds it by guid.
            const u64 before = packed_id(sunGuid);
            (void) editor.ok("entity.destroy", core::json::object({{"entity", sunGuid}}));
            (void) editor.ok("history.undo");
            const u64 restored = packed_id(sunGuid);
            REQUIRE(restored != ecs::NULL_ENTITY.to_u64());
            REQUIRE(restored != before);                            // else a replayed number would pass as well
            (void) editor.ok("history.undo");
            (void) editor.ok("history.redo");
            const core::json::document fields = zoo_fields();
            CHECK(fields.root()["Link"].as_u64() == restored);
        }
    }

    TEST_CASE("script.attach - entityRefs refuse a pointer that names no field or element, an unnamed element and a "
              "bad or unknown guid, and attach nothing") {
        editor_test::headless_editor editor = {};
        const std::string sunGuid = editor.create_entity("Sun");
        const std::string zooGuid = editor.create_entity("FieldZoo");
        const auto attach = [&editor, &zooGuid](std::string_view pointer, const std::string &guid) {
            core::json::document refs = core::json::document::array();
            core::json::document ref = core::json::object({{"pointer", pointer}, {"guid", guid}});
            refs.push_back(ref);
            core::json::document args = core::json::object({
              {"entity", zooGuid},
              {"className", "Game.FieldZoo"},
              {"fields", core::json::document::parse(R"({"Link":0,"Links":[0,0],"Map":{"0":0},"a/b":0})").value()},
            });
            args.set("entityRefs", refs);
            return editor.send("script.attach", std::move(args));
        };
        struct refused {
            std::string_view pointer = {};
            std::string guid = {};
            protocol_error_code code = protocol_error_code::INVALID_ARGS;
        };
        const std::vector<refused> cases = {
          {"", sunGuid, protocol_error_code::INVALID_ARGS},
          {"Link", sunGuid, protocol_error_code::INVALID_ARGS},
          {"/", sunGuid, protocol_error_code::INVALID_ARGS},
          {"/Missing", sunGuid, protocol_error_code::INVALID_ARGS},
          {"/Links/0/1", sunGuid, protocol_error_code::INVALID_ARGS},
          {"/Links/01", sunGuid, protocol_error_code::INVALID_ARGS},
          {"/Links/x", sunGuid, protocol_error_code::INVALID_ARGS},
          {"/Links/5", sunGuid, protocol_error_code::INVALID_ARGS},
          {"/Map/0", sunGuid, protocol_error_code::INVALID_ARGS},
          {"/Links/0", sunGuid, protocol_error_code::INVALID_ARGS},             // Links[1] is left unnamed
          {"/Link", "not-a-guid", protocol_error_code::INVALID_ARGS},
          {"/Link", "00000000-0000-0000-0000-000000000000", protocol_error_code::INVALID_ARGS},
          {"/Link", "0d1f6c84-6f3e-4c1b-9a2d-3b4c5d6e7f80", protocol_error_code::ENTITY_NOT_FOUND},
        };
        for (const refused &item : cases) {
            CAPTURE(item.pointer);
            CAPTURE(item.guid);
            const protocol_response response = attach(item.pointer, item.guid);
            REQUIRE_FALSE(response.ok);
            CHECK(response.errorCode == item.code);
            const core::json::document info = editor.ok("entity.get", core::json::object({{"entity", zooGuid}}));
            CHECK_FALSE(info.root()["components"].contains("conjure.scripting.script_component"));
        }

        // An escaped field name is marked unescaped.
        const protocol_response escaped = attach("/a~1b", sunGuid);
        REQUIRE(escaped.ok);
        const core::json::value entry = escaped.result.root()["scripts"]["scripts"][0];
        REQUIRE(entry["entityFields"].size() == 1);
        CHECK(entry["entityFields"][0].as_string() == "a/b");
        CHECK(entry["fields"]["a/b"].as_u64() == editor.scene().find_guid(core::uuid::parse(sunGuid).value()).to_u64());
        CHECK(entry["fields"]["Link"].as_u64() == 0);
    }

    TEST_CASE("script.reload / script.gc - answer through the null runtime") {
        editor_test::headless_editor editor = {};
        const core::json::document gc = editor.ok("script.gc");
        CHECK(gc.root().contains("zombies"));
        const std::filesystem::path assembly = editor.project_directory() / "scripts" / "bin" / "Game.dll";
        const core::json::document args = core::json::object({{"assembly", assembly.generic_string()}});
        // No build output yet: the reply says so instead of blaming a compilation that never ran (F511, F702).
        const protocol_response missing = editor.send("script.reload", args);
        REQUIRE_FALSE(missing.ok);
        CHECK(missing.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(missing.errorMessage.find("script.compile") != std::string::npos);
        // Without an assembly argument the default is the Debug output until a compile succeeded.
        const protocol_response defaulted = editor.send("script.reload");
        REQUIRE_FALSE(defaulted.ok);
        CHECK(defaulted.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(defaulted.errorMessage.find("scripts/bin/Debug/Game.dll") != std::string::npos);
        // A compile that succeeded moves the default to its configuration's output.
        editor.context().set_last_script_configuration("Release");
        const protocol_response release = editor.send("script.reload");
        REQUIRE_FALSE(release.ok);
        CHECK(release.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(release.errorMessage.find("scripts/bin/Release/Game.dll") != std::string::npos);

        // The null host loads any file that exists. The first load of a fresh runtime is not a reload.
        write_file(assembly, "not really an assembly");
        const core::json::document first = editor.ok("script.reload", args);
        const core::json::document second = editor.ok("script.reload", args);
        CHECK(first.root()["assembly"].as_string() == assembly.generic_string());
        CHECK(second.root()["reloadCount"].as_u64() == first.root()["reloadCount"].as_u64() + 1);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.compile - an engine that stops while a compile runs waits for it and cancels the reply") {
        // The build, and the SDK probe after a failed one, run on the engine's job system: the task waits for them
        // while that still runs, and the reply is CANCELLED instead of answered by an engine that is going away.
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Compiled"}}));
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("script.compile").has_value());
        REQUIRE(editor.context().script_compile_pending());
        editor.context().release_engine_work();
        const protocol_response reply = client.wait();
        CHECK(reply.errorCode == protocol_error_code::CANCELLED);
        CHECK_FALSE(editor.context().script_compile_pending());
        // The engine of a headless_editor did not stop: the next compile runs (and fails for the missing dotnet).
        CHECK(editor.fail("script.compile") == protocol_error_code::NOT_AVAILABLE);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - F511 script.compile refuses an unsafe configuration and answers BUSY while one runs") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Compiled"}}));
        CHECK(editor.fail(
          "script.compile",
          core::json::object({{"configuration", "-p:X=1"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail(
          "script.compile",
          core::json::object({{"configuration", "../Debug"}})
        ) == protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(editor.context().script_compile_pending());

        std::optional<protocol_response> captured = std::nullopt;
        const u32 client = editor.context().events().register_client({});
        editor.context().register_response_sink(client, [&captured](const protocol_response &response) {
            captured = response;
        });
        protocol_request first = {};
        first.id = make_id(1);
        first.command = "script.compile";
        first.clientId = client;
        const std::optional<protocol_response> immediate = editor.context().dispatcher().dispatch(first);
        REQUIRE_FALSE(immediate.has_value());
        CHECK(editor.context().script_compile_pending());
        CHECK(editor.fail("script.compile") == protocol_error_code::BUSY);
        // The compile and the SDK probe after it run on the engine's job system (code sweep FT2: bounded by time).
        REQUIRE(editor_test::pump_until(editor, [&captured]() { return captured.has_value(); }));
        CHECK(captured->errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK_FALSE(editor.context().script_compile_pending());
        // The guard is gone with the first compile: the next one runs (and fails for the missing dotnet again).
        CHECK(editor.fail("script.compile") == protocol_error_code::NOT_AVAILABLE);
        CHECK(editor.context().last_script_configuration() == "Debug");
        editor.context().unregister_response_sink(client);
        editor.context().events().unregister_client(client);
    }
#endif

    TEST_CASE("regression - F188 script.read of a source that is not UTF-8 answers a parseable reply with U+FFFD") {
        editor_test::headless_editor editor = {};
        write_file(editor.project_directory() / "scripts" / "Latin.cs", "// Jos\xE9\n");
        const protocol_response response = editor.send("script.read", core::json::object({{"path", "Latin.cs"}}));
        REQUIRE(response.ok);
        const core::result<protocol_response> parsed = parse_response(serialise(response));
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().result.root()["source"].as_string() == "// Jos\xEF\xBF\xBD\n");
        CHECK(parsed.value().result.root()["path"].as_string() == "Latin.cs");
    }

    TEST_CASE("regression - code sweep F089 script.create and script.delete while playing are undone after play.stop") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        (void) editor.ok("script.create", core::json::object({{"name", "Old"}}));
        const std::string oldSource = editor_test::read_text_file(scripts / "Old.cs");
        const usize historyBefore = editor.context().undo().size();

        (void) editor.ok("play.start");
        (void) editor.ok("script.create", core::json::object({{"name", "Live"}, {"template", "Empty"}}));
        (void) editor.ok("script.delete", core::json::object({{"path", "Old.cs"}}));
        CHECK(editor.context().undo().size() == historyBefore);
        CHECK(editor.context().play().kept_file_edits() == 2);
        CHECK(editor.fail("history.undo") == protocol_error_code::WRONG_PLAY_STATE);
        const std::string liveSource = editor_test::read_text_file(scripts / "Live.cs");

        CHECK(editor.ok("play.stop").root()["fileChanges"].as_u64() == 2);
        CHECK(std::filesystem::is_regular_file(scripts / "Live.cs"));
        CHECK_FALSE(std::filesystem::exists(scripts / "Old.cs"));
        REQUIRE(editor.context().undo().size() == historyBefore + 1);
        CHECK(editor.context().undo().entries().back()->label == play_controller::FILE_EDITS_LABEL);

        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(scripts / "Live.cs"));
        CHECK(editor_test::read_text_file(scripts / "Old.cs") == oldSource);
        CHECK(std::filesystem::is_regular_file(scripts / "Game.csproj"));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(scripts / "Live.cs") == liveSource);
        CHECK_FALSE(std::filesystem::exists(scripts / "Old.cs"));
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - code sweep F187 script.reload reads a relative assembly path against the project root") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.context().project()->root_directory();
        const core::json::document args = core::json::object({{"assembly", "scripts/bin/Game.dll"}});
        const protocol_response missing = editor.send("script.reload", args);
        REQUIRE_FALSE(missing.ok);
        CHECK(missing.errorCode == protocol_error_code::PATH_NOT_FOUND);

        // The null host loads any file that exists.
        const std::filesystem::path assembly = root / "scripts" / "bin" / "Game.dll";
        write_file(assembly, "not really an assembly");
        const core::json::document loaded = editor.ok("script.reload", args);
        CHECK(std::filesystem::path(std::string(loaded.root()["assembly"].as_string())) == assembly);
    }

    TEST_CASE("regression - code sweep L-hands-4 script.reload after script.compile loads the new build when "
              "scripting.assembly is custom") {
        // The feature_test layout: project.json names managed/Game.dll, which script.compile never writes.
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = "\"scripting\": {\"enabled\": true, \"assembly\": \"managed/Game.dll\"}";
        editor_test::headless_editor editor(options);
        const std::filesystem::path root = editor.project_directory();
        const auto loaded_path = [](const core::json::document &reply) {
            return std::filesystem::path(std::string(reply.root()["assembly"].as_string()));
        };
        constexpr std::string_view NOT_THE_BUILD = "scripting.assembly names";

        // The scratch project has no file there at startup, so it is loaded the way startup loads it.
        const std::filesystem::path configured = root / "managed" / "Game.dll";
        write_file(configured, "the assembly project.json names");
        const core::json::document named = core::json::object({{"assembly", "managed/Game.dll"}});
        REQUIRE(loaded_path(editor.ok("script.reload", named)) == configured);
        // Before any build, script.reload reloads the loaded assembly.
        CHECK(loaded_path(editor.ok("script.reload")) == configured);
        CHECK_FALSE(editor.log().contains(core::log_level::WARN, NOT_THE_BUILD));

        // A script.compile that succeeded records its configuration (compile_task; the null host has no SDK). The
        // next script.reload loads that build, not the stale assembly the engine loaded first, and WARNs that the
        // next start loads managed/Game.dll.
        const std::filesystem::path debug = root / "scripts" / "bin" / "Debug" / "Game.dll";
        write_file(debug, "the Debug build");
        editor.context().set_last_script_configuration("Debug");
        CHECK(loaded_path(editor.ok("script.reload")) == debug);
        CHECK(editor.log().contains(core::log_level::WARN, NOT_THE_BUILD));

        // A later Release build is loaded, not the Debug build loaded by the reload before it.
        const std::filesystem::path release = root / "scripts" / "bin" / "Release" / "Game.dll";
        write_file(release, "the Release build");
        editor.context().set_last_script_configuration("Release");
        CHECK(loaded_path(editor.ok("script.reload")) == release);

        // An explicit assembly still wins over the build's output.
        CHECK(loaded_path(editor.ok("script.reload", named)) == configured);
    }

    TEST_CASE("regression - code sweep L-hands-4 a script.compile that succeeds makes script.reload load its output") {
        // The case above records the build by hand; this one runs script.compile itself, so compile_task must record
        // a successful build and must not record a failed one. The fake dotnet stands in for the SDK: its build
        // exits as the replay says and writes nothing, so the test writes each Game.dll a real build would.
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = "\"scripting\": {\"enabled\": true, \"assembly\": \"managed/Game.dll\"}";
        editor_test::headless_editor editor(options);
        const std::filesystem::path root = editor.project_directory();
        (void) editor.ok("script.create", core::json::object({{"name", "Compiled"}}));
        const auto loaded_path = [](const core::json::document &reply) {
            return std::filesystem::path(std::string(reply.root()["assembly"].as_string()));
        };
        const std::filesystem::path configured = root / "managed" / "Game.dll";
        write_file(configured, "the assembly project.json names");
        REQUIRE(loaded_path(editor.ok("script.reload", core::json::object({{"assembly", "managed/Game.dll"}}))) ==
                configured);

        const std::filesystem::path release = root / "scripts" / "bin" / "Release" / "Game.dll";
        write_file(release, "the Release build");
        const testing::temp_directory built("editor_script_compile_succeeds");
        editor_test::use_fake_dotnet(editor, built, "when build exit 0\necho 10.0.100\n");
        const protocol_response compiled =
          editor.send("script.compile", core::json::object({{"configuration", "Release"}}));
        REQUIRE_MESSAGE(compiled.ok, compiled.errorMessage);
        CHECK(compiled.result.root()["succeeded"].as_bool(false));
        CHECK(editor.context().script_build_succeeded());
        CHECK(editor.context().last_script_configuration() == "Release");
        CHECK(loaded_path(editor.ok("script.reload")) == release);

        // A failed build records nothing: the next script.reload still loads the last good build.
        const std::filesystem::path debug = root / "scripts" / "bin" / "Debug" / "Game.dll";
        write_file(debug, "a stale Debug build");
        const testing::temp_directory failing("editor_script_compile_fails");
        editor_test::use_fake_dotnet(editor, failing, "when build exit 1\necho 10.0.100\n");
        const protocol_response failed =
          editor.send("script.compile", core::json::object({{"configuration", "Debug"}}));
        const bool failedBuildSucceeded = failed.ok && failed.result.root()["succeeded"].as_bool(false);
        CHECK_FALSE(failedBuildSucceeded);
        CHECK(editor.context().last_script_configuration() == "Release");
        CHECK(loaded_path(editor.ok("script.reload")) == release);
    }

    TEST_CASE("regression - code sweep L-hands-4 script.reload of the build does not warn when scripting.assembly "
              "names the build's output") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson =
          "\"scripting\": {\"enabled\": true, \"assembly\": \"scripts/bin/Debug/Game.dll\"}";
        editor_test::headless_editor editor(options);
        const std::filesystem::path debug = editor.project_directory() / "scripts" / "bin" / "Debug" / "Game.dll";
        write_file(debug, "the Debug build");
        editor.context().set_last_script_configuration("Debug");
        const core::json::document reloaded = editor.ok("script.reload");
        CHECK(std::filesystem::path(std::string(reloaded.root()["assembly"].as_string())) == debug);
        CHECK_FALSE(editor.log().contains(core::log_level::WARN, "scripting.assembly names"));
    }

    TEST_CASE("regression - code sweep L-hands-4 project.open clears the build default of script.reload") {
        editor_test::headless_editor editor = {};
        CHECK_FALSE(editor.context().script_build_succeeded());
        editor.context().set_last_script_configuration("Release");
        CHECK(editor.context().script_build_succeeded());
        // Another project's build is not this one's.
        const conjure::testing::temp_directory other = {};
        const core::json::document where = core::json::object({{"path", other.path().generic_string()}});
        (void) editor.ok(
          "project.create",
          core::json::object({{"path", other.path().generic_string()}, {"name", "Other"}})
        );
        editor.trust_project(other.path());
        (void) editor.ok("project.open", where);
        editor.pump(1);     // the engine restarts on the next frame
        REQUIRE(editor.ok("project.info").root()["name"].as_string() == "Other");
        CHECK_FALSE(editor.context().script_build_succeeded());
        CHECK(editor.context().last_script_configuration() == "Debug");
    }
#endif

    TEST_CASE("script.write - replaces a source whole and leaves no temporary beside it") {
        // write_text replaces the file through a temporary beside it ("<name>.tmp-<uuid>"), renamed over the source;
        // a shorter text leaves nothing of the longer one, and the folder holds the source and nothing else.
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        const core::json::document first =
          editor.ok("script.write", editor_test::script_write_args("Sub/Deep/Mover.cs", "// a longer first version\n"));
        CHECK(first.root()["created"].as_bool());
        const core::json::document second =
          editor.ok("script.write", editor_test::script_write_args("Sub/Deep/Mover.cs", "// short\n"));
        CHECK_FALSE(second.root()["created"].as_bool());
        CHECK(editor_test::read_text_file(scripts / "Sub" / "Deep" / "Mover.cs") == "// short\n");
        const std::vector<std::string> expected = {"Game.csproj", "Sub", "Sub/Deep", "Sub/Deep/Mover.cs"};
        CHECK(tree_entries(scripts) == expected);
    }

    TEST_CASE("script.write - a path below a file answers IO_ERROR naming it and changes nothing") {
        // script_file accepts the path (the part below the file does not exist yet); the write cannot create a
        // folder where a file is, and the failure of write_native_file_atomic becomes IO_ERROR naming the path.
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        const protocol_response response =
          editor.send("script.write", editor_test::script_write_args("Mover.cs/Inner.cs", "// inner"));

        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        CHECK(response.errorMessage.find("Mover.cs/Inner.cs") != std::string::npos);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("regression - code sweep B3-ATOMIC-SAVE-C script.write that cannot replace a script answers IO_ERROR "
              "and keeps the old source") {
        // script.write truncated the user's source and wrote it in place, so a write that failed part way (a full
        // disk) left it short. It now replaces the file in one step through a flushed temporary. When the replace
        // is refused (Windows: a reader that does not share deletion; POSIX: a write-protected scripts/, where the
        // temporary cannot be created) the command answers IO_ERROR and the source keeps every byte; the in-place
        // write went through both. script.create runs first, so Game.csproj exists before scripts/ is protected.
        // The snapshot also shows that no temporary is left beside the source.
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::filesystem::path file = editor.project_directory() / "scripts" / "Mover.cs";
        const std::string source = editor_test::read_text_file(file);
        const editor_test::editor_snapshot before = editor_test::capture_snapshot(editor);
        const usize entries = editor.context().undo().size();

        protocol_response response = {};
        {
            const editor_test::replace_blocker blocker(file);
            if (!blocker.active()) {
                return;
            }
            response = editor.send("script.write", editor_test::script_write_args("Mover.cs", "// replaced\n"));
        }

        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        CHECK(response.errorMessage.find("scripts/Mover.cs") != std::string::npos);
        CHECK(editor_test::read_text_file(file) == source);
        const editor_test::editor_snapshot after = editor_test::capture_snapshot(editor);
        CHECK_MESSAGE(after == before, editor_test::describe_difference(before, after));
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("regression - code sweep B3-ATOMIC-SAVE-C script.write that creates Game.csproj and then cannot replace "
              "the script removes the Game.csproj again") {
        // script.write creates Game.csproj before it writes the script. When that write failed, the Game.csproj
        // stayed with no undo entry, and the next script.write answered createdProject false for it, so its undo
        // kept the file. The script sits in scripts/Sub/ so the blocker leaves scripts/ writable on POSIX too
        // (Windows: a reader that does not share deletion holds the script; POSIX: Sub/ is write-protected).
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        const std::filesystem::path file = scripts / "Sub" / "Mover.cs";
        write_file(file, "// old mover\n");
        const std::vector<std::string> expected = {"Sub", "Sub/Mover.cs"};
        REQUIRE(tree_entries(scripts) == expected);
        const usize entries = editor.context().undo().size();

        protocol_response response = {};
        {
            const editor_test::replace_blocker blocker(file);
            if (!blocker.active()) {
                return;
            }
            response = editor.send("script.write", editor_test::script_write_args("Sub/Mover.cs", "// replaced\n"));
        }

        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::IO_ERROR);
        CHECK(response.errorMessage.find("scripts/Sub/Mover.cs") != std::string::npos);
        CHECK(editor_test::read_text_file(file) == "// old mover\n");
        CHECK(tree_entries(scripts) == expected);
        CHECK(editor.context().undo().size() == entries);
    }

    TEST_CASE("regression - code sweep F756 a script step whose file cannot be written or deleted stays for another "
              "try") {
        // Such a step left the history at the first try, although nothing had changed: a file another program holds
        // took the undo with it.
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = editor.project_directory() / "scripts";
        const std::filesystem::path file = scripts / "Mover.cs";
        SUBCASE("script.write") {
            (void) editor.ok("script.write", editor_test::script_write_args("Mover.cs", "// first\n"));
            (void) editor.ok("script.write", editor_test::script_write_args("Mover.cs", "// second\n"));
            {
                const editor_test::replace_blocker blocker(file);
                if (!blocker.active()) {
                    return;
                }
                editor_test::check_step_stays(editor, "history.undo");
            }
            CHECK(editor_test::read_text_file(file) == "// second\n");
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == "// first\n");
            {
                const editor_test::replace_blocker blocker(file);
                editor_test::check_step_stays(editor, "history.redo");
            }
            CHECK(editor_test::read_text_file(file) == "// first\n");
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(file) == "// second\n");
        }
        SUBCASE("script.create") {
            (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
            const std::string source = editor_test::read_text_file(file);
            {
                const editor_test::replace_blocker blocker(file);
                if (!blocker.active()) {
                    return;
                }
                editor_test::check_step_stays(editor, "history.undo");
            }
            CHECK(editor_test::read_text_file(file) == source);
            CHECK(std::filesystem::exists(scripts / "Game.csproj"));
            (void) editor.ok("history.undo");
            CHECK(tree_entries(scripts).empty());
        }
        SUBCASE("script.delete") {
            write_file(file, "// mover\n");
            (void) editor.ok("script.delete", core::json::object({{"path", "Mover.cs"}}));
            (void) editor.ok("history.undo");
            {
                const editor_test::replace_blocker blocker(file);
                if (!blocker.active()) {
                    return;
                }
                editor_test::check_step_stays(editor, "history.redo");
            }
            CHECK(editor_test::read_text_file(file) == "// mover\n");
            (void) editor.ok("history.redo");
            CHECK_FALSE(std::filesystem::exists(file));
        }
        SUBCASE("a script that has to be made anew") {
            const std::filesystem::path folder = scripts / "Sub";
            write_file(folder / "Mover.cs", "// mover\n");
            write_file(scripts / "Game.csproj", "<Project />\n");
            (void) editor.ok("script.delete", core::json::object({{"path", "Sub/Mover.cs"}}));
            // A file where its folder was: no platform makes the script there.
            std::error_code error = {};
            REQUIRE(std::filesystem::remove(folder, error));
            write_file(folder, "in the way");
            editor_test::check_step_stays(editor, "history.undo");
            CHECK(editor_test::read_text_file(folder) == "in the way");
            REQUIRE(std::filesystem::remove(folder, error));
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(folder / "Mover.cs") == "// mover\n");
        }
    }

    TEST_CASE("history.undo - a script step that fails a second time is skipped") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::filesystem::path file = editor.project_directory() / "scripts" / "Mover.cs";
        const std::string source = editor_test::read_text_file(file);
        const usize entries = editor.context().undo().size();
        const testing::log_capture logs = {};
        const editor_test::replace_blocker blocker(file);
        if (!blocker.active()) {
            return;
        }
        editor_test::check_step_stays(editor, "history.undo");
        const core::json::document undone = editor.ok("history.undo");
        REQUIRE(undone.root()["skipped"].size() == 1);
        CHECK(undone.root()["skipped"][0].as_string() == "Create script 'Mover'");
        CHECK(editor.context().undo().size() + 1 == entries);
        CHECK(editor_test::read_text_file(file) == source);
        CHECK(logs.contains(core::log_level::WARN, "Create script 'Mover'"));
    }

    TEST_CASE("script.write - keeps script_file's path rules: names outside the portable rule and a backslash in a "
              "name are written as named") {
        // A guard: script paths are native paths with script_file's rules alone. Routing the write through
        // core::vfs::native_file_system would split 'a\b.cs' at the backslash (scripts/a/b.cs, answered OK) and
        // refuse names outside the portable rule ('Boss?.cs', a folder 'Enemies.'), existing ones included.
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            MESSAGE("Windows file names cannot hold '?' or a backslash, nor end in a dot: the case did not run");
        } else {
            editor_test::headless_editor editor = {};
            const std::filesystem::path scripts = editor.project_directory() / "scripts";
            std::string name = "";
            bool existed = false;
            std::vector<std::string> expected = {};
            SUBCASE("a new file whose name holds a question mark") {
                name = "Odd?.cs";
                expected = {"Game.csproj", "Odd?.cs"};
            }
            SUBCASE("an existing file whose name holds a question mark") {
                name = "Boss?.cs";
                existed = true;
                write_file(scripts / "Boss?.cs", "// old boss\n");
                expected = {"Boss?.cs", "Game.csproj"};
            }
            SUBCASE("a backslash in a name is part of the name, not a separator") {
                name = "a\\b.cs";
                expected = {"Game.csproj", "a\\b.cs"};
            }
            SUBCASE("a file in an existing folder whose name ends in a dot") {
                name = "Enemies./Slime.cs";
                std::error_code ignored = {};
                REQUIRE(std::filesystem::create_directories(scripts / "Enemies.", ignored));
                expected = {"Enemies.", "Enemies./Slime.cs", "Game.csproj"};
            }
            CAPTURE(name);
            const std::string text = std::format("// {}\n", name);
            const core::json::document written = editor.ok("script.write", editor_test::script_write_args(name, text));
            CHECK(written.root()["path"].as_string() == name);
            CHECK(written.root()["created"].as_bool() == !existed);
            CHECK(editor_test::read_text_file(scripts / std::filesystem::path(name)) == text);
            CHECK(tree_entries(scripts) == expected);
            CHECK(editor.ok("script.read", core::json::object({{"path", name}})).root()["source"].as_string() == text);
        }
    }
}
