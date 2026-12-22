[Engine](../../../engine.md) → [Core](../../core.md)

# Jobs and threading
<!-- doc-template:guide -->

|---|---|
| Name | Jobs and threading |
| Module | Core |
| `#include` | `conjure/core/jobs/dedicated_thread.h`, `conjure/core/jobs/job_handle.h`, `conjure/core/jobs/job_system.h`, `conjure/core/jobs/jobs.h`, `conjure/core/jobs/main_thread.h`, `conjure/core/jobs/parallel_for.h` |
| Overview | [Core](../../core.md) |

<!-- doc-content:purpose:start -->
How to run work in parallel in Conjure: the `job_system` worker pool, `parallel_for` over ranges, the main-thread
task queue and named `dedicated_thread`s. Include the umbrella `conjure/core/jobs/jobs.h` (or the individual headers
named below); everything lives in `namespace conjure::core::jobs`. This is the only place in the engine that
creates threads: game and module code never uses `std::thread` directly.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/core/jobs/jobs.h"

#include <algorithm>
#include <span>
#include <vector>

using namespace conjure;
using namespace conjure::core::jobs;

bool simulate(std::vector<f32> &positions, std::span<const f32> velocities, f32 deltaSeconds) {
    job_system system = {};
    job_system_desc desc = {};
    desc.workerCount = 4;
    if (!system.start(desc).has_value()) {
        return false;
    }

    // Data-parallel: 256 elements per range, the caller helps until every range is done.
    parallel_for_range(system, positions.size(), 256, [&](usize begin, usize end) {
        for (usize index = begin; index < end; ++index) {
            positions[index] += velocities[index] * deltaSeconds;
        }
    });

    // One background job, waited on later. Waiting helps run queued jobs, so it never deadlocks.
    f32 maximum = 0.0f;
    const job_handle scan = system.schedule([&positions, &maximum] {
        for (const f32 value : positions) {
            maximum = std::max(maximum, value);
        }
    });
    system.wait(scan);   // maximum is safe to read from here on

    system.stop();   // also done by the destructor
    return true;
}
```

In a running game you do not create the `job_system`: the engine owns one and hands it to you. The example starts
its own so it is complete on its own.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Run one piece of work in the background and wait for it later | `job_system::schedule(job)` then `wait(handle)` (`conjure/core/jobs/job_system.h`) |
| Wait for that work only until a deadline (a blocking load with a timeout) | `wait_until(handle, deadline)`: `true` once the work is done, `false` when the deadline came first |
| Process every element of an array in parallel | `parallel_for_each(system, span, body)` (`conjure/core/jobs/parallel_for.h`) |
| Split a numeric range `[0, count)` across threads | `parallel_for_range(system, count, grain, body)` or `job_system::parallel_for` |
| Run a batch of jobs and wait for all of them at once | `schedule(std::span<const std::function<void()>>)` |
| Do something that must happen on the main thread (window, GPU, editor state) from a job | `post_to_main_thread(task)` (`conjure/core/jobs/main_thread.h`) |
| Drop what is still queued for the main thread when your own loop ends (a tool, a test) | `clear_main_thread_queue()`: destroys the tasks without running them and returns how many |
| Drop only some queued tasks while your loop goes on, because the code they run is about to go | `discard_main_thread_tasks(selects)`: drops the tasks `selects` returns true for, keeps the others in their order, and returns how many it dropped |
| Check whether you are on the main thread or a worker | `is_main_thread()`, `job_system::thread_index()` |
| Give each thread of a parallel loop its own scratch buffer | `job_system::parallel_for_slots` sized by `parallel_slot_count` |
| Run a long-lived blocking loop (file watcher, pipe reader, audio streaming) or work that blocks for seconds (a child process, a network call) | `dedicated_thread` (`conjure/core/jobs/dedicated_thread.h`) |
| Run long work that must never stall a frame | `schedule(job, job_priority::LOW)` |
| Poll whether earlier work has finished without blocking | `job_handle::is_complete()` (`conjure/core/jobs/job_handle.h`) |
| Make a test or tool deterministic | Start the system with `workerCount = 0`: every job runs inline |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Which tool when

| Situation | Tool | Why |
|---|---|---|
| The same operation on many elements | `parallel_for_each` / `parallel_for_range` | One dispatch, no allocation after warm-up, the caller participates, finishes before it returns. |
| A few independent tasks whose results you need this frame | `schedule()` + `wait()` | Fire and collect; `wait` executes queued jobs meanwhile. |
| Work that may finish any time (streaming, compression) | `schedule()` + `is_complete()` polled later | Never block the frame on it. |
| Long work that must never stall a frame (a level load, a pass over every file on disk) | `schedule(job, job_priority::LOW)` | Workers take it once nothing more urgent is queued, and a frame waiting for its own jobs never runs it ([What a wait helps with](#what-a-wait-helps-with)). |
| A result that must be applied on the main thread | `post_to_main_thread()` from the job | The engine drains the queue once per frame, before the first update phase; a task still queued when it shuts down is dropped, not run. |
| A loop that blocks in an OS call or sleeps | `dedicated_thread` | Blocking a worker would starve the pool. |
| Work that blocks for seconds (a child process such as a build, a network call) | `dedicated_thread` | On a worker it would hold that worker for its whole length; on a thread of its own it holds nobody up. |
| Many tiny tasks | `schedule(span)` batch, or `parallel_for` | One handle for all; per-job scheduling overhead dominates sub-microsecond work. |

> [!TIP]
> Reach for `parallel_for` first. It is the fastest path (the body is referenced, not copied, and ranges are queued
> under one lock), it cannot leak work past the call, and with `workerCount = 0` it degrades to a plain loop.

## The job system

`job_system` is a pool of worker threads sharing one queue with three priority lanes (`job_priority::HIGH`,
`NORMAL`, `LOW`; workers always take the highest lane with work). `LOW` is the lane for long work that must never
stall a frame: the workers run it, but a thread outside the pool that is waiting does not pick it up unless it waits
for that very job ([What a wait helps with](#what-a-wait-helps-with)). The asset file watcher's pass over every
watched file runs there. Configure the system with `job_system_desc`:

| Field | Default | Meaning |
|---|---|---|
| `workerCount` | 0 | Worker threads. 0 means every job runs inline on the caller. At most `MAX_WORKER_COUNT` (256). |
| `maxQueuedJobs` | 16384 | Queue capacity per lane. When a lane is full the caller runs the job itself. At most `MAX_QUEUED_JOBS` (2^20). |
| `threadNamePrefix` | `"conjure-worker"` | Workers are named `<prefix>-<index>` in debuggers and profilers. |

`start(desc)` returns `result<void>`: `INVALID_STATE` when already running, `INVALID_ARGUMENT` for a zero or oversized
queue, too many workers or an empty name prefix. It returns only once every worker thread is running and waiting for
work; the thread names are prepared on the calling thread, so a worker allocates nothing from then on and an
allocation gate opened right after `start()` is never charged a worker's start-up. `stop()` lets the workers finish
everything queued, joins them and is safe to call twice; the destructor calls it.

> [!IMPORTANT]
> Running out of threads is not an error `start()` returns. If the operating system refuses to create a worker
> thread, the `std::system_error` from `std::thread` is not caught and ends the process, exactly like running out of
> memory. The same holds for the `dedicated_thread` constructor. Keep `workerCount` within what the machine can
> create; it is a resource limit, not something to recover from.

`schedule(job, priority)` queues one `std::function<void()>` and returns a `job_handle`. `schedule(span, priority)`
queues a batch under a single handle that completes when every job in it has run. `wait(handle)` blocks until the
handle completes, **executing queued jobs on the calling thread while it waits**, so waiting from inside a job or
on a single worker never deadlocks; two bounds limit which queued jobs it takes
([What a wait helps with](#what-a-wait-helps-with)). `wait_until(handle, deadline)` waits the same way until a deadline
and helps with the handle's own jobs only ([Waiting until a deadline](#waiting-until-a-deadline)). `wait_idle()` waits
until no job is queued or running.

```cpp
void load_textures();        // your own code
void load_meshes();
void load_sounds();
void draw_loading_screen();

