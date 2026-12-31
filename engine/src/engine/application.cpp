#include "conjure/engine/application.h"

#include "engine/engine_services.h"
#include "engine/frame_loop.h"
#include "engine/frame_pacer.h"
#include "engine/main_thread_queue.h"
#include "engine/module_consumers/ecs_module_consumer.h"
#include "engine/runtime_components.h"
#include "engine/subsystems/assets_subsystem.h"
#include "engine/subsystems/ecs_subsystem.h"
#include "engine/subsystems/modules_subsystem.h"
#include "engine/subsystems/platform_subsystem.h"
#include "engine/subsystems/rhi_subsystem.h"
#include "engine/subsystems/scene_subsystem.h"
#include "engine/subsystems/ui_subsystem.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    #include "engine/subsystems/audio_subsystem.h"
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "engine/subsystems/physics_subsystem.h"
#endif
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "engine/subsystems/renderer_subsystem.h"
#endif
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "engine/subsystems/scripting_subsystem.h"
    #include "conjure/scripting/script_runtime.h"
#else
    #include "engine/scripting_request.h"
#endif

#include "conjure/engine/engine_error.h"
#include "conjure/engine/engine_version.h"
#include "conjure/engine/log_category.h"
#include "conjure/engine/project.h"

#include "conjure/core/assert.h"
#include "conjure/core/dynamic_library.h"
#include "conjure/core/executable_path.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/core/native_path.h"
#include "conjure/core/runtime_loading.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/ecs_error.h"
#include "conjure/ecs/scheduler.h"
#include "conjure/ecs/system_phase.h"
#include "conjure/modules/module_events.h"
#include "conjure/modules/module_manager.h"
#include "conjure/modules/module_registry.h"
#include "conjure/platform/event.h"
#include "conjure/platform/input.h"
#include "conjure/platform/window.h"
#include "conjure/text/register.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::engine;

namespace {

    /// <summary>
    /// The runtime-loading startup window of one initialise() (docs/CONVENTIONS.md section 9, #222), for the
    /// runtime host only (application_desc::runtimeLoadingGate): construction installs the export's listing (a
    /// cooked project's runtime_components, an empty list when it has none; no listing for a run from sources)
    /// and opens the window before startup step 1; destruction closes it, so it closes after step 20 on every
    /// path out of initialise(). Without the gate it does nothing.
    /// </summary>
    class runtime_loading_window {
        private:
            bool mGated = false;

        public:
            explicit runtime_loading_window(const application_desc &desc);
            ~runtime_loading_window();

            runtime_loading_window(const runtime_loading_window &) = delete;
            runtime_loading_window &operator=(const runtime_loading_window &) = delete;
            runtime_loading_window(runtime_loading_window &&) = delete;
            runtime_loading_window &operator=(runtime_loading_window &&) = delete;
    };

    runtime_loading_window::runtime_loading_window(const application_desc &desc) :
        mGated(desc.runtimeLoadingGate) {
        if (!mGated) {
            return;
        }
        const engine::project *loaded = desc.project.has_value() ? &*desc.project : nullptr;
        if (loaded != nullptr && loaded->description().cooked) {
            // The listed files are relative to the exported folder, the project's root.
            core::runtime_loading::set_listing(
              loaded->root_directory(),
              loaded->description().runtimeComponents.value_or(std::vector<core::runtime_component_listing>{})
            );
        } else {
            core::runtime_loading::clear_listing();
        }
        core::runtime_loading::open_startup_window();
    }

    runtime_loading_window::~runtime_loading_window() {
        if (mGated) {
            core::runtime_loading::close_startup_window();
        }
    }

    // A runtime component loaded in the process, one per row of detail::RUNTIME_COMPONENT_TABLE. What it installs is
    // process-wide (text::install_freetype_component replaces the one glyph rasteriser), so the first application
    // that needs it loads it, the others hold it too, and the last to stop removes it and unloads the library: one
    // application's shutdown never takes code another still runs. Main thread, as startup and shutdown are.
    struct held_runtime_component {
        core::dynamic_library library = {};
        u32 holders = 0;
    };
    std::array<held_runtime_component, detail::RUNTIME_COMPONENT_TABLE.size()> sHeldComponents = {};

    [[nodiscard]] usize runtime_component_row_of(core::runtime_component component) noexcept {
        for (usize row = 0; row < detail::RUNTIME_COMPONENT_TABLE.size(); ++row) {
            if (detail::RUNTIME_COMPONENT_TABLE[row].component == component) {
                return row;
            }
        }
        return detail::RUNTIME_COMPONENT_TABLE.size();
    }

    /// <summary>
    /// The path with '/' separators as UTF-8, for the log and error messages.
    /// </summary>
    [[nodiscard]] std::string runtime_component_path_text(const std::filesystem::path &path) {
        const std::u8string text = path.generic_u8string();
        return std::string(text.begin(), text.end());
    }

    /// <summary>
    /// Loads conjure_freetype from 'file' and installs it as the process's glyph rasteriser, which checks its
    /// identity (FONT_RASTERISER_MISMATCH names both). The runtime-loading gate is asked first.
    /// </summary>
    [[nodiscard]] core::result<core::dynamic_library> load_freetype_component(const std::filesystem::path &file) {
        CONJURE_TRY(core::runtime_loading::admit(core::runtime_component::FREETYPE, file));
        CONJURE_TRY_ASSIGN(core::dynamic_library library, core::dynamic_library::load(file));
        CONJURE_TRY(text::install_freetype_component(library));
        return library;
    }

