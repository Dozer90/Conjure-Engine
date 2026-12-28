[Engine](../../../engine.md) → [Assets](../../assets.md) → [Assets](index.md)

# Referencing and loading assets
<!-- doc-template:guide -->

|---|---|
| Name | Referencing and loading assets |
| Module | Assets |
| `#include` | `conjure/assets/asset_manager.h`, `conjure/assets/asset_ref.h`, `conjure/assets/asset_slot.h`, `conjure/assets/asset_type_registry.h`, `conjure/assets/asset_types.h` |
| Overview | [Assets](../../assets.md) |

<!-- doc-content:purpose:start -->
How to refer to an asset from your data, keep it loaded while you use it and read it every frame. Headers:
`conjure/assets/asset_ref.h` (`asset_ref<T>`, `asset_handle`), `conjure/assets/asset_manager.h`
(`asset_manager`, batches, events), `conjure/assets/asset_slot.h` (what a reference points at),
`conjure/assets/asset_type_registry.h` (the loader and version of each type) and `conjure/assets/asset_types.h`
(ids, states, priorities, flags). Everything is in `namespace conjure::assets`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

A component holds an `asset_ref`; a system holds the `asset_handle` that keeps the payload resident. Copied
from the pattern in `tests/assets/test_binary_asset.cpp`.

```cpp
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/binary_asset.h"

using namespace conjure;
using namespace conjure::assets;

struct loot_table_component {
    asset_ref<binary_asset> table = {};      // 24 bytes, trivially copyable: lives in the ECS chunk
};

class loot_system {
    private:
        asset_handle mTable = {};            // owning: keeps the payload resident across collect()
        usize mBytesSeen = 0;

    public:
        void start(asset_manager &manager, loot_table_component &component, const asset_id &tableId) {
            component.table = manager.bind<binary_asset>(tableId);   // binds, never loads
            mTable = manager.load(tableId);                            // UNLOADED -> QUEUED
        }

        void update(const loot_table_component &component) {
            const binary_asset *table = component.table.get();         // lock-free, any thread
            if (table == nullptr) {
                return;                                                // still loading, or failed
            }
            mBytesSeen = table->bytes.size();
        }
};
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Store a reference to an asset in a component | `asset_ref<T>` by value; it serialises as the uuid |
| Make a reference usable (point it at the manager's slot) | `manager.bind<T>(id)` |
| Read the asset | `ref.get()`: `T *`, or `nullptr` until it is loaded |
| Read it, or a placeholder while it is not ready | `manager.get_or_fallback(ref)` |
| Start loading and keep the asset resident | `asset_handle handle = manager.load(id)` |
| Load several things and wait for all of them | `manager.load_batch(ids)`, then `batch.is_complete()` |
| Load now, on the main thread, accepting a hitch | `manager.load_blocking(id)` |
| Know whether something changed since you last looked | compare `ref.version()` with the value you cached |
| Unload what nobody holds any more | `manager.collect()` |
| Be told when assets load, fail or reload | `manager.subscribe(callback)` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Two kinds of reference

`asset_ref<T>` is **non-owning**: a uuid plus a pointer to the asset's slot, 24 bytes, trivially copyable, no
reference count. Components store it by value and the engine copies, clones and serialises them by the thousand.
It never keeps anything loaded.

`asset_handle` is **owning**: every live handle is one strong reference on the slot, and `collect()` never
unloads a slot with a strong reference. It is type-erased, so scene managers and batches can hold handles of any
type; `handle.ref<T>()` and `handle.get<T>()` give typed access and log an ERROR once if `T` is the wrong type.

> [!TIP]
> Put `asset_ref<T>` in components and `asset_handle` in the system that decides residency (the scene manager
> holds a handle for everything a scene uses). If a payload disappears under a component, nobody owned it.

> [!WARNING]
> A `T *` from `get()` is valid until the end of the **next** frame. Publishing a new payload (first load or
> reload) retires the old one for `RETIRE_FRAMES` (2) frames, then destroys it. Work that spans frames holds the
> `asset_ref` and calls `get()` again; caches keyed by `(id, version)` compare `ref.version()`.
>
> One case does not wait: unregistering the asset's type (its module unloading). `unregister_type()` refuses while
> any asset of the type is loaded or in flight, and otherwise frees the type's retired payloads at once, because
> the code that destroys them belongs to the module, which may close its binary right after.

### `asset_ref<T>`

| Signature (short) | Purpose |
|---|---|
| `asset_ref()` / `explicit asset_ref(const asset_id &)` | unbound: carries the uuid, `get()` is `nullptr` |
| `asset_ref(const asset_id &, const asset_slot *)` | bound (what `bind<T>()` returns) |
| `const asset_id &id()` / `bool is_bound()` / `const asset_slot *slot()` | identity |
| `T *get()` | the published payload while it is a `T` (also while a same-type reload runs), else `nullptr`; lock-free: it reads the object, checks the slot's type and reads the object again |
| `asset_state state()` | `UNLOADED` when unbound |
| `u32 version()` | changes on every publish and unload; 0 when unbound |
| `operator==` | by uuid, bound or not |

A reflected `asset_ref<T>` field writes its uuid as a string and reads back **unbound**; the scene module binds
every such field after load with `asset_manager::bind_slot()`. You never bind component fields by hand after
deserialisation. Binding loads nothing: a scene's load holds what its file names, and what is added later is yours to
load. In the editor an edit's assets are loaded for you ([What an edit brings into the
scene](../../../editor/editor.md#what-an-edit-brings-into-the-scene)), while what a script adds stays unloaded until the
script loads it, as in an exported game. See C++ guide: [Reflection](../../core/guides/reflection.md).

### `asset_handle`

| Signature (short) | Purpose |
|---|---|
| `asset_handle()` / `explicit asset_handle(asset_slot *)` | unbound, or one strong reference on a slot |
| copy, move, destroy (`noexcept`) | adjust the strong count atomically; usable on any thread |
| `asset_id id()` / `asset_type_id type()` / `bool is_bound()` / `asset_slot *slot()` | identity |
| `asset_state state()` / `bool is_terminal()` / `u32 version()` | `is_terminal()` is true for LOADED, FAILED and unbound |
| `asset_ref<T> ref()` / `T *get()` | typed access; a type mismatch yields an unbound ref and logs once per (uuid, type) until an `asset_manager` is destroyed (the record is process-wide) |
| `void reset()` | release the reference |

## The manager

`asset_manager` owns every slot and payload and runs the load pipeline. Construct it once with an
`asset_manager_desc`: a `core::jobs::job_system *` (required; 0 workers runs loads inline, which tests use), the
primary `asset_source` (a cache in the editor, a pack at runtime), `maxJobsInFlight` (8), the per-`update()`
`finaliseBudgetSeconds` (0.002) and `blockingTimeoutSeconds` (30). Register asset types through `manager.types()` before
loading. The engine ticks it for you: `begin_frame()`, `update()` and `end_frame()` once per frame.

```cpp
#include "conjure/assets/asset_manager.h"

