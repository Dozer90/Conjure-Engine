---
kind: module
---

[Engine](../engine.md)

# Scene
<!-- doc-template:module -->

|---|---|
| Type | Module |
| Namespace | `conjure::scene` |
| Include Folder Path | `engine/include/conjure/scene` |
| Source Folder Path | `engine/src/scene` |

<!-- doc-content:purpose:start -->
`conjure::scene` (target `conjure_scene`, alias `conjure::scene`) is the module that turns one `ecs::world`
into an authored scene: the parent/child hierarchy with local, world and render transforms, names, tags, layers
and guids, `.scene.json` / `.prefab.json` files over the ECS archive pipeline, fully materialised prefab instances,
in-memory snapshots and the `scene_manager` that loads and unloads scene assets. This chapter is for people
changing the module or building on it (physics, the engine's scene subsystem, the editor): how the hierarchy is
stored, how one structural change becomes one flush, the propagation algorithm, the instantiation and link pass,
the file format, threading and tests.

See `engine/src/scene/README.md` for additional implementation notes.
<!-- doc-content:purpose:end -->

## Dependency Graph

![Scene module dependencies](../../assets/diagrams/engine-scene-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [components.h](scene/components.md) | The scene components. | [`children`](scene/components/children.md)<br>[`conjure::ecs::component_name<conjure::scene::depth_tag<Depth>>`](scene/components/conjure-ecs-component-name-conjure-scene-depth-tag-depth.md)<br>[`depth_tag`](scene/components/depth-tag.md)<br>[`detail::depth_tag_name`](scene/components/detail-depth-tag-name.md)<br>[`disabled`](scene/components/disabled.md)<br>[`guid`](scene/components/guid.md)<br>[`inactive`](scene/components/inactive.md)<br>[`interpolated_transform`](scene/components/interpolated-transform.md)<br>[`layer`](scene/components/layer.md)<br>[`local_bounds`](scene/components/local-bounds.md)<br>[`local_transform`](scene/components/local-transform.md)<br>[`name`](scene/components/name.md)<br>[`parent`](scene/components/parent.md)<br>[`prefab_instance`](scene/components/prefab-instance.md)<br>[`prefab_link`](scene/components/prefab-link.md)<br>[`render_world_transform`](scene/components/render-world-transform.md)<br>[`scene_component_ids`](scene/components/scene-component-ids.md)<br>[`tag`](scene/components/tag.md)<br>[`transform_dirty`](scene/components/transform-dirty.md)<br>[`transform_state`](scene/components/transform-state.md)<br>[`world_transform`](scene/components/world-transform.md) |
| [entity_label.h](scene/entity-label.md) | Declarations for <code>entity_label.h</code>. |  |
| [guid_index.h](scene/guid-index.md) | The guid -&gt; entity index of a scene. | [`guid_index`](scene/guid-index/guid-index.md) |
| [hierarchy.h](scene/hierarchy.md) | Read-only tree queries over a world&#x27;s parent / children / <code><a href="scene/components/depth-tag.html">depth_tag</a></code> components. | [`hierarchy`](scene/hierarchy/hierarchy.md) |
| [log_category.h](scene/log-category.md) | Declarations for <code><a href="core/log/log-category.html">log_category</a>.h</code>. |  |
| [prefab.h](scene/prefab.md) | Prefabs: fully materialised instances marked with <code><a href="scene/components/prefab-instance.html">prefab_instance</a></code> on the root and <code><a href="scene/components/prefab-link.html">prefab_link</a></code> on every entity. | [`entity_diff`](scene/prefab/entity-diff.md)<br>[`prefab_asset`](scene/prefab/prefab-asset.md)<br>[`prefab_builder`](scene/prefab/prefab-builder.md)<br>[`prefab_builder::node`](scene/prefab/prefab-builder-node.md)<br>[`prefab_builder::node_component`](scene/prefab/prefab-builder-node-component.md)<br>[`prefab_diff`](scene/prefab/prefab-diff.md) |
| [prefab_nested.h](scene/prefab-nested.md) | Connected prefabs: a prefab or scene file that holds another prefab names it and says what it changed, and no longer carries a copy of its parts. | [`brought_scene`](scene/prefab-nested/brought-scene.md)<br>[`compared_part`](scene/prefab-nested/compared-part.md)<br>[`comparison_link`](scene/prefab-nested/comparison-link.md)<br>[`copy_change`](scene/prefab-nested/copy-change.md)<br>[`copy_comparison`](scene/prefab-nested/copy-comparison.md)<br>[`file_change`](scene/prefab-nested/file-change.md)<br>[`file_entity`](scene/prefab-nested/file-entity.md)<br>[`file_instance`](scene/prefab-nested/file-instance.md)<br>[`file_reference`](scene/prefab-nested/file-reference.md)<br>[`join_result`](scene/prefab-nested/join-result.md)<br>[`joined_entry`](scene/prefab-nested/joined-entry.md)<br>[`joined_tree`](scene/prefab-nested/joined-tree.md)<br>[`joined_version`](scene/prefab-nested/joined-version.md)<br>[`kept_switch`](scene/prefab-nested/kept-switch.md)<br>[`kept_wait`](scene/prefab-nested/kept-wait.md)<br>[`listed_guid`](scene/prefab-nested/listed-guid.md)<br>[`numbered_reference`](scene/prefab-nested/numbered-reference.md)<br>[`old_name`](scene/prefab-nested/old-name.md)<br>[`older_match`](scene/prefab-nested/older-match.md)<br>[`part_difference`](scene/prefab-nested/part-difference.md)<br>[`part_place`](scene/prefab-nested/part-place.md)<br>[`planned_prefab`](scene/prefab-nested/planned-prefab.md)<br>[`prefab_draft`](scene/prefab-nested/prefab-draft.md)<br>[`prefab_file`](scene/prefab-nested/prefab-file.md)<br>[`prefab_file_snapshot`](scene/prefab-nested/prefab-file-snapshot.md)<br>[`prefab_lookup`](scene/prefab-nested/prefab-lookup.md)<br>[`prefab_path`](scene/prefab-nested/prefab-path.md)<br>[`prefab_reference`](scene/prefab-nested/prefab-reference.md)<br>[`prefab_texts`](scene/prefab-nested/prefab-texts.md)<br>[`scene_text`](scene/prefab-nested/scene-text.md)<br>[`waiting_part`](scene/prefab-nested/waiting-part.md)<br>[`written_scene`](scene/prefab-nested/written-scene.md) |
| [register.h](scene/register.md) | Registration entry points the engine&#x27;s <code>scene_subsystem</code> calls: the component types (startup step 10), the two asset types with their importers, and the four systems. |  |
| [scene.h](scene/scene.md) | One authored <code><a href="scene/scene/scene.html">scene</a></code> over one <code><a href="ecs/world/world.html">ecs::world</a></code>: roots in order, the hierarchy and transform operations, names, tags, layers, guids, enabled state, the destroy queue and the archive instantiation shared by <code><a href="scene/scene/scene.html">scene</a></code> files, prefabs, duplication and snapshots. | [`instantiate_options`](scene/scene/instantiate-options.md)<br>[`instantiate_report`](scene/scene/instantiate-report.md)<br>[`root_entry`](scene/scene/root-entry.md)<br>[`scene`](scene/scene/scene.md)<br>[`scene::operation_scope`](scene/scene/scene-operation-scope.md)<br>[`scene::repair_entry`](scene/scene/scene-repair-entry.md)<br>[`scene_id`](scene/scene/scene-id.md) |
| [scene_error.h](scene/scene-error.md) | Failure conditions reported by the scene module. |  |
| [scene_manager.h](scene/scene-manager.md) | Scene residency: the one scene over the world, the loaded scene records with their <code><a href="assets/asset-manager/asset-load-batch.html">asset_load_batch</a></code>, synchronous and deferred loads (replace or additive), unloads that cascade through the scene and release the assets, the layer names and the transform system the engine registers. | [`captured_scene_record`](scene/scene-manager/captured-scene-record.md)<br>[`layer_table`](scene/scene-manager/layer-table.md)<br>[`load_request_id`](scene/scene-manager/load-request-id.md)<br>[`loaded_scene_info`](scene/scene-manager/loaded-scene-info.md)<br>[`scene_manager`](scene/scene-manager/scene-manager.md)<br>[`scene_manager::loaded_record`](scene/scene-manager/scene-manager-loaded-record.md)<br>[`scene_manager::pending_load`](scene/scene-manager/scene-manager-pending-load.md)<br>[`scene_manager::tracked_load`](scene/scene-manager/scene-manager-tracked-load.md)<br>[`scene_records`](scene/scene-manager/scene-records.md) |
| [scene_serializer.h](scene/scene-serializer.md) | Stateless file and archive operations over a scene. | [`prefab_document`](scene/scene-serializer/prefab-document.md)<br>[`scene_document`](scene/scene-serializer/scene-document.md)<br>[`scene_serializer`](scene/scene-serializer/scene-serializer.md) |
| [scene_snapshot.h](scene/scene-snapshot.md) | Everything needed to put a scene back the way it was. | [`scene_snapshot`](scene/scene-snapshot/scene-snapshot.md)<br>[`snapshot_guid_entry`](scene/scene-snapshot/snapshot-guid-entry.md) |
| [transform_system.h](scene/transform-system.md) | Transform propagation: the body of <code>scene.propagate_transforms</code>. | [`propagation_stats`](scene/transform-system/propagation-stats.md)<br>[`transform_system`](scene/transform-system/transform-system.md)<br>[`transform_system::chunk_tally`](scene/transform-system/transform-system-chunk-tally.md)<br>[`transform_system::level_chunk`](scene/transform-system/transform-system-level-chunk.md)<br>[`transform_system::run_counters`](scene/transform-system/transform-system-run-counters.md) |

## Breakdown

<!-- doc-content:breakdown:start -->
### Shape of the module

`engine/src/scene/CMakeLists.txt` declares the module with `conjure_add_module(scene... PUBLIC_DEPS conjure::core
conjure::ecs conjure::assets)`, guarded by the presence of the two targets. There is no third-party dependency
and no include of the renderer, physics or scripting anywhere in the module: those modules read the
scene's `parent` and transform columns, and scripts travel through `script_component`'s own hooks.

| Header | Main types | C++ guide |
|---|---|---|
| `components.h` | the scene components and `scene_component_ids` | [Scenes and the hierarchy](scene/guides/scenes-and-hierarchy.md) |
| `scene.h` | `scene`, `scene_id`, `root_entry`, `guid_policy`, `instantiate_options`, `instantiate_report` | same |
| `hierarchy.h`, `guid_index.h` | `hierarchy` (read-only tree queries), `guid_index` | same |
| `transform_system.h` | `transform_system`, `propagation_stats`, `compute_world_transform()` | same |
| `register.h` | `register_components`, `register_asset_types`, `register_systems`, the system and importer names | same |
| `scene_serializer.h` | `scene_document`, `prefab_document`, `scene_serializer` (`save_entity` / `capture_entity`: one entity without its children) | [Scene files, prefabs and snapshots](scene/guides/scene-files-and-prefabs.md) |
| `prefab.h` | `prefab_asset`, `prefab_diff`, `prefab::*`, `prefab_builder` | same |
| `scene_snapshot.h` | `scene_snapshot` (the guid index and its by-guid queries), `snapshot_guid_entry`, `capture`, `restore` | same |
| `scene_manager.h` | `scene_manager`, `load_mode`, `loaded_scene_info`, `layer_table` | same |
| `scene_error.h`, `log_category.h` | `scene_error` (17 codes), `LOG_SCENE` | not user-facing |

Private: `archive_tools.{h,cpp}` (typed reads, deep cloning and the hierarchy shape of an archive, asset reference
collection, `check_loadable`), `asset_ref_raw.h` (the `{uuid, slot}` view the bind pass writes, pinned by
`static_assert`s and a runtime self-test), `scene_json.{h,cpp}` (file headers), `scene_observers.cpp`,
`scene_link_pass.cpp` (`instantiate_archive`, hierarchy repair), `transform_propagation.cpp` (the chunk pass),
`scene_loader.{h,cpp}` (asset loaders), `prefab_importer.{h,cpp}` (importers), one `.cpp` per public header.

### Hierarchy storage

`parent {entity value; u32 siblingIndex}` is the single serialised truth (12 bytes: `entity` is 4-byte aligned,
so 's 16 does not apply; the C# mirror follows `type_info::layout_hash()`). `children` (TRANSIENT
`small_vector<entity, 4>`) is the cache, added to a parent on its first child and kept sorted with dense sibling
indices. Depth is one tag component per level (`depth_tag<D>`, `"conjure.scene.depth_DD"`, roots carry none), so
`scene.propagate_transforms` dispatches its level jobs with `job_system::parallel_for` one level at a time and
every parent is finished in the previous level's join. `scene` itself holds the ordered roots
(`root_entry {entity, owner}`), the guid index, the opaque settings document, the name, the destroy and repair
queues and a scratch `command_buffer`.

The root list keeps holes: a removal leaves a null entry instead of shifting the list, and a hash map from each
packed root to its slot makes finding a root, or learning that an entity is none, a lookup. `compact_roots` closes
the holes in one pass before `roots()` or a root position is read, and at once when they are at least 64 and at
least as many as the roots. Removals cost O(1) amortised in any order, appending leaves the holes open, and a middle
insert closes them first and costs O(n)
([The cost of the root list](scene/guides/scenes-and-hierarchy.md#the-cost-of-the-root-list)).

Membership of a loaded scene asset is "the root it hangs under": a root reparented under another scene's root
changes owner implicitly; detaching it again gives it the owner of the tree it came from.

### One structural change, one flush

`create_entity` builds the final mask (guid, name, `local_transform` and its companions, `transform_dirty`,
`parent`, depth tag, `inactive`) and creates once. `set_parent`, `set_enabled`, `add_transform` and the link pass
record depth retags, dirty and inactive changes into the scratch buffer and flush once, so every touched entity
moves at most once. Failures (`SELF_PARENT`, `HIERARCHY_CYCLE`, `HIERARCHY_TOO_DEEP`, `INVALID_ENTITY`,
`DUPLICATE_GUID`) are checked before anything changes. `transform_dirty` goes only to entities that carry a
`local_transform`: the propagation pass is its only remover and never visits a transformless entity. A
null-template `create_entities` is one structural operation (one `structure_version()` bump) and, like the
template path, leaves nothing behind and announces nothing when a creation fails.

Observers tolerate the raw ECS: `observe_destroyed` enqueues `destroy_entity(child)` per child so a subtree dies
without recursion; a raw `add/remove<parent>` unlinks where it can and queues a repair that
`scene.apply_hierarchy_changes` (TRANSFORM, EXCLUSIVE, before propagation) applies in the same frame with one WARN
per frame. `deferred_set_parent` (the bindings' locked-scope route) records the same commands plus a repair
entry that names the parent the flush installs; the entry waits while the caller's buffer is unflushed and is
applied silently by the first pass after it, counted against an expected-repairs counter. Repairs are applied one
flush each because `retag_subtree` and `refresh_inactive_subtree` decide from the live mask.

Raw entities are adopted. A loose entity (alive, without `parent` and not a root) becomes the last authored root
when a scene mutator gives it a scene component (`add_transform`, `ensure_guid`, `set_guid`, `set_name`, `set_tag`,
`set_layer`, `set_enabled(e, false)`: at once, inside the operation), or when a raw add of `name`, `tag`, `layer`,
`disabled` or `guid` outside a scene operation fires their ADDED observers, which queue an adoption entry that
`scene.apply_hierarchy_changes` applies without the raw-edit WARN. A `local_transform` alone adopts nothing, so the
bare entities of a script's batch spawn stay raw
([Raw entities join the scene](scene/guides/scenes-and-hierarchy.md#raw-entities-join-the-scene)).

### Transform propagation

A chunk is recomputed when its `local_transform` column changed since the previous run (`since_version`), when it
carries `transform_dirty`, when a row's parent was recomputed this run (`transform_state::lastUpdateRun`, written by the
parent's level and read after the join), or when an interpolated pose is involved; a chunk that needs nothing is left
unstamped (`chunksSkipped`). Both matrices are written in one visit: `render` is the lerp of `interpolated_transform`
for the entity itself, `parentRender * local` below one, and the world matrix elsewhere; the `INTERPOLATED_SUBTREE` bit
carries the mode down the tree. With interpolation disabled (`set_interpolation_enabled(false)`, which the editor uses
while editing and while play is paused, and `enable_interpolation_after`, which it uses at Play and Resume to wait for
the first fixed step) the poses are left out and every row is drawn from its world matrix. A transformless ancestor contributes the identity but does not cut the
chain. Dirty tags are removed through the grain command buffers, so the second frame after a structural change
recomputes the moved rows once more and the pass is allocation-free from the third; the ECS scheduler keeps its stage
scratch in the phase state, so the whole TRANSFORM phase is gated with `CONJURE_CHECK_NO_ALLOCATIONS` in the tests.

Grain jobs read their parents' columns through `world::get_raw(entity, id) const`, which is safe while the world is
locked (no structural change can move a row) as long as no grain writes that column at the same time; the level
join guarantees it.

### Instantiation and the link pass

`instantiate_archive` validates the archive, its shape (pre-order, depths, cycles), every `layer` index
(`detail::check_layers`: 32 or more is `BAD_FORMAT` naming the entry) and the guid policy before
anything exists, then runs `world::instantiate_batch` once with an `outEntities` vector, which reports every
created id copy-major in entry order (entries without components included, so an empty entity in a file is a
plain root). Guids are regenerated and rebound where the policy says so (both regenerate policies also give a
null guid a fresh one; `KEEP` leaves it null); the link pass gathers the children of every new internal node in
a side table, sorts them by the persisted sibling index, renumbers through the live `parent` links and records
the `children` component together with depth tags, companions, dirty and inactive tags and the root overrides
into one flush. Archive roots attach under `options.parent`, a live external parent or the root list. The bind
pass then resolves every `asset_ref` through `asset_manager::bind_slot` and lists the bound ids in the
report. `scene::on_assets_bound()` is emitted with the same ids when there are any. The prefab functions emit it for the
prefab an instance's marker names, and so does whoever writes a component's references and binds them. A handler may
request loads, but not change the scene.

The `layer` component is a grouping label for `find_by_layer`, scripts and the editor. The renderer extraction
never reads it: a mesh's visibility is `mesh_renderer_component::layerMask & camera_component::layerMask`, and
sprites are not masked. The range check exists because `set_layer` is not the only writer: a file, a prefab or a
raw component write (the editor's `component.set` goes through `component_from_json`, which ignores the reflected
maximum) can carry any `u8`, and every archive reaches the world through `instantiate_archive`. Every capture
runs the same check with the captured entities, so the message names the entity: `capture`, `capture_subtree`
(and so `duplicate_subtree`, `build_document` and `save_subtree`), `capture_entity` (and so `save_entity`) and
`save_scene`. Without it, play/stop would
lose the scene (`restore` clears before it instantiates), the editor's undo of `entity.destroy` could not bring
the subtree back, and a saved file would fail to load.

### Files, prefabs and snapshots

Header keys `format`, `version`, `name`, `settings` (canonical), `roots` (guid strings), `archive`
(`ecs::write_archive_json` of every entity in hierarchy order, each entity's component keys in name order: UTF-8
byte order, as in the canonical cooked form, so a file does not depend on the component ids of the build that
saved it). Unknown components survive through `unresolved_components` and are written in the same order; save, load,
save is byte-identical unless the load repaired a rotation. A file from before (keys in id order) is reordered once, by
its next
save. `capture_subtree` drops the root's
`parent` (unless external references are kept) so entry 0 of a prefab is a true root; `parse_prefab` enforces a
single root at entry 0 (`BAD_FORMAT` for an empty archive, `PREFAB_MULTIPLE_ROOTS` otherwise, one helper shared
with `build_document`, `instantiate_many` and `revert` that formats its message only on failure) and unique entry
guids (`DUPLICATE_GUID`).

Prefab instances are fully materialised: `prefab_instance` on the root, `prefab_link` on every entity.
`diff` matches entries by link guid, compares components as canonical JSON with the instance's local references
remapped to the asset's indices, and treats `parent` by parent guid plus sibling index. `revert` checks that the
asset still fits at the instance's place (archive, single root, depth limit, layer range) before it destroys
anything, then re-instantiates there with the old root guid; `apply` writes the link guids as entry guids (a
repeated link guid, as a duplicated entity carries, gets a fresh one) and drops the root marker; `unpack` stops at
nested instance roots unless recursive. `prefab_builder` produces a document from nodes and components by
registered name (also reserving `name` and `local_transform`, which come from `add_node`).

`capture_entity` and `save_entity` are `capture_subtree` and `save_subtree` for the entity alone. Both go through
the same private `capture_rooted` helper with a span of one entity and default `archive_options`: one entry, the
layer check, and the parent link removed from entry 0 by cloning the archive, so the entry is a root. Every
reflected entity reference outside the archive is dropped as for any subtree capture, a reference to the entity's
own child included, since the child is not captured. A component whose serializer owns its form (no reflection,
a `remapEntities` hook: the script component) is remapped by that hook only, which leaves an entity that is not a
remap target as it is, so its live ids survive into the archive and the caller retargets them; the editor's
play-mode persist writes them through their guids. `save_entity` names the prefab document after the entity.
`INVALID_ENTITY` for a dead entity.

A `scene_snapshot` is the typed archive of every entity in hierarchy order plus the root order, owners, settings,
name and the structure version at capture (informational, not restored); `restore` clears the scene and
instantiates with `KEEP` guids, and `capture` refuses a layer of 32 or more (see
[Instantiation and the link pass](#instantiation-and-the-link-pass)), so a captured snapshot never fails its
restore that way.

The editor asks a snapshot about single entities while playing, so `capture` ends with `index_guids()`: one pass
reading each entry's `guid` component into `guidIndex` (`snapshot_guid_entry {guid, entry}`), then a
`std::stable_sort` by guid. That is a per-capture cost of O(n log n) on top of the archive. Entries without a guid,
or with the null guid, are not indexed; the stable sort keeps the first of two entries sharing a guid in front, so
it wins the lookup. `contains`, `find_entry` and `has_component` are `std::lower_bound` searches over the index
(`has_component` then tests the entry's archive mask, so a tag counts); `entry_guid` reads the archive directly.
`subtree_guids` walks the archive's parent links (`detail::archive_parents`), repeating the pass until no entry
joins, so a hand-built archive with children before their parents works too; a capture needs one pass that adds
entries and one that confirms. A snapshot assembled by hand has no index until it calls `index_guids()`, and every
by-guid query answers "not found" before that.

`scene_snapshot::component_json(guid, id, live)` answers a component in the form the editor reads the live one:

| Component | How it is written |
|---|---|
| A tag | `{}` |
| Reflected | its default serializer writes the archive bytes, then every entity field (found by walking the reflection) is rewritten: an archive-local index becomes the referenced entry's guid string, an `{"external":"i:g"}` of a hand-built archive becomes the guid of that entity in `live`, and anything else null |
| Serializer-owned (no reflection, a `remapEntities` hook: the script component) | copied with its copy operation (`detail::component_image`), its references moved by the hook onto the entities of `live` that carry the referenced entries' guids (`NULL_ENTITY` when none does), written and destroyed again; this costs one guid lookup in `live` per indexed entry |
| No reflection and no hook | its serializer writes the archive bytes as they are |

The serializer-owned form lacks what the copy operation drops: a running script's `started` and `created` flags
are runtime state that the live JSON writes from the instance, so the editor's `play.persisted` strips them from
both sides before it compares. A reflected reference to an entity destroyed since the capture reads as the entry's
guid here and null in the live read. Failures: `GUID_NOT_FOUND`, `UNKNOWN_COMPONENT`, `COMPONENT_NOT_PRESENT`, and
`ARCHIVE_CORRUPT` when the stored bytes do not match the component's size.

The importers (`conjure.scene.scene_importer`, `conjure.scene.prefab_importer`) canonicalise the file and record
every asset reference as a dependency, so a `scene_manager::load` brings the referenced assets first. The asset
database picks them for `.scene.json` / `.prefab.json` through `importer_registry::find_for_path` (longest
registered suffix).

### Scene manager

`load` goes through `load_blocking` (dependencies first) and keeps the handle in the record's `asset_load_batch`;
`load_file` parses from a `vfs::file_system` and loads the referenced assets as a batch; `request_load` queues a
handle that `apply_pending_loads` (FRAME_BEGIN) applies once LOADED, in request order, dropping FAILED ones with
ERROR and `on_load_failed`.

`unload` transfers kept roots to `SCENE_ID_AUTHORED`. Their subtrees, scripts, and referenced assets survive.
The manager passes only the outgoing roots to `on_before_unload` while they are still alive. It destroys them
in reverse order, drops the record's handles, and runs `collect()`. A handler can load or unload scenes, so
the manager looks the record up again by ID after the event. If a handler unloaded the new scene, the load
returns `SCENE_NOT_LOADED` and leaves any newer record in that slot alone.

REPLACE first calls `detail::check_loadable`, including the layer range check. A rejected file leaves the
current scene intact. On success the manager retires the records in reverse load order and removes the
remaining unkept entities. It takes the new file's name and settings. ADDITIVE and REPLACE with kept roots
regenerate incoming GUIDs that collide and warn once. Reloading a level can create a second copy of a kept
object. `info()` and `loaded_scenes()` gather each record's current roots on every call.

`unload_all` clears the keep marks before retiring the records. When entities remain, it sends a final
`on_before_unload` with `SCENE_ID_AUTHORED` before `scene::clear()`. A replacing load with kept roots
can also send this event for other outgoing entities. If only kept roots remain, it skips the event.

`unload_leaves_nothing_alive(id, roots, unloading)` clears `unloading`. For `SCENE_ID_AUTHORED` with no kept
roots it returns true immediately. Otherwise it collects the outgoing subtrees depth first and compares
their size with `ecs::world::entity_count()`. A kept root or any other survivor keeps the result false.
Scripting then destroys only the outgoing instances, and the bindings retain script asset holds.

### Open items

- `tests/benchmarks/bench_scene.cpp` (`scene.transform_propagation_10k`, `scene.transform_propagation_10k_sparse`,
  `scene.snapshot_capture_restore_10k`, `scene.load_10k`) guards the propagation and snapshot budgets; the
  `set_parent_subtree_1k`, `instantiate_prefab_100` and `destroy_cascade_10k` scenarios are not
  written yet.
- A "physics wrote this" flag on `transform_state` would let the pass skip the redundant dirtying of bodies the
  physics pull just posed; deferred until measured.

### Related

- C++ guide: [Scenes, hierarchy and prefabs](scene/guides/index.md)
- 🛠 Handbook: [ECS module](ecs.md), [Assets module](assets.md)
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
`scene`, `scene_manager`, `guid_index`, the prefab functions and the serializer are owner-thread only (the
world's rules apply and return `WRONG_THREAD` / `STRUCTURE_LOCKED`); events fire on that thread.
`scene.propagate_transforms` is the only parallel code: grain jobs write `world_transform`,
`render_world_transform` and `transform_state` of their own rows, read their parents' columns through const
random access and add a local tally to relaxed counters once per job range. The asset loaders and importers run
on workers and touch only their inputs and `component_registry` lookups. Observers run synchronously inside
structural calls on the owner thread and only enqueue into the deferred buffer or push into scene-side queues.
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
- Any component on a scene entity is serialised by the ECS rules; a type whose state lives outside the ECS
  supplies `component_serializer` hooks through `component_type_desc::serializer` (what scripting does).
- `prefab_builder` lets a module turn its own data into a prefab without naming C++ types (the engine's
  `model_asset -> prefab` converter).
- `layer_table` and `transform_system::set_interpolation_enabled` are the engine's knobs (the project file layers,
  `interpolatePhysics`).
- `on_before_unload`, `on_loaded`, `on_load_failed`, `on_structure_changed`, `on_settings_changed` are the hooks
  for subsystems and the editor.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/scene/` builds `conjure_scene_tests`: one `test_<header>.cpp` per public header plus `test_name_tag_layer`,
`test_transform_propagation` and `test_scene_serialisation`. `scene_test_fixture.h` provides the test components
(`test_asset_holder`, `test_entity_holder`, `test_speed`), `scene_fixture` (registry, world, asset manager over a
memory source, `scene_manager`, scheduler with the four scene systems, `step()`, validation in the destructor)
and `for_each_job_mode`. The 10k propagation is gated for allocations both through a direct `system_context` and
through the scheduler's whole TRANSFORM phase. `test_scene_snapshot.cpp` covers the guid index of a capture and of
a hand-built snapshot (outside references and parents in any order), `has_component`, and `component_json` against
the live JSON of both component forms, including a reference to an entity destroyed after the capture;
`test_scene_serializer.cpp` covers `save_entity` / `capture_entity`, their dropped references and a
serializer-owned form left to the caller. The cross-module scenarios live in `tests/integration/`
(`test_assets_scene.cpp`, `test_scripting_scene.cpp`).

```
python tools/build.py --build-dir build/mod_scene --target conjure_scene_tests --test -R scene
```
<!-- doc-content:testing:end -->

<!-- doc-legacy-anchors:start -->
<a id="1-shape-of-the-module"></a>
<a id="10-tests"></a>
<a id="11-open-items"></a>
<a id="2-hierarchy-storage"></a>
<a id="3-one-structural-change-one-flush"></a>
<a id="4-transform-propagation"></a>
<a id="5-instantiation-and-the-link-pass"></a>
<a id="6-files-prefabs-and-snapshots"></a>
<a id="7-scene-manager"></a>
<a id="8-threading-model"></a>
<a id="9-extension-points"></a>
<a id="scene-module"></a>
<!-- doc-legacy-anchors:end -->
