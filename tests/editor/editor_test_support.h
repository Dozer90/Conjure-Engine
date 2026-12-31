#pragma once

#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/clock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/protocol/loopback_transport.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/scene/scene.h"

#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Shared fixtures of the editor tests (docs/design/04_editor.md 10, 08_testing.md 6.3): a headless editor over a
// scratch project (null platform, rhi and audio, scripting on the null host), request helpers that pump frames
// until an asynchronous reply arrives, a paced wait for work on other threads bounded by wall time instead of a
// frame count, a second in-process client that leaves a request parked, a protocol client of that editor on a
// loopback transport, state snapshots for the inverse round trips of the command catalogue, the fixture file format
// of tests/editor/data/commands/, the LOOPBACK_TCP precondition probe, the helpers that move bytes over a test's
// loopback socket, a fake dotnet without an SDK and a scope that lets INFO log lines through.

namespace conjure::editor::net {
    class socket_handle;
}

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
namespace conjure::editor {
    class scene_view;
}

namespace conjure::renderer {
    class render_defaults;
    struct render_settings;
}
#endif

namespace editor_test {

    struct headless_editor_options {
        bool withProject = true;                        // write and open a scratch project
        bool withScene = true;                          // scene.new after start (needs a project)
        bool scripting = true;                          // the null-host script runtime
        bool dotnetHost = false;                        // --dotnet: the real .NET host (DOTNET_RUNTIME cases)
        // --offscreen: a renderer without a window, on the null device unless --software-adapter is given
        // (engine_config::validate)
        bool offscreen = false;
        bool recordRecentProjects = false;              // record opened projects as a windowed editor does
        // Compile changed scripts and hold Play back for them as a windowed editor does, on the null host as well
        // (editor_options::compileScripts)
        bool compileScripts = false;
        bool safeMode = false;                          // --safe-mode: the project stays without an answer
        // Load Conjure.TestScripts.dll before the scene, with the runtime's load check taken off: it is no build of the
        // scratch project's own scripts
        bool testScripts = false;
        std::string projectName = "editor_test";
        std::string extraProjectJson = "";              // extra members of project.json
        std::string userSettingsJson = "";              // editor_settings.json written before the start ("" = none)
        std::vector<std::string> engineArguments = {};  // forwarded to the engine
        // Called with the project folder after project.json is written and before the start, so a case can add the
        // files its project already holds when the editor opens it (needs a project)
        std::function<void(const std::filesystem::path &)> beforeStart = {};
        // Returns the folder of the scratch project inside the temp directory it is given (temp_directory::deep(), for
        // one); without it the project lies in the temp directory itself
        std::function<std::filesystem::path(const conjure::testing::temp_directory &)> projectFolder = {};
    };

    /// <summary>
    /// The options of a headless editor without a protocol server that logs warnings and above, whose --user-config is
    /// 'userConfigDirectory' (a scratch folder of the test), so the editor never reads or writes the user's real
    /// settings. Every test that starts an editor_application from options of its own begins with these.
    /// </summary>
    [[nodiscard]] conjure::editor::editor_options scratch_editor_options(
      const std::filesystem::path &userConfigDirectory
    );

    /// <summary>
    /// A fully initialised editor_application in headless mode with no protocol transport (requests go straight to
    /// the dispatcher as an in-process client) and a temp project, trusted for the session and without a trust
    /// store. Its user configuration folder is a temp folder of its own (--user-config, scratch_editor_options), so
    /// no test reads or writes the real one. Owns a log_capture: an ERROR fails the case unless allow_errors() was
    /// called.
    /// </summary>
    class headless_editor {
        private:
            conjure::testing::log_capture mLog = {};
            conjure::testing::temp_directory mDirectory = {};
            std::filesystem::path mProjectDirectory = mDirectory.path();
            conjure::testing::temp_directory mUserConfig = {};
            conjure::editor::editor_application mApplication = {};
            std::optional<conjure::editor::protocol_response> mCaptured = std::nullopt;
            std::vector<conjure::editor::protocol_event> mEvents = {};
            conjure::u32 mClientId = 0;
            conjure::i64 mNextId = 1;
            bool mInitialised = false;

        public:
            headless_editor(const headless_editor_options &options = {});
            ~headless_editor();

            headless_editor(const headless_editor &) = delete;
            headless_editor &operator=(const headless_editor &) = delete;

