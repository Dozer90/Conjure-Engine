#include "editor_test_support.h"

#include "conjure/testing/spin.h"
#include "conjure/testing/test_environment.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/core/hash.h"
#include "conjure/core/image.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/json/writer.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/process.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/entity.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/event_broadcaster.h"
#include "conjure/editor/headless_runner.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"
#include "conjure/scene/scene_serializer.h"
#include "editor/core/net/socket.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "editor/core/scene_view.h"

    #include "conjure/editor/editor_camera.h"
    #include "conjure/renderer/render_settings.h"
#endif

#if defined(CONJURE_EDITOR_TEST_HAS_DOTNET) && CONJURE_EDITOR_TEST_HAS_DOTNET
    #include "conjure/scripting/script_host.h"
#endif
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <format>
#include <fstream>
#include <memory>
#include <span>
#include <sstream>
#include <system_error>
#include <thread>
#include <utility>

#ifndef CONJURE_EDITOR_TEST_DATA_DIR
    #define CONJURE_EDITOR_TEST_DATA_DIR ""
#endif
#ifndef CONJURE_EDITOR_TEST_HAS_DOTNET
    #define CONJURE_EDITOR_TEST_HAS_DOTNET 0
#endif
#ifndef CONJURE_EDITOR_TEST_MANAGED_DIR
    #define CONJURE_EDITOR_TEST_MANAGED_DIR ""
#endif
#ifndef CONJURE_EDITOR_TEST_SCRIPTS_DIR
    #define CONJURE_EDITOR_TEST_SCRIPTS_DIR ""
#endif
#ifndef CONJURE_EDITOR_TEST_MANAGED_EXPORT_DIR
    #define CONJURE_EDITOR_TEST_MANAGED_EXPORT_DIR ""
#endif

using namespace conjure;

namespace editor_test {

    namespace {
        constexpr std::string_view BUILD_LIST_FILE_NAME = "build_list.txt";     // in the project's folder

        [[nodiscard]] bool loopback_available() noexcept {
            static const bool available = []() {
                if (!editor::net::initialise().has_value()) {
                    return false;
                }
                u16 bound = 0;
                const core::result<editor::net::socket_handle> listener = editor::net::listen_loopback(0, bound);
                return listener.has_value() && bound != 0;
            }();
            return available;
        }

        /// <summary>
        /// The DOTNET_RUNTIME precondition of this executable: the SDK and the test scripts were built with this
        /// tree and nethost finds a runtime (the probe never starts the CLR).
        /// </summary>
        [[nodiscard]] bool dotnet_runtime_available() noexcept {
            static const bool available = []() noexcept {
#if defined(CONJURE_EDITOR_TEST_HAS_DOTNET) && CONJURE_EDITOR_TEST_HAS_DOTNET
                std::error_code probe = {};
                const bool sdkPresent =
                  std::filesystem::is_regular_file(managed_directory() / "Conjure.Managed.dll", probe);
                const bool scriptsPresent = std::filesystem::is_regular_file(test_scripts_assembly(), probe);
                return sdkPresent && scriptsPresent && scripting::is_runtime_available();
#else
                return false;
#endif
            }();
            return available;
        }

        struct probe_installer {
            probe_installer() {
                testing::set_precondition_probe(testing::precondition::LOOPBACK_TCP, &loopback_available);
                testing::set_precondition_probe(testing::precondition::DOTNET_RUNTIME, &dotnet_runtime_available);
            }
        };

        const probe_installer sProbeInstaller = {};

        void write_project_file(const std::filesystem::path &directory, const headless_editor_options &options) {
            write_project(directory, options.projectName, options.extraProjectJson);
            std::error_code ignored = {};
            const std::filesystem::path root = testing::extended_length_path(directory);
            std::filesystem::create_directories(root / "assets" / "scenes", ignored);
            std::filesystem::create_directories(root / "assets" / "prefabs", ignored);
        }
    }

    std::string project_key_of(const std::filesystem::path &projectRoot) {
        const core::result<std::string> key = editor::project_trust::project_key(projectRoot);
        REQUIRE_MESSAGE(key.has_value(), testing::describe_error(key));
        return key.value();
    }

    bool owner_only_files_available(const std::filesystem::path &directory) {
        const core::result<void> probe = core::vfs::write_private_file(directory / "owner_only_probe", {});
        if (probe.has_value()) {
            return true;
        }
        MESSAGE("this volume keeps no owner-only files (" << probe.get_error().message() << "): the case did not run");
        return false;
    }

