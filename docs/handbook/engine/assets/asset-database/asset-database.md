---
kind: class
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [asset_database.h](../asset-database.md)

# asset_database
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/asset_database.h` |
| Source File Path | `engine/src/assets/asset_database.cpp` |
| C++ guides | [Database, importers and hot reload](../guides/database-and-import.md), [Assets](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API asset_database
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">asset_database(
    <a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> &amp;fileSystem,
    <a href="../asset-importer/importer-registry.html">importer_registry</a> &amp;importers,
    <span class="k">const</span> <a href="../asset-type-registry/asset-type-registry.html">asset_type_registry</a> &amp;types,
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> *jobs = nullptr);</code></td><td><code>jobs</code> (optional) parallelises source hashing during <code>scan()</code>; without it hashing runs inline. Imports take their job system as an argument.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~asset_database();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mCache</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../asset-cache/asset-cache.html">asset_<wbr>cache</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCacheRoot</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Check<wbr>Folder<wbr>Removals</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mChildren</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>vector&lt;<wbr><a href="../../core/types.html#symbol-usize">usize</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCook</code></td><td><code class="signature"><span class="k">const</span> <a href="../asset-cooker/cook-control.html">cook_control</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Copy<wbr>Boundary</code></td><td><code class="signature">std::optional&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Cycle<wbr>Check<wbr>Due</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCycleHolds</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDeferred</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-set.html">core::<wbr>flat_<wbr>hash_<wbr>set</a>&lt;<wbr><a href="../asset-types.html#symbol-asset-id">asset_<wbr>id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Deferred<wbr>Queue</code></td><td><code class="signature">std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Deferred<wbr>Report</code></td><td><code class="signature"><a href="import-report.html">import_report</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Deferred<wbr>Since<wbr>Save</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Deferred<wbr>Total</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDeferring</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEntries</code></td><td><code class="signature">std::vector&lt;<a href="asset-database-entry.html">entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFileSystem</code></td><td><code class="signature"><a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Forward<wbr>Edges</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mImporters</code></td><td><code class="signature"><a href="../asset-importer/importer-registry.html">importer_registry</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mImporting</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIndexById</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-map.html">core::<wbr>flat_<wbr>hash_<wbr>map</a>&lt;<wbr>asset_<wbr>id,<wbr> <a href="../../core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIndexByPath</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-map.html">core::<wbr>flat_<wbr>hash_<wbr>map</a>&lt;<wbr>std::<wbr>string,<wbr> <a href="../../core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mJobs</code></td><td><code class="signature"><a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLeftOut</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-map.html">core::<wbr>flat_<wbr>hash_<wbr>map</a>&lt;<wbr>std::<wbr>string,<wbr> <a href="asset-database-left-out-file.html">left_<wbr>out_<wbr>file</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMounts</code></td><td><code class="signature">std::vector&lt;<a href="asset-mount.html">asset_mount</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMutex</code></td><td><code class="signature"><span class="k">mutable</span> std::<wbr>shared_<wbr>mutex</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>New<wbr>Linked<wbr>Metas</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-map.html">core::<wbr>flat_<wbr>hash_<wbr>map</a>&lt;<wbr>std::<wbr>string,<wbr> std::<wbr>string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPlatform</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Reverse<wbr>Edges</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRevision</code></td><td><code class="signature">std::atomic&lt;<a href="../../core/types.html#symbol-u64">u64</a>&gt;</code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSharedPaths</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-set.html">core::<wbr>flat_<wbr>hash_<wbr>set</a>&lt;<wbr>std::<wbr>string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Side<wbr>File<wbr>Owners</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-map.html">core::<wbr>flat_<wbr>hash_<wbr>map</a>&lt;<wbr>std::<wbr>string,<wbr> std::<wbr>vector&lt;<wbr><a href="../asset-types.html#symbol-asset-id">asset_<wbr>id</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSnapshotDue</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Snapshot<wbr>Holds</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Stale<wbr>Fingerprint</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Sub<wbr>Asset<wbr>Claims</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-map.html">core::<wbr>flat_<wbr>hash_<wbr>map</a>&lt;<wbr>asset_<wbr>id,<wbr> <a href="asset-database-sub-asset-claim.html">sub_<wbr>asset_<wbr>claim</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTaken</code></td><td><code class="signature">std::vector&lt;<a href="asset-database-taken-uuid.html">taken_uuid</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTypes</code></td><td><code class="signature"><span class="k">const</span> <a href="../asset-type-registry/asset-type-registry.html">asset_<wbr>type_<wbr>registry</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `add_file` {#function-add-file}

<div class="function-declaration" id="function-add-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; add_file(
    std::string_view assetPath,
    <a href="../asset-database.html#symbol-meta-policy">meta_policy</a> policy = meta_policy::CREATE_IF_MISSING);</code></pre></div>

<p>Registers a source that exists on disk but was not scanned yet, or retries a source that a scan excluded as <code>META_INVALID</code> or <code>DUPLICATE_UUID</code>. A repair keeps the family whose uuid the sidecar names. The transient record goes only on success. <code>REQUIRE_EXISTING</code> gives <code>NOT_FOUND</code> for a missing sidecar. <code>MATCH_REFUSED_UUID</code> gives <code>ALREADY_EXISTS</code> if a scan set the file aside and its sidecar is unreadable or no longer declares the same uuid. <code>NOT_FOUND</code> when the file is missing, <code>ALREADY_EXISTS</code> when it is known, <code>INVALID_ARGUMENT</code> when the path leaves its mount (&quot;assets://../x&quot;, an absolute path), is inside the cache, or has no .meta and a name that is not portable (the answer <code>create_asset</code> and <code>move_asset</code> give). A sub-asset whose uuid in an existing .meta is already taken gets no record (<code>WARN</code>). A file whose .meta carries the uuid of an asset whose own source is gone is that asset, moved or renamed with its meta outside the editor: its record and sub-assets are re-pointed to the new path and its uuid is returned. Sub-assets the records know and the moved meta lacks are written into it. A move repairs nothing: a source whose import had failed, or whose meta lists a sub-asset uuid that another asset has now, is stale and is imported once more. <code>DUPLICATE_UUID</code> when the uuid&#x27;s source is still there (a copy), when the uuid is a sub-asset&#x27;s, or when either mount is read-only; the message names the asset that has the uuid and what to do. Either of the two files can be the one to keep, and the message says how to keep each, except that the file of a read-only mount or of a sub-asset is not for removing: this file&#x27;s .meta is. When another file has taken the asset&#x27;s path, this file may be the asset: the message says to keep both and restart, since the next <code><a href="#function-scan-1">scan</a>()</code> tells them apart. A source whose .meta a scan could not read still keeps its uuid against copies, also once the .meta is repaired.</p>

#### `add_import_warning` {#function-add-import-warning}

<div class="function-declaration" id="function-add-import-warning-1"><pre><code><span class="k">void</span> add_import_warning(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    <a href="../../core/types.html#symbol-u64">u64</a> attempt,
    std::string warning);</code></pre></div>

<p>Appends a warning from a follow-up such as prefab generation to a primary source&#x27;s in-memory diagnostics. A later import supersedes that attempt and its warnings.</p>

#### `add_mount` {#function-add-mount}

<div class="function-declaration" id="function-add-mount-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add_mount(
    std::string_view mountName,
    std::string_view rootPath);</code></pre></div>

<p>Adds a mount over a directory of the database&#x27;s file system. <code>ALREADY_EXISTS</code> for a repeated name, <code>INVALID_ARGUMENT</code> for an empty one. Mounts are scanned in the order they were added.</p>

<div class="function-declaration" id="function-add-mount-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add_mount(
    std::string_view mountName,
    std::string_view rootPath,
    <a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> &amp;fileSystem,
    <span class="k">bool</span> readOnly,
    std::function&lt;<a href="../asset-database.html#symbol-meta-access">meta_access</a>(std::string_view)&gt; pathAccess = {});</code></pre></div>

<p>Adds a mount over a directory of another file system, which must outlive the database: the engine&#x27;s content is mounted this way, read-only. A read-only mount is never written: a missing or unreadable meta leaves its record <code>META_INVALID</code>, a meta naming no registered importer leaves it <code>NO_IMPORTER</code>, each logged as an error naming the meta; <code>add_file</code> of a file without its meta is <code>META_INVALID</code>; every edit of its assets is refused with <code>PERMISSION_DENIED</code>. Its uuids are claimed before a writable mount&#x27;s, so a project copy of one of its files with the meta is the <code>DUPLICATE_UUID</code>. <code>move_asset</code> between mounts on different file systems is <code>INVALID_ARGUMENT</code>. A mixed mount can supply <code>pathAccess</code> to apply the policy of each root to its relative paths. It must outlive the mount and must not call the database. Errors as the other form.</p>

#### `advance_deferred` {#function-advance-deferred}

<div class="function-declaration" id="function-advance-deferred-1"><pre><code><span class="k">void</span> advance_deferred(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; ids);</code></pre></div>

<p>Puts the deferred sources among <code>ids</code> (a sub-asset stands for its source) at the head of the list, for something that needs them soon and can wait for its turn.</p>

#### `asset_path_of` {#function-asset-path-of}

<div class="function-declaration" id="function-asset-path-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;std::string&gt; asset_path_of(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>&quot;mount://relative#sub&quot; of a record.</p>

#### `cache` {#function-cache}

<div class="function-declaration" id="function-cache-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../asset-cache/asset-cache.html">asset_cache</a> *cache() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The cache opened by <code><a href="#function-open-1">open</a>()</code>, or <code>nullptr</code>.</p>

#### `capture_folder` {#function-capture-folder}

<div class="function-declaration" id="function-capture-folder-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="asset-database-folder-records.html">folder_records</a>&gt; capture_folder(
    std::string_view assetPath) <span class="k">const</span>;</code></pre></div>

<p>Captures the records under a writable project folder, including parts and claims. Main thread only. The caller checks the actual folder without following links.</p>

#### `capture_missing_asset` {#function-capture-missing-asset}

<div class="function-declaration" id="function-capture-missing-asset-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;std::vector&lt;std::byte&gt;&gt; capture_missing_asset(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Captures a primary whose file is absent, its children and its optional .meta for undo. The watcher need not have run. Of a shadowed primary (<code>is_shadowed</code>) only the records are captured. Main thread only. The result is opaque and valid only within this database.</p>

#### `check_folder_restore` {#function-check-folder-restore}

<div class="function-declaration" id="function-check-folder-restore-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; check_folder_restore(
    <span class="k">const</span> <a href="asset-database-folder-records.html">folder_records</a> &amp;folder) <span class="k">const</span>;</code></pre></div>

<p>Checks whether another live source holds the folder or one of its saved ids. Returns <code>ALREADY_EXISTS</code> with that source&#x27;s path. A missing record does not occupy a place. Main thread only. The caller checks unregistered files separately.</p>

#### `collect_dependents` {#function-collect-dependents}

<div class="function-declaration" id="function-collect-dependents-1"><pre><code><span class="k">void</span> collect_dependents(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; roots,
    std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; &amp;outOrdered) <span class="k">const</span>;</code></pre></div>

<p>Transitive dependents including the roots, depth ascending, deduplicated.</p>

#### `contains` {#function-contains}

<div class="function-declaration" id="function-contains-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> contains(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Allocation-free lookups for the load path (<code><a href="../asset-source/cache-asset-source.html">cache_asset_source</a></code> asks on every job): whether a record exists, its cooked type (nullopt when unknown or never imported) and its status.</p>

#### `create_asset` {#function-create-asset}

<div class="function-declaration" id="function-create-asset-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; create_asset(
    std::string_view assetPath,
    std::string_view importerId,
    std::span&lt;<span class="k">const</span> std::byte&gt; initialBytes);</code></pre></div>

<p>Writes a new source and its .meta with the given importer, then registers it. The source is removed again when its .meta cannot be written; <code>INVALID_ARGUMENT</code> when the path leaves its mount or one of its names is not portable (<code>core::vfs::path_utils::is_portable_name</code>), before anything is written.</p>

#### `defer_copies` {#function-defer-copies}

<div class="function-declaration" id="function-defer-copies-1"><pre><code><span class="k">void</span> defer_copies(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; sources,
    <a href="../asset-types.html#symbol-asset-id">asset_id</a> boundary);</code></pre></div>

<p>Starts deferred imports of just these newly registered primary ids in order. No other list may be active. Unless <code>null</code>, <code>boundary</code> starts a separate batch after the sources it needs. Main thread.</p>

#### `defer_stale_imports` {#function-defer-stale-imports}

<div class="function-declaration" id="function-defer-stale-imports-1"><pre><code><span class="k">void</span> defer_stale_imports();</code></pre></div>

<p>Lists every stale source for a later import, smallest file first, in place of an <code><a href="#function-import-stale-1">import_stale</a>()</code>. They stay stale until <code><a href="#function-import-deferred-1">import_deferred</a>()</code> reaches them, <code><a href="#function-import-deferred-for-1">import_deferred_for</a>()</code> is told that something needs one now, or any <code><a href="#function-import-1">import</a>()</code> names one. A source leaves the list when its import is tried, also when it fails or cannot run because the file has gone, so the list always ends. A source that a scan found it lost a sub-asset to another goes first: the snapshot waits for its import. <code><a href="#function-delete-assets-1">delete_assets</a>()</code> takes what it deletes off the list, and it counts as done. A <code><a href="#function-write-meta-1">write_meta</a>()</code> that changes the importer or a setting takes the source off the list as well, for its caller or hot reload to import. A dependency cycle with a listed source in it is not one yet: <code>CYCLIC_DEPENDENCY</code> waits until the source is imported and its new dependencies are known. The import log is written once, when the last one is done, with every failure since this call, and so is the snapshot, which is also saved now and then on the way.</p>

#### `deferred_imports` {#function-deferred-imports}

<div class="function-declaration" id="function-deferred-imports-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="deferred-import-progress.html">deferred_import_progress</a> deferred_imports() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `deferred_used_by` {#function-deferred-used-by}

<div class="function-declaration" id="function-deferred-used-by-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; deferred_used_by(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;root) <span class="k">const</span>;</code></pre></div>

<p>The deferred sources that an asset and everything it uses need, as far as that is known: what a deferred source uses shows once it is imported, so ask again after an import. Empty when nothing it uses waits.</p>

#### `delete_asset` {#function-delete-asset}

<div class="function-declaration" id="function-delete-asset-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; delete_asset(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

<p>Deletes the source, its .meta, its blobs and its records. Of a shadowed asset (<code>is_shadowed</code>) only its records and blobs go: the files at its path belong to the other asset.</p>

#### `delete_assets` {#function-delete-assets}

<div class="function-declaration" id="function-delete-assets-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; delete_assets(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; ids,
    <a href="deleted-source-keeper.html">deleted_source_keeper</a> *keeper = nullptr,
    <span class="k">bool</span> *outUnchanged = nullptr);</code></pre></div>

<p>Deletes distinct primary assets together. An empty list, a repeated or unknown id, a sub-asset or a read-only mount fails before any removal. A file failure rolls back the group and reports any failed recovery. Success rebuilds the indexes once and requests a single snapshot. <code>keeper</code> gets each source file in place of its removal (<code><a href="deleted-source-keeper.html">deleted_source_keeper</a></code>). <code>outUnchanged</code> is <code>true</code> only on a refusal before any change or after all staged files were restored.</p>

#### `dependencies_of` {#function-dependencies-of}

<div class="function-declaration" id="function-dependencies-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; dependencies_of(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

#### `dependency_closure` {#function-dependency-closure}

<div class="function-declaration" id="function-dependency-closure-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt;&gt; dependency_closure(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; roots) <span class="k">const</span>;</code></pre></div>

<p>The roots plus everything they depend on, transitively, in uuid order. <code>NOT_FOUND</code> (assets) when a root is unknown.</p>

#### `dependents_of` {#function-dependents-of}

<div class="function-declaration" id="function-dependents-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; dependents_of(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

#### `discard_folder` {#function-discard-folder}

<div class="function-declaration" id="function-discard-folder-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;std::string&gt; discard_folder(
    <span class="k">const</span> <a href="asset-database-folder-records.html">folder_records</a> &amp;folder);</code></pre></div>

<p>Permanent deletion. Moves a folder into private staging beside it before removing anything. After the move it stays deleted. A nonempty success message names a partial purge for the next project start to finish. A failed move changes no project source.</p>

#### `file_path_of` {#function-file-path-of}

<div class="function-declaration" id="function-file-path-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;std::string&gt; file_path_of(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Path of a record&#x27;s source inside its mount&#x27;s file system.</p>

#### `find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="asset-record.html">asset_record</a>&gt; find(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

#### `find_by_file_path` {#function-find-by-file-path}

<div class="function-declaration" id="function-find-by-file-path-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; find_by_file_path(
    std::string_view filePath) <span class="k">const</span>;</code></pre></div>

