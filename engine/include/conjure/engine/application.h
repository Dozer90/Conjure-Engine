#pragma once

#include "conjure/engine/application_desc.h"
#include "conjure/engine/aspect_ratio.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/engine_subsystem.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/exit_code.h"
#include "conjure/engine/fixed_step_clock.h"
#include "conjure/engine/frame_stats.h"
#include "conjure/engine/game_screen.h"
#include "conjure/engine/layer_stack.h"
#include "conjure/engine/project.h"
#include "conjure/engine/ui_event_router.h"

#include "conjure/core/api.h"
#include "conjure/core/clock.h"
#include "conjure/core/error.h"
#include "conjure/core/image.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/types.h"
#include "conjure/ecs/entity.h"
#include "conjure/modules/module_service.h"
#include "conjure/modules/module_types.h"
#include "conjure/platform/event.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

// The application (docs/design/06_engine_loop.md 1, 3, 4.2): one object that owns every module object
// (through engine_services), starts them in the documented order with reverse unwind on failure, drives
// one frame per step_frame() and exposes the engine_context service table. Headless is configuration, not
// a code path: tests, servers, the editor's step button and the runtime all go through step_frame().
//
//   application_desc desc = {};
//   desc.config = engine_config::headless_defaults();
//   application app(std::move(desc));
//   CONJURE_REQUIRE_OK(app.initialise());
//   CONJURE_REQUIRE_OK(app.step_frame());
//   app.shutdown();

namespace conjure::engine {

    class frame_loop;
    class frame_pacer;
    class main_thread_queue;
    struct engine_services;

    enum class application_state : u8 {
        CREATED,
        STARTING,
        RUNNING,
        STOPPING,
        STOPPED
    };

    /// <summary>
    /// Pause is a simulation mode, not timeScale == 0 (D10): PAUSED skips the fixed loop and every
    /// UPDATE / LATE_UPDATE system without RUNS_WHILE_PAUSED while TRANSFORM, SYNC and EXTRACT keep running.
    /// </summary>
    enum class simulation_mode : u8 {
        RUNNING,
        PAUSED,
        STEP_ONCE
    };

    /// <summary>
    /// The enumerator name of a state ("RUNNING").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(application_state state) noexcept;

    /// <summary>
    /// The enumerator name of a mode ("PAUSED").
    /// </summary>
    [[nodiscard]] CONJURE_API std::string_view to_string(simulation_mode mode) noexcept;

    /// <summary>
    /// The most fixed steps a step_fixed frame runs when the time scale is above one and the request asked for no
    /// more than this: the editor's play.step bound, so a game's huge time scale cannot turn one Step into billions of
    /// steps on the main thread.
    /// </summary>
    inline constexpr u32 MAX_SCALED_FIXED_STEPS = 100000;

    class CONJURE_API application {
        public:
            CONJURE_MODULE_SERVICE(conjure::engine::application);

        private:
            friend class frame_loop;

            /// <summary>
            /// A subsystem a module handed over and the engine did not take (add_subsystem).
            /// </summary>
            struct refused_subsystem {
                modules::module_id module = {};
                std::unique_ptr<engine_subsystem> subsystem = nullptr;
            };

