#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/script_package.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_assets.h"

#include "editor/core/commands/script_files.h"
#include "editor/core/script_move.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/document.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/string_id.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/character_controller.h"
    #include "conjure/physics/components.h"
    #include "conjure/physics/physics_world.h"
#endif
#include "conjure/platform/platform_error.h"
#include "conjure/scene/components.h"
#include "conjure/scene/hierarchy.h"
#include "conjure/scene/prefab.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_serializer.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/null_script_host.h"
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_component.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

// script.* (docs/design/04_editor.md 4.4, R15): sources in the project's assets, the managed build and the
// script component. The null host stands in for .NET.

using namespace conjure;
using namespace conjure::editor;

namespace {
    /// <summary>
    /// The status of a script whose file is there: only a build with scripting has an importer for it.
    /// </summary>
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    constexpr assets::asset_record_status PRESENT_SCRIPT = assets::asset_record_status::OK;
#else
    constexpr assets::asset_record_status PRESENT_SCRIPT = assets::asset_record_status::NO_IMPORTER;
#endif

    void write_file(const std::filesystem::path &path, std::string_view text) {
        std::error_code ignored = {};
        std::filesystem::create_directories(path.parent_path(), ignored);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        REQUIRE(output.is_open());
        output << text;
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// Makes these script classes, and only these, known to the editor's runtime, as an assembly load does.
    /// </summary>
    void set_known_script_classes(
      editor_test::headless_editor &editor,
      std::vector<scripting::script_class_info> types
    ) {
        scripting::script_class_registry &classes =
          CONJURE_REQUIRE_NOT_NULL(editor.context().scripting()).classes_mutable();
        classes.begin_staging();
        for (scripting::script_class_info &type : types) {
            CONJURE_REQUIRE_OK(classes.stage_class(std::move(type)));
        }
        classes.commit_staging();
    }

    /// <summary>
    /// Game.Follower: Target is an entity, Others a list of entities.
    /// </summary>
    [[nodiscard]] scripting::script_class_info follower_class(std::string_view name = "Game.Follower") {
        scripting::script_class_info type = {};
        type.fullName = name;
        type.hash = scripting::script_name_hash(type.fullName);
        scripting::script_field_info target = {};
        target.name = "Target";
        target.hash = scripting::script_name_hash(target.name);
        target.kind = scripting::script_field_kind::ENTITY;
        target.defaultValue = core::json::document::parse("0").value();
        scripting::script_field_info others = {};
        others.name = "Others";
        others.hash = scripting::script_name_hash(others.name);
        others.kind = scripting::script_field_kind::LIST;
        others.elementKind = scripting::script_field_kind::ENTITY;
        others.defaultValue = core::json::document::array();
        type.fields.push_back(std::move(target));
        type.fields.push_back(std::move(others));
        return type;
    }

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

    /// <summary>
    /// Runs a command as a client, 0 being the person at the editor, and REQUIREs success.
    /// </summary>
    core::json::document run_as(
      editor_test::headless_editor &editor,
      u32 clientId,
      std::string_view command,
      core::json::document args = core::json::document::object()
    ) {
        protocol_request request = {};
        request.command = std::string(command);
        request.args = std::move(args);
        request.clientId = clientId;
        std::optional<protocol_response> response = editor.context().dispatcher().dispatch(request);
        REQUIRE(response.has_value());
        REQUIRE_MESSAGE(response->ok, response->errorMessage);
        return std::move(response->result);
    }

    /// <summary>
    /// Another client's edit that leaves no step in the history, as one too large to be recorded does. A recorded one
    /// ends everybody's open group and comes back before it (#105), so Undo of a group finds only such an edit in its
    /// way.
    /// </summary>
    void change_unrecorded(
      editor_test::headless_editor &editor,
      std::string_view command,
      core::json::document args
    ) {
        command_request request = {};
        request.name = std::string(command);
        request.args = std::move(args);
        request.clientId = editor.client_id() + 1;
        undo_entry dropped = {};
        CONJURE_REQUIRE_OK(editor.context().dispatcher().run_step(request, dropped));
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
    /// Where script.create puts a new script.
    /// </summary>
    [[nodiscard]] std::filesystem::path scripts_folder(const editor_test::headless_editor &editor) {
        return editor.project_directory() / "assets" / "scripts";
    }

    [[nodiscard]] std::filesystem::path game_project(const editor_test::headless_editor &editor) {
        return editor.project_directory() / "Game.csproj";
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// Where script.compile leaves the assembly of a configuration.
    /// </summary>
    [[nodiscard]] std::filesystem::path built_game(
      const editor_test::headless_editor &editor,
      std::string_view configuration
    ) {
        return editor.project_directory() / ".conjure" / "scripts" / "bin" / configuration / "Game.dll";
    }
#endif

    /// <summary>
    /// Finds what was written straight to disk, as the file watcher does in a window.
    /// </summary>
    void scan_assets(editor_test::headless_editor &editor) {
        assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        CONJURE_REQUIRE_OK(database->scan());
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
    /// The project file of before Conjure.Ui as project.move_scripts puts it into the project's folder.
    /// </summary>
    [[nodiscard]] std::string moved_pre_ui_project() {
        const core::result<moved_game_project> moved = move_game_project_text(
          editor_test::read_text_file(testing::repo_asset("legacy/pre_ui_scripts/Game.csproj")),
          "assets",
          "scripts/Game.csproj"
        );
        CONJURE_REQUIRE_OK(moved);
        return moved.value().text;
    }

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

    TEST_CASE("script.create - contextual type restrictions leave namespaces available") {
        editor_test::headless_editor editor = {};
        for (const char *name : {"file", "required", "scoped", "extension", "record"}) {
            CAPTURE(name);
            const auto response = editor.send("script.create", core::json::object({{"name", name}}));
            CHECK_FALSE(response.ok);
            CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(response.errorMessage.find("args.name") != std::string::npos);
            CHECK_FALSE(std::filesystem::exists(scripts_folder(editor) / (std::string(name) + ".cs")));
            CHECK_FALSE(std::filesystem::exists(game_project(editor)));
        }
        const auto made = editor.ok("script.create", core::json::object({{"name", "Pawn"}, {"namespace", "scoped"}}));
        CHECK(made.root()["className"].as_string() == "scoped.Pawn");
    }

    TEST_CASE("script.create - only names that break the selected template are refused") {
        editor_test::headless_editor editor = {};
        const auto directory = std::filesystem::path(CONJURE_EDITOR_TEST_SCRIPT_TEMPLATES_DIR);
        const auto behaviour = editor_test::read_text_file(directory / "Behaviour.cs.template");
        const auto empty = editor_test::read_text_file(directory / "Empty.cs.template");
        const auto before = editor.context().undo().revision();
        const auto refuse = [&](std::string_view name, std::string_view which) {
            CAPTURE(name);
            CAPTURE(which);
            const auto answer = editor.send("script.create", core::json::object({{"name", name}, {"template", which}}));
            REQUIRE_FALSE(answer.ok);
            CHECK(answer.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(answer.errorMessage.find("The script template already uses this name. Choose another name.") !=
              std::string::npos);
            CHECK_FALSE(std::filesystem::exists(scripts_folder(editor) / (std::string(name) + ".cs")));
        };
        for (const std::string_view name : {"Speed", "OnCreate", "OnUpdate", "Vector3", "Log",
          "RangeAttribute", "TooltipAttribute"}) {
            // C# adds the Attribute suffix when resolving [Range] and [Tooltip].
            const auto token = name.ends_with("Attribute") ? name.substr(0, name.size() - 9) : name;
            CHECK(behaviour.find(token) != std::string::npos);
            CHECK(empty.find(token) == std::string::npos);
            refuse(name, "Behaviour");
        }
        CHECK(behaviour.find(": ScriptBehaviour") != std::string::npos);
        CHECK(empty.find(": ScriptBehaviour") != std::string::npos);
        refuse("ScriptBehaviour", "Behaviour");
        refuse("ScriptBehaviour", "Empty");
        CHECK_FALSE(std::filesystem::exists(game_project(editor)));
        CHECK(editor.context().undo().revision() == before);
        (void) editor.ok("script.create", core::json::object({{"name", "Speed"}, {"template", "Empty"}}));
        (void) editor.ok("script.create", core::json::object({{"name", "Camera"}}));
    }

    TEST_CASE("script.create - reserved words cannot create a script or project file") {
        editor_test::headless_editor editor = {};
        const usize before = editor.context().undo().size();
        const auto name = editor.send("script.create", core::json::object({{"name", "class"}}));
        CHECK(name.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(name.errorMessage.find("args.name") != std::string::npos);
        const auto space = editor.send("script.create", core::json::object({
          {"name", "Mover"}, {"namespace", "while"}, {"template", "Empty"}
        }));
        CHECK(space.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(space.errorMessage.find("args.namespace") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(scripts_folder(editor) / "class.cs"));
        CHECK_FALSE(std::filesystem::exists(scripts_folder(editor) / "Mover.cs"));
        CHECK_FALSE(std::filesystem::exists(game_project(editor)));
        CHECK(editor.context().undo().size() == before);
        (void) editor.ok("script.create", core::json::object({{"name", "Class"}, {"namespace", "While"}}));
        CHECK(std::filesystem::is_regular_file(scripts_folder(editor) / "Class.cs"));
    }

    TEST_CASE("script.create - writes the template and the project file, undo deletes the source") {
        editor_test::headless_editor editor = {};
        const core::json::document created = editor.ok(
          "script.create",
          core::json::object({{"name", "CellBehaviour"}})
        );
        CHECK(created.root()["path"].as_string() == "assets://scripts/CellBehaviour.cs");
        CHECK(created.root()["className"].as_string() == "Game.CellBehaviour");
        const std::filesystem::path file = scripts_folder(editor) / "CellBehaviour.cs";
        CHECK(std::filesystem::is_regular_file(file));
        CHECK(std::filesystem::is_regular_file(game_project(editor)));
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
        CHECK(std::filesystem::is_regular_file(game_project(editor)));
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(file));
        // The first script created the project file: its undo removes it with the last source.
        CHECK_FALSE(std::filesystem::exists(game_project(editor)));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == source);
        CHECK(std::filesystem::is_regular_file(game_project(editor)));
        // A plain script.delete keeps the project file.
        (void) editor.ok("script.delete", core::json::object({{"path", "CellBehaviour.cs"}}));
        CHECK(std::filesystem::is_regular_file(game_project(editor)));
    }

    TEST_CASE("script.create - location stays under assets through Undo and Redo") {
        editor_test::headless_editor editor = {};
        const auto assets = editor.project_directory() / "assets";
        for (const char *bad : {"../outside", "/root", "other://folder", "actors#x", "obj"}) {
            CAPTURE(bad);
            CHECK(editor.fail(
              "script.create", core::json::object({{"name", "Door"}, {"location", bad}})
            ) == protocol_error_code::INVALID_ARGS);
        }
        CHECK_FALSE(std::filesystem::exists(game_project(editor)));
        const auto created = editor.ok("script.create", core::json::object({
          {"name", "Door"}, {"location", "actors/doors"}, {"template", "Empty"}, {"namespace", "Level"}
        }));
        const auto file = assets / "actors" / "doors" / "Door.cs";
        CHECK(created.root()["path"].as_string() == "assets://actors/doors/Door.cs");
        CHECK(created.root()["className"].as_string() == "Level.Door");
        const std::string text = editor_test::read_text_file(file);
        CHECK(text.find("namespace Level;") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(scripts_folder(editor) / "Door.cs"));
        CHECK(editor.fail(
          "script.create", core::json::object({{"name", "Door"}, {"location", "assets://actors/doors"}})
        ) == protocol_error_code::INVALID_ARGS);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(file));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(file) == text);
        const auto root = editor.ok("script.create", core::json::object({{"name", "Clock"}, {"location", ""}}));
        CHECK(root.root()["path"].as_string() == "assets://Clock.cs");
    }

    TEST_CASE("regression - #379 script.create and script.write keep code edited in an IDE") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = scripts_folder(editor);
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
        const std::string project = editor_test::read_text_file(game_project(editor));
        write_file(file, "// IDE");
        const testing::log_capture logs = {};
        for (std::string_view step : {"history.undo", "history.redo", "history.undo"}) {
            (void) editor.ok(step);
            CHECK(editor_test::read_text_file(file) == "// IDE");
            CHECK(editor_test::read_text_file(game_project(editor)) == project);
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
        const auto scripts = scripts_folder(editor);
        const auto file = scripts / "Mover.cs";
        const auto projectFile = game_project(editor);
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
        const std::filesystem::path file = scripts_folder(editor) / "Mover.cs";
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

    TEST_CASE("regression - #394 deleting the last script never substitutes a template for an outside project") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const auto project = game_project(editor);
        const auto script = scripts_folder(editor) / "Mover.cs";
        const auto original = editor_test::read_text_file(script);
        const auto args = core::json::object({{"path", "Mover.cs"}, {"project", true}});
        constexpr std::string_view OUTSIDE = "<Project><!-- IDE --></Project>";
        SUBCASE("a custom project is moved after deleting the script") {
            write_file(project, OUTSIDE);
            CHECK_FALSE(editor.ok("script.delete", args).root()["projectRemoved"].as_bool());
            const auto moved = editor.project_directory() / "Edited.csproj";
            std::error_code error = {};
            std::filesystem::rename(project, moved, error);
            REQUIRE_FALSE(error);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(script) == original);
            CHECK_FALSE(std::filesystem::exists(project));
            (void) editor.ok("history.redo");
            CHECK_FALSE(std::filesystem::exists(project));
            CHECK(editor_test::read_text_file(moved) == OUTSIDE);
        }
        SUBCASE("a project returns before undo") {
            REQUIRE(editor.ok("script.delete", args).root()["projectRemoved"].as_bool());
            write_file(project, OUTSIDE);
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(script) == original);
            CHECK(editor_test::read_text_file(project) == OUTSIDE);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(project) == OUTSIDE);
        }
        SUBCASE("an IDE adds a reference before redo") {
            const auto generated = editor_test::read_text_file(project);
            REQUIRE(editor.ok("script.delete", args).root()["projectRemoved"].as_bool());
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(project) == generated);
            write_file(project, OUTSIDE);
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(project) == OUTSIDE);
        }
    }

    TEST_CASE("regression - #394 a repeated script deletion remembers who removed Game.csproj") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const auto project = game_project(editor);
        const auto moved = editor.project_directory() / "Moved.csproj";
        const auto script = scripts_folder(editor) / "Mover.cs";
        const auto args = core::json::object({{"path", "Mover.cs"}, {"project", true}});
        REQUIRE(editor.ok("script.delete", args).root()["projectRemoved"].as_bool());
        (void) editor.ok("history.undo");
        REQUIRE(std::filesystem::exists(project));
        std::error_code error = {};
        SUBCASE("renamed before redo") {
            std::filesystem::rename(project, moved, error);
            REQUIRE_FALSE(error);
            (void) editor.ok("history.redo");
        }
        SUBCASE("customized before redo and renamed afterwards") {
            write_file(project, "<Project><!-- IDE --></Project>");
            (void) editor.ok("history.redo");
            std::filesystem::rename(project, moved, error);
            REQUIRE_FALSE(error);
        }
        const auto kept = editor_test::read_text_file(moved);
        REQUIRE_FALSE(std::filesystem::exists(script));
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(script));
        CHECK_FALSE(std::filesystem::exists(project));
        CHECK(editor_test::read_text_file(moved) == kept);
    }

    TEST_CASE("regression - #379 the last script takes back only an unchanged generated project") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::filesystem::path scripts = scripts_folder(editor);
        const std::filesystem::path project = game_project(editor);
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
        const auto scripts = scripts_folder(editor);
        const auto project = game_project(editor);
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
        const std::filesystem::path file = scripts_folder(editor) / "Mover.cs";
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
        const std::filesystem::path scripts = scripts_folder(editor);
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
        const std::filesystem::path projectFile = game_project(editor);
        const std::string project = editor_test::read_text_file(projectFile);
        CHECK(
          project.find("<Compile Include=\"assets/**/*.cs\" Exclude=\"assets/**/bin/**;assets/**/obj/**\" />") !=
          std::string::npos
        );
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
        const std::filesystem::path projectFile = game_project(editor);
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
          scripts_folder(editor) / std::filesystem::path(std::format("{}.cs", name));
        CHECK(editor_test::read_text_file(file) == expected);
    }

    TEST_CASE("regression - code sweep F778 script.create writes a Game.csproj that targets .NET 10") {
        // The engine's managed projects and managed/Conjure.Templates/Game/Game.csproj moved to net10.0; a game
        // project the editor generates must target the same framework as the Conjure.Managed it references.
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::string project = editor_test::read_text_file(game_project(editor));
        CHECK(project.find("<TargetFramework>net10.0</TargetFramework>") != std::string::npos);
        CHECK(project.find("net8.0") == std::string::npos);
    }

    TEST_CASE("script.create - the Behaviour template moves through Transform.Translate, not an assignment to a copy") {
        // ScriptBehaviour.Transform returns a struct: assigning its Position is CS1612, a method call is not. The
        // [dotnet][slow] case below compiles the templates.
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::string behaviour = editor_test::read_text_file(scripts_folder(editor) / "Mover.cs");
        CHECK(behaviour.find("Transform.Translate(") != std::string::npos);
        CHECK(behaviour.find("Transform.Position =") == std::string::npos);
        CHECK(behaviour.find("* 0.0f") == std::string::npos);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.create - player builds and still reports CS8981 [dotnet][slow]" * doctest::timeout(600)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE_MESSAGE(editor_test::dotnet_available(), "no dotnet answers --version");
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "player"}}));
        SUBCASE("the editor's targets without the optional IDE file") {
            const auto props = engine::script_artifacts_folder(editor.project_directory()) / "Conjure.props";
            std::error_code error = {};
            (void) std::filesystem::remove(props, error);
            REQUIRE_FALSE(error);
            editor.context().set_dotnet_executable("dotnet");
            const auto result = editor.ok("script.compile");
            CHECK(result.root()["succeeded"].as_bool(false));
            CHECK(result.root()["errors"].as_i64(-1) == 0);
            bool warned = false;
            const auto diagnostics = result.root()["diagnostics"];
            for (usize i = 0; i < diagnostics.size(); ++i) {
                if (diagnostics[i]["code"].as_string() == "CS8981") {
                    CHECK(diagnostics[i]["severity"].as_string() == "warning");
                    warned = true;
                }
            }
            CHECK(warned);
        }
        SUBCASE("building by hand without the editor's targets") {
            CONJURE_REQUIRE_OK(engine::write_script_build_props(
              editor.project_directory(), editor_test::managed_directory()
            ));
            const auto built = build_scripts(game_project(editor));
            REQUIRE_MESSAGE(built.exitCode == 0, built.standardOutput);
            CHECK_FALSE(built.timedOut);
            CHECK(built.standardOutput.find("CS8981") != std::string::npos);
        }
    }

    TEST_CASE("script.create - the Behaviour and Empty templates compile against Conjure.Managed [dotnet][slow]"
      * doctest::timeout(600)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE_MESSAGE(editor_test::dotnet_available(), "no dotnet answers --version: the [dotnet] case cannot run");
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        (void) editor.ok("script.create", core::json::object({{"name", "Marker"}, {"template", "Empty"}}));
        const std::filesystem::path scripts = scripts_folder(editor);
        const core::process_result first = build_scripts(game_project(editor));
        CHECK_FALSE(first.timedOut);
        CHECK_MESSAGE(first.exitCode == 0, first.standardOutput);
        // A second build sees the first one's obj/ output: the project must not compile it again (CS2002).
        const core::process_result second = build_scripts(game_project(editor));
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
        const std::string project = editor_test::read_text_file(game_project(editor));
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
        const core::process_result built = build_scripts(game_project(editor));
        CHECK_FALSE(built.timedOut);
        CHECK_MESSAGE(
          built.exitCode == 0,
          "the C# 14 probe did not compile (is LangVersion below 14?):\n" << built.standardOutput
        );
    }
