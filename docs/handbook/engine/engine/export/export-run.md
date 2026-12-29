---
kind: class
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [export.h](../export.md)

# export_run
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/export.h` |
| Source File Path | N/A |
| C++ guides | [Export and diagnostics](../guides/export-and-diagnostics.md), [Engine: the application and the frame](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API export_run
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> export_run(
    std::unique_ptr&lt;<a href="../../core/event/event-state.html">state</a>&gt; initial);</code></td><td>For <code>export_pipeline::begin()</code> only: nothing else can build a state. <code>initial</code> is not <code>null</code>.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~export_run();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mState</code></td><td><code class="signature">std::unique_ptr&lt;<a href="../../core/event/event-state.html">state</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `advance` {#function-advance}

<div class="function-declaration" id="function-advance-1"><pre><code><span class="k">void</span> advance(
    <a href="../export.html#symbol-export-wait">export_wait</a> wait);</code></pre></div>

<p>Goes on with <code><a href="#function-current-step-1">current_step</a>()</code> and returns. A step without a tool is done in one call, which blocks for as long as the work takes (the cook is the long one). A step that runs cmake or a dotnet command starts it and returns: the calls after that return at once while it runs (<code>POLL</code>) or wait for it to exit (<code>BLOCK</code>), and the call that sees it end goes on with the step. A call that ends a step tells the progress callback the next step&#x27;s name, or &quot;done&quot;, before it returns, so a host that draws between two calls shows a step before the call that works on it. A step or a tool that fails ends the run, and so does a tool that outlives <code>export_settings::processTimeoutSeconds</code>: it is killed, with <code>POLL</code> as with <code>BLOCK</code>. Nothing when finished. Two waits for a tool remain inside a call, with <code>POLL</code> too: step 3 asks <code>dotnet --version</code> before its first command and waits for the answer, and a tool that has exited while a process it started still holds its output open is waited for until the output closes or the timeout passes. Step 6 ends by moving the export into its folder. While a program uses a file it would replace, a call with <code>POLL</code> moves nothing and returns, <code><a href="#function-waiting-for-1">waiting_for</a>()</code> says why, and a later call goes on once the file is free; the finished export is kept meanwhile. With <code>BLOCK</code> a file that is still in use after about two seconds is <code>EXPORT_FAILED</code> naming <code>write_project</code>.</p>

#### `advance_frame` {#function-advance-frame}

<div class="function-declaration" id="function-advance-frame-1"><pre><code><span class="k">void</span> advance_frame(
    <a href="../export.html#symbol-export-wait">export_wait</a> wait,
    <span class="k">const</span> std::function&lt;<span class="k">bool</span>()&gt; &amp;more);</code></pre></div>

<p>Like advance, but captures assets for a windowed cook, polls its worker, and returns between main-thread operations when <code>more()</code> says this frame&#x27;s budget is spent. Use throughout a run.</p>

#### `cancel` {#function-cancel}

<div class="function-declaration" id="function-cancel-1"><pre><code><span class="k">void</span> cancel();</code></pre></div>

<p>Ends the export now: the result is <code>CANCELLED</code> (core) naming the step that was next or under way. A tool that is running is killed, and the call returns once the tool and whatever holds its output are gone. The other processes it started are told to end and are not waited for, so step 3&#x27;s staging directory can still be in use when the call removes it: it then stays, with a warning. What the finished steps wrote is removed, and the output directory is as it was before the export, an earlier export in it included. Nothing when finished.</p>

#### `cancel_frame` {#function-cancel-frame}

<div class="function-declaration" id="function-cancel-frame-1"><pre><code><span class="k">void</span> cancel_frame();</code></pre></div>

<p>Signals a worker to stop. Call once per frame until <code><a href="#function-finished-1">finished</a>()</code> so even an indivisible import or a slow write does not stall the window. Destruction still drains synchronously.</p>

#### `current_step` {#function-current-step}

<div class="function-declaration" id="function-current-step-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view current_step() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The next step, &quot;<code>check_startup</code>&quot; during the optional check in step 6, or &quot;done&quot; once finished.</p>

#### `finished` {#function-finished}

<div class="function-declaration" id="function-finished-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> finished() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True once the last step ended, a step failed or the run was cancelled: <code><a href="#function-take-result-1">take_result</a>()</code> says which.</p>

#### `piece` {#function-piece}

<div class="function-declaration" id="function-piece-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="export-piece.html">export_piece</a> piece() <span class="k">const</span>;</code></pre></div>

#### `startup_check` {#function-startup-check}

<div class="function-declaration" id="function-startup-check-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="export-startup-check.html">export_startup_check</a> &amp;startup_check() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The result of the startup check, available even after <code><a href="#function-take-result-1">take_result</a>()</code> reports an error.</p>

#### `take_result` {#function-take-result}

<div class="function-declaration" id="function-take-result-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="export-report.html">export_report</a>&gt; take_result();</code></pre></div>

<p>The report, or the error that ended the export. <code>INVALID_STATE</code> (core) before <code><a href="#function-finished-1">finished</a>()</code>, and for every call after the first that gave the result.</p>

#### `waiting_for` {#function-waiting-for}

<div class="function-declaration" id="function-waiting-for-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view waiting_for() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the export waits for the person to do, as a sentence that names the file and the folder; empty while it waits for nothing. Valid until the next call of <code><a href="#function-advance-1">advance</a>()</code> or <code><a href="#function-cancel-1">cancel</a>()</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
