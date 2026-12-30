# bindings

The managed-facing surface of the engine includes the bindings-owned entries of the native scripting table
(transform, entity hierarchy, scene, prefab, physics, audio, input, asset, diagnostics, modules, camera, render,
rendering, sprite_animation, time, ui, save, application, and window groups of `native_api.inl`), the counting
thunks outside Distribution, the marshalling rules between the C ABI records and the engine's types,
the status and last-error protocol, and the
engine subsystem that fills the table before `script_runtime::initialise` runs the handshake. The C# facades and
the `[NativeComponent]` mirrors in `managed/Conjure.Managed` are the other half of the module. Static library
`conjure::bindings`, namespace `conjure::bindings`, public dependencies `conjure::core`, `conjure::ecs`,
`conjure::assets`, `conjure::scene`, `conjure::scripting` and `conjure::engine` (`modules`, `platform` and `ui` are
private); `physics`, `audio` and `renderer` compile in under their `CONJURE_WITH_*` options and the stubs cover a
compiled-out group. Design: `docs/design/15_bindings.md`; ARCHITECTURE 4.6 and 6;
`docs/design/09_cross_area_resolutions.md` R5, R26, R48-R50, R55-R57, R61, R64.

`Particles.Emit` queues a valid burst on a reserved object alongside its other writes until the last
component query closes. A live emitter and an invalid count still go straight to the native entry.

## Public headers (`conjure/bindings/`)

| Header | Main types |
|---|---|
| `bindings.h` | umbrella include |
| `log_category.h` | `LOG_BINDINGS` |
| `bindings_error.inl` | `CONJURE_BINDINGS_FOR_EACH_STATUS(X)`: the status list, read by `tools/generate_native_api.py --status` |
| `bindings_error.h` | `bindings_error` (20 codes), `BINDINGS_ERROR_COUNT`, `LAST_ERROR_CAPACITY`, `bindings_error_name`, `to_status` / `from_status`, `fail`, `map_error`, `last_error_code` / `last_error_message` / `clear_last_error` |
| `marshal.h` | the layout checks of the ABI records, `to_entity` / `from_entity`, `to_uuid` / `from_uuid`, the `vec2/3/4`, `quat`, `mat4` and `transform` conversions, `read_utf8`, `write_utf8`, `write_entities`, `rgba_to_color`, `structural_guard` |
| `call_counters.h` | `native_function_id` (one enumerator per `.inl` line), `NATIVE_FUNCTION_COUNT`, `native_entry_descriptor`, `native_entry_descriptors()`, `function_name`, `find_function`, `is_bindings_owned`, `call_counters()`, `call_count`, `reset_call_counters`, `counting_thunk<Id, Ret(Args...)>` |
| `native_api_entries.h` | `CONJURE_BINDINGS_FOR_EACH_ENTRY`, `CONJURE_BINDINGS_OWNS_GROUP`, `CONJURE_BINDINGS_GROUP_COMPILED`, `entries::*` (one function per owned entry), `stubs::stub_thunk`, `binding_context`, `group_available` / `group_compiled`, `fill_native_table`, `wrap_with_counters`, `is_scope_hook_installed`, `active_context`, `is_stub_installed` / `is_implementation_installed` / `is_counting_installed`, `detail::fail_entry` |
| `bindings_subsystem.h` | `script_residency`, `scripting_bindings_subsystem` |

Private files: `entry_support.h` (the main-thread guard, entity and component resolution, the deferred
`scene_fixup` queue), `native_api_fill.cpp` (filling, wrapping, the active context, the stubs, the
per-frame failure log and the fixups), `entries_*.cpp` (one file per group), `marshal.cpp`,
`bindings_error.cpp`, `call_counters.cpp`, `bindings_subsystem.cpp`, `log_category.cpp`.

`managed/Conjure.Ui`, the assembly UI scripts may reference, holds `Interop/ConjureNativeException.cs`, the
generated `Interop/BindingStatus.g.cs`, `Color` and `UiReadOnlyException`; `Conjure.Managed` forwards the moved
types (`Interop/TypeForwards.cs`) and hands it the entries of `UiNativeApi.g.cs` at the handshake.