        public:
            [[nodiscard]] bool is_initialised() const noexcept {
                return mInitialised;
            }

            [[nodiscard]] conjure::editor::editor_application &application() noexcept {
                return mApplication;
            }

            [[nodiscard]] conjure::editor::editor_context &context() noexcept {
                return mApplication.context();
            }

            [[nodiscard]] conjure::scene::scene &scene() noexcept {
                return mApplication.context().scene();
            }

            [[nodiscard]] const std::filesystem::path &project_directory() const noexcept {
                return mProjectDirectory;
            }

            /// <summary>
            /// The temp folder passed as --user-config (empty until a test or the editor writes to it).
            /// </summary>
            [[nodiscard]] const std::filesystem::path &user_config_directory() const noexcept {
                return mUserConfig.path();
            }

            [[nodiscard]] conjure::testing::log_capture &log() noexcept {
                return mLog;
            }

            /// <summary>
            /// The in-process client id requests are sent as (events are captured for it).
            /// </summary>
            [[nodiscard]] conjure::u32 client_id() const noexcept {
                return mClientId;
            }

            /// <summary>
            /// Dispatches a request and, when it is asynchronous, pumps frames with step_until, paced, until its
            /// response arrives; fails the case when none arrived within twice the editor's asynchronous timeout and
            /// 5 s of wall time. A reply returned from the dispatch itself pumps no frame.
            /// </summary>
            [[nodiscard]] conjure::editor::protocol_response send(
              std::string_view command,
              conjure::core::json::document args = conjure::core::json::document::object()
            );

            /// <summary>
            /// send() that REQUIREs success and returns the result.
            /// </summary>
            [[nodiscard]] conjure::core::json::document ok(
              std::string_view command,
              conjure::core::json::document args = conjure::core::json::document::object()
            );

            /// <summary>
            /// send() that REQUIREs failure and returns the error code.
            /// </summary>
            [[nodiscard]] conjure::editor::protocol_error_code fail(
              std::string_view command,
              conjure::core::json::document args = conjure::core::json::document::object()
            );

            /// <summary>
            /// Trusts another project for this editor's session, the way the fixture trusts its own scratch project
            /// (04_editor.md D27): a case that writes a second project by hand calls this before it opens it. A
            /// project made with project.create in a new folder needs no call.
            /// </summary>
            void trust_project(const std::filesystem::path &root);

            /// <summary>
            /// Runs engine frames (the editor ticks inside them).
            /// </summary>
            void pump(conjure::u32 frames = 1);

            /// <summary>
            /// Events emitted to this client since the last clear_events().
            /// </summary>
            [[nodiscard]] const std::vector<conjure::editor::protocol_event> &events() const noexcept {
                return mEvents;
            }

            [[nodiscard]] bool saw_event(std::string_view name) const;

            /// <summary>
            /// The `warning` events carrying the given code among events(), in the order they arrived.
            /// </summary>
            [[nodiscard]] std::vector<conjure::editor::protocol_event> warnings(std::string_view code) const;

            void clear_events();

            /// <summary>
            /// A content hash of the scene: FNV-1a of serialised_scene(). ecs::world_hash folds entity ids in, which
            /// every restore renumbers, so the editor's "same world" comparisons hash the canonical serialisation.
            /// </summary>
            [[nodiscard]] conjure::u64 world_hash();

            /// <summary>
            /// The scene serialised with scene_serializer::save_scene (canonical text).
            /// </summary>
            [[nodiscard]] std::string serialised_scene();

            /// <summary>
            /// Creates an entity through the protocol and returns its guid.
            /// </summary>
            [[nodiscard]] std::string create_entity(std::string_view name, std::string_view parentGuid = {});
    };

    /// <summary>
    /// For a headless editor with --jobs 1 and a queued asset load, run the worker stage without publishing
    /// its result. The next edit can then replace the blob after the first load read it but before the next
    /// asset manager update drains the completion. No editor frame runs.
    /// </summary>
    void stage_asset_load(headless_editor &editor);

    /// <summary>
    /// How long step_until, pump_until and the waits built on them (parked_client::wait, loopback_session,
    /// receive_some, send_all) give work on other threads by default before they fail the wait: a minute, so a
    /// machine that runs builds and CI at once still finishes the work, and well inside each case's CTest timeout
    /// (300 s, tests/editor/CMakeLists.txt), so a broken wait fails its case instead of hanging it.
    /// </summary>
    inline constexpr conjure::f64 PACED_WAIT_TIMEOUT_SECONDS = 60.0;