<p>The primary whose source is the given path of the database&#x27;s file system (&quot;assets/a.png&quot;); mounts over another file system are not searched.</p>

#### `find_by_path` {#function-find-by-path}

<div class="function-declaration" id="function-find-by-path-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; find_by_path(
    std::string_view assetPath) <span class="k">const</span>;</code></pre></div>

#### `forget_left_out` {#function-forget-left-out}

<div class="function-declaration" id="function-forget-left-out-1"><pre><code><span class="k">void</span> forget_left_out(
    std::span&lt;<span class="k">const</span> std::string&gt; assetPaths);</code></pre></div>

<p>Files at these asset paths are gone. The ones that a scan or <code><a href="#function-add-file-1">add_file</a>()</code> had left out as copies are forgotten, so that a file which comes to such a path later is not taken for the copy. The hot reload controller calls it with the sources the watcher reports removed.</p>

#### `has_open_batch` {#function-has-open-batch}

<div class="function-declaration" id="function-has-open-batch-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_open_batch() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while importers are running or a caller holds snapshot writes for a batch of edits. The hold covers the gaps between files when an import spans several frames. Main thread only.</p>

#### `hold_cycle_check` {#function-hold-cycle-check}

<div class="function-declaration" id="function-hold-cycle-check-1"><pre><code><span class="k">void</span> hold_cycle_check() <span class="k">noexcept</span>;</code></pre></div>

