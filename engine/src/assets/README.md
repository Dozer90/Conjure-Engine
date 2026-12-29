# assets

The asset pipeline (`conjure::assets`, target `conjure_assets`, wave 2): stable uuid identity with
`.meta` sidecars, importers that cook sources into hash-validated blobs, an asynchronous loader with
main-thread finalisation, non-owning `asset_ref<T>` / owning `asset_handle`, explicit unloading,
hot reload with dependency propagation and a deterministic export pack. The binding design is
`docs/design/05_assets.md`; the cross-area decisions it cites are in
`docs/design/09_cross_area_resolutions.md` (R10, R23-R25, R33-R37, R43-R45). The module depends on
`conjure::core` only and knows no concrete asset type beyond `binary_asset`.

## Types

| Header | Types | Purpose |
|---|---|---|
| `assets_error.h` | `assets_error`, `assets_error_name` | the "assets" error category, built with `core::make_error` |
| `asset_types.h` | `asset_id`, `asset_type_id`, `make_asset_type_id`, `asset_state`, `asset_load_priority`, `asset_type_flags`, `asset_type_traits`, `CONJURE_DECLARE_ASSET_TYPE`, constants | identity and shared vocabulary |
| `asset_payload.h` | `asset_payload`, `make_payload`, `make_null_payload`, `payload_as` | the one type erasure of the module |
| `asset_slot.h` | `asset_slot` | lock-free per-uuid residency record (never freed before shutdown) |
| `asset_ref.h` | `asset_ref<T>` (24 bytes, trivially copyable; uuid first, slot pointer second), `asset_handle`, `ASSET_REF_TYPE_NAME` + `reflect_kind_override<asset_ref<T>>` (kind `ASSET_REF`, R25) | non-owning hot-path reference; owning, ref-counted handle; reflected component fields serialise the uuid and read back unbound |
| `asset_loader.h` | `load_context`, `finalise_context`, `asset_loader`, `typed_asset_loader<T, Intermediate>` | blob -> payload in two stages |
| `asset_type_registry.h` | `asset_type_desc` (with the optional `exportInspector`), `asset_export_inspection`, `asset_export_inspector`, `make_asset_type_desc<T>`, `asset_type_registry`, `asset_type_registry_hooks` | type registration (max 256) |
| `asset_importer.h` | `sub_asset_table`, `import_context`, `imported_asset`, `import_output`, `import_fact`, `cooked_fact_reader`, `asset_importer`, `importer_registry` | source bytes -> cooked payloads, and what Properties shows of them |
| `asset_extension_desc.h` | `importer_extension_desc`, `asset_type_extension_desc`, `register_*_extension` | trivially copyable plugin records (R37) |
| `asset_meta.h` | `sub_asset_entry`, `asset_meta`, `parse/serialize/read/write_asset_meta`, `canonical_settings_hash`, `meta_path_of` | the `.meta` sidecar |
| `cooked_blob.h` | `cooked_blob_header` (80 bytes), `cooked_blob`, `make/write/parse_cooked_blob`, `hash_bytes` | the cooked format |
| `asset_cache.h` | `cache_expectation`, `asset_cache` | `<cacheRoot>/<platform>/blobs/<xx>/<uuid>.cab`, tmp + rename |
| `asset_source.h` | `asset_source`, `memory_asset_source`, `cache_asset_source`, `pack_asset_source`, `composite_asset_source` | blob providers behind one interface |
| `asset_pack.h` | `pack_header`, `pack_toc_entry`, `pack_stats`, `pack_writer`, `pack_reader` | `content.cpak` + `manifest.json` |
| `asset_database.h` | `asset_record`, `asset_record_status`, `asset_mount`, `meta_access`, `meta_policy`, `split_asset_path`, `make_asset_path`, `is_left_out_of_scan`, `scan_report`, `import_report`, `import_diagnostics`, `deferred_import_progress`, `deferred_import_limits`, `deleted_source_keeper`, `set_aside_name`, `asset_database` (with `folder_records`) | mounts, scan, import, graphs, snapshot, editing |
| `asset_manager.h` | `asset_manager_desc`, `asset_event*`, `asset_subscription`, `asset_load_batch`, `asset_manager_stats`, `asset_manager` | the runtime manager |
| `file_watcher.h` | `file_change`, `file_watcher`, `polling_file_watcher` | debounced change detection |
| `hot_reload.h` | `hot_reload_report`, `hot_reload_controller` | watcher -> re-import -> reload dependents |
| `asset_cooker.h` | `cook_settings` (with `extendRoots`), `cook_extend_roots`, `cook_failure`, `cook_runtime_component`, `cook_report` (with `notices`, `runtimeComponents`), `asset_cooker` | all-or-nothing export |
| `binary_asset.h` | `binary_asset`, `binary_importer`, `binary_loader`, `register_binary_asset_type` | the built-in type |
| `assets.h`, `log_category.h` | umbrella, `LOG_ASSETS` | |

Private: `asset_slot_table.{h,cpp}` (slots + `slot_data`), `completion_queue.h`, `load_pipeline.{h,cpp}`
(`load_cpu_stage`, shared by jobs and `load_blocking`), `database_snapshot.{h,cpp}` (`db.bin`),
`binary_io.h` (little-endian field I/O for every on-disk format), `dependency_loop.h` (a dependency cycle as a loop of
paths, for the Console's warning and the cook's failure), `fnv1a.h`, `path_filters.h`
(`is_temporary_path`: `*.tmp` and `*.tmp-<uuid>` atomic-write leftovers are never sources, never watched;
`is_in_state_folder`: neither is what lies in a folder `.conjure` at the root of a mount or of a watched folder).

`importer_registry::find_for_path(path)` picks the importer whose registered extension is the longest
suffix of the file name (a `.scene.json` importer wins over a `.json` one, R45); the database uses it at
scan, at `add_file` and for a meta without an importer, while `find_for_extension` keeps matching one
extension exactly. `register_importer` logs a WARN when an extension is already claimed: the first
registered importer stays the one chosen by extension and the second applies only where a `.meta` names
it. An importer may read formats it does not claim (the collision-mesh importer reads glTF but claims
only `.obj`); `asset_database::set_importer(id, importerId)` is the "import as" that pins such an importer
in a file's `.meta` with its default settings (code sweep F137).