    /// <summary>
    /// The real time a paced wait leaves between two frames, as a real frame loop leaves time between frames. The
    /// operating system rounds it up to its timer resolution, on Windows often 10 to 16 ms for a process that asks
    /// for no finer one, so a wait of many paced frames takes seconds.
    /// </summary>
    inline constexpr conjure::f64 PACED_WAIT_PAUSE_SECONDS = 0.001;

    /// <summary>
    /// Waits for work on other threads (job-system workers, a process, a socket) the way a frame loop leaves time for
    /// it (code sweep FT2): true at once, without a step, when 'done' already holds; otherwise runs 'step' (one
    /// frame), asks 'done' again and pauses PACED_WAIT_PAUSE_SECONDS of real time before the next frame, until
    /// 'done' holds (true) or 'timeoutSeconds' have passed on 'clock' since the call, read before the first question
    /// (false; 'step' ran at least once and 'done' was asked after the last step, so a condition the last step made
    /// true counts as met). A frame or iteration count is no bound for such a wait: a loop that spins runs a
    /// thousand headless frames in milliseconds and starves the workers of a loaded machine. A wait whose condition
    /// only the frames change (a reply completed on the main thread) keeps its plain loop. 'clock' measures the
    /// deadline only; a test may pass a core::manual_clock that 'step' advances. An empty 'step' or 'done', or a
    /// negative or non-finite timeout, fails the case before anything runs.
    /// </summary>
    [[nodiscard]] bool step_until(
      const std::function<void()> &step,
      const std::function<bool()> &done,
      conjure::f64 timeoutSeconds = PACED_WAIT_TIMEOUT_SECONDS,
      conjure::core::clock &clock = conjure::core::default_clock()
    );

    /// <summary>
    /// step_until with one headless_editor::pump(1) as the step.
    /// </summary>
    [[nodiscard]] bool pump_until(
      headless_editor &editor,
      const std::function<bool()> &done,
      conjure::f64 timeoutSeconds = PACED_WAIT_TIMEOUT_SECONDS,
      conjure::core::clock &clock = conjure::core::default_clock()
    );

    /// <summary>
    /// A frame task that never finishes by itself and records how often release_engine() reached it and whether
    /// the engine's asset manager was still running then (code sweep F736: tasks let go of the engine before its
    /// assets are torn down). Both pointers must outlive the task.
    /// </summary>
    class release_probe_task final : public conjure::editor::frame_task {
        private:
            int *mReleases = nullptr;
            bool *mAssetsAlive = nullptr;

        public:
            release_probe_task(int *releases, bool *assetsAlive);
            ~release_probe_task() override;

        public:
            [[nodiscard]] bool tick(conjure::editor::editor_context &context) override;
            void release_engine(conjure::editor::editor_context &context) override;
    };

    /// <summary>
    /// A second in-process client of a headless_editor, for a case that leaves an asynchronous request pending
    /// while it does other things (code sweep F736): dispatch() returns what the dispatcher answered at once
    /// (nullopt for a parked request), wait() pumps frames until the parked reply arrives. Its client id, response
    /// sink and event subscription live as long as the object; the editor must outlive it.
    /// </summary>
    class parked_client {
        private:
            headless_editor *mEditor = nullptr;
            std::optional<conjure::editor::protocol_response> mReply = std::nullopt;
            std::vector<conjure::editor::protocol_event> mEvents = {};
            conjure::u32 mClientId = 0;
            conjure::i64 mNextId = 1;

        public:
            explicit parked_client(headless_editor &editor);
            ~parked_client();

            parked_client(const parked_client &) = delete;
            parked_client &operator=(const parked_client &) = delete;

        public:
            /// <summary>
            /// Dispatches the command from this client; nullopt when it was parked.
            /// </summary>
            [[nodiscard]] std::optional<conjure::editor::protocol_response> dispatch(
              std::string_view command,
              conjure::core::json::document args = conjure::core::json::document::object()
            );

            /// <summary>
            /// The parked reply, once it arrived (resolve_completed hands it over at the start of a frame).
            /// </summary>
            [[nodiscard]] const std::optional<conjure::editor::protocol_response> &reply() const noexcept {
                return mReply;
            }

