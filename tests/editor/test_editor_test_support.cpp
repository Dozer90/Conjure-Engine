#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/core/clock.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_context.h"

#include <limits>
#include <vector>

// The paced wait of the shared editor fixtures (code sweep FT2): step_until and pump_until bound a wait for work on
// other threads by time on a clock instead of by a frame count, and leave real time between frames. The cases
// measure the deadline on a core::manual_clock, so they do not depend on the machine's speed; the pause case reads
// real time only for a lower bound the operating system guarantees.

using namespace conjure;

namespace {
    /// <summary>
    /// The frame budget the screenshot waits of the editor tests had before code sweep FT2: a loop that spins
    /// through it on a loaded machine is done before the job-system workers wrote a PNG.
    /// </summary>
    constexpr u32 OLD_FRAME_BUDGET = 1000;

    /// <summary>
    /// Counts the steps and the questions of one step_until call.
    /// </summary>
    struct wait_probe {
        u32 steps = 0;
        u32 asks = 0;
    };
}

TEST_SUITE("editor/editor_test_support") {

    TEST_CASE("step_until - a condition that already holds returns at once without a step") {
        wait_probe probe = {};
        core::manual_clock clock = {};
        const bool done = editor_test::step_until(
          [&probe]() { ++probe.steps; },
          [&probe]() {
              ++probe.asks;
              return true;
          },
          0.0,
          clock
        );
        CHECK(done);
        CHECK(probe.steps == 0);
        CHECK(probe.asks == 1);
    }

    TEST_CASE("step_until - steps until the condition holds and asks it after every step") {
        wait_probe probe = {};
        core::manual_clock clock = {};
        const bool done = editor_test::step_until(
          [&probe]() { ++probe.steps; },
          [&probe]() {
              ++probe.asks;
              return probe.steps == 3;
          },
          editor_test::PACED_WAIT_TIMEOUT_SECONDS,
          clock
        );
        CHECK(done);
        CHECK(probe.steps == 3);
        CHECK(probe.asks == 4);
    }

    TEST_CASE("step_until - a condition that never holds fails the wait once the timeout passed on the clock") {
        wait_probe probe = {};
        core::manual_clock clock = {};
        f64 timeoutSeconds = 0.0;
        u32 expectedSteps = 0;
        SUBCASE("no time at all: one step, then the deadline has passed") {
            timeoutSeconds = 0.0;
            expectedSteps = 1;
        }
        SUBCASE("a timeout of five steps of the clock") {
            timeoutSeconds = 5.0;
            expectedSteps = 5;
        }
        CAPTURE(timeoutSeconds);
        const bool done = editor_test::step_until(
          [&probe, &clock]() {
              ++probe.steps;
              clock.advance(1.0);
          },
          [&probe]() {
              ++probe.asks;
              return false;
          },
          timeoutSeconds,
          clock
        );
        CHECK_FALSE(done);
        CHECK(probe.steps == expectedSteps);
        CHECK(probe.asks == expectedSteps + 1);
    }

    TEST_CASE("step_until - a condition the step at the deadline made true counts as met") {
        u32 steps = 0;
        core::manual_clock clock = {};
        const bool done = editor_test::step_until(
          [&steps, &clock]() {
              ++steps;
              clock.advance(10.0);
          },
          [&steps]() { return steps == 1; },
          1.0,
          clock
        );
        CHECK(done);
        CHECK(steps == 1);
    }

    TEST_CASE("step_until - the deadline counts from the call, before the condition is first asked") {
        // The first question takes the clock past the timeout: the one step that always runs is the only one. A
        // deadline read after that question would allow five more steps of the clock.
        wait_probe probe = {};
        core::manual_clock clock = {};
        const bool done = editor_test::step_until(
          [&probe, &clock]() {
              ++probe.steps;
              clock.advance(1.0);
          },
          [&probe, &clock]() {
              ++probe.asks;
              if (probe.asks == 1) {
                  clock.advance(10.0);
              }
              return false;
          },
          5.0,
          clock
        );
        CHECK_FALSE(done);
        CHECK(probe.steps == 1);
        CHECK(probe.asks == 2);
    }

    TEST_CASE("step_until - leaves at least PACED_WAIT_PAUSE_SECONDS of real time between two steps") {
        // Real time is read through core::default_clock; the deadline is on a manual clock nothing advances, so
        // only the condition ends the wait. A loop without the pause runs its steps microseconds apart.
        std::vector<f64> stepTimes = {};
        core::manual_clock clock = {};
        const bool done = editor_test::step_until(
          [&stepTimes]() { stepTimes.push_back(core::default_clock().now_seconds()); },
          [&stepTimes]() { return stepTimes.size() == 4; },
          editor_test::PACED_WAIT_TIMEOUT_SECONDS,
          clock
        );
        REQUIRE(done);
        REQUIRE(stepTimes.size() == 4);
        // The two readings round to the clock's tick: a microsecond less than the pause still tells a paced loop
        // from one that spins.
        const f64 leastGap = editor_test::PACED_WAIT_PAUSE_SECONDS - 0.000001;
        for (usize index = 1; index < stepTimes.size(); ++index) {
            const f64 gap = stepTimes[index] - stepTimes[index - 1];
            CAPTURE(index);
            CAPTURE(gap);
            CHECK(gap >= leastGap);
        }
    }

    // The refusals are cases of their own, not SUBCASEs of one should_fail case: such a case passes when any one
    // of its subcases fails, so a subcase whose check went missing would go unnoticed.

    TEST_CASE("step_until - an empty step fails the case" * doctest::should_fail()) {
        // The condition already holds, so only the check of the step can fail the case: the step never runs.
        (void) editor_test::step_until({}, []() { return true; });
    }

    TEST_CASE("step_until - an empty condition fails the case" * doctest::should_fail()) {
        // Calling the empty condition would fail the case too (std::bad_function_call); the check names the cause.
        (void) editor_test::step_until([]() {}, {});
    }

    TEST_CASE("step_until - a negative timeout fails the case" * doctest::should_fail()) {
        (void) editor_test::step_until([]() {}, []() { return true; }, -1.0);
    }

    TEST_CASE("step_until - a timeout that is not a number fails the case" * doctest::should_fail()) {
        (void) editor_test::step_until([]() {}, []() { return true; }, std::numeric_limits<f64>::quiet_NaN());
    }

    TEST_CASE("step_until - an infinite timeout fails the case" * doctest::should_fail()) {
        // A wait without a deadline is the hang the paced wait exists to prevent.
        (void) editor_test::step_until([]() {}, []() { return true; }, std::numeric_limits<f64>::infinity());
    }

    TEST_CASE("pump_until - pumps editor frames until the condition holds") {
        editor_test::headless_editor editor = {};
        const u64 start = editor.context().frame_index();
        const bool done = editor_test::pump_until(editor, [&editor, start]() {
            return editor.context().frame_index() >= start + 3;
        });
        CHECK(done);
        CHECK(editor.context().frame_index() == start + 3);
    }

    TEST_CASE("pump_until - a condition that never holds pumps until the timeout and fails the wait") {
        editor_test::headless_editor editor = {};
        core::manual_clock clock = {};
        const u64 start = editor.context().frame_index();
        const bool done = editor_test::pump_until(
          editor,
          [&editor, &clock, start]() {
              clock.set(static_cast<f64>(editor.context().frame_index() - start));
              return false;
          },
          4.0,
          clock
        );
        CHECK_FALSE(done);
        CHECK(editor.context().frame_index() == start + 4);
    }

    TEST_CASE("regression - code sweep FT2 a paced wait outlasts the frame budget the old loops gave work on "
              "workers [slow]") {
        // Work that needs more frames than the old budget, as a PNG write starved by a loaded machine does: the
        // wait goes on, because only time on its clock bounds it. Each paced frame leaves real time to the
        // workers, so the case takes seconds (more where the operating system rounds the pause up to its timer).
        u32 steps = 0;
        core::manual_clock clock = {};
        const bool done = editor_test::step_until(
          [&steps]() { ++steps; },
          [&steps]() { return steps > OLD_FRAME_BUDGET; },
          editor_test::PACED_WAIT_TIMEOUT_SECONDS,
          clock
        );
        CHECK(done);
        CHECK(steps == OLD_FRAME_BUDGET + 1);
    }
}