    [[nodiscard]] core::result<core::dynamic_library> load_runtime_component(
      core::runtime_component component,
      const std::filesystem::path &file
    ) {
        if (component == core::runtime_component::FREETYPE) {
            return load_freetype_component(file);
        }
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          std::format("the engine loads no runtime component '{}' itself", core::runtime_component_name(component))
        );
    }

    /// <summary>
    /// Lets go of one hold of 'component'; the last removes what load_runtime_component() installed, then unloads the
    /// library.
    /// </summary>
    void release_runtime_component(core::runtime_component component) noexcept {
        const usize row = runtime_component_row_of(component);
        if (row == sHeldComponents.size() || sHeldComponents[row].holders == 0) {
            return;
        }
        held_runtime_component &held = sHeldComponents[row];
        --held.holders;
        if (held.holders > 0) {
            return;
        }
        if (component == core::runtime_component::FREETYPE) {
            text::uninstall_glyph_rasteriser();
        }
        held.library = {};
    }

    /// <summary>
    /// A system name the scheduler refused because its phase already held it.
    /// </summary>
    struct refused_system {
        ecs::system_phase phase = ecs::system_phase::COUNT;
        std::string name = {};
    };

    /// <summary>
    /// The phase and name of a NAME_CONFLICT, read back from the words scheduler::add_system uses ("system
    /// '<name>' already exists in phase <PHASE>"); nothing for any other error or other words. The startup
    /// test that a module taking an engine system's name is named (test_startup_order.cpp) holds the two
    /// together.
    /// </summary>
    [[nodiscard]] std::optional<refused_system> refused_system_of(const core::error &error) {
        constexpr std::string_view PREFIX = "system '";
        constexpr std::string_view INFIX = "' already exists in phase ";
        if (!error.is(ecs::ecs_error::NAME_CONFLICT)) {
            return std::nullopt;
        }
        const std::string_view message = error.message();
        const usize prefix = message.find(PREFIX);
        if (prefix == std::string_view::npos) {
            return std::nullopt;
        }
        const usize nameBegin = prefix + PREFIX.size();
        const usize infix = message.find(INFIX, nameBegin);
        if (infix == std::string_view::npos) {
            return std::nullopt;
        }
        const std::string_view phaseName = message.substr(infix + INFIX.size());
        for (u32 index = 0; index < ecs::SYSTEM_PHASE_COUNT; ++index) {
            const ecs::system_phase phase = static_cast<ecs::system_phase>(index);
            if (ecs::to_string(phase) == phaseName) {
                const std::string_view name = message.substr(nameBegin, infix - nameBegin);
                return refused_system{.phase = phase, .name = std::string(name)};
            }
        }
        return std::nullopt;
    }

    /// <summary>
    /// The SCHEDULER_CONFLICT startup step 18 answers when a subsystem could not register its systems (code
    /// sweep F078). When the scheduler refused a name that a module loaded at startup took first, the error
    /// names that module and the system (#215, 01_ecs.md D13), found through scheduler::find_system and
    /// ecs_module_consumer::module_of_system.
    /// </summary>
    [[nodiscard]] core::error registration_failure(
      std::string_view subsystem,
      const core::error &failure,
      const engine_services &services
    ) {
        const std::optional<refused_system> refused = refused_system_of(failure);
        if (refused.has_value() && services.ecsConsumer != nullptr && services.modules != nullptr) {
            const modules::module_id holder =
              services.ecsConsumer->module_holding(refused->phase, core::string_id(std::string_view(refused->name)));
            const modules::module_registry &registry = services.modules->registry();
            if (holder.is_valid() && registry.is_valid(holder)) {
                return core::make_error(
                  engine_error::SCHEDULER_CONFLICT,
                  std::format(
                    "subsystem '{}' could not register its systems: module '{}' holds the engine system name '{}' "
                    "in phase {}; a module must not take an engine system's name",
                    subsystem,
                    registry.manifest(holder).name,
                    refused->name,
                    ecs::to_string(refused->phase)
                  )
                );
            }
        }
        return core::make_error(
          engine_error::SCHEDULER_CONFLICT,
          std::format("subsystem '{}' could not register its systems: {}", subsystem, failure.to_string())
        );
    }

    /// <summary>
    /// Drops the main-thread tasks nobody ran, the application's own and those in core's process-wide queue,
    /// and logs how many when there were any. A dropped task is destroyed without running (code sweep F582).
    /// </summary>
    void drop_main_thread_tasks(main_thread_queue &ownQueue) {
        // What a dropped task holds may post another task as it goes, to either queue: until both are empty.
        usize dropped = 0;
        while (true) {
            const usize own = ownQueue.pending_count();
            ownQueue.clear();
            const usize shared = core::jobs::clear_main_thread_queue();
            if (own + shared == 0) {
                break;
            }
            dropped += own + shared;
        }
        if (dropped > 0) {
            CONJURE_LOG_DEBUG(LOG_ENGINE, "shutdown dropped {} main-thread task(s) that had not run", dropped);
        }
    }

    /// <summary>
    /// The address that tells which binary a task's code lives in: the function itself for a plain function
    /// pointer, else the type information of the callable's type, which the compiler emits in the binary that
    /// holds a lambda's or a functor's code.
    /// </summary>
    [[nodiscard]] const void *task_code_address(const std::function<void()> &task) noexcept {
        const void *address = &task.target_type();
        // Copying the bits: converting a function pointer to an object pointer is only conditionally supported.
        if (void (*const *plain)() = task.target<void (*)()>(); plain != nullptr) {
            std::memcpy(&address, plain, sizeof(address));
        } else if (void (*const *quiet)() noexcept = task.target<void (*)() noexcept>(); quiet != nullptr) {
            std::memcpy(&address, quiet, sizeof(address));
        }
        return address;
    }

    /// <summary>
    /// While the returned subscription lives, the main-thread tasks whose code lives in a module's shared
    /// library are dropped, from both queues, just before that library closes; left queued, the next frame
    /// would call into the closed library (issue #354). Every other task stays queued: the session goes on.
    /// No drain is under way when it happens, since the module manager closes nothing inside a frame.
    /// Not recognised, and so left queued: a task of engine code that holds a callback of the module, and, where
    /// the loader merges type information across libraries (Linux), a callable type both sides define.
    /// </summary>
    [[nodiscard]] core::event_subscription drop_tasks_of_a_closing_library(
      engine_services &services,
      main_thread_queue &ownQueue
    ) {
        return services.events.subscribe<modules::module_binary_closing_event>(
          [&services, &ownQueue](const modules::module_binary_closing_event &closing) {
              const auto fromLibrary = [&services, &closing](const std::function<void()> &task) {
                  return services.modules != nullptr
                      && services.modules->binary_contains(closing.id, task_code_address(task));
              };
              // Until a pass finds none: what a dropped task holds is the library's too, and may post another.
              usize dropped = 0;
              usize found = 0;
              do {
                  found = ownQueue.discard(fromLibrary) + core::jobs::discard_main_thread_tasks(fromLibrary);
                  dropped += found;
              } while (found > 0);
              if (dropped > 0) {
                  CONJURE_LOG_DEBUG(
                    LOG_ENGINE,
                    "dropped {} queued main-thread task(s) of module '{}' before its library closed",
                    dropped,
                    services.modules->registry().manifest(closing.id).name
                  );
              }
          }
        );
    }

    /// <summary>
    /// While the returned subscription lives, the main-thread tasks nobody ran are dropped each time a module is
    /// about to unload. The event comes after the module's onDeactivating and before its binary closes: the last
    /// moment at which what a task of that module holds can still be destroyed, and the only one that also covers
    /// a task the module posts as it deactivates (code sweep F582). It is held only where every queued task is
    /// about to be dropped anyway, while the subsystems stop. A reload in a running session keeps its tasks,
    /// except those whose code is in the library that closes (drop_tasks_of_a_closing_library).
    /// </summary>
    [[nodiscard]] core::event_subscription drop_tasks_before_each_unload(
      core::event_bus &events,
      main_thread_queue &ownQueue
    ) {
        return events.subscribe<modules::module_unloading_event>([&ownQueue](const modules::module_unloading_event &) {
            drop_main_thread_tasks(ownQueue);
        });
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Free functions

std::string_view conjure::engine::to_string(application_state state) noexcept {
    switch (state) {
        case application_state::CREATED:
            return "CREATED";
        case application_state::STARTING:
            return "STARTING";
        case application_state::RUNNING:
            return "RUNNING";
        case application_state::STOPPING:
            return "STOPPING";
        case application_state::STOPPED:
            return "STOPPED";
    }
    return "";
}

std::string_view conjure::engine::to_string(simulation_mode mode) noexcept {
    switch (mode) {
        case simulation_mode::RUNNING:
            return "RUNNING";
        case simulation_mode::PAUSED:
            return "PAUSED";
        case simulation_mode::STEP_ONCE:
            return "STEP_ONCE";
    }
    return "";
}


/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

application::application(application_desc desc) :
    mDesc(std::move(desc)),
    mMainThreadQueue(std::make_unique<main_thread_queue>()) {
    if (mDesc.clockOverride != nullptr) {
        mClock = mDesc.clockOverride;
    } else {
        mOwnedClock = std::make_unique<core::steady_clock>();
        mClock = mOwnedClock.get();
    }
    mTime.fixedDeltaTime = mDesc.config.time.fixedDeltaSeconds;
    mTime.timeScale = std::max(mDesc.config.time.timeScale, 0.0f);
    mContext.app = this;
    mContext.config = &mDesc.config;
    mContext.project = mDesc.project.has_value() ? &*mDesc.project : nullptr;
    mContext.time = &mTime;
    mContext.stats = &mStats;
}

application::~application() {
    shutdown();
}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::result<void> application::initialise() {
    if (mState != application_state::CREATED && mState != application_state::STOPPED) {
        return core::make_error(
          engine_error::ALREADY_INITIALISED,
          std::format("initialise() while {}", to_string(mState))
        );
    }
    core::jobs::set_main_thread();

    // Steps 1-5.
    const core::result<void> validated = mDesc.config.validate();
    if (!validated.has_value()) {
        return validated;
    }
    mState = application_state::STARTING;
    mExitCode = exit_code::OK;
    mQuitRequested = false;
    mStartupSceneFailure.reset();
    mTime = {};
    mTime.fixedDeltaTime = mDesc.config.time.fixedDeltaSeconds;
    mTime.timeScale = std::max(mDesc.config.time.timeScale, 0.0f);
    mFixedClock = fixed_step_clock(mDesc.config.time.fixedDeltaSeconds, mDesc.config.time.maxFixedStepsPerFrame);
    mStats.clear();
    mSimulationMode = simulation_mode::RUNNING;
    mForcedStepCarry = 0.0;
    mPendingFixedSteps = 0;
    mFixedStepsPending = false;
    mTimeScalePending = false;

    // Open from before step 1 until initialise() returns, after step 20 or a failed step (#222).
    const runtime_loading_window loadingWindow(mDesc);
    const core::result<void> core = start_core();
    if (!core.has_value()) {
        stop_core();
        mState = application_state::CREATED;
        return core;
    }

    // Steps 6-20.
    const core::result<void> started = start_subsystems();
    if (!started.has_value()) {
        CONJURE_LOG_ERROR(LOG_ENGINE, "startup failed: {}", started.get_error().to_string());
        // A failure after step 19 (the startup scene) leaves the layers attached: detach them while the
        // window, device and module objects they point at are still alive.
        mLayers.detach_all(mContext);
        // As in shutdown: the tasks nobody ran go while the modules they may come from are still loaded, and
        // before the collect, because a layer or a task may have held the last handle to an asset of a module's
        // type (code sweeps F582 and A14-2).
        drop_main_thread_tasks(*mMainThreadQueue);
        if (mServices != nullptr && mServices->assetManager != nullptr) {
            CONJURE_UNUSED(mServices->assetManager->collect());
        }
        stop_subsystems();
        stop_core();
        mState = application_state::CREATED;
        return started;
    }

    mFrameLoop = std::make_unique<frame_loop>(*this, *mServices);
    mPacer = std::make_unique<frame_pacer>(*mClock, mDesc.config);
    mState = application_state::RUNNING;
    if (mDesc.progress) {
        mDesc.progress(mContext, application_progress::READY);
    }
    CONJURE_LOG_INFO(
      LOG_ENGINE,
      "{} {} running ({} subsystems)",
      engine_name(),
      engine_version_string(),
      mSubsystems.size()
    );
    return core::result<void>::success();
}

core::result<void> application::step_frame() {
    return run_frame(std::nullopt);
}

core::result<void> application::step_frame(f64 deltaSeconds) {
    // The override is passed through unconditionally: begin_frame() clamps a negative or non-finite delta to a
    // zero-length frame, which is what the caller asked for (the clock is never consulted).
    return run_frame(std::optional<f64>(deltaSeconds));
}

void application::step_fixed(u32 fixedSteps) noexcept {
    mPendingFixedSteps = fixedSteps;
    mFixedStepsPending = true;
}

void application::cancel_fixed_steps() noexcept {
    mForcedStepCarry = 0.0;
    mPendingFixedSteps = 0;
    mFixedStepsPending = false;
}

int application::run() {
    if (mState != application_state::RUNNING) {
        CONJURE_LOG_ERROR(LOG_ENGINE, "run() on an application that was not initialised ({})", to_string(mState));
        return static_cast<int>(exit_code::INIT_FAILURE);
    }
    while (!mQuitRequested) {
        const core::result<void> stepped = step_frame();
        if (!stepped.has_value()) {
            CONJURE_LOG_ERROR(LOG_ENGINE, "frame {} failed: {}", mTime.frameIndex, stepped.get_error().to_string());
            raise_exit_code(exit_code::RUNTIME_FAILURE);
            break;
        }
        if (mDesc.progress) {
            mDesc.progress(mContext, application_progress::FRAME);
        }
    }
    shutdown();
    return static_cast<int>(mExitCode);
}

void application::shutdown() {
    if (mState != application_state::RUNNING && mState != application_state::STARTING) {
        return;
    }
    mState = application_state::STOPPING;
    if (mSentInputActive) {
        clear_game_input();
    }
    CONJURE_LOG_INFO(LOG_ENGINE, "shutting down after {} frame(s)", mTime.frameIndex);

    // 1. Quiesce.
    if (mServices != nullptr) {
        mServices->jobs.wait_idle();
        if (mServices->device != nullptr) {
            mServices->device->wait_idle();
        }
        // 2. Scenes first: component destructors run while every owner is alive (R29).
        if (mServices->scenes != nullptr) {
            mServices->scenes->unload_all();
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
            // Release the last script holds before collecting assets and detaching their module loaders.
            if (mContext.scripting != nullptr && mContext.scripting->on_late_writes.is_bound()) {
                mContext.scripting->on_late_writes();
            }
#endif
        }
        if (mServices->assetManager != nullptr) {
            // Waiting for jobs alone leaves their slots in flight until the completions drain.
            if (mServices->assetManager->cancel_unused_loads()) {
                mServices->assetManager->flush();
            }
            CONJURE_UNUSED(mServices->assetManager->collect());
        }
    }

    // 3. Layers.
    mLayers.detach_all(mContext);

    // The main-thread tasks nobody ran go before the subsystems do. What a task holds may come from a module, and
    // the modules unload while the subsystems stop; left queued, a task in core's queue would run in the next
    // application this process starts (code sweep F582).
    drop_main_thread_tasks(*mMainThreadQueue);

    // A layer or a dropped task may have held the last handle to an asset of a module's type: collect again, so
    // the modules stopped next can unregister their types (code sweep A14-2).
    if (mServices != nullptr && mServices->assetManager != nullptr) {
        CONJURE_UNUSED(mServices->assetManager->collect());
    }

    // 4, 5. Subsystems then core.
    mPacer.reset();
    mFrameLoop.reset();
    stop_subsystems();
    stop_core();
    // A router or surface left behind by its installer would outlive what it describes.
    mUiRouter = nullptr;
    mUiCapture = ui_capture_flags::NONE;
    mGameUiSurface = {};
    mGamePicture = {};
    mGameAspectRatio = {};
    mFramedScreen = {};
    mReleasedCursor.reset();
    mGameDisabledCursor = false;
    mState = application_state::STOPPED;
}

void application::request_quit(exit_code code) noexcept {
    mQuitRequested = true;
    raise_exit_code(code);
}

void application::post_to_main_thread(std::function<void()> task) {
    mMainThreadQueue->post(std::move(task));
}

void application::add_subsystem(std::unique_ptr<engine_subsystem> subsystem) {
    CONJURE_ASSERT(subsystem != nullptr, "add_subsystem(nullptr)");
    if (subsystem == nullptr) {
        return;
    }
    if (mState == application_state::CREATED || mState == application_state::STOPPED) {
        mUserSubsystems.push_back(std::move(subsystem));
        return;
    }
    // The services' pointer, not the context's: that one is set only once the startup modules have loaded.
    modules::module_manager *manager = mServices != nullptr ? mServices->modules.get() : nullptr;
    if (manager != nullptr && manager->loading().is_valid()) {
        // A module's entry or onActivated. The engine cannot yet shut a module's subsystem down and destroy it
        // before the module's library unloads (issue #351), so it takes none (code sweep F073): the load fails.
        // The module may have kept a pointer to the object, for the rest of this callback and for its
        // onDeactivating, so the object goes only when the load has been taken back (start_subsystems listens).
        mRefusedSubsystems.push_back({manager->loading(), std::move(subsystem)});
        manager->refuse_loading("it adds an engine subsystem, which a module cannot do yet (issue #351)");
        return;
    }
    CONJURE_ASSERT(false, "add_subsystem() after initialise(): subsystems are added before startup only");
}

void application::inject_render_failure(core::error error, u32 frameCount) {
    CONJURE_ASSERT(
      mState == application_state::RUNNING,
      "inject_render_failure() on an application that is not RUNNING"
    );
    if (mFrameLoop == nullptr) {
        return;
    }
    mFrameLoop->inject_render_failure(std::move(error), frameCount);
}

core::result<core::image> application::read_back_offscreen() {
    // First, so a call off the main thread is caught whatever it would answer (mState is the main thread's).
    CONJURE_ASSERT(core::jobs::is_main_thread(), "read_back_offscreen() off the main thread");
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // The renderer subsystem owns the target; engine_context carries no pointer to it, so a script or module never
    // reaches it except through this call.
    const bool running = mState == application_state::RUNNING;
    renderer_subsystem *subsystem = running ? renderer_subsystem::find(mSubsystems) : nullptr;
    if (subsystem == nullptr || !subsystem->has_offscreen_target()) {
        return core::make_error(
          engine_error::NOT_AVAILABLE,
          "no off-screen target: a headless runtime renders into one only on a real backend with an off-screen size"
        );
    }
    return subsystem->read_back_offscreen();
#else
    return core::make_error(
      core::error_code::UNSUPPORTED,
      "read_back_offscreen: this build has no renderer (CONJURE_WITH_RENDERER is off)"
    );
#endif
}

void application::set_time_scale(f32 timeScale) noexcept {
    const f32 sanitised = std::isfinite(timeScale) && timeScale > 0.0f ? timeScale : 0.0f;
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    if (sanitised == 0.0f && mContext.scripting != nullptr) {
        mContext.scripting->clear_fixed_input();
    }
#endif
    mTime.timeScale = sanitised;
    mDesc.config.time.timeScale = sanitised;
    // The call wins (exit sweep ES3): a request or restore still pending would replace this scale at frame step 1.
    mPendingTimeScale = sanitised;
    mTimeScalePending = false;
}

core::result<void> application::request_time_scale(f32 timeScale) {
    if (!std::isfinite(timeScale) || timeScale < 0.0f) {
        return core::make_error(
          core::error_code::INVALID_ARGUMENT,
          "time scale {} is negative or not finite",
          timeScale
        );
    }
    mPendingTimeScale = timeScale;
    mTimeScalePending = true;
    return core::result<void>::success();
}

core::result<void> application::emit_particles(ecs::entity owner, u32 count) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "emit_particles() off the main thread");
    if (count == 0 || count > 4096) {
        return core::make_error(core::error_code::INVALID_ARGUMENT, "emit between 1 and 4096 particles");
    }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    auto *subsystem = renderer_subsystem::find(mSubsystems);
    if (subsystem != nullptr && mContext.world != nullptr && mContext.scenes != nullptr) {
        return subsystem->emit_particles(owner, count, pending_time_scale() > 0.0f);
    }
