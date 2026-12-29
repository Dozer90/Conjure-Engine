---
kind: header
---

[Engine](../../engine.md) → [Assets](../assets.md)

# asset_database.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/assets/asset_database.h` |
| C++ guides | [Database, importers and hot reload](guides/database-and-import.md), [Assets](guides/index.md) |

<p>The project&#x27;s sources, their identities and their cooked state.</p>

## Structs

| File | Description |
|---|---|
| [`asset_database::entry`](asset-database/asset-database-entry.md) |  |
| [`asset_database::folder_lookup`](asset-database/asset-database-folder-lookup.md) |  |
| [`asset_database::left_out_file`](asset-database/asset-database-left-out-file.md) | Size, write time and declared uuid of a file that a scan or <code>add_file()</code> refused as a copy. |
| [`asset_database::sub_asset_claim`](asset-database/asset-database-sub-asset-claim.md) | A sub-asset uuid that a meta holds for a sub-asset its source does not produce now, so no record says whose it is: the primary whose meta the scan read first. Its meta says under which sub path. |
| [`asset_database::sub_asset_owner`](asset-database/asset-database-sub-asset-owner.md) | The sub-asset that a uuid belongs to, when a meta of another asset names that uuid. |
| [`asset_database::taken_uuid`](asset-database/asset-database-taken-uuid.md) | A uuid that a copy was given after the asset&#x27;s own source and meta had gone, and the asset path the asset had. The asset takes it back when it returns there, wherever the copy is by then. |
| [`asset_mount`](asset-database/asset-mount.md) | A root directory of sources, addressed as &quot;&lt;name&gt;://&lt;relative path&gt;&quot;. Its sources, metas and side files are read through its own file system; the cache and the snapshot stay in the database&#x27;s. The database never writes into a read-only mount: its metas are committed, and a missing or invalid one is an error naming the file. |
| [`asset_path_parts`](asset-database/asset-path-parts.md) | The pieces of &quot;mount://relative/path#sub/path&quot;. |
| [`asset_record`](asset-database/asset-record.md) | One asset or sub-asset known to the database. |
| [`deferred_import_limits`](asset-database/deferred-import-limits.md) | How much one batch of deferred imports takes. A batch is imported side by side and each source is held in memory whole, with what it decodes to, so the bytes keep a batch of large files small. A batch has one source at least, whatever its size. The side files of a source are not counted. |
| [`deferred_import_progress`](asset-database/deferred-import-progress.md) | How far the deferred imports are: the sources <code>asset_database::defer_stale_imports()</code> listed, and those of them that still wait. |
| [`import_diagnostics`](asset-database/import-diagnostics.md) | Messages from one source&#x27;s most recent import, without log prefixes. A success has an empty failure. |
| [`import_failure`](asset-database/import-failure.md) | One source that failed to import. |
| [`import_report`](asset-database/import-report.md) | What <code>import()</code> did. |
| [`scan_report`](asset-database/scan-report.md) | What <code>scan()</code> found. |

## Classes

| File | Description |
|---|---|
| [`asset_database`](asset-database/asset-database.md) | The project&#x27;s sources, their identities and their cooked state. |
| [`asset_database::folder_records`](asset-database/asset-database-folder-records.md) | One folder&#x27;s records for a whole-tree move. Owned by local history, including while the sources are out of the project. No source or cooked file contents are held here. |
| [`deleted_source_keeper`](asset-database/deleted-source-keeper.md) | Takes the source files that <code>asset_database::delete_assets()</code> would remove, so that a caller can move them away and bring them back later (the editor&#x27;s undo). The files are staged under other names by then, and nothing has been removed of the group&#x27;s sources that come later. |

## Enumerations

### `asset_record_status` {#symbol-asset-record-status}

```cpp
enum class asset_record_status : u8 {
    OK = 0,
    MISSING_SOURCE,         // the source file disappeared; a loaded payload stays loaded
    META_INVALID,           // the sidecar is corrupt; never overwritten
    DUPLICATE_UUID,         // another source owns this uuid: the asset that had it, else the one asked first
                            // (of two files that both could be the asset moved, a known copy is asked last)
    IMPORT_FAILED,          // the last import failed; the previous blob, if any, is kept
    NO_IMPORTER,            // no importer for the extension; browsable, never loadable
    CYCLIC_DEPENDENCY       // member of a dependency cycle found at import
};
```

Why a record may not be loadable.

### `meta_access` {#symbol-meta-access}

```cpp
enum class meta_access : u8 {
    WRITABLE,
    CREATE_MISSING,
    READ_ONLY
};
```

How the database handles source metadata. A linked plugin can create missing sidecars and finish them with the first import&#x27;s part ids. A read-only root supplies all its sidecars and reserves their ids.

### `meta_policy` {#symbol-meta-policy}

```cpp
enum class meta_policy : u8 {
    CREATE_IF_MISSING = 0,   // explicit import or a source the database has never seen
    REQUIRE_EXISTING,        // reimport or a stable sidecar change
    MATCH_REFUSED_UUID       // a source event can take up a copy only under its last refused uuid
};
```

What a source registration may assume about its sidecar. A source event alone says nothing about a new uuid in a sidecar that may still be changing.

## Forward Declarations

### `asset_database::source_job` {#symbol-asset-database-source-job}

```cpp
struct source_job;
```

### `cook_control` {#symbol-cook-control}

```cpp
struct cook_control;
```

## Functions

### Public

#### `is_left_out_of_scan` {#function-is-left-out-of-scan}

<div class="function-declaration" id="function-is-left-out-of-scan-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <span class="k">bool</span> is_left_out_of_scan(
    std::string_view relativePath) <span class="k">noexcept</span>;</code></pre></div>