void load_level(job_system &system) {
    std::vector<std::function<void()>> tasks = {};
    tasks.emplace_back([] { load_textures(); });
    tasks.emplace_back([] { load_meshes(); });
    tasks.emplace_back([] { load_sounds(); });

    const job_handle loading = system.schedule(std::span<const std::function<void()>>(tasks), job_priority::LOW);
    while (!loading.is_complete()) {
        draw_loading_screen();   // keep rendering; the workers finish the batch meanwhile
    }
    // Alternatively block here: system.wait(loading) makes this thread help, this LOW batch included.
}
```

Inline execution happens in four cases: zero workers, before `start()`, after `stop()` (all deterministic) and when
a lane is full (timing dependent). In every case the handle is already complete when `schedule` returns.

> [!WARNING]
> A job must not block waiting for something only another job will do, unless that other job is queued in the same
> system (then `wait` helps). Blocking on a mutex held by a job that is still queued, or spinning on a flag another
> queued job sets, can starve the pool. Schedule the dependency as a job and `wait()` on its handle instead.

> [!WARNING]
> Capture by reference only what outlives the job. A job scheduled with `schedule()` may run after the function that
> scheduled it has returned; `wait()` on the handle (or `wait_idle()`) before the referenced data goes out of scope.
> `parallel_for` has no such hazard: it returns only after every range has finished.

> [!CAUTION]
> Jobs must not throw (engine code never throws).

> [!WARNING]
> `stop()` must not be called from one of the system's own workers (it asserts and returns). `wait_idle()` called
> from inside a job returns once every *other* job has finished; only a call made outside every job guarantees a
> completely idle system.

### What a wait helps with

A waiting thread runs queued jobs, but not every queued job. Two bounds apply to `wait(handle)`, `wait(fence)` and
the caller of `parallel_for`, which waits for its ranges the same way:

- **A thread outside the pool skips unrelated LOW jobs.** The main thread, a `dedicated_thread` and a worker of
  another `job_system` are outside this system's pool. While one of them waits, it takes no `LOW` job of another
  handle or fence, so the main thread waiting for a frame's systems is never caught in an unrelated long job. It
  still runs the queued `LOW` jobs of the handle or fence it waits for, once the lanes above `LOW` are empty, and
  the system's own workers take every `LOW` job.
- **Helping stops nesting at `JOB_HELP_DEPTH_LIMIT` (16).** Every job a thread runs inside a wait sits on its
  stack, and that job may wait and help in turn. A wait entered with 16 helped jobs already on the calling thread's
  stack, counted across every job system, runs only the queued jobs of the handle or fence it waits for, newest
  first and from every lane. Unrelated jobs therefore cannot nest without bound; anything deeper is nesting the
  program builds itself (a job waiting for a child that waits for its own child). `stats().maxHelpDepth` reports
  the deepest any thread has got.

Neither bound keeps a waiter from the queued jobs it waits for, in any lane, so every queued job has a thread that
may run it: the one waiting for it, or a free worker. `wait_idle()` is not bounded: it waits for every job, so it
runs any queued job, `LOW` included, on whatever thread calls it and at any depth. `stop()` likewise finishes every
queued job before it returns.

### Waiting until a deadline

`wait_until(handle, deadline)` returns `true` once the handle is complete and `false` when the deadline passed first.
The deadline is a `std::chrono::steady_clock` time point: pass `now()` plus a duration. The call helps with less than
`wait()`. On any thread it takes only the handle's own queued jobs, from every lane and `LOW` included, and no other
job, because an unrelated long job could overrun the deadline by any amount. It reads the deadline before it takes each
job, so a call whose deadline has passed takes no job, and the caller overruns the deadline only by the handle's own
work. That work includes what a job of the handle waits for: a job that itself calls `wait()`, `wait_idle()` or
`parallel_for()` helps there under that call's own rules, so unrelated jobs can still run inside the call. When none of
the handle's jobs is queued, because other threads are running them, the caller sleeps until the handle completes or the
deadline passes. An invalid or complete handle returns `true` at once, whatever the deadline.

The call reads the handle object once and keeps its own reference to the counter, so a job of the handle that the
calling thread runs inside the call may reset or overwrite that object. No other thread may write it during the call.
The caller cannot choose which thread takes a job, so a job may reset its own handle only where the waiter is sure to be
the thread that runs it.

The first caller is the asset manager's blocking load. A load job still queued behind busy workers runs on the calling
thread, and only a load that a worker has already started is waited for, until the call's deadline ([Loading
now](../../assets/guides/referencing-and-loading.md#loading-now)).

### Handles

`job_handle` is a cheap, copyable reference to a completion counter. `valid()` is false for a default-constructed
handle, which also reports itself complete so waiting on it is a no-op. `is_complete()` and `pending()` are safe from
any thread and keep working after the system that produced the handle has stopped. `reset()` drops the reference;
the jobs still run.

### Knowing where you are

`job_system::thread_index()` is 0 on the main thread and on any thread that is not a worker, and `1..N` on the
workers. `job_system::current()` returns the system a worker belongs to, or `nullptr` elsewhere. Do not use the
index to pick a scratch buffer: every thread outside the pool reads 0, the same as the main thread, and a worker of
another pool that helps in a `wait` keeps its own pool's index, so two threads can read the same index during one loop.
Use [`parallel_for_slots`](#private-scratch-parallel_for_slots) instead. `stats()` returns counters since
`start()` (scheduled, executed, queue depth, `maxHelpDepth`,...) for profiling and tests; `job_system_stats` in
`conjure/core/jobs/job_system.h` documents each field and 🛠 Handbook: [Core module](../../core.md)
explains how the scheduler uses them.

## parallel_for

`job_system::parallel_for(count, grain, body)` splits `[0, count)` into ranges of at most `grain` elements, queues
them, runs the first range and any that did not fit on the caller, then helps until every range is done. The
overload without a grain calls `body(index)` per element with `grain = max(1, count / (workerCount * 4))`. The free
templates in `conjure/core/jobs/parallel_for.h` accept any callable:

```cpp
std::vector<u32> values(1000, 0);