            application_desc mDesc;                                     // no default: moved in by the constructor
            engine_context mContext = {};
            engine_time mTime = {};
            fixed_step_clock mFixedClock = {};
            layer_stack mLayers = {};
            frame_stats mStats = {};
            std::unique_ptr<main_thread_queue> mMainThreadQueue{};
            std::vector<std::unique_ptr<engine_subsystem>> mSubsystems = {};       // startup order
            std::vector<std::unique_ptr<engine_subsystem>> mUserSubsystems = {};   // added before initialise()
            std::vector<refused_subsystem> mRefusedSubsystems = {};     // kept until their module's code is done
            std::unique_ptr<engine_services> mServices{};                           // owns every module object
            // The runtime components startup step 5 holds for this application, in table order; it lets them go
            // after the subsystems stop.
            std::vector<core::runtime_component> mRuntimeComponents = {};
            std::unique_ptr<frame_loop> mFrameLoop{};
            std::unique_ptr<frame_pacer> mPacer{};
            std::unique_ptr<core::clock> mOwnedClock = nullptr;
            core::clock *mClock = nullptr;
            std::optional<core::error> mStartupSceneFailure = std::nullopt;         // step 20 of the last start
            ui_event_router *mUiRouter = nullptr;                       // not owned; frame step 3 offers it events
            game_ui_surface mGameUiSurface = {};
            game_picture mGamePicture = {};                             // where a host shows the game; no area = none
            aspect_ratio mGameAspectRatio = {};                         // an editor's, for a game it shows nowhere
            game_screen mFramedScreen = {};                             // take_framed_screen's; default without bars
            std::vector<platform::input_event> mGameInput = {};         // game only, after the window pump
            math::vec2 mSentPointer = math::vec2(0.0f);
            u64 mGameInputGeneration = 0;
            bool mSentInputActive = false;
            bool mUsingSentPointer = false;
            bool mInUiCallback = false;
            // While a host has the game's cursor: the mode the game asked for last.
            std::optional<platform::cursor_mode> mReleasedCursor = std::nullopt;
            bool mGameDisabledCursor = false;   // distinguish the game's lock from a host's number drag or flight
            application_state mState = application_state::CREATED;
            simulation_mode mSimulationMode = simulation_mode::RUNNING;
            exit_code mExitCode = exit_code::OK;
            ui_capture_flags mUiCapture = ui_capture_flags::NONE;      // settled after frame step 3's last event
            usize mStartedSubsystemCount = 0;
            usize mUserSubsystemBegin = 0;                              // first user subsystem in mSubsystems
            usize mUserSubsystemCount = 0;                              // user subsystems moved in at initialise()
            f64 mForcedStepCarry = 0.0;                                 // fraction of a step scaled step_fixed owes
            u32 mPendingFixedSteps = 0;                                 // step_fixed(): steps the next frame runs
            f32 mPendingTimeScale = 1.0f;                               // request_time_scale(): the next frame's scale
            bool mFixedStepsPending = false;
            bool mTimeScalePending = false;
            bool mQuitRequested = false;
            bool mInFrame = false;

        public:
            explicit application(application_desc desc);

            /// <summary>
            /// Shuts down when the owner forgot (shutdown is idempotent).
            /// </summary>
            ~application();

            application(const application &) = delete;
            application &operator=(const application &) = delete;

        public:
            /// <summary>
            /// Starts every subsystem in the documented order (3.4). On the first failure the already-started
            /// subsystems are shut down in reverse and the error is returned; the object is then reusable.
            /// ALREADY_INITIALISED when the state is not CREATED or STOPPED. Step 1 holds engine_config::logFile
            /// with core::log::hold_log_file until the failure or shutdown(): a file a host holds as well (the
            /// editor across a project restart) goes on through the host's sink, and a file the process held
            /// before (an earlier start of this or another application) is appended to instead of emptied.
            /// </summary>
            [[nodiscard]] core::result<void> initialise();

            /// <summary>
            /// Runs exactly one frame (3.1). Public so tests, the editor step button and the AI command server
            /// drive the same code as run(). Returns an error only for unrecoverable runtime failures;
            /// NOT_INITIALISED (asserted) when the application is not RUNNING.
            /// </summary>
            [[nodiscard]] core::result<void> step_frame();

            /// <summary>
            /// As step_frame(), but deltaSeconds replaces the clock / forced delta for this frame (tests, R13),
            /// except on the first frame, which always runs exactly fixedDeltaSeconds so a run is deterministic
            /// from frame 0 (06 2.1). The value is clamped like any frame delta: a negative or non-finite delta
            /// is a zero-length frame.
            /// </summary>
            [[nodiscard]] core::result<void> step_frame(f64 deltaSeconds);