            /// <summary>
            /// Pumps frames with pump_until until the parked reply arrives and returns it; fails the case when it
            /// has not arrived within 'timeoutSeconds' of wall time (a parked request waits on job-system workers:
            /// a prefab load, a compile).
            /// </summary>
            [[nodiscard]] conjure::editor::protocol_response wait(
              conjure::f64 timeoutSeconds = PACED_WAIT_TIMEOUT_SECONDS
            );

            /// <summary>
            /// Events that reached this client so far.
            /// </summary>
            [[nodiscard]] const std::vector<conjure::editor::protocol_event> &events() const noexcept {
                return mEvents;
            }

            [[nodiscard]] conjure::u32 client_id() const noexcept {
                return mClientId;
            }
    };

    /// <summary>
    /// A protocol client of a headless_editor on a loopback transport of its own: unlike the editor's in-process
    /// client it has a transport entry in the protocol server, so the token handshake, the scope of its token
    /// and the audit log apply to it. Sends a line, pumps frames until the response with the id arrives, and
    /// keeps the events seen on the way. The editor must outlive the session.
    /// </summary>
    class loopback_session {
        private:
            headless_editor *mEditor = nullptr;
            conjure::editor::loopback_client mClient = {};
            std::vector<conjure::editor::protocol_event> mEvents = {};
            conjure::i64 mNextId = 1;

        public:
            explicit loopback_session(headless_editor &editor);

        public:
            /// <summary>
            /// Sends the command with the next id and returns its response.
            /// </summary>
            [[nodiscard]] conjure::editor::protocol_response request(
              std::string_view command,
              conjure::core::json::document args = conjure::core::json::document::object()
            );

            /// <summary>
            /// Sends 'line' as it is and pumps frames with pump_until until the response that echoes 'expectedId'
            /// arrived; fails the case when none does within PACED_WAIT_TIMEOUT_SECONDS.
            /// </summary>
            [[nodiscard]] conjure::editor::protocol_response send_line(
              const std::string &line,
              conjure::i64 expectedId
            );

            /// <summary>
            /// request() that REQUIREs success and returns the result.
            /// </summary>
            [[nodiscard]] conjure::core::json::document ok(
              std::string_view command,
              conjure::core::json::document args = conjure::core::json::document::object()
            );

            /// <summary>
            /// Events that reached the client so far.
            /// </summary>
            [[nodiscard]] const std::vector<conjure::editor::protocol_event> &events() const noexcept {
                return mEvents;
            }

            [[nodiscard]] conjure::usize count_events(std::string_view name) const;

            [[nodiscard]] conjure::editor::loopback_client &client() noexcept {
                return mClient;
            }
    };

    /// <summary>
    /// Writes a minimal project by hand, the way a project that came from elsewhere lies on disk: the folder, its
    /// assets folder and a project.json with the name and assets_root; 'extraMembers' are further members of the
    /// root object (R"("startup_scene": "scenes/main.scene.json")"). The editor trusts no such project by itself
    /// (04_editor.md D27): a case opens it with trustProject / --trust-project, headless_editor::trust_project or
    /// the project.trust command. Fails the case when project.json cannot be written.
    /// </summary>
    void write_project(
      const std::filesystem::path &directory,
      std::string_view name,
      std::string_view extraMembers = {}
    );

    /// <summary>
    /// project_trust::project_key of a project root (what the trust store and the answers of the trust commands
    /// name the project by); fails the case when the path has none.
    /// </summary>
    [[nodiscard]] std::string project_key_of(const std::filesystem::path &projectRoot);

    /// <summary>
    /// Whether 'directory' lies on a volume where a file can be restricted to its owner
    /// (core::vfs::write_private_file; the probe leaves an empty file "owner_only_probe" there). False, with a
    /// MESSAGE that says the case did not run, on FAT, exFAT and the like: the trust store, the token files and
    /// the audit log are owner-only files, so a case about one of them returns when this is false.
    /// </summary>
    [[nodiscard]] bool owner_only_files_available(const std::filesystem::path &directory);

