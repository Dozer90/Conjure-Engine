#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"
#include "conjure/testing/assert_capture.h"

#include "conjure/core/random.h"
#include "conjure/core/types.h"
#include "conjure/engine/fixed_step_clock.h"

#include <cmath>
#include <limits>

// fixed_step_clock.h (docs/design/06_engine_loop.md 2.2, D3): the pure accumulator with its clamped step
// count and render-side alpha.

using namespace conjure;
using namespace conjure::engine;

namespace {

    constexpr f32 STEP = 1.0f / 60.0f;
}

TEST_SUITE("engine/fixed_step_clock") {

    TEST_CASE("fixed_step_clock - zero delta gives zero steps") {
        fixed_step_clock clock(STEP, 8);
        const fixed_step_result result = clock.advance(0.0);
        CHECK(result.stepCount == 0);
        CHECK(result.interpolationAlpha == 0.0f);
        CHECK_FALSE(result.droppedTime);
    }

    TEST_CASE("fixed_step_clock - exact delta gives one step with alpha zero") {
        fixed_step_clock clock(STEP, 8);
        const fixed_step_result result = clock.advance(static_cast<f64>(STEP));
        CHECK(result.stepCount == 1);
        CHECK(result.interpolationAlpha < 1.0e-4f);
    }

    TEST_CASE("fixed_step_clock - a 60 Hz frame keeps its step and the next delta repays the rounding") {
        fixed_step_clock clock(STEP, 8);
        constexpr f64 DELTA = 1.0 / 60.0;
        const fixed_step_result result = clock.advance(DELTA);
        CHECK(result.stepCount == 1);
        CHECK(result.interpolationAlpha == 0.0f);
        CHECK(clock.accumulator() == 0.0);
        CHECK(clock.advance(0.0).stepCount == 0);
        CHECK(clock.advance(DELTA * 0.5).stepCount == 0);
        CHECK(std::abs(clock.accumulator() + static_cast<f64>(STEP) - DELTA * 1.5) < 1.0e-15);
    }

    TEST_CASE("fixed_step_clock - thirty minutes of exact 60 Hz frames take one step per frame") {
        fixed_step_clock clock(STEP, 8);
        constexpr u32 FRAMES = 30 * 60 * 60;
        u32 consecutive = 0;
        while (consecutive < FRAMES && clock.advance(1.0 / 60.0).stepCount == 1) {
            ++consecutive;
        }
        CHECK(consecutive == FRAMES);
        CHECK(clock.accumulator() == 0.0);
    }

    TEST_CASE("fixed_step_clock - the first step beyond a millisecond of lead waits for the next frame") {
        fixed_step_clock clock(STEP, 8);
        constexpr f64 DELTA = 1.0 / 60.0;
        constexpr f64 SHORTFALL = static_cast<f64>(STEP) - DELTA;
        constexpr u32 FRAMES = static_cast<u32>(0.001 / SHORTFALL);
        static_assert(FRAMES > 5 * 3600 * 60);
        u32 steps = 0;
        for (u32 frame = 0; frame < FRAMES; ++frame) {
            steps += clock.advance(DELTA).stepCount;
        }
        REQUIRE(steps == FRAMES);
        const auto crossing = clock.advance(DELTA);
        CHECK(crossing.stepCount == 0);
        CHECK_FALSE(crossing.droppedTime);
        CHECK(std::abs(clock.accumulator() - (DELTA - FRAMES * SHORTFALL)) < 1.0e-10);
        CHECK(clock.advance(DELTA).stepCount == 1);
    }

    TEST_CASE("fixed_step_clock - 30 and 20 Hz frames share one millisecond of lead across all their steps") {
        fixed_step_clock clock(STEP, 8);
        u32 rate = 30;
        SUBCASE("two steps per frame") {}
        SUBCASE("three steps per frame") {
            rate = 20;
        }
        const u32 steps = 60 / rate;
        const f64 delta = 1.0 / static_cast<f64>(rate);
        const f64 shortfall = static_cast<f64>(steps) * static_cast<f64>(STEP) - delta;
        REQUIRE(shortfall > 0.0);
        const u32 frames = static_cast<u32>(0.001 / shortfall);
        u32 consecutive = 0;
        for (; consecutive < frames; ++consecutive) {
            const auto result = clock.advance(delta);
            if (result.stepCount != steps || result.interpolationAlpha != 0.0f || result.droppedTime) {
                break;
            }
        }
        REQUIRE(consecutive == frames);
        const auto crossing = clock.advance(delta);
        CHECK(crossing.stepCount == steps - 1);
        CHECK_FALSE(crossing.droppedTime);
        const f64 remaining = static_cast<f64>(STEP) - static_cast<f64>(frames + 1) * shortfall;
        CHECK(std::abs(clock.accumulator() - remaining) < 1.0e-10);
    }

    TEST_CASE("fixed_step_clock - 1.4 steps never round up even within a millisecond of the next step") {
        fixed_step_clock clock(STEP, 8);
        const f64 step = static_cast<f64>(STEP);
        CHECK(clock.advance(0.55 * step).stepCount == 0);
        const auto result = clock.advance(1.4 * step);
        CHECK(result.stepCount == 1);
        CHECK(std::abs(result.interpolationAlpha - 0.95f) < 1.0e-6f);
        CHECK(std::abs(clock.accumulator() - 0.95 * step) < 1.0e-15);
    }

    TEST_CASE("fixed_step_clock - two half deltas give one step on the second") {
        fixed_step_clock clock(STEP, 8);
        CHECK(clock.advance(static_cast<f64>(STEP * 0.5f)).stepCount == 0);
        CHECK(clock.advance(static_cast<f64>(STEP * 0.5f)).stepCount == 1);
    }

    TEST_CASE("fixed_step_clock - two and a half steps give two steps and alpha one half") {
        fixed_step_clock clock(STEP, 8);
        const fixed_step_result result = clock.advance(static_cast<f64>(STEP * 2.5f));
        CHECK(result.stepCount == 2);
        CHECK(std::abs(result.interpolationAlpha - 0.5f) < 1.0e-3f);
    }

    TEST_CASE("fixed_step_clock - alpha stays in the unit interval") {
        fixed_step_clock clock(STEP, 8);
        core::random::random_engine random(42);
        for (u32 frame = 0; frame < 2000; ++frame) {
            const f32 delta = core::random::uniform(random, 0.0f, STEP * 3.0f);
            const fixed_step_result result = clock.advance(static_cast<f64>(delta));
            CHECK(result.interpolationAlpha >= 0.0f);
            CHECK(result.interpolationAlpha < 1.0f);
        }
    }

    TEST_CASE("fixed_step_clock - step cap drops the remainder and flags it") {
        fixed_step_clock clock(STEP, 4);
        const fixed_step_result result = clock.advance(static_cast<f64>(STEP * 10.0f));
        CHECK(result.stepCount == 4);
        CHECK(result.droppedTime);
        CHECK(clock.accumulator() == 0.0);
        CHECK(result.interpolationAlpha == 0.0f);
    }

    TEST_CASE("fixed_step_clock - a finite delta beyond the integer step range still trips the cap") {
        fixed_step_clock clock(STEP, 8);
        const fixed_step_result result = clock.advance(static_cast<f64>(std::numeric_limits<f32>::max()));
        CHECK(result.stepCount == 8);
        CHECK(result.droppedTime);
        CHECK(result.interpolationAlpha == 0.0f);
        CHECK(clock.accumulator() == 0.0);
        CHECK(clock.advance(static_cast<f64>(STEP)).stepCount == 1);
    }

    TEST_CASE("fixed_step_clock - the dropped flag clears on the next advance") {
        fixed_step_clock clock(STEP, 2);
        CHECK(clock.advance(static_cast<f64>(STEP * 5.0f)).droppedTime);
        const fixed_step_result next = clock.advance(static_cast<f64>(STEP));
        CHECK_FALSE(next.droppedTime);
        CHECK(next.stepCount == 1);
    }

    TEST_CASE("fixed_step_clock - set_fixed_delta keeps the accumulator") {
        fixed_step_clock clock(STEP, 8);
        CHECK(clock.advance(static_cast<f64>(STEP * 0.5f)).stepCount == 0);
        const f64 before = clock.accumulator();
        clock.set_fixed_delta(STEP * 0.25f);
        CHECK(clock.accumulator() == before);
        CHECK(clock.fixed_delta() == STEP * 0.25f);
        CHECK(clock.advance(0.0).stepCount == 2);
    }

    TEST_CASE("fixed_step_clock - reset zeroes the accumulator") {
        fixed_step_clock clock(STEP, 8);
        CHECK(clock.advance(static_cast<f64>(STEP * 0.75f)).stepCount == 0);
        clock.reset();
        CHECK(clock.accumulator() == 0.0);
        CHECK(clock.advance(static_cast<f64>(STEP * 0.5f)).stepCount == 0);
    }

    TEST_CASE("fixed_step_clock - random deltas conserve time") {
        fixed_step_clock clock(STEP, 1000);
        core::random::random_engine random(7);
        f64 fed = 0.0;
        u64 steps = 0;
        for (u32 frame = 0; frame < 5000; ++frame) {
            const f32 delta = core::random::uniform(random, 0.0f, STEP * 2.0f);
            fed += static_cast<f64>(delta);
            steps += clock.advance(static_cast<f64>(delta)).stepCount;
        }
        const f64 consumed = static_cast<f64>(steps) * static_cast<f64>(STEP) + clock.accumulator();
        CHECK(std::abs(consumed - fed) < 1.0e-3);
    }

    TEST_CASE("fixed_step_clock - invalid settings assert and keep the previous values") {
        fixed_step_clock clock(STEP, 8);
        CONJURE_CHECK_ASSERTS(clock.set_fixed_delta(0.0f));
        CHECK(clock.fixed_delta() == STEP);
        CONJURE_CHECK_ASSERTS(clock.set_max_steps_per_frame(0));
        CHECK(clock.max_steps_per_frame() == 8);
    }
}
