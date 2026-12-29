---
kind: class
---

[Engine](../../../engine.md) → [Modules](../../modules.md) → [module_manager.h](../module-manager.md)

# module_manager
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::modules` |
| Include File Path | `engine/include/conjure/modules/module_manager.h` |
| Source File Path | `engine/src/modules/module_manager.cpp` |
| C++ guides | [Loading and managing modules](../guides/loading-and-managing.md) |

## Syntax

```cpp
class CONJURE_API module_manager
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">module_manager(
    <span class="k">const</span> <a href="module-manager-desc.html">module_manager_desc</a> &amp;desc,
    <a href="../../core/event-bus/event-bus.html">core::event_bus</a> &amp;events);</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~module_manager();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mConsumers</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../module-consumer/module-consumer.html">module_<wbr>consumer</a> *&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDesc</code></td><td><code class="signature"><a href="module-manager-desc.html">module_manager_desc</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEvents</code></td><td><code class="signature"><a href="../../core/event-bus/event-bus.html">core::event_bus</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHasPending</code></td><td><code class="signature">std::atomic&lt;<span class="k">bool</span>&gt;</code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLoading</code></td><td><code class="signature"><a href="../module-types/module-id.html">module_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLoadRefusal</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Next<wbr>Load<wbr>Order</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPending</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="module-manager-pending-operation.html">pending_<wbr>operation</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRegistry</code></td><td><code class="signature"><a href="../module-registry/module-registry.html">module_registry</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRejections</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="discover-rejection.html">discover_<wbr>rejection</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mServices</code></td><td><code class="signature"><a href="../module-service/service-table.html">service_table</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Shadow<wbr>Instance</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../module-manager.html">detail::<wbr>shadow_<wbr>cache_<wbr>instance</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `add_consumer` {#function-add-consumer}

<div class="function-declaration" id="function-add-consumer-1"><pre><code><span class="k">void</span> add_consumer(
    <a href="../module-consumer/module-consumer.html">module_consumer</a> &amp;consumer);</code></pre></div>

<p>Adds a consumer; consumers attach in add order and detach in reverse. Asserts when a module is <code>LOADED</code> or the consumer was already added.</p>

#### `add_late_consumer` {#function-add-late-consumer}

<div class="function-declaration" id="function-add-late-consumer-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add_late_consumer(
    <a href="../module-consumer/module-consumer.html">module_consumer</a> &amp;consumer);</code></pre></div>

<p>Adds a consumer to a manager that may have <code>LOADED</code> modules, without unloading any. For each loaded module in load order: <code>validate()</code>, then <code>attach()</code> with the registrations its entry made. A module the consumer refuses stays <code>LOADED</code> for the other consumers and is never attached to this one (one ERROR names the module and the reason); the first refusal is returned as <code>REGISTRATION_CONFLICT</code>, and the consumer is added either way. It is asked <code>can_detach()</code>, <code>detach()</code>, <code>restore()</code> and <code>live_use_count()</code> for a module it refused as for any other. Asserts, changes nothing and returns core <code>INVALID_ARGUMENT</code> when the consumer was already added. Main thread, outside a frame (asserted, and refused with core <code>INVALID_STATE</code>, as <code><a href="#function-load-1">load</a>()</code>).</p>

#### `add_manifest` {#function-add-manifest}

<div class="function-declaration" id="function-add-manifest-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../module-types/module-id.html">module_id</a>&gt; add_manifest(
    <span class="k">const</span> std::filesystem::path &amp;manifestPath);</code></pre></div>

<p>Registers a module from its <code>module.json</code>; the module root is the file&#x27;s directory. A manifest that excludes the host platform is registered as <code>SKIPPED</code>.</p>

#### `add_static_module` {#function-add-static-module}

<div class="function-declaration" id="function-add-static-module-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../module-types/module-id.html">module_id</a>&gt; add_static_module(
    <span class="k">const</span> <a href="../module-entry/static-module-desc.html">static_module_desc</a> &amp;desc);</code></pre></div>

<p>Registers a module compiled into the host. The descriptor must outlive the manager. <code>MANIFEST_INVALID</code>, <code>INVALID_NAME</code> or <code>DUPLICATE_NAME</code> on a bad manifest.</p>

