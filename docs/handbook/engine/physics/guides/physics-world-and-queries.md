[Engine](../../../engine.md) → [Physics](../../physics.md) → [Physics](index.md)

# The physics world and queries
<!-- doc-template:guide -->

|---|---|
| Name | The physics world and queries |
| Module | Physics |
| `#include` | `conjure/physics/contact_events.h`, `conjure/physics/physics_debug_draw.h`, `conjure/physics/physics_settings.h`, `conjure/physics/physics_world.h`, `conjure/physics/queries.h` |
| Overview | [Physics](../../physics.md) |

<!-- doc-content:purpose:start -->
How to create and step the `physics_world`, push it around with forces, impulses and teleports, read collision
events, cast rays and shapes, tune it and draw it. Headers: `conjure/physics/physics_world.h`,
`conjure/physics/physics_settings.h`, `conjure/physics/queries.h`, `conjure/physics/contact_events.h` and
`conjure/physics/physics_debug_draw.h`. Everything is in `namespace conjure::physics`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/physics/physics_world.h"

using namespace conjure;

void report_hits(const physics::physics_world &physics, ecs::entity player) {
    physics::query_filter filter = {};
    filter.ignore = player;                                        // never hit the caster
    filter.layers = physics::physics_layer_mask::all().without(3);  // skip layer 3 (debris)
    const math::ray forward = {math::vec3(0.0f, 1.0f, 0.0f), math::vec3(0.0f, 0.0f, -1.0f)};
    const std::optional<physics::raycast_hit> hit = physics.raycast(forward, 50.0f, filter);
    if (hit.has_value()) {
        CONJURE_LOG_INFO(LOG_PHYSICS, "hit {} at {} m", hit->entity, hit->distance);
    }

    for (const physics::contact_event &event : physics.contact_events()) {
        if (event.kind == physics::contact_kind::ENTER && (event.a == player || event.b == player)) {
            CONJURE_LOG_INFO(LOG_PHYSICS, "player touched something with impulse {}", event.impulse);
        }
    }
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Create the world | `physics_world(settings, jobs)` then `attach(world)`; `detach()` or destruction removes every body and the `scene::interpolated_transform` physics added |
| Inspect colliders before stepping | [`query_snapshot()`](#query-snapshots) on the attached world |
| Check a spawn point for a dynamic body | [`body_placement(target, destination)`](#placing-a-dynamic-body) with a world position or floor hit |
| Step by hand (tools, tests) | `push_transforms(dt)`, `step(dt)`, `pull_transforms()`, `collect_contact_events()` |
| Push a body | `add_force`, `add_force_at`, `add_impulse`, `add_impulse_at`, `add_torque`, `add_angular_impulse` |
| Change a body's motion whatever its mass | `add_velocity_change`, `add_acceleration`, each with an optional world point |
| Set a velocity | `set_linear_velocity`, `set_angular_velocity` |
| Move a body instantly / smoothly | `teleport(entity, pose)` / `move_kinematic(entity, pose)` (over one fixed step, after which the body stops; kinematic bodies that do not follow their transform) |
| Sleep and wake | `wake`, `sleep`, `is_sleeping` |
| Change gravity | `set_gravity(vec3)` (at most `MAX_GRAVITY_MAGNITUDE` long), `gravity()` |
| Move a character | `character_move(entity, velocity)`, `character_ground(entity)` |
| Read collisions | `contact_events()` and [trigger stays](#trigger-stays) after `collect_contact_events()` |
| Ignore contacts between two trees | [`ignore_collision(a, b, ignore)`](bodies-and-colliders.md#ignore-contacts-between-two-trees) |
| Cast a ray | `raycast(ray, maxDistance, filter)`, `raycast_all(ray, maxDistance, out, filter)` |
| Find what overlaps a volume | `overlap_sphere(center, radius, out, filter)`, `overlap_box(center, halfExtents, rotation, out, filter)` |
| Sweep a shape | `shape_cast(shape, start, direction, maxDistance, filter)` or `shape_cast_all` for a list |
| Read a body's pose, a joint's ends, or the world's bounds | `body_pose(entity)`, `joint_pose(entity)`, `bounds()` |
| Give the world another layer table between two sessions of play | `replace_layers(layers, dt)` |
| Counters | `stats()` (bodies, entities waiting for or parked without a body, dropped contacts and commands, scratch memory taken from the heap, timings), `body_count()`, `active_body_count()` |
| Draw it | `debug_draw(sink, flags)` with your `physics_debug_draw` implementation |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Creating and stepping

`physics_world(settings, jobs)` builds the Jolt system from validated `physics_settings` (call `validate()`
first; invalid settings are replaced by the defaults, keeping their layer table when it is valid, with one ERROR)
and runs Jolt's jobs on the engine `job_system` (0 workers =
everything inline, same results). `attach(ecsWorld)` installs the component observers and queues each active
entity that already carries a body component. It fails with `ALREADY_ATTACHED`, with `INVALID_STATE` when the registry
lacks the scene or physics components, and with `WRONG_THREAD` (after an assert) off the thread that built the
world. `detach()` removes the observers, destroys every body and removes the `scene::interpolated_transform`
physics added to dynamic and kinematic bodies and characters (one you added to a static body stays); call it
while the ECS world is not locked.

Each fixed step is four calls, which the four systems `register_systems` adds make for you:

| Call | What it does |
|---|---|
| `push_transforms(dt, deferred = nullptr)` | creates, rebuilds and destroys bodies from the components (collider and material edits included), re-poses teleported ones, applies the queued commands, and connects and tunes the joints |
| `step(dt)` | runs the characters, gives the loads of [moving platforms](bodies-and-colliders.md#moving-platforms) their share of the motion, then `PhysicsSystem::Update` |
| `pull_transforms(context = nullptr)` | writes poses back into `local_transform` (and `scene::interpolated_transform`), velocities and sleep state into the components; parallel over chunks when given a system context |
| `collect_contact_events()` | merges and sorts the step's contacts into `contact_events()` |

> [!WARNING]
> Every command and `attach` / `push` / `step` / `collect` belong to the thread that owns the ECS world. The
> queries run from any thread, but not while `push_transforms`, `step` or `pull_transforms` is in progress
> (`STEP_IN_PROGRESS` asserts and the query yields nothing); in the engine that means outside the `PHYSICS_STEP`
> and `FIXED_END` phases. Structural ECS changes on the owner thread (adding or removing body components or
> `scene::parent`, destroying a body entity) run the physics observers, which edit the same tables, so queries
> from other threads must not overlap them either.

### Query Snapshots

Use `physics_world::query_snapshot()` when a tool needs current colliders before the first simulation
push. Call it on the owner thread between steps. A call from another thread returns `WRONG_THREAD`.
A detached world returns `NOT_ATTACHED`. A busy simulation or locked ECS returns `STEP_IN_PROGRESS`.

The result owns a separate, read-only physics world. It gathers active bodies and their joined
parts with the same creation code as the first push, using collision meshes available now.
A body waiting for a collision mesh to load is left out.
It installs no simulation observers, runs no queued simulation commands, and discards interpolation
writes. `is_attached()` is false on this world. A query can hit a pending crate while the simulation
still has no body for it. Invalid collider warnings wait for simulation body creation, so repeated
snapshots do not repeat those warnings.

Construction allocates a second world and visits the scene's physics entities, even for a single
ray. Reuse it for several reads. Discard it after an edit or a change to collision assets and
before shutting down the job system. It never tracks subsequent changes on its own.

To use different collision layers for these reads, pass a `physics_layer_table` to `query_snapshot`. It
affects both the bodies built and the queries against them. The simulation retains its own table.

The editor caches one snapshot in Edit. Each request reads the current project file for
[collision layers](../../../../api/project-settings.md#collision-layers), so an Edit query sees a saved change
straight away. The simulation picks it up at the next Play. If the
read or parse fails, the query fails too. A different layer table, scene edit, structure change, or collision
mesh event causes a rebuild on demand. Use the borrowed pointer from `editor_context::query_physics()` only
until the next request, edit, or frame, whichever comes first. In Play and Pause the editor queries the
simulation, including any delay until the next push. See
[the protocol examples](../../../editor/editor/guides/ai-protocol.md#check-colliders-before-play).

### Placing a Dynamic Body

Use `physics_world::body_placement(target, destination)` to check a spawn point without moving or
waking the body. Pass a world position to test that exact spot, even in mid-air. Pass a floor
`raycast_hit` to keep the hit's X and Z and solve for Y. The result is an optional world position
for the body's origin, which can differ from the centre of mass.

The query uses the installed shape in its current rotation, including joined child colliders.
It ignores the body itself and triggers, and respects the body's collision mask. For a floor hit,
it raises or lowers the origin until the lowest point relative to the floor plane has 2 mm of
vertical clearance. A 4 mm downward sweep must meet the same body and collider part first.
This catches a ledge under a car's centre that ends before its wheels. An unavailable body, a
non-dynamic body, a trigger, an obstruction, or missing floor support gives `std::nullopt`.

## Commands

Forces, impulses, velocities, teleports, `move_kinematic`, `wake`, `sleep`, `set_gravity` and `character_move`
are queued and applied in the next `push_transforms`; a command on an entity whose body is still pending is
kept for one push. `teleport` on a dynamic body also resets its interpolation so rendering does not blend across
the jump.

A command is refused at the call, and never queued, for the first of these that holds:

| Error | When |
|---|---|
| `WRONG_THREAD` (after an assert) | the call is not on the thread that built the world |
| `INVALID_ARGUMENT` (a core error) | a vector or rotation holds a NaN or an infinity, the rotation of a `teleport` or `move_kinematic` is all zeros, or `set_gravity`'s vector is longer than `MAX_GRAVITY_MAGNITUDE` |
| `NO_BODY` | the entity has no body and none is pending (`character_move` reports `NOT_A_CHARACTER`) |
| `WRONG_BODY_KIND` | the entity has a body, but not of a kind the command acts on (`character_move` reports `NOT_A_CHARACTER`) |
| `COMMAND_QUEUE_FULL` | `physics_settings::maxQueuedCommands` commands are already queued |

Which kind of body takes which command:

| Command | Static (also colliders without a `rigid_body`) | Kinematic | Kinematic with `KINEMATIC_MOVES_WITH_TRANSFORM` | Dynamic | Character |
|---|---|---|---|---|---|
| `add_force`, `add_force_at`, `add_impulse`, `add_impulse_at`, `add_velocity_change`, `add_acceleration`, `add_torque`, `add_angular_impulse` | refused | refused | refused | yes | refused |
| `set_linear_velocity`, `set_angular_velocity` | refused | yes | yes, for one step | yes | refused |
| `move_kinematic` | refused | yes | refused | refused | refused |
| `teleport` | yes | yes | yes | yes | yes |
| `wake`, `sleep` | succeeds, does nothing | yes | yes | yes | succeeds, does nothing |
| `character_move` | `NOT_A_CHARACTER` | `NOT_A_CHARACTER` | `NOT_A_CHARACTER` | `NOT_A_CHARACTER` | yes |

A kinematic body that follows its transform is moved back to its `local_transform` by every push, so a velocity
set on it lasts one step; move it by writing `local_transform`. A `move_kinematic` lasts one step as well: the push
after the move's step zeroes the velocity the move gave the body, unless a velocity was set since
([Motion types and kinematics](bodies-and-colliders.md#motion-types-and-kinematics)).

`add_velocity_change` (m/s) and `add_acceleration` (m/s^2, over one fixed step) act the same on a light and a heavy
body. The push turns them into an impulse or a force with the mass the body has then, after it created new bodies and
applied collider edits, so they also work for a body whose collider supplies the mass and in the frame that creates it.
At a world point they can turn the body as well. A result that is not finite is dropped and counted in
`physics_stats::droppedCommands`.

The kind is read from the entity's components at the call (`character_controller`, else `rigid_body::motionType`
and its flags, else colliders alone), not from the body the last push left. The next push applies those
components before the commands, so you can set `motionType = DYNAMIC` and call `add_impulse` in the same frame.
The call therefore reads the target's `rigid_body` and `character_controller`: a system that sends body commands
declares both as reads (or is `EXCLUSIVE`), so the scheduler keeps it apart from a system that writes them.

> [!NOTE]
> A native command can reach a pending prefab child before the scene marks it inactive under a disabled
> parent. The C# bindings already check its parents. An entity whose body is still pending
> (its components were added since the last push, or its colliders or
> collision assets are not there yet) has no kind to refuse by, so every command on it is accepted. The push
> that creates the body applies the command, or drops it and counts it in `physics_stats::droppedCommands` when
> the new body cannot take it. The same late, counted drop meets a command whose entity changed kind between
> the call and the push. A command whose entity still has no body at the second push after the call is dropped
> and counted too.

## Contact events

`collect_contact_events()` folds the step's raw contacts into one `contact_event` per body pair, sorted by body pair, so
the order is the same whatever the worker count: `a` and `b` (the entities whose bodies touch; for a
[collider on a child](bodies-and-colliders.md#colliders-on-child-objects) the parent), `point` and `normal` (world
space, from `a` towards `b`, zero on exits), `impulse` (estimated on `ENTER` when `estimateContactImpulses` is on),
`kind` (`ENTER`, `STAY`, `EXIT`, `TRIGGER_ENTER`, `TRIGGER_EXIT`), `contactCount` (the points of every contact record of
the step, at most 255), `layerA`, `layerB`. The span lives until the next `push_transforms`; destroying a body in contact
synthesises its exits. The engine feeds this span to scripts one fixed step later (`OnCollisionEnter` and friends).

Several collision steps, or continuous collision detection, can give one pair more than one contact record in a step.
The events are still the same on every run and for any worker count, point, normal and impulse included: the records
are put in a fixed order, an event takes its point and normal from the first and its impulse from the sum of them. A
contact that starts and ends within one fixed step, which more than one collision step makes possible, reports its
`ENTER` and its `EXIT` in that step when there is room for the two. A pair that begins twice in one step (a ball that
bounces within it) reports one `ENTER` with both impulses added up, and a pair that parts and touches again within one
step reports only a `STAY`.

> [!WARNING]
> An `EXIT` or `TRIGGER_EXIT` synthesised because an entity was destroyed still names that entity, which is no
> longer alive: check `world::is_alive` before touching `a` or `b`. The id keeps its generation, so it never
> matches an entity that later reuses the slot, and no later event references it. Consumers keyed on entities (a
> trigger zone counting its occupants) use it to clean up.

> [!NOTE]
> Sleep ends a solid contact, but not a visit to a static trigger. A pair of solid bodies is reported only while
> one of the two is awake: when a box resting on static ground falls asleep the pair reports `EXIT`, and `ENTER`
> again when the box wakes, although the two never parted. Clear `ALLOW_SLEEPING` on a body whose contacts must
> stay reported. A static trigger goes on holding a body that falls asleep inside it and reports
> `TRIGGER_EXIT` only when the body leaves; kinematic and dynamic triggers are described under
> [Triggers](bodies-and-colliders.md#triggers).

### When a step has more contacts than its budget

`maxContactEventsPerStep` limits what one step keeps and reports. A step with more contact records keeps the ones that
rank first, the same for any worker count: records that start or end a contact rank before the ones that say it goes on,
whose order changes every step, so `STAY` events go first. When the event buffer is full, `STAY` events give way to
`ENTER` and `EXIT`, and an `ENTER` or `EXIT` that still finds no room is reported by a later step. After a step that
lost the start or end of a contact, the table of pairs in contact is checked against Jolt's body pairs: the pairs that
ended get their `EXIT`, and pairs in contact without an entry get their `ENTER`.

What always holds is the order within a pair: no `STAY` or `EXIT` comes without the pair's `ENTER` before it, and an
`ENTER` that was reported gets its `EXIT`. What a short budget can cost is whole contacts:

- A contact that ends before its late `ENTER` was reported gets neither event, and so does one whose body is destroyed
  first.
- A pair that parts and touches again before its late `EXIT` was reported counts as one contact: neither that `EXIT` nor
  the second `ENTER` is sent.
- A late `ENTER` has impulse 0, because only the record of the step a contact starts in carries the estimate. When
  another part of the same body touches in the step that reports it, the event has that part's impulse, point and
  normal.
- With more than one collision step, a fast body's contact that only continuous collision detection found can get an
  `EXIT` and a new `ENTER` on the step that checks the table, or later.
- A new contact's `ENTER` is served before the `EXIT` the check owes an older pair, so under a lasting overload exits
  wait until new contacts slow down.

`droppedContactEvents` counts what the budget keeps out: records, `STAY` events, and a late `ENTER` or `EXIT` once for
each step it waits (a trigger pair that a full pair table keeps out, once). The table of pairs in contact has the larger
of `maxBodyPairs` and `maxContactEventsPerStep` entries. When more pairs touch at once than it has entries, further
pairs are reported once a contact has ended, and a WARN names `maxBodyPairs`. When Jolt's own caches overflow
(`maxBodyPairs`, `maxContactConstraints`), Jolt reports no contact for the pairs it could not store, and neither does
the world.

### Trigger Stays

Read `trigger_stays()` on the owner thread after collection. A charging pad needs to know who is
still inside, even if a body falls asleep there. The world sorts the active trigger pairs by body
pair key and skips pairs with a transition in this step. Each result is a pair of entities.
The view expires on the next call or push.

This list has its own `maxContactEventsPerStep` allowance. Stays use no slots in the transition buffer.
`droppedContactEvents` grows by the number of excess stays once per step, even if you read the list twice.
The warning is rate limited. The scripting subsystem requests this list only if a loaded class
overrides `OnTriggerStay`. It appends these pairs after the contact events for delivery before
the next script fixed update.

## Queries

> [!WARNING]
> Rays, shape casts, and overlaps stop hitting a wall as soon as you
> [switch it off](bodies-and-colliders.md#switching-an-object-off-and-on).
> After you enable it, the next `push_transforms` puts it back at its current pose.

In an attached world you can open a gate and cast straight away.

```cpp
#include "conjure/physics/physics_world.h"
#include "conjure/scene/scene.h"

using namespace conjure;

core::result<bool> path_clear_after_opening(
  scene::scene &level,
  physics::physics_world &simulation,
  ecs::entity gate,
  const math::ray &path,
  f32 distance
) {
    CONJURE_TRY(level.set_enabled(gate, false));
    return !simulation.raycast(path, distance).has_value();
}
```

A `query_filter` has `layers` (a `physics_layer_mask`, default all), `includeTriggers` (off), `includeStatic` (on)
and `ignore` (one entity, usually the caster). Ignoring a body leaves out all of it, with the solid
colliders of its children that joined it; a trigger on a child is a body of its own. Ignoring a child leaves out only
that child's colliders. Contact exclusions set by `ignore_collision` leave queries unchanged.

A child's last solid collider disappears from queries as soon as it is removed, before the next push or
step rebuilds the remaining shape. Box overlaps and shape casts accept rounded rotations, but a
non-finite quaternion or a squared length of `1e-12` or less gives no hits.

| Query | Result |
|---|---|
| `raycast(ray, maxDistance, filter)` | the closest `raycast_hit {entity, point, normal, distance, fraction, layer, isTrigger, part}` |
| `raycast_all(ray, maxDistance, out, filter)` | nearest hit per part, in distance order, up to `out.size()`, returning the number written |
| `overlap_sphere(center, radius, out, filter, parts)` / `overlap_box(center, halfExtents, rotation, out, filter, parts)` | the entities whose bodies overlap, one per body, at most `out.size()` |
| `shape_cast(shape, start, direction, maxDistance, filter)` | the closest `shape_cast_hit {entity, point, normal, distance, fraction, penetrationDepth, layer, isTrigger, part}`; `shape` is a `sphere_shape_desc`, `box_shape_desc`, or `capsule_shape_desc` |
| `shape_cast_all(shape, start, direction, maxDistance, out, filter)` | nearest hit per part, up to `out.size()`, returning the number written |

Both ray queries hit triangles from either side. Shoot through a closed mesh and the list reports the entry
only. Start inside it and the exit can be the first hit. Two children on one body can each produce a hit,
but several colliders on one part share a slot. A full span holds the nearest hits and may omit more distant ones.

For a sweep, the world normalises the direction and takes the distance in metres. The list orders hits by increasing
distance, then decreasing penetration depth, full entity and part handles, and contact geometry. A short span keeps the
first hits in that order. The
[script calls](../../../../api/csharp/Conjure/Physics.md#find-several-hits-in-one-sweep) can report
more hits than fit because the binding supplies its own buffer.

If the list contains a hit at fraction zero, a second pass refines the depths and normals at the
start. A touching hit survives with zero depth if the second pass cannot measure it. The closest
cast keeps its original single pass. A sweep away from a surface can miss an initial overlap.
Use an overlap query to test the starting pose.

`entity` is the body that was hit and `part` the entity whose collider was hit: the same one, or a
[child whose colliders joined the body](bodies-and-colliders.md#colliders-on-child-objects). An overlap writes a part
for each body into `parts` when you pass that span, the body's own collider before those of its children.

Queries never allocate: you pass the span they fill. A ray or sweep is at most 1e6 m long (`maxDistance` is clamped, so
an infinite one means unlimited), and one of zero or less hits nothing. The length of `direction` does not matter. A
ray or sweep whose origin or direction is not finite hits nothing, and neither does a sweep or box whose rotation is
not finite or all zeros.

## Settings

`physics_settings` takes the `physics` section of the project file (snake_case keys through `from_json(physicsSection,
layersSection)`): `gravity`, the Jolt sizes (`maxBodies`, `maxBodyPairs`, `maxContactConstraints`,
`tempAllocatorBytes`, `maxJobs`, `maxBarriers`), `collisionSteps`, the budgets (`maxContactEventsPerStep`,
`maxQueuedCommands`, `maxCharacters`), `deterministic`, sleeping (`allowSleeping`, `timeBeforeSleepSeconds`,
`pointVelocitySleepThreshold`), solver iterations (`numVelocitySteps`, `numPositionSteps`),
`speculativeContactDistance`, `penetrationSlop`, `estimateContactImpulses` and the `layers` table. `validate()`
names the offending field (`INVALID_SETTINGS`).

`maxContactEventsPerStep` limits what one step keeps and reports
([above](#when-a-step-has-more-contacts-than-its-budget)): what it keeps out is counted in `droppedContactEvents`, with
a rate-limited WARN that suggests raising the limit. `droppedContactEvents` also counts records dropped because their
participant slot has no buffer, a sizing error of the collector that raising the limit does not help: it asserts in
Debug and Development and logs a rate-limited ERROR naming the slot. The step keeps one buffer per thread that can run
its work, `worker_count() + 1` of them (the calling thread and one per helper, a waiting thread outside the pool
included), and each reserves room for the whole limit, so the reserved memory grows with the worker count while the
limit does not. A step adds the buffers for workers added since the last one, and the buffers are never released while
the world lives.

`maxBodyPairs` sizes Jolt's body pair cache and, with `maxContactEventsPerStep`, the table of pairs in contact, which
has the larger of the two. It does not bound the pairs Jolt holds: Jolt keeps its body pairs in one store with its
contact manifolds, and holds pairs past `maxBodyPairs` while that store lasts.

`tempAllocatorBytes` is the block a step takes its scratch memory from, as a stack. What a step needs is not known from
the setting alone: the contact constraint buffer by itself is `maxContactConstraints` x 864 bytes, 13.5 MiB at the
default 16384, and the rest grows with the bodies that are awake. A step that does not fit the block takes the rest from
the heap: `stats().tempAllocatorOverflows` counts those requests, and a WARN names the block size and the most scratch
memory in use so far (the first eight steps that overflow, then every 1024th). Raise the setting past that figure. A
step that fits allocates nothing.

`maxJobs` is the first size of the pool of Jolt jobs, any number from 64 on. The world uses at most 2,048, Jolt's own
limit, and lowers a larger value with a WARN. The pool starts larger when one update on the threads the world is built
on builds more jobs than that. A step that still needs more doubles the pool inside the step: `stats().jobPoolGrowths`
counts those growths, beside `tempAllocatorOverflows`, and a WARN names the old and the new size. Raise `maxJobs` when
it counts.

`collisionSteps` from 4 on splits each step into fewer jobs of a kind on a machine with many threads, so that the jobs
one update builds stay within half of Jolt's limit: at most 31 at 4 steps, 15 at 8 and 7 at 16, where up to 3 steps Jolt
builds one for each thread, up to 32. The steps stay as set and so does the result, but fewer threads share the work of
each step, and a world built on more threads than fit says so with a WARN. Above 53 steps the world uses 53, with a
WARN.

### The gravity bound

[`MAX_GRAVITY_MAGNITUDE`](../physics-settings.md#variable-MAX_GRAVITY_MAGNITUDE)
(`conjure/physics/physics_settings.h`) is 1000 m/s², about 100 g: far above what a game
needs and far below the magnitudes that abort Jolt's solver, whose `SetGravity` takes any finite vector. It is the
one bound for both routes to the gravity:

- `physics_settings::validate()` rejects a `gravity` longer than it (including `physics.gravity` in the project file),
  with an `INVALID_SETTINGS` message that names the field and the bound.
- `physics_world::set_gravity()` refuses a longer vector with `INVALID_ARGUMENT` at the call, on the owner thread,
  and the gravity in effect stays. C# `Physics.Gravity` turns that refusal into an `ArgumentException`.

Both read the constant, so a change to the bound changes them together.

## Debug drawing

Implement `physics_debug_draw` (`line(from, to, rgba)`, `triangle(a, b, c, rgba)` and optionally `text(position, text,
rgba, height)`) and call `physics_world::debug_draw(sink, flags)` with `physics_debug_draw_flags` (`SHAPES`,
`WIREFRAME`, `BOUNDING_BOXES`, `CENTER_OF_MASS`, `VELOCITIES`, `SLEEP_STATE`, `CHARACTERS`, `CONTACTS`). Nothing is
drawn while a step is in progress. The renderer's `debug_draw_buffer` is the natural sink in the engine.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `physics_world(const physics_settings &, core::jobs::job_system &)` | construction (never fails) |
| `result<void> attach(ecs::world &)`, `void detach()`, `bool is_attached() const` | ECS binding; `detach` also removes the `interpolated_transform` physics added |
| `result<unique_ptr<const physics_world>> query_snapshot() const`, `query_snapshot(const physics_layer_table &) const` | read colliders without stepping |
| `void push_transforms(f32 dt, ecs::command_buffer *deferred = nullptr)`, `void step(f32 dt)`, `void pull_transforms(ecs::system_context * = nullptr)`, `void collect_contact_events()` | the fixed step |
| `span<const contact_event> contact_events() const` | last step's contacts |
| `span<const pair<entity, entity>> trigger_stays()` | continuing trigger visits |
| `bool ignore_collision(entity a, entity b, bool ignore = true)` | change the contact rule for two trees |
| `bool has_body(entity) const` | the body exists (false while it is pending) |
| `result<void> add_force(entity, const vec3 &)`, `add_force_at(entity, const vec3 &force, const vec3 &point)`, `add_impulse(...)`, `add_impulse_at(...)`, `add_torque(...)`, `add_angular_impulse(...)` | queued forces (dynamic bodies) |
| `result<void> add_velocity_change(entity, const vec3 &, optional<vec3> point = {})`, `add_acceleration(...)` | queued changes of motion, scaled by the mass at the push (dynamic bodies) |
| `result<void> set_linear_velocity(entity, const vec3 &)`, `set_angular_velocity(entity, const vec3 &)` | queued velocities (dynamic and kinematic bodies) |
| `result<void> teleport(entity, const math::transform &)`, `move_kinematic(entity, const math::transform &)` | poses (`teleport`: every kind; `move_kinematic`: kinematic bodies that do not follow their transform) |
| `result<void> set_gravity(const vec3 &)`, `vec3 gravity() const` | gravity; `INVALID_ARGUMENT` beyond `MAX_GRAVITY_MAGNITUDE` |
| `result<void> wake(entity)`, `sleep(entity)`, `bool is_sleeping(entity) const` | `wake` and `sleep` do nothing on static bodies and characters. `is_sleeping` is true for a static body and false for any object switched off directly or through an ancestor. |
| `result<void> character_move(entity, const vec3 &velocity)`, `optional<ground_state> character_ground(entity) const` | characters; the velocity is the character's own, [moving ground carries it](bodies-and-colliders.md#the-character-controller) |
| `optional<raycast_hit> raycast(const ray &, f32 maxDistance, const query_filter & = {}) const` | rays |
| `u32 raycast_all(const ray &, f32, span<raycast_hit> out, const query_filter & = {}) const` | the nearest hits |
| `u32 overlap_sphere(const vec3 &, f32, span<entity> out, const query_filter & = {}, span<entity> parts = {}) const`, `u32 overlap_box(const vec3 &, const vec3 &, const quat &, span<entity> out, const query_filter & = {}, span<entity> parts = {}) const` | overlaps |
| `optional<shape_cast_hit> shape_cast(const cast_shape_desc &, const math::transform &start, const vec3 &direction, f32 maxDistance, const query_filter & = {}) const` | closest sweep hit |
| `u32 shape_cast_all(const cast_shape_desc &, const math::transform &, const vec3 &, f32, span<shape_cast_hit> out, const query_filter & = {}) const` | ordered sweep hits |
| `void on_asset_reloaded(assets::asset_id, optional<u32> version = {})`, `void collect_shapes()` | asset lifetime |
| `result<void> replace_layers(const physics_layer_table &, f32 dt)` | another layer table between two sessions of play: one that differs in which slots are in use or collide rebuilds the bodies and drops queued commands and old contacts |
| `bool first_dropped_request(entity, switched_off_part)` | for a caller that drops requests about a switched-off body, character, or entity: true once, when the log should say so |
| `const physics_settings &settings() const`, `const physics_layer_table &layers() const`, `physics_stats stats() const`, `u32 body_count() const`, `u32 active_body_count() const` | introspection; `active_body_count()` and `physics_stats::activeBodies` count the awake dynamic and kinematic bodies (characters' inner bodies among them), no static body and so no static trigger |
| `optional<vec3> body_placement(entity, const variant<vec3, raycast_hit> &) const` | clear world position for a dynamic body's origin |
| `optional<math::transform> body_pose(entity) const`, `optional<joint_placement> joint_pose(entity) const`, `math::aabb bounds() const` | poses, joint ends, and bounds |
| `void debug_draw(physics_debug_draw &, physics_debug_draw_flags) const` | drawing |
| `result<void> validate() const` | invariants (tests) |
| `result<void> physics_settings::validate() const`, `static result<physics_settings> physics_settings::from_json(const json::value &physics, const json::value &layers)` | settings |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Bodies, colliders and characters](bodies-and-colliders.md), [Jobs and threading](../../core/guides/jobs.md)
- 🛠 Handbook: [Physics module](../../physics.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
