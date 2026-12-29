---
kind: module
---

[Engine](../engine.md)

# Physics
<!-- doc-template:module -->

|---|---|
| Type | Module |
| Namespace | `conjure::physics` |
| Include Folder Path | `engine/include/conjure/physics` |
| Source Folder Path | `engine/src/physics` |

<!-- doc-content:purpose:start -->
`conjure::physics` (target `conjure_physics`, alias `conjure::physics`) is the module that runs Jolt
Physics 5.3 behind `physics_world`: ECS components for bodies, colliders, materials, joints, moving platforms, and a
character controller, a fixed-step push / step / pull / contact pipeline, layer-filtered queries, cooked collision
meshes with a glTF / OBJ importer, and a debug draw sink. This chapter is for people changing the module or wiring it
into the engine: how Jolt is contained, how bodies follow components, change detection, the job adapter, contacts,
threading, and tests.

See `engine/src/physics/README.md` for additional implementation notes.
<!-- doc-content:purpose:end -->

## Dependency Graph

![Physics module dependencies](../../assets/diagrams/engine-physics-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [character_controller.h](physics/character-controller.md) | &quot;<code>conjure.physics.<a href="physics/character-controller/character-controller.html">character_controller</a></code>&quot;: a capsule of the given radius and total height whose feet sit at the entity origin. | [`character_capsule`](physics/character-controller/character-capsule.md)<br>[`character_controller`](physics/character-controller/character-controller.md) |
| [collision_mesh_asset.h](physics/collision-mesh-asset.md) | Triangle geometry for mesh and convex colliders. | [`collision_mesh_asset`](physics/collision-mesh-asset/collision-mesh-asset.md)<br>[`convex_hull_outline`](physics/collision-mesh-asset/convex-hull-outline.md) |
| [components.h](physics/components.md) | The body components. | [`box_collider`](physics/components/box-collider.md)<br>[`capsule_collider`](physics/components/capsule-collider.md)<br>[`child_collider_plan`](physics/components/child-collider-plan.md)<br>[`collider_body_plan`](physics/components/collider-body-plan.md)<br>[`collider_set`](physics/components/collider-set.md)<br>[`convex_collider`](physics/components/convex-collider.md)<br>[`joint`](physics/components/joint.md)<br>[`mesh_collider`](physics/components/mesh-collider.md)<br>[`moving_platform`](physics/components/moving-platform.md)<br>[`physics_material`](physics/components/physics-material.md)<br>[`rigid_body`](physics/components/rigid-body.md)<br>[`sphere_collider`](physics/components/sphere-collider.md) |
| [contact_events.h](physics/contact-events.md) | Contact events. | [`contact_event`](physics/contact-events/contact-event.md) |
| [log_category.h](physics/log-category.md) | Declarations for <code><a href="core/log/log-category.html">log_category</a>.h</code>. |  |
| [physics.h](physics/physics.md) | Umbrella header of the physics module. |  |
| [physics_debug_draw.h](physics/physics-debug-draw.md) | Receives the primitives of <code>physics_world::debug_draw</code>. | [`physics_debug_draw`](physics/physics-debug-draw/physics-debug-draw.md) |
| [physics_error.h](physics/physics-error.md) | Failure conditions reported by the physics module. |  |
| [physics_layers.h](physics/physics-layers.md) | Physics layers: up to 32 named layers with a symmetric collision matrix, authored in <code>project.json</code> under <code>extensions.physics_layers</code>. | [`physics_layer_mask`](physics/physics-layers/physics-layer-mask.md)<br>[`physics_layer_table`](physics/physics-layers/physics-layer-table.md) |
| [physics_settings.h](physics/physics-settings.md) | World construction parameters. | [`physics_settings`](physics/physics-settings/physics-settings.md) |
| [physics_world.h](physics/physics-world.md) | One Jolt world bound to one <code><a href="ecs/world/world.html">ecs::world</a></code>. | [`joint_placement`](physics/physics-world/joint-placement.md)<br>[`physics_stats`](physics/physics-world/physics-stats.md)<br>[`physics_world`](physics/physics-world/physics-world.md) |
| [queries.h](physics/queries.md) | Query inputs and outputs. | [`box_shape_desc`](physics/queries/box-shape-desc.md)<br>[`capsule_shape_desc`](physics/queries/capsule-shape-desc.md)<br>[`query_filter`](physics/queries/query-filter.md)<br>[`raycast_hit`](physics/queries/raycast-hit.md)<br>[`shape_cast_hit`](physics/queries/shape-cast-hit.md)<br>[`sphere_shape_desc`](physics/queries/sphere-shape-desc.md) |
| [register.h](physics/register.md) | Registration entry points the engine&#x27;s <code>physics_subsystem</code> calls: the ten component types (startup step 12, after <code>scene::register_components</code>), the collision mesh asset type with its importer, and the four systems. |  |

## Breakdown

<!-- doc-content:breakdown:start -->
### Contents

- [1. Shape of the module](#1-shape-of-the-module)
- [2. Jolt stays inside](#2-jolt-stays-inside)
- [3. Bodies follow components](#3-bodies-follow-components)
- [4. The fixed step](#4-the-fixed-step)
- [5. Jobs and memory](#5-jobs-and-memory)
- [6. Contacts, commands and queries](#6-contacts-commands-and-queries)
- [7. Characters](#7-characters)
- [8. Collision meshes](#8-collision-meshes)
- [9. Settings and build options](#9-settings-and-build-options)
- [10. Threading model](#10-threading-model)
- [11. Tests](#11-tests)
- [12. Open items](#12-open-items)
- [Related](#related)

### Shape of the module

`engine/src/physics/CMakeLists.txt`: `conjure_add_module(physics... PUBLIC_DEPS conjure::core conjure::ecs
conjure::scene conjure::assets PRIVATE_DEPS conjure::thirdparty::jolt conjure::thirdparty::cgltf)`, guarded by
`CONJURE_WITH_PHYSICS` and the presence of the three engine targets. No Jolt or cgltf symbol reaches a public
header.

| Header | Main types | C++ guide |
|---|---|---|
| `components.h`, `character_controller.h` | `rigid_body`, the five colliders, `physics_material`, `joint`, `moving_platform`, `character_controller`, the enumerations | [Bodies, colliders and characters](physics/guides/bodies-and-colliders.md) |
| `physics_layers.h` | `physics_layer_mask`, `physics_layer_table` | same |
| `collision_mesh_asset.h`, `register.h` | `collision_mesh_asset`; `register_components`, `register_systems`, `register_asset_types` | same |
| `physics_world.h`, `physics_settings.h` | `physics_world`, `physics_stats`, `joint_placement`; `physics_settings` | [The physics world and queries](physics/guides/physics-world-and-queries.md) |
| `queries.h`, `contact_events.h`, `physics_debug_draw.h` | `query_filter`, the hit records, the shape descriptions; `contact_event`; `physics_debug_draw` | same |
| `physics.h`, `physics_error.h`, `log_category.h` | umbrella, `physics_error` (22 codes), `LOG_PHYSICS` | not user-facing |

Private: `jolt_include.h` (the one place `Jolt.h` is included, with the warning pragmas), `jolt_runtime.{h,cpp}`
(reference-counted process state: memory hooks, trace and assert handlers, `Factory`, `RegisterTypes`),
`jolt_memory.{h,cpp}` (Jolt's allocation hooks over `core::memory::tracked_allocate` with a 16-byte header),
`jolt_job_system.{h,cpp}` (`JPH::JobSystemWithBarrier` adapter over `core::jobs`), `jolt_layers.{h,cpp}`,
`jolt_conversions.h`, `body_record.h` (the row table), `shape_builder.{h,cpp}` and `shape_cache.{h,cpp}`,
`contact_collector.{h,cpp}` (the `ContactListener` and `BodyActivationListener`), `collision_mesh_internal.h`,
`collision_mesh_loader.{h,cpp}`, `collision_mesh_importer.{h,cpp}` (cgltf and OBJ readers, welding),
`physics_world_internal.h` (`physics_world::state`) and one `physics_world_*.cpp` per concern (bodies, parts, joints,
characters, platforms, sync, contacts, queries, debug) plus `physics_systems.cpp`.

### Jolt stays inside

`physics_world` owns a `JPH::PhysicsSystem`, a `jolt_temp_allocator` (the step's scratch block, with the heap behind it
when a step does not fit), the layer tables and the job adapter through a pimpl `state`. Every public call translates
entities to `JPH::BodyID`s through the row table (`body_record`, indexed by body index, grown in 1024-row blocks) and
`rowOfEntity`. Jolt's own allocations go through the engine's tracked allocator, so the allocation-free step tests cover
Jolt too. Object layer = `(moving ? 32: 0) + layer`: two broad-phase layers (static, moving), a 64-entry
`ObjectLayerPairFilterTable` derived from `physics_layer_table` (static-static never enabled), and mask filters for
queries.

### Bodies follow components

ADDED / REMOVED observers on the ten physics components, `scene::parent`, `scene::local_transform`, and the off tags
`scene::disabled` and `scene::inactive`, plus `observe_destroyed`, keep a pending-create list and per-row rebuild flags;
the bodies are created, rebuilt, and destroyed inside `push_transforms` (never from an observer, except that destruction
frees the Jolt body at once so the entity is gone from queries). A pending entity whose body components go away again is
tombstoned (`WITHDRAWN_ROW`); a stale rebuild entry is skipped because the row's own `dirty` flags are the truth.
Colliders without a `rigid_body` make an implicit static body (adding a collider to a resting floor is a `SetShape`, not
a new body), unless an object above them has one (below); an entity whose components cannot make a body (a `rigid_body`
without colliders of its own or of children, or colliders none of which makes a shape) is parked: the push does nothing
for it until a body component, a collider field, its motion type or an asset its colliders name changes, so the mistake
is logged once (`stats().bodiesWithoutShape` counts it with the entities that wait); `rigid_body` +
`character_controller` warns `CONFLICTING_BODY_COMPONENTS` and the character wins. `interpolated_transform` is added to
dynamic and kinematic bodies and characters through the deferred command buffer, seeded with the entity's world pose so
nothing renders at the origin before the first pull; a body that turns out static at creation loses one queued while it
was pending, and `detach` removes every one physics added. Past its first push an entity carries it only while it has a
body or a character: scene propagation draws an entity that carries it from it alone, and only a body's pull writes it.
So `park`, the waiting path for an asset or the body limit (which looks for the component first, so a long wait costs no
command) and a character that waits for room take it away, and the body's creation adds it back, seeded with the pose of
that moment. Shapes are gathered from all colliders of the entity (offset, rotation, world scale), shared through
`shape_cache` by value, and wrapped in a `StaticCompoundShape` when there is more than one. A convex or mesh collider
whose asset is not loaded keeps a new body pending and an existing one on its current shape (`build_shape` reports
`pendingAsset` before building or logging anything). Rebuilds run before the pending creations, so a rebuild that
replaces a body is recreated in the same push; an implicit static body replaced later in the push (its static
`rigid_body` turned dynamic) gets a second flush. A rebuild that finds nothing left to build (the asset of a convex or
mesh collider cleared, or only a mesh collider left on a dynamic body) destroys the body and parks the entity; only a
shape Jolt refused keeps the old one, and only when no other collider of the entity builds.

Solid colliders on a child without a `rigid_body` of its own join the body of the nearest object above it that has one
([Colliders on child objects](physics/guides/bodies-and-colliders.md#colliders-on-child-objects) has the rules).
`plan_child_colliders` in `physics_world_parts.cpp` finds that owner and the child's place in its frame, and `assemble`
builds one `StaticCompoundShape` per owner, with one entry per object; `part_of` turns the entry a query hit back into
its object. A trigger on a child keeps a sensor of its own, which a collision group keeps apart from the owner.

Changing a grouping node can change every part below it. The push checks chunk versions and follows
the changed nodes to their dependent colliders, so moving an intact body needs no new assembly.
The reverse index for sensors uses the live body's ID. When a body goes away, only its own sensors
need disconnecting.

A `joint` is a Jolt constraint that `push_joints` makes, tunes, or removes at the end of the push, once every body is
where the step will find it. It waits, with one warning, until its settings are valid and both ends have a solid body.
The world frame of the first connection is kept, so a new shape or a tuned drive never moves the pivot. The same
collision group keeps two connected bodies from colliding, until the last joint that asks for it lets go.

A static trigger is the one body whose Jolt motion type is not the row's: Jolt holds it as a kinematic sensor, added
active and without velocity, in the static object layer, so that it keeps a body that falls asleep inside it and pairs
with neither static geometry nor another static trigger. `row.motion` stays `STATIC` and every engine rule keyed on it
holds (no pull, no `interpolated_transform`, commands refused, `is_sleeping` true); `row.staticSensor` and
`state::staticSensors` record the difference, and `active_body_count()` subtracts the count from Jolt's.
`sync_jolt_motion(row)` is the only place that maps `(row.motion, row.isTrigger)` onto Jolt after creation (motion type,
sensor flag, `mCollideKinematicVsNonDynamic`, activation, zeroed velocities); `apply_motion_type` and the `SHAPE`
rebuild both end in it, so call it from any new path that changes either input. It returns false for an implicit static
body that would have to become a trigger: that body has no motion properties, and the rebuild replaces it. `validate()`
checks the mark, the count and that each static trigger is an active kinematic sensor. The price: a static trigger is
stepped like an awake body, and a body inside one keeps its body pair and its cached manifold while it sleeps
(`maxBodyPairs`, `maxContactConstraints`) and one entry of the pair table (`activePairs`, capacity `pairTableCapacity`,
the larger of `maxBodyPairs` and `maxContactEventsPerStep`). It costs no raw contact record per step: Jolt reports the
pair as persisted in every step, and the listener drops persisted contacts of sensor pairs, which nothing reads.

### The fixed step

`push_transforms` starts with the chunks whose collider, `physics_material` or `local_transform` column was stamped
since the previous push (five persistent `ecs::query` objects with a `changed` filter, one per collider kind, so a chunk
is visited once). A stamp says a chunk was written, not which row, so each row is compared with what its body was built
from, a signature of its colliders and the friction and restitution Jolt holds, and only a row that differs is rebuilt,
in the same push. The same pass moves a root body made of colliders alone with its `local_transform`. Then the push
visits the chunks whose `rigid_body`, `character_controller` or `local_transform` column was stamped, diffs each row
against the mirror kept in its record and applies only what changed: a mass or lock-flag change re-derives the Jolt mass
properties from the shape, damping, gravity factor, motion quality, sleeping and gyroscopic force follow their flags,
and a shape rebuild re-applies the same mass properties after `SetShape`. A pose that differs from the last pulled pose
is a teleport: `TELEPORT_EPSILON` (1e-4) per position component and, through `math::same_rotation`, per quaternion
component, which is a turn of 2e-4 to 4e-4 rad depending on the axis (it used to be a cosine tolerance of 1.6 degrees).
A character whose rotation alone differs is turned in place and keeps what its ground carries it with (section 7). The
chunk filter only sees a row's own columns, so `push_hierarchy_rows` visits, every push, the rows it cannot cover, which
`hierarchyRows` lists (rebuilt only when such a row comes or goes): `KINEMATIC_MOVES_WITH_TRANSFORM` rows get
`MoveKinematic` and their `interpolated_transform` written, and parented bodies and characters are composed through
their ancestors and teleported when an ancestor moved. The teleport tolerance of a parented row grows with its
coordinates, since the pull's local = parent^-1 * world round trip loses more than 1e-4 m far from the origin. An
ancestor that moves less than that tolerance in one push does not carry an awake parented body (the pull re-expresses
the body in the moved parent's frame): 16 * `FLT_EPSILON` times the largest coordinate, roughly 6 mm at 3 km.

A body that has come to rest sleeps, and Jolt wakes a sleeping body only through a contact with a body that is awake:
`SetShape`, `SetPositionAndRotation`, `SetObjectLayer`, the sensor flag and `RemoveBody` wake nobody but the body they
are called on. So every place that makes such a change (`destroy_body`, `teleport_row`, the `teleport` command, the
shape branch of `apply_rebuilds`, `apply_motion_type`) reads a `support_state` before and after it and hands both to
`note_support_change`, which notes in `supportChanges` the space the body left and the space it took (one box when they
overlap; nothing for a body that was a trigger and still is one, or that is as it was). `wake_resting_bodies` runs once
at the end of `push_transforms`, and at once for a body destroyed between two pushes. It asks the broad phase for the
moving bodies in each noted box grown by `speculativeContactDistance + penetrationSlop`, the distance at which Jolt sees
two bodies touch, keeps the DYNAMIC ones that are no trigger and whose layer collides with the noted one, leaves out the
noted body itself, sorts the list by body id so the order of Jolt's active list stays deterministic, and wakes it with
one `ActivateBodies` call. `supportChanges` and `wakeScratch` are reserved at construction for up to 1,024 entries and
keep what they grow to, so the pass allocates only when it needs more than they have held.

Bodies that are awake but calm are woken too. Jolt puts an island to sleep as a whole, so a body whose neighbour still
moves, or that rides a kinematic body without `ALLOW_SLEEPING`, can be awake with a sleep timer that ran out long ago;
without a new one (`ActivateBodies` starts it) it would fall a few millimetres and sleep in the air. For the same
reason a kinematic body is noted when it starts to move: `note_kinematic_start` sets the row's linear or angular moving
flag when a point of the body is faster than twice `pointVelocitySleepThreshold`, and notes the space it is in only when
the flag was clear, so a plate that keeps moving costs the pass nothing; `settle_ended_moves` clears the flags of a move
that ended. A DYNAMIC body's own layer, gravity factor or lock flags wake it, and a push whose `set_gravity` commands
leave a gravity other than the one before them wakes every DYNAMIC body in order of body id. Not covered: a new body (a
note per new body would wake every body that starts asleep at scene load), a change of motion type alone, a sleeping
kinematic body, a character as a support, a dynamic body shot away from under bodies that are calm, and a kinematic body
that shakes within a few centimetres and then drops.

`pull_transforms` acquires a chunk's non-const spans only when a row of it needs writing (awake, first pull, teleported,
or following its transform with a velocity that changed; the velocity of a body that became STATIC is cleared after the
passes), so chunks of sleeping bodies are left unstamped, and the pull that first sees a row asleep writes `previous =
current` so its render pose holds still; parented bodies and characters are written in a serial tail (local pose =
parent world pose inverse times body pose). `pull_transforms(system_context *)` is the scheduled form (parallel chunks).

### Jobs and memory

`core::jobs::job_system::schedule` allocates a counter per call, which would break the allocation-free step, so the
adapter uses `parallel_for_slots`: `run_parallel` dispatches `worker_count()` helper ranges that pop Jolt jobs from a
ring while range 0 (always the caller) runs `PhysicsSystem::Update`; helpers wait on a generation counter with
`std::atomic::wait`. With 0 workers every job runs inline inside `QueueJob`, and both paths are bit-identical
(`slow/test_determinism_parallel.cpp`, 0 versus 4 workers, in `conjure_physics_slow_tests`, labelled `physics;slow`).

The job pool and its ring are the adapter's own: blocks of slots with a free list. An update holds every job it builds
before the step runs until it returns, so a step that needs more slots than the pool has cannot wait for one, and a job
with open dependencies cannot run in place. The pool and the ring double instead, with a WARN that names the old and the
new size, and keep what they gained. That is an allocation inside a step, like a scratch overflow, and
`stats().jobPoolGrowths` counts it. Growth stops at `jolt_job_system::MAX_JOBS`, Jolt's `cMaxPhysicsJobs` (2,048):
`Update` copies the handle of every job it builds into a stack array of that size and a barrier holds as many, so one
job more is a fatal assert in the adapter, before Jolt writes past either.

The world keeps the jobs one update builds within half of that limit, `BUILT_JOBS_LIMIT` (1,024). They are
`collisionSteps` times eleven single jobs plus about eight for each job of a kind (`jolt_job_system::built_jobs`), and
Jolt builds as many jobs of a kind as `GetMaxConcurrency()` reports. The world stores the most jobs of a kind that fit
its collision steps (`concurrency_for`), and the adapter reports the smaller of that and the threads there are. Up to 3
collision steps that is 32, the most Jolt uses; from 4 on a step is split into fewer jobs of a kind (4 steps: 31, 8: 15,
16: 7), with a WARN when the world is built on more threads than fit. The steps stay as the game set them, and the
result is the same bit for bit. Because the limit depends on the steps alone, workers that start after the world was
built are used. A `collisionSteps` above 53 does not fit even with one job of a kind, and `maxJobs` cannot pass 2,048:
the world lowers each with a WARN.

`maxJobs` is any number from 64 on. The pool starts with that many slots, or with room for every job one update builds
on the threads the world is built on when that is more, so growing is a fallback for workers that start later and for
the jobs Jolt creates while a step runs. Those use the other half of Jolt's limit and are not bounded: collision jobs
that start again depend on the scene, and a step that needs more of them than the limit leaves is the fatal assert.

### Contacts, commands and queries

The contact listener gives each participant in `parallel_for_slots` a buffer. With N workers the caller gets one
and each helper range gets one, regardless of which thread runs it. Each holds `maxContactEventsPerStep` records.
The merge keeps that many in total. The listener skips ordinary persists for sensor pairs.
`collect_contact_events` merges the records and uses the stable `core::radix_sort_u64` twice, first by sub-shape
pair and then by body pair. It folds the records into `ENTER` / `STAY` / `EXIT` or `TRIGGER_ENTER` / `TRIGGER_EXIT`. The
span is sorted by body id pair and does not depend on which thread recorded what, its values included. The records of
one sub-shape pair in a step, which continuous collision detection and more than one collision step produce, sort as
equal, so `order_repeated_records` orders them by rank, kind and values; only a body pair with more than one record is
looked at. An event takes its point and normal from the first record in that order and its impulse from the sum of
them, and `contactCount` adds the points of every record of the step (at most 255). A pair that begins twice in one step
reports one `ENTER` with both impulses, and an `EXIT` too when the contact is over at the end of the step; a pair that
parts and touches again within one step reports only a `STAY`. A `STAY` takes its point and normal from a live
(added or persisted) record, never from a removed one. Destroying a body in contact synthesises its exits: each row
counts the pairs its body is part of, and the pairs of the destroyed bodies are ended in one pass over the table at the
start of the next step or collect. Jolt removes a contact when the last active body of the pair falls asleep, so a solid
pair reports `EXIT` at sleep and `ENTER` at wake (kept and documented); a static trigger, being an active sensor, keeps
its pairs with sleeping bodies.

When a script overrides `OnTriggerStay`, the scripting subsystem appends the pairs from `trigger_stays()`
after the ordinary contacts. This separate list comes from the pair table in body order. It includes sleeping
overlaps, skips transition steps, and has its own `maxContactEventsPerStep` limit. A visit that ends or becomes
solid gives no stay while its exit waits for room. Changing **Is Trigger** during contact reports the old kind's
exit before the new kind's enter.

The budget, `maxContactEventsPerStep`, limits what one step keeps and reports; the pair table has the larger of
`maxBodyPairs` and `maxContactEventsPerStep` entries, since Jolt holds body pairs past `maxBodyPairs`. A step that makes
more records keeps the ones that rank first, the same for any worker count: records that start or end a contact before
the ones that say it goes on, whose order changes every step. Events follow suit, `ENTER` and `EXIT` before `STAY`, and
one that finds no room is reported by a later step. After a step that lost the start or end of a contact, the table is
checked against Jolt's body pairs (`sweep_pairs`): pairs that ended get their `EXIT`, and pairs in contact without an
entry get their `ENTER` from their persisted records. The order always holds, no `STAY` or `EXIT` without the pair's
`ENTER`, but a short budget costs whole contacts: one that ends, or whose body is destroyed, before its late `ENTER` was
reported gets neither event; a pair that touches again before its late `EXIT` was sent counts as one contact; and a late
`ENTER` has impulse 0. The physics guide has the full list ([Contact
events](physics/guides/physics-world-and-queries.md#contact-events)).

Forces, impulses, velocities, teleports, wake / sleep, gravity and `character_move` are queued
(`COMMAND_QUEUE_FULL` when `maxQueuedCommands` is reached, core `INVALID_ARGUMENT` for a non-finite value or a rotation
of all zeros) and applied in the next push; a command on a pending entity is kept for one push. `queue()`
also refuses, with `WRONG_BODY_KIND`, a command the entity's kind of body cannot take.
`command_applies(kind, command_target)` in `physics_world_internal.h` is the one table: the
call asks it with `target_of_components` (the kind the components describe, which is what the row will be after
the next push: that push applies motion type and `rigid_body` changes before the commands), `apply_commands`
asks it with `target_of_row` and counts a mismatch in `droppedCommands` (a command queued for a pending entity,
or one whose target changed kind since the call). A new command or kind is one line in that table; never test
the kind in only one of the two places. Because the call reads `rigid_body` and `character_controller`, a system
that sends body commands declares both as reads (or is `EXCLUSIVE`). Queries go through the
narrow-phase query with layer mask, static, trigger, and ignore filters. Both ray queries see triangle back
faces. `raycast_all` keeps the nearest hit per part, up to the span's capacity. A ray passing through a closed
mesh counts the entry once. Rays clamp to 1e6 m. Non-finite origins or directions yield no hits.
Calling a query, `body_pose`, or `debug_draw` during `push_transforms`, `step`, or `pull_transforms` asserts
(`STEP_IN_PROGRESS`) and returns nothing. The `busy` flag covers every mutation of the row tables.

### Characters

`JPH::CharacterVirtual` with an inner kinematic body (so raycasts hit it and it shows up in contact events);
`step()` runs `ExtendedUpdate` per character in table order before the Jolt update: horizontal velocity from the
component, gravity integrated in the air, the vertical component snapped to the ground's while grounded unless
the script set an upward (jump) velocity, `CancelVelocityTowardsSteepSlopes`, stair walking and floor sticking by
`stepHeight`. The pull writes back `velocity`, `ground`, `groundNormal` and `groundEntity`. Authored field
changes rebuild the character in place with the same inner body id.

Moving ground carries a character. A step that starts `ON_GROUND` calls
`UpdateGroundVelocity` and stores the horizontal part of the ground velocity in `row.carriedVelocity`; every
step adds that vector to the velocity it gives Jolt, and `pull_characters` subtracts it again, so the component
holds the character's own velocity and nothing compounds (Jolt keeps the velocity as set, it does not derive
one from the displacement). The vector is kept while the character is `IN_AIR`, which is what makes a jump keep
the platform's speed; a step that starts `ON_STEEP_GROUND` or `NOT_SUPPORTED` clears it, because ground that does
not carry the character must not push it along a slope. `reposition_character` (both teleports: the command and
a new position written into `local_transform`, the latter also being how a parented character follows a moving
parent) clears it and sets `row.skipGroundCarry`, so the next step does not refresh it from a ground state that
still describes the old place; without that a character parented to the platform under its feet would move
twice. Keep any new way of moving a character on that function. A rotation alone written into `local_transform`
is not a move: `teleport_row` applies it with `SetRotation` and the carrying goes on (gameplay turns a character
that way in every step). The skip is horizontal only. The vertical rule of the step after a teleport still reads
the stale ground: a character teleported off a rising lift keeps the lift's vertical velocity, and one parented
to a rising platform under its feet hops. A grounded character on ground that sinks faster than 0.1 m/s passes
the rule's jump test, so `STICK_TO_FLOOR`, not the rule, takes it down. The render scale is `row.lastScale`, refreshed by the push from
the entity's world scale; the capsule is never scaled, so a scale change needs no rebuild.

Two fields of the component change this: without `rideMovingGround` the step carries nothing and takes the ground's
vertical speed as zero, and `whenLeavingAPlatform` decides what a jump or a step off the edge keeps ([Leaving a
platform](physics/guides/bodies-and-colliders.md#leaving-a-platform)). `step_characters` reads both in every step.

`moving_platform` gives the loads of a body or a character each change of its velocity ([Moving
platforms](physics/guides/bodies-and-colliders.md#moving-platforms)). The code is in `physics_world_platforms.cpp`:
`gather_riders` finds the loads before the characters move, `carry_riders` gives each its impulse after them and before
the Jolt update, and a dynamic platform takes the opposite impulse. No pose of a load is ever written.

### Collision meshes

Payload `{u32 vertexCount; u32 indexCount; u32 reserved[2]; f32 positions[][3]; (16-aligned) u32 indices[]}`;
the loader builds the `MeshShape` on the load job; convex hulls are built per (asset, version, convexRadius) in
the shape cache. The importer claims `.obj` by extension only: a glTF is a render model by extension and reaches
this importer when its `.meta` names it. It reads glTF / GLB (cgltf with the engine's memory and
VFS hooks) baking node transforms, and OBJ (quads, relative indices), welds vertices (`weld_distance`, default 1e-4 m) and emits one
primary asset; the same bytes import byte-identically. glTF input is validated before it is read
(`cgltf_validate`, external buffers against their declared length, per-primitive triangle counts) and mirrored
nodes keep their winding (importer version 2). A render model can carry collision meshes too: the engine's
`renderer_subsystem.cpp` hands the renderer's glTF importer a cooker that makes this asset from each mesh. When Jolt
would drop triangles that are too small, `prepare_triangles` builds the shape larger and scales it back.
`on_asset_reloaded` marks the bodies using the asset for a rebuild; given the published version, it leaves out those
that already use it.
Switching importers can withdraw a mesh, then publish its replacement with `LOADED`. Forward
`LOADED` for collision meshes as well as `RELOADED`, including the version, so a body created
after publication but before delivery of the event keeps its new shape.

### Settings and build options

`physics_settings::from_json` reads the snake_case keys of the project file's `physics` and the layer table from
`extensions.physics_layers`; invalid settings are logged and replaced by validated defaults at construction.
`set_gravity` changes the gravity, and the other settings hold for the life of the world; `replace_layers` swaps the
layer table between two sessions, and makes the bodies again when the new table differs in which slots are in use or
collide. `penetrationSlop` (default 0.005 m) keeps resting bodies closer to the surface: Jolt's 0.02 m leaves a resting
box 1.5 cm deep.

Jolt's feature defines travel PUBLIC on the `Jolt` target from `third_party/CMakeLists.txt`: Development gets
`JPH_DEBUG_RENDERER` and `JPH_ENABLE_ASSERTS` (Jolt's own generator expressions cover Debug and Release only),
Distribution neither; `Jolt/Core/Core.h` checks them at `RegisterTypes` through `JPH_VERSION_ID`.
`CONJURE_PHYSICS_CROSS_PLATFORM_DETERMINISTIC` (OFF) maps to Jolt's `CROSS_PLATFORM_DETERMINISTIC` and adds
`/fp:precise` or `-ffp-contract=off` to the module's own objects; CI never enables it.

### Open items

- `core::jobs`: an allocation-free fire-and-forget `schedule` (a counter owned by the caller) would let the
  adapter drop the `parallel_for_slots` helper ranges, but it would also need another way to give each contact
  listener its own slot; otherwise two threads could again write one contact buffer.
- The job adapter's test at its planned size (10,000 dependent jobs through a barrier with 0 and 4 workers) is not
  written: `test_jolt_job_system.cpp` drives the adapter on its own with a smaller graph of dependent jobs through a
  barrier with 0 and 4 workers, and covers the pool's growth, Jolt's job limit, the order of queued jobs that wrap the
  ring and the concurrency limit. The physics test target links Jolt, so the test can be written.
- The raycast batch scenario is missing from the [benchmarks](#testing).
- The pull writes `local_transform` of bodies directly; a "physics wrote this" flag on `scene::transform_state`
  would let the transform pass skip redundant dirtying.
- `physics_world::step - 600 empty steps allocate nothing` has been seen to fail once under heavy parallel load
  on the CI machine class (an allocation inside the job system's block pool under contention); it passes alone.

### Related

- C++ guide: [Physics](physics/guides/index.md)
- 🛠 Handbook: [ECS module](ecs.md), [Scene module](scene.md), [Assets module](assets.md)
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
`attach`, `detach`, `push_transforms`, `step`, `collect_contact_events` and the command queue are owner-thread
only (the thread that constructed the world; asserted, `attach` and the commands return `WRONG_THREAD`). A
body command reads the target's `rigid_body` and `character_controller` at the call, so the system that sends it
declares both as reads. `pull_transforms` with a `system_context` runs its chunk pass on the job system; the queries run from any thread
while none of `push_transforms`, `step` and `pull_transforms` is in progress (Jolt's `NarrowPhaseQuery` locks per
body; the row tables are not locked), which in the engine means outside the PHYSICS_STEP and FIXED_END phases.
Structural ECS changes on the owner thread run the physics observers, which edit the same tables, so queries from
other threads must not overlap those either. The contact listener writes only to the buffer of
`job_system::current_parallel_slot()` inside the step's `parallel_for_slots` dispatch: the caller, each worker and
each thread outside the pool that helps while waiting have separate buffers, N + 1 in all with N workers. The global
contact budget and Jolt's maximum concurrency do not change with them. Change the worker count only between steps.
<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/physics/` (`conjure_physics_tests`, headless; it links Jolt for the cases that drive the job adapter and the
contact collector directly): one `test_<header>.cpp` per public header plus topic files (`test_layers`,
`test_rigid_body`, `test_colliders`, `test_child_colliders`, `test_joints`, `test_moving_platform`,
`test_platform_baseline`, `test_object_activity`, `test_switched_off`, `test_fixed_step`, `test_component_sync`,
`test_resting_bodies`, `test_jolt_job_system`, `test_physics_stack`, `test_determinism`).
`physics_test_fixture.h` builds a registry, world, and attached physics world with small budgets and runs push / step /
pull / collect; `for_each_job_mode` runs a body with 0 and 4 workers. Spawn helpers and `trigger_tally` live in the
fixture; a helper two test files need goes there, never into both. The free-fall and `collisionSteps` tests compare
against Jolt's semi-implicit Euler closed form; the stack test allows 2 cm at the top (Jolt's solver residual); the GLB
and OBJ fixtures of `test_collision_mesh_asset.cpp` are generated in memory. `test_physics_world.cpp` holds the command
tables: every command is sent to a body of every kind, once existing (queued or `WRONG_BODY_KIND`) and once pending
(accepted, the inapplicable ones dropped and counted), `character_move` included with its own code (`NOT_A_CHARACTER`);
a new command or kind extends its `command` list and `spawn_each_kind`.

`tests/benchmarks/bench_physics.cpp` holds the timed scenes, and `bench_full_frame_10k.cpp` a whole frame with physics
(`engine.full_frame_10k_physics`):

| Rows | What they time |
|---|---|
| `physics.step_10k_active`, `_sleeping`, `_sleeping_1k_triggers`, `_calm_stacks`, `_sleep_together`, `physics.step_2k_settling` | The whole step of a large field |
| `physics.step_1k_free_awake`, `_hinges_awake`, `_free_sleeping`, `_hinges_sleeping` | 1,000 boxes with and without a hinge each |
| `physics.step_1k_platform_riders`, `_plain_platform_riders` | 1,000 loads on 100 decks that turn back in every step, with and without `moving_platform` |
| `physics.push_1k_children_resting`, `_moving` | The push alone, for 1,000 bodies with four child colliders each, at rest and moving |
| `physics.sync_10k` | The pull and the contact events of 10,000 awake boxes |

```
python tools/build.py --build-dir build/mod_physics --target conjure_physics_tests --test -R physics
```
<!-- doc-content:testing:end -->

<!-- doc-legacy-anchors:start -->
<a id="1-shape-of-the-module"></a>
<a id="10-threading-model"></a>
<a id="11-tests"></a>
<a id="12-open-items"></a>
<a id="2-jolt-stays-inside"></a>
<a id="3-bodies-follow-components"></a>
<a id="4-the-fixed-step"></a>
<a id="5-jobs-and-memory"></a>
<a id="6-contacts-commands-and-queries"></a>
<a id="7-characters"></a>
<a id="8-collision-meshes"></a>
<a id="9-settings-and-build-options"></a>
<a id="extension-points"></a>
<a id="physics-module"></a>
<!-- doc-legacy-anchors:end -->