#else
    CONJURE_UNUSED(owner);
#endif
    return core::make_error(core::error_code::UNSUPPORTED, "no particle renderer is available");
}

core::result<void> application::set_line_points(ecs::entity owner, std::span<const math::vec3> points) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "set_line_points() off the main thread");
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    auto *subsystem = renderer_subsystem::find(mSubsystems);
    if (subsystem != nullptr && mContext.world != nullptr) {
        return subsystem->set_line_points(owner, points);
    }
#else
    CONJURE_UNUSED(owner);
    CONJURE_UNUSED(points);
#endif
    return core::make_error(core::error_code::UNSUPPORTED, "no line renderer is available");
}

core::result<void> application::clear_trail(ecs::entity owner) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "clear_trail() off the main thread");
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    auto *subsystem = renderer_subsystem::find(mSubsystems);
    if (subsystem != nullptr && mContext.world != nullptr) {
        return subsystem->clear_trail(owner);
    }
#else
    CONJURE_UNUSED(owner);
#endif
    return core::make_error(core::error_code::UNSUPPORTED, "no trail renderer is available");
}

void application::restore_configured_time_scale() noexcept {
    // As initialise() sets it; engine_config::validate and set_time_scale keep the configured scale finite.
    mPendingTimeScale = std::max(mDesc.config.time.timeScale, 0.0f);
    mTimeScalePending = true;
}