            /// <summary>
            /// Editor play.step: the next frame ignores the clock, takes fixedSteps * fixedDeltaTime as its unscaled
            /// delta (never clamped) and leaves the mode PAUSED afterwards (R13). The step honours the time scale: the
            /// frame runs floor(fixedSteps * timeScale + carry) fixed steps, and carries the fraction of a step left
            /// over to the next forced frame, so a run of forced frames advances fixedTime by the same scaled time as
            /// time, to within one fixed step. Paused frames still advance time and not fixedTime. At a time scale of
            /// zero the frame advances nothing. At a scale of one or less the count is exact, with no step cap. Above
            /// one it stops at the larger of fixedSteps and MAX_SCALED_FIXED_STEPS: a frame cut short there drops the
            /// rest and the carried fraction, sets engine_time::droppedFixedTime and logs a WARN, so fixedTime falls
            /// behind time by what it dropped.
            /// </summary>
            void step_fixed(u32 fixedSteps) noexcept;

            /// <summary>
            /// Drops a step_fixed request the next frame has not consumed yet, so that frame runs as the
            /// simulation mode says, and the fraction of a step scaled forced steps carried. Editor play.stop
            /// calls it: a forced step overrides PAUSED, and a step left behind would run the simulation over the
            /// restored editing scene. Without a request it only drops the carried fraction.
            /// </summary>
            void cancel_fixed_steps() noexcept;

            /// <summary>
            /// True from step_fixed() until the frame that runs it has taken the request (its step 1), or until
            /// cancel_fixed_steps(). Once it is false after a step_fixed(), the forced frame has run or is running.
            /// The editor's play.step answers on it: under the scaled rule the frame may run no fixed step at all.
            /// </summary>
            [[nodiscard]] bool fixed_steps_pending() const noexcept {
                return mFixedStepsPending;
            }

            /// <summary>
            /// Frames until quit or maxFrames, then shutdown(). Returns the process exit code; a step_frame
            /// failure logs, sets RUNTIME_FAILURE and stops. INIT_FAILURE when the application was never
            /// initialised (the caller forgot initialise()).
            /// </summary>
            [[nodiscard]] int run();

            /// <summary>
            /// Shutdown in the documented order (3.5). Idempotent; a CREATED application has nothing to do.
            /// </summary>
            void shutdown();

            /// <summary>
            /// Asks run() to stop after the current frame; the first code wins unless a later one is worse
            /// (OK &lt; INIT_FAILURE &lt; RUNTIME_FAILURE &lt; ... in enumerator order).
            /// </summary>
            void request_quit(exit_code code = exit_code::OK) noexcept;

            [[nodiscard]] bool is_quit_requested() const noexcept {
                return mQuitRequested;
            }

            /// <summary>
            /// Thread-safe. The task runs on the main thread before the next FRAME_BEGIN (frame step 4); a
            /// task posted during the drain runs in the next frame. Pending tasks are dropped at shutdown.
            /// </summary>
            void post_to_main_thread(std::function<void()> task);

            /// <summary>
            /// An executable adds its subsystems before initialise() only; afterwards the call asserts and is
            /// ignored. A null pointer asserts and is ignored. Startup order (06 3.4): the built-in adapters, the
            /// modules step (15), then the ones added here in push order (step 16); shutdown reverses it.
            /// A module cannot add one yet (issue #351): called from a module's entry or onActivated, through the
            /// application service, the subsystem never starts and the module's load fails with a message that says
            /// so (module_manager::refuse_loading). The object lives until the module has run its last code, so the
            /// rest of the module's entry or onActivated and its onDeactivating may still use it.
            /// </summary>
            void add_subsystem(std::unique_ptr<engine_subsystem> subsystem);

            /// <summary>
            /// Makes the next frameCount render_frame results fail with 'error' (the renderer still runs; its
            /// result is replaced). Drives the failure rules of 06 section 6 in headless tests the way
            /// rhi::device::simulate_device_loss() drives device loss. Ignored (asserted) when not RUNNING;
            /// no effect without a renderer.
            /// </summary>
            void inject_render_failure(core::error error, u32 frameCount);