#endif

    TEST_CASE("script.write / read / delete - edit sources with undo and reject paths outside assets/") {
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
        for (const std::filesystem::path &outside : {
               editor.project_directory() / "x.cs", editor.project_directory() / "scripts" / "x.cs"
             }) {
            CHECK(editor.fail(
              "script.write",
              core::json::object({{"path", outside.generic_string()}, {"source", "x"}})
            ) == protocol_error_code::INVALID_ARGS);
        }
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
        const std::filesystem::path folder = scripts_folder(editor) / "Folder.cs";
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
        const protocol_response unbuilt = editor.send("script.reload");
        REQUIRE_FALSE(unbuilt.ok);
        CHECK(unbuilt.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(unbuilt.errorMessage.find("script.compile") != std::string::npos);
        REQUIRE(std::filesystem::create_directories(
          engine::built_game_assembly(editor.project_directory(), "Debug"),
          ignored
        ));
        const protocol_response reload = editor.send("script.reload");
        REQUIRE_FALSE(reload.ok);
        CHECK(reload.errorCode == protocol_error_code::IO_ERROR);
        CHECK(reload.errorMessage.find("not a regular file") != std::string::npos);
#endif
    }

    TEST_CASE("script.write - an absolute path differing only in drive-letter case is inside assets/ and a symlink "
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
            std::string flipped = (scripts_folder(editor) / "Flipped.cs").generic_string();
            const unsigned char letter = static_cast<unsigned char>(flipped[0]);
            flipped[0] = static_cast<char>(std::islower(letter) ? std::toupper(letter) : std::tolower(letter));
            const core::json::document written = editor.ok(
              "script.write",
              core::json::object({{"path", flipped}, {"source", "// flipped"}})
            );
            CHECK(written.root()["path"].as_string() == "assets://scripts/Flipped.cs");
            CHECK(std::filesystem::is_regular_file(scripts_folder(editor) / "Flipped.cs"));
        } else {
            MESSAGE("no drive letter on this platform: the case half runs on Windows only");
        }

        std::error_code linkError = {};
        std::filesystem::create_directories(project / "outside", linkError);
        std::filesystem::create_directories(scripts_folder(editor), linkError);
        std::filesystem::create_directory_symlink(project / "outside", scripts_folder(editor) / "link", linkError);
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
          scripts_folder(editor) / "dangling.cs",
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
        const std::filesystem::path scripts = scripts_folder(editor);
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        CHECK(std::filesystem::is_regular_file(testing::extended_length_path(game_project(editor))));
        (void) editor.ok("script.write", core::json::object({{"path", "Sub/New.cs"}, {"source", "// first"}}));
        CHECK(editor_test::read_text_file(scripts / "Sub" / "New.cs") == "// first");

        const core::json::document list = editor.ok("script.list");
        REQUIRE(list.root()["scripts"].size() == 2);
        CHECK(list.root()["scripts"][0]["path"].as_string() == "assets://scripts/Mover.cs");
        CHECK(list.root()["scripts"][1]["path"].as_string() == "assets://scripts/Sub/New.cs");
        CHECK(list.root()["project"].as_string().find('?') == std::string::npos);
        const core::json::document read = editor.ok("script.read", core::json::object({{"path", "Sub/New.cs"}}));
        CHECK(read.root()["source"].as_string() == "// first");
        (void) editor.ok("script.delete", core::json::object({{"path", "Sub/New.cs"}}));
        CHECK_FALSE(std::filesystem::exists(testing::extended_length_path(scripts / "Sub" / "New.cs")));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(scripts / "Sub" / "New.cs") == "// first");
    }

    TEST_CASE("regression - code sweep F190 script.write in a project past MAX_PATH refuses a link out of assets/ and "
      "takes its folder in another letter case") {
        editor_test::headless_editor_options options = {};
        options.projectFolder = [](const testing::temp_directory &directory) { return directory.deep(); };
        editor_test::headless_editor editor(options);
        const std::filesystem::path scripts = scripts_folder(editor);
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
            CHECK(written.root()["path"].as_string() == "assets://scripts/Flipped.cs");
            CHECK(editor_test::read_text_file(scripts / "Flipped.cs") == "// flipped");
        }
    }

    /*---------------------------------------------------------------------------*/
    // script.open (#422)

    TEST_CASE("script.open - hands the file that declares a class, or a path, to the system's program") {
        editor_test::headless_editor editor = {};
        const std::string toys =
          "using Conjure; namespace Game; class Swing : ScriptBehaviour { } class Slide : ScriptBehaviour { }";
        (void) editor.ok("script.write", editor_test::script_write_args("play/Toys.cs", toys));
        (void) editor.ok("script.create", core::json::object({{"name", "Door"}}));
        std::vector<std::pair<std::filesystem::path, bool>> opened = {};
        editor.context().set_file_opener([&opened](const std::filesystem::path &file, bool showInFolder) {
            opened.emplace_back(file, showInFolder);
            return core::result<void>::success();
        });
        const std::filesystem::path scripts = editor.project_directory() / "assets" / "scripts";
        const usize steps = editor.context().undo().size();
        CHECK(editor.ok("script.open", core::json::object({{"class", "Game.Slide"}})).root()["path"].as_string() ==
          "assets://scripts/play/Toys.cs");
        (void) editor.ok("script.open", core::json::object({{"path", "Door.cs"}, {"showInFolder", true}}));
        REQUIRE(opened.size() == 2);
        CHECK(std::filesystem::equivalent(opened[0].first, scripts / "play" / "Toys.cs"));
        CHECK_FALSE(opened[0].second);
        CHECK(std::filesystem::equivalent(opened[1].first, scripts / "Door.cs"));
        CHECK(opened[1].second);
        // A line of the build's errors names its file by the whole path.
        const std::u8string whole = (scripts / "Door.cs").generic_u8string();
        const core::json::document absolute = core::json::object({{"path", std::string(whole.begin(), whole.end())}});
        CHECK(editor.ok("script.open", absolute).root()["path"].as_string() == "assets://scripts/Door.cs");
        REQUIRE(opened.size() == 3);
        CHECK(std::filesystem::equivalent(opened[2].first, scripts / "Door.cs"));
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // The hash a script component keeps, also of a class no build has loaded.
        const core::json::document hashed = core::json::object({{"hash", scripting::script_name_hash("Game.Slide")}});
        CHECK(editor.ok("script.open", hashed).root()["path"].as_string() == "assets://scripts/play/Toys.cs");
        CHECK(opened.size() == 4);
#endif
        CHECK(editor.context().undo().size() == steps);
    }

    TEST_CASE("script.open - opens nothing outside the scripts, of another kind, that is gone or named twice") {
        editor_test::headless_editor editor = {};
        const std::string swing = "using Conjure; namespace Game; class Swing : ScriptBehaviour { }";
        (void) editor.ok("script.write", editor_test::script_write_args("Swing.cs", swing));
        (void) editor.ok("script.write", editor_test::script_write_args("Swing - Copy.cs", swing));
        write_file(editor.project_directory() / "Outside.cs", swing);
        write_file(editor.project_directory() / "assets" / "scripts" / "notes.txt", "text");
        usize opened = 0;
        editor.context().set_file_opener([&opened](const std::filesystem::path &, bool) {
            ++opened;
            return core::result<void>::success();
        });
        for (const std::string_view path : {"../../Outside.cs", "notes.txt", "Game.csproj"}) {
            CAPTURE(path);
            CHECK(editor.fail("script.open", core::json::object({{"path", path}})) ==
              protocol_error_code::INVALID_ARGS);
        }
        CHECK(editor.fail("script.open", core::json::object({{"path", "Gone.cs"}})) ==
          protocol_error_code::PATH_NOT_FOUND);
        CHECK(editor.fail("script.open", core::json::object({{"class", "Game.Gone"}})) ==
          protocol_error_code::PATH_NOT_FOUND);
        CHECK(editor.fail("script.open", core::json::object({{"hash", 7}})) == protocol_error_code::PATH_NOT_FOUND);
        CHECK(editor.fail("script.open", core::json::object({{"hash", 7}, {"class", "Game.Swing"}})) ==
          protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("script.open", core::json::document::object()) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("script.open", core::json::object({{"path", "Swing.cs"}, {"class", "Game.Swing"}})) ==
          protocol_error_code::INVALID_ARGS);
        const protocol_response twice = editor.send("script.open", core::json::object({{"class", "Game.Swing"}}));
        CHECK(twice.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(twice.errorMessage == "Game.Swing is declared in 2 files: assets://scripts/Swing - Copy.cs "
          "and assets://scripts/Swing.cs. Open one from the Assets panel.");
        CHECK(opened == 0);
    }

    TEST_CASE("script.open - without a person's desktop it is NOT_AVAILABLE, and a refusal keeps its words") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Door"}}));
        const core::json::document door = core::json::object({{"path", "Door.cs"}});
        CHECK(editor.fail("script.open", door) == protocol_error_code::NOT_AVAILABLE);
        editor.context().set_file_opener([](const std::filesystem::path &, bool) -> core::result<void> {
            return core::make_error(platform::platform_error::FEATURE_UNAVAILABLE, "No program could be started.");
        });
        const protocol_response refused = editor.send("script.open", door);
        CHECK(refused.errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK(refused.errorMessage == "No program could be started.");
        editor.context().set_file_opener([](const std::filesystem::path &, bool) -> core::result<void> {
            return core::make_error(core::error_code::IO_FAILURE, "The system refused.");
        });
        CHECK(editor.fail("script.open", door) == protocol_error_code::IO_ERROR);
    }

    TEST_CASE("play.start - a saved script still counts when scripting is off") {
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        (void) editor.create_entity("Mover");
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        const auto path = editor_test::test_scene_file(editor);
        auto saved = core::json::document::parse_file(path);
        CONJURE_REQUIRE_OK(saved);
        const auto script = core::json::object({{"class", "Game.Mover"}, {"fields", core::json::object({})}});
        const auto component = core::json::object({{"scripts", core::json::array({script})}});
        const std::string components = editor_test::components_pointer(saved.value().root(), 0);
        REQUIRE(saved.value().set_pointer(components + "conjure.scripting.script_component", component));
        REQUIRE(saved.value().set_pointer(components + "Game.Unrelated", component));
        CONJURE_REQUIRE_OK(saved.value().write_file(path, true));
        (void) editor.ok("scene.open", core::json::object({{"path", editor_test::TEST_SCENE}}));

        const auto check = [](const core::json::value &result) {
            CHECK(result["scriptHost"].as_string() == "NONE");
            CHECK(result["nonRunningScripts"].as_i64(-1) == 1);
        };
        check(editor.ok("editor.state").root());
        const auto refused = editor.send("play.start", core::json::object({{"requireScripts", true}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::NOT_AVAILABLE);
        check(refused.errorDetails.root());
        CHECK(editor.context().play().is_editing());
        check(editor.ok("play.start").root());
        (void) editor.ok("play.stop");
        check(editor.ok("editor.state").root());
    }

    TEST_CASE("play.start - requiring scripts allows a scene with no attached entries") {
        editor_test::headless_editor editor = {};
        const auto state = editor.ok("editor.state");
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        CHECK(state.root()["scriptHost"].as_string() == "NULL_HOST");
#else
        CHECK(state.root()["scriptHost"].as_string() == "NONE");
#endif
        CHECK(state.root()["nonRunningScripts"].as_i64(-1) == 0);
        const auto started = editor.ok("play.start", core::json::object({{"requireScripts", true}}));
        CHECK(started.root()["scriptHost"] == state.root()["scriptHost"]);
        CHECK(started.root()["nonRunningScripts"].as_i64(-1) == 0);
        (void) editor.ok("play.stop");
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("play.start - deleting the last source changes the preflight count [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor_options options = {};
        options.dotnetHost = true;
        options.beforeStart = [](const std::filesystem::path &root) {
            editor_test::write_file_with_folders(root / "assets/scripts/QuitProbe.cs", "// the test assembly");
            editor_test::write_script_build(root, "", "Debug", editor_test::test_scripts_assembly());
        };
        editor_test::headless_editor editor(options);
        const std::string entity = editor.create_entity("Exit");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", entity}, {"className", "Conjure.TestScripts.QuitProbe"}
        }));
        REQUIRE(editor.ok("editor.state").root()["nonRunningScripts"].as_i64(-1) == 0);
        REQUIRE(std::filesystem::remove(editor.project_directory() / "assets/scripts/QuitProbe.cs"));
        // No scan. The normal Play check notices the deletion and unloads the project's assembly.
        SUBCASE("strict") {
            const auto refused = editor.send("play.start", core::json::object({{"requireScripts", true}}));
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::NOT_AVAILABLE);
            CHECK(refused.errorDetails.root()["nonRunningScripts"].as_i64(-1) == 1);
            CHECK(editor.context().play().is_editing());
        }
        SUBCASE("default") {
            CHECK(editor.ok("play.start").root()["nonRunningScripts"].as_i64(-1) == 1);
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("play.start - the .NET host counts only entries without a class [dotnet]" * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        const std::string entity = editor.create_entity("Actor");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", entity}, {"className", "Conjure.TestScripts.QuitProbe"}
        }));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", entity}, {"enabled", false}}));
        const auto ready = editor.ok("editor.state");
        CHECK(ready.root()["scriptHost"].as_string() == "DOTNET");
        CHECK(ready.root()["nonRunningScripts"].as_i64(-1) == 0);
        const std::string other = editor.create_entity("Missing");
        (void) editor.ok("script.attach", core::json::object({{"entity", other}, {"className", "Game.Missing"}}));
        CHECK(editor.ok("editor.state").root()["nonRunningScripts"].as_i64() == 1);
        const auto strict = core::json::object({{"requireScripts", true}});
        CHECK(editor.fail("play.start", strict) == protocol_error_code::NOT_AVAILABLE);
        (void) editor.ok("history.undo");
        CHECK(editor.ok("play.start", strict).root()["nonRunningScripts"].as_i64(-1) == 0);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play.start - report each null-host entry once and refuse only on request") {
        editor_test::headless_editor editor = {};
        set_known_script_classes(editor, {follower_class()});
        const std::string entity = editor.create_entity("Player");
        for (const std::string_view name : {"Game.Follower", "Game.Missing"}) {
            (void) editor.ok("script.attach", core::json::object({{"entity", entity}, {"className", name}}));
        }
        const auto state = editor.ok("editor.state");
        CHECK(state.root()["scriptHost"].as_string() == "NULL_HOST");
        CHECK(state.root()["nonRunningScripts"].as_i64() == 2);
        const usize steps = editor.context().undo().size();
        const auto refused = editor.send("play.start", core::json::object({{"requireScripts", true}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::NOT_AVAILABLE);
        CHECK(refused.errorDetails.root()["scriptHost"].as_string() == "NULL_HOST");
        CHECK(refused.errorDetails.root()["nonRunningScripts"].as_i64() == 2);
        CHECK(editor.ok("play.state").root()["state"].as_string() == "editing");
        CHECK(editor.context().undo().size() == steps);
        const auto started = editor.ok("play.start");
        CHECK(started.root()["scriptHost"].as_string() == "NULL_HOST");
        CHECK(started.root()["nonRunningScripts"].as_i64() == 2);
        CHECK(editor.ok("editor.state").root()["nonRunningScripts"].as_i64() == 2);
        (void) editor.ok("play.stop");
        (void) editor.ok("entity.destroy", core::json::object({{"entity", entity}}));
        CHECK(editor.ok("editor.state").root()["nonRunningScripts"].as_i64(-1) == 0);
        (void) editor.ok("history.undo");
        CHECK(editor.ok("editor.state").root()["nonRunningScripts"].as_i64() == 2);
    }
#endif

    TEST_CASE("script.list - lists sources and the classes the null runtime knows") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Beta"}}));
        (void) editor.ok("script.create", core::json::object({{"name", "Alpha"}}));
        const core::json::document list = editor.ok("script.list");
        REQUIRE(list.root()["scripts"].size() == 2);
        REQUIRE(list.root()["scripts"][0]["classes"].size() == 1);
        CHECK(list.root()["scripts"][0]["classes"][0]["className"].as_string() == "Game.Alpha");
        CHECK(list.root()["scripts"][1]["path"].as_string() == "assets://scripts/Beta.cs");
        REQUIRE(list.root()["scripts"][1]["classes"].size() == 1);
        CHECK(list.root()["scripts"][1]["classes"][0]["script"].as_bool());
        CHECK(list.root()["scripts"][1]["classes"][0]["fields"].is_array());
        CHECK(list.root()["loadedClasses"].is_array());
        CHECK(list.root()["project"].as_string().find("Game.csproj") != std::string::npos);
    }

    TEST_CASE("script.list - scripts in bin/ and obj/ say that no build takes them and do not keep the project file") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Alpha"}}));
        const std::filesystem::path scripts = scripts_folder(editor);
        write_file(scripts / "obj" / "Debug" / "Game.AssemblyInfo.cs", "// generated by MSBuild");
        write_file(scripts / "bin" / "Debug" / "Extra.cs", "// build output");
        // However deep the folder lies.
        write_file(scripts / "Sub" / "obj" / "Nested.cs", "// a script");
        scan_assets(editor);
        const core::json::document list = editor.ok("script.list");
        REQUIRE(list.root()["scripts"].size() == 4);
        CHECK(list.root()["scripts"][0]["path"].as_string() == "assets://scripts/Alpha.cs");
        CHECK_FALSE(list.root()["scripts"][0].contains("notCompiled"));
        for (usize index = 1; index < 4; ++index) {
            const std::string reason(list.root()["scripts"][index]["notCompiled"].as_string());
            CHECK(reason.find("bin or obj") != std::string::npos);
        }
        const core::json::document deleted = editor.ok(
          "script.delete",
          core::json::object({{"path", "Alpha.cs"}, {"project", true}})
        );
        CHECK(deleted.root()["projectRemoved"].as_bool());
        CHECK_FALSE(std::filesystem::exists(game_project(editor)));
        // Nor can a script be written into such a folder, where it would never build.
        for (const std::string_view path :
             {"obj/X.cs", "bin/Debug/X.cs", "Sub/obj/Y.cs", "assets://enemies/bin/X.cs"}) {
            CHECK(editor.fail(
              "script.write",
              core::json::object({{"path", path}, {"source", "// x"}})
            ) == protocol_error_code::INVALID_ARGS);
        }
        CHECK_FALSE(std::filesystem::exists(scripts / "obj" / "X.cs"));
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
        CHECK(list.root()["scripts"][0]["path"].as_string() == "assets://scripts/Bare.cs");
        CHECK(list.root()["scripts"][0]["classes"].is_array());
        CHECK(list.root()["scripts"][0]["classes"].size() == 0);
        CHECK(list.root()["scripts"][1]["path"].as_string() == "assets://scripts/Marker.cs");
        CHECK(list.root()["scripts"][1]["classes"][0]["className"].as_string() == "Sweeper.Marker");
        CHECK(list.root()["scripts"][2]["path"].as_string() == "assets://scripts/misc/odd_file.cs");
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
    TEST_CASE("component.expect - script floats round once and integer comparisons retain the low bits") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Mover");
        auto type = follower_class();
        scripting::script_field_info speed = {};
        speed.name = "Speed";
        speed.hash = scripting::script_name_hash(speed.name);
        speed.kind = scripting::script_field_kind::FLOAT;
        speed.defaultValue = core::json::document::parse("0.0").value();
        type.fields.push_back(std::move(speed));
        set_known_script_classes(editor, {type});
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid}, {"className", "Game.Follower"}, {"fields", core::json::object({{"Speed", 0.1f}})}
        }));
        (void) editor.ok("component.expect", core::json::object({
          {"entity", guid}, {"path", "script.scripts[0].fields.Speed"}, {"expected", static_cast<f64>(0.1f)},
        }));
        constexpr u64 LARGE = 9007199254740993ull;
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid}, {"className", "Game.Unknown"},
          {"fields", core::json::object({{"Large", LARGE}, {"Precise", 0.1}})},
        }));
        auto args = core::json::object({
          {"entity", guid}, {"path", "script.scripts[1].fields.Precise"}, {"expected", static_cast<f64>(0.1f)},
        });
        CHECK(editor.fail("component.expect", args) == protocol_error_code::INVALID_ARGS);
        args.set("path", "script.scripts[1].fields.Large");
        args.set("expected", LARGE - 1);
        CHECK(editor.fail("component.expect", args) == protocol_error_code::INVALID_ARGS);
        args.set("tolerance", 0.5);
        CHECK(editor.fail("component.expect", args) == protocol_error_code::INVALID_ARGS);
        args.set("tolerance", 1);
        (void) editor.ok("component.expect", args);
    }

    TEST_CASE("component.expect - whole script values use the declared precision of each entry") {
        using scripting::script_field_kind;
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Mover");
        scripting::script_class_info type = {};
        type.fullName = "Game.Follower";
        type.hash = scripting::script_name_hash(type.fullName);
        const auto declare = [&](std::string_view name, script_field_kind kind, bool list, std::string_view initial) {
            scripting::script_field_info field = {};
            field.name = name;
            field.hash = scripting::script_name_hash(name);
            field.kind = list ? script_field_kind::LIST : kind;
            if (list) {
                field.elementKind = kind;
            }
            field.defaultValue = core::json::document::parse(initial).value();
            type.fields.push_back(std::move(field));
        };
        declare("Speed", script_field_kind::FLOAT, false, "0");
        auto precise = type;
        precise.fullName = "Game.Precise";
        precise.hash = scripting::script_name_hash(precise.fullName);
        precise.fields.back().kind = script_field_kind::DOUBLE;
        declare("Position", script_field_kind::VEC3, false, "[0,0,0]");
        declare("Weights", script_field_kind::FLOAT, true, "[]");
        declare("Colours", script_field_kind::COLOR, true, "[]");
        set_known_script_classes(editor, {type, precise});

        constexpr f64 STORED = 0.33333334;
        constexpr f64 EXPECTED = 0.3333333333;
        const auto fields = core::json::object({
          {"Speed", STORED}, {"Position", core::json::array({0, STORED, 0})},
          {"Weights", core::json::array({STORED})},
          {"Colours", core::json::array({core::json::array({0, 0, STORED, 1})})}
        });
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid}, {"className", type.fullName}, {"fields", fields}
        }));
        for (const std::string_view name : {"Game.Precise", "Game.Missing"}) {
            (void) editor.ok("script.attach", core::json::object({
              {"entity", guid}, {"className", name}, {"fields", core::json::object({{"Speed", STORED}})}
            }));
        }
        const auto check = [&](std::string_view path, std::string_view prefix) {
            CAPTURE(path);
            auto args = core::json::object({{"entity", guid}, {"path", path}});
            const auto read = editor.ok("component.get", args);
            auto value = core::json::document::from_value(read.root()["value"]);
            for (const std::string_view tail : {"/Speed", "/Position/1", "/Weights/0", "/Colours/0/2"}) {
                REQUIRE(value.set_pointer(std::format("{}{}", prefix, tail), EXPECTED));
            }
            args.set("expected", value);
            (void) editor.ok("component.expect", args);
            REQUIRE(args.set_pointer(std::format("/expected{}/Speed", prefix), 0.34));
            CHECK(editor.fail("component.expect", args) == protocol_error_code::INVALID_ARGS);
        };
        check("script", "/scripts/0/fields");
        check("script.scripts", "/0/fields");
        check("script.scripts[0]", "/fields");
        check("script.scripts[0].fields", "");

        for (const usize index : {1u, 2u}) {
            auto args = core::json::object({{"entity", guid}, {"path", "script"}});
            const auto read = editor.ok("component.get", args);
            args.set("expected", read.root()["value"]);
            REQUIRE(args.set_pointer(std::format("/expected/scripts/{}/fields/Speed", index), EXPECTED));
            CHECK(editor.fail("component.expect", args) == protocol_error_code::INVALID_ARGS);
            args.set("tolerance", 0.000001);
            (void) editor.ok("component.expect", args);
        }
    }

    TEST_CASE("component.get - a whole Script component is a struct even when the class is missing") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Player");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Missing"}}));
        const auto whole = editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
        CHECK(whole.root()["kind"].as_string() == "STRUCT");
        CHECK(whole.root()["value"]["scripts"].size() == 1);
        CHECK_FALSE(whole.root().contains("scriptKind"));
        const auto member = editor.ok("component.get", core::json::object({
          {"entity", guid}, {"path", "script.scripts[0].fields"}
        }));
        CHECK(member.root()["kind"].as_string() == "UNKNOWN");
    }

    TEST_CASE("script.list - fields report their named Inspector category only when present") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Follower"}}));
        auto type = follower_class();
        type.fields[1].meta = core::json::object({{"category", "Squad"}});
        set_known_script_classes(editor, {type});
        const auto list = editor.ok("script.list");
        const auto fields = list.root()["scripts"][0]["classes"][0]["fields"];
        REQUIRE(fields.size() == 2);
        for (const auto field : fields) {
            if (field["name"].as_string() == "Others") {
                CHECK(field["category"].as_string() == "Squad");
                CHECK(field["kind"].as_string() == "LIST");
            } else {
                CHECK(field["name"].as_string() == "Target");
                CHECK_FALSE(field.contains("category"));
            }
        }
    }

    TEST_CASE("component.get - known script field types agree with script.list without changing reflection kinds") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Follower"}}));
        set_known_script_classes(editor, {follower_class()});
        const auto list = editor.ok("script.list");
        const auto fields = list.root()["scripts"][0]["classes"][0]["fields"];
        REQUIRE(fields.size() == 2);
        const std::string guid = editor.create_entity("Scout");
        const u64 packed = editor.scene().find_guid(core::uuid::parse(guid).value()).to_u64();
        for (const std::string_view name : {"Game.Missing", "Game.Follower"}) {
            (void) editor.ok("script.attach", core::json::object({
              {"entity", guid}, {"className", name},
              {"fields", core::json::object({{"Target", packed}, {"Others", core::json::array({packed})}})},
            }));
        }
        const auto get = [&](std::string_view path) {
            return editor.ok("component.get", core::json::object({{"entity", guid}, {"path", path}}));
        };
        const auto target = get("script.scripts[1].fields.Target");
        CHECK(target.root()["kind"].as_string() == "UNKNOWN");
        CHECK(target.root()["scriptKind"].as_string() == "ENTITY");
        CHECK_FALSE(target.root().contains("elementKind"));
        const auto others = get("script.scripts[1].fields.Others");
        CHECK(others.root()["scriptKind"].as_string() == "LIST");
        CHECK(others.root()["elementKind"].as_string() == "ENTITY");
        for (const auto field : fields) {
            CHECK(field["kind"] == (field["name"].as_string() == "Target" ?
              target.root()["scriptKind"] : others.root()["scriptKind"]));
        }
        const auto indexed = get("script.scripts[1].fields.Others[0]");
        CHECK(indexed.root()["scriptKind"].as_string() == "ENTITY");
        CHECK(indexed.root()["value"].as_u64() == packed);
        CHECK_FALSE(indexed.root().contains("elementKind"));
        CHECK_FALSE(get("script.scripts[0].fields.Target").root().contains("scriptKind"));
        CHECK_FALSE(get("script.scripts[1].fields").root().contains("scriptKind"));
        CHECK_FALSE(get("transform.position").root().contains("scriptKind"));
        set_known_script_classes(editor, {});
        CHECK_FALSE(get("script.scripts[1].fields.Target").root().contains("scriptKind"));
    }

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
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS && defined(CONJURE_EDITOR_TEST_HAS_BINDINGS)
    TEST_CASE("script - the feature sample chain and platforms keep moving at thirty hours [dotnet]") {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor_options options = {};
        options.dotnetHost = true;
        editor_test::headless_editor editor(options);
        const auto entity = [&](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        const std::string root = editor.create_entity("DeepChain_0");
        const auto child = entity(editor.create_entity("DeepChain_1", root));
        const auto platform = entity(editor.create_entity("KinematicPlatform"));
        const auto lift = entity(editor.create_entity("Lift"));
        const auto player = entity(editor.create_entity("Player"));
        auto &world = editor.context().world();
        for (const auto body : {platform, lift}) {
            CONJURE_REQUIRE_OK(world.add<physics::box_collider>(body));
            CONJURE_REQUIRE_OK(world.add<physics::rigid_body>(body, {.motionType = physics::motion_type::KINEMATIC}));
        }
        CONJURE_REQUIRE_NOT_NULL(world.get<scene::local_transform>(player)).position.x = 10.0f;
        CONJURE_REQUIRE_OK(world.add<physics::character_controller>(player));
        editor.pump(1);

        // Load the sample's built assembly directly, as for the fixture's Conjure.TestScripts assembly.
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        runtime.set_load_check({});
        const auto assembly = std::filesystem::path(CONJURE_EDITOR_TEST_FEATURE_TEST_MANAGED) / "Game.dll";
        CONJURE_REQUIRE_OK(runtime.load_game_assembly(assembly));
        constexpr f64 START = 108000.0;
        const auto seed = core::json::object({{"_seconds", START}});
        const auto chain = runtime.add_script(entity(root), "Game.ChainWiggle", seed.root());
        const auto mover = runtime.add_script(platform, "Game.PlatformMover", seed.root());
        const auto ride = runtime.add_script(player, "Game.PlatformRide", core::json::object({}).root());
        REQUIRE(chain.is_valid());
        REQUIRE(mover.is_valid());
        REQUIRE(ride.is_valid());
        runtime.set_mode(scripting::script_mode::PLAY);

        constexpr f32 DT = 1.0f / 60.0f;
        runtime.run_phase(scripting::script_phase::UPDATE, DT);
        // Both periods divide thirty hours exactly. Compare the motion to the first tick of a fresh period.
        const auto chainFields = runtime.collect_entry_fields(chain);
        const auto moverFields = runtime.collect_entry_fields(mover);
        CONJURE_REQUIRE_OK(chainFields);
        CONJURE_REQUIRE_OK(moverFields);
        CHECK(std::abs(chainFields->root()["_seconds"].as_f64() - START - static_cast<f64>(DT)) < 1.0e-8);
        CHECK(std::abs(moverFields->root()["_seconds"].as_f64() - START - static_cast<f64>(DT)) < 1.0e-8);
        const auto rotation = CONJURE_REQUIRE_NOT_NULL(world.get<const scene::local_transform>(child)).rotation;
        const f64 angle = 0.15 * std::sin(1.0 + std::numbers::pi * static_cast<f64>(DT));
        CHECK(std::abs(static_cast<f64>(rotation.z) - std::sin(angle * 0.5)) < 1.0e-6);
        const f64 offset = 2.0 * std::sin(std::numbers::pi * static_cast<f64>(DT) * 0.5);
        CHECK(std::abs(moverFields->root()["_lastTarget"][0].as_f64() - offset) < 1.0e-6);

        // PlatformRide has no saved clock. Jump its script alone to 1/64 s before the lift turns.
        // At 144 Hz two real ticks fall short, but rounding both up to 1/128 s reverses it early.
        auto &simulation = CONJURE_REQUIRE_NOT_NULL(editor.context().physics());
        constexpr f32 TICK = 1.0f / 144.0f;
        const auto lift_speed = [&](f32 scriptDelta) {
            runtime.run_phase(scripting::script_phase::FIXED_UPDATE, scriptDelta);
            simulation.push_transforms(TICK);
            simulation.step(TICK);
            simulation.pull_transforms();
            simulation.collect_contact_events();
            return CONJURE_REQUIRE_NOT_NULL(world.get<const physics::rigid_body>(lift)).linearVelocity.y;
        };
        REQUIRE(lift_speed(108003.484375f) > 0.0f);
        REQUIRE(lift_speed(TICK) > 0.0f);
        CHECK(lift_speed(TICK) > 0.0f);
        CHECK(lift_speed(TICK) < 0.0f);
        runtime.set_mode(scripting::script_mode::EDIT);
    }
#endif

    TEST_CASE("script.list - the sample's sources and its assembly name the same scripts [dotnet]"
      * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        editor_test::headless_editor editor(editor_test::dotnet_test_scripts_options());
        const std::filesystem::path scripts = scripts_folder(editor);
        std::filesystem::create_directories(scripts);
        for (const auto &entry : std::filesystem::directory_iterator(CONJURE_EDITOR_TEST_FEATURE_TEST_SCRIPTS)) {
            if (entry.path().extension() == ".cs") {
                std::filesystem::copy_file(entry.path(), scripts / entry.path().filename());
            }
        }
        scan_assets(editor);
        const std::filesystem::path assembly =
          std::filesystem::path(CONJURE_EDITOR_TEST_FEATURE_TEST_MANAGED) / "Game.dll";
        editor_test::write_script_build(editor.project_directory(), "", "Debug", assembly);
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
        (void) editor.ok("script.reload");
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
    TEST_CASE("regression - code sweep F193 script.compile in a project folder too long for the build says so and "
      "names no SDK") {
        // Two lengths at which dotnet could still start in the project's folder, but not write below it: at the first
        // the path of Game.csproj is past MSBuild's limit too, which it names only in output that is no diagnostic.
        usize length = 0;
        SUBCASE("the longest folder a tool starts in") {
            length = core::MAX_WINDOWS_WORKING_DIRECTORY - 4;
        }
        SUBCASE("a folder whose Game.csproj is within MSBuild's limit") {
            length = 242;
        }
        editor_test::headless_editor_options options = {};
        options.projectFolder = [length](const testing::temp_directory &directory) {
            return folder_of_length(directory, length);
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
            const std::string named = std::format(
              "The folder .conjure/scripts/obj of this project is {} characters long",
              length + std::string_view("/.conjure/scripts/obj").size()
            );
            CHECK(response.errorMessage.find(named) != std::string::npos);
            CHECK(response.errorMessage.find("Move the project to a shorter path") != std::string::npos);
        } else {
            CHECK(namesSdk);    // no such limit: the dotnet of these cases is not there
        }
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
    TEST_CASE("regression - code sweep OWN-INSTALL script.compile builds and asks dotnet for its SDK in the "
      "project's folder") {
        // dotnet picks its SDK through the global.json in or above the directory it runs in. The build used to run in
        // the editor's current directory and the probe in the scripts' folder, so the probe could find an SDK the
        // failed build could not use and the reply was a COMPILE_FAILED without diagnostics. The fake dotnet fails the
        // build without a diagnostic and answers --version with its current directory, which the message quotes.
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
        CHECK(std::filesystem::equivalent(probed, editor.project_directory(), error));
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
    TEST_CASE("script.compile - old projects load their packages in Play [dotnet][slow]" * doctest::timeout(900)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE(editor_test::dotnet_available());
        bool explicitFalse = false;
        SUBCASE("the property is absent") {}
        SUBCASE("the project explicitly disables dynamic loading") {
            explicitFalse = true;
        }
        editor_test::headless_editor_options options = {};
        options.dotnetHost = true;
        editor_test::headless_editor editor(options);
        editor.context().set_dotnet_executable("dotnet");
        const auto original = testing::game_with_package(
          editor.project_directory(), engine::game_project_text("assets"), explicitFalse, "dotnet", write_file
        );
        const auto built = editor.send("script.compile");
        REQUIRE_MESSAGE(built.ok, built.errorMessage << " " << built.errorDetails.to_string());
        REQUIRE(std::filesystem::is_regular_file(built_game(editor, "Debug").parent_path() / "Conjure.Tests.Bell.dll"));
        CHECK(editor_test::read_text_file(game_project(editor)) == original);
        (void) editor.ok("script.reload");
        const auto owner = editor.create_entity("Before");
        const auto target = core::json::object({{"entity", owner}});
        (void) editor.ok("script.attach", core::json::object({{"entity", owner}, {"className", "Game.Ringer"}}));
        (void) editor.ok("play.start", core::json::object({{"requireScripts", true}}));
        CHECK(editor.ok("entity.get", target).root()["name"].as_string() == "From the package");
        (void) editor.ok("play.stop");
    }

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
        // The build used to get ConjureManagedDir=managed, which MSBuild resolved against the project's folder,
        // and so answered COMPILE_FAILED whatever the scripts said.
        REQUIRE_MESSAGE(response.ok, response.errorMessage << " " << response.errorDetails.to_string());
        CHECK(response.result.root()["succeeded"].as_bool(false));
        CHECK(response.result.root()["errors"].as_i64(-1) == 0);
        CHECK(response.result.root()["exitCode"].as_i64(-1) == 0);
        CHECK(response.result.root()["diagnostics"].is_array());
        // Where script.reload looks for it, whatever the environment says: under a Visual Studio developer
        // prompt (which CTest runs in when tools/build.py starts it) Platform=x64 is set, and MSBuild left to
        // itself then writes bin/x64/Debug/Game.dll.
        const std::filesystem::path output = editor.project_directory() / ".conjure" / "scripts" / "bin";
        CHECK(std::filesystem::is_regular_file(output / "Debug" / "Game.dll"));
        CHECK_FALSE(std::filesystem::exists(output / "x64", probe));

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
        const std::filesystem::path project = game_project(editor);
        const std::string old = moved_pre_ui_project();
        REQUIRE(old.find("Include=\"Conjure.Ui\"") == std::string::npos);
        write_file(project, old);
        write_file(scripts_folder(editor) / "Mover.cs", "class Mover { }");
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
        const std::filesystem::path scripts = scripts_folder(editor);
        write_file(game_project(editor), moved_pre_ui_project());
        write_file(
          scripts / "PreUiProbe.cs",
          editor_test::read_text_file(testing::repo_asset("legacy/pre_ui_scripts/PreUiProbe.cs"))
        );

        const protocol_response response = editor.send("script.compile");
        REQUIRE_MESSAGE(response.ok, response.errorMessage << " " << response.errorDetails.to_string());
        CHECK(response.result.root()["succeeded"].as_bool(false));
        CHECK(response.result.root()["errors"].as_i64(-1) == 0);
        CHECK(std::filesystem::is_regular_file(
          built_game(editor, "Debug")
        ));
        CHECK(editor_test::read_text_file(game_project(editor)).find("<Reference Include=\"Conjure.Ui\">") !=
              std::string::npos);
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.attach - a missing or switched-off script retains its class and values") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Cart");
        const auto args = core::json::object({
          {"entity", guid}, {"className", "Game.Mover"}, {"fields", core::json::object({{"Speed", 9}})},
        });
        (void) editor.ok("script.attach", args);
        SUBCASE("missing") {}
        SUBCASE("off") {
            (void) editor.ok("component.set_enabled", core::json::object({
              {"entity", guid}, {"type", "script"}, {"script", 0}, {"enabled", false},
            }));
        }
        const auto before = editor_test::capture_snapshot(editor);
        const auto steps = editor.context().undo().size();
        const auto revision = editor.context().revision();
        const auto answer = editor.send("script.attach", core::json::object({
          {"entity", guid}, {"className", "Game.Mover"}, {"fields", core::json::object({{"Speed", 3}})},
        }));
        CHECK_FALSE(answer.ok);
        CHECK(answer.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(answer.errorMessage.find("'Cart' already has the script 'Mover'.") != std::string::npos);
        CHECK(editor_test::capture_snapshot(editor) == before);
        CHECK(editor.context().undo().size() == steps);
        CHECK(editor.context().revision() == revision);
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Other.Mover"}}));
    }

    TEST_CASE("component edits - an authored script list cannot repeat a class by hash or name") {
        editor_test::headless_editor editor = {};
        const auto guid = editor.create_entity("Cart");
        const auto list = core::json::array({
          core::json::object({{"class", "Game.Mover"}, {"enabled", false}}),
          core::json::object({{"hash", scripting::script_name_hash("Game.Mover")}}),
        });
        std::string command = "component.add";
        auto args = core::json::object({
          {"entity", guid}, {"type", "script"}, {"value", core::json::object({{"scripts", list}})},
        });
        SUBCASE("create a component") {}
        SUBCASE("replace an existing list") {
            (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Timer"}}));
            auto write = core::json::object({{"entity", guid}, {"path", "script.scripts"}, {"value", list}});
            SUBCASE("directly") {
                command = "component.set";
                args = std::move(write);
            }
            SUBCASE("in a batch") {
                command = "component.set_many";
                args = core::json::object({{"sets", core::json::array({write})}});
            }
        }
        const auto before = editor_test::capture_snapshot(editor);
        const auto steps = editor.context().undo().size();
        const auto answer = editor.send(command, args);
        CHECK_FALSE(answer.ok);
        CHECK(answer.errorMessage.find("'Cart' already has the script 'Mover'.") != std::string::npos);
        CHECK(editor_test::capture_snapshot(editor) == before);
        CHECK(editor.context().undo().size() == steps);
    }

    TEST_CASE("script.relink - a collision on the last object refuses the whole edit before Locate imports") {
        editor_test::headless_editor editor = {};
        const auto first = editor.create_entity("One");
        const auto last = editor.create_entity("Cart");
        for (const auto &guid : {first, last}) {
            (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Old"}}));
        }
        (void) editor.ok("script.attach", core::json::object({{"entity", last}, {"className", "Game.New"}}));
        const auto outside = editor.project_directory() / "outside" / "New.cs";
        const auto target = scripts_folder(editor) / "New.cs";
        write_file(outside, "namespace Game; class New : Conjure.ScriptBehaviour {}");
        const auto before = editor_test::capture_snapshot(editor);
        const auto steps = editor.context().undo().size();
        const auto revision = editor.context().revision();
        constexpr std::string_view REASON = "'Cart' already has the script 'New'.";
        SUBCASE("Relink") {
            const auto answer = editor.send("script.relink", core::json::object({
              {"from", "Game.Old"}, {"to", "Game.New"},
            }));
            CHECK_FALSE(answer.ok);
            CHECK(answer.errorMessage.find(REASON) != std::string::npos);
        }
        SUBCASE("Locate") {
            const auto result = support::locate_script(
              editor.context(), scripting::script_name_hash("Game.Old"), "Game.Old", "Game.New", outside, target
            );
            REQUIRE_FALSE(result.has_value());
            CHECK(result.get_error().message().find(REASON) != std::string::npos);
            CHECK_FALSE(std::filesystem::exists(target));
            CHECK_FALSE(std::filesystem::exists(scripts_folder(editor) / "New.cs.meta"));
        }
        CHECK(editor_test::capture_snapshot(editor) == before);
        CHECK(editor.context().undo().size() == steps);
        CHECK(editor.context().revision() == revision);
    }

    TEST_CASE("script.relink - five separate matches still change together") {
        editor_test::headless_editor editor = {};
        for (usize index = 0; index < 5; ++index) {
            const auto guid = editor.create_entity(std::format("Cart {}", index));
            (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Old"}}));
        }
        const auto before = editor_test::capture_snapshot(editor);
        const auto steps = editor.context().undo().size();
        const auto answer = editor.ok("script.relink", core::json::object({{"from", "Game.Old"}, {"to", "Game.New"}}));
        CHECK(answer.root()["changed"].as_u64() == 5);
        CHECK(answer.root()["entities"].as_u64() == 5);
        CHECK(editor.context().undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK(editor_test::capture_snapshot(editor) == before);
    }

    TEST_CASE("script.relink - every matching entry on four objects keeps its values and takes one Undo") {
        editor_test::headless_editor editor = {};
        std::vector<std::string> objects = {};
        for (usize index = 0; index < 4; ++index) {
            const std::string guid = editor.create_entity(
              std::format("Object {}", index),
              objects.empty() ? std::string() : objects.front()
            );
            objects.push_back(guid);
            (void) editor.ok("script.attach", core::json::object({
              {"entity", guid}, {"className", "Game.Swing"},
              {"fields", core::json::object({{"Angle", 11 + index}, {"Target", 0}})},
              {"entityRefs", core::json::array({core::json::object({{"pointer", "/Target"}, {"guid", objects[0]}})})},
            }));
        }
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", objects.back()}, {"enabled", false}}));
        for (const std::string_view name : {"Game.Other", "Game.Idle"}) {
            (void) editor.ok("script.attach", core::json::object({{"entity", objects.front()}, {"className", name}}));
        }
        const auto before = editor_test::capture_snapshot(editor);
        const usize steps = editor.context().undo().size();
        const auto answer = editor.ok(
          "script.relink",
          core::json::object({{"from", "Game.Swing"}, {"to", "Game.Swinger"}})
        );
        CHECK(answer.root()["changed"].as_u64() == 4);
        CHECK(answer.root()["entities"].as_u64() == 4);
        CHECK(answer.root()["message"].as_string() == "Game.Swing is now Game.Swinger on 4 objects.");
        CHECK(editor.context().undo().size() == steps + 1);
        const u64 target = editor.scene().find_guid(core::uuid::parse(objects.front()).value()).to_u64();
        for (usize index = 0; index < objects.size(); ++index) {
            const auto value = editor.ok("component.get", core::json::object({
              {"entity", objects[index]}, {"path", "script"},
            }));
            const core::json::value scripts = value.root()["value"]["scripts"];
            REQUIRE(scripts.size() == (index == 0 ? 3U : 1U));
            const std::string_view expected[] = {"Game.Swinger", "Game.Other", "Game.Idle"};
            usize slot = 0;
            for (const core::json::value entry : scripts) {
                CHECK(entry["class"].as_string() == expected[slot]);
                CHECK(entry["hash"].as_u64() == scripting::script_name_hash(expected[slot]));
                ++slot;
            }
            CHECK(scripts[0]["fields"]["Angle"].as_u64() == 11 + index);
            CHECK(scripts[0]["fields"]["Target"].as_u64() == target);
            CHECK(scripts[0]["entityFields"][0].as_string() == "Target");
        }
        const auto after = editor_test::capture_snapshot(editor);
        (void) editor.ok("history.undo");
        CHECK(editor_test::capture_snapshot(editor) == before);
        (void) editor.ok("history.redo");
        CHECK(editor_test::capture_snapshot(editor) == after);
    }

    TEST_CASE("script.relink - identical names and absent classes change nothing and Play refuses the command") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Object");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Swing"}}));
        (void) editor.ok("scene.save");
        const usize steps = editor.context().undo().size();
        const u64 revision = editor.context().revision();
        for (const std::string_view from : {"Game.Swing", "Game.Absent"}) {
            const auto answer = editor.ok("script.relink", core::json::object({{"from", from}, {"to", "Game.Swing"}}));
            CHECK(answer.root()["changed"].as_u64(99) == 0);
            CHECK(answer.root()["entities"].as_u64(99) == 0);
            CHECK(answer.root()["message"].as_string().find(from) != std::string_view::npos);
            CHECK(answer.root()["revision"].as_u64() == revision);
            CHECK(editor.context().revision() == revision);
            CHECK(editor.context().undo().size() == steps);
            CHECK_FALSE(editor.context().scene_dirty());
        }
        CHECK(editor.fail("script.relink", core::json::object({{"from", "Game.Swing"}, {"to", ""}})) ==
          protocol_error_code::INVALID_ARGS);
        (void) editor.ok("play.start");
        CHECK(editor.fail("script.relink", core::json::object({{"from", "Game.Swing"}, {"to", "Game.New"}})) ==
          protocol_error_code::WRONG_PLAY_STATE);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("prefab.apply - a local script becomes overrides when the prefab gains its class") {
        editor_test::headless_editor editor = {};
        const auto source = editor.create_entity("Cart");
        usize slot = 0;
        SUBCASE("the copy added the whole script component") {}
        SUBCASE("the copy added one class beside another") {
            (void) editor.ok("script.attach", core::json::object({{"entity", source}, {"className", "Game.Horn"}}));
            slot = 1;
        }
        const auto made = editor.ok("prefab.create", core::json::object({{"entity", source}, {"path", "cart"}}));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", made.root()["uuid"]}}));
        const std::string copy(placed.root()["guids"][0].as_string());
        (void) editor.ok("script.attach", core::json::object({
          {"entity", copy}, {"className", "Game.Motor"}, {"fields", core::json::object({{"Speed", 7}, {"Peer", 0}})},
          {"entityRefs", core::json::array({core::json::object({{"pointer", "/Peer"}, {"guid", source}})})},
        }));
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", copy}, {"type", "script"}, {"script", slot}, {"enabled", false},
        }));
        (void) editor.ok("script.attach", core::json::object({
          {"entity", source}, {"className", "Game.Motor"},
          {"fields", core::json::object({{"Speed", 3}, {"Range", 8}})},
        }));
        const auto check = [&](bool inherited, i32 speed = 7) {
            const auto got = editor.ok("component.get", core::json::object({{"entity", copy}, {"path", "script"}}));
            const auto scripts = got.root()["value"]["scripts"];
            REQUIRE(scripts.size() == slot + 1);
            const auto motor = scripts[slot];
            CHECK(motor["class"].as_string() == "Game.Motor");
            CHECK_FALSE(motor["enabled"].as_bool(true));
            CHECK(motor["fields"]["Speed"].as_i64() == speed);
            const auto peer = editor.scene().find_guid(core::uuid::parse(source).value());
            CHECK(motor["fields"]["Peer"].as_u64() == peer.to_u64());
            CHECK(motor["entityFields"][0].as_string() == "Peer");
            CHECK(motor["fields"]["Range"].as_i64(-1) == (inherited ? 8 : -1));
        };
        check(false);
        const usize steps = editor.context().undo().size();
        (void) editor.ok("prefab.apply", core::json::object({{"entity", source}}));
        CHECK(editor.context().undo().size() == steps + 1);
        check(true);
        (void) editor.ok("history.undo");
        check(false);
        (void) editor.ok("history.redo");
        check(true);

        // The scene must still describe the copy's own addition. A live value alone would pass even if the
        // next save turned it into an edit of a script that Undo is about to take out of the prefab.
        const auto saved_edit = [&]() {
            std::shared_ptr<const scene::scene_text> written = {};
            CONJURE_REQUIRE_OK(editor.context().write_scene(&written));
            REQUIRE(written != nullptr);
            const scene::prefab_path path{{core::uuid::parse(copy).value()}};
            const auto &changes = written->file.changes;
            const auto found = std::ranges::find(changes, path, &scene::file_change::part);
            REQUIRE(found != changes.end());
            return core::json::document::from_value(found->components.root()["conjure.scripting.script_component"]);
        };
        const auto check_addition = [&](i32 speed) {
            const auto change = saved_edit();
            const auto own = slot == 0 ? change.root()["add"]["scripts"][0] : change.root()["list"][0]["add"];
            REQUIRE(own["class"].as_string() == "Game.Motor");
            CHECK(own["fields"]["Speed"].as_i64() == speed);
            CHECK_FALSE(own["fields"].contains("Range"));
            CHECK_FALSE(own["enabled"].as_bool(true));
            CHECK(own["fields"].contains("Peer"));
            CHECK(own["entityFields"][0].as_string() == "Peer");
        };
        check_addition(7);
        (void) editor.ok("component.set", core::json::object({
          {"entity", copy}, {"path", std::format("script.scripts[{}].fields.Speed", slot)}, {"value", 12},
        }));
        check(true, 12);
        check_addition(12);
        (void) editor.ok("history.undo");
        check(true);
        (void) editor.ok("history.undo");
        check(false);
        (void) editor.ok("history.redo");
        check(true);
        (void) editor.ok("history.redo");
        check(true, 12);
        check_addition(12);

        // Back at the original local Speed, Revert uses the prefab. Undo Revert, then Undo Apply.
        (void) editor.ok("history.undo");
        check(true);
        (void) editor.ok("prefab.revert", core::json::object({{"entity", copy}}));
        const auto reverted = editor.ok("component.get", core::json::object({{"entity", copy}, {"path", "script"}}));
        const auto scripts = reverted.root()["value"]["scripts"];
        REQUIRE(scripts.size() == slot + 1);
        CHECK(scripts[slot]["class"].as_string() == "Game.Motor");
        CHECK(scripts[slot]["fields"]["Speed"].as_i64() == 3);
        CHECK(scripts[slot]["fields"]["Range"].as_i64() == 8);
        (void) editor.ok("history.undo");
        check(true);
        (void) editor.ok("history.undo");
        check(false);
        (void) editor.ok("history.redo");
        check(true);
        if (slot == 1) {
            // Deliberately removing Motor while Horn remains must still suppress the inherited Motor.
            const auto before = editor.ok("component.get", core::json::object({{"entity", copy}, {"path", "script"}}));
            (void) editor.ok("component.set", core::json::object({
              {"entity", copy}, {"path", "script.scripts"},
              {"value", core::json::array({before.root()["value"]["scripts"][0]})},
            }));
            const auto removal = saved_edit();
            REQUIRE(removal.root()["list"].size() == 1);
            CHECK(removal.root()["list"][0]["removed"].as_bool());
            (void) editor.ok("history.undo");
            check(true);
        }
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        check(true);
    }

    TEST_CASE("script.relink - a prefab instance changes only in this scene") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Object");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Swing"}}));
        (void) editor.ok("prefab.create", core::json::object({{"entity", guid}, {"path", "swing"}}));
        const auto instance = editor.scene().find_guid(core::uuid::parse(guid).value());
        const auto changes = [&]() {
            const auto diff = scene::prefab::diff(editor.scene(), instance);
            CONJURE_REQUIRE_OK(diff);
            return diff->entries.size();
        };
        CHECK(changes() == 0);
        (void) editor.ok("script.relink", core::json::object({{"from", "Game.Swing"}, {"to", "Game.Swinger"}}));
        CHECK(changes() == 1);
        (void) editor.ok("history.undo");
        CHECK(changes() == 0);
    }

    TEST_CASE("locate_script - importing and relinking are one undoable edit and the original is left alone") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Object");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid}, {"className", "Game.Swing"}, {"fields", core::json::object({{"Angle", 14}})},
        }));
        const auto source = editor.project_directory() / "outside" / "Swing.cs";
        const auto target = editor.project_directory() / "assets" / "enemies" / "Swing.cs";
        const auto meta = target.parent_path() / "Swing.cs.meta";
        constexpr std::string_view SOURCE = "namespace Game; class Swinger : Conjure.ScriptBehaviour {}";
        write_file(source, SOURCE);
        const auto script = [&]() {
            const auto value = editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
            return core::json::document::from_value(value.root()["value"]["scripts"][0]);
        };
        const usize steps = editor.context().undo().size();
        const editor_test::info_log_scope infoLines = {};
        const testing::log_capture logs = {};
        CONJURE_REQUIRE_OK(support::locate_script(
          editor.context(), scripting::script_name_hash("Game.Swing"), "Game.Swing", "Game.Swinger", source, target
        ));
        CHECK(logs.contains(core::log_level::INFO, "Game.Swing is now Game.Swinger on 1 object."));
        CHECK(editor.context().undo().size() == steps + 1);
        CHECK(editor_test::read_text_file(source) == SOURCE);
        CHECK(editor_test::read_text_file(target) == SOURCE);
        CHECK(script().root()["class"].as_string() == "Game.Swinger");
        CHECK(script().root()["fields"]["Angle"].as_u64() == 14);
        REQUIRE(std::filesystem::is_regular_file(meta));
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto id = database.find_by_path("assets://enemies/Swing.cs");
        REQUIRE(id.has_value());
        CHECK(database.status_of(*id) == PRESENT_SCRIPT);
        SUBCASE("an unchanged copy goes away and redo brings the same asset back") {
            (void) editor.ok("history.undo");
            CHECK_FALSE(std::filesystem::exists(target));
            CHECK_FALSE(std::filesystem::exists(meta));
            CHECK(editor_test::read_text_file(source) == SOURCE);
            CHECK(script().root()["class"].as_string() == "Game.Swing");
            CHECK(script().root()["fields"]["Angle"].as_u64() == 14);
            write_file(source, "// edited outside");
            (void) editor.ok("history.redo");
            CHECK(editor_test::read_text_file(target) == SOURCE);
            CHECK(editor_test::read_text_file(source) == "// edited outside");
            CHECK(database.find_by_path("assets://enemies/Swing.cs") == id);
            CHECK(script().root()["class"].as_string() == "Game.Swinger");
        }
        SUBCASE("an IDE edit to the copy is kept") {
            write_file(target, "// edited copy");
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(target) == "// edited copy");
            CHECK(logs.contains(core::log_level::WARN, "Swing.cs"));
        }
    }

    TEST_CASE("locate_script - Undo and Redo keep a restored child's new id in the script fields") {
        editor_test::headless_editor editor = {};
        const std::string original = editor.create_entity("Door");
        const std::string child = editor.create_entity("Handle", original);
        (void) editor.ok("script.attach", core::json::object({
          {"entity", original}, {"className", "Game.Swing"},
          {"fields", core::json::object({{"Target", 0}})},
          {"entityRefs", core::json::array({core::json::object({{"pointer", "/Target"}, {"guid", child}})})},
        }));
        // A duplicate, like a placed prefab, is recreated by entity.restore on Redo.
        const auto placed = editor.ok("entity.duplicate", core::json::object({{"entity", original}}));
        const std::string copy(placed.root()["guids"][0].as_string());
        const auto info = editor.ok("entity.get", core::json::object({{"entity", copy}}));
        REQUIRE(info.root()["children"].size() == 1);
        const auto parsed = core::uuid::parse(info.root()["children"][0].as_string());
        REQUIRE(parsed.has_value());
        const auto target = [&]() {
            const ecs::entity handle = editor.scene().find_guid(parsed.value());
            REQUIRE(handle != ecs::NULL_ENTITY);
            return handle.to_u64();
        };
        const auto check = [&](std::string_view type) {
            const auto value = editor.ok("component.get", core::json::object({{"entity", copy}, {"path", "script"}}));
            const core::json::value entry = value.root()["value"]["scripts"][0];
            CHECK(entry["class"].as_string() == type);
            CHECK(entry["hash"].as_u64() == scripting::script_name_hash(type));
            CHECK(entry["entityFields"][0].as_string() == "Target");
            CHECK(entry["fields"]["Target"].as_u64() == target());
        };
        const u64 oldId = target();
        check("Game.Swing");
        CONJURE_REQUIRE_OK(support::locate_script(
          editor.context(), scripting::script_name_hash("Game.Swing"), "Game.Swing", "Game.Swinger"
        ));
        check("Game.Swinger");
        SUBCASE("Undo after deleting and restoring the object") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", copy}}));
            (void) editor.ok("history.undo");
            REQUIRE(target() != oldId);
            check("Game.Swinger");
            (void) editor.ok("history.undo");
            check("Game.Swing");
        }
        SUBCASE("Redo after redoing the placement") {
            (void) editor.ok("history.undo");
            (void) editor.ok("history.undo");
            (void) editor.ok("history.redo");
            REQUIRE(target() != oldId);
            check("Game.Swing");
            (void) editor.ok("history.redo");
            check("Game.Swinger");
        }
    }

    TEST_CASE("locate_script - the same class uses the old sidecar and Undo gives it back") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Object");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Swing"}}));
        constexpr std::string_view SOURCE = "namespace Game; class Swing : Conjure.ScriptBehaviour {}";
        const auto source = editor.project_directory() / "outside" / "Swing.cs";
        const auto target = scripts_folder(editor) / "Swing.cs";
        const auto meta = scripts_folder(editor) / "Swing.cs.meta";
        write_file(source, SOURCE);
        (void) editor.ok("script.write", editor_test::script_write_args("Swing.cs", SOURCE));
        const std::string sidecar = editor_test::read_text_file(meta);
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto id = database.find_by_path("assets://scripts/Swing.cs");
        REQUIRE(id.has_value());
        REQUIRE(std::filesystem::remove(target));
        scan_assets(editor);
        (void) editor.ok("scene.save");
        const usize steps = editor.context().undo().size();
        CONJURE_REQUIRE_OK(support::locate_script(
          editor.context(), scripting::script_name_hash("Game.Swing"), "Game.Swing", "Game.Swing", source, target
        ));
        CHECK(editor.context().undo().size() == steps + 1);
        CHECK_FALSE(editor.context().scene_dirty());
        CHECK(database.find_by_path("assets://scripts/Swing.cs") == id);
        CHECK(database.status_of(*id) == PRESENT_SCRIPT);
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(target));
        CHECK(editor_test::read_text_file(meta) == sidecar);
        CHECK(editor_test::read_text_file(source) == SOURCE);
    }

    TEST_CASE("locate_script - conflicts and a changed selection refuse the copy before editing the scene") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Object");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Swing"}}));
        const auto source = editor.project_directory() / "outside" / "Swing.cs";
        const auto target = scripts_folder(editor) / "Swing.cs";
        constexpr std::string_view SOURCE = "namespace Game; class Swinger : Conjure.ScriptBehaviour {}";
        write_file(source, SOURCE);
        std::string reason = "";
        SUBCASE("an occupied path") {
            write_file(target, "// mine");
            reason = "Swing.cs";
        }
        SUBCASE("a class declared elsewhere since the question opened, before the next scan") {
            write_file(scripts_folder(editor) / "Elsewhere.cs", SOURCE);
            reason = "Elsewhere.cs";
        }
        SUBCASE("another class in the chosen file would collide with a project class") {
            write_file(source, std::string(SOURCE) + " partial class Helper {}");
            write_file(scripts_folder(editor) / "Tools.cs", "namespace Game; class Helper {}");
            reason = "Tools.cs";
        }
        SUBCASE("an ordinary class would collide with an existing partial declaration") {
            write_file(source, std::string(SOURCE) + " class Helper {}");
            write_file(scripts_folder(editor) / "Tools.cs", "namespace Game; partial class Helper {}");
            reason = "Game.Helper";
        }
        SUBCASE("the class was renamed outside") {
            write_file(source, "class Different : Conjure.ScriptBehaviour {}");
            reason = "Game.Swinger";
        }
        const bool occupied = std::filesystem::exists(target);
        const auto before = editor_test::capture_snapshot(editor);
        const usize steps = editor.context().undo().size();
        const auto result = support::locate_script(
          editor.context(), scripting::script_name_hash("Game.Swing"), "Game.Swing", "Game.Swinger", source, target
        );
        REQUIRE_FALSE(result.has_value());
        CHECK(result.get_error().message().find(reason) != std::string::npos);
        CHECK(editor_test::capture_snapshot(editor) == before);
        CHECK(editor.context().undo().size() == steps);
        CHECK(std::filesystem::exists(target) == occupied);
    }

    TEST_CASE("locate_script - file-local classes and parts of a partial class can share names") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Object");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Swing"}}));
        const auto source = editor.project_directory() / "outside" / "Swing.cs";
        const auto target = scripts_folder(editor) / "Swing.cs";
        constexpr std::string_view SOURCE =
          "namespace Game; class Swinger : Conjure.ScriptBehaviour {} partial class Shared {} "
          "file class Helper {} class Other {}";
        write_file(source, SOURCE);
        write_file(
          scripts_folder(editor) / "Tools.cs",
          "namespace Game; partial class Shared {} class Helper {} file class Other {} file class Swing {}"
        );
        CONJURE_REQUIRE_OK(support::locate_script(
          editor.context(), scripting::script_name_hash("Game.Swing"), "Game.Swing", "Game.Swinger", source, target
        ));
        CHECK(editor_test::read_text_file(target) == SOURCE);
    }

    TEST_CASE("locate_script - a class restored while choosing a replacement keeps its entries") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Object");
        const u64 hash = scripting::script_name_hash("Game.Swing");
        (void) editor.ok("script.attach", core::json::object({{"entity", guid}, {"className", "Game.Swing"}}));
        const auto target = scripts_folder(editor) / "Swinger.cs";
        constexpr std::string_view SOURCE = "namespace Game; class Swinger : Conjure.ScriptBehaviour {}";
        std::filesystem::path source = {};
        SUBCASE("copying from outside") {
            source = editor.project_directory() / "outside" / "Swinger.cs";
            write_file(source, SOURCE);
        }
        SUBCASE("selecting from the project") {
            write_file(target, SOURCE);
        }
        write_file(scripts_folder(editor) / "Restored.cs", "namespace Game; class Swing : Conjure.ScriptBehaviour {}");
        const auto before = editor_test::capture_snapshot(editor);
        const usize steps = editor.context().undo().size();
        const auto result = support::locate_script(
          editor.context(), hash, "Game.Swing", "Game.Swinger", source, target
        );
        CONJURE_CHECK_ERROR(result, protocol_error_code::STALE_STATE);
        CHECK(editor_test::capture_snapshot(editor) == before);
        CHECK(std::filesystem::exists(target) == source.empty());
        CHECK(editor.context().undo().size() == steps);
        CONJURE_REQUIRE_OK(support::locate_script(editor.context(), hash, "Game.Swing", "Game.Swing"));
        CHECK(editor.context().undo().size() == steps);
    }

    TEST_CASE("locate_script - a hash alone can be repaired and one Undo restores the unknown entry") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Object");
        constexpr u64 OLD_HASH = 1701;
        const auto unknown = core::json::object({{"hash", OLD_HASH}, {"fields", core::json::object({{"Angle", 12}})}});
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid}, {"type", "script"},
          {"value", core::json::object({{"scripts", core::json::array({unknown})}})},
        }));
        const auto before = editor_test::capture_snapshot(editor);
        CONJURE_REQUIRE_OK(support::locate_script(editor.context(), OLD_HASH, {}, "Game.Swing"));
        const auto value = editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
        CHECK(value.root()["value"]["scripts"][0]["class"].as_string() == "Game.Swing");
        CHECK(value.root()["value"]["scripts"][0]["fields"]["Angle"].as_u64() == 12);
        (void) editor.ok("history.undo");
        CHECK(editor_test::capture_snapshot(editor) == before);
    }

    TEST_CASE("locate_script - a relink too large for history takes the import back") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Object");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", guid}, {"className", "Game.Swing"},
          {"fields", core::json::object({{"Notes", std::string(32 * KIB, 'x')}})},
        }));
        // A relink records only class names and hashes. Make those writes alone exceed the same budget.
        for (usize index = 0; index < 32; ++index) {
            const std::string other = editor.create_entity(std::format("Another {}", index));
            (void) editor.ok("script.attach", core::json::object({{"entity", other}, {"className", "Game.Swing"}}));
        }
        (void) editor.ok("scene.save");
        const auto source = editor.project_directory() / "outside" / "Swing.cs";
        const auto target = scripts_folder(editor) / "Swing.cs";
        write_file(source, "namespace Game; class Swinger : Conjure.ScriptBehaviour {}");
        const auto before = editor_test::capture_snapshot(editor);
        editor.context().undo().set_byte_budget(8 * KIB);
        const usize steps = editor.context().undo().size();
        const auto result = support::locate_script(
          editor.context(), scripting::script_name_hash("Game.Swing"), "Game.Swing", "Game.Swinger", source, target
        );
        CONJURE_CHECK_ERROR(result, protocol_error_code::UNDO_TOO_LARGE);
        CHECK(editor_test::capture_snapshot(editor) == before);
        CHECK(editor.context().undo().size() == steps);
        CHECK_FALSE(editor.context().scene_dirty());
    }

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
    TEST_CASE("regression - #439 undo of delete saves the restored script target even after an intervening save") {
        editor_test::headless_editor editor = {};
        set_known_script_classes(editor, {follower_class()});
        const std::string holder = editor.create_entity("Holder");
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Target", parent);
        const auto packed = [&](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value()).to_u64();
        };
        const u64 old = packed(child);
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder},
          {"className", "Game.Follower"},
          {"fields", core::json::object({
            {"Target", old}, {"Others", core::json::array({old, packed(parent), packed(holder)})},
          })},
        }));
        const auto check = [&]() {
            const auto script =
              editor.ok("component.get", core::json::object({{"entity", holder}, {"path", "script"}}));
            const auto fields = script.root()["value"]["scripts"][0]["fields"];
            REQUIRE(packed(child) != ecs::NULL_ENTITY.to_u64());
            CHECK(fields["Target"].as_u64() == packed(child));
            CHECK(fields["Others"][0].as_u64() == packed(child));
            CHECK(fields["Others"][1].as_u64() == packed(parent));
            CHECK(fields["Others"][2].as_u64() == packed(holder));
        };
        (void) editor.ok("entity.destroy", core::json::object({{"entity", parent}}));
        (void) editor.ok("scene.save");
        (void) editor.ok("history.undo");
        REQUIRE(packed(child) != old);
        check();
        const u64 first = packed(child);
        (void) editor.ok("history.redo");
        (void) editor.ok("history.undo");
        REQUIRE(packed(child) != first);
        check();
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        check();
    }

    TEST_CASE("entity.create_many - every copy's script keeps its links to an object outside the copies") {
        editor_test::headless_editor editor = {};
        set_known_script_classes(editor, {follower_class()});
        const std::string target = editor.create_entity("Target");
        const u64 outside = editor.scene().find_guid(core::uuid::parse(target).value()).to_u64();
        const std::string holder = editor.create_entity("Holder");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder},
          {"className", "Game.Follower"},
          {"fields", core::json::object({{"Target", outside}, {"Others", core::json::array({outside})}})},
        }));
        const auto script = editor.ok("component.get", core::json::object({{"entity", holder}, {"path", "script"}}));
        const auto made = editor.ok("entity.create_many", core::json::object({
          {"count", 2}, {"components", core::json::object({{"script", script.root()["value"]}})},
        }));
        REQUIRE(made.root()["guids"].size() == 2);
        for (const core::json::value guid : made.root()["guids"]) {
            const auto copy = editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
            const auto fields = copy.root()["value"]["scripts"][0]["fields"];
            CHECK(fields["Target"].as_u64() == outside);
            CHECK(fields["Others"][0].as_u64() == outside);
        }
    }

    TEST_CASE("regression - #439 undo rebinds only unchanged Missing Script links") {
        editor_test::headless_editor editor = {};
        const std::string holder = editor.create_entity("Holder");
        const std::string target = editor.create_entity("Target");
        const std::string other = editor.create_entity("Other");
        const auto packed = [&](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value()).to_u64();
        };
        const u64 old = packed(target);
        const auto ref = [&](const char *pointer) {
            return core::json::object({{"pointer", pointer}, {"guid", target}});
        };
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder},
          {"className", "Game.FieldZoo"},
          {"fields", core::json::object({{"Link", 0}, {"Links", core::json::array({0, 0})}, {"Count", old}})},
          {"entityRefs", core::json::array({ref("/Link"), ref("/Links/0"), ref("/Links/1")})},
        }));
        const auto value = [&](const char *path) {
            return editor.ok("component.get", core::json::object({{"entity", holder}, {"path", path}}))
              .root()["value"].as_u64();
        };
        constexpr const char *LINK = "script.scripts[0].fields.Link";
        REQUIRE(value(LINK) == old);
        const auto remove = [&](u32 client) {
            (void) run_as(editor, client, "editor.begin_transaction", core::json::object({{"label", "Delete target"}}));
            (void) run_as(editor, client, "entity.destroy", core::json::object({{"entity", target}}));
        };
        const auto clear = core::json::object({
          {"entity", holder}, {"path", LINK}, {"value", 1},
          {"entityRefs", core::json::array({core::json::object({{"pointer", ""}, {"guid", nullptr}})})},
        });
        u64 expected = ecs::NULL_ENTITY.to_u64();
        SUBCASE("an edit without a step clears the scalar and points one list element at a live entity") {
            remove(editor.client_id());
            change_unrecorded(editor, "component.set", clear);
            REQUIRE(value(LINK) == ecs::NULL_ENTITY.to_u64());
            change_unrecorded(editor, "component.set", core::json::object({
              {"entity", holder}, {"path", "script.scripts[0].fields.Links[1]"}, {"value", packed(other)},
            }));
            expected = packed(other);
            (void) editor.ok("editor.end_transaction");
        }
        SUBCASE("a clear pinned in Play survives Stop and Undo") {
            // What Stop records ends the group of a program. The person's own stays whole.
            remove(0);
            (void) run_as(editor, 0, "play.start");
            (void) run_as(editor, 0, "component.set", clear);
            (void) run_as(editor, 0, "play.persist", core::json::object({{"entity", holder}, {"path", LINK}}));
            const auto stopped = run_as(editor, 0, "play.stop");
            REQUIRE(stopped.root()["undoLabel"].as_string() == "Persist from play (1)");
            REQUIRE(value(LINK) == ecs::NULL_ENTITY.to_u64());
            (void) run_as(editor, 0, "editor.end_transaction");
        }
        REQUIRE(editor.context().undo().entries().back()->label == "Delete target");
        (void) editor.ok("history.undo");
        REQUIRE(packed(target) != ecs::NULL_ENTITY.to_u64());
        REQUIRE(packed(target) != old);
        CHECK(value(LINK) == ecs::NULL_ENTITY.to_u64());
        CHECK(value("script.scripts[0].fields.Links[0]") == packed(target));
        CHECK(value("script.scripts[0].fields.Links[1]") ==
          (expected == ecs::NULL_ENTITY.to_u64() ? packed(target) : expected));
        CHECK(value("script.scripts[0].fields.Count") == old);
    }

    TEST_CASE("regression - #439 another client's recorded edit comes back before the deletion under it") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        const auto packed = [&]() {
            return editor.scene().find_guid(core::uuid::parse(target).value()).to_u64();
        };
        const auto old = packed();
        const auto ref = [&](const char *pointer) {
            return core::json::object({{"pointer", pointer}, {"guid", target}});
        };
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Missing"},
          {"fields", core::json::object({{"Link", 0}, {"Other", 0}})},
          {"entityRefs", core::json::array({ref("/Link"), ref("/Other")})},
        }));
        const auto link = [&](const char *name) {
            return editor.ok("component.get", core::json::object({
              {"entity", holder}, {"path", std::format("script.scripts[0].fields.{}", name)},
            })).root()["value"].as_u64();
        };
        const auto &undo = editor.context().undo();
        const auto steps = undo.size();
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Delete target"}}));
        (void) editor.ok("entity.destroy", core::json::object({{"entity", target}}));
        editor_test::parked_client client(editor);
        const auto cleared = client.dispatch("component.set", core::json::object({
          {"entity", holder}, {"path", "script.scripts[0].fields.Link"}, {"value", ecs::NULL_ENTITY.to_u64()},
        }));
        REQUIRE(cleared.has_value());
        REQUIRE(cleared->ok);
        REQUIRE(link("Link") == ecs::NULL_ENTITY.to_u64());
        (void) editor.ok("editor.end_transaction");
        REQUIRE(undo.size() == steps + 2);
        (void) editor.ok("history.undo");
        REQUIRE(packed() == ecs::NULL_ENTITY.to_u64());
        CHECK(link("Link") == old);
        (void) editor.ok("history.undo");
        REQUIRE(packed() != ecs::NULL_ENTITY.to_u64());
        CHECK(link("Link") == packed());
        CHECK(link("Other") == packed());
    }

    TEST_CASE("regression - #439 a separately archived script holder uses its own old id on each Undo") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        const auto ref = [&](const char *pointer) {
            return core::json::object({{"pointer", pointer}, {"guid", target}});
        };
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Missing"},
          {"fields", core::json::object({{"Link", 0}, {"Links", core::json::array({0})}})},
          {"entityRefs", core::json::array({ref("/Link"), ref("/Links/0")})},
        }));
        const auto destroy = [](const std::string &guid) {
            return core::json::object({{"cmd", "entity.destroy"}, {"args", core::json::object({{"entity", guid}})}});
        };
        const auto id = core::uuid::parse(target).value();
        auto previous = editor.scene().find_guid(id);
        (void) editor.ok("editor.batch", core::json::object({
          {"commands", core::json::array({destroy(target), destroy(holder)})},
        }));
        for (u32 pass = 0; pass < 3; ++pass) {
            if (pass != 0) {
                (void) editor.ok("history.redo");
            }
            REQUIRE(editor.scene().find_guid(id).is_null());
            (void) editor.ok("history.undo");
            const auto restored = editor.scene().find_guid(id);
            REQUIRE_FALSE(restored.is_null());
            REQUIRE(restored != previous);
            const auto value =
              editor.ok("component.get", core::json::object({{"entity", holder}, {"path", "script"}}));
            const auto fields = value.root()["value"]["scripts"][0]["fields"];
            CHECK(fields["Link"].as_u64() == restored.to_u64());
            CHECK(fields["Links"][0].as_u64() == restored.to_u64());
            previous = restored;
        }
    }

    TEST_CASE("regression - #439 an archived Missing Script follows only its own external target") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto child = editor.create_entity("Child", holder);
        const auto target = editor.create_entity("Target");
        const auto spare = editor.create_entity("Spare");
        const auto find = [&](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        const auto old = find(target);
        const auto ref = [](const char *pointer, const std::string &guid) {
            return core::json::object({{"pointer", pointer}, {"guid", guid}});
        };
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Missing"},
          {"fields", core::json::object({{"Link", 0}, {"Links", core::json::array({0, 0, 0})}})},
          {"entityRefs", core::json::array({
            ref("/Link", target), ref("/Links/0", target), ref("/Links/1", target), ref("/Links/2", child),
          })},
        }));
        (void) editor.ok("component.set", core::json::object({
          {"entity", holder}, {"path", "script.scripts[0].fields.Links[1]"}, {"value", 1},
          {"entityRefs", core::json::array({core::json::object({{"pointer", ""}, {"guid", nullptr}})})},
        }));
        const auto check = [&](ecs::entity expected) {
            const auto script =
              editor.ok("component.get", core::json::object({{"entity", holder}, {"path", "script"}}));
            const auto fields = script.root()["value"]["scripts"][0]["fields"];
            REQUIRE_FALSE(expected.is_null());
            REQUIRE_FALSE(find(child).is_null());
            CHECK(fields["Link"].as_u64() == expected.to_u64());
            CHECK(fields["Links"][0].as_u64() == expected.to_u64());
            CHECK(fields["Links"][1].as_u64() == ecs::NULL_ENTITY.to_u64());
            CHECK(fields["Links"][2].as_u64() == find(child).to_u64());
        };
        check(old);
        SUBCASE("separate deletes replay the original holder archive") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", holder}}));
            (void) editor.ok("entity.destroy", core::json::object({{"entity", target}}));
            auto previous = old;
            for (u32 pass = 0; pass < 3; ++pass) {
                if (pass != 0) {
                    (void) editor.ok("history.redo");
                    (void) editor.ok("history.redo");
                }
                (void) editor.ok("history.undo");
                (void) editor.ok("history.undo");
                REQUIRE(find(target) != previous);
                check(find(target));
                previous = find(target);
            }
        }
        SUBCASE("Stop recreates only the target") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", holder}}));
            (void) editor.ok("play.start");
            (void) editor.ok("play.stop");
            REQUIRE(find(target) != old);
            (void) editor.ok("history.undo");
            check(find(target));
        }
        SUBCASE("an edit without a step gives the target guid to another object before Play") {
            const auto rename = [&](const std::string &from, const std::string &to) {
                change_unrecorded(editor, "component.set", core::json::object({
                  {"entity", from}, {"path", "guid.value"}, {"value", to},
                }));
            };
            (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Remove holder"}}));
            (void) editor.ok("entity.destroy", core::json::object({{"entity", holder}}));
            const auto fresh = core::uuid::generate().to_string();
            bool gone = false;
            SUBCASE("the target is still alive under its new guid") {
                rename(target, fresh);
                REQUIRE(find(fresh) == old);
            }
            SUBCASE("the target is already dead at freeze") {
                change_unrecorded(editor, "entity.destroy", core::json::object({{"entity", target}}));
                gone = true;
            }
            rename(spare, target);
            (void) editor.ok("play.start");
            (void) editor.ok("play.stop");
            (void) editor.ok("editor.end_transaction");
            (void) editor.ok("history.undo");
            REQUIRE_FALSE(find(target).is_null());
            REQUIRE(find(target) != old);
            check(gone ? old : find(fresh));
        }
    }

    TEST_CASE("regression - #439 a renamed script holder keeps its identity when another entity takes its guid") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto spare = editor.create_entity("Spare");
        const auto target = editor.create_entity("Target");
        const auto fresh = core::uuid::generate().to_string();
        const auto find = [&](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        const auto old = find(target);
        const auto original = find(holder);
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Missing"},
          {"fields", core::json::object({{"Link", 0}})},
          {"entityRefs", core::json::array({core::json::object({{"pointer", "/Link"}, {"guid", target}})})},
        }));
        const auto write = [&](const std::string &guid, const char *path, const auto &value) {
            change_unrecorded(editor, "component.set", core::json::object({
              {"entity", guid}, {"path", path}, {"value", value},
            }));
        };
        const auto link = [&](const std::string &guid) {
            return editor.ok("component.get", core::json::object({
              {"entity", guid}, {"path", "script.scripts[0].fields.Link"},
            })).root()["value"].as_u64();
        };
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Delete"}}));
        (void) editor.ok("entity.destroy", core::json::object({{"entity", target}}));
        write(holder, "guid.value", fresh);
        REQUIRE(find(fresh) == original);
        write(spare, "guid.value", holder);
        // The replacement gets the very same stale value after the delete, with a real entity marker.
        const auto value = editor.ok("component.get", core::json::object({{"entity", fresh}, {"path", "script"}}));
        change_unrecorded(editor, "component.add", core::json::object({
          {"entity", holder}, {"type", "script"}, {"value", value.root()["value"]},
        }));
        REQUIRE(link(holder) == old.to_u64());
        bool cleared = false;
        SUBCASE("the holder survives under the new guid") {
            REQUIRE(find(holder) != original);
        }
        SUBCASE("an intentional clear on the holder stays empty") {
            write(fresh, "script.scripts[0].fields.Link", ecs::NULL_ENTITY.to_u64());
            cleared = true;
        }
        SUBCASE("Play and Stop recreate both objects under their current guids") {
            (void) editor.ok("play.start");
            (void) editor.ok("play.stop");
            REQUIRE(find(fresh) != original);
        }
        (void) editor.ok("editor.end_transaction");
        (void) editor.ok("history.undo");
        REQUIRE_FALSE(find(target).is_null());
        CHECK(link(fresh) == (cleared ? ecs::NULL_ENTITY : find(target)).to_u64());
        // This copy also holds the exact old id of the object Undo rebuilt.
        CHECK(link(holder) == find(target).to_u64());
    }

    TEST_CASE("regression - #439 whole script history follows a rebuilt target across older and newer edits") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        const auto target_id = [&]() {
            return editor.scene().find_guid(core::uuid::parse(target).value()).to_u64();
        };
        const auto initial = target_id();
        const auto ref = [&](const char *pointer) {
            return core::json::object({{"pointer", pointer}, {"guid", target}});
        };
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Missing"},
          {"fields", core::json::object({{"Link", 0}, {"List", core::json::array({0, 0})}, {"Speed", 1}})},
          {"entityRefs", core::json::array({ref("/Link"), ref("/List/0"), ref("/List/1")})},
        }));
        const auto script = [&](const std::string &guid) {
            const auto result = editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
            return core::json::document::from_value(result.root()["value"]);
        };
        const auto check = [&](const std::string &guid, i32 speed) {
            const auto current = target_id();
            REQUIRE(current != initial);
            REQUIRE(current != ecs::NULL_ENTITY.to_u64());
            const auto value = script(guid);
            const auto fields = value.root()["scripts"][0]["fields"];
            CHECK(fields["Speed"].as_i64() == speed);
            CHECK(fields["Link"].as_u64() == current);
            CHECK(fields["List"][0].as_u64() == current);
            CHECK(fields["List"][1].as_u64() == current);
        };
        const auto edit = [&]() {
            auto value = script(holder);
            REQUIRE(value.set_pointer("/scripts/0/fields/Speed", 2));
            (void) editor.ok("component.set", core::json::object({
              {"entity", holder}, {"path", "script"}, {"value", value},
            }));
        };
        const auto remove = [&](const std::string &guid) {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", guid}}));
        };
        const auto undo = [&]() { (void) editor.ok("history.undo"); };
        const auto redo = [&]() { (void) editor.ok("history.redo"); };
        SUBCASE("an edit, removal or second attachment before the delete") {
            SUBCASE("Inspector edit") {
                edit();
            }
            SUBCASE("remove the component") {
                (void) editor.ok("component.remove", core::json::object({{"entity", holder}, {"type", "script"}}));
            }
            SUBCASE("attach a second script") {
                (void) editor.ok("script.attach", core::json::object({{"entity", holder}, {"className", "Game.B"}}));
            }
            remove(target);
            undo();
            undo();
            check(holder, 1);
        }
        SUBCASE("an older edit through two Plays without a second edit") {
            edit();
            for (u32 pass = 0; pass < 2; ++pass) {
                (void) editor.ok("play.start");
                (void) editor.ok("play.stop");
            }
            undo();
            check(holder, 1);
            redo();
            check(holder, 2);
        }
        SUBCASE("the edit follows the delete") {
            remove(target);
            edit();
            for (u32 pass = 0; pass < 2; ++pass) {
                undo();
                undo();
                check(holder, 1);
                redo();
                redo();
            }
        }
        SUBCASE("a failed batch restores the holder from a newer archive during the redo sequence") {
            remove(target);
            remove(holder);
            undo();
            undo();
            redo();
            const auto destroy = core::json::object({
              {"cmd", "entity.destroy"}, {"args", core::json::object({{"entity", holder}})},
            });
            const auto failed = editor.send("editor.batch", core::json::object({
              {"commands", core::json::array({destroy, destroy})},
            }));
            REQUIRE_FALSE(failed.ok);
            REQUIRE(failed.errorDetails.root()["failedIndex"].as_i64() == 1);
            redo();
            undo();
            undo();
            check(holder, 1);
        }
        SUBCASE("Redo of Duplicate restores a copy with an outgoing link") {
            const auto result = editor.ok("entity.duplicate", core::json::object({{"entity", holder}}));
            const std::string copy(result.root()["guids"][0].as_string());
            REQUIRE(script(copy).root()["scripts"][0]["fields"]["Link"].as_u64() == initial);
            remove(target);
            undo();
            undo();
            redo();
            check(copy, 1);
        }
        SUBCASE("the target is itself a creation replay") {
            edit();
            undo();
            undo();
            undo();
            REQUIRE(target_id() == ecs::NULL_ENTITY.to_u64());
            redo();
            redo();
            redo();
            check(holder, 2);
        }
    }

    TEST_CASE("regression - #439 a bulk delete repairs both marked list elements and leaves the live one") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto one = editor.create_entity("One");
        const auto two = editor.create_entity("Two");
        const auto pack = [&](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value()).to_u64();
        };
        const auto ref = [](const char *pointer, const std::string &guid) {
            return core::json::object({{"pointer", pointer}, {"guid", guid}});
        };
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Missing"},
          {"fields", core::json::object({{"Links", core::json::array({0, 0, 0})}})},
          {"entityRefs", core::json::array({ref("/Links/0", one), ref("/Links/1", holder), ref("/Links/2", two)})},
        }));
        const auto live = pack(holder);
        auto left = pack(one);
        auto right = pack(two);
        (void) editor.ok("entity.destroy_many", core::json::object({{"entities", core::json::array({one, two})}}));
        for (u32 pass = 0; pass < 2; ++pass) {
            if (pass != 0) {
                (void) editor.ok("history.redo");
            }
            (void) editor.ok("history.undo");
            REQUIRE(pack(one) != left);
            REQUIRE(pack(two) != right);
            left = pack(one);
            right = pack(two);
            REQUIRE(left != ecs::NULL_ENTITY.to_u64());
            REQUIRE(right != ecs::NULL_ENTITY.to_u64());
            const auto result = editor.ok("component.get", core::json::object({
              {"entity", holder}, {"path", "script.scripts[0].fields.Links"},
            }));
            CHECK(result.root()["value"] == core::json::array({left, live, right}).root());
        }
    }

    TEST_CASE("regression - #439 deleting an earlier unrelated script leaves the linked class occurrence") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        (void) editor.ok("script.attach", core::json::object({{"entity", holder}, {"className", "Game.Other"}}));
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Missing"},
          {"fields", core::json::object({{"Link", 0}})},
          {"entityRefs", core::json::array({core::json::object({{"pointer", "/Link"}, {"guid", target}})})},
        }));
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Delete"}}));
        (void) editor.ok("entity.destroy", core::json::object({{"entity", target}}));
        const auto scripts = editor.ok("component.get", core::json::object({{"entity", holder}, {"path", "script"}}));
        change_unrecorded(editor, "component.set", core::json::object({
          {"entity", holder}, {"path", "script.scripts"},
          {"value", core::json::array({scripts.root()["value"]["scripts"][1]})},
        }));
        (void) editor.ok("editor.end_transaction");
        (void) editor.ok("history.undo");
        const auto restored = editor.scene().find_guid(core::uuid::parse(target).value());
        REQUIRE_FALSE(restored.is_null());
        const auto link = editor.ok("component.get", core::json::object({
          {"entity", holder}, {"path", "script.scripts[0].fields.Link"},
        }));
        CHECK(link.root()["value"].as_u64() == restored.to_u64());
    }

    TEST_CASE("regression - #439 undoing a prefab child deletion introduces no script override") {
        editor_test::headless_editor editor = {};
        set_known_script_classes(editor, {follower_class()});
        const std::string holder = editor.create_entity("Holder");
        const std::string target = editor.create_entity("Child", holder);
        const auto root = editor.scene().find_guid(core::uuid::parse(holder).value());
        const auto child = core::uuid::parse(target).value();
        const auto before = editor.scene().find_guid(child);
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Follower"},
          {"fields", core::json::object({
            {"Target", before.to_u64()}, {"Others", core::json::array({before.to_u64()})},
          })},
        }));
        (void) editor.ok("prefab.create", core::json::object({{"entity", holder}, {"path", "links"}}));
        const auto original = scene::prefab::diff(editor.scene(), root);
        CONJURE_REQUIRE_OK(original);
        REQUIRE(original->entries.empty());
        (void) editor.ok("entity.destroy", core::json::object({{"entity", target}}));
        (void) editor.ok("history.undo");
        const auto after = editor.scene().find_guid(child);
        REQUIRE_FALSE(after.is_null());
        REQUIRE(after != before);
        const auto script = editor.ok("component.get", core::json::object({{"entity", holder}, {"path", "script"}}));
        const auto fields = script.root()["value"]["scripts"][0]["fields"];
        CHECK(fields["Target"].as_u64() == after.to_u64());
        CHECK(fields["Others"][0].as_u64() == after.to_u64());
        const auto restored = scene::prefab::diff(editor.scene(), root);
        CONJURE_REQUIRE_OK(restored);
        CHECK(restored->entries.empty());
    }

    TEST_CASE("regression - #439 delete then Play and Stop keeps the script id that Undo repairs") {
        editor_test::headless_editor editor = {};
        const std::string holder = editor.create_entity("Holder");
        const std::string target = editor.create_entity("Target");
        const auto guid = core::uuid::parse(target).value();
        const u64 old = editor.scene().find_guid(guid).to_u64();
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Missing"},
          {"fields", core::json::object({{"Link", 0}})},
          {"entityRefs", core::json::array({core::json::object({{"pointer", "/Link"}, {"guid", target}})})},
        }));
        const auto link = [&]() {
            return editor.ok("component.get", core::json::object({
              {"entity", holder}, {"path", "script.scripts[0].fields.Link"},
            })).root()["value"].as_u64();
        };
        (void) editor.ok("entity.destroy", core::json::object({{"entity", target}}));
        (void) editor.ok("play.start");
        (void) editor.ok("play.stop");
        REQUIRE(link() == old);
        (void) editor.ok("history.undo");
        const ecs::entity restored = editor.scene().find_guid(guid);
        REQUIRE_FALSE(restored.is_null());
        REQUIRE(restored.to_u64() != old);
        CHECK(link() == restored.to_u64());
    }

    TEST_CASE("regression - #439 Revert keeps a part that stays, and a script's link to it, among two copies of a "
      "nested prefab") {
        editor_test::headless_editor editor = {};
        const auto source = editor.create_entity("Wheel");
        (void) editor.create_entity("Rim", source);
        const auto wheel = editor.ok("prefab.create", core::json::object({{"entity", source}, {"path", "wheel"}}));
        const auto wheelId = wheel.root()["uuid"].as_string();
        const auto car = editor.create_entity("Car");
        u32 count = 2;
        SUBCASE("only the replacement has two copies") {
            count = 2;
        }
        SUBCASE("only the old instance has two copies") {
            count = 1;
        }
        (void) editor.ok("prefab.instantiate", core::json::object({
          {"prefab", wheelId}, {"parent", car}, {"count", count},
        }));
        const auto asset = editor.ok("prefab.create", core::json::object({{"entity", car}, {"path", "car"}}));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", asset.root()["uuid"]}}));
        const std::string root(placed.root()["guids"][0].as_string());
        const auto child = [&](const std::string &parent, usize index) {
            const auto info = editor.ok("entity.get", core::json::object({{"entity", parent}}));
            REQUIRE(info.root()["children"].size() > index);
            return std::string(info.root()["children"][index].as_string());
        };
        if (count == 1) {
            (void) editor.ok("prefab.instantiate", core::json::object({{"prefab", wheelId}, {"parent", root}}));
        }
        const auto first = child(root, 0);
        const auto rim = child(child(root, count == 2 ? 1 : 0), 0);
        const auto current = [&]() {
            return editor.scene().find_guid(core::uuid::parse(rim).value());
        };
        const auto old = current();
        REQUIRE_FALSE(old.is_null());
        const auto holder = editor.create_entity("Holder");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Missing"}, {"fields", core::json::object({{"Link", 0}})},
          {"entityRefs", core::json::array({core::json::object({{"pointer", "/Link"}, {"guid", rim}})})},
        }));
        const auto link = [&]() {
            return editor.ok("component.get", core::json::object({
              {"entity", holder}, {"path", "script.scripts[0].fields.Link"},
            })).root()["value"].as_u64();
        };
        REQUIRE(link() == old.to_u64());
        if (count == 2) {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", first}}));
        }
        // A Revert changes what the scene says about the copy and brings the scene to that. The rim is a part the
        // prefab has, so it is the entity it was, before and after and through Undo and Redo, and the script's link
        // names it all along: it is never given to the other copy of the wheel.
        (void) editor.ok("prefab.revert", core::json::object({{"entity", root}}));
        CHECK(current() == old);
        CHECK(link() == old.to_u64());
        (void) editor.ok("history.undo");
        CHECK(current() == old);
        CHECK(link() == old.to_u64());
        (void) editor.ok("history.redo");
        CHECK(current() == old);
        CHECK(link() == old.to_u64());
    }

    TEST_CASE("regression - #439 Revert takes an added copy with the same prefab link for the prefab's own child") {
        editor_test::headless_editor editor = {};
        const auto source = editor.create_entity("Wheel");
        const auto wheel = editor.ok("prefab.create", core::json::object({{"entity", source}, {"path", "wheel"}}));
        const auto wheelId = wheel.root()["uuid"].as_string();
        const auto car = editor.create_entity("Car");
        const auto add = [&](const std::string &parent) {
            const auto made = editor.ok("prefab.instantiate", core::json::object({
              {"prefab", wheelId}, {"parent", parent},
            }));
            return std::string(made.root()["guids"][0].as_string());
        };
        (void) add(car);
        const auto asset = editor.ok("prefab.create", core::json::object({{"entity", car}, {"path", "car"}}));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", asset.root()["uuid"]}}));
        const std::string root(placed.root()["guids"][0].as_string());
        const auto only_child = [&]() {
            const auto info = editor.ok("entity.get", core::json::object({{"entity", root}}));
            REQUIRE(info.root()["children"].size() == 1);
            return std::string(info.root()["children"][0].as_string());
        };
        (void) editor.ok("entity.destroy", core::json::object({{"entity", only_child()}}));
        const auto added = add(root);
        (void) editor.ok("entity.rename", core::json::object({{"entity", added}, {"name", "Added"}}));
        const auto holder = editor.create_entity("Holder");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Missing"}, {"fields", core::json::object({{"Link", 0}})},
          {"entityRefs", core::json::array({core::json::object({{"pointer", "/Link"}, {"guid", added}})})},
        }));
        const auto linked = [&](std::string_view name) {
            const auto child = only_child();
            const auto info = editor.ok("entity.get", core::json::object({{"entity", child}}));
            CHECK(info.root()["name"].as_string() == name);
            const auto link = editor.ok("component.get", core::json::object({
              {"entity", holder}, {"path", "script.scripts[0].fields.Link"},
            }));
            CHECK(link.root()["value"].as_u64() == editor.scene().find_guid(core::uuid::parse(child).value()).to_u64());
        };
        linked("Added");
        (void) editor.ok("prefab.revert", core::json::object({{"entity", root}}));
        linked("Wheel");
        (void) editor.ok("history.undo");
        linked("Added");
        (void) editor.ok("history.redo");
        linked("Wheel");
    }

    TEST_CASE("regression - #439 Revert keeps outside script links to the parts that stay across Undo and Redo") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Root");
        const std::string first = editor.create_entity("First", root);
        const std::string second = editor.create_entity("Second", root);
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "pairs"}}));
        (void) editor.ok("entity.destroy", core::json::object({{"entity", first}}));
        const std::string extra = editor.create_entity("Extra", root);
        const std::string holder = editor.create_entity("Holder");
        const auto entity = [&](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        const auto ref = [](const char *pointer, const std::string &guid) {
            return core::json::object({{"pointer", pointer}, {"guid", guid}});
        };
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Missing"},
          {"fields", core::json::object({{"Root", 0}, {"Members", core::json::array({0, 0, 0})}})},
          {"entityRefs", core::json::array({
            ref("/Root", root), ref("/Members/0", second), ref("/Members/1", extra), ref("/Members/2", holder),
          })},
        }));
        const auto check = [&](const std::string &child, bool reverted, bool cleared) {
            const auto script =
              editor.ok("component.get", core::json::object({{"entity", holder}, {"path", "script"}}));
            const auto fields = script.root()["value"]["scripts"][0]["fields"];
            CHECK(fields["Root"].as_u64() == (cleared ? ecs::NULL_ENTITY : entity(root)).to_u64());
            REQUIRE_FALSE(entity(child).is_null());
            CHECK(fields["Members"][0].as_u64() == entity(child).to_u64());
            CHECK(fields["Members"][2].as_u64() == entity(holder).to_u64());
            const auto local = ecs::entity::from_u64(fields["Members"][1].as_u64());
            if (reverted) {
                CHECK_FALSE(editor.scene().contains(local));
                CHECK(entity(extra).is_null());
                const auto changes = scene::prefab::diff(editor.scene(), entity(root));
                CONJURE_REQUIRE_OK(changes);
                CHECK(changes->entries.empty());
            } else {
                REQUIRE_FALSE(entity(extra).is_null());
                CHECK(local == entity(extra));
            }
        };
        check(second, false, false);
        const auto old = entity(root);
        auto prior = entity(second);
        // A part the prefab has is the entity it was through a Revert and its replays: nothing is reconnected.
        const auto checkChild = [&]() {
            const auto now = entity(second);
            REQUIRE_FALSE(now.is_null());
            REQUIRE(now == prior);
            prior = now;
        };
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Revert pair"}}));
        const auto reverted = editor.ok("prefab.revert", core::json::object({{"entity", second}}));
        REQUIRE(reverted.root()["guid"].as_string() == root);
        REQUIRE(entity(root) == old);
        const auto info = editor.ok("entity.get", core::json::object({{"entity", root}}));
        REQUIRE(info.root()["children"].size() == 2);
        // The linked child was first before Revert. Matching children by order would select First.
        const std::string fresh(info.root()["children"][1].as_string());
        REQUIRE(fresh == second);
        checkChild();
        check(fresh, true, false);
        bool cleared = false;
        SUBCASE("unchanged") {
            REQUIRE(entity(second) == prior);
        }
        SUBCASE("an edit without a step explicitly clears the root link") {
            change_unrecorded(editor, "component.set", core::json::object({
              {"entity", holder}, {"path", "script.scripts[0].fields.Root"}, {"value", ecs::NULL_ENTITY.to_u64()},
            }));
            cleared = true;
            check(fresh, true, cleared);
        }
        (void) editor.ok("editor.end_transaction");
        for (u32 pass = 0; pass < 2; ++pass) {
            (void) editor.ok("history.undo");
            checkChild();
            check(second, false, cleared);
            (void) editor.ok("history.redo");
            checkChild();
            check(fresh, true, cleared);
        }
    }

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

    TEST_CASE("regression - #424 a scene opened and saved without its script's class keeps the class's name and the "
              "script's references") {
        editor_test::headless_editor editor = {};
        const std::string spare = editor.create_entity("Spare");
        const std::string holder = editor.create_entity("Holder");
        const std::string target = editor.create_entity("Target");
        const auto packed_id = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value()).to_u64();
        };
        const auto script_of = [&editor](const std::string &guid) {
            const core::json::document value =
              editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
            return core::json::document::from_value(value.root()["value"]["scripts"][0]);
        };
        set_known_script_classes(editor, {follower_class()});
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder},
          {"className", "Game.Follower"},
          {"fields", core::json::object({
            {"Target", packed_id(target)},
            {"Others", core::json::array({packed_id(target), packed_id(holder)})},
          })},
        }));
        (void) editor.ok("scene.save");

        // The script does not compile today: the scene is opened, an entity before the others goes, and it is saved.
        set_known_script_classes(editor, {});
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        CHECK(script_of(holder).root()["class"].as_string() == "Game.Follower");
        CHECK(script_of(holder).root()["fields"]["Target"].as_u64() == packed_id(target));
        // A class nobody has loaded yet can be attached, and keeps its name too.
        (void) editor.ok("script.attach", core::json::object({{"entity", target}, {"className", "Game.Later"}}));
        CHECK(script_of(target).root()["class"].as_string() == "Game.Later");
        (void) editor.ok("entity.destroy", core::json::object({{"entity", spare}}));
        (void) editor.ok("scene.save");
        const std::string saved = editor_test::read_text_file(editor_test::test_scene_file(editor));
        CHECK(saved.find(R"("class":"Game.Follower")") != std::string::npos);

        set_known_script_classes(editor, {follower_class()});
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        const core::json::document script = script_of(holder);
        CHECK(script.root()["fields"]["Target"].as_u64() == packed_id(target));
        CHECK(script.root()["fields"]["Others"][0].as_u64() == packed_id(target));
        CHECK(script.root()["fields"]["Others"][1].as_u64() == packed_id(holder));
    }

    TEST_CASE("regression - #424 undo after a reload without the script's class keeps the script's references") {
        // What undo brings back was written while the class was loaded, and the class was all that told a reference
        // from a number. The next save then wrote the ids of this session.
        editor_test::headless_editor editor = {};
        const std::string spare = editor.create_entity("Spare");
        const std::string holder = editor.create_entity("Holder");
        const std::string target = editor.create_entity("Target");
        const auto packed_id = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value()).to_u64();
        };
        scripting::script_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        REQUIRE(runtime.backend() == scripting::script_backend::NULL_HOST);
        scripting::null_script_host &host = static_cast<scripting::null_script_host &>(runtime.host());
        host.add_fake_class(follower_class());
        CONJURE_REQUIRE_OK(runtime.load_game_assembly({}));
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder},
          {"className", "Game.Follower"},
          {"fields", core::json::object({
            {"Target", packed_id(target)},
            {"Others", core::json::array({packed_id(target), packed_id(holder)})},
          })},
        }));

        SUBCASE("of an edit of the component") {
            const core::json::document cleared = core::json::object({
              {"class", "Game.Follower"},
              {"fields", core::json::object({{"Target", 0}, {"Others", core::json::array({})}})},
            });
            (void) editor.ok("component.set", core::json::object({
              {"entity", holder},
              {"path", "script"},
              {"value", core::json::object({{"scripts", core::json::array({cleared})}})},
            }));
        }
        SUBCASE("of a removed component") {
            (void) editor.ok("component.remove", core::json::object({{"entity", holder}, {"type", "script"}}));
        }
        SUBCASE("of a deleted entity whose script refers outside it") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", holder}}));
        }
        REQUIRE(host.remove_fake_class(scripting::script_name_hash("Game.Follower")));
        CONJURE_REQUIRE_OK(runtime.reload_game_assembly({}));
        (void) editor.ok("history.undo");
        // An entity saved before the others goes, so every reference in the file has to move.
        (void) editor.ok("entity.destroy", core::json::object({{"entity", spare}}));
        (void) editor.ok("scene.save");

        host.add_fake_class(follower_class());
        CONJURE_REQUIRE_OK(runtime.reload_game_assembly({}));
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        const core::json::document value =
          editor.ok("component.get", core::json::object({{"entity", holder}, {"path", "script"}}));
        const core::json::value fields = value.root()["value"]["scripts"][0]["fields"];
        CHECK(fields["Target"].as_u64() == packed_id(target));
        CHECK(fields["Others"][0].as_u64() == packed_id(target));
        CHECK(fields["Others"][1].as_u64() == packed_id(holder));
    }

    TEST_CASE("regression - #424 a prefab whose list names an entity outside it is placed right without the class") {
        editor_test::headless_editor editor = {};
        const std::string outside = editor.create_entity("Outside");
        const std::string holder = editor.create_entity("Holder");
        const std::string target = editor.create_entity("Target", holder);
        const auto entity_of = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        set_known_script_classes(editor, {follower_class()});
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder},
          {"className", "Game.Follower"},
          {"fields", core::json::object({
            {"Others", core::json::array({entity_of(outside).to_u64(), entity_of(target).to_u64()})},
          })},
        }));
        const core::json::document created =
          editor.ok("prefab.create", core::json::object({{"entity", holder}, {"path", "holder"}}));
        const std::string prefab = std::string(created.root()["uuid"].as_string());

        set_known_script_classes(editor, {});
        const core::json::document placed =
          editor.ok("prefab.instantiate", core::json::object({{"prefab", prefab}}));
        const std::string copy = std::string(placed.root()["guids"][0].as_string());
        const std::span<const ecs::entity> children = editor.scene().tree().children_of(entity_of(copy));
        REQUIRE(children.size() == 1);
        const core::json::document value =
          editor.ok("component.get", core::json::object({{"entity", copy}, {"path", "script"}}));
        const core::json::value others = value.root()["value"]["scripts"][0]["fields"]["Others"];
        REQUIRE(others[0].is_integer());
        CHECK(others[0].as_u64() == ecs::NULL_ENTITY.to_u64());
        CHECK(others[1].as_u64() == children.front().to_u64());
    }

    TEST_CASE("regression - #429 file saves clear outside script targets and editor copies keep them") {
        editor_test::headless_editor editor = {};
        const std::string outside = editor.create_entity("Outside");
        const std::string holder = editor.create_entity("Holder");
        const auto id = [&editor](const std::string &name) {
            return editor.scene().find_guid(core::uuid::parse(name).value()).to_u64();
        };
        const auto check_copy = [&editor, &id, &outside](const std::string &guid) {
            const auto value = editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
            const auto fields = value.root()["value"]["scripts"][0]["fields"];
            CHECK(fields["Target"].as_u64() == id(outside));
            CHECK(fields["Others"][0].as_u64() == id(outside));
            CHECK(fields["Others"][1].as_u64() == id(guid));
        };
        set_known_script_classes(editor, {follower_class()});
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder},
          {"className", "Game.Follower"},
          {"fields", core::json::object({
            {"Target", id(outside)},
            {"Others", core::json::array({id(outside), id(holder)})},
          })},
        }));
        const auto args = core::json::object({{"entity", holder}});
        SUBCASE("duplicate and its redo") {
            const auto placed = editor.ok("entity.duplicate", args);
            const std::string copy(placed.root()["guids"][0].as_string());
            check_copy(copy);
            (void) editor.ok("history.undo");
            (void) editor.ok("history.redo");
            check_copy(copy);
        }
        SUBCASE("Play and Stop") {
            (void) editor.ok("play.start");
            (void) editor.ok("play.stop");
            check_copy(holder);
        }
        SUBCASE("a deleted scene target") {
            (void) editor.ok("entity.destroy", core::json::object({{"entity", outside}}));
            (void) editor.ok("scene.save");
            const auto text = editor_test::read_text_file(editor_test::test_scene_file(editor));
            CHECK(text.find(R"("Target":0)") != std::string::npos);
            CHECK(text.find(R"("Others":[0,)") != std::string::npos);
        }
        SUBCASE("an old file is cleaned in memory and written only on save") {
            (void) editor.ok("scene.save");
            const auto file = editor_test::test_scene_file(editor);
            std::string text = editor_test::read_text_file(file);
            constexpr std::string_view KEY = R"("Target":)";
            const usize at = text.find(KEY);
            REQUIRE(at != std::string::npos);
            const usize start = at + KEY.size();
            text.replace(start, text.find_first_not_of("0123456789", start) - start, std::to_string(id(outside)));
            write_file(file, text);
            (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
            const auto value =
              editor.ok("component.get", core::json::object({{"entity", holder}, {"path", "script"}}));
            const auto fields = value.root()["value"]["scripts"][0]["fields"];
            REQUIRE(fields["Target"].is_integer());
            CHECK(fields["Target"].as_u64() == 0);
            CHECK(fields["Others"][0].as_u64() == id(outside));
            CHECK(editor_test::read_text_file(file) == text);
            (void) editor.ok("scene.save");
            CHECK(editor_test::read_text_file(file).find(R"("Target":0)") != std::string::npos);
        }
        SUBCASE("a prefab written while the class is missing") {
            // Loading without the class gives the live entry only the reference marks inferred from the file.
            (void) editor.ok("scene.save");
            set_known_script_classes(editor, {});
            (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
            (void) editor.ok("prefab.create", core::json::object({{"entity", holder}, {"path", "holder"}}));
            const auto text = editor_test::read_text_file(editor.project_directory() / "assets/holder.prefab.json");
            CHECK(text.find(R"("Target":0)") != std::string::npos);
            CHECK(text.find(R"("Others":[0,)") != std::string::npos);
            check_copy(holder);
        }
    }

    TEST_CASE("regression - #429 a live outside script link alone enables Revert but never enters the prefab") {
        editor_test::headless_editor editor = {};
        const auto entity_of = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        const std::string outside = editor.create_entity("Outside");
        const std::string holder = editor.create_entity("Holder");
        const u64 target = entity_of(outside).to_u64();
        set_known_script_classes(editor, {follower_class()});
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto empty = core::json::object({{"Target", 0}, {"Others", core::json::array({0})}});
        REQUIRE(runtime.add_script(entity_of(holder), "Game.Follower", empty.root()).is_valid());
        const auto created = editor.ok("prefab.create", core::json::object({{"entity", holder}, {"path", "link"}}));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({
          {"prefab", created.root()["uuid"].as_string()}
        }));
        const std::string copy(placed.root()["guids"][0].as_string());
        const ecs::entity root = entity_of(copy);
        auto scripts = runtime.serialize_entity_scripts(root);
        CONJURE_REQUIRE_OK(scripts);
        SUBCASE("scalar") {
            REQUIRE(scripts->set_pointer("/scripts/0/fields/Target", target));
        }
        SUBCASE("list") {
            REQUIRE(scripts->set_pointer("/scripts/0/fields/Others/0", target));
        }
        CONJURE_REQUIRE_OK(runtime.deserialize_entity_scripts(root, scripts->root()));
        const auto changes = scene::prefab::diff(editor.scene(), root);
        CONJURE_REQUIRE_OK(changes);
        REQUIRE(changes->entries.size() == 1);
        const auto &entry = changes->entries.front();
        CHECK(entry.kind == scene::entity_diff_kind::MODIFIED);
        REQUIRE(entry.components.size() == 1);
        CHECK(entry.components.front() == core::string_id(scripting::SCRIPT_COMPONENT_NAME));
        const auto applied = scene::prefab::apply(editor.scene(), root);
        CONJURE_REQUIRE_OK(applied);
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::write_prefab(applied.value(), out));
        const std::string text = out.finish();
        CHECK(text.find(R"("Target":0)") != std::string::npos);
        CHECK(text.find(R"("Others":[0])") != std::string::npos);
        const auto live = runtime.serialize_entity_scripts(root);
        CONJURE_REQUIRE_OK(live);
        CHECK(live->root()["scripts"][0]["fields"] == scripts->root()["scripts"][0]["fields"]);
        const auto reverted = editor.ok("prefab.revert", core::json::object({{"entity", copy}}));
        CHECK(reverted.root()["overrides"].as_i64(-1) == 1);
        const auto cleared = runtime.serialize_entity_scripts(entity_of(copy));
        CONJURE_REQUIRE_OK(cleared);
        CHECK(cleared->root()["scripts"][0]["fields"] == empty.root());

        CONJURE_REQUIRE_OK(runtime.deserialize_entity_scripts(entity_of(copy), scripts->root()));
        (void) editor.ok("entity.destroy", core::json::object({{"entity", outside}}));
        (void) editor.create_entity("Replacement");
        const auto dead = scene::prefab::diff(editor.scene(), entity_of(copy));
        CONJURE_REQUIRE_OK(dead);
        CHECK(dead->empty());
    }

    TEST_CASE("regression - #429 a dead outside link stops overriding a prefab after class loss") {
        editor_test::headless_editor editor = {};
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        REQUIRE(runtime.backend() == scripting::script_backend::NULL_HOST);
        auto &host = static_cast<scripting::null_script_host &>(runtime.host());
        host.add_fake_class(follower_class());
        CONJURE_REQUIRE_OK(runtime.load_game_assembly({}));
        const auto entity_of = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        const std::string outside = editor.create_entity("Outside");
        const std::string holder = editor.create_entity("Holder");
        const u64 target = entity_of(outside).to_u64();
        const auto fields = core::json::object({
          {"Target", 0}, {"Others", core::json::array({0, 0})}, {"Unknown", 7}
        });
        REQUIRE(runtime.add_script(entity_of(holder), "Game.Follower", fields.root()).is_valid());
        const auto created = editor.ok("prefab.create", core::json::object({{"entity", holder}, {"path", "link"}}));
        const auto file = editor.project_directory() / "assets/link.prefab.json";
        const auto saved = editor_test::read_text_file(file);
        REQUIRE(saved.find("entityFields") == std::string::npos);
        const auto placed = editor.ok("prefab.instantiate", core::json::object({
          {"prefab", created.root()["uuid"].as_string()}
        }));
        const auto root = entity_of(std::string(placed.root()["guids"][0].as_string()));
        auto scripts = runtime.serialize_entity_scripts(root);
        CONJURE_REQUIRE_OK(scripts);
        std::string_view name = "";
        SUBCASE("scalar") {
            name = "Target";
            REQUIRE(scripts->set_pointer("/scripts/0/fields/Target", target));
        }
        SUBCASE("list") {
            name = "Others";
            REQUIRE(scripts->set_pointer("/scripts/0/fields/Others/1", target));
        }
        CONJURE_REQUIRE_OK(runtime.deserialize_entity_scripts(root, scripts->root()));
        const auto hash = scripting::script_name_hash("Game.Follower");
        REQUIRE(host.remove_fake_class(hash));
        CONJURE_REQUIRE_OK(runtime.reload_game_assembly({}));
        REQUIRE(runtime.classes().find(hash) == nullptr);
        const auto marked = runtime.serialize_entity_scripts(root);
        CONJURE_REQUIRE_OK(marked);
        const auto names = marked->root()["scripts"][0]["entityFields"];
        REQUIRE(names.size() == 1);
        CHECK(names[0].as_string() == name);
        const auto live = scene::prefab::diff(editor.scene(), root);
        CONJURE_REQUIRE_OK(live);
        REQUIRE(live->entries.size() == 1);
        REQUIRE(live->entries.front().components.size() == 1);
        CHECK(live->entries.front().components.front() == core::string_id(scripting::SCRIPT_COMPONENT_NAME));

        (void) editor.ok("entity.destroy", core::json::object({{"entity", outside}}));
        (void) editor.create_entity("Replacement");
        const auto dead = scene::prefab::diff(editor.scene(), root);
        CONJURE_REQUIRE_OK(dead);
        CHECK(dead->empty());
        auto current = runtime.serialize_entity_scripts(root);
        CONJURE_REQUIRE_OK(current);
        CHECK(current.value() == marked.value());
        REQUIRE(current->set_pointer("/scripts/0/fields/Unknown", 8));
        CONJURE_REQUIRE_OK(runtime.deserialize_entity_scripts(root, current->root()));
        const auto changed = scene::prefab::diff(editor.scene(), root);
        CONJURE_REQUIRE_OK(changed);
        CHECK(changed->entries.size() == 1);
        CHECK(editor_test::read_text_file(file) == saved);
    }

    TEST_CASE("regression - #429 only redundant zero marks in a Missing Script prefab compare as absent") {
        editor_test::headless_editor editor = {};
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto entity_of = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        const auto holder = editor.create_entity("Holder");
        const auto fields = core::json::object({{"Target", 0}, {"Others", core::json::array({0, 0})}});
        const std::array<std::string, 3> marks = {"Absent", "Others", "Target"};
        REQUIRE(runtime.add_script(entity_of(holder), "Game.Missing", fields.root(), marks).is_valid());
        const auto created = editor.ok("prefab.create", core::json::object({{"entity", holder}, {"path", "marks"}}));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({
          {"prefab", created.root()["uuid"].as_string()}
        }));
        const std::string guid(placed.root()["guids"][0].as_string());
        const auto root = entity_of(guid);
        auto scripts = runtime.serialize_entity_scripts(root);
        CONJURE_REQUIRE_OK(scripts);
        REQUIRE(scripts->root()["scripts"][0]["entityFields"].size() == 3);
        REQUIRE(scripts->set_pointer("/scripts/0/entityFields", core::json::array({"Absent"})));
        CONJURE_REQUIRE_OK(runtime.deserialize_entity_scripts(root, scripts->root()));
        const auto same = scene::prefab::diff(editor.scene(), root);
        CONJURE_REQUIRE_OK(same);
        CHECK(same->empty());
        REQUIRE(scripts->set_pointer("/scripts/0/entityFields", core::json::document::array()));
        CONJURE_REQUIRE_OK(runtime.deserialize_entity_scripts(root, scripts->root()));
        const auto missing = scene::prefab::diff(editor.scene(), root);
        CONJURE_REQUIRE_OK(missing);
        CHECK(missing->entries.size() == 1);
        const auto reverted = editor.ok("prefab.revert", core::json::object({{"entity", guid}}));
        CHECK(reverted.root()["overrides"].as_i64(-1) == 1);
        const auto restored = runtime.serialize_entity_scripts(entity_of(guid));
        CONJURE_REQUIRE_OK(restored);
        CHECK(restored->root()["scripts"][0]["entityFields"].size() == 3);
    }

    TEST_CASE("regression - #429 opening a scene before its scripts build defers only unmarked ids") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        const auto entity_of = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        REQUIRE(runtime.backend() == scripting::script_backend::NULL_HOST);
        const u64 old = entity_of(target).to_u64();
        const auto fields = core::json::object({
          {"Target", old}, {"Others", core::json::array({old})}, {"Unknown", old}
        });
        const std::array<std::string, 1> marked = {"Others"};
        REQUIRE(runtime.add_script(entity_of(holder), "Game.Follower", fields.root(), marked).is_valid());
        (void) editor.ok("scene.save");
        const auto file = editor_test::test_scene_file(editor);
        const auto text = editor_test::read_text_file(file);
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        const auto check = [&](u64 expected) {
            const auto scripts = runtime.serialize_entity_scripts(entity_of(holder));
            CONJURE_REQUIRE_OK(scripts);
            const auto stored = scripts->root()["scripts"][0]["fields"];
            REQUIRE(stored["Target"].is_integer());
            CHECK(stored["Target"].as_u64() == expected);
            CHECK(stored["Others"][0].as_u64() == entity_of(target).to_u64());
            CHECK(stored["Unknown"].as_u64() == old);
        };
        check(old);
        auto &host = static_cast<scripting::null_script_host &>(runtime.host());
        host.add_fake_class(follower_class());
        CONJURE_REQUIRE_OK(runtime.load_game_assembly({}));
        check(0);
        CHECK(editor_test::read_text_file(file) == text);
        (void) editor.ok("scene.save");
        CHECK(editor_test::read_text_file(file).find(R"("Target":0)") != std::string::npos);
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        check(0);
    }

    TEST_CASE("regression - #429 old numbers wait for their class when another script joins or leaves the object") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        const auto entity_of = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        REQUIRE(runtime.backend() == scripting::script_backend::NULL_HOST);
        const u64 old = entity_of(target).to_u64();
        const auto fields = core::json::object({{"Target", old}});
        REQUIRE(runtime.add_script(entity_of(holder), "Game.First", fields.root()).is_valid());
        REQUIRE(runtime.add_script(entity_of(holder), "Game.Companion", fields.root()).is_valid());
        REQUIRE(runtime.add_script(entity_of(holder), "Game.Follower", fields.root()).is_valid());
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        const auto before = runtime.serialize_entity_scripts(entity_of(holder));
        CONJURE_REQUIRE_OK(before);
        const auto scripts = before->root()["scripts"];
        REQUIRE(scripts.size() == 3);
        auto kept = core::json::document::array();
        SUBCASE("the first leaves") {}
        SUBCASE("another joins in front") {
            kept.push_back(core::json::object({{"class", "Game.New"}, {"fields", fields.root()}}));
            kept.push_back(scripts[0]);
        }
        kept.push_back(scripts[1]);
        kept.push_back(scripts[2]);
        const auto changed = core::json::object({{"scripts", kept.root()}});
        CONJURE_REQUIRE_OK(runtime.deserialize_entity_scripts(entity_of(holder), changed.root()));
        auto &host = static_cast<scripting::null_script_host &>(runtime.host());
        host.add_fake_class(follower_class());
        host.add_fake_class(follower_class("Game.Companion"));
        CONJURE_REQUIRE_OK(runtime.load_game_assembly({}));
        const auto after = runtime.serialize_entity_scripts(entity_of(holder));
        CONJURE_REQUIRE_OK(after);
        usize followers = 0;
        for (const auto entry : after->root()["scripts"]) {
            const auto name = entry["class"].as_string();
            const bool known = name == "Game.Follower" || name == "Game.Companion";
            followers += known ? 1 : 0;
            CAPTURE(entry["class"].as_string());
            REQUIRE(entry["fields"]["Target"].is_integer());
            CHECK(entry["fields"]["Target"].as_u64() == (known ? ecs::NULL_ENTITY.to_u64() : old));
        }
        CHECK(followers == 2);
    }

    TEST_CASE("regression - #429 Locate checks a Missing Script's old numbers against the renamed class") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        const auto entity_of = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        REQUIRE(runtime.backend() == scripting::script_backend::NULL_HOST);
        const u64 old = entity_of(target).to_u64();
        const auto fields = core::json::object({
          {"Target", old}, {"Others", core::json::array({old, old})}, {"Unknown", old}
        });
        REQUIRE(runtime.add_script(entity_of(holder), "Game.Old", fields.root()).is_valid());
        // Locate can give this entry the class of a neighbour that also has a pending check.
        const auto neighbour = core::json::object({{"Target", entity_of(holder).to_u64()}});
        REQUIRE(runtime.add_script(entity_of(holder), "Game.Companion", neighbour.root()).is_valid());
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        const u64 edited = entity_of(target).to_u64();
        REQUIRE(edited != old);
        (void) editor.ok("component.set", core::json::object({
          {"entity", holder}, {"path", "script.scripts[0].fields.Others[1]"}, {"value", edited},
        }));
        const auto locate = [&]() {
            const auto result = editor.ok("script.relink", core::json::object({
              {"from", "Game.Old"}, {"to", "Game.Follower"}
            }));
            REQUIRE(result.root()["changed"].as_u64() == 1);
        };
        auto &host = static_cast<scripting::null_script_host &>(runtime.host());
        host.add_fake_class(follower_class());
        host.add_fake_class(follower_class("Game.Companion"));
        SUBCASE("Locate finds the new class already loaded") {
            CONJURE_REQUIRE_OK(runtime.load_game_assembly({}));
            locate();
        }
        SUBCASE("the renamed class first loads after Locate") {
            locate();
            const auto waiting = runtime.serialize_entity_scripts(entity_of(holder));
            CONJURE_REQUIRE_OK(waiting);
            REQUIRE(waiting->root()["scripts"][0]["fields"]["Target"].as_u64() == old);
            CONJURE_REQUIRE_OK(runtime.load_game_assembly({}));
        }
        const auto scripts = runtime.serialize_entity_scripts(entity_of(holder));
        CONJURE_REQUIRE_OK(scripts);
        const auto entries = scripts->root()["scripts"];
        REQUIRE(entries.size() == 2);
        CHECK(entries[0]["class"].as_string() == "Game.Follower");
        const auto stored = entries[0]["fields"];
        REQUIRE(stored["Target"].is_integer());
        CHECK(stored["Target"].as_u64() == ecs::NULL_ENTITY.to_u64());
        REQUIRE(stored["Others"].size() == 2);
        CHECK(stored["Others"][0].as_u64() == ecs::NULL_ENTITY.to_u64());
        CHECK(stored["Others"][1].as_u64() == edited);
        CHECK(stored["Unknown"].as_u64() == old);
        REQUIRE(entries[1]["fields"]["Target"].is_integer());
        CHECK(entries[1]["fields"]["Target"].as_u64() == ecs::NULL_ENTITY.to_u64());
    }

    TEST_CASE("regression - #429 component commands mark Missing Script references before saving") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        const auto entity_of = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        REQUIRE(runtime.backend() == scripting::script_backend::NULL_HOST);
        const auto first = entity_of(target).to_u64();
        const auto ref = [&target](std::string_view pointer) {
            return core::json::object({{"pointer", pointer}, {"guid", target}});
        };
        const auto value = core::json::document::parse(
          R"({"scripts":[{"class":"Game.Other","fields":{"Target":7}},{"class":"Game.Follower",)"
          R"("fields":{"Target":11,"Others":[0,0],"a/b~":0,"Unknown":9}}]})"
        );
        CONJURE_REQUIRE_OK(value);
        auto partial = value.value();
        REQUIRE(partial.set_pointer("/scripts/1/fields/Others/1", 12));
        CHECK(editor.fail("component.add", core::json::object({
          {"entity", holder}, {"type", "script"}, {"value", partial},
          {"entityRefs", core::json::array({ref("/scripts/1/fields/Others/0")})},
        })) == protocol_error_code::INVALID_ARGS);
        const auto added = editor.ok("component.add", core::json::object({
          {"entity", holder}, {"type", "script"}, {"value", value.value()},
          {"entityRefs", core::json::array({
            ref("/scripts/1/fields/Others/0"),
            core::json::object({{"pointer", "/scripts/1/fields/Others/1"}, {"guid", nullptr}}),
            ref("/scripts/1/fields/a~1b~0"),
          })},
        }));
        const auto entries = added.root()["value"]["scripts"];
        REQUIRE(entries.size() == 2);
        CHECK_FALSE(entries[0]["entityFields"].is_valid());
        REQUIRE(entries[1]["entityFields"].size() == 2);
        CHECK(entries[1]["entityFields"][0].as_string() == "Others");
        CHECK(entries[1]["entityFields"][1].as_string() == "a/b~");
        const auto edited = editor.ok("component.set", core::json::object({
          {"entity", holder}, {"path", "script.scripts[1].fields.Target"}, {"value", 0},
          {"entityRefs", core::json::array({ref("")})},
        }));
        CHECK(edited.root()["previous"].as_u64() == 11);
        (void) editor.ok("history.undo");
        const auto undone = runtime.serialize_entity_scripts(entity_of(holder));
        CONJURE_REQUIRE_OK(undone);
        CHECK(undone->root()["scripts"][1]["fields"]["Target"].as_u64() == 11);
        CHECK(undone->root()["scripts"][1]["entityFields"].size() == 2);
        (void) editor.ok("history.redo");
        const auto marked = runtime.serialize_entity_scripts(entity_of(holder));
        CONJURE_REQUIRE_OK(marked);
        const auto names = marked->root()["scripts"][1]["entityFields"];
        REQUIRE(names.size() == 3);
        CHECK(names[1].as_string() == "Target");
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        const auto reopened = entity_of(target).to_u64();
        REQUIRE(reopened != first);
        REQUIRE(reopened != ecs::NULL_ENTITY.to_u64());
        auto &host = static_cast<scripting::null_script_host &>(runtime.host());
        host.add_fake_class(follower_class());
        CONJURE_REQUIRE_OK(runtime.load_game_assembly({}));
        const auto scripts = runtime.serialize_entity_scripts(entity_of(holder));
        CONJURE_REQUIRE_OK(scripts);
        CHECK(scripts->root()["scripts"][0]["fields"]["Target"].as_u64() == 7);
        const auto stored = scripts->root()["scripts"][1]["fields"];
        CHECK(stored["Target"].as_u64() == reopened);
        CHECK(stored["Others"][0].as_u64() == reopened);
        CHECK(stored["Others"][1].as_u64() == ecs::NULL_ENTITY.to_u64());
        CHECK(stored["a/b~"].as_u64() == reopened);
        CHECK(stored["Unknown"].as_u64() == 9);
    }

    TEST_CASE("regression - #429 only an unnamed integer zero can share a new Missing Script list mark") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        const auto get = core::json::object({{"entity", holder}, {"path", "script"}});
        const auto refs = [&target](std::string_view pointer) {
            return core::json::array({core::json::object({{"pointer", pointer}, {"guid", target}})});
        };
        const auto script = [](i32 other) {
            const auto fields = core::json::object({{"Others", core::json::array({0, other})}});
            const auto entry = core::json::object({{"class", "Game.Missing"}, {"fields", fields}});
            return core::json::object({{"scripts", core::json::array({entry})}});
        };
        const auto add = [&](i32 other) {
            return core::json::object({
              {"entity", holder}, {"type", "script"}, {"value", script(other)},
              {"entityRefs", refs("/scripts/0/fields/Others/0")},
            });
        };
        const auto set = core::json::object({
          {"entity", holder}, {"path", "script.scripts[0].fields.Others[0]"}, {"value", 0}, {"entityRefs", refs("")},
        });
        const auto &history = editor.context().undo();
        SUBCASE("add") {
            const u64 revision = history.revision();
            for (const i32 other : {-1, 12}) {
                CAPTURE(other);
                CHECK(editor.fail("component.add", add(other)) == protocol_error_code::INVALID_ARGS);
                CHECK(editor.fail("component.get", get) == protocol_error_code::COMPONENT_NOT_FOUND);
                CHECK(history.revision() == revision);
            }
            (void) editor.ok("component.add", add(0));
        }
        SUBCASE("set a leaf") {
            for (const i32 other : {-1, 12, 0}) {
                CAPTURE(other);
                (void) editor.ok("component.add", core::json::object({
                  {"entity", holder}, {"type", "script"}, {"value", script(other)},
                }));
                if (other == 0) {
                    (void) editor.ok("component.set", set);
                    break;
                }
                const auto before = editor.ok("component.get", get);
                const u64 revision = history.revision();
                CHECK(editor.fail("component.set", set) == protocol_error_code::INVALID_ARGS);
                CHECK(editor.ok("component.get", get).root()["value"] == before.root()["value"]);
                CHECK(history.revision() == revision);
                (void) editor.ok("component.remove", core::json::object({{"entity", holder}, {"type", "script"}}));
            }
        }
        const auto after = editor.ok("component.get", get);
        const auto entry = after.root()["value"]["scripts"][0];
        REQUIRE(entry["entityFields"].size() == 1);
        CHECK(entry["entityFields"][0].as_string() == "Others");
        const auto list = entry["fields"]["Others"];
        REQUIRE(list.size() == 2);
        CHECK(list[0].as_u64() == editor.scene().find_guid(core::uuid::parse(target).value()).to_u64());
        CHECK(list[1].is_integer());
        CHECK(list[1].as_u64(1) == 0);
    }

    TEST_CASE("regression - #429 Missing Script refuses entityRefs a field mark cannot describe") {
        editor_test::headless_editor editor = {};
        const auto holder = editor.create_entity("Holder");
        const auto target = editor.create_entity("Target");
        const auto get = core::json::object({{"entity", holder}, {"path", "script"}});
        const auto value = core::json::document::parse(
          R"({"scripts":[{"class":"Game.Missing","fields":{"Map":{"0":0},"":0}}]})"
        );
        CONJURE_REQUIRE_OK(value);
        const auto add = core::json::object({{"entity", holder}, {"type", "script"}, {"value", value.value()}});
        const auto &history = editor.context().undo();
        const auto refuse = [&](
          std::string_view command,
          core::json::document args,
          std::string_view pointer,
          std::string_view reason
        ) {
            CAPTURE(pointer);
            const u64 revision = history.revision();
            args.set("entityRefs", core::json::array({core::json::object({{"pointer", pointer}, {"guid", target}})}));
            const auto response = editor.send(command, std::move(args));
            CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(response.errorMessage.find(reason) != std::string::npos);
            CHECK(history.revision() == revision);
        };
        refuse("component.add", add, "/scripts/0/fields/Map/0", "Map");
        refuse("component.add", add, "/scripts/0/fields/", "empty field name");
        CHECK(editor.fail("component.get", get) == protocol_error_code::COMPONENT_NOT_FOUND);

        // The same data remains editable as ordinary JSON without a request to store a link.
        (void) editor.ok("component.add", add);
        auto fields = core::json::document::from_value(value->root()["scripts"][0]["fields"]);
        REQUIRE(fields.set_pointer("/Map/0", 17));
        REQUIRE(fields.set_pointer("/", 23));
        const auto set = core::json::object({
          {"entity", holder}, {"path", "script.scripts[0].fields"}, {"value", fields},
        });
        const auto before = editor.ok("component.get", get);
        refuse("component.set", set, "/Map/0", "Map");
        refuse("component.set", set, "/", "empty field name");
        CHECK(editor.ok("component.get", get).root()["value"] == before.root()["value"]);
        (void) editor.ok("component.set", set);
        const auto after = editor.ok("component.get", get);
        CHECK(after.root()["value"]["scripts"][0]["fields"] == fields.root());
    }

    TEST_CASE("regression - #429 a legacy prefab script is clean on placement and after Revert") {
        editor_test::headless_editor editor = {};
        const auto entity_of = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        const u64 outside = entity_of(editor.create_entity("Outside")).to_u64();
        const std::string holder = editor.create_entity("Holder");
        const ecs::entity child = entity_of(editor.create_entity("Child", holder));
        set_known_script_classes(editor, {follower_class()});
        scripting::script_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        const auto fields = core::json::object({
          {"Target", outside},
          {"Others", core::json::array({outside, child.to_u64()})},
          {"Unknown", outside},
        });
        REQUIRE(runtime.add_script(entity_of(holder), "Game.Follower", fields.root()).is_valid());

        // The session payload has the same mix of real and local ids as an old prefab file.
        core::json::writer out = {};
        CONJURE_REQUIRE_OK(scene::scene_serializer::save_subtree(editor.scene(), entity_of(holder), out));
        const std::string text = out.finish();
        const std::string oldTarget = std::format("\"Target\":{}", outside);
        REQUIRE(text.find(oldTarget) != std::string::npos);
        REQUIRE(text.find(R"("entityFields":["Others","Target"])") != std::string::npos);
        SUBCASE("known class") {
            REQUIRE(runtime.classes().find(scripting::script_name_hash("Game.Follower")) != nullptr);
        }
        SUBCASE("marked Missing Script") {
            set_known_script_classes(editor, {});
        }

        const auto session = core::json::document::parse(text);
        CONJURE_REQUIRE_OK(session);
        const auto restored = scene::scene_serializer::instantiate_subtree(
          editor.scene(), session->root(), ecs::NULL_ENTITY, false
        );
        CONJURE_REQUIRE_OK(restored);
        const auto copied = runtime.serialize_entity_scripts(restored.value());
        CONJURE_REQUIRE_OK(copied);
        CHECK(copied->root()["scripts"][0]["fields"]["Target"].as_u64() == outside);
        CHECK(copied->root()["scripts"][0]["fields"]["Others"][0].as_u64() == outside);

        const auto file = editor.project_directory() / "assets/legacy.prefab.json";
        write_file(file, text);
        scan_assets(editor);
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto prefab = database.find_by_path("assets://legacy.prefab.json");
        REQUIRE(prefab.has_value());
        // The scan only finds the file. Placing needs what its import makes.
        (void) editor.ok("asset.reimport", core::json::object({{"asset", prefab->to_string()}}));
        const auto placed = editor.ok("prefab.instantiate", core::json::object({{"prefab", prefab->to_string()}}));
        const std::string guid(placed.root()["guids"][0].as_string());
        const auto &world = editor.scene().world();
        const auto &instance = CONJURE_REQUIRE_NOT_NULL(world.get<scene::prefab_instance>(entity_of(guid)));
        const auto &asset = CONJURE_REQUIRE_NOT_NULL(instance.prefab.get());
        const scene::prefab_document resident{asset.name, asset.archive};
        const auto written = [](const scene::prefab_document &document) {
            core::json::writer writer = {};
            CONJURE_REQUIRE_OK(scene::scene_serializer::write_prefab(document, writer));
            return writer.finish();
        };
        const std::string before = written(resident);
        REQUIRE(before.find(oldTarget) != std::string::npos);
        const auto check_clean = [&]() {
            const ecs::entity root = entity_of(guid);
            const auto children = editor.scene().tree().children_of(root);
            REQUIRE(children.size() == 1);
            const auto scripts = runtime.serialize_entity_scripts(root);
            CONJURE_REQUIRE_OK(scripts);
            const auto live = scripts->root()["scripts"][0]["fields"];
            REQUIRE(live["Target"].is_integer());
            CHECK(live["Target"].as_u64() == 0);
            REQUIRE(live["Others"].size() == 2);
            CHECK(live["Others"][0].as_u64() == 0);
            CHECK(live["Others"][1].as_u64() == children.front().to_u64());
            CHECK(live["Unknown"].as_u64() == outside);
            const auto changes = scene::prefab::diff(editor.scene(), root);
            CONJURE_REQUIRE_OK(changes);
            CHECK(changes->empty());
            const auto applied = scene::prefab::apply(editor.scene(), root);
            CONJURE_REQUIRE_OK(applied);
            CHECK(written(applied.value()).find(R"("Target":0)") != std::string::npos);
            CHECK(written(resident) == before);
            CHECK(editor_test::read_text_file(file) == text);
        };
        check_clean();

        const ecs::entity root = entity_of(guid);
        auto changed = runtime.serialize_entity_scripts(root);
        CONJURE_REQUIRE_OK(changed);
        REQUIRE(changed->set_pointer("/scripts/0/fields/Others/1", root.to_u64()));
        CONJURE_REQUIRE_OK(runtime.deserialize_entity_scripts(root, changed->root()));
        const auto changes = scene::prefab::diff(editor.scene(), root);
        CONJURE_REQUIRE_OK(changes);
        REQUIRE(changes->entries.size() == 1);
        const auto &entry = changes->entries.front();
        CHECK(entry.instanceEntity == root);
        CHECK(entry.kind == scene::entity_diff_kind::MODIFIED);
        REQUIRE(entry.components.size() == 1);
        CHECK(entry.components.front() == core::string_id(scripting::SCRIPT_COMPONENT_NAME));
        const auto reverted = editor.ok("prefab.revert", core::json::object({{"entity", guid}}));
        CHECK(reverted.root()["overrides"].as_i64(-1) == 1);
        check_clean();

        // The same number in an unrelated field is real data. Clearing it is a separate override.
        const ecs::entity replacement = entity_of(guid);
        auto unrelated = runtime.serialize_entity_scripts(replacement);
        CONJURE_REQUIRE_OK(unrelated);
        REQUIRE(unrelated->set_pointer("/scripts/0/fields/Unknown", 0));
        CONJURE_REQUIRE_OK(runtime.deserialize_entity_scripts(replacement, unrelated->root()));
        const auto edited = scene::prefab::diff(editor.scene(), replacement);
        CONJURE_REQUIRE_OK(edited);
        REQUIRE(edited->entries.size() == 1);
        REQUIRE(edited->entries.front().components.size() == 1);
        CHECK(edited->entries.front().components.front() == core::string_id(scripting::SCRIPT_COMPONENT_NAME));
        CHECK(written(resident) == before);
        CHECK(editor_test::read_text_file(file) == text);
    }

    TEST_CASE("regression - #424 a prefab instance whose script's class is not loaded is no changed one") {
        editor_test::headless_editor editor = {};
        const std::string holder = editor.create_entity("Holder");
        const std::string target = editor.create_entity("Target", holder);
        const auto entity_of = [&editor](const std::string &guid) {
            return editor.scene().find_guid(core::uuid::parse(guid).value());
        };
        const auto reference_of = [&editor](const std::string &guid) {
            const core::json::document value =
              editor.ok("component.get", core::json::object({{"entity", guid}, {"path", "script"}}));
            return ecs::entity::from_u64(value.root()["value"]["scripts"][0]["fields"]["Target"].as_u64());
        };
        const auto changes = [&editor, &entity_of, &holder]() {
            const core::result<scene::prefab_diff> result = scene::prefab::diff(editor.scene(), entity_of(holder));
            CONJURE_REQUIRE_OK(result);
            return result->entries.size();
        };
        set_known_script_classes(editor, {follower_class()});
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder},
          {"className", "Game.Follower"},
          {"fields", core::json::object({{"Target", entity_of(target).to_u64()}})},
        }));
        const core::json::document created =
          editor.ok("prefab.create", core::json::object({{"entity", holder}, {"path", "holder"}}));
        const std::string prefab = std::string(created.root()["uuid"].as_string());
        REQUIRE(changes() == 0);
        (void) editor.ok("scene.save");

        set_known_script_classes(editor, {});
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        CHECK(reference_of(holder) == entity_of(target));
        CHECK(changes() == 0);
        // A copy placed now refers to its own child.
        const core::json::document placed =
          editor.ok("prefab.instantiate", core::json::object({{"prefab", prefab}}));
        const std::string copy = std::string(placed.root()["guids"][0].as_string());
        const std::span<const ecs::entity> children = editor.scene().tree().children_of(entity_of(copy));
        REQUIRE(children.size() == 1);
        CHECK(reference_of(copy) == children.front());

        // The class loads after the scene, as it does when the editor compiles in the background.
        set_known_script_classes(editor, {follower_class()});
        CHECK(changes() == 0);
        CHECK(reference_of(holder) == entity_of(target));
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
        // No build output yet: the reply says so instead of blaming a compilation that never ran (F511, F702). It is
        // the Debug output that is missing until a compile succeeded.
        const std::filesystem::path root = editor.context().project()->root_directory();
        const protocol_response missing = editor.send("script.reload");
        REQUIRE_FALSE(missing.ok);
        CHECK(missing.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(missing.errorMessage.find("script.compile") != std::string::npos);
        const std::filesystem::path debug = engine::built_game_assembly(root, "Debug");
        CHECK(missing.errorMessage.find(debug.generic_string()) != std::string::npos);
        // A compile that succeeded moves the default to its configuration's output.
        editor.context().set_last_script_configuration("Release");
        const protocol_response release = editor.send("script.reload");
        REQUIRE_FALSE(release.ok);
        CHECK(release.errorCode == protocol_error_code::PATH_NOT_FOUND);
        const std::filesystem::path built = engine::built_game_assembly(root, "Release");
        CHECK(release.errorMessage.find(built.generic_string()) != std::string::npos);

        // A file nobody can say was built from the project's scripts is not loaded.
        write_file(built, "not really an assembly");
        const protocol_response unknown = editor.send("script.reload");
        REQUIRE_FALSE(unknown.ok);
        CHECK(unknown.errorCode == protocol_error_code::STALE_STATE);
        CHECK(unknown.errorMessage.find("run script.compile first") != std::string::npos);

        // The null host loads any file that exists. The first load of a fresh runtime is not a reload.
        editor_test::write_script_build(root, "", "Release");
        const core::json::document first = editor.ok("script.reload");
        const core::json::document second = editor.ok("script.reload");
        CHECK(first.root()["assembly"].as_string() == built.generic_string());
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
        write_file(scripts_folder(editor) / "Latin.cs", "// Jos\xE9\n");
        const protocol_response response = editor.send("script.read", core::json::object({{"path", "Latin.cs"}}));
        REQUIRE(response.ok);
        const core::result<protocol_response> parsed = parse_response(serialise(response));
        CONJURE_REQUIRE_OK(parsed);
        CHECK(parsed.value().result.root()["source"].as_string() == "// Jos\xEF\xBF\xBD\n");
        CHECK(parsed.value().result.root()["path"].as_string() == "assets://scripts/Latin.cs");
    }

    TEST_CASE("regression - code sweep F089 script.create and script.delete while playing are undone after play.stop") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = scripts_folder(editor);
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
        CHECK(std::filesystem::is_regular_file(game_project(editor)));
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(scripts / "Live.cs") == liveSource);
        CHECK_FALSE(std::filesystem::exists(scripts / "Old.cs"));
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - code sweep L-hands-4 a script.compile that succeeds makes script.reload load its output") {
        // compile_task records a successful build and not a failed one. The fake dotnet stands in for the SDK: its
        // build writes no assembly, so the test writes each one a real build would.
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.context().project()->root_directory();
        (void) editor.ok("script.create", core::json::object({{"name", "Compiled"}}));
        const auto loaded_path = [](const core::json::document &reply) {
            return std::filesystem::path(std::string(reply.root()["assembly"].as_string()));
        };
        const std::filesystem::path debug = engine::built_game_assembly(root, "Debug");
        editor_test::write_script_build(root);
        REQUIRE(loaded_path(editor.ok("script.reload")) == debug);

        const std::filesystem::path release = engine::built_game_assembly(root, "Release");
        write_file(release, "the Release build");
        const testing::temp_directory built("editor_script_compile_succeeds");
        editor_test::use_building_dotnet(editor, built);
        editor_test::write_build_list(editor);
        const protocol_response compiled =
          editor.send("script.compile", core::json::object({{"configuration", "Release"}}));
        REQUIRE_MESSAGE(compiled.ok, compiled.errorMessage);
        CHECK(compiled.result.root()["succeeded"].as_bool(false));
        CHECK(editor.context().last_script_configuration() == "Release");
        CHECK(loaded_path(editor.ok("script.reload")) == release);

        // A failed build records nothing: the next script.reload still loads the last good build.
        const testing::temp_directory failing("editor_script_compile_fails");
        editor_test::use_fake_dotnet(editor, failing, "when build exit 1\necho 10.0.100\n");
        const protocol_response failed =
          editor.send("script.compile", core::json::object({{"configuration", "Debug"}}));
        const bool failedBuildSucceeded = failed.ok && failed.result.root()["succeeded"].as_bool(false);
        CHECK_FALSE(failedBuildSucceeded);
        CHECK(editor.context().last_script_configuration() == "Release");
        CHECK(loaded_path(editor.ok("script.reload")) == release);
    }

    TEST_CASE("script.reload - names what changed since the build and takes no assembly") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.context().project()->root_directory();
        (void) editor.ok("script.create", core::json::object({{"name", "Compiled"}}));
        editor_test::write_script_build(root);
        (void) editor.ok("script.reload");
        write_file(engine::game_project_file(root), "<Project Sdk=\"Microsoft.NET.Sdk\" />\n");
        const protocol_response stale = editor.send("script.reload");
        REQUIRE_FALSE(stale.ok);
        CHECK(stale.errorCode == protocol_error_code::STALE_STATE);
        CAPTURE(stale.errorMessage);
        CHECK(stale.errorMessage.find("Game.csproj changed: run script.compile first") != std::string::npos);
        CHECK(editor.fail(
          "script.reload",
          core::json::object({{"assembly", "managed/Game.dll"}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("regression - code sweep L-hands-4 project.open clears the build default of script.reload") {
        editor_test::headless_editor editor = {};
        editor.context().set_last_script_configuration("Release");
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
        CHECK(editor.context().last_script_configuration() == "Debug");
    }
#endif

    TEST_CASE("script.write - a script may lie anywhere in the assets, and its path says so") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        const core::json::document written = editor.ok(
          "script.write",
          editor_test::script_write_args("assets://enemies/Slime.cs", "namespace Game; class Slime { }\n")
        );
        CHECK(written.root()["path"].as_string() == "assets://enemies/Slime.cs");
        CHECK(std::filesystem::is_regular_file(assets / "enemies" / "Slime.cs"));
        CHECK(std::filesystem::is_regular_file(assets / "enemies" / "Slime.cs.meta"));
        // The same file by its absolute path.
        const core::json::document read = editor.ok(
          "script.read",
          core::json::object({{"path", (assets / "enemies" / "Slime.cs").generic_string()}})
        );
        CHECK(read.root()["path"].as_string() == "assets://enemies/Slime.cs");
        CHECK(editor.ok("script.list").root()["scripts"][0]["path"].as_string() == "assets://enemies/Slime.cs");

        // A relative path starts in assets/scripts. One that means another folder is answered with the form to use.
        for (const std::string_view path : {"assets/enemies/Slime.cs", "../enemies/Slime.cs"}) {
            CAPTURE(path);
            const protocol_response refused = editor.send("script.write", editor_test::script_write_args(path, "// x"));
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(refused.errorMessage == std::format("Write assets://enemies/Slime.cs instead of {}.", path));
        }
        CHECK_FALSE(std::filesystem::exists(assets / "scripts" / "assets"));
        CHECK(editor_test::read_text_file(assets / "enemies" / "Slime.cs") == "namespace Game; class Slime { }\n");
    }

    TEST_CASE("script.create / script.delete - the .meta file and the record come and go with the script") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = scripts_folder(editor);
        const assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        constexpr std::string_view MOVER = "assets://scripts/Mover.cs";

        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::string meta = editor_test::read_text_file(scripts / "Mover.cs.meta");
        CHECK(database->find_by_path(MOVER).has_value());
        (void) editor.ok("history.undo");
        CHECK(tree_entries(scripts).empty());
        CHECK_FALSE(database->find_by_path(MOVER).has_value());
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(scripts / "Mover.cs.meta") == meta);
        CHECK(database->find_by_path(MOVER).has_value());

        // A deleted script comes back as the asset it was.
        (void) editor.ok("script.delete", core::json::object({{"path", "Mover.cs"}}));
        CHECK(tree_entries(scripts).empty());
        CHECK_FALSE(database->find_by_path(MOVER).has_value());
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(scripts / "Mover.cs.meta") == meta);
        CHECK(database->find_by_path(MOVER).has_value());
    }

    TEST_CASE("script.create - Game.csproj compiles the folder project.json names as assets_root") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory other = {};
        const core::json::document where = core::json::object({{"path", other.path().generic_string()}});
        (void) editor.ok(
          "project.create",
          core::json::object({{"path", other.path().generic_string()}, {"name", "Other"}})
        );
        const std::filesystem::path description = other.path() / "Other.cnjr";
        const std::string text = editor_test::read_text_file(description);
        const std::string named = R"("assets_root": "assets")";
        REQUIRE(count_occurrences(text, named) == 1);
        const auto open_with = [&](std::string_view folder) {
            write_file(description, core::str::replace_all(text, named, std::format(R"("assets_root": "{}")", folder)));
            editor.trust_project(other.path());
            (void) editor.ok("project.open", where);
            editor.pump(1);     // the engine restarts on the next frame
            REQUIRE(editor.ok("project.info").root()["name"].as_string() == "Other");
        };
        SUBCASE("another name") {
            open_with("content");
            const core::json::document created = editor.ok("script.create", core::json::object({{"name", "Mover"}}));
            CHECK(created.root()["path"].as_string() == "assets://scripts/Mover.cs");
            CHECK(std::filesystem::is_regular_file(other.path() / "content" / "scripts" / "Mover.cs"));
            const std::string project = editor_test::read_text_file(other.path() / "Game.csproj");
            CHECK(project.find("Include=\"content/**/*.cs\"") != std::string::npos);
            CHECK(project.find("assets/") == std::string::npos);
        }
        SUBCASE("a folder outside the project") {
            open_with("../shared");
            const protocol_response refused = editor.send("script.create", core::json::object({{"name", "Mover"}}));
            REQUIRE_FALSE(refused.ok);
            CAPTURE(refused.errorMessage);
            CHECK(refused.errorCode == protocol_error_code::NOT_AVAILABLE);
            CHECK(refused.errorMessage.find("assets_root") != std::string::npos);
            CHECK_FALSE(std::filesystem::exists(other.path() / "Game.csproj"));
        }
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.compile - the Console names the scripts no build takes, and why") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = scripts_folder(editor);
        const testing::temp_directory tools("editor_script_compile_left_out");
        editor_test::use_building_dotnet(editor, tools);
        const editor_test::info_log_scope infoLines = {};
        SUBCASE("only a script outside the assets") {
            write_file(editor.project_directory() / "Swing.cs", "class Swing { }");
            const protocol_response response = editor.send("script.compile");
            REQUIRE_FALSE(response.ok);
            CHECK(response.errorCode == protocol_error_code::PATH_NOT_FOUND);
            CHECK(response.errorMessage == "There are no scripts in assets/.");
            CHECK(editor.log().contains(
              core::log_level::WARN,
              "Swing.cs is outside assets, so it isn't compiled."
            ));
        }
        SUBCASE("scripts written straight to disk") {
            write_file(scripts / "Old.CS", "class Old { }");
            scan_assets(editor);
            write_file(scripts / "Mover.cs", "class Mover { }");
            write_file(scripts / "obj" / "Made.cs", "class Made { }");
            scan_assets(editor);
            editor_test::write_build_list(editor);
            REQUIRE(editor.ok("script.compile").root()["succeeded"].as_bool());
            // Nothing had made the project file or the records.
            CHECK(std::filesystem::is_regular_file(game_project(editor)));
            CHECK(std::filesystem::is_regular_file(scripts / "Mover.cs.meta"));
            CHECK(editor.log().contains(
              core::log_level::WARN,
              "Not compiled: Made.cs (in a folder named bin or obj, where builds write their output)."
            ));
            const bool isLeftOut = CONJURE_PLATFORM_WINDOWS == 0;    // Windows finds *.cs in either case
            CHECK(editor.log().contains(
              core::log_level::WARN,
              "Not compiled: Old.CS (the ending is not .cs in lower case)."
            ) == isLeftOut);
            CHECK(editor.log().contains(
              core::log_level::INFO,
              isLeftOut ? "Compiling 1 script in assets/." : "Compiling 2 scripts in assets/."
            ));
        }
        SUBCASE("a class in two files") {
            write_file(scripts / "Mover.cs", "namespace Game; class Mover { } partial class Part { }");
            write_file(scripts / "Copy.cs", "namespace Game; class Mover { } partial class Part { }");
            editor_test::write_build_list(editor);
            (void) editor.ok("script.compile");
            CHECK(editor.log().contains(
              core::log_level::WARN,
              "Copy.cs and Mover.cs both declare Game.Mover. Delete or rename one."
            ));
            CHECK_FALSE(editor.log().contains(core::log_level::WARN, "Game.Part"));
        }
    }

    TEST_CASE("script.compile - compiles scripts anywhere in the assets of a project without Game.csproj, and names "
              "what changed since [dotnet][slow]" * doctest::timeout(600)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE_MESSAGE(editor_test::dotnet_available(), "no dotnet answers --version: the [dotnet] case cannot run");
        editor_test::headless_editor editor = {};
        editor.context().set_dotnet_executable("dotnet");
        const editor_test::info_log_scope infoLines = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        write_file(assets / "enemies" / "Slime.cs", "namespace Game; public class Slime { }\n");
        write_file(assets / "scripts" / "Swing.cs", "namespace Game; public class Swing { }\n");
        const auto compile = [&editor]() {
            const protocol_response response = editor.send("script.compile");
            REQUIRE_MESSAGE(response.ok, response.errorMessage << " " << response.errorDetails.to_string());
            return editor_test::read_text_file(built_game(editor, "Debug"));
        };
        const std::string first = compile();
        CHECK(first.find("Slime") != std::string::npos);
        CHECK(first.find("Swing") != std::string::npos);

        write_file(assets / "enemies" / "Slime.cs", "namespace Game; public class Slime { public int Jumps; }\n");
        write_file(assets / "scripts" / "Coin.cs", "namespace Game; public class Coin { }\n");
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(assets / "scripts" / "Swing.cs", error));
        const std::string second = compile();
        CHECK(second.find("Jumps") != std::string::npos);
        CHECK(second.find("Coin") != std::string::npos);
        CHECK(second.find("Swing") == std::string::npos);
        CHECK(editor.log().contains(
          core::log_level::INFO,
          "Compiling 2 scripts in assets/. Changed: Slime.cs. New: Coin.cs. Removed: Swing.cs."
        ));
        // Nothing of a build lies among the assets.
        const std::vector<std::string> scripts = {"Coin.cs", "Coin.cs.meta", "Swing.cs.meta"};
        CHECK(tree_entries(assets / "scripts") == scripts);
    }

    TEST_CASE("script.compile - refuses scripts in a linked folder before dotnet starts and keeps the last build "
              "[dotnet][slow]" * doctest::timeout(600)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE_MESSAGE(editor_test::dotnet_available(), "no dotnet answers --version: the [dotnet] case cannot run");
        const testing::temp_directory shared("editor_script_compile_shared");
        editor_test::headless_editor editor = {};
        editor.context().set_dotnet_executable("dotnet");
        editor.log().allow_errors();
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}, {"template", "Empty"}}));
        const protocol_response first = editor.send("script.compile");
        REQUIRE_MESSAGE(first.ok, first.errorMessage << " " << first.errorDetails.to_string());
        const std::string built = editor_test::read_text_file(built_game(editor, "Debug"));

        write_file(shared.path() / "Tool.cs", "namespace Game; public class Tool { }\n");
        REQUIRE(testing::link_folder(shared.path(), editor.project_directory() / "assets" / "tools") == "");
        const protocol_response response = editor.send("script.compile");
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::COMPILE_FAILED);
        CHECK(response.errorMessage ==
              "assets/tools is a link to another folder. Scripts in it don't compile. Put the files themselves into "
              "assets/.");
        CHECK(editor_test::read_text_file(built_game(editor, "Debug")) == built);
    }

    TEST_CASE("script.compile - builds in a project folder with an apostrophe and a space in its name [dotnet][slow]"
      * doctest::timeout(600)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE_MESSAGE(editor_test::dotnet_available(), "no dotnet answers --version: the [dotnet] case cannot run");
        editor_test::headless_editor_options options = {};
        options.projectFolder = [](const testing::temp_directory &directory) {
            const std::filesystem::path folder = directory.path() / "Maker's game";
            std::error_code failure = {};
            std::filesystem::create_directories(folder, failure);
            REQUIRE_FALSE(failure);
            return folder;
        };
        editor_test::headless_editor editor(options);
        editor.context().set_dotnet_executable("dotnet");
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}, {"template", "Empty"}}));
        const protocol_response response = editor.send("script.compile");
        REQUIRE_MESSAGE(response.ok, response.errorMessage << " " << response.errorDetails.to_string());
        CHECK(editor_test::read_text_file(built_game(editor, "Debug")).find("Mover") != std::string::npos);
    }

    TEST_CASE("script.compile - names what the Assets panel can't list before dotnet starts") {
        // The dotnet of this editor can't be started, which would be the answer otherwise.
        editor_test::headless_editor editor = {};
        const std::filesystem::path assets = editor.project_directory() / "assets";
        const testing::temp_directory shared("editor_script_compile_links");
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        REQUIRE(editor.fail("script.compile") == protocol_error_code::NOT_AVAILABLE);
        std::string expected = "";
        SUBCASE("a folder with # in its name") {
            write_file(assets / "C#" / "Player.cs", "class Player { }");
            expected = "assets/C#/Player.cs has a name the project can't use: # isn't allowed. Rename the folder C#.";
        }
        SUBCASE("a linked folder") {
            write_file(shared.path() / "deep" / "Tool.cs", "class Tool { }");
            REQUIRE(testing::link_folder(shared.path(), assets / "tools") == "");
            expected = "assets/tools is a link to another folder. Scripts in it don't compile. Put the files "
                       "themselves into assets/.";
        }
        SUBCASE("a name of the files Conjure writes for a moment") {
            write_file(assets / "Swing.tmp-1.cs", "class Swing { }");
            expected = "The Assets panel doesn't show assets/Swing.tmp-1.cs, because it leaves out the folder "
                       "assets/.conjure and every name with .tmp- in it. Move or rename the file.";
        }
        const protocol_response response = editor.send("script.compile");
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::COMPILE_FAILED);
        CHECK(response.errorMessage == expected);
    }

    TEST_CASE("script.compile - a linked folder without scripts stops no build") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory shared("editor_script_compile_pictures");
        write_file(shared.path() / "notes.txt", "x");
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        REQUIRE(testing::link_folder(shared.path(), editor.project_directory() / "assets" / "shared") == "");
        CHECK(editor.fail("script.compile") == protocol_error_code::NOT_AVAILABLE);    // the dotnet that isn't there
    }

    TEST_CASE("script.compile - assets whose scripts no build takes hold nothing to compile") {
        editor_test::headless_editor editor = {};
        write_file(scripts_folder(editor) / "obj" / "Made.cs", "class Made { }");
        scan_assets(editor);
        const protocol_response response = editor.send("script.compile");
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::PATH_NOT_FOUND);
        CHECK(response.errorMessage == "There are no scripts to compile in assets/.");
        CHECK(editor.log().contains(
          core::log_level::WARN,
          "Not compiled: Made.cs (in a folder named bin or obj, where builds write their output)."
        ));
        CHECK_FALSE(std::filesystem::exists(game_project(editor)));
    }

    TEST_CASE("script.compile - Game.csproj decides which scripts are compiled, and the build says which it took") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = scripts_folder(editor);
        const testing::temp_directory tools("editor_script_compile_own_rules");
        editor_test::use_building_dotnet(editor, tools);
        write_file(scripts / "Mover.cs", "class Mover { }");
        write_file(scripts / "Draft.cs", "class Draft { }");
        write_file(scripts / "obj" / "Made.cs", "class Made { }");
        scan_assets(editor);
        editor_test::write_build_list(editor, {scripts / "Mover.cs", scripts / "obj" / "Made.cs"});
        REQUIRE(editor.ok("script.compile").root()["succeeded"].as_bool());
        CHECK(editor.log().contains(core::log_level::WARN, "Not compiled: Draft.cs (left out by Game.csproj)."));
        CHECK_FALSE(editor.log().contains(core::log_level::WARN, "Made.cs"));
    }

    TEST_CASE("script.compile - uses no build that doesn't say what it compiled") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const testing::temp_directory tools("editor_script_compile_no_list");
        editor_test::use_fake_dotnet(editor, tools, "when build exit 0\necho 10.0.100\n");
        const std::filesystem::path list = editor.project_directory() / ".conjure" / "scripts" / "compiled.txt";
        SUBCASE("without a list") {}
        SUBCASE("with the list of the build before") {
            write_file(list, std::format("script {}\n", (scripts_folder(editor) / "Mover.cs").generic_string()));
        }
        const protocol_response response =
          editor.send("script.compile", core::json::object({{"configuration", "Release"}}));
        REQUIRE_FALSE(response.ok);
        CAPTURE(response.errorMessage);
        CHECK(response.errorCode == protocol_error_code::COMPILE_FAILED);
        CHECK(response.errorMessage.starts_with(
          "The build isn't used, because it doesn't say which scripts it compiled: "
        ));
        CHECK(editor.context().last_script_configuration() == "Debug");
        CHECK_FALSE(std::filesystem::exists(list));
    }

    TEST_CASE("script.compile - refuses a build with a file that no record can be made for") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::filesystem::path assets = editor.project_directory() / "assets";
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const testing::temp_directory tools("editor_script_compile_no_record");
        editor_test::use_building_dotnet(editor, tools);
        // Only a Game.csproj that names it compiles this one.
        write_file(assets / ".conjure" / "obj" / "Made.cs", "class Made { }");
        editor_test::write_build_list(
          editor,
          {assets / "scripts" / "Mover.cs", assets / ".conjure" / "obj" / "Made.cs"}
        );
        const protocol_response response =
          editor.send("script.compile", core::json::object({{"configuration", "Release"}}));
        REQUIRE_FALSE(response.ok);
        CAPTURE(response.errorMessage);
        CHECK(response.errorCode == protocol_error_code::COMPILE_FAILED);
        CHECK(response.errorMessage.starts_with(
          "assets://.conjure/obj/Made.cs can't be compiled, because the Assets panel can't list it: "
        ));
        CHECK(editor.context().last_script_configuration() == "Debug");
    }

    TEST_CASE("script.compile - answers BUSY while another editor compiles the project") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const testing::temp_directory tools("editor_script_compile_locked");
        editor_test::use_building_dotnet(editor, tools);
        editor_test::write_build_list(editor);
        const std::filesystem::path folder = editor.project_directory() / ".conjure" / "scripts";
        std::error_code error = {};
        std::filesystem::create_directories(folder, error);
        REQUIRE_FALSE(error);
        core::result<core::file_lock> other =
          core::file_lock::try_acquire(folder / "build.lock", core::file_lock_open::CREATE);
        CONJURE_REQUIRE_OK(other);
        REQUIRE(other.value().held());
        const protocol_response response = editor.send("script.compile");
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::BUSY);
        CHECK(response.errorMessage == "Another editor is compiling this project. Compile again when it is done.");
        CHECK_FALSE(editor.context().script_compile_pending());
        other.value().release();
        // The editor gives the lock back after a build, so the second one gets it too.
        CHECK(editor.ok("script.compile").root()["succeeded"].as_bool());
        CHECK(editor.ok("script.compile").root()["succeeded"].as_bool());
    }
