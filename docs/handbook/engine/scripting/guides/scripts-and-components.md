[Engine](../../../engine.md) → [Scripting](../../scripting.md) → [Scripting](index.md)

# Scripts, components and the runtime
<!-- doc-template:guide -->

|---|---|
| Name | Scripts, components and the runtime |
| Module | Scripting |
| `#include` | `conjure/scripting/script_class_registry.h`, `conjure/scripting/script_component.h`, `conjure/scripting/script_fields.h`, `conjure/scripting/script_runtime.h`, `conjure/scripting/script_system.h` |
| Overview | [Scripting](../../scripting.md) |

<!-- doc-content:purpose:start -->
How scripts are attached to entities, how their fields are read and written, how the runtime runs them through
the frame, and what the store and the class registry hold. Headers: `conjure/scripting/script_runtime.h`,
`conjure/scripting/script_component.h`, `conjure/scripting/script_class_registry.h`,
`conjure/scripting/script_fields.h` and `conjure/scripting/script_system.h`. Everything is in `namespace
conjure::scripting`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/scripting/script_runtime.h"

using namespace conjure;

core::result<void> give_player_script(scripting::script_runtime &runtime, ecs::entity player) {
    CONJURE_TRY_ASSIGN(const core::json::document fields, core::json::document::parse("{\"hp\": 4}"));
    const scripting::script_entry_id id =
      runtime.add_script(player, scripting::script_name_hash("Game.Player"), fields.root());
    if (!id.is_valid()) {
        return core::error(core::error_code::INVALID_STATE, "player is dead or carries too many scripts");
    }
    // In PLAY mode the instance exists after the next flush (run_phase flushes; so do the systems).
    runtime.flush_pending();
    CONJURE_TRY_ASSIGN(const core::json::document live, runtime.collect_entry_fields(id));
    CONJURE_TRY_ASSIGN(const core::json::document ninety, core::json::document::parse("90"));
    return runtime.set_field(id, scripting::script_name_hash("hp"), ninety.root());
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Register the component type once | `register_script_component(registry)` |
| Attach a script to an entity | `runtime.add_script(entity, classHash, fieldsJson)` |
| Remove one | `runtime.remove_script(entity, entryId)` |
| List an entity's scripts | `runtime.scripts_of(entity)`, `runtime.entry(id)` |
| Read a script's fields (inspector) | `runtime.collect_entry_fields(id)` |
| Write one field | `runtime.set_field(id, fieldHash, value)` |
| Switch one script on or off | `runtime.set_entry_enabled(entity, index, enabled)` |
| Save / load all scripts of an entity as JSON | `runtime.serialize_entity_scripts(entity)` / `deserialize_entity_scripts(entity, value)` |
| Start and stop play | `runtime.set_mode(script_mode::PLAY)` / `set_mode(script_mode::EDIT)` |
| Run the phases by hand (tools, tests) | `runtime.run_phase(script_phase::UPDATE, deltaTime)`; `flush_pending()` |
| Hand contacts to scripts | `runtime.set_collision_source(fn)` or `dispatch_collision_events(events)` |
| Hand the game UI's events to scripts | `runtime.set_ui_event_source(&source)` (a `ui_event_source`), or `dispatch_ui_events()` |
| Give scripts the time scale the next frame runs at | `runtime.set_time_scale_source(fn)` |
| Add the seven script systems to the scheduler | `register_script_systems(scheduler, runtime, reloadController)` |
| Look up a class or a field | `runtime.classes().find(hash)`, `script_class_info::find_field(name)` |
| Convert fields between JSON and the blob | `json_to_blob(...)`, `blob_to_json(...)`, `field_blob_writer`, `field_blob_reader` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The component and the store

`script_component {u32 setHandle}` is 4 bytes and points into the runtime's `script_store`. A `script_set` is the
entity plus up to `MAX_SCRIPTS_PER_ENTITY` (8) `script_entry {classHash, managedSlot, fields, flags}` values;
`script_entry_id {setHandle, entryIndex}` names one. The component registers with hooks that deep-copy the set
on copy, free it on destruction and write / read the set as `{"scripts":[{"class","hash","fields"}]}` JSON (a
switched-off script also has `"enabled": false`, a missing one is on), so
every ECS path (archives, prefabs, scene files, snapshots, `duplicate_subtree`) carries scripts without
aliasing a store entry. `script_entry_flags`: `STARTED` (`OnStart` ran), `FAULTED` (a callback was disabled
after three consecutive faults, or every callback because `OnCreate` threw; logged as a WARN either way),
`CLASS_MISSING` (no class for the hash in the active registry; the JSON is preserved), `CREATED` (`OnCreate` returned,
so a reload runs `OnReload`), `INACTIVE` (the instance sleeps), and `SWITCHED_OFF` (the script's own saved switch).

Each object can have one entry per exact script class. The set checks the full class name's hash before
the eight-entry limit, even for missing, disabled and queued scripts. A derived class has its own hash.
`script_runtime::has_script` includes additions waiting for a query to close and honours earlier removals.
A duplicate returns an invalid entry ID. The native `script_add` call reports `SCRIPT_ALREADY_ATTACHED`
(−18), which `Entity.AddScript<T>()` turns into an `InvalidOperationException`.

A prefab root reserved during a query can already have scripts that become known only at the flush.
Its own entry wins and the runtime logs one error for the staged duplicate. Loading an older file keeps
the first entry and warns once per repeated class on that object. Loading leaves the file untouched.
When a connected prefab gains a class already added on a copy, the copy's values become overrides.

A scene or prefab that loads on a worker does not touch that store. Its sets go into a separate table of immutable sets,
which the parsed archive owns until it is destroyed, and spawning copies one into a new set of the store on the main
thread. One bit of the handle says which table it names. Each table holds up to `script_store::MAX_SETS` (524,288) sets;
the copies a Play snapshot makes count as live ones. When the store is full, one ERROR gives the limit, and the copy
that asked has no scripts. A load that the main thread runs itself, because it waits for it, uses the store directly. No
script callback runs for a set that is only being read.

The set lives in the runtime's store, so the hooks need a live runtime: without one, writing a component that has
a set fails with `INVALID_STATE` rather than saving an empty script list, and reading one fails the same way.

> [!CAUTION]
> Never copy a `script_component` by hand into another entity: two entities would own one set. Go through the
> ECS (archives, `scene::duplicate_subtree`, `add_script`), whose copy hook clones the set.

## Modes and the frame

In `script_mode::EDIT` the JSON is authoritative and no managed instance exists; in `PLAY` the live instances
are authoritative and the JSON is a snapshot refreshed on demand. `set_mode(PLAY)` creates every entry of the
attached world in one batch (`OnCreate` for each), `set_mode(EDIT)` destroys them with `OnDestroy` and clears
`STARTED` and `FAULTED`, so the next play runs `OnStart` again.

A script runs while its own switch is on and its entity is active. `set_entry_enabled(entity, index, enabled)` sets the
saved switch, and C#'s `Enabled` sets it through `set_slot_enabled(slot, enabled)`, also inside `OnCreate`. The switch
reads back at once. `OnEnable` or `OnDisable` runs at the next activity point, as after a change of the entity:
the end of the phase that made it, else the next flush, phase start, or collision dispatch. An instance made switched
off gets no `OnEnable` until it is on, and its `OnStart` waits for that too.

Unloading a scene destroys the scripts on the outgoing subtrees.
The engine calls `destroy_entities(entities, true)` for the
unloading entities just before the scene goes: an active instance gets `OnDisable`, then every one gets `OnDestroy`
with its entity still alive, and the scripts of every other entity keep running untouched. Only when the unload
leaves nothing alive does it call `destroy_all(true)` instead.
A [kept root](../../scene/guides/scene-files-and-prefabs.md#keep-a-root-across-loads)
and its children keep their instances across replacement. Clearing a keep mark in `OnDestroy`
affects the next transition. The engine retains assets referenced by fields through the outgoing callbacks.
A script remains responsible for balancing any explicit load with a release.

### Script Asset Fields

Before creating instances, `script_asset_holds::prepare` collects the asset IDs in their fields and lists. It
submits each level of nested prefabs together, visits a given asset once per pass, and shares a deadline across
the initial batches. A slow load can still be pending at `OnCreate`. A scene ID never requests a level or its
dependencies through this walk. The export follows scene IDs independently.

While scripts run, changes to fields and lists request assets asynchronously. The scripting subsystem updates
its holds at the beginning and end of a frame. In particular, it sees changes reported by managed EndFrame,
including edits inside a list. To defer a large asset, leave the field empty and assign it when needed.
Avoid putting it in an initial list or a prefab reached from another field.

During a replacement, the subsystem retains the holds through the last `OnDestroy`, even for objects spawned
outside the scene roots. It refreshes surviving references before collecting unused assets. An assignment
to a kept object's field during a callback can therefore change which assets stay resident.

### Script Phases

`run_phase(phase, deltaTime)` writes the frame block, makes one managed call for the phase
(`FIXED_UPDATE`, `UPDATE` or `LATE_UPDATE`), force-closes any query scope a script left open (WARN), flushes the
deferred structural requests and runs `flush_pending()` while the phase is still current. `flush_pending`
processes the pending destroys (`OnDestroy`, entity destruction) and creates (`OnCreate`) until the queues are
empty. `dispatch_collision_events(events)` builds one record per participating script that overrides the
callback and sends them in one call; the engine wires `set_collision_source` to the physics world's
`contact_events()`. When a loaded class overrides `OnTriggerStay`, the engine appends
[continuing trigger pairs](../../physics/guides/physics-world-and-queries.md#trigger-stays).
The collision system consumes the previous fixed step's contacts before `OnFixedUpdate`.
In `OnFixedUpdate`, every script sees the same key and button transitions since the last fixed step.
Pause and a zero time scale clear them, so a tap during a pause cannot start a jump on resume.

`register_script_systems(scheduler, runtime, reload)` adds seven systems, all `EXCLUSIVE`, so scripts may change the
world directly:

| System (`script_system.h`) | Phase | Runs |
|---|---|---|
| `scripting.frame_begin` | `FRAME_BEGIN` | the reload controller's tick, then a flush |
| `scripting.collision_dispatch`, then `scripting.fixed_update` | `FIXED_UPDATE` | the previous step's contacts, then `OnFixedUpdate` |
| `scripting.ui_dispatch`, then `scripting.update` | `UPDATE` | the game UI's events, then `OnUpdate` |
| `scripting.late_update` | `LATE_UPDATE` | `OnLateUpdate` |
| `scripting.frame_end` | `FRAME_END` | a flush, then `flush_saved_data(false)` |

`flush_saved_data(force)` lets the C# `Save` write the settings a script changed: at most once a second from the frame
end, and at once when forced, which the engine does after a scene loaded, before one unloads, and when Play ends.

None of them runs while the engine is `PAUSED`, so the game UI's events stay queued in their source until play
resumes. The runtime and the controller must outlive the scheduler; a second call on one scheduler returns
`NAME_CONFLICT` and adds nothing.

### Game UI events

`scripting.ui_dispatch` calls `dispatch_ui_events()`, which takes one `ui_event_batch {records, payload}` from the
installed `ui_event_source` and hands it to the managed side in one `dispatch_ui_events` call. The engine installs the
game UI's event queue with `set_ui_event_source(&source)` (non-owning; `nullptr` uninstalls it), so this module needs
no UI code. The order a script sees in a frame:

1. The source's `take_ui_events()` answers the deliveries queued since the last call, in delivery order, one record
   per occurrence and live subscription: `PENDING`, or `RELEASED` for a subscription whose instance has gone.
2. An entity that a native system enabled or disabled since the last phase gets its `OnEnable` or `OnDisable`
   before any handler runs.
3. The managed call runs inside the `UPDATE` phase, so a handler may open a query scope: every `PENDING` record's
   handler runs in record order, and the managed side writes each record's status
   ([the statuses](hosting-and-hot-reload.md#game-ui-events)). A negative result is logged as a WARN.
4. Any query scope a handler left open is force-closed and the deferred structural requests are flushed.
5. The source's `ui_events_dispatched(records, result)` gets the records with their statuses, and the number of
   handlers that returned.
6. `scripting.update` runs `OnUpdate`, so a handler's writes are in place before the frame's updates read them;
   its flush then processes the creations and destructions the handlers queued.

No source, or an empty batch, makes no managed call and no `ui_events_dispatched` call. A runtime that is not ready
makes no managed call either: it reports `NOT_INITIALISED` as a negative `result`, and every status stays as the
source wrote it. The call allocates nothing. Nothing may install or uninstall a source from inside that source's own
dispatch.

### The pending time scale

`set_time_scale_source(fn)` installs the function that answers the scale the next frame runs at; the engine binds
`engine::application::pending_time_scale()`. The runtime copies its answer into the frame block's
`pending_time_scale`, which C#'s `Time.TimeScale` reads, at the start of `flush_pending`, `run_phase`,
`dispatch_collision_events` and `dispatch_ui_events`. An `OnCreate` that the editor's Play runs therefore reads the
scale its session starts at, even when a Stop and a Play share one frame. The `OnDisable` and `OnDestroy` that
`destroy_all` and a reload run read the field as last written, and an empty function (the default) leaves it
alone. The field itself is described in [the frame block](hosting-and-hot-reload.md#the-frame-block).

> [!WARNING]
> Scripts run on the main thread inside those systems, and every managed call may call back in: `OnCreate` may
> destroy its own entity, `OnDestroy` may spawn scripted entities. Never hold a `script_set *` or
> `script_entry *` across a managed call; re-fetch through `entry(id)`.

## Entities, names and destruction

`request_entity_destroy(entity)` (what `Entity.Destroy()` does) destroys an entity with live scripts at the next
flush, after `OnDestroy` ran with the entity alive; one without scripts is destroyed now, or through
`deferred_commands()` while the world is locked. `set_entity_name`, `entity_name` and `find_entity_by_name` are
what the core `entity_*` entries call for `Entity.Create(name)`, `Entity.Name` and `Entity.Find(name)`. An
`entity_name_source` installed with `set_entity_name_source` answers them while its `keeps_names_of(world)` is true
for the attached world; the bindings install one over the active scene's `name` component, so a name a scene file
authored is found, and `find_entity_by_name` returns the first match in world order (the order the entities sit in
the world, neither creation nor hierarchy order). Without a source the runtime's own small table answers, so the two
calls work with the ECS alone; `find_entity_by_name` then returns any live match. A name in that table lives as long
as its entity: removing the entity's scripts keeps it, and every destroy path (native, `Entity.Destroy()`, command
buffers, scene unload) forgets it through an observer of the attached world.

`remove_script(entity, id)` removes one entry and runs its `OnDestroy`; an id that does not belong to that
entity's script set is ignored.

## Fields

A class's fields are described by `script_field_info {hash, name, kind, elementKind, defaultValue, meta}` with
`script_field_kind` (`BOOL`, `INT32`, `INT64`, `FLOAT`, `DOUBLE`, `STRING`, `VEC2`, `VEC3`, `VEC4`, `QUAT`, `COLOR`,
`ENTITY`, `ASSET`, `ENUM`, `LIST`,...). Fields cross the boundary as the blob of `script_fields.h`:
`field_blob_writer` (`begin`, `write_int32`, `write_float`, `write_string`, `write_entity`,..., `finish`) and
`field_blob_reader` (`next(field)`, `validate(blob)`) are the primitives, `json_to_blob(class, json, buffer)`
and `blob_to_json(class, blob)` the conversions, `is_value_compatible` the type check `set_field` performs
(`INVALID_ARGUMENT` on a mismatch). `field_value(field, own)` answers what a script starts with: the entity's own value
where it fits, else the class default. `remap_entity_fields_json` rewrites `ENTITY` fields (and lists of them)
through a map, which is how archives and prefabs keep script references pointing at the copied entities.

JSON has no number for an infinity or NaN, so a `FLOAT`, a `DOUBLE`, each component of a `VEC2`, `VEC3`, `VEC4`,
`QUAT` or `COLOR`, and each element of a list of them use the spellings of
[Reflection](../../core/guides/reflection.md#json-in-and-out), both ways:

| Value | In the fields' JSON |
|---|---|
| +infinity | `"inf"` |
| -infinity | `"-inf"` |
| NaN | `null` |

- `blob_to_json` writes these, so collecting a script that holds an infinity (for the inspector, a save or a hot
  reload) never hands one to the JSON writer.
- `json_to_blob` and `is_value_compatible` take a number or one of the three, exactly as spelled. A `null` float is
  NaN, not the field's default.
- Any other string (`"Infinity"`, `"nan"`, `"inf "`) does not fit: `set_field` refuses it with `INVALID_ARGUMENT`,
  and `json_to_blob` writes the field's default instead, with a WARN naming the field. A vector with one such
  component falls back as a whole.
- Only the float kinds take the spellings: `"inf"` in an `INT32` field does not fit either.

> [!NOTE]
> The class defaults the managed side registers do not use the spellings yet: a C# default of NaN reaches
> `script_field_info::defaultValue` as 0, and an infinity as the largest finite value of its type.

`FLOAT` fields, vectors, colours, quaternions and lists of them are stored in the short form of [an `f32` in
JSON](../../core/guides/json.md#numbers): in the defaults the class registers, in what `blob_to_json` collects and in a
save. A save shortens the long decimals an older file still holds, for fields the class describes. The registry keeps
the default of a `DOUBLE` field as a real, also when it is whole (`5.0`); `field_numbers` gives any value of a field its
numbers that way. In a save, `DOUBLE` fields,
fields the class does not describe and every field of a class that is not loaded keep their numbers as they are. With
the class not loaded, an instance saved lately can therefore show an override against an older prefab although the
values are the same; it goes when the class loads or the prefab is saved.

An entry whose class is not loaded (the null host, a class missing from the assembly) keeps the class's name in
`script_entry::className` and saves it as `"class"`. `"hash"` decides which class it is: a name that does not fit it is
dropped when the entry is read.

Without the class's description, marks say which top-level fields hold entity ids. Loading a scene or a prefab sets
them: a file writes each reference as an archive-local id, a number no other field kind writes, and
`find_archive_references` finds those before they become live ids. One in a list proves the list, whatever stands beside
it. An assembly load that takes a class or a field away sets them too, and `add_script`'s `entityFields` argument
sets them by hand.

A scene or prefab saves a reference to a deleted entity or one outside the file as null. A copy or Undo in the same
session keeps outside references. An older file may hold a session id. It loads as null and the next save writes
null. Without a class, a mark or an archive-local id in the list, an old number could be ordinary data, so it stays
as it is until the class loads. If the class first loads later in the same session, the runtime checks the unmarked
numbers once, before it creates instances. It clears old ids in entity fields and lists, keeping ordinary numbers
and values edited since the file opened. This changes the in-memory copy. Only a save changes the file.

When comparing a prefab instance with its asset, a script reference to a live entity outside the instance counts
as an override. Apply writes null for that reference in the prefab file. A dead target compares as null. If a
missing class left a mark on a null reference or a non-empty list of null references, the comparison ignores
that mark. The script and the file keep their marks.

The JSON form names fields as `"entityFields"`, sorted, only when there is at least one: a field with references that no
loaded class describes, and a described one that holds a real id (not null, not archive-local). Undo, a restore or a
copy may read a live entry's text back after a reload took the class away, and then nothing else tells such an id from a
number. A scene file written with its classes loaded needs no mark for a field the class describes.
`remap_marked_entity_fields_json` rewrites each one the class does not describe. It treats a number as one entity and an
array
element by element (an element that is not a number becomes the null entity). On read an empty array marks nothing;
`null`, any other non-array, or a name that is not a string or is empty fails with `INVALID_ARGUMENT` and leaves the
marks as they were.

Two limits remain. A field whose type changed in the code follows its new type: when an `Entity` became a `long`, a save
does not renumber the file's number, and changed back later, the field may name another entity. And a file written
before entries kept their class's name can hold an empty `"class"`: while the class is not loaded, a prefab instance and
its asset can differ in that name, and the instance shows an override until the class is loaded and the file is saved
again.

## The class registry

`script_class_registry` holds `script_class_info {hash, fullName, callbackMask, fields}` for every class the
loaded assembly registered (`has_callback(script_callback::UPDATE)`, `find_field(hash)`). A load stages classes
(`begin_staging`, `stage_class`, `stage_field`) and commits them atomically, so a failed load leaves the running
game untouched; `commit_staging()` without an open staging asserts and keeps the active table, and a class the
managed side registers outside a load is ignored with a WARN. `runtime.classes()` is the committed table;
`script_name_hash(fullName)` is the key.

`initialise(config)` with a `gameAssemblyPath` that does not load returns `ASSEMBLY_LOAD_FAILED` but leaves the
runtime `READY` without an assembly (scenes still load, entries keep their JSON); call `load_game_assembly` again
once the build exists. Only a failure to start the host or to validate the tables leaves it `DISABLED`.
`initialise` fills the core entries of the native table and then calls `on_core_entries_filled` with the whole
table, before it validates the table, before the handshake and before the game assembly loads; the bindings use it
to count those calls. It runs once per `initialise`, never on a load or a hot reload.

## DOD query scopes

`begin_query_scope(typeIds, out)` locks the world and fills `conjure_query_scope` with one `conjure_chunk_view`
per matching chunk (columns in the order asked, `QUERY_MAX_COMPONENTS` at most), which is what C#'s
`ComponentQuery<T>` iterates as `Span<T>`; `end_query_scope(id)` unlocks and flushes `deferred_commands()`, the
buffer the bindings route structural requests into while the world is locked. A scope is refused with
`NOT_IN_PHASE` outside `run_phase` and collision dispatch (`current_phase()` reports `COUNT` then).
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `result<component_id> register_script_component(ecs::component_registry &)` | the component type (returns the existing id on re-registration) |
| `script_runtime(unique_ptr<script_host>)`, `result<void> initialise(const script_runtime_config &)`, `void shutdown()`, `delegate<void(conjure_native_api &)> on_core_entries_filled` | lifetime |
| `void attach_world(ecs::world *)`, `void attach_registry(ecs::component_registry *)` | binding |
| `result<void> load_game_assembly(const path &)`, `reload_game_assembly(const path &)` | assemblies |
| `void set_mode(script_mode)`, `script_mode mode() const` | play and edit |
| `void run_phase(script_phase, f32 deltaTime)`, `void flush_pending()`, `void dispatch_collision_events(span<const collision_event>)`, `void destroy_all(bool callOnDestroy)`, `void destroy_entities(span<const entity>, bool callOnDestroy)` | the frame |
| `void set_ui_event_source(ui_event_source *)`, `void dispatch_ui_events()`; `ui_event_source::take_ui_events()`, `ui_events_dispatched(span<const conjure_ui_event_record>, i32 result)`; `ui_event_batch {records, payload}` | game UI events |
| `void set_time_scale_source(function<f32()>)` | the pending time scale |
| `script_entry_id add_script(entity, u64 classHash, const json::value &fields, span<const string> entityFields = {})`, the same with `string_view className`, `void remove_script(entity, script_entry_id)` | scripts |
| `result<void> set_entry_enabled(entity, u32 index, bool enabled)`, `result<void> set_slot_enabled(i32 slot, bool enabled)`, `bool is_slot_enabled(i32 slot) const`, `bool set_component_enabled(entity, component_id, bool enabled)` | a script's own switch, a component's switch |
| `void flush_saved_data(bool force)`, `void request_play_stop()`, `bool play_stop_requested() const` | writing the game's settings; the end of Play a script asked for |
| `void set_entity_name(entity, string_view)`, `string_view entity_name(entity) const`, `entity find_entity_by_name(string_view) const`, `void set_entity_name_source(entity_name_source *)` | names |
| `result<void> set_field(script_entry_id, u64 fieldHash, const json::value &)`, `result<json::document> collect_entry_fields(script_entry_id)` | fields |
| `result<json::document> serialize_entity_scripts(entity)`, `result<void> deserialize_entity_scripts(entity, const json::value &)`, `void remap_entity_fields(entity, const function<entity(entity)> &)` | JSON |
| `vector<script_entry_id> scripts_of(entity) const`, `const script_entry *entry(script_entry_id) const`, `script_entry_id entry_of_slot(i32) const` | lookups |
| `void request_entity_destroy(entity)` | `Entity.Destroy()` |
| `result<u32> begin_query_scope(span<const u32> typeIds, conjure_query_scope &out)`, `void end_query_scope(u32)` | DOD scopes |
| `const script_class_registry &classes() const`, `script_store &store()`, `script_host_status status() const`, `script_backend backend() const`, `script_runtime_stats stats() const` | introspection |
| `static script_runtime *active()` | the one live runtime |
| `result<void> register_script_systems(ecs::scheduler &, script_runtime &, hot_reload_controller * = nullptr)` | `script_system.h` |
| `u64 script_name_hash(string_view)` | `script_class_registry.h` |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Hosting, the native API and hot reload](hosting-and-hot-reload.md), [Archives and serialisation](../../ecs/guides/archives-and-serialization.md), [JSON](../../core/guides/json.md)
- 🛠 Handbook: [Scripting module](../../scripting.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