            /// <summary>
            /// Reads the off-screen target of a headless runtime back as an RGBA8 image of
            /// rendering.offscreenWidth x offscreenHeight: what the latest frame that drew a camera view or the game
            /// UI with no camera left in it, with rendering.offscreenDebugView applied to camera views. With no camera
            /// the game UI draws on the picture cleared to opaque black; a frame with neither a camera nor game UI
            /// leaves the target as it was, so the image is the older picture. Waits for the GPU. Main thread only
            /// (asserted on every call). Fails with core UNSUPPORTED in a build without the renderer
            /// (CONJURE_WITH_RENDERER off); engine_error::NOT_AVAILABLE when there is no target (not RUNNING,
            /// rendering off, the null device, a 0 x 0 size, the editor); core INVALID_STATE while no frame has drawn
            /// into the target (before the first step_frame, or neither a camera nor game UI so far); otherwise with
            /// what renderer::read_back fails with (DEVICE_LOST among others).
            /// </summary>
            [[nodiscard]] core::result<core::image> read_back_offscreen();

            /// <summary>
            /// Sets engine_time::timeScale from the next frame on, and the configured scale with it; negative and
            /// non-finite values (NaN, infinity) become zero. The call wins over a request_time_scale or
            /// restore_configured_time_scale made before it that no frame has applied yet: that request is dropped.
            /// </summary>
            void set_time_scale(f32 timeScale) noexcept;

            /// <summary>
            /// Requests engine_time::timeScale for the frames from the next one on (docs/design/19_ui_system.md 4.6,
            /// D37): the frame loop applies it at frame step 1, before begin_frame reads the scale, so the running
            /// frame keeps the scale it started with. Unlike set_time_scale, the configured scale
            /// (engine_config::time.timeScale) is left alone, so restore_configured_time_scale can return to it. The
            /// last request before a frame starts wins. A game's script sets it (time_set_scale) to pause or slow
            /// its world; UPDATE still runs at a scale of 0, with no fixed steps. Fails with core INVALID_ARGUMENT,
            /// and changes nothing, for a negative or non-finite scale. Main thread only.
            /// </summary>
            [[nodiscard]] core::result<void> request_time_scale(f32 timeScale);

            /// <summary>
            /// Queue 1 to 4096 births at the current pose for the next fixed step.
            /// A disabled emitter or a time scale of zero ignores the request.
            /// A dead entity or a missing component is an error. Main thread only.
            /// </summary>
            [[nodiscard]] core::result<void> emit_particles(ecs::entity owner, u32 count);

            /// <summary>Override local points until reset with an empty span. Main thread only.</summary>
            [[nodiscard]] core::result<void> set_line_points(ecs::entity owner, std::span<const math::vec3> points);

            /// <summary>Forget this object's live trail, for instance after a warp. Main thread only.</summary>
            [[nodiscard]] core::result<void> clear_trail(ecs::entity owner);

            /// <summary>
            /// Requests the configured scale (engine_config::time.timeScale) for the frames from the next one on,
            /// replacing any pending request: the editor's Play and Stop call it, so a game's last time scale never
            /// outlives its play session. Main thread only.
            /// </summary>
            void restore_configured_time_scale() noexcept;

            /// <summary>
            /// The scale the next frame runs at: a request no frame has applied yet, else the current scale
            /// (engine_time::timeScale). A script reads it so a scale set in the frame it runs in shows at once.
            /// </summary>
            [[nodiscard]] f32 pending_time_scale() const noexcept {
                return mTimeScalePending ? mPendingTimeScale : mTime.timeScale;
            }

            void set_simulation_mode(simulation_mode mode) noexcept;

            /// <summary>
            /// Installs the router frame step 3 offers every event the layer stack did not consume, before the input
            /// state sees it (docs/design/19_ui_system.md 4.2); nullptr removes it. Not owned: whoever installs a
            /// router removes it before destroying it, and shutdown() removes it too. Without a router no event is
            /// consumed after the layers and ui_capture() is NONE. Main thread only; a router may remove itself
            /// from inside its own route_event.
            /// </summary>
            void set_ui_event_router(ui_event_router *router) noexcept;

