#include "engine/frame_loop.h"

#include "engine/frame_pacer.h"
#include "engine/main_thread_queue.h"

#include "conjure/engine/engine_error.h"
#include "conjure/engine/engine_phase.h"
#include "conjure/engine/game_screen.h"
#include "conjure/engine/log_category.h"
#include "conjure/engine/ui_event_router.h"

#include "conjure/core/clock.h"
#include "conjure/core/jobs/main_thread.h"
#include "conjure/core/log.h"
#include "conjure/platform/event.h"
#include "conjure/platform/input.h"
#include "conjure/platform/window.h"
#include "conjure/rhi/rhi_error.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/renderer.h"
    #include "conjure/ui/ui_runtime.h"
#endif
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <utility>

using namespace conjure;
using namespace conjure::engine;

namespace {

    // Absorbs the rounding of fixedSteps * timeScale, so that a scale such as 0.1 (not exact in binary) still
    // completes a step after ten forced frames instead of one frame later.
    constexpr f64 FORCED_STEP_EPSILON = 1.0e-9;

    struct forced_steps {
        u32 stepCount = 0;
        f64 carry = 0.0;
        bool capped = false;            // above a scale of one, the count stopped at its cap and the rest was dropped
    };

    [[nodiscard]] f32 to_milliseconds(f64 seconds) noexcept {
        return static_cast<f32>(seconds * 1000.0);
    }

