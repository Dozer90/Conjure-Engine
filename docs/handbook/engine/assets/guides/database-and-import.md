[Engine](../../../engine.md) → [Assets](../../assets.md) → [Assets](index.md)

# Database, importers and hot reload
<!-- doc-template:guide -->

|---|---|
| Name | Database, importers and hot reload |
| Module | Assets |
| `#include` | `conjure/assets/asset_database.h`, `conjure/assets/asset_importer.h`, `conjure/assets/asset_loader.h`, `conjure/assets/asset_meta.h`, `conjure/assets/asset_payload.h`, `conjure/assets/asset_type_registry.h`, `conjure/assets/binary_asset.h`, `conjure/assets/file_watcher.h`, `conjure/assets/hot_reload.h` |
| Overview | [Assets](../../assets.md) |

<!-- doc-content:purpose:start -->
The editor side of the pipeline: how sources become records with stable uuids, how a module adds a file type
(an importer that cooks it and a loader that reads the cooked result), and how changed files are picked up
while the editor runs. Headers: `conjure/assets/asset_database.h`, `conjure/assets/asset_meta.h`,
`conjure/assets/asset_importer.h`, `conjure/assets/asset_loader.h`, `conjure/assets/asset_payload.h`,
`conjure/assets/asset_type_registry.h`, `conjure/assets/binary_asset.h`, `conjure/assets/file_watcher.h` and
`conjure/assets/hot_reload.h`. Everything is in `namespace conjure::assets`. None of this runs in a shipped
game; the runtime only reads packs ([Cooking, caches and packs](cooking-and-packs.md)).
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example-a-project-database"></a>

Copied from the fixture in `tests/assets/assets_test_support.cpp`. The manager owns the type registry; the
database reads it to know each type's version.

```cpp
#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_source.h"
#include "conjure/assets/binary_asset.h"

#include <memory>
#include <utility>

using namespace conjure;
using namespace conjure::assets;

core::result<void> open_project(
  core::vfs::file_system &files,
  core::jobs::job_system &jobs,
  importer_registry &importers,
  asset_manager &manager,
  std::unique_ptr<asset_database> &outDatabase
) {
    CONJURE_TRY(register_binary_asset_type(manager.types(), &importers));

    outDatabase = std::make_unique<asset_database>(files, importers, manager.types(), &jobs);
    CONJURE_TRY(outDatabase->add_mount("assets", "assets"));
    CONJURE_TRY(outDatabase->add_mount("engine", "engine"));
    CONJURE_TRY(outDatabase->open(".conjure/cache", "windows"));      // loads the db.bin snapshot if valid
    manager.swap_source(std::make_unique<cache_asset_source>(*outDatabase->cache(), *outDatabase));

    CONJURE_TRY(outDatabase->scan());                                 // metas, uuids, the stale set
    CONJURE_TRY(outDatabase->import_stale(jobs));                     // cooks every stale source into the cache
    return {};
}
```

