#include "conjure/testing/doctest.h"

#include "audio/device_watch.h"

#include "conjure/core/types.h"

#include <limits>

// The rule that finds a device which stopped without saying so (#414), without a device: what counts is how often it
// called, the time of the updates and its state.

using namespace conjure;
using namespace conjure::audio;
using conjure::audio::detail::device_watch;

namespace {
    constexpr f32 STEP = 0.125f;     // exact in binary, so the sums below are
    constexpr f32 PERIOD = 0.01f;
    constexpr u32 STEPS_TO_LIMIT = 24;   // 3 s

    /// <summary>
    /// Runs updates of STEP without a call until the watch reports the device, at most 'limit' of them; returns how
    /// many it took, or 'limit' + 1.
    /// </summary>
    [[nodiscard]] u32 steps_until_silent(device_watch &watch, u32 calls, u32 limit, f32 period = PERIOD) {
        for (u32 step = 1; step <= limit; ++step) {
            if (watch.fell_silent(calls, STEP, period, device_state::RUNNING)) {
                return step;
            }
        }
        return limit + 1;
    }
}

TEST_SUITE("audio/device_watch") {

    TEST_CASE("regression - #414 a running device that stops calling counts as lost after 3 seconds") {
        device_watch watch = {};
        SUBCASE("after it has called") {
            CHECK_FALSE(watch.fell_silent(7, STEP, PERIOD, device_state::RUNNING));
            CHECK(steps_until_silent(watch, 7, 100) == STEPS_TO_LIMIT);
        }
        SUBCASE("without ever calling") {
            CHECK(steps_until_silent(watch, 0, 100) == STEPS_TO_LIMIT);
        }
    }

    TEST_CASE("device_watch - a call in time starts the count again") {
        device_watch watch = {};
        u32 calls = std::numeric_limits<u32>::max() - 1;   // the counter wraps on the way
        for (u32 round = 0; round < 4; ++round) {
            CAPTURE(round);
            CHECK_FALSE(watch.fell_silent(calls, STEP, PERIOD, device_state::RUNNING));
            CHECK(steps_until_silent(watch, calls, STEPS_TO_LIMIT - 1) == STEPS_TO_LIMIT);   // not yet
            ++calls;
        }
        CHECK_FALSE(watch.fell_silent(calls, STEP, PERIOD, device_state::RUNNING));
        CHECK(steps_until_silent(watch, calls, 100) == STEPS_TO_LIMIT);
    }

    TEST_CASE("device_watch - a stop starts the count again") {
        device_state other = device_state::STOPPED;
        SUBCASE("stopped") {}
        SUBCASE("starting") {
            other = device_state::STARTING;
        }
        SUBCASE("lost, which is reported already") {
            other = device_state::LOST;
        }
        device_watch watch = {};
        CHECK(steps_until_silent(watch, 0, STEPS_TO_LIMIT - 1) == STEPS_TO_LIMIT);
        CHECK_FALSE(watch.fell_silent(0, STEP, PERIOD, other));
        CHECK(steps_until_silent(watch, 0, 100) == STEPS_TO_LIMIT);
        for (u32 step = 0; step < 100; ++step) {
            CHECK_FALSE(watch.fell_silent(0, STEP, PERIOD, other));
        }
    }

    TEST_CASE("device_watch - a long frame alone is not a silent device") {
        device_watch watch = {};
        CHECK_FALSE(watch.fell_silent(1, STEP, PERIOD, device_state::RUNNING));
        CHECK_FALSE(watch.fell_silent(1, 3600.0f, PERIOD, device_state::RUNNING));   // the computer slept
        CHECK_FALSE(watch.fell_silent(1, STEP, PERIOD, device_state::RUNNING));
        CHECK_FALSE(watch.fell_silent(2, STEP, PERIOD, device_state::RUNNING));
        // Frames that are all long still find it.
        u32 frames = 0;
        while (!watch.fell_silent(2, 10.0f, PERIOD, device_state::RUNNING) && frames < 100) {
            ++frames;
        }
        CHECK(frames == 11);   // the twelfth: 12 x 0.25 s
    }

    TEST_CASE("device_watch - time that does not pass is not counted") {
        device_watch watch = {};
        for (const f32 delta : {0.0f, -1.0f, std::numeric_limits<f32>::quiet_NaN()}) {
            for (u32 step = 0; step < 100; ++step) {
                CHECK_FALSE(watch.fell_silent(0, delta, PERIOD, device_state::RUNNING));
            }
        }
        CHECK(steps_until_silent(watch, 0, 100) == STEPS_TO_LIMIT);
    }

    TEST_CASE("device_watch - a device whose calls lie seconds apart gets four of them") {
        device_watch watch = {};
        CHECK(steps_until_silent(watch, 0, 1000, 2.0f) == 64);   // 8 s
    }
}