#### `any_loaded` {#function-any-loaded}

<div class="function-declaration" id="function-any-loaded-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> any_loaded() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while at least one module is <code>LOADED</code>.</p>

#### `apply_pending` {#function-apply-pending}

<div class="function-declaration" id="function-apply-pending-1"><pre><code><span class="k">void</span> apply_pending();</code></pre></div>

<p>Performs every request in order. Costs one relaxed atomic load when idle. Requests for stale ids are dropped with a warning; failures are logged and kept in <code>last_error()</code>.</p>

#### `binary_contains` {#function-binary-contains}

<div class="function-declaration" id="function-binary-contains-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> binary_contains(
    <a href="../module-types/module-id.html">module_id</a> id,
    <span class="k">const</span> <span class="k">void</span> *address) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code>address</code> lies inside the shared library the module <code>id</code> is loaded from. False for a stale id and for a module without a loaded library (one built into the program included). For a listener of <code><a href="../module-events/module-binary-closing-event.html">module_binary_closing_event</a></code>.</p>

#### `capture_export_layout` {#function-capture-export-layout}

<div class="function-declaration" id="function-capture-export-layout-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="module-export-layout.html">module_export_layout</a>&gt; capture_export_layout() <span class="k">const</span>;</code></pre></div>

<p>Checks the current module set and copies the export inputs while the registry is stable.</p>

#### `check_export` {#function-check-export}

<div class="function-declaration" id="function-check-export-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; check_export() <span class="k">const</span>;</code></pre></div>

<p><code>EXPORT_FAILED</code> when a module <code>export_layout</code> would write requires an editor-only module, which stays out of the export: the game could not load it. An optional dependency is no obstacle. Writes nothing; a host asks before it starts an export.</p>

#### `desc` {#function-desc}

<div class="function-declaration" id="function-desc-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="module-manager-desc.html">module_manager_desc</a> &amp;desc() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `discover` {#function-discover}

<div class="function-declaration" id="function-discover-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="discover-report.html">discover_report</a>&gt; discover(
    <span class="k">const</span> std::filesystem::path &amp;searchDirectory);</code></pre></div>

<p>Registers every immediate subdirectory of <code>searchDirectory</code> that holds a <code>module.json</code>, in name order, and reports how many were added and which were rejected and why: a bad manifest keeps no other module out, and a folder discovered a second time reports its modules as <code>DUPLICATE_NAME</code>. An error only when nothing could be looked at: a directory that is missing or cannot be listed is <code>MANIFEST_NOT_FOUND</code>.</p>

#### `export_layout` {#function-export-layout}

<div class="function-declaration" id="function-export-layout-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; export_layout(
    <span class="k">const</span> std::filesystem::path &amp;outputDirectory,
    <a href="../module-types.html#symbol-build-config">build_config</a> targetConfig) <span class="k">const</span>;</code></pre></div>

<p>Writes &lt;out&gt;/modules/&lt;name&gt;/ (manifest without editorOnly and with an empty content list, since the host cooks a module&#x27;s content into the game&#x27;s pack, the bin/&lt;platform&gt;-&lt;arch&gt;-&lt;config&gt;/ directory and the managed assemblies) for every <code>LOADED</code> module that is not an engine module, not editor-only and not static, after <code><a href="#function-check-export-1">check_export</a>()</code>. A module that is not <code>LOADED</code> is left out without a word; the host decides what that means. The bin directory is copied entry by entry with its subfolders, following links, and leaves out every file or folder named *.lib, *.exp, *.ilk, *.a, *.pdb or *.dSYM (ASCII case ignored): dependent libraries and data files ship, link and debug by-products and native symbols do not. Files already in the output are overwritten. Other files of an earlier export stay, except that such by-products anywhere under the output bin directory are removed first (links there are not followed), unless that directory is the module&#x27;s own bin directory or holds it. <code>BINARY_NOT_FOUND</code> names the missing configuration; <code>EXPORT_FAILED</code> any create, write, list, resolve, remove or copy error, an entry that is neither a file nor a folder (a broken link), a link back to a folder being copied and a missing managed assembly. It is also <code>EXPORT_FAILED</code>, with the module&#x27;s folder as it was, when that is where the module would be written. A failure leaves the files copied before it in place. Paths past Windows&#x27; <code>MAX_PATH</code> are read and written in their extended-length form; a manifest that cannot be written carries the JSON writer&#x27;s message, which names the path in that form.</p>

#### `load` {#function-load}

<div class="function-declaration" id="function-load-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; load(
    <a href="../module-types/module-id.html">module_id</a> id);</code></pre></div>

