#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/core/project_rename.h"

#include "conjure/core/file_lock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/vfs/file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/protocol/protocol_server.h"
#include "conjure/editor/user_settings.h"
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/exit_code.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/platform/user_directories.h"

#if defined(CONJURE_EDITOR_TEST_HAS_BINDINGS) && CONJURE_EDITOR_TEST_HAS_BINDINGS
    #include "conjure/testing/test_environment.h"

    #include "conjure/bindings/bindings_subsystem.h"
    #include "conjure/bindings/call_counters.h"
    #include "conjure/ecs/entity.h"
    #include "conjure/editor/entity_ref.h"
    #include "conjure/engine/engine_subsystem.h"
    #include "conjure/scripting/native_api.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// editor_application.h (docs/design/04_editor.md 3.1): the process object behind conjure_editor.

using namespace conjure;
using namespace conjure::editor;
using editor_test::write_project;

namespace {

    /// <summary>
    /// The user configuration folder of a case: inside its scratch folder, never the user's own.
    /// </summary>
    [[nodiscard]] std::filesystem::path user_config_in(const testing::temp_directory &scratch) {
        return scratch.path() / "user_config";
    }

    /// <summary>
    /// The options of a headless `--project <project> --trust-project --exec <commands>` run without a protocol
    /// server, whose user configuration folder lies in 'scratch'.
    /// </summary>
    [[nodiscard]] editor_options exec_options(
      const testing::temp_directory &scratch,
      const std::filesystem::path &project,
      const std::filesystem::path &commands
    ) {
        editor_options options = editor_test::scratch_editor_options(user_config_in(scratch));
        options.projectPath = project;
        options.trustProject = true;
        options.execFile = commands;
        return options;
    }

    /// <summary>
    /// The options of a headless editor without a protocol server and without a project, whose user configuration
    /// folder lies in 'scratch': the cases about project trust add what they are about.
    /// </summary>
    [[nodiscard]] editor_options bare_options(const testing::temp_directory &scratch) {
        return editor_test::scratch_editor_options(user_config_in(scratch));
    }

    /// <summary>
    /// Stands in for the task of a running export: it holds the export's flag until three frames after the client of
    /// standard input has gone, and counts those frames.
    /// </summary>
    class export_stand_in final : public frame_task {
        private:
            std::shared_ptr<bool> mFlag = nullptr;
            u32 *mFrames = nullptr;

        public:
            export_stand_in(std::shared_ptr<bool> flag, u32 *frames) :
                mFlag(std::move(flag)),
                mFrames(frames) {}

        public:
            bool tick(editor_context &context) override {
                if (context.server()->stdio_closed()) {
                    ++*mFrames;
                }
                return *mFrames == 3;
            }
    };

    /// <summary>
    /// Gives std::cin an input that has already ended until destroyed.
    /// </summary>
    class ended_input {
        private:
            std::istringstream mEmpty = {};
            std::streambuf *mPrevious = nullptr;
            std::ostream *mTied = nullptr;

        public:
            ended_input() :
                mPrevious(std::cin.rdbuf(mEmpty.rdbuf())),
                mTied(std::cin.tie()) {}

            ~ended_input() {
                std::cin.rdbuf(mPrevious);
                std::cin.tie(mTied);
            }

            ended_input(const ended_input &) = delete;
            ended_input &operator=(const ended_input &) = delete;
    };

    /// <summary>
    /// Sends what is written to a standard stream (std::cout, std::cerr) into a buffer of its own until destroyed,
    /// so a case can read what conjure_editor's run() prints.
    /// </summary>
    class stream_capture {
        private:
            std::ostream *mStream = nullptr;
            std::streambuf *mPrevious = nullptr;
            std::ostringstream mBuffer = {};

        public:
            explicit stream_capture(std::ostream &stream) :
                mStream(&stream),
                mPrevious(stream.rdbuf()) {
                mStream->rdbuf(mBuffer.rdbuf());
            }

            ~stream_capture() {
                mStream->rdbuf(mPrevious);
            }

            stream_capture(const stream_capture &) = delete;
            stream_capture &operator=(const stream_capture &) = delete;

        public:
            [[nodiscard]] std::string text() const {
                return mBuffer.str();
            }
    };

    /// <summary>
    /// Runs a command as the editor's own client and returns its result or its error.
    /// </summary>
    [[nodiscard]] core::result<core::json::document> execute(
      editor_application &application,
      std::string_view command,
      core::json::document args
    ) {
        command_request request = {};
        request.name = std::string(command);
        request.args = std::move(args);
        return application.context().dispatcher().execute(request);
    }

    /// <summary>
    /// The WARN messages a capture holds that are about the recent-projects list.
    /// </summary>
    [[nodiscard]] usize recent_project_warnings(testing::log_capture &logs) {
        usize count = 0;
        for (const std::string &message : logs.messages(core::log_level::WARN)) {
            count += message.find("recent projects") != std::string::npos ? 1u : 0u;
        }
        return count;
    }