parallel_for_each(system, std::span<u32>(values), [](u32 &value) {   // default grain
    value += 1;
});
parallel_for_each(system, std::span<u32>(values), 16, [](u32 &value) {   // 16 elements per job
    value *= 2;
});
parallel_for_range(system, values.size(), 64, [&values](usize begin, usize end) {
    for (usize index = begin; index < end; ++index) {
        values[index] += static_cast<u32>(index);
    }
});
```

`default_grain(count, workerCount)` and `range_count(count, grain)` are `constexpr` so you can reason about the
split. Nesting works: a body may call `parallel_for` again or schedule jobs. When `count <= grain`, there are no
workers or the system is not running, the whole range runs inline on the caller.

> [!TIP]
> Pick a grain so each range does at least a few microseconds of work. Too fine and the queue traffic dominates; too
> coarse and the caller ends up doing most of it alone. The default grain (four ranges per worker) is a good start.

> [!WARNING]
> Ranges run concurrently. Write only to `values[index]` for indices in your own range; accumulate totals into
> per-range locals or `std::atomic`s, never into a shared plain variable.

### Private scratch: parallel_for_slots

When each thread needs a buffer of its own, such as an encoder's output, a partial sum or a list of results to merge
after the loop, use `job_system::parallel_for_slots(count, grain, body)`. It runs the same ranges as `parallel_for`
and passes `body(begin, end, slot)` a slot that no other thread uses until the loop returns. Size the buffers first
with `parallel_slot_count(count, grain)`:

```cpp
std::vector<u64> partial(system.parallel_slot_count(values.size(), 64), 0);
system.parallel_for_slots(values.size(), 64, [&](usize begin, usize end, u32 slot) {
    for (usize index = begin; index < end; ++index) {
        partial[slot] += values[index];
    }
});
const u64 total = std::accumulate(partial.begin(), partial.end(), u64{0});
```

The caller always has slot 0, even when it is a worker; every other thread that runs a range gets the next slot from
1 when it first arrives, whether it is a worker of this system, a worker of another, or a thread that helps while it
waits. `parallel_slot_count` is 0 for no work and 1 when the loop runs inline. Otherwise adjacent ranges are grouped
into at most four groups per worker plus one (257 at most), so the count stays small however fine the grain. The first
group runs on the caller and is not queued. The count can exceed the number of threads in the pool, because threads
that help while they wait can take groups too. Keep the worker count unchanged between sizing and the end of the loop.

A function the body calls synchronously, such as a library callback, can read `job_system::current_parallel_slot()`
instead of taking the slot as an argument. It is 0 outside a slotted body, and a nested `parallel_for_slots` restores
the outer slot when it returns.

> [!WARNING]
> A body that waits, on a handle or a nested `parallel_for`, can run another range of the same loop on the same thread
> before it returns, with the same slot. Finish writing the slot's buffer before such a wait. After the loop returns,
> every slot's buffer may be read.

## The main thread

Some things only work on the main thread: window and input calls, GPU submission, editor state, `event_bus::publish`
and `dispatch_queued`. `conjure/core/jobs/main_thread.h` lets other threads hand work over:

```cpp
std::vector<u8> decode_texture(std::string_view path);   // your own code, any thread
void upload_to_gpu(const std::vector<u8> &pixels);       // your own code, main thread only

