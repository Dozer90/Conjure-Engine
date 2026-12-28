---
kind: module
---

[Engine](../engine.md)

# Bindings
<!-- doc-template:module -->

|---|---|
| Type | Module |
| Namespace | `conjure::bindings` |
| Include Folder Path | `engine/include/conjure/bindings` |
| Source Folder Path | `engine/src/bindings` |

<!-- doc-content:purpose:start -->
`conjure::bindings` (target `conjure_bindings`, alias `conjure::bindings`) is the module that fills the
132 bindings-owned entries of the native scripting table (the groups `transform`, the hierarchy half of
`entity`, `scene`, `prefab`, `physics`, `audio`, `input`, `asset`, `diagnostics`, `modules`, `camera`, `render`,
`rendering`, `time` and `ui`, after the bindings marker line of `native_api.inl`), wraps every slot in a counting thunk
outside Distribution, routes structural requests made inside a DOD query scope into the runtime's command buffer 
and ships the C# facades and `[NativeComponent]` mirrors of `managed/Conjure.Managed`. This chapter is for
people adding an entry, a facade or a mirror.

Native API version 7 removes three unused entries. `Transform.SetParent` still uses
`transform_set_parent_ex`, and `asset_ref_get` still supplies asset state and type. An existing export keeps
working with the runtime and assemblies it shipped with. When upgrading, export again with a matching runtime,
`Conjure.Managed.dll` and `Conjure.Ui.dll`. Mixing version 6 and version 7 tables fails the scripting handshake
with `ABI_MISMATCH` before a script runs. Rebuild game scripts too. `Diagnostics.CallCount` takes a
`NativeFunction` index, and an old script can pass the index of a different function. Replace
`TransformSetParent` with `TransformSetParentEx` and either `AssetStateOf` or `AssetTypeOf` with
`AssetRefGet` when inspecting the calls that scripts make.

See `engine/src/bindings/README.md` for additional implementation notes.
<!-- doc-content:purpose:end -->

## Dependency Graph

