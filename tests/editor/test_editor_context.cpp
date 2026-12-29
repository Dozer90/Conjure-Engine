#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "conjure/core/clock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/editor/builtin_commands.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/console_buffer.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/protocol/loopback_transport.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/protocol/protocol_server.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/editor/user_settings.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"
#include "conjure/scene/scene_manager.h"
#include "editor/core/protocol/stdio_transport.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

// editor_context.h: the service owner every command runs against.

using namespace conjure;
using namespace conjure::editor;

namespace {
    class counting_task final : public frame_task {
        private:
            int *mTicks = nullptr;
            int mRemaining = 0;

        public:
            counting_task(int *ticks, int remaining) :
                mTicks(ticks),
                mRemaining(remaining) {}

            ~counting_task() override = default;

        public:
            bool tick(editor_context &) override {
                ++*mTicks;
                --mRemaining;
                return mRemaining <= 0;
            }
    };

    /// <summary>
    /// Registers "test.long_work": a command that is exempt from the timeout and leaves its reply in 'parked' for the
    /// case to answer.
    /// </summary>
    void add_long_work(command_registry &registry, const std::shared_ptr<async_reply> &parked) {
        command_descriptor work = {};
        work.name = "test.long_work";
        work.summary = "A stand-in that takes as long as the case wants.";
        work.argsSchema = R"({"type":"object"})";
        work.resultSchema = R"({"type":"object"})";
        work.flags = command_flags::ASYNC;
        work.owner = "test";
        work.handler = [parked](command_invocation &invocation) -> core::result<command_outcome> {
            invocation.reply.exempt_from_timeout();
            *parked = invocation.reply;
            return command_outcome{};
        };
        CONJURE_REQUIRE_OK(registry.add(std::move(work)));
    }

    /// <summary>
    /// The payloads of the selection.changed events the editor's client received since its last clear_events().
    /// </summary>
    std::vector<core::json::document> selection_payloads(const editor_test::headless_editor &editor) {
        std::vector<core::json::document> payloads = {};
        for (const protocol_event &event : editor.events()) {
            if (event.name == "selection.changed") {
                payloads.push_back(event.data);
            }
        }
        return payloads;
    }

    /// <summary>
    /// A scene file with one named root entity.
    /// </summary>
    std::string one_entity_scene_text(std::string_view name, std::string_view guid) {
        return std::format(
          R"({{"format":"conjure.scene","version":1,"name":"{0}","settings":{{}},"roots":["{1}"],)"
          R"("archive":{{"entities":[{{"components":{{"conjure.scene.name":{{"value":"{0}"}},)"
          R"("conjure.scene.guid":{{"value":"{1}"}}}}}}]}}}})",
          name,
          guid
        );
    }

    /// <summary>
    /// Writes a project named "other" in the editor's project folder ('extraMembers' as editor_test::write_project
    /// takes them), trusts it and opens it through project.open's restart; the editor is bound to it on return.
    /// </summary>
    void open_other_project(editor_test::headless_editor &editor, std::string_view extraMembers = {}) {
        const std::filesystem::path other = editor.project_directory() / "other_project";
        editor_test::write_project(other, "other", extraMembers);
        editor.trust_project(other);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        REQUIRE(editor.context().project()->description().name == "other");
    }

    [[nodiscard]] usize script_props_warnings(editor_context &context) {
        console_query warnings = {};
        warnings.minLevel = core::log_level::WARN;
        const auto lines = context.console().read(warnings);
        return static_cast<usize>(std::count_if(lines.begin(), lines.end(), [](const console_record &line) {
            return line.level == core::log_level::WARN && line.text.find("Conjure.props") != std::string::npos;
        }));
    }

    /// <summary>
    /// The ids of the successful responses among the lines of 'output', in the order they were written. Events
    /// and failed responses are left out.
    /// </summary>
    [[nodiscard]] std::vector<i64> answered_ids(const std::string &output) {
        std::vector<i64> ids = {};
        std::istringstream lines(output);
        std::string line = {};
        while (std::getline(lines, line)) {
            const core::result<protocol_response> response = parse_response(line);
            if (response.has_value() && response.value().ok && response.value().id.root().is_number()) {
                ids.push_back(response.value().id.root().as_i64());
            }
        }
        return ids;
    }

    /// <summary>
    /// Pumps 'editor' a frame at a time until its server says the standard input's client is closed, at most
    /// 'limit' frames, and returns how many frames that took.
    /// </summary>
    u32 pump_until_stdio_closed(editor_test::headless_editor &editor, u32 limit) {
        u32 frames = 0;
        while (!editor.application().server().stdio_closed() && frames < limit) {
            editor.pump(1);
            ++frames;
        }
        return frames;
    }
}

