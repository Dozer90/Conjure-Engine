# scene

The authored scene over one `ecs::world` (`conjure::scene`, target `conjure_scene`, wave 3a): a
parent/child hierarchy with local, world and render transforms, names, tags, layers and stable guids,
`.scene.json` / `.prefab.json` files over the ECS archive pipeline, fully materialised prefab instances,
in-memory snapshots for play/stop and a `scene_manager` that loads and unloads scene assets. Binding
design: `docs/design/13_scene.md`; the cross-area decisions it cites are R3, R25, R29, R45-R47 and R55
of `docs/design/09_cross_area_resolutions.md`. Public dependencies `conjure::core`, `conjure::ecs` and
`conjure::assets`; no renderer, physics or scripting include anywhere in the module.

## Public headers (`engine/include/conjure/scene/`)

| Header | Contents |
|---|---|
| `log_category.h` | `LOG_SCENE` (`"scene"`) |
| `scene_error.h` | `scene_error` (17 codes), `scene_error_name`, category `"scene"` |
| `components.h` | `parent`, `children`, `local_transform`, `world_transform`, `render_world_transform`, `interpolated_transform`, `transform_state` + `transform_state_flags`, `transform_dirty`, `depth_tag<1..31>`, `name`, `tag`, `layer`, `guid`, `disabled`, `inactive`, `local_bounds`, `prefab_instance`, `prefab_link`, `scene_component_ids`, `MAX_HIERARCHY_DEPTH`, `APPEND_CHILD`, `SCENE_FORMAT_VERSION` |
| `hierarchy.h` | `hierarchy`: `parent_of`, `children_of`, `sibling_index`, `depth_of`, `is_ancestor_of`, `root_of`, `subtree_height`, `for_each_in_subtree`, `collect_subtree`, `subtree_size` (iterative, never recursive) |
| `entity_label.h` | `label_of`: how a message names an entity, `2:1 (Sphere)` |
| `guid_index.h` | `guid_index`: `find`, `contains`, `insert` (first wins), `erase`, `rebind`, `reserve`, `clear` |
| `scene.h` | `scene_id`, `SCENE_ID_AUTHORED`, `root_entry`, `guid_policy`, `instantiate_options`, `instantiate_report`, `scene` |
| `transform_system.h` | `propagation_stats`, `transform_system` (`run`, `describe`, `set_interpolation_enabled`, `last_stats`), `compute_world_transform` |
| `scene_serializer.h` | `scene_document` / `scene_asset`, `prefab_document`, format and extension constants, `scene_serializer` (save, parse, load, `save_subtree`, `save_entity`, `instantiate_subtree`, `capture_subtree`, `capture_entity`, `bind_asset_refs`, `bind_entity`) |
| `scene_snapshot.h` | `snapshot_guid_entry`, `scene_snapshot` (`guidIndex`, `index_guids`, `contains`, `find_entry`, `entry_guid`, `subtree_guids`, `has_component`, `component_json`), `capture`, `restore` |
| `prefab_nested.h` | Stable member guids, the version 2 text of prefabs and scenes, and matching older copies by link and name. The editor writes version 2. A file from before it is still read. |
| `prefab.h` | `prefab_asset`, `entity_diff_kind`, `entity_diff`, `prefab_diff`, namespace `prefab` (`build_document`, `mark_instance`, `instantiate`, `instantiate_many`, `adopt_deferred`, `instance_root_of`, `diff`, `revert`, `apply`, `refresh_instances`, `unpack`), `prefab_builder` |
| `prefab_nested.h` | `apply_part` and `diff_part` for component changes inside connected prefabs; `join` (a file and the prefabs in it become one tree, with a table that says where each part comes from), `lead_path` and `first_path` for the names a prefab gave up |
| `scene_manager.h` | `load_mode`, `load_request_id`, `loaded_scene_info`, `layer_table`, `scene_manager` |
| `register.h` | `register_components`, `register_asset_types`, `register_systems`, the system and importer name constants |

Private (`engine/src/scene/`): `archive_tools.{h,cpp}` (typed reads, deep cloning and the hierarchy
shape of an `entity_archive`, asset reference collection), `asset_ref_raw.h` (the `{uuid, slot}` view the
bind pass writes through, pinned by `static_assert`s and a runtime self-test), `scene_json.{h,cpp}` (file
headers), `scene_observers.cpp`, `scene_link_pass.cpp` (`instantiate_archive`, hierarchy repair),
`transform_propagation.cpp` (the chunk pass), `scene_loader.{h,cpp}` (asset loaders),
`prefab_importer.{h,cpp}` (importers), `prefab_join.{h,cpp}` (the join of connected prefabs, and the walk over
the entity fields of a part's JSON), `prefab_capture.{h,cpp}` (a joined tree as the text of its file again, old
text first, and the plans of Apply and Create: the new prefab file and the scene's text, nothing written or
changed yet), one `.cpp` per public header.