![Bindings module dependencies](../../assets/diagrams/engine-bindings-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [bindings.h](bindings/bindings.md) | Umbrella header of the bindings module. |  |
| [bindings_error.h](bindings/bindings-error.md) | The status codes (<code><a href="bindings/bindings-error.html#symbol-bindings-error">bindings_error</a>.inl</code>, append-only). |  |
| [bindings_subsystem.h](bindings/bindings-subsystem.md) | Startup step 16: the subsystem that fills the bindings-owned native entries before scripting&#x27;s <code>post_startup</code> runs the handshake, wraps the table in counting thunks outside Distribution (the core entries through <code>script_runtime::on_core_entries_filled</code>, before the game assembly loads), owns the asset residency scripts request through <code>asset_load</code> / <code>asset_release</code> and clears it when an unload leaves no other entity alive. | [`script_residency`](bindings/bindings-subsystem/script-residency.md)<br>[`scripting_bindings_subsystem`](bindings/bindings-subsystem/scripting-bindings-subsystem.md) |
| [call_counters.h](bindings/call-counters.md) | Call counters of the native table. | [`counting_thunk<Id, Ret(Args...)>`](bindings/call-counters/counting-thunk-id-ret-args.md)<br>[`native_entry_descriptor`](bindings/call-counters/native-entry-descriptor.md) |
| [log_category.h](bindings/log-category.md) | The bindings module&#x27;s log category (&quot;bindings&quot;): table filling, slot overrides, rate-limited entry failures and residency bookkeeping. |  |
| [marshal.h](bindings/marshal.md) | Marshalling rules of the C ABI: everything crosses blittable or as (pointer, length). | [`marshal::structural_guard`](bindings/marshal/marshal-structural-guard.md) |
| [native_api_entries.h](bindings/native-api-entries.md) | The bindings-owned entries of the native table. | [`binding_context`](bindings/native-api-entries/binding-context.md)<br>[`stubs::stub_thunk<Id, Ret(Args...)>`](bindings/native-api-entries/stubs-stub-thunk-id-ret-args.md) |

## Breakdown

<!-- doc-content:breakdown:start -->
### Contents

- [1. Shape of the module](#1-shape-of-the-module)
- [2. Filling the table](#2-filling-the-table)
- [3. The status protocol](#3-the-status-protocol)
- [4. Structural routing](#4-structural-routing)
- [5. Call counters](#5-call-counters)
- [6. The managed side](#6-the-managed-side)
- [7. Threading model](#7-threading-model)
- [8. Extension points](#8-extension-points)
- [9. Tests](#9-tests)
- [10. Open items](#10-open-items)
- [Related](#related)

### Shape of the module

`engine/src/bindings/CMakeLists.txt`: `conjure_add_module(bindings... PUBLIC_DEPS conjure::core conjure::ecs
conjure::assets conjure::scene conjure::scripting conjure::engine PRIVATE_DEPS conjure::modules conjure::platform
[physics] [audio] [renderer])`, guarded by `CONJURE_WITH_SCRIPTING`; `entries_physics.cpp` and `entries_audio.cpp`
compile only with their modules, the stubs cover a compiled-out group.

| Header | Main types | C++ guide |
|---|---|---|
| `bindings.h` | umbrella | [Scripting from C#](bindings/guides/index.md) |
| `bindings_subsystem.h` | `scripting_bindings_subsystem`, `script_residency` | [The native table](bindings/guides/native-table.md) |
| `native_api_entries.h` | `binding_context`, `fill_native_table`, `wrap_with_counters`, `group_available`, `group_compiled`, `entries::*`, `stubs::stub_thunk` | same |
| `call_counters.h` | `native_function_id`, `native_entry_descriptor`, `call_counters`, `counting_thunk` | same |
| `marshal.h` | the ABI record conversions, `structural_guard` | same |
| `bindings_error.h`, `bindings_error.inl` | `bindings_error`, the status protocol, the last-error buffer | same |
| `log_category.h` | `LOG_BINDINGS` | not user-facing |

Private: `entry_support.h` (the main-thread guard, entity and component resolution, the deferred `scene_fixup`
queue), `native_api_fill.cpp` (filling, wrapping, the active context, the stubs, the per-frame failure log),
`entries_*.cpp` (one file per group), `marshal.cpp`, `bindings_error.cpp`, `call_counters.cpp`,
`bindings_subsystem.cpp`.

### Filling the table

`scripting_bindings_subsystem::startup` (startup step 16, after the engine's own adapters and before the
scripting subsystem's `post_startup` runs `initialise` + `load_game_assembly`) builds a `binding_context`
with `binding_context::from(engine_context)` and calls `fill_native_table(api, context)`: every bindings-owned
slot receives its `entries::*` function when the group's service is present and compiled, otherwise
`stubs::stub_thunk<Id, Ret(Args...)>::invoke`, which answers `NOT_SUPPORTED` with the entry name in the
last-error buffer. It then wraps the filled slots and binds `script_runtime::on_core_entries_filled` to
`wrap_with_counters`: the core slots are still null at step 16, and `script_runtime::initialise` runs the hook once
per call, after the core fill and before the table validation, the handshake and the game assembly load, so the
load's `script_register_class`, `script_register_field` and `component_register_managed` calls are counted. A load
or a hot reload refills nothing and does not run the hook; there is no re-wrap in `post_startup`. `begin_frame`
re-wraps only as a fallback, when `is_scope_hook_installed(api)` turned false because a core refill bypassed the
hook (`fill_core_native_entries` called on the live table by a tool or a test), and applies pending fix-ups;
`shutdown` unbinds the hook. `wrap_with_counters` is idempotent in every configuration: a slot already holding its
thunk is skipped and the `query_end` interposer is peeled off and re-installed. The runtime (`runtime/src/main.cpp`)
and the editor (`editor_application::start_engine`) add the subsystem unconditionally.

`fill_native_table` also installs the entity group's scene name source on the runtime
(`script_runtime::set_entity_name_source`) while that group is available: the core `entity_create` name,
`entity_get_name` and `entity_find_by_name` then read and write the active scene's `scene::name`, so a name a scene
file authored is found before any script named the entity, and `entity_find_by_name` answers the first match in
world order (archetype by archetype, then chunk rows). Without an active scene or bindings context the core entries
fall back to the runtime's own name table.

### The status protocol

Every entry returns `int32_t`: `>= 0` success (0, a count, a bool or a needed length), `< 0` is `-bindings_error`;
`uint64_t` entries return 0 on failure. `fail()` formats `"<entry>: <detail>"` into the 512-byte main-thread last-error
buffer without allocating; `diagnostics_last_error` hands it to managed code, where `NativeCheck.ThrowIfFailed` maps
codes to exceptions. Predicates never throw on dead entities. Hierarchy refusals (`SELF_PARENT`,
`HIERARCHY_CYCLE`, `HIERARCHY_TOO_DEEP`, `INVALID_SIBLING_INDEX`) map to `INVALID_ARGUMENT`; getters have no side
effects (`entity_get_guid` reports `COMPONENT_MISSING` instead of generating). Array entries follow the count protocol
(capacity 0 = count query); the physics queries fill a scratch the physics world writes into (exact up to 1024 results).
Lookups by name hash the script's string without interning; only `entity_set_name`, `entity_set_tag` and the name
`entity_create` gives intern. `input_clipboard_get` reads an empty clipboard, or a read the system refused (the
window reports both as `CLIPBOARD_UNAVAILABLE`), as success with `""` (0 bytes). The
read-only asset entries never bind a slot (`find_slot` + `type_of`); only `asset_ref_bind` and the loads create slots,
and only after every check passed (the type check before `bind_slot`, the `script_residency` check before
`asset_manager::load`), since slots are never freed. For an id without a slot, `asset_ref_get` reports `UNLOADED`
if the sources know the id and returns `NOT_FOUND` otherwise. An unknown layer index is `NOT_FOUND` in both
`physics_layer_name` and `physics_layers_collide`. Ray and shape casts refuse a non-finite or negative `max_distance` with
`INVALID_ARGUMENT`. The velocity setters write the `rigid_body` mirror only once `physics_world` queued the command,
because the push diffs the mirror and would otherwise apply a refused request; a request the entity's kind of body
cannot take (`physics_error::WRONG_BODY_KIND`) is one of those, mapped to `INVALID_ARGUMENT` (`ArgumentException` in
C#). `physics_character_move` follows the same rule for `character_controller::velocity`, which the step feeds to Jolt
whenever no move is queued, plus the horizontal velocity of the ground that carries the character.

### Structural routing

While a managed query scope holds the world locked, `marshal::structural_guard` routes every ECS-expressible edit
into `script_runtime::deferred_commands()` (`set_raw` / `add_raw`, `create_entity`, prefab roots through
`instantiate`) and the scene-level part of the same operation (adopting new entities into the hierarchy,
reparenting, enabling) into the bindings-owned `scene_fixup` queue, applied right after the command buffer
flushes: by the `query_end` interposer, by the main-thread guard of the next entry and by `begin_frame`. What
cannot be deferred (`entity_duplicate`) fails with `STRUCTURE_LOCKED`.

Fix-ups apply in call order, and the getters answer the pre-flush state until then. A deferred request is
therefore never compared against the live state: `entity_set_enabled` queues every request inside a scope (a
disable then an enable ends enabled; `scene::set_enabled` ignores an unchanged state when it runs), and only a
request that is wrong whatever the tree looks like at the flush is refused at the call (a deferred self-parent is
`INVALID_ARGUMENT`; cycle and depth checks wait for the apply, since earlier fix-ups may change the tree). A fix-up
the scene refuses when it is applied is logged at WARN, because the call already returned success; one whose
entity died first is skipped at DEBUG. `apply_pending_fixups` swaps the queue with a scratch
queue instead of moving it into a local, so a steady stream of scopes stops allocating once both have grown;
re-entrancy is unchanged (a nested apply is refused, observers queue into the emptied queue).

### Call counters

Outside Distribution every slot (core entries included, wrapped inside `script_runtime::initialise` through
`on_core_entries_filled`) is `counting_thunk<Id, Ret(Args...)>::invoke`, incrementing `call_counters()[Id]` and
forwarding. `native_function_id` has one enumerator per `.inl` line, `native_entry_descriptors()` the table in order,
`is_bindings_owned(id)` the ownership split, `reset_call_counters` clears between cases.
`Diagnostics.CallCount(NativeFunction.X)` reads the same span from C#. In Distribution only the four interposers are
installed: the `query_end` one the fix-ups need and the three component write hooks, of which add and set also check a
`LocalTransform` pose. The `log_write` counter alone is shared across threads, since a script may log from any thread:
its increment, read and reset are relaxed atomics, so read it live through `call_count`; the rest are main-thread only.

The counters measure how much of the table the `samples/feature_test` scripts reach. `tests/binding_exclusions.json`
lists the entries a clean run of that sample cannot reach, each with a one-line reason that names the test covering
it instead.

- `script_mark_faulted`: only a script that faults three times in a row reaches it, and every fault logs an ERROR;
  covered by `tests/scripting/test_script_exceptions.cpp`.
- `query_begin` has no managed caller. `ComponentQuery.Begin` uses `query_begin_access` with a write mask.
  `tests/scripting/test_dod_query.cpp` exercises `query_begin` through the native table.

The shared test helper `conjure/testing/binding_exclusions.h` (`tests/support/engine`) holds the file's rules
(every name resolves, none repeats, every reason is one non-empty line), with its own cases in
`tests/support/tests/engine/test_binding_exclusions.cpp`; the offline case of `test_call_counters.cpp` applies it to
the committed file. An excluded entry that a run calls is reachable, so its exclusion must go; that is why
`asset_path_of` and `diagnostics_call_count`, which `FieldZoo` and `FeatureChecklist` call, are not listed. The
scene gate `tests/downloaded/test_feature_test_scene.cpp` enforces this: after a 600-frame run of the staged sample
with the real CLR it reads the file through the same helper and, outside Distribution, requires every counter
outside the list to be positive and every listed one to stay at zero. `FeatureChecklist` itself only reports the
informational `feature_test.call_counts`, whose detail names every entry not called by frame 600, and fails nothing.

### The managed side

`managed/Conjure.Managed`: `Interop/NativeCheck.cs` (`ThrowIfFailed`, `ReadLastError`, `BindingStatusMap`),
`Interop/ConjureNativeException.cs`, `Interop/Utf8Marshal.cs`, `Interop/AssetRefBinder.cs`, the generated
`Interop/BindingStatus.g.cs` (from `bindings_error.inl` through `tools/generate_native_api.py --status`), the facades
`Transform`, `Entity` (hierarchy half), `Rigidbody`, `CharacterController`, `Physics`, `LayerMask`, `RaycastHit`,
`AudioSource`, `Audio`, `Prefab`, `Scene`, `Input` (bindings half), `AssetRef<T>`, `AssetId`, `AssetState`, the
`IAssetType` tags, `Diagnostics`, `Modules.Registry`, and the mirrors under `Api/Components/{Scene,Physics,Audio}`
with the `NativeBool`, `StringId`, `EntityHandle` primitives. Mirrors restate the owning note's field list
 and change in the same PR as the native struct; the
layout hash (`type_info::layout_hash()`) is the gate. `Conjure.TestScripts/BindingProbes.cs` holds the
probes the `[dotnet]` tests drive, among them `BindingRecordSizeProbe` (every ABI record's `Unsafe.SizeOf`).
`ecs::entity` is 4-aligned, so `Parent` is 12 bytes and `CharacterControllerData` 68.

> [!WARNING]
> `Transform`, `Rigidbody` and the other facades are `readonly struct`s returned by value: `Transform.Position = p`
> on `ScriptBehaviour.Transform` is CS1612. The template `Player.cs` copies to a local first; a facade with
> reference semantics is not implemented.

### Open items

A command-buffer prefab adoption path with expected-repair accounting would remove the bindings-owned fix-up queue; `script_component` has no
reflection description, so the `ScriptComponentHandle` mirror cannot resolve. `entity_duplicate` inside a query
scope answers `STRUCTURE_LOCKED` because `entity_archive::capture` refuses a locked world; a deferred form
(reserve the copy at once, copy the subtree onto it when the scope ends) would also need prefab-guid repair.

### Related

- README: `engine/src/bindings/README.md`
- C++ guide: [Scripting from C#: the bindings](bindings/guides/index.md)
- 🛠 Handbook: [Scripting module](scripting.md), [Engine module](engine.md), [Testing and Benchmarks](../development/testing-and-benchmarks.md)
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
Main thread only: every bindings-owned entry asserts `core::jobs::is_main_thread()` and fails softly with `WRONG_THREAD`
otherwise (logged at ERROR, without touching the last-error buffer); the core entry `log_write` runs on any thread.
Managed code runs inside the seven `EXCLUSIVE`
scripting systems, so a correct host never hits it. The thread is the only check: no entry looks at
`script_runtime::current_phase()`, because the `OnCreate` / `OnDestroy` that the flushes of `frame_begin`,
`frame_end` and `set_mode` run have no phase and must reach every entry; `NOT_IN_PHASE` stays in
`bindings_error.inl` as a reserved code (removing it would renumber the C# statuses) and is never returned
(sweep). The counters are plain `u32`; the `log_write` one is incremented, read and reset atomically. The table is owned
by `script_runtime`; the bindings only write its slots. `binding_context` pointers are non-owning views valid from
`initialise()` to `shutdown()`; `script_residency` owns the asset handles scripts request through `asset_load`
(`asset_release` drops one). A hold records no scene. The `on_before_unload` handler drops all holds only
when `scene_manager::unload_leaves_nothing_alive` reports that every entity will go. Even a replacing
load's final `SCENE_ID_AUTHORED` pass retains all holds if a kept root survives. A script that streams
levels can release unneeded assets explicitly. Otherwise they stay resident until an unload clears the
world or the bindings shut down.
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
A new entry is a line in `native_api.inl` under the bindings marker (one enumerator, one descriptor and one
C# declaration follow from the generator), an `entries::` function in the group's `entries_*.cpp`, a `fill`
case and a stub, a facade member in `Conjure.Managed`, a probe in `BindingProbes.cs` and a call site in the
feature-test scene. An entry no clean run of that scene can reach gets a line in `tests/binding_exclusions.json`
instead, with a one-line reason naming the test that covers it. A plugin cannot add entries: `native_binding_desc`
fills an existing null slot by name.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/bindings/` (`conjure_bindings_tests`, labels `bindings`, `dotnet` for the CLR cases): one file per public
header plus `test_native_api_entries.cpp` (the table is complete in every context, the manifest matches),
`test_call_counters.cpp` (which also checks `tests/binding_exclusions.json` offline, so a stale or malformed entry
fails without the downloaded assets), `test_span_scope_routing.cpp`, `test_*_bindings.cpp` per group and
`test_bindings_managed.cpp`, whose `[dotnet]` cases drive `BindingProbes.cs` through the real runtime inside a
headless `engine::application` (skipped through `precondition::DOTNET_RUNTIME` without the SDK; CI installs it).
The coverage of the whole table is the downloaded scene gate `tests/downloaded/test_feature_test_scene.cpp`
(see Call counters above).
`bindings_test_support.h` provides `bare_fixture` (world, scene manager, asset manager over a memory source, the
null window, check registry, a null-host runtime and optional physics and audio behind one filled table) and
`headless_config()` / `make_app()`.

```
python tools/build.py --build-dir build/mod_bindings --test -R bindings
```
<!-- doc-content:testing:end -->

<!-- doc-legacy-anchors:start -->
<a id="1-shape-of-the-module"></a>
<a id="10-open-items"></a>
<a id="2-filling-the-table"></a>
<a id="3-the-status-protocol"></a>
<a id="4-structural-routing"></a>
<a id="5-call-counters"></a>
<a id="6-the-managed-side"></a>
<a id="7-threading-model"></a>
<a id="8-extension-points"></a>
<a id="9-tests"></a>
<a id="bindings-module"></a>
<!-- doc-legacy-anchors:end -->
