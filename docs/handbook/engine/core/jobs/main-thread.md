---
kind: header
---

[Engine](../../../engine.md) → [Core](../../core.md)

# main_thread.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/core/jobs/main_thread.h` |
| C++ guides | [Jobs and threading](../guides/jobs.md) |

<p>The main thread and its task queue. Worker threads and dedicated threads post work that must run on the main thread (window, GPU submission, editor state); the engine drains the queue once per frame before <code>FRAME_BEGIN</code> and drops what is still queued when it shuts down.</p>

## Functions

### Public

#### `jobs::clear_main_thread_queue` {#function-jobs-clear-main-thread-queue}

<div class="function-declaration" id="function-jobs-clear-main-thread-queue-1"><pre><code><span class="na">CONJURE_API</span> <a href="../types.html#symbol-usize">usize</a> clear_main_thread_queue();</code></pre></div>

<p>Drops the queued tasks without running them and returns how many were dropped. For the owner of the main loop when that loop ends: the engine calls it while it shuts down, so a task one session left is not run by the next session started in the same process. The tasks are destroyed on the calling thread, outside the queue&#x27;s lock, so what a task holds may use the queue from its destructor; a task posted that way is dropped too, and the call returns once it finds the queue empty. Called off the designated main thread (or before one is designated) it asserts, drops nothing and returns 0.</p>

#### `jobs::discard_main_thread_tasks` {#function-jobs-discard-main-thread-tasks}

<div class="function-declaration" id="function-jobs-discard-main-thread-tasks-1"><pre><code><span class="na">CONJURE_API</span> <a href="../types.html#symbol-usize">usize</a> discard_main_thread_tasks(<span class="k">const</span> std::function&lt;<span class="k">bool</span>(<span class="k">const</span> std::function&lt;<span class="k">void</span>()&gt; &amp;task)&gt; &amp;selects);</code></pre></div>

<p>Drops, without running them, the queued tasks <code>selects</code> returns <code>true</code> for, and returns how many. The others stay queued in their order. For the owner of the main loop when the code or data of some tasks is about to go while the loop goes on: the engine calls it before a module&#x27;s library closes. <code>selects</code> and the destructors of the dropped tasks run on the calling thread, outside the queue&#x27;s lock. A task posted meanwhile, by another thread or by one of those destructors, queues behind the tasks that stay and is not looked at, so a caller that must catch those calls again until it gets 0. Called off the designated main thread (or before one is designated) it asserts, drops nothing and returns 0.</p>

#### `jobs::drain_main_thread_queue` {#function-jobs-drain-main-thread-queue}

<div class="function-declaration" id="function-jobs-drain-main-thread-queue-1"><pre><code><span class="na">CONJURE_API</span> <a href="../types.html#symbol-usize">usize</a> drain_main_thread_queue();</code></pre></div>

<p>Runs every task queued so far, once, in posting order, and returns how many ran. Tasks posted while draining run on the next drain. Called off the designated main thread (or before one is designated) it asserts, runs nothing, leaves the tasks queued and returns 0; it never claims the main-thread designation for the caller.</p>

#### `jobs::is_main_thread` {#function-jobs-is-main-thread}

<div class="function-declaration" id="function-jobs-is-main-thread-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_main_thread() <span class="k">noexcept</span>;</code></pre></div>

<p>True on the main thread: the thread that first called <code>set_main_thread()</code> or constructed the first <code><a href="job-system/jobs-job-system.html">job_system</a></code>. When neither has happened, the first thread to ask becomes the main thread.</p>

#### `jobs::main_thread_id` {#function-jobs-main-thread-id}

<div class="function-declaration" id="function-jobs-main-thread-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::thread::id main_thread_id() <span class="k">noexcept</span>;</code></pre></div>

<p>Identifier of the designated main thread, or a default-constructed id when none is set. Does not claim the calling thread.</p>

#### `jobs::main_thread_queue_size` {#function-jobs-main-thread-queue-size}

<div class="function-declaration" id="function-jobs-main-thread-queue-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../types.html#symbol-usize">usize</a> main_thread_queue_size();</code></pre></div>

<p>Number of tasks waiting for the next drain.</p>

#### `jobs::post_to_main_thread` {#function-jobs-post-to-main-thread}

<div class="function-declaration" id="function-jobs-post-to-main-thread-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> post_to_main_thread(std::function&lt;<span class="k">void</span>()&gt; task);</code></pre></div>

<p>Queues a task for the next <code>drain_main_thread_queue()</code>. Thread-safe. Empty tasks assert and are dropped. A queued task is not sure to run: <code>clear_main_thread_queue()</code> drops it, as the engine does when it shuts down, so what a task holds must be safe to destroy unrun.</p>

#### `jobs::reset_main_thread` {#function-jobs-reset-main-thread}

<div class="function-declaration" id="function-jobs-reset-main-thread-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> reset_main_thread() <span class="k">noexcept</span>;</code></pre></div>

<p>Forgets the designation so the next <code>set_main_thread()</code> / <code>is_main_thread()</code> claims it again. Intended for tests and for restarting the engine inside one process.</p>

#### `jobs::set_main_thread` {#function-jobs-set-main-thread}

<div class="function-declaration" id="function-jobs-set-main-thread-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> set_main_thread() <span class="k">noexcept</span>;</code></pre></div>

<p>Designates the calling thread as the main thread. The engine calls this at startup; tests call it before using the main-thread queue.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="classes"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="drain_main_thread_queue"></a>
<a id="extension-points"></a>
<a id="internals-and-algorithms"></a>
<a id="is_main_thread"></a>
<a id="jobsdrain_main_thread_queue"></a>
<a id="jobsis_main_thread"></a>
<a id="jobsmain_thread_id"></a>
<a id="jobsmain_thread_queue_size"></a>
<a id="jobspost_to_main_thread"></a>
<a id="jobsreset_main_thread"></a>
<a id="jobsset_main_thread"></a>
<a id="main_thread_id"></a>
<a id="main_thread_queue_size"></a>
<a id="post_to_main_thread"></a>
<a id="reset_main_thread"></a>
<a id="set_main_thread"></a>
<a id="structs"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