> [!IMPORTANT]
> Register every importer before `scan()`: a source whose extension has no importer gets a `.meta` and a uuid
> (so it is browsable) but its record is `NO_IMPORTER` and it never loads until an importer exists and the
> source is scanned again.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Add a file type the engine does not know | derive `asset_importer` and `typed_asset_loader<T, Intermediate>`, declare the type with `CONJURE_DECLARE_ASSET_TYPE` |
| Register the type and importer | `types.register_type(make_asset_type_desc<T>(loader))`, `importers.register_importer(importer)` |
| Mount content that lives on another file system and must never be written (the engine's) | `add_mount(name, rootPath, fileSystem, true)` ([Mounts](#mounts)) |
| Find out what the project contains | `asset_database::records()`, `find(id)`, `find_by_path(path)`, `asset_path_of(id)` |
| Re-import what changed | `database.scan()` then `database.import_stale(jobs)` |
| Change an asset's import settings | `read_meta(id)`, edit `settings`, `write_meta(id, meta)` |
| Import a file with an importer other than its extension's | `set_importer(id, importerId)`, then `import` |
| Rename, create or delete an asset from a tool | `move_asset`, `create_asset`, `delete_asset`, `delete_assets` ([Deleting assets](#deleting-assets)) |
| Move several files at once, side files among them | `relocate_sources` ([Moving files from a tool](#moving-files-from-a-tool)) |
| Take a whole folder out of the project, and put it back | `capture_folder`, `move_folder`, `discard_folder` ([Whole folders](#whole-folders)) |
| Let people edit an importer's settings, and show facts about the result | `asset_importer::describe_settings`, `describe_cooked` ([Settings and facts](#settings-and-facts)) |
| Pick up file changes while the editor runs | `polling_file_watcher` plus `hot_reload_controller::update()` each frame |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The database

`asset_database` knows every source under its mounts, the uuid and sub-asset uuids of each, the importer and
settings it uses, the hashes of its inputs and the dependency graph between assets. Construct it with the file
system, the importer registry, the type registry and an optional job system (used to hash sources in parallel
during `scan()`); then `add_mount()` the roots (`"assets"`, `"engine"`), `open()` the cache for a platform and
`scan()`.

| Signature (short) | Purpose |
|---|---|
| `result<void> add_mount(name, rootPath)` / `add_mount(name, rootPath, fileSystem, readOnly, pathAccess = {})` / `span<const asset_mount> mounts()` | roots, scanned in the order added; the second form mounts a directory of another file system ([Mounts](#mounts)) |
| `core::vfs::file_system &vfs()` | the database's own file system: the cache, the snapshot and every mount added without one |
| `result<void> open(cacheRoot, platform)` / `bool is_open()` / `const asset_cache *cache()` | opens the blob cache and the snapshot |
| `result<scan_report> scan()` | walk every mount, create missing `.meta` files, hash changed sources, compute the stale set |
| `vector<asset_id> stale_ids()` / `bool is_stale(id)` / `result<import_report> import_stale(jobs)` / `result<import_report> import(ids, jobs)` | cook sources into the cache, one job per source |
| `void defer_stale_imports()` / `result<import_report> import_deferred(limits, jobs)` / `import_deferred_for(ids, jobs)` / `import_deferred_closure(root, jobs)` | import the stale sources in batches, after the start ([Deferred imports](#deferred-imports)) |
| `result<void> request_cache_repair(id)` | marks the source of a cached file that failed validation for an import, by the next `import_stale()` or start |
| `import_diagnostics last_import(id)` | the messages of the source's most recent import: `failure` (empty after a success), `warnings`, and `attempt`, which changes with every completed import. Empty until the first import since the database was made. Any thread |
| `result<asset_id> add_file(assetPath, policy = CREATE_IF_MISSING)` / `result<asset_id> create_asset(assetPath, importerId, bytes)` | register a new source (and write it); `create_asset` removes the source again when its `.meta` cannot be written. With the `meta_policy` `REQUIRE_EXISTING`, `add_file` answers `NOT_FOUND` for a source without a `.meta` instead of writing one; `MATCH_REFUSED_UUID` is hot reload's, for a file that was refused as a copy |
| `result<void> move_asset(id, newAssetPath)` / `result<void> delete_asset(id)` | rename keeps every uuid; delete removes source, `.meta`, blobs and records |
| `result<void> relocate_sources(paths, rewritten, move)` | several sources and their side files, all or none ([Moving files from a tool](#moving-files-from-a-tool)) |
| `result<void> delete_assets(ids, keeper = nullptr, outUnchanged = nullptr)` | several primaries together, all or none; `keeper` may move the sources away instead ([Deleting assets](#deleting-assets)) |
| `result<folder_records> capture_folder(assetPath)` / `result<void> check_folder_restore(folder)` / `result<void> move_folder(folder, restore, move)` / `result<string> discard_folder(folder)` | a folder of `assets://` with everything in it ([Whole folders](#whole-folders)) |
| `result<vector<byte>> capture_missing_asset(id)` / `result<void> restore_missing_asset(id, assetPath, backup)` | the records and the `.meta` of an asset whose file is gone, kept for an undo ([Forgetting a missing asset](#forgetting-a-missing-asset)) |
| `result<asset_meta> read_meta(id)` / `result<void> write_meta(id, meta)` | the sidecar; a changed uuid is refused; a new importer or new settings make the asset stale |
| `result<void> set_importer(id, importerId)` | "import as": the `.meta` names another registered importer and takes its default settings, the uuid is kept and the asset is stale; `NO_IMPORTER` for an unknown id. For an importer that reads a format without claiming its extension (a `.glb` as `conjure.physics.collision_mesh_importer`). A loaded asset keeps its slot, its handles and its pin; the reload after the import re-types it in place (C++ guide: [Changing an asset's type](referencing-and-loading.md#changing-an-assets-type)) |
| `result<void> save_snapshot()` | persists `db.bin` (a cache; `scan()` saves it too) |
| `void hold_snapshot()` / `result<void> release_snapshot()` | many edits, one snapshot write ([Many edits in one go](#many-edits-in-one-go)) |
| `u64 revision()` | a number that is new after every change to the records, for a list built from `records()`: equal numbers mean equal records. Staleness and the type registry are not part of it. Any thread |
| `bool has_open_batch()` | an import runs, or a caller holds the snapshot ([Many edits in one go](#many-edits-in-one-go)) |
| `void hold_cycle_check()` / `void release_cycle_check()` | many `add_file()` calls for moved sources, one check for dependency cycles |
| `void remember_taken_uuid(id, originalPath)` / `bool was_uuid_taken_from(id, assetPath)` / `void forget_left_out(assetPaths)` | what hot reload notes about copies ([Moving and copying files](#moving-and-copying-files)) |
| `bool is_cache_path(filePath)` | whether a path of the database's own file system lies in the cache, which is never a source ([Mounts](#mounts)) |
| `bool is_editor_path(filePath)` | the same for the cache and the folder `.conjure` at the root of a mount ([Mounts](#mounts)) |
| `vector<asset_record> records()` / `usize record_count()` / `optional<asset_record> find(id)` | browse |
| `bool contains(id)` / `optional<asset_type_id> type_of(id)` / `optional<asset_record_status> status_of(id)` | allocation-free lookups |
| `optional<asset_id> find_by_path(assetPath)` / `find_by_file_path(filePath)` / `optional<string> asset_path_of(id)` / `file_path_of(id)` | path conversions; `find_by_file_path` takes a path of the database's own file system and searches only its mounts, and `file_path_of` returns the path inside the record's mount's file system |
| `vector<asset_id> dependencies_of(id)` / `dependents_of(id)` / `owners_of_side_file(assetPath)` | the graph |
| `vector<string> side_files_of(id)` | the paths a source watches beside its own: the side files it read or asked for |
| `result<vector<asset_id>> dependency_closure(roots)` / `void collect_dependents(roots, outOrdered)` | transitive closure (uuid order); transitive dependents (depth order, roots first) |

`add_file`, `create_asset` and `move_asset` refuse a path that leaves its mount (`"assets://../x"`,
`"assets:///abs"`, `"assets://C:/abs"`) with `INVALID_ARGUMENT`, before touching any file. `create_asset` and
`move_asset` refuse the same way a path one of whose names is not portable (`"assets://rock."`,
`"assets://what?.png"`; `core::vfs::path_utils::is_portable_name`, see [Files](../../core/guides/files.md)), and so does
`add_file` for a source without a `.meta`. A scan that finds such a source writes it no `.meta` and warns that the file,
or its folder, has to be renamed.

A record marked `MISSING_SOURCE` does not keep its path. `add_file` accepts a new source there when the source has a
`.meta` with a uuid no other asset uses, and the path then finds the new asset. The missing one keeps its uuid, and the
path finds it again once the new asset is gone. Without such a `.meta`, `add_file` answers `ALREADY_EXISTS`.

Suppose your importer gives a wheel the sub-path `Wheel`. If a car replaces a missing car at the same path
and both have that part, `find_by_path("assets://car.model#Wheel")` finds the new wheel. If only the missing
car has it, the path still finds the old wheel with status `MISSING_SOURCE`. A reference by uuid keeps pointing
to its original part.

An import stages every cached file of a source before it replaces any: only when all of them are on disk are they put in
place, sub-assets first and the primary last. A write that fails, a full disk for one, keeps the previous version of
every part, and the failure ends in "nothing was replaced". The one window left is a rename that fails after an earlier
one succeeded; that failure reads "2 of 3 cached files were replaced, then: <the error>. Reimport the asset to finish",
and importing it again replaces the rest. Which failed imports are tried again depends on what failed. When the importer
finished and only its cached files could not be written, the record takes the hashes of what was imported, so a changed
source stays stale and the next import tries it again. When the importer itself failed, the record keeps the hashes it
had: a change a scan had already seen stays stale, while a change hot reload passed straight to the import waits for the
next scan. A source imported before whose re-import failed is tried again after a change, or at the next scan once no
uuid of its meta is contested; a start runs a scan.

Whether a source needs an import is kept on its record. `scan()`, a start (a loaded snapshot) and the first edit after
the registered importers or asset types changed look at every source's cached files; any other edit looks only at the
source it touched. So a cached file that is missing, cut short or whose header is damaged is found by the next scan or
start, and a damaged payload by the load or the export that reads it; neither is found by an edit of another asset. Hot
reload and an export then import its source once. An `import()` with nothing to import changes nothing: `import_log.txt`
keeps the last real run.
Without hot reload, a corrupt read still fails that load. The database records a fresh import for
the next import pass or start. If the snapshot write fails, check the warning and request another
import before relying on a restart.

Lookups take a shared lock and are safe from any thread; every mutating call is main-thread only.

An `asset_record` carries `id`, `parentId` (the primary of a sub-asset), `type` (known once imported),
`mountIndex`, `relativePath`, `subPath`, `importerId`, `displayName`, `importerVersion`, `sourceSize`,
`sourceWriteTime`, `sourceHash`, `settingsHash`, `payloadHash` and a `status`:

| `asset_record_status` | Meaning |
|---|---|
| `OK` | loadable |
| `MISSING_SOURCE` | the file is gone; a loaded payload stays loaded, new loads fail `NOT_FOUND` |
| `META_INVALID` | the sidecar does not parse (never overwritten, fix it by hand) or could not be created (read-only file or folder; the next `scan()` tries again) |
| `DUPLICATE_UUID` | another source has the asset's uuid ([Moving and copying files](#moving-and-copying-files)); this one is excluded |
| `IMPORT_FAILED` | the last import failed; the previous cached files are kept (unless the message says that some were replaced) and `import_log.txt` has the message |
| `NO_IMPORTER` | no importer for the extension |
| `CYCLIC_DEPENDENCY` | part of a dependency cycle; every member is flagged. A member that was `OK` gets one WARN, which names its file, the shortest loop through it in order (the first ten assets, then how many more) and what to change |

Asset paths are `"mount://relative/path#sub/path"`; `split_asset_path()` and `make_asset_path()` convert.

> [!WARNING]
> Copying a source together with its `.meta` repeats the asset's uuid, and the database never rewrites a `.meta` to fix
> it. The asset that had the uuid keeps it, and the copy is flagged `DUPLICATE_UUID`. Delete the copy's `.meta` so that
> it gets an identity of its own. A copy whose top uuid alone was changed still repeats its sub-assets' uuids: see [A
> copied `.meta`](#a-copied-meta).

The `.meta` is the identity. A uuid edited by hand in an existing `.meta` is refused by `scan()` (ERROR; the
record keeps its uuid), but two changes at a known path are not edits: a source re-created there without its
`.meta` gets a fresh uuid and starts over (the previous asset becomes `MISSING_SOURCE`, references to it break,
and a WARN names both uuids), and a source moved there together with its `.meta` from a place it has left keeps
its own uuid. Restore a `.meta` lost through version control before the next scan to keep its asset.

### Moving and copying files

People move, rename and copy sources in a file manager or with git, with the editor open or closed. The `.meta` that
travels with a file says which asset it is:

- **Moved or renamed with its `.meta`:** the same asset. Its uuid, sub-assets, cached files and loaded payloads stay,
  and nothing is imported while bytes and settings are the same. A model whose side files moved along is imported once.
- **Copied with its `.meta`:** a copy, left out while the original is there. The WARN names the file that has the uuid;
  that of the running editor also says what to do. When the original goes, a copy the running editor refused becomes the
  asset one watcher pass later. A copy that a scan left out waits for the next scan, and so does every copy after a
  delete in the editor, so that undo finds the uuid free.
- **Back at its old path** after a copy took over, as when a branch is switched and switched back: the asset takes its
  uuid back, with a WARN that names both files, also after a restart.
- **Unreadable `.meta`.** If a scan sets an asset aside because of merge conflict markers, a copy cannot claim
  its known uuid. Repair the watched `.meta` with the original asset and sub-asset uuids. Once the watcher reports
  the stable change, the open editor re-imports the source with those identities without waiting for another
  database scan. If the `.meta` has gone again by then, the editor does not write a new one
  before the next scan.
- **Another file at the old path** (a pull moves an asset and puts a new one where it was): the moved file keeps the
  uuid, and the file at the old path is a new asset.

Of several files that could be the asset, the running editor takes the one whose path differs from the old one in the
fewest names, then one with the recorded size and write time. A scan takes a file it did not know as a copy before one
it did. After that, and on a machine that has no record of the asset, the claim order decides: the earlier mount, then
the shorter path, then the path that sorts first (`robot - Copy.ta` comes after `robot.ta`). A read-only mount always
comes first.

Four cases are not told apart. An asset that comes back to another path is the one left out, and so is one that was away
at a start where the copy was new to the scan. An old version put back at the old path becomes the asset again, until a
scan has seen the copy change while the asset was away. And when a parent folder is renamed while the editor is closed,
the shorter path wins.

### Moving files from a tool

`move_asset(id, newAssetPath)` renames one source and its `.meta`, and knows nothing of side files. To move several
files, or a model with the buffers and images beside it, call `relocate_sources(paths, rewritten, move)` on the main
thread:

- `paths` holds pairs of an old and a new name, relative to `assets://`, side files included.
- `move` is called once, after every check. It moves the files and their `.meta` files on disk. When it fails it has to
  put them back and return the error, and the records keep their old paths. It must not call the database.
- `rewritten` holds the old names of the sources whose content the caller changed so that they name the new paths. They
  are stale afterwards, and the next import takes them.

On success all paths change in one step, those of the side files too. Uuids, sub-assets, cached files, the dependency
graph, and loaded payloads stay, and the call imports nothing.

| Refused before anything moves | Error |
|---|---|
| an import runs, someone holds the snapshot, or deferred imports are left | `INVALID_STATE` |
| a source in `paths` is `MISSING_SOURCE`, `META_INVALID`, or `DUPLICATE_UUID` | `INVALID_STATE` |
| a name leaves the mount, is not portable, lies in the cache or in `.conjure`, belongs to a file left out as a copy, or occurs twice among the old or the new ones | `INVALID_ARGUMENT` |
| an asset has one of the new names | `ALREADY_EXISTS` |

Assets name each other by uuid, so scenes and prefabs need no change. What names a file by its path does, and rewriting
it is the caller's part. The editor's `asset.move` does it for the project file, glTF models, and UI documents ([The AI
control protocol](../../../editor/editor/guides/ai-protocol.md#moving-and-duplicating)).

### Whole folders

The database knows files only. A folder has no uuid, no `.meta`, and no record, so a scan never reports an empty one.

Three calls take a folder below `assets://` out of the project and put it back without an import. All are main-thread
only:

1. `capture_folder(assetPath)` copies the records below the folder, sub-assets included, into `folder_records`. It
   copies no file contents. `memory()` says about how many bytes the records take, and only the same database accepts
   them.
2. `move_folder(folder, false, move)` checks that the records are still as they were captured, calls `move` once, and
   takes the records out. `move` moves the folder on disk and leaves it in place when it fails.
3. `move_folder(folder, true, move)` puts the folder and its records back. `check_folder_restore(folder)` makes the
   check for that alone: `ALREADY_EXISTS`, with the path, when another asset has a path in the folder or one of the
   uuids. A missing asset does not stand in the way.

`move_folder` answers `INVALID_STATE` when the records have changed, while an import runs or the snapshot is held, and
while deferred imports are left.

`discard_folder(folder)` deletes a captured folder for good, for a caller that cannot keep it. It works only on a folder
on disk, and answers `PERMISSION_DENIED` otherwise. It first moves the folder into a new one beside it,
`.conjure-folder.tmp-delete-<uuid>`, whose content is no source, and then removes it. After that move the folder stays
deleted: when something cannot be removed, the call still succeeds and returns a message that names what is left, and
the first scan of the next start tries again. The message is empty when everything is gone.

### Deleting assets

`delete_assets(ids)` deletes several primary assets, and `delete_asset(id)` is the same call for one. An empty list, an
id given twice, a sub-asset, an unknown id or an asset of a read-only mount is refused before anything is touched. So is
a file that may no longer be the asset's own: a `.meta` that names another uuid, a source that is back while its record
still says it is missing, and a source that has changed and has no `.meta` that says whose it is.

The files go in two steps, so that a failure can be taken back:

1. Every source and `.meta` of the whole list is renamed to a new name beside it: its own name followed by
   `.tmp-delete-<uuid>`, or that ending alone when the name would be longer than 255 bytes.
2. When all are renamed and none has changed meanwhile, they are removed. Then the records and the cached files go, the
   indexes are built again once, and one snapshot is asked for.

A `deleted_source_keeper` gets each source in the second step in place of its removal: `keep` moves the file away and
answers true, or leaves it to be removed with false. An error from it puts the whole deletion back, and `give_back`
returns the files it had moved. The editor's undo keeps deleted files this way.

With a keeper, the database checks every source for readability. Beyond the first 256 entries it closes each
large source's read handle after that check. The staged name protects the file until the keeper moves it.
Large `.meta` files keep their handles. All moves to the keeper and any remaining opens finish before the first
removal, so running out of handles at that point only requires moving files back.

`outUnchanged` tells a caller what a failure left behind: true when the deletion was refused before any change, or when
every file is back in its place.

When a rename or a removal fails, the files already handled get their names and contents back, and the records stay. If
that fails as well, the error names the file and the copy that is left. An editor that is killed in between can leave
such files too. A scan warns once for each and never removes one, and hot reload passes over them: rename the file back,
or delete it when you do not need it.

Putting a file back needs a name that every system accepts, so a file or folder with a name that is not portable is
refused. Rename it in the file manager first, its `.meta` with it.

### Forgetting a missing asset

`delete_asset` also takes an asset whose file is gone: it removes the records and a `.meta` left behind. To be able to
undo that, call `capture_missing_asset(id)` first. It returns the records of the asset and its sub-assets, their
dependencies and the exact bytes of the `.meta`, in a form only the same database reads. A source that has come back is
`ALREADY_EXISTS`.

`restore_missing_asset(id, assetPath, backup)` brings them back as `MISSING_SOURCE`, writes the `.meta` if there was one
and never makes a source. It refuses a path where a source, a `.meta` or a live asset is now (`ALREADY_EXISTS`), and a
backup with a uuid another asset has taken (`DUPLICATE_UUID`). Another missing asset may wait at the same path: the path
then finds the restored one. Both calls are main-thread only.

`is_shadowed(id)` is true for a missing asset whose path another asset has now. Such an asset is only its records:
deleting, capturing and restoring it leave the file and the `.meta` at the path alone.

### A copied `.meta`

A sub-asset uuid belongs to one asset too. When a copied `.meta` keeps the original's sub-asset entries (its top uuid
was changed by hand), a read-only mount's meta always keeps the uuid; otherwise the asset that had a sub-asset's record
keeps it, whatever the path order, while its source is there and its meta still lists the uuid; an owner moved with its
meta while the editor was closed is found at its new path. When nobody is known to have had it (a fresh clone, a lost
snapshot, or two new sources of one import), the earlier mount keeps it, then the shorter path, then the path that sorts
first. A meta that is there but cannot be read (the markers of a merge conflict) claims nothing, but no asset with
another top uuid takes a sub-asset uuid it has a record for; and a copy whose meta repeats its top uuid is left out. The
record of a sub-asset whose source is missing counts for nobody (the source that produces it takes it over, as after a
restored `.meta`), and the same entry twice in one meta counts once.

The copy gets no record under the uuid (a WARN names the owner), so deleting the copy removes nothing of the original's.
Its import is refused once its importer has produced that sub-asset, before any cached file is staged: the record
becomes `IMPORT_FAILED` and the error, `DUPLICATE_UUID`, names the sub-asset the uuid belongs to, says that one of the
two metas is a copy of the other, and names the meta to change if this asset is the copy. An entry the importer does not
produce refuses nothing: a meta keeps the uuids of sub-assets its importer dropped. An import, `add_file()` and
`write_meta()` keep such a uuid for that meta while it can be read; a scan goes by the claim order for it.

To repair it, remove the repeated entries from the copy's `.meta` and leave the original's as it is, since references to
its sub-assets use those uuids. Then reimport the copy, which gives each sub-asset a uuid of its own, and after it the
original if that was the source refused. Deleting the copy works too: the next scan marks a source whose last import
failed as stale once no uuid of its meta is contested, and `import_stale()` imports it.

### The prefab beside a model

The database registers and cooks sources; it never writes one for another asset. The editor does, for glTF models: a
`.gltf` or `.glb` that it copies into the project gets `<model>.prefab.json` beside it, an asset of its own with its own
uuid and `.meta`.

- **Copied in** by `asset.import` or by a drop on the Assets panel: the prefab is written. A name that is taken is left
  alone, with a warning, and the model is imported all the same.
- **Exported again over the same file:** hot reload imports the model, and the prefab stays as it was. **Reimport**
  (`asset.reimport`), or an import in place, renews it, if it is the file the editor wrote and still has that content.
- **Put into the folder by another program, or in the project from before:** no prefab is written. **Create prefab** in
  the model's menu makes one, and so does dragging the model into the scene.
- **Undo** takes the import and the prefab back together.

A direct model import combines the warnings for that attempt in one Console line. If there is no prefab
to renew, the editor checks for a live second mesh part before recommending **Create prefab**. An old
entry in the sidecar alone is insufficient. Read `asset_database::last_import` for the warnings that
Properties displays. `add_import_warning` checks the attempt number so a late warning cannot attach
to a newer import.

C++ guides: [A model's prefab](../../../editor/editor/guides/ai-protocol.md#a-models-prefab) has the rules of a
renewal, [Prefabs](../../scene/guides/scene-files-and-prefabs.md#prefabs) what the prefab holds.

### Mounts

An `asset_mount` (`name`, `rootPath`, `fileSystem`, `readOnly`, `pathAccess`) addresses a directory as `<name>://`.
`add_mount(name, rootPath)` mounts a directory of the database's own file system, writable.
`add_mount(name, rootPath, fileSystem, readOnly, pathAccess)` mounts a directory of another file system, which must
outlive the database. The mount's sources, `.meta` files and side files are read through that file system, while the
cache and `db.bin` stay in the database's own. Both forms refuse a repeated name with `ALREADY_EXISTS` and an empty or
malformed one (such as one holding `://`) with `INVALID_ARGUMENT`.

Add a new mount after the others. `open()` uses a `db.bin` whose mounts are the first ones configured, in the same
order, and ignores any other, so a mount added elsewhere makes the next start import everything again. The engine adds
`assets`, then `engine`, then `modules`, which holds the content folders of the project's modules.

The cache is never a source. An assets folder outside the project is mounted as the whole file system with the cache
(`.conjure/cache`) inside it, so `scan()` and hot reload skip the files at or below the cache root, and `add_file`,
`create_asset` and `move_asset` refuse such a path with `INVALID_ARGUMENT` (`is_cache_path`). A mount whose own root is
the cache root or lies below it has no sources, so `assets_root` must not point into the cache. The path is compared
exactly, letter case included: a cache folder spelled another way is taken for sources. One process at a time imports
into a cache: an editor and a cook, or two editors, on one project's cache can replace each other's staged files.

Nor is anything in a folder `.conjure` at the root of a mount, on any file system and in any spelling of the letters'
case. The editor keeps the files of its undo history there. `is_editor_path` covers both, and `scan()`, hot reload,
`add_file`, `create_asset` and `move_asset` ask it.

```cpp
#include "conjure/assets/asset_database.h"

using namespace conjure;
using namespace conjure::assets;

// 'content' holds the engine's files with their committed .meta files, and outlives the database.
core::result<void> mount_project(asset_database &database, core::vfs::file_system &content) {
    CONJURE_TRY(database.add_mount("assets", "assets"));
    CONJURE_TRY(database.add_mount("engine", "", content, true));     // engine://, read through 'content'
    CONJURE_TRY(database.open(".conjure/cache", "windows"));           // the cache stays in the database's own
    CONJURE_TRY(database.scan());                                      // creates no .meta in 'content'
    return {};
}
```

The engine mounts its own content this way. The build installs it into `<bin>/engine` beside the executables, the
application opens that folder as a read-only file system, and the asset database of an application with a project
mounts it, read-only, as `engine://`. Its first asset is the engine font, `engine://fonts/inter/inter.font.json`
(C++ guide: [Fonts and import](../../text/guides/fonts-and-import.md)). An application with no project leaves the
mount out of its database, because nothing it has can name engine content; it still reads `engine://` through the
virtual file system. A cooked game has no database: the engine assets its export cooked are in its pack.

A read-only mount is never written:

| On a read-only mount | Result |
|---|---|
| a source whose `.meta` is missing or does not parse | the record is `META_INVALID`, and an ERROR names the meta (`'<file>.meta' of the read-only mount '<name>'`); no meta is created |
| a `.meta` that names no importer, or one that is not registered | the record is `NO_IMPORTER`, and an ERROR names the meta |
| `add_file` of a source without its `.meta` | `META_INVALID` naming the meta, nothing written |
| `create_asset`, `move_asset`, `delete_asset`, `write_meta` or `set_importer` of one of its assets, or `move_asset` of another mount's asset onto it | `PERMISSION_DENIED`, refused before anything is written |
| an import that produces sub-assets its `.meta` does not list | an ERROR naming the source; those sub-assets get uuids for this run only, since the meta cannot keep them |

Its uuids are claimed before any writable mount's. A copy of an engine file placed in the project together with its
`.meta` is therefore the `DUPLICATE_UUID` record, and the engine's file keeps its uuid. `move_asset` between two
mounts on different file systems is `INVALID_ARGUMENT`, since a rename cannot cross file systems.

A mount that holds folders of several owners can pass `pathAccess`, a function that returns a `meta_access` for a path
relative to the mount. It must not call the database. `modules` uses it, with one answer per module:

| `meta_access` | For | What the database writes |
|---|---|---|
| `WRITABLE` | a module folder inside the project | everything, as in `assets` |
| `CREATE_MISSING` | a plugin linked into the project whose files lie outside it | a `.meta` that is missing, and into that `.meta` the sub-asset uuids of the first import, if nobody has changed it since. Every edit is refused with `PERMISSION_DENIED` |
| `READ_ONLY` | any other module | nothing, as on a read-only mount. A `.meta` that is missing or does not parse is a WARN here, not an ERROR |

An external plugin reserves its primary and part UUIDs ahead of writable project copies. If a repaired
sidecar now claims a copy's UUID, restart when asked so the scan can discard the displaced cache and
import the plugin's own bytes.

> [!IMPORTANT]
> Every file installed into a read-only mount needs a committed `.meta` with a fixed uuid naming its importer, and
> no file that no importer reads belongs there: the database can neither create the meta nor cook such a record.

### Windowed Export

Construct `cook_snapshot` on the main thread and keep the project open for its lifetime. The worker
scans its own database. A cached asset can still ship as scanned after a save or deletion. When the
worker needs source bytes for import, it compares them with the known hash, or checks size and write
time if it has no hash. Use `changed_input()` to name the source if it changed.

Imports use private storage, so exporting again with asset hot reload off can repeat an import.
After a successful cook, `publish_metadata()` can save new part IDs on the main thread. It checks
the source size and date and the old sidecar contents or absence before writing.

Cache blobs up to 64 KiB are copied. For larger ones each file system keeps open at most half the
smaller of `cook_control::openFileLimit` and `core::open_file_limit()`. Beyond that budget the worker
reopens blobs, checking size and date. Those checks can miss a replacement that preserves both.

## The `.meta` sidecar

`asset_meta` (`conjure/assets/asset_meta.h`) is the parsed form of `<source>.meta`: `id`, `importerId`,
`importerVersion`, `settings` (a JSON object the importer defines, opaque to the module), `subAssets` (`subPath`
to uuid) and `unknown` (top-level keys the module does not know, preserved on write; the editor keeps the stamp of a
prefab it made from a model there, as `modelPrefab`). Helpers:
`meta_path_of(sourcePath)`, `is_meta_path(path)`, `parse_asset_meta(text)`, `serialize_asset_meta(meta)`
(sorted keys, deterministic), `read_asset_meta(fs, path)`, `write_asset_meta(fs, path, meta)` (atomic) and
`canonical_settings_hash(value)`, which ignores key order and whitespace. Prefer `database.read_meta()` /
`write_meta()`: they also refresh the record, mark the source stale when its importer or settings change (even
for two importers of the same version) and refuse a uuid change.

### Sprite Sheet Settings

To import four poses from a 128 × 32 pixel file at the root of the project's assets, pass these
arguments to `asset.import`.

```json
{
  "source": "Runner.png",
  "options": {
    "pixelsPerUnit": 32,
    "spriteSheet": {
      "mode": "grid",
      "x": 4,
      "y": 1,
      "names": ["Stand", "Push", "Reach", "Land"],
      "clips": [{"name": "Run", "first": 1, "last": 4, "fps": 8}]
    }
  }
}
```

For the same importer, `options` merges into the saved settings. Arrays replace their old contents.
A change to the column count can invalidate the saved names or clips. Supply replacements in the
same edit, or send `null` for the keys to remove. When switching from cell sizes to a grid, clear
any non-zero `margin` and `spacing` that way too. Sending `"spriteSheet": null` removes an existing
sheet setting. The [texture importer](../../renderer/guides/renderer-assets.md#sprite-sheets)
checks the layout against the decoded image.

`entity.create` with `"kind": "sprite"` and `"texture": "Runner.png"` needs a current primary texture.
It checks the source size and timestamp, the sidecar's asset and importer IDs, and the settings hash
before using the cooked dimensions. The initial size in metres is the cell size in pixels divided by
`pixelsPerUnit` (default 100, range 1 to 16,384). Here the editor adds `sprite_animation` and makes
a one-metre square. A plain texture uses the full image dimensions and gets just the Sprite.

## Adding an asset type

A type needs three things: a payload struct declared as an asset type, an **importer** (source bytes to cooked
payload, on a worker, deterministic) and a **loader** (cooked payload to published value, two stages).

```cpp
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_loader.h"
#include "conjure/assets/asset_type_registry.h"

#include <array>
#include <cstring>
#include <memory>
#include <string>

using namespace conjure;
using namespace conjure::assets;

struct dialogue_asset {
    std::string text = {};
};

CONJURE_DECLARE_ASSET_TYPE(dialogue_asset, "mygame.dialogue");       // global scope, after the type

class dialogue_importer final : public asset_importer {
    public:
        static constexpr std::string_view ID = "mygame.dialogue";
        static constexpr std::array<std::string_view, 1> EXTENSIONS = {".dlg"};

    public:
        [[nodiscard]] std::string_view id() const noexcept override {
            return ID;
        }

        [[nodiscard]] u32 version() const noexcept override {
            return 1;                                                        // bump to re-import everything
        }

        [[nodiscard]] std::span<const std::string_view> extensions() const noexcept override {
            return EXTENSIONS;
        }

        [[nodiscard]] core::result<import_output> import(import_context &context) const override {
            imported_asset primary = {};                                     // subPath "" = the primary
            primary.type = asset_type_traits<dialogue_asset>::id();
            primary.payload.assign(context.source_bytes().begin(), context.source_bytes().end());
            import_output output = {};
            output.assets.push_back(std::move(primary));
            return output;
        }
};

class dialogue_loader final : public typed_asset_loader<dialogue_asset, dialogue_asset> {
    protected:
        [[nodiscard]] core::result<dialogue_asset> load_cpu_typed(
          const load_context &,
          std::span<const std::byte> payloadBytes
        ) const override {                                                   // worker thread
            dialogue_asset asset = {};
            asset.text.resize(payloadBytes.size());
            std::memcpy(asset.text.data(), payloadBytes.data(), payloadBytes.size());
            return asset;
        }

        [[nodiscard]] core::result<dialogue_asset> finalise_typed(
          const finalise_context &,
          dialogue_asset &&intermediate
        ) const override {                                                   // main thread
            return std::move(intermediate);
        }
};

core::result<void> register_dialogue(asset_type_registry &types, importer_registry &importers) {
    CONJURE_TRY(types.register_type(make_asset_type_desc<dialogue_asset>(std::make_unique<dialogue_loader>())));
    return importers.register_importer(std::make_unique<dialogue_importer>());
}
```

### Importers

`asset_importer` is called on worker threads and must be deterministic: no clocks, no hash-map iteration order
in the output, no state beyond the `import_context`. It declares `id()` (recorded in every `.meta`),
`version()` (bump it and every blob it produced is stale), `extensions()` (lower case with the dot, matched
ignoring case), optional `default_settings()` (written into new `.meta` files) and `import()`, which returns an
`import_output` with exactly one `imported_asset` whose `subPath` is empty plus any sub-assets. Each
`imported_asset` has a `type`, a `displayName`, a sorted `dependencies` list and the `payload` bytes. An importer whose
assets are all of `EXCLUDE_FROM_PACK` types can return true from `never_packed()`: a cook then leaves its files out
whatever their records say (C++ guide: [Cooking, caches and packs](cooking-and-packs.md#the-cooker)). Two more optional
functions describe the settings and the result to people ([Settings and facts](#settings-and-facts)).

The context offers `source_path()`, `source_bytes()`, `settings()`, `platform()`, `primary_id()`,
`read_side_file(relativePath)` (a file next to the source; it becomes part of the source hash and is watched, even when
it is missing, so its appearance re-imports a source whose import failed for want of it; the error is `NOT_FOUND` for a
missing file and `IO_ERROR` for one that is there and cannot be read), `sub_asset_id(subPath)` (a uuid that stays the
same on every import), `has_sub_asset(subPath)` (whether an earlier import gave that part a uuid, also when the part is
gone since), `find_asset_by_path(path)` (the uuid of another source, by asset path or relative to this
source), `watch_path(path)` (for an importer that found no asset there: the source is imported again when the file
appears) and `add_warning(message)`.

`importer_registry`: `register_importer(unique_ptr)`, `unregister_importer(id)` (refused while imports run),
`find(id)`, `find_for_extension(ext)`, `find_for_path(path)` (the longest registered ending of the file name wins, so an
importer for `.scene.json` comes before one for `.json`), `fact_reader(id)` ([Settings and facts](#settings-and-facts)),
`importers()`.

> [!TIP]
> Declare dependencies from the importer (`find_asset_by_path` for another file the source names by its path, such as a
> font document's fallback font, `sub_asset_id` for a part the source produces itself). The manager then loads them
> before your asset finalises, hot reload propagates through them and the cooker ships them with it. Anything you
> resolve at load time instead is invisible to all three.

### Settings and facts

`describe_settings()` tells the editor which settings the `.meta` can hold. It returns a JSON array, and the editor's
Properties shows the settings in that order. The default describes none. Each entry is an object:

| Field | Meaning |
|---|---|
| `key` | the setting's name in the `.meta` |
| `label` | the text beside the control |
| `kind` | `switch`, `integer`, `number`, or `choice` |
| `min`, `max`, `step`, `unit` | for an `integer` or a `number`, each optional |
| `choices` | objects with a `value` and a `title`: the options of a `choice`, or presets for an `integer` or a `number`. A preset may lie outside `min` and `max` |
| `onlyWhile` | `{key, values}`: this setting counts only while the setting `key` has one of `values`. With `automatic` and `fact` as well, a `key` that has the value `automatic` is judged by the fact of that name, and the setting counts while there is no fact yet |

An entry only describes. The importer still reads `settings()` itself and has to refuse a value it cannot use. When a
`.meta` holds a key that the description lacks, each import warns `Unknown import setting '<key>' in the .meta`, and the
importer gets the settings unchanged. An importer that describes no settings gives no such warning.

`describe_cooked(file, offset, size)` returns `import_fact` rows (`key`, `label`, `text`) about the cooked result, such
as a texture's dimensions or a clip's length. It runs on a worker and reads them from the header of the payload, which
starts at `offset` in `file` and is `size` bytes long. With a null `file` it returns the same keys and labels with empty
texts, at once and without reading. A row without a label is not shown and only supplies its value, as to `onlyWhile`.

`importer_registry::fact_reader(id)` returns a `cooked_fact_reader`, a copy of which a job can keep: once the importer
is unregistered, it answers `NOT_FOUND`. It is empty for an unknown importer. Main thread.

### Loaders and payloads

`asset_loader` (`conjure/assets/asset_loader.h`) runs `load_cpu(context, bytes)` on a worker, or on the main thread
under `load_blocking` (the bytes are valid only during the call; return something that owns its data) and
`finalise(context, cpuOutput)` on the main thread (GPU upload, device buffers). `finalise_context::dependencies` holds a
terminal handle per dependency in blob order; a FAILED one reads `nullptr`, so use the manager's fallback.
`create_fallback()` builds the type's placeholder once. `typed_asset_loader<AssetType, Intermediate>` does the type
erasure: override `load_cpu_typed`, `finalise_typed` and optionally `create_fallback_typed` (`nullopt` means no
fallback).

The erasure itself is `asset_payload` (`conjure/assets/asset_payload.h`): a `std::unique_ptr<void, void (*)(void *)>`
built with `make_payload(value)`, read with `payload_as<T>(payload)`, with `make_null_payload()` for "nothing".
You only meet it when writing a plain `asset_loader` by hand.

### Loaders that hold component values

A loader whose payloads keep decoded component values, such as an `ecs::entity_archive` of a level chunk, also
overrides `release_component_values(object, stage, componentIds)`. A module's components that are not trivially
copyable carry its binary's code, so before that binary closes the asset manager hands every published, retired and
fallback payload of your type (`asset_payload_stage::PUBLISHED`) and every `load_cpu` output still waiting for
finalise (`asset_payload_stage::INTERMEDIATE`) to the override, with the ids of the module's components. The ids
are `ecs::component_id` values passed as `u16`; the assets module never reads them. The override:

- runs on the main thread, while no load job can be decoding component values;
- destroys every value of those components inside `object`, so that the module's own code destroys them while the
  binary is still mapped;
- returns `true` when it destroyed any, and the manager then decodes the asset again: an output starts its stage
  again from the blob, and a loaded asset reloads (C++ guide:
  [Referencing and loading](referencing-and-loading.md#a-modules-component-values)).

A payload that holds a const archive cannot change it in place. The scene and prefab loaders
(`engine/src/scene/scene_loader.cpp`) swap their `std::shared_ptr<const ecs::entity_archive>` for the copy
`entity_archive::without_components(components)` returns, which is `nullopt` when no entry holds any of them, and
let the old archive go. The default override changes nothing and returns `false`, which is right for a loader whose
payloads hold no component values.

> [!WARNING]
> The values die only when the last owner lets go. An archive the payload shares with anything else outlives the
> call, and with it the values the closing binary made.

### Registering

`asset_type_registry` (`conjure/assets/asset_type_registry.h`) holds one `asset_type_desc` per type: `id`,
`name`, `version` (bump to invalidate every cooked blob of the type), `flags`, the `loader` and an optional
`exportInspector`, which the cooker calls for every member of the type it is about to pack (C++ guide:
[Cooking, caches and packs](cooking-and-packs.md#export-inspectors)).
`make_asset_type_desc<T>(loader, version = 1, flags = NONE)` fills it from the traits. `register_type(desc)` fails
with `TYPE_DUPLICATE` for a taken id, `INVALID_ARGUMENT` for an `INVALID` id, a name whose hash is not the id, a
loader that reports another type or an export inspector on an `EXCLUDE_FROM_PACK` type (it would never run), and
`OUT_OF_RANGE` past `MAX_ASSET_TYPES` (256); `unregister_type(id)` is
refused with `INVALID_STATE` while any slot of the type is loaded or in flight, and a first load whose type no
source can tell yet counts for every type while its job runs. Registering and unregistering
are main-thread only. `find(id)`, `find(name)`, `find_loader(id)`, `find_loader_and_version(id)` and `size()` are
safe from any thread at any time, also while the main thread registers or unregisters a type; `types()` is
main-thread only (C++ guide: [Referencing and loading](referencing-and-loading.md#the-type-registry)).

| Flag | Effect |
|---|---|
| `RELOAD_WITH_DEPENDENCIES` | hot reload reloads instances of this type when one of their dependencies changed (materials, models, and fonts) |
| `EXCLUDE_FROM_PACK` | never cooked into `content.cpak` (script sources, font files and their licences, and the UI's contracts manifest) |
| `PINNED_FALLBACK` | the fallback is created at registration instead of on first use |
| `COOK_WHEN_REFERENCED` | an export cooks the type's assets only when the closure of its roots reaches them or the cook names them, never as an `engine://` root or under `includeAll` (fonts, UI documents and registries; C++ guide: [Cooking, caches and packs](cooking-and-packs.md#cooked-only-when-reached)) |

`binary_asset` (`conjure/assets/binary_asset.h`) is the one built-in type: `struct binary_asset { std::vector<std::byte>
bytes; }`, imported verbatim from `.dat`, `.bytes` and `.raw` by `binary_importer`, loaded by `binary_loader`
(fallback: an empty asset). It does not claim `.bin`, since those are the buffers beside a glTF: name raw data `.bytes`.
`register_binary_asset_type(types, &importers)` registers both; pass `nullptr` for the importers at runtime. The type is
also the simplest complete example of the three pieces above.

## Hot reload

With asset hot reload off, a windowed editor allowed to run project code with scripting enabled still
calls `update_sources(".cs")`. It filters watcher events by source extension, so `.cs.meta` changes reach
the same sidecar handling as in a full update. This pass updates the database without reloading live assets.
Cache repair still goes through the asset manager's repair hook. The [script build](../../scripting/guides/hosting-and-hot-reload.md#hot-reload)
has its own switch.

`polling_file_watcher` (`conjure/assets/file_watcher.h`) stats every file under its roots on a job once per
interval and reports a change only after it has stayed the same for one whole interval, so a file written in
several steps is reported once. `hot_reload_controller` (`conjure/assets/hot_reload.h`) turns those changes into
re-imports and reloads.

```cpp
#include "conjure/assets/file_watcher.h"
#include "conjure/assets/hot_reload.h"

using namespace conjure;
using namespace conjure::assets;

class editor_reload {
    private:
        polling_file_watcher mWatcher;
        hot_reload_controller mController;

    public:
        editor_reload(
          core::vfs::file_system &files,
          core::jobs::job_system &jobs,
          asset_database &database,
          asset_manager &manager
        ) :
            mWatcher(files, jobs),                                   // DEFAULT_WATCH_INTERVAL_SECONDS, 0.5
            mController(database, manager, mWatcher, jobs) {
            for (const asset_mount &mount : database.mounts()) {
                if (mount.fileSystem == &database.vfs()) {           // the watcher sees the database's files only
                    mWatcher.add_root(mount.rootPath);
                }
            }
        }

        [[nodiscard]] core::result<void> start() {
            return mWatcher.snapshot();                              // the baseline; emits nothing
        }

        void tick(asset_manager &manager) {
            manager.update();
            mController.update();                                    // after the manager, every frame
        }
};
```

What one `update()` does: a modified source, `.meta` (settings or importer change) or side file marks its owners
dirty; a `.meta` written by the database itself (a new source's, or sub-asset uuids appended by an import) does
not; an added file is registered, or recognised as an asset that moved; a removed one becomes `MISSING_SOURCE` (its
payload stays loaded) and is restored when it comes back. A source that is as it was imported (no import owed, the
recorded size and write time) is skipped, so what the editor copies in and imports is not imported again. Loads that
failed `NOT_FOUND` while it was missing are retried once after it is re-imported, for the asset and each sub-asset that
survives the import, even when the new blobs hash the same as the old ones; a sub-asset the import dropped stays failed.
Only a re-import of their own source retries them, so an edit elsewhere never does. Dirty sources plus slots `FAILED`
with `CACHE_MISS`, or once with `CACHE_CORRUPT`, whose record is `OK` are re-imported synchronously (a source whose
import failed waits for a change to it, its `.meta` or a side file), then every changed asset and every
`RELOAD_WITH_DEPENDENCIES` dependent is reloaded in dependency order, each once. `last_report()` says what happened
(`changesSeen`, `sourcesReimported`, `reloaded`, `deferred`).

> [!WARNING]
> A reload swaps the pointer and bumps `version()`; unflagged dependents keep their payload and only see the new
> version. A failed re-import keeps the previous blob (record `IMPORT_FAILED`); a failed reload keeps the old
> payload and fires `RELOAD_FAILED`. An asset that changes while its slot is still loading is reloaded by a later
> `update()`, once it is `LOADED`, unless its importer changed its type: then the load in flight is dropped and the
> slot loads again under the new type. A changed asset that nothing has loaded only takes its new type.

The controller sees only the mounts on the database's own file system, the one the watcher watches, as
`find_by_file_path` does. A change to a file of a mount over another file system, such as the engine's content, is
not picked up while the editor runs, and a change under a project folder never re-imports such a mount, even when
the two root paths are the same.

`file_watcher` is an interface (`add_root`, `snapshot`, `poll(outChanges)`, `pass_count`), so a native watcher can
replace the polling one later. `pass_count()` says how many looks `poll()` has handed out; the controller waits for one
more after a removal. Call `snapshot()` before the start-up `scan()`, so that a file saved in between counts as a
change. `scan_now()` runs one pass synchronously for tests and tools. A pass that keeps failing (a watched root was
deleted) logs one WARN, again only when the failure changes, and one INFO when passes succeed again.

### Many edits in one go

Every edit asks for the database snapshot (`db.bin`), which holds every record. A caller that makes many edits at once
brackets them with `hold_snapshot()` and `release_snapshot()`: the edits only note that the snapshot is due, and the
last release writes it once, when one of them asked. Holds nest, and a write that fails at the release is that release's
error. `hot_reload_controller::update()` holds one for its frame, so a branch switch that changes fifty files writes the
snapshot once. `save_snapshot()` always writes.

`has_open_batch()` is true while someone holds the snapshot or an importer runs, so also between two files of an import
that takes several frames. The editor asks it before it unloads unused assets. Main thread.

### Deferred imports

A project with many new files need not wait for all of them at the start. `defer_stale_imports()`, called in place of
`import_stale()`, lists every stale source for later, the smallest file first (a source that has lost a sub-asset to
another goes before them). The sources stay stale until their turn. The engine does this when
`assets_settings::deferStartupImports` is set, and then imports the startup scene and everything it uses at once. The
editor sets it when a person starts it. All of these are main-thread only:

| Call | What it does |
|---|---|
| `import_deferred(limits, jobs)` | imports the next batch. `deferred_import_limits` holds `sources` (1) and `sourceBytes` (128 MiB); a batch has at least one source, whatever its size |
| `import_deferred_for(ids, jobs)` | imports those of `ids` that wait, now, for something that needs them |
| `import_deferred_closure(root, jobs)` | the same for an asset and everything it uses, round by round |
| `advance_deferred(ids)` | puts sources at the head of the list |
| `defer_copies(sources, boundary)` | starts a fresh queue in the supplied order. The first prefab id, if supplied, starts a new batch so the models go first |
| `next_deferred(limits)` / `deferred_used_by(root)` | which sources the next batch takes, and which ones an asset still needs |
| `deferred_imports()` / `is_import_deferred(id)` | how many there were and how many wait, and whether one does |
| `stop_deferring_imports()` | ends the list early; what is left stays stale for the next start |

A source leaves the list when its import has been tried, also when it failed. The import log is written once, at the
end.

The assets subsystem installs `asset_manager::set_load_hook` after the project scan even when nothing needs
importing at startup. Duplicate can add work later. Before a load, the hook calls `import_deferred_for` for the
requested ids. This also covers dependencies discovered during loading.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `asset_database(fs, importers, types, jobs = nullptr)` | the project's sources; see the table in [The database](#the-database) |
| `struct asset_mount { name, rootPath, fileSystem, readOnly, pathAccess }`, `add_mount(name, rootPath, fileSystem, readOnly, pathAccess = {})` | a mount over another file system, optionally never written ([Mounts](#mounts)) |
| `struct asset_meta`, `read_asset_meta`, `write_asset_meta`, `canonical_settings_hash` | the sidecar |
| `class asset_importer`: `id`, `version`, `extensions`, `default_settings`, `describe_settings`, `describe_cooked`, `never_packed`, `import(import_context &)` | source to cooked payload |
| `class import_context`: `source_bytes`, `settings`, `read_side_file`, `sub_asset_id`, `has_sub_asset`, `find_asset_by_path`, `watch_path`, `add_warning` | what an importer may touch |
| `class importer_registry`: `register_importer`, `unregister_importer`, `find`, `find_for_extension`, `find_for_path`, `fact_reader` | importers by id, extension, and file name |
| `class asset_loader` / `typed_asset_loader<T, Intermediate>`: `load_cpu[_typed]`, `finalise[_typed]`, `create_fallback[_typed]` | cooked payload to published value |
| `bool asset_loader::release_component_values(asset_payload &, asset_payload_stage, span<const u16>) const` | destroy a module's component values inside a payload before its binary closes; default `false` |
| `asset_payload`, `make_payload`, `make_null_payload`, `payload_as<T>` | the one type erasure |
| `asset_type_registry`: `register_type`, `unregister_type`, `find`, `find_loader`, `types`; `make_asset_type_desc<T>` | type registration |
| `binary_asset`, `binary_importer`, `binary_loader`, `register_binary_asset_type` | the built-in type |
| `polling_file_watcher(fs, jobs, interval)`: `add_root`, `snapshot`, `poll`, `scan_now` | debounced change detection |
| `hot_reload_controller(database, manager, watcher, jobs)`: `update`, `reloads_this_frame`, `last_report` | re-import and reload |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Assets](index.md), [Referencing and loading](referencing-and-loading.md)
- C++ guide: [Cooking, caches and packs](cooking-and-packs.md): the blob format importers produce and the cache that stores it
- C++ guide: [JSON](../../core/guides/json.md) for `settings`, [Files and the virtual file system](../../core/guides/files.md), [Glossary](../../../project-reference/glossary.md)
- 🛠 Handbook: [Assets module](../../assets.md): scan and hashing, the watcher job, determinism rules
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