    // A forced step honours the time scale (code sweep F146 'scaled'): fixedSteps at
    // scale s simulate fixedSteps * s steps' worth of time. The whole steps run now and the fraction carries to the
    // next forced frame, so a run of forced frames at any scale advances fixedTime by the same scaled time as time,
    // to within one step; paused frames still advance time. At a scale of one or less the count is exact and never
    // above the request (R13: the editor asked for exactly this much simulation). Above one it stops at the larger
    // of the request and MAX_SCALED_FIXED_STEPS (exit sweep ES2): a game's huge time scale must not turn one editor
    // Step into billions of steps on the main thread; the steps past the cap and the carried fraction are dropped.
    // This cap is not the accumulator's per-frame step cap, which a forced frame never applies.
    [[nodiscard]] forced_steps scale_forced_steps(u32 requested, f32 timeScale, f64 carry) noexcept {
        const f64 exact = static_cast<f64>(requested) * static_cast<f64>(timeScale) + carry;
        const f64 whole = std::floor(exact + FORCED_STEP_EPSILON);
        const u32 cap = timeScale > 1.0f
          ? std::max(requested, MAX_SCALED_FIXED_STEPS)
          : std::numeric_limits<u32>::max();
        forced_steps result = {};
        if (whole > static_cast<f64>(cap)) {
            // At a scale of one or less the count never exceeds the request, so only the cap above one is reached.
            result.stepCount = cap;
            result.capped = true;
            return result;
        }
        result.stepCount = static_cast<u32>(whole);
        result.carry = std::clamp(exact - whole, 0.0, 1.0 - FORCED_STEP_EPSILON);
        return result;
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

frame_loop::frame_loop(application &app, engine_services &services) :
    mApp(&app),
    mServices(&services) {}

frame_loop::~frame_loop() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

core::result<void> frame_loop::run_frame(std::optional<f64> deltaOverride) {
    application &app = *mApp;
    engine_context &context = app.mContext;
    const engine_config &config = app.mDesc.config;
    const core::stopwatch frameWatch = {};
    mSample = {};
    ++mFrameCount;
    mJobsExecutedAtFrameStart = mServices->jobs.stats().executed;
    if (app.mPacer != nullptr) {
        app.mPacer->begin_frame();
    }

    // 1. Time.
    const bool fixedStepsForced = app.mFixedStepsPending;
    mServices->forcedFixedSteps = fixedStepsForced;
    const u32 forcedSteps = app.mPendingFixedSteps;
    app.mFixedStepsPending = false;
    app.mPendingFixedSteps = 0;
    f64 rawDelta = measure_raw_delta(deltaOverride);
    if (app.mTimeScalePending) {
        // A scale requested during the last frame (request_time_scale, Play and Stop) starts with this one, before
        // begin_frame reads it: engine_time changes only between frames (19_ui_system.md 4.6).
        app.mTime.timeScale = app.mPendingTimeScale;
        app.mTimeScalePending = false;
    }
    time_settings timeSettings = config.time;
    timeSettings.timeScale = app.mTime.timeScale;
    if (fixedStepsForced) {
        // The unscaled frame delta is exactly fixedSteps * fixedDeltaTime (R13): the clamp must not shorten it, or
        // engine_time::time drifts away from fixedTime on every editor step. begin_frame scales it like any delta.
        const f64 forcedDelta = static_cast<f64>(forcedSteps) * static_cast<f64>(config.time.fixedDeltaSeconds);
        rawDelta = forcedDelta;
        timeSettings.maxFrameDeltaSeconds = std::max(timeSettings.maxFrameDeltaSeconds, static_cast<f32>(forcedDelta));
    }
    const bool firstForcedFrame = fixedStepsForced && app.mTime.frameIndex == 0;
    if (firstForcedFrame) {
        // Frame 0 would otherwise force one fixed step whatever the request says.
        app.mTime.frameIndex = 1;
    }
    const f64 scaledDelta = begin_frame(app.mTime, timeSettings, rawDelta);
    if (firstForcedFrame) {
        app.mTime.frameIndex = 1;
    }

    // 2. Frame memory.
    if (mServices->frameMemory != nullptr) {
        mServices->frameMemory->reset();
    }

    // 3. Events and input. The swapchain is resized once, after the pump: to the newest size the events brought, or
    //    else to the size an earlier frame queued (a failed resize's one retry, an OUT_OF_DATE answer).
    pump_events();
    settle_ui_capture();
    apply_pending_resize();

    // 4. Main-thread tasks. The core queue is drained only when something is queued: its drain builds a
    // local task vector, which costs a block per frame under MSVC's debug iterators even when empty.
    if (app.mMainThreadQueue != nullptr && app.mMainThreadQueue->pending_count() > 0) {
        app.mMainThreadQueue->drain();
    }
    if (core::jobs::main_thread_queue_size() > 0) {
        core::jobs::drain_main_thread_queue();
    }

    // 5. Subsystem and layer frame begin.
    for (const std::unique_ptr<engine_subsystem> &subsystem : app.mSubsystems) {
        subsystem->begin_frame(context);
    }
    app.mLayers.frame_begin(context);

    // 6. FRAME_BEGIN.
    run_phase(ecs::system_phase::FRAME_BEGIN);

    // 7. Simulation.
    const bool simulate = app.mSimulationMode != simulation_mode::PAUSED || fixedStepsForced;
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    // A slow running frame keeps its edges, even if it runs no step. Paused frames discard theirs
    // and anything still pending. An explicit Step counts as simulation even while the editor is paused.
    if (mServices->scripting != nullptr && (!simulate || app.mTime.timeScale == 0.0f || mLostFocusThisFrame)) {
        mServices->scripting->clear_fixed_input();
    }
#endif
    if (simulate) {
        app.mTime.simulatedThisFrame = true;
        u32 steps = 0;
        if (fixedStepsForced) {
            const forced_steps scaled = scale_forced_steps(forcedSteps, app.mTime.timeScale, app.mForcedStepCarry);
            steps = scaled.stepCount;
            app.mForcedStepCarry = scaled.carry;
            app.mFixedClock.reset();
            app.mTime.interpolationAlpha = static_cast<f32>(scaled.carry);
            app.mTime.droppedFixedTime = scaled.capped;
        } else {
            // Resuming drops the carried fraction of a forced step: the accumulator restarts from zero.
            app.mForcedStepCarry = 0.0;
            const fixed_step_result advanced = app.mFixedClock.advance(scaledDelta);
            steps = advanced.stepCount;
            app.mTime.interpolationAlpha = advanced.interpolationAlpha;
            app.mTime.droppedFixedTime = advanced.droppedTime;
        }
        app.mTime.fixedStepsThisFrame = steps;
        run_fixed_steps(steps);
        if (app.mTime.droppedFixedTime && fixedStepsForced) {
            // One per request: a capped Step is the user's own action, never a per-frame stream.
            CONJURE_LOG_WARN(
              LOG_ENGINE,
              "frame {}: a step of {} fixed steps at time scale {} stopped at {} steps; the rest was dropped",
              app.mTime.frameIndex,
              forcedSteps,
              app.mTime.timeScale,
              steps
            );
        } else if (app.mTime.droppedFixedTime) {
            const f64 now = app.mClock->now_seconds();
            if (now - mLastDroppedWarningSeconds >= DROPPED_TIME_WARNING_INTERVAL_SECONDS) {
                mLastDroppedWarningSeconds = now;
                CONJURE_LOG_WARN(
                  LOG_ENGINE,
                  "frame {}: fixed-step accumulator exceeded {} steps; leftover time dropped",
                  app.mTime.frameIndex,
                  app.mFixedClock.max_steps_per_frame()
                );
            }
        }
        run_phase(ecs::system_phase::UPDATE);
        app.mLayers.update(context);
        run_phase(ecs::system_phase::LATE_UPDATE);
    } else {
        app.mTime.fixedStepsThisFrame = 0;
        run_phase_filtered(ecs::system_phase::UPDATE, ecs::system_flags::RUNS_WHILE_PAUSED);
        app.mLayers.update(context);
        run_phase_filtered(ecs::system_phase::LATE_UPDATE, ecs::system_flags::RUNS_WHILE_PAUSED);
    }
    if (app.mSimulationMode == simulation_mode::STEP_ONCE || fixedStepsForced) {
        app.mSimulationMode = simulation_mode::PAUSED;
    }

    // 8. TRANSFORM, 9. SYNC: always.
    run_phase(ecs::system_phase::TRANSFORM);
    run_phase(ecs::system_phase::SYNC);

    // 10. Extraction, 11. Render.
    bool presentHappened = false;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (mServices->renderer != nullptr) {
        mServices->extractTarget = &mServices->renderer->begin_extract();
        // The editor learns the Game panel's pixel size when laying out the dock, after the HUD's SYNC.
        // Follow a resize of that same picture before extraction. Scripts still see it at the next frame begin.
        const game_ui_surface &surface = app.current_game_ui_surface();
        const math::vec2 previousSize = surface.surfaceSize;
        const u64 previousTarget = surface.pictureTarget;
        app.mLayers.imgui(context);
        app.mLayers.imgui_end(context);
        if (config.editor && context.ui != nullptr && surface.surfaceSize != previousSize &&
            surface.mode == game_ui_surface_mode::PICTURE && !surface.is_empty() &&
            previousTarget != 0 && surface.pictureTarget == previousTarget) {
            context.ui->refit_surface(ui::GAME_CONTEXT, {math::vec2(0.0f), surface.surfaceSize});
        }
        run_phase(ecs::system_phase::EXTRACT);
        mServices->renderer->end_extract();
        mServices->extractTarget = nullptr;

        const bool minimised = mServices->window != nullptr && mServices->window->is_minimised();
        if (!minimised) {
            presentHappened = render();
        }
    } else {
        app.mLayers.imgui(context);
        app.mLayers.imgui_end(context);
    }
#else
    app.mLayers.imgui(context);
    app.mLayers.imgui_end(context);
#endif

    // 12. FRAME_END.
    run_phase(ecs::system_phase::FRAME_END);

    // 13. Subsystem and layer frame end.
    for (usize index = app.mSubsystems.size(); index > 0; --index) {
        app.mSubsystems[index - 1]->end_frame(context);
    }
    app.mLayers.frame_end(context);
    app.mLayers.apply_pending(context);

    // 14. Pacing.
    if (app.mPacer != nullptr) {
        mSample.pacerSleepMilliseconds = to_milliseconds(app.mPacer->end_frame(presentHappened));
    }

    // 15. Statistics.
    mSample.frameMilliseconds = to_milliseconds(frameWatch.elapsed_seconds());
    mSample.fixedSteps = app.mTime.fixedStepsThisFrame;
    mSample.jobsExecuted = static_cast<u32>(std::min<u64>(
      mServices->jobs.stats().executed - mJobsExecutedAtFrameStart,
      0xFFFFFFFFu
    ));
    if (mServices->frameMemory != nullptr) {
        mSample.frameMemoryHighWater = mServices->frameMemory->stats().highWaterBytes;
    }
    mSample.droppedFixedTime = app.mTime.droppedFixedTime;
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    if (mServices->scripting != nullptr) {
        const scripting::managed_memory_delta managed = mServices->scripting->sample_managed_memory();
        mSample.managedAllocatedBytes = managed.allocatedBytes;
        mSample.managedHeapBytes = managed.heapBytes;
        mSample.managedCollections = managed.collections;
        mSample.managedFullCollections = managed.fullCollections;
    }
#endif
    app.mStats.commit(mSample);

    // 16. Frame budget.
    if (config.maxFrames != 0 && app.mTime.frameIndex >= config.maxFrames) {
        app.request_quit(exit_code::OK);
    }
    return core::result<void>::success();
}

void frame_loop::inject_render_failure(core::error error, u32 frameCount) {
    if (frameCount == 0) {
        mInjectedRenderFailure = std::nullopt;
        mInjectedRenderFailureFrames = 0;
        return;
    }
    mInjectedRenderFailure = std::move(error);
    mInjectedRenderFailureFrames = frameCount;
}


/*===========================================================================*/
/*===========================================================================*/
// Private methods

f64 frame_loop::measure_raw_delta(std::optional<f64> deltaOverride) {
    const f64 now = mApp->mClock->now_seconds();
    f64 raw = 0.0;
    if (deltaOverride.has_value()) {
        raw = *deltaOverride;
    } else if (mApp->mDesc.config.time.forcedFrameDeltaSeconds > 0.0f) {
        raw = static_cast<f64>(mApp->mDesc.config.time.forcedFrameDeltaSeconds);
    } else if (mHasPreviousFrame) {
        raw = now - mLastFrameClockSeconds;
    } else {
        raw = static_cast<f64>(mApp->mDesc.config.time.fixedDeltaSeconds);
    }
    mLastFrameClockSeconds = now;
    mHasPreviousFrame = true;
    return raw;
}

void frame_loop::pump_events() {
    application &app = *mApp;
    mLostFocusThisFrame = false;
    platform::window *window = mServices->window.get();
    std::span<const platform::event> events = {};
    if (window != nullptr) {
        events = window->pump_events();
    }
    app.take_framed_screen();
    bool closeHandled = false;
    for (const platform::event &event : events) {
        if (platform::event_as<platform::close_event>(event) != nullptr) {
            closeHandled = true;
            if (handle_close_request()) {
                // A layer keeps the window open and asks first: the request goes no further.
                continue;
            }
        }
        handle_window_event(event);
        if (const platform::mouse_move_event *move = platform::event_as<platform::mouse_move_event>(event);
            move != nullptr) {
            // DISABLED reports places outside the window: a press after it counts until the window names a real one.
            const bool real = window->current_cursor_mode() != platform::cursor_mode::DISABLED;
            mPointer = real ? std::optional<math::vec2>(move->position) : std::nullopt;
        }
        if (!app.mLayers.dispatch_event(app.mContext, event)) {
            route_game_event(event, false);
        }
    }

    // Route in issue order, even on a paused or windowless frame. Take each event by value: a router may
    // remove itself (cancelling this batch) or enqueue more input for the next frame.
    const usize count = app.mGameInput.size();
    if (count != 0) {
        const u64 generation = app.mGameInputGeneration;
        for (usize i = 0; i < count && generation == app.mGameInputGeneration; ++i) {
            route_game_event(platform::to_event(app.mGameInput[i]), true);
        }
        if (generation == app.mGameInputGeneration) {
            app.mGameInput.erase(app.mGameInput.begin(), app.mGameInput.begin() + static_cast<isize>(count));
        }
    }
    if (mServices->input != nullptr) {
        mServices->input->end_frame();
    }
    // A close without a close_event (window::request_close) is asked about the same way, once per pump.
    if (!closeHandled && window != nullptr && window->should_close()) {
        (void) handle_close_request();
    }
}

void frame_loop::route_game_event(const platform::event &event, bool sent) {
    application &app = *mApp;
    const u64 generation = app.mGameInputGeneration;
    if (const auto *move = platform::event_as<platform::mouse_move_event>(event); move != nullptr) {
        if (sent) {
            app.mSentPointer = move->position;
        }
        app.mUsingSentPointer = sent;
    } else if (platform::event_as<platform::cursor_enter_event>(event) != nullptr) {
        app.mUsingSentPointer = false;
    } else if (app.mUsingSentPointer != sent &&
      (platform::event_as<platform::mouse_button_event>(event) != nullptr ||
       platform::event_as<platform::mouse_scroll_event>(event) != nullptr)) {
        // A button carries no coordinates. Restore its own pointer before hit testing, including on a tap's
        // delayed release. Switching sources is not a mouse delta.
        if (mServices->input != nullptr) {
            mServices->input->skip_next_mouse_delta();
        }
        const math::vec2 position = sent ? app.mSentPointer : mPointer.value_or(math::vec2(0.0f));
        route_game_event(platform::mouse_move_event{.position = position}, sent);
        if (generation != app.mGameInputGeneration) {
            return;
        }
    }
    if (lands_in_bar(event, sent)) {
        return;
    }
    if (app.route_ui_event(event) && ui_may_consume(event)) {
        return;
    }
    if (mServices->input != nullptr) {
        if (!sent) {
            mServices->input->apply(event);
        } else if (generation == app.mGameInputGeneration) {
            mServices->input->inject(event);
        }
    }
}

/// <summary>
/// True for a press or a scroll with the pointer in a black bar beside the game's picture, the window's own or one a
/// host shows (game_picture::framed): it is outside the game, as a click beside the window is, and reaches neither its
/// UI nor its scripts. A release always goes through, so nothing stays held, and so does everything while the game
/// holds the cursor (DISABLED, CAPTURED), whose position means nothing then.
/// </summary>
bool frame_loop::lands_in_bar(const platform::event &event, bool sent) const {
    const platform::mouse_button_event *button = platform::event_as<platform::mouse_button_event>(event);
    const bool pressed = button != nullptr && button->action != platform::button_action::RELEASE;
    if (!pressed && platform::event_as<platform::mouse_scroll_event>(event) == nullptr) {
        return false;
    }
    const platform::window *window = mServices->window.get();
    const platform::cursor_mode mode =
      window != nullptr ? window->current_cursor_mode() : platform::cursor_mode::NORMAL;
    if ((!sent && !mPointer) || mode == platform::cursor_mode::DISABLED || mode == platform::cursor_mode::CAPTURED) {
        return false;
    }
    const game_screen &screen = mApp->mFramedScreen;
    return screen.framed && !screen.contains(sent ? mApp->mSentPointer : mPointer.value());
}

void frame_loop::settle_ui_capture() {
    application &app = *mApp;
    ui_event_router *router = app.mUiRouter;
    app.mInUiCallback = true;
    const ui_capture_flags flags = router != nullptr ? router->settle_capture_flags() : ui_capture_flags::NONE;
    app.mInUiCallback = false;
    // A router that removed or replaced itself while settling no longer describes this frame's input.
    app.mUiCapture = app.mUiRouter == router ? flags : ui_capture_flags::NONE;
}

bool frame_loop::handle_close_request() {
    application &app = *mApp;
    if (app.mLayers.dispatch_close_request(app.mContext)) {
        mServices->window->cancel_close();
        return true;
    }
    app.request_quit(exit_code::OK);
    return false;
}

void frame_loop::handle_window_event(const platform::event &event) {
    application &app = *mApp;
    if (const platform::focus_event *focus = platform::event_as<platform::focus_event>(event); focus != nullptr) {
        // Even an immediate regain cannot make the previous gameplay input current again.
        if (!focus->focused) {
            mLostFocusThisFrame = true;
        }
        if (app.mPacer != nullptr) {
            app.mPacer->set_unfocused(!focus->focused);
        }
        return;
    }
    const platform::framebuffer_resized_event *resized = platform::event_as<platform::framebuffer_resized_event>(event);
    if (resized != nullptr && resized->width > 0 && resized->height > 0) {
        // Applied after the pump (apply_pending_resize), so a pump that brings several sizes resizes once.
        mResizeEvent = math::uvec2(resized->width, resized->height);
    }
}

void frame_loop::run_phase(ecs::system_phase phase) {
    if (mServices->scheduler == nullptr) {
        return;
    }
    const core::stopwatch watch = {};
    set_phase_in_flight(true);
    mServices->scheduler->run_phase(phase, make_frame_info(mApp->mTime));
    set_phase_in_flight(false);
    mSample.phaseMilliseconds[phase_index(phase)] += to_milliseconds(watch.elapsed_seconds());
}

void frame_loop::run_phase_filtered(ecs::system_phase phase, ecs::system_flags required) {
    if (mServices->scheduler == nullptr) {
        return;
    }
    const core::stopwatch watch = {};
    set_phase_in_flight(true);
    mServices->scheduler->run_phase_filtered(phase, make_frame_info(mApp->mTime), required);
    set_phase_in_flight(false);
    mSample.phaseMilliseconds[phase_index(phase)] += to_milliseconds(watch.elapsed_seconds());
}

void frame_loop::set_phase_in_flight(bool inFlight) noexcept {
    if (mServices->frameMemory != nullptr) {
        mServices->frameMemory->set_phase_in_flight(inFlight);
    }
}

void frame_loop::run_fixed_steps(u32 stepCount) {
    engine_time &time = mApp->mTime;
    time.inFixedStep = true;
    for (u32 step = 0; step < stepCount; ++step) {
        for (const ecs::system_phase phase : FIXED_PHASES) {
            run_phase(phase);
        }
        advance_fixed_step(time);
    }
    time.inFixedStep = false;
}

bool frame_loop::render() {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    const core::stopwatch watch = {};
    core::result<void> rendered = mServices->renderer->render_frame();
    mSample.submitMilliseconds = to_milliseconds(watch.elapsed_seconds());
    if (mInjectedRenderFailure.has_value()) {
        // Test hook (application::inject_render_failure): the renderer ran, its verdict is overruled.
        rendered = core::result<void>(*mInjectedRenderFailure);
        --mInjectedRenderFailureFrames;
        if (mInjectedRenderFailureFrames == 0) {
            mInjectedRenderFailure = std::nullopt;
        }
    }
    if (mServices->device != nullptr) {
        mServices->device->run_garbage_collection();
    }
    if (!rendered.has_value()) {
        handle_render_failure(rendered.get_error());
        return false;
    }
    mConsecutiveRenderFailures = 0;
    mLastRenderError.clear();
    if (mServices->renderer->stats().swapchainOutOfDate) {
        queue_out_of_date_resize();
    }
    return mServices->swapchain != nullptr && mApp->mDesc.config.window.vsync;
#else
    return false;
#endif
}

void frame_loop::handle_render_failure(const core::error &error) {
    application &app = *mApp;
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    const bool rendererLost = mServices->renderer != nullptr && mServices->renderer->is_lost();
    const bool lost = error.is(rhi::rhi_error::DEVICE_LOST) || rendererLost;
    if (lost) {
        CONJURE_LOG_ERROR(LOG_ENGINE, "graphics device lost: {}", error.to_string());
        if (mServices->renderer != nullptr) {
            mServices->renderer->on_device_lost();
        }
        app.request_quit(exit_code::DEVICE_LOST);
        return;
    }
#endif
    const std::string message = error.to_string();
    if (message != mLastRenderError) {
        mLastRenderError = message;
        CONJURE_LOG_ERROR(LOG_ENGINE, "render_frame failed: {}", message);
    }
    ++mConsecutiveRenderFailures;
    if (mConsecutiveRenderFailures >= MAX_CONSECUTIVE_RENDER_FAILURES) {
        CONJURE_LOG_ERROR(LOG_ENGINE, "{} consecutive render failures; stopping", mConsecutiveRenderFailures);
        app.request_quit(exit_code::RUNTIME_FAILURE);
    }
}

void frame_loop::queue_out_of_date_resize() {
    // The swapchain asked to be resized (rhi_error::OUT_OF_DATE) but the window may report no new size: the surface
    // changed at the same size (a display mode or output change), so no resize event would ever come and every
    // later acquire would fail (code sweep L-port-1). The next frame resizes to the framebuffer size; a minimised
    // window (0 x 0) is left alone, as the resize events leave it. A resize already queued keeps its place.
    if (mServices->window == nullptr || mPendingResize.has_value()) {
        return;
    }
    const math::uvec2 size = mServices->window->framebuffer_size();
    if (size.x == 0 || size.y == 0) {
        return;
    }
    mPendingResize = pending_resize{.size = size, .queuedFrame = mFrameCount};
}

void frame_loop::apply_pending_resize() {
    if (mResizeEvent.has_value()) {
        // A newer size replaces whatever an earlier frame queued (code sweep A13-1). A different size is a new
        // resize with its own retry: during a drag each size may fail once without ending the process.
        const math::uvec2 size = *mResizeEvent;
        mResizeEvent = std::nullopt;
        if (mPendingResize.has_value() && mPendingResize->size != size) {
            mResizeFailures = 0;
        }
        mPendingResize = std::nullopt;
        apply_resize(size);
        return;
    }
    // A resize queued in this frame waits for the next one: a retry in the frame that failed would meet the same
    // state and end the process on the second failure (code sweep A13-1, 06_engine_loop.md 6).
    if (!mPendingResize.has_value() || mPendingResize->queuedFrame >= mFrameCount) {
        return;
    }
    const math::uvec2 size = mPendingResize->size;
    mPendingResize = std::nullopt;
    apply_resize(size);
}

void frame_loop::apply_resize(math::uvec2 size) {
    if (mServices->swapchain == nullptr) {
        return;
    }
    // The renderer resizes its own swapchain: it must release its framebuffers over the back buffers before
    // the buffers can be recreated (renderer::resize_swapchain). Without a renderer nothing else holds them.
    core::result<void> resized = core::result<void>::success();
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    if (mServices->renderer != nullptr) {
        resized = mServices->renderer->resize_swapchain(size);
    } else {
        resized = mServices->swapchain->resize(size.x, size.y);
    }
#else
    resized = mServices->swapchain->resize(size.x, size.y);
#endif
    if (resized.has_value()) {
        mResizeFailures = 0;
        return;
    }
    ++mResizeFailures;
    if (mResizeFailures >= 2) {
        CONJURE_LOG_ERROR(LOG_ENGINE, "swapchain resize failed twice: {}", resized.get_error().to_string());
        mApp->request_quit(exit_code::RUNTIME_FAILURE);
        mResizeFailures = 0;
        return;
    }
    CONJURE_LOG_WARN(LOG_ENGINE, "swapchain resize failed, retrying next frame: {}", resized.get_error().to_string());
    mPendingResize = pending_resize{.size = size, .queuedFrame = mFrameCount};
}