The managed side (`managed/Conjure.Managed`): `Interop/NativeCheck.cs` (`ThrowIfFailed`, `ReadLastError`,
`BindingStatusMap`), `Interop/BindingExceptions.cs`, `Interop/Utf8Marshal.cs`, `Interop/AssetRefBinder.cs`,
the generated `Interop/BindingStatusNames.g.cs`, the facades `Transform`,
`Rigidbody`, `CharacterController`, `Physics`, `LayerMask`, `RaycastHit`, `AudioSource`, `Audio`, `Prefab`,
`Scene`, `Input` (the `Input.Bindings.cs` half), `Entity` (the `Entity.Hierarchy.cs` half),
`AssetRef<T>`, `AssetId`, `AssetState`, the `IAssetType` tags, `Diagnostics` and `Modules.Registry`, and the
mirrors under `Api/Components/{Scene,Physics,Audio}` with the `NativeBool`, `StringId` and `EntityHandle`
primitives. `Conjure.TestScripts/BindingProbes.cs` holds the scripts the `[dotnet]` tests drive, among them
`BindingRecordSizeProbe`, which reports `Unsafe.SizeOf` of every 2.4 record and of `AssetRef<T>` so the native
`static_assert`s and the C# layouts are compared on every run (the `Conjure.Managed.Tests` cases of design 10
live there, as this repository has no managed test project). `AssetRefBinder<T>` passes each `AssetRef<T>`
field's `AssetTypeId<T>` to `asset_ref_bind`, so a field holding an id of another asset type stays unbound
(logged once per field) instead of landing bound.

## Using it

The subsystem is added to the application after the engine's own subsystems and before the scripting
subsystem initialises the runtime (`15_bindings.md` 8): `runtime/src/main.cpp` adds it with
`application.add_subsystem(...)` before `initialise()`, the editor adds it in `editor_application::start_engine`
(`engine/src/editor/core/editor_application.cpp`), and `engine::application` does **not** add it itself. A
reader who omits `add_subsystem` gets a table of null bindings slots at the handshake. A test or tool wires it
by hand:

```cpp
engine::application_desc desc = {};
desc.config = engine::engine_config::headless_defaults();
desc.config.scripting.enabled = true;
engine::application app(std::move(desc));
app.add_subsystem(std::make_unique<bindings::scripting_bindings_subsystem>());
CONJURE_TRY(app.initialise());          // startup fills the table; the handshake sees every slot non-null
```

Without an application, a table is filled from a `binding_context` directly:

```cpp
bindings::binding_context context = {};
context.world = &world;
context.components = &registry;
context.scenes = &scenes;              // physics, audio, assets, input, window, checks, stats: as available
conjure_native_api api = scripting::make_native_api();
CONJURE_TRY(bindings::fill_native_table(api, context));
bindings::wrap_with_counters(api);     // counting thunks outside Distribution; a no-op twice
```

`wrap_with_counters` is idempotent in every configuration: a slot already holding its thunk is skipped and
the hooks it installs (`query_end`, and `component_add`, `component_remove` and `component_set`) are peeled off and
re-installed over whatever they covered, so wrapping an initialised table twice (a second startup, a fixture, a
tool) never chains a hook behind itself.

The component hooks answer a script that writes the `Parent` component itself (`AddComponent`, `RemoveComponent`,
`SetComponent` of `Parent`) instead of calling `Transform.SetParent`. An add or a remove is marked on the active
scene before it is forwarded (`scene::expect_reported_parent_edit`), so the scene still repairs the hierarchy but
leaves the edit out of its C++ warning. A successful live set fires no observer, so its hook saves the old link
and calls `scene::repair_reported_parent_write`. The managed callback identifies the calling script and warns
once per type in its loaded assembly, naming `Transform.SetParent`. Without a managed host the hook retains the
one-per-frame warning. The add and set
hooks also check `LocalTransform` first. They record a last error on refusal and normalise the rotation in
a copy when needed. All other component writes pass through unchanged.

