#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/core/project_rename.h"
#include "editor/core/scene_autosave.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/protocol/protocol_message.h"

#include <array>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

// Safe Mode (docs/design/04_editor.md D27): a project opened without running any of its code, however it is opened and
// whoever asks. What the engine leaves out is covered in tests/engine/test_application_headless.cpp, the scripts'
// builds in test_script_build.cpp, and the bar of the window in ui/test_editor_workspace.cpp.

using namespace conjure;
using namespace conjure::editor;

namespace {
    struct refused_command {
        std::string_view name = "";
        core::json::document args = core::json::document::object();
    };

    /// <summary>
    /// The seven commands that run the project's code, with arguments their schemas take.
    /// </summary>
    [[nodiscard]] std::array<refused_command, 7> commands_that_run_code(const std::filesystem::path &project) {
        return {
            refused_command{"play.start", core::json::document::object()},
            refused_command{
              "project.export",
              core::json::object({{"directory", (project / "exported").generic_string()}})
            },
            refused_command{"script.compile", core::json::document::object()},
            refused_command{"script.reload", core::json::document::object()},
            refused_command{"module.load", core::json::object({{"name", "test.held_back"}})},
            refused_command{"module.reload", core::json::object({{"name", "test.held_back"}})},
            refused_command{"module.build", core::json::document::object()},
        };
    }

    [[nodiscard]] core::json::document open_args(const std::filesystem::path &path, bool safeMode) {
        return core::json::object({{"path", path.generic_string()}, {"discard", true}, {"safeMode", safeMode}});
    }

    constexpr std::string_view MOVE_NOTE = ".conjure/undo/s1-0123abcd/asset-move.json";

    /// <summary>
    /// A file in the project's assets and the note of a move that was cut short, whose repair gives the file another
    /// folder and another name. Whoever made the project can write such a note.
    /// </summary>
    void plant_move(const std::filesystem::path &project) {
        editor_test::write_file_with_folders(project / "assets" / "Planted.txt", "from elsewhere");
        const core::json::document note = core::json::object({
          {"assets", "assets"},
          {"moves", core::json::array({
            core::json::object({{"from", "Startup/Renamed.txt"}, {"to", "Planted.txt"}, {"dir", false}}),
          })},
          {"documents", core::json::document::array()},
        });
        editor_test::write_file_with_folders(project / MOVE_NOTE, note.to_string());
    }

    [[nodiscard]] bool planted_file_moved(const std::filesystem::path &project) {
        const bool stays = std::filesystem::exists(project / "assets" / "Planted.txt");
        const bool moved = std::filesystem::exists(project / "assets" / "Startup" / "Renamed.txt");
        CHECK(stays != moved);
        return moved;
    }

    /// <summary>
    /// The project's name when it is open in Safe Mode with nobody having answered for it, "" otherwise.
    /// </summary>
    [[nodiscard]] std::string open_in_safe_mode(editor_test::headless_editor &editor) {
        const engine::project *project = editor.context().project();
        if (project == nullptr || !editor.context().safe_mode() ||
            editor.application().trust().is_trusted(project->root_directory())) {
            return "";
        }
        return project->description().name;
    }

    /// <summary>
    /// Starts the editor as for a person, on the start screen, and without a window to draw. Only such a session
    /// renames an old project file.
    /// </summary>
    void start_for_a_person(editor_application &application, const std::filesystem::path &userConfig) {
        editor_options options = editor_test::scratch_editor_options(userConfig);
        options.headless = false;
        options.engineArguments.emplace_back("--headless");
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        REQUIRE(application.context().project() == nullptr);
    }