<p>True for a path relative to a mount&#x27;s root that no scan lists, whatever lies there: anything in the folder .conjure at the root, which holds the editor&#x27;s own files, and a name an atomic write gives its temporary.</p>

#### `make_asset_path` {#function-make-asset-path}

<div class="function-declaration" id="function-make-asset-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string make_asset_path(
    std::string_view mount,
    std::string_view relativePath,
    std::string_view subPath = {});</code></pre></div>

<p>Builds &quot;mount://relative#sub&quot; (the &#x27;#&#x27; part only when <code>subPath</code> is not empty).</p>

#### `set_aside_name` {#function-set-aside-name}

<div class="function-declaration" id="function-set-aside-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;std::string&gt; set_aside_name(
    <a href="../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> &amp;files,
    std::string_view path);</code></pre></div>

<p>A free name beside the file at <code>path</code> of <code>files</code>, for a caller that sets the file aside while it writes another in its place: the one a deletion stages a file under. No scan takes such a file for a source, and a scan names one in a <code>WARN</code>, so a file that a crash left there can be found. Creates nothing.</p>

#### `split_asset_path` {#function-split-asset-path}

<div class="function-declaration" id="function-split-asset-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::optional&lt;<a href="asset-database/asset-path-parts.html">asset_path_parts</a>&gt; split_asset_path(
    std::string_view assetPath) <span class="k">noexcept</span>;</code></pre></div>

<p>Splits an asset path. nullopt when there is no &quot;://&quot; or the mount or path is empty.</p>

#### `to_string` {#function-to-string}

<div class="function-declaration" id="function-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="asset-database.html#symbol-asset-record-status">asset_record_status</a> status) <span class="k">noexcept</span>;</code></pre></div>

