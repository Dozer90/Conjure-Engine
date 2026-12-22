---
kind: class
---

[Engine](../../../../engine.md) → [Core](../../../core.md) → [job_system.h](../job-system.md)

# jobs::job_system
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::core::jobs` |
| Include File Path | `engine/include/conjure/core/jobs/job_system.h` |
| Source File Path | `engine/src/core/jobs/job_system.cpp` |
| C++ guides | [Jobs and threading](../../guides/jobs.md) |

## Syntax

```cpp
class CONJURE_API job_system
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">job_system();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~job_system();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mState</code></td><td><code class="signature">std::unique_ptr&lt;<a href="../../event/event-state.html">state</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `current` {#function-current}

<div class="function-declaration" id="function-current-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="jobs-job-system.html">job_system</a> *current() <span class="k">noexcept</span>;</code></pre></div>

<p>The system whose worker the calling thread is, or <code>nullptr</code> on every other thread.</p>

#### `current_parallel_slot` {#function-current-parallel-slot}

<div class="function-declaration" id="function-current-parallel-slot-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../types.html#symbol-u32">u32</a> current_parallel_slot() <span class="k">noexcept</span>;</code></pre></div>

<p>Slot of the innermost <code>parallel_for_slots</code> body on this thread, including its synchronous callbacks. Zero outside such a body. Nested dispatch restores the enclosing slot.</p>

#### `is_running` {#function-is-running}

<div class="function-declaration" id="function-is-running-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_running() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True between a successful <code><a href="#function-start-1">start</a>()</code> and <code><a href="#function-stop-1">stop</a>()</code>.</p>

#### `parallel_for` {#function-parallel-for}

<div class="function-declaration" id="function-parallel-for-1"><pre><code><span class="k">void</span> parallel_for(
    <a href="../../types.html#symbol-usize">usize</a> count,
    <a href="../../types.html#symbol-usize">usize</a> grain,
    <span class="k">const</span> std::function&lt;<span class="k">void</span>(<a href="../../types.html#symbol-usize">usize</a> begin, <a href="../../types.html#symbol-usize">usize</a> end)&gt; &amp;body);</code></pre></div>

<p>Splits [0, count) into ranges of at most <code>grain</code> elements (a grain of 0 counts as 1), runs them on the caller, workers and any helping waiters, and returns when every range has finished. Runs the whole range inline when there are no workers or count &lt;= grain. The body is referenced, not copied, and the dispatch does not allocate once the block pool has warmed up. Nesting from inside a job or another <code>parallel_for</code> is fine. The caller waits for the ranges under the rules of <code><a href="#function-wait-1">wait</a>(handle)</code>.</p>

<div class="function-declaration" id="function-parallel-for-2"><pre><code><span class="k">void</span> parallel_for(
    <a href="../../types.html#symbol-usize">usize</a> count,
    <span class="k">const</span> std::function&lt;<span class="k">void</span>(<a href="../../types.html#symbol-usize">usize</a> index)&gt; &amp;body);</code></pre></div>

<p>Per-index variant with grain = <code>max(1, count / (workerCount * 4))</code>.</p>

#### `parallel_for_slots` {#function-parallel-for-slots}

<div class="function-declaration" id="function-parallel-for-slots-1"><pre><code><span class="k">void</span> parallel_for_slots(
    <a href="../../types.html#symbol-usize">usize</a> count,
    <a href="../../types.html#symbol-usize">usize</a> grain,
    <span class="k">const</span> std::function&lt;<span class="k">void</span>(<a href="../../types.html#symbol-usize">usize</a> begin, <a href="../../types.html#symbol-usize">usize</a> end, <a href="../../types.html#symbol-u32">u32</a> slot)&gt; &amp;body);</code></pre></div>

<p>Like <code><a href="#function-parallel-for-1">parallel_for</a>(count, grain, body)</code>, with a stable scratch slot per participating thread for this call. The caller has slot 0 even on a worker. Workers and helping waiters get consecutive slots from 1 in order of arrival. Adjacent grains can share a group. With G groups there are at most G - 1 short acquisitions of the dispatch&#x27;s slot table lock. Scratch may be read after the join. Finish using it before a reentrant wait that could run another range on this same thread.</p>

#### `parallel_slot_count` {#function-parallel-slot-count}

<div class="function-declaration" id="function-parallel-slot-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../types.html#symbol-u32">u32</a> parallel_slot_count(
    <a href="../../types.html#symbol-usize">usize</a> count,
    <a href="../../types.html#symbol-usize">usize</a> grain) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Upper bound on the number of slots needed by <code>parallel_for_slots</code> with these arguments. Zero for no work, one for inline work. Size the storage before dispatch and keep the same worker configuration through the join.</p>

#### `schedule` {#function-schedule}