    /// <summary>
    /// The recent projects without their times, which come from the clock (the case about the times checks those).
    /// </summary>
    [[nodiscard]] std::vector<recent_project> without_times(std::vector<recent_project> projects) {
        for (recent_project &project : projects) {
            project.lastOpened = 0;
        }
        return projects;
    }

#if defined(CONJURE_EDITOR_TEST_HAS_BINDINGS) && CONJURE_EDITOR_TEST_HAS_BINDINGS
    /// <summary>
    /// The bindings subsystem of the editor's engine, or nullptr when none was added.
    /// </summary>
    [[nodiscard]] const bindings::scripting_bindings_subsystem *find_bindings(engine::application &engine) {
        for (const std::unique_ptr<engine::engine_subsystem> &subsystem : engine.subsystems()) {
            if (subsystem->name() == "bindings") {
                return dynamic_cast<const bindings::scripting_bindings_subsystem *>(subsystem.get());
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The names of the bindings-owned native API slots still null in 'api' (empty = complete).
    /// </summary>
    [[nodiscard]] std::string null_bindings_slots(const conjure_native_api &api) {
        const std::span<void *const> slots = scripting::native_api_slots(api);
        REQUIRE(slots.size() == bindings::NATIVE_FUNCTION_COUNT);
        std::string missing = {};
        for (u32 index = scripting::NATIVE_API_CORE_ENTRY_COUNT; index < bindings::NATIVE_FUNCTION_COUNT; ++index) {
            if (slots[index] == nullptr) {
                if (!missing.empty()) {
                    missing += ", ";
                }
                missing += bindings::function_name(static_cast<bindings::native_function_id>(index));
            }
        }
        return missing;
    }
#endif
}

TEST_SUITE("editor/editor_application") {

    TEST_CASE("editor_application::make_engine_desc - headless options select null backends and the null script host") {
        editor_options options = {};
        options.headless = true;
        options.engineArguments = {"--frames", "3"};
        const core::result<engine::application_desc> desc = editor_application::make_engine_desc(options, {});
        CONJURE_REQUIRE_OK(desc);
        CHECK(desc.value().config.headless);
        CHECK(desc.value().config.editor);
        CHECK(desc.value().config.scripting.enabled);
        CHECK(desc.value().config.scripting.useNullHost);
        CHECK_FALSE(desc.value().config.scripting.required);
        CHECK_FALSE(desc.value().config.rendering.enabled);
        CHECK(desc.value().config.maxFrames == 3);
        options.noScripting = true;
        const core::result<engine::application_desc> noScripting = editor_application::make_engine_desc(options, {});
        CONJURE_REQUIRE_OK(noScripting);
        CHECK_FALSE(noScripting.value().config.scripting.enabled);
        options.engineArguments = {"--frames", "many"};
        CHECK_FALSE(editor_application::make_engine_desc(options, {}).has_value());
    }

    TEST_CASE("editor_application::make_engine_desc - only a person's window puts imports off at its start") {
        const auto puts_off = [](const editor_options &options) {
            const core::result<engine::application_desc> desc = editor_application::make_engine_desc(options, {});
            CONJURE_REQUIRE_OK(desc);
            return desc.value().config.assets.deferStartupImports;
        };
        editor_options options = {};
        CHECK(puts_off(options));
        // A script's first command must find every asset imported.
        SUBCASE("--headless") {
            options.headless = true;
        }
        SUBCASE("--exec") {
            options.execFile = "commands.json";
        }
        SUBCASE("--export") {
            options.exportDirectory = "exported";
        }
        CHECK_FALSE(puts_off(options));
    }

    TEST_CASE("regression - code sweep F726 editor_application::make_engine_desc - a headless session that serves the "
      "protocol is paced to its forced delta, and batch runs are not") {
        // Before the fix no headless session was paced: one that waits for protocol requests used a whole core
        // while idle, and a game played in it ran as fast as the machine allowed.
        const auto pacingOf = [](const editor_options &options) {
            const core::result<engine::application_desc> desc = editor_application::make_engine_desc(options, {});
            CONJURE_REQUIRE_OK(desc);
            return desc.value().config.pacing;
        };
        editor_options options = {};
        options.headless = true;

        SUBCASE("served over stdio") {
            options.aiStdio = true;
            CHECK(pacingOf(options).paceForcedDelta);
            CHECK(pacingOf(options).targetHz == 0);
            // The delta the pacer then paces to.
            const core::result<engine::application_desc> desc = editor_application::make_engine_desc(options, {});
            CONJURE_REQUIRE_OK(desc);
            CHECK(desc.value().config.time.forcedFrameDeltaSeconds == 1.0f / 60.0f);
        }
        SUBCASE("served over TCP, on the default port or a given one") {
            REQUIRE(options.wants_tcp_server());
            CHECK(pacingOf(options).paceForcedDelta);
            options.aiPort = DEFAULT_AI_PORT;
            CHECK(pacingOf(options).paceForcedDelta);
        }
        SUBCASE("an explicit --target-hz is kept beside it") {
            options.aiStdio = true;
            options.engineArguments = {"--target-hz", "30"};
            CHECK(pacingOf(options).paceForcedDelta);
            CHECK(pacingOf(options).targetHz == 30);
        }
        SUBCASE("no transport: nobody waits on it, so it runs at full speed") {
            options.aiPort = u16{0};
            REQUIRE_FALSE(options.wants_tcp_server());
            CHECK_FALSE(pacingOf(options).paceForcedDelta);
        }
        SUBCASE("--exec is a batch run, with or without a server beside it") {
            options.execFile = "commands.json";
            CHECK_FALSE(pacingOf(options).paceForcedDelta);
            options.aiPort = DEFAULT_AI_PORT;
            CHECK_FALSE(pacingOf(options).paceForcedDelta);
        }
        SUBCASE("--export is a batch run, with or without a server beside it") {
            options.exportDirectory = "out";
            CHECK_FALSE(pacingOf(options).paceForcedDelta);
            options.aiPort = DEFAULT_AI_PORT;
            CHECK_FALSE(pacingOf(options).paceForcedDelta);
        }
        SUBCASE("a window has no forced delta to pace and keeps the pacer's own rules") {
            options.headless = false;
            options.aiStdio = true;
            CHECK_FALSE(pacingOf(options).paceForcedDelta);
        }
    }

    TEST_CASE("regression - F079 editor_application an unrecognised engine argument fails with BAD_ARGUMENTS") {
        testing::log_capture logs = {};
        editor_options options = {};
        options.headless = true;
        options.aiPort = u16{0};
        options.engineArguments = {"--log-level", "warn", "--bogus-flag", "value"};
        const core::result<engine::application_desc> desc = editor_application::make_engine_desc(options, {});
        CONJURE_CHECK_ERROR(desc, engine::engine_error::BAD_ARGUMENTS);
        REQUIRE_FALSE(desc.has_value());
        CHECK(desc.get_error().message().find("--bogus-flag value") != std::string::npos);
        // Refused before the merge loads the project: a missing project does not hide the bad option.
        testing::temp_directory directory = {};
        CONJURE_CHECK_ERROR(
          editor_application::make_engine_desc(options, directory.path() / "nowhere"),
          engine::engine_error::BAD_ARGUMENTS
        );
        editor_application application = {};
        const core::result<void> initialised = application.initialise(options, {});
        CONJURE_CHECK_ERROR(initialised, engine::engine_error::BAD_ARGUMENTS);
        CHECK_FALSE(application.is_initialised());
    }

    TEST_CASE("regression - code sweep F075 the editor forwards --scripting") {
        testing::temp_directory directory = {};
        write_project(directory.path(), "unscripted", R"("scripting": {"enabled": false})");
        const auto descOf = [&directory](std::vector<std::string_view> arguments) {
            const core::result<editor_options> parsed = parse_editor_options(arguments);
            REQUIRE_MESSAGE(parsed.has_value(), testing::describe_error(parsed));
            return editor_application::make_engine_desc(parsed.value(), directory.path());
        };
        SUBCASE("with --no-scripting it is BAD_ARGUMENTS, in either order") {
            CONJURE_CHECK_ERROR(descOf({"--scripting", "--no-scripting"}), engine::engine_error::BAD_ARGUMENTS);
            CONJURE_CHECK_ERROR(descOf({"--no-scripting", "--scripting"}), engine::engine_error::BAD_ARGUMENTS);
            CONJURE_CHECK_ERROR(
              descOf({"--headless", "--scripting", "--no-scripting"}),
              engine::engine_error::BAD_ARGUMENTS
            );
        }
        SUBCASE("a windowed session turns scripting on for a project that disables it") {
            const core::result<engine::application_desc> plain = descOf({});
            CONJURE_REQUIRE_OK(plain);
            CHECK_FALSE(plain.value().config.scripting.enabled);
            const core::result<engine::application_desc> scripted = descOf({"--scripting"});
            CONJURE_REQUIRE_OK(scripted);
            CHECK(scripted.value().config.scripting.enabled);
            CHECK_FALSE(scripted.value().config.scripting.required);
        }
        SUBCASE("with --headless it changes nothing: the editor's own rule is applied after the merge") {
            const core::result<engine::application_desc> plain = descOf({"--headless"});
            const core::result<engine::application_desc> scripted = descOf({"--headless", "--scripting"});
            CONJURE_REQUIRE_OK(plain);
            CONJURE_REQUIRE_OK(scripted);
            CHECK(scripted.value().config.scripting == plain.value().config.scripting);
            CHECK(scripted.value().config.scripting.enabled);
            CHECK(scripted.value().config.scripting.useNullHost);
        }
    }

    TEST_CASE("editor_application::make_engine_desc - --offscreen enables rendering") {
        editor_options options = {};
        options.headless = true;
        options.offscreen = true;
        const core::result<engine::application_desc> desc = editor_application::make_engine_desc(options, {});
        CONJURE_REQUIRE_OK(desc);
        CHECK(desc.value().config.rendering.enabled);
        CHECK(desc.value().config.headless);
    }

    TEST_CASE("regression - #237 the headless editor applies --rhi only with --offscreen") {
        testing::log_capture logs = {};
        const auto renderingFor = [](std::vector<std::string_view> arguments) {
            const auto options = parse_editor_options(arguments);
            CONJURE_REQUIRE_OK(options);
            const auto desc = editor_application::make_engine_desc(options.value(), {});
            CONJURE_REQUIRE_OK(desc);
            return desc.value().config.rendering;
        };

        const auto plain = renderingFor({"--headless", "--rhi", "vulkan", "--software-adapter"});
        CHECK_FALSE(plain.enabled);
        CHECK(logs.contains(core::log_level::WARN, "--rhi vulkan has no effect with --headless"));
        logs.clear();
        SUBCASE("a software device uses the selected backend or defaults to automatic selection") {
            for (const std::string_view name : {"d3d12", "vulkan", "auto", "null"}) {
                CAPTURE(name);
                const auto rendering = renderingFor(
                  {"--rhi", name, "--headless", "--offscreen", "--software-adapter"}
                );
                CHECK(rendering.enabled);
                CHECK(rendering.preferSoftwareAdapter);
                CHECK(engine::to_string(rendering.backend) == name);
            }
            const auto automatic = renderingFor({"--headless", "--offscreen", "--software-adapter"});
            CHECK(automatic.backend == engine::rhi_backend_choice::AUTO);
            CHECK_FALSE(logs.contains(core::log_level::WARN, "--offscreen"));
        }
        SUBCASE("a real backend still needs the software adapter") {
            const auto rendering = renderingFor({"--headless", "--offscreen", "--rhi", "d3d12"});
            CHECK(rendering.enabled);
            CHECK(rendering.backend == engine::rhi_backend_choice::NULL_DEVICE);
            CHECK(logs.contains(core::log_level::WARN, "--offscreen without --software-adapter"));
        }
        SUBCASE("asking for the null device needs no fallback") {
            const auto rendering = renderingFor({"--headless", "--offscreen", "--rhi", "null"});
            CHECK(rendering.enabled);
            CHECK(rendering.backend == engine::rhi_backend_choice::NULL_DEVICE);
            CHECK_FALSE(logs.contains(core::log_level::WARN, "--offscreen"));
        }
        CHECK_FALSE(logs.contains(core::log_level::WARN, "--rhi"));
    }

    TEST_CASE("regression - #406 editor_application::make_engine_desc - a project with rendering off opens an editor "
              "that draws") {
        // One check box in the Project settings left an empty window from the next opening on.
        testing::temp_directory directory = {};
        write_project(directory.path(), "undrawn", R"("rendering": {"enabled": false})");
        const auto rendersWith = [&directory](bool headless, std::vector<std::string> arguments) {
            editor_options options = {};
            options.headless = headless;
            options.engineArguments = std::move(arguments);
            const core::result<engine::application_desc> desc =
              editor_application::make_engine_desc(options, directory.path());
            CONJURE_REQUIRE_OK(desc);
            CHECK(desc.value().config.headless == headless);
            return desc.value().config.rendering.enabled;
        };
        CHECK(rendersWith(false, {}));
        // Asked for on the command line, it is off, and a headless editor still has nothing to draw.
        CHECK_FALSE(rendersWith(false, {"--no-render"}));
        CHECK_FALSE(rendersWith(true, {}));
    }

    TEST_CASE("make_engine_desc - a windowed editor ignores the project's backend and validation, the null device "
              "too") {
        for (const std::string_view backend : {"d3d12", "vulkan", "null"}) {
            CAPTURE(backend);
            const testing::temp_directory directory = {};
            write_project(
              directory.path(), "chosen",
              std::format(R"("rendering": {{"backend": "{}", "gpu_validation": "gpu_based"}})", backend)
            );
            const core::result<engine::application_desc> desc =
              editor_application::make_engine_desc(editor_options{}, directory.path());
            CONJURE_REQUIRE_OK(desc);
            const engine::rendering_settings &rendering = desc.value().config.rendering;
            CHECK(rendering.backend == engine::rhi_backend_choice::AUTO);
            CHECK(rendering.gpuValidation == engine::engine_config::defaults().rendering.gpuValidation);
            CHECK(rendering.tryOtherBackends);
            // The project itself still says what its exported game starts with.
            REQUIRE(desc.value().project.has_value());
            CHECK(engine::to_string(desc.value().project->description().rendering.backend) == backend);
        }
    }

    TEST_CASE("make_engine_desc - the preference applies, and --rhi and --gpu-validation win") {
        editor_user_settings settings = {};
        settings.graphicsBackend = engine::rhi_backend_choice::VULKAN;
        settings.gpuValidation = engine::gpu_validation_level::GPU_BASED;
        const auto rendering_for = [&settings](bool headless, std::vector<std::string> arguments) {
            editor_options options = {};
            options.headless = headless;
            options.engineArguments = std::move(arguments);
            const core::result<engine::application_desc> desc = editor_application::make_engine_desc(
              options, {}, engine::project_parse_warnings::LOG, project_open_mode::TRUSTED, settings
            );
            CONJURE_REQUIRE_OK(desc);
            return desc.value().config.rendering;
        };
        const engine::rendering_settings preferred = rendering_for(false, {});
        CHECK(preferred.backend == engine::rhi_backend_choice::VULKAN);
        CHECK(preferred.gpuValidation == engine::gpu_validation_level::GPU_BASED);
        CHECK(preferred.tryOtherBackends);
        const engine::rendering_settings demanded = rendering_for(
          false, {"--rhi", "d3d12", "--gpu-validation", "off"}
        );
        CHECK(demanded.backend == engine::rhi_backend_choice::D3D12);
        CHECK(demanded.gpuValidation == engine::gpu_validation_level::OFF);
        CHECK_FALSE(demanded.tryOtherBackends);
        // A run without a window asks no preference.
        const engine::rendering_settings headless = rendering_for(true, {});
        CHECK(headless.backend == engine::rhi_backend_choice::NULL_DEVICE);
        CHECK_FALSE(headless.tryOtherBackends);
        // Nor does an editor's UI over an engine without one.
        const engine::rendering_settings windowless = rendering_for(false, {"--headless"});
        CHECK(windowless.enabled);
        CHECK(windowless.backend == engine::rhi_backend_choice::NULL_DEVICE);
        CHECK_FALSE(windowless.tryOtherBackends);
        // No preference lowers what this build checks anyway.
        settings.gpuValidation = engine::gpu_validation_level::OFF;
        CHECK(rendering_for(false, {}).gpuValidation == engine::engine_config::defaults().rendering.gpuValidation);
    }

    TEST_CASE("editor_application - initialise, run frames, quit through the host and shut down") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        write_project(directory.path(), "app_test");
        editor_options options = editor_test::scratch_editor_options(user_config_in(directory));
        options.projectPath = directory.path();
        options.trustProject = true;
        editor_application application = {};
        CHECK_FALSE(application.is_initialised());
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        CHECK(application.is_initialised());
        CHECK(application.options().headless);
        // The scratch folder of the case, never the user's own.
        CHECK(application.context().user_config_directory() == user_config_in(directory));
        CHECK(application.context().has_project());
        CHECK(application.server().is_running());
        CHECK(application.server().bound_port() == 0);
        CONJURE_REQUIRE_OK(application.pump_frame());
        CONJURE_REQUIRE_OK(application.pump_frame());
        CHECK(application.ticks() == 2);
        CHECK(application.context().frame_index() >= 2);
        // quit_requested() is the former name of is_quit_requested(), kept for one wave (code sweep F624).
        CHECK_FALSE(application.is_quit_requested());
        CONJURE_TEST_DEPRECATED_BEGIN
        const bool formerBeforeQuit = application.quit_requested();
        CONJURE_TEST_DEPRECATED_END
        CHECK_FALSE(formerBeforeQuit);
        application.request_quit(5);
        CHECK(application.is_quit_requested());
        CONJURE_TEST_DEPRECATED_BEGIN
        const bool formerAfterQuit = application.quit_requested();
        CONJURE_TEST_DEPRECATED_END
        CHECK(formerAfterQuit);
        CHECK(application.exit_code() == 5);
        CHECK(application.run() == 5);
        application.shutdown();
        CHECK_FALSE(application.is_initialised());
        application.shutdown();
        CONJURE_CHECK_ERROR(application.pump_frame(), protocol_error_code::INTERNAL);
    }

    TEST_CASE("editor_application - initialising twice is INVALID_REQUEST and a missing project fails") {
        testing::log_capture logs = {};
        logs.allow_errors();
        testing::temp_directory directory = {};
        editor_options missing = editor_test::scratch_editor_options(user_config_in(directory));
        missing.projectPath = directory.path() / "nowhere";
        editor_application failed = {};
        CHECK_FALSE(failed.initialise(missing, {}).has_value());
        CHECK_FALSE(failed.is_initialised());

        write_project(directory.path(), "twice");
        editor_options options = editor_test::scratch_editor_options(user_config_in(directory));
        options.projectPath = directory.path();
        options.trustProject = true;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        CONJURE_CHECK_ERROR(application.initialise(options, {}), protocol_error_code::INVALID_REQUEST);
        application.shutdown();
    }

    TEST_CASE("regression - code sweep F073 editor_application the Console says why a plugin of the first project "
              "did not load") {
        testing::log_capture logs = {};
        logs.allow_errors();
        testing::temp_directory directory = {};
        // A plugin that is not built yet, and one that needs it. The project requires neither, so it opens.
        write_project(
          directory.path(),
          "unbuilt",
          R"("modules": {"search_paths": ["modules"], "engine_plugins": false, "required": []})"
        );
        const auto write_manifest = [&directory](std::string_view name, std::string_view member) {
            const std::filesystem::path folder = directory.path() / "modules" / name;
            std::filesystem::create_directories(folder);
            std::ofstream(folder / "module.json", std::ios::binary) << std::format(
              R"({{"schema": 1, "name": "{}", "version": "1.0.0", "kind": "plugin", "engine": "*", {}}})",
              name,
              member
            );
        };
        write_manifest("unbuilt_plugin", R"("binary": "unbuilt_plugin")");
        write_manifest("needing_plugin", R"("dependencies": [{"name": "unbuilt_plugin", "version": "*"}])");
        editor_options options = editor_test::scratch_editor_options(user_config_in(directory));
        options.projectPath = directory.path();
        options.trustProject = true;

        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        const core::result<core::json::document> read =
          execute(application, "console.read", core::json::object({{"minLevel", "error"}}));
        const core::result<core::json::document> list = execute(application, "module.list", core::json::object({}));
        application.shutdown();

        CONJURE_REQUIRE_OK(read);
        CONJURE_REQUIRE_OK(list);
        // One line for each of the two, with the reason module.list gives, and nothing else.
        REQUIRE(read->root()["entries"].size() == 2);
        usize failed = 0;
        for (const core::json::value module : list->root()["modules"]) {
            if (module["state"].as_string() != "FAILED") {
                continue;
            }
            ++failed;
            const std::string line = std::format(
              "module '{}' failed to load: {}",
              module["name"].as_string(),
              module["lastError"].as_string()
            );
            CAPTURE(line);
            usize found = 0;
            for (const core::json::value entry : read->root()["entries"]) {
                found += entry["message"].as_string() == line ? 1u : 0u;
            }
            CHECK(found == 1);
        }
        CHECK(failed == 2);
    }

    TEST_CASE("editor_application - is_quit_requested reads the editor's own quit, not one the engine asked for") {
        editor_test::headless_editor editor = {};
        editor.application().engine().request_quit(engine::exit_code::RUNTIME_FAILURE);
        CHECK(editor.application().engine().is_quit_requested());
        CHECK_FALSE(editor.application().is_quit_requested());
        CHECK(editor.application().exit_code() == 0);
    }

    TEST_CASE("editor_application - editor.quit requests the exit code through the host") {
        editor_test::headless_editor editor = {};
        const core::json::document result = editor.ok("editor.quit", core::json::object({{"exitCode", 3}}));
        CHECK(result.root()["exitCode"].as_i64() == 3);
        CHECK(editor.application().is_quit_requested());
        CHECK(editor.application().exit_code() == 3);
        CHECK(editor.application().run() == 3);
    }

    TEST_CASE("editor_application - editor.quit with saveChanges writes the dirty scene first") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("saved on quit");
        CHECK(editor.context().scene_dirty());
        (void) editor.ok("editor.quit", core::json::object({{"saveChanges", true}}));
        CHECK(std::filesystem::is_regular_file(editor.project_directory() / "assets" / "scenes" / "test.scene.json"));
        CHECK_FALSE(editor.context().scene_dirty());
    }

    TEST_CASE("regression - code sweep F089 editor.quit with saveChanges while playing saves the edited scene") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("EditedBeforePlay");
        REQUIRE(editor.context().scene_dirty());
        (void) editor.ok("play.start");
        (void) editor.create_entity("OnlyWhilePlaying");
        // scene.save is refused while playing, so the quit leaves play first: what it writes is the scene of
        // before the session, and the request does not fail on the refused save.
        (void) editor.ok("editor.quit", core::json::object({{"saveChanges", true}}));
        CHECK(editor.application().is_quit_requested());
        CHECK(editor.context().play().is_editing());
        const std::string saved = editor_test::read_text_file(
          editor.project_directory() / "assets" / "scenes" / "test.scene.json"
        );
        CHECK(saved.find("EditedBeforePlay") != std::string::npos);
        CHECK(saved.find("OnlyWhilePlaying") == std::string::npos);
        CHECK_FALSE(editor.context().scene_dirty());
    }

