---
kind: header
---

[Engine](../../../engine.md) → [Core](../../core.md)

# job_system.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/core/jobs/job_system.h` |
| C++ guides | [Jobs and threading](../guides/jobs.md) |

<p>Declarations for <code><a href="job-system/jobs-job-system.html">job_system</a>.h</code>.</p>

## Structs

| File | Description |
|---|---|
| [`jobs::job_system_desc`](job-system/jobs-job-system-desc.md) | Configuration passed to <code>job_system::start()</code>. |
| [`jobs::job_system_stats`](job-system/jobs-job-system-stats.md) | Counters accumulated since the last <code>start()</code>. Reads are approximate while jobs are running. stolen + helped + <code>inlineExecutions</code> == executed holds only while no worker executes a job it queued itself: such a job is neither stolen nor helped and is counted in executed alone. |

## Classes

| File | Description |
|---|---|
| [`jobs::job_system`](job-system/jobs-job-system.md) | Thread pool with a shared, priority-laned job queue. Jobs are <code>std::function</code> objects; a system started with zero workers (or one that is not running) executes everything inline on the calling thread, which keeps every caller deterministic and headless-testable. <code>wait()</code> executes queued jobs on the waiting thread, so waiting from inside a job never deadlocks; it takes no <code>LOW</code> job it does not wait for on a thread outside the pool and, past <code>JOB_HELP_DEPTH_LIMIT</code> nested helped jobs, only the jobs it waits for; <code>wait_until()</code> takes only the jobs it waits for. Not copyable or movable: workers hold the address of the system. |

## Enumerations

### `jobs::job_priority` {#symbol-jobs-job-priority}

```cpp
enum class job_priority : u8 {
    HIGH = 0,
    NORMAL,
    LOW
};
```

Scheduling lane. Workers always take the highest priority job available. <code>LOW</code> is for long or blocking work that must never stall a frame: a thread outside the pool (the main thread, a dedicated thread, a worker of another system) never runs a <code>LOW</code> job it does not wait for while it waits in <code>wait()</code> or <code>parallel_for()</code>, so it cannot be caught in an unrelated one; it still runs the queued <code>LOW</code> jobs of the handle or fence it waits for. The workers, <code>wait_idle()</code> and <code>stop()</code> run every <code>LOW</code> job, so none is starved. Work that blocks for seconds (a process, a network call) belongs on a <code><a href="dedicated-thread/jobs-dedicated-thread.html">dedicated_thread</a></code>, not on a worker.

## Type Aliases

### `jobs::detail::range_invoke_fn` {#symbol-jobs-detail-range-invoke-fn}

```cpp
using range_invoke_fn = void (*)(const void *context, usize begin, usize end);
```

Executes one <code>parallel_for</code> range against an opaque body. Lets both <code>parallel_for</code> overloads share one allocation-free dispatch path.

## Forward Declarations

### `jobs::job_system::state` {#symbol-jobs-job-system-state}

