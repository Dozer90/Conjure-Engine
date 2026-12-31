#pragma once

#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_options.h"
#include "conjure/editor/project_trust.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/protocol/protocol_server.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/layer.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// The editor process object (docs/design/04_editor.md 3.1, 3.2, 5): owns the engine::application, the
// editor_context and the protocol_server, drives the frame integration headless (through a core layer) or
// with the UI layer the executable injects, restarts the engine when project.open names another project and
// runs --export / --exec / the interactive loop. The command file of --exec is read and parsed before the engine
// starts, so a missing or malformed file fails at once (decision D22). A windowed editor whose --project cannot be
// opened starts without a project, on the start screen, instead of failing (falls_back_to_start_screen). It also
// resolves the per-user configuration folder, loads the user settings into the context and keeps the recent-projects
// list (3.14, 3.15).
//
// It is the gate of project trust as well (decision D27): an engine starts over a project only when the
// application's project_trust says somebody answered for it. The three places a project is opened ask it:
// initialise() for --project, request_open_project() for project.open, and the restart itself, in case the
// answer was revoked between the request and the frame boundary. A project may also be opened in Safe Mode, which
// needs no answer: the engine then runs nothing of it (engine_config::runsProjectCode). boot_engine() is the last
// gate: it starts no engine that runs the code of a project nobody answered for, whoever asks.

namespace conjure::editor {

    class script_build;
    class opening;
    class startup_window;

    /// <summary>
    /// What a session does about the project its options name (decision D27), as
    /// editor_application::resolve_startup_project decides it. At most one of the two paths is set.
    /// </summary>
    struct startup_project {
        std::filesystem::path open = {};            // the project the engine starts over; empty = none
        std::filesystem::path unanswered = {};      // left out because nobody answered for it: the window asks
        project_open_mode mode = project_open_mode::TRUSTED;    // how 'open' is opened (--safe-mode)
    };

    /// <summary>
    /// What initialise() starts from (decision D27), as editor_application::plan_startup decides it: the one
    /// engine description, made over the project the trust check let through and no other, and the project
    /// that was left out for the window to ask about (empty when none was).
    /// </summary>
    struct startup_plan {
        engine::application_desc desc = {};         // what the engine is started from
        std::filesystem::path unanswered = {};      // startup_project::unanswered
    };

    class CONJURE_API editor_application final : public editor_host {
        public:
            using layer_factory = std::function<std::unique_ptr<engine::layer>(editor_context &context)>;

        private:
            editor_options mOptions = {};
            layer_factory mUiFactory = {};
            std::unique_ptr<opening> mOpening{};
            std::unique_ptr<engine::application> mEngine = nullptr;
            std::unique_ptr<editor_context> mContext = nullptr;
            std::unique_ptr<protocol_server> mServer = nullptr;
            project_trust mTrust = {};                              // which projects may be opened (D27)
            std::unique_ptr<script_build> mScripts{};               // null without the scripting module
            std::optional<std::filesystem::path> mPendingProject = std::nullopt;    // its file; empty for none
            project_open_mode mPendingMode = project_open_mode::TRUSTED;    // of mPendingProject
            std::shared_ptr<const project_rename> mPendingRename = {};
            std::vector<protocol_request> mExecRequests = {};       // the parsed --exec file, read by initialise()
            editor_user_settings mStartupSettings = {};             // engine_settings() until there is a context
            std::string mStartupProblem = "";                       // startup_problem()
            std::vector<std::string> mMoveWarnings = {};            // keep across startup until the Console opens
            int mExitCode = 0;
            u32 mTicks = 0;
            bool mQuitRequested = false;
            bool mInitialised = false;

        public:
            editor_application();
            ~editor_application() override;

        public:
            /// <summary>
            /// Installs the windowed host's startup display before initialise(). Command and protocol
            /// launches ignore it. The same display covers subsequent project switches.
            /// </summary>
            void show_startup(const editor_options &options, std::shared_ptr<startup_window> window);