An importer can describe its settings as an ordered JSON array and its cooked output as rows of facts for
Properties. A null file asks for the rows without I/O. Jobs use `importer_registry::fact_reader` to read a
payload. Removing an importer waits for active reads before its module can unload. Queued readers then
return `NOT_FOUND`, even if another importer takes the same id.

An importer can stop making a sub-asset without giving up its uuid. `import_context::has_sub_asset()` says whether an
earlier import reserved one: the glTF importer keeps cooking a model's collision meshes for ids it has handed out, also
after its Collision setting goes back to None, so colliders that name them keep their shape. `watch_path()` records a
file an importer looked for and did not find, and the source is imported again when it appears.

Deviations from `05_assets.md` worth knowing: `asset_type_registry::types()` returns
`std::span<const asset_type_desc *const>` (descriptions live in their own heap blocks so a `find()`
pointer survives the removal of any other type, as the header promises); `hot_reload_controller`
defers a same-type reload of an asset still in flight until it is LOADED, and when that load fails instead
it loads the slot once more, from what is cached by then. The database offers
`mark_source_missing` / `mark_source_present` so a removed file becomes `MISSING_SOURCE` in a running
session, and `contains` / `type_of` / `status_of` as allocation-free lookups for the load path.

## Data flow

```
source + <source>.meta --scan--> asset_record (hash, importer, settings) --import (job)--> cache blob
cache / pack / memory source --load() job: read + load_cpu--> completion --update(): finalise--> publish
asset_slot.object + type <-- asset_ref<T>::get()              events LOADED/RELOADED/FAILED/UNLOADED
watcher poll -> hot_reload_controller -> database.import(dirty) -> manager.reload(changed + flagged dependents)
watcher poll -> update_sources(".cs") -> database.import(C# sources whose file or sidecar changed), no live reload
asset_cooker: scan -> closure -> import stale -> extendRoots -> export inspectors -> pack_writer (uuid-sorted TOC,
              dedup payloads) -> content.cpak
```

`asset_manager::collect()` retires unpinned payloads with no strong references, leaving the slots in place.
On x86-64 Linux with GCC 15.2 Debug, `sizeof(asset_slot)` is 56 bytes and `sizeof(detail::slot_data)` is 256.
At 4,096 touched UUIDs, the two arrays, chunk directories, UUID index and table object together take
1,508,480 bytes (368.28 bytes per UUID). The average varies with capacity. This excludes payloads,
dynamic storage inside the slots and allocator overhead.

Load states: `UNLOADED -> QUEUED -> LOADING -> FINALISING -> LOADED` (or `FAILED`). A same-type reload goes
`LOADED -> RELOADING -> LOADED` with the old payload published until the new one finalises; a
failed reload keeps the old payload and fires `RELOAD_FAILED`. A dependent finalises only once every
dependency is terminal; a FAILED dependency does not fail it (one WARN; read the fallback through the
ref). When a slot is ready, `update()`
finalises at least one before enforcing `finaliseBudgetSeconds`. Completed stages enter the finalisation queue
by priority and then request order. Waiting entries keep their order and reuse that storage
across frames while their dependencies load.

A game maker can edit a loaded document or reimport a mesh again while its previous load is still running.
For a known type, `reload` leaves unread work queued and restarts a stage waiting to finalise, dropping its obsolete
dependencies. Requests during one outstanding job coalesce into one more read. If its dependencies form a cycle,
the manager restarts the outdated stages and checks again before reporting a cycle. Only the current dependency
graph can fail a cycle. A blocking walk can still contain a stage that has already restarted or failed, so a second
visit only unwinds that walk. A real cycle fails each participating attempt once. When an attempt
publishes or fails, the manager queues a reload if a payload remains or a retry otherwise. An event for that attempt
can arrive with its slot already `RELOADING` or `QUEUED`. Blocking loads finish the requested refresh inline, leaving
unrelated work to the async pipeline. Cancellation discards the request along with its stage. A replacement type
already reads the latest blob. The watcher still keeps its own deferred report and queue.

Re-import keeps the UUID and slot. Before switching type the manager withdraws the object, reports
`UNLOADED` with the old type and drains stale work. Only the main thread may pair raw object and
type reads. `asset_ref<T>::get()` checks the type between object reads, retries on pointer change
and returns null on mismatch. A typed bind without a source is provisional. A conflicting first
blob fails with `TYPE_MISMATCH` even if the load began before the bind.

Replaced, withdrawn and collected payloads live two more frames (`RETIRE_FRAMES`). A pointer from
`get()` lasts through the next frame unless `unregister_type` frees the retired payload early to
run its deleter while the registering module is still loaded (code sweep A9-1).
`asset_type_registry::unregister_type` refuses (`INVALID_STATE`) while `is_in_use` reports a loaded or in-flight
asset of the type, and otherwise runs the manager's `onUnregistering` hook before the description goes. A first
load can learn its type from a new source record or from its blob header. While its job runs, the
sources are asked again, and a job whose type no source can tell counts as a use of every type (its loader may be the
one going). A worker that began without a known type also records the type it is decoding until its
completion drains, so a change in the source cannot release that loader early.
`release_component_values` serves a module's unload (before-U0 W1 S3): with the finished jobs drained, each
loader's `release_component_values` drops the named component values from published, retired and fallback payloads and
from outputs waiting for finalise; an output that held some is destroyed and its load goes back to the queue to decode
again, for either reason, and for `MODULE_CHANGE` a LOADED asset that held some reloads (one WARN), while for `SHUTDOWN`
it keeps the stripped payload (one DEBUG line in all). The engine runs no `update` or `load_blocking` between a
`SHUTDOWN` release and `shutdown`, which drops the queue with every other in-flight load, so at shutdown nothing decodes
again. A pointer to a payload stays valid across it, but a pointer into the archive the payload held does not.
For `MODULE_CHANGE` the slot's `componentValuesStripped` flag marks a published payload that lost values.
It stays set through a failed reload until the manager replaces or withdraws the payload. A loader that
only discarded intermediate values leaves the published version usable. Known gap (a
LATER item): a job that has left its loader's registry read scope but not yet queued its completion escapes the drain,
so its output can still hold the closing binary's values when it lands.

