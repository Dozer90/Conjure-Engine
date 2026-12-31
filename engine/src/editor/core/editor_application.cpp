#include "conjure/editor/editor_application.h"

#include "editor/core/export_note.h"
#include "editor/core/opening.h"
#include "editor/core/project_rename.h"
#include "editor/core/scene_autosave.h"
#include "editor/core/script_build.h"
#include "editor/core/undo_payload_store.h"

#include "conjure/editor/editor_error.h"
#include "conjure/editor/headless_runner.h"
#include "conjure/editor/log_category.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/error.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/command_line.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_error.h"
#include "conjure/engine/exit_code.h"
#include "conjure/engine/project.h"
#include "conjure/platform/user_directories.h"
#include "conjure/platform/window.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
#endif

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
    #include "conjure/engine/imgui_layer.h"
#endif
#if defined(CONJURE_EDITOR_WITH_BINDINGS) && CONJURE_EDITOR_WITH_BINDINGS
    #include "conjure/bindings/bindings_subsystem.h"
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace conjure::editor {

    namespace {
        /// <summary>
        /// The core layer that drives the frame integration (docs 3.2) in every mode; the UI layer only draws.
        /// </summary>
        class editor_tick_layer final : public engine::layer {
            private:
                editor_application *mApplication = nullptr;

            public:
                explicit editor_tick_layer(editor_application &application) :
                    layer("editor-core"),
                    mApplication(&application) {}

                ~editor_tick_layer() override = default;

            public:
                core::result<void> on_attach(engine::engine_context &context) override {
                    mApplication->engine_starting(context);
                    return core::result<void>::success();
                }

                void on_update(engine::engine_context &context) override {
                    (void) context;
                    mApplication->headless_tick();
                }

                void on_detach(engine::engine_context &context) override {
                    // application::shutdown detaches the layers after the scenes and before the subsystems, so the
                    // asset manager the frame tasks hold handles into is still there.
                    (void) context;
                    mApplication->engine_stopping();
                }
        };

        /// <summary>
        /// A hold on the run's --log-file (core::log::hold_log_file) for the length of a scope. While it lasts the
        /// file stays installed even when no engine runs, so the lines the editor logs before its first engine
        /// starts, and between the engine project.open stops and the one it starts, reach the file, and every
        /// engine started meanwhile continues the same sink instead of opening the file again, which emptied it
        /// (real-window run RW1). Nothing is held for an empty path.
        /// </summary>
        class log_file_hold final {
            private:
                std::shared_ptr<core::file_log_sink> mSink = nullptr;

            public:
                explicit log_file_hold(const std::filesystem::path &path) :
                    mSink(core::log::hold_log_file(path)) {}

                ~log_file_hold() {
                    core::log::release_log_file(mSink);
                }

                log_file_hold(const log_file_hold &) = delete;
                log_file_hold &operator=(const log_file_hold &) = delete;

            public:
                [[nodiscard]] bool holds() const noexcept {
                    return mSink != nullptr;
                }
        };

        /// <summary>
        /// Returns a refusal of initialise() that comes after the run's log file was opened, logged first while
        /// the file is held, so the file the run just emptied says why the run ended. conjure_editor's main prints
        /// the refusal on standard error either way, so without a log file nothing is logged here.
        /// </summary>
        core::error refuse_startup(const log_file_hold &logFile, core::error failure) {
            if (logFile.holds()) {
                CONJURE_LOG_ERROR(LOG_EDITOR, "startup refused: {}", failure.to_string());
            }
            return failure;
        }

        /// <summary>
        /// The path as UTF-8 with forward slashes, for a sentence the user reads.
        /// </summary>
        [[nodiscard]] std::string editor_application_utf8_text(const std::filesystem::path &path) {
            const std::u8string text = path.generic_u8string();
            return std::string(text.begin(), text.end());
        }

        /// <summary>
        /// The absolute form of a command-line path, resolved against the working directory, as text for a
        /// request; the path as given when the working directory cannot be read.
        /// </summary>
        [[nodiscard]] std::string working_directory_path(const std::filesystem::path &path) {
            std::error_code failure = {};
            const std::filesystem::path absolute = std::filesystem::absolute(path, failure);
            if (failure) {
                return editor_application_utf8_text(path);
            }
            return editor_application_utf8_text(absolute);
        }

        /// <summary>
        /// The refusal of a project nobody answered for (decision D27): it names the project and the three
        /// explicit ways to answer.
        /// </summary>
        [[nodiscard]] core::error not_trusted(const std::filesystem::path &projectPath) {
            return core::make_error(
              protocol_error_code::PROJECT_NOT_TRUSTED,
              std::format(
                "the project '{}' is not trusted on this machine. Opening a project runs its scripts and native "
                "modules with your rights, so the editor opens one only after an explicit answer: the "
                "project.trust command, --trust-project for one run, or the question the editor window asks. Safe "
                "Mode opens it without running any of them: --safe-mode, or project.open with safeMode",
                editor_application_utf8_text(projectPath)
              )
            );
        }

        /// <summary>
        /// The first link found at 'path' or anywhere below it, where no link is followed. Empty when there is none.
        /// </summary>
        [[nodiscard]] std::filesystem::path find_link(const std::filesystem::path &path) {
            const core::result<core::vfs::native_entry_kind> kind = core::vfs::native_kind_of(path);
            if (!kind.has_value()) {
                return {};
            }
            if (kind.value() == core::vfs::native_entry_kind::LINK) {
                return path;
            }
            std::vector<std::filesystem::path> folders = {path};
            while (!folders.empty()) {
                const std::filesystem::path folder = std::move(folders.back());
                folders.pop_back();
                const core::result<std::vector<core::vfs::native_entry>> entries =
                  core::vfs::list_native_directory(folder);
                if (!entries.has_value()) {
                    continue;
                }
                for (const core::vfs::native_entry &entry : entries.value()) {
                    if (entry.kind == core::vfs::native_entry_kind::LINK) {
                        return entry.path;
                    }
                    if (entry.kind == core::vfs::native_entry_kind::DIRECTORY) {
                        folders.push_back(entry.path);
                    }
                }
            }
            return {};
        }

        /// <summary>
        /// Refuses Safe Mode for the project in the folder 'project' when opening it would write outside of that
        /// folder. The start makes the assets folder and writes a .meta beside the files in it, so the assets must lie
        /// in the project, links followed. It also fills the asset cache and deletes leftover files there, so no link
        /// may lead to the cache or out of it. A project nobody answered for can bring both, to any folder of the
        /// machine. INVALID_ARGS naming the folder or the link.
        /// </summary>
        [[nodiscard]] core::result<void> require_own_folders(
          const std::filesystem::path &project,
          const std::filesystem::path &assets
        ) {
            std::error_code error = {};
            const std::filesystem::path root = core::canonical_path(project, error);
            const std::filesystem::path folder =
              error ? std::filesystem::path() : core::canonical_path(assets, error);
            const std::filesystem::path relative = error ? std::filesystem::path() : folder.lexically_relative(root);
            if (relative.empty() || *relative.begin() == std::filesystem::path("..")) {
                return core::make_error(
                  protocol_error_code::INVALID_ARGS,
                  std::format(
                    "Safe Mode opens only a project that keeps its assets in its own folder. This one keeps them in "
                    "'{}'. Trust the project to open it.",
                    editor_application_utf8_text(assets)
                  )
                );
            }
            // The cache is in the project's .conjure, or in one in the assets folder when the project file reaches that
            // folder by a path outside the project. Whatever else is written in .conjure checks for links itself.
            for (const std::filesystem::path &owner : {project, assets}) {
                const std::filesystem::path state = owner / ".conjure";
                const core::result<core::vfs::native_entry_kind> kind = core::vfs::native_kind_of(state);
                const bool linked = kind.has_value() && kind.value() == core::vfs::native_entry_kind::LINK;
                const std::filesystem::path link = linked ? state : find_link(state / "cache");
                if (!link.empty()) {
                    return core::make_error(
                      protocol_error_code::INVALID_ARGS,
                      std::format(
                        "Safe Mode doesn't open a project with a link where Conjure saves its own files. This one has "
                        "'{}'. Trust the project to open it.",
                        editor_application_utf8_text(link)
                      )
                    );
                }
            }
            return core::result<void>::success();
        }

        /// <summary>
        /// Where user_config_directory_for finds the user settings, without its warnings: the first engine start reads
        /// them before the log file is open, and the load that keeps them says what is wrong. Empty when there is none.
        /// </summary>
        [[nodiscard]] std::filesystem::path settings_folder(const editor_options &options) {
            if (options.userConfigDirectory.empty()) {
                return platform::user_config_directory().value_or(std::filesystem::path());
            }
            std::error_code error = {};
            std::filesystem::path folder = std::filesystem::absolute(options.userConfigDirectory, error);
            return error ? std::filesystem::path() : folder.lexically_normal();
        }

        /// <summary>
        /// A session run by a person at a window: not --headless, --exec or --export, whose callers are scripts.
        /// </summary>
        [[nodiscard]] bool run_by_a_person(const editor_options &options) noexcept {
            return !options.headless && options.execFile.empty() && options.exportDirectory.empty();
        }

        /// <summary>
        /// Tells every client that a project.open it was answered ok for did not open the project (code sweep F091):
        /// the answer went out when the request was accepted, before the restart that failed. 'message' says why and
        /// which project the editor is in now.
        /// </summary>
        void warn_project_open_failed(
          editor_context *context,
          const std::filesystem::path &projectPath,
          std::string_view message
        ) {
            if (context == nullptr) {
                return;
            }
            (void) context->events().emit(
              editor_event::WARNING,
              core::json::object({
                {"code", "PROJECT_OPEN_FAILED"},
                {"message", message},
                {"project", editor_application_utf8_text(projectPath)},
              })
            );
        }
    }

    editor_application::editor_application() :
        mOpening(std::make_unique<opening>()) {}

    void editor_application::show_startup(const editor_options &options, std::shared_ptr<startup_window> window) {
        mOpening->start(options, std::move(window));
    }

    editor_application::~editor_application() {
        shutdown();
    }

    core::result<engine::application_desc> editor_application::make_engine_desc(
      const editor_options &options,
      const std::filesystem::path &projectPath,
      engine::project_parse_warnings warnings,
      project_open_mode mode,
      const editor_user_settings &settings
    ) {
        engine::engine_config base = engine::engine_config::defaults();
        base.editor = true;

        std::vector<std::string> storage = options.engineArguments;
        if (options.headless) {
            storage.emplace_back("--headless");
        }
        const std::string projectText = editor_application_utf8_text(projectPath);
        if (!projectPath.empty()) {
            storage.emplace_back("--project");
            storage.push_back(projectText);
        }
        std::vector<std::string_view> arguments = {};
        arguments.reserve(storage.size());
        for (const std::string &argument : storage) {
            arguments.emplace_back(argument);
        }
        CONJURE_TRY_ASSIGN(engine::command_line_options parsed, engine::parse_command_line(arguments));
        if (!parsed.unrecognisedArguments.empty()) {
            // The editor took its own flags first, so what the engine does not know either is a mistake. It is
            // refused before the merge loads the project, so a missing project does not hide the bad option.
            std::string unknown = {};
            for (const std::string &argument : parsed.unrecognisedArguments) {
                if (!unknown.empty()) {
                    unknown += ' ';
                }
                unknown += argument;
            }
            return core::make_error(
              engine::engine_error::BAD_ARGUMENTS,
              std::format("unknown option(s): {}", unknown)
            );
        }
        // The engine merges a headless run with rendering off and warns about an unused --rhi. The editor
        // owns --offscreen, so apply its backend when we enable rendering below.
        const auto offscreenBackend = parsed.rhi.value_or(engine::rhi_backend_choice::AUTO);
        if (options.headless && options.offscreen) {
            parsed.rhi.reset();
        }
        const bool demandsBackend = parsed.rhi.has_value();
        // An engine started with --headless has no window to draw to, whatever sits on top of it: it renders on the
        // null device only.
        const bool drawsWindow = !options.headless && !parsed.headless;
        if (drawsWindow && !parsed.noRender) {
            // The window draws with its user's choice. The project's backend and validation are about its exported
            // game: one this PC lacks must not keep the project from opening (#492). As flags they win the merge.
            parsed.rhi = parsed.rhi.value_or(settings.graphicsBackend);
            parsed.gpuValidation =
              parsed.gpuValidation.value_or(std::max(base.rendering.gpuValidation, settings.gpuValidation));
        }
        CONJURE_TRY_ASSIGN(
          engine::application_desc desc, engine::application_desc::from_options(parsed, base, warnings)
        );
        desc.config.editor = true;
        desc.config.rendering.tryOtherBackends = drawsWindow && !demandsBackend;
        // Only where somebody waits for the window: a script must find every asset imported when its first command
        // runs. background_imports imports what the start then puts off.
        desc.config.assets.deferStartupImports = run_by_a_person(options);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // project.json's scripting.assembly is for conjure_runtime. The editor loads the build of the project's own
        // scripts, and only while it is current (script_build). Without the module it stays: the engine then says that
        // no script runs.
        desc.config.scripting.gameAssembly.clear();
#endif

        if (options.headless) {
            // Scripting on the null host so script.* commands work without .NET (docs 7); --dotnet keeps the
            // real host for play tests that run C# headless.
            desc.config.scripting.enabled = !options.noScripting;
            desc.config.scripting.useNullHost = !options.dotnetHost;
            desc.config.scripting.required = false;
            // A session that waits for protocol requests is paced like the window is: unpaced it used a whole core
            // while idle, and a game played in it ran as fast as the machine allowed. A batch run (--exec,
            // --export, or no transport at all, as a test's) has nobody to wait for and keeps full speed.
            const bool batchRun = !options.execFile.empty() || !options.exportDirectory.empty();
            desc.config.pacing.paceForcedDelta = !batchRun && (options.aiStdio || options.wants_tcp_server());
            if (options.offscreen) {
                engine::engine_config attempt = desc.config;
                attempt.rendering.enabled = true;
                attempt.rendering.backend = offscreenBackend;
                if (attempt.validate().has_value()) {
                    desc.config = attempt;
                } else {
                    CONJURE_LOG_WARN(
                      LOG_EDITOR,
                      "--offscreen without --software-adapter: a headless editor gets a real rhi device only on the "
                      "software adapter, so rendering runs on the null device and view.screenshot answers NOT_AVAILABLE"
                    );
                    desc.config.rendering.enabled = true;
                    desc.config.rendering.backend = engine::rhi_backend_choice::NULL_DEVICE;
                }
            }
        } else {
            desc.config.scripting.required = false;
            if (options.noScripting) {
                desc.config.scripting.enabled = false;
            }
            // The project's rendering.enabled is about its exported game. The editor draws itself with the renderer: a
            // project that turns it off would open as an empty window, with no way back to the setting.
            if (!parsed.noRender) {
                desc.config.rendering.enabled = true;
            }
        }
        if (mode == project_open_mode::SAFE_MODE && desc.project.has_value()) {
            // Here, where the description of every opening is made, also the one after a repair changed project.json.
            CONJURE_TRY(require_own_folders(desc.project->root_directory(), desc.project->assets_directory()));
            // The one switch of Safe Mode. The engine brings its own null script host, which keeps the script
            // components of a scene; a null host asked for here would count as one that may run scripts.
            desc.config.runsProjectCode = false;
            desc.config.scripting.useNullHost = false;
        }
        CONJURE_TRY(desc.config.validate());
        return desc;
    }

    core::result<void> editor_application::initialise(const editor_options &options, layer_factory uiFactory) {
        if (mInitialised) {
            return core::make_error(protocol_error_code::INVALID_REQUEST, "editor_application is already initialised");
        }
        mOptions = options;
        mUiFactory = std::move(uiFactory);
        mExecRequests.clear();
        mStartupProblem.clear();
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        mScripts = std::make_unique<script_build>(compiles_scripts(options), options.compileScripts.value_or(false));
#endif
        // Fail fast (decision D22): everything that can be wrong without an engine is checked before one starts.
        // The arguments and the project come first, so a bad flag or a missing project is still what is reported
        // when the command file is unusable as well. Only checked here, and the log file read from it: the
        // description the engine starts from is made further down, from the project the trust check lets through.
        // Inspect an old source file without granting trust, creating a cache, or starting its engine.
        // A malformed or unreadable file goes through the usual startup failure path.
        std::shared_ptr<const project_rename> rename = {};
        if (can_ask_about_trust(options) && !options.safeMode && !options.projectPath.empty()) {
            const auto file = engine::project::locate(options.projectPath);
            if (file.has_value() && file.value().filename() == engine::PROJECT_FILE_NAME) {
                const auto offer = project_rename::inspect(file.value());
                if (offer.has_value() && offer.value()) {
                    rename = offer.value();
                    mOptions.projectPath.clear();
                }
            }
        }
        if (!mOptions.headless) {
            mStartupSettings = peek_user_settings(settings_folder(mOptions));
        }
        CONJURE_TRY_ASSIGN(const engine::application_desc checked, make_startup_desc(mOptions));
        if (checked.project.has_value()) {
            // The user chose this file. A trust question must never rediscover a different sibling.
            mOptions.projectPath = checked.project->file_path();
        }
        // The log file opens once the arguments are known to be good, before the rest of the startup logs; the
        // engine joins this hold and keeps the file open after initialise() lets go of it. From here on every
        // refusal goes through refuse_startup, so the file says why the run ended.
        const log_file_hold logFile(checked.config.logFile);
        if (!mStartupProblem.empty()) {
            CONJURE_LOG_ERROR(LOG_EDITOR, "{}; the editor starts on the start screen", mStartupProblem);
        }
        if (!options.execFile.empty() && options.exportDirectory.empty()) {
            core::result<std::vector<protocol_request>> requests = headless_runner::load_command_file(options.execFile);
            if (!requests.has_value()) {
                // The file is an argument: BAD_ARGUMENTS is what conjure_editor's main turns into exit code 3.
                return refuse_startup(
                  logFile,
                  core::make_error(engine::engine_error::BAD_ARGUMENTS, requests.get_error().message())
                );
            }
            mExecRequests = std::move(requests).value();
        }
        // The last check that needs no engine (decision D27): starting the engine over a project loads the
        // project's native modules and its game assembly, so nothing of it may start before somebody answered.
        // Planned over mOptions, so a project that fell back to the start screen is not asked about.
        mTrust.set_store_file(options.trustStoreFile);
        core::result<startup_plan> planned = plan_startup(mOptions, mTrust, engine_settings());
        if (!planned.has_value()) {
            return refuse_startup(logFile, std::move(planned).get_error());
        }
        if (rename && options.trustProject) {
            // Left out of the plan above. The flag answers for it all the same, so only the rename is asked about.
            const auto trusted = mTrust.trust(rename->source.parent_path(), false, "command line");
            if (!trusted.has_value()) {
                return refuse_startup(logFile, trusted.get_error());
            }
        }
        startup_plan plan = std::move(planned).value();
        if (!plan.desc.project.has_value()) {
            mOptions.projectPath.clear();
        } else {
            mOptions.projectPath = plan.desc.project->root_directory();
        }
        core::result<void> booted = boot_engine(std::move(plan.desc));
        if (!booted.has_value()) {
            return refuse_startup(logFile, std::move(booted).get_error());
        }
        mContext->set_trust(&mTrust);
        mContext->set_trust_prompt_enabled(can_ask_about_trust(options));
        mContext->set_unrecorded_prompt_enabled(run_by_a_person(options));
        mContext->set_script_move_prompt_enabled(run_by_a_person(options));
        mContext->look_for_old_scripts();
        mContext->set_system_dialogs_enabled(run_by_a_person(options));
        mContext->set_unattended(!options.execFile.empty() || !options.exportDirectory.empty());
        if (rename) {
            CONJURE_TRY(mContext->offer_project_rename(std::move(rename)));
        } else if (mContext->raise_trust_prompt(plan.unanswered)) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "project trust: '{}' was not opened because nobody answered for it on this machine; the editor "
              "window asks, and project.trust followed by project.open opens it",
              editor_application_utf8_text(plan.unanswered)
            );
        }
        mServer = std::make_unique<protocol_server>(mContext->events());
        mContext->set_server(mServer.get());
        mContext->dispatcher().set_async_timeout_seconds(options.timeoutSeconds);
        const std::filesystem::path projectRoot =
          mContext->project() != nullptr ? mContext->project()->root_directory() : std::filesystem::path();
        const core::result<void> started = mServer->start(options, projectRoot);
        if (!started.has_value()) {
            if (options.headless) {
                return refuse_startup(logFile, started.get_error());
            }
            CONJURE_LOG_ERROR(
              LOG_EDITOR,
              "{}; the editor runs without the AI protocol server",
              started.get_error().message()
            );
        }
        remember_open_project();
        mInitialised = true;
        return core::result<void>::success();
    }

    int editor_application::run() {
        if (!mInitialised) {
            return static_cast<int>(engine::exit_code::INIT_FAILURE);
        }
        if (!mOptions.exportDirectory.empty()) {
            return run_export();
        }
        if (!mOptions.execFile.empty()) {
            return run_exec();
        }
        while (!mQuitRequested && !mEngine->is_quit_requested()) {
            const core::result<void> stepped = pump_frame();
            if (!stepped.has_value()) {
                CONJURE_LOG_ERROR(LOG_EDITOR, "frame failed: {}", stepped.get_error().to_string());
                mExitCode = static_cast<int>(engine::exit_code::RUNTIME_FAILURE);
                break;
            }
            // A headless session whose only transport is stdio has nobody left to serve once standard input
            // ended; a windowed editor, or one with a TCP server, keeps running for its other clients. An export
            // goes on without its client, so it is finished first. A quit asked for in the same frame keeps its own
            // exit code.
            const bool stdioOnly = mOptions.headless && mOptions.aiStdio && !mOptions.wants_tcp_server();
            const bool quitPending = mQuitRequested || mEngine->is_quit_requested();
            const bool isExporting = mContext != nullptr && mContext->export_cancel_flag() != nullptr;
            if (stdioOnly && !quitPending && !isExporting && mServer != nullptr && mServer->stdio_closed()) {
                CONJURE_LOG_INFO(LOG_EDITOR, "ai protocol: standard input closed; quitting");
                request_quit(static_cast<int>(engine::exit_code::OK));
            }
        }
        if (!mQuitRequested && mEngine->is_quit_requested()) {
            mExitCode = static_cast<int>(mEngine->current_exit_code());
        }
        return mExitCode;
    }

    core::result<void> editor_application::pump_frame() {
        if (mEngine == nullptr) {
            return core::make_error(protocol_error_code::INTERNAL, "no engine to pump");
        }
        CONJURE_TRY(mEngine->step_frame());
        ++mTicks;
        if (mOpening->activity()) {
            const auto &context = mEngine->context();
            // The first frame can precede the UI layer. A skipped acquire or refused present is not a picture,
            // and the pacer's VSync flag is no indication that the swapchain took one.
            bool presented = true;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            if (context.renderer != nullptr && context.window != nullptr) {
                presented = !context.window->is_minimised() && context.renderer->stats().presented;
            }
#endif
            if (mQuitRequested || mEngine->is_quit_requested()) {
                mOpening->end();
            } else if (mOpening->handoff(presented) && context.window != nullptr && !context.window->is_visible()) {
                context.window->show();
            }
        }
        if (mPendingProject.has_value()) {
            CONJURE_TRY(apply_pending_project_open());
        }
        return core::result<void>::success();
    }

    void editor_application::headless_tick() {
        if (mContext != nullptr) {
            mContext->tick();
        }
    }

    void editor_application::engine_starting(engine::engine_context &context) {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (mScripts != nullptr) {
            mScripts->attach(context);
        }
#else
        (void) context;
#endif
    }

    void editor_application::engine_stopping() {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (mScripts != nullptr) {
            mScripts->detach();
        }
#endif
        if (mContext != nullptr) {
            mContext->release_engine_work();
        }
    }

    void editor_application::shutdown() {
        mOpening->end();
        if (mServer != nullptr) {
            mServer->stop();
        }
        if (mContext != nullptr) {
            mContext->set_server(nullptr);
            if (!mContext->play().is_editing()) {
                // The play snapshot and the frozen undo stack refer to the live scene: leave play before the
                // engine tears it down.
                (void) mContext->play().stop();
            }
            auto autosave = scene_autosave::detach(*mContext);
            if (autosave && mQuitRequested && mExitCode == static_cast<int>(engine::exit_code::OK)) {
                autosave->retire();
            }
        }
        if (mEngine != nullptr) {
            // The context's module consumer must outlive the engine's module manager shutdown.
            mEngine->shutdown();
        }
        mContext.reset();
        mEngine.reset();
        mServer.reset();
        mInitialised = false;
    }

    void editor_application::request_quit(int exitCode) {
        mQuitRequested = true;
        mExitCode = exitCode;
        if (mEngine != nullptr) {
            mEngine->request_quit(engine::exit_code::OK);
        }
    }

    core::result<void> editor_application::request_open_project(
      const std::filesystem::path &directory,
      project_open_mode mode
    ) {
        if (mPendingRename || (mContext != nullptr && mContext->rename_prompt())) {
            return core::make_error(protocol_error_code::BUSY, "Finish the project rename first.");
        }
        CONJURE_TRY_ASSIGN(const auto target, engine::project::load(directory, engine::project_parse_warnings::QUIET));
        if (mode != project_open_mode::SAFE_MODE) {
            CONJURE_TRY(require_trusted(target.root_directory()));
        } else {
            // The restart asks again. Told here, whoever asked hears why, and the open project stays untouched.
            CONJURE_TRY(require_own_folders(target.root_directory(), target.assets_directory()));
        }
        mPendingProject = target.file_path();
        mPendingMode = mode;
        return core::result<void>::success();
    }

    core::result<void> editor_application::request_close_project() {
        if (mPendingRename || (mContext != nullptr && mContext->rename_prompt())) {
            return core::make_error(protocol_error_code::BUSY, "Finish the project rename first.");
        }
        mPendingProject = std::filesystem::path();
        mPendingMode = project_open_mode::TRUSTED;
        return core::result<void>::success();
    }

    core::result<void> editor_application::request_project_rename(
      std::shared_ptr<const project_rename> request,
      project_open_mode mode
    ) {
        if (!request || !can_ask_about_trust(mOptions) || mPendingProject || mContext == nullptr ||
            !mContext->play().is_editing() || mContext->imports().running() || mContext->script_compile_pending() ||
            !mContext->undo().prepare_local_change()) {
            return core::make_error(protocol_error_code::BUSY, "Finish the current action before renaming a project.");
        }
        // A running export is no reason to refuse: the person was asked about it, and it ends with its engine.
        const auto folder = request->source.parent_path();
        if (mode != project_open_mode::SAFE_MODE) {
            CONJURE_TRY(require_trusted(folder));
        } else {
            // The start would refuse it as well, but by then the file would have its new name.
            CONJURE_TRY(require_own_folders(folder, request->assets));
        }
        CONJURE_TRY(request->verify());
        mPendingProject = request->target;
        mPendingMode = mode;
        mPendingRename = std::move(request);
        return core::status::success();
    }

    bool editor_application::has_pending_project_open() const noexcept {
        return mPendingProject.has_value();
    }

    std::optional<core::json::document> editor_application::startup_scene_warning() const {
        if (mEngine == nullptr) {
            return std::nullopt;
        }
        const std::optional<core::error> &failure = mEngine->startup_scene_failure();
        if (!failure.has_value()) {
            return std::nullopt;
        }
        return core::json::object({
          {"code", "STARTUP_SCENE_FAILED"},
          {"message", std::string_view(failure->message())},
        });
    }

    bool editor_application::can_ask_about_trust(const editor_options &options) noexcept {
        return run_by_a_person(options);
    }

    core::result<startup_project> editor_application::resolve_startup_project(
      const editor_options &options,
      project_trust &trust
    ) {
        startup_project startup = {};
        if (options.projectPath.empty()) {
            return startup;
        }
        if (options.safeMode) {
            // Nothing of the project runs, so there is nothing to answer for.
            startup.open = options.projectPath;
            startup.mode = project_open_mode::SAFE_MODE;
            return startup;
        }
        if (options.trustProject) {
            CONJURE_TRY(trust.trust(options.projectPath, false, "command line"));
        }
        if (trust.is_trusted(options.projectPath)) {
            startup.open = options.projectPath;
            return startup;
        }
        if (!can_ask_about_trust(options)) {
            return not_trusted(options.projectPath);
        }
        // Somebody sits at a window: the editor starts without the project and asks there.
        startup.unanswered = options.projectPath;
        return startup;
    }

    core::result<startup_plan> editor_application::plan_startup(
      const editor_options &options,
      project_trust &trust,
      const editor_user_settings &settings
    ) {
        CONJURE_TRY_ASSIGN(const startup_project startup, resolve_startup_project(options, trust));
        startup_plan plan = {};
        // Over startup.open and nothing else, so a project nobody answered for has none of its modules or
        // scripts loaded, whatever --project named.
        CONJURE_TRY_ASSIGN(
          plan.desc,
          make_engine_desc(options, startup.open, engine::project_parse_warnings::LOG, startup.mode, settings)
        );
        plan.unanswered = startup.unanswered;
        return plan;
    }

    core::result<void> editor_application::require_trusted(const std::filesystem::path &projectPath) const {
        if (mTrust.is_trusted(projectPath)) {
            return core::result<void>::success();
        }
        return not_trusted(projectPath);
    }

    std::filesystem::path editor_application::user_config_directory_for(const editor_options &options) {
        if (!options.userConfigDirectory.empty()) {
            std::error_code error = {};
            const std::filesystem::path absolute = std::filesystem::absolute(options.userConfigDirectory, error);
            if (error) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "--user-config: the folder cannot be made absolute ({}); user settings and recent projects are kept "
                  "in memory only",
                  core::system_error_message(error)
                );
                return {};
            }
            // One spelling of the folder: lexically normal, without the trailing separator "conf/" would leave.
            std::filesystem::path normal = absolute.lexically_normal();
            if (!normal.has_filename() && normal.has_relative_path()) {
                normal = normal.parent_path();
            }
            return normal;
        }
        core::result<std::filesystem::path> directory = platform::user_config_directory();
        if (!directory.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "{}; user settings and recent projects are kept in memory only (pass --user-config <dir> to choose a "
              "folder)",
              directory.get_error().message()
            );
            return {};
        }
        return std::move(directory).value();
    }

    bool editor_application::records_recent_projects(const editor_options &options) noexcept {
        if (options.recordRecentProjects.has_value()) {
            return *options.recordRecentProjects;
        }
        return run_by_a_person(options);
    }

    bool editor_application::keeps_column_widths(const editor_options &options) noexcept {
        return run_by_a_person(options);
    }

    bool editor_application::falls_back_to_start_screen(const editor_options &options) noexcept {
        if (options.fallBackToStartScreen.has_value()) {
            return *options.fallBackToStartScreen;
        }
        return run_by_a_person(options);
    }

    bool editor_application::compiles_scripts(const editor_options &options) noexcept {
        return options.compileScripts.value_or(run_by_a_person(options));
    }

    core::result<engine::application_desc> editor_application::make_startup_desc(const editor_options &options) {
        const project_open_mode mode = options.safeMode ? project_open_mode::SAFE_MODE : project_open_mode::TRUSTED;
        auto desc = make_engine_desc(
          options, options.projectPath, engine::project_parse_warnings::QUIET, mode, engine_settings()
        );
        if (desc.has_value() || options.projectPath.empty() || !falls_back_to_start_screen(options)) {
            return desc;
        }
        // Only the project's own failure falls back, as conjure_editor's main tells exit code 2 from 3: the options
        // must make a configuration without the project, and the project must fail without any engine flag too.
        core::result<engine::application_desc> withoutProject = make_engine_desc(
          options, {}, engine::project_parse_warnings::LOG, project_open_mode::TRUSTED, engine_settings()
        );
        if (!withoutProject.has_value()) {
            return desc;
        }
        editor_options withoutFlags = options;
        withoutFlags.engineArguments.clear();
        const auto projectAlone = make_engine_desc(
          withoutFlags, options.projectPath, engine::project_parse_warnings::QUIET, mode
        );
        if (projectAlone.has_value()) {
            return desc;
        }
        auto reason = projectAlone.get_error();
        const auto file = engine::project::locate(options.projectPath);
        if (file.has_value() && file.value().filename() == engine::PROJECT_FILE_NAME) {
            // The engine says to open an old project in the editor. This is the editor, so say why it can't.
            const auto offer = project_rename::inspect(file.value());
            if (!offer.has_value()) {
                reason = offer.get_error();
            } else if (options.safeMode && offer.value() != nullptr) {
                const auto own = require_own_folders(file.value().parent_path(), offer.value()->assets);
                if (!own.has_value()) {
                    // A new name would not help.
                    reason = own.get_error();
                } else {
                    // Nobody is asked about the rename with this flag (initialise), so say what to do instead.
                    reason = core::make_error(
                      engine::engine_error::PROJECT_INVALID,
                      "The project file has an old name. Rename '{}' to '{}' to open the project in Safe Mode.",
                      editor_application_utf8_text(offer.value()->source),
                      editor_application_utf8_text(offer.value()->target.filename())
                    );
                }
            }
        }
        // initialise() logs the ERROR once the run's log file is held, so the file says why there is no project.
        mStartupProblem = std::format(
          "The project '{}' could not be opened: {}",
          editor_application_utf8_text(options.projectPath),
          reason.message()
        );
        mOptions.projectPath.clear();
        return withoutProject;
    }

    core::result<void> editor_application::start_engine(
      const std::filesystem::path &projectPath,
      project_open_mode mode
    ) {
        CONJURE_TRY_ASSIGN(
          engine::application_desc desc,
          make_engine_desc(mOptions, projectPath, engine::project_parse_warnings::LOG, mode, engine_settings())
        );
        if (desc.project.has_value() && desc.project->file_path() != projectPath) {
            return core::make_error(
              engine::engine_error::PROJECT_INVALID,
              "The selected file '{}' changed. Open the project again.", editor_application_utf8_text(projectPath)
            );
        }
        return boot_engine(std::move(desc));
    }

    core::result<void> editor_application::boot_engine(engine::application_desc desc) {
        const project_open_mode mode =
          desc.config.runsProjectCode ? project_open_mode::TRUSTED : project_open_mode::SAFE_MODE;
        if (desc.project.has_value()) {
            const auto project = desc.project->root_directory();
            if (mode != project_open_mode::SAFE_MODE) {
                // Every opening asked already, so that it can say why it refuses. This holds for one that forgot.
                CONJURE_TRY(require_trusted(project));
            }
            // The note of an interrupted move lies in the project. It names files to rename and says what goes into
            // them, so it is followed only when somebody answered for the project, in either mode: repaired before the
            // scan, the files keep their ids.
            bool repaired = false;
            if (mTrust.is_trusted(project)) {
                CONJURE_TRY_ASSIGN(
                  repaired,
                  undo_payload_store::repair_moves(project, desc.project->assets_directory(), mMoveWarnings)
                );
            } else if (undo_payload_store::has_interrupted_move(project)) {
                mMoveWarnings.push_back(std::format(
                  "An editor stopped while it was moving files in '{}'. Safe Mode leaves them where they are. Trust "
                  "the project and open it again to put them back.",
                  editor_application_utf8_text(project)
                ));
            }
            if (repaired) {
                const auto file = desc.project->file_path();
                CONJURE_TRY_ASSIGN(
                  desc,
                  make_engine_desc(mOptions, file, engine::project_parse_warnings::QUIET, mode, engine_settings())
                );
            }
        }
        if (mOpening->activity()) {
            desc.opening = mOpening->activity();
            // The name comes from the project that actually starts, including the fallback on a failed open.
            mOpening->follow(desc.project ? desc.project->game_name() : std::string_view(), nullptr);
            desc.opening->placed = [this](const engine::engine_context &context) {
                const auto *project = context.project;
                mOpening->follow(project != nullptr ? project->game_name() : std::string_view(), context.window);
            };
        }
        std::unique_ptr<engine::application> engine = std::make_unique<engine::application>(std::move(desc));
#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
        if (!mOptions.headless) {
            engine->layers().push_layer(std::make_unique<engine::imgui_layer>());
        }
#endif
#if defined(CONJURE_EDITOR_WITH_BINDINGS) && CONJURE_EDITOR_WITH_BINDINGS
        // Startup step 16 (docs 3.1, 06_engine_loop.md 3.4): the bindings fill the non-core native table before
        // scripting's post_startup loads the game assembly. A no-op when scripting is off, so --no-scripting
        // keeps working; on the null host it fills the same table conjure_runtime gets.
        engine->add_subsystem(std::make_unique<bindings::scripting_bindings_subsystem>());
#endif
        engine->layers().push_layer(std::make_unique<editor_tick_layer>(*this));
        CONJURE_TRY(engine->initialise());
        if (mContext == nullptr) {
            mContext = std::make_unique<editor_context>(*engine, this, display_mode_for(mOptions));
            // Here rather than earlier: the context's console sink now records the warnings of the load, and the
            // UI layer created below already finds the settings.
            load_user_configuration();
        } else {
            mContext->rebind(*engine);
            mContext->look_for_old_scripts();
        }
        if (run_by_a_person(mOptions)) {
            scene_autosave::begin(*mContext);
        }
        for (const auto &warning : mMoveWarnings) {
            CONJURE_LOG_WARN(LOG_EDITOR, "{}", warning);
        }
        mMoveWarnings.clear();
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        if (mScripts != nullptr) {
            mContext->set_scripts(mScripts.get());
            mScripts->bind(*mContext);
        }
#endif
        const auto restored = mContext->restored_exports();
        restored->clear();
        if (mContext->project() != nullptr && mode != project_open_mode::SAFE_MODE) {
            // The note lies in the project and can name any folder of the machine: only a trusted one is believed.
            repair_noted_export(mContext->project()->root_directory(), *restored);
        }
        if (mode == project_open_mode::SAFE_MODE) {
            CONJURE_LOG_INFO(LOG_EDITOR, "the project is open in Safe Mode: its scripts and modules are off");
        }
        if (!mOptions.headless && mUiFactory) {
            std::unique_ptr<engine::layer> ui = mUiFactory(*mContext);
            if (ui != nullptr) {
                engine->layers().push_layer(std::move(ui));
            }
        }
        mEngine = std::move(engine);
        return core::result<void>::success();
    }

    core::result<void> editor_application::apply_pending_project_open() {
        // Empty when the open project closes and no other follows.
        const std::filesystem::path next = *mPendingProject;
        const std::string_view command = next.empty() ? "project.close" : "project.open";
        mPendingProject.reset();
        const auto rename = std::exchange(mPendingRename, {});
        const project_open_mode mode = std::exchange(mPendingMode, project_open_mode::TRUSTED);
        // Asked again, before anything of the running engine is touched: the answer may have been revoked since
        // the request was accepted (project.revoke_trust in the same frame, another editor of this user). So may the
        // assets folder, which the start of Safe Mode checks only after the rename.
        auto allowed = core::result<void>::success();
        if (mode != project_open_mode::SAFE_MODE && !next.empty()) {
            allowed = require_trusted(next.parent_path());
        } else if (rename) {
            allowed = require_own_folders(next.parent_path(), rename->assets);
        }
        if (!allowed.has_value()) {
            CONJURE_LOG_WARN(LOG_EDITOR, "project.open dropped: {}", allowed.get_error().message());
            warn_project_open_failed(
              mContext.get(),
              next.parent_path(),
              std::format("project.open was dropped: {}", allowed.get_error().message())
            );
            mStartupProblem = allowed.get_error().message();
            return core::result<void>::success();
        }
        if (rename) {
            if (mQuitRequested || mEngine->is_quit_requested() || !mContext->play().is_editing() ||
                mContext->imports().running() || mContext->script_compile_pending() ||
                !mContext->undo().prepare_local_change()) {
                mStartupProblem = "Project rename cancelled. Finish the current action first.";
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", mStartupProblem);
                return core::status::success();
            }
            const auto committed = rename->commit();
            if (!committed.has_value()) {
                mStartupProblem = std::format(
                  "Check '{}' and '{}'. {}", editor_application_utf8_text(rename->source),
                  editor_application_utf8_text(next), committed.get_error().message()
                );
                CONJURE_LOG_WARN(LOG_EDITOR, "{}", mStartupProblem);
                warn_project_open_failed(mContext.get(), next.parent_path(), mStartupProblem);
                return core::status::success();
            }
            CONJURE_LOG_INFO(LOG_EDITOR, "Renamed the project file to '{}'.", editor_application_utf8_text(next));
        }
        mOpening->restart(mEngine->context().window);
        // The user moved on from the project that could not be opened: the next start screen does not repeat it.
        mStartupProblem.clear();
        const auto previous = mContext != nullptr && mContext->project() != nullptr
          ? mContext->project()->file_path() : std::filesystem::path();
        const project_open_mode previousMode = mContext != nullptr && mContext->safe_mode()
          ? project_open_mode::SAFE_MODE : project_open_mode::TRUSTED;
        // What a failure is about: the project asked for, or the one that was to close.
        const std::filesystem::path &concerned = next.empty() ? previous : next;
        if (next.empty()) {
            CONJURE_LOG_INFO(LOG_EDITOR, "closing project '{}'", editor_application_utf8_text(previous));
        } else {
            CONJURE_LOG_INFO(LOG_EDITOR, "opening project '{}'", editor_application_utf8_text(next));
        }
        // The log file outlives the engine it was opened for: the next engine continues it, and what is logged
        // in between (a failed start, the fall-back to the previous project) reaches it too.
        const log_file_hold logFile(mEngine->desc().config.logFile);
        if (mContext != nullptr && !mContext->play().is_editing()) {
            // As in shutdown(): the play snapshot and the frozen undo stack refer to the old engine's scene, and
            // rebind keeps the play controller, so no play session may cross the restart.
            (void) mContext->play().stop();
        }
        // Hold the old copy until the switch succeeds. On failure the fallback can offer it.
        auto autosave = mContext ? scene_autosave::detach(*mContext) : nullptr;
        // Let go of the copies nobody has answered for. Opening the same project again looks for them.
        while (autosave && autosave->offer()) {
            autosave->later();
        }
        mEngine->shutdown();
        // Opening the same project or falling back to it repairs pending moves before rebind().
        // End the old history now so that repair can acquire this editor's own session lock.
        if (mContext != nullptr) {
            mContext->play().drop_file_edits();
            mContext->undo().clear();
            mContext->undo_payloads().close_session();
        }
        std::unique_ptr<engine::application> old = std::move(mEngine);
        core::result<void> started = start_engine(next, mode);
        if (!started.has_value()) {
            autosave.reset();
            CONJURE_LOG_ERROR(
              LOG_EDITOR,
              "{} '{}' failed: {}",
              command,
              editor_application_utf8_text(concerned),
              started.get_error().to_string()
            );
            const std::string failure = rename
              ? std::format("The file was renamed to '{}'. {}", editor_application_utf8_text(next),
                  started.get_error().message())
              : started.get_error().message();
            // Back to the project that was open, asked again like any other opening: its answer may have been
            // revoked while it was open, and starting it loads its modules and game assembly once more. One that was
            // in Safe Mode comes back in Safe Mode.
            std::filesystem::path fallback = previous;
            if (!fallback.empty() && previousMode != project_open_mode::SAFE_MODE &&
                !require_trusted(fallback.parent_path()).has_value()) {
                CONJURE_LOG_WARN(
                  LOG_EDITOR,
                  "the previous project '{}' is no longer trusted; the editor goes on without a project",
                  editor_application_utf8_text(fallback)
                );
                fallback.clear();
            }
            // Before the engine and its window layer start: the start screen reads it once, and the workspace of the
            // project from before says it in a message.
            mStartupProblem = failure;
            started = start_engine(fallback, previousMode);
            if (!started.has_value()) {
                // Logged here, while the hold above keeps the log file: no engine holds it any more, so what the
                // caller logs about the returned error reaches the console only.
                CONJURE_LOG_ERROR(
                  LOG_EDITOR,
                  "the previous project '{}' did not start again either: {}; the editor quits",
                  editor_application_utf8_text(fallback),
                  started.get_error().to_string()
                );
                // Best effort: the editor quits after this frame, so the warning reaches a client only if the
                // server still flushes.
                warn_project_open_failed(
                  mContext.get(),
                  concerned.parent_path(),
                  std::format(
                    "{} failed: {}; the previous project did not start again either ({}); the editor quits",
                    command,
                    failure,
                    started.get_error().message()
                  )
                );
                request_quit(EXIT_STARTUP_FAILURE);
                return started;
            }
            mOptions.projectPath = fallback.parent_path();
            warn_project_open_failed(
              mContext.get(),
              concerned.parent_path(),
              fallback.empty()
                ? std::format("{} failed: {}; the editor goes on without a project", command, failure)
                : std::format(
                    "{} failed: {}; the previous project '{}' is open again",
                    command,
                    failure,
                    editor_application_utf8_text(fallback)
                  )
            );
        } else {
            if (autosave) {
                autosave->retire();
            }
            mOptions.projectPath = next.parent_path();
            remember_open_project();
        }
        old.reset();
        if (mServer != nullptr && mContext != nullptr) {
            // The session files under <project>/.conjure (ai_port and the two token files) and the audit log
            // follow the open project: the previous project's session files are removed, the new ones name the
            // port and the tokens, and later commands are recorded in the new project.
            mServer->set_project_root(
              mContext->project() != nullptr ? mContext->project()->root_directory() : std::filesystem::path()
            );
        }
        if (mContext != nullptr) {
            mContext->events().emit(
              editor_event::SCENE_LOADED,
              core::json::object({
                {"path", std::string_view(mContext->scene_path())},
                {"project", editor_application_utf8_text(mOptions.projectPath)},
              })
            );
            // The clients of the session outlive the restart: they hear at once that the project they now work
            // in started without its startup scene (the runner's first line covers the first start only).
            if (std::optional<core::json::document> warning = startup_scene_warning(); warning.has_value()) {
                (void) mContext->events().emit(editor_event::WARNING, std::move(*warning));
            }
        }
        return core::result<void>::success();
    }

    int editor_application::run_export() {
        protocol_request request = {};
        request.id = make_id(0);
        request.command = "project.export";
        // A path on the command line is relative to the working directory, as in every shell; project.export
        // would read a relative one against the project root (04_editor.md D24), so both go in absolute.
        request.args = core::json::object({{"directory", working_directory_path(mOptions.exportDirectory)}});
        if (!mOptions.exportDistribution.empty()) {
            request.args.set("distributionDirectory", working_directory_path(mOptions.exportDistribution));
        }
        if (mOptions.exportOverwrite) {
            request.args.set("overwrite", true);
        }
        request.args.set("checkStartup", mOptions.checkStartup);
        std::optional<protocol_response> captured = std::nullopt;
        const u32 clientId = mContext->events().register_client({});
        mContext->register_response_sink(clientId, [&captured](const protocol_response &response) {
            captured = response;
        });
        request.clientId = clientId;
        std::optional<protocol_response> response = mContext->dispatcher().dispatch(request);
        while (!response.has_value() && !captured.has_value()) {
            const core::result<void> stepped = pump_frame();
            if (!stepped.has_value()) {
                break;
            }
        }
        if (!response.has_value()) {
            response = captured;
        }
        mContext->unregister_response_sink(clientId);
        mContext->events().unregister_client(clientId);
        if (!response.has_value() || !response->ok) {
            std::cerr << "export failed: " << (
              response.has_value() ? response->errorMessage : std::string("no response")
            ) << '\n';
            return 1;
        }
        std::cout << serialise(*response) << '\n';
        return 0;
    }

    int editor_application::run_exec() {
        // initialise() read and parsed the file before the engine started; all that can still fail is the output.
        headless_runner runner = {};
        const core::result<exec_summary> summary = runner.run(*this, mOptions, mExecRequests);
        if (!summary.has_value()) {
            std::cerr << summary.get_error().message() << '\n';
            return static_cast<int>(engine::exit_code::RUNTIME_FAILURE);
        }
        return summary.value().exitCode;
    }

    const editor_user_settings &editor_application::engine_settings() const noexcept {
        return mContext != nullptr ? mContext->user_settings() : mStartupSettings;
    }

    void editor_application::load_user_configuration() {
        std::filesystem::path directory = user_config_directory_for(mOptions);
        user_settings_load loaded = load_user_settings(directory);
        mContext->set_user_config_directory(std::move(directory));
        mContext->set_user_settings(std::move(loaded.settings));
        mContext->set_keeps_column_widths(keeps_column_widths(mOptions));
    }

    void editor_application::remember_open_project() {
        if (mContext == nullptr || !records_recent_projects(mOptions)) {
            return;
        }
        const engine::project *project = mContext->project();
        if (project == nullptr) {
            return;
        }
        // The project's own root (absolute, lexically normal), not the argument it was opened with, which may be
        // relative or spelled differently.
        const std::filesystem::path &root = project->root_directory();
        const std::string &name = project->description().name;
        const i64 openedAt = std::chrono::duration_cast<std::chrono::seconds>(
          std::chrono::system_clock::now().time_since_epoch()
        ).count();
        editor_user_settings &settings = mContext->user_settings();
        if (mContext->user_config_directory().empty()) {
            // No folder to keep the list in (user_config_directory_for warned once): the list of this session still
            // gets the project. A root that is not absolute cannot be listed at all, so that failure is ignored.
            (void) add_recent_project(settings, root, name, openedAt);
            return;
        }
        core::result<editor_user_settings> recorded = record_recent_project(
          mContext->user_config_directory(),
          root,
          name,
          openedAt
        );
        if (!recorded.has_value()) {
            CONJURE_LOG_WARN(
              LOG_EDITOR,
              "recent projects: the project could not be recorded ({}); only this session lists it",
              recorded.get_error().to_string()
            );
            (void) add_recent_project(settings, root, name, openedAt);
            return;
        }
        // Only the list is taken from the file: another editor may have chosen another theme meanwhile, and this one
        // keeps showing its own until the user changes it here.
        settings.recentProjects = std::move(recorded).value().recentProjects;
    }
}