<p>Loads the module and the transitive closure of its dependencies in order, stopping at the first failure (earlier successes stay loaded).</p>

#### `load_all` {#function-load-all}

<div class="function-declaration" id="function-load-all-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; load_all();</code></pre></div>

<p>Resolves every registered module and loads them in order, continuing past failures. Returns the first error.</p>

#### `loading` {#function-loading}

<div class="function-declaration" id="function-loading-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../module-types/module-id.html">module_id</a> loading() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The module whose own code a load is running: from its entry until its onActivated returned, or until the load was given up. An invalid id at any other time. A host service reads it to tell a call made by a loading module from any other; the module&#x27;s state is <code>LOADED</code> during onActivated and not before. While a module loads another one from its own code this is the inner module, and the outer one again once that load has ended.</p>

#### `pending_count` {#function-pending-count}

<div class="function-declaration" id="function-pending-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-usize">usize</a> pending_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Number of requests waiting for <code><a href="#function-apply-pending-1">apply_pending</a>()</code>.</p>

#### `provide_service` {#function-provide-service}

<div class="function-declaration" id="function-provide-service-1"><pre><code><span class="k">template</span> &lt;<span class="k">typename</span> ServiceType&gt; <span class="k">void</span> provide_service(
    ServiceType &amp;service);</code></pre></div>

<p>Provides a host service to module contexts. Asserts when a module is <code>LOADED</code>.</p>

#### `refuse_loading` {#function-refuse-loading}

<div class="function-declaration" id="function-refuse-loading-1"><pre><code><span class="k">void</span> refuse_loading(
    std::string_view reason);</code></pre></div>

<p>Fails the load of the module <code><a href="#function-loading-1">loading</a>()</code> names, for a host service that cannot give that module what it asked for. Told during the entry, the load ends as if the entry had failed with <code>reason</code> (<code>ENTRY_FAILED</code>; nothing was attached). Told later, up to the end of onActivated, the load had succeeded, so the module is taken out again as an unload would (its onDeactivating runs, the consumers detach, its library closes) and ends <code>FAILED</code> with <code>reason</code>, never announced by <code><a href="../module-events/module-loaded-event.html">module_loaded_event</a></code>. In a reload it is taken out as a reload does it, with a new snapshot: like after any failed reload, the next successful load restores it. Either way no code of the module runs afterwards. Several reasons are joined. Asserts and does nothing when no module is loading.</p>

#### `registry` {#function-registry}

<div class="function-declaration" id="function-registry-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../module-registry/module-registry.html">module_registry</a> &amp;registry() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-registry-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../module-registry/module-registry.html">module_registry</a> &amp;registry() <span class="k">noexcept</span>;</code></pre></div>

<p>Mutable registry for consumers recording ownership in <code>attach()</code>.</p>

#### `rejected_manifests` {#function-rejected-manifests}

<div class="function-declaration" id="function-rejected-manifests-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="discover-rejection.html">discover_rejection</a>&gt; rejected_manifests() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The manifests that <code><a href="#function-add-manifest-1">add_manifest</a>()</code> and <code><a href="#function-discover-1">discover</a>()</code> found and rejected, in the order they were first found, by absolute path and with the last error: why a plugin that is on disk is not in <code><a href="#function-registry-1">registry</a>()</code>. Each is in it once. One that is accepted later leaves the list, and so does one whose file is gone when it is added again. A folder whose module is registered already is not in it, although finding it again is a <code>DUPLICATE_NAME</code>: that plugin is there. Main thread; valid until the next registration.</p>

#### `reload` {#function-reload}

<div class="function-declaration" id="function-reload-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; reload(
    <a href="../module-types/module-id.html">module_id</a> id,
    <a href="../module-types.html#symbol-reload-scope">reload_scope</a> scope);</code></pre></div>

