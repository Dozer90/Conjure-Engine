#pragma once

#include "conjure/core/api.h"
#include "conjure/core/jobs/job_handle.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"

#include <chrono>
#include <functional>
#include <memory>
#include <span>

namespace conjure::core::jobs {

    /// <summary>
    /// Scheduling lane. Workers always take the highest priority job available. LOW is for long or
    /// blocking work that must never stall a frame: a thread outside the pool (the main thread, a
    /// dedicated thread, a worker of another system) never runs a LOW job it does not wait for while it
    /// waits in wait() or parallel_for(), so it cannot be caught in an unrelated one; it still runs the
    /// queued LOW jobs of the handle or fence it waits for. The workers, wait_idle() and stop() run every
    /// LOW job, so none is starved. Work that blocks for seconds (a process, a network call) belongs on a
    /// dedicated_thread, not on a worker.
    /// </summary>
    enum class job_priority : u8 {
        HIGH = 0,
        NORMAL,
        LOW
    };

    /// <summary>
    /// Number of priority lanes.
    /// </summary>
    inline constexpr usize JOB_PRIORITY_COUNT = 3;

    /// <summary>
    /// Upper bound accepted for job_system_desc::workerCount.
    /// </summary>
    inline constexpr u32 MAX_WORKER_COUNT = 256;

    /// <summary>
    /// Upper bound accepted for job_system_desc::maxQueuedJobs. start() reserves one pointer per
    /// slot in each priority lane (24 bytes per unit), so the bound keeps a stray value from
    /// exhausting memory.
    /// </summary>
    inline constexpr usize MAX_QUEUED_JOBS = usize{1} << 20;

    /// <summary>
    /// How deep a thread nests jobs it runs while it waits before its waits stop taking unrelated work.
    /// A wait() entered with this many helped jobs already on the calling thread's stack runs only the
    /// queued jobs of the handle or fence it waits for, newest first and from every lane, so helping can
    /// never nest without bound. Neither this bound nor the LOW rule ever keeps a waiter from the queued
    /// jobs it waits for, so every queued job has a thread that may run it: the one waiting for it, or a
    /// free worker. A helped
    /// job therefore sits at most this deep plus the nesting the program itself builds (a job waiting
    /// for a child that waits for its own child), which job_system_stats::maxHelpDepth reports.
    /// </summary>
    inline constexpr u32 JOB_HELP_DEPTH_LIMIT = 16;

    /// <summary>
    /// Configuration passed to job_system::start().
    /// </summary>
    struct job_system_desc {
        u32 workerCount = 0;                               // 0 = every job runs inline on the caller
        usize maxQueuedJobs = 16384;                       // <= MAX_QUEUED_JOBS; when full the caller runs jobs itself
        const char *threadNamePrefix = "conjure-worker";   // workers are named "<prefix>-<index>"
    };

    /// <summary>
    /// Counters accumulated since the last start(). Reads are approximate while jobs are running.
    /// stolen + helped + inlineExecutions == executed holds only while no worker executes a job it
    /// queued itself: such a job is neither stolen nor helped and is counted in executed alone.
    /// </summary>
    struct job_system_stats {
        u64 scheduled = 0;            // jobs and parallel_for ranges handed to the system
        u64 executed = 0;             // jobs and ranges that finished executing
        u64 stolen = 0;               // executed by a worker other than the thread that queued the job
        u64 helped = 0;               // executed by a thread inside wait() / wait_idle()
        u64 inlineExecutions = 0;     // executed synchronously by the scheduling thread
        u64 queueFullFallbacks = 0;   // jobs run inline because the queue held maxQueuedJobs
        usize maxQueueDepth = 0;      // most jobs ever queued at once
        usize queuedNow = 0;          // jobs queued at the time of the snapshot
        u32 poolGrowths = 0;          // times the job block pool had to allocate after start()
        usize poolCapacity = 0;       // job blocks owned by the pool
        u32 maxHelpDepth = 0;         // most helped jobs ever nested on one thread's stack (JOB_HELP_DEPTH_LIMIT)
    };

    namespace detail {
        /// <summary>
        /// Executes one parallel_for range against an opaque body. Lets both parallel_for overloads
        /// share one allocation-free dispatch path.
        /// </summary>
        using range_invoke_fn = void (*)(const void *context, usize begin, usize end);
    }