    /// <summary>
    /// What the window finds in an old project file and asks the person about.
    /// </summary>
    [[nodiscard]] std::shared_ptr<const project_rename> find_rename(const std::filesystem::path &file) {
        const auto found = project_rename::inspect(file);
        CONJURE_REQUIRE_OK(found);
        REQUIRE(found.value() != nullptr);
        return found.value();
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    /// <summary>
    /// The script component of the one object in the scene file that has one, as text.
    /// </summary>
    [[nodiscard]] std::string scripts_in(const std::filesystem::path &sceneFile) {
        const core::result<core::json::document> saved = core::json::document::parse_file(sceneFile);
        CONJURE_REQUIRE_OK(saved);
        std::string found = "";
        const core::json::document own = editor_test::own_entities(saved.value().root());
        for (const core::json::value entity : own.root()) {
            const core::json::value component = entity["components"]["conjure.scripting.script_component"];
            if (component.is_object()) {
                CHECK(found.empty());
                CHECK(component["scripts"].size() == 2);
                found = core::json::document::from_value(component).to_string();
            }
        }
        return found;
    }

    /// <summary>
    /// Saves the test scene with an object that has two scripts, one of a class nobody has a source of. Returns
    /// scripts_in() of its file.
    /// </summary>
    [[nodiscard]] std::string save_scene_with_scripts(editor_test::headless_editor &editor) {
        const std::string holder = editor.create_entity("Holder");
        const std::string target = editor.create_entity("Target");
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder},
          {"className", "Game.Follower"},
          {"fields", core::json::object({
            {"Speed", 2.5}, {"Count", 7}, {"Label", "first"}, {"Weights", core::json::array({1, 0.5, -3})},
            {"Target", 0},
          })},
          {"entityRefs", core::json::array({core::json::object({{"pointer", "/Target"}, {"guid", target}})})},
        }));
        (void) editor.ok("script.attach", core::json::object({
          {"entity", holder}, {"className", "Game.Gone"}, {"fields", core::json::object({{"Kept", true}})},
        }));
        (void) editor.ok("scene.save");
        std::string scripts = scripts_in(editor_test::test_scene_file(editor));
        CHECK(scripts.find("Game.Gone") != std::string::npos);
        return scripts;
    }

    /// <summary>
    /// Opens the editor's own project again as one that nobody has answered for.
    /// </summary>
    void reopen_in_safe_mode(editor_test::headless_editor &editor) {
        CONJURE_REQUIRE_OK(editor.application().trust().revoke(editor.project_directory()));
        (void) editor.ok("project.open", open_args(editor.project_directory(), true));
        editor.pump(1);
        REQUIRE(open_in_safe_mode(editor) == "editor_test");
    }
#endif
}

