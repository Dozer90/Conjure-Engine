#pragma once

#include "physics/jolt_include.h"

#include "conjure/core/assert.h"
#include "conjure/core/jobs/job_system.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"

#include <Jolt/Core/JobSystemWithBarrier.h>
#include <Jolt/Physics/PhysicsSettings.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

// JPH::JobSystem over core::jobs (docs/design/14_physics.md P2). Jolt builds its job graph inside
// PhysicsSystem::Update and waits on a barrier that executes jobs on the calling thread; this adapter
// hands the other jobs to the engine's workers. core::jobs::job_system::schedule() allocates a shared
// counter per call, which would break the allocation-free step (P15), so the adapter uses the
// allocation-free parallel_for_slots instead: run_parallel() dispatches worker_count() helper ranges that pop
// Jolt jobs from a queue for the duration of the step while range 0 (always the caller) runs the step
// itself. With 0 workers every job executes inline inside QueueJob, like JPH::JobSystemSingleThreaded.
//
// The job pool and the queue start with maxJobs slots and grow when a step needs more. Waiting for a slot
// instead could last for ever: PhysicsSystem::Update keeps a handle to every job it builds before the step
// runs until it returns, so a step cannot count on a slot coming back. (A job Jolt creates while the step
// runs can give its slot back earlier; nothing says that one does.) Growing allocates inside the step,
// which P15 otherwise forbids, so each growth is counted (pool_growths) and logs a WARN; the pool keeps
// what it gained, and later steps of the same size allocate nothing.
//
// Growth stops at MAX_JOBS, which is Jolt's own limit: PhysicsSystem::Update copies the handle of every job
// it builds into an array of JPH::cMaxPhysicsJobs entries on its stack, checked only by an assert that a
// Distribution build does not compile, and a barrier holds as many jobs. A pool that is empty at that size
// stops the process (CONJURE_FATAL_ASSERT) before Jolt writes past either.
//
// The jobs an update builds before it runs cannot reach that stop with validated settings. They grow with
// the collision steps and with the number of jobs of a kind Jolt runs at once (built_jobs), and Jolt takes
// that number from GetMaxConcurrency(). The world asks concurrency_for() how many fit BUILT_JOBS_LIMIT for
// its collision steps and sets the answer with set_max_concurrency(), so a world with many collision steps
// on a machine with many threads builds fewer jobs of a kind and keeps its steps. The helpers still run
// whatever is queued.
//
// The jobs Jolt creates while a step runs are not bounded that way: collision jobs that start again depend
// on the scene and have no fixed maximum. Half of MAX_JOBS is kept for them, and a step that still needs
// more is the stop above.

namespace conjure::physics {

    class jolt_job_system final : public JPH::JobSystemWithBarrier {
        public:
            /// <summary>
            /// The most jobs that can be alive at once: Jolt's limit for the jobs of one update.
            /// </summary>
            static constexpr u32 MAX_JOBS = static_cast<u32>(JPH::cMaxPhysicsJobs);

            /// <summary>
            /// The share of MAX_JOBS for the jobs an update builds before it runs. The rest is for the jobs
            /// Jolt creates while a step runs: collision jobs that start again, which have no fixed maximum,
            /// and continuous collision.
            /// </summary>
            static constexpr u32 BUILT_JOBS_LIMIT = MAX_JOBS / 2;

            /// <summary>
            /// The most jobs of a kind Jolt runs at once, whatever GetMaxConcurrency() reports
            /// (JPH::PhysicsUpdateContext::cMaxConcurrency).
            /// </summary>
            static constexpr u32 MAX_CONCURRENCY = 32;

            /// <summary>
            /// The most collision steps whose jobs fit BUILT_JOBS_LIMIT with one job of a kind at a time.
            /// </summary>
            static constexpr u32 MAX_COLLISION_STEPS = 53;

        private:
            // Storage for one Jolt job, or a link of the free list while no job lives in it.
            union job_slot {
                job_slot *nextFree;
                alignas(Job) std::byte storage[sizeof(Job)];
            };

            core::jobs::job_system *mJobs = nullptr;
            std::vector<std::unique_ptr<job_slot[]>> mBlocks = {};   // the pool's slots (guarded by mPoolMutex)
            job_slot *mFreeSlots = nullptr;              // free list through every block (guarded by mPoolMutex)
            u32 mPoolCapacity = 0;                       // slots in all blocks (guarded by mPoolMutex)
            u32 mLiveJobs = 0;                           // slots holding a job (guarded by mPoolMutex)
            std::mutex mPoolMutex = {};                  // taken before mQueueMutex when the pool grows
            std::vector<Job *> mQueue = {};              // ring of mCapacity slots, one per pool slot
            u32 mCapacity = 0;                           // guarded by mQueueMutex
            u32 mHead = 0;                               // index of the next job to pop (guarded by mQueueMutex)
            u32 mQueued = 0;                             // jobs waiting in the ring (guarded by mQueueMutex)
            std::mutex mQueueMutex = {};
            std::atomic<u32> mPoolGrowths = 0;           // times the pool grew inside a step
            u32 mMaxConcurrency = MAX_CONCURRENCY;       // the most GetMaxConcurrency() reports
            std::atomic<u32> mGeneration = 0;            // bumped on every push and at step end; helpers wait on it
            std::atomic<bool> mParallelActive = false;   // true while run_parallel owns the helpers

        public:
            jolt_job_system();
            ~jolt_job_system() override;