void application::set_simulation_mode(simulation_mode mode) noexcept {
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    // Pause can be followed by Step or Resume before another frame runs.
    if (mode == simulation_mode::PAUSED && mContext.scripting != nullptr) {
        mContext.scripting->clear_fixed_input();
    }
#endif
    mSimulationMode = mode;
}

void application::set_ui_event_router(ui_event_router *router) noexcept {
    if (mUiRouter != nullptr && mUiRouter != router && mSentInputActive) {
        clear_game_input();
    }
    mUiRouter = router;
    if (router == nullptr) {
        // Flags a removed router settled describe input nobody holds any more.
        mUiCapture = ui_capture_flags::NONE;
    }
}

void application::queue_game_input(const platform::input_event &event) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "application::queue_game_input is main-thread only");
    mGameInput.push_back(event);
    mSentInputActive = true;
}

void application::clear_game_input() noexcept {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "application::clear_game_input is main-thread only");
    ++mGameInputGeneration;
    mGameInput.clear();
    mSentInputActive = false;
    mSentPointer = math::vec2(0.0f);
    if (mContext.input != nullptr) {
        mContext.input->release_all();
    }
    // Cancelling a press is different from clicking the control under the pointer on release.
    cancel_ui_input();
}

void application::preview_world(std::shared_ptr<ecs::world> preview) {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (mContext.config->editor && mServices->renderer != nullptr) {
        mServices->previewWorld = std::move(preview);
    }
#else
    CONJURE_UNUSED(preview);
#endif
}

