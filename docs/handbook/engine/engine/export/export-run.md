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

<p>Does the work of <code><a href="#function-current-step-1">current_step</a>()</code> and returns: the step&#x27;s whole work, blocking for as long as it takes. Before it returns it tells the progress callback the next step&#x27;s name, or &quot;done&quot;, so a host that draws between two calls shows a step before the call that works on it. A step that fails ends the run. Nothing when finished.</p>

#### `cancel` {#function-cancel}

<div class="function-declaration" id="function-cancel-1"><pre><code><span class="k">void</span> cancel();</code></pre></div>

<p>Ends the export now: the result is <code>CANCELLED</code> (core) naming the step that was next. What the finished steps wrote stays, as after a failed export, so the next export into the folder clears it. Nothing when finished.</p>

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