    /// <summary>
    /// Makes a file impossible to replace for as long as the object lives: the way a case reaches the failure
    /// path of code that rewrites a file through core::vfs::write_private_file (a temporary beside the file,
    /// renamed over it). Windows: the file is held open by a reader, which forbids renaming over it. POSIX: the
    /// file's folder loses its write permission, so no temporary can be created in it; the folder should hold
    /// nothing else the case writes meanwhile. active() is false, after a MESSAGE that says the case did not
    /// run, where that does not hold the account back: one that passes every permission (root in a container).
    /// The file must exist. The destructor gives the folder its permissions back.
    /// </summary>
    class replace_blocker {
        private:
            std::filesystem::path mFolder = {};
            std::ifstream mReader = {};
            bool mActive = false;

        public:
            explicit replace_blocker(const std::filesystem::path &file);
            ~replace_blocker();

            replace_blocker(const replace_blocker &) = delete;
            replace_blocker &operator=(const replace_blocker &) = delete;

        public:
            [[nodiscard]] bool active() const noexcept {
                return mActive;
            }
    };

    /// <summary>
    /// Sends 'command' (history.undo or history.redo), which has to fail with IO_ERROR and keep its step for another
    /// try: the entries, the cursor and the unsaved mark stay as they are.
    /// </summary>
    void check_step_stays(headless_editor &editor, std::string_view command);

    /// <summary>
    /// The asset path of the scene a headless_editor starts with (withScene). The scene has no file until it is
    /// saved.
    /// </summary>
    inline constexpr std::string_view TEST_SCENE = "assets://scenes/test.scene.json";

    /// <summary>
    /// The file TEST_SCENE names in the editor's project.
    /// </summary>
    [[nodiscard]] std::filesystem::path test_scene_file(const headless_editor &editor);

    /// <summary>
    /// The own entities of a scene's or a prefab's file in the shape a file from before version 2 lists them,
    /// whichever of the two shapes the file has: an array of objects with "components", the entity's guid among them
    /// as conjure.scene.guid. A file of today lists only the entities it writes itself: the parts of its copies are
    /// not among them. 'fileRoot' is the root of the parsed file.
    /// </summary>
    [[nodiscard]] conjure::core::json::document own_entities(const conjure::core::json::value &fileRoot);

    /// <summary>
    /// The JSON pointer of the components of own entity 'index' in such a file, with the '/' at its end, for a case
    /// that writes a component into the file by hand.
    /// </summary>
    [[nodiscard]] std::string components_pointer(const conjure::core::json::value &fileRoot, conjure::usize index);

    /// <summary>
    /// Which own entity of such a file an entity field of a script entry names, as its place in own_entities: a
    /// file from before version 2 holds the place itself, a version 2 file a number of its "references". Nothing
    /// when the value names no own entity.
    /// </summary>
    [[nodiscard]] std::optional<conjure::usize> own_entity_named_by(
      const conjure::core::json::value &fileRoot,
      conjure::u64 field
    );

    /// <summary>
    /// The lines of 'text' that are not empty, in order (one NDJSON record each in a runner's output).
    /// </summary>
    [[nodiscard]] std::vector<std::string> non_empty_lines(std::string_view text);

    /// <summary>
    /// A file of JSON lines (the audit log, an NDJSON output) as one parsed document per non-empty line; fails
    /// the case when the file cannot be read or a line does not parse.
    /// </summary>
    [[nodiscard]] std::vector<conjure::core::json::document> read_json_lines(const std::filesystem::path &path);

    /// <summary>
    /// The arguments of script.write for a file under assets/scripts/: {path, source}.
    /// </summary>
    [[nodiscard]] conjure::core::json::document script_write_args(std::string_view path, std::string_view source);

    /// <summary>
    /// Every file under the project root except .conjure/ as path -> bytes, with project.json normalised through
    /// engine::project, for the inverse round trips of asset, script and project commands. Directories are not
    /// listed, so an empty folder is invisible here (asset_create_folder.json and asset_delete_folder.json opt out of
    /// the change check). Known gap, not a rule: undo of asset.create_material, asset.import, asset.restore and
    /// script.write keeps the folders those commands created.
    /// </summary>
    [[nodiscard]] std::map<std::string, std::string> project_file_snapshot(const std::filesystem::path &projectRoot);

    /// <summary>
    /// A complete editing-state snapshot: the serialised scene and the project files. (headless_editor::world_hash
    /// is a hash of the same scene text, so it would add nothing here.)
    /// </summary>
    struct editor_snapshot {
        std::string scene = "";
        std::map<std::string, std::string> files = {};