## How it works

- **One world, one scene.** `scene` holds the ordered roots (`root_entry {entity, owner}`), the guid index,
  the opaque settings document, the name, the destroy and repair queues and a scratch `command_buffer`.
  Membership of a loaded scene asset is "the root it hangs under": a root reparented under another
  scene's root changes owner implicitly; detaching it again gives it the owner of the tree it came from.
  The root list (code sweep F349) is `mRoots` with a `core::flat_hash_map` from each packed root to its
  slot: finding a root, or learning that an entity is none (every raw destroy and adoption check asks), is a
  lookup. A removal leaves a hole (a null entry) instead of shifting the list, so destroying roots in any
  order costs O(1) amortised; the last root is popped, with the holes behind it. `compact_roots` closes the
  holes (one pass, then the moved slots are reindexed) before `roots()` or a root position is read, and at
  once when they are at least 64 and at least as many as the roots left; appending a root leaves them open, and
  inserting one before the end closes them first (O(n), as before).
  The three members are `mutable` because `roots()` closes the holes (owner thread only, as every call).
- **Raw entities given a scene component are adopted (code sweep F042).** The mutators `add_transform`,
  `ensure_guid`, `set_guid`, `set_name`, `set_tag`, `set_layer` and `set_enabled(false)` list a live,
  parentless entity that is not a root yet (`adopt_if_loose`) as the last authored root, inside their
  operation so the observers stay quiet. A raw add of `name`, `tag`, `layer`, `disabled` or `guid` outside a
  scene operation (`world.add`, or a command buffer's flush: the bindings' deferred names, tags and layers,
  and the components recorded on the entities a query scope reserved) queues an adoption entry that
  `scene.apply_hierarchy_changes` applies like a repair, without the raw-edit WARN; an announced archive copy
  is left to its adoption. So a script's `Entity.Create("bullet")` is listed, found and saved like an authored
  entity, and appears in the editor's Hierarchy during Play. A `local_transform` alone adopts nothing:
  `entity_spawn`'s bare entities (no `SCENE_ENTITIES` flag) stay raw by design, so a raw transform-only entity
  still fails `validate`, as before.
- **Hierarchy storage.** `parent {value, siblingIndex}` is the single serialised truth; `children`
  (TRANSIENT `small_vector<entity, 4>`) is the cache, added to a parent on its first child and kept sorted
  with dense sibling indices. Depth is one tag component per level (`depth_tag<D>`, roots carry none), so
  `scene.propagate_transforms` dispatches its level jobs with `job_system::parallel_for` one level at a
  time: the parent of every entity in a level finished in the previous level's join.
- **Every structural change is one flush.** `create_entity` builds the final mask (guid, name,
  local_transform and its companions, transform_dirty, parent, depth tag, inactive) and creates once;
  `set_parent`, `set_enabled`, `add_transform` and the link pass record depth retags, dirty and inactive
  changes into the scratch buffer and flush once, so every touched entity moves at most once. Failures
  (`SELF_PARENT`, `HIERARCHY_CYCLE`, `HIERARCHY_TOO_DEEP`, `INVALID_ENTITY`, `DUPLICATE_GUID`) are checked
  before anything changes.
- **Observers tolerate the raw ECS.** `observe_destroyed` enqueues `destroy_entity(child)` per child so a
  10k subtree dies in one call without recursion; a raw `destroy_entity` of a root forgets the root. Raw
  `add/remove<parent>` unlinks immediately where it can and queues a repair that
  `scene.apply_hierarchy_changes` (TRANSFORM, EXCLUSIVE, before propagation) applies in the same frame
  with one WARN per frame (a raw edit its caller marked with `expect_reported_parent_edit`, a script's
  `Parent` write that the bindings report in C# words, is repaired the same way but left out of that WARN; the
  repair pass drops marks no event consumed); a raw detach keeps the owner of the tree it left (the REMOVED
  observer reads it while the link is still there), so the entity still dies with its loaded scene.
  A script overwriting an existing parent triggers no observer. `repair_reported_parent_write` unlinks a moved
  child immediately and queues the final link for the same repair. A reorder updates the existing list at once,
  so a later move wins. A write after a deferred move has flushed takes over its repair, including the unlink
  from the original parent's list. Repairs are
  applied one flush each: `retag_subtree` and `refresh_inactive_subtree` decide from the live mask, so two repairs
  on one subtree in a frame must each see the previous one landed (one archetype move per repaired entity,
  bounded by the repair count). `deferred_set_parent` (the bindings' locked-scope route, R55) records the
  same commands plus a repair entry that names the parent the flush installs: the entry waits in the queue
  while the caller's buffer is unflushed (a pass that runs before the flush leaves the tree alone) and is
  applied by the first pass after it, silently through the expected-repair count. Several calls for one
  child before the flush replace the entry's intent and must share the buffer (the count follows the net
  mask delta of one flush); a buffer that is dropped instead of flushed leaves its entry waiting and one
  later raw edit unwarned. The guid observers always index (first mapping wins; a raw duplicate warns),
  except the entities of an archive copy announced with `expect_adoption`; the `local_transform` observer
  adds missing companions; the `name`, `tag`, `layer`, `disabled` and `guid` ADDED observers queue the
  adoption above.
