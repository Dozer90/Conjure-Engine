# Design E - Asset pipeline (`conjure::assets`)

Status: **final**. Judge's synthesis of the performance-first and robustness-first proposals.
Module: `conjure_assets`, wave 2, namespace `conjure::assets`, depends on `conjure_core` only.
Owning modules (renderer, audio, scene, scripting, plugins) register their asset types *into* this
module; it never includes their headers.

---

## 1. Overview and decisions

### 1.1 What the module does

Gives every source file and sub-asset a stable uuid (`.meta` sidecar); imports sources into
**cooked binary blobs** cached under `.conjure/cache` (editor/dev only; loading only ever reads
blobs, in editor and runtime alike); loads blobs asynchronously through `core::jobs` with
main-thread finalisation under a time budget; exposes `asset_ref<T>` (non-owning, O(1) `get()`) and
`asset_handle` (owning); hot reloads with dependency propagation; cooks a deterministic pack.

### 1.2 Binding decisions

| # | Decision | Rationale |
|---|---|---|
| D1 | Identity is `asset_id = core::uuid` (v4). Paths are editor metadata. Sub-assets (glTF meshes, materials, embedded textures) get their own uuid, persisted in the owner's `.meta` under a stable `subPath` (`mesh/0`). | Renames and moves never break references; re-import never silently changes references. |
| D2 | `asset_ref<T>` is **non-owning**: `{asset_id, const asset_slot *}` (24 bytes, trivially copyable). `asset_handle` is the **owning**, type-erased, ref-counted RAII type. | Components live in ECS chunks and are memcpy'd, cloned and serialised 10,000 at a time; an atomic RMW per copy is unacceptable. Residency is owned by scene manager, renderer and editor through handles. |
| D3 | Slots are allocated once per uuid and **never freed before `asset_manager` shutdown**. `get()` reads `mSlot->mObject` without hashing or locking, null unless an object of `T` is published. No generation counters. A uuid keeps its slot, handles and pin when its importer changes, so the slot's type can change in place: `get()` reads the object, checks the type and reads the object again (3.1) (amended 2026-12-22, #83; it was one atomic load while a slot's type could not change). | Removes the ABA/generation class of bugs at a small, bounded cost: about 370 bytes per touched uuid, index included (4,096 uuids in a 64-bit Linux Debug build with GCC 15.2: `asset_slot` 56 bytes, `slot_data` 256), without what a slot allocates itself (amended 2026-12-24, code sweep F178; it said 128 bytes). |
| D4 | Publishing a payload (first load or reload) **swaps the pointer and bumps a per-slot `mVersion`**; the previous payload is retired for `RETIRE_FRAMES = 2` frames, then destroyed. A pointer from `get()` is valid until the end of the next frame; anything longer-lived holds the `asset_ref`. One exception: `unregister_type` frees the retired payloads of the type it removes at once (4.2), because their deleter is code of the module that registered the type, which may close its binary next; only code that knows the type can use such a pointer, and that code goes with the module. Retired payloads do not count as "in use", or every module unload would be vetoed for two frames after a scene unload (amended 2026-12-11, code sweep A9-1). | No per-type in-place swap code (the biggest implementation risk in the performance-first proposal). Dependents detect change with one `uint32_t` compare during work they already do. |
| D5 | Unloading for residency is **explicit**: `asset_manager::collect()` retires payloads of LOADED slots with zero strong refs and no pin. Nothing is unloaded implicitly mid-frame. One exception: a re-import that changes the asset's type withdraws the old payload at once, whatever handles or pins hold the slot, and queues `UNLOADED` with the old type (3.3, 3.5) (amended 2026-12-22, #83). | Predictable; a system that forgot a handle gets a deterministic failure at scene unload, not a random one two frames later. |
| D6 | Two plugin interfaces: `asset_importer` (source bytes -> cooked blobs, worker thread, deterministic, stateless) and `asset_loader` (blob -> payload in two stages: `load_cpu` on a worker, or on the main thread under `load_blocking` (amended 2026-12-22, code sweep F584), `finalise` on the main thread). `typed_asset_loader<T, Intermediate>` does the type erasure. | Export cooking and dev loading share the importer; GPU upload is isolated to one function on one thread; implementers write two typed functions. |
| D7 | The assets module knows no concrete asset type. Types are registered as `asset_type_desc` (64-bit FNV-1a id of the type name, version, loader). Only built-in type: `binary_asset`. | Respects the waves; the module is fully testable alone. |
| D8 | Cache validity is **content hash based**: source hash (+ side files), canonical settings hash, importer version, type version, blob format version, platform. mtime+size is only a fast path to skip hashing. Every blob carries a payload hash; every cache/pack/meta write is `tmp + rename`. Anything failing validation is stale and re-imported, never trusted. | mtime lies (git checkout, copies, clock skew). A crash mid-write can never produce a half-loaded asset. |
| D9 | The manager **auto-loads dependencies** listed in a blob header and does not finalise a dependent until every dependency is terminal (LOADED or FAILED). A slot holds handles to its dependencies while loaded. Cycles are rejected at import time and again at load time. | Materials finalise binding sets against loaded textures; residency of a dependency tree follows the root handle; wave-3 implementers never write ordering code. |
| D10 | Hot reload = polling `file_watcher` (stat pass on a `LOW` job every 500 ms, so a main-thread wait never runs it (amended 2026-12-11, code sweep F134); change emitted after one stable interval) + `hot_reload_controller` that re-imports dirty sources and **reloads dependents through the normal pipeline** in dependency-depth order. Only types flagged `RELOAD_WITH_DEPENDENCIES` are reloaded transitively; others observe `version()` of their refs. | Identical on all three OSes, unit-testable with the memory VFS, one code path for reload. |
| D11 | Export is **all-or-nothing**: closure over the forward graph from roots, every blob valid, one `content.cpak` + `manifest.json`, uuid-sorted TOC with binary search, 16-byte aligned payloads, identical payloads stored once, no timestamps or absolute paths. Two cooks of identical input are byte-identical (tested). | Reproducible, diffable exports; no partial packs. |
| D12 | Blob providers are `asset_source` implementations: `cache_asset_source` (editor/dev), `pack_asset_source` (runtime), `memory_asset_source` (tests), `composite_asset_source` (plugin packs). The load pipeline is identical in all modes. | The runtime path is exercised by the same tests as the editor path. |
| D13 | Threading rule, one sentence: **every `asset_manager`, `asset_database`, `hot_reload_controller` and `asset_cooker` mutating call is main-thread only**; callable from any thread are `asset_ref` copy/`get()`/`version()`/`state()`, `asset_handle` copy/move/destroy (atomics), `asset_type_registry::find*` and `size()` at any time, also while the main thread registers or removes a type (shared lock; `types()` is main thread only, 4.2; amended 2026-12-11, code sweep F025), `asset_source::read` (and `contains` / `type_of`, whose answers must be linearizable with record updates so a worker can recheck its decoder; amended 2026-12-22, #83), and `asset_database` lookups (shared lock). | One documented rule instead of a lock per method. |
| D14 | Failure never throws and never crashes a frame. A FAILED slot returns `nullptr` from `get()`; `asset_manager::get_or_fallback()` returns the type's registered fallback, which its loader creates: the magenta unlit material (`material_asset::fallback()`), a 1x1 white texture, the unit cube, the uniform grey environment, the silent clip, an empty `binary_asset`; a type whose loader creates none, such as the model, gets `nullptr` (amended 2026-12-15). The renderer does not draw through this call. It builds GPU fallbacks of its own (`02_renderer.md` 2.2, 2.6): a mesh renderer's material slot whose asset failed draws the same magenta material, and an empty slot, or one whose material is still loading, draws the renderer's default grey material, which is neither an asset nor a fallback. Importer failures keep the previous blob. | Fixed decision (no exceptions); the editor stays usable while an artist fixes a file. |
| D15 | Mount roots: `assets://` (project `assets/`), `engine://` (engine built-ins), and `modules://<name>/` (the content of a loaded module, 2.7). Asset path strings always carry the mount and optional sub path: `assets://models/robot.gltf#mesh/0`. | Engine, module, and project content share one namespace without colliding. |
| D16 | Everything is compiled in every configuration; `conjure_runtime` simply never constructs the database, watcher, cooker or importers. | No `#ifdef` in public headers; stripping dev code from Distribution is a later size optimisation. |

---

## 2. Data model

Naming (cross-area resolution R31): the `m`-prefixed fields shown on plain data structs in this section
(`asset_slot`, `asset_type_desc`, `asset_meta`, `asset_record`, `cooked_blob_header`, `pack_header`, the
settings/report structs) are implemented as unprefixed camelCase (`object`, `version`, `id`, ...), matching the
other area documents; classes (`asset_ref`, `asset_handle`, `asset_manager`, ...) keep `mCamelCase`. The listings
below were left as written to keep the review history intact.

### 2.1 Identity and type identity (`asset_types.h`)

- `using asset_id = core::uuid;` `asset_id{}` is NIL and means "no asset".
- `enum class asset_type_id : uint64_t { INVALID = 0 };` produced by
  `make_asset_type_id("conjure.renderer.texture")`, a `constexpr` 64-bit FNV-1a implemented inside
  the assets module (no dependency on core's hashing shape). Stored in blob headers and pack TOCs,
  so it must never depend on compiler or platform.
- `asset_state : uint8_t`: `UNLOADED, QUEUED, LOADING, FINALISING, LOADED, RELOADING, FAILED`.
  Terminal states for dependency gating: `LOADED`, `FAILED`.
- `asset_load_priority : uint8_t`: `LOW, NORMAL, HIGH`. FIFO within a level.
- `asset_type_flags`: `NONE`, `RELOAD_WITH_DEPENDENCIES` (materials, models, fonts), `EXCLUDE_FROM_PACK` (script
  sources, font files and licences, UI contracts), `PINNED_FALLBACK` (fallback created at registration, not lazily),
  `COOK_WHEN_REFERENCED` (fonts, UI documents, and UI registries: an export takes them only when used, 3.8).
- `assets_error : uint16_t` (`assets_error.h`): `NONE, NOT_FOUND, NO_IMPORTER, NO_LOADER, META_INVALID, DUPLICATE_UUID,
  IO_ERROR, IMPORT_FAILED, CACHE_MISS, CACHE_CORRUPT, LOAD_FAILED, FINALISE_FAILED, TYPE_MISMATCH,
  TYPE_UNKNOWN, TYPE_DUPLICATE, CYCLIC_DEPENDENCY, PACK_CORRUPT, UNBOUND, SHUTTING_DOWN, TIMEOUT,
  TYPE_VERSION_MISMATCH`; `core::make_error(code, message)` builds a `core::error` in the assets category.
  `TYPE_VERSION_MISMATCH` (a blob cooked with another version of its type than the registered one, 3.3) was
  appended last, so no earlier value moved (amended 2026-12-11, code sweep F185).
- Constants: `RETIRE_FRAMES = 2`, `MAX_ASSET_TYPES = 256`, `DEFAULT_MAX_JOBS_IN_FLIGHT = 8`,
  `DEFAULT_WATCH_INTERVAL_SECONDS = 0.5`, `COOKED_BLOB_FORMAT_VERSION`, `PACK_FORMAT_VERSION`,
  `META_SCHEMA_VERSION` (all 1).

### 2.2 Slot (`asset_slot.h`, public, read-only from outside the module)

```cpp
struct asset_slot {
    std::atomic<void *> mObject = nullptr;           // Published payload, also during a same-type reload.
    std::atomic<uint32_t> mVersion = 0;              // Bumped on every publish and every unload.
    std::atomic<asset_state> mState = asset_state::UNLOADED;
    std::atomic<int32_t> mStrongRefs = 0;            // asset_handle count.
    std::atomic<asset_type_id> mType = asset_type_id::INVALID;  // Changes only while mObject is null.
    asset_id mId = {};
    uint32_t mIndex = 0;                             // Into the manager's private slot_data array.
};
```

Slots live in `core::stable_vector<asset_slot>` (chunked, addresses never move). Main-thread-only
state (payload owner, cpu output, dependency handles, last error, pinned flag, reload generation)
lives in the private `slot_data` struct (`engine/src/assets/asset_slot_table.h`), indexed by `mIndex`.

Amended 2026-12-22 (#83): `mType` is no longer fixed at bind. It is atomic and changes when a re-import gives the uuid
another type, always after the old object is withdrawn, so a reader that sees the new type also sees the withdrawal.
Only the main thread may read the raw object and type together; other threads use `asset_ref<T>::get()` (3.1).
`slot_data` gains `jobType` (the type captured when the job was scheduled), `decodingType` (atomic: the type an
initially untyped worker announces from its blob header before it re-checks the source), `pendingType` (the type to
install when the running job drains) and `provisional` (a typed bind made before any source knew the uuid).

### 2.3 `asset_ref<T>` and `asset_handle` (`asset_ref.h`)

`asset_ref<T>` is `{asset_id mId; const asset_slot *mSlot}` (`static_assert(sizeof == 24)`,
trivially copyable), serialises as the uuid string only, returns `nullptr` while unbound and is
bound through `asset_manager::bind<T>(id)`. `asset_handle` is `{asset_slot *mSlot}`: copy
increments `mStrongRefs`, destroy decrements, type-erased so batches, bindings and the scene
serialiser handle any asset; `ref<T>()` / `get<T>()` check `asset_type_traits<T>::id() == mType`.

Who loads what a reference names (amended 2026-12-24, #390): the scene's load batch for what its file names, and the
editor's `scene_assets` for what an edit brings into the open scene, with a handle until the scene names it no longer
(04 3.3). In an exported game, and for what a script adds during play, the game loads it itself. Script fields are
loaded by neither (#393).

### 2.4 Type registration (`asset_type_registry.h`)

```cpp
template <typename AssetType>
struct asset_type_traits;        // Specialised by CONJURE_DECLARE_ASSET_TYPE(type, "conjure.x.y")

struct asset_type_desc {
    asset_type_id mId = asset_type_id::INVALID;
    std::string mName = {};                          // "conjure.renderer.texture"
    uint32_t mVersion = 1;                           // Bump to invalidate every cooked blob of the type.
    asset_type_flags mFlags = asset_type_flags::NONE;
    std::unique_ptr<asset_loader> mLoader = nullptr;
    asset_export_inspector mExportInspector = {};    // Checks each member before a cook writes its pack; may be empty.
};
```

`CONJURE_DECLARE_ASSET_TYPE(conjure::renderer::texture, "conjure.renderer.texture")` expands to the
traits specialisation with `static constexpr std::string_view NAME` and
`static constexpr asset_type_id id()`.

### 2.5 Payload type erasure (`asset_payload.h`)

```cpp
using asset_payload = std::unique_ptr<void, void (*)(void *)>;

template <typename ValueType>
[[nodiscard]] asset_payload make_payload(ValueType &&value);   // std::make_unique + erased deleter
```

This is the only type erasure in the module: no base class on asset types, no `shared_ptr`, no
virtual call on the hot path.

### 2.6 `.meta` sidecar (`asset_meta.h`)

`<source>.meta`, JSON, next to the source, committed to version control, written only in editor mode:

```json
{
  "importer": "conjure.renderer.gltf",
  "importerVersion": 5,
  "schema": 1,
  "settings": {
    "collision": "exact", "generateTangents": true, "importCameras": false, "importLights": true, "scale": 1.0
  },
  "subAssets": { "collision/0": "e5f6...", "material/0": "c3d4...", "mesh/0": "a1b2..." },
  "uuid": "7f3c1d2e-5d2b-4e7a-9c1f-2b6d8e4a7f01"
}
```

`asset_meta { asset_id mId; std::string mImporterId; uint32_t mImporterVersion; core::json::value mSettings;
std::vector<sub_asset_entry> mSubAssets; core::json::value mUnknown; }`. `settings` is opaque to the module (hashed
canonically: sorted keys, minified); a new `.meta` gets the importer's defaults, and the importer may describe the keys
(4.4). `subAssets` is append-only. Every key is written in sorted order, so a diff shows only what changed. Unknown keys
are preserved. A corrupt `.meta` is **never** overwritten; the record is flagged `META_INVALID`. A uuid change in an
existing `.meta` is refused (ERROR log, in-memory uuid kept) because it would orphan references.

### 2.7 Database record (`asset_database.h`, editor/dev)

`asset_record { asset_id mId; asset_id mParentId (primary asset for sub-assets, NIL otherwise);
asset_type_id mType; uint32_t mMountIndex; std::string mRelativePath (forward slashes, relative to
the mount root); std::string mSubPath ("" for the primary); std::string mImporterId; uint64_t
mSourceSize; int64_t mSourceWriteTime (fast-path hint only); uint64_t mSourceHash (source bytes +
side files, sorted by path); uint64_t mSettingsHash; asset_record_status mStatus }` with
`asset_record_status : uint8_t { OK, MISSING_SOURCE, META_INVALID, DUPLICATE_UUID, IMPORT_FAILED,
NO_IMPORTER, CYCLIC_DEPENDENCY }`. Only files and their sub-assets have records:
a folder has no uuid, no `.meta`, and no record (3.9).

Indexes: `uuid -> record`, `"mount://path#sub" -> uuid`, forward and reverse dependency graphs as
CSR arrays (`mFirstEdge`/`mEdgeCount` per record, rebuilt after each import batch), and
`side file path -> owners`. One `std::shared_mutex`: lookups anywhere, mutations main thread only.
A snapshot is persisted to `.conjure/cache/db.bin` (records, string table, edges, versioned header)
so start-up does not hash every source; it is purely a cache, rebuilt if missing or stale. Since 2026-12-23 (format
version 2; version 1 is still read) it also keeps the records of copies that were left out, and which paths lost their
uuid to a copy (3.7). `open()` uses a snapshot whose mounts are the first ones configured, in the same order, and no
other: a mount added after them has no records until the next scan, so an engine that mounts one folder more imports no
project again (amended 2026-12-24, code sweep F034).

**Amended 2026-12-29.** The path index chooses a record for each full path, including its sub-path. When a new
source takes the path of a `MISSING_SOURCE` record, a part common to both sources resolves to the new part.
A part unique to the missing source still resolves to its missing record. Neither lookup changes any uuid.

The engine mounts `assets`, `engine` (read-only) and, for a project, `modules`: one file system whose first path segment
is a module, over the first content folder of every module that is loaded. Its files are `modules://<name>/x` assets. A
folder inside the project is writable, so a scan writes the missing `.meta` files there. One outside it is read-only,
and a file without a `.meta` is `META_INVALID` (the cook skips one no importer claims, 3.8), unless the plugin is linked
into the project: then a missing `.meta` is created, its first successful import adds the part ids, and no other `.meta`
there is changed (`asset_mount::pathAccess`, `meta_access`; #389). A folder that is, lies in or holds the project's
assets folder is not indexed, or one file would be two records with one uuid; neither is one that holds the project. Hot
reload does not watch the mount, and no editor command writes to it (amended 2026-12-24, code sweep F034).

### 2.8 Cooked blob (`cooked_blob.h`)

```
cooked_blob_header (80 bytes, little-endian, written verbatim), in order:
  char mMagic[4] = "CJAB"   u32 mFormatVersion   u64 mType (asset_type_id)   u32 mTypeVersion
  u32 mImporterVersion      u64 mSourceHash      u64 mSettingsHash           u64 mPayloadHash
  u64 mPayloadSize          u32 mDependencyCount u32 mFlags                  asset_id mId (16)
followed by asset_id[mDependencyCount], then the payload.
```

Payload starts at `align_up(80 + 16 * mDependencyCount, 16)`. `cooked_blob { mHeader,
mDependencies, mPayload }` owns its bytes. Payload layout belongs to the owning module; the
convention is a fixed header struct followed by raw arrays.

### 2.9 Cache layout

`<project>/.conjure/cache/db.bin` (snapshot, rebuildable), `<platform>/blobs/<xx>/<uuid>.cab` (one
blob per asset, `xx` = first two hex chars) and `import_log.txt` (last import errors per source).

Nothing at or below the cache root of the database's own file system is a source (`asset_database::is_cache_path`). A
project whose assets folder lies outside it mounts that folder as the whole file system, with the cache inside: `scan()`
and hot reload skip the snapshot, the import log and the blobs there, and `add_file()`, `create_asset()` and
`move_asset()` refuse such a path with `INVALID_ARGUMENT`, since the next scan would not see the asset. A snapshot
written before this holds those files as records, which the next scan drops (INFO) instead of keeping them as
`MISSING_SOURCE`. A mount over another file system has no cache, so the same path there is an ordinary source. Two
edges: a mount whose own root is the cache root or lies below it has no sources at all, and the path is compared
exactly, letter case included, also on Windows. The scan still walks the cache folder and the watcher still stats it;
only the files are left out (amended 2026-12-23, #83).

Amended 2026-12-25 (code sweep F756). The folder `.conjure` at the root of any mount is the editor's own, and nothing in
it is a source, whatever the mount's file system and the spelling of the letters' case. `is_editor_path` is this folder
or the cache, and `scan()`, hot reload, `add_file()`, `create_asset()` and `move_asset()` ask it in place of
`is_cache_path`. An assets folder that is the project folder has the files of the undo history there and the ones the
editor rescued (04_editor.md D30), and those are scripts, scenes and pictures that would import. The watcher does not
report the folder at all.

One process at a time imports into a cache: a staged blob (3.6) has one name, `<blob>.tmp`, whichever process writes it,
so an editor and a cook, or two editors, on the cache of one project can replace each other's staged files (amended
2026-12-23, A9-5).

### 2.10 Pack (`asset_pack.h`)

```
pack_header (64 bytes) : magic "CPAK", formatVersion u32, flags u32, entryCount u32, tocOffset u64,
                         dependencyTableOffset u64, stringTableOffset u64, blobsOffset u64,
                         contentHash u64 (hash64 of every byte after the header)
toc[N] (72 bytes each) : id(16) type(8) typeVersion(4) flags(4) blobOffset(8) blobSize(8)
                         payloadHash(8) dependencyStart(4) dependencyCount(4) nameOffset(4)
                         nameLength(4), sorted by id
dependency table       : asset_id[]
string table           : UTF-8 asset paths "assets://models/robot.gltf#mesh/0"
blobs                  : payloads only, each 16-byte aligned, identical payloads stored once
```

The header's `flags` and its padding (bytes 56 to 63, after the last field) must be zero: no header flag is defined
yet, the writer zeroes both, and `pack_reader::open` (and `open_bytes`) refuses anything else with `PACK_CORRUPT`.
The content hash covers only what follows the header, so this check is what keeps those bits free: a reader that let
them through could not give them a meaning later without misreading old packs. The padding check starts where the
field reads end, so a field added to the header moves it with no second place to update (amended 2026-12-11, code
sweep F185).

`pack_reader::open` reads every byte once, because the content hash covers everything after the header, but keeps only
the tables: they are read whole, and the payloads pass through the hash `pack_reader::HASH_CHUNK_SIZE` (256 KiB) at a
time, so a game starts with its tables in memory and not with a second copy of its pack. `open_bytes` hashes the buffer
where it lies and copies only the tables. `find_by_name` is a binary search over an index of the named entries built at
open, ordered by name, then by TOC position, so several entries with one name answer with the first in uuid order; the
index holds TOC positions, not views of the string table, so a moved reader stays valid. The writer lays names end to
end, so together they fit the string table: a pack whose names take more than the table holds is `PACK_CORRUPT`, which
keeps a crafted pack of overlapping names from costing seconds to order (amended 2026-12-23, code sweep F315, F733).

`pack_writer` finds a repeated uuid through a hash set and a repeated payload through its hash (the placed payloads of
one hash are chained in uuid order, so the first equal one is the one a full search finds). `build` decides the whole
layout from sizes first and writes the pack once, into a buffer of its final size: a build needs the blobs the writer
holds plus one copy of the pack. The bytes are those of the earlier writer, and the format and its version are
unchanged. Writing a pack to disk without holding it in memory needs a streaming write in `core::vfs`, which does not
exist yet (amended 2026-12-23, code sweep F611).

`manifest.json` next to the pack lists `{uuid, type, name, size, hash, dependencies[]}` sorted by
uuid, for tooling and the AI command server. The runtime never needs it.

---

## 3. Algorithms and flow

### 3.1 Hot path: `asset_ref<T>::get()`

`get()` is `nullptr` for an unbound ref. Otherwise it loads `mObject` (acquire); while that is not null it loads
`mType` and returns `nullptr` if the type is neither INVALID nor `T`'s, then loads `mObject` again and returns the
object if the two loads agree, else retries with the newer pointer. The publish on the main thread is a `release`
store, which makes the payload visible to worker threads reading refs during parallel systems. The manager installs a
type before publishing an object of it and withdraws the object before it changes the type, so a reader that sees a
newer type also sees the withdrawal, and D4's retirement keeps an address from being reused while a read is under way.
A type being unregistered frees its retired payloads at once (D4), so readers of that type must finish before the
module unregisters it (amended 2026-12-22, #83: it was one acquire load). Benchmark `bench_asset_ref_get`: 10,000
calls under 20 us.

### 3.2 Binding

`asset_manager::bind<T>(id)` (main thread): find or create the slot; if `mType` is INVALID, take the
type from `mSource->type_of(id)` when known, else provisionally from `T`; if the recorded type differs from `T`,
log ERROR once per uuid and return an unbound ref. Binding never loads. A provisional type must agree with the
asset's first blob: a conflicting blob fails the load with `TYPE_MISMATCH`, also when the load started before the
bind, and a re-import never re-types a provisional slot (amended 2026-12-22, #83).

An untyped bind (`bind_slot`, `make_handle`), `load` or `pin` of a uuid that no source can type leaves `mType`
INVALID and asks the sources again on each call, until one can, so a slot bound before its asset is imported or
created learns its type later. Decided in the 2026-11-12 code sweep (F308, won't fix): the repeated lookup only
costs for uuids no source knows (already broken references), and caching the miss would need a change signal on
the public `asset_source` interface.

### 3.3 Async load pipeline (identical in editor and runtime)

```
load(id, priority) -> asset_handle                                           [main]
    slot = find_or_create_slot(id); handle = asset_handle(slot)
    if state == UNLOADED: refresh slot.mType from the source; state = QUEUED; push to queue
                                                             (FAILED requires retry_failed())
    return handle

reload(id)                                                                   [main]
    if the source record names another type: re-type the slot in place (below); return
    LOADED                    -> state = RELOADING; push to queue
    stage waiting to finalise -> restart it: drop cpuOutput and its dependency handles, leave the finalise
                                 list, push to queue (FINALISING -> QUEUED; a reload stays RELOADING)
    job running, known type   -> refreshRequested = true (one more read when this attempt ends)
    otherwise                 -> nothing: a queued entry or a pending re-type reads the newest blob anyway;
                                 UNLOADED and FAILED stay (FAILED requires retry_failed())

update()                                                                     [main]
    1. dispatch: while inFlight < mMaxJobsInFlight and queue not empty:
           pop highest priority; state = LOADING; schedule job read_and_load_cpu(slot)
    2. drain completions (mutex-guarded vector, swapped once with a buffer the manager reuses):
           error -> fail(slot, error)
           ok    -> slot_data.cpuOutput = output; record header dependencies;
                    for each dependency: slot_data.dependencyHandles += load(dep, same priority)
                    cycle check (DFS over the stages waiting to finalise):
                        restart every member with refreshRequested, then check again;
                        a cycle left -> fail(CYCLIC_DEPENDENCY) each member
                    state = FINALISING
    3. finalise pass (budget mFinaliseBudget, HIGH first, FIFO within level; the list is kept in that order):
           for each FINALISING slot whose dependencies are all terminal:
               loader.finalise(context, move(cpuOutput)) -> payload or error
               ok    -> publish(slot, payload)                                (3.4)
               error -> fail(slot, error); on reload keep the old payload, state back to LOADED
           publish and fail queue the event; with refreshRequested set they then queue one more read:
               RELOADING when a payload is published, else QUEUED (a retry)
    4. destroy retired payloads whose retireFrame + RETIRE_FRAMES <= frameIndex
       (unregister_type frees a type's retired payloads at once instead: D4)
    5. fire queued events to subscribers (main thread, in order)

Amended 2026-12-22 (#83). A completed stage enters the finalise list at its place by priority and then by request order
(a binary search and an insert), so a frame in which nothing arrives sorts nothing. The pass compacts the entries still
waiting in place, keeping their order, and the list and both completion buffers keep their capacity across frames, so
waiting for a dependency allocates nothing, with MSVC's debug iterators too. A stage leaves the list when it fails (a
cycle a blocking load finds included), when its first load is cancelled, when its type changes (it loads again under the
new type), or when `release_component_values` or a refresh restarts it (a `reload` of the waiting stage, or a cycle
check that retires a stale member; amended 2026-12-22, #347), which queues it again with a new request number. A failed
stage retried later gets a new number and is inserted when its stage completes. A blocking load takes the stage off the
list while it finalises it inline, and puts it back in order if a dependency times out, or if a dependency still in
flight unwinds a cycle (#347). Before, the pass sorted the list each frame (`std::stable_sort`) and built a new one for
the entries left waiting. A loader's `finalise` must not call `reload`, `cancel_load` or `load_blocking`: each can
change the list that the manager is finalising from (amended 2026-12-22, #347).

read_and_load_cpu(slot)                                                      [worker]
    blob = source.read(id)                      // validates magic, versions, payload hash
    expected = type captured at dispatch (slot_data.jobType)
    if expected is INVALID: announce blob.header.mType (slot_data.decodingType); expected = source.type_of(id)
    if expected is known and blob.header.mType != expected   -> TYPE_MISMATCH
    {loader, version} = registry.find_loader_and_version(type)   -> NO_LOADER if missing
    if blob.header.mTypeVersion != version      -> TYPE_VERSION_MISMATCH (this asset only)
    output = loader.load_cpu(load_context{id, type, blob.dependencies}, blob.payload)
    post completion {slot, header, dependencies, output or error}
```

The loader and the type version come from one registry lookup, so a type re-registered meanwhile on the main thread
cannot pair one version's loader with another's number (4.2). A blob is valid only for the type version it was cooked
with (D8). The cache already treats such a blob as stale; the version check catches the sources that do not, above
all a pack built before the type's version was bumped. Only that asset fails, before `load_cpu` runs, and every other
entry of the pack still loads. Async loads and `load_blocking` share the check (amended 2026-12-11, code sweep F185).

Blob bytes are valid only during `load_cpu`; the CPU output must own its data. A FAILED dependency
does not fail its dependent: the dependent finalises and reads the fallback through its ref (WARN
once). `load_blocking(id)` (main thread only, asserted) runs the same stages inline, dependencies
first (depth-first, cycle guarded), with no job system involvement for a slot without a load job. A slot whose job is
already scheduled goes through `job_system::wait_until` with the call's deadline: a job still queued runs on the caller,
and only one a worker has started is waited for, asleep (amended 2026-12-22, code sweep F584). The deadline,
`blockingTimeoutSeconds` after the call began, is one for the whole walk over the asset and its dependencies and cuts no
load short: loads that run on the caller, inline or as a taken job, do not read the clock and can carry the call past
it, and a slot with an unfinished job that the walk reaches after the deadline (at once with a timeout of 0) is neither
run nor waited for. It is used by the cooker,
tools and most unit tests. Inside a frame it is permitted on the main thread but logs one WARN per frame in
Development builds: it is a hitch, not a hazard, and the editor relies on it for `prefab.instantiate` /
`scene.open` when an asset is not yet resident (R23).

Re-typing in place (amended 2026-12-22, #83). `reload`, `retry_failed` and `load` / `load_blocking` of an `UNLOADED`
slot read the type from the source record; a dependency that a finished stage acquires is loaded without that refresh,
so if its recorded type changed, its own blob header re-types it when its stage is accepted. A new type withdraws the
published object, if there is one (retired with the old type for `RETIRE_FRAMES`, event `UNLOADED` carrying the old
type, `mVersion++`), before `mType` changes, and drops the whole stage: the CPU output, the dependency handles and the
slot's place in the finalise list. A queued slot keeps its place in its queue; any other requested load goes back to
QUEUED with its priority and a fresh FIFO sequence, and then reports LOADED (not RELOADED) or FAILED. A running job
keeps its handle and its type until its completion drains, so `load_blocking` and `shutdown()` still wait for it; the
drain drops its output, installs the new type and queues the slot once, or leaves it UNLOADED after a cancellation or
shutdown. An `UNLOADED` slot only takes the new type. At drain, an untyped job whose slot has since learned a type keeps
a decode that matches it and is queued again under the learned type otherwise. A header that disagrees with the type of
a slot that is not provisional but matches the current source record re-types the slot and loads it again (once, inline,
under `load_blocking`); any other mismatch, including a provisional bind's first blob, fails `TYPE_MISMATCH`, and so
does the output of an untyped job whose slot was bound to another type meanwhile, which never reaches the other type's
loader. For the same type, `reload` refreshes the slot as the next paragraph says.

Refreshing during a load (amended 2026-12-22, #347; before, for the same type only a LOADED slot reloaded and a request
made during a load was dropped, which could leave a mesh or a UI document on the older version for good). For the same
known type `reload` refreshes the slot in each state that can still be out of date. A LOADED slot reloads, keeping its
payload until the new one publishes. Work still queued reads the newest blob when it is dispatched, so it costs no extra
read. A stage waiting to finalise restarts: its CPU output and dependency handles are dropped, it leaves the finalise
list and is queued again, a first load going from FINALISING back to QUEUED and a reload staying RELOADING with its
published dependency list back. A request while a job runs sets `refreshRequested`, and any number of requests during
one job coalesce into it. When that attempt publishes or fails, the manager queues the attempt's event and then, with
the flag set, clears it and queues one more read at once, before a dependent or `collect()` can treat the slot as
terminal: a reload when a payload is published (the one just published, or the old one after a failed reload), and a
retry after a failed first load or retry. So the attempt's event can be delivered while its slot is already RELOADING
(after LOADED, RELOADED or RELOAD_FAILED) or QUEUED (after FAILED). The extra read consumes the request, so an asset
that keeps failing does not loop; a request during that read asks for one more. `UNLOADED` and `FAILED` stay as they are
for the same type (`retry_failed` retries a failed slot). A change of type supersedes a remembered request, since the
new type's load reads its blob anyway, and a cancellation that discards the stage discards the request with it.
`load_blocking` finishes a refresh requested for the slot it loads, or for one of that slot's dependencies, inline
before it returns or finalises the parent, under the original deadline; other work stays with the async pipeline. The
hot reload controller still defers its own calls (3.7).

Under `load_blocking` each member of a cycle stops at once (amended 2026-12-22, #83). When the inline load of a
dependency closes a cycle and fails the stage it was reached from, that stage returns the error at once and visits no
further dependency. A first load of a cycle member fails with `CYCLIC_DEPENDENCY`; a sibling dependency it had not
reached yet stays QUEUED and loads through the async pipeline, and if that sibling also depends on the failed parent, it
finalises and reads the parent's fallback, like any dependent of a failed asset. A reload keeps its old payload, stays
LOADED with `CYCLIC_DEPENDENCY` as its last error and is not finalised again. An asset that only depends on a member of
the cycle is not part of it: it goes on to its other dependencies and finalises with that member's fallback. Only the
cycle check of a stage that was just decoded fails the members of a cycle, and it follows the current dependencies: as
in the async pipeline, the members whose refresh is pending restart and the check runs again, so a cycle that a stale
stage read from an older blob fails nothing, and a cycle still there after its members read again fails each of them
once (amended 2026-12-22, #347). The walk itself fails nothing: a second visit to a stage already on it only returns
`CYCLIC_DEPENDENCY` to unwind the walk, since that stage may have been restarted or failed after the walk entered it.
When loading a dependency restarts a stage, or queues it again after it failed, the stage returns to its own call, which
loads it again when it is the asset asked for or its parent still waits to finalise; when the parent was restarted too,
the walk unwinds to it first, and the parent's retry or the async pipeline loads the queued child.

A slot in FINALISING or LOADED holds an `asset_handle` to each dependency, released when the slot
is unloaded, so residency of a whole material/texture tree follows the root handle. `RELOADING` is
not terminal, which gives hot reload its natural dependencies-first order (3.7).

### 3.4 Publish and retirement

`publish(slot, payload)`: move the new payload into `slot_data`, `mObject.store(ptr, release)`, `mVersion++`, push the
old payload (if any) to `mRetired` with the frame index, queue the LOADED or RELOADED event, then set the state: LOADED,
or RELOADING again when a refresh was requested during the attempt (3.3; amended 2026-12-22, #347).

Rule for all users: a pointer from `get()` is valid until the end of the next frame. Jobs that
outlive a frame hold the `asset_ref`, not the pointer. Caches keyed by `(id, version)` invalidate
themselves: renderer mesh instances compare their cached material version against
`ref.version()` while extraction already walks the instances. No subscriptions, no allocation.

### 3.5 Unload

`collect()` (main thread; engine calls it at scene unload, the editor on "unload unused"): every
LOADED slot with `mStrongRefs == 0` and not pinned gets `mObject = nullptr`, `mVersion++`, state
UNLOADED, payload retired, dependency handles released; the pass loops until no change. Fallbacks
and `engine://` built-ins are pinned. Slots themselves are never freed. A change of importer withdraws a payload the
same way in any state, handles and pins notwithstanding, and queues the same `UNLOADED` event with the old type (3.3;
amended 2026-12-22, #83).

The editor's "unload unused" is the command `asset.unload_unused` (amended 2026-12-24, code sweep F178). Component refs
own nothing, so before `collect()` it takes a handle on every loaded asset the edit world names, script fields
included. It pins and loads nothing, and refuses Play and an open import batch (`asset_database::has_open_batch()`).

### 3.6 Import and cache (editor/dev)

```
asset_database::scan()                                                      [main orchestrates]
    start from the records in memory (open() loaded them from db.bin)
    for each mount, walk in claim order (below); every regular non-.meta file not at or below the cache root:
        meta = read or create <file>.meta (new uuid, importer by extension; NO_IMPORTER keeps a uuid)
        a uuid two metas name -> its owner keeps it (below and 3.7); a repeated primary uuid makes the
            other source DUPLICATE_UUID; a taken sub-asset uuid gets no record for the other source
        if (size, mtime) unchanged vs snapshot: keep hashes; else hash source + side files on a job
    stale = blob header missing, or any of sourceHash/settingsHash/importerVersion/typeVersion/
            formatVersion mismatched, or the header's payload hash or number of dependencies is not the
            record's (kept on each record, checked for every source here)
    delete leftover *.tmp in the cache; save db.bin unless a source was marked for an import

asset_database::import(ids, jobs)                                           [parallel_for, one job per source]
    nothing to import: return before import_log.txt and db.bin are written
    main thread: a meta that gives one uuid to two of its entries, or one to the asset itself -> refused
    output = importer.import(import_context{vfs, record, settings, platform, sub-asset map, database})
    a sub-asset it produces under a uuid another asset owns -> DUPLICATE_UUID, nothing staged
    for each imported_asset: build header, hash payload, stage <uuid>.cab.tmp (asset_cache::write_staged)
    all staged: rename each into place, sub-assets first, the primary last (commit_staged)
    main thread merge: new sub-asset ids into meta (rewrite sorted), record types, CSR graphs
        (DFS cycle check: members flagged CYCLIC_DEPENDENCY), side-file owners, import_log.txt
    failure: record IMPORT_FAILED, every previous blob kept, staged files discarded, message logged with the
        source path; an importer that finished leaves the hashes of what it imported on the record
```

`import_context::sub_asset_id(subPath)` is the only shared-state mutation an importer performs:
existing ids come from the meta, new ones are allocated under a mutex and merged on the main
thread. Importers must be deterministic (no clocks, no hash-map iteration order in output).
Loads never import: a missing blob at load time is `CACHE_MISS`, which the hot reload controller
repairs on its next update (re-import, then reload).

The texture importer keeps the sheet layout, frame names, and clips in the primary texture.
A frame has no separate UUID or cache file. The cache key includes the settings hash, so adding
`spriteSheet` invalidates that texture's entry while unchanged textures keep theirs.
The importer stays at version 2. The `.ctex` payload uses version 1 for plain textures and version 2
for sheets. After the mip data, a sheet stores a length-prefixed JSON string. The loader limits
it to 2 MiB and checks the cut against the texture dimensions before publishing the texture.

Amended 2026-12-23 (#83, A9-4). A sub-asset uuid belongs to one asset, and uuids are never rewritten for the user. When
two metas name one (a copied `.meta` whose top uuid alone was changed), the owner is, in this order: a read-only mount's
meta, even over the asset that had the uuid; the asset whose record had the uuid before the scan, while its source is
there (also at a new path, moved with its meta) and its meta still lists the uuid; at an import, `add_file()` or
`write_meta()` only, with no record, the meta that the last scan or import found keeping the uuid for a sub-asset its
source does not produce now (a scan does not ask it); and only then the first source in claim order (a fresh clone, a
lost snapshot, or two sources of one import): read-only mounts, then the mount mounted first, then the shorter path,
then the path that sorts first. A copy nearly always has the longer name (`robot - Copy.ta`, `robot (1).ta`), so the
original keeps its uuids also where no snapshot exists. A repeated primary uuid stays with the asset that had it, and
follows this claim order only after that (3.7). A meta whose top uuid was edited by hand gives nothing away: the uuid in
memory is kept. A meta that is there but cannot be read (the markers of a merge conflict) claims nothing itself, but no
asset with another top uuid takes a sub-asset uuid it has a record for, at a scan or an import; and a copy whose meta
repeats its top uuid is left out as `DUPLICATE_UUID` (3.7). A uuid it keeps for a dropped sub-asset is not protected.
The record of a sub-asset whose source is missing counts for nobody, and the source that produces it takes the record
over (a restored `.meta`). The same entry twice in one meta (one sub path, one uuid: a merge that kept both sides)
counts once. The other source keeps its primary record but gets no record under the uuid, at scan and at `add_file()`
(WARN naming the owner), so deleting it removes nothing of the owner. Its import is refused once its importer has
produced that sub-asset and before anything is staged: the record becomes `IMPORT_FAILED`, and the error
(`DUPLICATE_UUID`) names the sub-asset the uuid belongs to and says that the entry is to be removed from the copy's
meta, the original's staying as it is, and that the copy, and then the original if it was the one refused, must be
imported again. An entry the importer does not produce refuses nothing.

A scan asks for an import that the cached files alone would not in three cases: a source that had the record and loses
it at the scan, a source that comes back from `MISSING_SOURCE` and finds its uuid taken, and a source imported before
whose last import failed, once no uuid of its meta is contested (how the original gets its sub-asset back after the copy
was deleted or repaired). When an import still has to report a lost sub-asset, the scan leaves the snapshot to
that import. An intervening edit or cache repair saves the outstanding request too. An entry removed from the
original's meta by mistake and put back after a start leaves
the original without that sub-asset, with no message, until it is imported again.

Amended 2026-12-23 (#83, A9-5). An import stages every cached file of a source first and puts them in place only when
all are on disk, sub-assets first and the primary last, because the primary is the file a load starts from and, while it
is the old one, the source still reads as stale. A write that fails removes what was staged and leaves every previous
file as it was ("nothing was replaced"). A failed import whose importer finished gives the record the hashes of what was
imported, so a source whose bytes or settings had changed stays stale; one that had not changed is `IMPORT_FAILED` and
not stale, as before. A rename needs no new space, so the one window left is a rename that fails after an earlier one
succeeded: the failure reads "2 of 3 cached files were replaced, then: <the error>. Reimport the asset to finish", and
the uuids of sub-assets new in that run go into the meta, so the next import writes the same files.

Amended 2026-12-23 (code sweep F301). Whether a source needs an import is kept on its record (`is_stale(id)`; a
sub-asset answers for its source). `scan()`, a loaded snapshot and the first edit after the registered importers or
asset types changed (a fingerprint of both registries is kept with each full check) check every source. Any other edit
(an import, `add_file()`, `write_meta()`, a source marked missing or present, `delete_asset()`) checks only the sources
it touched, and an import also the ids of its outputs, so an edit costs the same in a project of any size. Damage to the
cached file of an asset an edit did not touch is found by the next scan or by the load that needs the file.

Amended 2026-12-23 (A9-6, #83). A damaged cached file is imported again. `read_header()` also compares the file's size
with the size its header gives, so a file that was cut short is stale at the next scan. Damage inside a file of the
right size is found by a full read: a load, which fails with `CACHE_CORRUPT`, or a cook. Hot reload then imports the
source once and asks the load again; until the slot has loaded or its source changes, it does not import for it a second
time. A cook reads the cached files of its members when the closure is complete, imports the source of each that is
missing or damaged, once, with a WARN, and builds the closure again. Without hot reload, the load fails and the
database saves a request to import the source again at the next start. Damaged parts share that request. If the
save fails, the warning identifies the affected asset.

Amended 2026-12-24 (#83). An import replaces the cached files at once and the snapshot is saved later. When the process
ended in between, the next start had a cached file that matched its source beside a record with the dependency list of
the import before, and an export left out what the new version uses. The stale check therefore compares the header's
payload hash and number of dependencies with the record too, and such a source is imported again.

Amended 2026-12-24 (code sweep F732, #83): imports that a start puts off. `defer_stale_imports()` takes the place of
`import_stale()` for a host that shows its window first. It lists the stale sources, the smallest file first, and they
stay stale until their turn:

- **`import_deferred(limits, jobs)`** imports the next batch. The limits are a number of sources and 128 MiB of source
  bytes, because a batch is held in memory whole; one source at least is taken, whatever its size.
- **`import_deferred_for(ids, jobs)`** imports the listed ones among some ids now, **`import_deferred_closure(root)`**
  an asset and all it uses, round by round, since what a new source uses is known only after its import.
  `advance_deferred(ids)` moves sources to the head, and `deferred_used_by(root)` names one round for a host that
  imports it between its frames.
- **The load hook.** `asset_manager::set_load_hook()` sets one function that runs before every load and before the loads
  of an asset's dependencies. The engine calls `import_deferred_for()` there, so no native load finds an asset missing
  because its import was put off. A script's `AssetRef.Load()` refuses an asset without a type before the manager hears
  of it, so no script may run while sources are listed.
- **Leaving the list.** A source leaves it when its import is tried, also when that fails, and when it is deleted. A
  file saved while it waits is imported by hot reload at once, and so is one whose `.meta` on disk names another
  importer or other settings now; the `.meta` that the scan itself wrote leaves the source to its turn. A `write_meta()`
  with another importer or other settings takes it off without an import, which is its caller's or hot reload's to do. A
  dependency cycle with a listed source in it is judged after that source's import.
- **What is saved.** The import log is written once, at the end. The snapshot is saved at the end and every 25 imports,
  and not while a listed source has yet to be told that it lost a sub-asset. `stop_deferring_imports()` ends the list
  early, as the engine does when it shuts down, and the next start finds the rest stale.

Also amended 2026-12-23 (#83). The size and write time in a record are those the source had when its hash was taken, and
an import takes them before it reads the bytes. A source without a `.meta` that has a name which is not portable in its
path gets none: `scan()` warns and says what to rename, and `add_file()` answers `INVALID_ARGUMENT`. A sub-asset of a
source that a scan marks for an import gets a record without a type when it has neither a record nor a cached file, so
an export that names only the sub-asset still reaches its source. A marked source whose importer is not registered holds
no snapshot back.

### 3.7 Hot reload

```
polling_file_watcher   (LOW job every interval): stat every file under each root; diff vs snapshot;
                        a change is emitted when (mtime, size) differs from the snapshot AND equals
                        the value seen in the previous poll (one stable interval = debounce)

hot_reload_controller::update()                                             [main, after asset_manager::update]
    changes = watcher.poll(); database.hold_snapshot()   // released on every way out of the frame
    skip every change that is the editor's own: .conjure at the root of a mount, the cache (is_editor_path, 2.9)
    classify: .meta MODIFIED -> re-read, settings/importer change marks the owner dirty;
              source MODIFIED -> dirty; side file MODIFIED -> dirty every owner;
              ADDED -> database.add_file(); REMOVED -> MISSING_SOURCE (loaded payload stays loaded)
              (REMOVED first, ADDED last; a source as it was imported is skipped)
    dirty += slots currently FAILED(CACHE_MISS), once FAILED(CACHE_CORRUPT)
    database.import(dirty)                      // synchronous, small set
    changed = produced blobs whose payloadHash or type differs from before (+ newly produced)
    changed += FAILED(CACHE_MISS) slots whose record is OK now
    changed += FAILED(NOT_FOUND) slots whose record is OK now and whose owner was in dirty
    ordered = database.collect_dependents(changed)   // BFS over reverse CSR, depth ascending, dedup
    for uuid in ordered:
        FAILED and changed: manager.retry_failed(uuid) (counted in reloaded)
        UNLOADED and changed: re-type from the record, load nothing
        skip unless uuid in changed or its type has RELOAD_WITH_DEPENDENCIES
        in flight, a known type replaced by another: switch now (counted in reloaded, dropped from deferred)
        in flight otherwise (same type, the type already pending, or a first type learned): deferred until LOADED
        LOADED: manager.reload(uuid)
```

Amended 2026-12-22 (#83). When a removed source comes back, its import can produce blobs whose hashes equal the old
ones, so `changed` alone would leave the loads that failed `NOT_FOUND` while it was missing failed for good. The second
`changed +=` line adds them: the owner, and each sub-asset that still has an `OK` record after the import, are retried
once through the same ordered pass. The owner (the record itself, or a sub-asset's parent) must be among the sources
imported this update, so an edit elsewhere never retries a load whose source is still missing or whose importer still
fails. A sub-asset the import dropped has no record and stays failed.

Amended 2026-12-23 (code sweep F301). Every edit asks for the snapshot, which holds every record, so a frame that saw
fifty added files wrote it fifty-one times (a changed file is only noted for the frame's one import). `hold_snapshot()`
and `release_snapshot()` bracket a run of edits: while a hold is open an edit only notes that the snapshot is due, and
the last release writes it once, when an edit asked. Holds nest; a write that fails at the release is that release's
error. `save_snapshot()` always writes. A process that dies with a hold open has a snapshot one frame older, which the
next start's scan reconciles. For a changed `.meta` the controller asks `is_stale(id)` of its owner instead of searching
the stale list.

Amended 2026-12-23 (code sweep F299, #83): assets that are moved, copied or brought back outside the editor. The `.meta`
is the identity, so a file whose meta carries the uuid of an asset is either that asset, moved, or a copy of it.

- **A move.** `add_file()` of a file whose uuid belongs to an asset whose own source is gone re-points the record and
  its sub-assets to the new path. Uuid, cached files, payload and dependencies stay, and nothing is imported while bytes
  and settings are the same. A source whose side files moved too, whose last import had failed, or that lost a sub-asset
  uuid meanwhile, is imported once, and sub-assets the records know and the moved meta lacks are written into it. A
  read-only mount on either side makes the file a copy.
- **A copy.** While the asset's source is at its path and its meta declares the uuid, or is there and cannot be read,
  the other file is `DUPLICATE_UUID`, at a scan too and whichever name is asked first. The refusal names the file that
  has the uuid and says what to do (a scan's WARN names the file only). Without a record of the asset (a fresh clone)
  the claim order of 3.6 decides.
- **The order within an update.** Removed sources come first, so a rename is recognised whichever name is reported
  first; added sources come last, those at a path with a record before the others. Of several files with one uuid, the
  one whose path differs from the asset's in the fewest names is asked first, then one with the record's size and write
  time, then the claim order.
- **A copy that `add_file()` refused** is asked again one watcher pass after a file was removed
  (`file_watcher::pass_count()`), and becomes the asset when the original is gone. One that a scan left out waits for
  the next scan. It waits while the asset's `.meta` is still at its path, and while the uuid has no record: then the
  editor deleted the asset, and an undo needs the uuid free, so the copy is taken up at the next start.
- **An asset that returns** to its path takes its uuid back from the copy, with a WARN that names both, and is imported
  once. The database remembers up to 8 such paths per asset and saves them in `db.bin`, so this holds over a restart.
  The memory ends when the asset is back, when the editor moves it, when a scan finds no record of the uuid, and when a
  later scan finds other content in the copy with the asset still away: people work on the copy then.
- **A scan** asks a copy it left out before after a file it did not know, so an old backup does not become the asset
  when the original was moved. When a path's meta names a new uuid and another file, not a known copy, declares the old
  one, the asset has moved and the file at the old path is a new asset.
- **Limits.** An asset that comes back to another path is the one left out. So is one that was away at a start where the
  copy was new to the scan. An old version put back at the old path becomes the asset again until the memory has ended.
  And a parent folder renamed while the editor is closed goes by the claim order.

Also amended 2026-12-23 (#83). An added or changed source is skipped when no import is owed and the file has the
record's size and write time, since every file the editor wrote and imported itself is reported a moment later. The
sources that read it as a side file are still told, and a side file that changed or went imports its owners also when it
has a record of its own. The watcher takes its first look before the start-up scan (code sweep F314), so a file saved
while the engine starts is imported; the metas that the scan and the import wrote ask for nothing. A load that was in
flight when its source came back, or whose asset changed during the load, is retried once when it fails.
`hold_cycle_check()` lets a renamed folder cost one check for dependency cycles, not one per file.

The stat pass is scheduled at `LOW` priority because it stats every file under the roots, which can take long. A
thread outside the job pool never runs a `LOW` job it does not wait for, so a main-thread wait (a frame's stage
fence) leaves the pass to the workers; its stat table is applied on the main thread in `poll()` (amended 2026-12-11,
code sweep F134).

`manager.reload(id)`: LOADED -> RELOADING, schedule the normal job; the old payload stays published
until the new one finalises (dependents in RELOADING wait for it, so the material sees the new
texture). Failure keeps the old payload, returns to LOADED, fires `RELOAD_FAILED`. `reload` reads the type from the
source record in every state first: a changed type re-types the slot in place (3.3) instead, superseding a same-type
reload in flight, and a script or system holding the asset sees it queued under the new type without a new request
(amended 2026-12-22, #83).

Amended 2026-12-22 (#347). `reload` of a slot still in flight now restarts a waiting stage or remembers one more read
(3.3), and when a reload publishes or fails with such a read requested, the slot goes straight back to RELOADING, so its
`RELOADED` or `RELOAD_FAILED` event can arrive with the slot already RELOADING. The controller does not rely on this: it
still defers its own call for an in-flight slot until the slot is LOADED (`hot_reload_report::deferred`) and forgets a
deferred id when the slot ends FAILED or UNLOADED. When an editor command already asked for the same asset during that
load, the deferred call can add one more read.

### 3.8 Cook for export

```
asset_cooker::cook(settings) -> result<cook_report>
    database.scan(); roots = mRoots + mAlwaysInclude + every engine:// asset but those shipped only when used (below)
        (mIncludeAll: all records but those, and but NO_IMPORTER / MISSING_SOURCE ones that mRoots and
         mAlwaysInclude do not name; each skipped stray not in the closure -> report.mWarnings)
    closure = database.dependency_closure(roots) minus EXCLUDE_FROM_PACK types
    import stale members (is_stale per member) in parallel;
        any failure -> error(IMPORT_FAILED), report.mFailures, write nothing
    pack_writer: add each blob (re-verify payloadHash; uuids in a hash set), sort by uuid, dedup payloads by
                 (payloadHash, payloadSize, bytes) through the hash, lay out from sizes, write the pack
                 once into a buffer of its final size, content.cpak.tmp, rename; write manifest.json
```

`mIncludeAll` is the export's fallback when the project has no startup scene, so a stray file no importer
handles or a source deleted from disk must not block it. Decided in the 2026-11-12 code sweep (F021): those two
statuses are skipped with a warning (`'<path>' skipped: record is NO_IMPORTER`), which the export report copies.
`META_INVALID`, `DUPLICATE_UUID`, `CYCLIC_DEPENDENCY` and `IMPORT_FAILED` still fail the cook, and so does a
skipped status on a record that `mRoots` or `mAlwaysInclude` names or that a member depends on.

**Shipped only when used.** Two groups are no roots by themselves, also not with `mIncludeAll`: the starting library
(`engine://shapes/` and `engine://skies/`; amended 2026-12-26, #440, #441) and every record of a `COOK_WHEN_REFERENCED`
type. They ship when a member depends on them or the settings name them; the starting library also when a root prefix
(below) holds it. The files of an importer that is `never_packed()` (scripts, UI contracts) are left out without a word
unless the settings name them, so a broken `.meta` of one fails no export.

**Module content** (amended 2026-12-24, code sweep F034). `cook_settings::rootPrefixes` makes every record below an
asset path prefix a root, with or without `includeAll`, and `skipPrefixes` keeps the records below one from being any.
The export skips `modules://` and names `modules://<name>/` for each module that ships: a module opens its files by paths
the cook cannot see, and an editor-only module's files are not the game's. A stray below a root prefix is a warning, as
above, and so is a `COOK_WHEN_REFERENCED` record (a font, a UI document) there that nothing reaches, and a
`META_INVALID` one with no `.meta` on disk whose name no importer claims: a readme or `.DS_Store` in a plugin outside
the project.

**What scripts name** (amended 2026-12-23, #267). A scene's or a prefab's dependencies are the asset fields of its
components. The fields of a script are JSON inside the script component and are no dependencies: loading a scene does
not load what its scripts point at, in the editor or in a game. The export hands them to the cook as roots instead,
through `cook_settings::extendRoots`: it reads the script fields of every cooked scene and prefab in the closure, and
the cook asks again until nothing new comes, so a prefab that only a script names has its own scripts followed too. Not
followed yet: the `AssetId` fields of a component written in C# (#385). It goes by the value, not by the declared type
of the field: a string that is the id of an asset of the project, or its path as `Scene.Load` takes it, names that
asset, alone, in a list or nested in either. The declared types need the game's scripts compiled and loaded, which a
headless editor (it runs the null script host unless `--dotnet` is given) or one after a failed build does not have, and
it would then leave assets out without a word. The price is that a text spelled like an asset's id ships that asset.
Fields marked as entity references are left out. An id that no asset has, or whose source is gone, is a warning in the
export report naming the field, the script, the entity and the document, and so is a path below one of the database's
mounts that names nothing. The warning says only what the field holds, since the text may be an id of the game's own. An
asset that is there but cannot cook fails the export, as one that a component names.

### 3.9 Moving, deleting, and folders (editor)

Added 2026-12-28; the code is of 2026-12-26 (#438) and 2026-12-27 (#458). This is the database's part. The commands
and the panel are in `04_editor.md` 4.4 and 3.14, and how undo keeps the files in its D30. Changes made outside the
editor are in 3.7 above.

**Moving and renaming.** Scenes and prefabs name an asset by its uuid, so none of them changes when it moves.
`relocate_sources(paths, rewritten, move)` takes any number of files of `assets://`, side files among them. It checks
every name, calls `move` once, which moves the files and their `.meta` on disk, and then changes all paths in one step,
those of side files too. Uuids, sub-assets, cached files, the dependency graph, and loaded payloads stay, and nothing is
imported. It refuses while an import runs, a batch is open, or deferred imports are left (3.6), and when a name is not
portable, a record has the new path, or a source is `MISSING_SOURCE`, `META_INVALID`, or `DUPLICATE_UUID`. The names are
relative to `assets://`, those in `rewritten` the old ones.

What names a file by its path has to be rewritten by the caller. `asset.move` does it for the project file, the
`buffers` and `images` of a glTF, and UI documents and registries, and passes the changed sources in `rewritten`, which
marks them for an import. Paths written in scripts are listed, and changed only when the request says so.
`move_asset()` renames one source and its `.meta` and knows nothing of side files; no editor command uses it.

**Deleting.** `delete_assets()` removes all of its assets or none, and does not ask who uses them: that is the editor's
part. It finds the users, and with a choice for each used file (clear or replace, and in a folder also keep or move) it
rewrites them in the same undo step (#484). A delete with `force` leaves them as they are. A reference that is left
keeps the uuid, and its loads fail `NOT_FOUND` until the asset is back.

**Folders.** The database knows files only, so it never hears of an empty folder: the Assets panel reads folders from
the disk. A deleted folder leaves and comes back by one rename. `capture_folder()` copies the records below it with their
parts, claims, and dependencies; `move_folder(records, restore, move)` checks that no other asset has taken a path or a
uuid meanwhile, calls `move`, and takes the records out or puts them back without an import. `check_folder_restore()`
makes the check for putting them back alone. `discard_folder()` deletes for good. The editor uses it only with
`allowUnrecorded`, for a folder that undo cannot keep: one that is too large, one whose assets folder lies outside the
project, or one the undo folder cannot take. It first renames the folder into a marked sibling,
`.conjure-folder.tmp-delete-<uuid>`, whose content is no source, and the first scan of the next start tries again to
remove what is left there.

---

## 4. Public API (`engine/include/conjure/assets/`)

Every header includes only `conjure/core/...` and the standard library.

| Header | Main types |
|---|---|
| `assets.h` | umbrella include |
| `log_category.h` | `CONJURE_LOG_CATEGORY(ASSETS)` |
| `asset_types.h` | `asset_id`, `asset_type_id`, `make_asset_type_id`, `asset_state`, `asset_load_priority`, `asset_type_flags`, `asset_type_traits<T>`, `CONJURE_DECLARE_ASSET_TYPE`, constants |
| `assets_error.h` | `assets_error`, `assets_error_name` |
| `asset_payload.h` | `asset_payload`, `make_payload<T>` |
| `asset_slot.h` | `asset_slot` |
| `asset_ref.h` | `asset_ref<T>`, `asset_handle` |
| `asset_type_registry.h` | `asset_type_desc`, `make_asset_type_desc<T>`, `asset_export_inspection`, `asset_export_inspector`, `asset_type_registry`, `asset_type_registry_hooks` |
| `asset_loader.h` | `load_context`, `finalise_context`, `asset_loader`, `typed_asset_loader<T, Intermediate>` |
| `asset_importer.h` | `import_context`, `imported_asset`, `import_output`, `import_fact`, `cooked_fact_reader`, `asset_importer`, `importer_registry` |
| `asset_meta.h` | `sub_asset_entry`, `asset_meta`, `read_asset_meta`, `write_asset_meta`, `canonical_settings_hash` |
| `cooked_blob.h` | `cooked_blob_header`, `cooked_blob`, `write_cooked_blob`, `parse_cooked_blob` |
| `asset_cache.h` | `cache_expectation`, `asset_cache` |
| `asset_source.h` | `asset_source`, `cache_asset_source`, `pack_asset_source`, `memory_asset_source`, `composite_asset_source` |
| `asset_pack.h` | `pack_header`, `pack_toc_entry`, `pack_stats`, `pack_reader`, `pack_writer` |
| `asset_database.h` | `asset_record_status`, `asset_record`, `meta_policy`, `meta_access`, `asset_mount`, `scan_report`, `import_report`, `import_diagnostics`, `deleted_source_keeper`, `asset_database` |
| `asset_manager.h` | `asset_manager_desc`, `asset_event_kind`, `asset_event`, `asset_event_callback`, `asset_subscription`, `asset_load_batch`, `asset_manager_stats`, `asset_manager` |
| `file_watcher.h` | `file_change_kind`, `file_change`, `file_watcher`, `polling_file_watcher` |
| `hot_reload.h` | `hot_reload_report`, `hot_reload_controller` |
| `asset_cooker.h` | `cook_extend_roots`, `cook_settings`, `cook_runtime_component`, `cook_failure`, `cook_report`, `asset_cooker` |
| `binary_asset.h` | `binary_asset`, `binary_importer`, `binary_loader`, `register_binary_asset_type` |

Private (`engine/src/assets/`): one `.cpp` per public header plus `asset_slot_table.{h,cpp}`,
`load_pipeline.{h,cpp}`, `completion_queue.h`, `database_snapshot.{h,cpp}`, `fnv1a.h`, `README.md`.

### 4.1 `asset_ref.h`

```cpp
namespace conjure::assets {

    template <typename AssetType>
    class asset_ref {
        private:
            asset_id mId = {};
            const asset_slot *mSlot = nullptr;

        public:
            asset_ref() = default;
            explicit asset_ref(const asset_id &id) noexcept;
            asset_ref(const asset_id &id, const asset_slot *slot) noexcept;

        public:
            [[nodiscard]] const asset_id &id() const noexcept { return mId; }
            [[nodiscard]] bool is_bound() const noexcept { return mSlot != nullptr; }

            /// <summary>
            /// Returns the published object without hashing or locking. Returns nullptr while
            /// unpublished or bound to a different type, including after a change of importer.
            /// The pointer is valid until the end of the next frame.
            /// </summary>
            [[nodiscard]] AssetType *get() const noexcept;
            [[nodiscard]] asset_state state() const noexcept;
            [[nodiscard]] uint32_t version() const noexcept;    // 0 when unbound.
            [[nodiscard]] bool operator==(const asset_ref &other) const noexcept { return mId == other.mId; }
    };
}
```

`asset_handle` (same header): default, `explicit asset_handle(asset_slot *slot) noexcept`, copy
and move constructors/assignments (`noexcept`), destructor; `id()`, `type()`, `is_bound()`,
`state()`, `is_terminal()` (LOADED or FAILED), `version()`, `template <typename AssetType>
asset_ref<AssetType> ref() const noexcept` (unbound ref + ERROR once on type mismatch),
`template <typename AssetType> AssetType *get() const noexcept`, `reset() noexcept`.

### 4.2 `asset_type_registry.h`

```cpp
namespace conjure::assets {

    struct asset_loader_lookup {          // read under one lock; loader null and version 0 when unregistered
        const asset_loader *loader = nullptr;
        u32 version = 0;
    };

    struct asset_type_registry_hooks {    // installed by the owning asset_manager; set_hooks is main thread only
        std::function<bool(asset_type_id)> isInUse = {};                  // loaded, in flight, or a running job's type
        std::function<void(const asset_type_desc &)> onRegistered = {};
        std::function<void(asset_type_id)> onUnregistering = {};          // not in use; description still there
        std::function<void(asset_type_id)> onUnregistered = {};           // after the description is gone
    };

    class asset_type_registry {
        public:
            asset_type_registry();
            ~asset_type_registry();

        public:
            /// <summary>Main thread, before systems run. Fails with TYPE_DUPLICATE if the id is taken.</summary>
            [[nodiscard]] core::result<void> register_type(asset_type_desc desc);

            /// <summary>
            /// Plugin unload, main thread. Refused while any slot of the type is loaded or in flight; otherwise
            /// onUnregistering runs, then the description goes.
            /// </summary>
            [[nodiscard]] core::result<void> unregister_type(asset_type_id id);
            [[nodiscard]] bool is_in_use(asset_type_id id) const;                          // main thread
            [[nodiscard]] const asset_type_desc *find(asset_type_id id) const noexcept;    // any thread
            [[nodiscard]] const asset_type_desc *find(std::string_view name) const noexcept;
            [[nodiscard]] const asset_loader *find_loader(asset_type_id id) const noexcept;
            [[nodiscard]] asset_loader_lookup find_loader_and_version(asset_type_id id) const noexcept;
            [[nodiscard]] std::span<const asset_type_desc *const> types() const noexcept;   // main thread
            [[nodiscard]] usize size() const noexcept;
            void set_hooks(asset_type_registry_hooks hooks);
    };
}
```

The registry follows the database's rule (2.7): one `std::shared_mutex`, taken shared by `find`, `find_loader`,
`find_loader_and_version` and `size()`, which are safe from any thread at any time, also while the main thread
registers or removes a type (load jobs call them on workers), and exclusively by `register_type` and
`unregister_type` around the change. The hooks run outside the lock, so they may call `find()`. Each description
lives in its own heap block: a `find()` pointer stays valid until that type is unregistered, and removing one type
moves no other. `types()` is main thread only (asserted), because no lock can cover a span after it is returned; the
span is valid until the next registration or removal. `set_hooks` is main thread only too (amended 2026-12-11, code
sweep F025).

`unregister_type` refuses a type in use (the `isInUse` hook) and otherwise runs `onUnregistering` before the
description goes. The `asset_manager` installs that hook to free the type's retired payloads at once (D4), on the
main thread while the module that defines the type is still loaded, so every unregister path frees them, not only
the module consumer's. `is_in_use(id)` asks the `isInUse` hook (false without one); the engine's assets module
consumer vetoes a module unload with it (8) (amended 2026-12-11, code sweep A9-1, A14-2).

### 4.3 `asset_loader.h`

`load_context { asset_id mId; asset_type_id mType; std::span<const asset_id> mDependencies }`
(same order as the blob header); `finalise_context { asset_id mId; std::span<const asset_handle>
mDependencies (all terminal when finalise runs); uint64_t mFrameIndex; bool mIsReload }`.

```cpp
namespace conjure::assets {

    class asset_loader {
        public:
            asset_loader();
            virtual ~asset_loader();

        public:
            [[nodiscard]] virtual asset_type_id type() const noexcept = 0;

            /// <summary>A worker thread, or the main thread under load_blocking. Bytes are valid only for the call.</summary>
            [[nodiscard]] virtual core::result<asset_payload> load_cpu(
              const load_context &context,
              std::span<const std::byte> payloadBytes
            ) const = 0;

            /// <summary>Main thread. GPU upload, audio device buffers; returns the published payload.</summary>
            [[nodiscard]] virtual core::result<asset_payload> finalise(
              const finalise_context &context,
              asset_payload &&cpuOutput
            ) const = 0;

            /// <summary>Main thread, once per type, lazily. Default returns nullptr (no fallback).</summary>
            [[nodiscard]] virtual core::result<asset_payload> create_fallback() const;
    };

    /// <summary>
    /// Typed convenience base: implements type(), load_cpu() and finalise() as final overrides that
    /// erase through make_payload(); implementers write the two typed functions below.
    /// </summary>
    template <typename AssetType, typename Intermediate>
    class typed_asset_loader : public asset_loader {
        protected:
            [[nodiscard]] virtual core::result<Intermediate> load_cpu_typed(
              const load_context &context,
              std::span<const std::byte> payloadBytes
            ) const = 0;
            [[nodiscard]] virtual core::result<AssetType> finalise_typed(
              const finalise_context &context,
              Intermediate &&intermediate
            ) const = 0;
    };
}
```

Loaders that need a device receive it through their own constructor (the audio clip loader may hold an
`audio::audio_engine &`), so the assets module needs no forward declarations of other modules. The renderer's
loaders are CPU-only: `load_cpu` decodes the cooked payload and `finalise` is trivial; GPU upload is driven by
the engine's `renderer_subsystem` from LOADED / RELOADED / UNLOADED events through `renderer::upload_*` /
`release_*`, which copy the payload bytes at enqueue time (R10).

### 4.4 `asset_importer.h`

```cpp
namespace conjure::assets {

    class import_context {
        public:
            [[nodiscard]] std::string_view source_path() const noexcept;       // "assets://models/robot.gltf"
            [[nodiscard]] std::span<const std::byte> source_bytes() const noexcept;
            [[nodiscard]] const core::json::value &settings() const noexcept;
            [[nodiscard]] std::string_view platform() const noexcept;        // "windows", "linux", "macos"
            [[nodiscard]] const asset_id &primary_id() const noexcept;

            /// <summary>Reads a file next to the source; records it as a side file (hashed, watched).</summary>
            [[nodiscard]] core::result<std::vector<std::byte>> read_side_file(std::string_view relativePath);

            /// <summary>Stable uuid for a named sub-asset; allocated on first use, persisted to the meta.</summary>
            [[nodiscard]] asset_id sub_asset_id(std::string_view subPath);

            /// <summary>Whether an earlier import reserved this sub-asset, even if since removed.</summary>
            [[nodiscard]] bool has_sub_asset(std::string_view subPath) const;

            /// <summary>Uuid of another source, by asset path or relative to this source's folder.</summary>
            [[nodiscard]] std::optional<asset_id> find_asset_by_path(std::string_view path) const;

            /// <summary>Records a side file without reading it: the source is imported again when it appears.</summary>
            void watch_path(std::string_view path);
            void add_warning(std::string message);
    };

    class asset_importer {
        public:
            asset_importer();
            virtual ~asset_importer();

        public:
            [[nodiscard]] virtual std::string_view id() const noexcept = 0;        // "conjure.renderer.gltf"
            [[nodiscard]] virtual uint32_t version() const noexcept = 0;           // Bump to invalidate cache.
            [[nodiscard]] virtual std::span<const std::string_view> extensions() const noexcept = 0;
            [[nodiscard]] virtual core::json::document default_settings() const;

            /// <summary>The settings and the facts Properties shows (below). The default describes neither.</summary>
            [[nodiscard]] virtual core::json::document describe_settings() const;
            [[nodiscard]] virtual core::result<std::vector<import_fact>> describe_cooked(
              core::vfs::file *file,
              uint64_t offset,
              uint64_t size
            ) const;

            /// <summary>True when no pack holds what this importer makes (3.8). The default is false.</summary>
            [[nodiscard]] virtual bool never_packed() const noexcept;

            /// <summary>Worker thread. Const, deterministic, touches no shared state beyond the context.</summary>
            [[nodiscard]] virtual core::result<import_output> import(import_context &context) const = 0;
    };
}
```

`imported_asset { std::string mSubPath ("" for the primary); std::string mDisplayName;
asset_type_id mType; std::vector<asset_id> mDependencies (sorted, unique, no self reference);
std::vector<std::byte> mPayload }`; `import_output { std::vector<imported_asset> mAssets }` with
exactly one entry whose `mSubPath` is empty. `importer_registry`:
`register_importer(std::unique_ptr<asset_importer>)` (duplicate id fails), `unregister_importer(id)`
(refused while imports are in flight), `find(id)`, `find_for_extension(ext)` (case-insensitive),
`find_for_path(path)` (the longest registered suffix of the file name wins), `fact_reader(id)`, `importers()`.

**Settings and facts** (amended 2026-12-26, #425). `describe_settings()` is a JSON array in the order Properties shows
it. Each entry has a `key`, a `label`, and a `kind`: `switch`, `integer`, `number`, or `choice`. An integer or a number
can give `min`, `max`, `step`, and `unit`; `choices` pair a value with a title, and for an integer or a number they are
presets; `onlyWhile` names another setting and the values of it with which this one counts. Its `automatic` is the value
that leaves the choice to the importer, and `fact` the row of the cooked facts that then says what was chosen.
`describe_cooked()` reads rows such as Dimensions
or Length from the header of the cooked payload, on a worker; with a null file it gives the labels alone, without
reading. Textures, models, and clips describe their settings, textures and clips their payload too. `fact_reader(id)` is
a reader a job can keep: once the importer is gone it answers `NOT_FOUND`. A key of a `.meta` that the description lacks
is a warning of each import and goes to the importer unchanged. An importer that describes no settings gives no such
warning.

### 4.5 `asset_manager.h`

`asset_manager_desc { core::jobs::job_system *mJobs; std::unique_ptr<asset_source> mSource;
uint32_t mMaxJobsInFlight = DEFAULT_MAX_JOBS_IN_FLIGHT; double mFinaliseBudgetSeconds = 0.002; double
mBlockingTimeoutSeconds = 30.0 }`.
`asset_event_kind : uint8_t { LOADED, RELOADED, RELOAD_FAILED, FAILED, UNLOADED }`;
`asset_event { mKind, asset_id mId, asset_type_id mType, uint32_t mVersion, const core::error
*mError (FAILED / RELOAD_FAILED only) }`; `using asset_event_callback =
std::function<void(const asset_event &event)>`.

```cpp
namespace conjure::assets {

    class asset_manager {
        public:
            explicit asset_manager(asset_manager_desc desc);
            ~asset_manager();                                   // Asserts zero strong refs in debug.

        public:
            [[nodiscard]] asset_type_registry &types() noexcept;
            void add_source(std::unique_ptr<asset_source> source);      // Plugin packs, searched after the primary.
            void swap_source(std::unique_ptr<asset_source> source);     // Editor: cache -> pack preview.

            template <typename AssetType>
            [[nodiscard]] asset_ref<AssetType> bind(const asset_id &id);
            [[nodiscard]] asset_handle make_handle(const asset_id &id);    // Binds, never loads.
            [[nodiscard]] const asset_slot *bind_slot(const asset_id &id); // Untyped bind for the scene bind pass (R25).
            [[nodiscard]] std::optional<asset_id> find(std::string_view assetPath) const;

            [[nodiscard]] asset_handle load(
              const asset_id &id,
              asset_load_priority priority = asset_load_priority::NORMAL
            );
            [[nodiscard]] asset_load_batch load_batch(
              std::span<const asset_id> ids,
              asset_load_priority priority = asset_load_priority::NORMAL
            );
            [[nodiscard]] core::result<asset_handle> load_blocking(const asset_id &id);
            void reload(const asset_id &id);                    // Changed type: re-type; else refresh (3.3).
            void retry_failed(const asset_id &id);
            void pin(const asset_id &id, bool pinned);

            template <typename AssetType>
            [[nodiscard]] AssetType *fallback() noexcept;
            template <typename AssetType>
            [[nodiscard]] AssetType *get_or_fallback(const asset_ref<AssetType> &ref) noexcept;
            [[nodiscard]] const core::error *last_error(const asset_id &id) const noexcept;
            [[nodiscard]] asset_state state_of(const asset_id &id) const noexcept;

            void set_load_hook(asset_load_hook hook);           // Runs before every load (3.6).
            void begin_frame(uint64_t frameIndex);
            void update();                                      // Dispatch, completions, finalise, retire, events.
            void end_frame();
            void collect();                                     // Unload zero-ref, unpinned payloads.
            void flush();                                       // Blocks until every queued load is terminal.
            void shutdown();                                    // Drains jobs, discards completions.

            [[nodiscard]] asset_subscription subscribe(asset_event_callback callback);
            void unsubscribe(asset_subscription subscription);
            [[nodiscard]] asset_manager_stats stats() const noexcept;
    };
}
```

`asset_load_batch` holds a `std::vector<asset_handle>` and offers `is_complete()` (every handle
terminal), `progress()` and `handles()`. `asset_manager_stats` reports loaded, pending, failed and
retired counts plus bytes resident.

### 4.6 `asset_database.h`, `asset_cache.h`, `asset_source.h`, `asset_pack.h`

```cpp
namespace conjure::assets {

    class asset_database {
        public:
            asset_database(
              core::vfs::file_system &fileSystem,
              importer_registry &importers,
              const asset_type_registry &types,
              core::jobs::job_system *jobs = nullptr
            );
            ~asset_database();

        public:
            [[nodiscard]] core::result<void> add_mount(std::string_view mountName, std::string_view rootPath);
            [[nodiscard]] core::result<void> open(std::string_view cacheRoot, std::string_view platform);
            [[nodiscard]] core::result<scan_report> scan();                      // Main thread.
            [[nodiscard]] core::result<import_report> import_stale(core::jobs::job_system &jobs);
            [[nodiscard]] core::result<import_report> import(
              std::span<const asset_id> ids,
              core::jobs::job_system &jobs
            );
            [[nodiscard]] core::result<asset_id> add_file(std::string_view assetPath,
              meta_policy policy = meta_policy::CREATE_IF_MISSING);
            [[nodiscard]] core::result<void> move_asset(const asset_id &id, std::string_view newAssetPath);
            [[nodiscard]] core::result<void> relocate_sources(       // Any number of files in one step (3.9).
              std::span<const std::pair<std::string, std::string>> paths,
              std::span<const std::string> rewritten,
              const std::function<core::result<void>()> &move
            );
            [[nodiscard]] core::result<void> delete_asset(const asset_id &id);
            [[nodiscard]] core::result<void> delete_assets(std::span<const asset_id> ids,    // All or none. The keeper
              deleted_source_keeper *keeper = nullptr,      // may move each source away instead (undo, 04 D30).
              bool *outUnchanged = nullptr);                // Whether a failure left every file as it was.

            // An asset whose file is gone, for the undo of forgetting it (amended 2026-12-24, #382).
            [[nodiscard]] core::result<std::vector<std::byte>> capture_missing_asset(const asset_id &id) const;
            [[nodiscard]] core::result<void> restore_missing_asset(
              const asset_id &id,
              std::string_view assetPath,
              std::span<const std::byte> backup
            );

            // Lookups are thread-safe (shared lock).
            [[nodiscard]] std::optional<asset_record> find(const asset_id &id) const;
            [[nodiscard]] std::optional<asset_id> find_by_path(std::string_view assetPath) const;
            [[nodiscard]] std::vector<asset_id> dependencies_of(const asset_id &id) const;
            [[nodiscard]] std::vector<asset_id> dependents_of(const asset_id &id) const;
            [[nodiscard]] std::vector<asset_id> owners_of_side_file(std::string_view assetPath) const;
            [[nodiscard]] core::result<std::vector<asset_id>> dependency_closure(
              std::span<const asset_id> roots
            ) const;

            /// <summary>Transitive dependents including the roots, depth ascending, deduplicated.</summary>
            void collect_dependents(std::span<const asset_id> roots, std::vector<asset_id> &outOrdered) const;
    };

    class asset_source {
        public:
            asset_source();
            virtual ~asset_source();

        public:
            [[nodiscard]] virtual bool contains(const asset_id &id) const noexcept = 0;
            [[nodiscard]] virtual std::optional<asset_type_id> type_of(const asset_id &id) const noexcept = 0;
            [[nodiscard]] virtual std::optional<asset_id> find_by_path(std::string_view assetPath) const = 0;

            /// <summary>Any thread. Returns the validated blob (header, dependencies, payload).</summary>
            [[nodiscard]] virtual core::result<cooked_blob> read(const asset_id &id) const = 0;
    };
}
```

Further `asset_database` members: `create_asset(assetPath, importerId, initialBytes)`, `save_snapshot()`, `records()`,
`read_meta(id)`, `write_meta(id, meta)`, `set_importer(id, importerId)` (8), `last_import(id)` (the failure and the
warnings of a source's last import, in memory only), `side_files_of(id)`, `capture_folder()`, `check_folder_restore()`,
`move_folder()`, and `discard_folder()` (3.9), `is_stale(id)` and `request_cache_repair(id)` (3.6),
`mark_source_missing(id)`, `mark_source_present(id)`, and `refresh_source(id)` (for hot reload), `hold_snapshot()` /
`release_snapshot()`, `hold_cycle_check()` / `release_cycle_check()`, `remember_taken_uuid()`, `was_uuid_taken_from()`
and `forget_left_out()` (3.7), `revision()` (a number that is new after every change to the records; staleness and the
type registry are not part of it) and `is_cache_path(filePath)` and `is_editor_path(filePath)` (2.9), and the deferred
imports of 3.6. `asset_cache(fileSystem, cacheRoot, platform)`: `read_header(id)`, `read(id)` (validates every field),
`write(blob)` (tmp + rename), `write_staged(blob)` / `commit_staged(id)` / `discard_staged(id)` (3.6),
`is_valid(header, cache_expectation)`, `remove(id)`, `remove_temporaries()`, `clear()`. `pack_writer`:
`add(blob, assetPath)`, `write(fileSystem, packPath) -> result<pack_stats>` (sorts, dedups, tmp + rename),
`write_manifest(fileSystem, path)`. `pack_reader`: `open(fileSystem, packPath)` (validates header and content hash,
keeps the tables only; 2.10), `find_by_name(assetPath)` (binary search over the name index),
`find(id) -> const pack_toc_entry *` (binary search), `read(entry) -> result<cooked_blob>` (positional read), `toc()`,
`name_of(entry)`, `content_hash()`. `cache_asset_source(cache, database)`, `pack_asset_source(reader)`,
`memory_asset_source` (tests add blobs directly) and `composite_asset_source` (resolves in insertion order) implement
`asset_source`.

### 4.7 `file_watcher.h`, `hot_reload.h`, `asset_cooker.h`

```cpp
namespace conjure::assets {

    class file_watcher {
        public:
            file_watcher();
            virtual ~file_watcher();

        public:
            virtual void add_root(std::string_view rootPath) = 0;
            [[nodiscard]] virtual core::result<void> snapshot() = 0;           // Baseline, emits nothing.

            /// <summary>Main thread. Moves debounced changes since the last call into outChanges.</summary>
            virtual void poll(std::vector<file_change> &outChanges) = 0;
    };

    class hot_reload_controller {
        public:
            hot_reload_controller(
              asset_database &database,
              asset_manager &manager,
              file_watcher &watcher,
              core::jobs::job_system &jobs
            );
            ~hot_reload_controller();

        public:
            void update();                                      // Main thread, after asset_manager::update().
            [[nodiscard]] uint32_t reloads_this_frame() const noexcept;
    };
}
```

`file_change { std::string mPath; file_change_kind mKind }` with `file_change_kind : uint8_t
{ ADDED, MODIFIED, REMOVED }`. `polling_file_watcher final : file_watcher` is constructed with
`(core::vfs::file_system &, core::jobs::job_system &, double intervalSeconds)` and adds
`scan_now()` (tests: one synchronous pass). `cook_settings { std::string mOutputDirectory;
std::string mPlatform; std::vector<asset_id> mRoots; std::vector<asset_id> mAlwaysInclude; cook_extend_roots
mExtendRoots; std::vector<std::string> mRootPrefixes; std::vector<std::string> mSkipPrefixes; bool
mIncludeAll = false; bool mWriteManifest = true }` (3.8); `cook_report { mAssetCount, mPackBytes,
mDuplicatesRemoved, mContentHash, std::vector<cook_failure> mFailures, std::vector<std::string>
mWarnings, std::vector<std::string> mNotices, std::vector<cook_runtime_component> mRuntimeComponents }`.
`asset_cooker(asset_database &, const asset_cache &, core::vfs::file_system &, core::jobs::job_system &)` offers
`[[nodiscard]] core::result<cook_report> cook(const cook_settings &settings)` (all or nothing).

---

## 5. Threading and ownership

| Thread | May do |
|---|---|
| Main | every `asset_manager` mutation (`bind`, `load`, `reload`, `collect`, `update`, `subscribe`), finalise, publish, events and callbacks, every `asset_database` mutation and `.meta` write, `asset_type_registry` registration, removal, `types()`, `is_in_use` and `set_hooks` (amended 2026-12-11, code sweep F025), `hot_reload_controller::update`, cooking |
| Job workers | `read_and_load_cpu` bodies (`asset_source::read`, `asset_loader::load_cpu`; both also on the main thread under `load_blocking`, 3.3), importer `import()`, cache writes, source hashing, the watcher stat pass (a `LOW` job, 3.7; amended 2026-12-11, code sweep F134) |
| Any | `asset_ref` copy / `get()` / `version()` / `state()`, `asset_handle` copy/move/destroy, `asset_type_registry::find*` and `size()` at any time (shared lock, 4.2; amended 2026-12-11, code sweep F025), `asset_database` lookups (shared lock), `asset_source::read`, `contains` and `type_of` (amended 2026-12-22, #83) |

Shared state and its guard: slot table (stable addresses, lock-free reads, creation main thread
only), completion vector (one `std::mutex`, swapped once per `update()`), watcher change list
(mutex), database (`std::shared_mutex`), type registry (`std::shared_mutex`, 4.2), `sub_asset_id`
allocation (mutex). No other locks, no `std::thread` (amended 2026-12-11, code sweep F025).
Ownership: `engine::application` owns the single `asset_manager` and destroys it
after every world/scene and the renderer/audio systems, so no handle outlives it (debug assert:
total strong refs == 0; release: log and continue). Slots are owned by the manager; payloads by
`asset_payload` in `slot_data` (plus the retirement list); importers and loaders by the registries.
`asset_ref` never owns anything; a dangling ref after manager destruction is a programmer error.

---

## 6. Failure handling

| Situation | Behaviour |
|---|---|
| Unknown uuid | `load()` returns a handle whose slot is FAILED(`NOT_FOUND`); ERROR once per uuid per session |
| No importer for extension | Record exists (browsable); loads FAIL with `NO_IMPORTER` |
| `.meta` corrupt | Never overwritten; record `META_INVALID`; editor shows it; loads FAIL |
| Duplicate primary uuid | A read-only mount's source keeps it, then the asset that had it, then the first in claim order (3.6, 3.7); the other `DUPLICATE_UUID`, excluded, never auto-rewritten (an editor command "regenerate uuid" is planned) (amended 2026-12-23, A9-4) |
| A meta that names another asset's sub-asset uuid (a copied `.meta`) | The owner keeps the uuid, whatever the path order (3.6); the copy gets no record under it (WARN), and its import is refused with `DUPLICATE_UUID` once its importer produced that sub-asset, before anything is staged, naming the owner and the repair (amended 2026-12-23, A9-4) |
| A meta that is there but cannot be read (merge markers) | `META_INVALID`; the sub-asset uuids it has records for go to no asset with another top uuid, at a scan or an import, and a copy that repeats its top uuid is `DUPLICATE_UUID`; without a record of the asset (a fresh clone) the copy takes the uuid and keeps it (amended 2026-12-23, A9-4, F299) |
| Importer error | Record `IMPORT_FAILED`, message in `import_log.txt` and console; previous blob kept; running assets untouched |
| A cached file of an import cannot be written (a full disk) | Nothing replaced: every previous file kept, the staged ones removed, "nothing was replaced"; a source that had changed stays stale (amended 2026-12-23, A9-5) |
| A rename fails after an earlier one of the same import | The failure says how many cached files were replaced and asks for a reimport; new sub-asset uuids are in the meta, so the next import writes the same files (amended 2026-12-23, A9-5) |
| Blob damaged at load (editor) | FAILED(`CACHE_CORRUPT`); the hot reload controller imports the source once and reloads; a cook imports it too (3.6; amended 2026-12-23, A9-6) |
| A source without a `.meta` and with a name that is not portable | No meta written; a WARN says whether to rename the file or its folder; `add_file` answers `INVALID_ARGUMENT` (amended 2026-12-23) |
| Blob missing at load (editor) | FAILED(`CACHE_MISS`); the hot reload controller re-imports on its next update and reloads |
| Blob corrupt / hash mismatch | Cache: treated as stale, re-imported, WARN. Pack: `pack_reader::open` fails `PACK_CORRUPT`; runtime refuses to start |
| Pack header with non-zero `flags` or padding | `pack_reader::open` fails `PACK_CORRUPT` (2.10) (amended 2026-12-11, code sweep F185) |
| Pack whose names take more than its string table holds | `pack_reader::open` fails `PACK_CORRUPT` (2.10) (amended 2026-12-23, code sweep F733) |
| A file in the folder `.conjure` at the root of a mount, or at or below the cache root under a mount (an assets folder outside the project) | Never a source: skipped by scan and hot reload, refused by `add_file` / `create_asset` / `move_asset` with `INVALID_ARGUMENT`; older records of such files dropped at scan (2.9; amended 2026-12-23 and 2026-12-25) |
| Blob cooked with another version of its type than the registered one (a pack built before the type's version was bumped) | That asset FAILED(`TYPE_VERSION_MISMATCH`) before `load_cpu` runs; every other entry of the pack still loads (3.3). The cache treats such a blob as stale and re-imports it (amended 2026-12-11, code sweep F185) |
| Crash during cache or meta write | `*.tmp` ignored and removed on the next `scan()` |
| Type mismatch (`bind<T>` vs recorded type, or blob header vs slot type) | Unbound ref + ERROR once; or FAILED(`TYPE_MISMATCH`). A provisional bind's first conflicting blob fails so even when the load started before the bind, and so does an untyped job's output after its slot was bound to another type; a header the current source record confirms re-types the slot and loads it again instead (3.3; amended 2026-12-22, #83) |
| Importer changed so the uuid has another type | The slot, its handles and its pin stay. The old payload is withdrawn (event `UNLOADED` with the old type) and retired for `RETIRE_FRAMES`; a requested load starts again under the new type and ends LOADED or FAILED; an `UNLOADED` slot only takes the new type. An `asset_ref` of the old type reads `nullptr`; `handle.ref<T>()` of it is unbound with an ERROR once (3.3; amended 2026-12-22, #83) |
| `load_cpu` / `finalise` error | FAILED; `get()` -> nullptr; `get_or_fallback()` -> fallback; event FAILED |
| Dependency failed | Dependent still finalises; reads fallback through its ref; WARN once |
| Dependency cycle | All members FAILED(`CYCLIC_DEPENDENCY`) at import; defensive check again at load, over the stages waiting to finalise. A member that read its blob before a refresh was requested restarts first and the check runs again, so only a cycle in the current dependencies fails, each member once (3.3; amended 2026-12-22, #347) |
| `load_blocking` of an asset that is part of a cycle closed by a dependency it decoded | Returns `CYCLIC_DEPENDENCY` at once without visiting further dependencies; a first load fails, and a still-queued sibling loads later through the async pipeline, reading the failed parent's fallback if it depends on that parent; a reload keeps its old payload and stays LOADED. An asset that only depends on a member of the cycle still finalises, with that member's fallback (3.3; amended 2026-12-22, #83). The failure comes from the check on the current dependencies, after stale members restart; a second visit to a stage already on the blocking walk only unwinds the walk (3.3; amended 2026-12-22, #347) |
| Reload fails | Old payload stays published, state back to LOADED, event RELOAD_FAILED; with a refresh requested during the attempt, RELOADING again at once (3.3; amended 2026-12-22, #347) |
| Same-type `reload` while the asset is still loading (amended 2026-12-22, #347) | Queued work reads the newest blob; a stage waiting to finalise restarts; requests during a job coalesce into one more read when the attempt ends, also after a failure. The attempt's LOADED, RELOADED, RELOAD_FAILED or FAILED event can arrive with the slot already RELOADING or QUEUED (3.3) |
| Source removed while loaded | Payload stays loaded; record `MISSING_SOURCE`; future loads FAIL `NOT_FOUND` |
| Missing asset removed on purpose, then undone (amended 2026-12-24, #382) | `delete_asset` drops the family's records and a leftover `.meta`; `restore_missing_asset` brings both back as `MISSING_SOURCE`, never the source, and refuses a path or a uuid that is in use. Of an asset whose path another one has (`is_shadowed()`) only the records go and come back. An older missing record at the path stays, found by path again once the restored family is gone |
| A move is refused, or its files cannot be moved (added 2026-12-28) | `relocate_sources` checks before it calls `move`; when `move` fails it has put the files back, and the records keep their old paths (3.9) |
| A folder deleted for good is not removed whole (added 2026-12-28) | It stays deleted; the message names what is left, and the first scan of the next start tries again (3.9) |
| A setting in a `.meta` that its importer does not describe (added 2026-12-28) | Kept and passed on; each import warns with its name, unless the importer describes no settings at all (4.4) |
| A deletion fails part way (amended 2026-12-24, #382) | Every source and `.meta` of the list is renamed to a `.tmp-delete-<uuid>` sibling before any is removed; a failure restores names and contents and keeps the records, or names the copy left when that fails too. A scan warns of leftovers and never removes them |
| Removed source restored (amended 2026-12-22) | Re-imported by hot reload; its loads that failed `NOT_FOUND`, the owner's and each surviving sub-asset's, are retried once even when the payload hashes are unchanged (3.7); a dropped sub-asset stays failed |
| Cook: any import failure | Nothing written; `cook_report::mFailures` lists every failing asset |
| Cook with `mIncludeAll`: `NO_IMPORTER` / `MISSING_SOURCE` record nothing names or depends on | Skipped; one `cook_report::mWarnings` entry each (F021) |
| `load_blocking` exceeds timeout | Two causes, since a load still queued runs on the caller (amended 2026-12-22, code sweep F584): a worker was still running the slot's load at the deadline, or the deadline had already passed when the walk reached a slot with an unfinished job (a timeout of 0, or earlier loads of the same call used the time up), which is then neither run nor waited for. Returns `TIMEOUT`; the slot is not failed and stays in the async pipeline, which finishes it on a later `update()` (3.3; amended 2026-12-22) |
| Shutdown with in-flight jobs | `shutdown()` sets SHUTTING_DOWN, waits for jobs, discards completions |
| Manager destroyed with live handles | Debug assert; release log |

---

## 7. Headless / null behaviour

The module has no GPU, window or audio dependency; everything here runs in CI as-is. Loaders get
their devices through their own constructors (or, for the renderer, the engine's event-driven `upload_*`
creates the GPU mirror, R10), so with the `null` RHI null resources are created and the full pipeline (import -> cache -> load_cpu -> finalise -> hot reload
-> cook -> pack load) is exercised headless. Unit tests inject `core::vfs::memory_file_system`, a
single-threaded `core::jobs::job_system`, the built-in `binary_asset` type and a deterministic
`test_asset` type (plus a `failing_importer`). `conjure_editor --headless --export` runs the cooker
through exactly this path.

---

## 8. Integration points

**Needs from `core` (wave 1).** `uuid` (`generate()` thread-safe, `is_null()`, `to_string()`,
`parse()`, `std::hash`, `operator<=>`), `result<T>` / `error` (code + category + message; assets
registers its own category), `hash::fnv1a64(span<const byte>)`, `flat_hash_map<K, V>`, `stable_vector<T>`,
`jobs::job_system` (`schedule(fn, priority) -> job_handle`, `wait(job_handle)`,
`parallel_for(count, grain, fn(begin, end))`, worker count 0 = inline for tests; names per R30),
`vfs::file_system` (`read_file`,
`write_file_atomic` (tmp + rename), `stat -> file_stat {size, writeTimeNanoseconds, isDirectory, isRegular}`,
`enumerate(dir, enumerate_flags, callback)` (`RECURSIVE | FILES | DIRECTORIES`),
`rename`, `remove`, `create_directories`, `open_read -> file` with `read_at(offset, span)`,
`memory_file_system`), `json::value` / `parse` / `to_string(value, canonical)` (sorted keys,
minified), `CONJURE_LOG_*`, `CONJURE_ASSERT`, `platform_detect.h` for the platform string, and a `core::reflect`
field kind `ASSET_REF` so `asset_ref<T>` fields serialise as the uuid string. Binding happens after the read:
the ECS records `assetRefFieldOffsets` per component type and the scene module runs a bind pass over them
with `asset_manager::bind_slot` after scene load / prefab instantiation (R25), so neither `core` nor `ecs`
needs an `asset_manager *` in a deserialisation context.

**Needs from `modules` (wave 2, area G).** Plugins register trivially copyable extension records
`assets::importer_extension_desc { static constexpr core::string_id EXTENSION_POINT{"assets.importer"};
const char *id; std::unique_ptr<asset_importer> (*create)(); }` and `assets::asset_type_extension_desc {
EXTENSION_POINT{"assets.type"}; const char *name; uint32_t version; asset_type_flags flags;
std::unique_ptr<asset_loader> (*createLoader)(); }` (R37). The engine's `assets_module_consumer` calls the
factories and `register_type` / `register_importer` on attach, mounts the manifest's first content directory as
`modules://<name>/` (R24), in the VFS and in the asset database (2.7), and calls `asset_manager::add_source` for module packs; detach calls
`unregister_type` / `unregister_importer`, which are refused while work is in flight or slots of the type are
loaded. A type's loader and the deleters of its payloads are the module's code, so the consumer's `can_detach`
vetoes an unload or a reload with `IN_USE`, under both unload policies, while any of the module's types has a loaded
or in-flight asset (`asset_type_registry::is_in_use`): the consumer cannot take assets from the scenes and scripts
that hold them, and a reload whose unregister then failed would fault the module for good (`07_modules.md` 9). A type
or importer that is still refused at detach (an unload without the pre-check, such as `unload_all` at shutdown with a
pinned, script-held or in-flight asset) stays in the consumer's record and `live_use_count` keeps counting it, so the
module manager faults the module and keeps its binary mapped until the process exits, past the manager's own
destruction: the asset manager, destroyed later, then frees the type's payloads and loader in code that is still
mapped (amended 2026-12-11, code sweep A14-2, L-conc-1).

**Offers to `renderer` (wave 3).** Registers `conjure.renderer.texture` (`.png .jpg .jpeg .tga .bmp .jxl`, decoded by
signature; settings colour space, filter, wrap, mips; importer version 2 since JPEG XL), `conjure.renderer.environment`
(`.hdr`, or a JPEG XL whose `.meta` names it; the importer bakes the cubemap, SH9 and prefiltered specular on the CPU so
the payload is deterministic, R34), `conjure.renderer.mesh`, `conjure.renderer.material` (flag
`RELOAD_WITH_DEPENDENCIES`), `conjure.renderer.model` (the same flag; glTF importer `conjure.renderer.gltf`: model
primary + mesh/material/texture sub-assets, and a collision sub-asset per mesh when its Collision setting asks for them
(`02_renderer.md`, "Model collision"); buffers and images in files of their own are side files, read via
`read_side_file`, and each texture of the glTF is a sub-asset of the model). Registration happens through
`renderer::renderer::register_asset_types(types, importers, jobs, cookCollision)`, called by the engine's
`renderer_subsystem`. Renderer loaders are CPU-only; the engine's `renderer_subsystem` subscribes to LOADED / RELOADED /
UNLOADED and drives `renderer::upload_*` / `release_*` (R10). Mesh instances compare cached material `version()` during
extraction.

**Offers to `audio`.** `conjure.audio.clip` (`.wav .ogg .mp3 .flac`; settings in `12_audio.md` 2.2, among them
`storage: auto | pcm | streamed` and `kind`, music or sound, which only the editor reads). The loader is CPU-only: the
clip payload is self-contained and no `audio_engine` takes part in `finalise` (R43). `audio` depends publicly on
`assets` for `register_asset_types` and `asset_ref<audio_clip>`.

**Offers to `physics`.** `conjure.physics.collision_mesh` (`collision_mesh_importer`, `14_physics.md` 2.7; it claims
`.obj` by extension and also reads `.gltf` / `.glb`): positions + indices cooked deterministically; the CPU-only loader
builds the Jolt shape on the asset job and `finalise` publishes it. A glTF is a render model by extension; one that
should be collision geometry is a file whose `.meta` names the collision importer (R44), which
`asset_database::set_importer(id, importerId)` writes: the uuid is kept, the settings become that importer's defaults
and the asset is stale until imported. A model can also stay a render model and bring its own collision sub-assets
(above). An importer may read formats it does not claim, and `importer_registry::register_importer` warns when two
importers claim one extension (the first registered stays the importer by extension), so a file type never goes silently
to whichever module registered first (code sweep F137).

**Offers to `scene`.** `conjure.scene.scene` (`.scene.json`) and `conjure.scene.prefab` (`.prefab.json`; R45): the
importer canonicalises the JSON and extracts every `asset_ref` uuid as a dependency via reflection,
so hot reload and the cooking closure reach everything a scene uses. `scene_manager` holds the
`asset_handle`s that define residency, gates activation on `asset_load_batch::is_complete()`, and
calls `collect()` after unloading a scene.

**Script sources and UI contracts (amended 2026-12-26).** In a build with scripting, the subsystem calls
`scripting::register_asset_types` before checking whether scripts can run. The importer for
`conjure.scripting.script_source` recognises `.cs` in any letter case and stores a content hash and line
count. It caches no source text. The UI module registers `conjure.ui.contracts_manifest` for
`.contracts.json` and stores the hash alone. Both types carry `EXCLUDE_FROM_PACK`. Their importers return
`never_packed()` so a whole-project or module folder cook can skip them even with broken records. Explicit
roots and dependencies still go through validation. The game receives its code through the managed build.

**Offers to `engine` (wave 4).** `asset_manager` constructed with `cache_asset_source` (editor/dev)
or `pack_asset_source` (runtime, from `project.json`); `begin_frame` / `update` once per frame in
`assets_subsystem::begin_frame` (step 5 of `06_engine_loop.md` 3.1, before FRAME_BEGIN) and `end_frame` in
`assets_subsystem::end_frame` (step 13); `hot_reload_controller::update` right after `update` in editor
builds (R23); `asset_database::scan()` + `import_stale()` in `post_startup`, after every importer is registered
(R33), or `defer_stale_imports()` and the load hook in the editor's window (3.6); `asset_cooker` as
step 2 of the engine's `export_pipeline` (R21).

**Offers to `editor`.** `asset_database` queries for the asset browser; `records()`, `last_error`, `reload`,
`create_asset` / `relocate_sources` / `delete_asset` / `delete_assets`, the folder functions (3.9), `write_meta` as
undoable commands reachable from the AI JSON protocol; the importers' settings and facts (4.4) and `last_import` for
Properties; `import_log.txt` and events for console and agent feedback.

**Offers to `bindings`.** `asset_ref<T>` marshals as a 16-byte uuid plus 64-bit type id; C#
`AssetRef<T>` resolves through a native `asset_ref_get(uuid, typeId)` that hits the same slot path;
`make_handle`, `find(path)`, `load`, `state_of` for the managed `Assets` API.

**Build.** `conjure_add_module(assets SOURCES ... PUBLIC_DEPS conjure_core)`; tests via
`conjure_add_test_module(assets)`.

---

## 9. Implementation plan

1. `asset_types.h`, `fnv1a.h`, `log_category.h`, `asset_payload.h`, `asset_slot.h`. Tests:
   `test_asset_types`.
2. `asset_type_registry.h`, `asset_loader.h` (`typed_asset_loader`), `CONJURE_DECLARE_ASSET_TYPE`.
   Tests: `test_asset_type_registry`.
3. `cooked_blob.h`: layout, write/parse, alignment, hash validation. Tests: `test_cooked_blob`.
4. `asset_source.h` + `memory_asset_source`; `asset_slot_table`, `asset_ref.h`. Tests:
   `test_asset_ref`, `test_asset_handle_lifetime`.
5. `asset_manager` core: bind, load, `load_pipeline` (dispatch, completions, finalise budget,
   dependency gating, cycle check, publish, retirement), `collect`, `flush`, `load_blocking`,
   events, fallbacks, stats, `shutdown`; `binary_asset`. Tests: `test_asset_manager_load`,
   `test_binary_asset`, `bench_asset_ref_get`, `bench_asset_load`.
6. `asset_meta.h`. Tests: `test_asset_meta`.
7. `asset_importer.h`, `importer_registry`, `import_context`. Tests: `test_asset_importer`.
8. `asset_cache.h`. Tests: `test_asset_cache`.
9. `asset_database.h` (mounts, scan, duplicate policy, hashing on jobs, CSR graphs, cycle detection,
   side files, import, snapshot, create/move/delete) + `cache_asset_source`. Tests:
   `test_asset_database`, `test_import_cache`.
10. `file_watcher.h`, `hot_reload.h`. Tests: `test_file_watcher`, `test_hot_reload`.
11. `asset_pack.h`, `pack_asset_source`, `composite_asset_source`. Tests: `test_asset_pack`,
    `test_asset_source` (contract suite over all sources).
12. `asset_cooker.h`. Tests: `test_asset_cooker`, `test_export_roundtrip` (this module's own, in `tests/assets/`: a
    cooked pack loads like the editor cache).
13. `assets.h`, `engine/src/assets/README.md`, CMake registration, CI green on all three platforms
    with ASan/UBSan.

Steps 1-5 are the runtime-critical core and unblock wave 3; 6-12 are editor/dev tooling and proceed
in parallel after step 5 (6-8 independent; 9 needs 6-8; 10 needs 9; 11 needs 3-4; 12 needs 9, 11).

---

## 10. Tests (`tests/assets/`, target `conjure_assets_tests`)

| File | Cases |
|---|---|
| `test_asset_types.cpp` | `make_asset_type_id` constexpr, stable, distinct per name; flag operators; terminal states; the traits of a declared type |
| `test_assets_error.cpp` | every code has a stable name; `core::make_error` carries category, code, and message |
| `test_asset_type_registry.cpp` | register/find/`find_loader`; duplicate id fails; unregister refused while a slot is loaded; `MAX_ASSET_TYPES` overflow fails; `CONJURE_DECLARE_ASSET_TYPE` traits id matches the desc; `find_loader_and_version` reads the pair together; the hooks may look types up while the registry changes; lookups on workers while the main thread registers and removes types (F025); `is_in_use` asks the hook, `onUnregistering` runs before the description goes and a refused removal calls neither hook (A9-1) (amended 2026-12-11) |
| `test_asset_manager.cpp` | slots, binding, fallbacks, pins, events, frames and shutdown of the manager; unregistering a type frees its retired payloads at once while another type's wait `RETIRE_FRAMES` (A9-1) (amended 2026-12-11); re-typing in place (A9-2, amended 2026-12-22, #83): a re-import that switches a held slot's type and retires the old payload with its own type, a re-typed slot leaving the finalise list and rejoining once in priority and FIFO order, a change between queue and read retrying the confirmed type, a provisional bind never redirecting an untyped worker's output, a re-type during a reload discarding stale work while one reader of each type checks payload contents across 65,536 switches, a pending type staying registered until a cancellation or shutdown drains, an untyped job protecting its decoder across a source change, both `load_blocking` cycle cases (a reload keeping its payload, a first load leaving the sibling queued to load with the parent's fallback), unloaded and failed slots refreshing their type on request, a repeated watcher change deferred while the new type is pending, `reload` learning an untyped asset after its first lookup missed |
| `test_cooked_blob.cpp` | write/parse round trip; payload 16-byte aligned; bad magic, format version, payload hash, truncated file rejected; dependency list order |
| `test_asset_ref.cpp` | `sizeof == 24` and trivially copyable; default unbound; `get()` nullptr before load; bound ref reads payload after publish; `version()` increments on publish and unload; equality by id; uuid string round trip |
| `test_asset_handle_lifetime.cpp` | copy/move adjust `mStrongRefs` exactly; destructor releases; `ref<T>()` type mismatch yields unbound; handle outliving manager asserts (debug death test) |
| `test_asset_manager_load.cpp` | async load reaches LOADED through `update()`; budget stops finalisation mid-queue; idempotent re-request; `load_blocking` succeeds / times out / refused in frame / runs a load queued behind busy workers (regression, code sweep F584); unknown uuid -> `NOT_FOUND`; corrupt blob -> FAILED; fallback served; type mismatch; priorities respected; dependencies finalise before dependents; failed dependency does not fail dependent; cycle -> `CYCLIC_DEPENDENCY`; `load_batch` progress/complete; `collect()` unloads only zero-ref unpinned and releases dependency handles; retired payload destroyed after exactly `RETIRE_FRAMES`; events fire once each on the main thread; `flush()`; `shutdown()` with in-flight jobs; a blob cooked with another type version fails with `TYPE_VERSION_MISMATCH` and `load_cpu` never runs for it (F185); types registered and unregistered while loads are in flight (F025) (amended 2026-12-11); budgeted finalisation keeps priority and FIFO as new work arrives, waiting on a shared dependency allocates nothing per update, and a cycle failed by a blocking load leaves no stale finalise entry (F307) (amended 2026-12-22); a same-type refresh while queued (read once), while waiting to finalise and during a job (one more read after success or failure, requests coalesced, finished inline by `load_blocking` with a dependency's, `collect()` waiting for it), a cycle through stale stages restarting them without a failure, a real cycle failing each member once across a refresh, cancellation and re-typing superseding a remembered refresh (#347, amended 2026-12-22) |
| `test_binary_asset.cpp` | importer/loader round trip; empty file; 64 MiB file |
| `test_asset_meta.cpp` | round trip; missing optional fields; corrupt JSON -> error, file untouched; unknown keys preserved; sub-assets sorted on write; `canonical_settings_hash` key-order independent |
| `test_asset_importer.cpp` | register; extension lookup case-insensitive; the longest suffix wins in `find_for_path`; duplicate id fails; unregister refused in flight; an importer that describes nothing offers no settings or facts, and a queued fact reader expires with its importer; side files, watched paths, and sub-asset ids of an `import_context` |
| `test_asset_cache.cpp` | write/read round trip; `is_valid` fails on each of source hash, settings hash, importer version, type version, format version; truncated; flipped payload byte; `remove_temporaries`; `clear()`; a staged blob committed, discarded, and kept after a failed commit; a failed staged write leaves nothing (A9-5) (amended 2026-12-23) |
| `test_asset_database.cpp` | scan creates metas and uuids; rescan stable; path and sub-path lookup; duplicate uuid policy; moved file keeps uuid; removed -> `MISSING_SOURCE`; uuid change in meta refused; CSR deps/dependents; `collect_dependents` order and dedup; `dependency_closure`; cycle detection; side-file owners; snapshot save/load equals in-memory; lookups during scan are TSan-clean; an edit opens the cached files of its own source only and a changed registration checks every source (F301); who keeps a sub-asset uuid: a copy named `robot - Copy.ta`, a restored meta, an owner moved while closed, a source that comes back, a read-only mount, a fresh clone, an unreadable meta, the same entry twice (A9-4); cache files under a mount root are never sources; the snapshot hold (amended 2026-12-23); a folder move keeps the cooked family and an interrupted permanent removal is finished at the next start; linked plugins; an unknown setting warns and the messages of the last import follow the source (amended 2026-12-26). `relocate_sources` is covered through `asset.move` in `tests/editor/test_asset_move.cpp` |
| `test_deferred_imports.cpp` | the list a start puts off (3.6): batches and their limits, order, what takes a source off the list, the closure, saves on the way, closing early (added 2026-12-24, code sweep F732) |
| `test_import_cache.cpp` | stale on source / settings / importer version / type version / platform change; unchanged input imports nothing; failed import keeps previous blob and flags record; `sub_asset_id` stable across two imports; parallel import of 1,000 sources equals serial byte for byte; a copied meta refused with `DUPLICATE_UUID` and never written over the owner; each failed write of an import (first, second, a rename) leaves every previous file or says how many were replaced (A9-4, A9-5) (amended 2026-12-23) |
| `test_file_watcher.cpp` | baseline emits nothing; add/modify/remove detected via `scan_now()`; a file written in two steps is reported once, after it is stable; nested directories; unreadable directory returns error; a main-thread wait leaves the stat pass to the workers (F134) (amended 2026-12-11) |
| `test_hot_reload.cpp` | texture -> material -> consumer fixture: modify leaf -> leaf RELOADED with version+1 and new pointer, material (flagged) reloaded once after the leaf, consumer (unflagged) untouched but sees new version; settings change in meta -> reimport; side-file change reloads owner; removal keeps payload; failed reload keeps old payload and fires RELOAD_FAILED; `a -> b -> c` each reloaded exactly once in order; `CACHE_MISS` self-heals; a restored source retries its missing owner and surviving sub-assets exactly once with unchanged hashes, and a dropped sub-asset stays failed (A9-3) (amended 2026-12-22); one frame with several changes writes the snapshot once; the cache files of a mount whose root holds the cache are never imported (amended 2026-12-23) |
| `test_asset_source.cpp` | contract suite over memory, cache, pack and composite sources (`contains`, `type_of`, `find_by_path`, `read`); composite resolves in order; `swap_source` while loaded |
| `test_asset_pack.cpp` | writer/reader round trip; TOC sorted; binary search hit/miss; identical payloads stored once; corrupt header, bad content hash, truncated blob rejected at `open()`; name table lookup; writing twice is byte-identical; non-zero header flags or padding are `PACK_CORRUPT`; a pack with one stale entry still loads every other entry (F185) (amended 2026-12-11); a build requests about one copy of its payloads and is byte-identical to the reference layout (F611); an open keeps the tables and none of the payloads, finds a damaged byte in any piece, and `find_by_name` answers as a search in uuid order does; names that overlap are `PACK_CORRUPT` (F315, F733) (amended 2026-12-23) |
| `test_asset_cooker.cpp` | closure from roots excludes unreferenced assets; `mAlwaysInclude` and `mIncludeAll`; `EXCLUDE_FROM_PACK` honoured; stale blobs imported during cook; one failing asset -> error and no files written; `mIncludeAll` skips unnamed `NO_IMPORTER` / `MISSING_SOURCE` records with a warning and still fails on named or depended-on ones; manifest matches TOC; two cooks byte-identical |

Integration (`tests/integration/`): `test_assets_renderer_headless.cpp` (wave 3: PNG -> texture
through the null RHI; glTF -> model/mesh/material/texture sub-assets with external and embedded
images; texture reload propagates to material version), `test_assets_scene.cpp` (scene load acquires
handles, unload + `collect()` releases the whole tree). The engine-level export round trip,
`tests/downloaded/test_export_roundtrip.cpp` (`08_testing.md` 6.1), exports the staged `samples/feature_test` and
checks that the startup scene, the sub-scene that a script field names and `assets.always_include` lists, and the
prefabs of the spawners were cooked.
Re-typing in place is also covered outside this module (amended 2026-12-22, #83):
`tests/bindings/test_asset_bindings.cpp` (a script's hold checks the new type after an in-place re-import, and a script
loads the new type after the watcher re-types an unloaded slot) and `tests/editor/test_commands_asset_prefab.cpp`
(`asset.import` with `overwrite`, its undo and its redo refresh a loaded glTF with exact version steps, then an importer
switch re-types the model in place and undo gives back the model and its mesh). Benchmarks (`tests/benchmarks/`):
`bench_asset_ref_get.cpp` (10k `get()` < 20 us), `bench_asset_load.cpp` (1,000 blobs through jobs, < 250 ms main-thread
time), `bench_pack_lookup.cpp`.

---

## 11. Out of scope / future

- Native OS file watchers (ReadDirectoryChangesW, inotify, FSEvents) behind `file_watcher`, for
  projects above ~50k files.
- Zero-copy payload aliasing and memory-mapped packs; LRU eviction (today `collect()` is explicit).
- Stripping import/database/cooker sources from Distribution builds.
- Streaming loads (mips, audio); multiple packs per export (DLC); shared cache across machines.
- Editor UI for "regenerate uuid" / "repair meta" (area D defines the commands; this module exposes
  the functions).
