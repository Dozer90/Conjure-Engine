[Engine](../../../engine.md) → [Bindings](../../bindings.md) → [Scripting from C#: the bindings](index.md)

# The native table
<!-- doc-template:guide -->

|---|---|
| Name | The native table |
| Module | Bindings |
| `#include` | `conjure/bindings/bindings.h`, `conjure/bindings/bindings_error.h`, `conjure/bindings/bindings_subsystem.h`, `conjure/bindings/call_counters.h`, `conjure/bindings/marshal.h`, `conjure/bindings/native_api_entries.h` |
| Overview | [Bindings](../../bindings.md) |

<!-- doc-content:purpose:start -->
The bindings module fills 159 entries across 19 groups. This guide covers the table, call counters,
marshalling, and errors in `conjure/bindings/bindings.h`, `conjure/bindings/bindings_subsystem.h`,
`conjure/bindings/native_api_entries.h`, `conjure/bindings/call_counters.h`, `conjure/bindings/marshal.h`,
and `conjure/bindings/bindings_error.h` with its `conjure/bindings/bindings_error.inl` status list.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
Usage and complete examples are described in the reference sections below.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Give an application a complete table before the game assembly loads | `app.add_subsystem(std::make_unique<scripting_bindings_subsystem>())` before `initialise()` |
| Fill a table by hand (a tool, a test without an application) | `binding_context` + `fill_native_table(api, context)`, then `wrap_with_counters(api)` |
| Know whether a group is live | `group_available("physics", context)`, `group_compiled("audio")` |
| Count calls per entry (tests, the feature-test scene) | `call_counters()`, `call_count(id)`, `reset_call_counters()`, `native_entry_descriptors()` |
| Read the last failure a script hit | `last_error_code()`, `last_error_message()`, `clear_last_error()` |
| Convert between ABI records and engine types | `marshal.h`: `to_entity` / `from_entity`, `to_uuid` / `from_uuid`, `to_quat` / `from_quat`, `to_transform` / `from_transform`, `read_utf8`, `write_utf8` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The subsystem

`scripting_bindings_subsystem` is an `engine_subsystem` the runtime and the editor add before `initialise()`. Its
`startup` (step 16) builds a `binding_context` from the `engine_context` (world, components, scenes, physics, audio,
assets, input, window, checks, stats, the debug drawer, the game UI runtime, the application, the project, and its
configuration) and fills every bindings-owned slot of the runtime's table, wraps the filled slots in counting thunks
(outside Distribution) and asks the scripting runtime to wrap its own 25 core entries the moment
`script_runtime::initialise` fills them, before the table is validated and before the game assembly loads, so every call
the load makes is counted. `begin_frame` re-wraps only if something refilled the core entries behind the runtime's back,
applies the deferred scene fix-ups, and puts in place the meshes and materials that finished loading since a script
asked for them; `shutdown` stops the wrapping and releases the assets scripts asked for (`script_residency`). Without
the subsystem the bindings-owned slots stay null. The scripting handshake checks only scripting's core entries, and the
managed side counts the unfilled ones (`NativeBridge.MissingEntryCount`, logged at DEBUG), so the game assembly loads
and each facade over a missing entry throws `NotSupportedException` when called. That is why `conjure_runtime` adds it
unconditionally when the module is built.

```cpp
#include "conjure/bindings/bindings_subsystem.h"
#include "conjure/engine/application.h"

engine::application_desc desc = {};
desc.config = engine::engine_config::headless_defaults();
desc.config.scripting.enabled = true;
desc.config.scripting.useNullHost = true;     // the C++ fake of the managed side: no .NET needed
engine::application app(std::move(desc));
app.add_subsystem(std::make_unique<bindings::scripting_bindings_subsystem>());
CONJURE_TRY(app.initialise());                // every slot is non-null at the handshake
```

### Gameplay Calls

The following six entries in `native_api.inl` cross from the managed SDK into the engine.

| Entry | Contract |
|---|---|
| `physics_ignore_collision` | Set or clear a pair of entity trees. |
| `physics_sleep` | Queue sleep for a body. |
| `physics_shape_cast_all` | Take a shape query and return the count found within the binding buffer. Write up to the caller's capacity. |
| `audio_fade_to` | Take an entity, a target volume, and a duration in seconds. |
| `audio_set_group_paused` | Take a group hash and a pause flag. Hash zero selects the master. |
| `scene_keep` | Set or clear a scene root's keep mark. |

The stick helpers use the managed input snapshot. Trigger stays travel in the opposite direction
through collision dispatch. `script_callback::TRIGGER_STAY` uses bit 15 of the callback mask.
See the [C# guide](csharp-api.md#physics-audio-input) for the calls and their timing.

## Filling a table by hand

`binding_context` is a struct of non-owning pointers (`world`, `components`, `scenes`, `physics`, `audio`,
`assets`, `assetDatabase`, `input`, `window`, `renderer`, `debugDraw`, `checks`, `modules`, `scripting`, `stats`,
`time`, `renderDefaults`, `app`, `ui`, `project`, `config`, `meshAssignments`); `binding_context::from(engine_context)`
fills it from an application, except `meshAssignments`, which the subsystem owns and sets itself. The
`time` group's one entry, `time_set_scale`, needs `app`: it asks the application for the next frame's time scale
(`application::request_time_scale`), so `group_available("time", context)` is false without one. The `ui` group
needs `ui`, the game UI runtime (`engine_context::ui`), and is false without it. `save` needs `config`, `application`
needs `app` and `config`, and `window` needs `config` and, outside the editor, a `window`.
`fill_native_table(api, context)` writes every bindings-owned slot of a `conjure_native_api`: the real entry when the
group's services are present and compiled, `stubs::stub_thunk` otherwise, so the table is always complete and a call
into a missing group answers `NOT_SUPPORTED` naming the entry.

`wrap_with_counters(api)` installs, besides the counting thunks, four interposers over core entries:

| Slot | What the interposer adds |
|---|---|
| `query_end` | once the scope has closed and the runtime flushed its deferred commands, applies the scene fix-ups the locked entries queued |
| `component_add` | checks a `LocalTransform` payload first (below); then, for the active scene's `Parent` component on an entity without one, marks the entity with `scene::expect_reported_parent_edit` before forwarding, then reports the write |
| `component_remove` | the same for removing the `Parent` component of an entity that has one |
| `component_set` | checks a `LocalTransform` payload first (below); then forwards; a set of a live `Parent` fires no scene observer, so the hook reads the old link first and, when the write succeeded, calls `scene::repair_reported_parent_write` and reports the write |

Before anything else, `component_add` and `component_set` check a `LocalTransform` payload, also for an entity reserved
in the open query scope, before the core entry applies or queues it. Position and scale must be finite and the rotation
usable: finite, and longer than 1e-6. A refused write records `INVALID_ARGUMENT` with the field and its value, for
example "component_set: rotation (0, 0, 0, 0) is not a rotation", and is counted once without reaching the core entry. A
usable rotation that is not of unit length is normalised in a copy; the payload is copied before it is read, so the
script's pointer need not be aligned. The core entries record no error of their own for a missing or duplicate
component, so the C# side uses this message only when the status is `INVALID_ARGUMENT` and the message names this entry,
and the hook clears an earlier error of the same entry when the core entry fails: a refusal earlier in the frame is
never given as the reason for a later failure.

The `Parent` handling of the three component hooks acts only on the main thread, with a world and an active scene, and
only for that scene's `Parent` component; every other write that passes the pose check is forwarded untouched. An
unlocked world fires the scene's observer inside the forwarded call, a locked one at the flush, and the mark makes the
scene repair the edit without its own C++-worded WARN ([raw parent
edits](../../scene/guides/scenes-and-hierarchy.md#raw-parent-edits)). A set takes the
entity off the old parent's list at once and leaves the new link to the same repair, also in an open query scope and
after a deferred move.

With the .NET host the managed side reports a successful write, because it knows which script's callback is running: one
warning for each script type of a loaded assembly. A caller of the table without that host gets the hook's own warning,
once per frame.

The call is idempotent: a slot that already points at its thunk is left
alone, and each interposer is re-installed over whatever it already covered, so a second call neither double-counts
nor chains a hook behind itself. In Distribution only the four interposers are installed.
`is_scope_hook_installed(api)` tells whether the `query_end` interposer is in place; it turns false when the core
slots were refilled without a wrap, the signal to call `wrap_with_counters` again.

> [!IMPORTANT]
> Fill the table before `script_runtime::initialise`: the subsystem's startup refuses a table with a null
> bindings-owned slot (`TABLE_INCOMPLETE`), the handshake validates size, version, hash and the core entries, and
> the managed side caches the pointers. Re-filling later only takes effect after a runtime re-initialisation.

**Debug drawing.** `diagnostics_draw_line`, `_box`, `_sphere` and `_text` check their arguments before they look for a
drawer, so a mistake is `INVALID_ARGUMENT` in every build: a vector or duration that is not finite, a negative duration
or radius, or a box rotation that the pose rule above refuses. A usable box rotation that is not of unit length is
normalised, and a null one is the identity. A valid call without a drawer (rendering disabled or compiled out, or a
Distribution build) succeeds and draws nothing. Colours arrive packed, so `Diagnostics.Draw.Pack` checks the channels in
C#.

## The status protocol

Every entry returns `int32_t`: `>= 0` is success (0, a count, a bool or a needed buffer length) and `< 0` is
`-bindings_error`; entries that return `uint64_t` return 0 on failure. The codes (`bindings_error.inl`, read by
the C# generator): `NOT_SUPPORTED`, `ENTITY_NOT_ALIVE`, `COMPONENT_MISSING`, `INVALID_ARGUMENT`, `STRUCTURE_LOCKED`,
`WRONG_THREAD` and the rest of the 20 (`bindings_error_name()` spells each). The last four answer the `ui` group:
`READ_ONLY`, `INSTANCE_NOT_ALIVE`, `CONTRACT_MISMATCH` and `KIND_MISMATCH` ([below](#the-ui-group)). `fail()`
formats `"<entry>: <detail>"` into a 512-byte main-thread buffer without allocating; `diagnostics_last_error`
hands it to C#, where `NativeCheck.ThrowIfFailed` maps codes to exceptions. Array entries follow the count
protocol: a capacity of 0 asks for the count, a larger capacity fills the caller's buffer completely.

> [!WARNING]
> Every bindings-owned entry asserts the main thread and fails softly with `WRONG_THREAD` elsewhere. Managed code runs
> inside the `EXCLUSIVE` scripting systems, so a correct host never hits it; a tool calling entries from a job does.
> The core entry `log_write` is the exception: a script may log from any thread.

## Call counters

Outside Distribution each slot is a `counting_thunk<Id, Ret(Args...)>::invoke` that increments
`call_counters()[Id]` and forwards. `native_function_id` has one enumerator per line of the native table
(`NATIVE_FUNCTION_COUNT` in total). `native_entry_descriptors()` lists the group, name, signature, ID, and ownership.
Use `function_name(id)` and `find_function("transform_set_local")` to translate between IDs and names.
`is_bindings_owned(id)` distinguishes the bindings entries from scripting's 25 core entries.
C# scripts can read a counter with `Diagnostics.CallCount`.

One counter is shared across threads: `log_write`, the core logging entry, which a script may call from a worker while
the main thread logs too. Its increment, read and reset are atomic, so its count is never lost, but read it through
`call_count(id)` while scripts can log and from the raw span only when no writer runs. The other counters stay
main-thread only, and the table as a whole is never one snapshot.

The counters show which entries the feature-test sample's scripts reach. A few entries no clean run can reach are
listed, each with a one-line reason, in `tests/binding_exclusions.json`; the bindings tests check that every name in
it is a real entry. An entry a run does call must not be listed there: the feature-test scene test runs the sample
for 600 frames and fails if any entry outside the list was never called, or if a listed one was.

```cpp
bindings::reset_call_counters();
CONJURE_TRY(app.step_frame());
const bindings::native_function_id id = bindings::find_function("transform_set_local");
CHECK(bindings::call_count(id) > 0);
```

## Marshalling

`marshal.h` holds the layout contract between the C ABI records of `conjure/scripting/native_api.h` and the
engine's types, checked with `static_assert`s: `to_entity(uint64_t)` / `from_entity(entity)` (index and
generation packed), `to_uuid` / `from_uuid`, the `vec2` / `vec3` / `vec4` / `quat` / `mat4` / `transform`
conversions (`quat_storage_is_xyzw()` pins the x, y, z, w storage the mirrors rely on), `read_utf8` /
`write_utf8` for strings with the count protocol, `write_entities` for entity arrays, `rgba_to_color` and
`structural_guard`, which decides whether a structural request is applied now or deferred into the runtime's
command buffer because a query scope holds the world locked.

## The save, application, window, and mesh entries

Slots 157 to 170 cover the seven save, application, and window calls in `entries_game.cpp` and the
seven mesh calls in `entries_mesh.cpp`.

| Entries | What they do |
|---|---|
| `save_get_directory(utf8, capacity)` | the folder of the game's saves, which the entry never creates: `.conjure/play-data` in the project for the editor's Play, `Games/<project name>` in the user's configuration folder otherwise; a name that is no plain folder name becomes a readable part and a hash |
| `application_quit()` | asks the application to quit, or in the editor asks for the end of Play |
| `window_get_state(width, height, fullscreen)`, `window_get_title(utf8, capacity)` | the window's logical size, fullscreen state, and title; in the editor the project's defaults |
| `window_set_title(utf8, length)`, `window_set_size(width, height)`, `window_set_fullscreen(fullscreen)` | change the window and return 0; in the editor they check the value, change nothing, and return 1, and the C# `GameWindow` then keeps the value until Stop |
| `render_mesh_exists(entity)` | 1 when the entity has a Mesh Renderer, also a switched-off one, else 0 |
| `render_mesh_get_asset(entity, slot, out)`, `render_mesh_set_asset(entity, slot, value)` | the mesh (slot -1) or one of the eight materials (0 to 7) as a `conjure_uuid`; the null id clears the slot at once |
| `render_mesh_get_shadow(entity, shadow)`, `render_mesh_set_shadow(entity, shadow, enabled)` | whether the object casts (0) or receives (1) shadows |
| `render_mesh_get_colour(entity, out)`, `render_mesh_set_colour(entity, value)` | the linear colour the materials are multiplied by; every channel must be finite |

`render_mesh_set_asset` loads in the background: the object keeps its old mesh or material until the new one can be
drawn, and `render_mesh_get_asset` answers the old id until then. An id no source knows is `NOT_FOUND`, one of another
type `ASSET_TYPE_MISMATCH`, and a load that fails leaves the old one in place. A later request for the same slot
replaces the waiting one. Switching the component off or removing it cancels what still waits.

## The ui group

The game UI uses slots 139 to 156 and slot 171, counting from zero. Call these on the main thread.
The instance argument carries a `ui::instance_handle` as a `uint64_t`.

| Entries | What they do |
|---|---|
| `ui_is_alive(instance)`, `ui_matches(instance, contractHash)` | 1 or 0; 0 for a dead instance, with nothing recorded as an error |
| `ui_find_registered(utf8Name, length)` | the instance the registry registered under the name, 0 for none (no error) |
| `ui_get_bool` / `ui_set_bool`, `ui_get_i32` / `ui_set_i32`, `ui_get_f32` / `ui_set_f32`, `ui_get_colour` / `ui_set_colour` (`conjure_vec4`), `ui_get_asset` / `ui_set_asset` (`conjure_uuid`) | read or stage one member value: `(instance, contractHash, member, ...)` |
| `ui_get_string(instance, contractHash, member, utf8, capacity)`, `ui_set_string(..., utf8, length)` | the same for a `STRING` member, reading with the needed-length protocol of `write_utf8` |
| `ui_subscribe(instance, contractHash, member, managedSlot, managedGeneration, outSubscription)`, `ui_unsubscribe(subscription)` | start or end a subscription to an event or property member |
| `ui_show_screen(instance)` | make the instance the shown screen at the next publication |
| `ui_present(instance, operation)` | 0 pushes a modal, 1 pops the top modal, 2 pops only a matching top modal, and 3 hides the instance |

- The contract hash rule: every value entry and `ui_subscribe` pass the contract hash of the C# facade that was
  generated for the document, and the entry compares it with the instance's before it reads the member index. A
  different hash is `CONTRACT_MISMATCH` and writes nothing, so a facade generated from an older version of the
  document never reads or writes a member by the wrong index. An index past every member is `INVALID_ARGUMENT`.
- A get checks the member's stored kind first: another kind is `KIND_MISMATCH` (`"member <i> is <kind>, not
  <kind>"`) and leaves the caller's output untouched. A set of another kind is refused by the store with the same
  status and leaves the value as it was.
- A write to an `OUTPUT` member is `READ_ONLY`: only the document writes those. A handle that names no live instance
  is `INSTANCE_NOT_ALIVE`.
- The string cap: `ui_set_string` refuses a value over `ui::MAX_STRING_BYTES` (64 KiB of UTF-8) with
  `INVALID_ARGUMENT` and keeps the old value; 64 KiB itself is accepted.
- Writes are staged with the origin `BACKEND` and published together at the next publication; a read sees this
  frame's earlier writes at once.
- Subscriptions: `ui_subscribe` stores the managed slot and generation the C# dispatcher gave it and writes a
  non-zero subscription id. Ending one that is already gone succeeds. When the instance is destroyed, each of its
  subscriptions comes back once as a `RELEASED` record in the next dispatch, carrying that slot and generation, so
  the managed side frees it ([game UI events](../../scripting/guides/hosting-and-hot-reload.md#game-ui-events)).

`map_error` passes the UI runtime's own codes through: `INSTANCE_NOT_ALIVE`, `CONTRACT_MISMATCH`, `READ_ONLY` and
`KIND_MISMATCH` keep their names, an unknown member is `INVALID_ARGUMENT`, a missing context `NOT_FOUND` and a wrong
thread `WRONG_THREAD`; anything else, a full queue included, is `INTERNAL`. Without a UI runtime every entry is the
`NOT_SUPPORTED` stub. The C# side of the group is in [The C# API](csharp-api.md#the-game-ui).

From the bindings tests, over a table filled with a UI runtime in the context (`tests/bindings/test_ui_bindings.cpp`):

```cpp
uint64_t first = 0;
REQUIRE(api.ui_subscribe(rig.handle(), rig.contract, UI_BINDINGS_PAUSE_CLICKED, 11, 3, &first) == 0);
CHECK(first != 0);

// The event's index is only valid under the facade's contract.
uint64_t refused = 5;
CHECK(
  api.ui_subscribe(rig.handle(), rig.contract ^ 1u, UI_BINDINGS_PAUSE_CLICKED, 13, 1, &refused)
  == to_status(bindings_error::CONTRACT_MISMATCH)
);
CHECK(refused == 5);

// Ending one twice succeeds both times.
CHECK(api.ui_unsubscribe(first) == 0);
CHECK(api.ui_unsubscribe(first) == 0);
```
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `class scripting_bindings_subsystem final : engine_subsystem` | the one subsystem to add; `is_filled()` |
| `class script_residency { holds(uuid), clear(), size() }` | the asset handles scripts hold through `asset_load` |
| `struct binding_context { ...; static binding_context from(const engine_context &) }` | the services the entries reach |
| `result<void> fill_native_table(conjure_native_api &, const binding_context &)` | fill every bindings-owned slot |
| `void wrap_with_counters(conjure_native_api &)` / `bool is_scope_hook_installed(const conjure_native_api &)` | counting thunks, the `query_end` interposer and the three component write hooks |
| `bool group_available(string_view, const binding_context &)` / `bool group_compiled(string_view)` | per-group availability |
| `span<u32> call_counters()` / `u32 call_count(native_function_id)` / `void reset_call_counters()` | the counters |
| `span<const native_entry_descriptor> native_entry_descriptors()` / `function_name(id)` / `find_function(name)` | the entry list |
| `bindings_error last_error_code()` / `string_view last_error_message()` / `void clear_last_error()` | the status protocol |
| `bindings_error map_error(const core::error &)` / `string_view bindings_error_name(bindings_error)` | engine errors to statuses |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [The C# API](csharp-api.md), [Hosting, the native API and hot reload](../../scripting/guides/hosting-and-hot-reload.md)
- C++ guide: [The frame, layers and time](../../engine/guides/frame-layers-and-time.md) (subsystems)
- 🛠 Handbook: [Bindings module](../../bindings.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