The core slots are still null when the subsystem's `startup` (step 16) wraps the table: `script_runtime::initialise`
fills them at step 17. `startup` therefore binds `script_runtime::on_core_entries_filled` to `wrap_with_counters`,
and `initialise` runs it once per call, after the core fill and before the table validation, the handshake and the
game assembly load, so the load's `script_register_class`, `script_register_field` and `component_register_managed`
calls are counted. A load or a hot reload refills nothing and does not run the hook; a runtime initialised again
after `shutdown()` runs it again; `shutdown` unbinds it. There is no re-wrap in `post_startup`.
`is_scope_hook_installed(api)` tells whether the hook is in place; the subsystem's `begin_frame` checks it and
re-wraps only as a fallback, for a core refill that bypassed the hook (`fill_core_native_entries` called on the
live table by a tool or a test).

Every entry follows the status convention of `15_bindings.md` B4: an `int32_t` result `>= 0` is a success
(0, a count, a bool or a needed length) and `< 0` is `-bindings_error`; `uint64_t` entries return 0 on
failure. Every failure goes through `fail()`, which formats `"<entry>: <detail>"` into the main thread's
512-byte last-error buffer without allocating; `diagnostics_last_error` hands it to managed code, where
`NativeCheck.ThrowIfFailed` maps the code to an exception (`EntityNotAliveException`,
`AssetNotLoadedException`, `NotSupportedException`, `InvalidOperationException`, `ArgumentException`,
`KeyNotFoundException`, the UI exceptions for `READ_ONLY`, `INSTANCE_NOT_ALIVE` and `CONTRACT_MISMATCH`, else
`ConjureNativeException`, which `KIND_MISMATCH` also is). Predicates (`IsAlive`, `IsPlaying`, `IsSleeping`,
`GetChildren`, `FindBy*`) never throw on dead entities (B11). A hierarchy request refused for its arguments
(`SELF_PARENT`, `HIERARCHY_CYCLE`, `HIERARCHY_TOO_DEEP`, `INVALID_SIBLING_INDEX`) maps to `INVALID_ARGUMENT`.
Getters have no side effects: `entity_get_guid` reports `COMPONENT_MISSING` for an entity without a
`scene.guid` (C# `Entity.Guid` reads `AssetId.Null`) instead of generating one; guids come from
`scene::create_entity`, the serializer and `scene::ensure_guid`.

`Transform.Interpolated` reads the frame's blend factor in Update and LateUpdate. Propagation runs later, so the
binding walks to the nearest physics pose and composes the child's local matrices down from there for position.
Rotation and signed scale compose as in World so a collapsed axis or mirror keeps its orientation. A TRS cannot
express shear. With no such pose, in FixedUpdate or with interpolation off the getter returns World.

`Camera.ScreenPointToDrawnRay` shares that walk and the interpolation gate, carrying the full matrix down
to the camera even when interpolation is off. A camera without a local transform uses its render matrix.
Call after camera movement. A script that already follows `Transform.Interpolated` supplies its own local
pose directly. Applied teleports reset both physics poses. Editor Pause and Step use current transforms
until a resumed tick, while a zero time scale holds the blend fraction. A first call needs no previous
picture. Without a pose pair the camera uses current transforms.

`camera_drawn_ray` takes a nullable viewport rectangle in game pixels, measured from the top left.
The default is the game screen. The view controls pixel origin and projection aspect. Like
`camera_screen_ray`, it returns zero with eye and forward for an empty screen or view. Both start on
the near plane for a valid picture. Only the camera follows the blend. A raycast queries the latest
physics world. No per-frame cache, heap allocation or GPU readback is needed for the ray.

Pose writes validate all fields before changing a transform, queuing a physics operation or instantiating a
prefab. `storable_pose` borrows the input when position and scale are finite and the rotation is within unit
tolerance. Otherwise it checks each vector and calls `scene::storable_rotation`. A local edit can preserve
an unusable rotation already on the entity if all 16 bytes match and position and scale are finite. Refused
edits leave the column unstamped and name the rejected value in the error. Raycast origins must be finite.
Shape queries still require a unit quaternion within the same squared-length tolerance.
The component add and set hooks check `local_transform` before forwarding its bytes, including reserved
entities. They count a refusal directly because it bypasses the original counting thunk. A failed core
write cannot reuse a previous pose error. Spawning checks every supplied pose before binding assets,
reserving ids or creating entities. Normalised data uses a packed copy in the per-part staging buffers.
Direct writes to a component span bypass these checks.

Physics queries return the body owner. On a cast, `RaycastHit.Part` identifies the object with the
collider, including the owner for its own shapes. Overlaps can also fill a parallel span of parts.
They return one result per body, preferring the owner's collider and then the lowest contributing
entity ID. The extra scratch is limited to the requested part capacity. Contacts keep the owner.

Array entries follow the count protocol of 2.1 (`capacity == 0` is a count query, the full count comes back).
The physics queries (`raycast_all`, `shape_cast_all`, `overlap_sphere`, `overlap_box`) fill a scratch the physics world writes
into: a count query is exact up to 1024 results and a larger capacity grows the scratch to that capacity, so
a caller's buffer is always filled completely. Lookups by name (`entity_find_by_name`, `entity_find_by_tag`,
`modules_find`, `physics_layer_index`) hash the script's string without interning it; only `entity_set_name`,
`entity_set_tag` and the name `entity_create` gives intern, where tools must see the text.

