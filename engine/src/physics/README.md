# physics

Rigid-body simulation over the ECS (`conjure::physics`, target `conjure_physics`, wave 3): Jolt Physics 5.3
fully encapsulated behind `physics_world`, with ECS components for bodies, colliders, materials, joints, moving
platforms, and a character controller, a fixed-step push / step / pull / contact pipeline, layer-filtered queries, cooked
collision meshes with a glTF / OBJ importer, and a debug draw sink. Binding design: `docs/design/14_physics.md`;
the cross-area decisions it cites are R6, R44, R47-R49 and R53 of `docs/design/09_cross_area_resolutions.md`
and `ARCHITECTURE.md` 4.5. Public dependencies `conjure::core`, `conjure::ecs`, `conjure::scene` and
`conjure::assets`; `conjure::thirdparty::jolt` and `conjure::thirdparty::cgltf` are PRIVATE, so no Jolt
or cgltf symbol is reachable from a public header.

## Public headers (`engine/include/conjure/physics/`)

| Header | Contents |
|---|---|
| `log_category.h` | `LOG_PHYSICS` (`"physics"`) |
| `physics_error.h` | `physics_error` (22 codes), `physics_error_name`, category `"physics"` |
| `physics_layers.h` | `MAX_PHYSICS_LAYERS` (32), `physics_layer_mask` (`all`, `none`, `only`, `with`, `without`, `includes`), `physics_layer_table` (`from_json`, `to_json`, `add_layer`, `set_collides`, `collides`, `collision_mask`, `find`, `name`, `count`, `validate`) |
| `physics_settings.h` | `MAX_GRAVITY_MAGNITUDE`, `physics_settings` (Jolt sizing, solver, sleeping, contact and command budgets, `layers`), `validate`, `from_json(physicsSection, layersSection)` |
| `components.h` | `motion_type`, `rigid_body_flags`, `rigid_body`, `box_collider`, `sphere_collider`, `capsule_collider`, `convex_collider`, `mesh_collider`, `physics_material`, `joint` (with `joint_kind`, `joint_drive`, `joint_body`), `moving_platform` (reflected, registered as `conjure.physics.<struct name>`); what physics makes of them, shared with the editor's overlay: `collider_set`, `collider_rotation`, `collider_pose`, `collider_body_plan` / `plan_collider_body`, `child_collider_plan` / `plan_child_colliders` |
| `character_controller.h` | `ground_state`, `character_flags`, `platform_leave`, `character_controller` (72 bytes), `character_capsule` / `character_capsule_of` |
| `contact_events.h` | `contact_kind`, `to_string`, `contact_event` (56 bytes) |
| `queries.h` | `query_filter`, `raycast_hit`, `shape_cast_hit`, `sphere_shape_desc`, `box_shape_desc`, `capsule_shape_desc`, `cast_shape_desc` |
| `collision_mesh_asset.h` | `COLLISION_MESH_ASSET_TYPE`, `COLLISION_MESH_IMPORTER_ID`, `collision_mesh_asset` (`from_geometry`, `from_payload`, `to_payload`, positions, indices, bounds, opaque Jolt shapes) |
| `physics_debug_draw.h` | `physics_debug_draw_flags`, abstract `physics_debug_draw` (`line`, `triangle`, `text`) |
| `physics_world.h` | `physics_stats`, `joint_placement`, `switched_off_part`, `physics_world`: `attach` / `detach`, `replace_layers`, `push_transforms`, `step`, `pull_transforms`, `collect_contact_events`, `contact_events`, `contact_step_end`, forces / impulses / velocities / `teleport` / `move_kinematic` / `wake` / `sleep` / `set_gravity`, `character_move`, `character_ground`, `drop_through`, `ignore_collision`, `trigger_stays`, `query_snapshot`, `body_placement`, `raycast`, `raycast_all`, `overlap_sphere`, `overlap_box`, `shape_cast`, `shape_cast_all`, `body_pose`, `joint_pose`, `bounds`, `stats`, `debug_draw`, `on_asset_reloaded`, `first_dropped_request`, `validate` |
| `register.h` | `register_components`, `register_systems`, `register_asset_types`, the four system names |
| `physics.h` | umbrella |