- **Deferred prefab copies (code sweep F164).** A copy recorded through `command_buffer::instantiate`
  (the bindings' `prefab_instantiate` inside a query scope) arrives at the flush with the archive's own
  guids, the same for every copy. The caller announces the reserved ids first
  (`command_buffer::instantiate_entities`, then `scene::expect_adoption`), so the guid observer neither
  indexes nor warns about them; once the buffer is flushed `prefab::adopt_deferred` gives every entity of
  the copy that carries a guid a fresh one (indexed through `set_guid`) and a `prefab_link` naming the guid
  it arrived with (its prefab entry's), as `instantiate` does, and ends the announcement. A copy that never
  comes alive (its root destroyed in the same buffer, a cleared buffer) is released by `release_adoption`
  or by `adopt_deferred` failing on the dead root; a root destroyed while announced releases its copy
  (`on_entity_destroyed`). `pending_adoption_count()` is the number still waiting. The state is two hash
  maps keyed by the packed entity (root to its copy, member to its root).
- **Propagation.** A chunk is recomputed as a whole when its `local_transform` column changed since the
  previous run (`since_version`), when it carries `transform_dirty` or when it holds interpolated poses;
  otherwise only its rows marked `transform_state::pending` are recomputed, the mark a parent's visit
  left on each child when it recomputed its world matrix (`transform_state::lastUpdateRun`, the S4
  stamp the child still reads), sits in an interpolated subtree or changed flags. Every level runs in
  three steps on the system thread: *collect* walks the level's chunks once (`query::for_each_chunk`),
  keeps the ones with work and counts their rows (a clean chunk costs one sequential scan of its 8-byte
  state column and is left unstamped, `chunksSkipped`; no parent is looked up for a clean row);
  *dispatch* splits the kept chunks into jobs of about `ROWS_PER_JOB` (128) dirty rows over
  `job_system::parallel_for` (inline without a job system or below `INLINE_ROW_LIMIT` = 512 rows, where
  the dispatch costs more than the rows; the limit is a fixed row count, not one per worker, see the
  deviations), each job resolving a row's parent once (consecutive siblings share the lookup) and
  marking the row's children through its own `children` column (a transformless child, S5, is not in
  any level: the mark goes to its children, an explicit stack bounded by `MAX_HIERARCHY_DEPTH`); then
  the `transform_dirty` tags of the recomputed chunks are removed through the system's command buffer.
  `describe()` declares reads `{local_transform, parent, children, interpolated_transform,
  transform_dirty}` and writes `{world_transform, render_world_transform, transform_state}`; the
  `children` read is what keeps a TRANSFORM-phase writer of the lists out of the pass's stage (the
  scheduler packs stages from the declared masks alone). Both matrices are written in one visit: `render` is the lerp of
  `interpolated_transform` for the entity itself, `parentRender * local` below one, and the world matrix
  elsewhere; the `INTERPOLATED_SUBTREE` bit carries the mode down the tree. With interpolation disabled
  (`set_interpolation_enabled(false)`) the pass leaves `interpolated_transform` out and every row is drawn from its
  world matrix: only fixed steps write those poses, so a caller turns interpolation off for the frames in which no
  step keeps them current, as the editor does while editing, while play is paused and before the first fixed step after
  play starts or resumes (#363). `enable_interpolation_after` records the completed step count on Play or Resume.
  Both a script reading a pose before propagation and the pass itself compare that count with the frame's count.
  A row that was drawn from the poses still carries `INTERPOLATED_SUBTREE`, so the first
  run after the switch rewrites its render matrix, and its children's, from the world matrix. A transformless ancestor
  contributes the identity (the pass and `compute_world_transform` both skip it and continue upwards). The second frame
  after a structural change recomputes the moved rows once more and the pass is allocation-free from the third (the
  level scratch, `mLevelChunks` and `mJobBounds`, keeps its capacity). Work is proportional to the dirty rows, where a
  dirty row is one of a stamped chunk or a descendant of one: moving one root recomputes every root of its chunk and
  their subtrees (S4 is chunk-granular), so `scene.transform_propagation_10k_sparse` (10 of 100 roots in one 67-row
  chunk) recomputes 6,770 of its 10,000 rows, 68 % of the dense scenario.
- **Instantiation (3.9).** `instantiate_archive` validates the archive, its shape (pre-order, depths,
  cycles), every `layer` index (`detail::check_layers`: 32 or more is `BAD_FORMAT` naming the entry, S15;
  `layer` is a grouping label, never a render mask) and the guid policy before anything exists, then runs
  `world::instantiate_batch` once with its `outEntities` vector, which reports every created id copy-major
  in entry order (entries without components included, so an empty entity in a file becomes a plain
  root). Guids are regenerated and rebound where the policy says so (the two regenerate policies also give
  a null guid a fresh one; `KEEP`, which snapshot restore and REPLACE loads use, leaves it null); the link
  pass gathers the children of every new internal node in a side table, sorts them by the persisted
  sibling index, renumbers through the live `parent` links and records the `children` component together
  with depth tags, companions, dirty and inactive tags and the root overrides into one flush, so each
  entity of the archive moves once; archive roots attach under `options.parent`, a live external parent or
  the root list. The bind pass then resolves every `asset_ref` through `asset_manager::bind_slot`.
- **Duplicate** keeps reflected links to other objects in the same world and remaps links inside
  the copy. An explicit root placement removes the parent link alone. Prefab files still clear
  links outside the captured subtree.
- **Captures (S15).** `capture`, `capture_subtree` (and so `duplicate_subtree`, `save_subtree` and the
  prefab `build_document`, `diff` and `apply`), `capture_entity` (and so `save_entity`) and `save_scene` run
  `detail::check_layers` on what they
  captured, with the captured entities, so a layer of 32 or more is `BAD_FORMAT` naming the entity before
  anything is destroyed or written. Otherwise play/stop (whose `restore` clears first), the editor's
  destroy undo and a saved file would carry a value that instantiation refuses. `refresh_instances` skips
  an instance whose `diff` fails, so it never reverts one.
- **Files.** Header keys `format`, `version`, `name`, `settings` (canonical), `roots` (guid strings),
  `archive` (`ecs::write_archive_json` of every entity in hierarchy order, each entity's component keys
  in name order: UTF-8 byte order, as in the canonical cooked form, so a file does not depend on the
  component ids of the build that saved it). Scene and prefab parsing replaces a non-finite or near-zero
  local rotation (length at most 1e-6) with identity in place before the archive becomes immutable.
  The first ten warnings identify the document and each affected entity. A final warning counts any
  remaining repairs. Saving keeps the repair. Old cached payloads are repaired in memory on each load
  until reimported. All other file rotations stay as written.
  Unknown components survive through `unresolved_components` and are written in the same order. After
  repairs, save -> load -> save is byte-identical. A file from before code sweep F606 (keys in id order)
  is reordered once, by its next save. Two old forms are rewritten at parse (`migrate_renamed_fields`): the
  character controller's `maxSlopeAngleDegrees`, and an audio listener's `active`, whose `false` becomes the off tag.
  On load, a guid index matches roots to the file header. Repeated guids consume roots in archive order
  when the load policy allows regeneration. The order check detects duplicate slots in the sorted positions
  before moving any roots.
  For script input, `storable_rotation` normalises recoverable rotations outside `ROTATION_UNIT_TOLERANCE`
  (2e-3 on squared length), preserving the exact components inside that tolerance.
  `capture_subtree` drops the root's `parent` (unless external references are kept) so entry 0 of a
  prefab is a true root; `parse_prefab` enforces a single root at entry 0 (`detail::check_prefab_roots`,
  shared with `build_document`, `instantiate_many` and `revert`: `BAD_FORMAT` for an empty archive,
  `PREFAB_MULTIPLE_ROOTS` otherwise, naming the misplaced root or the root count; the message naming the
  archive is formatted only on failure) and unique entry guids (`DUPLICATE_GUID`).
  `capture_entity` / `save_entity` (13_scene.md 3.14, added for the editor's play-mode persist, 04_editor.md
  3.13) are the same capture for the entity alone: the private `capture_rooted` helper over a span of one
  entity, so one entry, the layer check and the parent link removed from entry 0; every reflected reference
  outside it is dropped, a reference to its own child included. A component whose serializer owns its form
  (no reflection, a `remapEntities` hook: the script component) is moved by that hook only, and
  `ecs::entity_remap::remap` leaves a real entity that is not one of its targets as it is: the live ids of the
  entities it names stay, and the caller retargets them (the persist writes them through their guids).
  `save_entity` names the prefab document after the entity; `INVALID_ENTITY` for a dead entity. The editor
  puts the entity back with `instantiate_subtree(..., keepGuids = true, index)` without touching its children.
- **Values in Connected Prefabs.** `prefab_values.cpp` applies component changes before switches and compares
  the result of replaying previous changes with the current part. Entity fields compare by resolved target.
  The serializer's `keyedList` hook supplies entry keys and class defaults without a dependency on scripting.
  The functions operate on JSON in memory. They do not change the scene or prefab file format.
- **One copy change.** Pass a freshly resolved `copy_change` to `plan_scene_apply` or the Revert
  form of `plan_scene_step`. The plan splits the retained edit by part and field, follows reference
  numbers into the new source and verifies the join before publication. Unrelated placement stays local.
  An added or removed part is one change with every part below it that came or went with it: the comparison
  names them in `part_difference::below`, and `copy_change::below` takes them along.
- **Editing a Prefab.** `read_prefab_draft` keeps the source bytes and the nested versions shown in a private
  scene. Instantiate its archive once with `guid_policy::KEEP`. `write_prefab_draft` captures against those
  versions and checks the joined result against the live parts before the editor publishes it. The root stays
  an own part. Only the private scene needs a list of member guids. A save with no edits keeps the original bytes.
- **Files From Before Version 2.** A prefab file from before version 2 that holds copies is tied to their
  prefabs when it loads (`older_file_text`): its entries are matched, written as a text of today that shows
  the same, and joined. So its parts have the names a file of today gives them, and a scene can name them.
  The file keeps its look and doesn't follow its prefabs until an Apply in the editor writes it as a file of
  today. Until then every load pays for the match, about 16 microseconds per entity on the main thread
  (Development build): an older car of 1,001 entities takes 16 to 18 ms in one frame where a file of today
  takes 1 ms, and 1,000 small older prefabs take 382 ms in all where files of today take 43 ms. These are
  the known costs of a project that hasn't been converted. The way out is to convert its files: an Apply
  converts the older files around its prefab, and `prefab.convert_all` (planned) will convert a whole project.
  A scene from before version 2 is loaded as it was written (`older_scenes::AS_WRITTEN`): nobody names its
  parts from outside, so a game pays nothing for it. Only an editor asks for `older_scenes::TIED`, which
  loads the prefabs of its copies first and matches it the same way.
- **Prefabs (S9).** Instances are fully materialised: `prefab_instance` on the root, `prefab_link` on every
  entity. Create omits the root instance marker and keeps inner markers. Fresh placements take their
  root marker and entry link from the placed asset, even for older files. Loading a saved scene keeps
  its recorded markers. A link also carries its owning instance in memory. Only an unset owner infers the
  nearest marker, including the entity itself. Flat nested parts keep that fallback. Copies keep links only
  when the owner travels with them. A script move outside the instance leaves the part added.
  `diff` matches entries by link guid, compares components as canonical JSON with the instance's
  local entity references remapped to the asset's indices (so an added entity never shifts the others),
  and treats `parent` by parent guid plus sibling index. A script reference to a living object outside the
  instance counts as an override. Revert can drop it. Apply writes null to the prefab, leaving that override
  on the instance. A dead reference compares as null, even if a reload marked the link before the
  target died. Both sides use private copies for script comparison. A component that is on in one and off in the
  other (`"<name>:off"`) is one change under the component's name, also when its values differ; the archive holds the
  tag beside the component, so `revert` brings back both. `revert` first checks that the current asset still
  fits at the instance's place (archive, single root, depth limit, layer range) and only then
  re-instantiates there with the old root guid, so those failures leave the instance untouched; `apply`
  writes the link guids as entry guids (a repeated guid in an old scene gets a fresh one) and drops
  the root marker. `unpack` stops at nested instance roots unless
  recursive. `prefab_builder` produces a document from nodes and components by registered name (the
  engine's model converter uses it).
- **Copying objects.** `snapshot_scene` settles retained text against the prefab versions on display.
  It can lift nested parts in the resulting file and updates their part paths in the returned guid
  table. The [paste snapshot](../../../docs/handbook/engine/scene/guides/scene-files-and-prefabs.md#snapshots-for-paste)
  leaves the source scene intact.
- **Snapshots.** A `scene_snapshot` is the typed archive of every entity in hierarchy order plus the root
  order, owners, settings, name and the structure version at capture (informational: `restore` cannot
  rewind the counter, its clear and instantiate bump it like any structural change); `restore` clears the
  scene and instantiates with `KEEP` guids (an empty scene stays empty on failure), and `capture` refuses a
  layer of 32 or more so a captured snapshot never fails that way. It keeps the collection vector as
  `originals` in archive order. Before restore, Play can tell a reparented object from a replacement with
  the same guid by comparing the handle and generation. `capture` ends with `index_guids()`: one
  pass reading every entry's `guid` into `guidIndex` (`snapshot_guid_entry {guid, entry}`) and a
  `std::stable_sort` by guid, O(n log n) per capture, so the by-guid queries the editor's play-mode persist
  asks (04_editor.md 3.13) are binary searches: `contains` / `find_entry` (did the entity exist before play),
  `has_component` (the entry's archive mask; a tag counts, a `TRANSIENT` component is never captured),
  `subtree_guids` (the entity's subtree before play, through the archive's parent links, repeated until no
  entry joins so a hand-built archive may list children before parents) and `component_json`. `entry_guid`
  reads the archive. Entries without a guid or with the null guid are not indexed, and of two entries sharing
  a guid the first in archive order wins (the sort is stable). A hand-built snapshot calls `index_guids()`
  once its archive is complete; every by-guid query answers "not found" before that. `component_json(guid, id,
  live)` answers a component in the form the editor reads the live one: a tag is `{}`; a reflected
  component is written by its default serializer and every entity field rewritten. The snapshot escapes
  each field name (`~0`, `~1`) and verifies each JSON Pointer write to the field selected by reflection. It maps an
  archive-local index to the referenced entry's guid string and an `{"external":"i:g"}` of a hand-built archive to the
  guid of that entity in `live` (null otherwise); a component whose serializer owns its form (no reflection, a
  `remapEntities` hook: the script component) is copied (`detail::component_image`), its references moved through the
  hook onto the entities of `live` that carry the referenced guids (one `find_guid` per indexed entry), written and
  destroyed again; one with neither is written as stored. An unchanged component therefore reads equal to its live JSON,
  except for what a serializer writes from outside the component's bytes (a running script's live JSON comes from its
  instance: its `started` and `created` flags, which the script component's copy drops, and every field of its class)
  and a reflected reference to an entity destroyed since the capture (the entry's guid here, null in the live read).
  `GUID_NOT_FOUND`, `UNKNOWN_COMPONENT`, `COMPONENT_NOT_PRESENT` or `ARCHIVE_CORRUPT` (stored bytes of the wrong size)
  when there is nothing to read.
- **Scene manager.** `load` goes through `load_blocking` (dependencies first) and keeps the handle in the
  record's `asset_load_batch`; `load_file` parses from a `vfs::file_system` and loads the referenced assets
  as a batch; `request_load` queues a handle that `apply_pending_loads` (FRAME_BEGIN) applies once
  LOADED, in request order, dropping FAILED ones with ERROR and `on_load_failed`. For a transition,
  `request_tracked_load` also retains an answer by request ID. `load_result` stays empty until application
  or failure, then checks the exact scene generation in case a second load already replaced it.
  `load_error_text` names the path or scene for the player while the log keeps the full reason. Call
  `forget_load_result` when finished. Restoring Play records discards every answer. `unload` emits
  `on_before_unload` with the roots still alive (scripting destroys the unloading subtrees' script instances
  there, R29), destroys them in reverse, drops the handles and runs `collect()`. Handlers may load and unload
  scenes, so neither `unload` nor `apply_document` holds a record pointer across an event: both look the
  record up again by id, and a load whose scene a handler unloaded returns `SCENE_NOT_LOADED` without
  touching the newer scene that took over its record slot. `unload_all` unloads every record in reverse load
  order and, when any entity is left (authored content, raw entities), fires `on_before_unload` once more
  with `SCENE_ID_AUTHORED` and the remaining roots before `scene::clear()`; a scene a handler loaded
  meanwhile is cleared and retired with the rest. REPLACE first runs everything `instantiate_archive` would
  reject (`detail::check_loadable`: validation, empty entries, shape, layer range, duplicate guids) so a bad
  file leaves the current content in place. It then retires the old records, installs the new settings
  and name, and preserves guids unless a kept object owns one. ADDITIVE and replacement with kept roots
  regenerate incoming collisions with one WARN. `info()`
  and `loaded_scenes()` gather a record's roots from the scene on every call (a `restore()` or a reparent
  changes them), so `loaded_scene_info::roots` is never stale.
  `find_loaded` checks file paths against the current asset registrations in load order. Scripts can query
  and unload a scene opened in Edit by the same path as `Scene.ActivePath`.
- **Kept Roots.** `Scene.Keep` preserves a live root, its subtree at unload, scripts, and referenced assets.
  A retired root becomes authored. Reloading a level can create a second copy of a kept object.
  Unmarking or parenting clears the mark. Stop, project close, and shutdown clear the session.
- **`scene_manager::capture_records` / `restore_records`**: the load records an editor play session puts back
  beside `scene_snapshot` (3.14, code sweep F043).
- **`unload_leaves_nothing_alive(id, roots, unloading)`** is the query an `on_before_unload` handler asks:
  it clears `unloading`, returns true for `SCENE_ID_AUTHORED` with no survivors, and otherwise
  collects the subtrees of `roots` into `unloading` (`hierarchy::collect_subtree`,
  depth first) and returns true when they number at least the world's `entity_count()`. It counts the
  world, not the loaded records, so entities that belong to no record (an unsaved editor scene's authored
  entities, roots scripts spawn at run time) keep it false. The engine's `scripting_subsystem` destroys the
  instances in `unloading` (`script_runtime::destroy_entities`) and every instance (`destroy_all`) only when
  it is true, so `unload_all`'s per-scene passes destroy that scene's instances alone unless its subtrees are
  the whole world; `scripting_bindings_subsystem` clears the script asset residency on the same query.
  `test_scene_manager.cpp` holds it (`unload_leaves_nothing_alive counts the whole world, not the loaded
  records`).

## Deviations from `13_scene.md` worth knowing

- `instantiate_report::entities` lists every created entity (copy-major, archive order); the serializer,
  the snapshot and the prefab functions need it because `world::instantiate_batch` returns only roots.
- `scene` gained `set_guid`, `resolve_guid` (the `GUID_NOT_FOUND` form of `find_guid`), `set_root_owner`,
  `set_root_order`, `root_owner`, `tag_of`, `layer_of`, `pending_destroy_count` and
  `pending_repair_count`; `hierarchy` gained `subtree_size`; `scene_serializer` gained `write_document`
  and `collect_hierarchy_order`; `prefab_asset` carries its own `id` so a fresh instance can be bound to
  the asset it came from; `scene_manager::info` returns the record by value (`std::optional`).
- `scene::destroy` does not scan the queue for duplicates (O(1) per call): an entity queued twice is
  listed twice in `pending_destroy_count()` and dies once at `destroy_pending`.
- `scene::validate` requires a parentless entity to be a listed root only when it carries a scene
  component; raw ECS entities with gameplay components alone are ignored, so integration tests can mix
  them with a scene.
- `prefab_builder` also reserves `name` and `local_transform` (they come from `add_node`), so a JSON copy
  is `BUILDER_INVALID` instead of a duplicate component at `build()`.
- `parent` is 12 bytes (`entity` is 4-byte aligned, `01_ecs.md` reflection rule), not the 16 of R55; the
  C# mirror follows `type_info::layout_hash()`.
- A transformless ancestor contributes the identity but does not cut the chain: its own ancestors still
  apply, in the pass and in the fresh walk alike.
- The guid policy of a multi-copy instantiation is always `REGENERATE_ALL`. The editor's `prefab.instantiate`
  builds on that: for each root guid its request pins, it sets the root's guid and re-derives every other
  member's guid (a version-8 uuid from the root guid, the `prefab_link` guid and an ordinal), so a command file
  replays into the same guids; `prefab.revert` still gives the members fresh guids (04_editor.md 4.4).
- `set_enabled` is not a structural change: it does not bump `structure_version()`.
- `transform_dirty` is only added to entities that carry a `local_transform` (3.2 step 5 says "always"):
  the propagation pass is the tag's only remover and never visits a transformless entity, which would keep
  the tag forever. `set_parent`, `deferred_set_parent`, the repair pass and the link pass all skip them.
- `create_entities` with a null template is one structural operation (one `structure_version()` bump, one
  `on_structure_changed`) and atomic like the template path: when a creation fails, the entities the call
  already made are destroyed again without a bump and the error is returned, so a failed call announces
  nothing.
- `transform_state` carries a `pending` byte (in the padding of 3.4's `{lastUpdateRun, flags}`, still 8
  bytes) that the parent's level writes and the child's level clears: the design's pull-only stamp made
  every level look up every row's parent (O(N) random reads per frame whatever the dirty set); the mark
  keeps the stamp as the truth the child reads and adds the address where to read it. Written only when a
  transform changed, like the stamp, so it is not the per-frame dirty bit section 1 rejects.
- The pass's inline limit (`INLINE_ROW_LIMIT` = 512 dirty rows) is not scaled by the worker count. The
  review-4 suggestion (256 rows per worker, 4,096 with 16) was measured in Development on the reference
  machine with interleaved A/B runs of `scene.transform_propagation_10k_sparse` / `_10k`: with 16 workers
  the fixed limit gives 0.152-0.163 / 0.223-0.225 ms (median), the scaled one 0.201-0.206 / 0.322-0.340 ms;
  with 2 workers both limits coincide at 512 and measure the same (0.102-0.106 / 0.148-0.151 ms). A level
  that runs inline between two dispatched levels used to let the workers fall asleep (they spun a few
  yields only), so the next dispatch paid the wake-up again, while back-to-back dispatches paid it once per
  run; the 1,072-row sparse level is therefore cheaper dispatched than inline. The performance round gave
  the job system a 50 us spin window and a spinlock on its queue (`core/jobs` README), which moved the
  two scenarios to 0.136 / 0.173 ms with 16 workers (0.125 / 0.172 with the ticket lock the round first
  used, `tests/benchmarks/README.md`); the sparse row stays over its 0.100 ms budget
  (`tests/benchmarks/README.md`, deviations).

## Cross-module requests

- Resolved at wave 3 integration: `world::instantiate_batch(archive, outRoots, commands, outEntities)`
  reports every created id (the scene's `instantiation_collector` is gone), the ECS scheduler keeps its
  stage scratch in the phase state so a whole TRANSFORM phase is gated with `CONJURE_CHECK_NO_ALLOCATIONS`,
  `ecs::component_type_desc` carries a `serializer` (scripting's `script_component` rides through scene
  files on it), `importer_registry::find_for_path` picks the `.scene.json` / `.prefab.json` importers for
  the database, and `world::get_raw(entity, id) const` documents that grain jobs may read other
  entities' columns while the world is locked.
- `tests/benchmarks/bench_scene.cpp` (`scene.transform_propagation_10k`,
  `scene.transform_propagation_10k_sparse`, `scene.snapshot_capture_restore_10k`, `scene.load_10k`; limits
  in `tests/benchmarks/thresholds.json`) guards the propagation and snapshot budgets of `13_scene.md` 10;
  the design's `propagate_10k_depth8`, `set_parent_subtree_1k`, `instantiate_prefab_100` and
  `destroy_cascade_10k` are not written.

## Threading

`scene`, `scene_manager`, `guid_index`, the prefab functions and the serializer are owner-thread only
(the world's rules apply and return `WRONG_THREAD` / `STRUCTURE_LOCKED`); events fire on that thread.
`scene.propagate_transforms` is the only parallel code: level jobs write `world_transform`,
`render_world_transform` and `transform_state` of their own rows, read their parents' columns through
const random access (finished in the previous level), read their own rows' `children` lists and write
the `transform_state::pending` byte of those children (rows of the next level, which no job touches
until the level join; one parent per child, so no two jobs write the same byte; the mark goes through
the non-const `world::get_raw(entity, id, false)`, which stamps nothing) and add their totals to relaxed
counters once per job range (a local tally per range, so the shared cache line is not written per chunk;
`chunksSkipped` is counted by the serial collect step). The pass takes `world::lock_iteration()` for the
dispatch and records dirty-tag removals on the system thread only. Chunk parallelism follows
`system_context::jobs()`: with a job system present the level jobs fan out even when the scheduler was
built with `parallelChunks = false` (the flag has no accessor, requested from ecs as
`system_context::parallel_chunks()`; every caller that disables it today also runs without a job
system). The asset loaders and importers run on workers and touch only their inputs and
`component_registry` lookups. Observers run synchronously inside structural calls on the owner thread
and only enqueue into the deferred buffer or push into scene-side queues. The scene and prefab loaders
override `asset_loader::release_component_values` (before-U0 W1 S3): on the main thread, when a module's
component types go, the payload's const archive is swapped for `entity_archive::without_components`'s copy,
so dropping the old archive destroys the module's values while its binary is still mapped.
A failed reread keeps the stripped copy resident at its old version (#376). Blocking and queued scene loads
check the slot before changing the open scene. Prefabs also carry the mark on the payload so even a copy
passed to `instantiate_many` without a manager refuses placement. Comparison stays quiet during a reread
and warns once per incomplete copy after a failed read. Revert and both refresh modes leave placed
instances intact. Saving a scene still captures their live values. A successful read publishes a complete
replacement and the caller can retry.

## Testing

`tests/scene/` builds `conjure_scene_tests`: one `test_<header>.cpp` per public header plus
`test_name_tag_layer`, `test_transform_propagation` and `test_scene_serialisation`.
`scene_test_fixture.h` provides the test components (`test_asset_holder`, `test_entity_holder`,
`test_speed`), `scene_fixture` (registry, world, asset manager over a memory source, `scene_manager`,
scheduler with the four scene systems, `step()`, validation in the destructor) and `for_each_job_mode`.
The scheduler runs its stages inline (`parallelSystems = false`); the pass fans its level jobs out with
`job_system::parallel_for` when the fixture has a job system. The 10k allocation gate runs twice:
`propagation - 10k entities allocation-free after frame 2 [parallel]` drives `transform_system::run`
through a `system_context` directly, and
`propagation - whole TRANSFORM phase through the scheduler allocation-free after frame 2 [parallel]`
runs the whole phase through the scheduler, which keeps its per-stage bookkeeping in the phase state.

```
python tools/build.py --build-dir build/mod_scene --target conjure_scene_tests --test -R scene
build/mod_scene/bin/conjure_scene_tests
```
