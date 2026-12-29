---
kind: class
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [hot_reload.h](../hot-reload.md)

# hot_reload_controller
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/hot_reload.h` |
| Source File Path | `engine/src/assets/hot_reload.cpp` |
| C++ guides | [Database, importers and hot reload](../guides/database-and-import.md), [Assets](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API hot_reload_controller
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">hot_reload_controller(
    <a href="../asset-database/asset-database.html">asset_database</a> &amp;database,
    <a href="../asset-manager/asset-manager.html">asset_manager</a> &amp;manager,
    <a href="../file-watcher/file-watcher.html">file_watcher</a> &amp;watcher,
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> &amp;jobs);</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~hot_reload_controller();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mChanges</code></td><td><code class="signature">std::vector&lt;<a href="../file-watcher/file-change.html">file_change</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDatabase</code></td><td><code class="signature"><a href="../asset-database/asset-database.html">asset_database</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDeferred</code></td><td><code class="signature">std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mJobs</code></td><td><code class="signature"><a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLastReport</code></td><td><code class="signature"><a href="hot-reload-report.html">hot_reload_report</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLostMetas</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mManager</code></td><td><code class="signature"><a href="../asset-manager/asset-manager.html">asset_manager</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMustImport</code></td><td><code class="signature">std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRacing</code></td><td><code class="signature">std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRefused</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="hot-reload-controller-refused-copy.html">refused_<wbr>copy</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRepaired</code></td><td><code class="signature">std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRetryAtPass</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReturned</code></td><td><code class="signature">std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTakenUp</code></td><td><code class="signature">std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mWatcher</code></td><td><code class="signature"><a href="../file-watcher/file-watcher.html">file_watcher</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `deferred_count` {#function-deferred-count}

<div class="function-declaration" id="function-deferred-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-usize">usize</a> deferred_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Changed assets waiting for their in-flight load to finish before they reload.</p>

#### `last_report` {#function-last-report}

<div class="function-declaration" id="function-last-report-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="hot-reload-report.html">hot_reload_report</a> &amp;last_report() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `reloads_this_frame` {#function-reloads-this-frame}

<div class="function-declaration" id="function-reloads-this-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> reloads_this_frame() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Reload requests by the last <code><a href="#function-update-1">update</a>()</code>, including <code>retry_failed()</code> and in-flight type switches.</p>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update();</code></pre></div>

<p>Polls the watcher, classifies changes (a removed source marks its record <code>MISSING_SOURCE</code>, a re-added one restores it; a .meta change counts only when its importer or settings differ from the record&#x27;s, or the owner is stale or not <code>OK</code>; a meta that appears beside a source whose import failed does not count, unless it is back after it was removed, and for a source without an importer a meta counts only once the importer it names is registered; an added or changed source is not imported when no import is owed and the file has the size and write time of its record, which is so for what the editor wrote and imported itself). Removed sources are handled first and added ones last, so a source moved or renamed with its meta outside the editor keeps its identity whichever of its two names sorts first, and it is not imported again while its cached files are current. Of the added ones, a file at a path that has a record comes first, then the others in the order a scan asks them (the shorter path first). Of several that carry the uuid of one asset, the one whose path differs from the asset&#x27;s in the fewest names comes first, then one with the size and write time of its record. An asset that arrives together with a leftover copy mostly keeps its uuid so; nothing tells the two apart for certain. A file refused as a copy (its meta carries the uuid of an asset that is still there) is asked again one watcher pass after a file was removed, so copying first and deleting the original later is a move too; several are asked in that same order. The copy waits while the asset&#x27;s meta is still at its path, and while the uuid has no record (the editor deleted the asset, and undoing that needs the uuid). An asset that comes back to the path it had takes its uuid back from such a copy and is imported once, also when it comes back after a restart (<code>asset_database::remember_taken_uuid</code>); one that comes back to another path does not, since nothing tells it from a copy then. A changed or removed side file imports the sources that read it, also one that was moved in the same update. Then it re-imports dirty sources (plus slots <code>FAILED</code> with <code>CACHE_MISS</code> or <code>CACHE_CORRUPT</code> whose record is <code>OK</code>: a source whose import failed waits for a change, and a damaged cached file is rebuilt once until its slot loads) and reloads changed assets and flagged dependents. Restored sources retry <code>NOT_FOUND</code> loads, including sub-assets; a load that is still in flight when its source comes back is retried once if it then fails for the source it missed. A changed <code>UNLOADED</code> slot gets its new type without loading. A type switch supersedes an in-flight load. First discoveries and same-type changes wait for <code>LOADED</code>; when the load they wait for fails instead, the slot is loaded once more, from what is cached by then.</p>

#### `update_sources` {#function-update-sources}

<div class="function-declaration" id="function-update-sources-1"><pre><code><span class="k">void</span> update_sources(
    std::string_view extension);</code></pre></div>

<p>Main thread. For an editor that watches only source files of one kind, e.g. &quot;.cs&quot;: update their records and imports for changes to their sources or sidecars, without reloading live assets or repairing unrelated caches. Consumes all watcher events, ignoring other paths. An empty extension does the full <code><a href="#function-update-1">update</a>()</code>.</p>

### Private

#### `asks_for_a_record` {#function-asks-for-a-record}

<div class="function-declaration" id="function-asks-for-a-record-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> asks_for_a_record(
    <span class="k">const</span> <a href="../file-watcher/file-change.html">file_change</a> &amp;change) <span class="k">const</span>;</code></pre></div>

#### `collect_change` {#function-collect-change}

<div class="function-declaration" id="function-collect-change-1"><pre><code><span class="k">void</span> collect_change(
    <span class="k">const</span> <a href="../file-watcher/file-change.html">file_change</a> &amp;change,
    std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; &amp;outDirty,
    std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; &amp;outCurrent);</code></pre></div>

#### `collect_dirty` {#function-collect-dirty}

<div class="function-declaration" id="function-collect-dirty-1"><pre><code><span class="k">void</span> collect_dirty(
    std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; &amp;outDirty,
    std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; &amp;outCurrent);</code></pre></div>

<p>Classifies the polled changes, removed sources first. <code>outDirty</code> gets the sources to look at; <code>outCurrent</code> those of them that arrived already imported and up to date (moved with their meta), which need no import.</p>

#### `give_back` {#function-give-back}

<div class="function-declaration" id="function-give-back-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> give_back(
    std::string_view assetPath,
    std::string_view filePath,
    std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; &amp;outDirty,
    std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; &amp;outCurrent);</code></pre></div>

<p>The file at <code>assetPath</code> was refused for a uuid that a copy took when this path lost it: the record returns to the path and the copy is a refused copy again. False when that is not the case.</p>

#### `reload_deferred` {#function-reload-deferred}

<div class="function-declaration" id="function-reload-deferred-1"><pre><code><span class="k">void</span> reload_deferred();</code></pre></div>

#### `reload_or_defer` {#function-reload-or-defer}

<div class="function-declaration" id="function-reload-or-defer-1"><pre><code><span class="k">void</span> reload_or_defer(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

#### `remember_refused` {#function-remember-refused}

<div class="function-declaration" id="function-remember-refused-1"><pre><code><span class="k">void</span> remember_refused(
    std::string assetPath,
    std::string_view filePath);</code></pre></div>

#### `retry_missed` {#function-retry-missed}

<div class="function-declaration" id="function-retry-missed-1"><pre><code><span class="k">void</span> retry_missed();</code></pre></div>

#### `retry_refused` {#function-retry-refused}

<div class="function-declaration" id="function-retry-refused-1"><pre><code><span class="k">void</span> retry_refused(
    std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; &amp;outDirty,
    std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; &amp;outCurrent);</code></pre></div>

<p>Asks the refused copies again. One whose asset has gone, source and meta, becomes that asset.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
