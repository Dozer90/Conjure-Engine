---
kind: class
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [asset_manager.h](../asset-manager.md)

# asset_manager
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/asset_manager.h` |
| Source File Path | `engine/src/assets/asset_manager.cpp` |
| C++ guides | [Cooking, caches and packs](../guides/cooking-and-packs.md), [Database, importers and hot reload](../guides/database-and-import.md), [Assets](../guides/index.md), [Referencing and loading assets](../guides/referencing-and-loading.md) |

## Syntax

```cpp
class CONJURE_API asset_manager
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> asset_manager(
    <a href="asset-manager-desc.html">asset_manager_desc</a> desc);</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~asset_manager();</code></td><td>Releases internal handles, destroys payloads and asserts that no external strong reference is left (logs and continues in Distribution).</td></tr>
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

#### `add_component_release_listener` {#function-add-component-release-listener}

<div class="function-declaration" id="function-add-component-release-listener-1"><pre><code><span class="k">void</span> add_component_release_listener(
    <a href="../asset-manager.html#symbol-component-release-listener">component_release_listener</a> listener);</code></pre></div>

<p>Main thread. Registers a callback that <code>release_component_values</code> runs after the loaders, with the same ids and reason and with the binary still mapped: for a holder outside the manager that shares decoded component values with a payload and has to let go of them too (an open scene keeps the prefab versions its copies were joined with). The callback answers whether it still listens: one that answers <code>false</code> is dropped, so a holder that may end before the manager needs no call to take its callback back. It must not call into the manager.</p>

#### `add_source` {#function-add-source}

<div class="function-declaration" id="function-add-source-1"><pre><code><span class="k">void</span> add_source(
    std::unique_ptr&lt;<a href="../asset-source/asset-source.html">asset_source</a>&gt; source);</code></pre></div>

<p>Adds a secondary source searched after the primary (plugin packs).</p>

#### `begin_frame` {#function-begin-frame}

<div class="function-declaration" id="function-begin-frame-1"><pre><code><span class="k">void</span> begin_frame(
    <a href="../../core/types.html#symbol-u64">u64</a> frameIndex);</code></pre></div>

#### `bind` {#function-bind}