void application::set_game_ui_surface(const game_ui_surface &surface) noexcept {
    mGameUiSurface = surface;
}

void application::set_game_picture(const game_picture &picture) noexcept {
    mGamePicture = picture;
}

void application::set_game_aspect_ratio(const aspect_ratio &ratio) noexcept {
    mGameAspectRatio = ratio;
}

game_screen application::current_game_screen() const noexcept {
    const platform::window *window = mServices != nullptr ? mServices->window.get() : nullptr;
    if (mGamePicture.has_area()) {
        return game_screen_of(window, mGamePicture);
    }
    game_picture picture = {};
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (const renderer_subsystem *renderer = renderer_subsystem::find(mSubsystems); renderer != nullptr) {
        picture = game_picture::over(window, renderer->game_picture_size());
    }
#endif
    const game_screen whole = game_screen_of(window, picture);
    // An editor's own configuration is not the edited project's, so it says which ratio its game has.
    const aspect_ratio ratio = mDesc.config.editor ? mGameAspectRatio : mDesc.config.window.aspectRatio;
    game_screen screen = framed_screen(whole, ratio);
    if (screen.minimised) {
        // Without a size there is nothing to frame, and the pointer keeps its place in the picture.
        screen.windowOrigin = mFramedScreen.windowOrigin;
    }
    return screen;
}

core::result<void> application::set_game_cursor_mode(platform::cursor_mode mode) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "application::set_game_cursor_mode is main-thread only");
    if (mReleasedCursor.has_value()) {
        mReleasedCursor = mode;
        return core::result<void>::success();
    }
    // A flight or number drag starts from Normal and sets DISABLED directly on the shared window.
    // Repeating Normal is not a handoff. A game that actually took a lock can still give it back.
    if (mDesc.config.editor && mode == platform::cursor_mode::NORMAL && !mGameDisabledCursor &&
        mContext.window != nullptr && mContext.window->current_cursor_mode() == platform::cursor_mode::DISABLED) {
        return core::result<void>::success();
    }
    return apply_game_cursor(mode);
}

core::result<void> application::apply_game_cursor(platform::cursor_mode mode) {
    if (mContext.window == nullptr) {
        return core::make_error(engine_error::NOT_AVAILABLE, "the application has no window to set a cursor mode of");
    }
    CONJURE_TRY(platform::change_cursor_mode(*mContext.window, mContext.input, mode));
    mGameDisabledCursor = mode == platform::cursor_mode::DISABLED;
    return core::result<void>::success();
}

platform::cursor_mode application::game_cursor_mode() const noexcept {
    if (mReleasedCursor.has_value()) {
        return *mReleasedCursor;
    }
    return mContext.window != nullptr ? mContext.window->current_cursor_mode() : platform::cursor_mode::NORMAL;
}

core::result<void> application::release_game_cursor() {
    if (mReleasedCursor.has_value()) {
        return core::result<void>::success();
    }
    const platform::cursor_mode asked = game_cursor_mode();
    CONJURE_TRY(apply_game_cursor(platform::cursor_mode::NORMAL));
    mReleasedCursor = asked;
    // Only the game's UI lost the pointer. Gameplay keeps its keyboard and still receives button releases.
    cancel_ui_input();
    return core::result<void>::success();
}

bool application::route_ui_event(const platform::event &event) {
    // A router can remove itself from either callback. Cancelling the queue must not reenter it.
    if (mUiRouter == nullptr || mInUiCallback) {
        return false;
    }
    mInUiCallback = true;
    const bool claimed = mUiRouter->route_event(event);
    mInUiCallback = false;
    return claimed;
}

void application::cancel_ui_input() noexcept {
    mUsingSentPointer = false;
    CONJURE_UNUSED(route_ui_event(platform::focus_event{.focused = false}));
    CONJURE_UNUSED(route_ui_event(platform::cursor_enter_event{.entered = false}));
}

core::result<void> application::return_game_cursor() {
    if (!mReleasedCursor.has_value()) {
        return core::result<void>::success();
    }
    const platform::cursor_mode asked = *mReleasedCursor;
    mReleasedCursor.reset();
    platform::input *input = mContext.input;
    if (input != nullptr) {
        // Whatever the mode is, NORMAL too: the moves the host kept must not read as one jump.
        input->skip_next_mouse_delta();
    }
    const core::result<void> changed = set_game_cursor_mode(asked);
    const bool places = mContext.window != nullptr
      && mContext.window->current_cursor_mode() != platform::cursor_mode::DISABLED;
    if (places && mFrameLoop != nullptr && mFrameLoop->pointer().has_value()) {
        // A press carries no position: without this one it would land where the pointer was at the release.
        const platform::event move = platform::mouse_move_event{.position = *mFrameLoop->pointer()};
        mUsingSentPointer = false;
        CONJURE_UNUSED(route_ui_event(move));
        if (input != nullptr) {
            input->apply(move);
            input->skip_next_mouse_delta();
        }
    }
    return changed;
}

void application::end_game_cursor(bool hostHoldsPointer) {
    mReleasedCursor.reset();
    mGameDisabledCursor = false;
    if (hostHoldsPointer || mContext.window == nullptr ||
        mContext.window->current_cursor_mode() == platform::cursor_mode::NORMAL) {
        return;
    }
    const core::result<void> changed = apply_game_cursor(platform::cursor_mode::NORMAL);
    if (!changed.has_value()) {
        CONJURE_LOG_WARN(LOG_ENGINE, "the ended game keeps its cursor mode: {}", changed.get_error().to_string());
    }
}

void application::take_framed_screen() noexcept {
    const bool hosted = mGamePicture.has_area();
    const bool bars = hosted ? mGamePicture.framed
      : !mDesc.config.editor && !mDesc.config.window.aspectRatio.fills();
    if (!bars) {
        mFramedScreen = {};
        return;
    }
    if (const game_screen screen = current_game_screen(); !screen.minimised) {
        mFramedScreen = screen;
        mFramedScreen.framed = hosted || screen.framed;
    }
}

core::result<void> application::start_game_ui(const ui_project_settings &settings) {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "application::start_game_ui is main-thread only");
    ui_subsystem *ui = ui_subsystem::find(mSubsystems);
    return ui != nullptr ? ui->start_game(settings) : core::result<void>::success();
}

void application::stop_game_ui() noexcept {
    CONJURE_ASSERT(core::jobs::is_main_thread(), "application::stop_game_ui is main-thread only");
    if (mSentInputActive) {
        clear_game_input();
    }
    if (ui_subsystem *ui = ui_subsystem::find(mSubsystems); ui != nullptr) {
        ui->stop_game();
    }
}

bool application::game_ui_has_list() const noexcept {
    const ui_subsystem *ui = ui_subsystem::find(mSubsystems);
    return ui != nullptr && ui->has_game_list();
}

std::filesystem::path application::engine_directory() const {
    // Startup step 5 records it; before that, and after shutdown, the answer is asked again.
    if (mServices != nullptr && !mServices->engineDirectory.empty()) {
        return mServices->engineDirectory;
    }
    return core::executable_directory();
}