        public:
            /// <summary>
            /// The most jobs PhysicsSystem::Update builds before it runs, for 'collisionSteps' steps with up
            /// to 'concurrency' jobs of a kind. It holds every one of them until it returns.
            /// </summary>
            [[nodiscard]] static constexpr u32 built_jobs(u32 collisionSteps, u32 concurrency) noexcept {
                if (collisionSteps == 0) {
                    return 0;
                }
                // One step ("Build Jobs" in PhysicsSystem::Update): eleven jobs that exist once; up to
                // 'concurrency' each of step listeners, find collisions, setup velocity constraints, solve
                // velocity constraints, integrate velocity and solve position constraints; and up to
                // max(1, concurrency - 2) each of apply gravity and determine active constraints. The last
                // step has no "start next step" job.
                const u64 ofAKind = std::max<u32>(concurrency, 1);
                const u64 reduced = ofAKind > 3 ? ofAKind - 2 : 1;
                const u64 total = collisionSteps * (11 + 6 * ofAKind + 2 * reduced) - 1;
                return static_cast<u32>(std::min<u64>(total, std::numeric_limits<u32>::max()));
            }

            /// <summary>
            /// The largest concurrency, at most 'available' and MAX_CONCURRENCY, whose built_jobs() fit
            /// BUILT_JOBS_LIMIT. 1 when none fits, which is past MAX_COLLISION_STEPS.
            /// </summary>
            [[nodiscard]] static constexpr u32 concurrency_for(u32 collisionSteps, u32 available) noexcept {
                u32 concurrency = std::clamp<u32>(available, 1, MAX_CONCURRENCY);
                while (concurrency > 1 && built_jobs(collisionSteps, concurrency) > BUILT_JOBS_LIMIT) {
                    --concurrency;
                }
                return concurrency;
            }

            /// <summary>
            /// Sizes the job pool and the queue (maxJobs, at most MAX_JOBS) and the barrier array (maxBarriers)
            /// and binds the engine job system. A step that needs more than maxJobs jobs at once doubles the
            /// pool and the queue, up to MAX_JOBS, and logs a WARN. A step that needs more than MAX_JOBS is a
            /// fatal error.
            /// </summary>
            void init(u32 maxJobs, u32 maxBarriers, core::jobs::job_system &jobs);

            /// <summary>
            /// The most GetMaxConcurrency() reports from now on: 1 to MAX_CONCURRENCY, which is also what it
            /// starts as. The world sets it once, to what concurrency_for() allows its collision steps on
            /// MAX_CONCURRENCY threads; GetMaxConcurrency() reports the smaller of it and the threads there
            /// are, so workers that start later are used up to it. Not while a step runs.
            /// </summary>
            void set_max_concurrency(u32 maxConcurrency) noexcept;

            /// <summary>
            /// Runs 'body' in slot zero while worker_count() helper ranges execute queued Jolt jobs.
            /// With no workers, the body and its jobs run inline in slot zero. Returns after the join
            /// with the caller's enclosing slot restored.
            /// </summary>
            template <typename Body>
            void run_parallel(Body &&body) {
                CONJURE_FATAL_ASSERT(mJobs != nullptr, "physics_world must call init before run_parallel");
                if (mJobs == nullptr) {
                    return;
                }
                const u32 helpers = helper_count();
                if (helpers != 0) {
                    begin_parallel();
                }
                // Enter the dispatch even in inline mode so a nested step has caller slot zero.
                const auto ranges = [this, &body, helpers](usize begin, usize, u32) {
                    if (begin == 0) {
                        body();
                        if (helpers != 0) {
                            end_parallel();
                        }
                        return;
                    }
                    help_until_done();
                };
                mJobs->parallel_for_slots(static_cast<usize>(helpers) + 1, 1, std::cref(ranges));
                if (helpers != 0) {
                    drain_queue();
                }
            }

            /// <summary>
            /// Storage bound for the caller, workers and outside waiters that may execute Jolt callbacks.
            /// </summary>
            [[nodiscard]] u32 contact_slot_count() const noexcept;

            /// <summary>
            /// Helper ranges in run_parallel (0 when the engine job system runs inline).
            /// </summary>
            [[nodiscard]] u32 helper_count() const noexcept;

            /// <summary>
            /// How many times the pool has grown inside a step since init. Each growth allocated there.
            /// </summary>
            [[nodiscard]] u32 pool_growths() const noexcept;

            // JPH::JobSystem
            /// <summary>
            /// The jobs of a kind Jolt builds for one step: the caller and the helpers, at most what
            /// set_max_concurrency() allows.
            /// </summary>
            [[nodiscard]] int GetMaxConcurrency() const override;
            [[nodiscard]] JobHandle CreateJob(
              const char *name,
              JPH::ColorArg color,
              const JobFunction &function,
              JPH::uint32 dependencyCount = 0
            ) override;

        protected:
            void QueueJob(Job *job) override;
            void QueueJobs(Job **jobs, JPH::uint count) override;
            void FreeJob(Job *job) override;

        private:
            void begin_parallel() noexcept;
            void end_parallel() noexcept;
            void help_until_done();
            void drain_queue();
            [[nodiscard]] bool push(Job *job) noexcept;
            [[nodiscard]] Job *pop() noexcept;
            [[nodiscard]] void *take_slot();
            void add_slots(u32 count);
            void grow_queue(u32 capacity);
    };

    // One job of a kind at a time fits up to MAX_COLLISION_STEPS steps and no more, and Jolt's widest step
    // fits on its own.
    static_assert(
      jolt_job_system::built_jobs(jolt_job_system::MAX_COLLISION_STEPS, 1) <= jolt_job_system::BUILT_JOBS_LIMIT
    );
    static_assert(
      jolt_job_system::built_jobs(jolt_job_system::MAX_COLLISION_STEPS + 1, 1) > jolt_job_system::BUILT_JOBS_LIMIT
    );
    static_assert(
      jolt_job_system::built_jobs(1, jolt_job_system::MAX_CONCURRENCY) <= jolt_job_system::BUILT_JOBS_LIMIT
    );
}