        public:
            /// <summary>
            /// Builds the engine over the options (headless: null platform, rhi and audio; the scripting
            /// runtime on the null host so script.* commands work without .NET), initialises it, creates the
            /// context, pushes the frame layer (and the UI layer from the factory when not headless) and
            /// starts the protocol server. Fails with the engine's error or, headless, IO_ERROR when an explicit
            /// port is busy (a windowed editor logs that and runs without the server). Nothing heavy starts
            /// before the cheap checks are through, in this order: the arguments, project.json and the merged
            /// configuration (make_engine_desc), then the command file of --exec when run() will execute it
            /// (headless_runner::load_command_file; a missing or malformed file is the engine's BAD_ARGUMENTS
            /// with the runner's message), then whether the project may be opened, and only then the engine.
            /// conjure_editor's main exits 3 for BAD_ARGUMENTS or an INVALID_CONFIG that a flag caused,
            /// otherwise 2. A --project that cannot be opened (project.json missing or invalid, or settings that
            /// do not validate even without an engine flag) fails the start only when falls_back_to_start_screen()
            /// is false: otherwise it is one ERROR, the engine starts without a project (the workspace shows the
            /// start screen), options().projectPath is empty, startup_problem() says why and nobody is asked to
            /// trust the project. When the context is created the user configuration folder is resolved
            /// (user_config_directory_for) and its editor_settings.json loaded into the context, before the UI
            /// layer exists; a windowed editor that started over a project records it as the most recent one
            /// (records_recent_projects), as it does after every successful project.open restart. Neither step can
            /// fail the start.
            ///
            /// Project trust (decision D27). options.trustStoreFile names the store of remembered answers
            /// (empty: nothing is remembered) and options.trustProject answers for options.projectPath for
            /// this session. A project nobody answered for is not opened. Where nobody can be asked (headless,
            /// --exec, --export) initialise fails with PROJECT_NOT_TRUSTED and no engine starts. A windowed
            /// session that runs neither --exec nor --export starts without the project instead (options()
            /// then names none) and asks: the context's trust_prompt() names the project, a WARN says so, and
            /// project.trust followed by project.open opens it. With options.safeMode the project is opened in Safe
            /// Mode instead, trusted or not: nobody is asked and nothing of it runs. An old project.json, which needs
            /// a new name first, counts as one that cannot be opened. resolve_startup_project is that decision, and
            /// the engine is started from the description plan_startup makes from its answer alone.
            /// </summary>
            [[nodiscard]] core::result<void> initialise(const editor_options &options, layer_factory uiFactory);

            /// <summary>
            /// --export: runs project.export and returns 0 or 1. --exec: runs the requests initialise() parsed
            /// and returns the headless runner's exit code (2 when --out cannot be written). --export wins when
            /// both are given. Otherwise frames until quit; returns the exit code. A headless --ai-stdio session
            /// without a TCP server quits by itself and returns 0 once standard input has ended and every request
            /// that arrived before is answered (a pending one with TIMEOUT at the latest).
            /// </summary>
            [[nodiscard]] int run();

            /// <summary>
            /// Runs one engine frame (the frame layer ticks the context) and applies a pending project
            /// restart afterwards. Tests and the headless runner pump with it.
            /// </summary>
            [[nodiscard]] core::result<void> pump_frame();

            /// <summary>
            /// The frame body outside a frame (tests): what the frame layer calls once per frame.
            /// </summary>
            void headless_tick();

            /// <summary>
            /// The engine has scanned the project's assets and opens no scene yet: the build of the project's scripts
            /// is loaded when it belongs to their files. Called by the frame layer.
            /// </summary>
            void engine_starting(engine::engine_context &context);

            /// <summary>
            /// The engine is shutting down and has detached the editor's frame layer (shutdown(), the restart of
            /// project.open, an engine that failed to initialise): the context's frame tasks release what they
            /// hold of it (editor_context::release_engine_work) while its asset manager and database still exist.
            /// Called by the frame layer; nothing happens before a context exists.
            /// </summary>
            void engine_stopping();

            /// <summary>
            /// Stops the server and shuts the engine down (idempotent).
            /// </summary>
            void shutdown();

            void request_quit(int exitCode) override;

            /// <summary>
            /// Checks project.json in the directory, then that the project is trusted (PROJECT_NOT_TRUSTED
            /// otherwise, and nothing is scheduled), then schedules the engine restart over it for the next
            /// frame boundary. A project whose trust is revoked before that boundary is not opened: the restart
            /// is dropped with a WARN and the editor stays on the project it has. SAFE_MODE asks for no trust. When
            /// the project cannot be opened, the one before comes back in the mode it was open in.
            /// </summary>
            [[nodiscard]] core::result<void> request_open_project(
              const std::filesystem::path &directory,
              project_open_mode mode = project_open_mode::TRUSTED
            ) override;
            [[nodiscard]] core::result<void> request_project_rename(
              std::shared_ptr<const project_rename> request,
              project_open_mode mode = project_open_mode::TRUSTED
            ) override;

            /// <summary>
            /// Schedules the restart without a project, onto the start screen. Refused while a project's file is being
            /// renamed. When the engine cannot start without a project, the one before comes back in the mode it was
            /// open in.
            /// </summary>
            [[nodiscard]] core::result<void> request_close_project() override;
            [[nodiscard]] bool has_pending_project_open() const noexcept override;