TEST_SUITE("editor/editor_context") {

    TEST_CASE("export_frame_budget - input and a held drag shorten the allowance until half a quiet second") {
        core::manual_clock time = {};
        export_frame_budget budget = {};
        const auto check = [&](f64 start, u64 events, bool drag, bool front, f64 seconds) {
            time.set(start);
            budget.begin(time, events, drag, front);
            time.set(start + seconds - 0.0001);
            CHECK(budget.more(time));
            time.set(start + seconds);
            CHECK_FALSE(budget.more(time));
        };
        check(0.0, 1, false, true, 0.006);
        check(0.49, 1, false, true, 0.006);
        check(0.50, 1, false, true, 0.025);
        check(1.0, 2, false, true, 0.006);
        check(2.0, 2, true, true, 0.006);
        check(2.3, 2, false, true, 0.006);
        check(2.4, 3, true, false, 0.025);
    }

    TEST_CASE("export_frame_budget - a stopped clock still bounds the number of operations") {
        core::manual_clock time = {};
        export_frame_budget budget = {};
        CHECK(export_frame_budget::MAX_RECORDS == 4096);
        for (int frame = 0; frame < 2; ++frame) {
            budget.begin(time, 0, false, false);
            for (usize record = 1; record < export_frame_budget::MAX_RECORDS; ++record) {
                REQUIRE(budget.more(time));
            }
            CHECK_FALSE(budget.more(time));
        }
    }

    TEST_CASE("editor_context - binds the engine services and reports the project and scene state") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        CHECK(context.is_headless());
        CHECK_FALSE(context.offscreen());
        CHECK(context.has_project());
        REQUIRE(context.project() != nullptr);
        CHECK(context.project()->description().name == "editor_test");
        CHECK(context.has_scene());
        CHECK(context.scene_path() == "assets://scenes/test.scene.json");
        CHECK_FALSE(context.scene_dirty());
        CHECK(context.components().types().size() > 0);
        CHECK(context.input() != nullptr);
        CHECK(context.modules() != nullptr);
        CHECK(context.asset_database() != nullptr);
        CHECK(context.assets() != nullptr);
        CHECK(context.host() != nullptr);
        CHECK(context.server() != nullptr);
        CHECK(context.registry().size() == builtin_command_count());
        CHECK(context.play().is_editing());
        CHECK(context.frame_index() == context.engine().time().frameIndex);
    }

    TEST_CASE("editor_context - opening a project names the shipped SDK before the first script or build") {
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        const std::filesystem::path root = editor.project_directory();
        const std::filesystem::path file = engine::script_artifacts_folder(root) / "Conjure.props";
        const testing::temp_directory expected = {};
        const std::filesystem::path managed = editor.context().engine().engine_directory() / "managed";
        REQUIRE(managed.is_absolute());
        CONJURE_REQUIRE_OK(engine::write_script_build_props(expected.path(), managed));
        const std::filesystem::path reference = engine::script_artifacts_folder(expected.path()) / "Conjure.props";
        CHECK(editor_test::read_text_file(file) == editor_test::read_text_file(reference));
        CHECK(editor_test::read_text_file(root / ".conjure" / ".gitignore") == "*\n");
        CHECK_FALSE(std::filesystem::exists(engine::game_project_file(root)));
        CHECK_FALSE(editor.context().script_compile_pending());
    }

    TEST_CASE("editor_context - project.open refreshes a moved SDK without changing user files or rewriting a match") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path first = editor.project_directory();
        const std::filesystem::path old = first / "old";
        const std::filesystem::path moved = first / "moved project";
        editor_test::write_project(old, "moved");
        const std::string custom = "<Project><!-- My own project --></Project>\n";
        editor_test::write_file_with_folders(old / "Game.csproj", custom);
        editor_test::write_file_with_folders(old / ".conjure" / ".gitignore", "/scripts/\n");
        CONJURE_REQUIRE_OK(engine::write_script_build_props(old, "old/managed"));
        std::filesystem::rename(old, moved);
        const std::filesystem::path file = engine::script_artifacts_folder(moved) / "Conjure.props";
        const std::filesystem::path current = engine::script_artifacts_folder(first) / "Conjure.props";
        const std::string expected = editor_test::read_text_file(current);
        editor.trust_project(moved);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(moved));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "moved");
        CHECK(editor_test::read_text_file(file) == expected);
        CHECK(editor_test::read_text_file(moved / "Game.csproj") == custom);
        CHECK(editor_test::read_text_file(moved / ".conjure" / ".gitignore") == "/scripts/\n");

        const auto earlier = std::filesystem::last_write_time(current) - std::chrono::hours(1);
        std::filesystem::last_write_time(current, earlier);
        editor.trust_project(first);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(first));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "editor_test");
        CHECK(std::filesystem::last_write_time(current) == earlier);
    }

    TEST_CASE("editor_context - a read-only SDK hint warns once and leaves the project open and usable") {
        constexpr std::filesystem::perms WRITE_BITS =
          std::filesystem::perms::owner_write | std::filesystem::perms::group_write |
          std::filesystem::perms::others_write;
        std::string original = {};
        editor_test::headless_editor_options options = {};
        options.beforeStart = [&original](const std::filesystem::path &root) {
            const std::filesystem::path file = engine::script_artifacts_folder(root) / "Conjure.props";
            CONJURE_REQUIRE_OK(engine::write_script_build_props(root, "other/managed"));
            original = editor_test::read_text_file(file);
            std::filesystem::permissions(file, WRITE_BITS, std::filesystem::perm_options::remove);
        };
        editor_test::headless_editor editor(options);
        const auto file = engine::script_artifacts_folder(editor.project_directory()) / "Conjure.props";
        std::filesystem::permissions(file, WRITE_BITS, std::filesystem::perm_options::add);
        REQUIRE(editor.context().has_project());
        CHECK(script_props_warnings(editor.context()) == 1);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        (void) editor.ok("script.create", core::json::object({{"name", "Mover"}}));
        const testing::temp_directory tools("editor_script_compile_without_props");
        editor_test::use_building_dotnet(editor, tools);
        editor_test::write_build_list(editor);
        CHECK(editor.ok("script.compile").root()["succeeded"].as_bool());
        CHECK(script_props_warnings(editor.context()) == 1);
#endif
        CHECK(editor_test::read_text_file(file) == original);
    }

    TEST_CASE("editor_context - a blocked scripts folder warns once and leaves the blocking file alone") {
        editor_test::headless_editor_options options = {};
        options.beforeStart = [](const std::filesystem::path &root) {
            editor_test::write_file_with_folders(engine::script_artifacts_folder(root), "mine");
        };
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().has_project());
        const auto folder = engine::script_artifacts_folder(editor.project_directory());
        CHECK(editor_test::read_text_file(folder) == "mine");
        CHECK(script_props_warnings(editor.context()) == 1);
    }

    TEST_CASE("regression - N3 the open scene is the first loaded scene, not a later additive one") {
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.scripting.enabled = false;
        engine::application application(std::move(desc));
        CONJURE_REQUIRE_OK(application.initialise());
        REQUIRE(application.context().scenes != nullptr);
        scene::scene_manager &scenes = *application.context().scenes;
        core::vfs::memory_file_system files = {};
        CONJURE_REQUIRE_OK(files.write_text_file(
          "scenes/first.scene.json",
          one_entity_scene_text("First", "7a3c1e52-0d4b-4f6a-9b2e-3c5d7e9f1a01")
        ));
        CONJURE_REQUIRE_OK(files.write_text_file(
          "scenes/added.scene.json",
          one_entity_scene_text("Added", "7a3c1e52-0d4b-4f6a-9b2e-3c5d7e9f1a02")
        ));
        CONJURE_REQUIRE_OK(scenes.load_file(files, "scenes/first.scene.json", scene::load_mode::REPLACE));
        CONJURE_REQUIRE_OK(scenes.load_file(files, "scenes/added.scene.json", scene::load_mode::ADDITIVE));
        REQUIRE(scenes.loaded_scenes().size() == 2);

        // Declared after the application so it is destroyed first; the engine shuts down while the context's module
        // consumer is still alive, as editor_application::shutdown does it.
        editor_context context(application, nullptr, editor_display_mode::HEADLESS);
        CHECK(context.has_scene());
        CHECK(context.scene_path() == "scenes/first.scene.json");
        CHECK_FALSE(context.scene_dirty());
        application.shutdown();
    }

    TEST_CASE("editor_context - the display mode decides headless, offscreen and the viewport commands") {
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.scripting.enabled = false;
        engine::application application(std::move(desc));
        CONJURE_REQUIRE_OK(application.initialise());
        editor_display_mode mode = editor_display_mode::HEADLESS;
        bool headless = true;
        bool offscreen = false;
        SUBCASE("WINDOWED") {
            mode = editor_display_mode::WINDOWED;
            headless = false;
        }
        SUBCASE("HEADLESS") {
            mode = editor_display_mode::HEADLESS;
        }
        SUBCASE("HEADLESS_OFFSCREEN") {
            mode = editor_display_mode::HEADLESS_OFFSCREEN;
            offscreen = true;
        }
        // Declared after the application so it is destroyed first; the engine shuts down while the context's module
        // consumer is still alive, as editor_application::shutdown does it.
        editor_context context(application, nullptr, mode);
        const editor_display_mode reported = context.display_mode();
        const bool reportedHeadless = context.is_headless();
        // headless() is the former name of is_headless(), kept for one wave (code sweep F624).
        CONJURE_TEST_DEPRECATED_BEGIN
        const bool reportedFormerHeadless = context.headless();
        CONJURE_TEST_DEPRECATED_END
        const bool reportedOffscreen = context.offscreen();
        const core::json::document state = context.describe_state();

        // A client's view.debug_draw needs a viewport: a window or an off-screen target, not a bare headless session.
        protocol_request request = {};
        request.id = make_id(1);
        request.clientId = 1;
        request.command = "view.debug_draw";
        request.args = core::json::object({{"bounds", true}});
        const std::optional<protocol_response> response = context.dispatcher().dispatch(request);
        const bool boundsDrawn = context.debug_draw().bounds;
        // The Scene view's own overlay buttons send it as client 0, wherever that view is drawn.
        const bool gridBefore = context.debug_draw().grid;
        request.id = make_id(2);
        request.clientId = 0;
        request.args = core::json::object({{"grid", !gridBefore}});
        const std::optional<protocol_response> own = context.dispatcher().dispatch(request);
        const bool gridAfter = context.debug_draw().grid;
        application.shutdown();

        CHECK(reported == mode);
        CHECK(reportedHeadless == headless);
        CHECK(reportedFormerHeadless == headless);
        CHECK(reportedOffscreen == offscreen);
        CHECK(state.root()["headless"].as_bool() == headless);
        CHECK(state.root()["offscreen"].as_bool() == offscreen);
        REQUIRE(response.has_value());
        CHECK(response->ok == (mode != editor_display_mode::HEADLESS));
        CHECK(boundsDrawn == (mode != editor_display_mode::HEADLESS));
        if (mode == editor_display_mode::HEADLESS) {
            CHECK(response->errorCode == protocol_error_code::NOT_AVAILABLE);
        }
        REQUIRE(own.has_value());
        CHECK(own->ok);
        CHECK(gridAfter != gridBefore);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - #424 an editor that can't run scripts says so in its Console and keeps the scripts") {
        // An empty managed folder starts no .NET, whether this machine has a runtime or not.
        testing::log_capture logs = {};
        const testing::temp_directory directory("editor_without_dotnet");
        editor_test::write_project(directory.path() / "project", "without_dotnet");
        core::result<engine::project> project = engine::project::load(directory.path() / "project");
        CONJURE_REQUIRE_OK(project);
        const std::filesystem::path managed = directory.path() / "managed";
        std::filesystem::create_directories(managed);
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.editor = true;
        desc.config.scripting.enabled = true;
        desc.config.scripting.required = false;
        desc.config.scripting.useNullHost = false;
        desc.config.scripting.managedDirectory = managed;
        desc.project = std::move(project).value();
        engine::application application(std::move(desc));
        CONJURE_REQUIRE_OK(application.initialise());

        // Declared after the application so it is destroyed first; the engine shuts down while the context's module
        // consumer is still alive, as editor_application::shutdown does it.
        editor_context context(application, nullptr, editor_display_mode::HEADLESS);
        REQUIRE(context.scripting() != nullptr);
        CHECK_FALSE(context.can_run_scripts());
        // The engine said it before there was a Console to record it.
        console_query warnings = {};
        warnings.minLevel = core::log_level::WARN;
        const std::vector<console_record> said = context.console().read(warnings);
        CHECK(std::count_if(said.begin(), said.end(), [](const console_record &record) {
            return record.text.find("scripts can't run") != std::string::npos;
        }) == 1);

        i64 lastId = 0;
        const auto send = [&context, &lastId](std::string_view command, core::json::document args) {
            protocol_request request = {};
            request.id = make_id(++lastId);
            request.command = std::string(command);
            request.args = std::move(args);
            const std::optional<protocol_response> response = context.dispatcher().dispatch(request);
            REQUIRE(response.has_value());
            return *response;
        };
        const protocol_response collected = send("script.gc", core::json::document::object());
        CHECK_FALSE(collected.ok);
        CHECK(collected.errorCode == protocol_error_code::NOT_AVAILABLE);

        REQUIRE(send("scene.new", core::json::object({{"name", "kept"}})).ok);
        const protocol_response made = send("entity.create", core::json::object({{"name", "Holder"}}));
        REQUIRE(made.ok);
        const std::string holder = std::string(made.result.root()["guid"].as_string());
        REQUIRE(send("script.attach", core::json::object({
          {"entity", holder},
          {"className", "Game.Follower"},
          {"fields", core::json::object({{"speed", 3}})},
        })).ok);
        const core::json::document script = core::json::object({{"entity", holder}, {"path", "script"}});
        const core::json::document before = send("component.get", script).result;
        CHECK(send("play.start", core::json::document::object()).ok);
        CONJURE_CHECK_OK(application.step_frame());
        CHECK(send("play.stop", core::json::document::object()).ok);
        CHECK(send("component.get", script).result == before);
        CHECK(before.root()["value"]["scripts"][0]["class"].as_string() == "Game.Follower");
        CHECK_FALSE(logs.contains(core::log_level::WARN, "is not in the loaded assembly"));
        application.shutdown();
    }
