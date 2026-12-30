[Engine](../../../engine.md) → [Physics](../../physics.md) → [Physics](index.md)

# Bodies, colliders and characters
<!-- doc-template:guide -->

|---|---|
| Name | Bodies, colliders and characters |
| Module | Physics |
| `#include` | `conjure/physics/character_controller.h`, `conjure/physics/collision_mesh_asset.h`, `conjure/physics/components.h`, `conjure/physics/physics_layers.h`, `conjure/physics/register.h` |
| Overview | [Physics](../../physics.md) |

<!-- doc-content:purpose:start -->
How to make an entity a physical body, which shapes it can have, how joints connect bodies and platforms carry
them, how layers decide what collides, how the character controller moves, and how collision meshes come from files.
Headers:
`conjure/physics/components.h`, `conjure/physics/character_controller.h`, `conjure/physics/physics_layers.h`,
`conjure/physics/collision_mesh_asset.h` and `conjure/physics/register.h`. Everything is in `namespace
conjure::physics`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/physics/components.h"

using namespace conjure;

core::result<void> make_ball(ecs::world &world, ecs::entity ball, u8 ballLayer) {
    physics::rigid_body body = {};
    body.mass = 0.5f;                                    // kg; 0 would derive it from the shape
    body.layer = ballLayer;
    body.flags = physics::rigid_body_flags::ALLOW_SLEEPING | physics::rigid_body_flags::CONTINUOUS_COLLISION;
    CONJURE_TRY(world.add<physics::rigid_body>(ball, body));

    physics::sphere_collider shape = {};
    shape.radius = 0.25f;
    CONJURE_TRY(world.add<physics::sphere_collider>(ball, shape));

    physics::physics_material rubber = {};
    rubber.restitution = 0.8f;
    CONJURE_TRY(world.add<physics::physics_material>(ball, rubber));
    return {};
}
```

If the entity and its ancestors are enabled, the body appears at the next `push_transforms`. Physics writes
`linearVelocity`, `angularVelocity`, and `isSleeping` back to the active body's `rigid_body` component. The next push
picks up changes to mass, damping, flags, layer, and motion type. It also picks up collider and material edits.
Only the edited body's shape or surface properties need updating. A body made of colliders alone follows its
`local_transform`. The velocity fields read zero while the body
is `STATIC`, and the velocity of its last move while it is kinematic and follows its transform. So a velocity written in
the same write as a change from `STATIC` arrives with it, a body released with nothing else written starts at rest, and
a velocity written to a `STATIC` body is dropped. A carried body that is let go (made `DYNAMIC`) keeps the velocity of
its last move, as a thrown thing does, unless you write another with the change. A carried body shows no velocity from
the step after a `teleport`, so let go then, it starts at rest where it was put and falls from there as usual.

Dynamic and kinematic bodies and characters get a `scene::interpolated_transform`, which the renderer blends between the
last two fixed steps. Physics adds it (starting at the pose the entity has when its body component arrives), keeps it
current and removes it again; a static body never has one, and a body that falls asleep holds still in it. An entity
whose components make no body (below), or that waits for an asset or for room under the body limit, loses it until it
has a body, so it is drawn where it is. A script's `Transform.Interpolated` gives the pose that is drawn: the blend for
an entity with the component and for what hangs on it, and the world transform for every other entity, one with a static
`rigid_body` or with colliders alone included.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Register the physics components once | `register_components(registry)` (after `scene::register_components`) |
| A falling box | `rigid_body` (default `DYNAMIC`) + `box_collider` on an entity with a `scene::local_transform` |
| A floor or wall | a collider without a `rigid_body` (static), or `rigid_body` with `motion_type::STATIC` |
| A moving platform you drive | `rigid_body` with `motion_type::KINEMATIC` and `KINEMATIC_MOVES_WITH_TRANSFORM`, then edit `local_transform` |
| Loose objects that start, turn, and stop with that platform | `moving_platform` on it |
| A platform that bodies can jump up through | any collider with `oneWay` set to its solid side |
| A door, a drawer, a rope, or two bodies held together | `joint` on one of the two bodies |
| One body made of several objects | a `rigid_body` on the parent, colliders on the children |
| A sensor volume | any collider with `isTrigger = true` |
| Friction and bounce | `physics_material {friction, restitution}` on the entity |
| A convex hull or a triangle mesh from a file | `convex_collider` / `mesh_collider` with an `asset_ref<collision_mesh_asset>` |
| A walking player | `character_controller` (capsule) and `physics_world::character_move(entity, velocity)` each step |
| Name the layers and who collides with whom | `physics_layer_table` from the project file's `extensions.physics_layers` |
| Add the four physics systems to the scheduler | `register_systems(scheduler, world)` |
| Register the collision mesh asset type and importer | `register_asset_types(types, importers)` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The components

All components are plain reflected structs registered under `"conjure.physics.<struct name>"` (so
`physics_material` is `conjure.physics.physics_material`); the C# mirrors share their layout.

> [!NOTE]
> `physics_material` was registered as `conjure.physics.material` before. A scene saved with that key keeps the
> old entry in `unresolved_components` when it loads (saved back untouched, but no longer a material on the
> body); add the material again to restore it.

| Component | Fields | Notes |
|---|---|---|
| `rigid_body` | `motionType`, `layer`, `flags`, `mass`, `linearDamping`, `angularDamping`, `gravityFactor`, `maxLinearVelocity`, `linearVelocity`, `angularVelocity`, `isSleeping` | 52 bytes; mass 0 derives from the shape volume (a shape without volume, a mesh, gets 1 kg) |
| `box_collider` | `halfExtents`, `offset`, `rotation`, `isTrigger` | entity space |
| `sphere_collider` | `radius`, `offset`, `isTrigger` | |
| `capsule_collider` | `radius`, `halfHeight`, `offset`, `rotation`, `isTrigger` | along the entity's Y axis; total height `2 * (halfHeight + radius)` |
| `convex_collider` | `mesh` (`asset_ref<collision_mesh_asset>`), `offset`, `rotation`, `convexRadius`, `isTrigger` | the hull of the asset's points |
| `mesh_collider` | `mesh`, `isTrigger` | the asset's triangles; `STATIC` and `KINEMATIC` bodies only |
| `physics_material` | `friction` (0.5), `restitution` (0) | combined as `sqrt(f1 * f2)` and `max(r1, r2)` |
| `character_controller` | see [below](#the-character-controller) | |
| `joint` | see [below](#joints) | one per entity |
| `moving_platform` | none | see [below](#moving-platforms) |

An entity may carry several colliders; they become one compound shape scaled by the entity's world scale. The colliders
of its children can be part of that body too ([below](#colliders-on-child-objects)).
`rigid_body_flags`: `CONTINUOUS_COLLISION`, `KINEMATIC_MOVES_WITH_TRANSFORM`, `ALLOW_SLEEPING` (default),
`START_ASLEEP`, `LOCK_ROTATION`, `LOCK_ROTATION_X/Y/Z`, `LOCK_TRANSLATION_X/Y/Z`, `USE_GYROSCOPIC_FORCE`.

> [!WARNING]
> A `rigid_body` without any collider, its own or a [child's](#colliders-on-child-objects), makes no body, and neither
> do colliders none of which makes a shape: a `mesh_collider` on a `DYNAMIC` body is ignored with
> `UNSUPPORTED_SHAPE_FOR_MOTION` (use a convex hull), and a convex or mesh collider without an asset builds nothing.
> Such an entity is parked: the reason is logged once, not every fixed step, and it is tried again when a body component
> is added or removed, a collider field or the motion type changes, or an asset its colliders name reloads
> (`physics_stats::bodiesWithoutShape` counts it). A live body whose colliders stop making a shape (the asset of its
> convex or mesh collider cleared, or a `mesh_collider` left alone on a body turned `DYNAMIC`) is destroyed and parked
> the same way; a shape Jolt refuses keeps the old one, with a WARN, when no other collider of the entity builds. A
> `rigid_body` next to a `character_controller` logs `CONFLICTING_BODY_COMPONENTS` and the character wins.

A rotation need not have length 1: physics uses the nearest unit rotation of what you wrote, and the component keeps
your numbers until the simulation turns the body. A rotation that is all zeros or not finite has no direction and is
ignored, with one `INVALID_ROTATION` warning: such a collider is left out of its body, and an entity placed by such a
`local_transform` (its own or a parent's) gets no body, or keeps the one it has where the simulation has it, until the
rotation is repaired.

Bodies follow the scene hierarchy: a body under a moving parent is re-posed when the parent moves, and the pull
writes the body's pose back as a local transform relative to its parent.

A body that rests long enough falls asleep. Contact with an awake body wakes it. If a ball knocks the
bottom crate out of a stack, the crates above it wake and fall as the last contact breaks. Two crates
that go to sleep together stay asleep. If a support stops moving before the last contact breaks,
call `physics_world::wake(entity)` on the load to make sure it falls.

The push also wakes bodies. Moving, resizing, or removing a floor drops what rested on it. So does
making it a trigger, changing its layer, or starting a kinematic plate or lift. A body given another layer, gravity
factor or other lock flags wakes, and so does every dynamic body when the gravity changes. A crate does not wake when a
static body, or one that starts asleep, is created where it sleeps, or when the body under it changes only its motion
type; there `physics_world::wake(entity)` does it.

### Colliders on child objects

Solid colliders on an entity without a `rigid_body` or `character_controller` of its own join the body of the nearest
parent with a `rigid_body`, also through parents that only group. Move, turn, or scale the child and its part of the
body follows. The parent supplies the mass, the layer, and the surface: a different `physics_material` on the child is
not used, with a warning. Without such a parent, or under a character, the child's colliders make a static body of
their own.

- For a body of its own, give the child its own `rigid_body`, and connect the two with a [joint](#joints) if they
  belong together.
- Trigger colliders on a child stay a sensor of their own. It moves with the child and never reports the body it hangs
  on. A child with both kinds does both.
- Under a parent whose own colliders are all triggers, solid children stay separate bodies, with a `TRIGGER_PARENT`
  warning.
- A `mesh_collider` on a child is left out while the parent is `DYNAMIC`, as on the parent itself.

A query names the parent as `entity` and the child whose collider was hit as `part`; a contact event names the parent.

With an unsupported shear, the part keeps its transformed position but loses the scale. For rounded
rotations such as `[0, 0, 0.707, 0.707]`, the simulation and the Physics overlay use the same turn
and an unchanged pull preserves the stored value.

## Switching an object off and on

Call `set_enabled(wall, false)` on the scene to switch off a wall. You can also switch off a group by
passing its parent. The scene switch removes the affected bodies immediately. This also works for
colliders without a `rigid_body` and for characters. Active contacts end with `EXIT` or `TRIGGER_EXIT`. Switch
off a solid floor and a sleeping crate on it wakes and falls.

To bring a body back, enable the object and every ancestor. The next
[physics push](physics-world-and-queries.md#creating-and-stepping) uses the current transform and
colliders. A moving body resumes with its stored velocity. You can edit that velocity while the object is off.
If physics suspended a live body with `START_ASLEEP`, it resumes awake if it was awake or you changed
its velocity while off. A body that starts disabled has no saved wake state. Replacing the `rigid_body`
gives the new component its own starting velocity and sleep state.

A [one-step move](#motion-types-and-kinematics) still ends across a switch. Changing just the linear velocity
keeps the new speed and lets the turn end, and vice versa. A platform released to dynamic motion keeps the
move's velocity.

> [!WARNING]
> Switch an object off after a step but before the pull and the step's contacts still count. The pull leaves the
> object's stored pose and velocity alone. Even if you enable it again before the next push, it resumes from
> those stored values.

A single component can be off too (`ecs::world::set_component_enabled`), and physics then works as if it were not there.
With its `rigid_body` off, a body stands still, as solid as a static one, until the component is on again and it goes on
with its stored velocity. A collider that is off is not hit, a `physics_material` that is off leaves the standard
surface, and a character that is off is gone. Colliders on a child look past a `rigid_body` that is off to the next
object above it.

## Motion types and kinematics

`motion_type::STATIC` bodies never move (a changed `local_transform` is a teleport). `KINEMATIC` bodies push
dynamic ones and are driven either by your edits of `local_transform` (`KINEMATIC_MOVES_WITH_TRANSFORM`, the
world turns the edit into a smooth `MoveKinematic` over the step and interpolates the rendered pose between your
last two transforms) or by the world's commands (`physics_world::set_linear_velocity`, `set_angular_velocity` or
`move_kinematic(entity, pose)`). `DYNAMIC` bodies are simulated; write their pose only through
`physics_world::teleport` (an edited `local_transform` of a dynamic body is treated as a teleport too).

A velocity you set keeps the kinematic body moving until you change it. `move_kinematic` instead moves the body to
`pose` over one fixed step and stops it there. The next push (in `PHYSICS_STEP`) applies the move: it gives the
body the linear and angular velocity that reach `pose` in that step, and the pull after the step writes them into
`rigid_body`. The push of the following step zeroes them, so a single call leaves the body at rest at `pose`,
however many fixed steps the frame runs. The zero spares what you set yourself: a velocity queued with
`set_linear_velocity` or `set_angular_velocity` after the move, or written into `rigid_body` after the move's step,
is kept (linear and angular are judged apart). A body made `DYNAMIC` before the push that would zero it keeps the
move's velocity and goes on with it. A new move in that push sets its own velocity, so to follow a path, call
`move_kinematic` once per fixed step from a `FIXED_UPDATE` system.

An edit of `local_transform` counts as a teleport once it moves the body by more than 0.1 mm along an axis or
turns it by more than about 0.02 degrees (4e-4 rad); a turn below about 0.01 degrees never counts, and in between
it depends on the axis. A smaller edit is ignored, and the next pull overwrites it for a body the pull writes.
For a body under a parent the position tolerance grows with the size of the coordinates involved (16 float
epsilons of the largest one), so far from the origin an edit must be larger to count.

Each command of the world acts on some kinds of body only: forces and impulses on `DYNAMIC` bodies, velocities on
`DYNAMIC` and `KINEMATIC` ones, `move_kinematic` on a `KINEMATIC` body without `KINEMATIC_MOVES_WITH_TRANSFORM`.
Sent to a body of another kind a command is refused with `WRONG_BODY_KIND`; the table is under
[Commands](physics-world-and-queries.md#commands).

## Joints

A `joint` connects two bodies, or a body and the world, and `kind` says which movement it leaves them:

| `kind` | What stays free | Its own settings |
|---|---|---|
| `HINGE` | turning about `axis` | `minimumAngle`, `maximumAngle` (radians), `angularSpeed` (rad/s) |
| `SLIDER` | sliding along `axis` | `minimumTravel`, `maximumTravel` (m), `speed` (m/s) |
| `FIXED` | nothing | |
| `DISTANCE` | everything but the distance of the two ends, which stays between `minimumLength` and `maximumLength` | `otherAnchor` or `worldOffset` (the far end), `spring` |

```cpp
#include "conjure/physics/components.h"