using namespace conjure;
using namespace conjure::assets;

void tick(asset_manager &manager, u64 frameIndex) {
    manager.begin_frame(frameIndex);
    manager.update();      // dispatch queued loads, finalise under the budget, retire payloads, fire events
    // ... systems run here; pointers from get() stay valid until the end of the next frame ...
    manager.end_frame();
}
```

> [!WARNING]
> Every call that changes the manager (`bind`, `load`, `reload`, `collect`, `update`, `subscribe`,...) is main-thread
> only. Safe from any thread: `asset_ref` copy, `get()`, `state()`, `version()` and `asset_handle` copy, move and
> destroy. A loader's `finalise()` runs on the main thread inside `update()` or `load_blocking()` and must not call
> `reload()`, `cancel_load()` or `load_blocking()`: each can change the list of stages the manager is finalising.

### The type registry

`manager.types()` is the manager's `asset_type_registry` (`conjure/assets/asset_type_registry.h`): one
`asset_type_desc` per type, holding its loader and its `version`. Declaring and registering a type is covered in
[Database, importers and hot reload](database-and-import.md#registering); this is what loading relies on.

| Signature (short) | Purpose | Thread |
|---|---|---|
| `result<void> register_type(asset_type_desc)` | add a type | main |
| `result<void> unregister_type(asset_type_id)` | remove a type: `TYPE_UNKNOWN` when it is not registered, `INVALID_STATE` while any asset of it is loaded or in flight | main |
| `bool is_in_use(asset_type_id)` | whether `unregister_type()` would refuse with `INVALID_STATE` | main |
| `const asset_type_desc *find(asset_type_id)` / `find(std::string_view name)` / `const asset_loader *find_loader(asset_type_id)` / `usize size()` | lookups | any |
| `asset_loader_lookup find_loader_and_version(asset_type_id)` | the loader and the type's version from one lookup | any |
| `std::span<const asset_type_desc *const> types()` | every registered type, in registration order | main |

A first load asked for before any source knew its uuid (a pack or a cache entry added later) has no type until its blob
header names one, and the header is read by the job that runs the loader. While that job runs, `is_in_use()` asks the
sources for the type again. When one knows it, that type is in use, and so is the type the job has already started
decoding, until the job has drained, in case the source changed during the read. When none can tell (the blob was
removed meanwhile), the load counts as a use of every type, because the loader it runs may be the one being removed, so
`unregister_type()` refuses for every type until the job has drained. From then on only the asset's real type is in use.
Any running job also keeps in use the type it was scheduled with, and a type waiting for that job to end, whatever type
the slot shows meanwhile.

`asset_loader_lookup` is `{ const asset_loader *loader; u32 version; }`, with `loader` null and `version` 0 for a
type that is not registered. A load needs both: the loader decodes the blob, and the version says which blobs it
can decode. Every load compares the blob header's `typeVersion` with that version and fails the asset with
`TYPE_VERSION_MISMATCH`, before the loader sees it, when they differ (see
[Fallbacks, errors and queries](#fallbacks-errors-and-queries)). Because both come from one call under one lock,
a type re-registered on the main thread while the load runs cannot pair one version's loader with another
version's number.

> [!WARNING]
> The lookups are safe from any thread at any time, also while the main thread registers or unregisters a type:
> load jobs call them on workers. The registry's tables sit behind a shared mutex, which the lookups take shared and
> `register_type()` and `unregister_type()` take exclusively. `types()` is main-thread only, because no lock can
> cover a span once it has been returned. A pointer from `find()` stays valid until that type is unregistered;
> unregistering one type never moves another type's description.

### The load state machine

```
UNLOADED --load()--> QUEUED --dispatch--> LOADING --completion--> FINALISING --finalise--> LOADED
                                                                        |                     |
                                                                      error                 reload()
                                                                        v                     v
                                                                     FAILED            RELOADING --ok or error--> LOADED