<div class="function-declaration" id="function-schedule-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../job-handle/jobs-job-handle.html">job_handle</a> schedule(
    std::function&lt;<span class="k">void</span>()&gt; job,
    <a href="../job-system.html#symbol-jobs-job-priority">job_priority</a> priority = job_priority::NORMAL);</code></pre></div>

<p>Queues one job and returns its handle. An empty job asserts and yields an invalid handle. When the system is not running, has no workers or the queue is full, the job executes on the caller before this returns.</p>

<div class="function-declaration" id="function-schedule-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../job-handle/jobs-job-handle.html">job_handle</a> schedule(
    std::span&lt;<span class="k">const</span> std::function&lt;<span class="k">void</span>()&gt;&gt; jobs,
    <a href="../job-system.html#symbol-jobs-job-priority">job_priority</a> priority = job_priority::NORMAL);</code></pre></div>

<p>Queues a batch and returns one handle that completes when every job in it has run. Empty entries are skipped (asserting); an empty batch yields an invalid handle.</p>

<div class="function-declaration" id="function-schedule-3"><pre><code><span class="k">void</span> schedule(
    std::span&lt;<span class="k">const</span> std::function&lt;<span class="k">void</span>()&gt;&gt; jobs,
    <a href="../job-handle/jobs-job-fence.html">job_fence</a> &amp;fence,
    <a href="../job-system.html#symbol-jobs-job-priority">job_priority</a> priority = job_priority::NORMAL);</code></pre></div>

<p>Queues a batch that signals a caller-owned fence instead of returning a handle: the handle&#x27;s shared counter is the one heap allocation of <code><a href="#function-schedule-1">schedule</a>()</code>, so this overload allocates nothing once the block pool has warmed up, which per-frame dispatch (the ECS scheduler&#x27;s stages) relies on. The batch is added to whatever the fence already counts; <code><a href="#function-wait-1">wait</a>(fence)</code> returns when all of it has run. The fence must stay alive and in place until then. Empty entries are skipped (asserting); an empty batch leaves the fence unchanged. Inline execution follows the same rules as the handle overload.</p>

#### `start` {#function-start}

<div class="function-declaration" id="function-start-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../result/result.html">result</a>&lt;<span class="k">void</span>&gt; start(
    <span class="k">const</span> <a href="jobs-job-system-desc.html">job_system_desc</a> &amp;desc);</code></pre></div>

<p>Creates <code>desc.workerCount</code> named worker threads and returns once every one of them is running and waiting for work. The thread names are prepared on the calling thread, so a worker allocates nothing from the moment <code><a href="#function-start-1">start</a>()</code> returns: an allocation gate opened right after <code><a href="#function-start-1">start</a>()</code> is never charged a worker&#x27;s start-up. Fails with <code>INVALID_STATE</code> when already running and with <code>INVALID_ARGUMENT</code> for a queue capacity of zero or above <code>MAX_QUEUED_JOBS</code>, a worker count above <code>MAX_WORKER_COUNT</code> or a <code>null</code>/empty thread name prefix. Statistics are reset. Resource exhaustion is not one of the reported failures: if the operating system refuses to create a worker thread, the <code>std::system_error</code> that <code>std::thread</code> throws is not caught (engine code never catches) and ends the process like an allocation failure.</p>

#### `stats` {#function-stats}

<div class="function-declaration" id="function-stats-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="jobs-job-system-stats.html">job_system_stats</a> stats() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Snapshot of the counters accumulated since <code><a href="#function-start-1">start</a>()</code>. Sums one per-thread slot per worker plus one for every other thread (a few hundred bytes of loads), so reading it every frame is fine.</p>

#### `stop` {#function-stop}

<div class="function-declaration" id="function-stop-1"><pre><code><span class="k">void</span> stop();</code></pre></div>

<p>Stops accepting jobs from non-worker threads, lets the workers finish everything that is queued, then joins them. Safe to call twice and from the destructor. Must not be called from one of the system&#x27;s own workers.</p>

#### `thread_index` {#function-thread-index}

<div class="function-declaration" id="function-thread-index-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../types.html#symbol-u32">u32</a> thread_index() <span class="k">noexcept</span>;</code></pre></div>

<p>0 on the main thread and on any thread that is not a job system worker; 1..N on the workers of the system that owns them. A worker helping another pool keeps its own pool&#x27;s index, so use <code>parallel_for_slots</code> for private scratch.</p>

#### `wait` {#function-wait}

<div class="function-declaration" id="function-wait-1"><pre><code><span class="k">void</span> wait(
    <span class="k">const</span> <a href="../job-handle/jobs-job-handle.html">job_handle</a> &amp;handle);</code></pre></div>