using namespace conjure;

core::result<void> hang_door(ecs::world &world, ecs::entity door, ecs::entity frame) {
    physics::joint hinge = {};                           // a HINGE about the door's own Y axis
    hinge.other = frame;
    hinge.toWorld = false;                               // connected to a body, not to the world
    hinge.anchor = math::vec3(-0.5f, 0.0f, 0.0f);        // the hinge side, in the door's own space
    hinge.limits = true;                                 // stops at -90 and 90 degrees
    CONJURE_TRY(world.add<physics::joint>(door, hinge));
    return {};
}
```

`anchor` and `axis` are in the space of the entity that holds the joint, before its scale. With `body =
joint_body::PARENT` the joint belongs to the parent's body instead and both are in the parent's space, so a child object
can hold a second joint for it.
Set `toWorld` to false whenever `other` is set. False with an empty `other` means the partner is missing, and the joint
waits.

- **When it connects.** The push connects a joint as soon as its settings are valid and both ends are solid bodies, at
  least one of them `DYNAMIC`. Colliders without a `rigid_body` can be an end, a trigger or a character cannot. Until
  then the joint does nothing and says so once in the log. `valid()` checks the settings and `validation_error()` names
  the first rule they break.
- **The starting pose.** Angles and travel count from the pose the bodies have when the joint connects. A change of
  `kind`, `body`, `other`, `toWorld`, or one of the points and the axis starts again from the pose of that moment.
  Limits, drive, speeds, lengths, and forces change in place. A joint that was switched off, or one of whose bodies was,
  goes on from its old starting pose if the ends still fit it to 1 cm and 1 degree. A `DISTANCE` joint to the world
  takes its far end anew instead, from where the pivot is then.
- **Collisions.** Connected bodies pass through each other unless `collideConnected` is on.
- **Limits.** Angles and travel are limited only while `limits` is on. The lengths of a `DISTANCE` joint always count.
- **Drives.** `drive` moves a hinge or a slider: `SPRING` pulls back to the starting pose with `frequency` (Hz) and
  `damping` (1 stops without a swing), `SPEED` keeps the set speed. `maxForce` is the most the drive may use (N for a
  slider, N m for a hinge), and 0 means no limit.
- **Ropes, rods, and springs.** A `DISTANCE` joint with a minimum length of 0 is a rope, and one with two equal lengths
  is a rod. With `spring` on, the rod gives way with `frequency` and `damping`. The far end is `otherAnchor` in the
  other entity's own space, or for the world `worldOffset` from where the pivot started.

A `SPEED` drive keeps its bodies awake until it reaches its limit. Letting go of a joint, tuning it, or moving the
static body a load hangs on wakes the load. `physics_world::joint_pose(entity)` tells where the pivot, the far end, and
the axis are in the world, for drawing.

When several hinges drive one dynamic body, its angular speed cap allows the fastest request still
attached. A change to a child shape can shift the centre of mass without disconnecting the joint,
but changing the owner's scale rebuilds the anchors.

## Moving platforms

Friction alone carries what stands on a platform, so a crate slides when a fast ferry or turntable starts, turns, or
stops. Add `moving_platform` to the platform and its loads take part in each change of its velocity. The component has
no settings, and it works on `KINEMATIC` and `DYNAMIC` bodies and on characters.

A load is a solid `DYNAMIC` body that stands on the platform (its contact within 45 degrees of upright), or on another
load. In each step it gets the impulse that changes its velocity as the platform's changed where it stands, turning
included. Nothing writes its position: gravity, friction, and hits go on as before, and a load that is knocked off or
slides over the edge keeps its speed. A `DYNAMIC` platform feels the opposite impulse, so a heavy load slows it down.

- A teleport of the platform carries nothing, and neither does adding the component to a platform on the move, or an
  edit of its `local_transform` that takes it clear of its own bounds in one step.
- A body connected to the platform with a joint is no load, unless the joint lets the two collide.
- A platform can stand on another platform (a cart on a ferry), and its load still gets each change once.
- Moving a part on the platform keeps the ride continuous across a change of centre of mass.
  Transferring the part to another platform resets both platforms' carry history.
- A body that stands on two platforms goes with the one it stands on more squarely.

## One Way Colliders

`oneWay` on a collider names its solid side, `one_way_face::UP` for a platform that is entered from below. The
direction is in the collider's entity space. It counts for `DYNAMIC` bodies and characters. Triggers and queries see
the collider from every side.

The setting only answers whether a contact is solid. It never changes a velocity, a position, or a contact, and a
world without such a collider pays nothing for it. For each step a contact holds when the body

- already stands on that surface, or on one that runs on into it with a kerb of up to 5 cm;
- was above the surface one collision step earlier;
- came down onto the end of the platform.

Everything else passes. For each collider of a body the world remembers the surfaces it met last. A body that turns
round inside a platform therefore goes back out the way it came, and a floor made of several tiles or triangles carries
like one. A character counts everything up to its `stepHeight` as one floor.

`physics_world::drop_through(actor, platform)` opens a platform that holds the actor until the whole actor is below it.
It returns false when that platform doesn't hold the actor. Pass a joined child to open only that child's colliders.
A lower shelf still catches the actor, even on the same mesh. The permission ends early after half a second in which
something else held the actor up, and after two seconds at the latest.

- A body placed up to 5 cm deep in a platform is pushed out through the solid side.
- A platform may tilt. On one steeper than about 55 degrees, a body that falls straight down onto the upper end passes.
- Teleporting a body clears what it remembers, unless its platform moved along with it.
- On an open mesh, face the triangles towards the solid side. The back of a triangle never holds.

A character needs no such component to ride: moving ground carries it by itself
([The character controller](#the-character-controller)).

## Triggers

A body whose colliders all set `isTrigger` is a trigger: it pushes nothing, queries skip it unless `includeTriggers` is
on, and its contacts are `TRIGGER_ENTER` and `TRIGGER_EXIT`. A static trigger (a `STATIC` `rigid_body`, or trigger
colliders without a `rigid_body`) reports the dynamic and kinematic bodies and the characters inside it, never a static
body and never another static trigger. It keeps a body that falls asleep inside it, and reports one that is already
asleep when the trigger is created or moved over it: a crate left on a pressure plate stays on the plate until it really
leaves. A kinematic or dynamic trigger also reports the static bodies it overlaps, and a trigger whose `motionType` you
change reports as its new kind from the next step on (a static trigger turned kinematic enters the static bodies it
stands in, and leaves them when it turns static again). If a live `isTrigger` edit changes a pair that stays in contact,
the old kind exits before the new kind enters. For example, a solid pair reports `EXIT` then `TRIGGER_ENTER`.
A full event list can delay the new entry. Once inside, the pair can also appear in
[trigger stays](physics-world-and-queries.md#trigger-stays).
A kinematic or dynamic trigger sees sleeping bodies while it is awake itself; once awake it does not fall asleep on its
own, but one created with `START_ASLEEP` or put to sleep with `sleep` sees awake bodies only until something wakes it.
`START_ASLEEP` means nothing on a static trigger.

> [!NOTE]
> Every static trigger costs the step what an awake body costs, because that is how it sees sleeping bodies.
> `is_sleeping` still answers true for it and `active_body_count()` leaves it out, as for any static body. In
> every other way it is static too: velocities and forces are refused, `includeStatic = false` skips it, and
> nothing but a teleport moves it. A body inside a static trigger keeps one body pair and one cached contact,
> asleep or not, so many bodies resting in trigger volumes count against `maxBodyPairs` and
> `maxContactConstraints`. It takes none of the step's contact records after the one of its `TRIGGER_ENTER`, but
> like every pair in contact it holds one entry of the world's pair table (the larger of `maxBodyPairs` and
> `maxContactEventsPerStep`) for as long as it is inside.

## Ignore Contacts Between Two Trees

For a shot and a team, call `physics_world::ignore_collision(shot, team)` on the owner thread between steps.
Either argument can be a folder. A body covers its colliders, including joined parts and sensors.
Naming a joined child covers that part and its descendants, leaving its siblings alone. The order
of the two handles makes no difference. The call returns false during simulation or for equal or dead handles.

From the next step the two trees exchange neither solid contacts nor trigger visits. A wall ignored
by a character gives it no launch speed. A character leaving a moving support can carry its ground
velocity if it was standing on it. Queries have their own filter. Pass `false` as the third argument
to restore the usual layer and joint checks. Destroying either named object or detaching the world
also clears the rule.

Changing a rule refreshes cached contacts and rejections in the two trees and wakes their dynamic
bodies. When a child changes parent, the push checks membership again. A trapdoor joining an ignored
folder can wake a sleeping crate above it without waking distant crates in either tree. A joined part
switched back on uses the current rule.

Set `rigid_body_flags::START_ASLEEP` before creation to start a dynamic body asleep. For an existing
body, change the pair first and queue `sleep`. The push refreshes old contacts before applying queued
sleep and honours the flag on new bodies. A later change to a support or to gravity can wake them.

## Layers

In the editor, name layers and choose which pairs collide in
[Project Settings → Collision Layers](../../../../api/project-settings.md#collision-layers). Press **Apply**
to save the list. The next Play uses the new collision rules.

`physics_layer_table` holds up to `MAX_PHYSICS_LAYERS` (32) named layers and a collision matrix. The engine builds
it from the project file:

```json
"extensions": { "physics_layers": { "names": ["default", "player", "debris"], "ignore": [["debris", "debris"]] } }
```

Everything collides unless ignored. In code: `from_json(section)`, `add_layer(name)`, `set_collides(a, b, on)`,
`collides(a, b)`, `collision_mask(layer)`, `find(name)`, `name(index)`, `count()`, `validate()`, `to_json(writer)`.
A `physics_layer_mask` is the 32-bit set queries filter with: `all()`, `none()`, `only(layer)`, `with(layer)`,
`without(layer)`, `includes(layer)`. Every body carries its layer index in `rigid_body::layer` or
`character_controller::layer`.

Because bodies store the index, a layer that goes keeps its slot: an optional `"retired": [2]` lists the slots that are
no longer in use (never slot 0). `name` gives no name for such a slot and `find` does not see it, while `count` still
includes it. A body on a retired or unknown layer is put on layer 0, with an `UNKNOWN_LAYER` warning.
`physics_world::replace_layers(layers, dt)` gives an attached world another table between two sessions of play, as the
editor does before each Play.

## The character controller

`character_controller` is a capsule (`radius`, `height` as the total height, feet at the entity origin) with
`maxSlopeAngleRadians`, `stepHeight`, `mass` (how hard it pushes dynamic bodies), `maxStrength`, `padding`, a
`layer`, `character_flags` (`STICK_TO_FLOOR`, `WALK_STAIRS`, `APPLY_GRAVITY`, `WALK_UNDER_OBJECTS`, all on by default),
and two settings for [moving ground](#leaving-a-platform). You set `velocity` (or call
`physics_world::character_move(entity, velocity)`) before the step; after the pull the component reports the achieved
`velocity`, the `ground` state (`ON_GROUND`, `ON_STEEP_GROUND`, `NOT_SUPPORTED`, `IN_AIR`), `groundNormal` and
`groundEntity`. Gravity is integrated while in the air; an upward velocity you set while grounded is a jump. Characters
have an inner kinematic body, so rays hit them and contacts report them.
A character is not a rigid body for the world's commands: it takes `character_move` and `teleport`, `wake` and
`sleep` succeed and do nothing, and forces, velocities and `move_kinematic` are refused with `WRONG_BODY_KIND`.

`velocity` is the character's own velocity; moving ground carries the character on top of it, unless you turn
`rideMovingGround` off. A step that starts with the character `ON_GROUND` adds the horizontal velocity of the body under
its feet (a kinematic platform, however it is driven, or a dynamic body), and the pull takes the same amount out again.
So on a platform a velocity of zero stands still on the platform, what you write is relative to it, and what you read
back is what you wrote, not the speed over the world. In the air the character keeps what the ground last gave it: a
jump from a moving platform keeps the platform's speed, and `velocity` stays relative to that motion until the character
touches ground again. `ON_GROUND` it takes the velocity of the ground it landed on (none on static ground); on ground
that does not carry it (`ON_STEEP_GROUND`, `NOT_SUPPORTED`) the carrying ends at once. Carrying asks for `ON_GROUND` at
the start of the step, not for `APPLY_GRAVITY`: without the flag nothing but your own downward velocity keeps the
character on the ground.

- Only the horizontal part is carried and taken out again. With `APPLY_GRAVITY` the vertical part of a grounded
  character is set to the ground's vertical velocity unless yours is at least 0.1 m/s faster upwards than the
  ground, which is a jump; `velocity.y` then reads the ground's. On a lift that goes up, or down slower than
  0.1 m/s, the character rides and reads the lift's vertical velocity. On a lift that goes down faster, a
  character standing still is that much faster upwards than its ground, so the rule leaves it alone:
  `STICK_TO_FLOOR` steps it down after the lift, one step of the lift's motion behind, with `velocity.y`
  unchanged, and without that flag it falls after the lift. Without `APPLY_GRAVITY` the vertical part is yours
  alone.
- Ground that turns moves the character round with it but does not turn the character. You turn it by writing
  the rotation of its `local_transform`; that leaves the carrying alone.
- A teleport ends the carrying: `teleport`, or a new position written into the character's `local_transform`.
  The step after it adds no horizontal ground velocity, so a character teleported from one spot of a moving
  platform to another slips by one step of the platform's motion. The vertical part is not ended: the step after
  the teleport still takes the character for standing on the ground it left, so one teleported off a rising lift
  keeps the lift's vertical velocity and falls from there.
- A character parented to a moving entity follows its parent as a teleport in every step, and is therefore not
  carried a second time by a parent it stands on while that parent moves sideways or sinks. A parent that rises
  under its feet does move it twice (the parent's motion and the ground's vertical velocity): the character hops
  a few centimetres again and again.

> [!TIP]
> Set the horizontal part of `velocity` every step from the input and leave the vertical part to the controller
> unless you jump; the controller snaps it to the ground's velocity while grounded. Do not add a platform's
> velocity yourself and do not parent the character to the platform or lift it stands on: the step carries it.

### Leaving a platform

What the character keeps when it jumps or walks off moving ground is `whenLeavingAPlatform`:

| `platform_leave` | What it keeps |
|---|---|
| `KEEP_SIDEWAYS_SPEED` (default) | the ground's horizontal velocity, as above |
| `KEEP_ALL_SPEED` | the ground's vertical velocity as well, so a jump from a rising lift goes higher |
| `KEEP_ALL_BUT_DOWNWARD_SPEED` | the same, except the vertical velocity of a lift that goes down |
| `DROP_SPEED` | nothing |

With the last three any new upward velocity is a jump, however small; writing back the one the character already has is
not. With `rideMovingGround` off the ground gives the character neither its horizontal nor its vertical velocity: a
platform slides away under it, and `whenLeavingAPlatform` means nothing. Both settings are read in every step, so you
can change them at any time.

### Carrying a crate

A character can walk with a dynamic crate resting on its head if the crate weighs no more than the character.
The contact must be within the same slope limit as walkable ground. A heavier crate can hold the character
in place. While carrying a crate, the character cannot climb stairs. A jump still pushes against the crate.

The flag `WALK_UNDER_OBJECTS` allows this. Without it, any crate on its head holds the character in place.

The crate itself is simulated like any other body, and nothing keeps it on the head. The head is round, so the
crate balances on one point, where friction moves its bottom but not its centre. A tall crate tips off as soon as
the character walks. A low one can stay on through a slow walk.

The crate stays awake while it rests on the character. If you destroy the character, switch it off, teleport it,
move its transform away, or shorten its capsule, the crate can fall and go to sleep on the floor.

## Collision meshes

`collision_mesh_asset` (`conjure.physics.collision_mesh`) is positions plus triangle indices with bounds,
imported from `.obj`, `.gltf` or `.glb` by the importer `register_asset_types` adds (node transforms baked,
vertices welded, one asset per file). An `.obj` is a collision mesh as soon as it is in the project. A glTF is a
render model by default, so name the importer to get collision geometry from one: keep the collision shape in its
own file (`level_collision.glb`) and import it with `asset.import` and
`"importer": "conjure.physics.collision_mesh_importer"`, or call `asset_database::set_importer(id,
physics::COLLISION_MESH_IMPORTER_ID)` in code. A model can also bring its own shapes: with its `collision` import option
on `exact` or `simplified` it stays a render model, each of its meshes gets a collision mesh as a sub-asset
(`collision/0`, `collision/1`), and the generated prefab gets a `mesh_collider` or a `convex_collider` on every object
whose mesh has one. `from_geometry(positions, indices)`, `from_payload(bytes)` and
`to_payload()` are the in-code forms; `positions()`, `indices()`, `bounds()`, `vertex_count()` and
`triangle_count()` read it. The loader builds the Jolt shape on the load job, so a `mesh_collider` referencing a
loaded asset creates its body at the next push without a stall; convex hulls are built per asset, version and
`convexRadius` and shared between bodies. A body whose `convex_collider` or `mesh_collider` references an asset
that is not loaded yet waits for it: a new body stays pending (`physics_stats::bodiesWithoutShape`) and an existing
one keeps its current shape, both until the asset is there. When the asset reloads,
`physics_world::on_asset_reloaded(id)` marks every body using it for a rebuild, and tries again every parked entity
whose colliders name it. Pass the version that was published as well, and bodies that already use it are left alone.
In a compound, a failed mesh can leave a gap beside usable parts. After the last child leaves, the owner
can keep its working shape while pushes retry a missing mesh until it loads or you clear the reference.
A mesh shape is not allowed on a `DYNAMIC` body, so turning a body with a `mesh_collider` `DYNAMIC` rebuilds its shape
without the mesh before the motion type changes, and turning it back puts the mesh back.

The importer validates glTF sources before reading them (accessors and buffer views against their buffers, an
external buffer file against its declared length, every triangle primitive's index count a multiple of three),
so a malformed file is an import failure rather than a crash, and it keeps the triangles of a mirrored node (a
negative scale) facing the way they were authored.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `result<void> register_components(ecs::component_registry &)` | the ten physics components, after the scene's |
| `result<void> register_systems(ecs::scheduler &, physics_world &)` | `physics.push_transforms` (PHYSICS_STEP; reads the physics components and the hierarchy, writes `interpolated_transform` and, for a teleported static or transform-driven body, `local_transform`), `physics.step` (PHYSICS_STEP, main thread, reads `character_controller`), `physics.pull_transforms`, `physics.contact_events` (FIXED_END) |
| `result<void> register_asset_types(assets::asset_type_registry &, assets::importer_registry &)` | `conjure.physics.collision_mesh` and its importer |
| `static result<physics_layer_table> physics_layer_table::from_json(const json::value &)`, `result<void> to_json(json::writer &) const` | layer table I/O |
| `result<u8> physics_layer_table::add_layer(string_id)`, `void set_collides(u8, u8, bool)`, `bool collides(u8, u8) const`, `physics_layer_mask collision_mask(u8) const`, `optional<u8> find(string_id) const`, `string_id name(u8) const`, `u32 count() const`, `result<void> validate() const` | layers |
| `bool joint::valid() const`, `const char *joint::validation_error() const` | the settings of a joint |
| `optional<quat> collider_rotation(const quat &)`, `optional<math::transform> collider_pose(const ecs::world &, entity)` | the rotation and the world pose physics uses, empty for an invalid placement |
| `child_collider_plan plan_child_colliders(const ecs::world &, entity, const collider_set &)`, `collider_body_plan plan_collider_body(const collider_set &, motion_type, const vec3 &scale)` | what the world would build of an entity's colliders, for tools that draw it |
| `static result<collision_mesh_asset> collision_mesh_asset::from_geometry(span<const vec3>, span<const u32>)`, `from_payload(span<const byte>)`, `vector<byte> to_payload() const` | collision meshes |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [The physics world and queries](physics-world-and-queries.md), [Scenes and the hierarchy](../../scene/guides/scenes-and-hierarchy.md), [Referencing and loading assets](../../assets/guides/referencing-and-loading.md)
- 🛠 Handbook: [Physics module](../../physics.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