```

| From | Call | To |
|---|---|---|
| `UNLOADED` | `load(id, priority)` | `QUEUED`, under the type the source names now (see [Changing an asset's type](#changing-an-assets-type) for the one exception); the handle is returned at once |
| `QUEUED` | `load(id, HIGH)` again | stays queued, moves up to the higher priority |
| `LOADED`, `FAILED` | `load(id)` | nothing changes; you still get a handle |
| `FAILED` | `retry_failed(id)` | `QUEUED`, under the type the source names now (see [Changing an asset's type](#changing-an-assets-type) for the one exception) |
| `LOADED` | `reload(id)` | `RELOADING`; the old payload stays published until the new one is ready |
| `QUEUED`, not started yet | `reload(id)` | nothing changes: the load reads the newest data when it starts |
| `FINALISING` (decoded, not yet finalised) | `reload(id)` | `QUEUED`; the decoded data is dropped and read again (a reload waiting to finalise stays `RELOADING`) |
| `LOADING`, or `RELOADING` while its job runs, the type already known | `reload(id)` | nothing changes yet; when that attempt ends, published or failed, the asset is read once more, however many times `reload()` was called meanwhile |
| `UNLOADED`, `FAILED` | `reload(id)`, the type unchanged | nothing changes; `load()` or `retry_failed()` it |
| any state | `reload(id)` after the importer changed the type | a published payload is withdrawn (event `UNLOADED`); `QUEUED` under the new type once a running job ends, or still `UNLOADED` if it was; a provisional bind keeps its type ([Changing an asset's type](#changing-an-assets-type)) |
| `RELOADING` | failure | back to `LOADED` with the old payload, or `RELOADING` again at once when `reload()` was called during the attempt; event `RELOAD_FAILED` |
| `LOADED`, zero handles, not pinned | `collect()` | `UNLOADED`; event `UNLOADED` |
| `QUEUED`, or `FINALISING` waiting for its dependencies, with no handle | `cancel_load(id)` | `UNLOADED` at once; no event |
| `LOADING`, with no handle | `cancel_load(id)` | stays `LOADING` until the manager drains the job, which then ends `UNLOADED` with its result dropped |

`LOADED` and `FAILED` are **terminal** (`is_terminal()`). A dependent is finalised only once every dependency it lists
is terminal, and dependencies are loaded for you: loading a model loads its materials and textures, in that order, and
the model's slot holds handles to them until it is unloaded. A failed dependency does not fail the dependent; the
dependent reads the type's fallback through its ref and a WARN is logged once. Assets that depend on each other in a
cycle each fail once with `CYCLIC_DEPENDENCY`. Only the dependencies in the newest data count: an asset that read an
older version before `reload()` was called is read again first, so a cycle that the newer data no longer has fails
nothing.

### Changing an asset's type

Importing an asset again with another importer ("import as", such as a glTF imported as collision geometry
instead of a model) keeps its uuid, and the manager keeps its slot: the handles that own it and a pin survive, while
the type behind the uuid changes.

- Reads are typed. `asset_ref<T>::get()` returns `nullptr` while the slot holds something other than a `T`, so a
  reference that expects the old type reads `nullptr` (`get_or_fallback()` gives the fallback of `T`) and works
  again if the asset is switched back. `handle.ref<T>()` and `handle.get<T>()` of the old type log a type mismatch
  once. Bind a reference of the new type to read the asset.
- A published payload is withdrawn before the type changes: event `UNLOADED` with the old type, and a new
  `version()`. It is retired like a replaced payload, so a pointer from `get()` stays valid until the end of the next
  frame. A slot with nothing published changes type with no event and keeps its `version()`.
- A slot that was loaded, queued or loading loads again under the new type without a new request and ends `LOADED`
  (event `LOADED`, not `RELOADED`) or `FAILED`. A load in flight is dropped once its job ends. A slot nobody had
  loaded only takes the new type: `load()` it as the new type.
- The manager reads the type from the source on `reload()` in every state, on `retry_failed()` and on `load()` or
  `load_blocking()` of an `UNLOADED` slot. The hot reload controller asks for every changed asset, and the editor's
  import, reimport and restore commands reload the asset and its changed sub-assets.
- One exception: a `bind<T>()` made before any source knew the uuid fixes `T` until the first blob loads or a source
  names `T`. A blob of another type fails with `TYPE_MISMATCH`, and `load()`, `reload()` and `retry_failed()` do not
  re-type the slot.

A re-import that keeps the type is an ordinary reload: a loaded asset gets `RELOADING`, its old payload stays published
until the new one is ready, and a failure keeps it. A change made while the asset is still loading is not lost either
once the asset's type is known, whatever stage the load is in (the table above): `reload()` during a job is remembered,
any number of calls during one job cost one more read, and that read starts as soon as the attempt ends, also when the
attempt failed. So after several quick edits the asset ends on the last one, or, if that version fails to load, keeps
the last payload that loaded.

### Loading several assets

```cpp
#include "conjure/assets/asset_manager.h"