    replace_blocker::replace_blocker(const std::filesystem::path &file) :
        mFolder(file.parent_path()) {
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            // A reader opened without the right to share deletion: no rename may replace the file under it.
            mReader.open(file, std::ios::binary);
            mActive = mReader.is_open();
        } else {
            std::error_code failure = {};
            std::filesystem::permissions(
              mFolder,
              std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec,
              failure
            );
            // An account that passes every permission creates files here all the same.
            const std::filesystem::path probe = mFolder / "replace_blocker_probe";
            const std::ofstream attempt(probe, std::ios::binary);
            mActive = !failure && !attempt.is_open();
        }
        if (!mActive) {
            MESSAGE("this account can replace the file whatever its folder allows: the case did not run");
        }
    }

    replace_blocker::~replace_blocker() {
        mReader.close();
        if constexpr (CONJURE_PLATFORM_WINDOWS == 0) {
            std::error_code ignored = {};
            std::filesystem::permissions(mFolder, std::filesystem::perms::owner_all, ignored);
            std::filesystem::remove(mFolder / "replace_blocker_probe", ignored);
        }
    }

    void check_step_stays(headless_editor &editor, std::string_view command) {
        const editor::undo_stack &stack = editor.context().undo();
        const usize entries = stack.size();
        const usize cursor = stack.cursor();
        const bool wasDirty = editor.context().scene_dirty();

        const editor::protocol_response refused = editor.send(command);

        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == editor::protocol_error_code::IO_ERROR);
        CHECK_MESSAGE(refused.errorMessage.find("again to skip") != std::string::npos, refused.errorMessage);
        CHECK(refused.errorDetails.root()["willSkip"].as_bool());
        CHECK(stack.size() == entries);
        CHECK(stack.cursor() == cursor);
        CHECK(editor.context().scene_dirty() == wasDirty);
    }

    void write_project(const std::filesystem::path &directory, std::string_view name, std::string_view extraMembers) {
        std::error_code ignored = {};
        const std::filesystem::path root = testing::extended_length_path(directory);
        std::filesystem::create_directories(root / "assets", ignored);
        std::string text = std::format(
          "{{\n  \"schema_version\": 1,\n  \"name\": \"{}\",\n  \"assets_root\": \"assets\"",
          name
        );
        if (!extraMembers.empty()) {
            text += ",\n  ";
            text += extraMembers;
        }
        text += "\n}\n";
        std::ofstream stream(root / "project.cnjr", std::ios::binary | std::ios::trunc);
        REQUIRE(stream.is_open());
        stream << text;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // scratch_editor_options

    editor::editor_options scratch_editor_options(const std::filesystem::path &userConfigDirectory) {
        editor::editor_options options = {};
        options.headless = true;
        options.aiPort = u16{0};
        options.engineArguments = {"--log-level", "warn"};
        // Never the real user configuration folder: the editor reads its settings from there and records the
        // projects it opens in it.
        options.userConfigDirectory = userConfigDirectory;
        return options;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // headless_editor

    headless_editor::headless_editor(const headless_editor_options &options) {
        editor::editor_options editorOptions = scratch_editor_options(mUserConfig.path());
        editorOptions.noScripting = !options.scripting;
        editorOptions.dotnetHost = options.dotnetHost;
        editorOptions.offscreen = options.offscreen;
        editorOptions.timeoutSeconds = 30.0;
        // The test's own engine arguments first: the log level after them still applies.
        editorOptions.engineArguments.insert(
          editorOptions.engineArguments.begin(),
          options.engineArguments.begin(),
          options.engineArguments.end()
        );
        if (options.recordRecentProjects) {
            editorOptions.recordRecentProjects = true;
        }
        if (options.compileScripts) {
            editorOptions.compileScripts = true;
        }
        if (!options.userSettingsJson.empty()) {
            CONJURE_REQUIRE_OK(mUserConfig.write_text("editor_settings.json", options.userSettingsJson));
        }
        if (options.withProject) {
            if (options.projectFolder) {
                mProjectDirectory = options.projectFolder(mDirectory);
            }
            write_project_file(mProjectDirectory, options);
            if (options.beforeStart) {
                options.beforeStart(mProjectDirectory);
            }
            editorOptions.projectPath = mProjectDirectory;
            // The scratch project is the test's own: answered for this editor only, as --trust-project does. No
            // trust store is named, so nothing a case trusts is remembered anywhere (04_editor.md D27).
            editorOptions.trustProject = !options.safeMode;
            editorOptions.safeMode = options.safeMode;
        }
        const core::result<void> initialised = mApplication.initialise(editorOptions, {});
        REQUIRE_MESSAGE(initialised.has_value(), testing::describe_error(initialised));
        mInitialised = true;
        mClientId = context().events().register_client([this](const editor::protocol_event &event) {
            mEvents.push_back(event);
        });
        context().register_response_sink(mClientId, [this](const editor::protocol_response &response) {
            mCaptured = response;
        });
        context().set_dotnet_executable(missing_dotnet_executable());
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (options.testScripts) {
            scripting::script_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(context().scripting());
            runtime.set_load_check({});
            CONJURE_REQUIRE_OK(runtime.load_game_assembly(test_scripts_assembly()));
        }
#endif
        if (options.withProject && options.withScene) {
            (void) ok("scene.new", core::json::object({{"name", "test_scene"}, {"path", "scenes/test.scene.json"}}));
            clear_events();
        }
    }

    headless_editor::~headless_editor() {
        if (mInitialised) {
            context().unregister_response_sink(mClientId);
            context().events().unregister_client(mClientId);
        }
        mApplication.shutdown();
    }

    editor::protocol_response headless_editor::send(std::string_view command, core::json::document args) {
        editor::protocol_request request = {};
        request.id = editor::make_id(mNextId++);
        request.command = std::string(command);
        request.args = std::move(args);
        request.clientId = mClientId;
        mCaptured.reset();
        std::optional<editor::protocol_response> response = context().dispatcher().dispatch(request);
        if (response.has_value()) {
            return *response;
        }
        // An asynchronous reply arrives through the sink some frames later. Frames are pumped until it does, paced
        // like every wait on work on other threads (code sweep FT2): the reply waits on job-system workers (a
        // prefab load, a screenshot write) or a process (script.compile runs dotnet). The dispatcher's own timeout
        // runs on the application clock, which is wall time (the headless forced 1/60 s delta shapes each frame's
        // delta, not the clock), and answers every pending request with TIMEOUT, so a reply always arrives in a
        // well-behaved editor; the deadline is a fallback for a dispatcher that never answers and gives up after
        // twice the dispatcher's timeout. It is wall time on core::default_clock, not read through the engine: a
        // project.open applied in one of these frames replaces the engine and the clock it owns. There is no frame
        // cap: a Development build pumps an allocation-free headless frame in microseconds, so 100,000 frames passed
        // before dotnet could answer (performance round).
        // A request the dispatcher never times out (project.export) has no such fallback: the case's own timeout bounds
        // it, as it did while the export ran inside its handler.
        const f64 pumpLimit = mApplication.options().timeoutSeconds * 2.0 + 5.0;
        bool answered = false;
        do {
            answered = step_until(
              [this]() {
                  const core::result<void> stepped = mApplication.pump_frame();
                  REQUIRE_MESSAGE(stepped.has_value(), testing::describe_error(stepped));
              },
              [this]() { return mCaptured.has_value(); },
              pumpLimit
            );
        } while (!answered && context().dispatcher().has_request_without_timeout(mClientId));
        REQUIRE_MESSAGE(answered, std::format("'{}' never answered", command));
        editor::protocol_response captured = *mCaptured;
        mCaptured.reset();
        return captured;
    }

    core::json::document headless_editor::ok(std::string_view command, core::json::document args) {
        const editor::protocol_response response = send(command, std::move(args));
        REQUIRE_MESSAGE(
          response.ok,
          std::format("'{}' failed: {} {}", command, editor::to_string(response.errorCode), response.errorMessage)
        );
        return response.result;
    }

    editor::protocol_error_code headless_editor::fail(std::string_view command, core::json::document args) {
        const editor::protocol_response response = send(command, std::move(args));
        REQUIRE_MESSAGE(!response.ok, std::format("'{}' succeeded but was expected to fail", command));
        return response.errorCode;
    }

    void headless_editor::trust_project(const std::filesystem::path &root) {
        const core::result<editor::trust_state> trusted = mApplication.trust().trust(root, false, "test");
        REQUIRE_MESSAGE(trusted.has_value(), testing::describe_error(trusted));
    }

    void headless_editor::pump(u32 frames) {
        for (u32 frame = 0; frame < frames; ++frame) {
            const core::result<void> stepped = mApplication.pump_frame();
            REQUIRE_MESSAGE(stepped.has_value(), testing::describe_error(stepped));
        }
    }

    bool headless_editor::saw_event(std::string_view name) const {
        return std::any_of(mEvents.begin(), mEvents.end(), [name](const editor::protocol_event &event) {
            return event.name == name;
        });
    }

    std::vector<editor::protocol_event> headless_editor::warnings(std::string_view code) const {
        std::vector<editor::protocol_event> found = {};
        for (const editor::protocol_event &event : mEvents) {
            if (event.name == "warning" && event.data.root()["code"].as_string("") == code) {
                found.push_back(event);
            }
        }
        return found;
    }

    void headless_editor::clear_events() {
        mEvents.clear();
    }

    u64 headless_editor::world_hash() {
        return core::hash::fnv1a64(std::string_view(serialised_scene()));
    }

    std::string headless_editor::serialised_scene() {
        core::json::writer out = {};
        const core::result<void> saved = scene::scene_serializer::save_scene(scene(), out);
        REQUIRE_MESSAGE(saved.has_value(), testing::describe_error(saved));
        return out.finish();
    }

    std::string headless_editor::create_entity(std::string_view name, std::string_view parentGuid) {
        core::json::document args = core::json::object({{"name", name}});
        if (!parentGuid.empty()) {
            args.set("parent", parentGuid);
        }
        const core::json::document result = ok("entity.create", std::move(args));
        return std::string(result.root()["guid"].as_string());
    }

    void stage_asset_load(headless_editor &editor) {
        core::jobs::job_system &jobs = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().jobs);
        assets::asset_manager &manager = CONJURE_REQUIRE_NOT_NULL(editor.context().assets());
        REQUIRE(jobs.worker_count() == 1);
        jobs.wait_idle();

        // update() dispatches and drains in one call. Park the only worker until the drain has finished,
        // then let the load finish without another update. Release the worker even if the case fails.
        struct release_worker {
            core::jobs::job_system &jobs;
            std::atomic<bool> &release;

            ~release_worker() {
                release.store(true);
                jobs.wait_idle();
            }
        };
        std::atomic<bool> parked = false;
        std::atomic<bool> release = false;
        std::atomic<bool> resumed = false;
        {
            const release_worker guard{jobs, release};
            (void) jobs.schedule([&] {
                parked.store(true);
                resumed.store(testing::spin_until_polls([&] { return release.load(); }));
            });
            REQUIRE(testing::spin_until_polls([&] { return parked.load(); }));
            manager.update();
        }
        REQUIRE(resumed.load());
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Paced waits

    bool step_until(
      const std::function<void()> &step,
      const std::function<bool()> &done,
      f64 timeoutSeconds,
      core::clock &clock
    ) {
        REQUIRE_MESSAGE(static_cast<bool>(step), "step_until: no step to run");
        REQUIRE_MESSAGE(static_cast<bool>(done), "step_until: no condition to wait for");
        const bool validTimeout = std::isfinite(timeoutSeconds) && timeoutSeconds >= 0.0;
        REQUIRE_MESSAGE(
          validTimeout,
          std::format("step_until: the timeout must be finite and non-negative seconds, not {}", timeoutSeconds)
        );
        // The deadline is time on 'clock', wall time unless a case injects another clock, and never a frame count
        // (code sweep FT2): the work waited for runs on other threads, and only wall time says how long it may take
        // on a loaded machine. It counts from the call, before the first question. The pause between frames is real
        // time whatever the clock, the time a real frame loop leaves the workers; it comes only before a next frame,
        // never after the frame that met the condition.
        const f64 deadline = clock.now_seconds() + timeoutSeconds;
        if (done()) {
            return true;
        }
        const std::chrono::duration<f64> pause(PACED_WAIT_PAUSE_SECONDS);
        while (true) {
            step();
            if (done()) {
                return true;
            }
            if (clock.now_seconds() >= deadline) {
                return false;
            }
            std::this_thread::sleep_for(pause);
        }
    }

    bool pump_until(
      headless_editor &editor,
      const std::function<bool()> &done,
      f64 timeoutSeconds,
      core::clock &clock
    ) {
        return step_until([&editor]() { editor.pump(1); }, done, timeoutSeconds, clock);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // release_probe_task

    release_probe_task::release_probe_task(int *releases, bool *assetsAlive) :
        mReleases(releases),
        mAssetsAlive(assetsAlive) {}

    release_probe_task::~release_probe_task() = default;

    bool release_probe_task::tick(editor::editor_context &context) {
        (void) context;
        return false;
    }

    void release_probe_task::release_engine(editor::editor_context &context) {
        ++*mReleases;
        *mAssetsAlive = context.assets() != nullptr && !context.assets()->is_shut_down();
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // parked_client

    parked_client::parked_client(headless_editor &editor) :
        mEditor(&editor) {
        mClientId = editor.context().events().register_client([this](const editor::protocol_event &event) {
            mEvents.push_back(event);
        });
        editor.context().register_response_sink(mClientId, [this](const editor::protocol_response &response) {
            mReply = response;
        });
    }

    parked_client::~parked_client() {
        mEditor->context().unregister_response_sink(mClientId);
        mEditor->context().events().unregister_client(mClientId);
    }

    std::optional<editor::protocol_response> parked_client::dispatch(
      std::string_view command,
      core::json::document args
    ) {
        editor::protocol_request request = {};
        request.id = editor::make_id(mNextId++);
        request.command = std::string(command);
        request.args = std::move(args);
        request.clientId = mClientId;
        mReply.reset();
        return mEditor->context().dispatcher().dispatch(request);
    }

    editor::protocol_response parked_client::wait(f64 timeoutSeconds) {
        const bool replied = pump_until(*mEditor, [this]() { return mReply.has_value(); }, timeoutSeconds);
        REQUIRE_MESSAGE(replied, std::format("no reply within {} s", timeoutSeconds));
        return *mReply;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // loopback_session

    loopback_session::loopback_session(headless_editor &editor) :
        mEditor(&editor) {
        std::unique_ptr<editor::loopback_transport> transport = std::make_unique<editor::loopback_transport>();
        mClient = transport->connect();
        const core::result<void> added = editor.application().server().add_transport(std::move(transport));
        REQUIRE_MESSAGE(added.has_value(), testing::describe_error(added));
        editor.pump(1);
        REQUIRE(mClient.is_connected());
    }

    editor::protocol_response loopback_session::request(std::string_view command, core::json::document args) {
        editor::protocol_request request = {};
        request.id = editor::make_id(mNextId++);
        request.command = std::string(command);
        request.args = std::move(args);
        return send_line(serialise(request), request.id.root().as_i64());
    }

    editor::protocol_response loopback_session::send_line(const std::string &line, i64 expectedId) {
        mClient.send(line);
        std::optional<editor::protocol_response> answer = std::nullopt;
        const auto answered = [this, expectedId, &answer]() {
            for (std::string &received : mClient.receive_all()) {
                const core::result<editor::protocol_event> event = editor::parse_event(received);
                if (event.has_value()) {
                    mEvents.push_back(event.value());
                    continue;
                }
                core::result<editor::protocol_response> response = editor::parse_response(received);
                REQUIRE_MESSAGE(response.has_value(), received);
                if (response.value().id.root().as_i64(-1) == expectedId) {
                    answer = std::move(response).value();
                    return true;
                }
            }
            return false;
        };
        if (!pump_until(*mEditor, answered)) {
            FAIL("no response to " << line);
            return {};
        }
        return std::move(answer).value();
    }

    core::json::document loopback_session::ok(std::string_view command, core::json::document args) {
        const editor::protocol_response response = request(command, std::move(args));
        REQUIRE_MESSAGE(
          response.ok,
          std::format("{}: {} {}", command, to_string(response.errorCode), response.errorMessage)
        );
        return response.result;
    }

    usize loopback_session::count_events(std::string_view name) const {
        usize count = 0;
        for (const editor::protocol_event &event : mEvents) {
            count += event.name == name ? 1u : 0u;
        }
        return count;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Snapshots

    std::map<std::string, std::string> project_file_snapshot(const std::filesystem::path &projectRoot) {
        std::map<std::string, std::string> files = {};
        std::error_code error = {};
        if (!std::filesystem::is_directory(projectRoot, error)) {
            return files;
        }
        std::filesystem::recursive_directory_iterator iterator(projectRoot, error);
        const std::filesystem::recursive_directory_iterator end = {};
        while (!error && iterator != end) {
            const std::filesystem::directory_entry &entry = *iterator;
            const std::filesystem::path relative = entry.path().lexically_relative(projectRoot);
            std::error_code ignored = {};
            // .conjure/ holds the cache, ai_port, ai_token and editor_layout.ini: volatile by design
            // (04_editor.md 3.14).
            if (iterator.depth() == 0 && entry.is_directory(ignored) && relative == ".conjure") {
                iterator.disable_recursion_pending();
            } else if (entry.is_regular_file(ignored)) {
                std::ifstream input(entry.path(), std::ios::binary);
                std::stringstream buffer = {};
                buffer << input.rdbuf();
                std::string content = buffer.str();
                const std::string key = relative.generic_string();
                if (key == "project.cnjr") {
                    // The helper writes its own project.json text and project::save writes another spelling of
                    // the same settings: compare them by meaning.
                    const core::result<engine::project> parsed = engine::project::parse(content, projectRoot);
                    if (parsed.has_value()) {
                        content = parsed.value().to_json().to_string(true);
                    }
                }
                files[key] = std::move(content);
            }
            iterator.increment(error);
        }
        REQUIRE_MESSAGE(!error, std::format("cannot list '{}': {}", projectRoot.generic_string(), error.message()));
        return files;
    }

    editor_snapshot capture_snapshot(headless_editor &editor) {
        editor_snapshot snapshot = {};
        snapshot.scene = editor.serialised_scene();
        snapshot.files = project_file_snapshot(editor.project_directory());
        return snapshot;
    }

    std::string describe_difference(const editor_snapshot &before, const editor_snapshot &after) {
        if (before.scene != after.scene) {
            usize index = 0;
            while (
              index < before.scene.size() && index < after.scene.size() && before.scene[index] == after.scene[index]
            ) {
                ++index;
            }
            const usize start = index > 40 ? index - 40 : 0;
            return std::format(
              "scene text differs at byte {}: '{}' vs '{}'",
              index,
              before.scene.substr(start, 160),
              after.scene.substr(start, 160)
            );
        }
        for (const auto &[path, content] : before.files) {
            const auto found = after.files.find(path);
            if (found == after.files.end()) {
                return std::format("file '{}' disappeared", path);
            }
            if (found->second != content) {
                return std::format("file '{}' changed ({} -> {} bytes)", path, content.size(), found->second.size());
            }
        }
        for (const auto &[path, content] : after.files) {
            if (!before.files.contains(path)) {
                return std::format("file '{}' appeared", path);
            }
        }
        return "no difference";
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Fixtures

    std::filesystem::path fixture_directory() {
        return std::filesystem::path(CONJURE_EDITOR_TEST_DATA_DIR) / "commands";
    }

    std::vector<command_fixture> load_command_fixtures() {
        std::vector<command_fixture> fixtures = {};
        std::error_code ignored = {};
        const std::filesystem::path directory = fixture_directory();
        REQUIRE_MESSAGE(std::filesystem::is_directory(directory, ignored), directory.generic_string());
        for (const std::filesystem::directory_entry &entry : std::filesystem::directory_iterator(directory, ignored)) {
            if (!entry.is_regular_file(ignored) || entry.path().extension() != ".json") {
                continue;
            }
            std::string name = entry.path().stem().generic_string();
            core::result<core::json::document> parsed = core::json::document::parse(read_text_file(entry.path()));
            REQUIRE_MESSAGE(parsed.has_value(), std::format("{}: {}", name, testing::describe_error(parsed)));
            if (!parsed.value().root().is_object()) {
                // Command files (JSON arrays such as build_grid_sweeper.json) share the directory.
                continue;
            }
            fixtures.push_back({std::move(name), entry.path(), std::move(parsed).value()});
        }
        std::sort(fixtures.begin(), fixtures.end(), [](const command_fixture &left, const command_fixture &right) {
            return left.name < right.name;
        });
        return fixtures;
    }

    bool json_contains(const core::json::value &actual, const core::json::value &expected) {
        if (expected.as_string() == "@any") {
            return true;
        }
        if (expected.is_array() && expected.size() > 0 && expected[0].as_string() == "@contains") {
            if (!actual.is_array()) {
                return false;
            }
            for (usize index = 1; index < expected.size(); ++index) {
                bool found = false;
                for (const core::json::value element : actual) {
                    if (json_contains(element, expected[index])) {
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    return false;
                }
            }
            return true;
        }
        if (expected.is_object()) {
            if (!actual.is_object()) {
                return false;
            }
            for (const core::json::member entry : expected.members()) {
                if (!actual.contains(entry.key)) {
                    return false;
                }
                if (!json_contains(actual[entry.key], entry.item)) {
                    return false;
                }
            }
            return true;
        }
        if (expected.is_array()) {
            if (!actual.is_array() || actual.size() != expected.size()) {
                return false;
            }
            for (usize index = 0; index < expected.size(); ++index) {
                if (!json_contains(actual[index], expected[index])) {
                    return false;
                }
            }
            return true;
        }
        if (expected.is_number() && actual.is_number()) {
            return std::abs(expected.as_f64() - actual.as_f64()) <= 1.0e-5 * std::max(1.0, std::abs(expected.as_f64()));
        }
        return actual == expected;
    }

    std::filesystem::path test_scene_file(const headless_editor &editor) {
        return editor.project_directory() / "assets" / "scenes" / "test.scene.json";
    }

    core::json::document own_entities(const core::json::value &fileRoot) {
        const core::json::value older = fileRoot["archive"]["entities"];
        if (older.is_valid()) {
            return core::json::document::from_value(older);
        }
        core::json::document all = core::json::document::array();
        for (const core::json::value entity : fileRoot["entities"]) {
            core::json::document components = core::json::document::from_value(entity["components"]);
            core::json::document guid = core::json::document::object();
            guid.set("value", entity["guid"].as_string());
            components.set("conjure.scene.guid", guid);
            core::json::document item = core::json::document::object();
            item.set("components", components);
            all.push_back(item);
        }
        return all;
    }

    std::string components_pointer(const core::json::value &fileRoot, usize index) {
        return std::format(
          "{}/entities/{}/components/", fileRoot["archive"].is_valid() ? "/archive" : "", index
        );
    }

    std::optional<usize> own_entity_named_by(const core::json::value &fileRoot, u64 field) {
        const ecs::entity link = ecs::entity::from_u64(field);
        if (!link.is_archive_local()) {
            return std::nullopt;
        }
        const core::json::value older = fileRoot["archive"]["entities"];
        if (older.is_valid()) {
            return link.index < older.size() ? std::optional<usize>(link.index) : std::nullopt;
        }
        const core::json::value part = fileRoot["references"][std::to_string(link.index)];
        if (!part.is_array() || part.size() != 1) {
            return std::nullopt;
        }
        usize place = 0;
        for (const core::json::value entity : fileRoot["entities"]) {
            if (entity["guid"].as_string() == part[0].as_string()) {
                return place;
            }
            ++place;
        }
        return std::nullopt;
    }

    std::vector<core::json::document> read_json_lines(const std::filesystem::path &path) {
        std::vector<core::json::document> documents = {};
        for (const std::string &line : non_empty_lines(read_text_file(path))) {
            core::result<core::json::document> document = core::json::document::parse(line);
            REQUIRE_MESSAGE(document.has_value(), line);
            documents.push_back(std::move(document).value());
        }
        return documents;
    }

    std::vector<std::string> non_empty_lines(std::string_view text) {
        std::vector<std::string> lines = {};
        for (const std::string_view line : core::str::split_lines(text)) {
            if (!line.empty()) {
                lines.emplace_back(line);
            }
        }
        return lines;
    }

    core::json::document script_write_args(std::string_view path, std::string_view source) {
        return core::json::object({{"path", path}, {"source", source}});
    }

    std::string read_text_file(const std::filesystem::path &path) {
        std::ifstream input(testing::extended_length_path(path), std::ios::binary);
        REQUIRE_MESSAGE(input.is_open(), path.generic_string());
        std::stringstream buffer = {};
        buffer << input.rdbuf();
        return buffer.str();
    }

    void send_all(const editor::net::socket_handle &socket, std::string_view text, f64 timeoutSeconds) {
        // The socket takes no more bytes while the peer's receive buffer is full, until the peer reads: the wait is
        // bounded by time, not by attempts (code sweep FT2).
        usize offset = 0;
        const bool sentAll = step_until(
          [&socket, text, &offset]() {
              usize sent = 0;
              const std::span<const std::byte> bytes(
                reinterpret_cast<const std::byte *>(text.data()) + offset,
                text.size() - offset
              );
              const editor::net::io_status status = editor::net::send(socket, bytes, sent);
              REQUIRE(status != editor::net::io_status::FAILED);
              REQUIRE(status != editor::net::io_status::CLOSED);
              offset += sent;
          },
          [text, &offset]() { return offset == text.size(); },
          timeoutSeconds
        );
        REQUIRE_MESSAGE(
          sentAll,
          std::format("the socket took {} of {} bytes within {} s", offset, text.size(), timeoutSeconds)
        );
    }

    received_bytes receive_available(const editor::net::socket_handle &socket) {
        received_bytes received = {};
        std::array<std::byte, 4096> buffer = {};
        while (true) {
            usize count = 0;
            const editor::net::io_status status = editor::net::receive(socket, buffer, count);
            if (status == editor::net::io_status::OK) {
                received.text.append(reinterpret_cast<const char *>(buffer.data()), count);
                continue;
            }
            received.closed = status == editor::net::io_status::CLOSED || status == editor::net::io_status::FAILED;
            return received;
        }
    }

    std::string receive_some(const editor::net::socket_handle &socket, usize atLeast, f64 timeoutSeconds) {
        // The bytes cross the operating system's socket layer: the wait is bounded by time, not by attempts (code
        // sweep FT2). Its outcome is in what it returns, which the caller checks.
        std::string received = {};
        bool closed = false;
        (void) step_until(
          [&socket, &received, &closed]() {
              received_bytes taken = receive_available(socket);
              received += taken.text;
              closed = taken.closed;
          },
          [&received, &closed, atLeast]() { return closed || received.size() >= atLeast; },
          timeoutSeconds
        );
        return received;
    }

    std::string expand_project(std::string_view text, const std::filesystem::path &projectRoot) {
        return core::str::replace_all(text, editor::headless_runner::PROJECT_PLACEHOLDER, projectRoot.generic_string());
    }

    bool dotnet_available() {
        static const bool available = []() {
            core::process_desc desc = {};
            desc.executable = "dotnet";
            desc.arguments = {"--version"};
            desc.timeoutSeconds = 30.0;
            const core::result<core::process_result> run = core::process::run(desc);
            return run.has_value() && run.value().exitCode == 0 && !run.value().timedOut;
        }();
        return available;
    }

    std::string missing_dotnet_executable() {
        return "conjure-editor-tests-no-dotnet-here";
    }

    void use_fake_dotnet(headless_editor &editor, const testing::temp_directory &tools, std::string_view replay) {
        const core::result<std::filesystem::path> fake = testing::replaying_copy(
          tools,
          std::filesystem::path(CONJURE_EDITOR_TEST_PROCESS_CHILD),
          "fake_dotnet",
          replay
        );
        CONJURE_REQUIRE_OK(fake);
        const std::u8string text = fake.value().u8string();
        editor.context().set_dotnet_executable(std::string(text.begin(), text.end()));
    }

    void use_building_dotnet(headless_editor &editor, const testing::temp_directory &tools) {
        // Its working directory is the project's folder.
        use_fake_dotnet(
          editor,
          tools,
          std::format("when build copy {} .conjure/scripts/compiled.txt\necho 10.0.100\n", BUILD_LIST_FILE_NAME)
        );
    }

    void write_build_list(headless_editor &editor, std::vector<std::filesystem::path> scripts) {
        if (scripts.empty()) {
            core::result<std::vector<std::filesystem::path>> found =
              engine::find_scripts(editor.project_directory() / "assets");
            CONJURE_REQUIRE_OK(found);
            scripts = std::move(found).value();
        }
        std::ofstream list(editor.project_directory() / BUILD_LIST_FILE_NAME, std::ios::binary | std::ios::trunc);
        REQUIRE(list.is_open());
        for (const std::filesystem::path &script : scripts) {
            const std::u8string text = script.generic_u8string();
            list << "script " << std::string(text.begin(), text.end()) << '\n';
        }
    }

    void write_file_with_folders(const std::filesystem::path &file, std::string_view text) {
        std::error_code error = {};
        std::filesystem::create_directories(file.parent_path(), error);
        REQUIRE_MESSAGE(!error, file.string() << ": " << error.message());
        std::ofstream output(file, std::ios::binary | std::ios::trunc);
        REQUIRE_MESSAGE(output.is_open(), file.string());
        output << text;
    }

    void write_script_build(
      const std::filesystem::path &project,
      std::string_view classes,
      std::string_view configuration,
      const std::filesystem::path &copyOf
    ) {
        const std::filesystem::path assembly = engine::built_game_assembly(project, configuration);
        write_file_with_folders(assembly, std::format("the {} build", configuration));
        if (!copyOf.empty()) {
            std::error_code error = {};
            std::filesystem::copy_file(copyOf, assembly, std::filesystem::copy_options::overwrite_existing, error);
            REQUIRE_MESSAGE(!error, copyOf.string() << ": " << error.message());
        }
        if (!classes.empty()) {
            write_file_with_folders(assembly.parent_path() / "Game.classes.json", classes);
        }
        const core::result<std::vector<std::filesystem::path>> scripts = engine::find_scripts(project / "assets");
        CONJURE_REQUIRE_OK(scripts);
        const std::vector<std::filesystem::path> projectFiles = engine::find_script_project_files(project);
        core::result<std::vector<engine::script_build_input>> hashed =
          engine::hash_script_build_inputs(scripts.value());
        CONJURE_REQUIRE_OK(hashed);
        engine::script_build_inputs inputs = {};
        inputs.scripts = std::move(hashed).value();
        hashed = engine::hash_script_build_inputs(projectFiles);
        CONJURE_REQUIRE_OK(hashed);
        inputs.projectFiles = std::move(hashed).value();
        CONJURE_REQUIRE_OK(engine::write_script_build_note(project, assembly, inputs));
    }

    std::filesystem::path managed_directory() {
        return std::filesystem::path(CONJURE_EDITOR_TEST_MANAGED_DIR);
    }

    std::filesystem::path managed_export_directory() {
        return std::filesystem::path(CONJURE_EDITOR_TEST_MANAGED_EXPORT_DIR);
    }

    std::filesystem::path install_managed_export(const std::filesystem::path &editorDirectory) {
        const std::filesystem::path source = managed_export_directory();
        REQUIRE_MESSAGE(!source.empty(), "this build published no export-flavoured SDK");
        const std::filesystem::path installed = editorDirectory / "managed";
        std::error_code error = {};
        std::filesystem::create_directories(editorDirectory, error);
        REQUIRE_MESSAGE(!error, "creating the stand-in editor folder: " << error.message());
        std::filesystem::copy(source, installed, std::filesystem::copy_options::recursive, error);
        REQUIRE_MESSAGE(!error, "copying the export-flavoured SDK: " << error.message());
        return installed;
    }

    std::filesystem::path test_scripts_assembly() {
        const std::filesystem::path root(CONJURE_EDITOR_TEST_SCRIPTS_DIR);
        if (root.empty()) {
            return {};
        }
        return root / "v1" / "Conjure.TestScripts.dll";
    }

    headless_editor_options dotnet_test_scripts_options() {
        headless_editor_options options = {};
        options.dotnetHost = true;
        options.testScripts = true;
        return options;
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    headless_editor_options offscreen_options(std::string_view extraProjectJson) {
        headless_editor_options options = {};
        options.offscreen = true;
        options.extraProjectJson = std::string(extraProjectJson);
        return options;
    }

    i64 rendered_msaa_sample_count(headless_editor &editor, conjure::editor::scene_view &view) {
        view.submit(conjure::editor::make_editor_camera_view(conjure::editor::editor_camera{}, view.target(), true));
        editor.pump(1);
        const core::json::document stats = editor.ok("profiler.frame_stats");
        const core::json::value counters = stats.root()["renderer"];
        REQUIRE(counters.is_object());
        REQUIRE(counters["viewsRendered"].as_i64(-1) >= 1);
        return counters["msaaSampleCount"].as_i64(-1);
    }

    const renderer::render_settings &live_render_defaults(headless_editor &editor) {
        const renderer::render_defaults *defaults = editor.context().engine_context().renderDefaults;
        REQUIRE(defaults != nullptr);
        return defaults->get();
    }

    core::json::document rendering_on_disk(headless_editor &editor) {
        core::result<core::json::document> file =
          core::json::document::parse_file(editor.project_directory() / "project.cnjr");
        REQUIRE_MESSAGE(file.has_value(), testing::describe_error(file));
        return core::json::document::from_value(file.value().root()["rendering"]);
    }

    unpublished_defaults::unpublished_defaults(renderer::render_defaults *&published) noexcept
        : mPublished(published), mSaved(published) {
        mPublished = nullptr;
    }

    unpublished_defaults::~unpublished_defaults() {
        mPublished = mSaved;
    }
#endif

    std::vector<std::byte> tiny_png_bytes() {
        core::image image(2, 2);
        image.set_pixel(0, 0, core::rgba8{255, 0, 0, 255});
        image.set_pixel(1, 0, core::rgba8{0, 255, 0, 255});
        image.set_pixel(0, 1, core::rgba8{0, 0, 255, 255});
        image.set_pixel(1, 1, core::rgba8{255, 255, 255, 255});
        core::result<std::vector<std::byte>> encoded = image.encode_png();
        REQUIRE_MESSAGE(encoded.has_value(), testing::describe_error(encoded));
        return std::move(encoded).value();
    }

    std::string tiny_png_base64() {
        static constexpr std::string_view ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const std::vector<std::byte> bytes = tiny_png_bytes();
        std::string encoded = {};
        usize index = 0;
        while (index < bytes.size()) {
            u32 triple = static_cast<u32>(bytes[index]) << 16;
            const usize rest = bytes.size() - index;
            if (rest > 1) {
                triple |= static_cast<u32>(bytes[index + 1]) << 8;
            }
            if (rest > 2) {
                triple |= static_cast<u32>(bytes[index + 2]);
            }
            encoded.push_back(ALPHABET[(triple >> 18) & 63]);
            encoded.push_back(ALPHABET[(triple >> 12) & 63]);
            encoded.push_back(rest > 1 ? ALPHABET[(triple >> 6) & 63] : '=');
            encoded.push_back(rest > 2 ? ALPHABET[triple & 63] : '=');
            index += 3;
        }
        return encoded;
    }

    std::filesystem::path write_tiny_png(const std::filesystem::path &path) {
        std::error_code ignored = {};
        std::filesystem::create_directories(path.parent_path(), ignored);
        const std::vector<std::byte> bytes = tiny_png_bytes();
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        REQUIRE_MESSAGE(output.is_open(), path.generic_string());
        output.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return path;
    }

    void write_large_png(const std::filesystem::path &path) {
        std::error_code error = {};
        std::filesystem::resize_file(write_tiny_png(path), editor::background_imports::LARGE_SOURCE_BYTES, error);
        REQUIRE_FALSE(error);
    }

    f64 busy_clock::now_seconds() const noexcept {
        mNowSeconds += mStepSeconds;
        return mNowSeconds;
    }

    void busy_clock::sleep_until(f64 seconds) {
        mNowSeconds = seconds;
    }

    headless_editor_options one_worker_options() {
        headless_editor_options options = {};
        options.engineArguments = {"--jobs", "1"};
        return options;
    }

    void put_off_pictures(headless_editor &editor, usize count) {
        for (usize index = 0; index < count; ++index) {
            (void) write_tiny_png(editor.project_directory() / "assets" / std::format("picture_{}.png", index));
        }
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CONJURE_REQUIRE_OK(database.scan());
        database.defer_stale_imports();
    }

    std::filesystem::path write_silent_wav(const std::filesystem::path &path, f64 seconds) {
        constexpr u32 SAMPLE_RATE = 8000;
        const u32 dataBytes = static_cast<u32>(seconds * SAMPLE_RATE) * 2;
        std::string bytes = {};
        const auto append = [&bytes](u32 value, int count) {
            for (int index = 0; index < count; ++index) {
                bytes.push_back(static_cast<char>((value >> (index * 8)) & 0xffu));
            }
        };
        bytes += "RIFF";
        append(36 + dataBytes, 4);
        bytes += "WAVEfmt ";
        append(16, 4);
        append(1, 2);                   // PCM
        append(1, 2);                   // one channel
        append(SAMPLE_RATE, 4);
        append(SAMPLE_RATE * 2, 4);     // bytes a second
        append(2, 2);                   // bytes a frame
        append(16, 2);                  // bits a sample
        bytes += "data";
        append(dataBytes, 4);
        bytes.append(dataBytes, '\0');
        std::error_code ignored = {};
        std::filesystem::create_directories(path.parent_path(), ignored);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        REQUIRE_MESSAGE(output.is_open(), path.generic_string());
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return path;
    }
}