<p>Blocks until the handle is complete. While waiting the caller executes queued jobs, so this is safe from inside a job and from a worker. A thread outside the pool skips the <code>LOW</code> jobs of other handles (<code><a href="../job-system.html#symbol-jobs-job-priority">job_priority</a></code>), and a thread already <code>JOB_HELP_DEPTH_LIMIT</code> helped jobs deep runs only this handle&#x27;s queued jobs. Neither rule skips this handle&#x27;s own queued jobs. Returns immediately for an invalid or complete handle.</p>

<div class="function-declaration" id="function-wait-2"><pre><code><span class="k">void</span> wait(
    <span class="k">const</span> <a href="../job-handle/jobs-job-fence.html">job_fence</a> &amp;fence);</code></pre></div>

<p>Blocks until every job scheduled on the fence has run, helping with queued jobs meanwhile under the rules of <code><a href="#function-wait-1">wait</a>(handle)</code>. Returns immediately for a complete fence.</p>

#### `wait_idle` {#function-wait-idle}

<div class="function-declaration" id="function-wait-idle-1"><pre><code><span class="k">void</span> wait_idle();</code></pre></div>

<p>Blocks until no job is queued or running, helping with queued jobs of every priority meanwhile (<code>LOW</code> included, on any thread, and with no depth limit: it waits for all of them). From inside a job it cannot wait for the jobs the calling thread is itself executing, nor for jobs that are themselves blocked in <code><a href="#function-wait-idle-1">wait_idle</a>()</code> (two such jobs would wait for each other forever); it returns once every other job has finished. Only a call made outside every job therefore guarantees that the system is completely idle when it returns.</p>

#### `wait_until` {#function-wait-until}

<div class="function-declaration" id="function-wait-until-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> wait_until(
    <span class="k">const</span> <a href="../job-handle/jobs-job-handle.html">job_handle</a> &amp;handle,
    std::chrono::steady_clock::time_point deadline);</code></pre></div>

<p>Waits for the handle until <code>deadline</code>. Returns <code>true</code> once the handle is complete and <code>false</code> when the deadline passed first. The deadline is read before each job is taken, so a call whose deadline has already passed takes no job. While it waits, the caller takes only this handle&#x27;s own queued jobs (from every lane, <code>LOW</code> included) and no other job, so it can overrun the deadline only by the handle&#x27;s own work. That work includes whatever a job of the handle waits for: a job that itself calls <code><a href="#function-wait-1">wait</a>()</code>, <code><a href="#function-wait-idle-1">wait_idle</a>()</code> or <code><a href="#function-parallel-for-1">parallel_for</a>()</code> helps there under that call&#x27;s own rules, so unrelated jobs can then run inside this call. When none of the handle&#x27;s jobs is queued (other threads are running them), the caller sleeps until the handle completes or the deadline passes. Safe from any thread, including a worker and a job. A job of the handle that the calling thread runs inside the call may reset or overwrite the handle object; no other thread may write it during the call, and the caller cannot choose which thread takes a job. Returns <code>true</code> at once for an invalid or complete handle, whatever the deadline. Pass <code>now()</code> plus a duration: a deadline the clock&#x27;s representation cannot hold is the caller&#x27;s error.</p>

#### `worker_count` {#function-worker-count}

<div class="function-declaration" id="function-worker-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../types.html#symbol-u32">u32</a> worker_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Number of worker threads, 0 when everything runs inline (not started or started with <code>workerCount</code> 0).</p>

### Private

#### `parallel_for_impl` {#function-parallel-for-impl}

<div class="function-declaration" id="function-parallel-for-impl-1"><pre><code><span class="k">void</span> parallel_for_impl(
    <a href="../../types.html#symbol-usize">usize</a> count,
    <a href="../../types.html#symbol-usize">usize</a> grain,
    <a href="../job-system.html#symbol-jobs-detail-range-invoke-fn">detail::range_invoke_fn</a> invoke,
    <span class="k">const</span> <span class="k">void</span> *context);</code></pre></div>

## Implementation Notes

<!-- doc-content:notes:start -->
`wait()` reads two things once on entry: whether the calling thread is one of this system's workers, and the
thread's helped-job depth. A thread outside the pool takes no `LOW` job that belongs to another counter, and a
thread already `JOB_HELP_DEPTH_LIMIT` helped jobs deep takes only its own counter's queued jobs, newest first. A
waiter that finds nothing it may run sleeps until the next push changes the system's push generation, not until
the queue is non-empty, so it stays off the queue lock while the queue holds only jobs it must not take.
`wait_idle()` and `stop()` keep running every queued job. The search, the removal from the middle of a lane and
the cost are described in
[what a waiting thread helps with](../job-system.md#what-a-waiting-thread-helps-with).
<!-- doc-content:notes:end -->