<p>Postpones the check for dependency cycles that <code><a href="#function-add-file-1">add_file</a>()</code> asks for when it finds a source moved, until the matching <code><a href="#function-release-cycle-check-1">release_cycle_check</a>()</code>. Nests. Main thread. For a caller that adds many files in one go (hot reload after a folder was renamed): the check walks every record, so one per file costs the whole project each time. Until the release, a moved member of a cycle reads <code>OK</code>.</p>

#### `hold_snapshot` {#function-hold-snapshot}

<div class="function-declaration" id="function-hold-snapshot-1"><pre><code><span class="k">void</span> hold_snapshot() <span class="k">noexcept</span>;</code></pre></div>

<p>Postpones the snapshot writes of the edits that follow until the matching <code><a href="#function-release-snapshot-1">release_snapshot</a>()</code>, which then writes once when any edit asked for one. Nests. Main thread. For a caller that makes many edits in one go (hot reload after a branch switch): the snapshot holds every record, so one write per edit costs the whole project each time.</p>

#### `import` {#function-import}

<div class="function-declaration" id="function-import-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="import-report.html">import_report</a>&gt; import(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; ids,
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> &amp;jobs);</code></pre></div>

<p>Imports the sources of the given ids (sub-asset ids import their primary), one job per source, writes blobs into the cache and merges the results. A failing source is recorded <code>IMPORT_FAILED</code> and keeps its previous blobs; the call itself fails only with <code>INVALID_STATE</code> before <code><a href="#function-open-1">open</a>()</code>. The cached files of a source are replaced only once all of them are written, so a write that fails replaces none. A source whose meta gives a sub-asset it produces the uuid of another asset, or one uuid twice, is refused with <code>DUPLICATE_UUID</code> and nothing of it is written. A call with nothing to import writes no import log and no snapshot.</p>

#### `import_deferred` {#function-import-deferred}