std::filesystem::path application::managed_directory() const {
    const std::filesystem::path &configured = mDesc.config.scripting.managedDirectory;
    if (configured.empty()) {
        return engine_directory() / "managed";
    }
    // Absolute for every consumer: the script host would take a relative path against the current directory
    // and MSBuild against the script project's, which are not the same place (code sweep F084).
    std::error_code failed = {};
    const std::filesystem::path absolute = std::filesystem::absolute(configured, failed);
    return failed ? configured : absolute;
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

core::result<void> application::start_core() {
    const engine_config &config = mDesc.config;
    mServices = std::make_unique<engine_services>();
    engine_services &services = *mServices;

    // 1. Log. The log file is held, not owned: while a host holds it too (conjure_editor across the engine
    // restart of project.open) this start continues the same sink, and a later start in the same process
    // appends to the file instead of emptying it (real-window run RW1).
    services.previousGlobalLevel = core::log::global_level();
    core::log::set_global_level(config.logLevel);
    if (!config.logFile.empty()) {
        services.logFileSink = core::log::hold_log_file(config.logFile);
    }

    // 3. Jobs.
    core::jobs::job_system_desc jobsDesc = {};
    jobsDesc.workerCount = resolve_worker_count(config.jobs);
    const core::result<void> jobsStarted = services.jobs.start(jobsDesc);
    if (!jobsStarted.has_value()) {
        return core::make_error(
          engine_error::JOBS_START_FAILED,
          std::format("job system failed to start: {}", jobsStarted.get_error().to_string())
        );
    }

    // 4. Frame memory.
    services.frameMemory = std::make_unique<frame_memory>(config.memory);

    // 5. File systems and mounts.
    services.engineDirectory = core::executable_directory();
    std::error_code ignored = {};
    const std::filesystem::path engineContent = services.engineDirectory / "engine";
    if (std::filesystem::is_directory(core::native_path(engineContent), ignored)) {
        services.engineFileSystem = std::make_shared<core::vfs::native_file_system>(engineContent, true);
    } else {
        services.engineFileSystem = std::make_shared<core::vfs::memory_file_system>();
    }

    const project *loaded = mContext.project;
    services.cooked = loaded != nullptr && loaded->description().cooked;
    if (loaded != nullptr) {
        const std::filesystem::path &root = loaded->root_directory();
        if (!std::filesystem::is_directory(core::native_path(root), ignored)) {
            return core::make_error(
              engine_error::PROJECT_NOT_FOUND,
              std::format("project directory '{}' does not exist", root.generic_string())
            );
        }
        services.projectFileSystem = std::make_shared<core::vfs::native_file_system>(root, false);
        CONJURE_TRY(services.mounts.mount("project", services.projectFileSystem));
        if (services.cooked) {
            const std::filesystem::path cookedRoot = loaded->cooked_directory();
            if (!std::filesystem::is_directory(core::native_path(cookedRoot), ignored)) {
                return core::make_error(
                  engine_error::PROJECT_NOT_FOUND,
                  std::format("cooked root '{}' does not exist", cookedRoot.generic_string())
                );
            }
            services.cookedFileSystem = std::make_shared<core::vfs::native_file_system>(cookedRoot, true);
            CONJURE_TRY(services.mounts.mount("cooked", services.cookedFileSystem));
        } else {
            // The same file system backs the assets:// mount and, when the assets root lies outside the
            // project root, the asset database (assets_subsystem).
            const std::filesystem::path assetsRoot = loaded->assets_directory();
            std::filesystem::create_directories(core::native_path(assetsRoot), ignored);
            services.assetsFileSystem = std::make_shared<core::vfs::native_file_system>(assetsRoot, false);
            CONJURE_TRY(services.mounts.mount("assets", services.assetsFileSystem));
        }
    } else {
        std::shared_ptr<core::vfs::memory_file_system> scratch = std::make_shared<core::vfs::memory_file_system>();
        CONJURE_TRY(scratch->create_directories("assets"));
        services.projectFileSystem = scratch;
        CONJURE_TRY(services.mounts.mount("project", services.projectFileSystem));
    }
    CONJURE_TRY(services.mounts.mount("engine", services.engineFileSystem));

    // Runtime components (docs/design/19_ui_system.md 12.1.15), before step 8 registers any asset type: a cooked game
    // loads exactly the ones its project.json lists, from the listed file below the exported folder (where the
    // runtime-loading gate admits it, beside the runtime in a shipped game), and stops when one does not load. Any
    // other run loads every row from the executable's directory; a missing or refused one is one ERROR, and work
    // that needs it fails on its own. The editor's Safe Mode is such a run for a cooked project too: a listed file is
    // a library of the project.
    const bool loadsListed = services.cooked && config.runsProjectCode;
    for (usize index = 0; index < detail::RUNTIME_COMPONENT_TABLE.size(); ++index) {
        const detail::runtime_component_row &row = detail::RUNTIME_COMPONENT_TABLE[index];
        std::filesystem::path file = {};
        if (loadsListed) {
            const std::optional<std::vector<core::runtime_component_listing>> &listed =
              loaded->description().runtimeComponents;
            const auto listsRow = [&row](const core::runtime_component_listing &entry) {
                return entry.component == row.component;
            };
            if (!listed.has_value()) {
                continue;
            }
            const auto entry = std::find_if(listed->begin(), listed->end(), listsRow);
            if (entry == listed->end()) {
                continue;
            }
            file = loaded->root_directory() / entry->file;
        } else {
            file = services.engineDirectory / core::dynamic_library::decorate_name(row.library);
        }
        held_runtime_component &held = sHeldComponents[index];
        if (held.holders > 0) {
            ++held.holders;
            mRuntimeComponents.push_back(row.component);
            CONJURE_LOG_INFO(
              LOG_ENGINE,
              "runtime component '{}' is loaded already, from '{}'",
              core::runtime_component_name(row.component),
              runtime_component_path_text(held.library.path())
            );
            continue;
        }
        core::result<core::dynamic_library> library = load_runtime_component(row.component, file);
        if (!library.has_value()) {
            const std::string message = std::format(
              "runtime component '{}' did not load from '{}': {}",
              core::runtime_component_name(row.component),
              runtime_component_path_text(file),
              library.get_error().to_string()
            );
            if (loadsListed) {
                return core::make_error(engine_error::RUNTIME_COMPONENT_FAILED, message);
            }
            CONJURE_LOG_ERROR(LOG_ENGINE, "{}; what needs it fails on its own", message);
            continue;
        }
        CONJURE_LOG_INFO(
          LOG_ENGINE,
          "runtime component '{}' loaded from '{}'",
          core::runtime_component_name(row.component),
          runtime_component_path_text(file)
        );
        held.library = std::move(library).value();
        held.holders = 1;
        mRuntimeComponents.push_back(row.component);
    }
    // The rasteriser is process-wide, but only a holder's glyph pool may use it: the library unloads when its last
    // holder stops, while an application that does not hold it may still run.
    services.holdsFreetype =
      std::ranges::find(mRuntimeComponents, core::runtime_component::FREETYPE) != mRuntimeComponents.end();

    mContext.frameMemory = services.frameMemory.get();
    mContext.jobs = &services.jobs;
    mContext.filesystem = &services.mounts;
    mContext.checks = &services.checks;
    return core::result<void>::success();
}

void application::stop_core() {
    // The subsystems have stopped, so the UI's glyph pool, which keeps the rasteriser it picked up, is gone: the
    // rasteriser goes next, then its library, last loaded first.
    while (!mRuntimeComponents.empty()) {
        release_runtime_component(mRuntimeComponents.back());
        mRuntimeComponents.pop_back();
    }
    mContext.checks = nullptr;
    mContext.filesystem = nullptr;
    mContext.jobs = nullptr;
    mContext.frameMemory = nullptr;
    if (mServices == nullptr) {
        return;
    }
    engine_services &services = *mServices;
    for (const std::string &scheme : services.mounts.schemes()) {
        CONJURE_UNUSED(services.mounts.unmount(scheme));
    }
    services.cookedFileSystem.reset();
    services.assetsFileSystem.reset();
    services.projectFileSystem.reset();
    services.engineFileSystem.reset();
    services.frameMemory.reset();
    services.jobs.stop();
    // Once more, for what the subsystems and the last jobs posted while they stopped: after this no thread the
    // application started is left to post.
    drop_main_thread_tasks(*mMainThreadQueue);
    if (services.logFileSink != nullptr) {
        // The last hold removes the sink and flushes it; a host's hold keeps it installed for what follows.
        core::log::release_log_file(services.logFileSink);
        services.logFileSink.reset();
    }
    core::log::flush();
    core::log::set_global_level(services.previousGlobalLevel);
    mServices.reset();
}

core::result<void> application::start_subsystems() {
    engine_services &services = *mServices;
    mSubsystems.clear();
    mStartedSubsystemCount = 0;
    // The subsystems refused from a module go when its last code has run and its library is still mapped: as the
    // library closes, or, for a module that closes none (a static one), as its load is reported failed. Before the
    // library's tasks are dropped, because a destructor may post one.
    services.closingLibrarySubsystems = services.events.subscribe<modules::module_binary_closing_event>(
      [this](const modules::module_binary_closing_event &closing) {
          drop_refused_subsystems(closing.id);
      }
    );
    services.failedLoadSubsystems = services.events.subscribe<modules::module_load_failed_event>(
      [this](const modules::module_load_failed_event &failed) {
          drop_refused_subsystems(failed.id);
      }
    );
    services.closingLibraryTasks = drop_tasks_of_a_closing_library(services, *mMainThreadQueue);

    // Built-in adapters in the documented order (steps 6-15).
    mSubsystems.push_back(std::make_unique<platform_subsystem>(services));
    mSubsystems.push_back(std::make_unique<rhi_subsystem>(services));
    mSubsystems.push_back(std::make_unique<assets_subsystem>(services));
    mSubsystems.push_back(std::make_unique<ecs_subsystem>(services));
    mSubsystems.push_back(std::make_unique<scene_subsystem>(services));
#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    mSubsystems.push_back(std::make_unique<audio_subsystem>(services));
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    mSubsystems.push_back(std::make_unique<physics_subsystem>(services));
#endif
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    mSubsystems.push_back(std::make_unique<renderer_subsystem>(services));
#endif
    mSubsystems.push_back(std::make_unique<ui_subsystem>(services));
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    mSubsystems.push_back(std::make_unique<scripting_subsystem>(services));
#else
    // No subsystem exists to answer for scripting, so the one line a run needs is logged here: asked for
    // scripts (--scripting, or a project with a game assembly), this build runs none (06 D12).
    if (asks_for_missing_scripting_module(mDesc.config)) {
        CONJURE_LOG_WARN(
          LOG_ENGINE,
          "scripting: enabled in the configuration, but this build has no scripting module "
          "(CONJURE_WITH_SCRIPTING=OFF); no C# script runs"
        );
    }
#endif
    mSubsystems.push_back(std::make_unique<modules_subsystem>(services));
    const usize modulesIndex = mSubsystems.size() - 1;
    mUserSubsystemBegin = mSubsystems.size();
    mUserSubsystemCount = 0;

    // Steps 6-16: startup in order. The user-added subsystems join once the modules step (15) has run, so
    // step 16 follows it (06 3.4). A module adds none: add_subsystem() refuses it and fails its load.
    for (usize index = 0; index < mSubsystems.size(); ++index) {
        engine_subsystem &subsystem = *mSubsystems[index];
        const core::result<void> started = subsystem.startup(mContext);
        if (!started.has_value()) {
            // The failed step cleans up what it half-built; the started ones unwind in reverse. When it is the
            // modules step, that unloads the modules which did load, so the tasks queued by then go first, as they
            // do while the subsystems stop.
            const core::event_subscription dropping =
              drop_tasks_before_each_unload(services.events, *mMainThreadQueue);
            subsystem.shutdown(mContext);
            return started;
        }
        ++mStartedSubsystemCount;
        if (mDesc.progress) {
            mDesc.progress(mContext, application_progress::LOADING);
        }
        CONJURE_LOG_DEBUG(LOG_ENGINE, "subsystem '{}' started (step {})", subsystem.name(), index + 6);
        if (index == modulesIndex) {
            mUserSubsystemBegin = mSubsystems.size();
            mUserSubsystemCount = mUserSubsystems.size();
            for (std::unique_ptr<engine_subsystem> &user : mUserSubsystems) {
                mSubsystems.push_back(std::move(user));
            }
            mUserSubsystems.clear();
        }
    }

    // Step 17.
    for (const std::unique_ptr<engine_subsystem> &subsystem : mSubsystems) {
        CONJURE_TRY(subsystem->post_startup(mContext));
        if (mDesc.progress) {
            mDesc.progress(mContext, application_progress::LOADING);
        }
    }

    // Step 18. A subsystem that cannot register a system stops startup (code sweep F078): the engine never runs
    // with part of its systems missing.
    if (services.scheduler != nullptr) {
        for (const std::unique_ptr<engine_subsystem> &subsystem : mSubsystems) {
            const core::result<void> registered = subsystem->register_systems(*services.scheduler, mContext);
            if (!registered.has_value()) {
                return registration_failure(subsystem->name(), registered.get_error(), services);
            }
        }
        const core::result<void> finalised = services.scheduler->finalise();
        if (!finalised.has_value()) {
            return core::make_error(
              engine_error::SCHEDULER_CONFLICT,
              std::format("scheduler rejected the registered systems: {}", finalised.get_error().to_string())
            );
        }
    }

    // Step 19.
    const core::result<void> attached = mLayers.attach_all(mContext);
    if (!attached.has_value()) {
        return attached;
    }

    // Step 20.
    return load_startup_scene();
}

void application::drop_refused_subsystems(modules::module_id module) {
    // Out of the list first: the destructors are the module's code, which may call back into the application.
    std::vector<std::unique_ptr<engine_subsystem>> dropped = {};
    for (refused_subsystem &refused : mRefusedSubsystems) {
        if (refused.module == module) {
            dropped.push_back(std::move(refused.subsystem));
        }
    }
    std::erase_if(mRefusedSubsystems, [](const refused_subsystem &refused) {
        return refused.subsystem == nullptr;
    });
}

void application::stop_subsystems() {
    // What is left belongs to modules that ended FAULTED: they run no more code, and their libraries stay mapped.
    mRefusedSubsystems.clear();
    const usize userBegin = std::min(mUserSubsystemBegin, mSubsystems.size());

    // Reverse startup order, with one exception: the asset manager owns payloads (scene and prefab archives,
    // the fallbacks of the scene types) that reference the component registry, so the assets adapter stops
    // before the ecs adapter instead of after it.
    std::vector<usize> order = {};
    for (usize index = mSubsystems.size(); index > 0; --index) {
        order.push_back(index - 1);
    }
    const auto position_of = [this, &order](std::string_view name) {
        for (usize slot = 0; slot < order.size(); ++slot) {
            if (mSubsystems[order[slot]]->name() == name) {
                return slot;
            }
        }
        return order.size();
    };
    const usize assetsSlot = position_of("assets");
    const usize ecsSlot = position_of("ecs");
    if (assetsSlot < order.size() && ecsSlot < order.size() && assetsSlot > ecsSlot) {
        const usize assetsIndex = order[assetsSlot];
        order.erase(order.begin() + static_cast<isize>(assetsSlot));
        order.insert(order.begin() + static_cast<isize>(ecsSlot), assetsIndex);
    }
    {
        // The modules unload in here. A task queued since the last drop, by a subsystem that stopped before them
        // or by a module as it deactivates, goes before the module it may come from does.
        const core::event_subscription dropping = mServices != nullptr
          ? drop_tasks_before_each_unload(mServices->events, *mMainThreadQueue)
          : core::event_subscription();
        for (const usize index : order) {
            if (index < mStartedSubsystemCount) {
                mSubsystems[index]->shutdown(mContext);
            }
        }
    }
    // Hand the user subsystems back so a reused application starts them again (initialise after a failure).
    std::vector<std::unique_ptr<engine_subsystem>> survivors = {};
    for (usize index = userBegin; index < mSubsystems.size() && index < userBegin + mUserSubsystemCount; ++index) {
        survivors.push_back(std::move(mSubsystems[index]));
    }
    mSubsystems.clear();
    for (std::unique_ptr<engine_subsystem> &survivor : survivors) {
        mUserSubsystems.push_back(std::move(survivor));
    }
    mStartedSubsystemCount = 0;
    mUserSubsystemBegin = 0;
    mUserSubsystemCount = 0;
}

core::result<void> application::load_startup_scene() {
    const engine_config &config = mDesc.config;
    if (config.startupSceneOverride.empty()) {
        return core::result<void>::success();
    }
    if (mServices->scenes == nullptr || mServices->assetManager == nullptr) {
        return core::result<void>::success();
    }

    const std::string assetPath = engine::detail::startup_scene_asset_path(config.startupSceneOverride);
    std::optional<core::error> failure = std::nullopt;
    const std::optional<assets::asset_id> id = mServices->assetManager->find(assetPath);
    // A source that no longer imports keeps its previous blob in the cache; a runtime must not run that stale
    // copy and exit OK. The editor keeps loading the cached copy so the scene can still be opened and fixed.
    const bool importFailed = id.has_value() && mServices->assetDatabase != nullptr
      && mServices->assetDatabase->status_of(*id) == assets::asset_record_status::IMPORT_FAILED;
    if (!id.has_value()) {
        failure = core::make_error(
          engine_error::STARTUP_SCENE_FAILED,
          std::format("startup scene '{}' is not a known asset", assetPath)
        );
    } else if (importFailed && !config.editor) {
        failure = core::make_error(
          engine_error::STARTUP_SCENE_FAILED,
          std::format(
            "startup scene '{}' failed to import; refusing the stale cached copy (the import error is logged above)",
            assetPath
          )
        );
    } else {
        core::event_subscription binding = {};
        ecs::observer_id loading = {};
        if (mDesc.progress) {
            mDesc.progress(mContext, application_progress::LOADING);
            scene::scene &active = mServices->scenes->active();
            binding = active.on_assets_bound().subscribe([this](std::span<const assets::asset_id>) {
                mDesc.progress(mContext, application_progress::LOADING);
            });
            // load() is synchronous. A large archive can keep making objects for longer than
            // the supervisor's entire idle allowance without reaching the first frame.
            loading = mServices->world->observe(
              active.ids().guid,
              ecs::component_event::ADDED,
              [this](ecs::world &, ecs::entity, ecs::component_id, ecs::command_buffer &) {
                  mDesc.progress(mContext, application_progress::LOADING);
              }
            );
        }
        const core::result<scene::scene_id> loaded = mServices->scenes->load(*id, scene::load_mode::REPLACE);
        if (loading.is_valid()) {
            mServices->world->unobserve(loading);
        }
        if (!loaded.has_value()) {
            failure = core::make_error(
              engine_error::STARTUP_SCENE_FAILED,
              std::format("startup scene '{}' failed to load: {}", assetPath, loaded.get_error().to_string())
            );
        }
    }
    if (!failure.has_value()) {
        CONJURE_LOG_INFO(LOG_ENGINE, "startup scene '{}' loaded", assetPath);
        return core::result<void>::success();
    }
    // Kept for startup_scene_failure(): the editor carries on, so the log line below is otherwise all there is.
    mStartupSceneFailure = failure;
    if (config.editor) {
        CONJURE_LOG_WARN(LOG_ENGINE, "{} (editor continues with an empty world)", failure->message());
        return core::result<void>::success();
    }
    return *failure;
}

core::result<void> application::run_frame(std::optional<f64> deltaOverride) {
    CONJURE_ASSERT(mState == application_state::RUNNING, "step_frame() on an application that is not RUNNING");
    if (mState != application_state::RUNNING || mFrameLoop == nullptr) {
        return core::make_error(engine_error::NOT_INITIALISED, std::format("step_frame() while {}", to_string(mState)));
    }
    CONJURE_ASSERT(!mInFrame, "step_frame() re-entered");
    if (mInFrame) {
        return core::make_error(engine_error::NOT_INITIALISED, "step_frame() re-entered from inside a frame");
    }
    // Module load, unload and reload requests queued since the last frame (editor commands, a module's own
    // requests) apply here, between frames: the module manager refuses them inside one (07_modules.md D5, code
    // sweep A14-1). The component registry is held across them (code sweep A14-3): an unload or reload takes a
    // module's component code out and gives it back at quiescent points only, so an off-thread reader that
    // opened between the consumers' checks and those steps would leave the type stuck. Readers that start
    // meanwhile wait for the hold; when the registry cannot be held now (a reader is open), the requests stay
    // queued for the next frame. Module entries and consumers therefore must not wait on a job that reads the
    // registry.
    // An export can still be executing module code on its captured assets. Leave module requests
    // queued until the cook lets the registrations go, without holding the live asset database.
    if (mServices->modules != nullptr && mServices->modules->pending_count() > 0 &&
        !mServices->importers.export_reading()) {
        const core::result<ecs::registry_redefinition_scope> held = mServices->components != nullptr
          ? mServices->components->hold_for_redefinition()
          : core::result<ecs::registry_redefinition_scope>(ecs::registry_redefinition_scope{});
        if (held.has_value()) {
            mServices->modules->apply_pending();
        } else {
            CONJURE_LOG_DEBUG(
              LOG_ENGINE,
              "{} module request(s) wait for the next frame: {}",
              mServices->modules->pending_count(),
              held.get_error().message()
            );
        }
    }
    mInFrame = true;
    const core::result<void> result = mFrameLoop->run_frame(deltaOverride);
    mInFrame = false;
    return result;
}

void application::raise_exit_code(exit_code code) noexcept {
    if (static_cast<int>(code) > static_cast<int>(mExitCode)) {
        mExitCode = code;
    }
}
