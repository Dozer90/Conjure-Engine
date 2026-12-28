---
kind: module
---

[Engine](../engine.md)

# Assets
<!-- doc-template:module -->

|---|---|
| Type | Module |
| Namespace | `conjure::assets` |
| Include Folder Path | `engine/include/conjure/assets` |
| Source Folder Path | `engine/src/assets` |

<!-- doc-content:purpose:start -->
`conjure::assets` (target `conjure_assets`) is the asset pipeline: stable uuid identity through
`.meta` sidecars, importers that cook sources into hash-validated blobs, an asynchronous loader with
main-thread finalisation, the non-owning `asset_ref<T>` and owning `asset_handle`, explicit unloading, hot
reload with dependency propagation and a deterministic export pack. It depends on `conjure::core` only and
knows no concrete asset type beyond `binary_asset`; renderer, audio, physics, scene, scripting and plugins
register theirs into it. This chapter is for people changing the module: layout, algorithms, threading, the
extension points and the tests.

See `engine/src/assets/README.md` for additional implementation notes.
<!-- doc-content:purpose:end -->

## Dependency Graph

![Assets module dependencies](../../assets/diagrams/engine-assets-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [asset_cache.h](assets/asset-cache.md) | Blob storage for one platform. | [`asset_cache`](assets/asset-cache/asset-cache.md)<br>[`cache_expectation`](assets/asset-cache/cache-expectation.md) |
| [asset_cooker.h](assets/asset-cooker.md) | Produces the export pack from the database and the cache. | [`asset_cooker`](assets/asset-cooker/asset-cooker.md)<br>[`cook_failure`](assets/asset-cooker/cook-failure.md)<br>[`cook_report`](assets/asset-cooker/cook-report.md)<br>[`cook_runtime_component`](assets/asset-cooker/cook-runtime-component.md)<br>[`cook_settings`](assets/asset-cooker/cook-settings.md) |
| [asset_database.h](assets/asset-database.md) | The project&#x27;s sources, their identities and their cooked state. | [`asset_database`](assets/asset-database/asset-database.md)<br>[`asset_database::entry`](assets/asset-database/asset-database-entry.md)<br>[`asset_database::folder_lookup`](assets/asset-database/asset-database-folder-lookup.md)<br>[`asset_database::folder_records`](assets/asset-database/asset-database-folder-records.md)<br>[`asset_database::left_out_file`](assets/asset-database/asset-database-left-out-file.md)<br>[`asset_database::sub_asset_claim`](assets/asset-database/asset-database-sub-asset-claim.md)<br>[`asset_database::sub_asset_owner`](assets/asset-database/asset-database-sub-asset-owner.md)<br>[`asset_database::taken_uuid`](assets/asset-database/asset-database-taken-uuid.md)<br>[`asset_mount`](assets/asset-database/asset-mount.md)<br>[`asset_path_parts`](assets/asset-database/asset-path-parts.md)<br>[`asset_record`](assets/asset-database/asset-record.md)<br>[`deferred_import_limits`](assets/asset-database/deferred-import-limits.md)<br>[`deferred_import_progress`](assets/asset-database/deferred-import-progress.md)<br>[`deleted_source_keeper`](assets/asset-database/deleted-source-keeper.md)<br>[`import_diagnostics`](assets/asset-database/import-diagnostics.md)<br>[`import_failure`](assets/asset-database/import-failure.md)<br>[`import_report`](assets/asset-database/import-report.md)<br>[`scan_report`](assets/asset-database/scan-report.md) |
| [asset_extension_desc.h](assets/asset-extension-desc.md) | Trivially copyable extension records a plugin module registers. | [`asset_type_extension_desc`](assets/asset-extension-desc/asset-type-extension-desc.md)<br>[`importer_extension_desc`](assets/asset-extension-desc/importer-extension-desc.md) |
| [asset_importer.h](assets/asset-importer.md) | Converts source bytes into cooked payloads. | [`asset_importer`](assets/asset-importer/asset-importer.md)<br>[`import_context`](assets/asset-importer/import-context.md)<br>[`import_fact`](assets/asset-importer/import-fact.md)<br>[`import_output`](assets/asset-importer/import-output.md)<br>[`imported_asset`](assets/asset-importer/imported-asset.md)<br>[`importer_registry`](assets/asset-importer/importer-registry.md)<br>[`sub_asset_table`](assets/asset-importer/sub-asset-table.md) |
| [asset_loader.h](assets/asset-loader.md) | Type-erased loader interface. | [`asset_loader`](assets/asset-loader/asset-loader.md)<br>[`finalise_context`](assets/asset-loader/finalise-context.md)<br>[`load_context`](assets/asset-loader/load-context.md)<br>[`typed_asset_loader`](assets/asset-loader/typed-asset-loader.md) |
| [asset_manager.h](assets/asset-manager.md) | Owns every slot, payload and the load pipeline. | [`asset_event`](assets/asset-manager/asset-event.md)<br>[`asset_load_batch`](assets/asset-manager/asset-load-batch.md)<br>[`asset_manager`](assets/asset-manager/asset-manager.md)<br>[`asset_manager_desc`](assets/asset-manager/asset-manager-desc.md)<br>[`asset_manager_stats`](assets/asset-manager/asset-manager-stats.md)<br>[`asset_subscription`](assets/asset-manager/asset-subscription.md) |
| [asset_meta.h](assets/asset-meta.md) | The parsed sidecar. | [`asset_meta`](assets/asset-meta/asset-meta.md)<br>[`sub_asset_entry`](assets/asset-meta/sub-asset-entry.md) |
| [asset_pack.h](assets/asset-pack.md) | The export pack, <code>content.cpak</code>: a 64-byte header, a TOC sorted by uuid, a dependency table, a string table of asset paths and the payloads, each 16-byte aligned with identical payloads stored once. | [`pack_header`](assets/asset-pack/pack-header.md)<br>[`pack_reader`](assets/asset-pack/pack-reader.md)<br>[`pack_stats`](assets/asset-pack/pack-stats.md)<br>[`pack_toc_entry`](assets/asset-pack/pack-toc-entry.md)<br>[`pack_writer`](assets/asset-pack/pack-writer.md)<br>[`pack_writer::entry`](assets/asset-pack/pack-writer-entry.md) |
| [asset_payload.h](assets/asset-payload.md) | Type erasure for published payloads. |  |
| [asset_ref.h](assets/asset-ref.md) | Non-owning reference to an asset: the uuid plus the bound slot. | [`asset_handle`](assets/asset-ref/asset-handle.md)<br>[`asset_ref`](assets/asset-ref/asset-ref.md)<br>[`conjure::core::reflect::reflect_kind_override<conjure::assets::asset_ref<AssetType>>`](assets/asset-ref/conjure-core-reflect-reflect-kind-override-conjure-assets-asset-ref-assettype.md) |
| [asset_slot.h](assets/asset-slot.md) | Lock-free view of one asset&#x27;s residency. | [`asset_slot`](assets/asset-slot/asset-slot.md) |
| [asset_source.h](assets/asset-source.md) | A provider of validated cooked blobs. | [`asset_source`](assets/asset-source/asset-source.md)<br>[`cache_asset_source`](assets/asset-source/cache-asset-source.md)<br>[`composite_asset_source`](assets/asset-source/composite-asset-source.md)<br>[`memory_asset_source`](assets/asset-source/memory-asset-source.md)<br>[`memory_asset_source::entry`](assets/asset-source/memory-asset-source-entry.md)<br>[`pack_asset_source`](assets/asset-source/pack-asset-source.md) |
| [asset_type_registry.h](assets/asset-type-registry.md) | The set of registered asset types. | [`asset_export_inspection`](assets/asset-type-registry/asset-export-inspection.md)<br>[`asset_loader_lookup`](assets/asset-type-registry/asset-loader-lookup.md)<br>[`asset_type_desc`](assets/asset-type-registry/asset-type-desc.md)<br>[`asset_type_registry`](assets/asset-type-registry/asset-type-registry.md)<br>[`asset_type_registry_hooks`](assets/asset-type-registry/asset-type-registry-hooks.md) |
| [asset_types.h](assets/asset-types.md) | Identity, states and constants shared by every asset header. |  |
| [assets.h](assets/assets.md) | Umbrella header of the assets module (<code>conjure::assets</code>). |  |
| [assets_error.h](assets/assets-error.md) | Failure conditions of the asset pipeline. |  |
| [binary_asset.h](assets/binary-asset.md) | The published payload: the source bytes as imported. | [`binary_asset`](assets/binary-asset/binary-asset.md)<br>[`binary_importer`](assets/binary-asset/binary-importer.md)<br>[`binary_loader`](assets/binary-asset/binary-loader.md) |
| [cooked_blob.h](assets/cooked-blob.md) | A blob with its bytes. | [`cooked_blob`](assets/cooked-blob/cooked-blob.md)<br>[`cooked_blob_header`](assets/cooked-blob/cooked-blob-header.md) |
| [file_watcher.h](assets/file-watcher.md) | Produces debounced file changes. | [`file_change`](assets/file-watcher/file-change.md)<br>[`file_watcher`](assets/file-watcher/file-watcher.md)<br>[`polling_file_watcher`](assets/file-watcher/polling-file-watcher.md)<br>[`polling_file_watcher::file_state`](assets/file-watcher/polling-file-watcher-file-state.md) |
| [hot_reload.h](assets/hot-reload.md) | Hot reload: watcher changes -&gt; dirty sources -&gt; re-import -&gt; reload dependents through the normal pipeline in dependency-depth order. | [`hot_reload_controller`](assets/hot-reload/hot-reload-controller.md)<br>[`hot_reload_controller::refused_copy`](assets/hot-reload/hot-reload-controller-refused-copy.md)<br>[`hot_reload_report`](assets/hot-reload/hot-reload-report.md) |
| [log_category.h](assets/log-category.md) | Declarations for <code><a href="core/log/log-category.html">log_category</a>.h</code>. |  |

## Breakdown

<!-- doc-content:breakdown:start -->
### Contents

- [1. Shape of the module](#1-shape-of-the-module)
- [2. Identity and the slot table](#2-identity-and-the-slot-table)
- [3. Database: scan, hashing and import](#3-database-scan-hashing-and-import)
- [4. Cache layout and validation](#4-cache-layout-and-validation)
- [5. The load pipeline](#5-the-load-pipeline)
- [6. Publish, retire and collect](#6-publish-retire-and-collect)
- [7. Threading](#7-threading)
- [8. Hot reload and the watcher job](#8-hot-reload-and-the-watcher-job)
- [9. Cooker and pack determinism](#9-cooker-and-pack-determinism)
- [10. Extension points](#10-extension-points)
- [11. Failure handling](#11-failure-handling)
- [12. Tests](#12-tests)
- [13. Open items](#13-open-items)
- [Related](#related)

### Shape of the module

`engine/src/assets/CMakeLists.txt` declares the module with `conjure_add_module(assets... PUBLIC_DEPS
conjure::core)`; every public header also compiles alone through `conjure_header_check(conjure_assets)`.
Public headers live under `engine/include/conjure/assets/`, one `.cpp` per header under `engine/src/assets/`.

| Header | Main types | Area |
|---|---|---|
| `assets_error.h` | `asset_error_code`, `make_asset_error`, the `"assets"` category | shared |
| `asset_types.h` | `asset_id`, `asset_type_id`, `make_asset_type_id` (constexpr FNV-1a, same constants as `core::hash`), `asset_state`, `asset_load_priority`, `asset_type_flags`, `asset_type_traits`, `CONJURE_DECLARE_ASSET_TYPE`, constants | shared |
| `asset_payload.h`, `asset_slot.h`, `asset_ref.h` | `asset_payload`, `asset_slot`, `asset_ref<T>`, `asset_handle`, the `ASSET_REF` reflect override | runtime |
| `asset_loader.h`, `asset_type_registry.h` | `asset_loader`, `typed_asset_loader`, `asset_type_desc`, `asset_type_registry`, `asset_type_registry_hooks` | runtime |
| `asset_source.h`, `asset_manager.h` | the four sources, `asset_manager`, batches, events, stats | runtime |
| `asset_importer.h`, `asset_meta.h`, `asset_database.h`, `asset_cache.h`, `cooked_blob.h` | importers and `import_context`, the sidecar, the database, the blob cache, the blob format | editor and development |
| `file_watcher.h`, `hot_reload.h`, `asset_cooker.h`, `asset_pack.h` | `polling_file_watcher`, `hot_reload_controller`, `asset_cooker`, `pack_writer` / `pack_reader` | editor and export |
| `asset_extension_desc.h`, `binary_asset.h` | plugin records, the built-in type | integration |

Private: `asset_slot_table.{h,cpp}` (slots plus `slot_data`), `completion_queue.h`, `load_pipeline.{h,cpp}`
(`load_cpu_stage`, shared by jobs and `load_blocking`), `database_snapshot.{h,cpp}` (`db.bin`),
`binary_io.h` (little-endian field I/O for every on-disk format), `fnv1a.h`, `path_filters.h`
(`is_temporary_path`). Everything is compiled in every configuration; the runtime simply never
constructs the database, watcher, cooker or importers.

### Identity and the slot table

### 2.1 Data layout

| Structure | Where | Contents |
|---|---|---|
| `asset_slot` (public, 1 per uuid) | `core::stable_vector` in `detail::asset_slot_table` | atomics `object`, `version`, `state`, `strongRefs`, `type`; plain `id`, `index` |
| `detail::slot_data` (main thread only, except `decodingType`, which an initially untyped worker writes) | a parallel `stable_vector`, indexed by `slot.index` | `payload`, `cpuOutput`, `dependencyIds`, `dependencyHandles`, `pendingDependencyHandles`, `lastError`, `job`, `jobType` (the type captured when the job was scheduled), `decodingType` (atomic: the type the worker announces from its blob header), `pendingType` (installed when the running job drains), `provisional` (a typed bind made before any source knew the uuid), `priority`, `sequence`, `payloadBytes`, `generation`, flags (`queued`, `jobOutstanding`, `loadCancelled`, `refreshRequested`, `awaitingFinalise`, `inFailedList`, `pinned`, `isReload`, `dependencyFailureWarned`, `notFoundLogged`) |
| `asset_ref<T>` | by value in components | `asset_id` first (16 bytes), `const asset_slot *` second; `static_assert`ed to 24 bytes and trivially copyable |
| `asset_handle` | by value in systems | `asset_slot *`; copy and move adjust `strongRefs` with atomics |

Slots are created on first `bind` / `load` (never for the null uuid), live in `stable_vector`s and are never
freed before the manager is destroyed, so refs and handles need no generation counter. A re-import can change a
slot's type in place ([5.3](#53-re-typing-in-place)), so `get()` reads `slot.object`, returns `nullptr` if
`slot.type` is neither `INVALID` nor `T`'s, and reads `slot.object` again, retrying with the newer pointer if the two
differ. The manager stores a type before it publishes an object of it and withdraws the object before it changes the
type, so a reader that sees the newer type also sees the withdrawal; retirement keeps an address from being reused
during the read. Only the main thread may read the raw `object` and `type` together. The field order of `asset_ref` is a
contract: `core::reflect` serialises an `ASSET_REF` field as its leading uuid and zeroes the rest on read, and the ECS
serialiser records the same offsets for the scene bind pass (`asset_manager::bind_slot`).

A slot's `type` is taken from the sources while it is still `INVALID` (`state::find_or_create`), so a slot bound
before its asset is imported or created learns its type later. A `bind<T>` there records `T` provisionally: the
asset's first blob must agree, or the load fails with `TYPE_MISMATCH` (also one that started before the bind), and a
re-import never re-types a provisional slot. The price: an untyped bind (`bind_slot`,
`make_handle`), `load` or `pin` of a uuid that no source can type asks the sources again on each call, until one
can (`bind<T>` records `T` instead). The 2026-11-12 sweep kept this (won't fix): only uuids no source knows
pay, and caching the miss would need a change signal on the public `asset_source` interface.

### 2.2 Type identity

`make_asset_type_id(name)` is a `constexpr` 64-bit FNV-1a implemented in the module so blob headers and pack
tables never depend on another module's hashing shape; `asset_type_traits<T>` (from `CONJURE_DECLARE_ASSET_TYPE`)
exposes `NAME` and `id()`, and the `declared_asset_type` concept gates every typed entry point. The registry
keeps each `asset_type_desc` in its own heap block (`vector<unique_ptr>` plus a `vector<const desc *>` view and
a `flat_hash_map` index), so a `find()` pointer survives the removal of any other type, which is why `types()`
returns `span<const asset_type_desc *const>`, a span of pointers to registered type descriptors.

The registry follows the database's lock rule: lookups anywhere, changes on the main thread. One
`std::shared_mutex` guards the three tables. `find(id)`, `find(name)`, `find_loader`, `find_loader_and_version`
and `size()` take it shared, so load jobs on workers may call them at any time, also while the main thread
registers or removes a type; `register_type` and `unregister_type` take it exclusively around the change and the
index rebuild. `find_loader_and_version` returns an `asset_loader_lookup` (loader and version) read under one lock,
so `detail::load_cpu_stage` never pairs one type's loader with another registration's version. `types()` is main
thread only (asserted), because no lock can cover a span after it is returned; `set_hooks` and `is_in_use` are
main thread only as well. The manager's hooks run outside the lock, so they may look types up.

`unregister_type` refuses with `INVALID_STATE` while the `isInUse` hook reports a loaded or in-flight asset of the type;
`is_in_use(id)` asks the same hook, so the engine's assets module consumer can refuse a module unload (`IN_USE`) before
it unregisters anything. Loads start only on the main thread, so none can start between that check and the removal.
The manager's `type_in_use` counts `LOADED` and in-flight slots of the type and, for every slot whose job is
outstanding (`slot_data::jobOutstanding`), the type the job was scheduled with (`jobType`) and a type waiting for the
job to drain (`pendingType`), since the slot's own type can change after dispatch. A first load queued before any
source knew its uuid is scheduled untyped and learns its type from the blob header. Its worker announces that type in
`decodingType` before it asks the sources again, so for such a job `type_in_use` counts the announced decoder, the
type the sources give now and, when none can tell the type, every type, since its loader may be the one going; a
change in the source cannot release the decoder the worker is using. A queued untyped slot does not count: its job
looks the loader up when it runs. Next
the `onUnregistering` hook runs while the description is still registered; the manager installs it as
`release_retired(type)`, which frees that type's retired payloads at once (see [Publish, retire and
collect](#publish-retire-and-collect)). Then the description is taken out under the lock and destroyed after the lock is
released, since a loader's destructor may be slow and nothing can reach it once the index no longer names it, and
`onUnregistered` runs last. A refused removal calls neither hook.

### Database: scan, hashing and import

### 3.1 Scan

`asset_database::scan()` (main thread) starts from the records `open()` loaded from `db.bin`, then walks each mount in
claim order (the shorter path first, then the path that sorts first; the records keep their path order). For every
regular file that is not a `.meta`, not an atomic-write temporary, not in the mount's folder `.conjure` and not at or
below the cache root (`is_editor_path`, [Cache layout and validation](#cache-layout-and-validation))
(`detail::is_temporary_path`: `*.tmp` from the cache and pack, `*.tmp-<uuid>` from `core::vfs::write_file_atomic`) it
reads or creates the sidecar (new uuid, importer chosen by extension, `default_settings()`; `NO_IMPORTER` still gets a
uuid). A second meta declaring a primary uuid already owned becomes `DUPLICATE_UUID` and a corrupt meta `META_INVALID`;
both records carry a **transient** uuid that is never persisted, so they are browsable and loads of them fail with their
status. A meta that cannot be written (read-only file, folder or file system) degrades only its record to `META_INVALID`
(WARN; the next scan retries) and a failed write that would record a newly registered importer leaves the record
`NO_IMPORTER`; neither aborts the scan. A uuid edited in an existing meta is refused (ERROR, in-memory uuid kept), with
two exceptions that follow (the meta is the identity): a meta this scan created is a new asset (it inherits nothing from
the record that used the path before, which becomes `MISSING_SOURCE`; unless that uuid turned up at another path, a WARN
names both uuids, since a `.meta` lost through version control breaks every reference this way), and the uuid of a known
primary whose record is `MISSING_SOURCE`, whose source is gone or whose old meta no longer declares it is that asset
moved here, also when a new file with a `.meta` of its own is at its old path. A source without a `.meta` that has a
name which is not portable in its path gets none, and a WARN says what to rename. Removed sources become
`MISSING_SOURCE`; the record stays. A sub-asset the last import dropped gets no record back from its (append-only) meta
unless its blob exists; a primary never imported gets every one.

Who keeps a uuid that two metas name (a copied `.meta`), in this order: a read-only mount's meta, even over the asset
that had the uuid; for a sub-asset uuid, the asset whose record had it before the scan, while its source is there (also
at a new path, moved with its meta) and its meta still lists the uuid, and, at an import, `add_file()` or `write_meta()`
but not at a scan, with no record the meta the last scan or import found keeping it for a sub-asset its source does not
produce now; then the first source in claim order: the mount mounted first, then the shorter path, then the path that
sorts first. A copy nearly always has the longer name (`robot - Copy.ta`), so on a fresh clone the original keeps its
uuids too. A repeated primary uuid (a model copied with its `.meta`) stays with the asset that had it before the scan
while its source is at its path and its meta declares it or cannot be read; then a file the last scan did not know as a
copy comes before one it did, and then the claim order decides. A meta whose top uuid was edited by hand gives nothing
away (the uuid in memory is kept). A meta that is there but cannot be read (merge markers) claims nothing, but no asset
with another top uuid takes a sub-asset uuid it has a record for; and a copy whose meta repeats its top uuid is left
out. On a machine without a record of the asset (a fresh clone) the copy takes the uuid and keeps it. A uuid the meta
keeps for a dropped sub-asset is not protected. The record of a sub-asset whose source is missing counts for nobody, and
the source that produces it takes it over; the same entry twice in one meta counts once. The source that loses a
sub-asset uuid keeps its primary record but gets no record under the uuid (WARN naming the owner), here and at
`add_file()`, so deleting it removes nothing of the owner's.

A scan marks a source for an import that its cached files alone would not ask for in three cases: it had a sub-asset's
record and lost it, it came back from `MISSING_SOURCE` and found its uuid taken, or it was imported before, its last
import failed and no uuid of its meta is contested any more (the original after its copy was deleted or repaired). The
mark is not saved, so such a scan writes no snapshot and the import that follows does. An entry removed from the
original's meta by mistake and put back after a start is not noticed: the original lacks that sub-asset until it is
imported again.

A mount added over another file system (`add_mount(name, rootPath, fileSystem, readOnly)`) is walked, hashed and
imported through that file system, while the cache and `db.bin` stay in the database's. A read-only mount (the
engine's content, `engine://`) is never written: a missing or unreadable meta leaves its record `META_INVALID` and a
meta naming no registered importer leaves it `NO_IMPORTER`, each an ERROR naming the meta, never a created or
rewritten meta; `add_file` of a source without its meta is `META_INVALID`; every edit of its assets
(`create_asset`, `move_asset`, `delete_asset`, `write_meta`, `set_importer`) is `PERMISSION_DENIED` before anything
is touched; sub-assets an import produces that its meta lacks get uuids for the run only, with an ERROR. Its uuids
are claimed before a writable mount's, so a project copy of one of its files with the meta is the `DUPLICATE_UUID`
record. `move_asset` between mounts on different file systems is `INVALID_ARGUMENT` (C++ guide:
[Database, importers and hot reload](assets/guides/database-and-import.md#mounts)).

### 3.2 Hashing and the stale rule

`(size, mtime)` equal to the snapshot skips hashing, except for sources with side files, which are always re-hashed
because a side file's change is invisible in the owner's stat. Hashing runs through `jobs->parallel_for` when a job
system was given, inline otherwise: `sourceHash` = `hash_bytes` over the source bytes followed by every side file sorted
by path; `settingsHash` = `canonical_settings_hash` (sorted keys, minified). A primary is **stale** when its blob header
is missing or unreadable, its blob is not as long as the header says, or any of `sourceHash`, `settingsHash`,
`importerVersion`, `typeVersion`, `type` or `formatVersion` differs from the expectation (`asset_cache::is_valid`). A
blob header names no importer, so an imported primary whose meta switched to another importer (through `write_meta()`,
or seen by `scan()` against the previous record) carries the private `entry::importerSwitched` flag and is stale until
an import runs its new importer; the flag is not persisted. The stale state is kept on each record (`is_stale(id)`; a
sub-asset answers for its source). `scan()`, a loaded snapshot and the first edit after the registered importers or
asset types changed (a fingerprint of both registries is kept with each full check) check every source; any other edit
(an import, `add_file`, `write_meta`, a source marked missing or present, `delete_asset`) checks only the sources it
touched, so damage to another asset's cached file is found by the next scan or by the load that needs it. The scan then
deletes leftover `*.tmp` blobs and saves the snapshot, unless it marked a source for an import.

### 3.3 Import

`import(ids, jobs)` maps sub-asset ids to their primaries, skips records that cannot import (`MISSING_SOURCE`,
`META_INVALID`, `DUPLICATE_UUID`) and runs one `source_job` per source through `jobs.parallel_for`, bracketed by
`importer_registry::begin_imports()` / `end_imports()`. Each job builds an `import_context` (settings from the meta, a
`sub_asset_table` seeded with the meta's entries, a resolver into the database), calls `importer.import()`, builds one
blob per `imported_asset` (header from the record, `make_cooked_blob`; its `sourceHash` is computed from the bytes the
importer was handed, so a file rewritten during the import stays stale), and stages it (`asset_cache::write_staged`).
Before the jobs, a meta that gives one uuid to two of its entries or to the asset itself refuses its source; after the
importer, a sub-asset it produced under a uuid another asset owns ([3.1](#31-scan)) refuses the source with
`DUPLICATE_UUID` before anything is staged, naming the owner and saying to remove the entry from the copy's meta and
import the copy, and then the original if it was the one refused, again. Once every output of a source is staged they
are renamed into place, sub-assets first and the primary last; a write that fails removes the staged files and keeps
every previous one ("nothing was replaced"), and a rename that fails after an earlier one says how many files were
replaced and asks for a reimport. An `import()` with nothing to import returns before the log and the snapshot. The main
thread then merges: new sub-asset uuids into the meta (rewritten sorted; append-only, so a dropped sub-asset keeps its
uuid for when it returns, while its record and blob are removed), record types and display names, side-file owners,
`payloadHash` (the report's `changed` list is every asset whose hash differs or is new), then rebuilds the indexes and
graphs, writes `import_log.txt` and saves the snapshot. A failing source is recorded `IMPORT_FAILED` with its previous
blobs kept (and, when its importer finished, the hashes of what it imported, so a changed source stays stale) and the
side files its import asked for added to the known ones (`read_side_file` records a path even when the read fails, so a
missing side file is watched); the importer named in the meta is authoritative, so a hand-edited importer id is honoured
(unknown name: `NO_IMPORTER`). `add_file`, `create_asset` and `move_asset` refuse a path that leaves its mount
(`INVALID_ARGUMENT`), and `create_asset` removes the source it wrote when its meta cannot be written. `create_asset` and
`move_asset` also check every name of the path with `path_utils::is_portable_name` first (`INVALID_ARGUMENT`): the file
system would refuse the source, but only after `move_asset` had moved the `.meta` (`rock..meta` is portable).

### 3.4 Graphs and snapshot

Dependencies are stored per entry (sorted, unique) and compiled into forward and reverse CSR arrays (`firstEdge` /
`edgeCount` per entry into `mForwardEdges`, likewise for `mReverseEdges`) after every import. Cycle detection is
Tarjan's strongly connected components in the **iterative** form (explicit stack), so depth is not bounded by the C
stack; every member of a non-trivial component is flagged `CYCLIC_DEPENDENCY`. `dependency_closure` is a DFS over the
forward graph returning uuid order; `collect_dependents` a BFS over the reverse graph returning roots first, depth
ascending, deduplicated. The snapshot (`detail::database_snapshot`: mount names, records, dependency lists, side files,
little-endian with a versioned header) is purely a cache: missing, corrupt, another version or different mounts all log
INFO and fall back to a full scan. The parser reserves for no more records than the remaining bytes can hold (113 bytes
at least per record), so a forged count costs nothing before the truncation check rejects the file. Every edit asks for
the snapshot; `hold_snapshot()` / `release_snapshot()` bracket a run of edits so the last release writes it once, when
an edit asked (holds nest; `save_snapshot()` always writes), and `hot_reload_controller::update()` holds one for its
frame.

### Cache layout and validation

```
<project>/.conjure/cache/
  db.bin                               database snapshot (rebuildable)
  import_log.txt                       last import errors and warnings
  <platform>/blobs/<xx>/<uuid>.cab     one cooked blob per asset, xx = first two hex chars of the uuid
```

A `.cab` is the 80-byte `cooked_blob_header` (magic `CJAB`, written field by field through `binary_io.h`),
`dependencyCount` uuids, then the payload at `align_up(80 + 16 * n, 16)`. `parse_cooked_blob` validates magic, format
version, every declared range against the buffer **in subtraction form** (so a corrupt `payloadSize` or
`dependencyCount` cannot wrap the sum past the buffer and reach a 64 GiB reserve or a wild read; the regression tests
pin this) and the payload hash. `asset_cache::read` hands the buffer it read to the
`parse_cooked_blob(std::vector<std::byte> &&)` overload, which shifts the payload to the front in place, so a load holds
one copy of the blob, not two; it additionally rejects a header whose `id` is not the uuid of the path. Every write is
`<path>.tmp` + rename, and a staged blob waits under that same name, so `remove_temporaries()`, which `scan()` calls,
clears what a crash left behind of either. A staged file has one name whichever process writes it, so one process at a
time imports into a cache.

The cache root is never a source (`asset_database::is_cache_path`). An assets folder outside the project is mounted as
the whole file system with the cache inside it, so `scan()` and hot reload skip the files at or below the cache root and
`add_file`, `create_asset` and `move_asset` refuse such a path (`INVALID_ARGUMENT`); records an older snapshot holds for
them are dropped with one INFO. A mount whose own root is the cache root or lies below it has no sources, and the path
is compared exactly, letter case included. A mount over another file system has no cache, so the same path there stays a
source.

The folder `.conjure` at the root of any mount is never a source either, in any spelling of its letters' case and
whatever the mount's file system. An assets folder that is the project folder has more than the cache there: the files
of the editor's undo history and those it rescued, which are scripts, scenes and pictures that would import.
`asset_database::is_editor_path` is this folder or the cache; the scan, hot reload and the three functions above ask it,
and the file watcher reports nothing in the folder. A folder of that name further down is an ordinary one.

### The load pipeline

### 5.1 States

`UNLOADED -> QUEUED -> LOADING -> FINALISING -> LOADED | FAILED`; `LOADED -> RELOADING -> LOADED` (or back to `LOADED`
with the old payload on failure) for a reload of the same type. `LOADED` and `FAILED` are terminal (`is_terminal`);
`RELOADING` is not, which gives hot reload its dependencies-first order for free. A change of type leaves this path: the
slot withdraws its payload and starts a requested load again from `QUEUED` ([5.3](#53-re-typing-in-place)). A same-type
`reload` asked for while a slot of a known type is still loading is never lost ([5.4](#54-refreshing-during-a-load)).

### 5.2 `update()`

1. **Dispatch**: while `jobsInFlight < maxJobsInFlight`, pop the highest-priority queue (three FIFO queues,
   `slot_data::sequence` breaks ties; `load()` on a queued slot with a higher priority moves it), set
   `LOADING`, bump `slot_data::generation`, record the slot's type in `jobType`, schedule a job. The job takes the
   source lock (shared) for the `asset_source::read`; an untyped job then stores the blob header's type in
   `decodingType` and asks the sources for the type again. It runs `detail::load_cpu_stage` (type check against
   `jobType`, or for an untyped job against the type the sources now give, when it is not `INVALID`,
   `find_loader_and_version`, `TYPE_VERSION_MISMATCH` when the blob was cooked with another version of the type,
   `load_cpu`) and pushes a `load_completion {slotIndex, generation, header, dependencies, output}` to the
   `completion_queue`.
2. **Drain completions**: one mutex-guarded vector, swapped once with a buffer the manager keeps, so the two buffers
   trade places each frame and both keep their capacity: a steady frame allocates nothing, and a vector grows only when
   a frame brings more completions than it has held. Every scheduled job produces exactly one completion and
   `drain_completions()` alone decrements `jobsInFlight`, whatever became of the slot; a completion whose `generation`
   no longer matches (the slot was reset by `shutdown()` or taken over by `load_blocking`) is dropped. A slot with a
   `pendingType` takes it now and is queued again, the job's output dropped. An untyped job whose slot has learned a
   type meanwhile keeps a decode of that type and is queued again under it otherwise. A header that disagrees with the
   type of a slot that is not provisional but matches the current source record re-types the slot and queues it; any
   other disagreement fails `TYPE_MISMATCH`, including a provisional bind's first blob and the output of an untyped job
   whose slot was bound to another type meanwhile, which never reaches that type's loader. On success the CPU output and
   header dependencies are stored, a handle is acquired for each dependency (`load(dep, same priority)` into
   `pendingDependencyHandles`), the load-time cycle check runs (iterative DFS that follows only slots whose stage has
   completed, so their dependency list is the one from the new blob, never slots still queued or in flight; a member
   with `refreshRequested` read its blob before a refresh, so `restart_stage` retires it and the check runs again, and
   only a cycle in the current dependencies fails, each member once) and the slot becomes `FINALISING` with
   `awaitingFinalise`.
3. **Finalise** under `finaliseBudget`, at least one slot per call, `HIGH` first and FIFO within a level: a slot whose
   dependencies are all terminal gets
   `loader.finalise(finalise_context {id, dependencies, frameIndex, isReload}, cpuOutput)`; success publishes (6),
   failure fails the slot (or, on a reload, keeps the old payload, returns to `LOADED` and queues `RELOAD_FAILED`). The
   list stays in that order without a sort: a completed stage is inserted at its place by priority and request order,
   and the pass compacts the entries still waiting in place. A stage leaves the list when it fails (a cycle a blocking
   load finds included), when its first load is cancelled, when its type changes (it loads again under the new type), or
   when `release_component_values` or a refresh restarts it, which queues it again with a new request number. A failed
   stage retried later gets a new number and is inserted when its stage completes. A blocking load takes the stage off
   the list while it finalises it inline, and puts it back in order if a dependency times out, or if a dependency still
   in flight unwinds a cycle. Waiting for a dependency therefore allocates nothing, frame after frame. A loader's
   `finalise` must not call `reload`, `cancel_load` or `load_blocking`: each can change the list the pass is walking.
4. **Retire pass** (6).
5. **Events**: the queued `asset_event`s are delivered to subscribers in order. The subscriber list is copied
   (a callback may unsubscribe itself) but each call checks the live list, so an `unsubscribe()` made during
   delivery takes effect for the remaining events; a subscriber added during delivery starts next `update()`.

`load_blocking` runs the same stages inline, dependencies first (depth first, cycle guarded), takes over a `QUEUED`
slot, runs a job that already owns the slot itself while that job is still queued, waits asleep for one a worker has
started (both through `job_system::wait_until`, so the caller runs no unrelated job) and logs one WARN per frame when
called inside a frame. The call has one deadline, `blockingTimeout` after it began, for the whole walk; `TIMEOUT` means
a worker still ran a load at the deadline, or the walk reached an unfinished job after the deadline and neither ran nor
waited for it. A `TIMEOUT` on a dependency, or a `CYCLIC_DEPENDENCY` from a dependency still in flight, puts
every dependent it took out of the `finalising` list on the way down back into it, so the async pipeline finalises them
once the dependency lands. When the inline load of a dependency closes a cycle that fails the stage it was reached from,
that stage, a member of the cycle, returns the error at once and visits no further dependency: a first load fails
`CYCLIC_DEPENDENCY` and a sibling dependency it had not reached yet stays `QUEUED` and loads through the async pipeline
(if the sibling also depends on the failed parent, it reads the parent's fallback, like any dependent of a failed
asset); a reload keeps its old payload, stays `LOADED` with the cycle as its last error and is not finalised again. An
asset that only depends on a member of the cycle goes on to its other dependencies and finalises with that member's
fallback. The walk itself fails nothing: `blocking_context::visiting` holds the slots on it, and a second visit to one
returns `CYCLIC_DEPENDENCY` only to unwind, since that slot may have been restarted or failed after the walk entered it;
the cycle check of the stage just decoded is what fails the members, after stale ones restart. After the first attempt,
`load_blocking_slot` runs the slot once more when it is queued again (a refresh requested during the attempt, or a
restart) and it is the asset asked for or its parent still waits to finalise, under the same deadline; when the parent
was restarted too, the walk unwinds to it first, and the parent's retry or the async pipeline loads the queued child. A
header conflict that the current record confirms re-types a slot that is not provisional and retries the stage inline
once. A FAILED dependency never fails its dependent: the dependent finalises, reads the fallback through its ref and one
WARN is logged per slot. `fail()` also lists the slot in `failedSlots` (once, `slot_data::inFailedList`); `failed_ids()`
drops the slots that left `FAILED` and answers from that list, so the hot reload controller's per-frame query does not
walk every slot.

### 5.3 Re-typing in place

A uuid keeps its slot, its handles and its pin when its importer changes ("import as" a collision mesh instead of a
model), so the type behind the slot can change. `reload` reads the type from the source record in every state;
`retry_failed` does so for a `FAILED` slot; `load` and `load_blocking` do so for an `UNLOADED` slot; the watcher
re-types a changed `UNLOADED` slot without loading it (`refresh_record_type`). A dependency that a finished stage
acquires is loaded without that refresh (`load(dependency, priority, false)`), so if its recorded type changed, its own
blob header re-types it when its stage is accepted. A provisional slot keeps its type until its first blob is accepted
or a source names the same type. A same-type answer leaves the type alone, and `reload` then refreshes the slot as
[5.4](#54-refreshing-during-a-load) describes. A new type goes through `retype`:

- `write_slot`, the only writer of the public `object` / `type` pair, withdraws the object and, if a payload was
  published, retires it with its own type (so its own deleter destroys it, after `RETIRE_FRAMES` or at once when that
  type is unregistered), queues `UNLOADED` with the old type and bumps `version`; only then does it store the new
  type. Re-typing a slot with nothing published fires no event and leaves `version` alone.
- The whole stage goes: CPU output, dependency ids and handles, the error and the slot's entry in the `finalising`
  list (`leave_finalise_list`). A queued slot keeps its place; any other requested load goes back to `QUEUED` with
  its priority and a fresh sequence, and later reports `LOADED` (not `RELOADED`) or `FAILED`. An `UNLOADED` slot
  only takes the type; a script can then request it.
- A running job keeps its handle and its type until its completion drains (`pendingType` holds the new one), so
  `load_blocking` and `shutdown()` wait for it as for any job and the old loader stays registered. The drain drops its
  output, installs `pendingType` and queues the slot once, or leaves it `UNLOADED` after a cancellation or shutdown. A
  same-type reload in flight is superseded the same way, and so is a remembered refresh: the new type's load reads its
  blob anyway.

### 5.4 Refreshing during a load

An editor command can cook a newer version of an asset while a worker still reads the old one (a second edit of a UI
document, a mesh restored twice, a model reimported during a retry), so a same-type `reload` refreshes the slot in every
state that can still be out of date, not only a `LOADED` one:

- `LOADED`: `queue_refresh` sets `RELOADING` and queues the normal job; the payload stays published until the new one
  finalises.
- A stage waiting to finalise (`awaitingFinalise`): `restart_stage` drops the CPU output and the pending dependency
  handles, leaves the `finalising` list and queues the slot again with a new request number. A first load goes from
  `FINALISING` back to `QUEUED`; a reload stays `RELOADING` with its published dependency list back.
- A job running for a known type with no `pendingType`: `slot_data::refreshRequested` is set. Any number of requests
  during that job coalesce into the one flag.
- Anything else changes nothing. A queued entry reads the newest blob when it is dispatched and costs no extra read, a
  pending re-type reads its blob anyway, and `UNLOADED` and `FAILED` stay as they are (`retry_failed` retries a failed
  slot).

`publish` and `fail` end in `finish_attempt`, which queues the attempt's event and then sets the terminal state, or,
with `refreshRequested` set, clears the flag and calls `queue_refresh` at once, before a dependent or `collect()` can
treat the slot as terminal: a reload (`RELOADING`) when a payload is published, the one just published or the old one
after a failed reload, and a retry (`QUEUED`, last error cleared) after a failed first load or retry. So `LOADED`,
`RELOADED` and `RELOAD_FAILED` can be delivered while the slot is already `RELOADING`, and `FAILED` while it is
`QUEUED`: the event's kind says how the attempt ended, not the slot's state now. The extra read consumes the request, so
an asset that keeps failing does not loop; a request during that read asks for one more. A cancellation that discards
the stage (`discard_in_flight`) clears the flag with it, and so does a change of type. `load_blocking` finishes a
refresh requested for the slot it loads, or for one of that slot's dependencies, inline under the original deadline
before it returns or finalises the parent; other work stays with the async pipeline. The hot reload controller does not
use the flag: it still defers its own call until the slot is `LOADED` ([8](#8-hot-reload-and-the-watcher-job)).

### Publish, retire and collect

`publish(slot, data, payload)`: move the payload into `slot_data::payload`, `object.store(ptr, release)`, `version++`,
swap `pendingDependencyHandles` into `dependencyHandles`, commit `pendingPayloadBytes` (set by the stage) to
`payloadBytes`, push the previous payload (if any) onto `retired` with the current `frameIndex`, queue `LOADED` or
`RELOADED` and set the state through `finish_attempt` (`LOADED`, or `RELOADING` again when a refresh was requested
during the attempt; [5.4](#54-refreshing-during-a-load)). A reload that fails or is discarded restores `dependencyIds`
from the published `dependencyHandles`, so `stats().bytesResident` and the dependency list keep describing the payload
that is still published. The retire pass destroys entries with `retireFrame + RETIRE_FRAMES <= frameIndex`, so a pointer
from `get()` is valid until the end of the next frame and the test with `counted_asset` pins the exact frame. The one
exception is a type being unregistered: each `retired_payload` records its type, and `unregister_type`'s
`onUnregistering` hook calls `release_retired(type)`, which frees that type's retired payloads at once. Their deleter is
code of the module that registered the type, and the module may close its binary right after the call; a pointer to such
a payload is usable only by code that knows the type, and that code goes with the module. Retired payloads of other
types keep their `RETIRE_FRAMES`, and retired payloads never count as in use, so they cannot veto an unload.

A payload of another module's type can still hold values that a closing binary made: a scene or prefab archive
holds the values of a module's components. `release_component_values(componentIds, reason)` serves that case. The
engine's ECS module consumer calls it through the archive-release hook that the modules subsystem installs, with the
module's non-trivial component ids, on every unload and reload, before the binary closes. It returns 0 at once for
an empty list or after `shutdown()`. Otherwise `drain_completions()` runs first, so a finished job's output is in
its slot and a stale one is destroyed while the binary is still mapped. Then every slot whose type has a loader
offers its `cpuOutput` (`asset_payload_stage::INTERMEDIATE`) and its published payload (`PUBLISHED`) to
`asset_loader::release_component_values`:

- An output that held values goes through `restart_stage`: it is destroyed, the slot leaves the `finalising` list,
  and the stage is queued again from the blob (a first load back to `QUEUED`; a reload stays `RELOADING` with the
  published payload's dependency list restored, as when it is abandoned).
- A published payload that held values is kept, stripped. For `component_release_reason::MODULE_CHANGE` a `LOADED`
  slot is `reload()`ed, so it decodes again at a later `update()`, after the module request has run; a `RELOADING`
  slot decodes again anyway.
- Each slot that held values counts once in the result and, for `MODULE_CHANGE`, logs one `WARN`. For `SHUTDOWN` one
  `DEBUG` line counts them instead, and nothing reloads.

The retired payloads and the fallbacks are offered as `PUBLISHED` too; they are stripped and nothing is rebuilt. A
pointer to a payload stays valid across the call; a pointer into the archive it held does not, because the scene and
prefab loaders swap the payload's const archive for the copy `entity_archive::without_components` makes. The call
relies on no loader being inside its registry read scope, which the engine's registry hold around module requests
guarantees. A job that has left that scope but has not yet pushed its completion escapes the drain, so its output
can still hold the closing binary's values when it lands (a known gap).

`publish` and `collect()` write the slot through `write_slot` too, which also retires a payload withdrawn by a type
change ([5.3](#53-re-typing-in-place)). `collect()` loops until no change: every `LOADED` slot with
`strongRefs == 0` and not `pinned` gets `object = nullptr`, `version++`, `UNLOADED`, its payload retired, its dependency
handles released (which can make the dependencies collectable in the next iteration) and the error of an earlier failed
reload cleared. `UNLOADED` events fire on the following `update()`. Fallbacks are created lazily from
`loader.create_fallback()` (or at registration with `PINNED_FALLBACK` through
`asset_type_registry_hooks::onRegistered`), live outside the slot table and die with the type; a request made while the
type has no loader records nothing, so the fallback is created once the type is registered. `asset_load_batch` counts a
`RELOADING` member as settled (its old payload stays published), unlike `is_terminal()`, which dependency gating keeps
using. The type-mismatch log (`detail::report_type_mismatch`) is process-wide because an `asset_ref` has no manager;
`~asset_manager` clears it (`forget_type_mismatches`). `shutdown()` refuses new work (`SHUTTING_DOWN`), waits for jobs
in flight, discards their completions and returns queued slots to `UNLOADED`; the destructor asserts that no external
handle is alive (debug) and logs and continues in Distribution.

### Hot reload and the watcher job

`polling_file_watcher::poll()` schedules one stat pass on the job system when `interval` has elapsed since the
last pass started (interval 0 means every poll) and applies the previous pass's table. The pass is a `LOW` job:
it stats every file under the roots, and a main-thread wait for a frame's stage never runs an unrelated `LOW` job.
In the table, a path whose
`(size, writeTime)` differs from the snapshot is moved to `mPending`; it is reported `MODIFIED` / `ADDED` only
when the **next** pass sees the same pending value (one stable interval of debounce), and a pending value that
changes again restarts the wait. Removals go through `mPendingRemoval` the same way, and a change reverted
before it is stable is never reported. The first `poll()` without a `snapshot()` only records the baseline.
Temporaries (`path_filters.h`) are never tracked. `scan_now()` runs a pass synchronously for tests. A failing
pass (a root deleted) logs one WARN; `mLastPassFailure` (guarded by `mMutex`) suppresses repeats of the same
message, and the first pass that succeeds again logs INFO and re-arms the WARN.

`hot_reload_controller::update()` (after `asset_manager::update()`): `poll()`, open a snapshot hold for the rest of the
frame ([3.4](#34-graphs-and-snapshot)), skip every change that is the editor's own (`is_editor_path`), classify each
change (a `.meta` change re-reads the meta and marks the owner dirty only when the importer or the settings hash differ
from the record's, the record is not `OK` or the owner is stale, so the metas `add_file` and an import write cause no
second import while an inspector `write_meta()` that changes the importer or the settings leaves the owner stale and
re-imports it; a source change marks it dirty; a side file change marks every owner through `owners_of_side_file`;
`ADDED` calls `add_file`; `REMOVED` calls `mark_source_missing`, and a later `ADDED` of the same path calls
`mark_source_present`), add the slots `FAILED` with `CACHE_MISS` (`asset_manager::failed_ids`) whose record is `OK` (an
`IMPORT_FAILED` source waits for a change), `database.import(dirty)` synchronously, then `collect_dependents(changed)`
(plus those failed slots whose record is `OK` after the import, and the slots `FAILED` with `NOT_FOUND` whose record is
`OK` again and whose owner, the record or a sub-asset's parent, was imported this update: a restored source can produce
blobs with the old hashes). In that depth order, a `FAILED` slot in `changed` gets `manager.retry_failed(id)`, and a
`LOADED` slot gets `manager.reload(id)` when it changed or its type has `RELOAD_WITH_DEPENDENCIES`. A changed asset
whose slot is still in flight and whose record replaces its known type with another switches at once
(`refresh_record_type`; it counts in `reloaded` and leaves `deferred`); one whose type is the same, is already pending,
or was unknown until now is deferred (`hot_reload_report::deferred`) and reloaded by a later `update()` once it is
`LOADED`; a deferred id whose slot ends `FAILED` is retried once, and one whose slot ends `UNLOADED` is forgotten. The
controller keeps this deferral although `reload` now remembers a request made during a job
([5.4](#54-refreshing-during-a-load)), so when an editor command already asked for the same asset during that load, the
deferred call can add one more read. A changed `UNLOADED` slot takes its record's type without loading.

**What one update handles first.** Removed sources, so that a rename is recognised whichever of its names is reported
first; added sources come last, those at a path with a record before the others. An added or changed source is not
imported when its record is `OK`, not stale and has the file's size and write time: the editor wrote and imported it
itself, or the start-up scan did. The watcher takes its first look before that scan, so a file saved while the engine
starts is not lost. A side file that changed or went imports every source that reads it, also when it has a record of
its own.

**Moves, copies and returns.** `add_file()` re-points the record of an asset whose own source is gone to the file that
carries its uuid now, and a moved source whose cached files are current is not imported. A file whose uuid belongs to an
asset that is still there is refused with `DUPLICATE_UUID` and remembered. The controller asks it again one watcher pass
after a file was removed (`file_watcher::pass_count()`), because a rename can report its old name one pass before its
new one. It is not asked while the asset's `.meta` is still at its path, or while the uuid has no record (the editor
deleted the asset, and undo needs the uuid). When a copy is taken up, `remember_taken_uuid()` notes the path the asset
had, and an asset that returns there takes the uuid back. The guide says what cannot be told apart ([Moving and copying
files](assets/guides/database-and-import.md#moving-and-copying-files)).

**Loads that failed.** A slot `FAILED` with `CACHE_CORRUPT` has its source imported once, like one with `CACHE_MISS`; if
the rebuilt file fails too, nothing more happens until the slot loads or the source changes. A load that was in flight
when its source came back is looked at again when it ends, and retried once if it failed `NOT_FOUND`.
`hold_cycle_check()` brackets the update, so a renamed folder costs one check for dependency cycles.

The controller maps watcher paths only onto the mounts on the database's own file system, the one the watcher watches,
as `find_by_file_path` does, so a change under a project folder never re-imports a mount over another file system whose
root path it shares.

### Cooker and pack determinism

`asset_cooker::cook`: validate settings (`INVALID_ARGUMENT` for an empty output directory, `NOT_FOUND` for an
unknown root), `scan()`, roots = `roots` + `alwaysInclude` + every `engine://` record (or all records with
`includeAll`, minus the `NO_IMPORTER` and `MISSING_SOURCE` strays that `roots` and `alwaysInclude` do not name;
a skipped stray outside the final closure becomes a `cook_report::warnings` entry and a WARN, one a member
depends on gets the usual non-cookable failure). `rootPrefixes` adds every record below an asset path prefix to the
roots, with or without `includeAll`, but for such strays and a file without a `.meta` that no importer claims, which
are left out with a warning; `skipPrefixes` keeps the records below one from being roots unless `roots`,
`alwaysInclude` or a root prefix names them. A record of a type registered with
`asset_type_flags::COOK_WHEN_REFERENCED` (the font and UI types) is a root in neither case unless `roots` or
`alwaysInclude` names it. Its type is known only once it is imported, so the stale candidates whose status can cook
are imported first (the set an older cook imported as roots); a candidate whose import fails fails the cook only when
the final closure reaches it, and is otherwise a warning naming it. Then **alternate** `dependency_closure` and
`import` until no member of the closure is left to import (each source at most once per cook,
`importedThisCook`), because a source's dependencies are only known once it has been imported. The stable closure
goes to `cook_settings::extendRoots`, whose new roots start the alternation again until it names nothing new (an
unknown id fails like an unknown root; an error it returns fails the cook with that error and one
`cook_report::failures` entry). Only members of the final closure are reported as non-cookable. Drop
`EXCLUDE_FROM_PACK` types, run each member's `asset_type_desc::exportInspector` on the main thread over its cooked
blob (notices into `cook_report::notices`, sorted and unique; runtime components into
`cook_report::runtimeComponents`, sorted, each once with the first member in uuid order; a refusal into
`failures`), fail with `IMPORT_FAILED` and write nothing if any member failed or was refused (every failure in the
report; the good imports stay in the cache), otherwise `pack_writer::add` every blob (re-verifying `payloadHash`),
`write` the pack and the manifest, both `tmp + rename`. `conjure_assets` still knows no concrete type: the text and
UI modules register the flag and their inspectors (C++ guide:
[Cooking, caches and packs](assets/guides/cooking-and-packs.md#the-cooker)).

`pack_writer::build` sorts entries by uuid (`add` keeps the uuids in a hash set), deduplicates payloads by
`(payloadHash, payloadSize, bytes)` through a hash, decides the layout from sizes, writes the pack once into a buffer of
its final size (a build needs the blobs plus one copy of the pack), aligns each payload to 16 bytes and writes the
64-byte header, the 72-byte TOC entries, the dependency table, the string table and the payloads; `contentHash` covers
every byte after the header. There are no timestamps and no absolute paths, so two cooks of the same content are
byte-identical (`test_asset_cooker`, `test_asset_pack`). `pack_reader::open` validates magic, format version, every
table range in subtraction form, TOC order, names that fit the string table (overlapping names are `PACK_CORRUPT`) and
the content hash before serving anything, keeping only the tables: the payloads pass through the hash `HASH_CHUNK_SIZE`
(256 KiB) at a time, and `find_by_name` searches an index of the names built at open; payloads are then read
positionally from the file (or from the buffer after `open_bytes`) and hash-checked per `read`.

### Failure handling

Nothing throws and no failure crashes a frame. The full table is in; the
cases that shape the code:

| Situation | Behaviour |
|---|---|
| unknown uuid | `FAILED(NOT_FOUND)`, one ERROR per uuid (`notFoundLogged`) |
| blob missing in the editor | `FAILED(CACHE_MISS)`; the controller re-imports and reloads on its next update |
| blob or pack corrupt | cache: a cut file is stale at the next scan; damaged bytes fail the load with `CACHE_CORRUPT`, and hot reload or the next cook imports the source once; pack: `open()` fails `PACK_CORRUPT`, the runtime refuses to start (also for names that overlap) |
| `bind<T>` vs recorded type, or blob type vs slot type | unbound ref + ERROR once per `(uuid, type)`; or `FAILED(TYPE_MISMATCH)`, also for a provisional bind's first blob and for an untyped job's output after its slot was bound to another type; a header the current record confirms re-types the slot instead |
| importer changed, so the uuid has another type | slot, handles and pin kept; old payload withdrawn and retired with its type, event `UNLOADED` with the old type; a requested load starts again under the new type; an `asset_ref` of the old type reads `nullptr` |
| loader failure | `FAILED(LOAD_FAILED` / `FINALISE_FAILED)`, WARN, event `FAILED`; `get_or_fallback` serves the fallback |
| failed dependency | dependent still finalises; WARN once |
| cycle | every member `CYCLIC_DEPENDENCY` at import (Tarjan) and again at load (DFS over the stages waiting to finalise); a member that read its blob before a refresh restarts first and the check runs again, so only a cycle in the current dependencies fails, each member once; under `load_blocking` each member of the cycle stops at once and a reload keeps its payload, while an asset that only depends on a member finalises with its fallback, and a second visit to a slot on the walk only unwinds it |
| reload failure | old payload stays, `LOADED`, `RELOAD_FAILED`; `RELOADING` again at once when a refresh was requested during the attempt |
| same-type `reload` while a load runs | queued work reads the newest blob; a stage waiting to finalise restarts; requests during a job coalesce into one more read after the attempt, also after a failure; the attempt's event can arrive with the slot already `RELOADING` or `QUEUED` |
| meta cannot be written | record `META_INVALID` (or `NO_IMPORTER` when only the importer could not be recorded), WARN, scan continues; `create_asset` removes its source |
| a meta names another asset's uuid (a copied `.meta`) | the owner keeps it ([3.1](#31-scan)); a repeated primary is `DUPLICATE_UUID`; one that `add_file` refused is asked again when files are removed, one that a scan left out at the next scan; a taken sub-asset uuid gets no record, and the import that produces it is refused with `DUPLICATE_UUID` naming the owner, nothing staged |
| a cached file of an import cannot be written | nothing replaced, staged files removed; a rename failing after another says how many were replaced |
| a path in the folder `.conjure` at the root of a mount, or at or below the cache root | never a source; `INVALID_ARGUMENT` from `add_file` / `create_asset` / `move_asset` |
| asset path leaving its mount | `INVALID_ARGUMENT` from `add_file` / `create_asset` / `move_asset`, nothing touched |
| asset path with a name that is not portable | `INVALID_ARGUMENT` from `create_asset` / `move_asset`, and from `add_file` for a source without a `.meta`; a scan writes no `.meta` and warns |
| edit of a read-only mount's asset | `PERMISSION_DENIED`, nothing touched; a missing or bad meta there is `META_INVALID` / `NO_IMPORTER` with an ERROR, never a write |
| export inspector refuses a member | `IMPORT_FAILED`, the refusal in `cook_report::failures`, nothing written |
| watcher pass failing | one WARN per distinct failure, INFO once it recovers |
| crash mid-write | `*.tmp` ignored by scan and watcher, removed on the next `scan()` |
| handles alive at manager destruction | assert in Debug / Development, ERROR log in Distribution |

### Open items

Native OS watchers behind `file_watcher` (for projects above ~50k files); zero-copy payload aliasing and memory-mapped
packs; LRU eviction (today `collect()` is explicit); stripping database, importer and cooker sources from Distribution
builds; streaming loads; several packs per export; the editor commands "regenerate uuid" / "repair meta" over the
functions this module exposes. The integration suites are implemented in
`tests/integration/test_assets_renderer_headless.cpp`, `tests/integration/test_assets_scene.cpp`; the benchmarks
`bench_asset_ref_get`, `bench_asset_load` and `bench_pack_lookup` are still owed (`tests/benchmarks/` has no assets
scenario yet).

### Related

- README: `engine/src/assets/README.md`
- C++ guide: [Assets](assets/guides/index.md), [Referencing and loading](assets/guides/referencing-and-loading.md),
  [Database, importers and hot reload](assets/guides/database-and-import.md),
  [Cooking, caches and packs](assets/guides/cooking-and-packs.md)
- handbook: [Core module](core.md) (`stable_vector`, `flat_hash_map`, jobs, vfs, reflect),
  [Module system](../extensions/module-system.md) (extension records), Architecture,
  [Testing and Benchmarks](../development/testing-and-benchmarks.md)
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
One rule: every mutating call on `asset_manager`, `asset_database`, `hot_reload_controller`,
`asset_cooker`, the registries and the watcher is main-thread only (asserted).

| Shared state | Guard |
|---|---|
| slot table | stable addresses; creation main thread only; reads lock-free through the atomics in `asset_slot`; a typed read goes through `asset_ref<T>::get()`, and only the main thread reads `object` and `type` together |
| completion vector | one `std::mutex`, swapped once per `update()` |
| source list | `std::shared_mutex` held shared for the whole `asset_source::read`, exclusive by `swap_source` / `add_source`, so a source is never destroyed under a running read (a job that has not started resolves the new source) |
| database | `std::shared_mutex`; lookups anywhere, mutations main thread; the stale check reads blob headers outside the lock |
| asset type registry | `std::shared_mutex`; `find*` and `size()` shared from any thread, `register_type` / `unregister_type` exclusive on the main thread; the hooks run outside it; `types()`, `is_in_use` and `set_hooks` main thread only |
| `sub_asset_table` | `std::mutex`; new uuids allocated by importer jobs, merged on the main thread |
| watcher result table and ready list | `std::mutex`; `add_root` waits for a pass in flight |
| `importer_registry::mImportsInFlight` | atomic; `unregister_importer` refused while non-zero |

Safe from any thread: `asset_ref` copy / `get()` / `state()` / `version()`, `asset_handle` copy / move /
destroy, `asset_type_registry::find*` and `size()` at any time (also while the main thread registers or removes a
type; a `find()` pointer stays valid until its own type is unregistered), `importer_registry::find*` between
registrations, `asset_source::contains`, `type_of` and `read`, `asset_database` lookups, `asset_cache` reads and writes.
Jobs run the blob read plus `load_cpu_stage`, importer `import()`, source hashing and the watcher stat pass (a `LOW`
job, so a main-thread wait for a frame's stage never runs it). No `std::thread` is created here; everything goes through
`core::jobs::job_system` (0 workers = inline, which most tests use).
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
| Point | How |
|---|---|
| New asset type | `CONJURE_DECLARE_ASSET_TYPE` + a `typed_asset_loader` + `register_type(make_asset_type_desc<T>(...))`; see C++ guide: [Database, importers and hot reload](assets/guides/database-and-import.md) |
| New source format | an `asset_importer`; declare dependencies through `find_asset_by_path` / `sub_asset_id`, side files through `read_side_file` |
| New blob provider | derive `asset_source` (`contains`, `type_of`, `find_by_path`, `read`; `contains`, `type_of` and `read` must be thread-safe, and each `type_of` answer linearizable with record updates so a worker can recheck its decoder) and pass it to `swap_source` / `add_source` |
| Native file watching | derive `file_watcher` (`add_root`, `snapshot`, `poll`); the controller only needs debounced changes |
| Plugin modules | `importer_extension_desc` / `asset_type_extension_desc` records instantiated by the engine's assets consumer through `register_*_extension` |
| Loaders that hold component values | override `asset_loader::release_component_values` (default `false`) so a module's component values leave the payloads before its binary closes; see C++ guide: [Database, importers and hot reload](assets/guides/database-and-import.md#loaders-that-hold-component-values) |
| Manager plumbing | `asset_type_registry::set_hooks` (`isInUse`, `onRegistered`, `onUnregistering`, `onUnregistered`) is installed by the manager; not for general use. `is_in_use` exposes the `isInUse` hook to the engine's assets module consumer |
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
```
python tools/build.py --build-dir build/mod_assets --target conjure_assets_tests --test -R assets
```

`tests/assets/` builds `conjure_assets_tests` (`conjure_add_test_module(assets)`); one `test_<header>.cpp`
mirrors every public header and `test_asset_handle_lifetime`, `test_asset_manager_load`, `test_import_cache`
and `test_export_roundtrip` cover the cross-cutting topics. Everything is headless over
`core::vfs::memory_file_system` with a 0-worker (inline) job system and, for the cases tagged `[parallel]`,
4 workers. `assets_test_support.h` provides the deterministic `test_asset` type (a line-based text format:
`dep <uuid>`, `dep-path <asset path>`, `sub <name>`, `side <relative path>`, `fail`, `warn <text>`),
`test_importer`, `failing_importer`, loaders that can be told to fail or block (`controls()`), a
`counted_asset` that counts live instances so retirement can be observed, `make_test_blob`, `test_id`,
`settle` and the `pipeline_fixture` (file system, registries, database, cache, manager over a
`cache_asset_source`).

| File | Proves |
|---|---|
| `test_asset_ref`, `test_asset_handle_lifetime`, `test_asset_slot` | 24-byte layout and the reflect contract, strong count exactness, unbound behaviour, the destructor assert |
| `test_asset_manager`, `test_asset_manager_load` | bind rules, priorities, budget (`finaliseBudget = 0` finalises exactly one per update), dependency order, failed dependency, cycles (both paths), batches (complete while a member reloads), collect, retirement after exactly `RETIRE_FRAMES`, events (unsubscribe during delivery), `flush`, `shutdown`, 1,000 blobs through 4 workers; regressions on reversed-dependency reloads, a `load_blocking` dependency timeout, failed-reload statistics, `failed_ids`, late fallbacks and mismatch logging re-armed by a new manager, an unregistered type's retired payloads freed at once while another type's wait `RETIRE_FRAMES`, types registered and unregistered while 400 loads run on 4 workers, a first load queued before its source knew the uuid keeping its type (or, with no source to tell, every type) in use while its job runs; re-typing in place (a held slot switched and its old payload retired with its type, the finalise list left and rejoined once in order, a change between queue and read, a provisional bind against an untyped worker, a re-type during a reload while one reader of each type checks payloads across 65,536 switches, a pending type kept registered until its job drains, an untyped job's decoder protected across a source change, both `load_blocking` cycle cases, unloaded and failed slots refreshing their type, a repeated watcher change deferred while the new type is pending, `reload` learning an untyped asset after its first lookup missed); `release_component_values` through a holding loader (a first load and a reload waiting for finalise restarted, a loaded asset reloaded or kept by reason, retired and fallback payloads reached); the finalise queue (priority and FIFO kept as new work arrives, no allocation per update while a load waits on a shared dependency, no stale entry left by a cycle a blocking load fails); refreshing during a load (an unread queued load or reload read once, requests after the first read coalesced into one more read, a refresh surviving a failed read, a stage waiting to finalise restarted for blocking callers and dependents, `load_blocking` finishing a refresh and a retained dependency's before it returns and not retrying a failure forever, `collect` waiting for the last requested read without a handle, a reversed edge never publishing the obsolete stage, cycles through stale stages restarting them without a failure, a real cycle failing each member once across a refresh, cancellation and re-typing superseding a remembered refresh) |
| `test_asset_type_registry` | registration rules (an export inspector on an `EXCLUDE_FROM_PACK` type refused), stable description pointers, the refused removal, the hook order (`onUnregistering` with the description present, `onUnregistered` after it is gone, neither on a refusal), `is_in_use`, `find_loader_and_version`, hooks that look types up while the registry changes, lookups on workers while the main thread registers and removes types |
| `test_asset_database`, `test_import_cache` | scan, duplicate policy, moves, `MISSING_SOURCE`, refused uuid change (and the re-created and moved-here exceptions, with the WARN for a lost meta), CSR graphs, a 200-member Tarjan component, side files, snapshot round trip and a forged record count, parallel import of 1,000 sources equal to serial byte for byte, staleness on each input, dropped sub-assets, a source rewritten mid-import, unwritable metas, paths leaving the mount; a read-only mount on its own file system (read through it and never written, refused edits, a missing or unusable meta as an ERROR, its uuid kept against a project copy, sub-assets its meta lacks) |
| `test_asset_cache`, `test_cooked_blob` | path layout, `is_valid` per field, truncation, flipped bytes, mislabelled uuid, the wrap-around regressions, the owning parse overload |
| `test_file_watcher`, `test_hot_reload` | debounce, temporaries, `add_root` during a pass, one WARN for a failing pass; leaf / flagged / unflagged propagation, settings and importer changes (a same-version switch through `write_meta()` too), no second import for a database-written meta, side files (including one missing at import), removal and return, deferral while in flight, `CACHE_MISS` self-heal and no retry loop after a failed repair; a restored source retrying its missing owner and surviving sub-assets exactly once with unchanged hashes; a side file and an added file under a mount over another file system reach no record of the watched one |
| `test_asset_source`, `test_asset_pack`, `test_asset_cooker`, `test_export_roundtrip` | the source contract over all four sources, `swap_source` under a parked read, pack validation and dedup, closure rules (a dependency swapped or deleted before the cook), all-or-nothing, byte-identical cooks, pack loads equal to cache loads; `COOK_WHEN_REFERENCED` (reached, named, unreached, a failed import, `includeAll`), `extendRoots` (repeated until nothing new, an unknown id, a returned error), export inspectors (sorted notices, first members of components, a refusal) |
| `test_asset_extension_desc`, `test_binary_asset`, `test_asset_importer`, `test_asset_loader`, `test_asset_meta`, `test_asset_payload`, `test_asset_types`, `test_assets_error` | the remaining headers |
<!-- doc-content:testing:end -->

<!-- doc-legacy-anchors:start -->
<a id="1-shape-of-the-module"></a>
<a id="10-extension-points"></a>
<a id="11-failure-handling"></a>
<a id="12-tests"></a>
<a id="13-open-items"></a>
<a id="2-identity-and-the-slot-table"></a>
<a id="3-database-scan-hashing-and-import"></a>
<a id="4-cache-layout-and-validation"></a>
<a id="5-the-load-pipeline"></a>
<a id="6-publish-retire-and-collect"></a>
<a id="7-threading"></a>
<a id="8-hot-reload-and-the-watcher-job"></a>
<a id="9-cooker-and-pack-determinism"></a>
<a id="assets-module"></a>
<!-- doc-legacy-anchors:end -->