<div class="function-declaration" id="function-import-deferred-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="import-report.html">import_report</a>&gt; import_deferred(
    <span class="k">const</span> <a href="deferred-import-limits.html">deferred_import_limits</a> &amp;limits,
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> &amp;jobs);</code></pre></div>

<p>Imports the next batch of the list, all its sources side by side. An empty report when none waits. Failures are logged as <code><a href="#function-import-1">import</a>()</code> logs them, and the warnings are logged too. <code>INVALID_STATE</code> before <code><a href="#function-open-1">open</a>()</code>.</p>

#### `import_deferred_closure` {#function-import-deferred-closure}

<div class="function-declaration" id="function-import-deferred-closure-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="import-report.html">import_report</a>&gt; import_deferred_closure(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;root,
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> &amp;jobs);</code></pre></div>

<p><code><a href="#function-import-deferred-for-1">import_deferred_for</a>()</code> for an asset and everything it uses, directly or not: imports what <code><a href="#function-deferred-used-by-1">deferred_used_by</a>()</code> names, round by round, until nothing it uses waits any more.</p>

#### `import_deferred_for` {#function-import-deferred-for}

<div class="function-declaration" id="function-import-deferred-for-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="import-report.html">import_report</a>&gt; import_deferred_for(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; ids,
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> &amp;jobs);</code></pre></div>

<p>Imports the deferred sources among <code>ids</code> now, side by side, and nothing else; costs next to nothing when there are none. The caller waits for it: large files are named in the log first. Otherwise as <code><a href="#function-import-deferred-1">import_deferred</a>()</code>.</p>

#### `import_stale` {#function-import-stale}

<div class="function-declaration" id="function-import-stale-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="import-report.html">import_report</a>&gt; import_stale(
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> &amp;jobs);</code></pre></div>

<p>Imports every stale primary.</p>

#### `importers` {#function-importers}

<div class="function-declaration" id="function-importers-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../asset-importer/importer-registry.html">importer_registry</a> &amp;importers() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The importers the database imports with, as they are registered now.</p>

#### `importing_copies` {#function-importing-copies}

<div class="function-declaration" id="function-importing-copies-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> importing_copies() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the active list belongs to a newly published copy. Main thread only.</p>

#### `is_cache_path` {#function-is-cache-path}

<div class="function-declaration" id="function-is-cache-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_cache_path(
    std::string_view filePath) <span class="k">const</span>;</code></pre></div>

<p>True when <code>filePath</code>, a path of the database&#x27;s own file system, is the cache root given to <code><a href="#function-open-1">open</a>()</code> or lies inside it. The snapshot, the import log and the cooked blobs live there and are never sources, also when a mount&#x27;s root holds the cache (an assets folder outside the project is mounted as the whole file system, with the cache inside it): <code><a href="#function-scan-1">scan</a>()</code> and hot reload skip such a file, and <code><a href="#function-add-file-1">add_file</a>()</code>, <code><a href="#function-create-asset-1">create_asset</a>()</code> and <code><a href="#function-move-asset-1">move_asset</a>()</code> refuse it with <code>INVALID_ARGUMENT</code>. The path is compared exactly, letter case included. False before <code><a href="#function-open-1">open</a>()</code>, and always for a cache opened at the root of the file system. Main thread.</p>

#### `is_editor_path` {#function-is-editor-path}

<div class="function-declaration" id="function-is-editor-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_editor_path(
    std::string_view filePath) <span class="k">const</span>;</code></pre></div>

<p>True when <code>filePath</code>, a path of the database&#x27;s own file system, holds files of the editor&#x27;s own: it is a cache path (<code>is_cache_path</code>), or the folder &quot;.conjure&quot; at the root of a mount or something inside it, where an assets folder that is the project folder has the undo history&#x27;s files and the rescued ones. <code><a href="#function-scan-1">scan</a>()</code>, <code><a href="#function-add-file-1">add_file</a>()</code>, <code><a href="#function-create-asset-1">create_asset</a>()</code>, <code><a href="#function-move-asset-1">move_asset</a>()</code> and hot reload treat such a file as a cache file. The rule for &quot;.conjure&quot; holds for every mount, also one over another file system, and ignores letter case. Main thread.</p>

#### `is_import_deferred` {#function-is-import-deferred}

<div class="function-declaration" id="function-is-import-deferred-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_import_deferred(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>True while the import of the asset&#x27;s source is deferred. A sub-asset answers for its source, also one that only the source&#x27;s meta lists, because the last import did not produce it.</p>

#### `is_open` {#function-is-open}

<div class="function-declaration" id="function-is-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_open() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `is_shadowed` {#function-is-shadowed}

<div class="function-declaration" id="function-is-shadowed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_shadowed(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Whether the asset is <code>MISSING_SOURCE</code> and another asset has its path now (a new file with a uuid of its own took the place of the lost one). What is on disk at the path belongs to the other asset.</p>

#### `is_stale` {#function-is-stale}

<div class="function-declaration" id="function-is-stale-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_stale(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>True when the asset&#x27;s source needs an import (a sub-asset answers for its source). Any thread.</p>

#### `last_import` {#function-last-import}

<div class="function-declaration" id="function-last-import-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="import-diagnostics.html">import_diagnostics</a> last_import(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>A copy of the last import messages for this source or a sub-asset&#x27;s source. Empty for an unknown asset or until the first import in this database session. A scan preserves them by source uuid.</p>

#### `mark_source_missing` {#function-mark-source-missing}

<div class="function-declaration" id="function-mark-source-missing-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; mark_source_missing(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

<p>Marks a primary (and its sub-assets) <code>MISSING_SOURCE</code> without a full scan: the hot reload controller calls it when the watcher reports the source file removed, so later loads fail with <code>NOT_FOUND</code> while an already loaded payload stays loaded. <code>NOT_FOUND</code> for an unknown id; a sub-asset id marks its primary.</p>

#### `mark_source_present` {#function-mark-source-present}

<div class="function-declaration" id="function-mark-source-present-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; mark_source_present(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

<p>Reverses <code><a href="#function-mark-source-missing-1">mark_source_missing</a>()</code> once the source file exists again (the file was moved back or re-created): the status returns to <code>OK</code> (or <code>NO_IMPORTER</code>), the size and write time are refreshed and the source is stale if its content changed. <code>NOT_FOUND</code> for an unknown id or when the file is still absent.</p>

#### `mounts` {#function-mounts}

<div class="function-declaration" id="function-mounts-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="asset-mount.html">asset_mount</a>&gt; mounts() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `move_asset` {#function-move-asset}

<div class="function-declaration" id="function-move-asset-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; move_asset(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    std::string_view newAssetPath);</code></pre></div>

<p>Renames the source and its .meta; the uuid and every sub-asset uuid are kept. <code>INVALID_ARGUMENT</code> when the new path leaves its mount or one of its names is not portable (<code>core::vfs::path_utils::is_portable_name</code>), before anything is moved.</p>