<p>Upper-case name of a status.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="asset_database"></a>
<a id="asset_databaseadd_file"></a>
<a id="asset_databaseadd_mount"></a>
<a id="asset_databaseapply_import_results"></a>
<a id="asset_databaseasset_database"></a>
<a id="asset_databaseasset_database_1"></a>
<a id="asset_databaseasset_path_of"></a>
<a id="asset_databasecache"></a>
<a id="asset_databasecollect_dependents"></a>
<a id="asset_databasecontains"></a>
<a id="asset_databasecreate_asset"></a>
<a id="asset_databasedelete_asset"></a>
<a id="asset_databasedependencies_of"></a>
<a id="asset_databasedependency_closure"></a>
<a id="asset_databasedependents_of"></a>
<a id="asset_databasedetect_cycles_locked"></a>
<a id="asset_databaseensure_open"></a>
<a id="asset_databaseentry"></a>
<a id="asset_databaseentrydependencies"></a>
<a id="asset_databaseentryedgecount"></a>
<a id="asset_databaseentryfirstedge"></a>
<a id="asset_databaseentryfirstreverseedge"></a>
<a id="asset_databaseentryimporterswitched"></a>
<a id="asset_databaseentryrecord"></a>
<a id="asset_databaseentryreverseedgecount"></a>
<a id="asset_databaseentrysidefiles"></a>
<a id="asset_databasefile_path_for"></a>
<a id="asset_databasefile_path_of"></a>
<a id="asset_databasefind"></a>
<a id="asset_databasefind_by_file_path"></a>
<a id="asset_databasefind_by_path"></a>
<a id="asset_databasefind_entry_locked"></a>
<a id="asset_databasehash_source"></a>
<a id="asset_databasehash_source_bytes"></a>
<a id="asset_databaseimport"></a>
<a id="asset_databaseimport_stale"></a>
<a id="asset_databaseis_open"></a>
<a id="asset_databaseload_snapshot"></a>
<a id="asset_databasemark_source_missing"></a>
<a id="asset_databasemark_source_present"></a>
<a id="asset_databasemcache"></a>
<a id="asset_databasemcacheroot"></a>
<a id="asset_databasemchildren"></a>
<a id="asset_databasementries"></a>
<a id="asset_databasemfilesystem"></a>
<a id="asset_databasemforwardedges"></a>
<a id="asset_databasemimporters"></a>
<a id="asset_databasemindexbyid"></a>
<a id="asset_databasemindexbypath"></a>
<a id="asset_databasemjobs"></a>
<a id="asset_databasemmounts"></a>
<a id="asset_databasemmutex"></a>
<a id="asset_databasemount_index"></a>
<a id="asset_databasemounts"></a>
<a id="asset_databasemove_asset"></a>
<a id="asset_databasemplatform"></a>
<a id="asset_databasemreverseedges"></a>
<a id="asset_databasemsidefileowners"></a>
<a id="asset_databasemstale"></a>
<a id="asset_databasemtypes"></a>
<a id="asset_databaseopen"></a>
<a id="asset_databaseoperator"></a>
<a id="asset_databaseowners_of_side_file"></a>
<a id="asset_databaseplatform"></a>
<a id="asset_databaseread_meta"></a>
<a id="asset_databaserebuild_graphs_locked"></a>
<a id="asset_databaserebuild_indexes_locked"></a>
<a id="asset_databaserecompute_stale"></a>
<a id="asset_databaserecord_count"></a>
<a id="asset_databaserecords"></a>
<a id="asset_databaseregister_source"></a>
<a id="asset_databasesave_snapshot"></a>
<a id="asset_databasescan"></a>
<a id="asset_databaseset_importer"></a>
<a id="asset_databaseset_source_status"></a>
<a id="asset_databasesource_job"></a>
<a id="asset_databasestale_ids"></a>
<a id="asset_databasestatus_of"></a>
<a id="asset_databasetype_of"></a>
<a id="asset_databasetypes"></a>
<a id="asset_databasevfs"></a>
<a id="asset_databasewrite_import_log"></a>
<a id="asset_databasewrite_meta"></a>
<a id="asset_mount"></a>
<a id="asset_mountname"></a>
<a id="asset_mountrootpath"></a>
<a id="asset_path_parts"></a>
<a id="asset_path_partsmount"></a>
<a id="asset_path_partsrelativepath"></a>
<a id="asset_path_partssubpath"></a>
<a id="asset_record"></a>
<a id="asset_record_status"></a>
<a id="asset_record_statuscyclic_dependency"></a>
<a id="asset_record_statusduplicate_uuid"></a>
<a id="asset_record_statusimport_failed"></a>
<a id="asset_record_statusmeta_invalid"></a>
<a id="asset_record_statusmissing_source"></a>
<a id="asset_record_statusno_importer"></a>
<a id="asset_record_statusok"></a>
<a id="asset_recorddisplayname"></a>
<a id="asset_recordid"></a>
<a id="asset_recordimporterid"></a>
<a id="asset_recordimporterversion"></a>
<a id="asset_recordis_sub_asset"></a>
<a id="asset_recordmountindex"></a>
<a id="asset_recordparentid"></a>
<a id="asset_recordpayloadhash"></a>
<a id="asset_recordrelativepath"></a>
<a id="asset_recordsettingshash"></a>
<a id="asset_recordsourcehash"></a>
<a id="asset_recordsourcesize"></a>
<a id="asset_recordsourcewritetime"></a>
<a id="asset_recordstatus"></a>
<a id="asset_recordsubpath"></a>
<a id="asset_recordtype"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="import_failure"></a>
<a id="import_failureassetpath"></a>
<a id="import_failureid"></a>
<a id="import_failuremessage"></a>
<a id="import_report"></a>
<a id="import_reportassetsproduced"></a>
<a id="import_reportchanged"></a>
<a id="import_reportfailures"></a>
<a id="import_reportsourcesfailed"></a>
<a id="import_reportsourcesimported"></a>
<a id="import_reportsourcesskipped"></a>
<a id="import_reportwarnings"></a>
<a id="internals-and-algorithms"></a>
<a id="make_asset_path"></a>
<a id="other-declarations"></a>
<a id="scan_report"></a>
<a id="scan_reportduplicateuuids"></a>
<a id="scan_reportfilesscanned"></a>
<a id="scan_reporthashed"></a>
<a id="scan_reportinvalidmetas"></a>
<a id="scan_reportmetascreated"></a>
<a id="scan_reportmissingimporters"></a>
<a id="scan_reportrecordsadded"></a>
<a id="scan_reportrecordsremoved"></a>
<a id="scan_reportstale"></a>
<a id="split_asset_path"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="to_string"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