Entity names live in one place, the active scene's `scene::name` component. `fill_native_table` installs the
scene name source of `entries_entity.cpp` (`detail::scene_name_source()`) on the runtime with
`script_runtime::set_entity_name_source` while the entity group is available, and none otherwise, so the core
`entity_create` name, `entity_get_name` and `entity_find_by_name` read and write the scene's names like
`entity_set_name` does: a name a scene file authored is found before any script named the entity.
`entity_find_by_name` answers the first entity `scene::find_by_name` lists, which is world order (archetype by
archetype, then chunk rows), neither creation nor hierarchy order. The source reads the active context on every
call, so without an active scene or bindings context (after `shutdown`) the core entries fall back to the runtime's
own name table, where any live match is returned.

`input_clipboard_get` reads an empty clipboard as success with `""` (0 bytes) on every backend: `platform::window`
reports an empty clipboard and a read the system refused with the same `CLIPBOARD_UNAVAILABLE`, so the refused read
also answers `""`. Any other clipboard error fails, and without a window the entry is `NOT_SUPPORTED`.

The ray and shape casts refuse a non-finite or negative `max_distance` with `INVALID_ARGUMENT` (it scales the unit
direction, so an infinity would produce NaN components; zero is a valid miss). An unknown layer index is `NOT_FOUND` in
`physics_layer_name` and `physics_layers_collide` alike (`15_bindings.md` 2.2). A command on a component or object
that is off does nothing and warns once until it is on again. A velocity set meanwhile stays in the component.
For a prefab child with no live body yet, the entries follow parent links in case the scene has yet to add
`inactive`. On a body that is on, the velocity setters write the
`rigid_body` mirror only once `physics_world` queued the command: the push diffs the mirror, so a refused request (a
non-finite vector, a full command queue, a body of a kind the request does not apply to) must leave it untouched.
`physics_error::WRONG_BODY_KIND` maps to `INVALID_ARGUMENT` (`ArgumentException` in C#, `14_physics.md` P18).
`physics_character_move` writes `character_controller::velocity` under the same rule, since the step feeds that field to
Jolt whenever no move is queued, plus the horizontal velocity of the ground that carries the character (`14_physics.md`
P20). `physics_character_try_jump` instead asks the live controller to reserve one speed until the next
sweep. It returns 1 for a new request, 0 for a duplicate or no supported character, and a negative status for
invalid speed or unavailable physics. It neither writes the component nor defers a request for a reserved entity.

`Diagnostics.Draw` checks colour channels before packing them into RGBA8. The native entries check finite vectors,
duration, radius and box rotation even when there is no drawer. A box shares `scene::storable_rotation` and
`refuse_rotation` with transform writes and builds its twelve edges in one scratch buffer that keeps its capacity
between calls.

`scene_request_tracked` takes either a path or a UUID and queues the same work as an ordinary load.
`scene_load_result` returns the UTF-8 byte count of a player-facing message, zero on success.
The full diagnostic stays in the log. The done flag distinguishes success from waiting.
A short buffer retains the answer for a second read.
Only a complete read releases it. The result belongs to the request, independent of the last binding error.

The read-only asset entries (`asset_ref_get` and prefab and audio clip resolution) use `asset_manager::find_slot`
and `asset_manager::type_of`. Polling an asset costs no permanent slot. For an id without a slot, `asset_ref_get`
returns `NOT_FOUND` if the sources have no such id and reports `UNLOADED` if they know it. A null uuid is
`INVALID_ARGUMENT`. Only `asset_ref_bind` and the loads create slots, and only after every check passes.
An `asset_ref_bind` refused with `ASSET_TYPE_MISMATCH` and an `asset_load` without a `script_residency`
(`NOT_SUPPORTED`) leave no slot behind.

A successful `asset_ref_get` fills the record and returns 0, or 1 if a code module change removed values
from the published payload. `AssetRef<T>.State` and `Version` accept both results. On 1, `IsLoaded` is false
and single and batch prefab spawns report `ASSET_NOT_LOADED` until another read succeeds. If that read fails,
`asset_ref_get` reports `FAILED` to scripts. The manager keeps the incomplete payload
resident for a retry on the next module change. A blocking load that ends with an incomplete payload
also reports `ASSET_NOT_LOADED` before taking a script hold. An ordinary reload keeps the old version usable.

A group whose service is missing from the context (physics disabled, no window, no module registry) or
compiled out gets `stubs::stub_thunk` in every slot: `NOT_SUPPORTED` with the entry name in the last-error
buffer, so the table is never incomplete and the managed `NotSupportedException` names the entry. The
diagnostics group is always real: checks, the last-error read and the counters need no service, and
valid drawing calls without a `renderer::debug_draw` succeed silently.

The time group (`entries_time.cpp`, native API version 5, `docs/design/19_ui_system.md` 4.6) needs
`binding_context::app`, the running `engine::application`, which `binding_context::from` copies from
`engine_context::app`. `time_set_scale` never writes `engine_time`: it calls `application::request_time_scale`,
whose scale the frame loop applies at frame step 1 of the next frame, and leaves the configured scale alone so the
editor's Play and Stop can restore it (`application::restore_configured_time_scale`). A negative or non-finite scale
is refused with `INVALID_ARGUMENT`. An accepted scale is also written at once into the frame block's
`pending_time_scale` (native API version 6), which `Time.TimeScale` reads, so a script reads its own write in the
frame that made it.

The window group (`entries_game.cpp`) reads the title, logical size, and fullscreen state. A minimised
window reports its last windowed size. Fullscreen uses the monitor under the window centre or index zero.
Setters skip unchanged values. The SDK keeps a new size until fullscreen ends. In the editor, reads start
from the project settings and setters return a positive status. The SDK then keeps the changes
until Stop and explains this once per Play. The editor window is never changed.

The application group (`entries_game.cpp`) requests a normal exit. In the editor it sets a request
on the current script runtime. The Play controller consumes it during tick after callbacks return,
using Stop with pins. Changing the script mode clears the request.

The save group (`entries_game.cpp`) returns a directory name without touching a file. Play uses only
`.conjure/play-data` under the open project. Runtime uses the per-user configuration folder, then
`Games` and the project name. Non-portable names get a short readable prefix and a 64-bit hash.

The ui group (`entries_ui.cpp`, native API version 6, `docs/design/19_ui_system.md` 8.2, 8.4, 8.8) needs
`binding_context::ui`, the game UI runtime `binding_context::from` copies from `engine_context::ui`, and acts on its
GAME context. An instance is the packed `ui::instance_handle` (`UiInstance` in C#, `Api/UI/UiInstance.cs`). Every value
entry and `ui_subscribe` pass the facade's contract hash, which `ui_runtime::set_value` and `get_value` compare
before the member index is read, so a stale facade fails with `CONTRACT_MISMATCH` and writes nothing. A get checks
the stored kind against its own and answers `KIND_MISMATCH` without touching its output; a set of another kind is
refused the same way by the store. A backend write to an OUTPUT member is `READ_ONLY`, an unknown member index
`INVALID_ARGUMENT`, a STRING over `ui::MAX_STRING_BYTES` (64 KiB) `INVALID_ARGUMENT`, and `ui_get_string` follows the
needed-length protocol. `ui_is_alive` and `ui_matches` answer 0 for a dead instance and `ui_find_registered` 0 for an
unregistered name, recording nothing (B11). `ui_subscribe` takes the managed slot and generation of the handler;
`ui_unsubscribe` of a subscription that is gone succeeds. A full manager queue (`QUEUE_FULL`) and the other UI
errors stay `INTERNAL` with the runtime's message.

## Structural routing (R5)

While a managed query scope holds the world locked, `marshal::structural_guard` routes every ECS-expressible
edit into `script_runtime::deferred_commands()` (component writes through `set_raw` / `add_raw`, new
entities through `create_entity`, prefab roots through `instantiate`), and the scene-level part of the same
operation (adopting the new entities into the hierarchy, reparenting, enabling) goes into a bindings-owned
`scene_fixup` queue. The queue is applied right after the command buffer flushes: by the `query_end`
interposer `wrap_with_counters` installs, by the main-thread guard of the next entry and by `begin_frame`.
What cannot be deferred (`entity_duplicate`, which must capture a subtree from an unlocked world) fails
with `STRUCTURE_LOCKED`. The fixups apply in call order, and the getters report the pre-flush state until
then: `entity_set_enabled` queues every request inside a scope (a disable then an enable ends enabled) while
`entity_is_enabled` still reads the live value. Only a request that is wrong whatever the tree looks like at
the flush is refused at the call (a deferred self-parent is `INVALID_ARGUMENT`); a fix-up the scene refuses
when it is applied (a cycle, the depth limit) is logged at WARN, and the call itself already returned success.
A fix-up whose entity died before the flush is skipped with a DEBUG line. The queue and its apply-time scratch
swap storage, so a steady stream of scopes stops allocating once both have grown.

## Reading sprite frames

`sprite_animation_read_frame` copies the last completed SYNC pose, even between a Play or Stop request and
the next SYNC. It returns the required UTF-8 byte count. The renderer keeps one clock per animation.
Each script keeps its own `SpriteFrame` with the last run and entry count it observed. Reading a cue in
one script leaves the other scripts' counts alone.

## Mesh Renderer references

The seven `render_mesh_*` entries use the component's registered name. Only asset writes enter
`mesh_assignments`. Each slot keeps its own handle until replaced or removed, separately from the
script's explicit Load and Release calls. An asset can be published on the CPU while its GPU id
still points at a fallback. The renderer checks upload state under one cache lock, including all
referenced textures. A headless run without rendering needs only the published asset.

The latest valid request for a slot wins. A ready asset takes effect immediately. Otherwise the
bindings subsystem checks again at frame start before bounds sync. The old look stays on failure.
A failed reimport can still supply the last good payload. A changed UUID cancels pending work.
Removing an enabled component or switching it off cancels the request. Removing an already disabled
component sends no removal event, so it does not itself cancel a request. If the field is missing
when checked, the request is dropped.

Only pending slots and one check after each removal event need a lookup. A disabled component
keeps its current handle. Replacing or clearing the slot releases that hold, and destroying the
entity releases all its slots before unload collects unused assets. Colour and shadow writes
edit the component directly without adding an entry.

## Threading and ownership

Bindings-owned entries assert `core::jobs::is_main_thread()` and fail softly with `WRONG_THREAD`
otherwise (logged at ERROR; the wrong-thread path never touches the last-error buffer or the per-frame log
bits, which only the main thread owns); the managed SDK throws before reaching native in the normal case.
The core entry `log_write` can run on any thread. The `OnCreate` / `OnDestroy` callbacks run
by the flushes of `frame_begin`, `frame_end` and `set_mode` have no script phase and must reach every entry, so no
entry returns `NOT_IN_PHASE`, which stays a reserved code of `bindings_error.inl` (`15_bindings.md` 3.2, sweep
F166). The table is owned by `script_runtime`; the bindings only write its slots. The
`binding_context` pointers are non-owning views of the engine services, valid from
`application::initialise()` to `shutdown()`. `script_residency` owns the asset handles scripts request
through `asset_load`; `asset_release` drops one. A hold cannot be tied to a scene (`asset_load` takes no entity, and
holds are keyed by uuid and shared), so `scene_manager::on_before_unload` drops them all only when
`scene_manager::unload_leaves_nothing_alive` answers true: `unload_all`'s final pass, or an unload whose subtrees are
every entity of the world. An unload that leaves other entities alive keeps every hold, so a game that streams
levels additively keeps an unloaded level's script-requested assets resident until then, or until the subsystem's
`shutdown` drops them. The editor's play stop restores the scene snapshot without an unload and drops nothing.

## Call counters

Outside Distribution every slot (core entries included, wrapped through `script_runtime::on_core_entries_filled`
inside `initialise`, before the game assembly loads) is a `counting_thunk<Id, Ret(Args...)>::invoke` that
increments `call_counters()[Id]` and forwards to the real function or the stub.
`Diagnostics.CallCount(NativeFunction.X)` reads through `call_count`. The `log_write` increment, read and reset
use relaxed atomic access because a script can log on another thread. Read that slot through `call_count` while
logging is possible and use the raw span only when writers are idle. Other counters stay main-thread only.
In Distribution `wrap_with_counters` installs only the interposers, including `query_end` for the fixups and the
three component write hooks.

## Coverage: `tests/binding_exclusions.json` and the scene gate

The counters let a test check that the `samples/feature_test` scripts reach every native entry (`15_bindings.md` 10).
`tests/binding_exclusions.json` (`{"schema": 1, "exclusions": [{"function", "reason"}]}`) lists the entries a clean
run cannot reach, each with a one-line reason that names the test covering it instead.

- `script_mark_faulted`: a script must fault three times in a row, and each fault logs an ERROR, while a clean
  run logs none; covered by `tests/scripting/test_script_exceptions.cpp`.
- `query_begin`: no managed caller, `ComponentQuery.Begin` opens every query through `query_begin_access` with
  its write mask (native API version 4); covered by `tests/scripting/test_dod_query.cpp`.

If a run calls an excluded entry the scene gate fails until the exclusion is removed.
That is why `asset_path_of` (`FieldZoo` reads `AssetRef<T>.Path`)
and `diagnostics_call_count` (`FeatureChecklist`) are not listed.

- **The rules, in one place.** `conjure/testing/binding_exclusions.h` in `tests/support/engine`
  (`read_binding_exclusions`, `load_binding_exclusions`) refuses a schema other than 1, a missing `exclusions` array,
  a `function` that `find_function` does not know, a name listed twice and a reason that is empty or spans lines,
  reporting every broken rule and returning the entries that keep them. Its own cases are
  `tests/support/tests/engine/test_binding_exclusions.cpp`, which run the checks over inline documents.
- **Offline case.** The `bindings/call_counters` case "binding_exclusions.json names existing entries, each once,
  with a one-line reason" in `tests/bindings/test_call_counters.cpp` reads the committed file through the helper
  (`CONJURE_BINDINGS_TEST_EXCLUSIONS_FILE`, set in `tests/bindings/CMakeLists.txt`). It needs no downloaded assets,
  so a stale or malformed entry fails on every leg that builds the bindings tests.
- **Scene gate.** `tests/downloaded/test_feature_test_scene.cpp` runs the staged sample for 600 headless frames
  with the real CLR, reads the file through the same helper (each broken rule fails the case), then, outside
  Distribution, requires `call_count > 0` for every entry the file does not list and `call_count == 0` for every
  entry it does: the rule above is a test. The C# `FeatureChecklist` only reports the informational
  `feature_test.call_counts` on frame 600, naming every entry not called so far, and fails nothing; it never reads
  the exclusions.

## How to test

```
python tools/build.py --build-dir build/<dir> --test -R bindings
```

`tests/bindings/` has one file per public header plus the topic files of `15_bindings.md` 10:
`test_native_api_entries.cpp` (the table is complete in every context, the manifest matches),
`test_call_counters.cpp` (with the offline check of `tests/binding_exclusions.json` above),
`test_span_scope_routing.cpp`, `test_*_bindings.cpp` per group and `test_bindings_managed.cpp`, whose
`[dotnet]` cases drive `Conjure.TestScripts/BindingProbes.cs` through the real runtime inside a headless
`engine::application`. `bindings_test_support.h` provides
`bare_fixture` (a world with the scene, physics and audio components, an asset manager over a memory source,
a scene manager, the null window, the check registry, a null-host script runtime and, on request, a physics
world and a null-backend audio engine, all behind one filled table) and `headless_config()` / `make_app()`
for the application cases. Everything is headless and deterministic; the `[dotnet]` cases are skipped
through `precondition::DOTNET_RUNTIME` when no .NET runtime is installed.