#### `move_folder` {#function-move-folder}

<div class="function-declaration" id="function-move-folder-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; move_folder(
    <span class="k">const</span> <a href="asset-database-folder-records.html">folder_records</a> &amp;folder,
    <span class="k">bool</span> restore,
    <span class="k">const</span> std::function&lt;<a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt;()&gt; &amp;move);</code></pre></div>

<p>Checks ownership before calling <code>move</code> once on the main thread. The callback must only move the tree, leaving it in place on failure. On success detaches the records, or puts them back for a restore. The move does not import. A watcher may subsequently reimport a model whose side files have appeared again. A failed check or move leaves records alone.</p>

#### `move_folders` {#function-move-folders}

<div class="function-declaration" id="function-move-folders-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; move_folders(
    std::span&lt;<span class="k">const</span> <a href="asset-database-folder-records.html">folder_records</a> *<span class="k">const</span>&gt; folders,
    <span class="k">bool</span> restore,
    <span class="k">const</span> std::function&lt;<a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt;()&gt; &amp;move,
    <span class="k">bool</span> undoCopies = false);</code></pre></div>

<p>The same for several captured trees at once: either all of their records change or none do, and the index file is written once. A single file counts as a tree. The trees must belong to one mount, and none may lie inside another. With <code>undoCopies</code>, a successful removal can also take back a deferred copy list, but only if these trees own every waiting source.</p>

#### `next_deferred` {#function-next-deferred}

<div class="function-declaration" id="function-next-deferred-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; next_deferred(
    <span class="k">const</span> <a href="deferred-import-limits.html">deferred_import_limits</a> &amp;limits) <span class="k">const</span>;</code></pre></div>

<p>The sources the next <code><a href="#function-import-deferred-1">import_deferred</a>()</code> with these limits imports, in order, so that the largest can be named to the person before the import holds up the frame. Empty when none waits.</p>

#### `open` {#function-open}

<div class="function-declaration" id="function-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; open(
    std::string_view cacheRoot,
    std::string_view platform);</code></pre></div>

<p>Opens the cache under <code>cacheRoot</code> for a platform and loads the <code>db.bin</code> snapshot when it is valid: one written with fewer mounts is, when they are the first ones configured, in the same order. Must precede <code><a href="#function-scan-1">scan</a>()</code>.</p>

#### `owners_of_side_file` {#function-owners-of-side-file}

<div class="function-declaration" id="function-owners-of-side-file-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; owners_of_side_file(
    std::string_view assetPath) <span class="k">const</span>;</code></pre></div>

#### `platform` {#function-platform}

<div class="function-declaration" id="function-platform-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view platform() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `read_meta` {#function-read-meta}

<div class="function-declaration" id="function-read-meta-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../asset-meta/asset-meta.html">asset_meta</a>&gt; read_meta(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Reads the .meta of a primary (or of a sub-asset&#x27;s primary).</p>

#### `record_count` {#function-record-count}

<div class="function-declaration" id="function-record-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-usize">usize</a> record_count() <span class="k">const</span>;</code></pre></div>

#### `records` {#function-records}

<div class="function-declaration" id="function-records-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="asset-record.html">asset_record</a>&gt; records() <span class="k">const</span>;</code></pre></div>

#### `refresh_source` {#function-refresh-source}

<div class="function-declaration" id="function-refresh-source-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; refresh_source(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

<p>Takes the size, the write time and the content hash of a <code>NO_IMPORTER</code> source from its file, as a scan would. The hot reload controller calls it for a saved file that no importer reads, which has nothing to import. A file of more than 16 MB gets the hash 0, and the next scan hashes it: this runs inside a frame. <code>INVALID_STATE</code> for a record in another state, <code>NOT_FOUND</code> without a record or a file.</p>

#### `release_cycle_check` {#function-release-cycle-check}

<div class="function-declaration" id="function-release-cycle-check-1"><pre><code><span class="k">void</span> release_cycle_check();</code></pre></div>

<p>Ends one <code><a href="#function-hold-cycle-check-1">hold_cycle_check</a>()</code>. The last one runs the check when a moved source asked for it.</p>

#### `release_snapshot` {#function-release-snapshot}

<div class="function-declaration" id="function-release-snapshot-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; release_snapshot();</code></pre></div>

<p>Ends one <code><a href="#function-hold-snapshot-1">hold_snapshot</a>()</code>. The last one writes the snapshot when an edit asked for it meanwhile, and returns that write&#x27;s error; the edits themselves are not undone by it.</p>

#### `relocate_sources` {#function-relocate-sources}

<div class="function-declaration" id="function-relocate-sources-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; relocate_sources(
    std::span&lt;<span class="k">const</span> std::pair&lt;std::string, std::string&gt;&gt; paths,
    std::span&lt;<span class="k">const</span> std::string&gt; rewritten,
    <span class="k">const</span> std::function&lt;<a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt;()&gt; &amp;move);</code></pre></div>

<p>Moves project sources and their side files as one editor operation. Names are relative to assets://. The main-thread callback moves the entries and their metadata on disk, or restores the old layout on failure. It must not reenter the database. Publishes all new paths together on success and flags rewritten sources for the next import.</p>

#### `remember_taken_uuid` {#function-remember-taken-uuid}

<div class="function-declaration" id="function-remember-taken-uuid-1"><pre><code><span class="k">void</span> remember_taken_uuid(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    std::string_view originalPath);</code></pre></div>

<p>Remembers that a copy took over the uuid of a primary whose own source, at <code>originalPath</code> (an asset path), and its .meta had gone. The hot reload controller calls it; a <code><a href="#function-scan-1">scan</a>()</code> that gives a uuid to a file it knows for a copy remembers the same. The snapshot saves it, so the source gets the uuid back when it returns to that path with its own .meta: from the hot reload controller while the editor is open, else from the next <code><a href="#function-scan-1">scan</a>()</code>. It ends when the asset is at that path again, however it came there, when <code><a href="#function-move-asset-1">move_asset</a>()</code> moves it, and at the first <code><a href="#function-scan-1">scan</a>()</code> that finds no record of the uuid (the asset was deleted, and the delete was not undone). It also ends once the copy is the file people work on: a <code><a href="#function-scan-1">scan</a>()</code> notes what the copy holds, and a later one that finds other content there, and the source still away, ends it. An asset keeps the last 8 such paths.</p>

#### `request_cache_repair` {#function-request-cache-repair}

<div class="function-declaration" id="function-request-cache-repair-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; request_cache_repair(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id);</code></pre></div>

<p>Main thread. Marks a source whose cached payload failed validation, including any of its parts. Saves the request for the next import or start. A failed snapshot write drops the new request.</p>

#### `restore_missing_asset` {#function-restore-missing-asset}

<div class="function-declaration" id="function-restore-missing-asset-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; restore_missing_asset(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    std::string_view assetPath,
    std::span&lt;<span class="k">const</span> std::byte&gt; backup);</code></pre></div>

