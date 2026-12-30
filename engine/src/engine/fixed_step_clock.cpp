#include "conjure/engine/fixed_step_clock.h"

#include "conjure/core/assert.h"

#include <cmath>

using namespace conjure;
using namespace conjure::engine;

/*===========================================================================*/
/*===========================================================================*/
// Constructors and destructors

fixed_step_clock::fixed_step_clock() {}

fixed_step_clock::fixed_step_clock(f32 fixedDeltaSeconds, u32 maxStepsPerFrame) {
    set_fixed_delta(fixedDeltaSeconds);
    set_max_steps_per_frame(maxStepsPerFrame);
}

fixed_step_clock::~fixed_step_clock() {}


/*===========================================================================*/
/*===========================================================================*/
// Public methods

fixed_step_result fixed_step_clock::advance(f64 scaledDeltaSeconds) {
    fixed_step_result result = {};
    if (std::isfinite(scaledDeltaSeconds) && scaledDeltaSeconds > 0.0) {
        mAccumulatorSeconds += scaledDeltaSeconds;
    }

    const f64 fixedDelta = static_cast<f64>(mFixedDeltaSeconds);
    // 1/60 in double falls just short of the configured float step. Keep the old one-step boundary
    // for such frames, but carry the shortfall instead of gifting that difference on every frame.
    // One millisecond of total lead lets exact 60 Hz recordings run for over five hours before a
    // step has to wait for the next frame. A longer recording still carries the full shortfall.
    constexpr f64 MAX_LEAD = 0.001;
    const bool wholeFrame = scaledDeltaSeconds > 0.0 && scaledDeltaSeconds <= fixedDelta &&
      static_cast<f32>(scaledDeltaSeconds) == mFixedDeltaSeconds;
    const bool roundUp = wholeFrame && mAccumulatorSeconds > 0.0 && mAccumulatorSeconds < fixedDelta &&
      fixedDelta - mAccumulatorSeconds <= MAX_LEAD;
    const f64 rawSteps = roundUp ? 1.0 : std::floor(accumulator() / fixedDelta);
    // Bound the quotient before converting it. Even a finite delta can represent more steps than fit in u64.
    if (rawSteps > static_cast<f64>(mMaxStepsPerFrame)) {
        // Spiral-of-death guard (D3): the leftover is discarded so one slow frame cannot snowball into
        // ever more steps on the next.
        result.stepCount = mMaxStepsPerFrame;
        result.droppedTime = true;
        mAccumulatorSeconds = 0.0;
    } else {
        result.stepCount = static_cast<u32>(rawSteps);
        mAccumulatorSeconds -= rawSteps * fixedDelta;
    }

    result.interpolationAlpha = static_cast<f32>(accumulator() / fixedDelta);
    if (result.interpolationAlpha >= 1.0f) {
        // Floating-point rounding of the subtraction can leave the ratio a hair above one.
        result.interpolationAlpha = std::nextafter(1.0f, 0.0f);
    }
    return result;
}

void fixed_step_clock::reset() noexcept {
    mAccumulatorSeconds = 0.0;
}

void fixed_step_clock::set_fixed_delta(f32 fixedDeltaSeconds) {
    CONJURE_ASSERT(
      std::isfinite(fixedDeltaSeconds) && fixedDeltaSeconds > 0.0f,
      "fixed_step_clock: the fixed delta must be positive ({})",
      fixedDeltaSeconds
    );
    if (!std::isfinite(fixedDeltaSeconds) || fixedDeltaSeconds <= 0.0f) {
        return;
    }
    mFixedDeltaSeconds = fixedDeltaSeconds;
}

void fixed_step_clock::set_max_steps_per_frame(u32 maxStepsPerFrame) {
    CONJURE_ASSERT(maxStepsPerFrame > 0, "fixed_step_clock: the step cap must be positive");
    if (maxStepsPerFrame == 0) {
        return;
    }
    mMaxStepsPerFrame = maxStepsPerFrame;
}