<div class="function-declaration" id="function-bind-1"><pre><code><span class="k">template</span> &lt;<a href="../asset-types.html#symbol-declared-asset-type">declared_asset_type</a> AssetType&gt; [[<span class="na">nodiscard</span>]] <a href="../asset-ref/asset-ref.html">asset_ref</a>&lt;AssetType&gt; bind(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

<p>Finds or creates the slot and binds a typed reference. When the slot&#x27;s type is not yet known it is taken from the source, else provisionally from AssetType. A conflicting first blob fails with <code>TYPE_MISMATCH</code>. Binding against a different recorded type logs an ERROR once per uuid and yields an unbound reference.</p>

#### `bind_slot` {#function-bind-slot}

<div class="function-declaration" id="function-bind-slot-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../asset-slot/asset-slot.html">asset_slot</a> *bind_slot(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

<p>Untyped bind for the scene bind pass. Null for the <code>null</code> uuid.</p>

#### `blocking_deadline` {#function-blocking-deadline}

<div class="function-declaration" id="function-blocking-deadline-1"><pre><code>[[<span class="na">nodiscard</span>]] std::chrono::steady_clock::time_point blocking_deadline() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A deadline shared across a batch of related requests, using this manager&#x27;s <code>blockingTimeoutSeconds</code>.</p>

#### `cancel_load` {#function-cancel-load}

<div class="function-declaration" id="function-cancel-load-1"><pre><code><span class="k">bool</span> cancel_load(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

<p>Main thread. Gives up a first load that nothing waits for any more, for a caller about to discard the asset (the editor removing a prefab file it just wrote), so the load neither publishes the asset nor reports the source losing it. A <code>QUEUED</code> slot, or one in <code>FINALISING</code> waiting for its dependencies, returns to <code>UNLOADED</code> at once. A <code>LOADING</code> slot stays <code>LOADING</code> until the manager next drains its running job (<code><a href="#function-update-1">update</a>()</code>, <code><a href="#function-flush-1">flush</a>()</code>, <code><a href="#function-shutdown-1">shutdown</a>()</code>, or a <code><a href="#function-load-blocking-1">load_blocking</a>()</code> that waits for a job); the job&#x27;s result is then dropped unread and the slot returns to <code>UNLOADED</code>, unless <code><a href="#function-load-1">load</a>()</code>, <code><a href="#function-load-batch-1">load_batch</a>()</code> or <code><a href="#function-load-blocking-1">load_blocking</a>()</code> asked for the asset again in between, which keeps the result. Dependencies the stage already queued are not cancelled: they load on, and <code><a href="#function-collect-1">collect</a>()</code> unloads them once nothing holds them. No event is fired for the given-up load. Returns <code>true</code> when the load was given up; <code>false</code>, changing nothing, while any <code><a href="../asset-ref/asset-handle.html">asset_handle</a></code> on the slot exists (a caller&#x27;s or a dependent&#x27;s), for a pinned slot (<code><a href="#function-pin-1">pin</a>()</code> asked for it to stay resident), for a slot that is not in a first load (<code>UNLOADED</code>, <code>LOADED</code>, <code>RELOADING</code>, <code>FAILED</code>), for an unknown or <code>null</code> uuid and after <code><a href="#function-shutdown-1">shutdown</a>()</code>.</p>

#### `cancel_unused_loads` {#function-cancel-unused-loads}

<div class="function-declaration" id="function-cancel-unused-loads-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> cancel_unused_loads();</code></pre></div>

<p>Main thread. Applies <code>cancel_load</code> to outstanding first loads before detaching module loaders. Returns <code>true</code> if any were cancelled. Call flush to drain any job still using a loader.</p>

#### `collect` {#function-collect}

<div class="function-declaration" id="function-collect-1"><pre><code><a href="../../core/types.html#symbol-u32">u32</a> collect();</code></pre></div>

<p>Unloads every <code>LOADED</code> slot with zero strong references that is not pinned, releasing its dependency handles, until nothing changes. Returns how many were unloaded.</p>

#### `dispatch_queued` {#function-dispatch-queued}

<div class="function-declaration" id="function-dispatch-queued-1"><pre><code><span class="k">void</span> dispatch_queued();</code></pre></div>

<p>Start queued reads up to the worker limit, without draining, publishing or sending events. Main thread. Lets a batch of startup requests run in parallel before a bounded wait.</p>

#### `end_frame` {#function-end-frame}

<div class="function-declaration" id="function-end-frame-1"><pre><code><span class="k">void</span> end_frame();</code></pre></div>

#### `failed_ids` {#function-failed-ids}

<div class="function-declaration" id="function-failed-ids-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; failed_ids(
    <a href="../assets-error.html#symbol-assets-error">assets_error</a> code) <span class="k">const</span>;</code></pre></div>

<p>Slots that are <code>FAILED</code> with the given code (the hot reload controller repairs <code>CACHE_MISS</code>). Main thread.</p>

#### `fallback` {#function-fallback}

<div class="function-declaration" id="function-fallback-1"><pre><code><span class="k">template</span> &lt;<a href="../asset-types.html#symbol-declared-asset-type">declared_asset_type</a> AssetType&gt; [[<span class="na">nodiscard</span>]] AssetType *fallback() <span class="k">noexcept</span>;</code></pre></div>

<p>The type&#x27;s fallback payload, created lazily from its loader; <code>nullptr</code> when the type is unregistered or has no fallback. Pinned for the manager&#x27;s lifetime.</p>

#### `find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; find(
    std::string_view assetPath) <span class="k">const</span>;</code></pre></div>

<p>Resolves &quot;mount://path#sub&quot; through the sources.</p>

#### `find_slot` {#function-find-slot}

<div class="function-declaration" id="function-find-slot-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../asset-slot/asset-slot.html">asset_slot</a> *find_slot(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The slot of a uuid without creating one: <code>nullptr</code> until something binds it. Read-only callers (the scripting bindings&#x27; state queries) use it so a uuid a script merely asks about never costs a permanent slot.</p>

#### `finish_load_before` {#function-finish-load-before}

<div class="function-declaration" id="function-finish-load-before-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; finish_load_before(
    <span class="k">const</span> <a href="../asset-ref/asset-handle.html">asset_handle</a> &amp;request,
    std::chrono::steady_clock::time_point deadline);</code></pre></div>

<p>Finishes a request of this manager before the deadline, subject to <code>load_blocking</code>&#x27;s inline work rule. A timeout leaves it on the async pipeline. Main thread, for work needed before a scene starts.</p>

#### `flush` {#function-flush}

<div class="function-declaration" id="function-flush-1"><pre><code><span class="k">void</span> flush();</code></pre></div>

<p>Runs <code><a href="#function-update-1">update</a>()</code> until no load is in flight: every queued load is terminal, or <code>UNLOADED</code> when <code><a href="#function-cancel-load-1">cancel_load</a>()</code> gave it up.</p>

#### `frame_index` {#function-frame-index}

<div class="function-declaration" id="function-frame-index-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> frame_index() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `get_or_fallback` {#function-get-or-fallback}

<div class="function-declaration" id="function-get-or-fallback-1"><pre><code><span class="k">template</span> &lt;<a href="../asset-types.html#symbol-declared-asset-type">declared_asset_type</a> AssetType&gt; [[<span class="na">nodiscard</span>]] AssetType *get_or_fallback(
    <span class="k">const</span> <a href="../asset-ref/asset-ref.html">asset_ref</a>&lt;AssetType&gt; &amp;ref) <span class="k">noexcept</span>;</code></pre></div>

<p><code>ref.get()</code>, or AssetType&#x27;s fallback if nothing of that type is published.</p>

#### `is_pinned` {#function-is-pinned}

<div class="function-declaration" id="function-is-pinned-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_pinned(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `is_shut_down` {#function-is-shut-down}

<div class="function-declaration" id="function-is-shut-down-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_shut_down() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `last_error` {#function-last-error}

<div class="function-declaration" id="function-last-error-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../core/error/error.html">core::error</a> *last_error(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The error of a <code>FAILED</code> slot (or of the last failed reload, until <code><a href="#function-collect-1">collect</a>()</code> unloads the slot), else <code>nullptr</code>. Valid until the slot changes state.</p>

#### `load` {#function-load}

<div class="function-declaration" id="function-load-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../asset-ref/asset-handle.html">asset_handle</a> load(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    <a href="../asset-types.html#symbol-asset-load-priority">asset_load_priority</a> priority = asset_load_priority::NORMAL);</code></pre></div>

<p>Refreshes an <code>UNLOADED</code> slot&#x27;s type from its source, queues it and returns a handle. Other states are left alone (<code>FAILED</code> needs <code><a href="#function-retry-failed-1">retry_failed</a>()</code>), except that a cancelled <code>LOADING</code> slot keeps its job&#x27;s result again. Unbound handle for the <code>null</code> uuid.</p>

#### `load_batch` {#function-load-batch}

<div class="function-declaration" id="function-load-batch-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="asset-load-batch.html">asset_load_batch</a> load_batch(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; ids,
    <a href="../asset-types.html#symbol-asset-load-priority">asset_load_priority</a> priority = asset_load_priority::NORMAL);</code></pre></div>

#### `load_blocking` {#function-load-blocking}

<div class="function-declaration" id="function-load-blocking-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../asset-ref/asset-handle.html">asset_handle</a>&gt; load_blocking(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    <a href="../asset-manager.html#symbol-blocking-load-warning">blocking_load_warning</a> warning = blocking_load_warning::WARN_INSIDE_FRAME);</code></pre></div>

<p>Main thread. Refreshes the requested slot&#x27;s type from its source if <code>UNLOADED</code>. Runs the pipeline inline, dependencies first, returning the <code>LOADED</code> handle or the failure. A failed reload keeps its old payload. A load job that already owns a slot of the walk is run by the caller while it is still queued and waited for while a worker is running it, until the call&#x27;s deadline, <code>blockingTimeoutSeconds</code> after the call began. The deadline is one for the whole walk and cuts no load short: loads that run on the caller, inline or as a taken job, do not read the clock and can carry the call past it. <code>TIMEOUT</code>: a worker was still running the load at the deadline, or the deadline had already passed (a timeout of 0, or earlier loads of the same call used it up) when the walk reached a slot with an unfinished job, which is then neither run nor waited for. Such a slot stays with the async pipeline, which finishes it on a later <code><a href="#function-update-1">update</a>()</code>. Inside a frame it logs one <code>WARN</code> per frame, worded for a native or a script caller as <code>warning</code> says, unless <code>warning</code> is <code>blocking_load_warning::EXPECTED</code>; an <code>EXPECTED</code> call does not use up the frame&#x27;s <code>WARN</code>.</p>

#### `make_handle` {#function-make-handle}

<div class="function-declaration" id="function-make-handle-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../asset-ref/asset-handle.html">asset_handle</a> make_handle(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

<p>An owning handle on the slot; binds, never loads. Unbound for the <code>null</code> uuid.</p>

#### `pin` {#function-pin}

<div class="function-declaration" id="function-pin-1"><pre><code><span class="k">void</span> pin(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    <span class="k">bool</span> pinned);</code></pre></div>

<p>A pinned slot is never unloaded by <code><a href="#function-collect-1">collect</a>()</code>, and <code><a href="#function-cancel-load-1">cancel_load</a>()</code> does not give up its first load.</p>

#### `release_component_values` {#function-release-component-values}

<div class="function-declaration" id="function-release-component-values-1"><pre><code><a href="../../core/types.html#symbol-u32">u32</a> release_component_values(
    std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u16">u16</a>&gt; componentIds,
    <a href="../asset-manager.html#symbol-component-release-reason">component_release_reason</a> reason);</code></pre></div>

<p>Main thread, at a point where no load job can be decoding component values (the engine holds the component registry across a module request, so no loader is inside its registry read scope): a module&#x27;s binary is about to close, and payloads may hold values its code made of the components <code>componentIds</code> names (<code><a href="../../ecs/component/component-id.html">ecs::component_id</a></code> values, passed to the loaders unread). Drains the finished load jobs first, then asks each type&#x27;s loader (<code>asset_loader::release_component_values</code>) to destroy those values, with the binary still mapped, in every published, retired and fallback payload and in every <code>load_cpu</code> output waiting for finalise. A load waiting for finalise that held some goes back to its queue to decode again, for either reason (a first load to <code>QUEUED</code>; a reload stays <code>RELOADING</code>); after a <code>SHUTDOWN</code> release the engine calls <code><a href="#function-shutdown-1">shutdown</a>()</code> before any <code><a href="#function-update-1">update</a>()</code> or <code><a href="#function-load-blocking-1">load_blocking</a>()</code>, and <code><a href="#function-shutdown-1">shutdown</a>()</code> drops that queue entry with every other in-flight load. For <code>MODULE_CHANGE</code>, a <code>LOADED</code> asset that held some is reloaded, so it decodes again once the module is back (or keeps the data unresolved when it is not), and logs one <code>WARN</code>. The slot marks the stripped payload with componentValuesStripped until the manager replaces or withdraws it. A failed reload keeps the mark along with the incomplete payload. A <code>RELOADING</code> asset whose job has not run decodes again anyway. For <code>SHUTDOWN</code>, a <code>LOADED</code> asset keeps the payload without them, and one <code>DEBUG</code> line counts the assets. A pointer to a payload stays valid; a pointer into the archive it held does not. Returns the assets that held such values; 0 after <code><a href="#function-shutdown-1">shutdown</a>()</code>. Known gap: a job that has left its loader (and the registry read scope) but has not yet queued its completion is out of reach of the drain, so its output can still hold the closing binary&#x27;s values when it lands.</p>

#### `reload` {#function-reload}

<div class="function-declaration" id="function-reload-1"><pre><code><span class="k">void</span> reload(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

<p>Reads the type from the source record in every state. A change withdraws the old payload and restarts a requested load in the same slot once any previous job drains. For the same known type a <code>LOADED</code> slot keeps its payload until a reload succeeds. Queued work reads the latest blob once. A stage waiting to finalise restarts. Requests during an outstanding job coalesce into one further read, including when that job fails. <code>UNLOADED</code> and <code>FAILED</code> stay put for the same type. Use <code><a href="#function-retry-failed-1">retry_failed</a>()</code> for a failed slot.</p>

#### `retry_failed` {#function-retry-failed}

<div class="function-declaration" id="function-retry-failed-1"><pre><code><span class="k">void</span> retry_failed(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

<p><code>FAILED</code> -&gt; <code>QUEUED</code>. Ignored in other states.</p>

#### `set_cache_repair_hook` {#function-set-cache-repair-hook}

<div class="function-declaration" id="function-set-cache-repair-hook-1"><pre><code><span class="k">void</span> set_cache_repair_hook(
    <a href="../asset-manager.html#symbol-cache-repair-hook">cache_repair_hook</a> hook);</code></pre></div>

<p>Main thread. Runs on the main thread when a source read fails with <code>CACHE_CORRUPT</code>. The hook must not call the manager. A failure is included in the load warning. An empty hook or <code><a href="#function-shutdown-1">shutdown</a>()</code> removes it. What it captures must outlive it.</p>

#### `set_load_context` {#function-set-load-context}

<div class="function-declaration" id="function-set-load-context-1"><pre><code><span class="k">void</span> set_load_context(
    std::function&lt;std::string(<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;)&gt; context);</code></pre></div>

<p>Supplies a field name for a failed load&#x27;s existing log entry, empty when no field owns the request. Main thread. The hook may not call the manager. An empty hook or shutdown removes it.</p>

#### `set_load_hook` {#function-set-load-hook}

<div class="function-declaration" id="function-set-load-hook-1"><pre><code><span class="k">void</span> set_load_hook(
    <a href="../asset-manager.html#symbol-asset-load-hook">asset_load_hook</a> hook);</code></pre></div>

<p>Main thread. Sets what runs before any load: with the ids of <code><a href="#function-load-1">load</a>()</code>, <code><a href="#function-load-batch-1">load_batch</a>()</code> (once, with all of them) and <code><a href="#function-load-blocking-1">load_blocking</a>()</code>, and with the dependencies of an asset whose blob was just read, each time before the source is asked for them. The editor imports an asset there whose import was deferred (<code>asset_database::import_deferred_for</code>), so no load finds it missing. It is told about every request, for a resident asset too, so it has to be quick when there is nothing to do. It must not call the manager, and what it captures has to outlive the hook. An empty function takes it away, and so does <code><a href="#function-shutdown-1">shutdown</a>()</code>. A new hook is told at once about the loads that are still queued. A script&#x27;s <code>AssetRef.Load()</code> does not get here while no source knows the type of its asset, which is refused first. So no script may run while the hook is what brings an asset into its source.</p>

#### `shutdown` {#function-shutdown}

<div class="function-declaration" id="function-shutdown-1"><pre><code><span class="k">void</span> shutdown();</code></pre></div>

<p>Refuses new work, waits for in-flight jobs, discards their completions and returns queued slots to <code>UNLOADED</code>.</p>

#### `source_type_of` {#function-source-type-of}

<div class="function-declaration" id="function-source-type-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../asset-types.html#symbol-asset-type-id">asset_type_id</a>&gt; source_type_of(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Ask the current sources only. A cancelled slot may remember a type for a deleted file.</p>

#### `state_of` {#function-state-of}

<div class="function-declaration" id="function-state-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../asset-types.html#symbol-asset-state">asset_state</a> state_of(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p><code>UNLOADED</code> for unknown uuids.</p>

#### `stats` {#function-stats}

<div class="function-declaration" id="function-stats-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="asset-manager-stats.html">asset_manager_stats</a> stats() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `subscribe` {#function-subscribe}

<div class="function-declaration" id="function-subscribe-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="asset-subscription.html">asset_subscription</a> subscribe(
    <a href="../asset-manager.html#symbol-asset-event-callback">asset_event_callback</a> callback);</code></pre></div>

#### `swap_source` {#function-swap-source}

<div class="function-declaration" id="function-swap-source-1"><pre><code><span class="k">void</span> swap_source(
    std::unique_ptr&lt;<a href="../asset-source/asset-source.html">asset_source</a>&gt; source);</code></pre></div>

<p>Replaces the primary source (editor: cache -&gt; pack preview). Loaded payloads stay. Safe while loads are in flight: a job reading from the old source finishes its read first, and jobs that have not started resolve the new source.</p>

#### `type_of` {#function-type-of}

<div class="function-declaration" id="function-type-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../asset-types.html#symbol-asset-type-id">asset_type_id</a>&gt; type_of(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>The asset type of a uuid: the bound slot&#x27;s recorded type, else the first source that contains it; nullopt when no slot records it and no source knows it. Never binds.</p>

#### `types` {#function-types}

<div class="function-declaration" id="function-types-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../asset-type-registry/asset-type-registry.html">asset_type_registry</a> &amp;types() <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-types-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../asset-type-registry/asset-type-registry.html">asset_type_registry</a> &amp;types() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `unsubscribe` {#function-unsubscribe}

<div class="function-declaration" id="function-unsubscribe-1"><pre><code><span class="k">void</span> unsubscribe(
    <a href="asset-subscription.html">asset_subscription</a> subscription);</code></pre></div>

<p>Takes effect immediately, including for events the current <code><a href="#function-update-1">update</a>()</code> has not delivered yet.</p>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update();</code></pre></div>

<p>Dispatches queued loads, drains completions, finalises under the budget (at least one slot per call), destroys retired payloads and fires events.</p>

### Private

#### `bind_typed` {#function-bind-typed}

<div class="function-declaration" id="function-bind-typed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../asset-slot/asset-slot.html">asset_slot</a> *bind_typed(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    <a href="../asset-types.html#symbol-asset-type-id">asset_type_id</a> type);</code></pre></div>

#### `fallback_payload` {#function-fallback-payload}

<div class="function-declaration" id="function-fallback-payload-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">void</span> *fallback_payload(
    <a href="../asset-types.html#symbol-asset-type-id">asset_type_id</a> type) <span class="k">noexcept</span>;</code></pre></div>

#### `refresh_record_type` {#function-refresh-record-type}

<div class="function-declaration" id="function-refresh-record-type-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> refresh_record_type(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

<p>Refreshes the type without requesting residency for an <code>UNLOADED</code> slot. Returns <code>true</code> when a known type replaces another.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
