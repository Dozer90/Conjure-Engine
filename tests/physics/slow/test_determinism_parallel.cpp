#include "conjure/testing/doctest.h"
#include "determinism_scenario.h"
#include "physics_test_fixture.h"

#include <vector>

using namespace conjure;
using namespace physics_test;

// The [slow] half of tests/physics/test_determinism.cpp: the scenario run once inline and once over four
// workers (two 300-step simulations of 200 boxes, 7-10 s in Debug), and the wide sweep of the #349 cases,
// registered in conjure_physics_slow_tests with the label slow so the default test presets skip them and
// the nightly presets run them.

TEST_SUITE("physics/determinism_parallel") {

    TEST_CASE("determinism - 200 boxes over 300 steps are bit-identical with 0 and 4 workers [parallel][slow]") {
        core::jobs::job_system inlineJobs = {};
        const std::vector<step_record> inlineRun = run_determinism_scenario(inlineJobs);

        core::jobs::job_system parallelJobs = {};
        core::jobs::job_system_desc desc = {};
        desc.workerCount = 4;
        REQUIRE(parallelJobs.start(desc).has_value());
        const std::vector<step_record> parallelRun = run_determinism_scenario(parallelJobs);
        parallelJobs.stop();

        REQUIRE(inlineRun.size() == parallelRun.size());
        u32 eventsSeen = 0;
        for (usize step = 0; step < inlineRun.size(); ++step) {
            CAPTURE(step);
            CHECK(inlineRun[step] == parallelRun[step]);
            eventsSeen += static_cast<u32>(inlineRun[step].events.size());
        }
        CHECK(eventsSeen > 0);
        // The boxes did land on something: the last step still has resting contacts.
        CHECK_FALSE(inlineRun.back().events.empty());
    }

    TEST_CASE("regression - #349 four collision steps and thrown boxes repeat their events [parallel][slow]") {
        // The wide sweep of the two default cases of test_determinism.cpp. Dropped boxes with four collision
        // steps: every resting pair has four records in a step. Thrown boxes: Jolt reports a contact a second
        // time when the continuous pass finds one the ordinary pass made in the same step, which happens in a
        // few steps around the impacts, so with one collision step the code before the fix failed in most
        // runs, not in all. With four the impacts add records that begin, end and begin again inside one step.
        struct sweep_row {
            u32 collisionSteps = 1;
            bool thrown = false;
        };
        for (const sweep_row &row : {sweep_row{4, false}, sweep_row{1, true}, sweep_row{4, true}}) {
            CAPTURE(row.collisionSteps);
            CAPTURE(row.thrown);
            determinism_setup setup = {};
            setup.boxes = 80;
            setup.steps = 120;
            setup.collisionSteps = row.collisionSteps;
            setup.thrown = row.thrown;
            const run_differences differences = compare_runs(setup);
            CHECK(differences.againstInline == 0);
            CHECK(differences.betweenWorkers == 0);
        }
    }
}