    TEST_CASE("regression - code sweep F089 editor.quit whose save fails after the play session was stopped answers "
      "the save's error and does not quit") {
        editor_test::headless_editor editor = {};
        (void) editor.create_entity("EditedBeforePlay");
        REQUIRE(editor.context().scene_dirty());
        (void) editor.ok("play.start");
        (void) editor.create_entity("OnlyWhilePlaying");
        // A folder where the scene file belongs: the save cannot write it.
        std::error_code ignored = {};
        REQUIRE(std::filesystem::create_directories(editor_test::test_scene_file(editor), ignored));
        editor.log().allow_errors();
        const protocol_response refused = editor.send("editor.quit", core::json::object({{"saveChanges", true}}));
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::IO_ERROR);
        CHECK_FALSE(editor.application().is_quit_requested());
        // The stop is not taken back: the editor is left in the editing state over the scene of before the
        // session, still unsaved.
        CHECK(editor.context().play().is_editing());
        CHECK(editor.context().scene_dirty());
        (void) editor.ok("entity.get", core::json::object({{"entity", "EditedBeforePlay"}}));
        CHECK(editor.fail(
          "entity.get",
          core::json::object({{"entity", "OnlyWhilePlaying"}})
        ) == protocol_error_code::ENTITY_NOT_FOUND);
        // Once the file can be written again the same request saves and quits.
        REQUIRE(std::filesystem::remove(editor_test::test_scene_file(editor), ignored));
        (void) editor.ok("editor.quit", core::json::object({{"saveChanges", true}}));
        CHECK(editor.application().is_quit_requested());
        CHECK(std::filesystem::is_regular_file(editor_test::test_scene_file(editor)));
    }

    TEST_CASE("editor_application - request_open_project validates the directory before scheduling the restart") {
        editor_test::headless_editor editor = {};
        CHECK_FALSE(editor.application().request_open_project(editor.project_directory() / "missing").has_value());
        CHECK_FALSE(editor.application().has_pending_project_open());
        const std::filesystem::path other = editor.project_directory() / "other";
        write_project(other, "other");
        editor.trust_project(other);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        CHECK(editor.application().has_pending_project_open());
        editor.pump(1);
        CHECK_FALSE(editor.application().has_pending_project_open());
        CHECK(editor.context().project()->description().name == "other");
        CHECK(editor.application().options().projectPath == other);
        CHECK(editor.application().context().has_project());
    }

    TEST_CASE("editor_application - --exec runs the file and returns the runner's exit code") {
        testing::log_capture logs = {};
        logs.allow_errors();
        testing::temp_directory directory = {};
        write_project(directory.path(), "exec_test");
        const std::filesystem::path commands = directory.file("commands.json");
        {
            std::ofstream stream(commands, std::ios::binary | std::ios::trunc);
            stream << R"([{"id":1,"cmd":"scene.new","args":{"name":"s"}},{"id":2,"cmd":"entity.create",)"
            R"("args":{"name":"a"}}])";
        }
        editor_options options = exec_options(directory, directory.path(), commands);
        options.outputFile = directory.file("out.ndjson");
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        CHECK(application.run() == 0);
        application.shutdown();
        const std::string output = editor_test::read_text_file(options.outputFile);
        CHECK(output.find("\"id\":2,\"ok\":true") != std::string::npos);
        // The project has no startup scene, so nothing is reported about one.
        CHECK(output.find("STARTUP_SCENE_FAILED") == std::string::npos);
    }

    TEST_CASE("editor_application - an --out that cannot be written ends an --exec run with exit code 2") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        write_project(directory.path(), "exec_out");
        const std::filesystem::path commands = directory.write_file(
          "commands.json",
          R"([{"cmd":"scene.new","args":{"name":"s","path":"scenes/never"}},{"cmd":"scene.save"}])"
        );
        editor_options options = exec_options(directory, directory.path(), commands);
        // A directory where the output file should be.
        options.outputFile = directory.path() / "assets";
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        CHECK(application.run() == static_cast<int>(engine::exit_code::RUNTIME_FAILURE));
        application.shutdown();
        // No request ran.
        CHECK_FALSE(std::filesystem::exists(directory.path() / "assets" / "scenes" / "never.scene.json"));
    }

    TEST_CASE(
      "regression - code sweep F659 editor_application refuses an unusable --exec file before the engine starts"
    ) {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        write_project(directory.path(), "exec_fail_fast");
        // The asset cache under .conjure/ is the trace an engine start leaves in a project.
        const std::filesystem::path engineTrace = directory.path() / ".conjure";

        SUBCASE("a file that does not exist") {
            const std::filesystem::path missing = directory.file("missing.json");
            editor_application application = {};
            const core::result<void> initialised = application.initialise(
              exec_options(directory, directory.path(), missing),
              {}
            );
            // BAD_ARGUMENTS is what conjure_editor's main turns into exit code 3.
            CONJURE_CHECK_ERROR(initialised, engine::engine_error::BAD_ARGUMENTS);
            REQUIRE_FALSE(initialised.has_value());
            CHECK(initialised.get_error().message().find("--exec: cannot read") != std::string::npos);
            CHECK(initialised.get_error().message().find("missing.json") != std::string::npos);
            CHECK_FALSE(application.is_initialised());
            CHECK_FALSE(std::filesystem::exists(engineTrace));
            CHECK(application.run() == static_cast<int>(engine::exit_code::INIT_FAILURE));
        }
        SUBCASE("a file that does not parse") {
            const std::filesystem::path malformed = directory.write_file(
              "malformed.json",
              "{\"cmd\":\"editor.state\"}\n{\"cmd\":\n"
            );
            editor_application application = {};
            const core::result<void> initialised = application.initialise(
              exec_options(directory, directory.path(), malformed),
              {}
            );
            CONJURE_CHECK_ERROR(initialised, engine::engine_error::BAD_ARGUMENTS);
            REQUIRE_FALSE(initialised.has_value());
            CHECK(initialised.get_error().message().find("malformed.json") != std::string::npos);
            CHECK(initialised.get_error().message().find("line 2") != std::string::npos);
            CHECK_FALSE(application.is_initialised());
            CHECK_FALSE(std::filesystem::exists(engineTrace));
        }
        SUBCASE("a directory") {
            editor_application application = {};
            const core::result<void> initialised = application.initialise(
              exec_options(directory, directory.path(), directory.path() / "assets"),
              {}
            );
            CONJURE_CHECK_ERROR(initialised, engine::engine_error::BAD_ARGUMENTS);
            CHECK_FALSE(std::filesystem::exists(engineTrace));
        }
        SUBCASE("a usable file starts the engine, which leaves its trace") {
            const std::filesystem::path commands = directory.write_file(
              "commands.json",
              R"([{"cmd":"editor.state"}])"
            );
            editor_options options = exec_options(directory, directory.path(), commands);
            options.outputFile = directory.file("out.ndjson");
            editor_application application = {};
            CONJURE_REQUIRE_OK(application.initialise(options, {}));
            CHECK(std::filesystem::is_directory(engineTrace));
            // The file was read by initialise(): removing it now changes nothing for the run.
            std::error_code ignored = {};
            REQUIRE(std::filesystem::remove(commands, ignored));
            CHECK(application.run() == 0);
            application.shutdown();
            CHECK(editor_test::read_text_file(options.outputFile).find("\"ok\":true") != std::string::npos);
        }
    }

    TEST_CASE("editor_application - a bad flag or a missing project is reported before an unusable --exec file") {
        testing::log_capture logs = {};
        logs.allow_errors();
        testing::temp_directory directory = {};
        const std::filesystem::path missing = directory.file("missing.json");

        // An unknown option and an unusable command file: the option is what is reported.
        write_project(directory.path() / "good", "good");
        editor_options badFlag = exec_options(directory, directory.path() / "good", missing);
        badFlag.engineArguments.emplace_back("--bogus-flag");
        editor_application first = {};
        const core::result<void> flagged = first.initialise(badFlag, {});
        CONJURE_CHECK_ERROR(flagged, engine::engine_error::BAD_ARGUMENTS);
        REQUIRE_FALSE(flagged.has_value());
        CHECK(flagged.get_error().message().find("--bogus-flag") != std::string::npos);
        CHECK(flagged.get_error().message().find("--exec") == std::string::npos);

        // A missing project and an unusable command file: a project failure (exit 2), not a bad argument.
        editor_application second = {};
        const core::result<void> noProject = second.initialise(
          exec_options(directory, directory.path() / "nowhere", missing),
          {}
        );
        CONJURE_CHECK_ERROR(noProject, engine::engine_error::PROJECT_NOT_FOUND);
    }

    TEST_CASE("editor_application - --export into an exported game exits with 1 unless --overwrite is given") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        // Without scripting: the case is about the folder, and a build without the scripting module has no managed code
        // to publish.
        write_project(directory.path() / "project", "export_again", R"("scripting": {"enabled": false})");
        const std::filesystem::path output = directory.path() / "exported";
        const auto exportWith = [&](bool overwrite) {
            editor_options options = editor_test::scratch_editor_options(user_config_in(directory));
            options.projectPath = directory.path() / "project";
            options.trustProject = true;
            options.exportDirectory = output;
            options.exportOverwrite = overwrite;
            editor_application application = {};
            CONJURE_REQUIRE_OK(application.initialise(options, {}));
            const int code = application.run();
            application.shutdown();
            return code;
        };
        CHECK(exportWith(false) == 0);
        const std::filesystem::path mark = directory.write_file("exported/cooked/mark.bin", "of the first export");
        CHECK(exportWith(false) == 1);
        CHECK(std::filesystem::is_regular_file(mark));
        CHECK(exportWith(true) == 0);
        CHECK_FALSE(std::filesystem::exists(mark));
        CHECK(std::filesystem::is_regular_file(output / "project.json"));
    }

    TEST_CASE("editor_application - --export leaves the log file of its export, and a refused one does not touch it") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        write_project(project, "logged", R"("scripting": {"enabled": false})");
        const auto exportIt = [&] {
            editor_options options = bare_options(directory);
            options.projectPath = project;
            options.trustProject = true;
            options.exportDirectory = directory.path() / "exported";
            editor_application application = {};
            CONJURE_REQUIRE_OK(application.initialise(options, {}));
            const stream_capture standardError(std::cerr);
            const stream_capture standardOutput(std::cout);
            const int code = application.run();
            application.shutdown();
            return code;
        };
        const std::filesystem::path file = project / ".conjure" / "logs" / "export.log";
        CHECK(exportIt() == 0);
        const std::string log = editor_test::read_text_file(file);
        CHECK(log.find("] Export finished: ") != std::string::npos);
        // The folder holds an exported game by now.
        CHECK(exportIt() == 1);
        CHECK(editor_test::read_text_file(file) == log);
        CHECK_FALSE(std::filesystem::exists(project / ".conjure" / "logs" / "export_previous.log"));
    }

    TEST_CASE("editor_application - --export that fails leaves a log file with its tool's output and the cause") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        write_project(project, "logged");
        editor_options options = bare_options(directory);
        options.projectPath = project;
        options.trustProject = true;
        options.exportDirectory = directory.path() / "exported";
        bool isShown = false;
        SUBCASE("a log from warnings up") {}
        SUBCASE("a log of everything") {
            options.engineArguments = {"--log-level", "info"};
            isShown = true;
        }
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        // A dotnet that knows its version and can publish nothing.
        CONJURE_REQUIRE_OK(directory.write_text("Boot.csproj", "<Project />\n"));
        const core::result<std::filesystem::path> dotnet = testing::replaying_copy(
          directory,
          std::filesystem::path(CONJURE_EDITOR_TEST_PROCESS_CHILD),
          "fake_dotnet",
          std::format(
            "when --version echo {}\nwhen publish echo-exit 3 Game.cs does not compile\nexit 2\n",
            engine::required_dotnet_sdk_version()
          )
        );
        CONJURE_REQUIRE_OK(dotnet);
        const std::u8string executable = dotnet.value().u8string();
        application.context().set_prebuilt_managed_directory(directory.path() / "no_sdk");
        application.context().set_bootstrap_project(directory.path() / "Boot.csproj");
        application.context().set_dotnet_executable(std::string(executable.begin(), executable.end()));
        int exitCode = -1;
        std::string errors = {};
        {
            const stream_capture standardError(std::cerr);
            const stream_capture standardOutput(std::cout);
            exitCode = application.run();
            errors = standardError.text();
        }
        application.shutdown();
        CHECK(exitCode == 1);
        const std::string log = editor_test::read_text_file(project / ".conjure" / "logs" / "export.log");
        CAPTURE(log);
        CAPTURE(errors);
        // At INFO the engine says who it is before the line.
        const std::string_view said = isShown ? "] export: Game.cs does not compile\n" : "] Game.cs does not compile\n";
        CHECK(log.find(said) != std::string::npos);
        CHECK(logs.contains(core::log_level::INFO, "Game.cs does not compile") == isShown);
        // The last line is what the command line said.
        constexpr std::string_view FAILED = "export failed: ";
        REQUIRE(errors.starts_with(FAILED));
        REQUIRE(errors.size() > FAILED.size() + 1);
        CHECK(log.ends_with(errors.substr(FAILED.size())));
    }

    TEST_CASE("editor_application - opening a project puts back the game an interrupted export was replacing") {
        // The editor died while it moved the new export into place: the earlier pack is aside, the new one is there.
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        write_project(directory.path() / "project", "interrupted");
        const std::filesystem::path output = directory.path() / "exported";
        const std::filesystem::path pack = directory.write_file("exported/cooked/content.cpak", "new");
        (void) directory.write_file("exported/project.json", R"({"cooked": true})");
        (void) directory.write_file("exported/.conjure_export/previous/cooked/content.cpak", "earlier");
        core::vfs::native_file_system files(output, true);
        const core::result<core::vfs::file_stat> info = files.stat("cooked/content.cpak");
        CONJURE_REQUIRE_OK(info);
        const std::string moved = std::format(
          R"({{"path":"cooked/content.cpak","size":{},"write_time":{}}})",
          info.value().size,
          info.value().writeTimeNanoseconds
        );
        (void) directory.write_file(
          "exported/.conjure_export/state.json",
          R"({"schema":1,"phase":"moving","aside":["cooked"],"folders":["cooked"],"files":[)" + moved + "]}"
        );
        const std::filesystem::path note = directory.path() / "project" / ".conjure" / "export.json";
        const auto open = [&] {
            editor_options options = editor_test::scratch_editor_options(user_config_in(directory));
            options.projectPath = directory.path() / "project";
            options.trustProject = true;
            editor_application application = {};
            CONJURE_REQUIRE_OK(application.initialise(options, {}));
            application.shutdown();
        };
        SUBCASE("the folder the note names is repaired and the note goes") {
            const core::json::document written = core::json::object({{"directory", output.generic_string()}});
            (void) directory.write_file("project/.conjure/export.json", written.to_string());
            open();
            CHECK(editor_test::read_text_file(pack) == "earlier");
            CHECK_FALSE(std::filesystem::exists(output / ".conjure_export"));
            CHECK_FALSE(std::filesystem::exists(note));
            CHECK(logs.contains("the earlier files were put back"));
        }
        SUBCASE("a folder in which an export runs keeps its note, and nothing is said") {
            // What begins an export: the lock of its folder.
            const core::result<core::file_lock> running =
              core::file_lock::try_acquire(output / ".conjure_export" / "lock", core::file_lock_open::CREATE);
            CONJURE_REQUIRE_OK(running);
            REQUIRE(running.value().held());
            const core::json::document written = core::json::object({{"directory", output.generic_string()}});
            (void) directory.write_file("project/.conjure/export.json", written.to_string());
            open();
            CHECK(std::filesystem::exists(note));
            CHECK(editor_test::read_text_file(pack) == "new");
            CHECK_FALSE(logs.contains("what an export left"));
            CHECK_FALSE(logs.contains("interrupted"));
        }
        SUBCASE("a folder that cannot be repaired yet keeps its note, and a warning says why") {
            (void) directory.write_file("exported/.conjure_export/state.json", R"({"schema":1,)");
            const core::json::document written = core::json::object({{"directory", output.generic_string()}});
            (void) directory.write_file("project/.conjure/export.json", written.to_string());
            open();
            CHECK(std::filesystem::exists(note));
            CHECK(logs.contains("what an export left in"));
            CHECK_FALSE(logs.contains("interrupted"));
        }
        SUBCASE("a folder that is not there now keeps its note") {
            const core::json::document written =
              core::json::object({{"directory", (directory.path() / "unplugged").generic_string()}});
            (void) directory.write_file("project/.conjure/export.json", written.to_string());
            open();
            CHECK(std::filesystem::exists(note));
            CHECK(editor_test::read_text_file(pack) == "new");
        }
        SUBCASE("a note that names no folder goes and touches nothing") {
            (void) directory.write_file("project/.conjure/export.json", R"({"directory": "../exported"})");
            open();
            CHECK_FALSE(std::filesystem::exists(note));
            CHECK(editor_test::read_text_file(pack) == "new");
        }
    }

    TEST_CASE("editor_application - --export wins over --exec, whose file is then not read") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        write_project(directory.path() / "project", "export_wins");
        editor_options options = exec_options(directory, directory.path() / "project", directory.file("missing.json"));
        options.exportDirectory = directory.path() / "exported";
        editor_application application = {};
        // run() would export and never look at the command file, so the missing file is not an error here.
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        application.shutdown();
    }

    TEST_CASE("editor_application - a run of --exec or --export is unattended, a headless server is not") {
        // An export then fails on a file in use instead of waiting for somebody to close the program.
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        write_project(directory.path() / "project", "unattended");
        editor_options options = bare_options(directory);
        options.projectPath = directory.path() / "project";
        options.trustProject = true;
        bool expected = true;
        SUBCASE("--exec") {
            options.execFile = directory.write_file("commands.json", R"([{"cmd":"editor.state"}])");
        }
        SUBCASE("--export") {
            options.exportDirectory = directory.path() / "exported";
        }
        SUBCASE("neither") {
            expected = false;
        }
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        CHECK(application.context().is_unattended() == expected);
        application.shutdown();
    }

    TEST_CASE("editor_application - a headless session on standard input finishes a running export before it ends") {
        // The export goes on when nobody waits for it any more; the session used to end with its input.
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        write_project(directory.path() / "project", "piped");
        const ended_input input = {};
        const stream_capture output(std::cout);
        editor_options options = bare_options(directory);
        options.projectPath = directory.path() / "project";
        options.trustProject = true;
        options.aiStdio = true;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        std::shared_ptr<bool> flag = std::make_shared<bool>(false);
        u32 frames = 0;
        application.context().set_export_cancel_flag(flag);
        application.context().add_frame_task(std::make_unique<export_stand_in>(std::move(flag), &frames));
        CHECK(application.run() == 0);
        CHECK(frames == 3);
        application.shutdown();
    }

    TEST_CASE("regression - code sweep FU-NOSCRIPTING editor_application --no-scripting --export of a project that "
      "enables scripting exits 1 naming --no-scripting and writes nothing") {
        // The export used to succeed and ship the game without its managed code. A project that disables scripting
        // needs none, and exports as before.
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("project/assets/data/notes.bytes", "x"));
        const std::filesystem::path exported = directory.path() / "exported";
        std::string extraMembers = {};
        bool refused = true;
        SUBCASE("the project enables scripting") {
        }
        SUBCASE("the project disables scripting") {
            extraMembers = R"("scripting": {"enabled": false})";
            refused = false;
        }
        write_project(directory.path() / "project", "no_scripting_export", extraMembers);
        editor_options options = bare_options(directory);
        options.projectPath = directory.path() / "project";
        options.trustProject = true;
        options.exportDirectory = exported;
        options.noScripting = true;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        int exitCode = -1;
        std::string errors = {};
        {
            const stream_capture standardError(std::cerr);
            const stream_capture standardOutput(std::cout);
            exitCode = application.run();
            errors = standardError.text();
        }
        application.shutdown();
        CAPTURE(errors);
        if (!refused) {
            CHECK(exitCode == 0);
            CHECK(errors.empty());
            CHECK(std::filesystem::is_regular_file(exported / "project.json"));
            CHECK_FALSE(std::filesystem::exists(exported / "managed"));
            return;
        }
        CHECK(exitCode == 1);
        CHECK(errors.starts_with("export failed: "));
        CHECK(errors.find("publish_managed") != std::string::npos);
        CHECK(errors.find("--no-scripting") != std::string::npos);
        CHECK_FALSE(std::filesystem::exists(exported));
    }

    TEST_CASE(
      "regression - code sweep F659 editor_application an --exec run over a missing startup scene warns first, "
      "repairs it and exits 0"
    ) {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        write_project(directory.path(), "repair", R"("startup_scene": "scenes/main.scene.json")");
        const std::filesystem::path repair = directory.write_file(
          "repair.json",
          R"([{"id":"new","cmd":"scene.new","args":{"name":"main","path":"scenes/main"}},)"
          R"({"id":"entity","cmd":"entity.create","args":{"name":"Repaired"}},{"id":"save","cmd":"scene.save"}])"
        );
        editor_options options = exec_options(directory, directory.path(), repair);
        options.outputFile = directory.file("repair.ndjson");
        {
            editor_application application = {};
            CONJURE_REQUIRE_OK(application.initialise(options, {}));
            REQUIRE(application.startup_scene_warning().has_value());
            // The exit code is the commands' alone: the failed startup scene does not change it.
            CHECK(application.run() == 0);
            application.shutdown();
        }
        const std::vector<std::string> lines = editor_test::non_empty_lines(
          editor_test::read_text_file(options.outputFile)
        );
        REQUIRE(lines.size() >= 4);
        const core::result<protocol_event> warning = parse_event(lines.front());
        CONJURE_REQUIRE_OK(warning);
        CHECK(warning.value().name == "warning");
        CHECK(warning.value().data.root()["code"].as_string() == "STARTUP_SCENE_FAILED");
        CHECK(warning.value().data.root()["message"].as_string().find("scenes/main.scene.json") != std::string::npos);
        usize responses = 0;
        for (const std::string &line : lines) {
            const core::result<protocol_response> response = parse_response(line);
            if (response.has_value()) {
                ++responses;
                CHECK_MESSAGE(response.value().ok, line);
            }
        }
        CHECK(responses == 3);
        REQUIRE(std::filesystem::is_regular_file(directory.path() / "assets" / "scenes" / "main.scene.json"));

        // The repaired project starts with its scene: the next run reports nothing.
        const std::filesystem::path check = directory.write_file(
          "check.json",
          R"([{"id":"find","cmd":"entity.find","args":{"name":"Repaired"}}])"
        );
        editor_options again = exec_options(directory, directory.path(), check);
        again.outputFile = directory.file("check.ndjson");
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(again, {}));
        CHECK_FALSE(application.startup_scene_warning().has_value());
        CHECK(application.run() == 0);
        application.shutdown();
        const std::string output = editor_test::read_text_file(again.outputFile);
        CHECK(output.find("STARTUP_SCENE_FAILED") == std::string::npos);
        CHECK(output.find("\"ok\":true") != std::string::npos);
    }

    TEST_CASE("regression - code sweep F659 editor_application an --exec run over a corrupt startup scene still runs") {
        testing::log_capture logs = {};
        // The importer reports the corrupt file as an error.
        logs.allow_errors();
        testing::temp_directory directory = {};
        write_project(directory.path(), "corrupt", R"("startup_scene": "scenes/main.scene.json")");
        (void) directory.write_file("assets/scenes/main.scene.json", "{\"version\": 1, \"entities\": [");
        // No scene is open over the empty world, so the file opens one before it edits.
        const std::filesystem::path commands = directory.write_file(
          "commands.json",
          R"([{"cmd":"editor.state"},{"cmd":"scene.new","args":{"name":"fresh"}},)"
          R"({"cmd":"entity.create","args":{"name":"a"}}])"
        );
        editor_options options = exec_options(directory, directory.path(), commands);
        options.outputFile = directory.file("out.ndjson");
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        CHECK(application.run() == 0);
        application.shutdown();
        const std::vector<std::string> lines = editor_test::non_empty_lines(
          editor_test::read_text_file(options.outputFile)
        );
        REQUIRE_FALSE(lines.empty());
        const core::result<protocol_event> warning = parse_event(lines.front());
        CONJURE_REQUIRE_OK(warning);
        CHECK(warning.value().name == "warning");
        CHECK(warning.value().data.root()["code"].as_string() == "STARTUP_SCENE_FAILED");
        CHECK(warning.value().data.root()["message"].as_string().find("scenes/main.scene.json") != std::string::npos);
        usize warnings = 0;
        for (const std::string &line : lines) {
            if (line.find("STARTUP_SCENE_FAILED") != std::string::npos) {
                ++warnings;
            }
        }
        CHECK(warnings == 1);
    }

    TEST_CASE("regression - #376 editor_application never adopts a refused startup scene as the save target") {
        testing::log_capture logs = {};
        logs.allow_errors();   // The importer reports the malformed source.
        testing::temp_directory directory = {};
        write_project(directory.path(), "refused", R"("startup_scene": "scenes/main.scene.json")");
        constexpr std::string_view ORIGINAL = R"({"version":1,"entities":[)";
        const auto file = directory.write_file("assets/scenes/main.scene.json", ORIGINAL);
        editor_options options = editor_test::scratch_editor_options(user_config_in(directory));
        options.projectPath = directory.path();
        options.trustProject = true;

        // Boot twice against the same file, including any import state left by the first attempt.
        for (u32 attempt = 0; attempt < 2; ++attempt) {
            CAPTURE(attempt);
            editor_application application = {};
            CONJURE_REQUIRE_OK(application.initialise(options, {}));
            const auto warning = application.startup_scene_warning();
            REQUIRE(warning.has_value());
            CHECK(warning->root()["code"].as_string() == "STARTUP_SCENE_FAILED");
            CHECK(warning->root()["message"].as_string().find("scenes/main.scene.json") != std::string_view::npos);
            REQUIRE_FALSE(application.context().has_scene());
            CHECK(application.context().scene_path().empty());
            CHECK(editor_test::read_text_file(file) == ORIGINAL);
            CONJURE_CHECK_ERROR(
              execute(application, "scene.save", core::json::object({})), protocol_error_code::SCENE_NOT_OPEN
            );
            CHECK(editor_test::read_text_file(file) == ORIGINAL);

            CONJURE_REQUIRE_OK(execute(application, "scene.new", core::json::object({{"name", "Fresh"}})));
            REQUIRE(application.context().has_scene());
            REQUIRE(application.context().scene_path().empty());
            CHECK(editor_test::read_text_file(file) == ORIGINAL);
            const auto saved = execute(application, "scene.save", core::json::object({}));
            REQUIRE_FALSE(saved.has_value());
            CHECK(saved.get_error().is(protocol_error_code::INVALID_ARGS));
            CHECK(saved.get_error().message().find("use scene.save_as") != std::string::npos);
            CHECK(editor_test::read_text_file(file) == ORIGINAL);
            application.shutdown();
            CHECK(editor_test::read_text_file(file) == ORIGINAL);
        }
    }

    TEST_CASE("editor_application - startup_scene_warning is empty without an engine and for a scene-less project") {
        editor_application idle = {};
        CHECK_FALSE(idle.startup_scene_warning().has_value());
        editor_test::headless_editor editor = {};
        CHECK_FALSE(editor.application().startup_scene_warning().has_value());
    }

    TEST_CASE(
      "regression - code sweep F659 editor_application a project.open restart reports the new project's failed "
      "startup scene to its clients"
    ) {
        editor_test::headless_editor editor = {};
        const std::filesystem::path broken = editor.project_directory() / "broken";
        write_project(broken, "broken", R"("startup_scene": "scenes/gone.scene.json")");
        const std::filesystem::path sound = editor.project_directory() / "sound";
        write_project(sound, "sound");
        editor.trust_project(broken);
        editor.trust_project(sound);

        editor.clear_events();
        CONJURE_REQUIRE_OK(editor.application().request_open_project(broken));
        editor.pump(1);
        REQUIRE(editor.context().project()->description().name == "broken");
        const std::optional<core::json::document> kept = editor.application().startup_scene_warning();
        REQUIRE(kept.has_value());
        CHECK(kept->root()["code"].as_string() == "STARTUP_SCENE_FAILED");
        usize warnings = 0;
        bool loadedFirst = false;
        for (const protocol_event &event : editor.events()) {
            if (event.name == "scene.loaded" && warnings == 0) {
                loadedFirst = true;
            }
            CAPTURE(event.name);
            if (event.name == "warning" && event.data.root()["code"].as_string() == "STARTUP_SCENE_FAILED") {
                ++warnings;
                CHECK(event.data.root()["message"].as_string().find("scenes/gone.scene.json") != std::string::npos);
            }
        }
        CHECK(warnings == 1);
        CHECK(loadedFirst);

        // A restart into a project that starts cleanly says nothing, and the kept failure is gone with the engine.
        editor.clear_events();
        CONJURE_REQUIRE_OK(editor.application().request_open_project(sound));
        editor.pump(1);
        REQUIRE(editor.context().project()->description().name == "sound");
        CHECK_FALSE(editor.application().startup_scene_warning().has_value());
        CHECK_FALSE(editor.saw_event("warning"));
    }

    TEST_CASE("editor_application::can_ask_about_trust - only a window that runs neither --exec nor --export asks") {
        editor_options options = {};
        CHECK(editor_application::can_ask_about_trust(options));
        // Neither trust option changes who can be asked.
        options.trustStoreFile = "trusted_projects.json";
        options.projectPath = "project";
        options.trustProject = true;
        CHECK(editor_application::can_ask_about_trust(options));
        SUBCASE("a headless session") {
            options.headless = true;
        }
        SUBCASE("--exec in a window runs to its end unattended") {
            options.execFile = "commands.json";
        }
        SUBCASE("--export in a window as well") {
            options.exportDirectory = "exported";
        }
        CHECK_FALSE(editor_application::can_ask_about_trust(options));
    }

    TEST_CASE("regression - code sweep F187 editor_application a windowed session starts without a project nobody "
              "answered for and asks about it") {
        // initialise() of a windowed session needs a real window; what it starts from is decided by plan_startup,
        // which needs none. The engine description is the whole of what the engine loads a project from.
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "downloaded";
        write_project(project, "downloaded");
        editor_options options = bare_options(directory);
        options.headless = false;
        options.projectPath = project;
        project_trust trust = {};

        SUBCASE("nobody answered: the description holds no project and the window is asked about it") {
            const core::result<startup_plan> plan = editor_application::plan_startup(options, trust);
            CONJURE_REQUIRE_OK(plan);
            CHECK_FALSE(plan.value().desc.project.has_value());
            CHECK(plan.value().unanswered == project);
            const core::result<startup_project> startup = editor_application::resolve_startup_project(options, trust);
            CONJURE_REQUIRE_OK(startup);
            CHECK(startup.value().open.empty());
            CHECK(startup.value().unanswered == project);
            // Leaving the project out is not an answer.
            CHECK(trust.state_of(project) == trust_state::UNTRUSTED);
        }
        SUBCASE("--trust-project: the project is in the description and nothing is asked") {
            options.trustProject = true;
            const core::result<startup_plan> plan = editor_application::plan_startup(options, trust);
            CONJURE_REQUIRE_OK(plan);
            REQUIRE(plan.value().desc.project.has_value());
            CHECK(plan.value().desc.project->description().name == "downloaded");
            CHECK(plan.value().unanswered.empty());
            CHECK(trust.state_of(project) == trust_state::SESSION);
        }
        SUBCASE("a remembered answer: the project is in the description and nothing is asked") {
            if (editor_test::owner_only_files_available(directory.path())) {
                trust.set_store_file(directory.file("state/trusted_projects.json"));
                CONJURE_REQUIRE_OK(trust.trust(project, true, "test"));
                REQUIRE(trust.state_of(project) == trust_state::REMEMBERED);
                const core::result<startup_plan> plan = editor_application::plan_startup(options, trust);
                CONJURE_REQUIRE_OK(plan);
                REQUIRE(plan.value().desc.project.has_value());
                CHECK(plan.value().desc.project->description().name == "downloaded");
                CHECK(plan.value().unanswered.empty());
            }
        }
        SUBCASE("headless, nobody to ask: refused, and nothing is left out to ask about") {
            options.headless = true;
            CONJURE_CHECK_ERROR(
              editor_application::plan_startup(options, trust),
              protocol_error_code::PROJECT_NOT_TRUSTED
            );
            CONJURE_CHECK_ERROR(
              editor_application::resolve_startup_project(options, trust),
              protocol_error_code::PROJECT_NOT_TRUSTED
            );
        }
        SUBCASE("no project named: nothing to open, nothing to ask") {
            options.projectPath.clear();
            const core::result<startup_plan> plan = editor_application::plan_startup(options, trust);
            CONJURE_REQUIRE_OK(plan);
            CHECK_FALSE(plan.value().desc.project.has_value());
            CHECK(plan.value().unanswered.empty());
        }
    }

    TEST_CASE("regression - code sweep F187 editor_application starts no engine over a project nobody answered for "
              "where no window can ask") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "downloaded";
        write_project(project, "downloaded");
        // The asset cache under .conjure/ is the trace an engine start leaves in a project.
        const std::filesystem::path engineTrace = project / ".conjure";
        editor_options options = bare_options(directory);
        options.projectPath = project;
        SUBCASE("a headless server") {
        }
        SUBCASE("--exec") {
            options.execFile = directory.write_file("commands.json", R"([{"cmd":"editor.state"}])");
        }
        SUBCASE("--export") {
            options.exportDirectory = directory.path() / "exported";
        }
        SUBCASE("--exec in a window, where the run is unattended all the same") {
            options.headless = false;
            options.execFile = directory.write_file("commands.json", R"([{"cmd":"editor.state"}])");
        }
        SUBCASE("a trust store that does not name the project") {
            options.trustStoreFile = directory.file("trusted_projects.json");
        }
        editor_application application = {};
        const core::result<void> initialised = application.initialise(options, {});
        CONJURE_CHECK_ERROR(initialised, protocol_error_code::PROJECT_NOT_TRUSTED);
        REQUIRE_FALSE(initialised.has_value());
        // The message says which project and names the two explicit ways to answer.
        const std::string message = initialised.get_error().message();
        CHECK(message.find("downloaded") != std::string::npos);
        CHECK(message.find("project.trust") != std::string::npos);
        CHECK(message.find("--trust-project") != std::string::npos);
        CHECK_FALSE(application.is_initialised());
        CHECK_FALSE(std::filesystem::exists(engineTrace));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "exported"));
        CHECK(application.run() == static_cast<int>(engine::exit_code::INIT_FAILURE));
        // A refusal is not an answer: the project is as untrusted as before, and nothing was written.
        CHECK(application.trust().state_of(project) == trust_state::UNTRUSTED);
        CHECK_FALSE(std::filesystem::exists(directory.file("trusted_projects.json")));
    }

    TEST_CASE("regression - code sweep F187 editor_application --trust-project opens the project for this run and "
              "remembers nothing") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        const std::filesystem::path project = directory.path() / "project";
        write_project(project, "trusted_once");
        const std::filesystem::path store = directory.file("state/trusted_projects.json");
        editor_options options = bare_options(directory);
        options.projectPath = project;
        options.trustStoreFile = store;
        options.trustProject = true;
        {
            editor_application application = {};
            CONJURE_REQUIRE_OK(application.initialise(options, {}));
            REQUIRE(application.context().has_project());
            CHECK(application.context().project()->description().name == "trusted_once");
            CHECK(application.trust().store_file() == store);
            CHECK(application.trust().state_of(project) == trust_state::SESSION);
            CHECK(application.context().trust() == &application.trust());
            // Nobody sits at a headless editor, so nothing is ever asked there.
            CHECK_FALSE(application.context().trust_prompt_enabled());
            CHECK_FALSE(application.context().trust_prompt().has_value());
            application.shutdown();
        }
        CHECK_FALSE(std::filesystem::exists(store));
        CHECK_FALSE(std::filesystem::exists(store.parent_path()));
        // The flag answered for one run: the next one without it is refused again.
        options.trustProject = false;
        editor_application again = {};
        CONJURE_CHECK_ERROR(again.initialise(options, {}), protocol_error_code::PROJECT_NOT_TRUSTED);
    }

    TEST_CASE("regression - code sweep F187 editor_application a remembered answer opens the project in a later "
              "run, until it is revoked") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        if (!editor_test::owner_only_files_available(directory.path())) {
            return;
        }
        const std::filesystem::path project = directory.path() / "project";
        write_project(project, "remembered");
        const std::filesystem::path store = directory.file("state/trusted_projects.json");
        const core::json::document path = core::json::object({{"path", project.generic_string()}});
        {
            // No project at the start: project.trust is the explicit answer, project.open follows it.
            editor_options options = bare_options(directory);
            options.trustStoreFile = store;
            editor_application application = {};
            CONJURE_REQUIRE_OK(application.initialise(options, {}));
            CHECK_FALSE(application.context().has_project());
            CONJURE_CHECK_ERROR(execute(application, "project.open", path), protocol_error_code::PROJECT_NOT_TRUSTED);
            const core::result<core::json::document> trusted = execute(application, "project.trust", path);
            CONJURE_REQUIRE_OK(trusted);
            CHECK(trusted.value().root()["state"].as_string() == "remembered");
            CONJURE_REQUIRE_OK(execute(application, "project.open", path));
            CONJURE_REQUIRE_OK(application.pump_frame());
            REQUIRE(application.context().has_project());
            CHECK(application.context().project()->description().name == "remembered");
            application.shutdown();
        }
        editor_options options = bare_options(directory);
        options.projectPath = project;
        options.trustStoreFile = store;
        {
            // Another run, no flag: the store answers.
            editor_application application = {};
            CONJURE_REQUIRE_OK(application.initialise(options, {}));
            REQUIRE(application.context().has_project());
            CHECK(application.trust().state_of(project) == trust_state::REMEMBERED);
            const core::result<core::json::document> revoked = execute(application, "project.revoke_trust", path);
            CONJURE_REQUIRE_OK(revoked);
            CHECK(revoked.value().root()["revoked"].as_bool());
            // Taking the answer back does not close the project that is open; it counts from the next opening.
            CHECK(application.context().has_project());
            application.shutdown();
        }
        editor_application refused = {};
        CONJURE_CHECK_ERROR(refused.initialise(options, {}), protocol_error_code::PROJECT_NOT_TRUSTED);
    }

    TEST_CASE("regression - code sweep F187 editor_application request_open_project refuses a project nobody "
              "answered for") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "other";
        write_project(other, "other");
        CONJURE_CHECK_ERROR(
          editor.application().request_open_project(other),
          protocol_error_code::PROJECT_NOT_TRUSTED
        );
        CHECK_FALSE(editor.application().has_pending_project_open());
        editor.pump(2);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "editor_test");
        // A folder without a project is still reported as missing, not as untrusted.
        CONJURE_CHECK_ERROR(
          editor.application().request_open_project(editor.project_directory() / "missing"),
          engine::engine_error::PROJECT_NOT_FOUND
        );
        editor.trust_project(other);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        editor.pump(1);
        CHECK(editor.context().project()->description().name == "other");
    }

    TEST_CASE("regression - code sweep F187 editor_application a project whose trust is revoked before the frame "
              "boundary is not opened") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path other = editor.project_directory() / "other";
        write_project(other, "other");
        editor.trust_project(other);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        REQUIRE(editor.application().has_pending_project_open());
        const core::result<bool> revoked = editor.application().trust().revoke(other);
        CONJURE_REQUIRE_OK(revoked);
        CHECK(revoked.value());
        const std::string entity = editor.create_entity("still here");
        editor.pump(1);
        // The restart was dropped before anything of the running engine was touched.
        CHECK_FALSE(editor.application().has_pending_project_open());
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "editor_test");
        CHECK(editor.application().options().projectPath == editor.project_directory());
        CHECK(editor.log().contains(core::log_level::WARN, "project.open dropped"));
        (void) editor.ok("entity.get", core::json::object({{"entity", entity}}));
    }

    TEST_CASE("editor_application - fallback reopens the exact previous file even with a second project beside it") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const auto previous = editor.context().project()->file_path();
        editor_test::write_file_with_folders(previous.parent_path() / "Another.cnjr", R"({"name":"Neighbour"})");
        const auto broken = previous.parent_path() / "broken";
        write_project(broken, "broken", R"("cooked": true, "cooked_root": "nowhere")");
        editor.trust_project(broken);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(broken));
        editor.pump(1);
        CHECK(editor.log().contains(core::log_level::ERR, "failed"));
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->file_path() == previous);
        CHECK_FALSE(editor.application().is_quit_requested());
    }

    TEST_CASE("regression - code sweep F187 editor_application a failed project.open reopens the previous project "
              "only while it is trusted") {
        editor_test::headless_editor editor = {};
        editor.log().allow_errors();
        const std::filesystem::path previous = editor.project_directory();
        // project::load accepts it; the engine refuses to start over it (its cooked root does not exist).
        const std::filesystem::path broken = previous / "broken";
        write_project(broken, "broken", R"("cooked": true, "cooked_root": "nowhere")");
        editor.trust_project(broken);
        bool revoke = false;
        SUBCASE("the previous project is still trusted") {
        }
        SUBCASE("the previous project's answer was taken back while it was open") {
            revoke = true;
        }
        if (revoke) {
            const core::result<bool> revoked = editor.application().trust().revoke(previous);
            CONJURE_REQUIRE_OK(revoked);
            REQUIRE(revoked.value());
        }
        CONJURE_REQUIRE_OK(editor.application().request_open_project(broken));
        editor.pump(1);
        CHECK(editor.log().contains(core::log_level::ERR, "failed"));
        CHECK_FALSE(editor.application().is_quit_requested());
        if (revoke) {
            CHECK(editor.context().project() == nullptr);
            CHECK(editor.application().options().projectPath.empty());
            CHECK(editor.log().contains(core::log_level::WARN, "is no longer trusted"));
        } else {
            REQUIRE(editor.context().project() != nullptr);
            CHECK(editor.context().project()->description().name == "editor_test");
            CHECK(editor.application().options().projectPath == previous);
        }
    }

    TEST_CASE("regression - real-window RW1: --log-file keeps every line of the run across a project.open restart") {
        // Each engine opened --log-file for itself: the engine project.open started emptied the file, and what
        // the editor logged between the two engines reached the console only.
        testing::temp_directory logs("editor_log_file");
        const std::filesystem::path logFile = logs.path() / "editor.log";
        editor_test::headless_editor_options options = {};
        options.engineArguments = {"--log-file", logFile.generic_string()};
        editor_test::headless_editor editor(options);
        editor.log().allow_errors();
        bool fails = false;
        bool fallbackFails = false;
        std::filesystem::path next = editor.project_directory() / "next";
        // project::load accepts the broken project; the engine refuses to start over it (no cooked root).
        const std::string_view brokenMembers = R"("cooked": true, "cooked_root": "nowhere")";
        SUBCASE("a restart into another project") {
            write_project(next, "next");
        }
        SUBCASE("a restart that fails and falls back to the previous project") {
            fails = true;
            next = editor.project_directory() / "broken";
            write_project(next, "broken", brokenMembers);
        }
        SUBCASE("a restart that fails and whose fall-back to the previous project fails too") {
            fails = true;
            fallbackFails = true;
            next = editor.project_directory() / "broken";
            write_project(next, "broken", brokenMembers);
            // The running project breaks while it is open, so its engine does not start again either.
            write_project(editor.project_directory(), "editor_test", brokenMembers);
        }
        editor.trust_project(next);

        CONJURE_LOG_WARN(LOG_EDITOR, "a line before the restart");
        CONJURE_REQUIRE_OK(editor.application().request_open_project(next));
        if (fallbackFails) {
            CHECK_FALSE(editor.application().pump_frame().has_value());
            CHECK(editor.application().is_quit_requested());
        } else {
            editor.pump(1);
        }
        CONJURE_LOG_WARN(LOG_EDITOR, "a line after the restart");

        // Read while the editor runs: each line is on disk as soon as it is written.
        const std::string text = editor_test::read_text_file(logFile);
        REQUIRE_FALSE(text.empty());
        CHECK(text.back() == '\n');
        const usize before = text.find("[WARN ] [editor] a line before the restart");
        REQUIRE(before != std::string::npos);
        usize failure = std::string::npos;
        if (fails) {
            // Logged after the failed engine stopped and before the previous project's engine started.
            failure = text.find("[ERROR] [editor] project.open '");
            REQUIRE(failure != std::string::npos);
            CHECK(before < failure);
        }
        if (fallbackFails) {
            // The reason the run ends is in the file, logged before the editor let go of it; nothing holds the file
            // afterwards, so the case's own last line is not.
            const usize ending = text.find("[ERROR] [editor] the previous project '");
            REQUIRE(ending != std::string::npos);
            CHECK(failure < ending);
            CHECK(text.find("a line after the restart") == std::string::npos);
            return;
        }
        const usize after = text.find("[WARN ] [editor] a line after the restart");
        REQUIRE(after != std::string::npos);
        CHECK(before < after);
        if (fails) {
            CHECK(failure < after);
        }
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == (fails ? "editor_test" : "next"));
    }

    TEST_CASE("editor_application - a refusal of initialise before an engine starts is logged to --log-file, which is "
              "then given back") {
        testing::log_capture logs = {};
        logs.allow_errors();
        testing::temp_directory directory("editor_log_file_refused");
        const std::filesystem::path logFile = directory.path() / "editor.log";
        write_project(directory.path() / "project", "refused");
        editor_options options = bare_options(directory);
        options.engineArguments.emplace_back("--log-file");
        options.engineArguments.push_back(logFile.generic_string());

        // Both refusals come after the log file opened and before any engine starts, so the editor alone holds
        // the file when it logs them.
        editor_application application = {};
        std::string reason = {};
        SUBCASE("a project nobody can answer for, headless") {
            options.projectPath = directory.path() / "project";
            CONJURE_CHECK_ERROR(application.initialise(options, {}), protocol_error_code::PROJECT_NOT_TRUSTED);
            const auto file = options.projectPath / "project.cnjr";
            reason = std::format("the project '{}' is not trusted", file.generic_string());
        }
        SUBCASE("a command file that cannot be read") {
            options.execFile = directory.path() / "missing.json";
            CONJURE_CHECK_ERROR(application.initialise(options, {}), engine::engine_error::BAD_ARGUMENTS);
            reason = std::format("--exec: cannot read '{}'", options.execFile.generic_string());
        }
        CONJURE_LOG_WARN(LOG_EDITOR, "after the refusal");

        CAPTURE(reason);
        const std::string text = editor_test::read_text_file(logFile);
        const usize refused = text.find("[ERROR] [editor] startup refused: ");
        REQUIRE(refused != std::string::npos);
        CHECK(text.find(reason, refused) != std::string::npos);
        CHECK(text.find("after the refusal") == std::string::npos);
    }

    TEST_CASE("editor_application - run without initialise reports INIT_FAILURE") {
        editor_application application = {};
        CHECK(application.run() == static_cast<int>(engine::exit_code::INIT_FAILURE));
    }

    TEST_CASE("editor_application::records_recent_projects - only a windowed editor run by a person records") {
        editor_options options = {};
        CHECK(editor_application::records_recent_projects(options));
        options.projectPath = "game";
        options.userConfigDirectory = "config";
        CHECK(editor_application::records_recent_projects(options));

        editor_options headless = {};
        headless.headless = true;
        CHECK_FALSE(editor_application::records_recent_projects(headless));
        editor_options exec = {};
        exec.execFile = "commands.json";
        CHECK_FALSE(editor_application::records_recent_projects(exec));
        editor_options exported = {};
        exported.projectPath = "game";
        exported.exportDirectory = "out";
        CHECK_FALSE(editor_application::records_recent_projects(exported));

        // recordRecentProjects, when set, decides either way.
        headless.recordRecentProjects = true;
        CHECK(editor_application::records_recent_projects(headless));
        options.recordRecentProjects = false;
        CHECK_FALSE(editor_application::records_recent_projects(options));
    }

    TEST_CASE("editor_application::keeps_column_widths - only a window that runs neither --exec nor --export keeps "
              "dragged widths (#352)") {
        CHECK(editor_application::keeps_column_widths({}));
        CHECK_FALSE(editor_application::keeps_column_widths({.headless = true}));
        CHECK_FALSE(editor_application::keeps_column_widths({.execFile = "commands.json"}));
        CHECK_FALSE(editor_application::keeps_column_widths({.exportDirectory = "exported"}));
    }

    TEST_CASE("editor_application::falls_back_to_start_screen - only a windowed editor run by a person falls back") {
        editor_options windowed = {};
        windowed.projectPath = "game";
        windowed.aiStdio = true;
        CHECK(editor_application::falls_back_to_start_screen(windowed));

        editor_options headless = {};
        headless.headless = true;
        CHECK_FALSE(editor_application::falls_back_to_start_screen(headless));
        editor_options exec = {};
        exec.execFile = "commands.json";
        CHECK_FALSE(editor_application::falls_back_to_start_screen(exec));
        editor_options exported = {};
        exported.exportDirectory = "out";
        CHECK_FALSE(editor_application::falls_back_to_start_screen(exported));

        // fallBackToStartScreen, when set, decides either way.
        headless.fallBackToStartScreen = true;
        CHECK(editor_application::falls_back_to_start_screen(headless));
        windowed.fallBackToStartScreen = false;
        CHECK_FALSE(editor_application::falls_back_to_start_screen(windowed));
    }

    TEST_CASE("editor_application - a session that falls back starts without a project when --project cannot be "
      "opened, and says why") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        editor_options options = editor_test::scratch_editor_options(user_config_in(directory));
        options.fallBackToStartScreen = true;
        std::string reason = "";
        SUBCASE("a folder without project.json") {
            options.projectPath = directory.path() / "nowhere";
            reason = "cannot find";
        }
        SUBCASE("a project.json that does not parse") {
            options.projectPath = directory.path() / "broken";
            CONJURE_REQUIRE_OK(directory.write_text("broken/project.cnjr", "{ \"schema_version\": 1, "));
            reason = "could not be opened: ";
        }
        SUBCASE("project settings that do not validate even without an engine flag") {
            // A frame delta cap below the fixed step, as the F079 process case writes it.
            options.projectPath = directory.path() / "invalid";
            write_project(
              options.projectPath,
              "invalid",
              R"("time": { "fixed_hz": 60, "max_frame_delta_seconds": 0.001 })"
            );
            reason = "maxFrameDeltaSeconds";
        }
        CAPTURE(reason);
        const std::string folder = options.projectPath.generic_string();
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        logs.allow_errors();
        CHECK(application.is_initialised());
        CHECK(application.context().project() == nullptr);
        CHECK(application.options().projectPath.empty());
        CHECK(application.startup_problem().starts_with(std::format("The project '{}' could not be opened: ", folder)));
        CHECK(application.startup_problem().find(reason) != std::string::npos);
        REQUIRE(application.context().host() == &application);
        CHECK(application.context().host()->startup_problem() == application.startup_problem());
        // One ERROR, also naming the folder; the session itself runs.
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(logs.contains(core::log_level::ERR, folder));
        CONJURE_REQUIRE_OK(application.pump_frame());

        // Opening a project from the start screen moves on: the problem is not repeated.
        const std::filesystem::path good = directory.path() / "good";
        write_project(good, "good");
        CONJURE_REQUIRE_OK(application.trust().trust(good, false, "test"));
        CONJURE_REQUIRE_OK(application.request_open_project(good));
        CONJURE_REQUIRE_OK(application.pump_frame());
        REQUIRE(application.context().project() != nullptr);
        CHECK(application.context().project()->description().name == "good");
        CHECK(application.startup_problem().empty());
        application.shutdown();
    }

    TEST_CASE("regression - #471 an old project that cannot be renamed says why, not to open it in the editor") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        editor_options options = editor_test::scratch_editor_options(user_config_in(directory));
        options.fallBackToStartScreen = true;
        const auto file = directory.path() / "legacy" / "project.json";
        editor_test::write_file_with_folders(file, R"({"name":"Older Game"})");
        // A folder has the name the file would get.
        REQUIRE(std::filesystem::create_directory(file.parent_path() / "Older Game.cnjr"));
        options.projectPath = file;
        const auto refused = project_rename::inspect(file);
        REQUIRE_FALSE(refused.has_value());
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        logs.allow_errors();
        CHECK(application.context().project() == nullptr);
        CHECK(application.startup_problem().ends_with(refused.get_error().message()));
        CHECK(std::filesystem::is_regular_file(file));
        application.shutdown();
    }

    TEST_CASE("editor_application - unattended startup never renames or opens a legacy project") {
        testing::temp_directory directory = {};
        const auto root = directory.path() / "legacy";
        const auto file = root / "project.json";
        const std::string before = R"({"name":"Older Game"})";
        editor_test::write_file_with_folders(file, before);
        editor_options options = editor_test::scratch_editor_options(user_config_in(directory));
        options.projectPath = root;
        options.trustProject = true;
        SUBCASE("headless") {}
        SUBCASE("exec with an explicit file") {
            options.execFile = directory.path() / "commands.json";
            options.projectPath = file;
        }
        SUBCASE("export") {
            options.exportDirectory = directory.path() / "out";
        }
        editor_application application = {};
        const auto opened = application.initialise(options, {});
        CONJURE_CHECK_ERROR(opened, engine::engine_error::PROJECT_INVALID);
        REQUIRE_FALSE(opened.has_value());
        CHECK(opened.get_error().message().find("Older Game.cnjr") != std::string::npos);
        CHECK(editor_test::read_text_file(file) == before);
        CHECK_FALSE(std::filesystem::exists(root / "Older Game.cnjr"));
        CHECK_FALSE(std::filesystem::exists(root / ".conjure"));
        CHECK_FALSE(std::filesystem::exists(directory.path() / "out"));
    }

    TEST_CASE("editor_application - --headless, --exec and --export still fail the start when --project cannot be "
      "opened") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        editor_options headless = editor_test::scratch_editor_options(user_config_in(directory));
        headless.projectPath = directory.path() / "nowhere";
        editor_options exec = headless;
        exec.execFile = directory.path() / "commands.json";
        editor_options exported = headless;
        exported.exportDirectory = directory.path() / "out";
        for (const editor_options &options : {headless, exec, exported}) {
            editor_application application = {};
            CONJURE_CHECK_ERROR(application.initialise(options, {}), engine::engine_error::PROJECT_NOT_FOUND);
            CHECK_FALSE(application.is_initialised());
            CHECK(application.startup_problem().empty());
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("editor_application - a session that falls back still fails the start for the fault of a flag") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        editor_options options = editor_test::scratch_editor_options(user_config_in(directory));
        options.fallBackToStartScreen = true;
        SUBCASE("an unknown option, with a project that cannot be opened") {
            options.projectPath = directory.path() / "nowhere";
            options.engineArguments.emplace_back("--bogus-flag");
            editor_application application = {};
            CONJURE_CHECK_ERROR(application.initialise(options, {}), engine::engine_error::BAD_ARGUMENTS);
            CHECK(application.startup_problem().empty());
        }
        SUBCASE("a flag that makes the configuration invalid, with a project that opens") {
            // Above core::jobs::MAX_WORKER_COUNT; the project alone validates.
            options.projectPath = directory.path() / "game";
            write_project(options.projectPath, "game");
            options.engineArguments.emplace_back("--jobs");
            options.engineArguments.emplace_back("100000");
            editor_application application = {};
            CONJURE_CHECK_ERROR(application.initialise(options, {}), engine::engine_error::INVALID_CONFIG);
            CHECK(application.startup_problem().empty());
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("editor_application - a session that falls back still refuses a project nobody answered for where "
      "nobody can be asked") {
        // The start screen takes a project that cannot be opened, not one that may not be (decision D27): a
        // headless session that falls back refuses an untrusted project that opens, and asks about none.
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        editor_options options = editor_test::scratch_editor_options(user_config_in(directory));
        options.fallBackToStartScreen = true;
        options.projectPath = directory.path() / "game";
        write_project(options.projectPath, "game");
        editor_application application = {};
        CONJURE_CHECK_ERROR(application.initialise(options, {}), protocol_error_code::PROJECT_NOT_TRUSTED);
        CHECK_FALSE(application.is_initialised());
        CHECK(application.startup_problem().empty());
        CHECK(application.trust().state_of(options.projectPath) == trust_state::UNTRUSTED);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("editor_application::user_config_directory_for - --user-config wins, absolute and lexically normal") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        editor_options options = {};
        options.userConfigDirectory = directory.path() / "portable" / "." / "config" / "";
        CHECK(editor_application::user_config_directory_for(options) == (directory.path() / "portable" / "config"));

        std::error_code error = {};
        const std::filesystem::path working = std::filesystem::current_path(error);
        REQUIRE_FALSE(error);
        options.userConfigDirectory = std::filesystem::path("portable") / "config";
        const std::filesystem::path relative = editor_application::user_config_directory_for(options);
        CHECK(relative.is_absolute());
        CHECK(relative == (working / "portable" / "config").lexically_normal());
        CHECK(logs.count(core::log_level::WARN) == 0);
    }

    TEST_CASE("editor_application::user_config_directory_for - without --user-config the platform's folder") {
        testing::log_capture logs = {};
        const editor_options options = {};
        const std::filesystem::path chosen = editor_application::user_config_directory_for(options);
        const core::result<std::filesystem::path> platformFolder = platform::user_config_directory();
        if (platformFolder.has_value()) {
            CHECK(chosen == platformFolder.value());
            CHECK(logs.count(core::log_level::WARN) == 0);
        } else {
            // No home on this machine: the editor keeps its settings in memory and says so once.
            CHECK(chosen.empty());
            CHECK(logs.count(core::log_level::WARN) == 1);
        }
    }

    TEST_CASE("editor_application - a headless session loads the user settings and never records a project") {
        const testing::temp_directory games = {};
        editor_user_settings stored = {};
        stored.activeTheme = "Deep Ocean";
        CONJURE_REQUIRE_OK(add_recent_project(stored, games.path() / "older", "Older"));
        const std::string text = serialise_user_settings(stored);
        editor_test::headless_editor_options options = {};
        options.userSettingsJson = text;
        editor_test::headless_editor editor(options);
        CHECK(editor.context().user_settings() == stored);

        // The start over a project and a project.open restart both leave the list and the file alone headless.
        const std::filesystem::path other = editor.project_directory() / "other";
        write_project(other, "other");
        editor.trust_project(other);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "other");
        CHECK(editor.context().user_settings() == stored);
        std::ifstream stream(editor.user_config_directory() / USER_SETTINGS_FILE_NAME, std::ios::binary);
        const std::string after((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
        CHECK(after == text);
    }

    TEST_CASE("editor_application - a headless session without a settings file writes none") {
        editor_test::headless_editor editor = {};
        CHECK(editor.context().user_settings() == editor_user_settings{});
        editor.pump(2);
        std::error_code error = {};
        CHECK(std::filesystem::is_empty(editor.user_config_directory(), error));
    }

    TEST_CASE("editor_application - a malformed user settings file is one WARN and the defaults, never a failure") {
        editor_test::headless_editor_options options = {};
        options.userSettingsJson = R"({"activeTheme": 42})";
        editor_test::headless_editor editor(options);
        CHECK(editor.context().user_settings() == editor_user_settings{});
        usize settingsWarnings = 0;
        for (const std::string &message : editor.log().messages(core::log_level::WARN)) {
            settingsWarnings += message.find("editor_settings.json") != std::string::npos ? 1u : 0u;
        }
        CHECK(settingsWarnings == 1);
        // Loading leaves the file as it is: only a save copies it aside.
        std::error_code error = {};
        CHECK_FALSE(std::filesystem::exists(editor.user_config_directory() / USER_SETTINGS_BACKUP_FILE_NAME, error));
    }

    TEST_CASE("editor_application - a --user-config that is a file starts with the default settings") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        write_project(directory.path(), "config_is_a_file");
        CONJURE_REQUIRE_OK(directory.write_text("not_a_folder", "plain text"));
        editor_options options = editor_test::scratch_editor_options(directory.file("not_a_folder"));
        options.projectPath = directory.path();
        options.trustProject = true;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        CHECK(application.context().user_config_directory() == directory.file("not_a_folder"));
        CHECK(application.context().user_settings() == editor_user_settings{});
        application.shutdown();
    }

    TEST_CASE("editor_application - a session that records lists the project it starts on first, in the file and in "
      "memory") {
        const testing::temp_directory games = {};
        editor_user_settings stored = {};
        stored.activeTheme = "Deep Ocean";
        CONJURE_REQUIRE_OK(add_recent_project(stored, games.path() / "older", "Older"));
        editor_test::headless_editor_options options = {};
        options.recordRecentProjects = true;
        options.projectName = "started";
        options.userSettingsJson = serialise_user_settings(stored);
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().project() != nullptr);

        // The project's own root, absolute and lexically normal, in front of the entry the file held.
        const std::filesystem::path root = editor.context().project()->root_directory();
        CHECK(root.is_absolute());
        const std::vector<recent_project> expected = {
          {root, "started"},
          {(games.path() / "older").lexically_normal(), "Older"},
        };
        CHECK(without_times(editor.context().user_settings().recentProjects) == expected);
        CHECK(editor.context().user_settings().activeTheme == "Deep Ocean");
        const user_settings_load file = load_user_settings(editor.user_config_directory());
        CHECK(file.state == user_settings_state::LOADED);
        CHECK(without_times(file.settings.recentProjects) == expected);
        CHECK(file.settings.activeTheme == "Deep Ocean");
        CHECK(recent_project_warnings(editor.log()) == 0);
    }

    TEST_CASE("editor_application - #469 a session that records remembers when it opened the project") {
        const testing::temp_directory games = {};
        editor_user_settings stored = {};
        CONJURE_REQUIRE_OK(add_recent_project(stored, games.path() / "older", "Older"));
        editor_test::headless_editor_options options = {};
        options.recordRecentProjects = true;
        options.userSettingsJson = serialise_user_settings(stored);
        editor_test::headless_editor editor(options);
        const std::vector<recent_project> &projects = editor.context().user_settings().recentProjects;
        REQUIRE(projects.size() == 2);
        // Seconds since 1970: later than the day this case was written, and no count of milliseconds.
        CHECK(projects.front().lastOpened > 1798329600);
        CHECK(projects.front().lastOpened < 100000000000);
        CHECK(projects.back().lastOpened == 0);
        CHECK(load_user_settings(editor.user_config_directory()).settings.recentProjects == projects);
    }

    TEST_CASE("editor_application - a session that records puts each project a project.open switches to first and "
      "keeps its own theme") {
        editor_test::headless_editor_options options = {};
        options.recordRecentProjects = true;
        options.projectName = "started";
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().project() != nullptr);
        const std::filesystem::path started = editor.context().project()->root_directory();

        // Meanwhile this editor's theme changes in memory only, and another editor saves another theme and records
        // a project of its own.
        editor.context().user_settings().activeTheme = "Synthwave";
        const testing::temp_directory games = {};
        const std::filesystem::path elsewhere = (games.path() / "elsewhere").lexically_normal();
        const core::result<editor_user_settings> otherEditor = update_user_settings(
          editor.user_config_directory(),
          [&elsewhere](editor_user_settings &file) {
              file.activeTheme = "Autumn";
              CHECK(add_recent_project(file, elsewhere, "Elsewhere").has_value());
          }
        );
        CONJURE_REQUIRE_OK(otherEditor);

        const std::filesystem::path other = editor.project_directory() / "other";
        write_project(other, "other");
        editor.trust_project(other);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        REQUIRE(editor.context().project()->description().name == "other");

        // The list is the file's, with the new project in front; the theme stays this editor's own.
        const std::vector<recent_project> expected = {
          {editor.context().project()->root_directory(), "other"},
          {elsewhere, "Elsewhere"},
          {started, "started"},
        };
        CHECK(without_times(editor.context().user_settings().recentProjects) == expected);
        CHECK(editor.context().user_settings().activeTheme == "Synthwave");
        const user_settings_load file = load_user_settings(editor.user_config_directory());
        CHECK(without_times(file.settings.recentProjects) == expected);
        CHECK(file.settings.activeTheme == "Autumn");
    }

    TEST_CASE("editor_application - a project.open that fails and falls back to the previous project records "
      "nothing") {
        editor_test::headless_editor_options options = {};
        options.recordRecentProjects = true;
        options.projectName = "started";
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().project() != nullptr);
        const std::filesystem::path started = editor.context().project()->root_directory();
        // Another editor records a project after this one started, so the start project is no longer first in the
        // file: recording it again would show.
        const testing::temp_directory games = {};
        const std::filesystem::path elsewhere = (games.path() / "elsewhere").lexically_normal();
        CONJURE_REQUIRE_OK(record_recent_project(editor.user_config_directory(), elsewhere, "Elsewhere"));

        // project.json is valid when project.open checks it and broken when the restart reads it.
        const std::filesystem::path broken = editor.project_directory() / "broken";
        write_project(broken, "broken");
        editor.trust_project(broken);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(broken));
        {
            std::ofstream stream(broken / "project.cnjr", std::ios::binary | std::ios::trunc);
            REQUIRE(stream.is_open());
            stream << "{ not json";
        }
        editor.log().allow_errors();
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().name == "started");

        const std::vector<recent_project> inMemory = {{started, "started"}};
        CHECK(without_times(editor.context().user_settings().recentProjects) == inMemory);
        const std::vector<recent_project> inFile = {{elsewhere, "Elsewhere"}, {started, "started"}};
        const user_settings_load file = load_user_settings(editor.user_config_directory());
        CHECK(without_times(file.settings.recentProjects) == inFile);
    }

    TEST_CASE("editor_application - a recording session whose settings file cannot be written warns once and lists "
      "the project in memory") {
        testing::log_capture logs = {};
        testing::temp_directory directory = {};
        write_project(directory.path(), "unwritable");
        // A file where the folder belongs: nothing can be saved under it.
        CONJURE_REQUIRE_OK(directory.write_text("not_a_folder", "plain text"));
        editor_options options = editor_test::scratch_editor_options(directory.file("not_a_folder"));
        options.projectPath = directory.path();
        options.trustProject = true;
        options.recordRecentProjects = true;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        CHECK(recent_project_warnings(logs) == 1);
        REQUIRE(application.context().project() != nullptr);
        const std::vector<recent_project> expected = {
          {application.context().project()->root_directory(), "unwritable"},
        };
        CHECK(without_times(application.context().user_settings().recentProjects) == expected);
        CHECK(application.context().user_settings().activeTheme == DEFAULT_THEME_NAME);
        CHECK(editor_test::read_text_file(directory.file("not_a_folder")) == "plain text");
        application.shutdown();
    }

    TEST_CASE("editor_application - a recording session without a user configuration folder lists projects in memory "
      "only") {
        editor_test::headless_editor_options options = {};
        options.recordRecentProjects = true;
        options.projectName = "started";
        editor_test::headless_editor editor(options);
        REQUIRE(editor.context().project() != nullptr);
        const std::filesystem::path started = editor.context().project()->root_directory();
        const std::string fileBefore = editor_test::read_text_file(
          editor.user_config_directory() / USER_SETTINGS_FILE_NAME
        );

        // As when no folder could be resolved (user_config_directory_for warned): a project.open is listed all the
        // same, by this session alone, without a further WARN.
        editor.context().set_user_config_directory({});
        const std::filesystem::path other = editor.project_directory() / "other";
        write_project(other, "other");
        editor.trust_project(other);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        editor.pump(1);
        REQUIRE(editor.context().project() != nullptr);
        const std::vector<recent_project> expected = {
          {editor.context().project()->root_directory(), "other"},
          {started, "started"},
        };
        CHECK(without_times(editor.context().user_settings().recentProjects) == expected);
        CHECK(editor_test::read_text_file(editor.user_config_directory() / USER_SETTINGS_FILE_NAME) == fileBefore);
        CHECK(recent_project_warnings(editor.log()) == 0);
    }