Private (`engine/src/physics/`): `jolt_include.h` (the one place Jolt's `Jolt.h` is included, with the
warning pragmas), `jolt_runtime.{h,cpp}` (reference-counted process state: memory hooks, trace and assert
handlers, `Factory`, `RegisterTypes`), `jolt_memory.{h,cpp}` (Jolt's allocation hooks over
`core::memory::tracked_allocate` with a 16-byte header so allocation counters and `allocation_scope` see
Jolt), `jolt_temp_allocator.h` (a step's scratch block, with the heap behind it when a step does not fit),
`jolt_job_system.{h,cpp}` (`JPH::JobSystemWithBarrier` adapter over `core::jobs`), `jolt_layers.{h,cpp}`
(object and broad-phase layer tables, query filters), `jolt_conversions.h`, `body_record.h` (the row table),
`shape_builder.{h,cpp}` and `shape_cache.{h,cpp}` (collider gathering, compound shapes, shared Jolt shapes),
`one_way_filter.{h,cpp}` (which contacts with a One Way collider are solid, `drop_through`, and explicit
exclusions by entity or joined part), `one_way_geometry.{h,cpp}` (the planes and distances it measures),
`contact_collector.{h,cpp}` (the `ContactListener` and `BodyActivationListener`), `warn_limiter.h` (repeated
diagnostics), `collision_mesh_internal.h`,
`collision_mesh_loader.{h,cpp}`, `collision_mesh_importer.{h,cpp}` (cgltf and OBJ readers, welding),
`physics_world_internal.h` (`physics_world::state`) and one `physics_world_*.cpp` per concern (bodies, parts,
joints, characters, platforms, sync, contacts, queries, debug) plus `physics_systems.cpp` (the registrations).

## How it works

- One Way only answers whether a contact is solid. It never changes a velocity, a position, or a contact.
  A contact is solid if the body already stands on that surface or on one that runs on into it, was above
  it one collision step ago, or came down onto its end. Everything else passes. For each collider of a body
  the filter remembers the surfaces that it met last, so a floor goes on over seams and kerbs of up to 5 cm,
  and a body that turns round inside a platform goes back out. Near a platform this includes ordinary floors.
  A character counts everything up to his step height as one floor. A drop opens the pieces it names until
  the whole body is below them, and leaves lower shelves solid, even on the same mesh. It ends after half a
  second in which something else held the body up, and after two seconds at the latest. A piece that moves
  inside its platform takes along what bodies remember of it. Teleporting an actor clears what it remembers,
  unless its platform moved along with it.
- A switchable joint stores metres and a local direction. The push builds a hinge after
  teleports. A private row retains its world frame through shape changes. A body or joint scale change
  requires new anchors. A change to the centre of mass alone updates both endpoint frames in place
  with `NotifyShapeChanged` as each body changes. Hinges, sliders, welds, and distance constraints
  keep their solver history and collision exclusions even when a piece leaves between push and step.
  Angular stops bracket zero. Spring returns to the original orientation even when
  tuned in motion. The Inspector converts radians to degrees. Zero torque cap is unlimited.
  A child joint can use the parent body's frame. Other accepts a pasted guid. Clearing it
  sets To World. An unresolved object reference waits instead. The reverse index disconnects
  both ends before body removal, waking the surviving dynamic body. Connected bodies ignore
  each other until the last joint suppressing the pair releases it. Queries are unaffected.
  A slider uses the same neutral frame and locks rotation. Positive speed moves the first
  body relative to the second along the local axis (metres/s) or turns around it (radians/s).
  Speed and Spring share Max Force, in N for sliders and N m for hinges, unlimited at zero.
  Fixed welds the current pose. Distance uses a second local point or a frozen world
  point offset from the first pivot. Zero to one metre gives a slack rope. Equal positive
  lengths give a rod that can be made elastic with Spring, independent of the motor.
  Between steps joint_pose exposes the two placed points and neutral frame to Scene.
  Empty means not connected or busy. Only the authored settings are saved.

- **Jolt stays inside.** `physics_world` owns a `JPH::PhysicsSystem`, a `jolt_temp_allocator`, the layer
  tables and the job adapter through a pimpl `state`. Every public call translates entities to
  `JPH::BodyID`s through the row table (`body_record`, indexed by body index, grown in 1024-row blocks):
  `rowOfEntity` knows every entity the world tracks (live rows and the pending markers) and
  `liveRowByEntityIndex`, a dense table indexed by `entity.index` and generation-checked against the row's
  entity, is the one load `find_row` makes for a live row (the pull resolves every body through it each
  step). That table is the one container not reserved at construction: it is sized by entity index, not
  body count, so `claim_row` grows it in 1024-index blocks when a body lands beyond it (body creation, where
  Jolt allocates anyway) and the pull never grows it; a world whose few bodies sit on high entity indices
  pays 4 bytes per index up to the highest one. Jolt's own allocations go through the engine's tracked
  allocator, so the "allocation free step" tests cover Jolt too.
- **Jobs.** `core::jobs::job_system::schedule` allocates a counter per call, which would break P15, so
  the adapter uses `parallel_for_slots`. Its `run_parallel` dispatches `worker_count()` helper ranges that pop Jolt
  jobs from a ring while range 0 (always the caller) runs `PhysicsSystem::Update`; helpers wait on a
  generation counter with `std::atomic::wait`. With 0 workers every job runs inline inside `QueueJob`,
  like `JobSystemSingleThreaded`, and both paths are bit-identical (`slow/test_determinism_parallel.cpp`, 0 versus 4
  workers, in `conjure_physics_slow_tests`, labelled `physics;slow`). An update keeps a handle to every job it
  builds before the step runs until it returns, so a step that needs more slots than the pool has cannot
  count on one coming back: the pool and the ring double, with a `WARN` that names the old and the new size,
  and keep what they gained (`test_jolt_job_system.cpp`). Like a scratch overflow (below), that is an
  allocation inside a step, against P15; `physics_stats::jobPoolGrowths` counts the times. Growth stops at
  `jolt_job_system::MAX_JOBS`, Jolt's `cMaxPhysicsJobs` (2,048): an update copies the handle of every job it
  builds into a stack array of that size, which only a Jolt assert guards, and a barrier holds as many. A
  step that needs one job more is a fatal assert in the adapter, before Jolt writes past either.
- **Jobs and the settings (code sweep F418).** With validated settings the jobs an update builds before it
  runs do not reach that assert. They are `collisionSteps` times eleven single jobs plus about eight for each
  job of a kind (`jolt_job_system::built_jobs`), and Jolt builds as many jobs of a kind as
  `GetMaxConcurrency()` reports, 32 at most. The world keeps what is built within `BUILT_JOBS_LIMIT` (1,024):
  it stores the most jobs of a kind that fit its collision steps (`concurrency_for`), the adapter reports the
  smaller of that and the threads there are, and a `WARN` says so when the world is built on more threads
  than fit. A step is then split into fewer jobs (4 steps: 31 at most, 8: 15, 16: 7), the steps stay as the
  game set them, and the result is the same bit for bit (`test_jolt_job_system.cpp` compares eight workers
  under the limit with none). Up to 3 steps the world limits nothing: Jolt is told every thread there is, up
  to its own 32, workers that start after the world was built included. `collisionSteps` above 53 does not
  fit even with one job of a kind, and `maxJobs` cannot pass 2,048: the world lowers each with a `WARN`. The
  other half of Jolt's limit is for the jobs it creates while a step runs. Those are not bounded: collision
  jobs that start again depend on the scene and have no fixed maximum, and a step that needs more of them
  than the limit leaves is the fatal assert. The pool starts with `maxJobs` slots, or with room for every job
  one update builds on the threads the world is built on when that is more, so growing is a fallback for the
  jobs Jolt adds while a step runs and for workers that start later.
- **Layers.** Object layer = `(moving ? 32 : 0) + layer`: two broad-phase layers (static, moving), a
  64-entry `ObjectLayerPairFilterTable` derived from `physics_layer_table` (static-static never enabled),
  and mask filters for queries. The table comes from the project file's `extensions.physics_layers`
  (`{"names": [...], "ignore": [[a, b], ...], "retired": [slot, ...]}`, canonical `to_json`). Bodies store the
  index of their layer, so a layer that goes leaves its slot `retired`: the slot keeps its name and its pairs in
  the file, `name()` is null for it and `find()` skips it. `resolve_layer` puts a body on a retired or unknown
  layer on layer 0, with `UNKNOWN_LAYER`. `replace_layers` changes the table of an attached world between two
  sessions (the editor calls it before Play). Jolt keeps references to its filters, so a table that differs in
  which slots exist or collide builds a new `state` with new bodies behind the same `physics_world` address, pushes, and
  wakes the dynamic bodies whose layer collides differently; queued commands and old contacts go with the old state.
- **Object switches (#428).** The observers of `scene::disabled` and `scene::inactive` take the body or character
  away at once. If the step has finished but its contacts are still raw, the first switch collects them before
  the body IDs lose their rows. The next step reports the exits. On return the next push creates a new body
  from the components that are on. A body with `START_ASLEEP` that had woken, or whose speed changed while off,
  resumes awake. For a one-step move the pull marks which velocities it showed. Even if the next pull misses
  the stop, those parts expire on return unless edited or released to dynamic motion. Removing the rigid
  body clears its suspended motion, so a replacement starts fresh.
- **Bodies follow components.** ADDED / REMOVED observers on the ten physics components, `scene::parent`
  and `scene::local_transform`, plus `observe_destroyed`, keep a pending-create list and per-row rebuild flags; the
  bodies are created, rebuilt and destroyed inside `push_transforms` (never from an observer, except that
  destruction frees the Jolt body at once so the entity is gone from queries). A pending entity whose
  body components go away again is tombstoned in `rowOfEntity` (`WITHDRAWN_ROW`) and dropped by the next
  flush instead of being erased from the list; a stale rebuild entry is skipped because the row's own
  `dirty` flags are the truth; `body_count()` is a counter kept by `claim_row` / `destroy_body`.
  Solid child colliders join their nearest active rigid body (#448). An active character stops the search.
  The owner supplies mass, layer, and surface. A child trigger stays a separate sensor excluded from its
  owner. A reverse index keyed by the live body ID lists only that owner's connected sensors, so
  removing an unrelated body need not walk the scene's child colliders.
  An all-trigger owner leaves solid children separate with a warning. Existing mixed flags on one
  independent body still warn and resolve to solid. For an independent part, add its own rigid body.
  `physics_world_parts.cpp` resolves parent links at push and groups the shapes by owner. The first level
  indexes objects, each with its usual set of shapes. Only parented colliders need the extra records.
  Each node on a part's path names its users. Structural changes and edits to parent links wake
  those users, including parts without an eligible owner. Other changed columns queue only active
  candidates. Pulling a rigid body's pose or velocity leaves its parts in place. Scale and motion type
  still matter. Membership stays in full handle order between pushes. Only pending or omitted asset
  inputs need polling. Publication events still invalidate loaded geometry by asset ID and version.
  Initial assembly waits for pending loads before building any leaves. A failed or unusable publication
  omits that collider until repair. Valid siblings survive. Each contributor keeps its own built geometry
  until its inputs change, so an animated part need not rebuild a static sibling or repeat its warnings.
  When a platform's parts move, carry uses the previous point velocity about the new centre of mass.
  A transfer between platforms still resets both histories.
  Edits to relative transforms, switches, and mesh reloads dirty the affected groups. A moving assembly
  keeps its shape. Removing a child's last solid collider or disabling its object hides that
  piece from queries at once. Its installed subshape index stays stable for readers until the next push
  or step, which rebuilds each affected body once. Removing the last piece destroys the body immediately.
  Replacing a piece wakes the recreated body and preserves the end of a one-step move even if the new
  hull takes several steps to load. A platform recreated before the next step keeps the motion its
  riders already received, measured about the new centre of mass.
  Once the last child leaves, a later edit to the owner's colliders keeps the old shape and retries
  the rebuild on every push until the unavailable mesh loads or its reference is cleared.
  Colliders left without a `rigid_body` make an implicit static body whose rebuilds compare against a
  STATIC description (adding a collider to a resting floor is a `SetShape`, not a new body);
  `rigid_body` without colliders has no body (`stats().bodiesWithoutShape`); `rigid_body` +
  `character_controller` warns `CONFLICTING_BODY_COMPONENTS` and the character wins, also when the
  `character_controller` arrives after the body exists. `interpolated_transform` is added to dynamic and
  kinematic bodies and characters through the deferred command buffer (R47), seeded with the entity's
  composed world pose so it never renders at the origin before the first pull. Past its first push an
  entity carries it only while it has a body or a character (#349): scene propagation draws an entity
  that carries the component from it alone and only a body's pull writes it, so an entity that had a
  `rigid_body` and no body was drawn where it stood when the `rigid_body` arrived, wherever it was moved
  to. `create_body` therefore takes the component away where the push makes no moving body: from a body
  that turns out STATIC, from an entity that goes on waiting for an asset or for room under the body
  limit, whatever motion type it asks for (`remove_interpolated` queues nothing once the component is
  gone, so waiting costs the pushes nothing), and, through `park`, from one whose components make no
  shape. `create_character` does the same for a character that waits for room under `maxCharacters` or
  the body limit. Each adds the component back, seeded with the pose of that moment, when the entity gets
  its body. The `rigid_body`
  still brings the component at once, before the first push: a body that follows its transform
  (`KINEMATIC_MOVES_WITH_TRANSFORM`) has its poses written by the push and not by the pull, and a
  component that came with the commands of the push that makes the body would miss that body's first
  move. Two things follow. An entity that is moved between the arrival of its `rigid_body` and its first
  push is drawn at the earlier place until that push. And a body that follows its transform and got its
  body late (after being parked or waiting) writes its first poses one push later, so its first move is
  not interpolated. A `rigid_body` that is left when a character goes keeps the component for the body
  the next push makes. `detach` removes every one physics added. Shapes are gathered from all colliders of
  the entity (offset, rotation, world scale), shared through `shape_cache` by value, and wrapped in a
  `StaticCompoundShape` when there is more than one. A convex or mesh collider whose asset is not loaded
  makes `build_shape` return `pendingAsset` before it builds or logs anything: a new body stays pending
  and an existing one keeps its shape while its SHAPE rebuild is re-queued every push.
- **Parked entities (code sweep F061).** An entity without a body is in one of two states. It waits in
  `pendingCreate` (`PENDING_ROW`) when the next push may be able to build it: it is new, it waits for an
  asset to load, or a limit refused it; the flush tries it every push. It is parked (`PARKED_ROW`, with a
  `parked_body` in `state::parked` and no entry in `pendingCreate`) when its components cannot make a body
  as they are: a `rigid_body` without a collider, or colliders none of which makes a shape (a `mesh_collider`
  on a DYNAMIC body, a convex or mesh collider without an asset, a shape Jolt refused). `build_shape` has
  logged why, once (a collider without an asset is the exception: that is an authored state and logs
  nothing), and a push does nothing for a parked entity: the same build would fail the same way and
  log the same warnings every fixed step. What it failed with is what brings it back
  (`mark_pending_create`): a body component added or removed (the observers), a collider field or the
  motion type written with a new value (`push_collider_changes` compares a stamped chunk's parked rows
  with their `parked_body`: the collider signature of F058 and the motion type), or the reload of an asset
  its colliders name (`on_asset_reloaded`). These are the events that rebuild the shape of a live body.
  Scale is not among them: it never decides whether a shape can be built. `stats().bodiesWithoutShape`
  counts the waiting and the parked entities, `validate()` checks that every parked marker has its record,
  and a command for a parked entity is accepted and dropped like one for a waiting entity. A live body
  whose rebuild finds nothing to build ends the same way (code sweep F058): the asset of its convex or mesh
  collider was cleared, or the colliders that made its shape were removed and a `mesh_collider` on a
  DYNAMIC body is all that is left. `apply_rebuilds` destroys the body, its contacts end with `EXIT`, and
  the entity is parked, so it does not go on colliding with the shape of colliders it no longer has. Only a
  shape Jolt refused (`shape_build_result::refused`) leaves the body with the shape it has, with the
  `WARN`, and only when no other collider of the entity builds: with one that does, the body gets the shape
  of the colliders that build, as a new body would. The row records the colliders and the scale it read and
  the assets the colliders name, so the build is not run again until one of them changes or one of those
  assets reloads. While the shape is refused, the other edits of that collider do not reach the body
  either, `isTrigger` included: a body that kept its shape stays solid while its collider says trigger.
- **Change detection.** `push_transforms` visits the chunks whose `rigid_body`, `character_controller` or
  `local_transform` column was stamped since the previous push (persistent `ecs::query` objects with a
  `changed` filter), diffs each row against the mirror kept in its record (velocities, motion type,
  layer, flags, mass, properties, scale) and applies only what changed: a mass or lock-flag change
  re-derives the Jolt mass properties from the shape (`ScaleToMass` + `SetMassProperties` with the
  allowed degrees of freedom, the derivation `BodyCreationSettings` uses), damping, gravity factor,
  motion quality, sleeping and gyroscopic force follow their flags, and a shape rebuild re-applies the
  same mass properties after `SetShape`. A new motion type or layer is applied before the velocities are
  compared: a STATIC row takes no velocity, so one written together with a change from STATIC is for the
  body the row becomes (#349). The properties are applied before them as well: Jolt drops the part of a
  velocity that lies on a locked axis and cuts one that is above `maxLinearVelocity` when it is set, so a
  velocity written together with the lock flag or the limit that held it back has to find the body
  already free. The scene keeps rounded rotations such as `[0, 0, 0.707, 0.707]` (#482). The Physics
  overlay and the simulation share `collider_pose` and `collider_rotation`, which check each local
  turn before composing it. Jolt's length check keeps accepted components unchanged. Other usable inputs
  become unit rotations for the shape, pose comparison, and interpolation. An unchanged pull keeps
  the typed local turn. An invalid pose waits for repair or leaves the live body at its simulated
  pose, with one warning per invalid interval. Invalid collider placements follow shape refusal
  rules. A pose that differs from the last pulled pose is a teleport
  (`SetPositionAndRotation`, `interpolated_transform.previous` reset); "differs" is `TELEPORT_EPSILON`
  (1e-4) per position component and per quaternion component (`math::same_rotation`, a turn of 2e-4 to
  4e-4 rad depending on the axis; code sweep F213 replaced a cosine tolerance that hid turns below 1.6
  degrees). A character whose rotation alone differs is turned in place (`SetRotation`): only a new position
  goes through `reposition_character`, which ends what its ground carries it with. The push bumps the world
  version itself so that writes made between pushes always stamp above the remembered version. The chunk filter
  only sees a row's own columns, so `push_hierarchy_rows` visits, every push, the rows the filter cannot
  cover (the rows listed in `hierarchyRows`, not every record: see "The rows the per-step passes walk"):
  `KINEMATIC_MOVES_WITH_TRANSFORM` rows get `MoveKinematic` and their
  `interpolated_transform` written (the pull writes only their velocity, never a pose), and parented bodies
  and characters are composed through their ancestors and teleported when an ancestor moved (a design gap
  of `14_physics.md` 3.4, which only names the chunk filter). A parented row's position tolerance grows with
  its coordinates
  (`TELEPORT_RELATIVE_EPSILON`): the pull's local = parent^-1 * world round trip loses more than the
  absolute 1e-4 m far from the origin, which would otherwise teleport and wake the body every push. Root
  rows keep the absolute tolerance; the pull writes them bit-exactly. An ancestor that moves less than that
  tolerance in one push does not carry an awake parented body (the pull re-expresses the body in the moved
  parent's frame): 16 * `FLT_EPSILON` times the largest coordinate, roughly 6 mm at 3 km.
  A `move_kinematic` lasts one fixed step (L-hands-1): Jolt's `MoveKinematic` keeps the velocity that reaches the
  pose, so the next push zeroes it (`expire_kinematic_moves`, after the component pass and before the commands)
  unless a velocity was queued or written into `rigid_body` since, or the body was made dynamic; a new move in that
  push sets its own.
- **Collider and material edits (code sweep F058).** A field written into a collider or a `physics_material`
  that is already on a body reaches it in the next push. `push_collider_changes` runs first in the push, over
  five persistent queries with a `changed` filter on the five collider columns, `physics_material` and
  `local_transform`. A query asks for all of its `with` components, so "any collider" is one query per collider
  kind, each without the kinds before it: the five are disjoint and a chunk is visited once. A stamp says a
  chunk was written, not which row, so every row of a stamped chunk is compared with what its body was built
  from: `body_record::colliderSignature` (`collider_signature()`, a hash of the fields' bits, the mesh of a convex
  or mesh collider by its asset id) and `body_record::surface` (the friction and restitution Jolt holds). Only a
  row that differs is marked, SHAPE or PROPERTIES, and `apply_rebuilds` rebuilds it in the same push; the
  other bodies of the chunk are not touched. `isTrigger` is part of the signature: the rebuild sets the
  sensor flag (and replaces an implicit static body that becomes a trigger, P21). What a rebuild wakes: a
  SHAPE rebuild wakes the body it is made on, unless that body is static. Jolt does so when it is given a
  new shape; a change of `isTrigger` alone on a single collider at the origin gets the shape the body
  already has back from the shape cache, for which `SetShape` does nothing, so `apply_rebuilds` wakes the
  body itself. A PROPERTIES rebuild wakes nothing for friction, restitution, mass, damping or the speed limit; a
  new `gravityFactor` or lock flag wakes the body they are set on ("Supports that change" below). The bodies asleep on a collider
  that shrank, moved or became a trigger are woken by the push (see "Supports that change" below).
  When a live edit changes the kind of a continuing pair, the old kind exits before the new kind enters.
  A full event list can delay entry. A chunk
  where only `local_transform` was stamped, which is every chunk of awake bodies after a pull, is left after
  eight column lookups. The same pass is where a root body made of colliders alone follows its
  `local_transform` (pose and scale, `follow_root_transform`, shared with the `rigid_body` rows): no other query
  sees a chunk without a `rigid_body`. `apply_rebuilds` copies into the row's mirror only the `rigid_body` fields
  it applied (`mirror_applied_fields`): it runs before the `rigid_body` diff, so a whole copy would hide a
  velocity or motion type written in the frame of a collider or material edit.
- **Motion type and the mesh (code sweep F412).** A `mesh_collider` is left out of a DYNAMIC body's shape, so
  for a body that has one, a `motionType` that changes to or from DYNAMIC changes the shape too. The same
  pass finds it (a chunk with `mesh_collider` and a stamped `rigid_body` column; the row's `motion` against
  the component's) and marks MOTION, PROPERTIES and SHAPE, so `apply_rebuilds` changes both in this push,
  before the `rigid_body` diff would set the motion type alone. The order keeps a mesh off a dynamic body
  at every moment: a body that turns DYNAMIC takes its new shape first (`shapeFirst`, built for the new
  type), every other body its motion type first. When turning DYNAMIC leaves no shape, the body is
  destroyed as it would not have been created: parked when the mesh was its only collider, pending while
  another collider's asset is still loading (its contacts end with `EXIT`). Changing the type back brings
  the body back through the parked retry.
- **Supports that change (#348).** A body that has come to rest sleeps, and Jolt wakes a sleeping body only
  through a contact with a body that is awake. `SetShape`, `SetPositionAndRotation`, `SetObjectLayer`, the
  sensor flag and `RemoveBody` wake nobody but the body they are called on, so a crate asleep on a floor
  that was moved, shrunk, opened as a trigger or destroyed would hang in the air, and one asleep where a
  static platform arrives would stay inside it. `physics_world` wakes them. Every place that makes such a
  change reads the body from Jolt before and after it (`support_state_of`: bounds, pose, shape, layer,
  solid or sensor) and notes the space the body left and the space it took (`note_support_change`,
  `note_support_gone`), as one box when the two overlap, which is the usual short move. Those places are
  `destroy_body`, `teleport_row`, the `teleport` command, the shape branch of `apply_rebuilds` (the trigger
  flag changes there too) and `apply_motion_type` (the layer). Nothing is noted for a body that was a
  trigger and still is one, since nothing rests on a trigger, nor for a body that is as it was.
  `wake_resting_bodies` then asks the broad phase for the bodies in each noted box, grown by the distance
  at which Jolt sees two bodies touch (`speculativeContactDistance + penetrationSlop`). It looks in the layer
  of the moving bodies only, and takes the hits from the rows without locking a body: DYNAMIC, no trigger,
  and on a layer that collides with the noted one. The bodies found are sorted by body id and woken with
  one `ActivateBodies` call, so the order in Jolt's list of active bodies, which the solver follows, does
  not depend on the order of the changes or of the broad phase (P16). `push_transforms` runs the pass once,
  at its end, for everything it changed; a body destroyed outside a push (an entity destroyed, its last
  body component removed) runs it at once. The teardown of `detach` notes nothing.
  - **Awake is not lively.** The pass takes a body whether it sleeps or not. A body can be calm and awake:
    Jolt puts an island to sleep as a whole, so a crate on a kinematic plate without `ALLOW_SLEEPING`, or
    one whose neighbour still moves, stays awake with a sleep timer that ran out long ago, and on an
    ordinary floor the timer has nearly run out in the last steps before a body sleeps. Such a body falls
    3 mm in the first step without its support, and Jolt puts it to sleep there, in the air.
    `ActivateBodies` also starts the timer of a body that is awake anew, so the one call serves the
    sleepers and the calm.
  - **Kinematic bodies that start to move.** A kinematic body that is moved (`KINEMATIC_MOVES_WITH_TRANSFORM`,
    `move_kinematic`) or given a velocity (`set_linear_velocity`, `set_angular_velocity`, `rigid_body`)
    still touches what rests on it when the step that carries it away starts. That contact wakes a rider
    that is asleep and does nothing for one that is awake and calm, which every rider on a plate without
    `ALLOW_SLEEPING` is: a lift that went down at 1 m/s or more left its crate in the air. So the push in
    which a kinematic body starts to move notes the space the body is in (`note_kinematic_start`). A
    body moves when a point of it is faster than twice `pointVelocitySleepThreshold`: Jolt lets a body
    sleep once its test points have stayed within `pointVelocitySleepThreshold * timeBeforeSleepSeconds`
    of where they were for `timeBeforeSleepSeconds`, and a point that moves in a line widens that sphere at
    half its speed, so a rider on a body that keeps going one way faster than that cannot be calm (one on
    a body that shakes can: see "Not covered"). The row holds one flag for the linear
    and one for the angular half (`movingLinear`, `movingAngular`; a turn is measured at the farthest
    corner of the body's bounds), set from the velocity the body gets. A body that keeps moving is
    therefore noted once, at its start, and moving plates cost the pass nothing however many there are.
    That counts on a transform that changes before every push. A plate that a script moves once a frame
    stands still in the second fixed step of a frame that runs two, so the next frame's push is a start
    again: whatever lies in the plate's bounding box is woken and reports `ENTER` anew, at 30 frames a
    second in every second push. Move such plates in the fixed update. A
    move lasts one step, so `expire_kinematic_moves` hands the entities whose move ended to
    `settle_ended_moves`, which runs after the commands and clears the flags of those that got no new
    move and no velocity: after a wait the next move is a start again. A teleport, `sleep()` and a change
    of motion type clear the flags too.
  - **The body's own state.** What holds a body where it sleeps can be its own: the layer it collides on, a
    `gravityFactor` of 0, a locked axis, or the gravity of the world. `apply_motion_type` wakes a DYNAMIC
    body whose layer changed (the note for its neighbours would find the body itself only when its new
    layer collides with itself), `apply_body_properties` one whose `gravityFactor` or lock flags changed
    (`wake_body`). When the gravity that a push's `set_gravity` commands leave differs from the one before
    them, the push wakes every DYNAMIC body in the order of the body ids (`wake_dynamic_bodies`). It asks
    once, after the commands, so two systems that set the gravity in turn and end on the old value wake
    nobody.
  - **What it costs.** The space searched is the bounding box of the whole body before and after the
    change, not the body: a turned bar, an L shape or a mesh collider reaches far more than it touches,
    and a large static collider that is edited every frame keeps every body in its box awake. A body the
    pass wakes reports its contacts as any body that wakes does, with `ENTER`, then `STAY`, then `EXIT`
    when it sleeps again, so a game that plays a sound on `ENTER` hears every crate on a floor that was
    edited in place land once more. A `sleep()` queued in the push that changes a body's support, or the
    gravity, is undone, because the pass runs after the commands. One queued for the body that was
    changed itself holds: the pass leaves that body out of its own note, so a body can be teleported to a
    store and put to sleep there in one frame.
  - **Dynamic supports (#361).** `OnContactRemoved` saves the two full body IDs per job slot. It never
    inspects the bodies. `take_removed_pairs` consumes these lists after the jobs join, even if the caller
    skips event collection. When their combined count exceeds `maxContactConstraints`, it warns and
    discards the entire batch so scheduling cannot affect the result. Otherwise `wake_after_separation`
    checks the sorted, distinct pairs against the live rows and Jolt's final contact cache. For two
    dynamic solids with no contact left, it checks whether an awake one has pulled away from under
    the other. The nearest point on its oriented bounds must be at or below the other's centre in the
    direction of gravity. A negative `gravityFactor` on the load reverses that direction. Zero keeps
    the world's direction. Both the point's speed, including rotation, and its separation speed
    must exceed twice the sleep threshold. Inside the bounds of a joined assembly the nearest point is
    the load's centre itself, so the pass tests relative speed there in any direction. This covers an
    open frame whose ledge has just left the load.
    The pass ignores two sleepers and wakes the loads in ID order, restarting their timers before pull.
    A neighbouring body may stay awake longer. A support that stops before removal can escape this check.
  - **Not covered.** A new body is not noted, so a static body created where a body sleeps leaves it asleep
    inside. A body that changes motion type stays where it is and notes nothing. A sleeping KINEMATIC body
    is left asleep. A kinematic body that shakes and then drops can still leave its load behind.
    Back and forth within about 3 cm it is faster than twice the threshold in every push and
    counts as moving, yet what rides on it stays inside its sleep sphere and goes calm, and the drop that
    follows is no start, so it is not noted. The same holds for what lies near the axis of a plate that
    turns slowly and then snaps away.
- **The velocity a component shows (#358).** The push finds a written velocity by comparing the component
  with the row's mirror, which is only right while the component shows the velocity the body has. Two kinds
  of body change their velocity without the simulation: one that becomes STATIC loses it, and one that
  follows its transform (`KINEMATIC_MOVES_WITH_TRANSFORM`) gets one from every move. Neither was written
  back, so the old velocity written with the release of a frozen body, and zero written when a carried body
  was let go, both looked like no write: the first body stood still and the second went on at the speed it
  was carried with.
  - **STATIC shows zero.** A STATIC row's mirror holds no velocity, whatever its component says
    (`note_frozen_velocity`, called wherever a STATIC row's mirror is set: a new body, the push's
    comparison, a rebuild), and the next pull writes zero into the component (`clear_frozen_velocities`).
    The push leaves the entity in a list for that, because the push system only reads `rigid_body` and a
    STATIC entity is not in the pull's view. A STATIC body is also created without a velocity in Jolt,
    which would otherwise keep the one its component was authored with until the body is made to move. So
    a velocity written to a STATIC body, or authored on one, is dropped; one written with the change from
    STATIC always arrives, the one the body had before it was frozen included; and a body that is released
    with nothing else written starts at rest.
  - **A carried body shows the velocity of its last move.** The pull writes it into the component and the
    mirror when it differs from what the component shows, in the chunk pass and in the serial tail for
    parented rows, and writes nothing else for such a row (its poses are the push's). It asks the component
    and not the mirror, because `teleport` and the two velocity setters change the body and the mirror
    together: against the mirror nothing would differ after them, and the component would go on showing
    the velocity of the last move, which a release one step later would give back to the body. So a carried
    body that is let go keeps that velocity, as a thing that is thrown does, and zero written with the change
    stops it. This holds for a body made DYNAMIC and for one that stays KINEMATIC and only loses the flag:
    without a written velocity that one goes on at the velocity of its last move, as it did before.
  - **From the pull on.** The component is right once the pull has run, which in the scheduler is the same
    fixed step. A caller that pushes twice with no pull between sees the old velocity in a frozen body's
    component for that long, and a motion type written alone then releases the body with it.
- **Pull.** `pull_transforms` acquires a chunk's non-const spans at the first row that needs writing
  (awake, first pull, teleported), so chunks of sleeping bodies are left unstamped and every row resolves
  its record once; the pull that first sees a row asleep writes `previous = current`, so a sleeping body's
  render pose stands still; the body is fetched once per row through `BodyLockInterfaceNoLock::TryGetBody`
  (no step runs during the pull) and its pose and velocities read from the `JPH::Body`. Parented bodies and
  characters are written in a serial tail (local pose = parent world pose inverse times body pose).
  The pull takes into a row's mirror what it wrote itself, the two velocities and `isSleeping`, and no other
  field: a motion type, layer, flag, mass or damping that a system wrote after the push still differs from
  the mirror when the next push compares the two, and is applied then (#349). For a body that is awake
  the pull overwrites the velocities and the `local_transform` written in that window, so only part of
  such a write arrives: a body made KINEMATIC there keeps the speed it had, and one made STATIC stays
  where it was. A change of motion type made in the window needs `set_linear_velocity` or `teleport`
  beside it. A body that was already asleep is skipped by the pull and keeps what was written, and the
  next push applies it.
  `pull_transforms(system_context *)` is the scheduled form: the persistent pull query (the match list,
  nothing more) is fanned out through `system_context::parallel_for_chunks`, so the step allocates
  nothing (a `context.view<>()` per run would allocate its match list every time); the dispatching
  `system_context` builds every chunk view with itself as the validating context, so the Debug write
  validation checks the pull's writes against the system's declaration without binding the query.
- **Contacts (R6).** The listener records raw added / persisted / removed contacts into per-slot
  buffers. It skips ordinary persists of sensor pairs. The owner builds `trigger_stays()` on demand from
  continuing overlaps, excluding transition steps. A pair kept for a late exit has no stay after it
  parts or becomes solid. If it overlaps as a trigger again before that exit, the visit continues.
  The stay list has a separate `maxContactEventsPerStep` cap.
  Each event carries the number of steps completed at the end of its sample. A refused exit on
  a tracked pair keeps that date through retries and destruction. A new pair that could not be
  recorded takes the date of its first retained observation. Trigger stays use the latest step.
  `collect_contact_events` merges the raw records, sorts twice
  with the stable `core::radix_sort_u64` (sub-shape pair, then body pair) and folds each body pair into
  one `ENTER` / `STAY` / `EXIT` (or `TRIGGER_ENTER` / `TRIGGER_EXIT`) per step using a pair table, so the
  span is sorted by body id pair, and which events it holds does not depend on which thread recorded what.
  `ENTER` takes its point and normal from the run's first ADDED record, `STAY` from its first live (ADDED or
  PERSISTED) one, never from a REMOVED record, whose point and normal are zero. A sub-shape pair can have
  several records in one step: a body with continuous collision detection can have an ordinary and a
  continuous contact for it, and with more than one collision step every contact has one record for each of
  them. The two sorts leave them in the order the threads recorded them, so the walk orders them itself, by
  rank, kind and values (`order_repeated_records`, #349). The point, normal and impulse of an event are then
  the same on every run and for every worker count; which of the contacts an event reports is the first in
  that order, not the latest in time. Destroying a body in contact synthesises its exits, which the
  next collect reports (a later one when the budget is short). The span dies at the next `push_transforms`.
  Jolt removes a contact when
  the last active body of its pair falls asleep, so a solid pair reports `EXIT` at sleep and `ENTER` at wake
  (kept, `14_physics.md` P21).
- **What the systems declare (code sweep F414).** The scheduler keeps systems apart by the components they
  declare, so each of the four declares what its pass touches. `physics.push_transforms` reads the ten physics
  components, `local_transform` and `parent`, and writes `interpolated_transform` and `local_transform`:
  a queued teleport of a static body, or of a kinematic one that follows its transform, is written into
  the component by the push (`write_local_pose`). `physics.step` reads `character_controller`, from which
  `step_characters` moves each character; bodies are stepped from what the push copied into Jolt.
  `tests/physics/test_register.cpp` pins the exact write set of the push and read set of the step.
- **Destroyed bodies and the pair table (code sweep F416, F608).** Looking through the pair table costs
  its whole capacity (`pairTableCapacity` slots: the larger of `maxBodyPairs` and
  `maxContactEventsPerStep`), also when it is empty, so no body pays for it alone. Every
  insert into the table and every erase from it goes through `track_pair` / `untrack_pair`, which keep
  `body_record::activePairCount` for the two rows. Destroying a body that is part of no pair looks at
  nothing. One that is part of pairs is noted in `destroyedBodies` (entity, layer, body id), and
  `flush_destroyed_pairs` ends the pairs of all noted bodies in one pass: each leaves the table and gets
  its EXIT / TRIGGER_EXIT in `pendingExits`, in order of pair key. The flush runs at the start of `step`
  and of `collect_contact_events`, so nothing reads the table for a step with a destroyed body's pair in
  it; the exits reach the same collect as before. `destroy_all_bodies` empties the table first.
  `validate()` checks every row's count against the table, and that a pair without a row for one of its
  bodies belongs to a noted body.
- **The rows the per-step passes walk (code sweep F417).** `push_hierarchy_rows`, `pull_parented_rows`,
  `step_characters` and `pull_characters` act on few rows, so they do not look at all of them:
  `hierarchyRows` lists the rows that follow a transform every push (one with a `scene::parent`, or a body
  with `movesWithTransform`), `characterRows` the CHARACTER rows, both in row order, which is the order
  the passes had before. A row that enters or leaves a list calls `listed_row_changed`, which only sets
  `rowListsStale`; `refresh_row_lists` rebuilds both lists from the rows once, at the start of the next
  pass. The sites are the parent observers, `create_body`, `create_character`, `apply_motion_type` and
  `destroy_body`; a plain body never marks the lists. `validate()` compares the lists with the rows unless
  they wait for a rebuild, and `tests/physics/test_component_sync.cpp` changes one kind of row at a time,
  so a site that forgets the call fails there. Both lists are reserved with the rows (P15).
- **Scratch memory of a step (code sweep F418).** `PhysicsSystem::Update` and the characters take their
  scratch memory from `jolt_temp_allocator`: one block of `tempAllocatorBytes`, used as a stack. Jolt's own
  `TempAllocatorImpl` ends the process when its block is full, and what a step needs is not known from the
  setting alone: the contact constraint buffer by itself is `maxContactConstraints` x 864 bytes (7 MB at
  8192), and the rest grows with the bodies that are awake. So a request that does not fit comes from the
  heap, through the hooks of `jolt_memory`. That breaks P15 for that step, on purpose and out loud:
  `report_scratch_overflow` adds the requests to `physics_stats::tempAllocatorOverflows` after the step and
  logs a WARN with the block size and the most scratch memory in use so far (the first eight steps, then
  every 1024th). A step that fits allocates nothing, as before. The job pool is the other half of F418: see
  "Jobs and the settings".
- **The contact budget (code sweep F063).** `maxContactEventsPerStep` limits what one step reports and sizes
  the buffers of a step once: each slot's records, the merged records and the events. What is remembered
  across steps, the pair table, has as many entries as the larger of `maxBodyPairs` and
  `maxContactEventsPerStep` (`pairTableCapacity`, the one place that sets it), and the exits of destroyed
  bodies have room for every entry of the table. Neither setting bounds the pairs Jolt tracks: its body
  pairs share one store with its contact manifolds (`ManifoldCache::Init`), so it holds pairs past
  `maxBodyPairs` without an error. At the defaults (65536 pairs, 16384 events) the table takes 2.5 MiB, the
  exits of destroyed bodies 3.5 MiB and the sweep's key list 0.5 MiB. That is more than a processor's inner
  caches hold and the walk visits the table in hash order, so `collect_events` looks up the pairs of its
  next 64 runs together, in a loop of their own, where several of the waits for memory overlap; a run
  that follows an insert or an erase (`pairTableEdits`) looks its pair up again. A step that makes more records than
  the budget keeps the ones that rank first
  (`ranks_before`): a full slot keeps its smallest in a heap and `contact_collector::merge_into` takes the
  smallest of all slots, so the choice does not depend on which thread reported what or on the worker
  count. ADDED and REMOVED records rank before PERSISTED ones, whose order is a hash of the body pair and a
  salt that changes every step, so a short budget costs `STAY` events first and not always the same pairs'.
  Events follow the same rule: `ENTER` and `EXIT` come before `STAY`. When the buffer is full, `STAY` events
  of the step give way (`reserve_transitions`); when there are none left, the pair keeps its state and the
  event is reported by a later step. What the budget keeps out of a step is counted in
  `droppedContactEvents`, a late `ENTER` or `EXIT` once for each step it waits, and warned about (rate
  limited). One exception: a trigger pair that a full pair table keeps out is counted in the step it first
  touched only, because the listener skips its later records without counting them.

  The pair table is repaired after a loss. The counts of sub-shape contacts are exact as long as no ADDED
  or REMOVED record was dropped. After a step that dropped one, `sweep_pairs` asks Jolt about every pair of
  the table (`PhysicsSystem::WereBodiesInContact`, the body pair cache of the update that just ran): the
  pairs that ended get their `EXIT`, the others are marked `approximate`, and an approximate pair asks Jolt
  again whenever one of its contacts is removed instead of trusting its count. A pair that is in contact
  without being in the table (its ADDED record was dropped, or its `ENTER` found no room) is found through
  its PERSISTED records: while `contactsUntracked` is set and the table has room, the listener ranks the
  PERSISTED record of an untracked pair as a transition (and records it for a trigger pair too), and the
  walk turns it into the pair's `ENTER`. One step that hands these over and loses nothing clears the flag.
  While the table is full the listener drops and counts the PERSISTED records of the pairs it does not
  hold (`untracked_pairs::SKIP`), so they do not take the room of the pairs that are being reported.
  What holds whatever the budget is the order: no `STAY` or `EXIT` comes without the pair's `ENTER` before
  it, and an `ENTER` that was reported gets its `EXIT`. The sweep walks the whole table, which costs its
  capacity and not the pairs it holds (as for a destroyed body, above), and runs only after such a step;
  nothing in the pass allocates.

  What a short budget costs is whole contacts, each of them counted in `droppedContactEvents` while it
  waited (the trigger pair above once). A contact that ends before its late `ENTER` was reported gets neither event: its REMOVED record
  finds no entry in the table. So does one whose body is destroyed first, because `flush_destroyed_pairs`
  makes exits for the table's pairs only. Two contacts of a pair can count as one: when a pair's `EXIT`
  found no room and the bodies touch again before the sweep sent it, the pair is live again, and neither
  that `EXIT` nor the second `ENTER` is sent. And a late `ENTER` has impulse 0, since it is made from a
  PERSISTED record and only an ADDED record carries the estimate. When another part of the same body makes
  contact in the step that reports it, the event has that part's impulse, point and normal, and no more.

  Further limits. Jolt links a contact that only continuous collision detection found to no body pair, so
  `WereBodiesInContact` is false for it: with one collision step a live record of the update answers
  first, with more a fast body's pair can get an `EXIT` and a new `ENTER` on a repair step, or later in a contact
  that was reported or checked during one (such a pair asks Jolt again whenever one of its contacts is
  removed). A contact that
  starts and ends within one step (several collision steps make that possible) reports both events in
  that step when there is room for the two, and neither when there is not. A pair that begins twice in
  one step (a ball that bounces within it) reports one `ENTER`, never two, with the impulse of both hits
  added up, and an `EXIT` as well when the contact is over at the end of the step; a pair that was in
  contact, parts and touches again within one step reports only a `STAY`, so that bounce is not in the
  events. `contactCount` adds the points of every record of the step: with N collision steps a resting
  pair's `STAY` counts each of its points N times, and a double begin counts the points of both contacts.
  The pair table fills up when more pairs
  touch at once than it has entries, pairs that ended and still wait for room for their `EXIT` included;
  further pairs are then reported once a contact has ended, and a WARN names the setting to raise. A new
  contact's `ENTER` is served before the `EXIT`
  that the sweep owes an older pair, so under a lasting overload exits wait until the rate of new contacts
  falls below the budget. When Jolt's own caches overflow (`maxBodyPairs`, `maxContactConstraints`) Jolt
  reports no contact for the pairs it could not store, and neither does this.
- **Static triggers (P21, code sweep F408).** A static body whose colliders are all triggers is a kinematic
  sensor in Jolt, added active, without velocity and in the static object layer: an active sensor keeps its
  pair with a body that falls asleep (no `TRIGGER_EXIT` at sleep) and finds one that is already asleep,
  and the static layer keeps it from static geometry and other static triggers. `row.motion` stays `STATIC`
  and so does everything keyed on it (no pull, commands refused, `is_sleeping` true, `includeStatic`);
  `row.staticSensor` and the `staticSensors` count record the difference, `active_body_count()` subtracts
  the count from Jolt's, `validate()` checks all three. `sync_jolt_motion(row)` maps `(motion, isTrigger)`
  onto Jolt (motion type, sensor flag, `mCollideKinematicVsNonDynamic`, activation, zeroed velocities) for
  `apply_motion_type` and for the `SHAPE` rebuild; an implicit static body that must become a trigger has
  no motion properties and is replaced by the rebuild instead. Each static trigger costs the step what an
  awake body costs, and each body inside one keeps a body pair and a cached manifold while it sleeps
  (`maxBodyPairs`, `maxContactConstraints`) and, like every pair in contact, one entry of `activePairs`
  (capacity `pairTableCapacity`); it takes no raw record after the one of its `TRIGGER_ENTER`, except
  while the table is being repaired after an overflow and does not hold the pair (the contact budget, above).
- **Commands (P9).** Forces, impulses, velocities, teleports, wake / sleep, gravity and `character_move`
  are queued (`COMMAND_QUEUE_FULL` when `maxQueuedCommands` is reached; core `INVALID_ARGUMENT`, never
  queued, for a non-finite vector or rotation, or a rotation of zeros) and applied in the next push; a command on a pending entity
  is kept for one push. A command the entity's kind of body cannot take is refused at the call with
  `WRONG_BODY_KIND` (code sweep F413, `14_physics.md` P18): forces on anything but a dynamic body,
  velocities on a static one, `move_kinematic` on anything but a kinematic body that does not follow its
  transform, all of these on a character; `teleport` applies to every kind and `wake` / `sleep` are
  successful no-ops on static bodies and characters. `command_applies` (`physics_world_internal.h`) is the
  one table: `queue()` asks it with the kind the entity's components describe (`target_of_components`; the
  row would be one push behind a motion type written this frame), `apply_commands` with the kind of the
  row (`target_of_row`), where a mismatch is a counted drop (`droppedCommands`): a command queued for a
  pending entity, or one whose target changed kind since the call. `character_move` lands in the row
  (`stepVelocity`) and is consumed by the next
  `step`, so the push never writes `character_controller` (its system declares the component as a read). A
  `teleport` of a row whose pose the pull never writes (static, `KINEMATIC_MOVES_WITH_TRANSFORM`) writes the
  entity's `local_transform` at once so later edits of it are measured against the teleported pose.
- **Gravity bound (code sweep G1-2).** `set_gravity` refuses a gravity longer than `MAX_GRAVITY_MAGNITUDE`
  (1000 m/s^2, about 100 g) with core `INVALID_ARGUMENT` and keeps the one in effect, and
  `physics_settings::validate` rejects such a gravity in the settings, including `physics.gravity` in the project file.
  Jolt's `SetGravity` takes any finite vector, and a huge one aborts the runtime.
- **Characters.** `JPH::CharacterVirtual` with an inner kinematic body (so raycasts hit it and it shows
  up in contact events); `step()` runs `ExtendedUpdate` per character in table order before the Jolt
  update: horizontal velocity from the component, gravity integrated in the air, the vertical component
  snapped to the ground's while grounded unless the script set an upward (jump) velocity,
  `CancelVelocityTowardsSteepSlopes`, stair walking and floor sticking by `stepHeight`. The pull writes
  back `velocity`, `ground`, `groundNormal` and `groundEntity`. Changes to the capsule shape rebuild the
  character in place with the same inner body id. By default, moving ground carries a character (P20, code sweep
  F421): a step that starts `ON_GROUND` refreshes the ground velocity (`UpdateGroundVelocity`) and keeps
  its horizontal part in `row.carriedVelocity`, every step adds that vector to what it gives Jolt and the
  pull subtracts it before writing `velocity`, which therefore is the character's own (relative to the
  ground while grounded). The vector is kept while the character is `IN_AIR`, so a jump keeps the platform's
  speed until the character touches ground again; a step that starts `ON_STEEP_GROUND` or `NOT_SUPPORTED`
  clears it (kept, it would push the character along a slope, and where `CancelVelocityTowardsSteepSlopes`
  takes the push out the pull would report a velocity the character does not have). `reposition_character`
  (the teleport command and a new position written into `local_transform`, which is also how a parented
  character follows its parent) clears it and makes the next step skip the refresh; a rotation alone written
  into `local_transform` does neither. The skip covers the horizontal part only: the vertical rule of that
  step still reads the ground state and ground velocity of the place the character left, so a character
  teleported off a rising lift keeps the lift's vertical velocity, and one parented to a rising platform it
  stands on gets that velocity on top of its parent's motion and hops (pinned in
  `test_character_controller.cpp`). A grounded character on ground that sinks faster than 0.1 m/s counts as
  jumping (its vertical velocity is that much above the ground's), so the vertical rule leaves it alone and
  `STICK_TO_FLOOR` steps it down one step behind the ground. The render scale of a character is `row.lastScale`, which the push refreshes
  from the entity's world scale without a rebuild (the capsule is never scaled).
  With `rideMovingGround` off the step takes neither the horizontal nor the vertical velocity of the ground.
  With riding and `slideOnMovingGround` on, the carry approaches the horizontal speed at the contact point
  by at most `sqrt(characterFriction * groundFriction) * |gravity| * dt` each step. Walking preserves the
  part of the slide along the walk and removes a fraction `counterSlide` of the rest every quarter second.
  `whenLeavingAPlatform` (`platform_leave`) picks what stays on a jump or a walk off the
  edge: `KEEP_SIDEWAYS_SPEED` is the rule above; `KEEP_ALL_SPEED` adds the ground's vertical velocity;
  `KEEP_ALL_BUT_DOWNWARD_SPEED` adds it only when the ground rises; `DROP_SPEED` clears `row.carriedVelocity`. With
  the last three an upward velocity counts as a jump unless it is the one the character already has, `DROP_SPEED`
  follows a lift that is stopping, and the two that keep everything go on carrying over a rounded edge of the same
  body (`row.carrier`). A walk off the edge is known only after `ExtendedUpdate`, so its share is put right on the
  velocity that call leaves. All four settings are read each step and need no rebuild.
- **Bodies on a character's head (#359).** A solid dynamic body no heavier than the character can ride
  the capsule if the normal from capsule to body lies within the character's walkable angle of up.
  Before a level or descending move, `rider_filter` checks the previous virtual contacts against the
  inner body's last contact pairs and the current masses. Rejecting a contact in `OnContactValidate`
  keeps the virtual sweep from wedging between the floor and the crate. Jolt keeps the contact in its
  list for the next step. A jump or rising lift keeps the overhead constraint. A crate touching the
  head blocks the upward part of a stair step.
  The inner body stays solid. The step stores the actual horizontal displacement divided by the step
  duration in the consumed `stepVelocity` slot. While the Jolt jobs run the listener reads the rows
  without changing them. On both new and continuing contacts it gives friction the relative surface
  velocity (body 2 minus body 1), so a crate can slide off. The capsule itself has already moved.
  A resting crate stays awake with the character. Destruction, switching off, teleporting, moving or
  tipping through the transform, and a change of capsule or layer note the old support for the wake
  pass above. This resets the crate's sleep timer so it can fall.
- **Moving platforms.** A body or character with `moving_platform` gives its loads each change of its velocity.
  `step` does this in two halves. `gather_riders` runs before the characters: it asks the narrow phase, for every
  awake platform in entity order, for the dynamic solids that touch it (1 mm) with a contact normal within 45
  degrees of up (of down for a load with a negative `gravityFactor`), then for what stands on those.
  `platform_load_filter` leaves out sensors and pairs that a joint keeps apart. A load found twice stays with the
  shortest way down, then with the support it stands on more squarely. `carry_riders` runs after the characters and
  before `PhysicsSystem::Update`: each load gets an impulse of its mass times the change, since the last step, of
  the platform's velocity at the contact, a stack at the contact of its lowest body. A dynamic platform takes the
  opposite impulse, and `cart_response` solves its recoil once for all loads, so their order does not matter. The
  speed that friction from a sliding load gave the platform is not handed back. A platform on another platform is
  walked from the outermost in, so its loads get each change once. No pose of a load is written.
  `platform_record` holds the velocity and rotation the change is measured from. `track_platform` starts it at the
  body's present velocity, `reset_platform` skips the step after a teleport, and `shift_platform_center` moves it
  with the centre of mass, so none of the three kicks a load. For a character the change comes from the way its
  sweep really went, and its inner body goes that way once more, as a kinematic move, while Jolt solves
  (`finish_platform_characters` stops it). `test_platform_baseline.cpp` runs a scene without the component,
  and prints a digest of it to compare with an older build.
- **Query identity.** Casts report the body and the object that supplied the hit shape (`part`). Overlap
  calls can fill a parallel span of parts. Each owner appears once, preferring its own overlapping geometry,
  then the first overlapping child by full handle. A standalone object is its own part.
- **Edit Query Snapshots (F098, F644).** `physics_world::query_snapshot()` borrows the attached ECS on
  the owner thread between steps. A second world queues the current entities, resolves child parts,
  and creates bodies with the available shapes. It skips joint and platform tracking, installs no
  simulation observers, and discards the interpolation writes. It drops the folder query and ECS
  pointer before returning. Collider creation warnings belong to the simulation. The snapshot sizes
  its unused job pool for one collision step and restores the caller's setting for reads.
  Supply a layer table to resolve slots against the current project before creating bodies, without
  changing the simulation. With no argument the snapshot uses the simulation's table.
  The editor caches this extra world until an edit, structure change, layer change, or collision mesh event.
  The next Edit query pays the full construction cost. Play and Pause use the simulation.
  Release the snapshot before stopping the jobs it shares with the simulation.
- **Body placement.** `physics_world::body_placement` checks the installed dynamic shape at a world
  position or over a floor hit. It keeps the rotation and joined child parts, accounts for the offset
  from the origin to the centre of mass, and checks clearance without moving the body. A floor hit also
  requires support from the same collider part. See [Placing a Dynamic Body](../../../docs/handbook/engine/physics/guides/physics-world-and-queries.md#placing-a-dynamic-body).
- **Queries.** Both `raycast` and `raycast_all` see triangle back faces. The list keeps one nearest hit per
  part, so a ray through a closed mesh counts its entry once. When the span is full, the farthest retained
  hit limits the search. These rays, `overlap_sphere`, `overlap_box`, `shape_cast`, and `shape_cast_all` go through the
  narrow-phase query with layer mask, static, trigger and ignore filters. Ignoring the owner skips a whole body.
  Ignoring a child skips its pieces and its own sensor. Rays are clamped to 1e6 m (an
  infinite `maxDistance` means unlimited) and a non-finite origin, rotation or direction yields nothing.
  Calling one (or `body_pose` / `debug_draw`) while `push_transforms`, `step` or `pull_transforms` runs
  asserts (`STEP_IN_PROGRESS`) and returns nothing: the `busy` flag covers every mutation of the row
  tables, not only the Jolt update.
- **Collision meshes.** Payload `{u32 vertexCount; u32 indexCount; u32 reserved[2]; f32 positions[][3];
  (16-aligned) u32 indices[]}`; the loader builds the `MeshShape` on the load job; convex hulls are built
  per (asset, version, convexRadius) in the shape cache. The importer claims `.obj` by extension only: a
  glTF is a render model by extension and reaches this importer when its `.meta` names it (code sweep
  F137). It reads glTF / GLB (cgltf with the
  engine's memory and VFS hooks) baking node transforms, and OBJ (quads, relative indices), welds
  vertices (`weld_distance`, default 1e-4 m; every welded vertex is chained into its grid cell, the lowest
  index within reach wins) and emits one primary asset; the same bytes import byte-identically. glTF input
  is validated first: `cgltf_validate` after the buffers load, the side-file hook rejects an external
  buffer shorter than its declared `byteLength` (cgltf only validates against the declared length), every
  triangle primitive's index count must be a multiple of three, and a node with a negative determinant has
  its triangles' winding reversed. `collision_mesh_importer::VERSION` is 2 since those checks. Jolt
  simulates against the front face of a triangle (counter-clockwise seen from the side the body
  approaches). It also drops a triangle whose area in mesh units is too small, before any scale. When that
  costs a mesh triangles, `prepare_triangles` tries again with the mesh enlarged by a power of two and keeps the
  larger one if more survive, inside a `ScaledShape` that brings it back to size (`MESH_UNIT_CONVERSION` marks it, so
  a joint's anchor is not scaled by it). `retained_triangle_count()` tells an importer how many survive (#451); the
  renderer's glTF importer reaches it through the cooker in the engine's `renderer_subsystem.cpp`, which makes the
  same asset from a render model. `on_asset_reloaded` compares the published version with the versions each body used for
  its convex and mesh colliders. A body that already used that version stays untouched. The same check
  applies to the last attempt on a parked body. Callers without a version can still request a rebuild.
- **Settings.** `physics_settings::from_json` reads the snake_case keys of the project file's `physics`;
  invalid settings are logged and replaced by validated defaults at construction. `maxJobs` must be
  at least 64; the world lowers a `maxJobs` above 2,048 and a `collisionSteps` above 53, each
  with a WARN (see "Jobs and the settings"); `maxBodyPairs` and `maxContactConstraints` must be between 4 and 1 << 24 (Jolt's caches assert
  below four entries) and `maxCharacters` at least 1. Jolt's Development
  configuration gets `JPH_DEBUG_RENDERER` and `JPH_ENABLE_ASSERTS` PUBLIC on the Jolt target from
  `third_party/CMakeLists.txt` (Jolt's generator expressions cover only Debug and Release); the engine's
  `JPH_*` feature defines are the ones `Jolt/Core/Core.h` checks through `JPH_VERSION_ID` at
  `RegisterTypes`. `CONJURE_PHYSICS_CROSS_PLATFORM_DETERMINISTIC` (root option, OFF) maps to Jolt's
  `CROSS_PLATFORM_DETERMINISTIC` and adds `/fp:precise` or `-ffp-contract=off` to this module's objects.

## Deviations from `14_physics.md` worth knowing

- `push_transforms(f32 fixedDeltaTime, ecs::command_buffer *deferred = nullptr)` takes the deferred
  buffer the system passes (R47); outside a system the world's own buffer is flushed at the end of the
  push.
- `physics_settings::penetrationSlop` (`penetration_slop` in JSON) is 0.005 m by default:
  Jolt's default 0.02 m leaves a resting box 1.5 cm deep, which the design's "within 1 cm" tests reject.
  A ten-box stack still compresses about 1.3 mm per contact whatever the slop or iteration count (Jolt's
  solver residual), so `test_physics_stack.cpp` allows 2 cm at the top.
- `character_controller` is 72 bytes. The layout checks pin `velocity` at offset 32, `slideOnMovingGround`
  at 45, `groundEntity` at 60 and `counterSlide` at 68. The C# mirror follows `type_info::layout_hash()`.
- The free-fall and `collisionSteps` tests compare against Jolt's semi-implicit Euler closed form
  (`g dt^2 n(n+1)/2`), not `0.5 g t^2`, and say so in the test.
- The Jolt job adapter runs helper ranges through `parallel_for_slots` (see "Jobs").
- The only `new` outside Jolt's factory is `jolt::make_jolt_ref` (`jolt_include.h`) for the
  `CharacterVirtual`, a Jolt ref-counted object without a factory; its `JPH_OVERRIDE_NEW_DELETE` keeps
  the allocation on the tracked allocator. `jolt_job_system::CreateJob` uses placement `new` to build a job
  in a slot of its pool, which allocates nothing.
- `test_collision_mesh_asset.cpp` generates its GLB and OBJ fixtures in memory instead of reading
  `tests/assets/physics/ramp.glb` and `hull.obj`, so the module needs no binary test assets.
- `character_try_jump` reserves a positive speed on the live character row until the next sweep.
  It replaces only the up component, then uses the contact speed refreshed after the push. It does
  not infer intent from the previous velocity, write a pose, or constrain a body. See the jump cases
  in `test_character_controller.cpp` for the difference between lift-relative and world speed.
- A character's `velocity` is written back every pull (Jolt leaves it as set, so walking into a wall
  keeps the pushed velocity while the position stops), less the ground velocity the step added (P20); the
  grounded vertical reset and the carrying described above are the engine's, not Jolt's.
- `push_transforms` applies rebuilds before it flushes pending creations: a
  rebuild that replaces a body (a `rigid_body` removed so the colliders make an implicit static body, an
  implicit static body given a `rigid_body`, an implicit static body whose colliders became triggers (it has
  no motion properties, P21), a shape left without colliders) queues the replacement, and
  the flush creates it in the same push. An implicit static body whose static `rigid_body` turns dynamic
  or kinematic is replaced by the change detection after that flush, so the push flushes once more; no
  fixed step runs without the body.
- The unit test of the job adapter (`14_physics.md` 9 step 2: 10k dependent jobs through a barrier with 0 and 4
  workers) is not written at that size. `test_jolt_job_system.cpp` drives the adapter with smaller graphs of
  dependent jobs, a case of `test_contact_events.cpp` for the contact slots, and whole-world steps with 0 and 4
  workers (`slow/test_determinism_parallel.cpp`) cover the rest.

## Cross-module requests

- Resolved at wave 3 integration: the Development `JPH_DEBUG_RENDERER` / `JPH_ENABLE_ASSERTS` definitions
  live next to the Jolt declaration in `third_party/CMakeLists.txt` and
  `CONJURE_PHYSICS_CROSS_PLATFORM_DETERMINISTIC` maps to Jolt's `CROSS_PLATFORM_DETERMINISTIC`.
- `core::jobs`: an allocation-free fire-and-forget `schedule` (a counter owned by the caller) would let
  the adapter drop the `parallel_for_slots` helper ranges.
- `tests/benchmarks/bench_physics.cpp` holds the benchmarks ("Testing"), all but the raycast batches; the wiki
  pages under `docs/handbook/engine/physics/guides/` and `docs/handbook/engine/physics.md` exist since wave 3 integration.

## Threading

`attach`, `detach`, `push_transforms`, `step`, `collect_contact_events` and the command queue are
owner-thread only (the thread that constructed the world; asserted, and `attach` and the commands return
`WRONG_THREAD`). A body command reads the target's `rigid_body` and `character_controller` at the call (the
kind of body, P18): a system that sends body commands declares both as reads (or is `EXCLUSIVE`), so the
scheduler keeps it apart from a system that writes them. `pull_transforms` with a `system_context` runs its chunk pass on the job system; the
queries run from any thread while none of `push_transforms`, `step` and `pull_transforms` is in progress
(Jolt's `NarrowPhaseQuery` locks per body; the row tables are not locked, so the `busy` flag refuses
queries for the whole of those three calls, which in the engine means outside the PHYSICS_STEP and
FIXED_END phases); `debug_draw` draws nothing meanwhile. Structural ECS changes on the owner thread run
the physics observers, which edit the same tables, so queries from other threads must not overlap those
either. The contact listener writes to the buffer of `job_system::current_parallel_slot()` inside
the step's `parallel_for_slots` dispatch. The caller, workers and outside waiters have separate
buffers. With N workers, the caller and the N helper ranges need N + 1 buffers in total. Each buffer
holds `maxContactEventsPerStep` records and the owner's merge keeps that many of them all, so the contact
budget and Jolt's maximum concurrency stay the same. During the step the listener reads the pair table
(`contact_collector::bind_pairs`), which the owner changes only outside it. Change the worker count only
between steps.
The world calls `jolt_job_system::init` before it queries the helper or slot count or starts a dispatch.
All three operations assert in every build if the job system is missing.

The collector counts invalid slots separately from budget overflow, and the budget's drops by rank
(`transition_drop_count` is what sets off the pair table's repair). All contribute to the cumulative
`droppedContactEvents` total. Only a full budget prompts a warning to raise `maxContactEventsPerStep`.
An invalid slot asserts in Debug and Development. In Distribution, or if the assertion handler continues,
the collector drops that record without using any budget. After the workers finish, the owner logs an error
on the first eight clears with slot drops and every 1,024th affected clear thereafter. It names the first
invalid slot, the original valid range and the number of slot drops. Every drop still counts.

## Testing

`tests/physics/` (`conjure_physics_tests`, headless; it links Jolt, and the job adapter and contact collector cases
use Jolt types directly) has one `test_<header>.cpp` per public
header plus the design's topic files (`test_layers`, `test_rigid_body`, `test_colliders`, `test_fixed_step`,
`test_component_sync`, `test_physics_stack`, `test_determinism`) and one file per later topic (`test_joints`,
`test_child_colliders`, `test_moving_platform`, `test_platform_baseline`, `test_resting_bodies`,
`test_jolt_job_system`, `test_object_activity`, `test_switched_off`). `physics_test_fixture.h` builds a
registry, world and attached physics world with small budgets and runs push / step / pull / collect;
`for_each_job_mode` runs a body with 0 and 4 workers; the fixture's spawn helpers (`spawn_box`,
`spawn_following_plate`, `spawn_static_trigger`, `spawn_character`, ...) and `trigger_tally` are shared by the
test files, which keep no copies of them; `scheduled_physics` is the engine's view of the four
systems (an `ecs::scheduler` with `register_systems`, the PARALLEL pull over chunks) and
`check_pull_allocation_free` the allocation gate of that pull at a body count. The `[slow]` cases (the
0-versus-4-workers determinism run over `determinism_scenario.h`, the 10,000-body allocation gate) live in
`tests/physics/slow/` as the second executable `conjure_physics_slow_tests` (labels `physics;slow`), which
the default test presets skip and the nightly presets run; the default executable keeps the same gate at
2,000 bodies. The joint tests compare each step of moving and released chains on repeat runs with and
without workers at one, two and four collision steps. They check warmed allocations on 1,000 hinges.

The benchmarks are in `tests/benchmarks/bench_physics.cpp`. The `step_` rows time the whole pipeline, the `push_` rows
the push alone, and `physics.sync_10k` the pull and the contact events. The hinge, push, and platform rows fail when
their field loses a body or a step allocates more than it may (nothing, or for the platforms the two arrays of Jolt's
broad-phase tree).

- `physics.step_1k_hinges_awake` and `physics.step_1k_hinges_sleeping` are 1,000 hinges, with
  `physics.step_1k_free_awake` and `physics.step_1k_free_sleeping` as the same boxes without joints. Their
  `physics.setup` phase covers population and the first push.
- `physics.push_1k_children_resting` and `physics.push_1k_children_moving` time the push alone, over 1,000 bodies with
  four child colliders each: kinematic ones at rest, and dynamic ones whose pose the pull wrote before every push.
- `physics.step_1k_platform_riders` is 100 platforms with ten frictionless loads each that turn round in every step.
  `physics.step_1k_plain_platform_riders` is the same without `moving_platform`, so the difference is its cost.
- `physics.step_10k_active`, `physics.step_10k_sleeping`, `physics.step_10k_sleeping_1k_triggers`, `physics.sync_10k`,
  `physics.step_2k_settling`, `physics.step_10k_calm_stacks`, and `physics.step_10k_sleep_together` are the larger
  scenes.

Build and run with
`python tools/build.py --build-dir <dir> --target conjure_physics_tests --test -R physics` (add
`--target conjure_physics_slow_tests -L slow` for the slow cases).