#include <span>

using namespace conjure;
using namespace conjure::assets;

class scene_activation {
    private:
        asset_load_batch mBatch = {};

    public:
        void begin(asset_manager &manager, std::span<const asset_id> sceneAssets) {
            mBatch = manager.load_batch(sceneAssets, asset_load_priority::HIGH);
        }

        [[nodiscard]] bool ready() const noexcept {
            return mBatch.is_complete();           // every handle LOADED, RELOADING or FAILED; progress() is 0..1
        }

        [[nodiscard]] usize failures() const noexcept {
            return mBatch.size() - mBatch.loaded_count();
        }
};
```

`asset_load_batch` holds the handles (`handles()`, `size()`), so the assets stay resident for as long as the
batch lives; assign a fresh `asset_load_batch()` to release them. A member that hot-reloads keeps its previous
payload published, so a complete batch stays complete (and `loaded_count()` counts it) while it is `RELOADING`.

> [!TIP]
> Use `HIGH` for what the player sees next and `LOW` for prefetching. Within a level loads are first in, first
> out, and `flush()` runs `update()` until everything queued is terminal (tools and tests, never in a frame).

### Loading now

`load_blocking(id)` runs the whole pipeline inline on the main thread, dependencies first, and returns the `LOADED`
handle or the error (the slot is then `FAILED`, or still `LOADED` with its old payload when a reload failed). When a
load job already owns the slot (or one of its dependencies), a job still queued runs on the calling thread, as an inline
load would, and only a job that a worker has already started is waited for, asleep, until the call's deadline. That
deadline, `blockingTimeoutSeconds` after the call began, is one for the asset and all its dependencies, and the call
fails with `TIMEOUT` in two cases: a worker is still running a load at the deadline, or the deadline has already passed
when the call reaches a slot whose job is unfinished (at once with a timeout of 0, or because earlier loads of the same
call used the time up), and that job is then neither run nor waited for. The slot stays in the normal pipeline, which
finishes it on a later `update()`. A load that runs on the calling thread is never cut short, so the call can end past
its deadline. Inside a frame it is allowed but logs one WARN per frame: it is a hitch, not a hazard. Outside a frame it
logs nothing. When `reload()` was called for the asset, or for one of its dependencies, while it loaded, `load_blocking`
reads it again inline before it returns, under the same deadline, so a handle it returns has the newest data. If that
second read fails, it returns the error, and a payload that was already published stays. Other queued work is left to
`update()`.

The second argument, a `blocking_load_warning`, says in whose words that WARN is written:

| `blocking_load_warning` | Inside a frame |
|---|---|
| `WARN_INSIDE_FRAME` (the default) | `load_blocking(<id>) inside frame <n> is a hitch; prefer load() or load_batch()`: for native game code |
| `WARN_INSIDE_FRAME_SCRIPT` | `AssetRef.LoadBlocking() of <id> inside frame <n> is a hitch; prefer AssetRef.Load() and check IsLoaded on a later frame`: the bindings pass it for a C# script's `AssetRef<T>.LoadBlocking()`, since a script's author never sees the C++ API |
| `EXPECTED` | no WARN: for a caller whose contract is to finish inside the call, such as the editor's prefab commands or the engine starting the game UI; the load still blocks the frame |

The two WARN kinds share one flag per frame, so a frame logs one hitch WARN whoever the caller is, and an `EXPECTED`
call does not use it up.

### Hooks before and after a read

A tool can stand in front of the source. `set_load_hook(hook)` sets a function that gets the ids of every `load()`,
`load_batch()`, and `load_blocking()`, and the dependencies of each asset just read, before the source is asked for
them. The engine uses it while [imports are deferred](database-and-import.md#deferred-imports), so that a load imports
its asset first and never finds it missing. `set_cache_repair_hook(hook)` sets one that runs when a read fails with
`CACHE_CORRUPT`; where hot reload is off, the engine passes the id to `asset_database::request_cache_repair()`.

Both hooks run on the main thread, must not call the manager, and end with an empty function or with `shutdown()`. What
they capture has to outlive them. The load hook also hears of assets that are loaded already, so it has to be quick when
there is nothing to do.

### Fallbacks, errors and queries

| Signature (short) | Purpose |
|---|---|
| `T *fallback<T>()` | the type's placeholder (a 1x1 white texture, the magenta material, a silent clip), created once and pinned; `nullptr` while the type is unregistered or if it has none |
| `T *get_or_fallback(const asset_ref<T> &)` | `ref.get()`, or the fallback of `T` while nothing of that type is published |
| `const core::error *last_error(id)` | why a slot is FAILED (or why its last reload failed, until `collect()` unloads it); valid until the slot changes state |
| `asset_state state_of(id)` | `UNLOADED` for unknown uuids |
| `std::vector<asset_id> failed_ids(assets_error)` | every FAILED slot with that code; main thread |
| `std::optional<asset_id> find(std::string_view assetPath)` | `"mount://path#sub"` to uuid through the sources |
| `std::optional<asset_type_id> type_of(id)` | the type the slot records, or the one the first source that has the asset names; never binds |
| `const asset_slot *find_slot(id)` | the slot, or `nullptr` until something binds the uuid; makes none |
| `asset_manager_stats stats()` | `slots`, `loaded`, `pending`, `failed`, `retired`, `jobsInFlight`, `bytesResident` (of the published payloads), `frameIndex` |

An unknown uuid ends `FAILED` with `NOT_FOUND` and one ERROR log per uuid; a corrupt blob, a missing loader or a
loader failure end `FAILED` with `CACHE_CORRUPT`, `NO_LOADER`, `LOAD_FAILED` or `FINALISE_FAILED` and a WARN.
A blob cooked with another version of its type than the registered one ends `FAILED` with
`TYPE_VERSION_MISMATCH` and a WARN, without reaching the loader; `load_blocking()` returns the same error. Only
that asset fails, so a pack cooked before a type's version changed still loads its other entries (C++ guide:
[Cooking, caches and packs](cooking-and-packs.md#packs)). `get()` returns `nullptr` in every failed case, so a
frame never crashes because a file is bad.

### Events

Events are delivered on the main thread at the end of `update()`, in order, once each. `unsubscribe()` takes
effect at once, even from inside a callback: a removed subscriber receives none of the remaining events; a
subscriber added during delivery starts with the next `update()`.

```cpp
#include "conjure/assets/asset_manager.h"

