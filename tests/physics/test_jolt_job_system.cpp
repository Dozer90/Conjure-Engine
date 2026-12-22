#include "conjure/testing/assert_capture.h"
#include "conjure/testing/doctest.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/spin.h"
#include "physics_test_fixture.h"

#include "conjure/core/jobs/job_system.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/entity.h"
#include "conjure/physics/physics_settings.h"
#include "physics/jolt_job_system.h"
#include "physics/jolt_runtime.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace physics_test;

namespace {

    constexpr std::string_view POOL_GREW = "job pool exhausted";
    constexpr std::string_view STEP_SPLIT = "job(s) of a kind";

    /// <summary>
    /// One step's jobs in the shape PhysicsSystem::Update gives them: every handle lives until the graph is
    /// destroyed, the dependents wait for the first job, and each dependent spawns one more job while it
    /// runs, as Jolt's collision jobs do. 1 + 2 * dependentCount jobs are alive at once.
    /// </summary>
    class job_graph {
        private:
            physics::jolt_job_system *mBridge = nullptr;
            JPH::JobSystem::Barrier *mBarrier = nullptr;
            std::vector<JPH::JobHandle> mDependents = {};
            std::vector<JPH::JobHandle> mSpawned = {};
            std::vector<std::atomic<u32>> mRuns = {};   // the first job, the dependents, then the spawned jobs
            std::atomic<bool> mFirstRan = false;
            std::atomic<u32> mEarly = 0;                // dependents that ran before the job they wait for

        public:
            job_graph(physics::jolt_job_system &bridge, u32 dependentCount) :
                mBridge(&bridge),
                mDependents(dependentCount),
                mSpawned(dependentCount),
                mRuns(1 + 2 * static_cast<usize>(dependentCount)) {}

            job_graph(const job_graph &) = delete;
            job_graph &operator=(const job_graph &) = delete;

        public:
            /// <summary>
            /// Builds the graph inside run_parallel, starts it and waits on a barrier, as Update does.
            /// </summary>
            void run() {
                mBridge->run_parallel([this] {
                    mBarrier = mBridge->CreateBarrier();
                    const JPH::uint count = static_cast<JPH::uint>(mDependents.size());
                    for (u32 index = 0; index < count; ++index) {
                        mDependents[index] = mBridge->CreateJob(
                          "dependent",
                          JPH::Color::sGreen,
                          [this, index] { run_dependent(index); },
                          1
                        );
                    }
                    // One dependency of its own, like Update's "finish building jobs": nothing runs before
                    // the graph is whole.
                    const JPH::JobHandle first = mBridge->CreateJob(
                      "first",
                      JPH::Color::sBlue,
                      [this] {
                          mFirstRan.store(true);
                          mRuns[0].fetch_add(1);
                          JPH::JobHandle::sRemoveDependencies(
                            mDependents.data(),
                            static_cast<JPH::uint>(mDependents.size())
                          );
                      },
                      1
                    );
                    mBarrier->AddJobs(mDependents.data(), count);
                    mBarrier->AddJob(first);
                    first.RemoveDependency();
                    mBridge->WaitForJobs(mBarrier);
                    mBridge->DestroyBarrier(mBarrier);
                });
            }

            /// <summary>
            /// CHECKs that every job ran exactly once and no dependent ran before the first job.
            /// </summary>
            void check() const {
                for (usize index = 0; index < mRuns.size(); ++index) {
                    CAPTURE(index);
                    CHECK(mRuns[index].load() == 1);
                }
                CHECK(mEarly.load() == 0);
            }