            /// <summary>
            /// Sends one event to the game at frame step 3, after window events. It goes through the game's bars
            /// and UI, bypassing the editor's layers. Positions use logical window coordinates. Main thread only.
            /// </summary>
            void queue_game_input(const platform::input_event &event);

            /// <summary>
            /// Drops waiting events and releases controls in both the game UI and gameplay. Main thread only.
            /// </summary>
            void clear_game_input() noexcept;

            /// <summary>
            /// A delayed release belongs only to the generation in which its press was sent.
            /// </summary>
            [[nodiscard]] u64 game_input_generation() const noexcept {
                return mGameInputGeneration;
            }

            /// <summary>
            /// The router set_ui_event_router installed; nullptr without one. The game UI runtime reads it when it
            /// shuts down, so it removes only its own router and never one a later installer put in its place.
            /// </summary>
            [[nodiscard]] ui_event_router *current_ui_event_router() const noexcept {
                return mUiRouter;
            }

            /// <summary>
            /// The capture flags the router settled after this frame's last pumped event (frame step 3); NONE without
            /// a router, before the first frame and after shutdown(). Gameplay reads them to skip input the game UI
            /// holds.
            /// </summary>
            [[nodiscard]] ui_capture_flags ui_capture() const noexcept {
                return mUiCapture;
            }

            /// <summary>
            /// Sets where the game's picture sits in the window and how window coordinates map to its pixels (19
            /// 14.8): the editor's Game panel sets a PICTURE surface every frame it draws while a game runs (PLAYING
            /// or PAUSED) and a HIDDEN one while it is hidden or closed, has no area, or no game runs (editing). A
            /// runtime never sets it and keeps the WINDOW surface, the game's whole picture (current_game_screen);
            /// shutdown() restores WINDOW. Main thread only.
            /// </summary>
            void set_game_ui_surface(const game_ui_surface &surface) noexcept;

            /// <summary>
            /// Extracts this frame's editor views from a separate, already posed world sharing this
            /// application's registry. Keeps the document alive until extraction, even on a Back click.
            /// </summary>
            void preview_world(std::shared_ptr<ecs::world> preview);

            /// <summary>
            /// The surface set_game_ui_surface last set; WINDOW by default.
            /// </summary>
            [[nodiscard]] const game_ui_surface &current_game_ui_surface() const noexcept {
                return mGameUiSurface;
            }

            /// <summary>
            /// Sets where a host shows the game's picture in the window and its size in pixels, which
            /// current_game_screen() reports from then on: the editor's Game panel sets it every frame it is open,
            /// also while editing and behind another tab, so a game that starts reads the size it is shown at. Until
            /// the panel was open once, the screen is the editor's window. A picture stays until the next call: a
            /// closed panel's last one remains the game's screen. A picture without
            /// area gives the screen back to the window, as a runtime, which never calls this, has it; shutdown()
            /// does so too. Main thread only.
            /// </summary>
            void set_game_picture(const game_picture &picture) noexcept;

            /// <summary>
            /// Sets the ratio current_game_screen() frames an editor's window to while no host shows the game's
            /// picture. A headless editor, which has no Game panel, sets its project's every frame, so scripts, picking
            /// and the game UI measure in the picture an exported game has in a window of that size. A runtime frames
            /// to window.aspectRatio and never calls this; shutdown() clears it. Main thread only.
            /// </summary>
            void set_game_aspect_ratio(const aspect_ratio &ratio) noexcept;

            /// <summary>
            /// The screen of the game as it is now: the picture set_game_picture set, else a headless runtime's
            /// off-screen target (rendering.offscreenWidth x offscreenHeight, its corner at the window's), else the
            /// window's framebuffer. The last two are framed (framed_screen), in a runtime to window.aspectRatio and in
            /// an editor to set_game_aspect_ratio's; a host frames its picture before it sets it. Scripts, camera
            /// picking, the game UI and debug text all take the size of the picture and the map from window coordinates
            /// from here. Main thread only.
            /// </summary>
            [[nodiscard]] game_screen current_game_screen() const noexcept;

