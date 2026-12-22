# core/jobs

The engine's threading primitives: a worker pool with a priority-laned job queue, `parallel_for`,
the main-thread task queue and named dedicated threads. This is the only area of the engine that
creates `std::thread` / `std::jthread` objects (`docs/design/10_core.md` 2.7, C4). Code elsewhere
that needs a thread of its own holds a `dedicated_thread`; inside core that is `system`, whose
process backends drain a child's pipes on one (`core/system/system_internal.h`, `pipe_reader`).

Public headers: `conjure/core/jobs/job_system.h`, `job_handle.h`, `parallel_for.h`,
`main_thread.h`, `dedicated_thread.h` and the umbrella `jobs.h`. Library `conjure::core_jobs`,
depending only on `conjure::core_foundation` (std containers are used internally).

Toolchain requirement: the spec-mandated `dedicated_thread(std::string, std::function<void(std::stop_token)>)`
signature needs `<stop_token>` / `std::jthread`, i.e. libstdc++ 10+, MSVC 19.28+ or libc++ 18+
(Xcode 16+). libc++ 16 has neither and libc++ 17 only ships them behind `-fexperimental-library`.
`engine/src/core/jobs/CMakeLists.txt` checks for them at configure time and fails with a clear
message; every consumer of the umbrella header inherits the requirement.

## Types