`asset_database::last_import(id)` gives Properties the failure and warnings of a source's latest import.
After a model import, the editor can append advice about using its mesh parts with `add_import_warning`.
The attempt number keeps that advice with the import it describes.
Sub-assets read their primary's messages. A scan keeps them with the source uuid, even when a file moves.
An in-memory attempt counter lets the editor retire a failed Apply message after another import of the same file,
even when the payload is identical. A clean result needs no allocation for messages.
The next import of that source replaces them, including clearing them on a clean import. They live only in
memory and stay out of `db.bin`. The import report and log retain their path and error prefixes.
The watcher forwards each import warning to the Console with its asset path. A late notification for the
same input, including a side file already read by a direct or background import, does not repeat that warning.
The comparison uses the source, settings, and importer, so a real edit can warn even if the payload is unchanged.
For importers that describe settings, the database checks the keys in each sidecar against that description
once it resolves the importer. It names unknown keys in warnings and passes the settings on unchanged.
Importers without descriptions keep accepting their own keys without this check.

Cache validity is content based: `sourceHash` (source bytes plus side files, sorted by path),
`settingsHash` (canonical JSON), importer version, type version and blob format version are all
written into the blob header and compared at scan; mtime + size only decides whether to re-hash
(a source with side files is always re-hashed, since their changes are invisible in its own stat).
The payload hash and the number of dependencies are compared with the record too. A process that ends between an import
and the next save of the snapshot leaves a good cached file beside a record of the import before, whose dependency list
would leave an asset out of an export; that source is imported again.
Every cache, meta, pack and snapshot write is `tmp + rename`. An import stages every cached file of a source
first (`asset_cache::write_staged`) and replaces them only when all are on disk (`commit_staged`, sub-assets
first, the primary last), so a write that fails leaves every previous file in place ("nothing was replaced") and
no temporary behind. A staged file has one name whichever process writes it, so one process at a time imports
into a cache: an editor and a cook, or two editors, on the cache of one project can replace each other's staged
files. A failed import whose importer finished gives the record the hashes of what was imported, so a source whose bytes
or settings had changed stays stale and the next import replaces the whole set (a source that had not changed is as it
was: `IMPORT_FAILED`). When the importer itself failed, the record keeps its hashes: a change a scan had seen stays
stale, and a change hot reload passed straight to the import waits for the next scan. A source imported before whose
re-import failed is marked for an import by the next scan once no uuid of its meta is contested (below). Only a rename
that fails after an earlier one succeeded leaves newer sub-assets beside the older primary: the failure says how many of
the files were replaced, and the uuids of sub-assets that were new in that run are written to the meta so the next
import reuses them (A9-5). The cooker alternates `dependency_closure` and `import` until no member of the closure is
left to import (each source at most once per cook), because a source's dependencies are only known once it has been
imported; only members of the final closure can fail the cook. With `includeAll`, `NO_IMPORTER` and `MISSING_SOURCE`
records that `roots` and `alwaysInclude` do not name are not roots: each one outside the final closure becomes a
`cook_report::warnings` entry, so a stray or deleted file does not block an export. `rootPrefixes` makes every record
under an asset path prefix a root, with or without `includeAll`, and `skipPrefixes` keeps the records under one from
being any, without a warning: the export takes the content of the modules it ships (`modules://<name>/`) and of no
other. A stray under a root prefix is a warning too, and so are a `COOK_WHEN_REFERENCED` record there that nothing
reaches and a file no importer claims that has no `.meta`, in a folder where the scan can write none. The files of an
importer that is `never_packed()` are left out of both before their records are looked at, without a warning, unless the
settings name them: a script whose `.meta` is broken fails no cook. A failure's message says what is wrong and what to
do (`failure_text`: a dependency cycle is named as a loop of asset paths), since the export shows it to the maker of the
game; the warning about a stray gives its status.

A damaged cached file (A9-6). `asset_cache::read()` checks every field and the payload's hash. `read_header()`, which is
what a scan asks to decide whether a source is stale, checks the header and that the file has the size the header gives,
and reads no payload. So a file that was cut short is stale at the next scan, and a file of the right size with damaged
bytes is found only by a full read: a load, which fails with `CACHE_CORRUPT`, or a cook. Hot reload imports the source
of a slot that failed that way, as it does for `CACHE_MISS`, but once: if the load fails on the rebuilt file too,
nothing more is imported for it until the slot has loaded or its source changes. The one repair is spent when the source
was imported and the slot is asked again, so a source whose import fails (its slot waits for a change, as ever) still
gets it after an import that another caller ran, such as a reimport from the editor. A cook reads its members' cached
files when the closure is complete, imports the source of each member whose file is missing or damaged (once per cook,
like every other source, with a WARN naming it) and builds the closure again, which asks `extendRoots` once more. A file
that still cannot be read after that is the member's failure.

Without hot reload a corrupt cache read fails the load once. The manager's cache repair hook runs on the main thread,
including for blocking loads before the first update. The database marks the source for reimport and saves the same
flag as for a change of importer. Damaged parts of one source share a saved request. An intervening save also marks
any source whose import still needs to report a lost part. If the write fails, each failed load warns about its
own asset and the lost request. The next import or start repairs the source once. Further damage after
that repair can request another import at the following start. Scans still read only blob headers and sizes.

The size and write time in a record are those the source file had when the record's hash was taken: by a scan, by
`add_file()`, by a move, or by an import, which takes them before it reads the bytes. A scan keeps the record's hash
when the size, write time, mount and path match and the source has no side files. An import used to set the hash
alone, which left the size and time of the last scan beside it: a file put back as it was at that scan, with its old
write time (a copy keeps it), was then taken for the version that had been imported. Hot reload uses the same test
for a source the watcher reports as added or changed: when no import is owed (the record is `OK`, has a type and is
not stale) and the file has the record's size and write time, nothing is imported. That is so for every file the
editor wrote and imported itself (the watcher reports it a moment later, and it used to be imported a second time),
and for a file that arrived between the watcher's first look and the start-up scan. The sources that read such a file
as a side file are imported as before, and so is the source of a damaged cached file. When such a source was added,
its loads that failed with `NOT_FOUND` are asked again all the same: it can be a file that came back and that a scan
took up first (an export scans in the middle of a session).