<p>Restores the captured family as <code>MISSING_SOURCE</code> and its original .meta if present. Never creates a source. An older missing record can wait at the same path. Refuses a file, sidecar, live record or new uuid owner; records captured from a shadowed primary come back beside whatever is at the path. Main thread only.</p>

#### `revision` {#function-revision}

<div class="function-declaration" id="function-revision-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> revision() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A number that is different after every change to the records: one added or removed, or a new path, type, status or display name. Whoever keeps a list built from <code><a href="#function-records-1">records</a>()</code> (the Assets panel) reads it first and builds the list again only when it is not the number the list was built at. Equal numbers mean equal records. A scan, or an import that ran, gives a new number also when it changed nothing, so a new number promises no difference. Whether a source is stale is not part of it, and neither is the type registry: a module that loads or unloads changes what a type is called and changes no record, so a list that shows that has to notice it itself. Any thread, no lock.</p>

#### `save_snapshot` {#function-save-snapshot}

<div class="function-declaration" id="function-save-snapshot-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; save_snapshot() <span class="k">const</span>;</code></pre></div>

<p>Persists the records to &lt;<code>cacheRoot</code>&gt;/db.bin. Purely a cache; rebuilt when missing. Writes now, with or without a <code><a href="#function-hold-snapshot-1">hold_snapshot</a>()</code>.</p>

#### `scan` {#function-scan}

<div class="function-declaration" id="function-scan-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="scan-report.html">scan_report</a>&gt; scan();</code></pre></div>

<p>Walks every mount, creates missing .meta files, applies the duplicate-uuid policy, hashes changed sources, marks removed sources <code>MISSING_SOURCE</code>, computes the stale set, deletes leftover *.tmp blobs and saves the snapshot. A uuid that two sources declare stays with a read-only mount&#x27;s source, then with the asset that had it before the scan while its source is at its path and its meta still declares it or cannot be read (so a copy made with its meta is the one excluded). A source that lost its uuid to a copy (<code>remember_taken_uuid</code>) counts as that asset when it is back at its path with its own .meta, and is owed an import. Then the uuid is with the one asked first: by mount, then the shorter path, then the path that sorts first (a copy nearly always has the longer name). When the asset&#x27;s source has left its path, a file that the last scan left out as a copy is asked after one it did not know (the snapshot keeps those records). A path whose asset another file declares now, while its own meta declares another uuid, holds a new asset that inherits nothing: the asset was moved with its meta. The records keep their path order. A scan that finds a source owed an import for a sub-asset it lost leaves the snapshot to that import. A .meta that cannot be written leaves its record <code>META_INVALID</code> (retried by the next scan) instead of failing the scan. So does a source without a .meta whose path has a name that is not portable (<code>path_utils::is_portable_name</code>): it gets no .meta, and a <code>WARN</code> names the file and says whether to rename it or its folder. <code>INVALID_STATE</code> before <code><a href="#function-open-1">open</a>()</code>.</p>

#### `set_importer` {#function-set-importer}

<div class="function-declaration" id="function-set-importer-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_importer(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    std::string_view importerId);</code></pre></div>

<p>Makes a registered importer the one a primary&#x27;s .meta names (&quot;import as&quot;): the way to import a file with an importer that reads its format without claiming its extension, such as a .glb as collision geometry instead of a render model. The meta takes the importer&#x27;s version and default settings, since the previous importer&#x27;s settings mean nothing to it, and the asset is stale until its next import; its uuid is kept. Naming the importer the meta already has changes nothing. <code>NO_IMPORTER</code> for an id that is not registered; otherwise the errors of <code>read_meta</code> and <code>write_meta</code>.</p>

#### `side_files_of` {#function-side-files-of}

<div class="function-declaration" id="function-side-files-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;std::string&gt; side_files_of(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

<p>Paths watched by a source, including external resources without asset IDs.</p>

#### `stale_ids` {#function-stale-ids}

<div class="function-declaration" id="function-stale-ids-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; stale_ids() <span class="k">const</span>;</code></pre></div>

<p>The primaries whose source needs an import, in record order. <code><a href="#function-scan-1">scan</a>()</code> checks every source; an edit of one asset (an import, <code>add_file</code>, <code>write_meta</code>, a source marked missing or present) checks that asset&#x27;s source only, and every source again when the registered importers or asset types have changed since the last full check. Any thread.</p>

#### `status_of` {#function-status-of}

<div class="function-declaration" id="function-status-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../asset-database.html#symbol-asset-record-status">asset_record_status</a>&gt; status_of(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

#### `stop_deferring_imports` {#function-stop-deferring-imports}

<div class="function-declaration" id="function-stop-deferring-imports-1"><pre><code><span class="k">void</span> stop_deferring_imports();</code></pre></div>

<p>Ends the deferral early: writes the import log and the snapshot for what was imported. What still waited stays stale, for the next start to import. Nothing when no deferral is going on.</p>

#### `type_of` {#function-type-of}

<div class="function-declaration" id="function-type-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../asset-types.html#symbol-asset-type-id">asset_type_id</a>&gt; type_of(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

#### `types` {#function-types}

<div class="function-declaration" id="function-types-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../asset-type-registry/asset-type-registry.html">asset_type_registry</a> &amp;types() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `vfs` {#function-vfs}

<div class="function-declaration" id="function-vfs-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> &amp;vfs() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The database&#x27;s own file system: the cache, the snapshot and the mounts added without one. A record&#x27;s source lives in its mount&#x27;s file system (<code><a href="#function-mounts-1">mounts</a>()</code>[<code>record.mountIndex</code>].<code>fileSystem</code>).</p>

#### `was_uuid_taken_from` {#function-was-uuid-taken-from}

<div class="function-declaration" id="function-was-uuid-taken-from-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> was_uuid_taken_from(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    std::string_view assetPath) <span class="k">const</span>;</code></pre></div>

<p>Whether a copy took the uuid from a source at <code>assetPath</code> that has not come back since.</p>

#### `write_meta` {#function-write-meta}

<div class="function-declaration" id="function-write-meta-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; write_meta(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    <span class="k">const</span> <a href="../asset-meta/asset-meta.html">asset_meta</a> &amp;meta);</code></pre></div>

<p>Writes the .meta of a primary and refreshes the record (settings hash, importer). A changed uuid is refused with <code>INVALID_ARGUMENT</code> and logged: it would orphan references. A sub-asset the last import dropped (no blob) gets no record back from the meta. An imported primary switched to another importer is stale until its next import, even when both importers share a version and settings.</p>

### Private

#### `apply_import_results` {#function-apply-import-results}

<div class="function-declaration" id="function-apply-import-results-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; apply_import_results(
    std::vector&lt;<a href="../asset-database.html">source_job</a>&gt; &amp;jobs,
    <a href="import-report.html">import_report</a> &amp;report);</code></pre></div>

#### `begin_deferred` {#function-begin-deferred}

<div class="function-declaration" id="function-begin-deferred-1"><pre><code><span class="k">void</span> begin_deferred(
    std::optional&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; boundary);</code></pre></div>

#### `check_folders_restore` {#function-check-folders-restore}

<div class="function-declaration" id="function-check-folders-restore-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; check_folders_restore(
    std::span&lt;<span class="k">const</span> <a href="asset-database-folder-records.html">folder_records</a> *<span class="k">const</span>&gt; folders) <span class="k">const</span>;</code></pre></div>

#### `compute_stale` {#function-compute-stale}

<div class="function-declaration" id="function-compute-stale-1"><pre><code><span class="k">void</span> compute_stale(
    <span class="k">const</span> std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; *only);</code></pre></div>

#### `deferred_among` {#function-deferred-among}

<div class="function-declaration" id="function-deferred-among-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; deferred_among(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; ids) <span class="k">const</span>;</code></pre></div>

#### `detect_cycles_locked` {#function-detect-cycles-locked}

<div class="function-declaration" id="function-detect-cycles-locked-1"><pre><code><span class="k">void</span> detect_cycles_locked();</code></pre></div>

#### `end_taken_uuids` {#function-end-taken-uuids}

<div class="function-declaration" id="function-end-taken-uuids-1"><pre><code><span class="k">void</span> end_taken_uuids(
    <span class="k">const</span> <a href="../../core/containers/flat-hash-map/flat-hash-map.html">core::flat_hash_map</a>&lt;asset_id, std::string&gt; &amp;heldAt);</code></pre></div>

#### `ensure_open` {#function-ensure-open}

<div class="function-declaration" id="function-ensure-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; ensure_open() <span class="k">const</span>;</code></pre></div>

#### `ensure_writable` {#function-ensure-writable}

<div class="function-declaration" id="function-ensure-writable-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; ensure_writable(
    <a href="../../core/types.html#symbol-u32">u32</a> mountIndex,
    std::string_view relativePath) <span class="k">const</span>;</code></pre></div>