<p>Reloads the module and its <code>LOADED</code> dependents: detach with snapshots in reverse load order, close and reopen the binaries (<code>FULL</code>), attach in order and restore. A failing load leaves that module and the rest <code>UNLOADED</code> with their snapshots kept for the next successful load. The id stays valid across a reload.</p>

#### `remove_consumer` {#function-remove-consumer}

<div class="function-declaration" id="function-remove-consumer-1"><pre><code><span class="k">void</span> remove_consumer(
    <a href="../module-consumer/module-consumer.html">module_consumer</a> &amp;consumer);</code></pre></div>

<p>Removes a consumer. Asserts when a module is <code>LOADED</code>.</p>

#### `request_load` {#function-request-load}

<div class="function-declaration" id="function-request-load-1"><pre><code><span class="k">void</span> request_load(
    <a href="../module-types/module-id.html">module_id</a> id);</code></pre></div>

#### `request_reload` {#function-request-reload}

<div class="function-declaration" id="function-request-reload-1"><pre><code><span class="k">void</span> request_reload(
    <a href="../module-types/module-id.html">module_id</a> id,
    <a href="../module-types.html#symbol-reload-scope">reload_scope</a> scope);</code></pre></div>

#### `request_unload` {#function-request-unload}

<div class="function-declaration" id="function-request-unload-1"><pre><code><span class="k">void</span> request_unload(
    <a href="../module-types/module-id.html">module_id</a> id,
    <a href="../module-types.html#symbol-unload-policy">unload_policy</a> policy);</code></pre></div>

#### `services` {#function-services}

<div class="function-declaration" id="function-services-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../module-service/service-table.html">service_table</a> &amp;services() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `unload` {#function-unload}

<div class="function-declaration" id="function-unload-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; unload(
    <a href="../module-types/module-id.html">module_id</a> id,
    <a href="../module-types.html#symbol-unload-policy">unload_policy</a> policy);</code></pre></div>

<p>Unloads a <code>LOADED</code> module without <code>LOADED</code> dependents. Pre-checks (<code>HAS_DEPENDENTS</code>, the consumers&#x27; <code>can_detach</code>) are side-effect free.</p>

<div class="function-declaration" id="function-unload-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; unload(
    <a href="../module-types/module-id.html">module_id</a> id);</code></pre></div>

#### `unload_all` {#function-unload-all}

<div class="function-declaration" id="function-unload-all-1"><pre><code><span class="k">void</span> unload_all();</code></pre></div>

<p>Unloads every <code>LOADED</code> module in reverse load order without the <code>can_detach</code> pre-check (consumers detach as under <code>REMOVE_INSTANCES</code>). Called by the destructor.</p>

### Private

#### `apply_one` {#function-apply-one}

<div class="function-declaration" id="function-apply-one-1"><pre><code><span class="k">void</span> apply_one(
    <span class="k">const</span> <a href="module-manager-pending-operation.html">pending_operation</a> &amp;operation);</code></pre></div>

#### `check_sync_point` {#function-check-sync-point}

<div class="function-declaration" id="function-check-sync-point-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> check_sync_point(
    <span class="k">const</span> <span class="k">char</span> *operation) <span class="k">const</span>;</code></pre></div>

#### `checked_record` {#function-checked-record}

<div class="function-declaration" id="function-checked-record-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../module-manager.html">module_record</a> *&gt; checked_record(
    <a href="../module-types/module-id.html">module_id</a> id);</code></pre></div>

#### `close_binary` {#function-close-binary}

<div class="function-declaration" id="function-close-binary-1"><pre><code><span class="k">void</span> close_binary(
    <a href="../module-manager.html">module_record</a> &amp;record);</code></pre></div>

#### `collect_reload_cascade` {#function-collect-reload-cascade}

<div class="function-declaration" id="function-collect-reload-cascade-1"><pre><code><span class="k">void</span> collect_reload_cascade(
    <a href="../module-manager.html">module_record</a> &amp;record,
    std::vector&lt;<a href="../module-types/module-id.html">module_id</a>&gt; &amp;cascade) <span class="k">const</span>;</code></pre></div>

#### `detach_record` {#function-detach-record}

<div class="function-declaration" id="function-detach-record-1"><pre><code><span class="k">void</span> detach_record(
    <a href="../module-manager.html">module_record</a> &amp;record,
    <span class="k">bool</span> reloading,
    <a href="../module-consumer/reload-context.html">reload_context</a> *snapshot);</code></pre></div>