        private:
            void run_dependent(u32 index) {
                if (!mFirstRan.load()) {
                    mEarly.fetch_add(1);
                }
                mRuns[1 + static_cast<usize>(index)].fetch_add(1);
                // The spawned job starts only after the barrier has it. Jolt's barrier counts a job one
                // release late when the job finishes while it is being added, and its wait can then end
                // while this dependent still runs. Update never ends on such a job, because a later job
                // waits for every job that spawns one. This graph ends with the dependents, so it must not
                // leave that gap.
                mSpawned[index] = mBridge->CreateJob(
                  "spawned",
                  JPH::Color::sRed,
                  [this, index] { run_spawned(index); },
                  1
                );
                mBarrier->AddJob(mSpawned[index]);
                mSpawned[index].RemoveDependency();
            }

            void run_spawned(u32 index) {
                mRuns[1 + mDependents.size() + index].fetch_add(1);
            }
    };

    [[nodiscard]] u32 count_containing(const testing::log_capture &logs, std::string_view text) {
        u32 count = 0;
        for (const std::string &message : logs.messages()) {
            if (message.find(text) != std::string::npos) {
                ++count;
            }
        }
        return count;
    }

    /// <summary>
    /// A ground and 64 boxes above it in an 8 x 8 grid, two metres up and two metres apart.
    /// </summary>
    [[nodiscard]] std::vector<ecs::entity> spawn_box_grid(physics_fixture &fixture) {
        static_cast<void>(fixture.spawn_ground());
        std::vector<ecs::entity> boxes = {};
        for (u32 row = 0; row < 8; ++row) {
            for (u32 column = 0; column < 8; ++column) {
                boxes.push_back(fixture.spawn_box(
                  math::vec3(2.0f * static_cast<f32>(column) - 7.0f, 2.0f, 2.0f * static_cast<f32>(row) - 7.0f)
                ));
            }
        }
        return boxes;
    }

    /// <summary>
    /// Sixteen collision steps a fixed step, 48 boxes dropped as a leaning pile that falls over, 90 fixed
    /// steps. Returns where every box ended, and in 'stepSplits' how many times the world said that it splits
    /// a step into fewer jobs.
    /// </summary>
    [[nodiscard]] std::vector<math::transform> simulate_pile(core::jobs::job_system &jobs, u32 &stepSplits) {
        testing::log_capture logs = {};
        physics::physics_settings settings = test_settings();
        settings.collisionSteps = 16;
        CONJURE_REQUIRE_OK(settings.validate());
        physics_fixture fixture(jobs, settings);
        static_cast<void>(fixture.spawn_ground());
        std::vector<ecs::entity> boxes = {};
        for (u32 layer = 0; layer < 12; ++layer) {
            for (u32 index = 0; index < 4; ++index) {
                // Each layer sits a little off the one below, so the pile leans and the boxes tumble.
                const f32 lean = 0.3f * static_cast<f32>(layer);
                const f32 x = (index % 2 == 0 ? -0.55f : 0.55f) + lean;
                const f32 z = (index < 2 ? -0.55f : 0.55f) + 0.5f * lean;
                boxes.push_back(fixture.spawn_box(math::vec3(x, 1.0f + 1.1f * static_cast<f32>(layer), z)));
            }
        }
        fixture.run_steps(90);
        std::vector<math::transform> poses = {};
        poses.reserve(boxes.size());
        for (const ecs::entity box : boxes) {
            const std::optional<math::transform> pose = fixture.physics.body_pose(box);
            REQUIRE(pose.has_value());
            poses.push_back(*pose);
        }
        stepSplits = count_containing(logs, STEP_SPLIT);
        return poses;
    }
}