```cpp
class state;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-jobs::JOB_HELP_DEPTH_LIMIT"></a><code>jobs::JOB_HELP_DEPTH_LIMIT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">16</span></code> | How deep a thread nests jobs it runs while it waits before its waits stop taking unrelated work. A <code>wait()</code> entered with this many helped jobs already on the calling thread&#x27;s stack runs only the queued jobs of the handle or fence it waits for, newest first and from every lane, so helping can never nest without bound. Neither this bound nor the <code>LOW</code> rule ever keeps a waiter from the queued jobs it waits for, so every queued job has a thread that may run it: the one waiting for it, or a free worker. A helped job therefore sits at most this deep plus the nesting the program itself builds (a job waiting for a child that waits for its own child), which <code>job_system_stats::maxHelpDepth</code> reports. |
| <a id="variable-jobs::JOB_PRIORITY_COUNT"></a><code>jobs::JOB_PRIORITY_COUNT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../types.html#symbol-usize">usize</a></code> | <code class="signature"><span class="mi">3</span></code> | Number of priority lanes. |
| <a id="variable-jobs::MAX_QUEUED_JOBS"></a><code>jobs::MAX_QUEUED_JOBS</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../types.html#symbol-usize">usize</a></code> | <code class="signature"><a href="../types.html#symbol-usize">usize</a>{<span class="mi">1</span>} &lt;&lt; <span class="mi">20</span></code> | Upper bound accepted for <code>job_system_desc::maxQueuedJobs</code>. <code>start()</code> reserves one pointer per slot in each priority lane (24 bytes per unit), so the bound keeps a stray value from exhausting memory. |
| <a id="variable-jobs::MAX_WORKER_COUNT"></a><code>jobs::MAX_WORKER_COUNT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">256</span></code> | Upper bound accepted for <code>job_system_desc::workerCount</code>. |

## Implementation Notes

<!-- doc-content:notes:start -->
### What a waiting thread helps with

`wait()`, and so the caller loop of `parallel_for` that ends in it, bounds the queued jobs it runs while it waits.
`wait_idle()` and the drain in `stop()` run every queued job, `LOW` included, because they wait for all of them.

- **Threads outside the pool skip unrelated `LOW` jobs.** `state::wait` takes from the `LOW` lane freely only when
  the waiting thread is one of this system's workers (`sCurrentSystem == mOwner`). Any other thread (the main
  thread, a `dedicated_thread`, a worker of another system) pops from `HIGH` and `NORMAL`, and once both are empty
  searches `LOW` for the jobs of the counter it waits for. A frame's stage fence therefore never runs an unrelated
  long `LOW` job inside the frame, and the workers still take every `LOW` job.
- **Helping depth.** A thread-local `sHelpDepth` counts the helped jobs on the thread's stack across every
  system: `execute()` raises it around each helped job and folds it into the thread's `maxHelpDepth` slot. One
  `wait()` reads it once, because it is back at its entry value whenever a helped job returns. At
  `JOB_HELP_DEPTH_LIMIT` or deeper the wait takes only the queued jobs of its own counter (`pop_awaited_locked`),
  searched newest first from the lane tails, highest lane first and `LOW` included: a waiter normally queued its
  children just before it waited, so they sit at the tail. `take_locked` removes such a job from the middle of its
  ring by moving the jobs behind it up one place, so the lane keeps its order. Without the bound, waits that took
  the next unrelated job at the queue head nested without limit, thousands of frames deep for 8,000
  schedule-and-wait jobs.
- **Every queued job keeps a thread that may run it.** Neither bound keeps a waiter from the queued jobs of its own
  counter, in any lane, so each queued job can be run by the thread waiting for it or by a free worker, and no wait
  depends on another thread being free. A worker past the limit waiting on job `J`, and a main thread that took
  `J` and waits on `J`'s `LOW` child, would otherwise both be barred from the child.
- **The push-generation sleep.** The queue can now hold jobs a given waiter must not take, so a non-empty queue no
  longer means there is work for it. `commit_enqueue_locked` bumps the atomic `mPushGeneration` as its last step,
  after the job is in its lane. A waiter reads the generation before each search, and after a search that found
  nothing it does not search again until the generation changes, since popping never makes a job eligible. It then
  spins the idle window and blocks on the completion monitor until its counter reaches zero or the generation
  changes; `notify_pushed` wakes blocked waiters on every push. A waiter that may take none of the queued jobs
  therefore stays off the queue lock.
- **Cost.** The search for a waiter's own jobs is linear in the lane length under the queue lock, and a waiter that
  keeps finding nothing repeats it after every push. It runs only past the depth limit, or on a thread outside the
  pool once the lanes above `LOW` are empty, so the lanes it scans are normally short.
<!-- doc-content:notes:end -->

<!-- doc-content:tests:start -->
`tests/core/jobs/test_job_system.cpp` checks both bounds through `job_system_stats::maxHelpDepth`. 8,000
schedule-and-wait jobs and a nested `parallel_for` finish no deeper than `JOB_HELP_DEPTH_LIMIT + 1`, with 0 and 8
workers. With the only worker held in a gate, 48 parents helped by the main thread reach exactly
`JOB_HELP_DEPTH_LIMIT + 1`, because the parent at the limit runs only its own leaf. With the worker held, a wait
outside the pool leaves an unrelated `LOW` job queued but runs the `LOW` job it waits for, and `wait_idle()` runs
`LOW` jobs there; a worker waiting inside a `LOW` job runs its `LOW` child. A chain of `LOW` jobs that puts the
only worker at the limit checks that the main thread still runs the `LOW` child it waits for, the case that would
deadlock if either bound could keep a waiter from its own jobs.
<!-- doc-content:tests:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="functions"></a>
<a id="internals-and-algorithms"></a>
<a id="job_priority"></a>
<a id="job_priority_count"></a>
<a id="job_priorityhigh"></a>
<a id="job_prioritylow"></a>
<a id="job_prioritynormal"></a>
<a id="job_system"></a>
<a id="job_system_desc"></a>
<a id="job_system_descmaxqueuedjobs"></a>
<a id="job_system_descthreadnameprefix"></a>
<a id="job_system_descworkercount"></a>
<a id="job_system_stats"></a>
<a id="job_system_statsexecuted"></a>
<a id="job_system_statshelped"></a>
<a id="job_system_statsinlineexecutions"></a>
<a id="job_system_statsmaxqueuedepth"></a>
<a id="job_system_statspoolcapacity"></a>
<a id="job_system_statspoolgrowths"></a>
<a id="job_system_statsqueuednow"></a>
<a id="job_system_statsqueuefullfallbacks"></a>
<a id="job_system_statsscheduled"></a>
<a id="job_system_statsstolen"></a>
<a id="job_systemcurrent"></a>
<a id="job_systemis_running"></a>
<a id="job_systemjob_system"></a>
<a id="job_systemjob_system_1"></a>
<a id="job_systemmstate"></a>
<a id="job_systemoperator"></a>
<a id="job_systemparallel_for"></a>
<a id="job_systemparallel_for_impl"></a>
<a id="job_systemschedule"></a>
<a id="job_systemstart"></a>
<a id="job_systemstate"></a>
<a id="job_systemstats"></a>
<a id="job_systemstop"></a>
<a id="job_systemthread_index"></a>
<a id="job_systemwait"></a>
<a id="job_systemwait_idle"></a>
<a id="job_systemworker_count"></a>
<a id="jobsdetailrange_invoke_fn"></a>
<a id="jobsjob_priority"></a>
<a id="jobsjob_priority_count"></a>
<a id="jobsjob_priorityhigh"></a>
<a id="jobsjob_prioritylow"></a>
<a id="jobsjob_prioritynormal"></a>
<a id="jobsjob_system"></a>
<a id="jobsjob_system_desc"></a>
<a id="jobsjob_system_descmaxqueuedjobs"></a>
<a id="jobsjob_system_descthreadnameprefix"></a>
<a id="jobsjob_system_descworkercount"></a>
<a id="jobsjob_system_stats"></a>
<a id="jobsjob_system_statsexecuted"></a>
<a id="jobsjob_system_statshelped"></a>
<a id="jobsjob_system_statsinlineexecutions"></a>
<a id="jobsjob_system_statsmaxqueuedepth"></a>
<a id="jobsjob_system_statspoolcapacity"></a>
<a id="jobsjob_system_statspoolgrowths"></a>
<a id="jobsjob_system_statsqueuednow"></a>
<a id="jobsjob_system_statsqueuefullfallbacks"></a>
<a id="jobsjob_system_statsscheduled"></a>
<a id="jobsjob_system_statsstolen"></a>
<a id="jobsjob_systemcurrent"></a>
<a id="jobsjob_systemis_running"></a>
<a id="jobsjob_systemjob_system"></a>
<a id="jobsjob_systemjob_system_1"></a>
<a id="jobsjob_systemmstate"></a>
<a id="jobsjob_systemoperator"></a>
<a id="jobsjob_systemparallel_for"></a>
<a id="jobsjob_systemparallel_for_impl"></a>
<a id="jobsjob_systemschedule"></a>
<a id="jobsjob_systemstart"></a>
<a id="jobsjob_systemstate"></a>
<a id="jobsjob_systemstats"></a>
<a id="jobsjob_systemstop"></a>
<a id="jobsjob_systemthread_index"></a>
<a id="jobsjob_systemwait"></a>
<a id="jobsjob_systemwait_idle"></a>
<a id="jobsjob_systemworker_count"></a>
<a id="jobsmax_queued_jobs"></a>
<a id="jobsmax_worker_count"></a>
<a id="max_queued_jobs"></a>
<a id="max_worker_count"></a>
<a id="other-declarations"></a>
<a id="range_invoke_fn"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