#### `enqueue` {#function-enqueue}

<div class="function-declaration" id="function-enqueue-1"><pre><code><span class="k">void</span> enqueue(
    <a href="module-manager-pending-operation.html">pending_operation</a> operation);</code></pre></div>

#### `fail_record` {#function-fail-record}

<div class="function-declaration" id="function-fail-record-1"><pre><code><span class="k">void</span> fail_record(
    <a href="../module-manager.html">module_record</a> &amp;record,
    <a href="../../core/error/error.html">core::error</a> failure);</code></pre></div>

#### `failed_dependency_of` {#function-failed-dependency-of}

<div class="function-declaration" id="function-failed-dependency-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../module-manager.html">module_record</a> *failed_dependency_of(
    <span class="k">const</span> <a href="../module-manager.html">module_record</a> &amp;record) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `link_dependencies` {#function-link-dependencies}

<div class="function-declaration" id="function-link-dependencies-1"><pre><code><span class="k">void</span> link_dependencies(
    <a href="../module-manager.html">module_record</a> &amp;record);</code></pre></div>

#### `load_one` {#function-load-one}

<div class="function-declaration" id="function-load-one-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; load_one(
    <a href="../module-manager.html">module_record</a> &amp;record);</code></pre></div>

#### `load_resolved` {#function-load-resolved}

<div class="function-declaration" id="function-load-resolved-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; load_resolved(
    <span class="k">const</span> std::vector&lt;<a href="../module-types/module-id.html">module_id</a>&gt; &amp;order,
    <span class="k">bool</span> stopAtFailure);</code></pre></div>

#### `precheck_unload` {#function-precheck-unload}

<div class="function-declaration" id="function-precheck-unload-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; precheck_unload(
    <a href="../module-manager.html">module_record</a> &amp;record,
    <a href="../module-types.html#symbol-unload-policy">unload_policy</a> policy);</code></pre></div>

#### `register_manifest` {#function-register-manifest}

<div class="function-declaration" id="function-register-manifest-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../module-types/module-id.html">module_id</a>&gt; register_manifest(
    <a href="../module-manifest/module-manifest.html">module_manifest</a> manifest,
    <span class="k">const</span> std::filesystem::path &amp;rootDirectory,
    <span class="k">const</span> <a href="../module-entry/static-module-desc.html">static_module_desc</a> *staticDesc);</code></pre></div>

#### `reload_full` {#function-reload-full}

<div class="function-declaration" id="function-reload-full-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; reload_full(
    <span class="k">const</span> std::vector&lt;<a href="../module-types/module-id.html">module_id</a>&gt; &amp;cascade);</code></pre></div>

#### `reload_managed` {#function-reload-managed}

<div class="function-declaration" id="function-reload-managed-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; reload_managed(
    <span class="k">const</span> std::vector&lt;<a href="../module-types/module-id.html">module_id</a>&gt; &amp;cascade);</code></pre></div>

#### `remember_rejection` {#function-remember-rejection}

<div class="function-declaration" id="function-remember-rejection-1"><pre><code><span class="k">void</span> remember_rejection(
    <span class="k">const</span> std::filesystem::path &amp;manifestPath,
    <span class="k">const</span> <a href="../../core/result/result.html">core::result</a>&lt;<a href="../module-types/module-id.html">module_id</a>&gt; &amp;added);</code></pre></div>

#### `take_back_refused` {#function-take-back-refused}

<div class="function-declaration" id="function-take-back-refused-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; take_back_refused(
    <a href="../module-manager.html">module_record</a> &amp;record,
    std::string_view reason,
    <span class="k">bool</span> keepSnapshot);</code></pre></div>

#### `unlink_dependencies` {#function-unlink-dependencies}

<div class="function-declaration" id="function-unlink-dependencies-1"><pre><code><span class="k">void</span> unlink_dependencies(
    <a href="../module-manager.html">module_record</a> &amp;record);</code></pre></div>

#### `unload_checked` {#function-unload-checked}

<div class="function-declaration" id="function-unload-checked-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; unload_checked(
    <a href="../module-manager.html">module_record</a> &amp;record);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
