[Engine](../../../engine.md) → [Scene](../../scene.md) → [Scenes, hierarchy and prefabs](index.md)

# Scenes and the hierarchy
<!-- doc-template:guide -->

|---|---|
| Name | Scenes and the hierarchy |
| Module | Scene |
| `#include` | `conjure/scene/components.h`, `conjure/scene/guid_index.h`, `conjure/scene/hierarchy.h`, `conjure/scene/register.h`, `conjure/scene/scene.h`, `conjure/scene/transform_system.h` |
| Overview | [Scene](../../scene.md) |

<!-- doc-content:purpose:start -->
How to create entities in a scene, parent them, move them, name them and find them again, what the scene
components are, and how transforms reach the renderer every frame. Headers: `conjure/scene/scene.h`,
`conjure/scene/components.h`, `conjure/scene/hierarchy.h`, `conjure/scene/guid_index.h`,
`conjure/scene/transform_system.h` and `conjure/scene/register.h`. Everything is in `namespace conjure::scene`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/scene/scene.h"

using namespace conjure;

core::result<void> spawn_crate(scene::scene &level, ecs::entity shelf) {
    CONJURE_TRY_ASSIGN(const ecs::entity crate, level.create_entity(core::string_id("crate"), shelf));
    scene::local_transform pose = {};
    pose.position = math::vec3(0.0f, 0.5f, 0.0f);
    CONJURE_TRY(level.set_local_transform(crate, pose));
    CONJURE_TRY(level.set_layer(crate, 2));

    // The exact world pose now, from a walk up the tree.
    const std::optional<math::transform> world = level.world_transform_of(crate);
    CONJURE_ASSERT(world.has_value(), "a created entity always has a transform");

    // Children follow when the shelf moves; the frame's transform pass writes world_transform.
    CONJURE_TRY(level.set_parent(crate, ecs::NULL_ENTITY, true));      // now a root at the same place
    return core::result<void>::success();
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Register the scene components once at start-up | `register_components(registry)` |
| Create an entity with a name, guid and transform | `scene.create_entity(name, parent, index)` |
| Create many copies of a template subtree | `scene.create_entities(count, templateEntity, parent, out)` |
| Copy a subtree | `scene.duplicate_subtree(root, parent, index)` |
| Destroy at the end of the frame / now | `scene.destroy(entity)` / `scene.destroy_now(entity)` |
| Reparent, keeping the world pose | `scene.set_parent(child, newParent, keepWorld = true, index)` |
| Reparent from inside a system (world locked) | `scene.deferred_set_parent(commands, child, newParent, ...)` |
| Reorder among siblings or roots | `scene.set_sibling_index(entity, index)`, `scene.set_root_order(ordered)` |
| Edit the local transform | `scene.set_local_transform(entity, value)` (a `local_transform`, or the `math::transform` that `local_transform_of` returns), `scene.set_world_transform(entity, value)` |
| Read a transform | `scene.local_transform_of(entity)`, `scene.world_transform_of(entity)` (fresh walk) or the `world_transform` component (last frame's pass) |
| Name, tag, layer, enabled | `set_name`, `set_tag`, `set_layer`, `set_enabled`; `name_of`, `tag_of`, `layer_of`, `is_enabled`, `is_active` |
| List a raw ECS entity in the scene | `set_name`, `add_transform` and the other adopting mutators ([Raw entities join the scene](#raw-entities-join-the-scene)) |
| Find entities | `scene.find_path("Root/Child")`, `find_by_name`, `find_by_tag`, `find_by_layer`, `find_guid`, `resolve_guid` |
| Walk the tree | `scene.tree().parent_of(e)`, `children_of(e)`, `depth_of(e)`, `root_of(e)`, `for_each_in_subtree(e, fn)` |
| Add the four scene systems to a scheduler | `register_systems(scheduler, sceneManager)` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The scene components

Every scene component is a plain struct registered under `"conjure.scene.<name>"`. You read and write them like
any other component; the scene keeps the ones that describe structure consistent for you.

| Component | Purpose | Who writes it |
|---|---|---|
| `parent { entity value; u32 siblingIndex; }` | the link to the parent; roots have none | the scene (`set_parent`); a raw edit is repaired by `scene.apply_hierarchy_changes` with one WARN |
| `children` | cache of the children in sibling order (`small_vector<entity, 4>`), transient | the scene |
| `local_transform { position, rotation, scale }` | the pose relative to the parent; byte-identical to `math::transform` | you |
| `world_transform { mat4 matrix }` | the simulation pose, transient | `scene.propagate_transforms` |
| `render_world_transform { mat4 matrix }` | what the renderer reads: the world matrix, or the interpolated physics pose, transient | `scene.propagate_transforms` |
| `interpolated_transform { previous, current }` | the last two fixed-step poses, transient | physics only (defined here, added and written there) |
| `transform_state`, `transform_dirty`, `depth_tag<1..31>` | propagation bookkeeping and the depth of every entity, transient and hidden | the scene |
| `name { string_id value }`, `tag { string_id value }`, `layer { u8 index }` | identity and grouping; `layer` (0..31) groups entities for `find_by_layer`, scripts and the editor and does not change what a camera draws | you (through the setters) |
| `guid { uuid value }` | the stable editor identity, indexed by the scene | the scene (`create_entity`, `ensure_guid`, `set_guid`) |
| `disabled`, `inactive` | the entity is switched off / an ancestor is | `set_enabled` |
| `local_bounds { aabb box }` | local-space bounds; `scene.world_bounds(e)` transforms them, transient | the engine, on every entity with a mesh renderer: the loaded mesh's bounds, removed while there is no loaded mesh with valid bounds; you may add it to any other entity, and the engine leaves yours alone there |
| `prefab_instance`, `prefab_link` | prefab markers, see [Scene files, prefabs and snapshots](scene-files-and-prefabs.md) | the prefab functions |

`scene_component_ids::resolve(registry)` gives you every id at once (`parent`, `localTransform`, `depth[d]`,
...) when you write a system over these columns; `is_complete()` tells you `register_components` has run.

> [!NOTE]
> The scene `layer` is a label, not a render mask. A camera draws a mesh when the mesh's
> `mesh_renderer_component::layerMask` shares a bit with the camera's `camera_component::layerMask`; the bits are
> numbered like the 32 layers, so you can keep the two in step yourself. Sprites are not masked: every camera
> draws them. `set_layer` refuses 32 and above with `OUT_OF_RANGE`. A raw component write can still store such an
> index, so every capture refuses it first with `BAD_FORMAT` naming the entity, before anything is lost: `capture`
> (the play/stop snapshot), `save_scene`, `capture_subtree`, `duplicate_subtree`, `save_subtree` and the prefab
> functions that capture an instance (`build_document`, `diff`, `apply`). A scene file or prefab that carries one
> fails with `BAD_FORMAT` naming the entry, before any entity is created; a hand-built snapshot that carries one
> fails the same way, but `restore` has already cleared the scene by then and leaves it empty, as any failed
> restore does.

> [!TIP]
> Use `scene.set_parent` rather than writing `parent` yourself. A raw write still works (the scene repairs the
> `children` cache and depth tags at the next TRANSFORM phase) but costs a warning and a frame of inconsistency.
> From inside a system, where the world is locked, record the change with `deferred_set_parent` into the
> system's command buffer; the repair is then silent.

### Raw parent edits

`scene.apply_hierarchy_changes` repairs every raw add or removal of `parent` at the start of the TRANSFORM phase and
counts them in one WARN per pass:

```text
2 raw parent edit(s) repaired by scene.apply_hierarchy_changes; use set_parent
```

That wording suits C++ code. A script writes the `Parent` mirror (`AddComponent`, `RemoveComponent` or
`SetComponent`) through the core component entries. The bindings
([The native table](../../bindings/guides/native-table.md#filling-a-table-by-hand)) report that in the script's own
words instead, once for each script type, with the name of the script and `Transform.SetParent` as the way to go.

So that the scene's WARN does not count the same edit again, the interposer calls
`expect_reported_parent_edit(target)` before it forwards an add or a removal: the next parent ADDED or REMOVED event
on `target` is repaired as usual and left out of the scene's count. A mark no event consumes is dropped by the next
repair pass or a scene reset, and an unmarked edit in the same frame is still counted:

```cpp
target.expect_reported_parent_edit(reported);
CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(reported, scene::parent{root, 0}));
CONJURE_REQUIRE_OK(fixture.world.add<scene::parent>(raw, scene::parent{root, 1}));
fixture.step();
CHECK(logs.contains(core::log_level::WARN, "1 raw parent edit(s)"));
```

**Writing over a `parent` that is there** fires no observer. Code that does so reports it with
`repair_reported_parent_write(target, previous)` after the write, handing over the old component, as the bindings do for
a script's `SetComponent`. The local transform stays, and:

- under a new parent, the entity leaves the old parent's `children` at once, so destroying the old parent does not
  destroy it. The next hierarchy pass adds it to the new parent and corrects depth and activity;
- under the same parent, a new `siblingIndex` moves it among its siblings at once;
- a null or dead parent, a cycle or a hierarchy that would be too deep makes it a root of the scene it was in, with a
  WARN.

> [!WARNING]
> A write nobody reports leaves the `children` cache and the depth tags on the old link: `parent` through a query's
> column, or a script's `ComponentQuery` span. Use `set_parent`, or `Transform.SetParent` in a script.

## Creating, moving and destroying

`create_entity(name, parent = NULL_ENTITY, index = APPEND_CHILD)` creates the entity in its final archetype in
one go: guid, name, `local_transform` and its companions, `transform_dirty`, the `parent` link and the depth tag.
It fails with `INVALID_ENTITY` for a dead parent and `HIERARCHY_TOO_DEEP` beyond depth 31 (`MAX_HIERARCHY_DEPTH`).

`set_parent(child, newParent, keepWorld = true, index = APPEND_CHILD)` checks everything first (`SELF_PARENT`,
`HIERARCHY_CYCLE`, `HIERARCHY_TOO_DEEP`, `INVALID_ENTITY`) and then moves the whole subtree in one flush, so every
touched entity changes archetype at most once. With `keepWorld` the local transform is rewritten so the world
pose does not jump. Passing `NULL_ENTITY` makes the entity a root at `index` among the roots.

`set_root_order(ordered)` puts the listed roots, in that order, into the positions they occupy together; roots it does
not list keep their relative order. It checks the whole list before it moves anything: an entry that is not a root, then
an entry listed twice, each `INVALID_ENTITY` naming the entity, and a list with both faults reports the entry that is
not a root. The duplicate check compares neighbours among the sorted positions, so a long list costs one sort rather
than a search per entry.

A loaded scene's roots follow the order of the file's header. Each guid the header lists takes the first unused root
with that guid in archive order, found through an index of the roots' guids, so a guid the header repeats (as a load
that regenerated colliding guids can need) takes the next root with it. A guid with no root left is skipped with a WARN,
and the roots the header does not list follow in archive order with a WARN.

`destroy(entity)` queues the entity for `scene.destroy_pending` at FRAME_END; `destroy_now` destroys it and its
subtree immediately, without recursion, through the ECS deferred buffer. `clear()` empties the whole world and
keeps the settings and name.

`create_entities(count, templateEntity, parent, out)` stamps `count` copies of a template subtree with fresh
guids (`NULL_ENTITY` as template gives plain entities); either way it is one structural change, and a failure
leaves no entity of the call behind. `duplicate_subtree(root, parent, index)` copies one subtree, deep-copying
components that have their own copy hooks (scripts included). Without `parent` the copy lands beside the original, and
`NULL_ENTITY` makes it a root. References between the copied entities point into the copy, and references to other
entities of the world stay as they are.

> [!WARNING]
> Every method of `scene` is for the world's owner thread while the world is unlocked, exactly like structural
> ECS calls. Inside a system use the command buffer route (`deferred_set_parent`, `context.commands()`).

## Raw entities join the scene

An entity made straight through the ECS (`world.create_entity()`, or the bare entities a script creates) is not in
the tree yet: it has no `parent` and is not a root, so `roots()`, `find_path` and saving skip it. It becomes the
last root, owned by `SCENE_ID_AUTHORED` like an entity `create_entity` made, as soon as it gains a name, tag, layer,
`disabled` or guid, or a transform through the scene:

- **The scene's mutators adopt it at once:** `add_transform`, `ensure_guid`, `set_guid`, `set_name`, `set_tag`,
  `set_layer` and `set_enabled(entity, false)`.
- **A raw add is adopted by the next `scene.apply_hierarchy_changes`.** Adding `name`, `tag`, `layer`, `disabled` or
  `guid` yourself (`world.add`, or a command buffer's flush, such as a script naming an entity inside a query scope)
  queues the entity, and the pass lists it at the start of the TRANSFORM phase, without a warning. Until then
  `validate()` reports it.
- **A `local_transform` alone adopts nothing.** The bare entities a script spawns in bulk stay raw, so a raw entity
  that carries only a transform still fails `validate()`.

Only a live entity without a `parent` that is not a root yet is adopted: a child keeps its place, and an entity you
have already placed among the roots (with a mutator, then `set_sibling_index`) keeps its position.

## The cost of the root list

The scene keeps its roots in order in a list that may hold holes, with a hash map from each root to its slot.

| Operation | Cost |
|---|---|
| Find a root, or learn that an entity is none | a lookup |
| Remove a root (`destroy_now`, a raw destroy, `set_parent` under an entity) | O(1) amortised, in any order |
| Append a root (`create_entity`, `set_parent(e, NULL_ENTITY)`, an adoption) | O(1) amortised |
| Insert a root before the end (an `index` short of it, `set_sibling_index`) | O(n) in the roots |
| Read the list (`roots()`) or a root's position | one O(n) pass when holes are open |

A removal leaves a hole instead of shifting the roots behind it, and an append leaves the holes open. Reading the
list or a position, and inserting before the end, close the holes first.

The holes also close by themselves once there are at least 64 of them and at least as many as the roots, so the list
never holds more than twice its roots plus 64 entries. A game that creates and destroys thousands of named roots a
frame therefore pays no quadratic cost, and `roots()` never shows a hole.

## Finding things

| Function | Returns |
|---|---|
| `find_path("Root/Child/Leaf")` | the entity by names, first among the roots, then down the children; `NULL_ENTITY` on a miss |
| `find_by_name(id, out)`, `find_by_tag(id, out)`, `find_by_layer(index, out)` | appends every match in world order (a full scan of that column); `find_by_layer(0, ...)` lists only entities carrying a `layer` component, although `layer_of` reports 0 for the others |
| `find_guid(uuid)` / `resolve_guid(uuid)` | the entity, or `NULL_ENTITY` / `GUID_NOT_FOUND` |
| `guid_of(e)`, `ensure_guid(e)` | the guid; `ensure_guid` generates and indexes one when missing |
| `roots()` | every root in order with its owner (`root_entry {entity, owner}`) |
| `contains(e)` | alive in this world |

`scene.guids()` exposes the `guid_index` itself (`find`, `contains`, `size`); the scene keeps it in step through
observers, so you only read it.

## Walking the tree

`scene.tree()` returns the `hierarchy`, a read-only view over the `parent` and `children` columns:
`parent_of(e)`, `children_of(e)` (a span in sibling order), `sibling_index(e)` (0 for a root: the root order is
`scene.roots()`), `depth_of(e)`, `is_ancestor_of(a, e)`, `root_of(e)`, `subtree_height(e)`, `subtree_size(e)`,
`collect_subtree(e, out)` and `for_each_in_subtree(e, fn)`. Every walk is iterative, so a 10,000-entity chain is
fine.

## Transforms every frame

`register_systems(scheduler, sceneManager)` adds the four scene systems, all `RUNS_WHILE_PAUSED` so the editor
keeps rendering while paused:

| System | Phase | What it does |
|---|---|---|
| `scene.apply_pending_loads` | FRAME_BEGIN | applies queued scene loads and unloads |
| `scene.apply_hierarchy_changes` | TRANSFORM (exclusive, first) | repairs raw and deferred `parent` edits |
| `scene.propagate_transforms` | TRANSFORM (parallel) | writes `world_transform` and `render_world_transform` for every entity whose local transform or ancestor changed |
| `scene.destroy_pending` | FRAME_END | destroys what `destroy()` queued |

Propagation runs one hierarchy level at a time over chunks, so it is parallel and recomputes only what changed:
a moved root touches its subtree and nothing else, and a steady scene costs a few chunk-version comparisons.
`sceneManager.transforms().last_stats()` reports what the last run did (`propagation_stats`:
`entitiesVisited`, `worldRecomputed`, `renderRecomputed`, `chunksVisited`, `chunksSkipped`, `levels`);
`set_interpolation_enabled(bool)` switches the physics interpolation of `render_world_transform` (the engine
forwards its `interpolatePhysics` setting). Only fixed steps write the poses it blends, so after a pause they are old:
`enable_interpolation_after(completedSteps)` draws world poses until the frame's `fixedStepIndex` is past that count. The
editor calls it at Play and Resume, and turns interpolation off at Pause and Stop. `interpolation_enabled(completedSteps)`
answers for a frame before its propagation has run. `compute_world_transform(scene, entity)` is the same maths for one
entity, computed now.

> [!WARNING]
> `world_transform` is last frame's result until the TRANSFORM phase has run. When you need the pose right after
> editing a local transform, ask `scene.world_transform_of(entity)`, which walks the ancestors fresh.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `scene(ecs::world &, assets::asset_manager *)` | binds a scene to a world (the manager is for the bind pass; null in pure ECS tests) |
| `result<entity> create_entity(string_id name, entity parent = {}, u32 index = APPEND_CHILD)` | one entity in its final archetype |
| `result<instantiate_report> create_entities(u32 count, entity templateEntity, entity parent, span<entity> out)` | copies of a template |
| `result<entity> duplicate_subtree(entity root, optional<entity> parent = nullopt, u32 index = APPEND_CHILD)` | deep copy |
| `void destroy(entity)`, `result<void> destroy_now(entity)`, `void clear()` | destruction |
| `result<void> set_parent(entity child, entity parent, bool keepWorld = true, u32 index = APPEND_CHILD)` | reparent |
| `result<void> deferred_set_parent(ecs::command_buffer &, entity child, entity parent, bool keepWorld = true, u32 index = APPEND_CHILD)` | reparent from a locked world |
| `void expect_reported_parent_edit(entity target)` | the next parent ADDED or REMOVED event on `target` was reported by its caller: repaired, left out of the raw-edit WARN |
| `void repair_reported_parent_write(entity target, parent previous)` | after a live `parent` was written over and reported: repairs the hierarchy and keeps the local transform |
| `result<void> set_sibling_index(entity, u32)`, `set_root_order(span<const entity>)` | ordering |
| `result<void> add_transform(entity, const local_transform & = {})` | gives an entity a transform and its companions |
| `result<void> set_local_transform(entity, const local_transform &)`, `set_local_transform(entity, const math::transform &)`, `set_world_transform(entity, const math::transform &)` | pose edits; the `math::transform` overload takes what `local_transform_of` returns, and a bare `{}` must name its type |
| `optional<math::transform> local_transform_of(entity) const`, `world_transform_of(entity) const` | pose reads |
| `optional<math::aabb> world_bounds(entity) const`, `subtree_bounds(entity) const` | bounds from `local_bounds` |
| `result<uuid> ensure_guid(entity)`, `result<void> set_guid(entity, const uuid &)`, `optional<uuid> guid_of(entity) const` | identity |
| `entity find_guid(const uuid &) const`, `result<entity> resolve_guid(const uuid &) const`, `entity find_path(string_view) const` | lookups |
| `result<void> set_name / set_tag(entity, string_id)`, `set_layer(entity, u8)`, `set_enabled(entity, bool)` | attributes |
| `string_id name_of / tag_of(entity) const`, `u8 layer_of(entity) const`, `bool is_enabled / is_active(entity) const` | attribute reads |
| `span<const root_entry> roots() const`, `const hierarchy &tree() const`, `const guid_index &guids() const` | views |
| `core::event<> &on_structure_changed()`, `on_settings_changed()` | notifications (main thread) |
| `u64 structure_version() const`, `core::json::document &settings()`, `string_view name()` | state |
| `result<void> register_components(ecs::component_registry &)` | `register.h` |
| `result<void> register_systems(ecs::scheduler &, scene_manager &)` | `register.h` |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Scene files, prefabs and snapshots](scene-files-and-prefabs.md), [Queries, views and systems](../../ecs/guides/queries-views-and-systems.md), [Math](../../core/guides/math.md)
- 🛠 Handbook: [Scene module](../../scene.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
