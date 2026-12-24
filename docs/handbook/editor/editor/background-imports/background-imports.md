---
kind: class
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [background_imports.h](../background-imports.md)

# background_imports
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/background_imports.h` |
| Source File Path | `engine/src/editor/core/background_imports.cpp` |
| C++ guides | N/A |

## Syntax

```cpp
class CONJURE_API background_imports
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> background_imports(
    <a href="../event-broadcaster/event-broadcaster.html">event_broadcaster</a> &amp;events);</code></td><td><code>events</code> outlives this: the clients hear there how far the imports are.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~background_imports();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">A_HANDFUL</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">5</span></code></td><td>An action that needs more sources than this shows its dialog. No more than this, all small, are imported at once, and nothing flashes up.</td></tr>
<tr><td>public</td><td><code class="signature">FRAME_<wbr>SECONDS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.008</span></code></td><td>How long <code>tick()</code> goes on importing in one frame, and how long while an action waits, when nothing else happens in the window. At least one batch is imported either way.</td></tr>
<tr><td>public</td><td><code class="signature">LARGE_<wbr>SOURCE_<wbr>BYTES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a>{<span class="mi">16</span>} * <span class="mi">1024</span> * <span class="mi">1024</span></code></td><td>A source of this size is named on screen for <code>NAMED_TICKS</code> frames before its import holds the window up, and an action that needs one shows its dialog.</td></tr>
<tr><td>private</td><td><code class="signature">mClock</code></td><td><code class="signature"><span class="k">const</span> <a href="../../../engine/core/clock/clock.html">core::clock</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDatabase</code></td><td><code class="signature"><a href="../../../engine/assets/asset-database/asset-database.html">assets::asset_database</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEvents</code></td><td><code class="signature"><a href="../event-broadcaster/event-broadcaster.html">event_broadcaster</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mJobs</code></td><td><code class="signature"><a href="../../../engine/core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLargeName</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNamed</code></td><td><code class="signature"><a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNamedTicks</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRefusal</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mToldPercent</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">100</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWaiting</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="background-imports-waiting-action.html">waiting_<wbr>action</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NAMED_TICKS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">2</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">QUIET_TICKS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">30</span></code></td><td>An action that has its imports and waits this many frames for what clients asked for before shows its dialog.</td></tr>
<tr><td>public</td><td><code class="signature">WAITING_<wbr>FRAME_<wbr>SECONDS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.1</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `action_needs_all` {#function-action-needs-all}

<div class="function-declaration" id="function-action-needs-all-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> action_needs_all() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while an action waits that needs every listed source.</p>

#### `attach` {#function-attach}

<div class="function-declaration" id="function-attach-1"><pre><code><span class="k">void</span> attach(
    <a href="../../../engine/assets/asset-database/asset-database.html">assets::asset_database</a> *database,
    <a href="../../../engine/core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> *jobs);</code></pre></div>

<p>Works on the list of <code>database</code> from now on, <code>null</code> for none. An action that still waits is dropped: the engine it was meant for goes.</p>

#### `cancel_wait` {#function-cancel-wait}

<div class="function-declaration" id="function-cancel-wait-1"><pre><code><span class="k">void</span> cancel_wait() <span class="k">noexcept</span>;</code></pre></div>

<p>Drops the action that waits: it does not happen. The imports go on in the background.</p>

#### `clock` {#function-clock}

<div class="function-declaration" id="function-clock-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../engine/core/clock/clock.html">core::clock</a> &amp;clock() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `has_waiting_action` {#function-has-waiting-action}

<div class="function-declaration" id="function-has-waiting-action-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_waiting_action() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while an action waits, whether or not its dialog shows.</p>

#### `large_source` {#function-large-source}

<div class="function-declaration" id="function-large-source-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;large_source() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>&quot;<code>city.fbx</code> (240 MB)&quot; while a large source is the next to be imported; empty otherwise.</p>

#### `needs_imports` {#function-needs-imports}

<div class="function-declaration" id="function-needs-imports-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> needs_imports(
    <span class="k">const</span> <a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;root) <span class="k">const</span>;</code></pre></div>

<p>True when <code>root</code> or something it is known to use is listed; for a <code>null</code> <code>root</code>, when anything is.</p>

#### `progress` {#function-progress}

<div class="function-declaration" id="function-progress-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/assets/asset-database/deferred-import-progress.html">assets::deferred_import_progress</a> progress() <span class="k">const</span>;</code></pre></div>

<p>How far the whole list is.</p>

#### `refuse_action` {#function-refuse-action}

<div class="function-declaration" id="function-refuse-action-1"><pre><code><span class="k">void</span> refuse_action(
    std::string reason);</code></pre></div>

<p>For an action that had to wait and then did not happen: why, in a sentence for the person. The window shows it as a message.</p>

#### `running` {#function-running}

<div class="function-declaration" id="function-running-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> running() <span class="k">const</span>;</code></pre></div>

<p>True while listed sources wait for their import.</p>

#### `set_clock` {#function-set-clock}

<div class="function-declaration" id="function-set-clock-1"><pre><code><span class="k">void</span> set_clock(
    <span class="k">const</span> <a href="../../../engine/core/clock/clock.html">core::clock</a> *clock) <span class="k">noexcept</span>;</code></pre></div>

<p>The clock the time in a frame is measured with, which outlives this; <code>null</code> for <code>core::default_clock()</code>.</p>

#### `shown_wait` {#function-shown-wait}

<div class="function-declaration" id="function-shown-wait-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="import-wait-status.html">import_wait_status</a>&gt; shown_wait() <span class="k">const</span>;</code></pre></div>

<p>What the dialog of the waiting action shows; nullopt while it needs none.</p>

#### `take_refusal` {#function-take-refusal}

<div class="function-declaration" id="function-take-refusal-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string take_refusal();</code></pre></div>

<p>What <code><a href="#function-refuse-action-1">refuse_action</a>()</code> said, once; empty when there is nothing to say.</p>

#### `tick` {#function-tick}

<div class="function-declaration" id="function-tick-1"><pre><code><span class="k">void</span> tick(
    <span class="k">bool</span> requestsWait);</code></pre></div>

<p>Imports the next listed sources, or those an action waits for, and carries the action out once it has them. The editor calls it every frame; it does nothing once the list is done. <code>requestsWait</code>: requests of protocol clients that go before the action wait for the whole list or have not ended yet. The action then needs the whole list too and happens in the first <code><a href="#function-tick-1">tick</a>()</code> without them.</p>

#### `wait_for` {#function-wait-for}

<div class="function-declaration" id="function-wait-for-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> wait_for(
    std::string title,
    <span class="k">const</span> <a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;root,
    std::function&lt;<span class="k">void</span>()&gt; then);</code></pre></div>

<p>Imports <code>root</code> and all it uses first, everything for a <code>null</code> <code>root</code>, and calls <code>then</code> in the <code><a href="#function-tick-1">tick</a>()</code> that finds nothing left, also when an import failed. <code>title</code> heads the dialog, which shows only for more than <code>A_HANDFUL</code> sources or a large one. False, with nothing changed, while another action waits.</p>

### Private

#### `batch_limits` {#function-batch-limits}

<div class="function-declaration" id="function-batch-limits-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/assets/asset-database/deferred-import-limits.html">assets::deferred_import_limits</a> batch_limits() <span class="k">const</span>;</code></pre></div>

#### `import_batch` {#function-import-batch}

<div class="function-declaration" id="function-import-batch-1"><pre><code><span class="k">void</span> import_batch(
    <span class="k">const</span> std::vector&lt;<a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a>&gt; &amp;batch);</code></pre></div>

#### `large_among` {#function-large-among}

<div class="function-declaration" id="function-large-among-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../engine/assets/asset-database/asset-record.html">assets::asset_record</a>&gt; large_among(
    <span class="k">const</span> std::vector&lt;<a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a>&gt; &amp;ids) <span class="k">const</span>;</code></pre></div>

<p>The record of the largest source among <code>ids</code> when it is a large one.</p>

#### `next_batch` {#function-next-batch}

<div class="function-declaration" id="function-next-batch-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a>&gt; next_batch(
    <span class="k">bool</span> requestsWait);</code></pre></div>

<p>The sources to import next. For an action that waits: among what it needs, empty when it has all of it.</p>

#### `tell_clients` {#function-tell-clients}

<div class="function-declaration" id="function-tell-clients-1"><pre><code><span class="k">void</span> tell_clients();</code></pre></div>

#### `was_named` {#function-was-named}

<div class="function-declaration" id="function-was-named-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> was_named(
    <span class="k">const</span> std::vector&lt;<a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a>&gt; &amp;batch);</code></pre></div>

<p>False while the largest source of the batch has yet to be on screen for <code>NAMED_TICKS</code> frames.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