#### `erase_transient_locked` {#function-erase-transient-locked}

<div class="function-declaration" id="function-erase-transient-locked-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> erase_transient_locked(
    <span class="k">const</span> std::string &amp;assetPath,
    <a href="../../core/types.html#symbol-usize">usize</a> owner);</code></pre></div>

<p>Retires the transient record at <code>assetPath</code> and gives the new owner its place ahead of older missing families. The caller rebuilds indexes and graphs when an entry went.</p>

#### `file_path_for` {#function-file-path-for}

<div class="function-declaration" id="function-file-path-for-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string file_path_for(
    <a href="../../core/types.html#symbol-u32">u32</a> mountIndex,
    std::string_view relativePath) <span class="k">const</span>;</code></pre></div>

#### `file_system_of` {#function-file-system-of}

<div class="function-declaration" id="function-file-system-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> &amp;file_system_of(
    <a href="../../core/types.html#symbol-u32">u32</a> mountIndex) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `find_entry_locked` {#function-find-entry-locked}

<div class="function-declaration" id="function-find-entry-locked-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="asset-database-entry.html">entry</a> *find_entry_locked(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-find-entry-locked-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="asset-database-entry.html">entry</a> *find_entry_locked(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">noexcept</span>;</code></pre></div>

#### `forget_taken_uuid` {#function-forget-taken-uuid}

<div class="function-declaration" id="function-forget-taken-uuid-1"><pre><code><span class="k">void</span> forget_taken_uuid(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    std::string_view assetPath);</code></pre></div>

#### `hash_source` {#function-hash-source}

<div class="function-declaration" id="function-hash-source-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> hash_source(
    <a href="../../core/types.html#symbol-u32">u32</a> mountIndex,
    std::string_view relativePath,
    std::span&lt;<span class="k">const</span> std::string&gt; sideFiles) <span class="k">const</span>;</code></pre></div>

#### `hash_source_bytes` {#function-hash-source-bytes}

<div class="function-declaration" id="function-hash-source-bytes-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> hash_source_bytes(
    std::span&lt;<span class="k">const</span> std::byte&gt; primaryBytes,
    std::span&lt;<span class="k">const</span> std::string&gt; sideFiles) <span class="k">const</span>;</code></pre></div>

#### `import_listed` {#function-import-listed}

<div class="function-declaration" id="function-import-listed-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="import-report.html">import_report</a>&gt; import_listed(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; ids,
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> &amp;jobs);</code></pre></div>

#### `import_sources` {#function-import-sources}

<div class="function-declaration" id="function-import-sources-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="import-report.html">import_report</a>&gt; import_sources(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; ids,
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> &amp;jobs,
    <span class="k">bool</span> deferred);</code></pre></div>

<p><code><a href="#function-import-1">import</a>()</code>. <code>deferred</code> leaves the import log and the snapshot to the end of the deferral.</p>

#### `is_editor_source` {#function-is-editor-source}

<div class="function-declaration" id="function-is-editor-source-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_editor_source(
    <a href="../../core/types.html#symbol-u32">u32</a> mountIndex,
    std::string_view relativePath) <span class="k">const</span>;</code></pre></div>

<p>True when that path of a mount names no source but a file of the editor&#x27;s own (<code>is_editor_path</code>): it lies in the mount&#x27;s folder &quot;.conjure&quot;, or in the cache, which only a mount on the database&#x27;s own file system can hold.</p>

#### `judge_cycles` {#function-judge-cycles}

<div class="function-declaration" id="function-judge-cycles-1"><pre><code><span class="k">void</span> judge_cycles();</code></pre></div>

#### `listed_source_owes_refusal` {#function-listed-source-owes-refusal}

<div class="function-declaration" id="function-listed-source-owes-refusal-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> listed_source_owes_refusal() <span class="k">const</span>;</code></pre></div>

#### `load_snapshot` {#function-load-snapshot}

<div class="function-declaration" id="function-load-snapshot-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; load_snapshot();</code></pre></div>

#### `look_up_folders` {#function-look-up-folders}

<div class="function-declaration" id="function-look-up-folders-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="asset-database-folder-lookup.html">folder_lookup</a>&gt; look_up_folders(
    std::span&lt;<span class="k">const</span> <a href="asset-database-folder-records.html">folder_records</a> *<span class="k">const</span>&gt; folders) <span class="k">const</span>;</code></pre></div>

#### `meta_unreadable_locked` {#function-meta-unreadable-locked}

<div class="function-declaration" id="function-meta-unreadable-locked-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> meta_unreadable_locked(
    <span class="k">const</span> <a href="asset-record.html">asset_record</a> &amp;record) <span class="k">const</span>;</code></pre></div>