#if defined(CONJURE_EDITOR_TEST_HAS_BINDINGS) && CONJURE_EDITOR_TEST_HAS_BINDINGS
    TEST_CASE("regression - review4: start_engine adds the bindings subsystem and fills every bindings-owned slot") {
        // 04_editor.md 3.1 and 06_engine_loop.md step 16: the editor adds bindings::scripting_bindings_subsystem
        // before initialise(). Without it the script runtime starts with every non-core slot null (the handshake
        // validates the core entries only), so Transform, hierarchy, scene, prefab, physics, audio, asset,
        // diagnostics and module facades throw NotSupportedException in the desktop editor's play mode.
        editor_test::headless_editor editor = {};
        scripting::script_runtime *runtime = editor.context().scripting();
        REQUIRE(runtime != nullptr);
        const bindings::scripting_bindings_subsystem *subsystem = find_bindings(editor.application().engine());
        REQUIRE(subsystem != nullptr);
        CHECK(subsystem->is_filled());
        const std::string missing = null_bindings_slots(runtime->native_api());
        CHECK_MESSAGE(missing.empty(), std::format("null bindings slots: {}", missing));

        // project.open restarts the engine: the new application gets the subsystem as well.
        const std::filesystem::path other = editor.project_directory() / "other";
        write_project(other, "other");
        editor.trust_project(other);
        CONJURE_REQUIRE_OK(editor.application().request_open_project(other));
        editor.pump(1);
        REQUIRE(editor.context().scripting() != nullptr);
        REQUIRE(find_bindings(editor.application().engine()) != nullptr);
        CHECK(null_bindings_slots(editor.context().scripting()->native_api()).empty());
    }

    TEST_CASE("editor_application - --no-scripting starts without a script runtime and without a table to fill") {
        editor_test::headless_editor_options options = {};
        options.scripting = false;
        editor_test::headless_editor editor(options);
        CHECK(editor.context().scripting() == nullptr);
        const bindings::scripting_bindings_subsystem *subsystem = find_bindings(editor.application().engine());
        REQUIRE(subsystem != nullptr);
        CHECK_FALSE(subsystem->is_filled());
    }

    TEST_CASE(
      "regression - review4: a C# facade probe touches Transform.Position in headless play mode [dotnet]"
      * doctest::timeout(120)
    ) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        // The real CLR inside the editor application (--dotnet) with Conjure.TestScripts as the game assembly:
        // BindingFacadeProbe writes Transform.Position and reads one entry of every other facade group in its
        // first OnUpdate, recording any exception in its Errors field instead of letting it escape.
        editor_test::headless_editor_options options = editor_test::dotnet_test_scripts_options();
        editor_test::headless_editor editor(options);
        scripting::script_runtime *runtime = editor.context().scripting();
        REQUIRE(runtime != nullptr);
        REQUIRE(runtime->is_assembly_loaded());
        CHECK(null_bindings_slots(runtime->native_api()).empty());

        const std::string guid = editor.create_entity("probe");
        (void) editor.ok(
          "script.attach",
          core::json::object({{"entity", guid}, {"className", "Conjure.TestScripts.BindingFacadeProbe"}})
        );
        (void) editor.ok("play.start");
        editor.pump(3);

        const core::json::document reference = core::json::object({{"entity", guid}});
        const core::result<ecs::entity> entity = entity_ref::resolve(reference.root()["entity"], editor.scene());
        CONJURE_REQUIRE_OK(entity);
        const std::vector<scripting::script_entry_id> scripts = runtime->scripts_of(entity.value());
        REQUIRE(scripts.size() == 1);
        const core::result<core::json::document> fields = runtime->collect_entry_fields(scripts.front());
        CONJURE_REQUIRE_OK(fields);
        CHECK(fields.value().root()["Ran"].as_i64(-1) == 1);
        CHECK_MESSAGE(
          fields.value().root()["Errors"].as_string().empty(),
          std::string(fields.value().root()["Errors"].as_string())
        );
        CHECK(fields.value().root()["Errors"].as_string().find("NotSupportedException") == std::string_view::npos);
        CHECK(fields.value().root()["PositionY"].as_i64(-1) == 3);
        (void) editor.ok("play.stop");
    }
#endif

    TEST_CASE("regression - code sweep F736 editor_application shutdown lets the frame tasks release the engine "
              "before its asset manager goes") {
        testing::temp_directory directory = {};
        write_project(directory.path(), "releasing");
        editor_options options = editor_test::scratch_editor_options(user_config_in(directory));
        options.projectPath = directory.path();
        options.trustProject = true;
        int releases = 0;
        bool assetsAlive = false;
        editor_application application = {};
        CONJURE_REQUIRE_OK(application.initialise(options, {}));
        application.context().add_frame_task(
          std::make_unique<editor_test::release_probe_task>(&releases, &assetsAlive)
        );
        CONJURE_REQUIRE_OK(application.pump_frame());
        CHECK(releases == 0);
        application.shutdown();
        CHECK(releases == 1);
        CHECK(assetsAlive);
        // Without a context there is nothing to release.
        application.engine_stopping();
        CHECK(releases == 1);
    }
}
