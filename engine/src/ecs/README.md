# ecs

The entity component system: archetype storage in 16 KiB SoA chunks, a name-keyed component registry,
queries and typed views, deferred structural changes through command buffers, a stage-packing system
scheduler, typed in-memory archives and JSON serialisation. Static library `conjure::ecs`, namespace
`conjure::ecs`, depends on `conjure::core` only. Binding design: `docs/design/01_ecs.md`; the frame
phases and the module extension records follow `docs/design/09_cross_area_resolutions.md` R1/R2.

## Public headers (`conjure/ecs/`)

| Header | Main types |
|---|---|
| `ecs.h` | umbrella include |
| `log_category.h` | `LOG_ECS` |
| `ecs_error.h` | `ecs_error`, `ecs_error_name`, `make_error` |
| `entity.h` | `entity`, `NULL_ENTITY`, `ARCHIVE_LOCAL_GENERATION`, `entity_remap`, `std::hash<entity>`, `std::formatter<entity>`, the `reflect_kind_override<entity>` (kind `ENTITY`) |
| `component.h` | `component_id`, `component_flags`, `component_ops`, `component_serializer`, `component_info`, `component_mask`, `component_name<T>` / `CONJURE_COMPONENT`, `component_type_cache<T>`, `make_component_ops<T>`, `derive_component_flags<T>`, `default_component_bytes<T>`, `MAX_COMPONENTS` (1024), `MAX_COMPONENT_SIZE` (4096), `MAX_COMPONENT_ALIGNMENT` (64) |
| `component_registry.h` | `component_registry`, `dynamic_component_desc`, `dynamic_field_desc` |
| `archetype.h` | `archetype` (read-only, `spare_chunk_count()` for the parked chunk metadata), `chunk_layout`, `CHUNK_SIZE`, `CHUNK_ALIGNMENT`, `COLUMN_ALIGNMENT` |
| `chunk_view.h` | `chunk_view` |
| `query.h` | `query_desc`, `query`, `QUERY_INLINE_MATCHES` |
| `view.h` | `view<ComponentTypes...>`, `maybe<T>`, `view_access` |
| `command_buffer.h` | `command_buffer` (`clear()` keeps its room, `shrink_to_fit()` returns it), `flush_report` |
| `observer.h` | `component_event`, `component_observer_fn`, `entity_observer_fn`, `observer_id` |
| `world.h` | `world`, `world_desc`, `world_stats`, `iteration_scope` |
| `entity_handle.h` | `entity_handle`, `component_ref<T>` |
| `system_phase.h` | `system_phase` (the R1 list), `frame_info` |
| `system.h` | `system_flags`, `system_desc`, `system_scratch`, `system_context`, `make_system<Ts...>` |
| `component_type_desc.h` | `component_type_desc`, `system_extension_desc`, `describe_component<T>()` |
| `world_hash.h` | `world_hash(const world &)` |
| `scheduler.h` | `scheduler`, `scheduler_desc`, `system_id`, `stage_info`, `system_timing` |
| `entity_archive.h` | `entity_archive` (`without_components` for a module's unload), `archive_entry`, `archive_component`, `archive_options`, `current_bytes` (a component as its type is laid out now) |
| `serialization.h` | `unresolved_components`, `make_default_serializer<T>`, `write_component_json` / `read_component_json`, `write_archive_json` / `read_archive_json`, `component_to_json` / `component_from_json` |

Private files: `entity_allocator.{h,cpp}` (id reservation, the module's only mutex), `chunk.{h,cpp}`
(one block plus out-of-line metadata and column versions), `chunk_pool.{h,cpp}` (RAII over
`core::memory::pool_allocator`, 16 KiB blocks, 64-byte aligned), `observer_table.{h,cpp}`,
`archetype.cpp`, `component_mask.cpp`, `component_registry.cpp`, `query.cpp`, `chunk_view.cpp`,
`world.cpp` (guards, lookups, archetype map, observers, stats, validate, clear),
`world_structural.cpp` (rows, create/destroy/add/remove, flush), `world_archive.cpp` (instantiation),
`command_buffer.cpp`, `system.cpp` (`system_context`, `parallel_for_chunks`), `scheduler.cpp` (execution),
`scheduler_stages.cpp` (edges, topological sort, packing), `scheduler_internal.h`, `entity_archive.cpp`,
`serialization.cpp`, `world_hash.cpp`, `system_phase.cpp`, `ecs_error.cpp`, `log_category.cpp`.

## Using it

This is the native API. Three kinds of code call it directly: the engine's own subsystems (the scene, physics,
audio and renderer components and the systems over them), native modules (a module's components live in the same
chunks as the engine's), and the bindings layer the C# scripts go through.

Games are written in C#, not against this API. `Entity.Create`, `AddComponent<T>` and a struct marked `[EcsComponent]`
reach the same `world` through the native table. At assembly load, `component_registry::register_dynamic` turns that
struct into an ordinary component type, so its rows sit in the same chunks as a C++ component's. The C# side is
described in [C# API](../../../docs/handbook/engine/bindings/guides/csharp-api.md) and [Scripts, components and the
runtime](../../../docs/handbook/engine/scripting/guides/scripts-and-components.md).

The example registers two components the way a native module would, under its own name prefix (the engine's own
components are named `conjure.<module>.<name>`, such as `conjure.renderer.camera`). It then creates an entity
and runs one system over every entity that has both components:

```cpp
namespace example {
    struct position {
        f32 x = 0.0f;
        f32 y = 0.0f;
        f32 z = 0.0f;
    };

    struct velocity {
        f32 x = 0.0f;
        f32 y = 0.0f;
        f32 z = 0.0f;
    };
}
CONJURE_REFLECT_STRUCT(example::position, "example.position", CONJURE_FIELD(x), CONJURE_FIELD(y), CONJURE_FIELD(z));
CONJURE_REFLECT_STRUCT(example::velocity, "example.velocity", CONJURE_FIELD(x), CONJURE_FIELD(y), CONJURE_FIELD(z));
CONJURE_COMPONENT(example::position, "example.position");
CONJURE_COMPONENT(example::velocity, "example.velocity");

// In a function returning core::result<void>; jobs is a core::jobs::job_system, frame an ecs::frame_info.
component_registry registry = {};
CONJURE_TRY(registry.register_component<example::position>());
CONJURE_TRY(registry.register_component<example::velocity>());
world world(registry);
CONJURE_TRY_ASSIGN(const entity body, world.create_entity());
CONJURE_TRY(world.add<example::position>(body, example::position{0.0f, 1.0f, 0.0f}));
CONJURE_TRY(world.add<example::velocity>(body, example::velocity{1.0f, 0.0f, 0.0f}));

// Direct iteration on the calling thread, outside any system.
world.view<const example::velocity, example::position>().for_each(
  [](entity, const example::velocity &v, example::position &p) {
      p.x += v.x;
  }
);

// The same work as a system: the scheduler packs it into a stage with the systems whose access does not
// conflict and runs that stage's systems as jobs.
scheduler scheduler(world, &jobs);
CONJURE_TRY(scheduler.add_system(make_system<const example::velocity, example::position>(
  core::string_id("example.integrate"),
  system_phase::UPDATE,
  [](system_context &context) {
      context.view<const example::velocity, example::position>().for_each(
        [&](entity, const example::velocity &v, example::position &p) {
            p.x += v.x * context.delta_time();
        }
      );
  }
)));
CONJURE_TRY(scheduler.finalise());
scheduler.run_phase(system_phase::UPDATE, frame);
```

Inside a system the world is locked: structural changes such as `destroy_entity` go through
`context.commands()` and are applied when the stage ends. `tests/benchmarks/bench_ecs.cpp` (`ecs.iterate_100k`)
runs the same integrate system over 100,000 entities with `parallel_for_each_chunk`, which splits the matching chunks
into grains of whole chunks and runs the grains on the job system's workers.

A component type is a plain struct named with `CONJURE_COMPONENT` and described with
`CONJURE_REFLECT_STRUCT` (required unless it is a tag, `TRANSIENT`, or registered as an empty type). The second
argument of `CONJURE_REFLECT_STRUCT` is the type's reflected name; by convention it is the component name.
Registration is explicit and per registry; ids are assigned per name in registration order and never
reused, so a stale id can never alias another type and every world on the same registry agrees.

## Behaviour worth knowing

- **Entities.** `entity` is `{u32 index; u32 generation;}`; generation 0 is never issued so all-zero
  memory is `NULL_ENTITY`. Released indices go on a LIFO free list with a bumped generation; an index
  whose next generation would reach `ARCHIVE_LOCAL_GENERATION` is retired for good. `is_alive`,
  `has`, `get` const and `mask_of` on a dead or stale entity return false / nullptr / empty and never
  assert; `destroy`, `add`, `remove`, `set`, `add_raw`, `remove_raw` return `ENTITY_NOT_ALIVE`.
- **Storage.** Every live entity sits in an archetype (the empty one included). A chunk is pure data:
  the entity column at offset 0, then the non-tag columns ordered by descending alignment, each at
  `align_up(previousEnd, max(alignment, 16))`; capacity is the largest row count that fits
  (`chunk_layout::compute`, `ARCHETYPE_TOO_LARGE` when not even one row fits, one `WARN` below 8
  rows). Rows are packed by swap-remove; one drained trailing chunk is kept as a spare, and a new row
  fills the partial chunk ahead of the spare before the spare itself, so only the last used chunk is
  ever partial. Every further drained chunk returns its block to the pool and parks its metadata (the
  `chunk` object with its column versions) on the archetype (`spare_chunk_count()`), where `reserve_row`
  re-attaches it to the next block before allocating a new object, so create/destroy churn allocates no
  chunk metadata once it has reached its peak. Default construction zeroes the cell first so padding
  bytes are deterministic. Archetypes are append-only, so `archetype *` stays valid for the world's
  lifetime and queries cache them (inline up to `QUERY_INLINE_MATCHES` = 16 archetypes, so a query or
  view built per system run allocates nothing in the common case). `world_desc::maxChunkSlabs` caps the
  chunk pool (0 = unlimited); a structural call that needs a chunk beyond the cap fails with
  `OUT_OF_MEMORY` and changes nothing.
- **Structural rule.** Create, destroy, add, remove, `remove_from_all`, `flush`, `clear`, observer
  registration and `scheduler::run_phase` run on the owner thread while the world is unlocked.
  Elsewhere they `CONJURE_ASSERT` and return `WRONG_THREAD`; under an `iteration_scope` (every
  `for_each`, `for_each_chunk`, system stage), inside an observer or inside another structural call
  (the only foreign code there is a component's constructor, destructor or relocation, so one that
  calls back into its world is refused) they assert and return `STRUCTURE_LOCKED`. `set<T>`, `get<T>`
  and the untyped getters are not structural.
- **Observers** fire synchronously inside the structural call: `ADDED` after the value is in place
  (also after a flush payload or an archive copy), `REMOVED` before the data is destroyed and only
  once the move can no longer fail (the destination row is reserved first), destroyed observers
  before the components go. They may only enqueue into the `command_buffer &deferred` they receive;
  the world drains that buffer in a loop once the outermost structural call has finished (1024 passes
  assert: a cycle in caller data), so destroy chains are loops over flushes. An observer may register
  or remove observers: one registered during a delivery is first invoked by the next one. The observer
  table keeps a per-event interest mask, so an event for a component nobody observes costs one bit test
  instead of a scan over every observer slot. `add<T>` / `add_raw` return nullptr when an `ADDED`
  observer's deferred work removed the component again or destroyed the entity.
- **The component switch.** A type registered `SWITCHABLE` can be switched off on one entity and keep its value there
  (`set_component_enabled` on the world and on a command buffer). The state is a tag of its own, `"<name>:off"`, which
  the registry registers with the type, so a switch is a move to another archetype and costs a query nothing. Access by
  id (`get`, `has`, `set`) finds the component on or off. Queries and views go by "on": `with` skips an entity whose
  component is off, `maybe<T>` is null there, `without` excludes it all the same (a loop that adds what is missing must
  not overwrite an off value), and `withoutEnabled` and `including_off()` look past the switch. Observers go by "on"
  too: off fires `REMOVED` while the value can still be read, on fires `ADDED`, and adding, removing, or destroying a
  component that is off fires nothing for it. Removing a component takes its switch along. A tag or a `TRANSIENT` type
  can't be switchable. The flag is no part of the layout: a reload may add it, and one that drops it switches the type
  on in every world.
- **Change detection** is chunk-granular. The world version starts at 1 and is bumped at the start of
  every structural call, every flush and every system run. Non-const spans from `chunk_view`,
  `world::get<T>()`, `get_raw(..., true)`, `component_ref::write()`, `set` and `component_from_json`
  stamp the column; a row moving into or out of a chunk stamps all columns of the chunks involved.
  `changed<T>(since)` visits a chunk when its column version is greater than `since`; a system's
  `since_version()` is the version observed at the start of its previous run, and the chunk views of
  its `context.view<...>()` and `parallel_for_chunks` stamp that run's version (`run_version()`, not the
  current world version, which a structural call or a sibling system may bump mid-run), so it never
  sees its own previous view writes. Its writes through `context.world()` (`get<T>()`, `set`,
  `component_ref::write()`) stamp the current version and may pass its next `since_version()`.
  `world::get<const T>()` on a non-const world does not stamp.
- **Command buffers** record into an arena (payloads moved in, destroyed on apply or `clear()`) and
  own a block of 64 reserved ids, so `create_entity()` returns a real id usable in later commands and
  from job threads. `flush` plans one archetype move per touched entity (add then remove cancels,
  remove then add keeps the new payload, destroy wins), applies archive instantiations first so later
  commands on their roots find live entities, runs destroys last, and skips commands on dead or stale
  entities (`DEBUG` log, `flush_report::skipped`). An entity whose placement or move fails at flush
  (`ARCHETYPE_TOO_LARGE`, `OUT_OF_MEMORY`) has all of its commands counted as skipped and, when it was
  only reserved, its id released with a bumped generation. The plan uses a flush-stamped slot table
  kept across flushes and the world's member plan vector `mFlushPlan` (`world::flush_entry`, payload
  records inline up to `FLUSH_INLINE_PAYLOADS` = 4), used in place and cleared on exit, never moved
  into a local (a vector object costs an allocation under MSVC's debug iterators); `place_rows` uses
  its member undo list `mPlacedScratch` the same way. Both rely on the paths never nesting:
  `check_structural` refuses structural calls from observers, under the iteration lock and from inside
  an open structural call (a component constructor or destructor calling back into its world), and the
  deferred buffer drains only after the outermost structural call has returned. So a warmed-up flush
  allocates nothing of its own (`tests/ecs/test_world_structural.cpp` gates the 7.1 spawn/destroy churn
  at <= 2). `clear()` keeps room for the records as well: a recording that outgrew the arena's 16 KiB
  block leaves the buffer with a single block spanning the blocks the recording used (its bytes rounded
  up to whole 16 KiB blocks, vector-style: at most one block more than it needed; one allocation on the
  next recording, none afterwards). Typed `add<T>`/`set<T>`/`remove<T>` of an unregistered type assert
  and record nothing. Unused reserved ids survive `clear()` and go back to the allocator when the buffer
  is destroyed; a buffer destroyed with pending commands logs `WARN`. The ids of an instantiation that
  never applied (cleared, destroyed, or skipped by a failed flush) were already handed out as roots, so
  `clear()` releases them through `world::release_reserved` with a bumped generation (growing the
  record table first when the world never saw the index) instead of returning them unused; off the owner
  thread `clear()` asserts and leaves them reserved rather than racing on the record table. An untyped
  `add_raw` with no payload records no value: a component the entity already holds at flush keeps its
  value and fires no observer. A record table that cannot grow skips (and counts) every command.
- **Retention.** The scratch above is sized by the peak it has seen and kept for the owner's lifetime:
  the world's flush plan (about 330 bytes per entity the largest flush touched) and placement list, every
  archetype's parked chunk metadata (`spare_chunk_count()`, bounded by its peak chunk count) and every
  command buffer's arena room. `command_buffer::shrink_to_fit()` returns a buffer's room (arena blocks,
  instantiation list) when it is empty and keeps its reserved ids; `scheduler::remove_system` calls it
  on the removed system's buffer and drops its grain buffers and chunk scratch, and `world::clear()`
  releases the plan, the placement list, every archetype's spares and the deferred buffers' room next to
  the chunk pool shrink. Nothing else shrinks: a world that flushed a large command buffer once keeps
  that plan until it is cleared or destroyed.
- **Scheduler.** Systems are packed per phase into stages: Kahn's topological sort over the
  `after`/`before` edges (registration order as the tiebreak; a cycle is `SYSTEM_CYCLE` at `add_system`
  and the system is not added; unknown names are ignored with one `DEBUG` log each, written by
  `add_system` for the system being added and never by later additions or rebuilds), then greedy append-only
  packing where a system joins the current stage when no predecessor is in it, it is not `EXCLUSIVE`,
  and its `writes` touch no member's reads or writes and its `reads` touch no member's writes. A stage
  runs its systems as jobs over a locked world (main-thread systems last on the caller, everything
  inline without a job system or with `parallelSystems = false`), then flushes each system's buffer in
  stage order. `EXCLUSIVE` systems run alone with an unlocked world. `finalise()` builds every phase
  now; `run_phase_filtered` runs only systems whose flags contain the required bits. A system name is
  unique within its phase: `add_system` returns `NAME_CONFLICT` and adds nothing when a live system of
  the phase already carries it (unnamed systems, other phases and removed systems never conflict), so an
  edge never has two systems to choose from, and a null name in `after`/`before` is an unknown name, bound
  to no unnamed system; `find_system(phase, name)` is the lookup. Access sets follow the
  registry (01_ecs.md D15): `add_system` calls `system_desc::resolveAccess` (which `make_system` and the
  engine's module consumer fill), and `finalise()`, `run_phase` and `stages()` call every live system's
  hook again once `component_registry::count()` has grown, then rebuild the phases whose systems gained
  access. A system added before a component it names is therefore packed correctly from the first
  `run_phase` after that component is registered; with an unchanged registry the check is one atomic
  load. The per-stage job
  and main-thread lists live in the phase state (kept at capacity) and the stage jobs complete on a
  `core::jobs::job_fence` held on `run_phase`'s stack (`job_system::schedule(jobs, fence)`, no shared
  counter), so a phase that has run once allocates nothing of its own afterwards, `parallelSystems`
  with a job system included (`test_scheduler.cpp` gates both modes at zero).
- **Calling back in from a running phase.** An `EXCLUSIVE` system (owner thread, world unlocked) may add,
  remove, enable or disable systems, call `finalise()` or `stages()` and run another phase. A change to the
  phase that is running applies from that phase's next run: the scheduler counts the `run_phase` calls in
  progress per phase, `build_stages` leaves a running phase dirty and its stages and timings untouched, so
  the stage loop finishes over the list it started with (a system disabled mid-run still runs that time).
  `remove_system` during any run marks the record dead at once (its id is stale, its name free) but leaves
  its description, command buffer and scratch alone and keeps it off the free list until the outermost
  `run_phase` returns, because its run function may be on the stack or on a worker; its commands of that
  run are discarded, never flushed. Removal therefore acts sooner than disabling: every stage of the
  running phase that has not started yet skips a removed system, and only one already queued in the
  remover's own stage still runs that time. The running state is left by a scope guard, so a system that
  throws (a test's `REQUIRE`) does not leave the phase frozen or later removals deferred.
- **`parallel_for_chunks`** flattens the matched chunks, groups them into grains of
  `max(1, minEntitiesPerJob / capacity)` chunks, runs one job per grain with its own command buffer
  (inline without a job system or with `parallelChunks = false`) and appends the grain buffers to the
  system buffer in grain order after the join, so command application order never depends on the
  worker count. Entity id *values* reserved inside grains do depend on it.
- **Debug validation.** A view created through `system_context` must have `with | optional` inside
  the declared `reads | writes` and its writes inside the declared `writes`; a `chunk_view` handed out by
  `parallel_for_chunks` or by a system view's `for_each` / `for_each_chunk` (the view's query carries the
  context, `query::bind_context`) asserts on a non-const span (or `column_data(id, true)`) of a component
  the system did not declare as written. Both name the system. Both checks compile out in Distribution
  (`CONJURE_ASSERTS_ENABLED`); the context binding stays, because the views stamp its run version. A
  view that requires an unregistered type (pack or builder call) asserts naming the type and matches
  nothing; an unregistered `maybe<T>` is simply absent everywhere. A tag in a view pack (plain or
  `maybe<Tag>`) and `chunk_view::get<Tag>()` / `get_optional<Tag>()` do not compile: a tag has no
  column, so it is required with `with<Tag>()`.
- **Archive repair.** Before sharing an archive, its sole owner can use `mutable_component_bytes` to repair
  plain data in place. The function refuses non-trivial payloads so their copy and destruction hooks stay in control.
- **In-memory entity links.** An optional `archiveEntityOffset` on typed registration adds one aligned,
  unreflected entity field to the offsets remapped by capture, spawn, and Play snapshots. For example, a copied
  prefab part can point to the copied instance. File writers, readers, and Inspector fields never see this
  offset. Registration refuses an out-of-bounds offset or an overlap with any reflected field.
- **Archives.** `entity_archive::capture` copies every non-`TRANSIENT` component with `ops.copy` (or
  memcpy) and rewrites entity fields: inside the set they become `entity::archive_local(index)`, outside
  `NULL_ENTITY` unless `keepExternalReferences`. A reflection-less type with a `serializer.remapEntities`
  hook (the script set, R29) rewrites its own references through `entity_remap::remap_reference`. Session
  captures can keep those outside links with `keepSerializerReferences`. A comparison can filter them by
  generation with the table's optional delegate. `COMPARE_LIVE` and `COMPARE_FILE` let a serializer
  normalise private copies for comparison without changing a scene or file. Files keep only local indices. The table's
  targets are the captured entities; capture calls `index_targets()` on that table, so each lookup of a
  hook is a binary search instead of a scan over the captured set. `instantiate_batch` hands the same
  hook the table of the copy, so one symmetric call serves both directions. `instantiate_batch` refuses a
  command buffer of another world (`INVALID_ARGUMENT`, asserted), validates once (`ARCHIVE_CORRUPT`
  before anything is created; `push_instantiate` trusts its callers), resolves every archetype, places
  all copies of an entry together, copies payloads, remaps entity fields through an `entity_remap` per
  copy and fires `ADDED` last. A placement that fails part-way discards the rows placed so far and
  returns every id unused, so the world and the id space are as before. With a command buffer the ids
  are reserved immediately and the roots returned now. The optional `outEntities` vector receives every
  created id, copy-major in entry order (entries without components included), in both paths; the
  scene's link pass relies on it. `command_buffer::instantiate_entities(archive)` is `instantiate` returning
  every reserved id of the copy (entry order, root first), so a caller can name the inner entities before the
  flush (the scene's adoption of a deferred prefab instance, F164).
- **Serialisation.** Archives serialise as `{"entities":[{"components":{"<name>":{...}}}]}`. Entity
  fields are the integer local index, `null`, or `{"external":"<index>:<generation>"}`; the live
  `component_to_json` uses the external form. Scalars, strings, `string_id`, `uuid`, math types, enums
  and arrays of those go through `core::reflect`; nested structs, entity fields and asset references
  (`ASSET_REF`: the uuid in the first 16 bytes of the handle, rest zeroed on read) are handled here.
  Unknown component names on load are kept verbatim in the built-in `unresolved_components` (id 0,
  `EDITOR_HIDDEN`) and re-emitted under their original names, except one whose name now resolves to a
  component the entity holds (the live component is written instead, so no key appears twice).
  The keys of one entity are written sorted by name (byte order of the UTF-8 text, the order of
  `core::json`'s canonical form), preserved names included, so the text does not depend on component ids
  and therefore not on registration order; reading accepts any order. Malformed component JSON fails the
  whole load with `SERIALIZATION_FAILED` and an `<entity index>/<component>/<field path>: detail`
  message. A failed `write_archive_json` leaves the writer with partial, unbalanced output.
  Types without custom hooks serialise through their reflection description (dynamic types included);
  `make_default_serializer<T>` wraps the same walker for C++ types.
  A component that is off has a second key beside its own, `"<name>:off": {}`; one that is on has none. Beside a
  preserved component of an unknown type the key is preserved too. Without its component, or for a type that has no
  switch, it is dropped with a `WARN`.
- **`component_from_json` is all or nothing** for a reflected type. The JSON is read into a copy of the
  component (`ops.copy`, or the bytes of a trivial type) on the stack, and the copy takes the component's
  place only when all of it was read; a failure leaves every member as it was and does not stamp the
  column, so change detection and `changed<T>` see nothing. The price is one copy of the component per
  call. A type without a reflection description is read in place by its own `readJson` hook instead:
  what it stores can stand for something outside the world (scripting's script set behind a handle), and
  a copy would make a second one of it, so the hook decides what a failure leaves behind. A type that is
  neither trivial nor copyable is read in place too.
- **A live entity takes no local index.** On `component_from_json` an entity field is `null` or
  `{"external":"<index>:<generation>"}`. The bare integer of an archive is refused with
  `SERIALIZATION_FAILED`, because `entity::archive_local(index)` names an entity only inside its archive
  and would sit in the live component as a reference to nothing. The mode is a flag of the calling
  thread that `component_from_json` sets and `read_archive_json` clears for its own duration, so an
  archive read from inside a `readJson` hook still takes its local indices. `read_component_json` on
  its own (prefab nodes, the editor's value conversions) reads in archive mode. A custom `readJson`
  hook decides for the references it reads itself.
- **Reflection constraint.** `core::reflect` demands of an `entity` field the alignment the owning
  type has (capped at 4 for a 4-byte aligned component, since `entity` is `{u32, u32}`), so a
  reflected component such as `parent {entity value; u32 siblingIndex}` needs no `alignas(8)`; an
  entity at an offset that breaks that alignment fails registration with `UNSUPPORTED_FIELD` because
  the description cannot be built. Non-trivial components must not need more than 16-byte alignment
  (`BAD_ALIGNMENT`): archive payloads live in `std::vector<std::byte>` storage.
- **Dynamic types** (`register_dynamic`) are always `DYNAMIC | TRIVIAL`, accept alignment 1..16 and
  fields of the primitive, math and `entity` kinds (`UNSUPPORTED_FIELD` otherwise, including misaligned
  offsets); the registry owns their `type_info`. Their fields are part of the layout: re-registering a
  name with other fields (order, name, type, offset) is `NAME_CONFLICT` even at the same size, which
  sends scripting's hot reload to `redefine_dynamic`. A described record whose size and `TAG` flag
  disagree is `INVALID_ARGUMENT`. `redefine_dynamic` keeps the id, refuses while any
  live world holds an instance (`COMPONENT_IN_USE`) or when the name changes (`NAME_CONFLICT`), and
  re-lays out the now empty archetypes that contain the type (an archetype whose rows no longer fit
  gets capacity 0 and answers every placement with `ARCHETYPE_TOO_LARGE`). It overwrites the type's
  `component_info` in place, so it runs only at a quiescent point: every world on the registry unlocked and
  owned by the calling thread (`is_quiescent()`), and no other thread holding or reading that description.
  Anything else is `REGISTRY_BUSY` and changes nothing; the quiescent check and the instance check run under
  the registry lock right before the swap, and a world found locked after the work asserts (a reader broke
  the contract). The superseded reflection description stays alive for the registry's lifetime, so each
  redefinition keeps one, and `on_redefined` fires after the lock is released and the worlds have re-laid
  out. Readers off the owner thread announce themselves: an asset loader decoding scene or prefab JSON on a
  job thread holds a `registry_read_scope`, and the registry is not quiescent while one is open. A multi-step
  reload takes `hold_for_redefinition()` (a `registry_redefinition_scope`) first; while it is held, new read
  scopes on other threads wait, so the redefinition cannot be refused after the type was emptied. The
  hot-reload flow is: copy the holders' bytes -> `remove_from_all` -> `redefine_dynamic` -> `add_raw` of
  `convert_component` (each field with the same name and type keeps its value; `dropped_fields` names the
  others). An archive keeps the description its bytes were written with, so read a component of one through
  `current_bytes`, never by `info(id)` over `component_bytes`. Scripting holds the registry across it and skips the reload with a warning when the
  hold is refused. `holds_redefinition()` says whether the calling thread holds it already (a module request in
  `application::run_frame`), so a nested step reuses that hold instead of being refused.
  `register_described` deep-copies the module's description, nested struct and enum descriptions
  included, keeps the copy only when the registration succeeds, and takes the record's
  `component_serializer` as given. `describe_component<T>` leaves the hooks null for a reflected type:
  the registry's reflection walker serialises the deep copy, so a scene or prefab that names the
  component never calls into the module after it has unloaded (`make_default_serializer<T>` would point
  at the module's instantiation). A type without reflection must supply `writeJson` and `readJson`,
  which is how scripting's `script_component` serialises its store handle as the script set.
- **Starting values of a module's type (code sweep F008).** A trivially copyable type has no constructor
  hook, so its member initialisers travel in the record as bytes: `describe_component<T>` points
  `defaultValue` / `defaultValueSize` at `default_component_image<T>()` (built on first use without an
  allocation, one image per type and binary), and `register_described` copies them into
  `component_info::defaultValue`. A new component, an archive read that leaves members out and a prefab
  node start from that copy. The copy is of the bytes only: a member initialiser that holds an address
  inside the module (a function pointer, a pointer to a static) would be kept after the module has
  closed, so a module's component must not have one. A record without starting values (all-zero
  initialisers, tags, a type without a default constructor, a hand-filled record such as scripting's)
  gives a zero-filled component; a type with `constructDefault` builds its own values and must carry none
  (`INVALID_ARGUMENT`, like a pointer without a size or a size other than the component's).

  Who supplies them. `rebind_ops` takes the record's values and its description together with its code;
  components that exist keep the values they have. The engine's module consumer
  (`engine/src/engine/module_consumers/ecs_module_consumer`) calls it for a type whose supplier has
  closed, also for a type without code, which stays usable meanwhile: a module rebuilt with other
  initialisers applies them at its reload, and a module loaded after an unload brings its own. A member
  that was renamed, moved or retyped needs an engine restart (the last limit below). A name that is registered again while its supplier is loaded (by a second module, or by a
  module after the engine) keeps the values it has, like its code, and when the second registration
  brings other ones a `WARN` names the component (an empty image equals an all-zero one;
  runtime-described types go through the same check). Limits: a scene or prefab archive that was decoded
  before the reload keeps the old values for the members its file left out, until the asset is loaded
  again. And the process-wide reflection registry (`core::reflect::registry()`) keeps the first
  description of a name, so `type_info_of<T>()` in a rebuilt binary returns the old one when only
  initialisers changed (its `defaultValueJson` is then stale) and fails when a member was renamed,
  moved or retyped. The record then arrives without a description, and the registry accepts it neither as a
  take-over nor as a registration: until the engine restarts, the component keeps the description and the
  starting values of the first build, the rebuilt module does not own it (`components_of` leaves it out,
  and unloading the module leaves its instances), and reloading the module again ends the same way. The
  consumer's `WARN` says so. That is the type without code; a type with code (a component with a
  `std::string` member, for one) stays unavailable until the restart, since nothing can take its code
  over, and the consumer logs an `ERROR`. The record is part of the module ABI: the header
  hash in `conjure/modules/abi_identity.h` covers this header, so a module built against an earlier
  record is refused with `ABI_MISMATCH` on `headerHash` before its entry runs.
- **Module code (code sweep A14-3).** A type registered from a module record keeps its id across the module's
  unload and reload: `rebind_ops` gives it the code of the binary loaded again, and `detach_ops` takes the
  module's code out before the binary closes, leaving the type unavailable. Both write the `component_info` in
  place, so they need the same quiescent point as `redefine_dynamic`. `is_available` and `first_unavailable`
  answer lock-free while no type is unavailable. A world refuses to place an entity in an archetype that holds an
  unavailable type (`UNKNOWN_COMPONENT`; a move refuses only an unavailable type it adds), and
  `read_archive_json` keeps such a type's data as an unresolved component. Before a binary closes,
  `entity_archive::without_components` gives the holder of an archive a copy without that module's values, so
  dropping the old archive destroys them with the module's own ops (the engine's asset payloads, before-U0 W1 S3).
  The switches of those components go with them.
- **`world_hash`** visits archetypes in ascending order of their mask hash, entities in chunk order,
  and hashes the entity id plus every component (name hash combined with the bytes of every reflected
  field for trivial types, nested structs walked, so padding never takes part, and an `ASSET_REF` field
  wider than a uuid through its leading uuid alone, so the bound slot pointer never takes part and a
  world hashes the same in every process, bound or not; with the raw bytes for
  trivial types without a description, padding and pointers included, so such a type must not hold a
  bound reference or any other process-dependent value in a world whose hash is recorded; with the
  serialised text for non-trivial ones, written into one JSON writer reused across the whole hash, and
  a constant for one whose serializer fails; the name alone for tags). It allocates nothing below 64
  archetypes for trivial worlds. Row order inside an archetype takes part (a removed row is filled by
  the archetype's last one), so equal content reached through different structural histories can hash
  differently. Entity ids and TRANSIENT components are hashed too: ids created
  through command buffers from parallel grains or concurrently running systems come in thread-timing
  order, and bookkeeping such as `transform_state::lastUpdateRun` counts passes, so recorded hashes
  compare only for runs that create from EXCLUSIVE or MAIN_THREAD systems and at equal frame counts.
- **`world::clear()`** destroys every entity (observers fire), returns every chunk, the parked chunk
  metadata and the structural scratch (flush plan, placement list, the deferred buffers' arena room) to
  the heap and keeps the archetypes, the observers and the id space: destroyed indices come back with a
  bumped generation, so stale handles stay stale and ids still reserved by command buffers remain valid.
- **`world::validate()`** checks records against rows, chunk counts, packing (every chunk before the
  last non-empty one is full, at most one spare), column alignment and bounds, free-list consistency,
  the archetype map and the pool's live block count; the error message names the first violation.

## Threading model

- One owner thread per world, captured at construction and changeable with `set_owner_thread()` while
  unlocked. Structural operations and `run_phase` belong to it.
- `iteration_scope` is an atomic depth counter taken from any thread. While locked, any thread may
  read records (`is_alive`, `has`, `mask_of`, `get` const) and read or write columns of chunks it was
  handed (column version stamps are relaxed atomic stores). Structural calls are refused.
- `entity_allocator::reserve` is the module's only mutex (hit once per 64 ids by command buffers and
  once per archive instantiation). `command_buffer` itself is single-threaded; `parallel_for_chunks`
  gives every grain its own.
- `component_registry` methods take its mutex except `info(id)`, `is_registered(id)`, `count()` and
  `types()`, which read the pre-reserved append-only vector guarded by the atomic count; `id_of<T>()`
  is a lock-free cache hit after the first lookup per registry serial. `on_registered` fires on the
  registering thread after the lock is released. `redefine_dynamic` is the one write to a published
  description: it needs the quiescent point above (`REGISTRY_BUSY` otherwise), and `on_redefined` fires on
  the redefining thread after the lock is released. A thread that reads descriptions while the owner thread
  may be reloading scripts holds a `registry_read_scope` for as long as it uses them.
- Observers run on the owner thread inside structural operations. `scheduler::run_system` may run on a
  job thread (parallel systems); it only touches the world through the locked-iteration API and its own
  command buffer.
- `world_hash`, `entity_archive::capture`, `validate()` and `stats()` read without locking: call them
  while no structural change is in flight.

## Testing

`tests/ecs/` builds `conjure_ecs_tests`: one `test_<header>.cpp` per public header plus the topic files
of `01_ecs.md` section 10 (`test_entity_allocator`, `test_component_mask`, `test_chunk_layout`,
`test_world_entities`, `test_world_components`, `test_change_detection`, `test_parallel_iteration`,
`test_dynamic_components`) and `test_world_structural` (the allocation gates of flush and placement
churn). `ecs_test_fixture.h` provides the test component types, `ecs_fixture`
(registry + world, validated in the destructor), `make_zero_capacity_archetype` (an archetype laid out
with capacity 0 through `redefine_dynamic`, for the failure paths of placement, flush and
instantiation) and `for_each_job_mode` (SUBCASEs `inline` and `parallel`, the latter on a worker pool
of at least four threads). Pool exhaustion is tested through `world_desc::maxChunkSlabs`. Review
fixes carry `regression - review <n> ...` cases. Everything is headless and deterministic; the
parallel cases assert order independence through `world_hash`.

```
python tools/build.py --build-dir build/mod_ecs --target conjure_ecs_tests --test -R ecs
build/mod_ecs/bin/conjure_ecs_tests
```