A file that no importer reads (`NO_IMPORTER`, its `.meta` names none: a model's `.bin`, a text beside a texture) has
nothing to import. When it is added or saved, hot reload only calls `refresh_source()`, which takes its size, write time
and hash (above 16 MB the next scan takes the hash), and imports the sources that read it as a side file. It used to ask
for an import, which logged a WARN on every save. A `.meta` that names an importer nobody registered still gives that
WARN. A file whose importer was registered since its `.meta` was written gets it on the next save, as at a scan, and is
imported.

Mounts (`asset_mount`) address a root directory as `<name>://`. A mount added over another file system reads its
sources, metas and side files there, while the cache and the snapshot stay in the database's: the engine's content is
mounted that way as `engine://`, read-only, so its metas are committed, every edit of its assets is refused with
`PERMISSION_DENIED`, and its uuids are claimed before a writable mount's. The content of the project's modules is
mounted as `modules://`. Its `pathAccess` callback distinguishes writable project modules, linked plugins that can
create missing sidecars, and external plugins whose committed primary and part ids take precedence over writable
copies. A plugin taking back an id from a project copy gets a fresh import even when size and write time agree.
The scan removes the copy's cached model and parts before the import and warns if a file could not be removed.
A part that the plugin no longer produces keeps its id while the sidecar lists it. A repaired plugin sidecar
that meets a project copy asks for a restart. A linked model can finish a sidecar it created after a failed
first import, while a move into the linked folder leaves a supplied sidecar alone.
The scan warns which file scenes will show and how to give the copy its own id. The cook includes that warning
even if the copy is outside the pack, or gives it as the failure if the cook requires the copy. This is the last mount:
`open()` uses a snapshot whose mounts are the first ones configured, in their order, so a mount added after them costs
no project a new import of everything. The hot reload controller and
`find_by_file_path` see only the mounts on the database's own file system, the one the watcher watches.

A mount's root can hold the cache: an assets folder outside the project is its own file system, mounted as `""`, and
the cache (`.conjure/cache`) is opened inside it. An assets folder that is the project folder also holds the rest of
the project's `.conjure`: the files of the undo history, the ones the editor rescued (scripts, scenes and pictures with
their `.meta`), the session files. So nothing in a folder `.conjure` at the root of a mount is a source, whatever the
mount's file system and the spelling of its letters' case, and nothing at or below the cache root of the database's own
file system is one (`asset_database::is_editor_path`): the watcher does not look at the first, `scan()` and hot reload
skip the snapshot, the import log and the blobs, and `add_file()`, `create_asset()` and `move_asset()` refuse such a
path with `INVALID_ARGUMENT`. A `.conjure` further down is an ordinary folder. Otherwise the second start of such a
project registered its own cache files as assets, and every hot reload import, which writes there, set off the next. A
snapshot written before this holds those files as records; the next `scan()` drops them (one INFO line) instead of
keeping them as `MISSING_SOURCE`. The `.meta` files that were written beside the cache files stay on disk and are
ignored. A mount over another file system has no cache, so the path of a cache elsewhere than in `.conjure` is an
ordinary source there.
The rule has two edges. A mount whose own root is the cache root or lies below it has no sources at all: its scan
finds none and says nothing more, so `assets_root` must not point into the cache. And outside `.conjure` the cache's
path is compared exactly, letter case included, also on Windows: a cache folder whose name on disk is spelled another
way than the path given to `open()` is not recognised, and its files are taken for sources.

Cooked only when used (`docs/design/19_ui_system.md` 12.8, D65). The starting library under `engine://shapes/` and
`engine://skies/` ships only through a dependency, an explicit root or a root prefix, even with `includeAll`.
Other `engine://` records are roots of a cook, except a
record of a type registered with `asset_type_flags::COOK_WHEN_REFERENCED` (the font and UI types): it is cooked only
when the closure reaches it or `roots` / `alwaysInclude` name it, and `includeAll` skips it the same way, so an engine
or project font nothing uses never ships. A record's type is known only once it is imported, so the cook first imports
the stale candidates (the engine records, or every record under `includeAll`) whose status can cook, the set every older
cook imported as roots. A candidate whose import fails fails the cook when the final closure reaches it; one whose type
(known from an earlier import) keeps it out and that nothing reaches becomes a `cook_report::warnings` entry naming it.
A candidate that cannot cook (`NO_IMPORTER`, ...) is not imported, stays a root and fails as before. Once the closure is
stable (nothing left to import), `cook_settings::extendRoots` receives it and may return more roots (the export adds the
fonts that text uses); the new ones start the closure and import again, until the callback names nothing new. An unknown
id it returns fails the cook like an unknown root, and an error it returns fails the cook with that error (one
`cook_report::failures` entry, nothing written). Before the pack is written, each member whose type has an
`exportInspector` is inspected on the main thread: its notices go into `cook_report::notices` (sorted, each once), the
runtime-loaded components it needs into `cook_report::runtimeComponents` (sorted by id, each once, with the first member
in uuid order that needed it), and a refusal into `cook_report::failures`, which writes nothing. The inspector reads the
cooked blob only, so its answer is deterministic; a type that is never packed (`EXCLUDE_FROM_PACK`) cannot register one,
since it would never run. `conjure_assets` still knows no concrete type: the font and UI modules register the flag and
their inspectors.

What a cook costs (code sweep F611). The cook asks `is_stale()` per member instead of searching the stale list, and
`pack_writer` finds a repeated uuid and a repeated payload through a hash, so both grow with the number of assets and
not with its square. `pack_writer::build()` decides the whole layout from sizes first and then writes the pack once,
into a buffer of its final size: a build needs the blobs the writer holds plus one copy of the pack. The bytes are the
same as before (the uuid-sorted tables, payloads 16-byte aligned, a repeated payload stored at its first copy in uuid
order). Writing the pack to disk without holding it in memory needs a streaming write in `core::vfs`, which does not
exist yet.

