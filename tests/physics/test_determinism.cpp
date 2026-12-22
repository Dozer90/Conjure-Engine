#include "conjure/testing/doctest.h"
#include "determinism_scenario.h"
#include "physics_test_fixture.h"

#include <vector>

using namespace conjure;
using namespace physics_test;

// The 0-versus-4-workers case of this scenario ([parallel][slow], 7-10 s in Debug) and the wide sweep of the
// #349 cases (four collision steps, thrown boxes) live in slow/test_determinism_parallel.cpp
// (conjure_physics_slow_tests, label slow), which the nightly presets run.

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

    TEST_CASE("regression - #348 the bodies a changed support wakes are the same with and without workers [parallel]") {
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

    TEST_CASE("regression - #349 several collision steps report the same events on every run [parallel]") {
        // Every collision step of a fixed step gives a resting pair a record of its own. They kept the order
        // of the workers' buffers, and an event takes its point and normal from the first: STAY events differed
        // between worker counts and between two runs with workers. The poses never did. Small enough for the
        // default suite; four collision steps and more boxes are in slow/.
        for (const u32 collisionSteps : {2u, 3u}) {
            CAPTURE(collisionSteps);
            determinism_setup setup = {};
            setup.boxes = 40;
            setup.steps = 60;
            setup.collisionSteps = collisionSteps;
            const run_differences differences = compare_runs(setup);
            CHECK(differences.againstInline == 0);
            CHECK(differences.betweenWorkers == 0);
        }
    }

    TEST_CASE("regression - #349 a contact that begins twice in a step is reported the same on every run [parallel]") {
        // With several collision steps a pair can touch, part and touch again inside one fixed step, and the
        // step then has two records that begin the contact. The one ENTER it reports took its point and normal
        // from whichever the workers' buffers put first. Spheres that bounce faster than the fixed step do
        // this in most steps, so the code before the fix failed this case in every run.
        determinism_setup setup = {};
        setup.boxes = 40;
        setup.steps = 60;
        setup.collisionSteps = 4;
        setup.bouncing = true;
        const run_differences differences = compare_runs(setup);
        CHECK(differences.againstInline == 0);
        CHECK(differences.betweenWorkers == 0);
        // The scene is only worth comparing while the spheres go on bouncing: each began many contacts.
        CHECK(differences.enters > 10 * setup.boxes);
    }
}