            /// <summary>
            /// The sentence that says why --project could not be opened when the editor started on the start screen
            /// instead (falls_back_to_start_screen): "The project '<folder>' could not be opened: <reason>". Later, why
            /// a restart over another project was dropped, why an old project could not be renamed, or why the engine
            /// did not start over another project. Empty otherwise, and again once a project.open restarted the engine.
            /// </summary>
            [[nodiscard]] const std::string &startup_problem() const noexcept override {
                return mStartupProblem;
            }

            /// <summary>
            /// True once request_quit() was called on the editor; it stays true for the application's lifetime. A
            /// quit the engine asked for by itself is read from engine().is_quit_requested() and is not included.
            /// </summary>
            [[nodiscard]] bool is_quit_requested() const noexcept {
                return mQuitRequested;
            }

            /// <summary>
            /// The former name of is_quit_requested(), kept for one wave (code sweep F624); returns
            /// is_quit_requested().
            /// </summary>
            [[deprecated("use is_quit_requested()")]] [[nodiscard]] bool quit_requested() const noexcept {
                return is_quit_requested();
            }

            [[nodiscard]] int exit_code() const noexcept {
                return mExitCode;
            }

            [[nodiscard]] editor_context &context() noexcept {
                return *mContext;
            }

            [[nodiscard]] engine::application &engine() noexcept {
                return *mEngine;
            }

            [[nodiscard]] protocol_server &server() noexcept {
                return *mServer;
            }

            [[nodiscard]] const editor_options &options() const noexcept {
                return mOptions;
            }

            /// <summary>
            /// Whether a session with these options has somebody to ask about a project nobody answered for:
            /// a window, and neither --exec nor --export, which run to their end unattended. initialise()
            /// starts such a session without its untrusted project and asks; every other session is refused.
            /// </summary>
            [[nodiscard]] static bool can_ask_about_trust(const editor_options &options) noexcept;

            /// <summary>
            /// What initialise() does about options.projectPath (decision D27), decided before any engine
            /// exists. No project named: nothing to open, nothing to ask. options.safeMode: the project is the one to
            /// open, in Safe Mode, and 'trust' is neither read nor changed. options.trustProject first records
            /// a session answer in 'trust' ("command line"). A project 'trust' holds an answer for is the one
            /// to open. One nobody answered for is left out and named as unanswered where
            /// can_ask_about_trust(options) holds; everywhere else the call fails with PROJECT_NOT_TRUSTED,
            /// and the message names the project and the ways to answer. Fails as project_trust::trust does
            /// when --trust-project names a path that has no key. Whether the folder holds a project is not
            /// looked at here (make_engine_desc does that first).
            /// </summary>
            [[nodiscard]] static core::result<startup_project> resolve_startup_project(
              const editor_options &options,
              project_trust &trust
            );

            /// <summary>
            /// resolve_startup_project, then make_engine_desc over the project it lets through: the description
            /// initialise() starts the engine from. A project left out for the window is in neither the
            /// description nor anything made from it (its project.json, native modules and game assembly are
            /// not loaded); plan.unanswered names it. Fails as either of the two does.
            /// </summary>
            [[nodiscard]] static core::result<startup_plan> plan_startup(
              const editor_options &options,
              project_trust &trust,
              const editor_user_settings &settings = {}
            );

            /// <summary>
            /// The answers about which projects this application opens (decision D27). Valid before
            /// initialise() and across engine restarts; the context's trust() points at it.
            /// </summary>
            [[nodiscard]] project_trust &trust() noexcept {
                return mTrust;
            }

            [[nodiscard]] bool is_initialised() const noexcept {
                return mInitialised;
            }

            /// <summary>
            /// The data of the `warning` event that reports a startup scene the running engine could not load:
            /// {code: "STARTUP_SCENE_FAILED", message}, the message being the engine's
            /// (engine::application::startup_scene_failure). nullopt when the scene loaded, when the project
            /// names none, or without an engine. The headless runner writes it as the first line of its output;
            /// after a project.open restart the application emits it to every client by itself.
            /// </summary>
            [[nodiscard]] std::optional<core::json::document> startup_scene_warning() const;

            /// <summary>
            /// Frames pumped since initialise().
            /// </summary>
            [[nodiscard]] u32 ticks() const noexcept {
                return mTicks;
            }