What opening a pack costs (code sweep F315, F733). `pack_reader::open()` still reads every byte once, because the
content hash covers everything after the header, but it keeps only the tables: they are read whole, and the payloads
pass through the hash `pack_reader::HASH_CHUNK_SIZE` (256 KiB) at a time. A game therefore starts with its tables in
memory and not with a second copy of its whole pack. `open_bytes()` hashes the buffer where it lies. `find_by_name()`
is a binary search over an index of the named entries built at open, ordered by name and then by TOC position, so
several entries with one name still answer with the first in uuid order; the index holds TOC positions, not views of
the string table, so a moved reader stays valid.

Records without a usable uuid (corrupt, duplicate or unwritable meta) carry a transient uuid that lasts for
one run, so they are browsable (`records()`, `find_by_path`) and loads of them fail with
`META_INVALID` / `DUPLICATE_UUID`. A source that has no meta and a name that is not portable (`"x."`,
`"what?.ta"`, put there by another program on a platform that takes it) is one of them: `scan()` writes it no
meta and logs a WARN that names the file and says whether to rename it or its folder, and `add_file()` answers
`INVALID_ARGUMENT`
with the message `create_asset` and `move_asset` give. One that already has a meta stays an asset. The record
of a copy that was left out is saved in the snapshot, so the next
start knows the file for a copy; it gets a new transient uuid there. A sub-asset uuid belongs to one asset. When
the meta of another source
names it (a copied `.meta` whose top uuid alone was changed), that source keeps its primary record but gets no record
under the uuid, at scan and at `add_file()` (WARN naming the owner), and its import is refused when its importer
produces that sub-asset, before any cached file is staged: the record becomes `IMPORT_FAILED` and the error
(`DUPLICATE_UUID`) names the sub-asset the uuid belongs to and says which meta to change. So the owner's record and
cached file are never written by the other source, and deleting that source removes nothing of the owner. An entry the
importer does not produce is harmless and refuses nothing (a meta is append-only and keeps the uuids of sub-assets its
importer dropped). Who the owner is, in this order: a read-only mount's meta, even over the asset that had the uuid; the
asset that had the uuid's record before the scan, while its source is there (also at a new path, moved with its meta)
and its meta still lists the uuid, so a copy does not take it from `robot.ta` by being read first. A top uuid edited by
hand gives nothing away, since the scan refuses it, and the record of a sub-asset whose source is missing counts for
nobody: the source that produces it takes the record over (a restored `.meta`). A meta that is there but cannot be read
(the markers of a merge conflict) claims nothing, but its asset gives away nothing it has a record for while its source
is at its path: no other asset takes one of its sub-asset uuids, and a copy whose meta repeats its top uuid is left out
as `DUPLICATE_UUID`, at a scan and at `add_file()`. This protection lasts while the source remains in place
between removal of a conflicted meta and its replacement. After a repair, `add_file()` retries either transient
record. It restores the missing family at that path when the uuid matches. A new uuid gets its own family and
the old one stays missing. `meta_policy::REQUIRE_EXISTING` requires a sidecar even on a writable mount.
If a repair leaves the choice of importer to the extension, its atomic write precedes publication of the
family. A failure keeps the transient record ready for the next attempt.
Hot reload retries a record set aside by the scan when the watcher reports a stable added or changed meta.
It never creates a missing sidecar for that record. A failed repair gives one error for that change. A
successful repair imports the source and retries loads of the restored asset and its parts, even when the
blobs are unchanged. A queued source event or delayed retry can still take up a move under the uuid
refused for that copy. A change of uuid waits for the stable sidecar event.
The protection covers neither a part the source no longer produces (it has no record) nor an asset on a
machine that has no record of it (a fresh clone with
the conflict committed), where the copy takes the uuid and keeps it after the repair, because nothing there says which
of the two was the original. Next in the order, at an import, `add_file()` or `write_meta()` but not at a scan: with no record,
the meta the last scan or import found keeping the uuid for a sub-asset its source does not produce now; and only then
the first source in claim order (a fresh clone, a lost snapshot, or two sources of one import): read-only mounts, then
the mount mounted first, then the shorter path, then the path that sorts first. A copy nearly always has the longer name
(`robot - Copy.ta`, `robot (1).ta`), so the original usually keeps its uuids on a machine that has no snapshot. Where it
does not, the original is the source refused there, and as it was never imported on that machine it cannot be loaded
until the copy's meta is repaired. The table of records stays in path order whoever is asked first.

A scan asks for an import that the cached files alone would not in three cases. A source that had the record
and loses it at the scan, and a source that comes back from `MISSING_SOURCE` and finds its uuid taken, are
imported once, so the refusal says who has the uuid instead of the sub-asset vanishing without a word. A source
imported before, whose last import failed, is tried again once no uuid of its meta is contested: that is how
the original gets its sub-asset back after the copy was deleted or its meta repaired. It is tried at every
start, and by a cook that reaches it, until an import succeeds, so a source whose import keeps failing for a
reason outside its own bytes runs its importer at each start, and fails an export that needs it. A sub-asset
of such a source that has neither a record nor a cached file gets a record without a type at that scan. An
export whose scene names only the sub-asset (a mesh, not its model) then still reaches the source: the cook
imports it, and a failed import fails the export instead of leaving the sub-asset out of the pack. The mark is
not saved, so a scan that leaves one on a source that can be imported does not write the snapshot (the import
that follows does), and a start that ends before its import still tells the source at the next one. A marked
source whose importer is not registered waits for nothing and holds no snapshot back. Nothing else is noticed: an entry removed from the
original's meta by mistake and put back after a start leaves the original without that sub-asset, with no
message, until it is imported again. A uuid that one meta gives to two different sub-assets, or to a sub-asset
and the asset itself, is refused before the importer runs when an import is asked for. The scan only warns, so
a model that was imported stays usable. The same entry twice (one sub path, one uuid: a merge that kept both
sides) counts once. Uuids are never rewritten for the user. After the entry is removed from the copy's meta,
the copy has to be imported again (Reimport) to give its sub-asset a uuid of its own, and after it the original
if that was the one refused (A9-4). The same copy made without changing the top uuid (a model copied together
with its `.meta` in a file manager) is a repeated primary uuid, and the same rule decides: the asset that had
the uuid before the scan keeps it while its source is at its path and its meta still declares it or cannot be
read, and the copy is `DUPLICATE_UUID`, whichever of the two names is asked first. So does a meta whose top uuid is another
asset's sub-asset. An asset whose source has left its path keeps nothing (the file that carries its uuid is
that asset, moved), nor does a path whose meta the scan had to write (a new asset), and a read-only mount's
uuids still come first. Of two files that carry the uuid of an asset that left its path, one that the last
scan left out as a copy comes after one it did not know: an old backup copy does not become the asset because
its name is asked first, and the original that was moved does. (A copy that hot reload refused and no scan has
seen has no record, so the next start does not know it for a copy.) With no such asset (a fresh clone, or the
original gone) the first source in the claim order keeps the uuid. A uuid edited in an existing
`.meta` is refused at scan (ERROR,
in-memory uuid kept), except for a meta the scan itself created, for the uuid of a known asset
that left its old place (moved here), and where another file that was not known as a copy declares the old
uuid now. That last case is an asset moved with its meta while another file, with a meta of its own, took its
place (a pull does this): the moved file keeps the uuid, its sub-assets and its cached files, and the file at
the old path is a new asset under its own uuid, which inherits nothing. Removed sources become `MISSING_SOURCE` (at scan, or at once
through the hot reload controller); loaded payloads stay loaded and fresh loads fail `NOT_FOUND`
until the file is back. Hot reload then retries the loads that failed for it. A load that was still in flight
at that moment may have read the record just before: the controller looks at it again when it has ended and
retries it once if it failed `NOT_FOUND` and the record is OK.