TEST_SUITE("physics/jolt_job_system") {

    TEST_CASE("regression - F418 a step with more jobs than maxJobs grows the pool and runs every job once") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics::jolt_runtime::guard runtime = {};
            testing::log_capture logs = {};
            physics::jolt_job_system bridge = {};
            bridge.init(8, 1, jobs);

            // 41 jobs are alive at once, so the pool of 8 doubles three times: 16, 32 and 64.
            constexpr u32 DEPENDENTS = 20;
            {
                job_graph graph(bridge, DEPENDENTS);
                graph.run();
                graph.check();
            }
            CHECK(count_containing(logs, POOL_GREW) == 3);
            CHECK(bridge.pool_growths() == 3);
            CHECK(logs.contains(core::log_level::WARN, "job pool exhausted (8 jobs); grew to 16"));
            CHECK(logs.contains(core::log_level::WARN, "job pool exhausted (32 jobs); grew to 64"));

            // The pool keeps what it gained: the same step again finds every slot it needs.
            {
                job_graph graph(bridge, DEPENDENTS);
                graph.run();
                graph.check();
            }
            CHECK(count_containing(logs, POOL_GREW) == 3);
            CHECK(bridge.pool_growths() == 3);
        });
    }

    TEST_CASE("regression - F418 the pool stops growing at Jolt's job limit, and one job more is fatal") {
        constexpr u32 LIMIT = physics::jolt_job_system::MAX_JOBS;
        core::jobs::job_system jobs = {};
        physics::jolt_runtime::guard runtime = {};
        testing::log_capture logs = {};
        physics::jolt_job_system bridge = {};
        u32 expectedGrowths = 0;
        SUBCASE("a pool that starts below the limit grows to it, not past it") {
            bridge.init(LIMIT - 512, 1, jobs);
            expectedGrowths = 1;
        }
        SUBCASE("a pool asked to start above the limit starts at it") {
            testing::expect_assert guard = {};
            bridge.init(LIMIT * 2, 1, jobs);
            CHECK(guard.count() == testing::expected_asserts(1));
        }

        // Every job waits for a dependency, so none runs and each keeps its slot, as the jobs of an update
        // do until it returns.
        std::atomic<u32> ran = 0;
        std::vector<JPH::JobHandle> held = {};
        held.reserve(LIMIT);
        for (u32 index = 0; index < LIMIT; ++index) {
            held.push_back(bridge.CreateJob("held", JPH::Color::sGreen, [&ran] { ran.fetch_add(1); }, 1));
        }
        CHECK(bridge.pool_growths() == expectedGrowths);
        CHECK(count_containing(logs, POOL_GREW) == expectedGrowths);
        if (expectedGrowths == 1) {
            CHECK(logs.contains(core::log_level::WARN, "job pool exhausted (1536 jobs); grew to 2048"));
        }

        {
            testing::expect_assert guard = {};
            const JPH::JobHandle beyond =
              bridge.CreateJob("beyond", JPH::Color::sRed, [&ran] { ran.fetch_add(1); }, 1);
            CHECK(guard.count() == 1);
            CHECK(guard.last_message().find("more than 2048 jobs") != std::string::npos);
            CHECK_FALSE(beyond.IsValid());
        }
        CHECK(bridge.pool_growths() == expectedGrowths);

        // Without helpers a job runs where its last dependency is removed.
        for (const JPH::JobHandle &handle : held) {
            handle.RemoveDependency();
        }
        CHECK(ran.load() == LIMIT);
    }

    TEST_CASE("jolt_job_system - growing the pool keeps the order of queued jobs that wrap the ring [parallel]") {
        core::jobs::job_system jobs = {};
        CONJURE_REQUIRE_OK(jobs.start({.workerCount = 1}));
        {
            physics::jolt_runtime::guard runtime = {};
            testing::log_capture logs = {};
            physics::jolt_job_system bridge = {};
            bridge.init(4, 1, jobs);

            constexpr u32 ORDERED = 4;
            std::atomic<u32> quickRan = 0;
            std::atomic<bool> holderEntered = false;
            std::atomic<bool> holderReleased = false;
            std::vector<u32> order = {};   // written by the one helper, read after run_parallel has joined it
            std::atomic<u32> orderedRan = 0;
            bool entered = false;
            bool finished = false;
            u32 growthsBefore = 0;
            u32 growthsAfter = 0;
            bridge.run_parallel([&] {
                // The one helper runs every queued job, in queue order; this thread only creates them. Two
                // quick jobs and the holder move the ring's head to its last slot, 3, and the quick jobs
                // give their pool slots back before the holder starts.
                for (u32 index = 0; index < 2; ++index) {
                    static_cast<void>(
                      bridge.CreateJob("quick", JPH::Color::sGreen, [&quickRan] { quickRan.fetch_add(1); })
                    );
                }
                const JPH::JobHandle holder =
                  bridge.CreateJob("holder", JPH::Color::sBlue, [&holderEntered, &holderReleased] {
                      holderEntered.store(true);
                      static_cast<void>(testing::spin_until_polls([&holderReleased] {
                          return holderReleased.load();
                      }));
                  });
                entered = testing::spin_until_polls([&holderEntered] { return holderEntered.load(); });

                // Three jobs fill the pool and lie in ring slots 3, 0 and 1. The fourth finds the pool
                // empty, so the ring is laid out again while its jobs wrap its end.
                std::vector<JPH::JobHandle> ordered = {};
                ordered.reserve(ORDERED);
                const auto add_ordered = [&bridge, &ordered, &order, &orderedRan](u32 index) {
                    ordered.push_back(
                      bridge.CreateJob("ordered", JPH::Color::sRed, [&order, &orderedRan, index] {
                          order.push_back(index);
                          orderedRan.fetch_add(1);
                      })
                    );
                };
                for (u32 index = 0; index + 1 < ORDERED; ++index) {
                    add_ordered(index);
                }
                growthsBefore = bridge.pool_growths();
                add_ordered(ORDERED - 1);
                growthsAfter = bridge.pool_growths();

                holderReleased.store(true);
                finished = testing::spin_until_polls([&orderedRan] { return orderedRan.load() == ORDERED; });
            });
            CHECK(entered);
            CHECK(finished);
            CHECK(quickRan.load() == 2);
            CHECK(growthsBefore == 0);
            CHECK(growthsAfter == 1);
            CHECK(logs.contains(core::log_level::WARN, "job pool exhausted (4 jobs); grew to 8"));
            CHECK(order == std::vector<u32>{0, 1, 2, 3});
        }
        jobs.stop();
    }

    TEST_CASE("jolt_job_system - a step within maxJobs runs every job once and logs nothing") {
        for_each_job_mode([](core::jobs::job_system &jobs) {
            physics::jolt_runtime::guard runtime = {};
            testing::log_capture logs = {};
            physics::jolt_job_system bridge = {};
            bridge.init(64, 1, jobs);
            for (u32 step = 0; step < 4; ++step) {
                CAPTURE(step);
                job_graph graph(bridge, 20);
                graph.run();
                graph.check();
            }
            CHECK(logs.count() == 0);
        });
    }

    TEST_CASE("regression - F418 the smallest maxJobs steps falling boxes without growing the pool [parallel]") {
        core::jobs::job_system jobs = {};
        CONJURE_REQUIRE_OK(jobs.start({.workerCount = 8}));
        {
            testing::log_capture logs = {};
            // Four collision steps on nine threads build 147 jobs in one update of these 64 boxes, and the
            // update holds all of them until it returns. The world starts the pool with room for the 315
            // that such an update can build, so maxJobs 64 does not make a step allocate.
            physics::physics_settings settings = test_settings();
            settings.maxJobs = 64;
            settings.collisionSteps = 4;
            CONJURE_REQUIRE_OK(settings.validate());
            physics_fixture fixture(jobs, settings);
            const std::vector<ecs::entity> boxes = spawn_box_grid(fixture);

            fixture.run_steps(30);
            CHECK(fixture.position_of(boxes[0]).y > 0.6f);
            fixture.run_steps(90);
            for (usize index = 0; index < boxes.size(); ++index) {
                CAPTURE(index);
                CHECK(std::abs(fixture.position_of(boxes[index]).y - 0.5f) < 0.02f);
            }
            CHECK(count_containing(logs, POOL_GREW) == 0);
            CHECK(fixture.physics.stats().jobPoolGrowths == 0);
            // Nine threads fit four steps, so nothing is said about splitting a step either.
            CHECK(count_containing(logs, STEP_SPLIT) == 0);
            CHECK(fixture.physics.settings().maxJobs == 64);
        }
        jobs.stop();
    }

    TEST_CASE("regression - F418 collision steps past Jolt's job limit run on a narrower step [parallel]") {
        core::jobs::job_system jobs = {};
        CONJURE_REQUIRE_OK(jobs.start({.workerCount = 8}));
        {
            testing::log_capture logs = {};
            physics::physics_settings settings = test_settings();
            settings.maxJobs = 64;
            u32 expectedSteps = 0;
            std::string_view split = {};
            SUBCASE("40 steps stay 40, and a step is split into 2 jobs of a kind, not 9") {
                // Nine jobs of a kind would be 1,479 jobs for these boxes, which grew the pool five times.
                settings.collisionSteps = 40;
                expectedSteps = 40;
                split = "collisionSteps 40 on 9 threads: a step is split into at most 2 job(s) of a kind instead of 9";
            }
            SUBCASE("56 steps do not fit even with one job of a kind, so 53 are used") {
                // Nine jobs of a kind would be 2,071 jobs for these boxes: more than Jolt holds, and fatal.
                settings.collisionSteps = 56;
                expectedSteps = 53;
                split = "collisionSteps 53 on 9 threads: a step is split into at most 1 job(s) of a kind instead of 9";
            }
            CONJURE_REQUIRE_OK(settings.validate());
            physics_fixture fixture(jobs, settings);
            CHECK(fixture.physics.settings().collisionSteps == expectedSteps);
            CHECK(logs.contains(core::log_level::WARN, split));
            CHECK(count_containing(logs, STEP_SPLIT) == 1);
            const bool lowered = logs.contains(
              core::log_level::WARN,
              "collisionSteps 56 needs more jobs than one update can hold; 53 is used"
            );
            CHECK(lowered == (expectedSteps == 53));

            const std::vector<ecs::entity> boxes = spawn_box_grid(fixture);
            fixture.run_steps(20);
            // A third of a second of free fall, whatever the number of steps it was cut into.
            for (usize index = 0; index < boxes.size(); ++index) {
                CAPTURE(index);
                const f32 height = fixture.position_of(boxes[index]).y;
                CHECK(height < 1.6f);
                CHECK(height > 1.3f);
            }
            CHECK(count_containing(logs, POOL_GREW) == 0);
            CHECK(fixture.physics.stats().jobPoolGrowths == 0);
        }
        jobs.stop();
    }

    TEST_CASE("regression - F418 workers started after the world was built share its steps [parallel]") {
        core::jobs::job_system jobs = {};
        {
            testing::log_capture logs = {};
            physics::physics_settings settings = test_settings();
            settings.maxJobs = 64;
            settings.collisionSteps = 4;
            CONJURE_REQUIRE_OK(settings.validate());
            // Built on the caller alone: one job of a kind is 75 jobs at most, and the pool starts with that.
            physics_fixture fixture(jobs, settings);
            const std::vector<ecs::entity> boxes = spawn_box_grid(fixture);
            fixture.run_steps(2);
            CHECK(fixture.physics.stats().jobPoolGrowths == 0);

            CONJURE_REQUIRE_OK(jobs.start({.workerCount = 8}));
            fixture.run_steps(2);
            // What Jolt is told shows in the jobs it builds. Told the nine threads there are now, it builds
            // 147 jobs for these boxes, which the pool of 75 cannot hold. Told the one thread the world was
            // built on, it built 75 at most for the rest of the world's life, and the workers slept.
            CHECK(fixture.physics.stats().jobPoolGrowths >= 1);
            CHECK(logs.contains(core::log_level::WARN, "job pool exhausted (75 jobs); grew to 150 inside a step"));
            // Four steps fit nine threads, so nothing was said about splitting a step.
            CHECK(count_containing(logs, STEP_SPLIT) == 0);

            fixture.run_steps(116);
            for (usize index = 0; index < boxes.size(); ++index) {
                CAPTURE(index);
                CHECK(std::abs(fixture.position_of(boxes[index]).y - 0.5f) < 0.02f);
            }
        }
        jobs.stop();
    }

    TEST_CASE("regression - F418 a maxJobs above Jolt's limit builds a world, with one WARN") {
        core::jobs::job_system jobs = {};
        testing::log_capture logs = {};
        physics::physics_settings settings = test_settings();
        settings.maxJobs = 4096;
        CONJURE_REQUIRE_OK(settings.validate());
        physics_fixture fixture(jobs, settings);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(logs.contains(core::log_level::WARN, "maxJobs 4096 is above Jolt's limit; 2048 is used"));
        CHECK(fixture.physics.settings().maxJobs == physics::jolt_job_system::MAX_JOBS);

        static_cast<void>(fixture.spawn_ground());
        const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 2.0f, 0.0f));
        fixture.run_steps(120);
        CHECK(std::abs(fixture.position_of(box).y - 0.5f) < 0.02f);
        CHECK(logs.count(core::log_level::WARN) == 1);
        CHECK(fixture.physics.stats().jobPoolGrowths == 0);
    }

    TEST_CASE("regression - F418 a maxJobs that is no power of two builds a world with that pool [parallel]") {
        core::jobs::job_system jobs = {};
        CONJURE_REQUIRE_OK(jobs.start({.workerCount = 8}));
        {
            testing::log_capture logs = {};
            physics::physics_settings settings = test_settings();
            settings.maxJobs = 1500;
            CONJURE_CHECK_OK(settings.validate());
            // A world given settings that do not validate logs an ERR and uses the defaults instead.
            physics_fixture fixture(jobs, settings);
            CHECK(fixture.physics.settings().maxJobs == 1500);
            CHECK(logs.count(core::log_level::ERR) == 0);

            static_cast<void>(fixture.spawn_ground());
            const ecs::entity box = fixture.spawn_box(math::vec3(0.0f, 2.0f, 0.0f));
            fixture.run_steps(120);
            CHECK(std::abs(fixture.position_of(box).y - 0.5f) < 0.02f);
            CHECK(logs.count(core::log_level::WARN) == 0);
            CHECK(fixture.physics.stats().jobPoolGrowths == 0);
        }
        jobs.stop();
    }

    TEST_CASE("jolt_job_system - built_jobs counts one update's jobs, concurrency_for keeps them in the limit") {
        using bridge = physics::jolt_job_system;
        // One step: eleven single jobs, six kinds of up to C jobs and two kinds of up to max(1, C - 2). The
        // last step has no "start next step" job.
        CHECK(bridge::built_jobs(1, 1) == 18);
        CHECK(bridge::built_jobs(1, 2) == 24);
        CHECK(bridge::built_jobs(1, 3) == 30);
        CHECK(bridge::built_jobs(4, 9) == 315);
        CHECK(bridge::built_jobs(1, 32) == 262);
        CHECK(bridge::built_jobs(53, 1) == 1006);
        CHECK(bridge::built_jobs(0, 9) == 0);
        CHECK(bridge::built_jobs(4, 0) == bridge::built_jobs(4, 1));

        CHECK(bridge::concurrency_for(4, 9) == 9);
        CHECK(bridge::concurrency_for(4, 32) == 31);
        CHECK(bridge::concurrency_for(8, 16) == 15);
        CHECK(bridge::concurrency_for(16, 9) == 7);
        CHECK(bridge::concurrency_for(16, 4) == 4);
        CHECK(bridge::concurrency_for(37, 9) == 2);
        CHECK(bridge::concurrency_for(53, 9) == 1);
        CHECK(bridge::concurrency_for(54, 9) == 1);
        CHECK(bridge::concurrency_for(1, 0) == 1);

        // Up to three collision steps the answer is every thread Jolt can use, so the settings games
        // ordinarily run with build the same jobs as before.
        u32 narrowed = 0;
        for (u32 steps = 1; steps <= 3; ++steps) {
            for (u32 available = 1; available <= 64; ++available) {
                if (bridge::concurrency_for(steps, available) != std::min(available, bridge::MAX_CONCURRENCY)) {
                    ++narrowed;
                }
            }
        }
        CHECK(narrowed == 0);

        // Whatever number of steps the world accepts, the answer fits and is never more than there is.
        u32 unfit = 0;
        for (u32 steps = 1; steps <= bridge::MAX_COLLISION_STEPS; ++steps) {
            for (u32 available = 1; available <= 64; ++available) {
                const u32 concurrency = bridge::concurrency_for(steps, available);
                if (concurrency > available || bridge::built_jobs(steps, concurrency) > bridge::BUILT_JOBS_LIMIT) {
                    ++unfit;
                }
            }
        }
        CHECK(unfit == 0);
    }

    TEST_CASE("jolt_job_system - Jolt is told the caller and the helpers, at most the limit set [parallel]") {
        core::jobs::job_system none = {};
        core::jobs::job_system jobs = {};
        CONJURE_REQUIRE_OK(jobs.start({.workerCount = 8}));
        {
            physics::jolt_runtime::guard runtime = {};
            physics::jolt_job_system bridge = {};
            bridge.init(64, 1, jobs);
            CHECK(bridge.GetMaxConcurrency() == 9);

            bridge.set_max_concurrency(3);
            CHECK(bridge.GetMaxConcurrency() == 3);
            // The limit is on what Jolt builds, not on who runs it: the helpers still take every queued job.
            job_graph graph(bridge, 20);
            graph.run();
            graph.check();

            bridge.set_max_concurrency(64);
            CHECK(bridge.GetMaxConcurrency() == 9);

            physics::jolt_job_system inlineBridge = {};
            inlineBridge.init(64, 1, none);
            CHECK(inlineBridge.GetMaxConcurrency() == 1);
            inlineBridge.set_max_concurrency(3);
            CHECK(inlineBridge.GetMaxConcurrency() == 1);
        }
        jobs.stop();
    }

    TEST_CASE("jolt_job_system - a world under the concurrency limit simulates like one without workers [parallel]") {
        // Sixteen collision steps: nine threads would build more jobs than fit, so Jolt builds 7 of a kind.
        // Without workers it builds one of a kind, and nothing is said.
        u32 splitsWithout = 0;
        std::vector<math::transform> without = {};
        {
            core::jobs::job_system jobs = {};
            without = simulate_pile(jobs, splitsWithout);
        }
        u32 splitsUnder = 0;
        std::vector<math::transform> under = {};
        {
            core::jobs::job_system jobs = {};
            CONJURE_REQUIRE_OK(jobs.start({.workerCount = 8}));
            under = simulate_pile(jobs, splitsUnder);
            jobs.stop();
        }
        CHECK(splitsWithout == 0);
        CHECK(splitsUnder == 1);
        REQUIRE(under.size() == without.size());
        u32 tumbled = 0;
        for (usize index = 0; index < under.size(); ++index) {
            CAPTURE(index);
            CHECK(under[index].position == without[index].position);
            CHECK(under[index].rotation == without[index].rotation);
            if (std::abs(under[index].rotation.w) < 0.99f) {
                ++tumbled;
            }
        }
        // The pile fell over, so this compared boxes that hit each other and turned, not boxes at rest.
        CHECK(tumbled >= 8);
    }
}