void stream_texture(job_system &system, std::string path) {
    // Owned copy moved into the job: the job outlives this call, so a string_view would dangle.
    static_cast<void>(system.schedule([path = std::move(path)] {
        std::vector<u8> pixels = decode_texture(path);        // heavy, off the main thread
        post_to_main_thread([pixels = std::move(pixels)] {
            upload_to_gpu(pixels);                            // runs on the next drain, on the main thread
        });
    }));
}
```

`post_to_main_thread(task)` is thread-safe and queues the task; `drain_main_thread_queue()` runs every task posted
so far, in order, and returns how many ran. Tasks posted during a drain run on the next one. The engine drains the
queue once per frame, before the first update phase; if you build your own loop (a tool, a test), call it yourself.
`main_thread_queue_size()` reports what is waiting.

`clear_main_thread_queue()` drops the queued tasks without running them and returns how many; like the drain, it is for
the main thread only. The engine calls it as it shuts down, first while the modules a task may come from are still
loaded, so a task one session left never runs in the next session the process starts, such as the project the editor
opens next. A posted task is therefore not sure to run: what it captures must be safe to destroy without the task having
run. The tasks are destroyed outside the queue's lock, so what a task holds may post from its destructor; a task posted
that way is dropped too, and the call returns once it finds the queue empty.

`discard_main_thread_tasks(selects)` drops only the queued tasks the predicate returns true for, without running them,
keeps the others in their order and returns how many it dropped. It is for a loop that goes on while the code or data of
some tasks is about to go. The engine calls it, for its own queue and this one, just before a module's shared library
closes in a running session, and drops the tasks whose code lives in that library: a task a plugin queued may be dropped
when the plugin is unloaded or reloaded, so here too what a task captures must be safe to destroy unrun. The predicate
and the destructors of the dropped tasks run on the calling thread, outside the queue's lock, so the predicate may use
the queue. It makes one pass: a task posted meanwhile, by another thread or by the destructor of a dropped task, queues
behind the tasks that stay and is not looked at, so a caller that must catch those calls again until it returns 0.

`is_main_thread()` is true on the designated main thread: the first thread that called `set_main_thread()` or
constructed a `job_system` (the engine does this at startup), or, when neither has happened yet, the first thread
to ask. `main_thread_id()` returns its id without claiming anything; `reset_main_thread()` forgets the designation
(tests, restarting the engine in-process).

> [!IMPORTANT]
> `drain_main_thread_queue()` called off the designated main thread asserts, runs nothing and leaves the tasks queued.
> `clear_main_thread_queue()` and `discard_main_thread_tasks()` there likewise assert, drop nothing and return 0. In
> a standalone tool, call `set_main_thread()` once at startup before draining.

> [!TIP]
> For a *message* rather than a *task* ("asset X finished loading"), prefer `event_bus::enqueue` so the main thread
> handles it through the normal subscriber path (C++ guide: [Time, events and random](time-and-events.md)).

## Dedicated threads

`dedicated_thread` is a named `std::jthread` for the few loops that genuinely block: file watchers, child-process
pipe readers, audio streaming. The body receives a `std::stop_token`; the destructor requests a stop and joins.
The constructor starts the thread; when the operating system refuses, `std::jthread`'s `std::system_error` ends the
process like an allocation failure (there is no `result` to check).

```cpp
bool poll_file_system_for_changes();   // your own code: returns quickly, may block briefly
void run_game();