If a missing record waits at the path of a restored source, `add_file()` accepts the source when
its `.meta` supplies a different, unused uuid. The live family gets the path lookups, as at scan.
When both families have a part at the same path, `find_by_path` returns the part of the primary
that owns the source path, even if the replacement later goes missing too. A part only the older
family had still resolves to its missing record. References by uuid retain their original targets.
Restoring only a missing record and its optional sidecar gives that family the same precedence.
The older family keeps its uuids and is visible by path again if the restored family is removed.

A source moved or renamed with its `.meta` outside the editor while it runs keeps its
record: `add_file()` of a file whose meta carries the uuid of an asset whose own source is gone (marked missing,
or no file at its path) re-points that record and its sub-assets to the new path. The uuid, the cached files and
the place in the dependency graph stay, and nothing is imported while the bytes and the settings are the same
(F299). While the uuid's source is still there the file is a copy and is refused with `DUPLICATE_UUID`, as is a
meta that carries a sub-asset's uuid, and a read-only mount on either side. Hot reload handles the removed
sources of a poll before everything else, so a move is recognised whichever of its two names the watcher
reports first (a rename that only changes letter case reports the new name first), and it does not import a
moved source whose cached files are current. It remembers each file it refused as a copy, with the uuid, and
asks again one watcher pass after a file was removed (`file_watcher::pass_count()`): a rename can report its
old name one pass before its new one, and the file that was really renamed has to be seen before an older copy
is offered the uuid. So copying first and deleting the original later ends as a move too, and of several
copies the likeliest takes the uuid, in the order given next. Added sources are handled last: first
a file at a path that has a record, then the others in the claim order. Of several files with the uuid of one asset,
the one whose path differs from the asset's in the fewest names is asked first, then one with the size and write
time of the record: when `art` is renamed to `stage`, `stage/props/robot.gltf` is the asset and not the backup
`stage/old/robot.gltf`. The refused copies are asked in that order too. (A scan has the claim order alone: the same
rename while the editor is closed gives the uuid to the shorter path.) Two things make a copy wait. While
the asset's `.meta` is still at its path with the uuid, the asset is not gone (a tool that writes a file anew deletes
it first), and the file
that comes back finds its uuid where it left it. And while the uuid has no record, the editor itself deleted
the asset: undoing that registers the file again and needs the uuid free, so the copy is the asset only at the
next start. An asset that comes back to the path it had after a copy took its uuid (a branch switched and
switched back) takes the uuid back, and the copy is a refused copy again. It is imported once, since its record
lists the side files the copy read. The database remembers which path lost its uuid to a copy
(`remember_taken_uuid()`) and saves that in `db.bin`, so an asset that comes back while the editor is closed gets
the uuid back too, from the next scan. The memory ends when the asset is at its path again, when the editor moves the
asset, and at the first scan that finds no record of the uuid. It also ends when the copy has become the file people
work on: a scan notes what the copy holds, and a later scan that finds other content there, with the asset still away,
ends it. A give-back is a WARN that names both files and says how to keep the other one. A scan that gives the uuid to
a file it knows for a copy remembers the same (an export scans in the middle of a session). Three limits: an asset that
comes back to another path is the one left out; so is one that was away at a start where the copy was new to the scan,
since that looks like a move; and until work on the copy in a later run of the editor has ended the memory, an old
version of the asset that somebody puts back at the old path becomes the asset again, however long ago it left. A copy
that goes, or is renamed, is forgotten at its old path (`forget_left_out()`), and with the editor closed a file with
the size and write time of the asset's record is not taken for the copy that was there, so an asset can be moved to the
place of a copy. `add_file()` also asks a file again
that a scan had left out as a copy (an export scans in the middle of a session), and that record ends when the
file is registered. The refusal names the file that has the uuid, which the project uses, and what to do for
each of the two: a copy is deleted, or its `.meta` is, which makes it an asset of its own; if the refused file is the
one to keep, the other is removed. (Where a copy took the uuid, the refused file can be the asset.) When the uuid is
with a read-only mount's file (the engine's own font) or with a sub-asset, it only says to delete the `.meta` beside
the refused file.
When another file has taken the asset's path (numbered files that a rename shifts by one), the refused file may be
the asset itself: the refusal says to keep both files and restart, and the next scan tells them apart. A move repairs nothing: a source whose import had failed, or whose
meta lists a sub-asset uuid that another asset took while it was away, is imported once at its new place, which
brings the sub-asset back or says who has it. Sub-assets that the records know and the moved `.meta` lacks (an
import that ended after the move wrote them at the old place) are written into it. A side file that changed or
went imports the sources that read it, also when the side file has a record of its own, and also a source that
arrived in the same update with its cached files in order: a model moved before its side files, or with them
on a disk that ignores case, reads them at their new place from then on. A model whose side file is deleted in
place is therefore imported at once, and fails if it cannot do without the file. A folder of moved sources
costs one correction of the path lookup per file and one check for dependency cycles per update
(`hold_cycle_check()`), not a rebuild of every table for each file (a file whose path two records share, such as
one whose `.meta` was lost and written anew, still costs that rebuild). A successful re-import retries those
failed loads once for the source and
its surviving sub-assets, even when the payload hashes are unchanged. A dropped sub-asset stays
unavailable. The importer named in the `.meta` is authoritative at import time: an importer change made
by hand re-imports with the new importer (an unknown name makes the record `NO_IMPORTER` until the
meta is fixed). A blob header names no importer, so an imported primary switched to another importer
(`write_meta()`, or a meta that differs from the previous record at scan) stays stale until imported. A
meta the scan creates over a known asset's path logs a WARN naming both uuids. Blob and pack readers validate every declared range in subtraction form, so a corrupt
header cannot wrap a sum past the buffer and reach an allocation or a wild read; the cycle checks
(database Tarjan pass, manager load-time DFS) are iterative, so dependency depth is not bounded by
the stack. Every load compares the blob's `typeVersion` with the registered type's version
(`load_cpu_stage`, through `find_loader_and_version`, one lookup for both): a mismatch fails that asset alone
with `TYPE_VERSION_MISMATCH`, so a pack cooked before a type's version changed still loads its other entries
(code sweep F185; the cache already treated such blobs as stale). The pack reader also rejects non-zero header
flags and header padding as `PACK_CORRUPT`, because the content hash covers only what follows the header.