    /// <summary>
    /// Thread pool with a shared, priority-laned job queue. Jobs are std::function objects; a
    /// system started with zero workers (or one that is not running) executes everything inline on
    /// the calling thread, which keeps every caller deterministic and headless-testable. wait()
    /// executes queued jobs on the waiting thread, so waiting from inside a job never deadlocks; it
    /// takes no LOW job it does not wait for on a thread outside the pool and, past
    /// JOB_HELP_DEPTH_LIMIT nested helped jobs, only the jobs it waits for; wait_until() takes only the
    /// jobs it waits for. Not copyable or movable: workers hold the address of the system.
    /// </summary>
    class CONJURE_API job_system {
        private:
            class state;

            std::unique_ptr<state> mState{};           // worker threads, queue, block pool and statistics

        public:
            job_system();
            ~job_system();

            job_system(const job_system &) = delete;
            job_system &operator=(const job_system &) = delete;
            job_system(job_system &&) = delete;
            job_system &operator=(job_system &&) = delete;

        public:
            /// <summary>
            /// Creates desc.workerCount named worker threads and returns once every one of them is
            /// running and waiting for work. The thread names are prepared on the calling thread, so
            /// a worker allocates nothing from the moment start() returns: an allocation gate opened
            /// right after start() is never charged a worker's start-up. Fails with INVALID_STATE
            /// when already running and with INVALID_ARGUMENT for a queue capacity of zero or above
            /// MAX_QUEUED_JOBS, a worker count above MAX_WORKER_COUNT or a null/empty thread name
            /// prefix. Statistics are reset. Resource exhaustion is not one of the reported failures:
            /// if the operating system refuses to create a worker thread, the std::system_error that
            /// std::thread throws is not caught (engine code never catches) and ends the process like
            /// an allocation failure (docs/CONVENTIONS.md section 3).
            /// </summary>
            [[nodiscard]] result<void> start(const job_system_desc &desc);

            /// <summary>
            /// Stops accepting jobs from non-worker threads, lets the workers finish everything that
            /// is queued, then joins them. Safe to call twice and from the destructor. Must not be
            /// called from one of the system's own workers.
            /// </summary>
            void stop();

            /// <summary>
            /// True between a successful start() and stop().
            /// </summary>
            [[nodiscard]] bool is_running() const noexcept;

            /// <summary>
            /// Number of worker threads, 0 when everything runs inline (not started or started
            /// with workerCount 0).
            /// </summary>
            [[nodiscard]] u32 worker_count() const noexcept;

            /// <summary>
            /// Queues one job and returns its handle. An empty job asserts and yields an invalid
            /// handle. When the system is not running, has no workers or the queue is full, the
            /// job executes on the caller before this returns.
            /// </summary>
            [[nodiscard]] job_handle schedule(std::function<void()> job, job_priority priority = job_priority::NORMAL);

            /// <summary>
            /// Queues a batch and returns one handle that completes when every job in it has run.
            /// Empty entries are skipped (asserting); an empty batch yields an invalid handle.
            /// </summary>
            [[nodiscard]] job_handle schedule(
              std::span<const std::function<void()>> jobs,
              job_priority priority = job_priority::NORMAL
            );

            /// <summary>
            /// Queues a batch that signals a caller-owned fence instead of returning a handle: the
            /// handle's shared counter is the one heap allocation of schedule(), so this overload
            /// allocates nothing once the block pool has warmed up, which per-frame dispatch (the
            /// ECS scheduler's stages) relies on. The batch is added to whatever the fence already
            /// counts; wait(fence) returns when all of it has run. The fence must stay alive and in
            /// place until then. Empty entries are skipped (asserting); an empty batch leaves the
            /// fence unchanged. Inline execution follows the same rules as the handle overload.
            /// </summary>
            void schedule(
              std::span<const std::function<void()>> jobs,
              job_fence &fence,
              job_priority priority = job_priority::NORMAL
            );

            /// <summary>
            /// Blocks until the handle is complete. While waiting the caller executes queued jobs,
            /// so this is safe from inside a job and from a worker. A thread outside the pool skips
            /// the LOW jobs of other handles (job_priority), and a thread already JOB_HELP_DEPTH_LIMIT
            /// helped jobs deep runs only this handle's queued jobs. Neither rule skips this handle's own
            /// queued jobs. Returns immediately for an invalid or complete handle.
            /// </summary>
            void wait(const job_handle &handle);

            /// <summary>
            /// Blocks until every job scheduled on the fence has run, helping with queued jobs
            /// meanwhile under the rules of wait(handle). Returns immediately for a complete fence.
            /// </summary>
            void wait(const job_fence &fence);