#include <vector>

using namespace conjure;
using namespace conjure::assets;

class asset_watch {
    private:
        asset_subscription mSubscription = {};
        std::vector<asset_id> mFailed = {};

    public:
        void attach(asset_manager &manager) {
            mSubscription = manager.subscribe([this](const asset_event &event) {
                if (event.kind == asset_event_kind::FAILED && event.error != nullptr) {
                    mFailed.push_back(event.id);           // event.error is valid during the callback only
                }
            });
        }

        void detach(asset_manager &manager) {
            manager.unsubscribe(mSubscription);
        }
};
```

| `asset_event_kind` | When |
|---|---|
| `LOADED` | first publish of a payload, also the first after a change of type |
| `RELOADED` | a reload published a new payload; `event.version` is the new version |
| `RELOAD_FAILED` | a reload failed; the old payload is still published; `event.error` set |
| `FAILED` | a load ended FAILED; `event.error` set |
| `UNLOADED` | `collect()` dropped the payload, or a change of type withdrew it (`event.type` is the old type); fires on the following `update()` |

An event reports how one attempt ended, not the asset's state now. When `reload()` was called during that attempt, the
next read is queued before the event arrives: `LOADED`, `RELOADED` and `RELOAD_FAILED` can come with the asset
`RELOADING`, and `FAILED` with it `QUEUED` or `LOADING`. If `load_blocking()` finished that read, the asset can already
be `LOADED` or `FAILED` again. Ask `state_of(id)` for the state now.

### Unloading and shutdown

Nothing unloads by itself. `collect()` unloads every `LOADED` slot with zero handles that is not pinned,
releases the handles it held on its dependencies and repeats until nothing changes; it returns how many it
unloaded. The engine calls it after a scene is unloaded. `pin(id, true)` protects a slot (engine built-ins and
fallbacks are pinned). `shutdown()` refuses new work (`load()` then ends `FAILED` with `SHUTTING_DOWN`), waits for
jobs in flight and returns queued slots to `UNLOADED`.

`collect()` frees payloads, not slots. A slot lives until the manager is destroyed, so a bound `asset_ref` stays valid:
it reads `nullptr` until something loads the asset again. An `asset_ref` holds nothing, so a component alone does not
keep its asset loaded. To keep such assets through one `collect()`, take a handle for the time of the call:
`make_handle(id)` for each id whose `state_of(id)` is `LOADED`, which starts no load. The editor's
`asset.unload_unused` command protects the assets of the open scene ([The AI control
protocol](../../../editor/editor/guides/ai-protocol.md#importing-and-editing-assets)).

`cancel_load(id)` gives up a first load that nothing waits for any more, for code about to discard the asset (the
editor removing a prefab file it has just written): the load then neither publishes the asset nor reports its
source missing, and no event fires. A `QUEUED` slot, or one in `FINALISING` waiting for its dependencies, returns to
`UNLOADED` at once. A `LOADING` slot stays `LOADING` until the manager next drains its job (`update()`, `flush()`,
`shutdown()`, or a `load_blocking()` that waits for a job); the result is then dropped unread, unless `load()`,
`load_batch()` or `load_blocking()` asked for the asset again in between, which keeps it. Dependencies already queued
load on, and `collect()` unloads them once nothing holds them. It returns `false` and changes nothing while any
`asset_handle` on the slot exists (yours or a dependent's), for a pinned slot, for a slot not in a first load
(`UNLOADED`, `LOADED`, `RELOADING`, `FAILED`), for an unknown or null uuid, and after `shutdown()`. Main thread.

> [!CAUTION]
> Destroy every `asset_handle` before the `asset_manager`. The destructor asserts (and logs in Distribution)
> when a strong reference is still alive, and a handle that outlives the manager points at freed memory.

### A module's component values

A scene or prefab payload holds decoded component values, and a value of a component that is not trivially
copyable carries code of the module that registered it. Before that module's binary closes, on every unload and
reload, the engine calls `release_component_values(componentIds, reason)` with the module's non-trivial component
ids: the values of `ecs::component_id`, passed as `u16` so that the assets module does not depend on the ECS; only
the loaders read them. On the main thread, the manager:

1. drains the load jobs that have finished, so their outputs are in their slots;
2. asks each type's loader to destroy those values (`asset_loader::release_component_values`, C++ guide:
   [Database, importers and hot reload](database-and-import.md#loaders-and-payloads)) in every published, retired
   and fallback payload and in every `load_cpu` output waiting for finalise, with the module's binary still mapped;
3. drops each output waiting for finalise that held some and runs its stage again from the blob: a first load goes
   back to `QUEUED`, a reload stays `RELOADING`;
4. returns how many assets held such values: 0 for an empty list, and after `shutdown()`.

What happens next depends on the `component_release_reason`:

| Reason | When the engine passes it | A `LOADED` asset that held values | Log |
|---|---|---|---|
| `MODULE_CHANGE` | a module unloads or reloads while the engine runs on | reloads, and decodes again once the module request has run; until that reload publishes, its payload lacks those components | one `WARN` for each asset that held values |
| `SHUTDOWN` | the engine is closing | keeps the payload without them; nothing reloads | one `DEBUG` line counting the assets, when any held values |

Under either reason a `RELOADING` asset decodes again anyway, and a retired or fallback payload keeps the copy
without those values; the fallback is not built again. The engine makes the call while it holds the component
registry for the module request, so no load job is inside a loader's registry read scope; make it only at such a
point.

> [!WARNING]
> A pointer to a payload from `get()` stays valid across the call, but a pointer into the archive the payload held
> does not: the scene and prefab loaders replace the archive with a copy without those components. Read the payload
> again after a module request.

> [!NOTE]
> A known gap: a load job that has left its loader's registry read scope but has not yet queued its completion is
> out of reach of the drain, so its output can still hold the closing binary's values when it lands. Archives the
> manager does not hold are not reached at all (C++ guide:
> [Loading and managing modules](../../modules/guides/loading-and-managing.md#component-values-in-cached-assets)).

## The slot

`asset_slot` (`conjure/assets/asset_slot.h`) is what both reference types point at: one per uuid, created on first
`bind` or `load`, never freed before the manager shuts down, so the pointer stays valid for the manager's lifetime. It
is read-only outside the module: `object` (the published payload or `nullptr`), `version`, `state`,
`componentValuesStripped`, `strongRefs`, `type`, `id` and `index`, all atomics apart from `id` and `index`.
`componentValuesStripped` is true while the payload lacks the values of a module that changed ([A module's component
values](#a-modules-component-values)). `type` can change, but only while `object` is `nullptr`; read the two together
only on the main thread, and use `asset_ref<T>::get()` elsewhere. `bind_slot(id)` is the untyped bind the scene bind
pass uses; `make_handle(id)` binds and returns a handle without loading. A slot bound before its asset exists learns its
type later: an untyped bind (`bind_slot`, `make_handle`), `load` or `pin` of a uuid that no source can type asks the
sources again on each call, until one can.

## Ids, states and flags

`conjure/assets/asset_types.h` holds the vocabulary every other header shares.

| Name | Meaning |
|---|---|
| `asset_id` (`core::uuid`) | identity; `asset_id{}` is "no asset" and never gets a slot |
| `asset_type_id`, `make_asset_type_id("conjure.renderer.texture")` | 64-bit FNV-1a of the type name; stored in blobs and packs |
| `asset_state`, `is_terminal(state)`, `to_string(state)` | `UNLOADED`, `QUEUED`, `LOADING`, `FINALISING`, `LOADED`, `RELOADING`, `FAILED` |
| `asset_load_priority` | `LOW`, `NORMAL`, `HIGH`; FIFO within a level |
| `asset_type_flags` | `RELOAD_WITH_DEPENDENCIES`, `EXCLUDE_FROM_PACK`, `PINNED_FALLBACK`, `COOK_WHEN_REFERENCED` (a flag enumeration) |
| `RETIRE_FRAMES` (2), `MAX_ASSET_TYPES` (256), `DEFAULT_MAX_JOBS_IN_FLIGHT` (8), `DEFAULT_WATCH_INTERVAL_SECONDS` (0.5) | constants |
| `asset_type_traits<T>`, `CONJURE_DECLARE_ASSET_TYPE(type, "name")`, `declared_asset_type` | how a C++ type is tied to its asset type name; see [Database, importers and hot reload](database-and-import.md) |
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `explicit asset_manager(asset_manager_desc)` | `jobs`, `source`, `maxJobsInFlight`, `finaliseBudgetSeconds`, `blockingTimeoutSeconds` |
| `asset_type_registry &types()` | register types here before loading ([The type registry](#the-type-registry)) |
| `void add_source(unique_ptr<asset_source>)` / `void swap_source(unique_ptr<asset_source>)` | plugin packs searched after the primary; replace the primary (loaded payloads stay) |
| `asset_ref<T> bind<T>(id)` / `const asset_slot *bind_slot(id)` / `asset_handle make_handle(id)` | bind without loading |
| `asset_handle load(id, priority = NORMAL)` / `asset_load_batch load_batch(span<const asset_id>, priority)` | queue loads |
| `result<asset_handle> load_blocking(id, blocking_load_warning = WARN_INSIDE_FRAME)` | inline load, dependencies first; the warning says in whose words a load inside a frame is reported |
| `void reload(id)` / `void retry_failed(id)` / `void pin(id, bool)` / `bool is_pinned(id)` | state changes |
| `T *fallback<T>()` / `T *get_or_fallback(ref)` / `const error *last_error(id)` / `asset_state state_of(id)` | queries |
| `void begin_frame(u64)` / `void update()` / `void end_frame()` / `u32 collect()` / `void flush()` / `void shutdown()` | frame and lifetime |
| `bool cancel_load(const asset_id &)` | give up a first load nothing waits for; main thread |
| `void set_load_hook(asset_load_hook)` / `void set_cache_repair_hook(cache_repair_hook)` | run before a source is asked for assets, and after a damaged cached file was read ([Hooks before and after a read](#hooks-before-and-after-a-read)); main thread |
| `u32 release_component_values(span<const u16>, component_release_reason)` | before a module's binary closes: destroy its component values in every payload ([A module's component values](#a-modules-component-values)); main thread |
| `asset_subscription subscribe(asset_event_callback)` / `void unsubscribe(asset_subscription)` | events |
| `asset_manager_stats stats()` / `u64 frame_index()` / `bool is_shut_down()` | statistics |
| `asset_load_batch`: `is_complete()`, `progress()`, `loaded_count()`, `handles()`, `size()` | a group of handles |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Assets](index.md): how the pipeline fits together
- C++ guide: [Database, importers and hot reload](database-and-import.md): declaring your own asset type
- C++ guide: [Cooking, caches and packs](cooking-and-packs.md): where the blobs the manager reads come from
- C++ guide: [Jobs and threading](../../core/guides/jobs.md), [Reflection](../../core/guides/reflection.md), [Glossary](../../../project-reference/glossary.md)
- 🛠 Handbook: [Assets module](../../assets.md): the pipeline internals, publish and retire
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