When the source is already gone, `capture_missing_asset()` stores its family of records, dependencies
and exact optional sidecar. `restore_missing_asset()` restores only that missing family after checking
the destination and all claimed ids. A returned source, a new owner or an occupied sidecar stops it.
A missing asset whose path another asset has taken (`is_shadowed()`) is only its records: deleting,
capturing and restoring it leave the file and the sidecar at the path alone.

For several primaries, `delete_assets()` preflights the whole group and stages all its files before
removing any. A single pass erases selected records and their children, collecting blob ids at the
same time. The database rebuilds its indexes and requests a snapshot once for the group.

Deletion checks the source and sidecar before staging either under a unique sibling name. It preserves
read handles for large files and copies small files. The database removes the records and cached blobs
only after both removals succeed. A failed staging or removal restores the original names. If recovery
itself fails, the error names the affected file and any saved sibling left for recovery.

A caller that wants the deleted files back later passes a `deleted_source_keeper`: it gets each staged source in
place of its removal and moves it away, and moves it back when a later file fails. The editor's undo keeps large files
that way. After the first 256 selections with a keeper, preflight still checks readability but releases the read
handle of each further large source. The staged name protects it until the keeper moves it. All moves and remaining
opens finish before the first removal, so a shortage of handles needs only renames to recover. Large sidecars keep
their own handles throughout. On refusal, `delete_assets` can report whether every staged file came back.
`set_aside_name()` gives the same kind of name to a caller that replaces a file and wants the old one back if that fails.

Each staged file keeps its name before the `.tmp-delete-<uuid>` suffix when the name fits. Long
names use the suffix alone. After an interrupted delete or replacement, `scan()` warns once per leftover and
leaves the files in place for recovery. The watcher and hot reload ignore them.

`relocate_sources()` is the editor's move and rename. It takes any number of files of `assets://`, side files too, and
a callback that moves them and their `.meta` on disk. All paths change together after the callback succeeds; uuids,
parts, dependency edges, and loaded payloads stay, and nothing is imported. The caller edits the files that name others
by path (a glTF, a UI document) and passes them as `rewritten`, which marks them for the next import. The call is
refused during an import, inside a batch, while deferred imports are left, for a name that is not portable or taken,
and for a source that is missing, a refused copy, or without a readable `.meta`. `move_asset()` renames one source and
its `.meta` and leaves its side files where they are.

A folder has no record and no `.meta`, so the database never hears of an empty one; the Assets panel lists folders from
the disk.

Whole-folder moves keep the source families, part claims and dependency edges together in history.
The database checks ownership before the rename and rebuilds its indexes once after success.
Restoring the records does not run an importer. A later watcher pass can reimport a model after
its side files reappear. Permanent removal also drops the cooked blobs of the sources and their parts.
Permanent deletion first moves the folder into a marked sibling named
`.conjure-folder.tmp-delete-<uuid>`. Its descendants are excluded from imports and watching.
The first project scan retries a partial purge only when `remove.tmp` names that exact folder.
It removes the staged `entry` without following links, clearing read-only flags where allowed,
and leaves unrelated files alone.

A rollback must be able to recreate the original name. Deleting a source or sidecar and capturing
a missing asset for undo therefore require portable file and folder names. Rename any offending
file or folder in the file manager first, keeping the source and `.meta` names together.

Whether a source needs an import is kept on its record (`is_stale()`, `stale_ids()`). `scan()`, a loaded
snapshot and the first edit after the registered importers or asset types changed check the cached blob headers
of every source. Any other edit of one asset (an import, `add_file()`, `write_meta()`, a source marked missing
or present, a delete) checks only the sources it touched, so its cost does not grow with the project (code
sweep F301). Damage to the cached file of an asset the edit did not touch is therefore found by the next scan
or by the load that needs the file, not by the next unrelated edit. An `import()` with nothing to import
returns before it writes the import log or the snapshot, so the log keeps the last real run.

