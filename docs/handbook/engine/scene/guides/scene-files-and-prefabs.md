[Engine](../../../engine.md) → [Scene](../../scene.md) → [Scenes, hierarchy and prefabs](index.md)

# Scene files, prefabs and snapshots
<!-- doc-template:guide -->

|---|---|
| Name | Scene files, prefabs and snapshots |
| Module | Scene |
| `#include` | `conjure/scene/prefab.h`, `conjure/scene/prefab_nested.h`, `conjure/scene/scene_manager.h`, `conjure/scene/scene_serializer.h`, `conjure/scene/scene_snapshot.h` |
| Overview | [Scene](../../scene.md) |

<!-- doc-content:purpose:start -->
How a scene becomes a `.scene.json` file and comes back, how prefabs are built, instantiated, diffed and applied,
how a scene is snapshotted for play and stop, and how the `scene_manager` loads scenes as assets. Headers:
`conjure/scene/scene_serializer.h`, `conjure/scene/prefab.h`, `conjure/scene/scene_snapshot.h` and
`conjure/scene/scene_manager.h`. Everything is in `namespace conjure::scene`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/scene/prefab.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_serializer.h"

using namespace conjure;

core::result<void> stamp_crates(scene::scene_manager &scenes, const scene::prefab_asset &crate) {
    scene::scene &level = scenes.active();
    std::array<ecs::entity, 10> roots = {};
    scene::instantiate_options options = {};
    options.parent = level.find_path("shelf");
    CONJURE_TRY(scene::prefab::instantiate_many(level, crate, 10, options, roots));

    // Save the result; a later load reproduces it byte for byte.
    core::vfs::memory_file_system fs = {};
    CONJURE_TRY(scene::scene_serializer::save_scene_file(level, fs, "scenes/warehouse.scene.json"));
    CONJURE_TRY_ASSIGN(const scene::scene_id loaded, scenes.load_file(fs, "scenes/warehouse.scene.json"));
    return scenes.unload(loaded);
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Save the scene to a file | `scene_serializer::save_scene_file(scene, fs, "scenes/main.scene.json")` |
| Load a file into the scene | `scene_manager.load_file(fs, path, load_mode::REPLACE)` or `scene_serializer::load_scene_file(...)` |
| Load a scene asset by uuid (dependencies first) | `scene_manager.load(assetId, load_mode::REPLACE)` |
| Load additively, later, without blocking | `scene_manager.request_load(assetId, load_mode::ADDITIVE)`; applied at `scene.apply_pending_loads` |
| Keep a root across loads | [`scene_manager.keep(root)`](#keep-a-root-across-loads) |
| Unload a loaded scene | `scene_manager.unload(sceneId)`, `request_unload(sceneId)`, `unload_all()` |
| Turn a subtree into a prefab document | `prefab::build_document(scene, root, "name")` |
| Instantiate a prefab asset | `prefab::instantiate(scene, asset, options)`, `prefab::instantiate_many(...)` |
| See what changed in an instance / undo it / keep it | `prefab::diff`, `prefab::revert`, `prefab::apply` |
| Stop treating entities as an instance | `prefab::unpack(scene, root, recursive)` |
| Build a prefab without naming component types (model import) | `prefab_builder` |
| Snapshot for play, restore on stop | `capture(scene)` then `restore(scene, snapshot)` |
| Put the loaded-scene records back with the snapshot | `scene_manager.capture_records()` on play, `restore_records(records)` on stop |
| Ask a snapshot about one entity (did it exist, what did it hold) | `snapshot.contains(guid)`, `has_component(guid, id)`, `component_json(guid, id, scene)` |
| Save one entity without its children | `scene_serializer::save_entity(scene, entity, writer)` |
| Register the scene asset types and importers | `register_asset_types(types, importers, registry)` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Scene files

A `.scene.json` file is a small header plus the ECS archive of every entity in hierarchy order:

```json
{"format":"conjure.scene","version":1,"name":"main","settings":{...},
 "roots":["<guid>", ...],"archive":{"entities":[{"components":{"conjure.scene.name":{...}, ...}}, ...]}}
```

`save_scene(scene, writer)` and `save_scene_file(scene, fs, path)` write it (the file write is atomic);
`parse_document(value, registry)` reads it into a `scene_document {name, settings, roots, archive}`, and
`load_scene(scene, document, owner, guids)` instantiates it: every entity in its final archetype, children and
depth tags linked, the roots ordered as the header lists them, and every `asset_ref` field bound through the
asset manager (the bind pass). `load_scene_file` does all three. An entity's component keys are written in name
order (the byte order of the names), not in the order the components were registered, so a file does not depend
on the build that saved it; loading accepts any order. Save, load, save again is byte-identical, unless the load
repaired a rotation (below); components the registry does not know survive untouched in `unresolved_components` and are
written in the same name order. A save refuses a scene whose
entity carries a `layer` index of 32 or more (`BAD_FORMAT` naming the entity, nothing written), because loading
would refuse the file.

`settings` is the game's own JSON object, which the scene keeps and never reads. The engine reads one key of it:
`conjure.physics.gravity`, three numbers in metres per second squared, replaces the project's gravity in this scene.

A component that is switched off has a second key beside its own, `"<name>:off": {}`
(C++ guide: [Archives and serialisation](../../ecs/guides/archives-and-serialization.md#json)). Two older forms are
rewritten as a file is parsed: a character controller's `maxSlopeAngleDegrees` becomes `maxSlopeAngleRadians`, and an
audio listener's `active: false` becomes its off key. The next save writes the new form.

JSON has no number for an infinity or a NaN, so a component's float field is written as reflection spells it:
`"inf"` for +infinity, `"-inf"` for -infinity and `null` for NaN, in an `f32` or `f64` field and in each component of
a vector, quaternion, matrix or transform. A load reads each back as it was written, so a "no limit" value survives a
save and a load, and a `null` float reads as NaN. Any other string in a float field fails the load with
`SERIALIZATION_FAILED`. The fields of a script component are spelled the same way, but a script field that holds any
other string keeps its class default, with a warning naming the field.

A rotation the engine cannot use, one with a non-finite component or a length of 1e-6 or less, is repaired as the file
is parsed: `parse_document` and `parse_prefab` write identity over that rotation, and only over its 16 bytes, before
they share the parsed archive. Position, scale and a finite rotation that is not of unit length load exactly as written,
and a script's fields are not touched. Each repair is a WARN naming the document, the entity's name and guid and the
rotation it had, and saying that a save keeps the fix; after ten, one WARN counts the rest, so a damaged file cannot
flood the console. Parsing writes nothing to disk and does not mark the scene changed. The next save writes identity,
and the file then loads without a warning. A scene or prefab cooked before this rule is repaired again at every load
until it is imported again.

Errors: `BAD_FORMAT` (wrong format name, missing archive, malformed roots or settings, or a `layer` index of 32 or
more, naming the entry), `UNSUPPORTED_VERSION`, `DUPLICATE_GUID` with `guid_policy::KEEP`, `HIERARCHY_CYCLE`,
`HIERARCHY_TOO_DEEP`, and the ECS's `SERIALIZATION_FAILED` for a malformed component. Nothing is created when a
load fails.

`guid_policy` says what happens to the file's guids: `KEEP` (a collision fails the load), `REGENERATE_ON_CONFLICT`
(colliding entries get fresh guids with one WARN) or `REGENERATE_ALL` (prefabs and copies). Both regenerate
policies also give an entity whose guid is the null uuid a fresh one; `KEEP` leaves it null.

> [!IMPORTANT]
> Scripts, bodies and renderer components in a file are just components to the scene. A component that owns
> external state (the scripting module's `script_component`) carries its own serializer hooks, so it rides along;
> the scene never calls into those modules.

## The scene manager

`scene_manager(world, assets)` owns the one `scene` over the world (`active()`), the loaded-scene records and
their asset handles, the `layer_table` (32 layer names the engine fills from the project file) and the transform
system the scheduler runs.

| Call | What happens |
|---|---|
| `load(assetId, mode)` | `load_blocking` of the scene asset and its dependencies, then the document is applied; `LOAD_FAILED` when the asset is not a scene, failed to load, or lost component values to a module change ([After a module change](#after-a-module-change)) |
| `load_file(fs, path, mode)` | parses a file, applies it, and loads the referenced assets as a batch |
| `request_load(assetId, mode)` | queues; `apply_pending_loads()` (the FRAME_BEGIN system) applies it once the asset is `LOADED`, in request order; a `FAILED` asset, or one that lost component values to a module change, drops the request with ERROR and `on_load_failed` |
| `unload(sceneId)` | moves kept roots to authored ownership, fires `on_before_unload(id, roots)` for the others while alive, destroys them in reverse order, releases the scene batch, and runs `asset_manager::collect()` |
| `unload_all()` | clears keep marks, unloads every scene in reverse load order, then the remaining authored entities; when any entity is left, `on_before_unload` fires once more with `SCENE_ID_AUTHORED` and the remaining roots before they are cleared; a scene a handler loads meanwhile is cleared and unloaded with the rest |
| `is_loaded(id)`, `find_loaded(assetId)`, `loaded_scenes()`, `info(id)`, `is_load_pending(assetId)` | queries; `loaded_scene_info` lists the current roots on every call |
| `unload_leaves_nothing_alive(id, roots, unloading)` | fills `unloading` with the subtrees of `roots` and checks whether they cover the world. The last authored pass with no kept roots returns true without filling `unloading` |

`load_mode::REPLACE` first checks that the new file would load (so a bad file leaves the current content in
place), retires the old scenes, and takes the file's name and settings. It regenerates conflicting
guids when there are kept roots. `ADDITIVE` keeps the old scenes and regenerates conflicting guids.
Ids retired by an unload or a REPLACE are never reused. A load whose scene an
`on_structure_changed` handler unloads before the load finishes returns `SCENE_NOT_LOADED`.

### Keep A Root Across Loads

Call `scene_manager::keep(root)` on a live scene root before changing levels. The mark belongs to
that runtime root. Giving it a parent clears the mark. Its children follow it across a normal unload
or replacement. Before releasing scene assets, the manager takes a batch for each surviving entity's
bound references. A child detached later keeps that protection. Scripts must still release assets
they loaded explicitly.

An unload handler cannot add survivors. It can call `keep(root, false)` on a live object.
During a change the manager defers removal of an existing mark until the outermost change finishes.
If the old scene has gone, the unmarked root stays in the authored scene until the next replacement.
`unload_all()` clears the marks first, so shutdown removes the survivors too.

> [!WARNING]
> Reloading a level can create a second copy of a kept object. Load persistent objects from a
> [start-up scene](../../../../api/csharp/Conjure/Scene.md#carry-an-object-between-levels) once.
> A regenerated guid distinguishes the new copy. It cannot prevent two music players from running.

Subscribe to `on_before_unload` before the first load. The main thread sends only the roots due
to go. Clean up their subtrees. Use `unload_leaves_nothing_alive` before clearing all script
instances, even on the final `SCENE_ID_AUTHORED` notification of a replacement.

A replacement and a shutdown both call `retire_scenes()`. Its `unloading_all()` flag covers the entire sequence,
including the last unparented objects spawned by scripts. The flag alone cannot tell you whether a root survives.
The scripting subsystem retains assets across those callbacks so an outgoing script can still use a field in
`OnDestroy`. It reads the surviving fields again after loading, including assignments made to a kept object
during teardown, before releasing unused assets. See [Script Asset Fields](../../scripting/guides/scripts-and-components.md#script-asset-fields).

## Prefabs

A prefab is a `prefab_document {name, archive}` whose entry 0 is the single root. `prefab::build_document(scene,
root, name)` captures a subtree (references to entities outside the subtree become null); the `conjure.scene.prefab`
asset type publishes it as `prefab_asset {archive, name, rootGuid, dependencies, id}`. Like every subtree capture
(`capture_subtree`, `save_subtree`, `duplicate_subtree`, and `diff` and `apply`, which capture the instance), it
refuses an entity whose `layer` index is 32 or more with `BAD_FORMAT` naming the entity, because instantiating
the result would fail. In the editor, Entity > Create prefab... makes a prefab from the primary selection and keeps
that entity as its first instance (`prefab.create`,
[The workspace UI](../../../editor/editor/guides/workspace-ui.md#the-default-layout-and-the-menus)).

A prefab's rotations are repaired as it is parsed, as a scene file's are ([Scene files](#scene-files)). The asset
database parses a prefab when it imports it, so the warnings come with the import, the cached payload is already
repaired and later loads are quiet; the import does not change the prefab file.

Instances are fully materialised: `prefab::instantiate(scene, asset, options)` creates real entities with fresh
guids, puts `prefab_instance {asset_ref<prefab_asset>}` on the root and `prefab_link {assetGuid}` on every
entity, and binds the asset references. `instantiate_many(scene, asset, count, options, outRoots)` does it in one
batch. `instantiate_options` places the copies (`parent`, `index`, `owner`), may rename the root or override its
transform, and can skip the bind pass.

When the source is itself an instance, `build_document` removes the root's `prefab_instance` from the capture.
On placement, the root takes its asset id from the prefab being placed and its `prefab_link` from that prefab's
first entry. This also handles older files that carry the previous prefab's identity. Existing links below the
root and markers on nested instances survive. Loading a saved scene keeps the owners recorded in that scene.

| Function | Purpose |
|---|---|
| `prefab::instance_root_of(scene, entity)` | the nearest ancestor (itself included) carrying `prefab_instance` |
| `prefab::diff(scene, root)` | `prefab_diff` of `entity_diff {assetGuid, instanceEntity, kind, components}` entries: `ADDED`, `REMOVED` or `MODIFIED` with the component names; components are compared as canonical JSON with local references remapped, and the parent link by parent guid and sibling index. A component that is on in one and off in the other is `MODIFIED` under its own name. A script's reference to a living entity outside the instance counts as a change too, and one to a dead entity compares as null |
| `prefab::revert(scene, root)` | replaces the instance with a fresh one at the same place, keeping the root's guid, name and transform; when the current asset no longer fits there (`HIERARCHY_TOO_DEEP`, `PREFAB_MULTIPLE_ROOTS`, `BAD_FORMAT` for a `layer` index of 32 or more) the instance is left untouched |
| `prefab::apply(scene, root)` | the instance as a new document: link guids become entry guids (a link guid already used by an earlier entity gets a fresh one), the root loses its marker |
| `prefab::refresh_instances(scene, prefabId, onlyUnmodified = true)` | reverts every instance of the asset; returns how many |
| `prefab::unpack(scene, root, recursive = false)` | removes the markers, stopping at nested instance roots unless recursive |
| `prefab::mark_instance(scene, root, asset_ref)` | marks an existing subtree as an instance (guids generated where missing) |

Errors: `NOT_A_PREFAB_INSTANCE`, `PREFAB_NOT_LOADED` (the root's `prefab_instance` reference is not resident, or the
prefab lost component values to a module change), `PREFAB_MULTIPLE_ROOTS` for a document whose entry 0 is not the only
root, `BAD_FORMAT` for a document with an empty archive or a `layer` index of 32 or more (an entity in the captured
subtree, or an entry of the instantiated asset), and `DUPLICATE_GUID` from `parse_prefab` when two entries share a guid.

`prefab_builder(registry)` builds a document without naming any C++ component type: `add_node(parentIndex, name,
transform)`, then `add_component_json(node, componentName, value)`, `add_component_raw(node, id, bytes)` or
`add_tag(node, id)`, and `build(name)`. `engine::convert_model_to_prefab` turns a model's node tree into a prefab this
way (C++ guide: [Models as prefabs](../../engine/guides/running-the-engine.md#models-as-prefabs)).
`BUILDER_INVALID` names a bad parent, a second root or a component the builder writes itself (`parent`, `name`,
`local_transform`, guids, depth tags).

### Connected Copies

Use `conjure/scene/prefab_nested.h` when a scene keeps the differences from a prefab.
Compare the copy with the versions the scene shows. The editor follows pending source
updates before planning Apply.

1. `compare_scene_copy` takes a copy root and compares its parts against their inherited
   values. `count_scene_changes` counts overrides by component and structural change.
   It excludes root placement and inactive changes.
2. Resolve the [row key](../../../editor/editor/guides/ai-protocol.md#compare-and-change-one-copy)
   to a current `copy_change`. Pass it as `only` to `plan_scene_step` for Revert or `plan_scene_apply`
   for Apply. A null pointer selects the whole copy. A list field travels as one value.
3. Both calls plan without modifying the scene. Revert produces the new document.
   Apply produces a `planned_prefab` with both the source file and the document to show
   after publication. Pass `insidePrefab` for an open prefab so even a direct child copy
   retains its source's root name and transform on Apply All.

The editor records the changed scene rows for replay. For an inner Apply from a prefab
draft it records the files in project history and rejoins the draft on publication.
See [Editing a Prefab](../../../editor/commands-and-undo.md#editing-a-prefab).

### Prefabs made from models

The editor writes a glTF model's hierarchy, meshes, materials and lights as a prefab, normally `<model>.prefab.json`
beside the model:

| What happens | The prefab |
|---|---|
| a `.gltf` or `.glb` is copied into the project and imported as a model | is made, if the name is free |
| Create prefab in the model's menu, or `prefab.create {asset, path?}` | is made, beside the model or at `path`; a taken name is refused |
| the model is dragged into the scene | is placed; it is made first when the model has none, and refused when another file has the name |
| Reimport of the model | renews the sibling if the editor can verify its source and any applied edits |

With the model's import option `collision` on `exact` or `simplified`, each object with a mesh also gets a
`mesh_collider` or a `convex_collider` (C++ guide: [Collision
meshes](../../physics/guides/bodies-and-colliders.md#collision-meshes)). An object whose scale, its parents' included,
is nearly zero on an axis gets none.

A renewal keeps the root's guid across a rename. Changing between a single node and a generated
parent stops renewal. Under matched parents, children match by unique name and kind. Changing
only collision settings preserves even equal-named siblings. The editor keeps applied edits
separate from a placed instance's overrides. Copies follow the published prefab with those
overrides intact. See [Merging Model Exports](../../../editor/editor/guides/ai-protocol.md#merging-model-exports).

> [!WARNING]
> Do not delete a prefab and create it again to get a fresh one. The new file is another asset with new ids, and the
> instances already placed keep pointing at the deleted one.

Dragging a prefab or a model from the Assets panel places one instance and selects it. In the Scene view it lands under
the pointer with the prefab's own rotation and scale. While Snap is on, x and z are rounded to the Move step and the
height stays that of the surface (in the 2D view x and y are rounded). In the Hierarchy it keeps the prefab's local
transform under its new parent. For a model, the prefab beside it is used, else the only other one made from it,
wherever it lies. One undo takes everything back, a prefab made for the drag included ([The workspace
UI](../../../editor/editor/guides/workspace-ui.md#placing-an-asset)).

Dragging a texture from Assets into the Scene view or Hierarchy creates and selects a sprite, which starts on the first
cell if the texture has a sprite sheet.

### After a module change

When a code module is unloaded or reloaded, the asset manager takes the values of its component types that are not
trivially copyable out of every loaded scene and prefab payload, and reads the assets that held some again. If that read
fails, for instance because a component's own `readJson` hook now refuses what the file holds, the incomplete payload
stays resident at its old version. Nothing places or compares it:

- `load()` fails with `LOAD_FAILED`, and a queued load is dropped with `on_load_failed`. The open scene stays as it is.
- `instantiate`, `instantiate_many`, `diff` and `revert` fail with `PREFAB_NOT_LOADED` and change nothing.
  `refresh_instances` skips the instances, in both modes.
- All four refuse while the new read is still running too; `diff` does so without a word in the log. After a failed read
  it logs one WARN for that payload.

Placed instances are entities of their own, so saving the scene writes what they hold. `load_file()` parses the file and
does not use the cached payload. The next successful read publishes a complete payload, and the same call works again;
the next module change starts another read.

## One entity without its children

`scene_serializer::save_entity(scene, entity, writer)` writes one entity in the prefab format, without its
subtree: it is `save_subtree` for the entity alone, and `capture_entity(scene, entity)` returns the same thing as
an `ecs::entity_archive` of one entry. The editor's play-mode persist uses it to restore one entity on its own,
without touching its children.

- The entity keeps its guid and its name, which also names the document.
- Its parent link is dropped, so the entry is a root.
- Every reflected entity reference that points outside the entity is written as null. Since nothing but the entity
  is in the archive, that includes a reference to its own child.
- A component whose own serializer writes its JSON (the scripting module's `script_component`) keeps the live ids
  of the entities it names. Retarget those yourself; the editor writes them through their guids.

`instantiate_subtree(scene, value, parent, true, index)` (`keepGuids` true) puts the entity back with its guid,
under the parent and at the sibling index you choose, and creates no children; the original must be gone by then,
or its guid collides (`DUPLICATE_GUID`). `save_entity` and `capture_entity` fail with `INVALID_ENTITY` for a dead
entity and `BAD_FORMAT` naming the entity for a `layer` index of 32 or more.

```cpp
#include "conjure/scene/scene_serializer.h"

#include "conjure/core/json/writer.h"

#include <string>

using namespace conjure;

// The entity alone, as prefab-format JSON: its components, its name and its guid.
core::result<std::string> entity_json(const scene::scene &level, ecs::entity entity) {
    core::json::writer out = {};
    CONJURE_TRY(scene::scene_serializer::save_entity(level, entity, out));
    return out.finish();
}
```

## Snapshots

`capture(scene)` returns a `scene_snapshot`: the typed archive of every entity in hierarchy order plus the root
order, owners, settings, name and the structure version at capture; no JSON is involved, so it is fast enough for
play and stop. The structure version is informational: `restore` cannot rewind the counter, which keeps counting
up through the restore like through any other structural change.
`restore(scene, snapshot)` clears the scene and instantiates the snapshot with the guids kept; on failure the
scene is left empty rather than half-restored. `snapshot.entity_count()` says how much it holds. Because a failed
restore cannot give the scene back, `capture` refuses what `restore` would refuse: an entity whose `layer` index is
32 or more fails the capture with `BAD_FORMAT` naming the entity, so play never starts on a scene that stop would
lose.

### Snapshots for Paste

`snapshot_scene` in `conjure/scene/prefab_nested.h` captures the writer's view of a scene in a
`prefab_file_snapshot`. It pairs the file with a map from part paths to live guids. Passing subtree
roots in `lift` lets the caller take parts out of a prefab in that file without changing the live
instance or its retained text. The returned names reflect any paths that changed.

Copy keeps the selected trees from this snapshot. Paste takes a separate snapshot of the destination,
assigns fresh guids, reconnects references, and compares the resulting file with the original.
The editor records the changed rows in both directions so Redo can reproduce the paste even after
another Copy. The typed Play snapshot above serves a different purpose.

### The scene manager's records

A script may load, unload or replace scenes during play. That changes the `scene_manager`'s records of the loaded
scenes, which a snapshot does not hold and `restore` does not touch, so a play session keeps them beside the snapshot.
The editor does this on play and stop.

- `scene_manager::capture_records()` returns a `scene_records`: a `captured_scene_record {info, batch}` for every
  loaded scene, in load order. `info` is the record with its roots left empty (the scene holds them), and `batch` is a
  copy of its asset batch, which keeps the scene's assets resident while the copy lives, also when the scene unloads
  during play.
- `restore_records(records)`, called once `restore` has put the entities back, retires every scene loaded now without
  touching an entity (`on_before_unload` does not fire), then loads each copied scene again under its own id, with
  the copied batch, in the copied order. The restored roots' owners name those ids.
- Every pending load and unload is dropped, one requested before the capture included, so none lands on the restored
  scene later; a dropped load fires no `on_load_failed`.

Scenes loaded during play are therefore forgotten, and unloaded or replaced ones come back under their ids. Ids
handed out since the capture stay retired, so a later load gets a new one. An empty `scene_records` retires every
record: that is what follows a failed `restore`, which leaves the scene empty. Unlike `unload`, `restore_records` does
not run `asset_manager::collect()`, which would also release assets that the restored scene reaches only through a
weak reference (a prefab an editor command loaded); what only the retired records' batches held goes at the next
collect.

```cpp
#include "conjure/scene/scene_manager.h"
#include "conjure/scene/scene_snapshot.h"

using namespace conjure;

// A play session in miniature: the scene a script loads during play is forgotten at stop.
core::result<void> play_and_stop(scene::scene_manager &scenes, const assets::asset_id &level) {
    CONJURE_TRY_ASSIGN(const scene::scene_snapshot snapshot, scene::capture(scenes.active()));
    const scene::scene_records records = scenes.capture_records();    // keeps the loaded scenes' assets resident

    CONJURE_TRY(scenes.load(level, scene::load_mode::ADDITIVE));      // what a script may do during play

    const core::result<void> restored = scene::restore(scenes.active(), snapshot);
    // The records follow the entities: a failed restore left the scene empty, so no record stays.
    scenes.restore_records(restored.has_value() ? records : scene::scene_records{});
    return restored;
}
```

### Asking a snapshot about one entity

A snapshot also answers questions about single entities, by guid: did this entity exist before play, and what
did it look like then? The editor asks them while playing. `capture` indexes every guid once (`guidIndex`, sorted
`snapshot_guid_entry {guid, entry}` rows), so each lookup is a binary search.

| Query | Answers |
|---|---|
| `contains(guid)` | the entity existed when the snapshot was taken; an entity created later is not in it |
| `find_entry(guid)` | its archive index, or `std::nullopt` |
| `entry_guid(entry)` | the guid of an archive entry, or `std::nullopt` (no guid, or out of range) |
| `subtree_guids(guid)` | the guids of its subtree as it was then, the entity first; empty for an unknown guid |
| `has_component(guid, id)` | it held that component then (a tag counts; `TRANSIENT` components are never captured) |
| `component_json(guid, id, scene)` | that component as JSON, in the form the editor reads a live component |

`component_json` writes an entity field of a reflected component as the guid of the entity it names, as the
editor's live read does. A component whose own serializer writes its JSON (the script component) names the live
entity of `scene` that carries the referenced guid, as its live JSON does. So a component the play session did
not change reads equal to its live JSON, with two exceptions:

- A running script's live JSON comes from its instance: its `started` and `created` flags and every field of its
  class. The snapshot holds the component as it was, with the fields set before play.
- A reflected field naming an entity destroyed since the capture holds that entity's guid in the snapshot's JSON,
  and null in the live read.

It fails with `GUID_NOT_FOUND` for a guid the snapshot does not hold, `UNKNOWN_COMPONENT` for an id the registry
does not know and `COMPONENT_NOT_PRESENT` when the entity did not have the component.

```cpp
#include "conjure/scene/scene_snapshot.h"

#include <optional>
#include <string>

using namespace conjure;

// True when the entity existed before play and its component still reads as it did then.
// 'liveJson' is the component as the editor reads it now.
bool unchanged_since_play(
  const scene::scene_snapshot &before,
  const scene::scene &level,
  ecs::entity entity,
  ecs::component_id id,
  const std::string &liveJson
) {
    const std::optional<core::uuid> guid = level.guid_of(entity);
    if (!guid.has_value() || !before.has_component(*guid, id)) {
        return false;
    }
    const core::result<core::json::document> then = before.component_json(*guid, id, level);
    return then.has_value() && then.value().to_string() == liveJson;
}
```

> [!IMPORTANT]
> A snapshot you assemble by hand, rather than with `capture`, has no index: every by-guid query answers "not
> found" until you call `index_guids()` once its archive is complete. Entries without a guid, or with the null guid, are
> not indexed, and when two entries share a guid the first in archive order wins.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `static result<void> scene_serializer::save_scene(const scene &, core::json::writer &)` | write the scene format |
| `static result<void> scene_serializer::save_scene_file(const scene &, vfs::file_system &, string_view path)` | atomic file write |
| `static result<scene_document> scene_serializer::parse_document(const json::value &, const ecs::component_registry &)` | header and archive |
| `static result<prefab_document> scene_serializer::parse_prefab(const json::value &, const ecs::component_registry &)` | prefab format |
| `static result<void> scene_serializer::write_prefab(const prefab_document &, json::writer &)` / `write_document(const scene_document &, json::writer &)` | writers |
| `static result<instantiate_report> scene_serializer::load_scene(scene &, const scene_document &, scene_id owner, guid_policy)` | instantiate |
| `static result<instantiate_report> scene_serializer::load_scene_file(scene &, vfs::file_system &, string_view, scene_id, guid_policy)` | read, parse, load |
| `static result<void> scene_serializer::save_subtree(const scene &, entity root, json::writer &)` | a subtree in prefab format |
| `static result<void> scene_serializer::save_entity(const scene &, entity, json::writer &)` / `static result<ecs::entity_archive> capture_entity(const scene &, entity)` | one entity without its children |
| `static result<entity> scene_serializer::instantiate_subtree(scene &, const json::value &, entity parent, bool keepGuids, u32 index = APPEND_CHILD)` | parse and place |
| `static result<ecs::entity_archive> scene_serializer::capture_subtree(const scene &, entity root, ecs::archive_options = {})` | hierarchy-ordered capture |
| `static void scene_serializer::bind_asset_refs(ecs::world &, span<const entity>, assets::asset_manager &, vector<asset_id> *outIds)` / `bind_entity(world &, entity, asset_manager &)` | the bind pass |
| `result<instantiate_report> scene::instantiate_archive(const shared_ptr<const entity_archive> &, u32 count, const instantiate_options &, span<entity> outRoots)` | the primitive behind all of the above |
| `scene_manager(ecs::world &, assets::asset_manager &)` | construction |
| `result<scene_id> scene_manager::load(const asset_id &, load_mode = REPLACE)`, `load_file(vfs::file_system &, string_view, load_mode = REPLACE)` | synchronous loads |
| `load_request_id scene_manager::request_load(const asset_id &, load_mode = ADDITIVE)`, `void request_unload(scene_id)`, `void apply_pending_loads()` | deferred |
| `bool scene_manager::keep(entity root, bool enabled = true)` | keep a root or release its mark |
| `result<void> scene_manager::unload(scene_id)`, `void unload_all()` | unloads |
| `bool scene_manager::unload_leaves_nothing_alive(scene_id, span<const entity> roots, vector<entity> &unloading) const` | whether an unload leaves no entity alive |
| `scene_records scene_manager::capture_records() const`, `void restore_records(const scene_records &)` | the loaded-scene records of a play session, with their asset batches |
| `core::event<scene_id, span<const entity>> &on_before_unload()`, `event<scene_id> &on_loaded()`, `event<load_request_id, const error &> &on_load_failed()` | events |
| `result<prefab_document> prefab::build_document(const scene &, entity root, string_view name)` | capture |
| `result<entity> prefab::instantiate(scene &, const prefab_asset &, const instantiate_options & = {})` | one instance |
| `result<void> prefab::instantiate_many(scene &, const prefab_asset &, u32 count, const instantiate_options &, span<entity> outRoots)` | many |
| `result<prefab_diff> prefab::diff(const scene &, entity root)`, `result<void> revert(scene &, entity root)`, `result<prefab_document> apply(const scene &, entity root)` | overrides |
| `result<scene_snapshot> capture(const scene &)`, `result<void> restore(scene &, const scene_snapshot &)` | play / stop |
| `bool scene_snapshot::contains(const uuid &)`, `optional<u32> find_entry(const uuid &)`, `optional<uuid> entry_guid(u32)`, `vector<uuid> subtree_guids(const uuid &)`, `bool has_component(const uuid &, component_id)`, `void index_guids()` | by-guid queries |
| `result<json::document> scene_snapshot::component_json(const uuid &, component_id, const scene &live)` | a component as it was, in the live read's form |
| `result<void> register_asset_types(assets::asset_type_registry &, assets::importer_registry &, const ecs::component_registry &)` | `conjure.scene.scene` (`.scene.json`) and `conjure.scene.prefab` (`.prefab.json`) |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Scenes and the hierarchy](scenes-and-hierarchy.md), [Archives and serialisation](../../ecs/guides/archives-and-serialization.md), [Database, importers and hot reload](../../assets/guides/database-and-import.md)
- 🛠 Handbook: [Scene module](../../scene.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