#endif

    TEST_CASE("script.write - replaces a source whole and leaves no temporary beside it") {
        // write_text replaces the file through a temporary beside it ("<name>.tmp-<uuid>"), renamed over the source;
        // a shorter text leaves nothing of the longer one, and the folder holds the source and nothing else.
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = scripts_folder(editor);
        const core::json::document first =
          editor.ok("script.write", editor_test::script_write_args("Sub/Deep/Mover.cs", "// a longer first version\n"));
        CHECK(first.root()["created"].as_bool());
        const core::json::document second =
          editor.ok("script.write", editor_test::script_write_args("Sub/Deep/Mover.cs", "// short\n"));
        CHECK_FALSE(second.root()["created"].as_bool());
        CHECK(editor_test::read_text_file(scripts / "Sub" / "Deep" / "Mover.cs") == "// short\n");
        const std::vector<std::string> expected = {"Sub", "Sub/Deep", "Sub/Deep/Mover.cs", "Sub/Deep/Mover.cs.meta"};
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
        const std::filesystem::path file = scripts_folder(editor) / "Mover.cs";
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
        const std::filesystem::path scripts = scripts_folder(editor);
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
        const std::filesystem::path scripts = scripts_folder(editor);
        const std::filesystem::path file = scripts / "Mover.cs";
        // Release the file before retrying the step. If the block is unavailable, let doctest reach the siblings.
        const auto checkBlockedStep = [&](std::string_view command) {
            const editor_test::replace_blocker blocker(file);
            if (!blocker.active()) {
                return false;
            }
            editor_test::check_step_stays(editor, command);
            return true;
        };
        SUBCASE("script.write") {
            (void) editor.ok("script.write", editor_test::script_write_args("Mover.cs", "// first\n"));
            (void) editor.ok("script.write", editor_test::script_write_args("Mover.cs", "// second\n"));
            if (checkBlockedStep("history.undo")) {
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
        }
        SUBCASE("script.create") {
            (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
            const std::string source = editor_test::read_text_file(file);
            if (checkBlockedStep("history.undo")) {
                CHECK(editor_test::read_text_file(file) == source);
                CHECK(std::filesystem::exists(game_project(editor)));
                (void) editor.ok("history.undo");
                CHECK(tree_entries(scripts).empty());
            }
        }
        SUBCASE("script.delete") {
            write_file(file, "// mover\n");
            (void) editor.ok("script.delete", core::json::object({{"path", "Mover.cs"}}));
            (void) editor.ok("history.undo");
            if (checkBlockedStep("history.redo")) {
                CHECK(editor_test::read_text_file(file) == "// mover\n");
                (void) editor.ok("history.redo");
                CHECK_FALSE(std::filesystem::exists(file));
            }
        }
        SUBCASE("a script that has to be made anew") {
            const std::filesystem::path folder = scripts / "Sub";
            write_file(folder / "Mover.cs", "// mover\n");
            write_file(game_project(editor), "<Project />\n");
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
        const std::filesystem::path file = scripts_folder(editor) / "Mover.cs";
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

    TEST_CASE("script.write - refuses a name that not every system can store, also for a file that has it") {
        // Such a script could not be undone, exported or opened on Windows. The backslash is one: the project's file
        // system would take it for a separator and write scripts/a/b.cs.
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            MESSAGE("Windows file names cannot hold '?' or a backslash, nor end in a dot: the case did not run");
        } else {
            editor_test::headless_editor editor = {};
            const std::filesystem::path scripts = scripts_folder(editor);
            std::string name = "";
            std::string refusal = "";
            std::vector<std::string> expected = {};
            SUBCASE("a new file whose name holds a question mark") {
                name = "Odd?.cs";
                refusal = "assets/scripts/Odd?.cs has a name the project can't use: ? isn't allowed. Rename it.";
            }
            SUBCASE("an existing file whose name holds a question mark") {
                name = "Boss?.cs";
                write_file(scripts / "Boss?.cs", "// old boss\n");
                refusal = "assets/scripts/Boss?.cs has a name the project can't use: ? isn't allowed. Rename it.";
                expected = {"Boss?.cs"};
            }
            SUBCASE("a backslash in a name") {
                name = "a\\b.cs";
                refusal = "assets/scripts/a\\b.cs has a name the project can't use: \\ isn't allowed. Rename it.";
            }
            SUBCASE("a file in an existing folder whose name ends in a dot") {
                name = "Enemies./Slime.cs";
                std::error_code ignored = {};
                REQUIRE(std::filesystem::create_directories(scripts / "Enemies.", ignored));
                refusal = "assets/scripts/Enemies./Slime.cs has a name the project can't use: a name can't end with a "
                          "dot. Rename the folder Enemies..";
                expected = {"Enemies."};
            }
            CAPTURE(name);
            std::error_code ignored = {};
            std::filesystem::create_directories(scripts, ignored);
            const protocol_response response =
              editor.send("script.write", editor_test::script_write_args(name, "// new\n"));
            REQUIRE_FALSE(response.ok);
            CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(response.errorMessage == refusal);
            CHECK(tree_entries(scripts) == expected);
            CHECK_FALSE(std::filesystem::exists(game_project(editor)));
            if (name == "Boss?.cs") {
                CHECK(editor_test::read_text_file(scripts / name) == "// old boss\n");
                CHECK(editor.fail(
                  "script.delete",
                  core::json::object({{"path", name}})
                ) == protocol_error_code::INVALID_ARGS);
                CHECK(std::filesystem::exists(scripts / name));
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
                // Neither compiled in silence nor skipped.
                const protocol_response compiled = editor.send("script.compile");
                REQUIRE_FALSE(compiled.ok);
                CHECK(compiled.errorCode == protocol_error_code::COMPILE_FAILED);
                CHECK(compiled.errorMessage == refusal);
#endif
            }
        }
    }

    TEST_CASE("script.delete - undo returns a script to a place no new script may have") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = scripts_folder(editor);
        std::string name = "";
        SUBCASE("a folder named obj") {
            name = "obj/Made.cs";
        }
        SUBCASE("an ending that is not in lower case") {
            name = "Old.CS";
        }
        CAPTURE(name);
        const std::filesystem::path file = scripts / name;
        write_file(file, "// made elsewhere\n");
        scan_assets(editor);
        const std::string assetPath = "assets://scripts/" + name;
        const assets::asset_database *database = editor.context().asset_database();
        const std::optional<assets::asset_id> id = database->find_by_path(assetPath);
        REQUIRE(id.has_value());
        const std::filesystem::path metaFile = scripts / (name + ".meta");
        const std::string meta = editor_test::read_text_file(metaFile);

        (void) editor.ok("script.delete", core::json::object({{"path", assetPath}}));
        REQUIRE_FALSE(std::filesystem::exists(file));
        REQUIRE_FALSE(std::filesystem::exists(metaFile));
        const core::json::document undone = editor.ok("history.undo");
        CHECK(undone.root()["skipped"].size() == 0);
        CHECK(editor_test::read_text_file(file) == "// made elsewhere\n");
        CHECK(editor_test::read_text_file(metaFile) == meta);
        CHECK(database->find_by_path(assetPath) == id);
        // The place stays closed to a new script.
        CHECK(editor.fail(
          "script.write",
          core::json::object({{"path", "assets://enemies/" + name}, {"source", "// x"}})
        ) == protocol_error_code::INVALID_ARGS);
    }

    TEST_CASE("script.create - takes up the record of a script that was deleted outside the editor") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = scripts_folder(editor);
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const assets::asset_database *database = editor.context().asset_database();
        const std::optional<assets::asset_id> id = database->find_by_path("assets://scripts/Mover.cs");
        REQUIRE(id.has_value());
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(scripts / "Mover.cs", error));
        SUBCASE("with its .meta") {
            REQUIRE(std::filesystem::remove(scripts / "Mover.cs.meta", error));
        }
        SUBCASE("and left its .meta") {}
        scan_assets(editor);
        REQUIRE(database->status_of(*id) == std::optional(assets::asset_record_status::MISSING_SOURCE));

        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        CHECK(database->find_by_path("assets://scripts/Mover.cs") == id);
        CHECK(database->status_of(*id) == std::optional(PRESENT_SCRIPT));
        CHECK(
          editor_test::read_text_file(scripts / "Mover.cs.meta").find(id->to_string()) != std::string::npos
        );
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("script.compile - a copy with the .meta of another script doesn't take up the record of a deleted one") {
        editor_test::headless_editor editor = {};
        editor.context().set_dotnet_executable(editor_test::missing_dotnet_executable());
        const std::filesystem::path scripts = scripts_folder(editor);
        (void) editor.ok("script.create", core::json::object({{"name", "Swing"}}));
        (void) editor.ok("script.create", core::json::object({{"name", "Slime"}}));
        const assets::asset_database *database = editor.context().asset_database();
        const std::optional<assets::asset_id> swing = database->find_by_path("assets://scripts/Swing.cs");
        const std::optional<assets::asset_id> slime = database->find_by_path("assets://scripts/Slime.cs");
        REQUIRE(swing.has_value());
        REQUIRE(slime.has_value());
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(scripts / "Slime.cs", error));
        REQUIRE(std::filesystem::remove(scripts / "Slime.cs.meta", error));
        scan_assets(editor);
        REQUIRE(database->status_of(*slime) == std::optional(assets::asset_record_status::MISSING_SOURCE));

        const std::string meta = editor_test::read_text_file(scripts / "Swing.cs.meta");
        write_file(scripts / "Slime.cs", editor_test::read_text_file(scripts / "Swing.cs"));
        write_file(scripts / "Slime.cs.meta", meta);
        const protocol_response refused = editor.send("script.compile");
        REQUIRE_FALSE(refused.ok);
        CAPTURE(refused.errorMessage);
        CHECK(refused.errorCode == protocol_error_code::COMPILE_FAILED);
        CHECK(refused.errorMessage.find(std::format(
          "'assets://scripts/Slime.cs' is left out: its .meta carries uuid {}, which assets://scripts/Swing.cs has. If "
          "this file is a copy, delete its .meta to make it an asset of its own",
          swing->to_string()
        )) != std::string::npos);
        CHECK(database->status_of(*slime) == std::optional(assets::asset_record_status::MISSING_SOURCE));
        CHECK(database->find_by_path("assets://scripts/Swing.cs") == swing);
        CHECK(editor_test::read_text_file(scripts / "Slime.cs.meta") == meta);

        // What the sentence says to do: the file is Slime again, and the compile gets as far as the missing dotnet.
        REQUIRE(std::filesystem::remove(scripts / "Slime.cs.meta", error));
        CHECK(editor.fail("script.compile") == protocol_error_code::NOT_AVAILABLE);
        CHECK(database->status_of(*slime) == std::optional(PRESENT_SCRIPT));
        CHECK(database->find_by_path("assets://scripts/Slime.cs") == slime);
    }