void run_with_asset_watcher() {
    std::atomic<int> changes = 0;
    {
        dedicated_thread watcher("asset-watcher", [&changes](std::stop_token stop) {
            while (!stop.stop_requested()) {
                if (poll_file_system_for_changes()) {
                    changes.fetch_add(1);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        });
        run_game();
    }   // request_stop() + join(): the loop above sees stop_requested() and exits
}
```

`request_stop()` signals without waiting, `join()` waits without signalling, `joinable()`, `name()` and `get_id()`
describe the thread. It is move-only. A dedicated thread is neither a worker (`thread_index()` is 0) nor the main
thread, so it uses `post_to_main_thread` or `event_bus::enqueue` to report back and may schedule jobs and wait on
them like any other thread. Its waits follow the rule for threads outside the pool: they skip the `LOW` jobs they do
not wait for ([What a wait helps with](#what-a-wait-helps-with)).

Use a dedicated thread as well for one piece of work that blocks for seconds, such as a child process or a network
call. The engine's managed build starts a `dedicated_thread` per `dotnet build` for that reason: a job would hold a
worker for the whole build.

> [!WARNING]
> The body must check `stop_requested()` regularly and return when it is set; otherwise the destructor blocks
> forever. Wake-ups through a condition variable should use `std::condition_variable_any::wait(lock, stop, predicate)`
> so a stop request interrupts the wait.

## What is safe from a worker

Safe from any thread, including inside jobs: `schedule`, `wait`, `wait_until`, `wait_idle`, `parallel_for`,
`parallel_for_slots`, `stats`, `post_to_main_thread`, `main_thread_queue_size`, `is_main_thread`, `job_handle` queries,
`event_bus::enqueue`, logging, `random::default_engine()` (per thread), every function in C++ guide: [Math](math.md),
and `memory::counters` / `frame_allocator::allocate`.

Main thread only: `event::emit`, `event::subscribe`, `event_bus::publish` / `subscribe` / `dispatch_queued`,
`drain_main_thread_queue`, `clear_main_thread_queue`, `discard_main_thread_tasks`, window, input and GPU calls, and
anything a module documents as main-thread. Not synchronised at all (one thread at a time, your choice which):
`arena`, `pool_allocator`, `stopwatch`, `manual_clock`, containers.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `job_system_desc{workerCount, maxQueuedJobs, threadNamePrefix}` | Configuration |
| `result<void> job_system::start(const job_system_desc &)`, `void stop()` | Lifecycle |
| `bool is_running() const`, `u32 worker_count() const` | State |
| `job_handle schedule(std::function<void()> job, job_priority = NORMAL)` | One job |
| `job_handle schedule(std::span<const std::function<void()>>, job_priority = NORMAL)` | A batch under one handle |
| `void wait(const job_handle &)`, `void wait_idle()` | Block and help ([within two bounds](#what-a-wait-helps-with) for `wait`) |
| `bool wait_until(const job_handle &, std::chrono::steady_clock::time_point deadline)` | Block until a deadline, helping with the handle's own jobs only; `false` when the deadline came first ([Waiting until a deadline](#waiting-until-a-deadline)) |
| `void parallel_for(usize count, usize grain, const std::function<void(usize, usize)> &)` | Range split |
| `void parallel_for(usize count, const std::function<void(usize)> &)` | Per index, default grain |
| `void parallel_for_slots(usize count, usize grain, const std::function<void(usize, usize, u32)> &)` | Range split with a private slot per thread |
| `u32 parallel_slot_count(usize count, usize grain) const` | Slots `parallel_for_slots` may use; size scratch with it |
| `static u32 current_parallel_slot()` | The slot of the innermost slotted body on this thread, 0 outside one |
| `static u32 thread_index()`, `static job_system *current()` | Where am I |
| `job_system_stats stats() const` | Counters since `start()` |
| `job_handle`: `valid()`, `is_complete()`, `pending()`, `reset()`, `operator==` | Completion handle |
| `constexpr usize default_grain(usize count, u32 workerCount)`, `range_count(usize count, usize grain)` | Split arithmetic |
| `parallel_for_range(system, count, grain, body)` | Any callable `body(begin, end)` |
| `parallel_for_each(system, span, [grain,] body)` | Any callable `body(element)` |
| `bool is_main_thread()`, `void set_main_thread()`, `void reset_main_thread()`, `std::thread::id main_thread_id()` | Main-thread identity |
| `void post_to_main_thread(std::function<void()>)`, `usize drain_main_thread_queue()`, `usize clear_main_thread_queue()`, `usize discard_main_thread_tasks(const std::function<bool(const std::function<void()> &)> &selects)`, `usize main_thread_queue_size()` | Main-thread queue |
| `dedicated_thread(std::string name, std::function<void(std::stop_token)> body)` | Start a named thread |
| `void request_stop()`, `bool stop_requested() const`, `bool joinable() const`, `void join()` | Control |
| `const std::string &name() const`, `std::thread::id get_id() const` | Identity |
| `MAX_WORKER_COUNT`, `MAX_QUEUED_JOBS`, `JOB_PRIORITY_COUNT`, `JOB_HELP_DEPTH_LIMIT` | Limits |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Time, events and random](time-and-events.md) for `event_bus::enqueue` and per-thread random engines
- C++ guide: [Errors and results](errors-and-results.md) for checking the `result<void>` from `start()`
- C++ guide: [Memory](memory.md) for which allocators are thread-safe
- 🛠 Handbook: [Core module](../../core.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