            /// <summary>
            /// Waits for the handle until 'deadline'. Returns true once the handle is complete and false when the
            /// deadline passed first. The deadline is read before each job is taken, so a call whose deadline has
            /// already passed takes no job. While it waits, the caller takes only this handle's own queued jobs (from
            /// every lane, LOW included) and no other job, so it can overrun the deadline only by the handle's own
            /// work. That work includes whatever a job of the handle waits for: a job that itself calls wait(),
            /// wait_idle() or parallel_for() helps there under that call's own rules, so unrelated jobs can then run
            /// inside this call. When none of the handle's jobs is queued (other threads are running them), the
            /// caller sleeps until the handle completes or the deadline passes. Safe from any thread, including a
            /// worker and a job. A job of the handle that the calling thread runs inside the call may reset or
            /// overwrite the handle object; no other thread may write it during the call, and the caller cannot
            /// choose which thread takes a job. Returns true at once for an invalid or complete handle, whatever
            /// the deadline. Pass now() plus a duration: a deadline the clock's representation cannot hold is the
            /// caller's error.
            /// </summary>
            [[nodiscard]] bool wait_until(const job_handle &handle, std::chrono::steady_clock::time_point deadline);

            /// <summary>
            /// Blocks until no job is queued or running, helping with queued jobs of every priority
            /// meanwhile (LOW included, on any thread, and with no depth limit: it waits for all of them). From
            /// inside a job it cannot wait for the jobs the calling thread is itself executing, nor
            /// for jobs that are themselves blocked in wait_idle() (two such jobs would wait for each
            /// other forever); it returns once every other job has finished. Only a call made outside
            /// every job therefore guarantees that the system is completely idle when it returns.
            /// </summary>
            void wait_idle();

            /// <summary>
            /// Splits [0, count) into ranges of at most 'grain' elements (a grain of 0 counts as
            /// 1), runs them on the caller, workers and any helping waiters, and returns when every range has
            /// finished. Runs the whole range inline when there are no workers or count <= grain.
            /// The body is referenced, not copied, and the dispatch does not allocate once the
            /// block pool has warmed up. Nesting from inside a job or another parallel_for is fine.
            /// The caller waits for the ranges under the rules of wait(handle).
            /// </summary>
            void parallel_for(usize count, usize grain, const std::function<void(usize begin, usize end)> &body);

            /// <summary>
            /// Upper bound on the number of slots needed by parallel_for_slots with these arguments.
            /// Zero for no work, one for inline work. Size the storage before dispatch and keep the
            /// same worker configuration through the join.
            /// </summary>
            [[nodiscard]] u32 parallel_slot_count(usize count, usize grain) const noexcept;

            /// <summary>
            /// Like parallel_for(count, grain, body), with a stable scratch slot per participating thread
            /// for this call. The caller has slot 0 even on a worker. Workers and helping waiters get
            /// consecutive slots from 1 in order of arrival. Adjacent grains can share a group. With
            /// G groups there are at most G - 1 short acquisitions of the dispatch's slot table lock.
            /// Scratch may be read after the join. Finish using it before a reentrant wait
            /// that could run another range on this same thread.
            /// </summary>
            void parallel_for_slots(
              usize count,
              usize grain,
              const std::function<void(usize begin, usize end, u32 slot)> &body
            );

            /// <summary>
            /// Slot of the innermost parallel_for_slots body on this thread, including its synchronous
            /// callbacks. Zero outside such a body. Nested dispatch restores the enclosing slot.
            /// </summary>
            [[nodiscard]] static u32 current_parallel_slot() noexcept;

            /// <summary>
            /// Per-index variant with grain = max(1, count / (workerCount * 4)).
            /// </summary>
            void parallel_for(usize count, const std::function<void(usize index)> &body);

            /// <summary>
            /// 0 on the main thread and on any thread that is not a job system worker; 1..N on
            /// the workers of the system that owns them. A worker helping another pool keeps its
            /// own pool's index, so use parallel_for_slots for private scratch.
            /// </summary>
            [[nodiscard]] static u32 thread_index() noexcept;

            /// <summary>
            /// The system whose worker the calling thread is, or nullptr on every other thread.
            /// </summary>
            [[nodiscard]] static job_system *current() noexcept;

            /// <summary>
            /// Snapshot of the counters accumulated since start(). Sums one per-thread slot per worker
            /// plus one for every other thread (a few hundred bytes of loads), so reading it every
            /// frame is fine.
            /// </summary>
            [[nodiscard]] job_system_stats stats() const noexcept;

        private:
            void parallel_for_impl(usize count, usize grain, detail::range_invoke_fn invoke, const void *context);
    };
}