#endif

    TEST_CASE("regression - code sweep F634 the editor_context constructor takes a display mode, not two bools") {
        // (engine, host, true, true) and (engine, host, false, true) both compiled: the second asked for an
        // off-screen target with a window. Only the three display modes can be written now.
        CHECK(std::is_constructible_v<editor_context, engine::application &, editor_host *, editor_display_mode>);
        CHECK_FALSE(std::is_constructible_v<editor_context, engine::application &, editor_host *, bool, bool>);
        CHECK_FALSE(std::is_constructible_v<editor_context, engine::application &, editor_host *, bool>);
        CHECK_FALSE(std::is_constructible_v<editor_context, engine::application &, editor_host *, int>);
    }

    TEST_CASE("display_mode_for - the headless and offscreen options pick the display mode") {
        editor_options options = {};
        editor_display_mode expected = editor_display_mode::WINDOWED;
        SUBCASE("neither is WINDOWED") {
            expected = editor_display_mode::WINDOWED;
        }
        SUBCASE("headless alone is HEADLESS") {
            options.headless = true;
            expected = editor_display_mode::HEADLESS;
        }
        SUBCASE("headless with offscreen is HEADLESS_OFFSCREEN") {
            options.headless = true;
            options.offscreen = true;
            expected = editor_display_mode::HEADLESS_OFFSCREEN;
        }
        SUBCASE("offscreen without headless is WINDOWED") {
            // parse_editor_options refuses this pair; options built in code get a window, as make_engine_desc does.
            options.offscreen = true;
            expected = editor_display_mode::WINDOWED;
        }
        CHECK(display_mode_for(options) == expected);
    }

    TEST_CASE("editor_context - editor_application builds the context in the display mode of its options") {
        // A WINDOWED start needs a real window, so only the two headless modes are started here; display_mode_for
        // above covers the options that give WINDOWED.
        testing::log_capture logs = {};
        editor_options options = {};
        options.headless = true;
        options.aiPort = u16{0};
        options.engineArguments = {"--log-level", "warn"};
        editor_display_mode expected = editor_display_mode::HEADLESS;
        SUBCASE("headless") {
            expected = editor_display_mode::HEADLESS;
        }
        SUBCASE("headless with offscreen") {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            options.offscreen = true;
            expected = editor_display_mode::HEADLESS_OFFSCREEN;
#else
            MESSAGE("an --offscreen start needs the renderer, which this build leaves out");
            return;
#endif
        }
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        const editor_context &context = application.context();
        CHECK(context.display_mode() == expected);
        CHECK(context.is_headless());
        CHECK(context.offscreen() == (expected == editor_display_mode::HEADLESS_OFFSCREEN));
        application.shutdown();
    }

    TEST_CASE("editor_context - the revision counts mutations and marks the scene dirty") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const u64 before = context.revision();
        (void) editor.create_entity("a");
        CHECK(context.revision() == before + 1);
        CHECK(context.scene_dirty());
        context.set_scene_dirty(false);
        CHECK_FALSE(context.scene_dirty());
        const u64 bumped = context.bump_revision();
        CHECK(bumped == before + 2);
        // The revision alone is not a scene edit: scene.save keeps the flag clear after its own bump.
        CHECK_FALSE(context.scene_dirty());
        (void) editor.ok("history.undo");
        CHECK(context.scene_dirty());
    }

    TEST_CASE("editor_context - normalise_scene_path adds the mount and the extension") {
        CHECK(editor_context::normalise_scene_path("scenes/level") == "assets://scenes/level.scene.json");
        CHECK(editor_context::normalise_scene_path("/scenes/level.json") == "assets://scenes/level.scene.json");
        CHECK(editor_context::normalise_scene_path("assets://a.scene.json") == "assets://a.scene.json");
        CHECK(editor_context::normalise_scene_path("project://x/y") == "project://x/y.scene.json");
        CHECK(editor_context::normalise_scene_path("  ").empty());
    }

    TEST_CASE("regression - F754 normalise_scene_path canonicalises separators, dot segments and the suffix case") {
        CHECK(editor_context::normalise_scene_path("scenes\\back") == "assets://scenes/back.scene.json");
        CHECK(editor_context::normalise_scene_path("scenes//d") == "assets://scenes/d.scene.json");
        CHECK(
          editor_context::normalise_scene_path("./scenes/../scenes/x.scene.json") == "assets://scenes/x.scene.json"
        );
        CHECK(editor_context::normalise_scene_path("scenes/MAIN.SCENE.JSON") == "assets://scenes/MAIN.SCENE.JSON");
        CHECK(editor_context::normalise_scene_path("scenes/level.JSON") == "assets://scenes/level.scene.json");
        CHECK(editor_context::normalise_scene_path("assets://scenes\\a//b") == "assets://scenes/a/b.scene.json");
        CHECK(editor_context::normalise_scene_path("\\scenes\\level") == "assets://scenes/level.scene.json");
        CHECK(editor_context::normalise_scene_path("../out").empty());
        CHECK(editor_context::normalise_scene_path("..").empty());
        CHECK(editor_context::normalise_scene_path("scenes/../../out").empty());
        CHECK(editor_context::normalise_scene_path("assets://../out").empty());
        CHECK(editor_context::normalise_scene_path("./").empty());
        // A drive-letter path names a place outside every mount; a rooted ".." stays at the mount root.
        CHECK(editor_context::normalise_scene_path("C:/elsewhere/x").empty());
        CHECK(editor_context::normalise_scene_path("assets://C:/elsewhere/x").empty());
        CHECK(editor_context::normalise_scene_path("/../x") == "assets://x.scene.json");
    }

    TEST_CASE("editor_context - names_asset and is_open_scene tell the asset a path names") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        (void) editor.ok("scene.save");
        (void) editor_test::write_tiny_png(editor.project_directory() / "assets" / "plain.png");
        const core::json::document png = editor.ok("asset.import", core::json::object({{"source", "plain.png"}}));
        const std::optional<core::uuid> pngId = core::uuid::parse(png.root()["uuid"].as_string());
        const std::optional<core::uuid> sceneId = core::uuid::parse(editor.ok(
          "asset.info",
          core::json::object({{"asset", editor_test::TEST_SCENE}})
        ).root()["uuid"].as_string());
        REQUIRE(pngId.has_value());
        REQUIRE(sceneId.has_value());

        CHECK(context.names_asset("assets://plain.png", *pngId));
        CHECK(context.names_asset(editor_test::TEST_SCENE, *sceneId));
        // Another asset's path, no path, a file that is not there, another mount and an unknown asset name none.
        CHECK_FALSE(context.names_asset(editor_test::TEST_SCENE, *pngId));
        CHECK_FALSE(context.names_asset("", *pngId));
        CHECK_FALSE(context.names_asset("assets://absent.png", *pngId));
        CHECK_FALSE(context.names_asset("project://assets/plain.png", *pngId));
        CHECK_FALSE(context.names_asset("plain.png", *pngId));
        CHECK_FALSE(context.names_asset("assets://plain.png", core::uuid::generate()));

        CHECK(context.is_open_scene(*sceneId));
        CHECK_FALSE(context.is_open_scene(*pngId));
        // A scene that was never saved has no file, and a closed one is not open.
        (void) editor.ok("scene.new", core::json::object({{"name", "fresh"}}));
        CHECK_FALSE(context.is_open_scene(*sceneId));
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/test"}}));
        CHECK(context.is_open_scene(*sceneId));
        (void) editor.ok("scene.close");
        CHECK_FALSE(context.is_open_scene(*sceneId));
    }

    TEST_CASE("regression - code sweep F656 names_asset compares files, not spellings") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        (void) editor.ok("scene.save");
        const std::optional<core::uuid> sceneId = core::uuid::parse(editor.ok(
          "asset.info",
          core::json::object({{"asset", editor_test::TEST_SCENE}})
        ).root()["uuid"].as_string());
        REQUIRE(sceneId.has_value());
        // A second name of the same file that the database has not registered: a hard link stands in, on every
        // volume that has hard links, for the other spelling a volume that ignores case accepts.
        const std::filesystem::path alias = editor.project_directory() / "assets" / "scenes" / "alias.scene.json";
        std::error_code linkError = {};
        std::filesystem::create_hard_link(editor_test::test_scene_file(editor), alias, linkError);
        if (linkError) {
            MESSAGE("the volume refused a hard link (" << linkError.message() << "): the alias half is skipped");
            return;
        }
        CHECK(context.names_asset("assets://scenes/alias.scene.json", *sceneId));
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/alias"}}));
        REQUIRE(context.scene_path() == "assets://scenes/alias.scene.json");
        CHECK(context.is_open_scene(*sceneId));
        // A file of its own is another asset however alike the names are.
        std::error_code copyError = {};
        std::filesystem::copy_file(
          editor_test::test_scene_file(editor),
          editor.project_directory() / "assets" / "scenes" / "copy.scene.json",
          copyError
        );
        REQUIRE_FALSE(copyError);
        CHECK_FALSE(context.names_asset("assets://scenes/copy.scene.json", *sceneId));
    }

    TEST_CASE("editor_context - the viewport aspect starts at 16:9 and ignores values that are not positive") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        CHECK(context.viewport_aspect() == doctest::Approx(16.0f / 9.0f));
        context.set_viewport_aspect(1.5f);
        CHECK(context.viewport_aspect() == doctest::Approx(1.5f));
        context.set_viewport_aspect(0.0f);
        context.set_viewport_aspect(-2.0f);
        context.set_viewport_aspect(std::numeric_limits<f32>::infinity());
        context.set_viewport_aspect(std::numeric_limits<f32>::quiet_NaN());
        CHECK(context.viewport_aspect() == doctest::Approx(1.5f));
    }

    TEST_CASE("editor_context - the bootstrap project is the engine source's until replaced") {
        // Owner decision OWN-INSTALL: an editor built with scripting knows the Conjure.Bootstrap project of the source
        // it was built from (this checkout, so the file exists); one built without scripting, or built to be installed
        // (CONJURE_TRIM_BUILD_PATHS, ticket #101), knows none.
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
#if CONJURE_EDITOR_TEST_KNOWS_ENGINE_SOURCE
        CHECK(context.bootstrap_project().filename() == "Conjure.Bootstrap.csproj");
        std::error_code probe = {};
        CHECK(std::filesystem::is_regular_file(context.bootstrap_project(), probe));
#else
        CHECK(context.bootstrap_project().empty());
#endif
        const std::filesystem::path replacement = std::filesystem::path("elsewhere") / "Conjure.Bootstrap.csproj";
        context.set_bootstrap_project(replacement);
        CHECK(context.bootstrap_project() == replacement);
        context.set_bootstrap_project({});
        CHECK(context.bootstrap_project().empty());
    }

    TEST_CASE("editor_context - the prebuilt managed directory defaults to the engine's managed directory") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        CHECK(context.prebuilt_managed_directory() == context.engine().managed_directory());
        const std::filesystem::path installed = std::filesystem::path("install") / "managed";
        context.set_prebuilt_managed_directory(installed);
        CHECK(context.prebuilt_managed_directory() == installed);
        context.set_prebuilt_managed_directory({});
        CHECK(context.prebuilt_managed_directory() == context.engine().managed_directory());
    }

    TEST_CASE("regression - F727 an editor.wait_frames whose client disconnected leaves the frame tasks at once") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        command_dispatcher &dispatcher = context.dispatcher();
        const u32 client = context.events().register_client({});
        const usize tasksBefore = context.frame_task_count();
        protocol_request request = {};
        request.id = make_id(1);
        request.command = "editor.wait_frames";
        request.args = core::json::object({{"frames", 100000000}});
        request.clientId = client;

        SUBCASE("the client disconnected") {
            CHECK_FALSE(dispatcher.dispatch(request).has_value());
            CHECK(context.frame_task_count() == tasksBefore + 1);
            dispatcher.cancel_client(client);
            editor.pump(1);
            CHECK(context.frame_task_count() == tasksBefore);
        }
        SUBCASE("the request timed out") {
            dispatcher.set_async_timeout_seconds(0.0);
            CHECK_FALSE(dispatcher.dispatch(request).has_value());
            CHECK(context.frame_task_count() == tasksBefore + 1);
            editor.pump(1);
            dispatcher.set_async_timeout_seconds(30.0);
            CHECK(dispatcher.pending_count() == 0);
            CHECK(context.frame_task_count() == tasksBefore);
        }
        context.events().unregister_client(client);
    }

    TEST_CASE("regression - F481 editor.exec_file whose file leaves a transaction open records one entry") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path file = editor.project_directory() / "open_transaction.json";
        {
            std::ofstream output(file, std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << R"([{"cmd":"editor.begin_transaction","args":{"label":"Left open"}},)"
                      R"({"cmd":"entity.create","args":{"name":"a"}},{"cmd":"entity.create","args":{"name":"b"}}])";
        }
        const usize clientsBefore = editor.context().events().client_count();
        const core::json::document summary = editor.ok(
          "editor.exec_file",
          core::json::object({{"path", file.generic_string()}})
        );
        CHECK(summary.root()["succeeded"].as_u64() == 3);
        CHECK_FALSE(editor.context().undo().has_open_transaction());
        REQUIRE(editor.context().undo().size() == 1);
        CHECK(editor.context().undo().entries().front()->label == "Left open");
        CHECK(editor.context().undo().entries().front()->undo.size() == 2);
        CHECK(editor.context().events().client_count() == clientsBefore);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().world().entity_count() == 0);
    }

    TEST_CASE("regression - F481 editor.exec_file stops dispatching when its issuing client disconnects") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const std::filesystem::path file = editor.project_directory() / "wait_then_create.json";
        {
            std::ofstream output(file, std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << R"([{"cmd":"entity.create","args":{"name":"First"}},)"
                      R"({"cmd":"editor.wait_frames","args":{"frames":5}},)"
                      R"({"cmd":"entity.create","args":{"name":"Later"}}])";
        }
        const usize clientsBefore = context.events().client_count();
        int responses = 0;
        const u32 client = context.events().register_client({});
        context.register_response_sink(client, [&responses](const protocol_response &) {
            ++responses;
        });
        protocol_request request = {};
        request.id = make_id(3);
        request.command = "editor.exec_file";
        request.args = core::json::object({{"path", file.generic_string()}});
        request.clientId = client;
        CHECK_FALSE(context.dispatcher().dispatch(request).has_value());
        // The first frame runs the first request and parks on the wait; then the issuer goes away.
        editor.pump(1);
        CHECK(editor.ok("entity.find", core::json::object({{"name", "First"}})).root()["total"].as_u64() == 1);
        context.dispatcher().cancel_client(client);
        editor.pump(10);
        CHECK(editor.ok("entity.find", core::json::object({{"name", "Later"}})).root()["total"].as_u64() == 0);
        CHECK(context.frame_task_count() == 0);
        CHECK(context.dispatcher().pending_count() == 0);
        CHECK(responses == 0);
        context.unregister_response_sink(client);
        context.events().unregister_client(client);
        CHECK(context.events().client_count() == clientsBefore);
    }

    TEST_CASE("editor.exec_file - a drag waits out the timeout without losing a command or a batch") {
        core::manual_clock clock = {};
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        auto &dispatcher = context.dispatcher();
        dispatcher.set_clock(&clock);
        const auto file = editor.project_directory() / "drag.json";
        SUBCASE("discard and open a saved scene") {
            (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/empty"}}));
            (void) editor.create_entity("Unsaved");
            const u64 generation = context.scene_generation();
            {
                std::ofstream output(file);
                REQUIRE(output.is_open());
                output << R"([{"cmd":"scene.open","args":{"path":"scenes/empty","discard":true}}])";
            }
            editor_test::parked_client client(editor);
            context.set_value_drag(true);
            REQUIRE_FALSE(client.dispatch("editor.exec_file", core::json::object({
              {"path", file.generic_string()}
            })).has_value());
            editor.pump(4);
            CHECK_FALSE(client.reply().has_value());
            CHECK(context.scene_generation() == generation);
            CHECK(context.scene_dirty());
            CHECK(editor.scene().world().entity_count() == 1);
            context.set_value_drag(false);
            const auto reply = client.wait();
            REQUIRE(reply.ok);
            CHECK(reply.result.root()["succeeded"].as_u64() == 1);
            CHECK(context.scene_generation() == generation + 1);
            CHECK_FALSE(context.scene_dirty());
            CHECK(editor.scene().world().entity_count() == 0);
        }
        SUBCASE("wait between edits") {
            {
                std::ofstream output(file);
                REQUIRE(output.is_open());
                output << R"([{"cmd":"entity.create","args":{"name":"First"}},)"
                       << R"({"cmd":"editor.wait_frames","args":{"frames":3}},)";
                SUBCASE("one command") {
                    output << R"({"cmd":"entity.create","args":{"name":"Next"}}])";
                }
                SUBCASE("a batch") {
                    output << R"({"cmd":"editor.batch","args":{"commands":[)"
                           << R"({"cmd":"entity.create","args":{"name":"Next"}}]}}])";
                }
            }
            editor_test::parked_client client(editor);
            REQUIRE_FALSE(client.dispatch("editor.exec_file", core::json::object({
              {"path", file.generic_string()}
            })).has_value());
            editor.pump(1);
            REQUIRE(editor.scene().world().entity_count() == 1);
            context.set_value_drag(true);
            editor.pump(8);
            REQUIRE(dispatcher.has_request_without_timeout(client.client_id()));
            clock.advance(1000.0);
            editor.pump(2);
            CHECK_FALSE(client.reply().has_value());
            CHECK(editor.scene().world().entity_count() == 1);
            context.set_value_drag(false);
            const auto reply = client.wait();
            REQUIRE(reply.ok);
            CHECK(reply.result.root()["succeeded"].as_u64() == 3);
            CHECK(editor.scene().world().entity_count() == 2);
        }
        dispatcher.set_clock(nullptr);
    }

    TEST_CASE("editor.exec_file - a file takes as long as a request that is exempt from the timeout") {
        // Declared first so it outlives the editor whose dispatcher reads it.
        core::manual_clock clock = {};
        editor_test::headless_editor editor = {};
        const std::shared_ptr<async_reply> parked = std::make_shared<async_reply>();
        add_long_work(editor.context().registry(), parked);
        command_dispatcher &dispatcher = editor.context().dispatcher();
        dispatcher.set_clock(&clock);
        const std::filesystem::path file = editor.project_directory() / "long.json";
        {
            std::ofstream output(file, std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << R"([{"cmd":"test.long_work"}])";
        }
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(
          client.dispatch("editor.exec_file", core::json::object({{"path", file.generic_string()}})).has_value()
        );
        // The first frame starts the file's request, the second waits for it.
        editor.pump(2);
        REQUIRE(parked->is_valid());
        clock.advance(1000.0);
        editor.pump(2);
        CHECK_FALSE(client.reply().has_value());
        REQUIRE(parked->is_valid());
        parked->succeed(core::json::document::object());
        editor.pump(3);
        REQUIRE(client.reply().has_value());
        CHECK(client.reply()->ok);
        CHECK(client.reply()->result.root()["succeeded"].as_u64() == 1);
        dispatcher.set_clock(nullptr);
    }

    TEST_CASE("editor_context - describe_state carries project, scene, play state, selection and clients") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("picked");
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        const core::json::document state = editor.context().describe_state();
        CHECK(state.root()["project"]["name"].as_string() == "editor_test");
        CHECK(state.root()["scene"]["open"].as_bool());
        CHECK(state.root()["playState"].as_string() == "editing");
        CHECK(state.root()["selection"].size() == 1);
        CHECK(state.root()["headless"].as_bool());
        CHECK(state.root().contains("port"));
        CHECK(state.root().contains("frame"));
        CHECK(state.root()["revision"].as_u64() == editor.context().revision());
        CHECK(state.root().contains("clients"));
        CHECK(state.root().contains("agents"));
        // No project is being asked about.
        REQUIRE(state.root().contains("trustPrompt"));
        CHECK(state.root()["trustPrompt"].is_null());
    }

    TEST_CASE("editor_context - the trust prompt is raised only where a window can ask, and closes for its project") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const std::filesystem::path asked = editor.project_directory() / "asked";
        const std::filesystem::path other = editor.project_directory() / "other";
        // The application hands its project_trust to the context and leaves prompts off for a headless session.
        CHECK(context.trust() == &editor.application().trust());
        CHECK_FALSE(context.trust_prompt_enabled());
        CHECK_FALSE(context.raise_trust_prompt(asked));
        CHECK_FALSE(context.trust_prompt().has_value());

        context.set_trust_prompt_enabled(true);
        CHECK(context.trust_prompt_enabled());
        // No project, no question.
        CHECK_FALSE(context.raise_trust_prompt({}));
        CHECK_FALSE(context.trust_prompt().has_value());
        // The question names the folder an answer records: the project key, resolved by the file system. Compared
        // as keys, not with the spelling given: on macOS the scratch folder lies behind a link (/var is
        // /private/var), and on Windows a short 8.3 name in it is resolved to its long form.
        const std::string askedKey = editor_test::project_key_of(asked);
        const auto promptKey = [&context]() {
            REQUIRE(context.trust_prompt().has_value());
            return editor_test::project_key_of(*context.trust_prompt());
        };
        REQUIRE(context.raise_trust_prompt(asked));
        CHECK(promptKey() == askedKey);
        CHECK(context.describe_state().root()["trustPrompt"].as_string() == context.trust_prompt()->generic_string());

        SUBCASE("a later question replaces it") {
            REQUIRE(context.raise_trust_prompt(other));
            CHECK(promptKey() == editor_test::project_key_of(other));
        }
        SUBCASE("it closes for its own project, whatever the spelling, and for no other") {
            context.close_trust_prompt_for(other);
            CHECK(context.trust_prompt().has_value());
            context.close_trust_prompt_for(asked / "sub" / "..");
            CHECK_FALSE(context.trust_prompt().has_value());
            // Closing when nothing is asked is harmless.
            context.close_trust_prompt_for(asked);
            CHECK_FALSE(context.trust_prompt().has_value());
        }
        SUBCASE("it can be dismissed unanswered") {
            context.dismiss_trust_prompt();
            CHECK_FALSE(context.trust_prompt().has_value());
            CHECK(context.describe_state().root()["trustPrompt"].is_null());
            CHECK_FALSE(editor.application().trust().is_trusted(asked));
        }
        SUBCASE("it survives an engine restart over another project and closes when its own project opens") {
            editor_test::write_project(asked, "asked");
            editor_test::write_project(other, "other");
            editor.trust_project(other);
            (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}}));
            editor.pump(1);
            REQUIRE(context.project()->description().name == "other");
            CHECK(promptKey() == askedKey);
            editor.trust_project(asked);
            (void) editor.ok("project.open", core::json::object({{"path", asked.generic_string()}}));
            editor.pump(1);
            REQUIRE(context.project()->description().name == "asked");
            CHECK_FALSE(context.trust_prompt().has_value());
        }
        SUBCASE("turning prompts off keeps a question that is already there") {
            context.set_trust_prompt_enabled(false);
            CHECK(context.trust_prompt().has_value());
            CHECK_FALSE(context.raise_trust_prompt(other));
            CHECK(promptKey() == askedKey);
        }
    }

    TEST_CASE("regression - code sweep F187 editor_context the trust question shows the folder an answer records, not "
              "the spelling it was given") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        context.set_trust_prompt_enabled(true);
        std::filesystem::path spelling = {};
        SUBCASE("a spelling with a detour") {
            spelling = editor.project_directory() / "asked" / "sub" / "..";
        }
        SUBCASE("a spelling relative to the working directory") {
            spelling = "conjure_f187_relative_project";
        }
        CAPTURE(spelling.generic_string());
        // project.trust records the key; the window shows the question's text and editor.state reports it, so all
        // three must be the same folder, written out in full.
        const std::string key = editor_test::project_key_of(spelling);
        REQUIRE(context.raise_trust_prompt(spelling));
        REQUIRE(context.trust_prompt().has_value());
        const std::u8string shown = context.trust_prompt()->generic_u8string();
        CHECK(std::string(shown.begin(), shown.end()) == key);
        CHECK(context.trust_prompt()->is_absolute());
        CHECK(context.describe_state().root()["trustPrompt"].as_string() == context.trust_prompt()->generic_string());
    }

    TEST_CASE("editor_context - describe_state counts every connection as clients and the agents among them") {
        // The status bar counts agents; the AI session panel's in-process loopback client is a connection, not one.
        editor_test::headless_editor editor = {};
        protocol_server *original = editor.context().server();
        event_broadcaster events = {};
        protocol_server server(events);
        editor.context().set_server(&server);
        loopback_client panel = server.local_loopback().connect();
        std::istringstream input = {};
        std::ostringstream output = {};
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        std::vector<protocol_request> requests = {};
        server.poll(requests);
        REQUIRE(server.client_count() == 2);
        REQUIRE(server.agent_count() == 1);
        const core::json::document state = editor.context().describe_state();
        CHECK(state.root()["clients"].as_u64() == 2);
        CHECK(state.root()["agents"].as_u64() == 1);
        // The stdio agent's input ended: only the panel's connection is left, and no agent.
        server.poll(requests);
        const core::json::document after = editor.context().describe_state();
        CHECK(after.root()["clients"].as_u64() == 1);
        CHECK(after.root()["agents"].as_u64() == 0);
        // Without a server both are 0.
        editor.context().set_server(nullptr);
        const core::json::document none = editor.context().describe_state();
        CHECK(none.root()["clients"].as_u64() == 0);
        CHECK(none.root()["agents"].as_u64() == 0);
        panel.disconnect();
        editor.context().set_server(original);
    }

    TEST_CASE("editor_context - frame tasks tick until they finish") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        int ticks = 0;
        context.add_frame_task(std::make_unique<counting_task>(&ticks, 3));
        context.add_frame_task(nullptr);
        CHECK(context.frame_task_count() == 1);
        editor.pump(1);
        CHECK(ticks == 1);
        editor.pump(5);
        CHECK(ticks == 3);
        CHECK(context.frame_task_count() == 0);
    }

    TEST_CASE("regression - editor.exec_file whose file opens a project answers CANCELLED and leaves no sink") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "second";
        (void) editor.ok("project.create", core::json::object({{"path", other.generic_string()}, {"name", "Second"}}));
        // project.open restarts the engine at the next frame boundary; the wait_frames that follows is still
        // parked when that happens.
        const std::filesystem::path file = editor.project_directory() / "open_then_wait.json";
        {
            std::ofstream output(file, std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << std::format(
              R"([{{"cmd":"project.open","args":{{"path":"{}"}}}},)"
              R"({{"cmd":"editor.wait_frames","args":{{"frames":5}}}}])",
              other.generic_string()
            );
        }
        const usize clientsBefore = editor.context().events().client_count();
        const protocol_response response = editor.send(
          "editor.exec_file",
          core::json::object({{"path", file.generic_string()}})
        );
        CHECK_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::CANCELLED);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Second");
        // Nothing of the old task survives: no pending ticket, no frame task, no exec client, and pumping well
        // past where a stale ticket would have timed out delivers nothing to a destroyed sink.
        CHECK(editor.context().dispatcher().pending_count() == 0);
        CHECK(editor.context().frame_task_count() == 0);
        CHECK(editor.context().events().client_count() == clientsBefore);
        editor.context().dispatcher().set_async_timeout_seconds(0.0);
        editor.pump(5);
        editor.context().dispatcher().set_async_timeout_seconds(30.0);
        CHECK(editor.ok("project.info").root()["name"].as_string() == "Second");
    }

    TEST_CASE("regression - rebind cancels the pending asynchronous requests instead of letting them time out") {
        editor_test::headless_editor editor = {};
        command_dispatcher &dispatcher = editor.context().dispatcher();
        std::optional<protocol_response> captured = std::nullopt;
        const u32 client = editor.context().events().register_client({});
        editor.context().register_response_sink(client, [&captured](const protocol_response &response) {
            captured = response;
        });
        protocol_request request = {};
        request.id = make_id(9);
        request.command = "editor.wait_frames";
        request.args = core::json::object({{"frames", 100000}});
        request.clientId = client;
        CHECK_FALSE(dispatcher.dispatch(request).has_value());
        CHECK(dispatcher.pending_count(client) == 1);
        const std::filesystem::path other = editor.project_directory() / "second";
        (void) editor.ok("project.create", core::json::object({{"path", other.generic_string()}, {"name", "Second"}}));
        (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}}));
        editor.pump(2);
        REQUIRE(captured.has_value());
        CHECK_FALSE(captured->ok);
        CHECK(captured->errorCode == protocol_error_code::CANCELLED);
        CHECK(captured->id.root().as_i64() == 9);
        CHECK(dispatcher.pending_count() == 0);
        CHECK(editor.context().frame_task_count() == 0);
        editor.context().unregister_response_sink(client);
        editor.context().events().unregister_client(client);
    }

    TEST_CASE("editor_context - response sinks receive the responses of their client") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        std::vector<protocol_response> received = {};
        const u32 client = context.events().register_client({});
        context.register_response_sink(client, [&received](const protocol_response &response) {
            received.push_back(response);
        });
        protocol_response response = make_ok_response(make_id(4).root(), core::json::document::object());
        response.clientId = client;
        context.deliver_response(response);
        REQUIRE(received.size() == 1);
        CHECK(received[0].id.root().as_i64() == 4);
        context.unregister_response_sink(client);
        context.deliver_response(response);
        CHECK(received.size() == 1);
        context.events().unregister_client(client);
    }

    TEST_CASE("editor_context - console records are forwarded as log events to subscribed clients") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        context.events().set_subscriptions(editor.client_id(), default_subscriptions() | event_bit(editor_event::LOG));
        context.events().set_min_log_level(editor.client_id(), core::log_level::WARN);
        editor.clear_events();
        CONJURE_LOG_WARN(LOG_EDITOR, "context forwarding probe");
        editor.pump(1);
        bool found = false;
        for (const protocol_event &event : editor.events()) {
            if (
              event.name == "log" && event.data.root()["message"].as_string().find(
                "forwarding probe"
              ) != std::string::npos
            ) {
                found = true;
                CHECK(event.data.root()["level"].as_string() == core::to_string(core::log_level::WARN));
                CHECK(event.data.root()["category"].as_string() == "editor");
            }
        }
        CHECK(found);

        // A line carries the moment it was logged, as console.read's entries do.
        editor.clear_events();
        const std::chrono::system_clock::time_point logged(std::chrono::milliseconds(1'700'000'003'207));
        context.console().push(core::log_level::ERR, "timed", "a timed line", logged);
        editor.pump(1);
        bool timed = false;
        for (const protocol_event &event : editor.events()) {
            if (event.name == "log" && event.data.root()["message"].as_string() == "a timed line") {
                timed = true;
                CHECK(event.data.root()["timeMs"].as_i64() == 1'700'000'003'207);
            }
        }
        CHECK(timed);
    }

    TEST_CASE("editor_context - the selection emits selection.changed") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("sel");
        editor.clear_events();
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({guid})}}));
        CHECK(editor.saw_event("selection.changed"));
    }

    TEST_CASE("regression - F657 every selection.changed carries guids and primary, null when nothing is selected") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("first");
        const std::string second = editor.create_entity("second");

        // A selection change: the primary is the guid named last.
        editor.clear_events();
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({first, second})}}));
        std::vector<core::json::document> payloads = selection_payloads(editor);
        REQUIRE(payloads.size() == 1);
        CHECK(payloads[0].root()["guids"].size() == 2);
        CHECK(payloads[0].root()["primary"].as_string() == second);

        // A primary-only change carries the new primary.
        editor.clear_events();
        (void) editor.ok(
          "selection.set",
          core::json::object({{"entities", core::json::array({first})}, {"mode", "add"}})
        );
        payloads = selection_payloads(editor);
        REQUIRE(payloads.size() == 1);
        CHECK(payloads[0].root()["primary"].as_string() == first);

        // play.stop emits too, with the same shape.
        (void) editor.ok("play.start");
        editor.clear_events();
        (void) editor.ok("play.stop");
        payloads = selection_payloads(editor);
        REQUIRE_FALSE(payloads.empty());
        for (const core::json::document &payload : payloads) {
            CHECK(payload.root()["guids"].size() == 2);
            REQUIRE(payload.root().contains("primary"));
            CHECK(payload.root()["primary"].as_string() == first);
        }

        // Nothing selected: primary null, as selection.get answers.
        editor.clear_events();
        (void) editor.ok("selection.clear");
        payloads = selection_payloads(editor);
        REQUIRE(payloads.size() == 1);
        CHECK(payloads[0].root()["guids"].size() == 0);
        REQUIRE(payloads[0].root().contains("primary"));
        CHECK(payloads[0].root()["primary"].is_null());
        CHECK(editor.ok("selection.get").root()["primary"].is_null());

        // The emitter itself, called directly, sends the same shape.
        editor.clear_events();
        editor.context().emit_selection_changed();
        payloads = selection_payloads(editor);
        REQUIRE(payloads.size() == 1);
        CHECK(payloads[0].root()["guids"].size() == 0);
        CHECK(payloads[0].root()["primary"].is_null());
    }

    TEST_CASE("editor_context - selection_payload is the guids and primary of selection.get and selection.changed") {
        editor_test::headless_editor editor = {};
        const editor_context &context = editor.context();

        // Nothing selected: an empty guid list and primary null, nothing else.
        const core::json::document empty = context.selection_payload();
        CHECK(empty.root()["guids"].size() == 0);
        REQUIRE(empty.root().contains("primary"));
        CHECK(empty.root()["primary"].is_null());
        CHECK(empty.root().size() == 2);

        const std::string first = editor.create_entity("first");
        const std::string second = editor.create_entity("second");
        editor.clear_events();
        const core::json::document answer = editor.ok(
          "selection.set",
          core::json::object({{"entities", core::json::array({second, first})}})
        );
        const core::json::document payload = context.selection_payload();
        CHECK(payload.root()["guids"].size() == 2);
        CHECK(payload.root()["primary"].as_string() == first);
        CHECK(payload.root().size() == 2);

        // The answer is the payload plus "entities" and "count"; the event carries the payload as it is.
        CHECK(answer.root()["guids"] == payload.root()["guids"]);
        CHECK(answer.root()["primary"] == payload.root()["primary"]);
        CHECK(answer.root()["count"].as_u64() == 2);
        CHECK(answer.root()["entities"].size() == 2);
        const std::vector<core::json::document> events = selection_payloads(editor);
        REQUIRE(events.size() == 1);
        CHECK(events[0] == payload);
    }

    TEST_CASE("regression - a change too large to undo leaves the scene itself selected") {
        editor_test::headless_editor editor = {};
        const std::string first = editor.create_entity("first");
        selection_set &selection = editor.context().selection();
        editor.context().undo().set_byte_budget(1);
        const auto refused = [&editor] {
            return editor.fail("entity.create", core::json::object({{"name", "second"}})) ==
              protocol_error_code::UNDO_TOO_LARGE;
        };
        const usize entities = editor.scene().world().entity_count();
        selection.select_scene();
        CHECK(refused());
        CHECK(selection.scene_selected());
        CHECK(selection.empty());
        // What was selected instead of it comes back as it was, also nothing at all.
        const std::vector<core::uuid> guids = {core::uuid::parse(first).value()};
        selection.set(guids);
        CHECK(refused());
        CHECK_FALSE(selection.scene_selected());
        CHECK(selection.primary() == guids.front());
        selection.clear();
        CHECK(refused());
        CHECK_FALSE(selection.scene_selected());
        CHECK(selection.empty());
        CHECK(editor.scene().world().entity_count() == entities);
    }

    TEST_CASE("editor_context - without a project the context still works and commands report PROJECT_NOT_OPEN") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        options.withScene = false;
        editor_test::headless_editor editor(options);
        CHECK_FALSE(editor.context().has_project());
        CHECK(editor.context().project() == nullptr);
        CHECK(editor.fail("project.info") == protocol_error_code::PROJECT_NOT_OPEN);
        CHECK(editor.fail("entity.create", core::json::object({{"name", "x"}})) == protocol_error_code::SCENE_NOT_OPEN);
        const core::json::document state = editor.ok("editor.state");
        CHECK(state.root()["project"].is_null());
    }

    TEST_CASE("editor.exec_file - an unmet component.expect fails the run before the next command") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("Player");
        {
            std::ofstream file(editor.project_directory() / "check.json");
            REQUIRE(file.is_open());
            file << R"([{"cmd":"component.expect","args":{"entity":"Player","path":"transform.scale.x","expected":1}},)"
                 << R"({"cmd":"component.expect","args":{"entity":"Player","path":"transform.scale.x","expected":2}},)"
                 << R"({"cmd":"entity.create","args":{"name":"Never"}}])";
        }
        const auto summary = editor.ok("editor.exec_file", core::json::object({{"path", "check.json"}}));
        CHECK(summary.root()["succeeded"].as_u64() == 1);
        CHECK(summary.root()["failed"].as_u64() == 1);
        CHECK(summary.root()["firstFailedIndex"].as_i64() == 1);
        CHECK(summary.root()["exitCode"].as_i64() == 1);
        CHECK(editor.scene().find_path("Never").is_null());
    }

    TEST_CASE("regression - code sweep F187 editor.exec_file reads a relative path against the project root") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.context().project()->root_directory();
        std::filesystem::create_directories(root / "commands");
        {
            std::ofstream output(root / "commands" / "nested.json", std::ios::binary | std::ios::trunc);
            REQUIRE(output.is_open());
            output << R"([{"cmd":"entity.create","args":{"name":"from a relative file"}}])";
        }
        const core::json::document summary = editor.ok(
          "editor.exec_file",
          core::json::object({{"path", "commands/nested.json"}})
        );
        CHECK(summary.root()["succeeded"].as_u64() == 1);
        CHECK(editor.scene().world().entity_count() == 1);

        // A relative path that names nothing is looked for in the project, and the answer says where.
        const protocol_response missing = editor.send(
          "editor.exec_file",
          core::json::object({{"path", "commands/none.json"}})
        );
        REQUIRE_FALSE(missing.ok);
        CHECK(missing.errorCode == protocol_error_code::PATH_NOT_FOUND);
        const std::string expected = (root / "commands" / "none.json").generic_string();
        CHECK_MESSAGE(missing.errorMessage.find(expected) != std::string::npos, missing.errorMessage);
        // An empty path is not turned into the project root: it names nothing, as before.
        const protocol_error_code emptyPath = editor.fail("editor.exec_file", core::json::object({{"path", ""}}));
        CHECK(emptyPath == protocol_error_code::PATH_NOT_FOUND);
    }

    TEST_CASE("editor.exec_file - without a project a relative path is left to the working directory") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const protocol_response missing = editor.send(
          "editor.exec_file",
          core::json::object({{"path", "conjure_f187_no_such_folder/none.json"}})
        );
        REQUIRE_FALSE(missing.ok);
        CHECK(missing.errorCode == protocol_error_code::PATH_NOT_FOUND);
        // The path is quoted as given: nothing was put in front of it.
        CHECK_MESSAGE(
          missing.errorMessage.find("'conjure_f187_no_such_folder/none.json'") != std::string::npos,
          missing.errorMessage
        );
    }

    TEST_CASE("editor_context - scene_generation moves when the scene is replaced or closed, not when it is saved") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        (void) editor.create_entity("Kept");
        const u64 opened = context.scene_generation();
        (void) editor.ok("scene.save");
        CHECK(context.scene_generation() == opened);
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/copy"}}));
        CHECK(context.scene_generation() == opened);
        CHECK(context.scene_path() == "assets://scenes/copy.scene.json");
        CHECK_FALSE(context.scene_dirty());
        // A play session restores into the same scene: play_controller::state_changes() tells that apart.
        (void) editor.ok("play.start");
        (void) editor.ok("play.stop");
        CHECK(context.scene_generation() == opened);
        (void) editor.ok("scene.open", core::json::object({{"path", "scenes/copy"}}));
        CHECK(context.scene_generation() == opened + 1);
        (void) editor.ok("scene.new", core::json::object({{"name", "fresh"}}));
        CHECK(context.scene_generation() == opened + 2);
        (void) editor.ok("scene.close", core::json::object({{"discard", true}}));
        CHECK(context.scene_generation() == opened + 3);
        CHECK_FALSE(context.has_scene());
    }

    TEST_CASE("editor_context - set_scene_path renames the open scene without replacing it") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        (void) editor.create_entity("Dirty");
        REQUIRE(context.scene_dirty());
        const u64 generation = context.scene_generation();
        context.set_scene_path("assets://scenes/renamed.scene.json");
        CHECK(context.scene_path() == "assets://scenes/renamed.scene.json");
        CHECK_FALSE(context.scene_dirty());
        CHECK(context.has_scene());
        CHECK(context.scene_generation() == generation);
        context.set_scene_state(true, "assets://scenes/other.scene.json");
        CHECK(context.scene_generation() == generation + 1);
    }

    TEST_CASE("regression - code sweep F736 editor_context release_engine_work reaches every frame task while the "
              "engine's assets still exist") {
        // Declared before the editor: its shutdown reaches the tasks again, so what they write to must outlive it.
        int releases = 0;
        bool assetsAlive = false;
        int ticks = 0;
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        context.add_frame_task(std::make_unique<editor_test::release_probe_task>(&releases, &assetsAlive));
        // A task that holds nothing keeps the default release, which does nothing.
        context.add_frame_task(std::make_unique<counting_task>(&ticks, 1000));

        SUBCASE("called directly") {
            context.release_engine_work();
            CHECK(releases == 1);
            CHECK(assetsAlive);
            CHECK(context.frame_task_count() == 2);
        }
        SUBCASE("by the restart of project.open, before the old engine's assets go") {
            const std::filesystem::path other = editor.project_directory() / "second";
            editor_test::write_project(other, "second");
            editor.trust_project(other);
            (void) editor.ok("project.open", core::json::object({{"path", other.generic_string()}}));
            editor.pump(1);
            REQUIRE(context.project()->description().name == "second");
            CHECK(releases == 1);
            CHECK(assetsAlive);
            // rebind() destroyed the tasks of the old engine.
            CHECK(context.frame_task_count() == 0);
        }
    }

    TEST_CASE("editor_context - holds the user configuration folder and the settings loaded from it") {
        const testing::temp_directory games = {};
        editor_user_settings stored = {};
        stored.activeTheme = "Autumn";
        CONJURE_REQUIRE_OK(add_recent_project(stored, games.path() / "Grid Sweeper", "Grid Sweeper"));
        editor_test::headless_editor_options options = {};
        options.userSettingsJson = serialise_user_settings(stored);
        editor_test::headless_editor editor(options);
        CHECK(editor.context().user_config_directory() == editor.user_config_directory().lexically_normal());
        CHECK(editor.context().user_settings() == stored);
    }

    TEST_CASE("editor_context - without a settings file the user settings are the defaults") {
        editor_test::headless_editor editor = {};
        CHECK(editor.context().user_config_directory() == editor.user_config_directory().lexically_normal());
        CHECK(editor.context().user_settings() == editor_user_settings{});
    }

    TEST_CASE("editor_context - set_user_config_directory and set_user_settings replace what the context holds") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory other = {};
        editor_user_settings settings = {};
        settings.activeTheme = "Synthwave";
        CONJURE_REQUIRE_OK(add_recent_project(settings, other.path() / "game", "Game"));
        editor.context().set_user_config_directory(other.path());
        editor.context().set_user_settings(settings);
        CHECK(editor.context().user_config_directory() == other.path());
        CHECK(editor.context().user_settings() == settings);
        // The mutable accessor changes the context's copy; nothing is written.
        editor.context().user_settings().activeTheme = "Aurora";
        CHECK(editor.context().user_settings().activeTheme == "Aurora");
        editor.context().set_user_config_directory({});
        CHECK(editor.context().user_config_directory().empty());
        CHECK_FALSE(std::filesystem::exists(other.file("editor_settings.json")));
    }

    TEST_CASE("editor_context - the user configuration survives the rebind of a project.open restart") {
        editor_test::headless_editor editor = {};
        editor.context().user_settings().activeTheme = "High contrast";
        const std::filesystem::path folder = editor.context().user_config_directory();
        open_other_project(editor);
        CHECK(editor.context().user_config_directory() == folder);
        CHECK(editor.context().user_settings().activeTheme == "High contrast");
    }

    TEST_CASE("editor_context - the shading mode starts lit") {
        editor_test::headless_editor editor = {};
        CHECK(editor.context().current_shading_mode() == editor_context::shading_mode::LIT);
        editor.context().set_shading_mode(editor_context::shading_mode::AMBIENT_OCCLUSION);
        CHECK(editor.context().current_shading_mode() == editor_context::shading_mode::AMBIENT_OCCLUSION);
        // Not part of the scene: a new scene keeps it, as it keeps the view mode.
        (void) editor.ok("scene.new", core::json::object({{"name", "second"}}));
        CHECK(editor.context().current_shading_mode() == editor_context::shading_mode::AMBIENT_OCCLUSION);
    }

    TEST_CASE("editor_context - the shading mode and the view mode survive the rebind of a project.open restart") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        (void) editor.ok("view.set_debug_view", core::json::object({{"mode", "ambient_occlusion"}}));
        open_other_project(editor);
        CHECK(editor.context().current_shading_mode() == editor_context::shading_mode::AMBIENT_OCCLUSION);
        CHECK(editor.context().current_view_mode() == editor_context::view_mode::TWO_D);
    }

    TEST_CASE("editor_context - opened_render_defaults is the opened project's rendering.defaults, null without one") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("rendering": {"defaults": {"ssao": {"radius": 0.75}}})";
        editor_test::headless_editor editor(options);
        const core::json::document expected =
          core::json::object({{"ssao", core::json::object({{"radius", 0.75}})}});
        CHECK(editor.context().opened_render_defaults() == expected);
        // An edit of the project's defaults does not move it: it is what the project held when it was opened.
        const core::json::document edited = core::json::object({{"ssao", core::json::object({{"radius", 0.5}})}});
        const core::json::document rendering = core::json::object({{"defaults", edited}});
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"rendering", rendering}})}})
        );
        CHECK(editor.context().opened_render_defaults() == expected);

        // project.open's restart takes the new project's.
        SUBCASE("a project with rendering.defaults") {
            open_other_project(editor, R"("rendering": {"defaults": {"shadows": {"distance": 50}}})");
            CHECK(
              editor.context().opened_render_defaults() ==
              core::json::object({{"shadows", core::json::object({{"distance", 50}})}})
            );
        }
        SUBCASE("a project without them") {
            open_other_project(editor);
            CHECK(editor.context().opened_render_defaults().root().is_null());
            CHECK(editor.context().opened_render_defaults().root().is_valid());
        }
    }

    TEST_CASE("editor_context - opened_render_defaults is null without a project") {
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        options.withScene = false;
        editor_test::headless_editor editor(options);
        CHECK(editor.context().opened_render_defaults().root().is_null());
        CHECK(editor.context().opened_render_defaults().root().is_valid());
    }

    TEST_CASE("shading_mode - wire names round trip and anything else is refused") {
        for (const editor_context::shading_mode mode :
             {editor_context::shading_mode::LIT, editor_context::shading_mode::AMBIENT_OCCLUSION}) {
            CAPTURE(to_string(mode));
            CHECK(parse_shading_mode(to_string(mode)) == mode);
        }
        CHECK(to_string(editor_context::shading_mode::LIT) == "lit");
        CHECK(to_string(editor_context::shading_mode::AMBIENT_OCCLUSION) == "ambient_occlusion");
        CHECK(to_string(static_cast<editor_context::shading_mode>(9)) == "lit");
        for (const std::string_view text : {"", "Lit", "LIT", "ambient occlusion", "ao", "ambient_occlusion "}) {
            CAPTURE(text);
            CHECK_FALSE(parse_shading_mode(text).has_value());
        }
    }

    TEST_CASE("editor_context - a standard input client disconnecting commits its open transaction once") {
        // The unthreaded transport reports EOF on the poll after the last lines. Keep both streams alive
        // until the editor has released the transport.
        std::istringstream input(
          R"({"id":1,"cmd":"editor.begin_transaction","args":{"label":"Piped edits"}})" "\n"
          R"({"id":2,"cmd":"entity.create","args":{"name":"First"}})" "\n"
          R"({"id":3,"cmd":"entity.create","args":{"name":"Second"}})" "\n"
        );
        std::ostringstream output = {};
        editor_test::headless_editor editor = {};
        protocol_server &server = editor.application().server();
        const undo_stack &history = editor.context().undo();
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        editor.pump(1);
        REQUIRE_FALSE(server.stdio_closed());
        REQUIRE(answered_ids(output.str()) == std::vector<i64>{1, 2, 3});
        REQUIRE(history.has_open_transaction());
        REQUIRE(history.size() == 0);
        REQUIRE(editor.context().world().entity_count() == 2);

        (void) pump_until_stdio_closed(editor, 64);
        REQUIRE(server.stdio_closed());
        REQUIRE_FALSE(history.has_open_transaction());
        REQUIRE(history.size() == 1);
        CHECK(history.entries().front()->label == "Piped edits");
        CHECK(history.entries().front()->undo.size() == 2);
        CHECK(history.entries().front()->redo.size() == 2);
        (void) editor.ok("history.undo");
        CHECK(editor.context().world().entity_count() == 0);
        (void) editor.ok("history.redo");
        CHECK(editor.context().world().entity_count() == 2);
        CHECK(history.size() == 1);
    }

    TEST_CASE("regression - #356 every request piped into standard input is answered before its client is closed") {
        // Before the fix the end of standard input closed the client one poll later and threw away the requests
        // that still waited behind the 256 a frame takes: of 1,000 piped requests 256 were answered, and a
        // headless --ai-stdio session then exited with code 0.
        constexpr usize REQUESTS = 1000;
        std::string piped = {};
        for (usize id = 1; id <= REQUESTS; ++id) {
            piped += std::format(R"({{"id":{},"cmd":"entity.create","args":{{"name":"piped_{}"}}}})", id, id);
            piped += '\n';
        }
        // The streams outlive the editor, whose server owns the transport that reads and writes them.
        std::istringstream input(piped);
        std::ostringstream output = {};
        editor_test::headless_editor editor = {};
        protocol_server &server = editor.application().server();
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));
        const usize entitiesBefore = editor.context().world().entity_count();

        // Four frames take 1,000 requests at 256 a frame, and the close follows; the limit is far past that.
        const u32 frames = pump_until_stdio_closed(editor, 64);
        CHECK(server.stdio_closed());
        CHECK(frames >= 4);
        const std::vector<i64> answered = answered_ids(output.str());
        REQUIRE(answered.size() == REQUESTS);
        // In the order they were sent.
        CHECK(answered.front() == 1);
        CHECK(answered.back() == static_cast<i64>(REQUESTS));
        CHECK(std::is_sorted(answered.begin(), answered.end()));
        CHECK(editor.context().world().entity_count() == entitiesBefore + REQUESTS);
        CHECK(server.backlog_count() == 0);
    }

    TEST_CASE("regression - #356 a request that takes several frames is answered although standard input has ended") {
        // Before the fix the close that followed the end of the input cancelled what the client still waited for:
        // the wait below was never answered.
        std::istringstream input(
          "{\"id\":1,\"cmd\":\"entity.create\",\"args\":{\"name\":\"first\"}}\n"
          "{\"id\":2,\"cmd\":\"editor.wait_frames\",\"args\":{\"frames\":5}}\n"
        );
        std::ostringstream output = {};
        editor_test::headless_editor editor = {};
        protocol_server &server = editor.application().server();
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));

        // Two frames in, the input's end has been noticed and the wait is still parked: the client stays.
        editor.pump(2);
        CHECK_FALSE(server.stdio_closed());
        CHECK(editor.context().dispatcher().pending_count() == 1);
        CHECK(answered_ids(output.str()) == std::vector<i64>{1});

        const u32 frames = pump_until_stdio_closed(editor, 64);
        CHECK(server.stdio_closed());
        CHECK(frames < 64);
        CHECK(answered_ids(output.str()) == std::vector<i64>{1, 2});
        CHECK(editor.context().dispatcher().pending_count() == 0);
    }

    TEST_CASE("regression - #356 the requests piped ahead of a line past the size limit are answered before the "
      "session ends") {
        // Before the fix that line disconnected the client at once: the output stopped there, so not one of the
        // requests ahead of it was answered, and all but the 256 of that frame were dropped unrun.
        constexpr usize LINE_LIMIT = 256;
        constexpr usize CREATED = 599;
        std::string piped = {};
        for (usize id = 1; id <= CREATED; ++id) {
            piped += std::format(R"({{"id":{},"cmd":"entity.create","args":{{"name":"ahead_{}"}}}})", id, id);
            piped += '\n';
        }
        // The last request ahead of the bad line takes several frames.
        piped += std::format(R"({{"id":{},"cmd":"editor.wait_frames","args":{{"frames":5}}}})", CREATED + 1);
        piped += '\n';
        piped += std::string(LINE_LIMIT * 2, 'x');
        piped += '\n';
        piped += std::format(R"({{"id":{},"cmd":"entity.create","args":{{"name":"behind"}}}})", CREATED + 2);
        piped += '\n';
        std::istringstream input(piped);
        std::ostringstream output = {};
        editor_test::headless_editor editor = {};
        protocol_server &server = editor.application().server();
        CONJURE_REQUIRE_OK(
          server.add_transport(std::make_unique<stdio_transport>(input, output, false, LINE_LIMIT))
        );
        const usize entitiesBefore = editor.context().world().entity_count();

        const u32 frames = pump_until_stdio_closed(editor, 64);
        CHECK(server.stdio_closed());
        // More than the three frames the requests take at 256 a frame: the wait is answered first.
        CHECK(frames > 3);
        CHECK(frames < 64);
        const std::vector<i64> answered = answered_ids(output.str());
        REQUIRE(answered.size() == CREATED + 1);
        CHECK(answered.front() == 1);
        CHECK(answered.back() == static_cast<i64>(CREATED + 1));
        CHECK(std::is_sorted(answered.begin(), answered.end()));
        // The bad line was refused on the last line of the output, behind every answer, and nothing behind it ran.
        const std::string written = output.str();
        const usize refusal = written.find("MESSAGE_TOO_LARGE");
        REQUIRE(refusal != std::string::npos);
        CHECK(written.find('\n', refusal) == written.size() - 1);
        CHECK(editor.context().world().entity_count() == entitiesBefore + CREATED);
        CHECK(editor.context().dispatcher().pending_count() == 0);
    }

    TEST_CASE("regression - #356 requests held behind a project.open are answered although standard input has ended") {
        // project.open restarts the engine after its frame, and the requests read with it are held for the new
        // project (code sweep F091). The end of the input is reported while they are held: before the fix that
        // closed the client, and the held requests went with it.
        // The streams outlive the editor, whose server owns the transport that reads and writes them.
        std::istringstream input = {};
        std::ostringstream output = {};
        editor_test::headless_editor editor = {};
        const std::filesystem::path next = editor.project_directory() / "piped";
        editor_test::write_project(next, "Piped");
        editor.trust_project(next);
        const std::vector<std::pair<std::string_view, core::json::document>> commands = {
          {"project.open", core::json::object({{"path", next.generic_string()}, {"discard", true}})},
          {"scene.new", core::json::object({{"name", "piped"}, {"path", "scenes/piped.scene.json"}})},
          {"entity.create", core::json::object({{"name", "made after the open"}})},
          {"scene.save", core::json::document::object()},
        };
        std::string piped = {};
        for (usize index = 0; index < commands.size(); ++index) {
            protocol_request request = {};
            request.id = make_id(static_cast<i64>(index) + 1);
            request.command = std::string(commands[index].first);
            request.args = commands[index].second;
            piped += serialise(request);
            piped += '\n';
        }
        input.str(piped);
        protocol_server &server = editor.application().server();
        CONJURE_REQUIRE_OK(server.add_transport(std::make_unique<stdio_transport>(input, output, false)));

        const u32 frames = pump_until_stdio_closed(editor, 64);
        CHECK(server.stdio_closed());
        CHECK(frames < 64);
        CHECK(answered_ids(output.str()) == std::vector<i64>{1, 2, 3, 4});
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "Piped");
        const std::filesystem::path saved = next / "assets" / "scenes" / "piped.scene.json";
        REQUIRE(std::filesystem::is_regular_file(saved));
        CHECK(editor_test::read_text_file(saved).find("made after the open") != std::string::npos);
    }
}