Every edit also asks for the snapshot, which holds every record. A caller that makes many edits in one go brackets them
with `hold_snapshot()` and `release_snapshot()`: the writes are collected and the last release writes once, and only
when an edit asked. `hot_reload_controller::update()` holds one for its whole frame, so a branch switch that adds or
removes fifty files costs one snapshot write, not fifty-one (a changed file is only noted for the frame's one import).
`save_snapshot()` itself always writes. A process that dies with a hold open has a snapshot one frame older, which the
next start's scan reconciles.
`has_open_batch()` reports a snapshot hold or an import in progress. The editor checks it before
collecting unused payloads so a multi-frame drop remains protected between imports.

The editor opens a project before every stale source is imported (code sweep F732). `defer_stale_imports()` takes the
place of the start's `import_stale()`: it lists the stale sources, the smallest file first, and they stay stale until
their turn. `import_deferred()` imports the next batch, which `deferred_import_limits` keeps to a number of sources and
an amount of source bytes, since a batch is held in memory at once. `import_deferred_for()` imports the listed ones
among some ids now, for something that is about to load them, and `advance_deferred()` puts them at the head for
something that can wait a moment. The one door for the former is `asset_manager::set_load_hook()`, which runs before
every load and before the loads of an asset's dependencies, and which hears at once about the loads that were queued
before it was set, so native code that loads need not know about the list. A script has to: `AssetRef.Load()` refuses an
asset that has no type yet before the manager hears of it, so no script may run while sources are listed.
The subsystem installs the hook even after a clean scan. A later `defer_copies()` starts a queue in copy order,
with a batch boundary before the prefabs. A requested copy can then be imported before its normal turn.

`import_deferred_closure()` imports an asset and all it uses side by side, round by round, for a scene that is about to
open; `deferred_used_by()` names one round of it, for a host that imports them itself between its frames. Both find the
source of a sub-asset that only the pulled `.meta` knows by the claim the scan noted.

All of it runs on the main thread and ends inside the call, so an import never runs beside hot reload, a delete or a
cook. Every import takes its sources off the list, whoever asked for it and whatever comes of it: a file that is saved
while it waits is imported by hot reload, one that was moved is imported where it is now, and one that fails waits for a
change to its file as always. `delete_assets()` takes what it deletes off the list at once; it counts as done. Hot
reload leaves a listed source alone when only the `.meta` that the scan wrote for it is reported. A changed importer or
setting does not wait: `write_meta()` takes the source off the list, for its caller or hot reload to import, and hot
reload imports it at once when the `.meta` changed on disk. A dependency cycle with a listed source in it is not judged
until that source is imported, because a reference that was turned round looks like a cycle while only one of the two
files is. The import log is written once, at the end, with every failure since the list was made. The snapshot is saved
at the end and every 25 imports, so a crash costs little, and `stop_deferring_imports()` does both when the editor
closes early: the next start finds the rest stale. A switch to another importer survives that: a cached file does not
say which importer made it, so the snapshot keeps the record without one until the import. A source that a scan found it
lost a sub-asset goes first, and while it is listed no snapshot of the deferral is saved: the one from before the scan
is what lets the next start find it. These saves go around no `hold_snapshot()`, and the deferral itself holds none, so
`has_open_batch()` is false between two batches.

## Threading

One rule (D13): every mutating call on `asset_manager`, `asset_database`, `hot_reload_controller`,
`asset_cooker`, the registries and the watcher is main-thread only (asserted). Safe from any thread:
`asset_ref` copy / `get()` / `state()` / `version()`, `asset_handle` copy / move / destroy (atomic
counter), `asset_type_registry::find*` and `size()` at any time (shared mutex, taken exclusively by
`register_type` / `unregister_type`, whose hooks run outside it so they may look types up; `types()` returns a
span no lock can cover, so it is main-thread only; code sweep F025), `importer_registry::find*` between registrations,
`asset_source::read`, `asset_database` lookups (shared lock), `asset_cache` reads and writes. Jobs
run the blob read + `load_cpu_stage`, importer `import()`, source hashing and the watcher stat pass.
Shared state and its guard: the completion vector (mutex, swapped once per `update()`), the source
list (shared mutex, held for the whole `asset_source::read` so `swap_source` / `add_source` can never
destroy a source under a running read), the watcher result table (mutex; `add_root` waits for a pass
in flight), the database (shared mutex; the stale check reads blob headers outside it), `sub_asset_table`
(mutex). Slots never move and are never freed, so `asset_ref` reads need no lock. In-flight accounting
belongs to `drain_completions()` alone: every scheduled job produces one completion, which is counted
whatever became of its slot; the load-time cycle check only follows slots whose stage has completed
(their dependency list is the one from the new blob), never slots still queued or in flight.

`load_blocking` runs the pipeline inline (dependencies first, cycle guarded). A job that already owns
the slot is handled through `job_system::wait_until`: while it is still queued the caller runs it itself,
and while a worker runs it the caller sleeps until it completes or the call's deadline, `blockingTimeoutSeconds`
after the call began, has passed. The caller used to yield for both, and timed out with its own job queued
behind busy workers (code sweep F584). `TIMEOUT` has two causes: a worker was still running the load at the
deadline, or the deadline had already passed when the walk reached a slot with an unfinished job (a timeout
of 0, or earlier loads of the same call used it up), and that job is then neither run nor waited for. The
deadline is one for the whole walk and cuts no load short: loads that run on the caller, inline or as a
taken job, do not read the clock.
Inside a frame it logs one WARN per frame (R23). A script caller (`WARN_INSIDE_FRAME_SCRIPT`) gets the WARN
in C# words; `EXPECTED` callers are not reported. `shutdown()` waits for in-flight jobs and discards
their completions; the destructor asserts that no external `asset_handle` is alive.

## Testing

`tests/assets/` builds `conjure_assets_tests`:

```
python tools/build.py --build-dir build/mod_assets --target conjure_assets_tests --test -R assets
```

Everything runs headless over `core::vfs::memory_file_system` with a `job_system` of 0 workers
(inline) and, for the asynchronous cases, 4 workers. `tests/assets/assets_test_support.h` provides
the deterministic `test_asset` type (`test_importer`, `test_loader`, dependency declarations through
a tiny text format, a failing importer, a loader that can be told to fail or block) and the
`pipeline_fixture` (file system, registries, database, cache, manager). One test file mirrors every
public header; `test_asset_handle_lifetime`, `test_asset_manager_load`, `test_deferred_imports`, `test_import_cache` and
`test_export_roundtrip` cover the cross-cutting topics named in the design. `test_asset_cooker`
proves that two cooks of the same content are byte-identical.
