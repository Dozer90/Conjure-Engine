#include "conjure/testing/doctest.h"
#include "determinism_scenario.h"
#include "physics_test_fixture.h"

#include <vector>

using namespace conjure;
using namespace physics_test;

// The 0-versus-4-workers case of this scenario ([parallel][slow], 7-10 s in Debug) lives in
// slow/test_determinism_parallel.cpp (conjure_physics_slow_tests, label slow), which the nightly presets run.

TEST_SUITE("physics/determinism") {

    TEST_CASE("determinism - two inline runs are bit-identical") {
        core::jobs::job_system first = {};
        core::jobs::job_system second = {};
        const std::vector<step_record> runA = run_determinism_scenario(first);
        const std::vector<step_record> runB = run_determinism_scenario(second);
        REQUIRE(runA.size() == runB.size());
        for (usize step = 0; step < runA.size(); ++step) {
            CAPTURE(step);
            CHECK(runA[step] == runB[step]);
        }
    }

    TEST_CASE("regression - #348 the bodies a changed support wakes fall the same on every run") {
        core::jobs::job_system first = {};
        core::jobs::job_system second = {};
        const std::vector<step_record> runA = run_wake_determinism_scenario(first);
        const std::vector<step_record> runB = run_wake_determinism_scenario(second);
        REQUIRE(runA.size() == runB.size());
        for (usize step = 0; step < runA.size(); ++step) {
            CAPTURE(step);
            CHECK(runA[step] == runB[step]);
        }
    }

    TEST_CASE("regression - #348 the bodies a changed support wakes are the same with and without workers") {
        // Small enough for the default suite: 72 bodies, where the 200 boxes of the case in slow/ take seconds.
        core::jobs::job_system inlineJobs = {};
        const std::vector<step_record> inlineRun = run_wake_determinism_scenario(inlineJobs);

        core::jobs::job_system parallelJobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = parallel_worker_count();
        REQUIRE(parallelJobs.start(desc).has_value());
        const std::vector<step_record> parallelRun = run_wake_determinism_scenario(parallelJobs);
        parallelJobs.stop();

        REQUIRE(inlineRun.size() == parallelRun.size());
        for (usize step = 0; step < inlineRun.size(); ++step) {
            CAPTURE(step);
            CHECK(inlineRun[step] == parallelRun[step]);
        }
    }
}