            /// <summary>
            /// The cursor mode the game asks for (Input.CursorMode). It is the window's at once, unless
            /// release_game_cursor() took the cursor from the game: then it is kept for return_game_cursor() and the
            /// call succeeds. Repeating NORMAL leaves a host's pointer lock alone. Fails as window::set_cursor_mode
            /// does, and with NOT_AVAILABLE before initialise(). Main thread only.
            /// </summary>
            [[nodiscard]] core::result<void> set_game_cursor_mode(platform::cursor_mode mode);

            /// <summary>
            /// The mode the game has: the one it last asked for while its cursor is released, else the window's.
            /// </summary>
            [[nodiscard]] platform::cursor_mode game_cursor_mode() const noexcept;

            /// <summary>
            /// Takes the cursor from a game that shares its window with a host, and shows it (cursor_mode::NORMAL).
            /// The game goes on and reads the mode it asked for; however often it asks again, the cursor stays the
            /// host's until return_game_cursor(). The editor's Shift+F1. Does nothing while it is released.
            /// </summary>
            [[nodiscard]] core::result<void> release_game_cursor();

            /// <summary>
            /// Gives the cursor back to the game in the mode it asked for last. The next mouse move has no delta, and
            /// in a mode whose pointer shows the UI router and the input state learn where it is now, since the host
            /// may have kept the moves. It is the game's again even where the window refuses the mode. Does nothing
            /// while it is not released.
            /// </summary>
            [[nodiscard]] core::result<void> return_game_cursor();

            /// <summary>
            /// The game ended while its host goes on (the editor's Stop): a mode kept for it is dropped, and the window
            /// returns to NORMAL unless the host owns the current mode for an interaction. Main thread only.
            /// </summary>
            void end_game_cursor(bool hostHoldsPointer = false);

            /// <summary>
            /// True from release_game_cursor() to return_game_cursor(), end_game_cursor() or shutdown().
            /// </summary>
            [[nodiscard]] bool game_cursor_released() const noexcept {
                return mReleasedCursor.has_value();
            }

            /// <summary>
            /// Creates the game UI instances the registry 'settings' names (project.json "ui.registry") starts with
            /// (docs/design/19_ui_system.md 17.3), routes the game's input to them and draws text that names no
            /// family with the settings' "default_font". The editor's Play calls it before scripts start, with the
            /// settings of the project it edits (UI commands change them while the editor runs), so every OnCreate
            /// finds the instances presented; a runtime (engine_config::editor false) starts them itself during
            /// initialise(), before the startup scene loads, and the editor's initialise() starts none. Succeeds and
            /// creates nothing without a registry, without a UI subsystem, or when they exist already; fails with
            /// NOT_FOUND, the registry load's error or INVALID_STATE for an asset that is not a UI registry, creating
            /// nothing. Main thread only.
            /// </summary>
            [[nodiscard]] core::result<void> start_game_ui(const ui_project_settings &settings);

            /// <summary>
            /// Destroys every game UI instance with its subscriptions and queued events (19 17.3). The editor's Stop
            /// calls it after scripts stop, so OnDestroy can still dispose its subscriptions. Safe when nothing was
            /// started and when called twice. Main thread only.
            /// </summary>
            void stop_game_ui() noexcept;

            /// <summary>
            /// True when the last frame drew the game UI onto the game picture (it extracted a list with at least one
            /// command): the editor's Game panel shows the picture for it when no camera draws the game. False
            /// without a UI subsystem, before the first frame and after shutdown().
            /// </summary>
            [[nodiscard]] bool game_ui_has_list() const noexcept;

            [[nodiscard]] simulation_mode current_simulation_mode() const noexcept {
                return mSimulationMode;
            }

            [[nodiscard]] engine_context &context() noexcept {
                return mContext;
            }