| Type | Purpose |
|---|---|
| `job_system` | `start(desc)` / `stop()`, `schedule(fn)` and `schedule(span)` returning a `job_handle`, `schedule(span, fence)` signalling a caller-owned `job_fence`, `wait(handle)` / `wait(fence)`, `wait_until(handle, deadline)`, `wait_idle()`, `parallel_for(count, grain, body)` and `parallel_for(count, body)`, `parallel_for_slots(count, grain, body)`, `parallel_slot_count(count, grain)`, `current_parallel_slot()`, `thread_index()`, `current()`, `stats()`. |
| `job_handle` | Shared reference to a 64-bit completion counter: `valid()`, `is_complete()`, `pending()`, `reset()`. Invalid handles are complete. |
| `job_fence` | Caller-owned 64-bit completion counter for `schedule(span, fence)`: `is_complete()`, `pending()`. Not copyable or movable (queued jobs hold its address); batches accumulate on it until `wait(fence)`; reusable afterwards; destroying one with pending jobs asserts. |
| `job_system_desc` | `workerCount` (0 = inline, at most `MAX_WORKER_COUNT` = 256), `maxQueuedJobs` (default 16384, at most `MAX_QUEUED_JOBS` = 2^20), `threadNamePrefix`. |
| `job_system_stats` | `scheduled`, `executed`, `stolen`, `helped`, `inlineExecutions`, `queueFullFallbacks`, `maxQueueDepth`, `queuedNow`, `poolGrowths`, `poolCapacity`, `maxHelpDepth` (most helped jobs ever nested on one thread's stack). `stolen` counts jobs executed by a worker other than the thread that queued them; a job a worker queues and runs itself is neither stolen nor helped, so `stolen + helped + inlineExecutions == executed` only holds without such jobs. |
| `job_priority` | `HIGH`, `NORMAL`, `LOW`; workers always take the highest lane with work. LOW is for long work that must not stall a frame: a thread outside the pool never takes a LOW job while it waits (below). |
| `JOB_HELP_DEPTH_LIMIT` | 16: past this many helped jobs on its stack, a `wait()` runs only the jobs it waits for (below). |
| `parallel_for.h` | `default_grain`, `range_count`, `parallel_for_range`, `parallel_for_each` (any callable, no `std::function` at the call site). |
| `main_thread.h` | `is_main_thread`, `set_main_thread`, `reset_main_thread`, `main_thread_id`, `post_to_main_thread`, `drain_main_thread_queue`, `clear_main_thread_queue`, `discard_main_thread_tasks`, `main_thread_queue_size`. |
| `dedicated_thread` | Named `std::jthread` wrapper with a `std::stop_token` body; destruction requests a stop and joins. |

## Design

- **Structure.** `job_system` is a thin facade over the private `class job_system::state`
  (`job_system.cpp`), which owns the worker threads, the queue, the block pool, the wait loops and
  the statistics. Everything a scheduler reads outside a lock (`running`, `workerCount`, the queue
  depth, the active-job count) is an atomic, so a `stop()`/`start()` pair never races a reader.
- **Queue.** One lock-guarded queue with three fixed-capacity ring lanes (one per priority) of
  `maxQueuedJobs` slots each. Jobs are `job_block`s taken from a pool; a lane holds block pointers.
  Popping moves the block's contents onto the executing thread's stack and returns the block to the
  pool inside the same critical section, so the pool only ever holds as many blocks as are queued.
  The pool starts at 16 blocks and doubles up to `maxQueuedJobs`; `stats().poolGrowths` counts the
  growths since `start()`, which lets tests assert that steady-state dispatch allocates nothing.
  The lock is a spinlock that parks (`queue_lock`: a test-and-test-and-set word with exponential
  backoff between re-reads; after a bounded spin, `QUEUE_LOCK_SPIN_STEPS`, about the idle window, a
  waiter parks on a mutex and condition variable and the holder's unlock wakes it), not a
  `std::mutex`: the critical sections are a handful of pointer moves and a parked `std::mutex` waiter
  cost a kernel wake-up per queued job (`core.job_parallel_for_1m` with 16 workers: 64 ranges took
  0.100 ms with `std::mutex` and 0.042 ms in the performance round's enforced run, measured with the
  ticket spinlock the round first used; a flag spinlock without backoff, whose release starts a storm
  of exchanges on its line, landed in between). The ticket lock was replaced after review because it
  is FIFO: a waiter that lost its core (the engine's pool is `hardware_concurrency - 1` workers, so
  any other runnable thread preempts one) stalled every later ticket for a scheduler quantum, where a
  preempted waiter of the current lock delays nobody and a preempted holder puts the contenders to
  sleep as the `std::mutex` did. The parking also covers the two critical sections that are not
  short, pool growth and a closure copy that allocates. Re-measured with the current lock on an idle
  machine (`build/perf_final_dev_run.json`): `core.job_parallel_for_1m` 0.052 ms (p99 0.085),
  `scene.transform_propagation_10k_sparse` 0.136 and `_10k` 0.173: the dispatch-bound rows pay about
  0.01 ms for the compare-exchange and backoff path against the ticket's fetch-add, all far inside their
  budgets; the uncontended and lightly contended paths are the same single word. The lock
  word, `mQueuedCount` and `mActiveJobs` each sit between full cache lines of padding (`mActiveJobs`
  shares its line with `mIdleWaiterDepth`, written only when a job enters or leaves `wait_idle()`)
  and the statistics are counted per thread (`thread_stats`, one slot per worker and one shared by
  every other thread: the main thread, dedicated threads, workers of other systems; `stats()` sums
  the slots in use), so the lines a popping worker writes outside the critical section, its
  counters, are its own; the lane ring, the free list and the block itself are serialised by the lock
  and still move between cores once per pop. The two condition variables are
  `std::condition_variable_any` over that lock.
- **Workers.** `workerCount` threads named `<prefix>-<index>` (`SetThreadDescription` on Windows,
  `pthread_setname_np` elsewhere, in `thread_name.cpp`). `start()` prepares the names in the OS
  encoding (`detail::prepared_thread_name`) before creating the threads and returns only after every
  worker has named itself and entered the queue loop, so a worker allocates nothing once `start()`
  has returned and an allocation gate opened right after it is never charged a worker prologue. An
  idle worker keeps re-checking the queue for a bounded time (`IDLE_SPIN_WINDOW`, 50 us: a `pause`
  instruction per check, which hands the core's resources to its SMT sibling, and a `yield()` every
  64th so an oversubscribed machine's runnable threads still get the core) and then sleeps on a
  condition variable. The window hides the kernel wake-up of tens of microseconds for dispatches less
  than 50 us apart (the consecutive dispatched levels of the transform pass, which is what was
  measured); a stage boundary that runs main-thread systems or flushes command buffers between two
  dispatches still parks the workers, and the next dispatch pays one wake-up per worker. The price is
  per dispatch: every worker that was awake spins the window once the queue runs dry, so 16 workers
  cost 0.8 ms of CPU per dispatch (3-6 % of each core at 10-20 dispatches per 60 Hz frame) and
  nothing in a frame that dispatches nothing. `thread_index()` and `current()` are `thread_local`s
  set by the worker on entry (0 / `nullptr` everywhere else).
- **Inline execution.** With zero workers, before `start()`, after `stop()`, or when the queue is
  full, the scheduling thread runs the job itself before `schedule` returns; the handle is then
  already complete. Workers of a stopping system may still queue (they drain their own work), so a
  job that schedules a follow-up during `stop()` is never lost.
- **Handles versus fences.** `schedule(fn)` and `schedule(span)` allocate one `std::shared_ptr`
  counter per call (the handle may outlive the system and every queued block). `schedule(span,
  fence)` queues the same batch under a `job_fence` the caller owns, adding the batch's count to it
  before anything is queued; blocks then carry a plain pointer and no shared reference, so once the
  block pool has warmed up the dispatch allocates nothing (`test_job_system.cpp` gates it). This is
  the per-frame path: the ECS scheduler runs every stage on a fence held on `run_phase`'s stack, as
  `parallel_for` already did with its range counter.
- **Waiting.** `wait()` and `wait_idle()` help: they pop and execute queued jobs until the counter
  reaches zero. When the queue is empty they spin for the same `IDLE_SPIN_WINDOW` (the last range of
  a `parallel_for` is usually microseconds away) and only then sleep, on a process-wide completion
  monitor (mutex + condition variable + blocked-waiter count). Finishing a job that drops a counter or the
  active count to zero (or the active count to the published idle-waiter depth, below), and queueing
  new work, wakes the monitor only when somebody is blocked, so the hot path never locks it. The shared monitor
  also lets a handle from one system be waited on through another. Waiting from a worker therefore never
  deadlocks, including on a single worker.
- **What wait() may help with (code sweep F005, F134).** Two bounds, both in `wait()` only (and so in the caller
  loop of `parallel_for`); `wait_idle()` and `stop()`'s drain still run every queued job, because they wait for all
  of them.
  - A thread outside the pool (the main thread, a dedicated thread, a worker of another system) skips the LOW jobs
    it does not wait for, so a frame's stage fence can no longer run an unrelated long LOW job inside the frame. It
    still runs the queued LOW jobs of the handle or fence it waits for (searched once every lane above LOW is
    empty), and the workers still take every LOW job.
  - A thread already `JOB_HELP_DEPTH_LIMIT` (16) helped jobs deep (`sHelpDepth`, a thread-local count across every
    system) takes only the queued jobs of the counter it waits for, searched newest first from the lane tails and
    removed from the middle of the ring if need be. Unrelated jobs can therefore no longer nest without bound
    (8,000 schedule-and-wait jobs used to reach thousands of frames deep). The nesting beyond the limit is only the
    nesting the program builds itself. `stats().maxHelpDepth` reports the deepest a thread got.
  - Neither bound keeps a waiter from the queued jobs of its own counter, in any lane. So every queued job has a
    thread that may run it, the one waiting for it or a free worker, and no wait depends on another thread being
    free. Without that, one worker 16 frames deep waiting on job J and a main thread that took J and waits on J's
    LOW child would both be barred from the child (regression case 'code sweep F005 F134 an outside thread runs
    the LOW job it waits for while the worker is past the limit').
  - Cost: the search for a waiter's own jobs is linear in the lane length under the queue lock, and a waiter
    that found nothing repeats it after every push. It runs only past the limit, or on an outside thread once the
    lanes above LOW are empty, so the lanes it scans are normally short.
  - Because the queue can hold jobs a waiter must not take, a waiter that found nothing sleeps until
    `mPushGeneration` (bumped by every push) changes, not until the queue is non-empty, and repeats no search
    until a push happened, which keeps it off the queue lock.
- **wait_until(): a wait with a deadline (code sweep F584).** For a caller that may block only so long, such as a
  blocking asset load whose job is queued behind busy workers. It differs from `wait()` in three ways:
  - It takes only the queued jobs of the handle it waits for, from every lane, and no other job. An unrelated long
    job taken by the waiter could overrun the deadline by any amount. The limit is on what the waiter itself takes:
    a job of the handle that itself waits (`wait()`, `wait_idle()`, `parallel_for()`) helps there under that
    call's own rules, so unrelated jobs can then run inside the call. Keep such jobs off a handle that is waited
    for with a deadline.
  - It reads the deadline before it takes each job. A deadline that has passed takes no job and returns false, and
    the caller can overrun a deadline only by the handle's own work.
  - It searches the queue once and then sleeps on the completion monitor until the handle completes or the deadline
    passes. `schedule()` queues every job of a handle before it returns the handle, so a waiter that finds none
    queued knows the rest are running on other threads; no push can make one appear. A fence can be given more
    jobs while a thread waits for it, which is why only a handle can be waited for this way. There is no spin
    window: the caller chose to block.

  The call reads the handle object once and keeps its own reference to the counter. A job of the handle that the
  waiting thread runs inside the call may therefore reset or overwrite that object. No other thread may write it
  during the call: a job that resets its own handle is safe only when the waiter is the thread that runs it, and
  the caller cannot choose which thread takes a job.
- **wait_idle() from inside a job.** Every thread keeps a chain of `execution_frame`s, one per
  queued job it is nested inside (through helping). Outside every job `wait_idle()` waits for the
  active count to reach zero. Inside a job the caller's own frames of that system stay active until
  it returns from them, so it publishes them to the system's `mIdleWaiterDepth` and waits for
  `active <= idleWaiterDepth`: jobs blocked in `wait_idle()` are excluded for *every* waiter, which
  is what lets two in-flight jobs that both call `wait_idle()` return instead of waiting for each
  other forever. Frames an enclosing `wait_idle()` on the same thread already published are not
  counted twice, so a nested call still waits for every unrelated job. `finish_job` wakes the monitor
  whenever the active count drops to the depth, because the last sibling of the waiter's own batch
  (one `schedule(span)` handle, one fence, the ranges of one `parallel_for`) drops neither their
  shared counter nor the active count to zero and would otherwise leave the parked waiter asleep for
  good; `test_job_system.cpp` pins the batch and the `parallel_for` case. The price is documented in
  `job_system.h`: only a call made outside every job guarantees a completely idle system.
- **parallel_for.** Splits `[0, count)` into `ceil(count / grain)` ranges; the caller runs range 0
  and every range that did not fit in the queue, then helps until the stack-allocated counter hits
  zero. The counter is 64 bits wide so no range count can truncate it. The body is referenced
  through a `(fn pointer, context)` pair, never copied, and all ranges are queued under one lock
  acquisition. Nested `parallel_for` and `parallel_for` from inside a job work because waiting
  helps. Inline when `count <= grain`, when there are no workers or when the system is not running.
- **Participant slots.** Size scratch with `parallel_slot_count(count, grain)` before `parallel_for_slots`.
  The caller gets slot 0, even on a worker. Other threads, including workers and outside waiters,
  share a dispatch-local table that assigns slots from 1 in order of arrival. Grouping
  adjacent grains into at most four queued jobs per worker (at most `MAX_WORKER_COUNT` queued jobs)
  bounds the table and scratch size without changing grain boundaries. A synchronous callback can
  read `current_parallel_slot()`. Nested dispatch restores the previous slot on return. The slot is
  private to a thread within one dispatch, so finish writing before re-entering the same loop via a wait.
- **Main thread.** The designated main thread is the first caller of `set_main_thread()` or the
  constructor of the first `job_system`; absent both, the first thread to call `is_main_thread()`.
  Once a thread is designated `is_main_thread()` is one atomic load: it exchanges only while the
  designation is unclaimed, because every native entry a script calls asks (code sweep L-perf-3), and
  the designation has a cache line of padding on each side, apart from the queue's mutex.
  `post_to_main_thread` is a mutex-guarded vector; `drain_main_thread_queue` swaps it out before
  running, so tasks posted during a drain run on the next one. Called off the designated main
  thread (or before one is designated) it asserts, runs nothing, leaves the tasks queued and returns
  0; it compares against `main_thread_id()` and never claims the designation for the caller.
  `clear_main_thread_queue` drops the queued tasks without running them and returns their count, under
  the same main-thread rule; it takes the vector under the lock and destroys the tasks outside it, so
  what a task holds may use the queue from its destructor, and it goes on until it finds the queue
  empty, so a task posted from such a destructor is dropped too. `discard_main_thread_tasks(selects)`
  drops only the queued tasks its predicate chooses and keeps the others in their order, for a main
  loop that goes on while the code of some tasks is about to go (the engine calls it before a
  module's library closes, issue #354); the predicate runs outside the lock, and it makes one pass, so
  a task posted meanwhile, by the destructor of a dropped one for example, queues behind the tasks
  that stay and waits for the caller's next call. The queue is the process's and
  outlives any one main loop: the engine clears it while it shuts down, so a task one session left
  does not run in the next session of the same process (code sweep F582). A posted task is therefore
  not sure to run, and what it holds must be safe to destroy unrun.
- **Errors.** `start()` returns `INVALID_STATE` when already running and `INVALID_ARGUMENT` for a
  `maxQueuedJobs` of zero or above `MAX_QUEUED_JOBS`, more than `MAX_WORKER_COUNT` (256) workers or
  an empty name prefix. Empty jobs/bodies assert and are skipped. Exceptions from jobs are
  unsupported (engine code never throws).
- **Thread creation failure is fatal.** When the operating system refuses to create a thread,
  `std::thread` (in `start()`) and `std::jthread` (in the `dedicated_thread` constructor) throw
  `std::system_error`. Engine code never catches, so it ends the process like `std::bad_alloc`; it is
  resource exhaustion inside the standard library and deliberately outside `result<>`
  (`docs/CONVENTIONS.md` section 3). `start()` has no rollback path for a half-created pool.

## Threading model

- `schedule`, `wait`, `wait_until`, `wait_idle`, `parallel_for`, `stats`, `is_running`, `worker_count` are safe
  from any thread, including from inside jobs. `start`/`stop` are serialised by a lifecycle mutex;
  `stop()` must not be called from one of the system's own workers (asserts and returns).
- `job_handle` is safe to copy and query from any thread; the system that produced it does not
  need to be alive for `is_complete()`.
- `post_to_main_thread` / `main_thread_queue_size` are thread-safe; `drain_main_thread_queue`,
  `clear_main_thread_queue` and `discard_main_thread_tasks` assert and do nothing off the main thread.
- `wait_idle()` from inside a job never waits for jobs that are themselves blocked in
  `wait_idle()`; see "Design" above.
- `dedicated_thread` is move-only; `request_stop()` may be called from any thread.

## Testing

`tests/core/jobs/` builds `conjure_core_jobs_tests` (`python tools/build.py --build-dir
build/core_jobs --target conjure_core_jobs_tests --test -R core_jobs`). One file per public header
(`test_job_system.cpp`, `test_job_handle.cpp`, `test_parallel_for.cpp`, `test_main_thread.cpp`,
`test_dedicated_thread.cpp`, `test_jobs.cpp`). Every behavioural case runs twice through the
`CONJURE_JOBS_WORKER_SUBCASES` macro with 0 and 8 workers (`[parallel]` in the name). The
allocation-free steady state of `parallel_for` is asserted through `stats().poolGrowths` /
`poolCapacity` staying constant across repeated dispatches. Global `operator new`/`delete` are
replaced by the shared `tests/support/src/tracked_global_new.cpp` that every test executable
compiles in, so `conjure::testing::allocation_scope` / `CONJURE_CHECK_NO_ALLOCATIONS` can gate a
dispatch on zero heap allocations when a test needs that. The main thread is designated by
`test_main.cpp` (`jobs::set_main_thread()`); the main-thread tests reset and re-claim it. Concurrency
coverage includes `wait()`/`wait_idle()` from inside jobs, two in-flight jobs calling `wait_idle()`
at once on 1 and 8 workers, a `wait_idle()` inside a batch job and inside a `parallel_for` range whose
sibling of the same batch finishes after the waiter has parked, a worker of one system scheduling a
batch into another (counted in the external slot), `stop()`/`start()` cycling underneath four
producer threads, and `wait_until()` running only its handle's queued job, reading its deadline before each job
of a batch, taking no job past its deadline, returning only at the deadline while a worker holds the job, waiting
for a held job after it ran a queued one, and outliving a job, run by the waiter itself, that resets the handle it
was given. No case can observe the sleep itself: nothing outside the job system shows whether a waiting thread
sleeps or spins.