            /// <summary>
            /// The engine configuration the options produce for a project directory (empty = none): the
            /// merge of engine_config::defaults() (editor = true), --headless, project.json and the engine
            /// arguments, plus the editor's scripting policy (scripting.gameAssembly is empty: the editor loads the
            /// build of the project's own scripts, engine_starting()) and, for a headless session that serves the AI
            /// protocol (--ai-stdio or a TCP server, without --exec and --export), pacing.paceForcedDelta. An editor
            /// with a window renders whatever the project's rendering.enabled says (that is its exported game's), and
            /// only --no-render turns it off. It draws with the backend and the GPU validation of 'settings', not the
            /// project's, which are its exported game's too: --rhi and --gpu-validation win, a Debug build keeps the
            /// debug layer, and a backend that is no --rhi is a preference (rendering_settings::tryOtherBackends), so a
            /// choice this PC can't start never keeps the editor shut. SAFE_MODE over a project clears runsProjectCode
            /// and asks for no null script host, since the engine brings its own; without a project there is nothing to
            /// hold back and the mode changes nothing. Fails with BAD_ARGUMENTS naming every option neither the editor
            /// nor the engine knows, before the project is loaded. Exposed for tests.
            /// </summary>
            [[nodiscard]] static core::result<engine::application_desc> make_engine_desc(
              const editor_options &options,
              const std::filesystem::path &projectPath,
              engine::project_parse_warnings warnings = engine::project_parse_warnings::LOG,
              project_open_mode mode = project_open_mode::TRUSTED,
              const editor_user_settings &settings = {}
            );

            /// <summary>
            /// The user configuration folder the options select (docs/design/04_editor.md 3.15): --user-config made
            /// absolute against the working folder and lexically normal when given, otherwise
            /// platform::user_config_directory(). Empty, after one WARN, when none can be resolved: the editor then
            /// keeps its user settings and its recent projects in memory only. Never fails. Exposed for tests.
            /// </summary>
            [[nodiscard]] static std::filesystem::path user_config_directory_for(const editor_options &options);

            /// <summary>
            /// True when a session with these options records the projects it opens in the user's recent list:
            /// options.recordRecentProjects when it is set, otherwise a windowed editor run by a person, not
            /// --headless, --exec or --export (scripted and CI runs leave the list alone). Exposed for tests.
            /// </summary>
            [[nodiscard]] static bool records_recent_projects(const editor_options &options) noexcept;

            /// <summary>
            /// True when a session with these options keeps dragged column widths in the user settings (#352): a
            /// window run by a person, an AI client attached or not; never --headless, --exec or --export.
            /// </summary>
            [[nodiscard]] static bool keeps_column_widths(const editor_options &options) noexcept;

            /// <summary>
            /// True when a --project that cannot be opened leaves a session with these options on the start screen
            /// instead of failing initialise(): options.fallBackToStartScreen when it is set, otherwise a windowed
            /// editor run by a person, not --headless, --exec or --export (their callers need exit code 2). Exposed for
            /// tests.
            /// </summary>
            [[nodiscard]] static bool falls_back_to_start_screen(const editor_options &options) noexcept;

            /// <summary>
            /// True when a session with these options compiles changed scripts without being asked:
            /// options.compileScripts when it is set, otherwise a windowed editor run by a person, not --headless,
            /// --exec or --export. Exposed for tests.
            /// </summary>
            [[nodiscard]] static bool compiles_scripts(const editor_options &options) noexcept;

        private:
            [[nodiscard]] core::result<void> require_trusted(const std::filesystem::path &projectPath) const;

            /// <summary>
            /// make_engine_desc over options.projectPath, or, when that fails because of the project alone and
            /// falls_back_to_start_screen() says so, the configuration without a project, with mStartupProblem set
            /// and mOptions.projectPath cleared for the start screen; initialise() logs the one ERROR once the
            /// run's log file is held.
            /// </summary>
            [[nodiscard]] core::result<engine::application_desc> make_startup_desc(const editor_options &options);

            [[nodiscard]] core::result<void> start_engine(
              const std::filesystem::path &projectPath,
              project_open_mode mode
            );

            /// <summary>
            /// The one place an engine starts. PROJECT_NOT_TRUSTED, before anything of the project is touched, for a
            /// description that runs the code of a project nobody answered for.
            /// </summary>
            [[nodiscard]] core::result<void> boot_engine(engine::application_desc desc);
            [[nodiscard]] core::result<void> apply_pending_project_open();
            [[nodiscard]] int run_export();
            [[nodiscard]] int run_exec();

            /// <summary>
            /// Resolves the user configuration folder and hands it and the settings it holds to the new context.
            /// </summary>
            void load_user_configuration();

            /// <summary>
            /// The user settings an engine start reads: the context's, or before there is one what the settings file
            /// held as initialise() began.
            /// </summary>
            [[nodiscard]] const editor_user_settings &engine_settings() const noexcept;

            /// <summary>
            /// Records the context's open project as the most recent one when records_recent_projects() says so: in
            /// the file of the user configuration folder, whose recent list the context then adopts (keeping its own
            /// theme), or, without a folder or when the file cannot be written (one WARN), in the context's list
            /// alone.
            /// </summary>
            void remember_open_project();
    };
}