            [[nodiscard]] const engine_context &context() const noexcept {
                return mContext;
            }

            [[nodiscard]] const engine_time &time() const noexcept {
                return mTime;
            }

            [[nodiscard]] const frame_stats &stats() const noexcept {
                return mStats;
            }

            [[nodiscard]] layer_stack &layers() noexcept {
                return mLayers;
            }

            [[nodiscard]] application_state state() const noexcept {
                return mState;
            }

            /// <summary>
            /// The exit code run() will return (OK until a quit request or a failure).
            /// </summary>
            [[nodiscard]] exit_code current_exit_code() const noexcept {
                return mExitCode;
            }

            /// <summary>
            /// Why the startup scene of the last initialise() did not load: STARTUP_SCENE_FAILED with the reason
            /// (not a known asset, a source that no longer imports, a load failure). nullopt when it loaded, when
            /// none was named, or when startup failed before step 20. A runtime fails initialise() with this
            /// error. An editor (engine_config::editor) starts with an empty world instead, so the failure is
            /// kept here for whoever reports it: the editor's --exec output opens with it. It survives shutdown()
            /// and is cleared by the next initialise().
            /// </summary>
            [[nodiscard]] const std::optional<core::error> &startup_scene_failure() const noexcept {
                return mStartupSceneFailure;
            }

            /// <summary>
            /// The descriptor the application was built from (the project lives in it).
            /// </summary>
            [[nodiscard]] const application_desc &desc() const noexcept {
                return mDesc;
            }

            /// <summary>
            /// The directory of the running executable (absolute). The engine finds what ships with it next to
            /// the executable: shaders/, managed/, engine/ and its plugins (06 3.4 steps 5, 7 and 15).
            /// </summary>
            [[nodiscard]] std::filesystem::path engine_directory() const;

            /// <summary>
            /// The directory holding Conjure.Managed.dll and the bootstrap, always absolute: the configuration's
            /// scripting.managedDirectory when set (a relative one is taken against the current directory),
            /// otherwise engine_directory() / "managed". The script host starts from it, and a tool that
            /// builds game scripts hands it to MSBuild as ConjureManagedDir (the editor's script.compile), so
            /// both always mean the same SDK.
            /// </summary>
            [[nodiscard]] std::filesystem::path managed_directory() const;

            /// <summary>
            /// Every subsystem in startup order: the built-in adapters, then the user-added ones. Empty before
            /// initialise() and after shutdown().
            /// </summary>
            [[nodiscard]] std::span<const std::unique_ptr<engine_subsystem>> subsystems() const noexcept {
                return mSubsystems;
            }

            /// <summary>
            /// True while a step_frame() is executing (module loading is refused inside a frame).
            /// </summary>
            [[nodiscard]] bool is_inside_frame() const noexcept {
                return mInFrame;
            }

            /// <summary>
            /// The clock frames are timed with: the injected override or the owned steady clock.
            /// </summary>
            [[nodiscard]] core::clock &clock() noexcept {
                return *mClock;
            }

        private:
            [[nodiscard]] core::result<void> start_core();
            void stop_core();
            [[nodiscard]] core::result<void> start_subsystems();
            void stop_subsystems();
            void drop_refused_subsystems(modules::module_id module);
            [[nodiscard]] core::result<void> load_startup_scene();
            [[nodiscard]] core::result<void> run_frame(std::optional<f64> deltaOverride);
            void raise_exit_code(exit_code code) noexcept;

            /// <summary>
            /// Keeps the screen of a picture with bars beside it, a runtime's by its aspect ratio or a host's
            /// (game_picture::framed), once per event pump: the pointer events of the pump are held against it, and
            /// while the window is minimised the picture's corner stays where it was.
            /// </summary>
            void take_framed_screen() noexcept;

            [[nodiscard]] bool route_ui_event(const platform::event &event);
            void cancel_ui_input() noexcept;
            [[nodiscard]] core::result<void> apply_game_cursor(platform::cursor_mode mode);
    };
}
