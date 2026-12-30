#pragma once

#include "conjure/engine/engine_config.h"

#include "conjure/core/api.h"
#include "conjure/core/types.h"
#include "conjure/ecs/system_phase.h"

// Frame time (docs/design/06_engine_loop.md 2.1). Written only by the main thread between phases and
// read from any thread during a phase. Frame 0 uses unscaledDeltaTime = fixedDeltaTime so the first frame
// is deterministic and runs exactly one fixed step; a time scale of zero yields no fixed steps and a
// deltaTime of zero while UPDATE still runs.

namespace conjure::engine {

    struct engine_time {
        f64 time = 0.0;                     // scaled seconds since the first frame
        f64 unscaledTime = 0.0;             // real seconds since the first frame (after the frame clamp)
        f64 fixedTime = 0.0;                // scaled seconds advanced by fixed steps so far (fixedDeltaTime each)
        f32 deltaTime = 0.0f;               // scaled, clamped frame delta
        f32 unscaledDeltaTime = 0.0f;       // clamped frame delta before the time scale
        f32 fixedDeltaTime = 1.0f / 60.0f;
        f32 timeScale = 1.0f;
        f32 interpolationAlpha = 0.0f;      // accumulator / fixedDeltaTime in [0, 1); valid from UPDATE onwards
        u64 frameIndex = 0;
        u64 fixedStepIndex = 0;             // total fixed steps since startup
        u32 fixedStepsThisFrame = 0;
        bool inFixedStep = false;           // true while FIXED_UPDATE, PHYSICS_STEP or FIXED_END runs
        // The accumulator's step cap (the spiral-of-death guard) fired this frame, or a forced Step above a time scale
        // of one stopped at MAX_SCALED_FIXED_STEPS.
        bool droppedFixedTime = false;
        // The frame ran the simulation branch of frame step 7 (RUNNING, a STEP_ONCE frame, forced fixed steps);
        // false under PAUSED. It says the branch ran, not that time advanced: at time scale 0 the branch runs with
        // a zero scaled delta and no fixed step, forced steps included. Set from step 7 on; a game UI's clock reads
        // it.
        bool simulatedThisFrame = false;

        [[nodiscard]] bool operator==(const engine_time &) const = default;
    };

    /// <summary>
    /// Step 1 of the frame: clamps the raw delta to maxFrameDeltaSeconds, applies the time scale,
    /// advances time and unscaledTime, increments frameIndex and resets the per-frame fields
    /// (fixedStepsThisFrame, inFixedStep, droppedFixedTime, simulatedThisFrame). The first frame (frameIndex 0 on
    /// entry) ignores rawDeltaSeconds and uses fixedDeltaTime; negative or non-finite deltas count as zero, and so
    /// does a negative or non-finite time scale. Returns the scaled delta added to time, before the rounding to
    /// deltaTime, for the fixed-step accumulator.
    /// </summary>
    CONJURE_API f64 begin_frame(engine_time &time, const time_settings &settings, f64 rawDeltaSeconds) noexcept;

    /// <summary>
    /// Advances fixedTime by fixedDeltaTime and fixedStepIndex by one. The time scale is not applied again: it
    /// already decided how many fixed steps a frame runs. Over a run of ordinary frames, or of forced frames,
    /// fixedTime trails time by less than one fixed step at any scale. Rounding a frame to a whole step can put
    /// fixedTime ahead by at most one float epsilon in seconds. The fixed clock falls further behind
    /// when: a PAUSED frame runs no step but still advances time; the spiral-of-death guard drops the leftover
    /// (droppedFixedTime); a forced frame above a time scale of one whose scaled step count exceeds the larger of
    /// its request and MAX_SCALED_FIXED_STEPS stops there and drops the rest and the carried fraction
    /// (droppedFixedTime, application::step_fixed); or play switches between ordinary and forced frames, which drops
    /// one leftover fraction each time (a forced frame resets the fixed clock's accumulator, and an ordinary frame
    /// drops the forced frames' carried fraction).
    /// </summary>
    CONJURE_API void advance_fixed_step(engine_time &time) noexcept;

    /// <summary>
    /// The ecs::frame_info handed to scheduler::run_phase: deltaTime is the fixed delta inside a fixed
    /// phase and the frame delta elsewhere (R2); fixedStepIndex is the running step's index inside a fixed
    /// phase (the steps completed before it) and the frame's total after its steps elsewhere.
    /// </summary>
    [[nodiscard]] CONJURE_API ecs::frame_info make_frame_info(const engine_time &time) noexcept;
}