        [[nodiscard]] bool operator==(const editor_snapshot &) const = default;
    };

    [[nodiscard]] editor_snapshot capture_snapshot(headless_editor &editor);

    /// <summary>
    /// Explains the first difference between two snapshots (for CHECK messages).
    /// </summary>
    [[nodiscard]] std::string describe_difference(const editor_snapshot &before, const editor_snapshot &after);

    /// <summary>
    /// One fixture of tests/editor/data/commands/<name>.json:
    /// { "setup": [{"cmd","args"}...], "request": {"cmd","args"}, "expect": {"ok": bool, "result": {subset},
    ///   "error": {"code", "messageContains"}}, "expectAnyOf": [expect...], "expectWithoutRenderer": {expect},
    ///   "roundTrip": bool, "expectChange": bool, "editor": {"withScene": bool} }
    /// "messageContains" is a substring of the error message; "expectWithoutRenderer" replaces "expect" and
    /// "expectAnyOf" in a build without the renderer.
    /// ${project} expands in the arguments and in the expected result; the subset is matched with json_contains.
    /// An undoable command must change the snapshot unless "expectChange" is false (then a "_comment" says why
    /// its effect lies outside the snapshot).
    /// </summary>
    struct command_fixture {
        std::string name = "";
        std::filesystem::path path = {};
        conjure::core::json::document document = {};
    };

    [[nodiscard]] std::vector<command_fixture> load_command_fixtures();

    /// <summary>
    /// The directory of the fixtures (CONJURE_EDITOR_TEST_DATA_DIR/commands).
    /// </summary>
    [[nodiscard]] std::filesystem::path fixture_directory();

    /// <summary>
    /// True when 'actual' contains every member of 'expected' (recursively; arrays element-wise, scalars equal).
    /// Two markers loosen it: the string "@any" matches any value (the member exists, as for a generated guid),
    /// and an array whose first element is "@contains" matches when each of its other elements matches some
    /// element of 'actual', in any order and whatever else 'actual' holds (for registry listings).
    /// </summary>
    [[nodiscard]] bool json_contains(
      const conjure::core::json::value &actual,
      const conjure::core::json::value &expected
    );

    /// <summary>
    /// Reads a whole text file; fails the case when it cannot be read.
    /// </summary>
    [[nodiscard]] std::string read_text_file(const std::filesystem::path &path);

    /// <summary>
    /// Writes all of 'text' to a non-blocking loopback socket of a test (editor/core/net/socket.h), retrying with
    /// step_until while the socket takes no more bytes; fails the case when the socket breaks or has not taken all
    /// of them within 'timeoutSeconds' of wall time.
    /// </summary>
    void send_all(
      const conjure::editor::net::socket_handle &socket,
      std::string_view text,
      conjure::f64 timeoutSeconds = PACED_WAIT_TIMEOUT_SECONDS
    );

    /// <summary>
    /// What one receive_available call read from a loopback socket.
    /// </summary>
    struct received_bytes {
        std::string text = {};
        bool closed = false;    // the peer closed the connection or the socket broke: nothing more will arrive
    };

    /// <summary>
    /// Reads what a non-blocking loopback socket of a test holds now, without waiting: until it has nothing more
    /// to give, the peer closed the connection or the socket broke. For a check that nothing arrived, and for the
    /// read inside a wait that steps something else.
    /// </summary>
    [[nodiscard]] received_bytes receive_available(const conjure::editor::net::socket_handle &socket);

    /// <summary>
    /// Reads from a non-blocking loopback socket of a test with step_until until 'atLeast' bytes arrived, the peer
    /// closed the connection or 'timeoutSeconds' of wall time passed, and returns what arrived (shorter than
    /// 'atLeast' in the last two cases; the caller checks it).
    /// </summary>
    [[nodiscard]] std::string receive_some(
      const conjure::editor::net::socket_handle &socket,
      conjure::usize atLeast,
      conjure::f64 timeoutSeconds = PACED_WAIT_TIMEOUT_SECONDS
    );

    /// <summary>
    /// Replaces ${project} in a text (the fixtures' placeholder).
    /// </summary>
    [[nodiscard]] std::string expand_project(std::string_view text, const std::filesystem::path &projectRoot);

    /// <summary>
    /// True when a dotnet executable answers --version within a few seconds.
    /// </summary>
    [[nodiscard]] bool dotnet_available();