TEST_SUITE("editor/safe_mode") {

    TEST_CASE("safe_mode - --safe-mode opens a project nobody answered for, and every command that runs its code is "
              "refused") {
        editor_test::headless_editor_options options = {};
        options.safeMode = true;
        options.beforeStart = [](const std::filesystem::path &project) {
            // A module of the project, which a trusted opening would load.
            editor_test::write_file_with_folders(
              project / "modules" / "held_back" / "module.json",
              R"({"schema": 1, "name": "test.held_back", "version": "1.0.0", "kind": "plugin", "engine": "*"})"
            );
        };
        options.extraProjectJson = R"("modules": {"search_paths": ["modules"]})";
        editor_test::headless_editor editor(options);
        CHECK(open_in_safe_mode(editor) == "editor_test");
        CHECK_FALSE(editor.context().can_run_scripts());
        CHECK(editor.ok("editor.state").root()["safeMode"].as_bool());

        editor.clear_events();
        editor_test::loopback_session session(editor);
        for (const refused_command &command : commands_that_run_code(editor.project_directory())) {
            CAPTURE(command.name);
            const protocol_response own = editor.send(command.name, command.args);
            REQUIRE_FALSE(own.ok);
            CHECK(own.errorCode == protocol_error_code::SAFE_MODE);
            CHECK(own.errorMessage.find(command.name) != std::string::npos);
            CHECK(own.errorMessage.find("project.trust") != std::string::npos);
            // A client of the protocol gets the same answer, however much control it has.
            CHECK(session.request(command.name, command.args).errorCode == protocol_error_code::SAFE_MODE);
        }
        CHECK(editor.context().play().is_editing());
        CHECK_FALSE(editor.saw_event("progress"));
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / "exported"));

        // The project itself can be changed and saved.
        (void) editor.create_entity("Added");
        (void) editor.ok("scene.save");
        CHECK(std::filesystem::exists(editor_test::test_scene_file(editor)));
    }

    TEST_CASE("safe_mode - the dispatcher refuses a flagged command before its handler, alone and in a batch") {
        editor_test::headless_editor_options options = {};
        SUBCASE("Safe Mode") {
            options.safeMode = true;
        }
        SUBCASE("a trusted project") {}
        editor_test::headless_editor editor(options);
        u32 calls = 0;
        command_descriptor runs = {};
        runs.name = "test.runs_code";
        runs.summary = "Counts its calls.";
        runs.argsSchema = R"({"type":"object"})";
        runs.resultSchema = R"({"type":"object"})";
        runs.flags = command_flags::RUNS_PROJECT_CODE;
        runs.owner = "test";
        runs.handler = [&calls](command_invocation &) -> core::result<command_outcome> {
            ++calls;
            return command_outcome{};
        };
        CONJURE_REQUIRE_OK(editor.context().registry().add(std::move(runs)));
        const auto batch = core::json::object({
          {"commands", core::json::array({core::json::object({{"cmd", "test.runs_code"}})})},
        });
        const protocol_response alone = editor.send("test.runs_code");
        const protocol_response inBatch = editor.send("editor.batch", batch);
        CHECK(alone.ok == !options.safeMode);
        CHECK(inBatch.ok == !options.safeMode);
        CHECK(calls == (options.safeMode ? 0U : 2U));
        if (options.safeMode) {
            CHECK(alone.errorCode == protocol_error_code::SAFE_MODE);
            CHECK(inBatch.errorCode == protocol_error_code::SAFE_MODE);
        }
    }

    TEST_CASE("safe_mode - Play is refused as well when it is started without the command") {
        editor_test::headless_editor_options options = {};
        options.safeMode = true;
        editor_test::headless_editor editor(options);
        CONJURE_CHECK_ERROR(editor.context().play().start(), protocol_error_code::SAFE_MODE);
        CHECK(editor.context().play().is_editing());
    }

    TEST_CASE("safe_mode - project.open with safeMode needs no answer, records none, and Trust and Reload ends it") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "downloaded";
        editor_test::write_project(other, "downloaded");
        CHECK_FALSE(editor.context().safe_mode());
        CHECK(editor.fail("project.open", open_args(other, false)) == protocol_error_code::PROJECT_NOT_TRUSTED);
        const core::json::document opened = editor.ok("project.open", open_args(other, true));
        CHECK(opened.root()["pending"].as_bool());
        CHECK(opened.root()["safeMode"].as_bool());
        editor.pump(1);
        CHECK(open_in_safe_mode(editor) == "downloaded");
        CHECK(editor.ok("editor.state").root()["safeMode"].as_bool());

        // Trust alone changes nothing about the open project: it is opened again.
        const core::json::document path = core::json::object({{"path", other.generic_string()}});
        (void) editor.ok("project.trust", path);
        CHECK(editor.context().safe_mode());
        CHECK(editor.fail("play.start") == protocol_error_code::SAFE_MODE);
        CHECK_FALSE(editor.ok("project.open", path).root()["safeMode"].as_bool(true));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "downloaded");
        CHECK_FALSE(editor.context().safe_mode());
        CHECK_FALSE(editor.ok("editor.state").root()["safeMode"].as_bool(true));
        (void) editor.ok("scene.new", core::json::object({{"name", "played"}}));
        (void) editor.ok("play.start");
        (void) editor.ok("play.stop");

        // A trusted project can be opened in Safe Mode too, and keeps its answer.
        (void) editor.ok("project.open", open_args(other, true));
        editor.pump(1);
        CHECK(editor.context().safe_mode());
        CHECK(editor.application().trust().is_trusted(other));
    }

    TEST_CASE("safe_mode - project.open with safeMode still asks about unsaved changes") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "downloaded";
        editor_test::write_project(other, "downloaded");
        (void) editor.create_entity("unsaved");
        const auto args = core::json::object({{"path", other.generic_string()}, {"safeMode", true}});
        CHECK(editor.fail("project.open", args) == protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(editor.application().has_pending_project_open());
    }

    TEST_CASE("safe_mode - a project that cannot be opened leaves the one before it in Safe Mode") {
        editor_test::headless_editor_options options = {};
        options.safeMode = true;
        editor_test::headless_editor editor(options);
        editor.log().allow_errors();
        const std::filesystem::path previous = editor.project_directory();
        // project::load accepts it; the engine refuses to start over it (its cooked root does not exist).
        const std::filesystem::path broken = previous / "broken";
        editor_test::write_project(broken, "broken", R"("cooked": true, "cooked_root": "nowhere")");
        bool safeMode = false;
        SUBCASE("a trusted project") {
            editor.trust_project(broken);
        }
        SUBCASE("another one in Safe Mode") {
            safeMode = true;
        }
        (void) editor.ok("project.open", open_args(broken, safeMode));
        editor.pump(1);
        CHECK(editor.log().contains(core::log_level::ERR, "failed"));
        CHECK_FALSE(editor.application().is_quit_requested());
        CHECK(open_in_safe_mode(editor) == "editor_test");
        CHECK(editor.fail("play.start") == protocol_error_code::SAFE_MODE);
    }

    TEST_CASE("safe_mode - what the engine starts from says it, and only when there is a project") {
        const testing::log_capture logs = {};
        const testing::temp_directory directory("safe_mode_plan");
        editor_test::write_project(
          directory.path() / "project",
          "planned",
          R"("scripting": {"enabled": true, "assembly": "bin/Game.dll"})"
        );
        editor_options options = editor_test::scratch_editor_options(directory.path() / "user_config");
        options.projectPath = directory.path() / "project";
        options.safeMode = true;
        SUBCASE("headless") {}
        SUBCASE("a window, which does not ask about it") {
            options.headless = false;
        }
        project_trust trust = {};
        const core::result<startup_plan> planned = editor_application::plan_startup(options, trust);
        CONJURE_REQUIRE_OK(planned);
        CHECK(planned.value().unanswered.empty());
        REQUIRE(planned.value().desc.project.has_value());
        CHECK_FALSE(planned.value().desc.config.runsProjectCode);
        CHECK_FALSE(planned.value().desc.config.scripting.useNullHost);
        CHECK_FALSE(trust.is_trusted(options.projectPath));

        const core::result<engine::application_desc> without = editor_application::make_engine_desc(
          options, {}, engine::project_parse_warnings::QUIET, project_open_mode::SAFE_MODE
        );
        CONJURE_REQUIRE_OK(without);
        CHECK(without.value().config.runsProjectCode);
    }

    TEST_CASE("safe_mode - a command file and --export start nothing of the project") {
        testing::log_capture logs = {};
        logs.allow_errors();
        testing::temp_directory directory("safe_mode_batch");
        editor_test::write_project(directory.path() / "project", "batch");
        editor_options options = editor_test::scratch_editor_options(directory.path() / "user_config");
        options.projectPath = directory.path() / "project";
        options.safeMode = true;
        bool exports = false;
        SUBCASE("--exec") {
            options.execFile = directory.write_file(
              "commands.json",
              R"([{"cmd":"scene.new","args":{"name":"s"}},{"cmd":"play.start"}])"
            );
            options.outputFile = directory.file("out.ndjson");
        }
        SUBCASE("--export, which the command line refuses beside --safe-mode") {
            options.exportDirectory = directory.path() / "exported";
            exports = true;
        }
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        CHECK(application.context().safe_mode());
        CHECK(application.run() == 1);
        CHECK(application.context().play().is_editing());
        application.shutdown();
        CHECK_FALSE(std::filesystem::exists(directory.path() / "exported"));
        if (!exports) {
            CHECK(editor_test::read_text_file(options.outputFile).find("SAFE_MODE") != std::string::npos);
        }
    }

    TEST_CASE("safe_mode - the note of an export, which can name any folder, is not followed") {
        const testing::log_capture logs = {};
        testing::temp_directory directory("safe_mode_note");
        editor_test::write_project(directory.path() / "project", "noted");
        // Opened normally, a note that names no folder goes with a warning.
        const std::filesystem::path note = directory.write_file(
          "project/.conjure/export.json",
          R"({"directory": "../elsewhere"})"
        );
        editor_options options = editor_test::scratch_editor_options(directory.path() / "user_config");
        options.projectPath = directory.path() / "project";
        SUBCASE("Safe Mode") {
            options.safeMode = true;
        }
        SUBCASE("trusted") {
            options.trustProject = true;
        }
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        CHECK(std::filesystem::exists(note) == options.safeMode);
        CHECK(logs.contains(core::log_level::WARN, "names no folder") == !options.safeMode);
        application.shutdown();
    }

    TEST_CASE("safe_mode - the note of an interrupted move is not followed until the project is trusted") {
        editor_test::headless_editor_options options = {};
        options.safeMode = true;
        options.beforeStart = &plant_move;
        editor_test::headless_editor editor(options);
        const std::filesystem::path project = editor.project_directory();
        const std::string note = editor_test::read_text_file(project / MOVE_NOTE);
        CHECK(open_in_safe_mode(editor) == "editor_test");
        CHECK_FALSE(planted_file_moved(project));
        CHECK(editor.log().contains(core::log_level::WARN, "Safe Mode leaves them where they are"));

        // Neither the work in the project nor the end of the session touches the note.
        const std::string entity = editor.create_entity("Added");
        (void) editor.ok("entity.destroy", core::json::object({{"entity", entity}}));
        (void) editor.ok("scene.save");
        (void) editor.ok("project.open", open_args(project, true));
        editor.pump(1);
        REQUIRE(open_in_safe_mode(editor) == "editor_test");
        CHECK_FALSE(planted_file_moved(project));
        CHECK(editor_test::read_text_file(project / MOVE_NOTE) == note);

        // Trust and Reload repairs the move, as any opening of a trusted project does.
        (void) editor.ok("project.trust", core::json::object({{"path", project.generic_string()}}));
        CHECK_FALSE(planted_file_moved(project));
        (void) editor.ok("project.open", open_args(project, false));
        editor.pump(1);
        REQUIRE_FALSE(editor.context().safe_mode());
        CHECK(planted_file_moved(project));
        CHECK_FALSE(std::filesystem::exists(project / MOVE_NOTE));
    }

    TEST_CASE("safe_mode - an interrupted move in a project somebody trusts is repaired in Safe Mode too") {
        // The scan that follows would give a file whose .meta still lies in the other place a new id.
        editor_test::headless_editor editor = {};
        const std::filesystem::path project = editor.project_directory();
        plant_move(project);
        (void) editor.ok("project.open", open_args(project, true));
        editor.pump(1);
        REQUIRE(editor.context().safe_mode());
        CHECK(planted_file_moved(project));
        CHECK_FALSE(std::filesystem::exists(project / MOVE_NOTE));
        CHECK_FALSE(editor.log().contains(core::log_level::WARN, "Safe Mode leaves them where they are"));
    }

    TEST_CASE("safe_mode - a project whose assets lie outside its own folder is refused, and nothing is written "
              "there") {
        const testing::temp_directory directory("safe_mode_outside");
        const std::filesystem::path project = directory.path() / "project";
        const std::filesystem::path shared = directory.path() / "shared";
        const std::filesystem::path meta = shared / "Stone.png.meta";
        (void) editor_test::write_tiny_png(shared / "Stone.png");
        bool linked = false;
        SUBCASE("named by the project file") {
            editor_test::write_file_with_folders(
              project / "project.cnjr",
              R"({"schema_version": 1, "name": "outside", "assets_root": "../shared"})"
            );
        }
        SUBCASE("reached through a link") {
            linked = true;
            editor_test::write_file_with_folders(
              project / "project.cnjr",
              R"({"schema_version": 1, "name": "outside", "assets_root": "assets"})"
            );
            const std::string failure = testing::link_folder(shared, project / "assets");
            REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        }

        // --safe-mode: no engine starts over it.
        editor_options options = editor_test::scratch_editor_options(directory.path() / "user_config");
        options.projectPath = project;
        options.safeMode = true;
        project_trust trust = {};
        const core::result<startup_plan> planned = editor_application::plan_startup(options, trust);
        CONJURE_CHECK_ERROR(planned, protocol_error_code::INVALID_ARGS);
        REQUIRE_FALSE(planned.has_value());
        CHECK(planned.get_error().message().find("keeps its assets in its own folder") != std::string_view::npos);

        // project.open: refused at once, and the project that is open stays.
        editor_test::headless_editor editor = {};
        CHECK(editor.fail("project.open", open_args(project, true)) == protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(editor.application().has_pending_project_open());
        CHECK_FALSE(std::filesystem::exists(meta));

        if (linked) {
            return;
        }
        // Trusted it opens, and the scan writes beside the files of that folder.
        editor.trust_project(project);
        (void) editor.ok("project.open", open_args(project, false));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "outside");
        CHECK(std::filesystem::exists(meta));
    }

    TEST_CASE("safe_mode - a project with a link where the asset cache is written is refused, and nothing behind the "
              "link changes") {
        const testing::temp_directory directory("safe_mode_linked_cache");
        const std::filesystem::path project = directory.path() / "project";
        const std::filesystem::path shared = directory.path() / "shared";
        // The start deletes files of this name in the cache, and makes the cache's folders where they are missing.
        const std::filesystem::path leftover = shared / "notes.cab.tmp";
        editor_test::write_file_with_folders(leftover, "somebody's own");
        editor_test::write_file_with_folders(
          project / "project.cnjr",
          R"({"schema_version": 1, "name": "linked", "assets_root": "assets"})"
        );
        std::filesystem::create_directories(project / "assets");
        std::filesystem::path link = project / ".conjure";
        SUBCASE("the state folder itself") {}
        SUBCASE("the cache") {
            link /= "cache";
        }
        SUBCASE("a platform's files") {
            link /= "cache/windows/blobs";
        }
        SUBCASE("a folder among those files") {
            link /= "cache/windows/blobs/ab";
        }
        SUBCASE("in the assets folder, which the project file reaches by a path outside the project") {
            const std::string failure = testing::link_folder(project, directory.path() / "door");
            REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
            editor_test::write_file_with_folders(
              project / "project.cnjr",
              R"({"schema_version": 1, "name": "linked", "assets_root": "../door/assets"})"
            );
            link = project / "assets/.conjure/cache";
        }
        std::filesystem::create_directories(link.parent_path());
        const std::string failure = testing::link_folder(shared, link);
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);

        // --safe-mode: no engine starts over it.
        editor_options options = editor_test::scratch_editor_options(directory.path() / "user_config");
        options.projectPath = project;
        options.safeMode = true;
        project_trust trust = {};
        const core::result<startup_plan> planned = editor_application::plan_startup(options, trust);
        CONJURE_CHECK_ERROR(planned, protocol_error_code::INVALID_ARGS);
        REQUIRE_FALSE(planned.has_value());
        CHECK(planned.get_error().message().find("a link where Conjure saves its own files") != std::string_view::npos);

        // project.open: refused at once.
        editor_test::headless_editor editor = {};
        CHECK(editor.fail("project.open", open_args(project, true)) == protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(editor.application().has_pending_project_open());
        CHECK(editor_test::read_text_file(leftover) == "somebody's own");
        std::error_code error = {};
        CHECK(std::distance(std::filesystem::directory_iterator(shared, error), {}) == 1);
        CHECK_FALSE(error);
    }

    TEST_CASE("safe_mode - an old project whose assets lie outside its own folder is refused before its file is "
              "renamed") {
        const testing::log_capture logs = {};
        const testing::temp_directory userConfig = {};
        const testing::temp_directory directory("safe_mode_old_outside");
        const std::filesystem::path folder = directory.path() / "project";
        const std::filesystem::path shared = directory.path() / "shared";
        (void) editor_test::write_tiny_png(shared / "Stone.png");
        editor_application application = {};
        start_for_a_person(application, userConfig.path());
        SUBCASE("named by the project file: at the request") {
            editor_test::write_file_with_folders(
              folder / "project.json",
              R"({"name": "Older Game", "assets_root": "../shared"})"
            );
            const auto rename = find_rename(folder / "project.json");
            const auto refused = application.request_project_rename(rename, project_open_mode::SAFE_MODE);
            CONJURE_CHECK_ERROR(refused, protocol_error_code::INVALID_ARGS);
            REQUIRE_FALSE(refused.has_value());
            CHECK(refused.get_error().message().find("keeps its assets in its own folder") != std::string_view::npos);
            CHECK(refused.get_error().message().find("shared") != std::string_view::npos);
            CHECK_FALSE(application.has_pending_project_open());
        }
        SUBCASE("a link that comes after the request: at the frame that would rename") {
            editor_test::write_file_with_folders(folder / "project.json", R"({"name": "Older Game"})");
            const auto rename = find_rename(folder / "project.json");
            CONJURE_REQUIRE_OK(application.request_project_rename(rename, project_open_mode::SAFE_MODE));
            const std::string failure = testing::link_folder(shared, folder / "assets");
            REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        }
        CONJURE_REQUIRE_OK(application.pump_frame());
        CHECK_FALSE(application.has_pending_project_open());
        CHECK(application.context().project() == nullptr);
        CHECK(std::filesystem::is_regular_file(folder / "project.json"));
        CHECK_FALSE(std::filesystem::exists(folder / "Older Game.cnjr"));
        CHECK_FALSE(std::filesystem::exists(shared / "Stone.png.meta"));
        application.shutdown();
    }

    TEST_CASE("safe_mode - a window whose --safe-mode project is refused starts on the start screen and says why") {
        testing::log_capture logs = {};
        const testing::temp_directory directory("safe_mode_start_screen");
        editor_test::write_file_with_folders(
          directory.path() / "project" / "project.cnjr",
          R"({"schema_version": 1, "name": "outside", "assets_root": "../shared"})"
        );
        editor_options options = editor_test::scratch_editor_options(directory.path() / "user_config");
        options.projectPath = directory.path() / "project";
        options.safeMode = true;
        // What a window does (editor_application::falls_back_to_start_screen).
        options.fallBackToStartScreen = true;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        logs.allow_errors();
        CHECK(application.context().project() == nullptr);
        CHECK(application.startup_problem().find("keeps its assets in its own folder") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(directory.path() / "shared"));
        application.shutdown();
    }

    TEST_CASE("safe_mode - an old project is told what to rename, because --safe-mode does not offer to do it") {
        testing::log_capture logs = {};
        const testing::temp_directory directory("safe_mode_old_project");
        const std::filesystem::path file = directory.path() / "project" / "project.json";
        bool outside = false;
        SUBCASE("a project that opens then") {
            editor_test::write_file_with_folders(file, R"({"name":"Older Game"})");
        }
        SUBCASE("one that Safe Mode refuses under any name hears why instead") {
            outside = true;
            editor_test::write_file_with_folders(file, R"({"name":"Older Game","assets_root":"../shared"})");
        }
        editor_options options = editor_test::scratch_editor_options(directory.path() / "user_config");
        options.projectPath = directory.path() / "project";
        options.safeMode = true;
        options.fallBackToStartScreen = true;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        logs.allow_errors();
        CHECK(application.context().project() == nullptr);
        CHECK(application.context().rename_prompt() == nullptr);
        const std::string &problem = application.startup_problem();
        CHECK((problem.find("Older Game.cnjr") != std::string::npos) != outside);
        CHECK((problem.find("keeps its assets in its own folder") != std::string::npos) == outside);
        // The engine's own message says to open it in the editor, which this is.
        CHECK(application.startup_problem().find("in the editor") == std::string::npos);
        CHECK(std::filesystem::is_regular_file(file));
        application.shutdown();
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("safe_mode - script components keep their values in a scene saved in Safe Mode") {
        editor_test::headless_editor editor = {};
        const std::string before = save_scene_with_scripts(editor);
        const std::filesystem::path file = editor_test::test_scene_file(editor);

        (void) editor.ok("project.open", open_args(editor.project_directory(), true));
        editor.pump(1);
        REQUIRE(editor.context().safe_mode());
        (void) editor.ok("scene.open", core::json::object({{"path", editor_test::TEST_SCENE}}));
        (void) editor.create_entity("Added in Safe Mode");
        (void) editor.ok("scene.save");
        CHECK(editor_test::read_text_file(file).find("Added in Safe Mode") != std::string::npos);
        CHECK(scripts_in(file) == before);

        // Trusted again, the scene still opens with them.
        const core::json::document path = core::json::object({{"path", editor.project_directory().generic_string()}});
        (void) editor.ok("project.open", path);
        editor.pump(1);
        REQUIRE_FALSE(editor.context().safe_mode());
        (void) editor.ok("scene.open", core::json::object({{"path", editor_test::TEST_SCENE}}));
        (void) editor.create_entity("Added later");
        (void) editor.ok("scene.save");
        CHECK(scripts_in(file) == before);
    }

    TEST_CASE("safe_mode - a recovery copy opens in Safe Mode, stays in it, and saves the scripts it had") {
        editor_test::headless_editor editor = {};
        const std::string before = save_scene_with_scripts(editor);
        const std::filesystem::path file = editor_test::test_scene_file(editor);
        // What a crash leaves: a copy that nobody holds, of a scene with one more object.
        scene_autosave::begin(editor.context());
        (void) editor.create_entity("Unsaved");
        CONJURE_REQUIRE_NOT_NULL(scene_autosave::get(editor.context())).tick(editor.context(), true);
        (void) scene_autosave::detach(editor.context());

        reopen_in_safe_mode(editor);
        (void) editor.ok("scene.open", core::json::object({{"path", editor_test::TEST_SCENE}}));
        scene_autosave::begin(editor.context());
        scene_autosave &autosave = CONJURE_REQUIRE_NOT_NULL(scene_autosave::get(editor.context()));
        CHECK(CONJURE_REQUIRE_NOT_NULL(autosave.offer()).path == editor_test::TEST_SCENE);
        CONJURE_REQUIRE_OK(autosave.open_copy(editor.context()));
        CHECK(autosave.recovered());
        CHECK(editor.context().scene_dirty());
        CHECK(open_in_safe_mode(editor) == "editor_test");
        CHECK(editor.fail("play.start") == protocol_error_code::SAFE_MODE);

        (void) editor.ok("scene.save");
        CHECK(editor_test::read_text_file(file).find("Unsaved") != std::string::npos);
        CHECK(scripts_in(file) == before);
        const std::filesystem::path copies = editor.project_directory() / ".conjure" / "autosave";
        std::error_code missing = {};
        for (const auto &left : std::filesystem::directory_iterator(copies, missing)) {
            CHECK_MESSAGE(left.path().extension() != ".snapshot", "a copy stays after the save");
        }
        CHECK(open_in_safe_mode(editor) == "editor_test");
    }

    TEST_CASE("safe_mode - Duplicate copies a scene with its scripts and follows no note the project brought along") {
        editor_test::headless_editor editor = {};
        const std::string before = save_scene_with_scripts(editor);
        const std::filesystem::path project = editor.project_directory();
        plant_move(project);
        const std::string note = editor_test::read_text_file(project / MOVE_NOTE);
        reopen_in_safe_mode(editor);

        const core::json::document made = editor.ok("asset.duplicate", core::json::object({
          {"assets", core::json::array({editor_test::TEST_SCENE})}
        }));
        constexpr std::string_view COPY = "assets://scenes/test 2.scene.json";
        REQUIRE(made.root()["copies"].size() == 1);
        CHECK(made.root()["copies"][0]["to"].as_string() == COPY);
        const std::filesystem::path copy = project / "assets" / "scenes" / "test 2.scene.json";
        CHECK(std::filesystem::exists(project / "assets" / "scenes" / "test 2.scene.json.meta"));
        CHECK(scripts_in(copy) == before);
        // The copy is a scene like any other.
        (void) editor.ok("scene.open", core::json::object({{"path", COPY}}));
        (void) editor.create_entity("Only in the copy");
        (void) editor.ok("scene.save");
        CHECK(scripts_in(copy) == before);
        CHECK(editor_test::read_text_file(copy).find("Only in the copy") != std::string::npos);

        // A copy goes through the same notes as a move, and still nobody answered for the planted one.
        CHECK_FALSE(planted_file_moved(project));
        CHECK(editor_test::read_text_file(project / MOVE_NOTE) == note);
        CHECK(open_in_safe_mode(editor) == "editor_test");
    }
#endif

    TEST_CASE("safe_mode - Undo takes a duplicated file away in Safe Mode") {
        editor_test::headless_editor_options options = {};
        options.safeMode = true;
        options.beforeStart = [](const std::filesystem::path &project) {
            editor_test::write_file_with_folders(project / "assets" / "Notes.txt", "kept");
        };
        editor_test::headless_editor editor(options);
        REQUIRE(open_in_safe_mode(editor) == "editor_test");
        const std::filesystem::path copy = editor.project_directory() / "assets" / "Notes 2.txt";
        (void) editor.ok("asset.duplicate", core::json::object({
          {"assets", core::json::array({"assets://Notes.txt"})}
        }));
        CHECK(editor_test::read_text_file(copy) == "kept");
        (void) editor.ok("history.undo");
        CHECK_FALSE(std::filesystem::exists(copy));
        CHECK(editor_test::read_text_file(editor.project_directory() / "assets" / "Notes.txt") == "kept");
    }

    TEST_CASE("safe_mode - an old project file is renamed for Safe Mode without anybody trusting the project") {
        const testing::log_capture logs = {};
        const testing::temp_directory userConfig = {};
        const testing::temp_directory directory("safe_mode_rename");
        const std::filesystem::path folder = directory.path() / "project";
        editor_test::write_file_with_folders(folder / "project.json", R"({"name":"Older Game"})");
        editor_application application = {};
        start_for_a_person(application, userConfig.path());
        const auto rename = find_rename(folder / "project.json");
        // For any other opening somebody has to answer for the project first.
        CONJURE_CHECK_ERROR(application.request_project_rename(rename), protocol_error_code::PROJECT_NOT_TRUSTED);
        CHECK_FALSE(application.has_pending_project_open());

        CONJURE_REQUIRE_OK(application.request_project_rename(rename, project_open_mode::SAFE_MODE));
        CHECK(std::filesystem::is_regular_file(folder / "project.json"));
        CONJURE_REQUIRE_OK(application.pump_frame());
        CHECK(application.startup_problem().empty());
        CHECK_FALSE(std::filesystem::exists(folder / "project.json"));
        CHECK(std::filesystem::is_regular_file(folder / "Older Game.cnjr"));
        const engine::project &project = CONJURE_REQUIRE_NOT_NULL(application.context().project());
        CHECK(project.description().name == "Older Game");
        CHECK(application.context().safe_mode());
        CHECK_FALSE(application.context().can_run_scripts());
        CHECK_FALSE(application.trust().is_trusted(folder));
        application.shutdown();
    }
}