#endif

    TEST_CASE("script.read / write / delete - a script below a folder with # in its name, which has no record") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "assets" / "C#" / "Player.cs";
        constexpr std::string_view PLAYER = "assets://C#/Player.cs";
        write_file(file, "// first");
        const testing::log_capture logs = {};
        CHECK(editor.ok(
          "script.read",
          core::json::object({{"path", PLAYER}})
        ).root()["source"].as_string() == "// first");
        (void) editor.ok("script.write", core::json::object({{"path", PLAYER}, {"source", "// second"}}));
        CHECK(editor_test::read_text_file(file) == "// second");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == "// first");
        (void) editor.ok("script.delete", core::json::object({{"path", PLAYER}}));
        CHECK_FALSE(std::filesystem::exists(file));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == "// first");
        CHECK_FALSE(logs.contains(core::log_level::WARN, "Player.cs"));

        const protocol_response added = editor.send(
          "script.write",
          core::json::object({{"path", "assets://C#/Enemy.cs"}, {"source", "// x"}})
        );
        REQUIRE_FALSE(added.ok);
        CHECK(added.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(added.errorMessage ==
              "assets/C#/Enemy.cs has a name the project can't use: # isn't allowed. Rename the folder C#.");
        CHECK_FALSE(std::filesystem::exists(file.parent_path() / "Enemy.cs"));
    }

    TEST_CASE("script.delete - undo returns a script that only a scan can give its record") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::filesystem::path scripts = scripts_folder(editor);
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::string source = "// a copy";
        write_file(scripts / "Copy.cs", source);
        std::string meta = "";
        SUBCASE("its .meta is a copy of another's") {
            meta = editor_test::read_text_file(scripts / "Mover.cs.meta");
        }
        SUBCASE("its .meta is damaged") {
            meta = "{ not json";
        }
        write_file(scripts / "Copy.cs.meta", meta);
        scan_assets(editor);
        // The scan may have given the copy a uuid of its own.
        meta = editor_test::read_text_file(scripts / "Copy.cs.meta");
        (void) editor.ok("script.delete", core::json::object({{"path", "Copy.cs"}}));
        REQUIRE_FALSE(std::filesystem::exists(scripts / "Copy.cs"));
        REQUIRE_FALSE(std::filesystem::exists(scripts / "Copy.cs.meta"));
        const core::json::document undone = editor.ok("history.undo");
        CHECK(undone.root()["skipped"].size() == 0);
        CHECK(editor_test::read_text_file(scripts / "Copy.cs") == source);
        CHECK(editor_test::read_text_file(scripts / "Copy.cs.meta") == meta);
    }

    TEST_CASE("script.write - a script that can't be registered leaves no .meta behind") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = scripts_folder(editor);
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        core::json::document args = editor_test::script_write_args("Copy.cs", "// a copy");
        args.set("meta", "{ not json");
        const std::vector<std::string> before = tree_entries(scripts);
        CHECK_FALSE(editor.send("script.write", args).ok);
        CHECK(tree_entries(scripts) == before);
    }

    TEST_CASE("script.delete - takes the .meta of a script the database has not seen yet, and undo returns both") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path scripts = scripts_folder(editor);
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const std::string meta = core::str::replace_all(
          editor_test::read_text_file(scripts / "Mover.cs.meta"),
          editor.context().asset_database()->find_by_path("assets://scripts/Mover.cs")->to_string(),
          "11111111-0000-4000-8000-000000000424"
        );
        write_file(scripts / "Late.cs", "// late");
        write_file(scripts / "Late.cs.meta", meta);
        (void) editor.ok("script.delete", core::json::object({{"path", "Late.cs"}}));
        CHECK_FALSE(std::filesystem::exists(scripts / "Late.cs"));
        CHECK_FALSE(std::filesystem::exists(scripts / "Late.cs.meta"));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(scripts / "Late.cs") == "// late");
        CHECK(editor_test::read_text_file(scripts / "Late.cs.meta") == meta);
    }

    TEST_CASE("script.delete - project=true keeps a Game.csproj that someone changed") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        write_file(game_project(editor), "<Project />");
        const core::json::document deleted = editor.ok(
          "script.delete",
          core::json::object({{"path", "Mover.cs"}, {"project", true}})
        );
        CHECK_FALSE(deleted.root()["projectRemoved"].as_bool(true));
        CHECK(editor_test::read_text_file(game_project(editor)) == "<Project />");
        CHECK(editor.log().contains(core::log_level::WARN, "could not verify the template"));
    }
}