    /// <summary>
    /// An executable name that never exists, so script.compile fails fast with NOT_AVAILABLE.
    /// </summary>
    [[nodiscard]] std::string missing_dotnet_executable();

    /// <summary>
    /// Makes the editor's dotnet a copy of conjure_process_child in 'tools' that replays 'replay'
    /// (testing::replaying_copy): a dotnet whose build prints and exits as the case needs, without an SDK. Fails the
    /// case when the copy cannot be made.
    /// </summary>
    void use_fake_dotnet(
      headless_editor &editor,
      const conjure::testing::temp_directory &tools,
      std::string_view replay
    );

    /// <summary>
    /// use_fake_dotnet() with a dotnet whose build succeeds without compiling: like the real one it leaves the list of
    /// what it compiled, which write_build_list() gives it. It writes no assembly.
    /// </summary>
    void use_building_dotnet(headless_editor &editor, const conjure::testing::temp_directory &tools);

    /// <summary>
    /// Sets what the next build of use_building_dotnet() says it compiled: 'scripts', or without any those that lie
    /// in the project's assets now and that the template's Game.csproj takes.
    /// </summary>
    void write_build_list(headless_editor &editor, std::vector<std::filesystem::path> scripts = {});

    /// <summary>
    /// Lets INFO lines through for its lifetime (the headless editor logs from WARN up) and puts the previous global
    /// level back, also when a REQUIRE ends the case early.
    /// </summary>
    class info_log_scope {
        private:
            conjure::core::log_level mPrevious = conjure::core::log::global_level();

        public:
            info_log_scope() {
                conjure::core::log::set_global_level(conjure::core::log_level::INFO);
            }

            ~info_log_scope() {
                conjure::core::log::set_global_level(mPrevious);
            }

            info_log_scope(const info_log_scope &) = delete;
            info_log_scope &operator=(const info_log_scope &) = delete;
    };

    /// <summary>
    /// Writes a file of a test with its missing folders; fails the case when it cannot be written.
    /// </summary>
    void write_file_with_folders(const std::filesystem::path &file, std::string_view text);

    /// <summary>
    /// Makes 'project' look as if its scripts, as they are now, had just been compiled: writes the assembly of the
    /// configuration where a build puts it, Game.classes.json beside it, which tells the null host its classes
    /// (null_script_host::parse_classes_fixture; "" writes none), and the note of what the build was made from. The
    /// assembly is a copy of 'copyOf', or a line of text no .NET host can load.
    /// </summary>
    void write_script_build(
      const std::filesystem::path &project,
      std::string_view classes = "",
      std::string_view configuration = "Debug",
      const std::filesystem::path &copyOf = {}
    );

    /// <summary>
    /// Directory holding Conjure.Bootstrap.* and Conjure.Managed.dll; empty when the SDK was not built.
    /// </summary>
    [[nodiscard]] std::filesystem::path managed_directory();

    /// <summary>
    /// The export-flavoured SDK the build target conjure_managed_sdk_export published (an installed editor's managed/
    /// folder, owner decision OWN-INSTALL); empty when this build has none.
    /// </summary>
    [[nodiscard]] std::filesystem::path managed_export_directory();

    /// <summary>
    /// Lays out the managed/ folder of a stand-in installed editor in 'editorDirectory' as a copy of
    /// managed_export_directory() and returns it. Fails the case when the copy fails; call it only when
    /// managed_export_directory() is not empty.
    /// </summary>
    [[nodiscard]] std::filesystem::path install_managed_export(const std::filesystem::path &editorDirectory);

    /// <summary>
    /// Conjure.TestScripts.dll of the v1 variant (the probes of the [dotnet] cases); empty when the SDK was not
    /// built.
    /// </summary>
    [[nodiscard]] std::filesystem::path test_scripts_assembly();

    /// <summary>
    /// Options for an editor on the real .NET host (--dotnet) that has loaded test_scripts_assembly()
    /// (headless_editor_options::testScripts), so its script host is ready. For [dotnet] cases, which first require
    /// testing::precondition::DOTNET_RUNTIME.
    /// </summary>
    [[nodiscard]] headless_editor_options dotnet_test_scripts_options();

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    /// <summary>
    /// project.json members giving the project an anti-aliasing group with a 2x count, so the project's value differs
    /// from the engine default and from the counts the anti-aliasing cases set as a script's override.
    /// </summary>
    inline constexpr std::string_view PROJECT_MSAA_2_JSON =
      R"("rendering": {"defaults": {"anti_aliasing": {"msaa_sample_count": 2}}})";

