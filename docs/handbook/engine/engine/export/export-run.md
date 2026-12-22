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

<p>Goes on with <code><a href="#function-current-step-1">current_step</a>()</code> and returns. A step without a tool is done in one call, which blocks for as long as the work takes (the cook is the long one). A step that runs cmake or a dotnet command starts it and returns: the calls after that return at once while it runs (<code>POLL</code>) or wait for it to exit (<code>BLOCK</code>), and the call that sees it end goes on with the step. A call that ends a step tells the progress callback the next step&#x27;s name, or &quot;done&quot;, before it returns, so a host that draws between two calls shows a step before the call that works on it. A step or a tool that fails ends the run, and so does a tool that outlives <code>export_settings::processTimeoutSeconds</code>: it is killed, with <code>POLL</code> as with <code>BLOCK</code>. Nothing when finished. Two waits for a tool remain inside a call, with <code>POLL</code> too: step 3 asks <code>dotnet --version</code> before its first command and waits for the answer, and a tool that has exited while a process it started still holds its output open is waited for until the output closes or the timeout passes.</p>

#### `cancel` {#function-cancel}

<div class="function-declaration" id="function-cancel-1"><pre><code><span class="k">void</span> cancel();</code></pre></div>

<p>Ends the export now: the result is <code>CANCELLED</code> (core) naming the step that was next or under way. A tool that is running is killed, and the call returns once the tool and whatever holds its output are gone. The other processes it started are told to end and are not waited for, so step 3&#x27;s staging directory can still be in use when the call removes it: it then stays, with a warning. What the finished steps wrote stays, as after a failed export, and what step 2 removed of an earlier export in the folder does not come back: cancelling does not restore the game that was there. The next export into the folder removes what stayed only when the folder already held a finished export (step 2 goes by its <code>project.json</code>); in a folder that never did, those files stay, and the next export&#x27;s report warns that they ship with it. Nothing when finished.</p>

#### `current_step` {#function-current-step}

<div class="function-declaration" id="function-current-step-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view current_step() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The step the next <code><a href="#function-advance-1">advance</a>()</code> works on (<code>export_pipeline::STEP_NAMES</code>), &quot;done&quot; once finished.</p>

#### `finished` {#function-finished}

<div class="function-declaration" id="function-finished-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> finished() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True once the last step ended, a step failed or the run was cancelled: <code><a href="#function-take-result-1">take_result</a>()</code> says which.</p>

#### `take_result` {#function-take-result}

<div class="function-declaration" id="function-take-result-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="export-report.html">export_report</a>&gt; take_result();</code></pre></div>

<p>The report, or the error that ended the export. <code>INVALID_STATE</code> (core) before <code><a href="#function-finished-1">finished</a>()</code>, and for every call after the first that gave the result.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