<p>Whether a source is at the record&#x27;s path whose .meta the last scan could not read (a <code>META_INVALID</code> record is there). The asset&#x27;s own records wait as <code>MISSING_SOURCE</code> until a scan reads the .meta again, also once it is repaired: they are not gone. With <code>mMutex</code> held.</p>

#### `mount_index` {#function-mount-index}

<div class="function-declaration" id="function-mount-index-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt; mount_index(
    std::string_view mountName) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `note_deferred` {#function-note-deferred}

<div class="function-declaration" id="function-note-deferred-1"><pre><code><span class="k">void</span> note_deferred(
    <span class="k">const</span> <a href="import-report.html">import_report</a> &amp;report);</code></pre></div>

#### `note_taken_uuid` {#function-note-taken-uuid}

<div class="function-declaration" id="function-note-taken-uuid-1"><pre><code><span class="k">void</span> note_taken_uuid(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    std::string_view originalPath);</code></pre></div>

#### `owes_refusal` {#function-owes-refusal}

<div class="function-declaration" id="function-owes-refusal-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> owes_refusal() <span class="k">const</span>;</code></pre></div>

#### `persist_snapshot` {#function-persist-snapshot}

<div class="function-declaration" id="function-persist-snapshot-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; persist_snapshot();</code></pre></div>

#### `prefer_restored_family_locked` {#function-prefer-restored-family-locked}

<div class="function-declaration" id="function-prefer-restored-family-locked-1"><pre><code><span class="k">void</span> prefer_restored_family_locked(
    std::optional&lt;<a href="../../core/types.html#symbol-usize">usize</a>&gt; waiting,
    <a href="../../core/types.html#symbol-usize">usize</a> firstNew);</code></pre></div>

#### `rebind_source` {#function-rebind-source}

<div class="function-declaration" id="function-rebind-source-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; rebind_source(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    <a href="../../core/types.html#symbol-u32">u32</a> mountIndex,
    std::string_view relativePath,
    <span class="k">const</span> <a href="../../core/vfs/file-system/vfs-file-stat.html">core::vfs::file_stat</a> &amp;stat,
    <span class="k">const</span> <a href="../asset-meta/asset-meta.html">asset_meta</a> &amp;meta,
    std::string_view beforePin);</code></pre></div>

<p>Re-points the primary <code>id</code> and its sub-assets to the source that carries its meta at a new place or restores it after repair. The record keeps its uuid, cached files and place in the dependency graph. A read failure or a failed write of the importer selected by extension leaves the old record untouched.</p>

#### `rebuild_graphs_locked` {#function-rebuild-graphs-locked}

<div class="function-declaration" id="function-rebuild-graphs-locked-1"><pre><code><span class="k">void</span> rebuild_graphs_locked();</code></pre></div>

#### `rebuild_indexes_locked` {#function-rebuild-indexes-locked}

<div class="function-declaration" id="function-rebuild-indexes-locked-1"><pre><code><span class="k">void</span> rebuild_indexes_locked();</code></pre></div>

#### `recompute_stale` {#function-recompute-stale}

<div class="function-declaration" id="function-recompute-stale-1"><pre><code><span class="k">void</span> recompute_stale();</code></pre></div>

#### `refresh_stale` {#function-refresh-stale}

<div class="function-declaration" id="function-refresh-stale-1"><pre><code><span class="k">void</span> refresh_stale(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; primaries);</code></pre></div>

#### `register_source` {#function-register-source}

<div class="function-declaration" id="function-register-source-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; register_source(
    <a href="../../core/types.html#symbol-u32">u32</a> mountIndex,
    std::string_view relativePath,
    <a href="../asset-database.html#symbol-meta-policy">meta_policy</a> policy);</code></pre></div>

#### `registration_fingerprint` {#function-registration-fingerprint}

<div class="function-declaration" id="function-registration-fingerprint-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> registration_fingerprint() <span class="k">const</span>;</code></pre></div>

#### `run_import` {#function-run-import}

<div class="function-declaration" id="function-run-import-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="import-report.html">import_report</a>&gt; run_import(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; ids,
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> &amp;jobs,
    <span class="k">bool</span> deferred);</code></pre></div>

#### `scan_sources` {#function-scan-sources}

<div class="function-declaration" id="function-scan-sources-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="scan-report.html">scan_report</a>&gt; scan_sources();</code></pre></div>

#### `set_source_status` {#function-set-source-status}

<div class="function-declaration" id="function-set-source-status-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; set_source_status(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    <span class="k">bool</span> present);</code></pre></div>

#### `source_declares` {#function-source-declares}

<div class="function-declaration" id="function-source-declares-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> source_declares(
    <span class="k">const</span> <a href="asset-record.html">asset_record</a> &amp;record) <span class="k">const</span>;</code></pre></div>

<p>Whether the record&#x27;s asset still has its own files: a source at the record&#x27;s path, and a .meta beside it that names the record&#x27;s uuid. Reads both, and takes no lock.</p>

#### `source_of_locked` {#function-source-of-locked}

<div class="function-declaration" id="function-source-of-locked-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../asset-types.html#symbol-asset-id">asset_id</a> source_of_locked(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

#### `stand_in_hash` {#function-stand-in-hash}

<div class="function-declaration" id="function-stand-in-hash-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> stand_in_hash(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id) <span class="k">const</span>;</code></pre></div>

#### `sub_asset_owner_locked` {#function-sub-asset-owner-locked}

<div class="function-declaration" id="function-sub-asset-owner-locked-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="asset-database-sub-asset-owner.html">sub_asset_owner</a>&gt; sub_asset_owner_locked(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;source,
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;subAsset) <span class="k">const</span>;</code></pre></div>

<p>Who else has the uuid <code>subAsset</code> that the meta of <code>source</code> gives to a sub-asset, or nullopt when <code>source</code> may use it: nothing has it, it is a sub-asset of <code>source</code> already, or it is the record of a sub-asset whose source is missing (which <code>source</code> takes over). Another asset has it through a record, or through its meta alone (<code>mSubAssetClaims</code>; the meta is read again, since a claim is as old as the last scan). Main thread, with <code>mMutex</code> held.</p>

#### `take_off_deferred` {#function-take-off-deferred}

<div class="function-declaration" id="function-take-off-deferred-1"><pre><code><span class="k">void</span> take_off_deferred(
    std::span&lt;<span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a>&gt; ids);</code></pre></div>

#### `write_import_log` {#function-write-import-log}

<div class="function-declaration" id="function-write-import-log-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; write_import_log(
    <span class="k">const</span> <a href="import-report.html">import_report</a> &amp;report) <span class="k">const</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-erase-left-out-locked"></a>
<a id="function-erase-left-out-locked-1"></a>
<a id="function-is-cache-source"></a>
<a id="function-is-cache-source-1"></a>
<!-- doc-legacy-anchors:end -->