    /// <summary>
    /// Options for an editor with a renderer (--offscreen; the null device unless --software-adapter is given,
    /// engine_config::validate) over a project.json holding 'extraProjectJson'.
    /// </summary>
    [[nodiscard]] headless_editor_options offscreen_options(std::string_view extraProjectJson);

    /// <summary>
    /// Renders one frame with 'view' submitted through the editor camera (a headless editor draws no panel, so
    /// nothing else renders a view), requires that a view rendered and returns profiler.frame_stats
    /// renderer.msaaSampleCount: the sample count the frame's views used after the device's fallback.
    /// </summary>
    [[nodiscard]] conjure::i64 rendered_msaa_sample_count(
      headless_editor &editor,
      conjure::editor::scene_view &view
    );

    /// <summary>
    /// The live project rendering defaults the renderer subsystem publishes (engine_context::renderDefaults); fails
    /// the case when none are published.
    /// </summary>
    [[nodiscard]] const conjure::renderer::render_settings &live_render_defaults(headless_editor &editor);

    /// <summary>
    /// The "rendering" member of the project.json on disk, parsed as the file holds it (no legacy key moved); fails
    /// the case when the file does not parse.
    /// </summary>
    [[nodiscard]] conjure::core::json::document rendering_on_disk(headless_editor &editor);

    /// <summary>
    /// Unpublishes the engine context's rendering defaults for its lifetime and publishes them again when it ends,
    /// so a failed REQUIRE does not leave the editor without them.
    /// </summary>
    class unpublished_defaults {
        private:
            conjure::renderer::render_defaults *&mPublished;
            conjure::renderer::render_defaults *mSaved = nullptr;

        public:
            explicit unpublished_defaults(conjure::renderer::render_defaults *&published) noexcept;
            ~unpublished_defaults();

            unpublished_defaults(const unpublished_defaults &) = delete;
            unpublished_defaults &operator=(const unpublished_defaults &) = delete;
    };
#endif

    /// <summary>
    /// A tiny valid PNG (2x2 RGBA) for asset.import fixtures.
    /// </summary>
    [[nodiscard]] std::vector<std::byte> tiny_png_bytes();

    /// <summary>
    /// tiny_png_bytes() as standard base64 (the payload of asset.restore).
    /// </summary>
    [[nodiscard]] std::string tiny_png_base64();

    /// <summary>
    /// Writes tiny_png_bytes() to a file and returns the path.
    /// </summary>
    [[nodiscard]] std::filesystem::path write_tiny_png(const std::filesystem::path &path);

    /// <summary>
    /// Writes tiny_png_bytes() followed by zeros up to 16 MB, which an importer passes over: a source that takes long
    /// by its size (background_imports::LARGE_SOURCE_BYTES).
    /// </summary>
    void write_large_png(const std::filesystem::path &path);

    /// <summary>
    /// A clock that is a step further at every look, a second unless it is told otherwise: whatever has a budget of
    /// time finds it spent.
    /// </summary>
    class busy_clock final : public conjure::core::clock {
        private:
            mutable conjure::f64 mNowSeconds = 0.0;
            conjure::f64 mStepSeconds = 1.0;

        public:
            busy_clock() = default;
            explicit busy_clock(conjure::f64 stepSeconds) :
                mStepSeconds(stepSeconds) {}

        public:
            [[nodiscard]] conjure::f64 now_seconds() const noexcept override;
            void sleep_until(conjure::f64 seconds) override;
    };

    /// <summary>
    /// An editor whose job system has one worker, so that a batch of background imports is two sources.
    /// </summary>
    [[nodiscard]] headless_editor_options one_worker_options();

    /// <summary>
    /// Writes 'count' new pictures, assets://picture_0.png and on, then puts the import of every new and changed
    /// source off, as the start of a windowed editor does.
    /// </summary>
    void put_off_pictures(headless_editor &editor, conjure::usize count);

    /// <summary>
    /// Writes a mono 16-bit WAV of 'seconds' of silence at 8 kHz and returns the path.
    /// </summary>
    [[nodiscard]] std::filesystem::path write_silent_wav(const std::filesystem::path &path, conjure::f64 seconds);
}
