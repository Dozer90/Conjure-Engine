[Engine](../../../engine.md) → [Bindings](../../bindings.md) → [Scripting from C#: the bindings](index.md)

# The C# API
<!-- doc-template:guide -->

|---|---|
| Name | The C# API |
| Module | Bindings |
| `#include` | `conjure/bindings/call_counters.h`, `conjure/bindings/native_api_entries.h` |
| Overview | [Bindings](../../bindings.md) |

<!-- doc-content:purpose:start -->
The C# API spans `Conjure.Managed` and `Conjure.Ui`. The native entries are declared by
`conjure/bindings/native_api_entries.h` and counted by `conjure/bindings/call_counters.h`.

The game template puts `Game.csproj` beside the project's `.cnjr` file. Its `Compile` item takes `assets/**/*.cs`,
excluding `bin` and `obj` at every depth. The engine substitutes the configured assets folder when writing
the template. `script.create` writes into its `location`, `assets://scripts` without one. The class's full name
identifies it on an entity, so you can move its file within the assets without changing the component.

`ConjureManagedDir` names the directory containing `Conjure.Managed.dll` and `Conjure.Ui.dll`. An editor
compile writes this setting to `.conjure/scripts/Conjure.props` for the IDE. On a fresh checkout, build the
scripts in the editor once or pass `-p:ConjureManagedDir=<dir>` to dotnet. The XML files beside the SDK
assemblies supply IDE documentation. An export omits them and keeps symbols only with `scripting.debug_symbols`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
Usage and complete examples are described in the reference sections below.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Create, find, destroy an entity | `Entity.Create(name)`, `Entity.Find(name)`, `Entity.FindByGuid`, `FindByTag`, `FindByLayer`, `entity.Destroy()` |
| Move something | `Transform.Position / Rotation / Scale / Local / World`, `Translate`, `Rotate`, `LookAt` |
| Parent and children | `Transform.SetParent(parent, keepWorld, index)`, `Transform.Parent`, `GetChildren(span)`, `Entity.Root` |
| Read or write a native component | `GetComponent<T>()`, `SetComponent(in value)`, `AddComponent`, `RemoveComponent`, `HasComponent`, `TryGetComponent` |
| Switch a script or a component on or off | `Enabled` of the script, `SetComponentEnabled<T>(enabled)`, `IsComponentEnabled<T>()`, `Enabled` of a facade |
| Call something later or again and again | `After(seconds, callback)`, `Every(seconds, callback)`, `Timer.Stop()` |
| Change a mesh, a material, or its colour | `new MeshRenderer(entity).Mesh`, `SetMaterial(slot, material)`, `Colour`, `CastsShadows`, `ReceivesShadows` |
| Turn a screen position into a ray or a point | `Camera.Main.ScreenPointToRay`, `ScreenToPlane`, `ScreenToWorld2D`, `WorldToScreen` |
| Apply forces, move a kinematic body | `new Rigidbody(entity).AddForce(force, mode)`, `AddTorque`, `MoveKinematic`, `Teleport`, `LinearVelocity` |
| Walk a character | `new CharacterController(entity).Move(velocity)`, `IsGrounded`, `Velocity` |
| Query the world | `Physics.Raycast`, `RaycastAll`, `SphereCast`, `BoxCast`, `CapsuleCast`, `OverlapSphere`, `OverlapBox`, `Physics.Gravity`, `LayerMask` |
| Play a sound | `new AudioSource(entity).Play()`, `Stop`, `Pause`, `Volume`, `Pitch`, `Loop`, `Clip`; `Audio.PlayOneShot`, `MasterGain`, group gains |
| Read input | `Input.IsKeyDown / Pressed / Released`, `MousePosition`, `MouseDelta`, gamepads, `Input.CursorMode`, `Input.Clipboard` |
| Spawn a prefab, load a scene | `Prefab.Find(path).Instantiate(parent)`, `InstantiateMany`, `Scene.Load(path, additive)`, `Scene.Unload`, `Scene.IsLoaded` |
| Reference an asset | `AssetRef<T>`: `Load`, `LoadBlocking`, `Release`, `IsLoaded`, `State`, `AssetRef<T>.Find(path)` |
| Set the anti-aliasing from an options menu | `Rendering.AntiAliasing = new AntiAliasingSettings { ... }`, `Rendering.SupportedMsaaSampleCounts` |
| Keep data for the next game | `Save.Set(key, value)`, `Save.GetInt(key, fallback)`, `Save.WriteText(name, text)`, `Save.ReadText(name, fallback)` |
| Roll dice, ease a movement | `Rng.Range`, `Rng.Chance`, `Rng.Pick`; `Ease.InOut`, `Ease.MoveTowards` |
| End the game, change its window | `Application.Quit()`, `GameWindow.Size`, `GameWindow.Title`, `GameWindow.IsFullscreen` |
| Report a self-check, read frame statistics | `Diagnostics.Check(name, passed, detail)`, `Diagnostics.Stats`, `Diagnostics.LastError` |
| See which modules are loaded | `Modules.Registry` (read-only `ModuleInfo` list) |
| Iterate thousands of components without per-entity calls | `ComponentQuery.Begin<T1, T2>()`, `NextChunk`, `ChunkView.Get<T>(column)` |
| Show a screen, write a HUD value, handle a button | `UI.Instances.<Name>` (a generated facade), `UI.ShowScreen(screen)`, `hud.Health = 80`, `hud.PauseClicked.Subscribe(this, handler)` |
| Skip gameplay input the game UI holds | `UI.CapturesPointer`, `UI.CapturesKeyboard`, `UI.CapturesGamepad` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Scripts and their lifecycle

A script is a class deriving from `ScriptBehaviour`. The engine instantiates it when its entity gets the
script component (from a scene file, a prefab or `entity.AddScript<T>()`) and calls, in order, `OnCreate` (once
per entity lifetime: a hot reload runs `OnReload` instead, see [Hot reload](#hot-reload)), `OnEnable` (right
after `OnCreate` when the script is switched on and its entity active, and each time it becomes active again),
`OnStart` (once, before the first `OnFixedUpdate`, `OnUpdate` or `OnLateUpdate`; after the first activation for
an instance created inactive), then per fixed step `OnFixedUpdate`, per frame `OnUpdate` and
`OnLateUpdate`, `OnDisable` when the script, the entity, or an ancestor is switched off (and before `OnDestroy` when an
active script is destroyed), and `OnDestroy` when the entity or the script goes away. A disabled script gets no update
or collision callback until its `OnEnable`. A script created during `OnUpdate` therefore skips that frame's
`OnLateUpdate`: its `OnStart` runs at the next fixed step or update, its first `OnLateUpdate` after that. Collision
callbacks (`OnCollisionEnter(in Collision)`, `OnCollisionStay(in Collision)`, `OnCollisionExit(in Collision)`,
`OnTriggerEnter(Entity other)`, `OnTriggerStay(Entity other)`, and `OnTriggerExit(Entity other)`)
deliver the previous fixed step's contacts before `OnFixedUpdate`.
`OnCollisionStay` runs every fixed step a solid contact persists after
`OnCollisionEnter`, with the current point and normal and an impulse of 0.
[`OnTriggerStay`](../../../../api/csharp/Conjure/ScriptBehaviour.md#charge-while-inside-a-trigger) receives
the other entity on steps between entry and exit. The engine passes the two kinds of stay to
scripts separately, each only while a loaded class overrides its callback.
`OnCollisionExit` also arrives when the last awake body of a solid pair falls asleep, and `OnCollisionEnter` again
when it wakes. A static trigger can still report a sleeping occupant
([triggers](../../physics/guides/bodies-and-colliders.md#triggers)).
An exit caused by destroying the other entity still names it, although it is no longer alive (and, one step
later, any `other` may have been destroyed since): check `other.IsAlive` (`collision.Other.IsAlive`) before
touching it. The handle never matches an entity created later, so a script that tracks occupants by entity can
use it to remove the right one.
`Entity`, `Transform`, `GetComponent<T>()`, `HasComponent<T>()` and `Destroy()` are available on the base class.

**Switches.** A script's `Enabled` is its own switch, saved with the scene. It reads back at once, and `OnEnable` or
`OnDisable` runs at the end of the phase. `IsActive` says whether the script runs now: its switch, its entity, and every
ancestor are on. `SetComponentEnabled<T>(enabled)` switches a component without removing its data: `HasComponent`,
`GetComponent`, and `SetComponent` still work on it. Inside a `ComponentQuery` scope the switch waits for the outermost
scope to close. It throws `EntityNotAliveException` for a dead entity, and `InvalidOperationException` for a component
that is missing or has no switch. `ComponentQuery` skips entities whose required components are switched off, unless you
ask for `QueryExclude.NothingSwitchedOff` or `AndKeepSwitchedOff()`.

**Timers.** `After(seconds, callback)` calls once and `Every(seconds, callback)` again and again, at most once per
frame. Both run in `UPDATE`, after `OnStart` and before `OnUpdate`, and return a `Timer` with `IsRunning` and `Stop()`.
They count game time, or real time with `unscaled: true`, and wait while the script is inactive. The third exception in
a row ends all timers of the script. A hot reload ends every timer, with one warning, so start them again in `OnReload`.

Public fields and `[SerializeField]` private fields are saved with the scene, shown in the inspector and preserved
across hot reloads; everything else resets. The inspector lists every field of the class, while editing with the
entry's own value or else the class default, in play with the live value; a `[HideInInspector]` field is left out of
both. A `[Tooltip]` is the text its label shows, and a valid `[Range]` limits what the Inspector writes into a number or
a list of numbers. A value set anywhere else, such as in code or in the scene file, is not clamped. While an assembly
loads, the managed side writes each field's tooltip text, finite
`[Range]` bounds and hidden flag into its metadata (`tooltip`, `min`, `max`, `hidden`) in the native script class
registry. An enum
field is stored as a 32-bit integer, so an enum backed by `long` or `ulong` is not serialised (an INFO log names
the field). JSON has no NaN or infinity: a NaN default is stored as 0 and an infinite one as the largest finite
value of its type (an INFO log names the field), and a `[Range]` bound that is not finite leaves that side open.
Serialised `string`, `List<T>` and array fields are never null once the script is created or reloaded: null is
saved as `""` or as an empty collection, so it comes back that way after a hot reload, a scene load or entering
play mode (the Unity rule). Initialise collections in the field initialiser and test `Count` or `Length`, not
null.

```csharp
public sealed class Spinner : ScriptBehaviour
{
    [Range(0.0, 720.0)] public float DegreesPerSecond = 90.0f;

    protected override void OnUpdate(float deltaTime)
    {
        Transform transform = Transform;
        transform.Rotate(Quaternion.CreateFromAxisAngle(Vector3.UnitY, DegreesPerSecond * deltaTime * MathF.PI / 180.0f));
    }
}
```

> [!WARNING]
> `Transform`, `Rigidbody`, `AudioSource` and the other facades are `readonly struct`s returned by value. Write
> `Transform transform = Transform; transform.Position = p;` — `Transform.Position = p` does not compile (CS1612),
> and a property setter on a temporary would be lost anyway.

## Entities, transforms and the hierarchy

`Entity` is an 8-byte handle (`Id`, `IsNull`, `IsAlive`, `Name`). `Entity.Create(name)` makes a scene entity with
a transform and a guid; `Destroy()` queues it for the end of the phase (`OnDestroy` sees the entity alive).
Names are the scene's: `Name` reads and writes the active scene's name of the entity, so `Entity.Find(name)` finds
an entity the scene file named before any script touched it. When several entities carry the name, `Find` returns
the first in world order (the order the scene's entities sit in the world), which is neither creation order nor the
hierarchy or the scene file's order; give entities you look up a unique name. Without an active scene, `Find`
returns any one of the live entities a script named.
`Transform` reads and writes `LocalTransform` and the world pose: `Position`, `Rotation`, `Scale` and `Local`
(one call each way), `World` and `WorldMatrix`, `Forward`, `Right`, `Up`, `Translate`, `Rotate`, `LookAt`,
`Interpolated` (the pose drawn this frame, [below](#the-drawn-pose)). The hierarchy half: `Parent`,
`SetParent(parent, keepWorld = true, index = -1)`, `ChildCount`, `GetChildren(Span<Entity>)`, `Entity.Root`,
`Enabled`, `Tag`, `HasTag`, `Layer`, `Guid`, `Duplicate()`, `Entity.CreateMany(count, span, parent)`.

<a id="the-drawn-pose"></a>
**The drawn pose.** `Interpolated` is where the entity is drawn in this frame, so a camera that follows a moving body
reads it in `OnUpdate` or `OnLateUpdate`: `World` moves only with a fixed step, and a camera on it stutters. A moving
body blends between its last two physics poses, and a child follows its nearest moving ancestor. The position is the
drawn one below rotated and scaled parents too; rotation and signed scale compose as in `World`, and shear, which a
`TransformData` cannot hold, is left out. Without a moving body in the chain, in `OnFixedUpdate`, and with the project's
`interpolatePhysics` off it gives `World`. So it does in the editor until the first fixed step after Play or Resume.

**Writing `Parent`.** Parent with `SetParent`, which moves the entity at once and can keep its world pose. A script that
adds, sets or removes the `Parent` component itself keeps the local pose, and the engine repairs the lists of children
and the depth before the frame's transforms are computed. A dead parent, a cycle or a hierarchy that would be too deep
makes the entity a root, with a warning. A warning also names the script, once for each script type. A write through a
`ComponentQuery` span has no warning and no repair, so never move entities that way.

Every pose a script hands over is checked before anything changes: `Transform`'s `Local`, `World`, `Position`,
`Rotation` and `Scale`, `Rigidbody.Teleport` and `MoveKinematic`, `Prefab.Instantiate(parent, local)` and `Entity.Spawn`
with a `LocalTransform`. Position and scale must be finite, and the rotation must be usable: finite, and longer than
1e-6. Anything else throws `ArgumentException` naming the field and its value, and nothing is written, moved or created;
`Spawn` checks every entity's pose before it creates the first. On an entity that `Entity.Create` or
`Prefab.Instantiate` reserved in the open `ComponentQuery` scope, `Transform` and `Rigidbody` writes wait until the
scope closes; a refused one is then logged as an error instead of thrown. A usable rotation whose squared length is more
than 2e-3 from 1 is normalised; a closer one is stored as given. Start a pose from `TransformData.Identity`, or
`LocalTransform.Identity` for the component: the default struct has an all-zero rotation, which is refused. `Rotate`
throws when the rotation it computes is not finite, a zero quaternion included. A rotation already unusable on the
entity, such as one written through a `ComponentQuery` span or the editor's generic `component.set`, is kept when the
write carries it back bit for bit, so `Position`, `Scale` and `Translate` still work on that entity. A scene or prefab
file's unusable rotations are replaced with identity as the file is parsed ([scene files and
prefabs](../../scene/guides/scene-files-and-prefabs.md#scene-files)). `Physics.Raycast` and `RaycastAll` throw
`ArgumentException` for a non-finite origin.

`Name` and `Tag` keep their text: set them through `Entity.Name` and `Entity.Tag` (or `SetName` and `SetTag`).
`StringId.Of(text)` only hashes the text and never registers it, so a `Name` or `Tag` component written with that id
shows and saves as `#` and 16 hexadecimal digits unless the engine already knows the text.

> [!TIP]
> `Position` is a get or a set, one native call each. For a batch of entities use `Local` once per entity, or a
> `ComponentQuery` over `LocalTransform` and write the spans.

## Components and mirrors

A `[NativeComponent("conjure.scene.local_transform")]` struct mirrors a native component field for field;
the size and layout hash are checked against the native registry the first time the mirror is used, and again
after every runtime re-initialisation (`ComponentType<T>`). A mismatch is logged and never cached: `HasComponent`,
`GetComponent`, `TryGetComponent`, `AddComponent`, `SetComponent`, `RemoveComponent` and `ComponentQuery.Begin`
then throw `InvalidOperationException` naming the struct. The assembly itself loads, so a stale mirror fails when
a script first touches it, not at start-up. The mirrors shipped:
`LocalTransform`, `WorldTransform`, `InterpolatedTransform`, `Parent`, `Name`, `Tag`, `Layer`, `EntityGuid`,
`Disabled`, `Inactive`, `TransformDirty`, `PrefabInstance` (scene); `RigidBodyData`, `BoxColliderData`,
`SphereColliderData`, `CapsuleColliderData`, `ConvexColliderData`, `MeshColliderData`, `PhysicsMaterialData`,
`CharacterControllerData`, `MovingPlatformData`, `JointData` (physics); `AudioSourceData`, `AudioListenerData` (audio);
`Sprite`, `CameraSettings`, `Light`, `RenderSettingsData`, `PostProcessData` (renderer). `GetComponent<T>()` copies the
struct out, `SetComponent(in value)` copies it back, `AddComponent` / `RemoveComponent` change the archetype at once
outside a query scope and at the end of the phase inside one. A struct of your own marked `[EcsComponent]` becomes a
dynamic ECS component the editor can show and scene files can save. Change the struct and reload: every field that still
has its name and type keeps its value on every object, and a warning names the fields that lost theirs. Its fields may
be `bool`, the integers, `float`, `double`, `Vector2/3/4`, `Quaternion`, `Matrix4x4`, `TransformData`, `Entity` /
`EntityHandle`, `StringId`, `AssetId`, `NativeBool` or an enum (stored as its underlying integer); a struct with an
`AssetRef<T>` or a nested struct field is skipped at load with a warning naming the field. Every field counts, including
one named like mirror padding (`Pad1`): only a `[NativeComponent]` mirror treats `Pad<digits>` fields as padding.

`AddComponent` and `SetComponent` check a `LocalTransform` by the rules above and throw `InvalidOperationException` for
an invalid one, "... rejected LocalTransform: rotation (0, 0, 0, 0) is not a rotation", with the same check for a mirror
of your own that maps the same native component. The check runs at the call, also inside a `ComponentQuery` scope on an
entity `Entity.Create` reserved there; the message then adds that the entity will exist when the query closes and needs
a valid pose.

> [!CAUTION]
> The engine updates `WorldTransform`, `InterpolatedTransform`, and the runtime fields of `RigidBodyData`.
> Writing a pose or `IsSleeping` back with `SetComponent` risks losing the change on the next update. A moving
> body takes a velocity written into `RigidBodyData` at its next active step. A static body drops it.
> Use `Transform` and `Rigidbody` to change state.

## Physics, audio, input

**When the object or any ancestor is off**, another script can still read the components. `Rigidbody.IsSleeping`
and `CharacterController.IsGrounded` both return false. To change where the object comes back, edit its
transform. To change its speed or spin, set `Rigidbody.LinearVelocity` or `Rigidbody.AngularVelocity` to a
finite value. The component keeps the change for the
[next active step](../../physics/guides/bodies-and-colliders.md#switching-an-object-off-and-on).

`AddForce`, `AddForceAtPosition`, `AddTorque`, `MoveKinematic`, `Teleport`, `WakeUp`, `Sleep`, and
`CharacterController.Move` have no effect while off. They never run later. Pose validation still applies. The first
ignored call warns with the entry, the object's name and ID, and the reason. The object warns once until it is on again.
The same holds for a `Rigidbody` or `CharacterController` whose own `Enabled` is false.
[Ray hits](../../physics/guides/physics-world-and-queries.md#queries) stop immediately and return on the first
physics push after you enable the object.

**Physics on active objects**

`Rigidbody` (over `RigidBodyData`): `LinearVelocity`, `AngularVelocity`, `AddForce(force, ForceMode)`,
`AddForceAtPosition`, `AddTorque`, `MoveKinematic(in TransformData)`, `Teleport`, `IsSleeping`, `Sleep`, and `WakeUp`.
`ForceMode` is `Force`, `Impulse`, `VelocityChange`, or `Acceleration`. The last two give the same
change of motion whatever the mass. They use an explicit `RigidBodyData.Mass` at the call or,
for zero mass, the mass the collider gives the body at the next physics step.
All four work at a world point and in the frame that creates the body. A request the
body's kind cannot take throws `ArgumentException`: `AddForce`, `AddForceAtPosition` and `AddTorque` on a body that is
not dynamic, a velocity setter on a static body, `MoveKinematic` on anything but a kinematic body without
`KINEMATIC_MOVES_WITH_TRANSFORM`, and all of these on an entity that also has a character controller. `Teleport` works
on every kind and `WakeUp` does nothing on a static body. A body created since the last fixed step accepts every request
and drops, with a count, what it cannot take. `MoveKinematic` moves the body to the target over the next fixed step and
stops it there: the physics push of the step after that zeroes the velocity the move gave it, unless a `LinearVelocity`
or `AngularVelocity` was set after the move, so a script that follows a path calls it from every `OnFixedUpdate`
([motion types and kinematics](../../physics/guides/bodies-and-colliders.md#motion-types-and-kinematics)).

[`Physics.IgnoreCollision`](../../../../api/csharp/Conjure/Physics.md#let-a-shot-pass-through-its-team)
applies to two live objects and their descendants. To start a body asleep, use
[`RigidBodyFlags.StartAsleep`](../../../../api/csharp/Conjure/Rigidbody.md#put-a-body-to-sleep).
To put it to sleep after changing a pair, call `Rigidbody.Sleep()` after the change.

`CharacterController`: `Move(velocity)`, `IsGrounded`, `Velocity`. Both velocities are the character's own: the step
adds the horizontal velocity of the ground that carries a grounded character, so on a moving platform
`Move(Vector3.Zero)` stands still on the platform, `Velocity` reads zero there, and a jump keeps the platform's speed
until the character touches ground again. Only the horizontal part is carried; on a lift that rises, or sinks slower
than 0.1 m/s, the vertical part of `Velocity` reads the lift's. On a lift that sinks faster it is left unchanged (zero
for a character that stands still) and `CharacterFlags.StickToFloor` steps the character down after the lift, one step
of the lift's motion behind ([the character
controller](../../physics/guides/bodies-and-colliders.md#the-character-controller)). The static `Physics` class queries
the world: `Raycast(origin, direction, maxDistance, out RaycastHit, LayerMask)`, `RaycastAll`, the shape casts,
`OverlapSphere`, `OverlapBox`, `Gravity` (get and set), `Layer(name)`, `LayerIndex`, `LayerName`, `LayersCollide`. A
query without a mask tests every layer; a mask you pass is used as given, so `LayerMask.None` (or a computed empty mask)
hits nothing. Queries skip triggers and include static bodies by default. Pass `QueryFlags.IncludeTriggers`,
`QueryFlags.ExcludeStatic`, or both after the output argument to change that.
`SphereCastAll`, `BoxCastAll`, and `CapsuleCastAll` keep one hit per part.
[The count can exceed the span length](../../../../api/csharp/Conjure/Physics.md#find-several-hits-in-one-sweep).
`RaycastHit.Entity` names the body,
`Part` the entity whose collider was hit, and `IsTrigger` a trigger volume. An overlap has an overload that fills a
second span with the parts.
Pass the child as `ignore` to leave out just its colliders, or its owner to omit the entire body.
A trigger on a child has a body of its own. For layer 31 use `LayerMask.FromIndex(31)` to set the high bit.
`maxDistance` must be finite and non-negative
(`ArgumentException` otherwise); there is no infinite ray, pass a world-sized distance. The casts and overlaps check
their shapes before the physics world sees them: a non-finite origin, centre, half extent, half height or radius throws
`ArgumentException`, and so does a negative `OverlapSphere` radius. `BoxCast`, `CapsuleCast` and `OverlapBox` also throw
for a rotation that is not a unit quaternion, such as an unset `default(Quaternion)`; one whose squared length is within
2e-3 of 1, as a rotation that drifted over frames of multiplication is, is accepted and normalised. A layer index
outside the project's layer table throws `KeyNotFoundException` from `LayerName` and `LayersCollide` alike. Setting
`LinearVelocity` or `AngularVelocity`, or calling `CharacterController.Move`, changes the value the matching getter
reads only when the physics world accepted the request: a refused one (a non-finite vector, a full command queue, a body
of a kind the request does not apply to) throws and leaves the old value in place.

A `MeshRenderer` holds its own asset reference per slot. The latest valid assignment waits for the mesh
or material and its textures to reach the GPU, or just for publication when rendering is off.

`AudioSource` plays the clip of an `audio_source` component: `Play`, `Stop`, `Pause`, `Resume`, `IsPlaying`,
`Volume`, `Pitch`, `Loop`, `Clip`, and [`FadeTo`](../../audio/guides/playing-sounds.md#fade-a-scene-source).
The static `Audio` class offers `PlayOneShot(clip, position, volume, pitch, group)`,
[`SetGroupPaused`](../../../../api/csharp/Conjure/Audio.md#pause-a-sound-group),
`MasterGain`, `GetGroupGain`, `SetGroupGain`, and `ClipDuration`. `PlayOneShot` throws `ArgumentException` for a
non-finite position, volume or pitch, and a refused call starts no voice. Playback requests are consumed by the
engine's `engine.audio_sync` system in the same frame; `IsPlaying` is one frame old. Setting `Volume`, `Pitch` or
`Loop` costs one `component_get` and one `component_set` (no asset bind once the clip is bound); to edit many
sources, write the spans of a `ComponentQuery` over `AudioSourceData`.

`Exists` on `AudioSource`, `Rigidbody` and `CharacterController` is false whenever the component type does not
resolve: in a build or world without the subsystem's components, and also for a mirror that drifted from its
native layout. `Entity.HasComponent<T>()` and `Data` still throw `InvalidOperationException` in both cases, and
drift also logs a native ERROR, so drift stays loud.

`Input` reads the frame's snapshot: `IsKeyDown` (held), `IsKeyPressed` (this frame), `IsKeyReleased`,
`MousePosition`, `MouseDelta`, `ScrollDelta`, `IsMouseButtonDown`, and the gamepad buttons and axes.
`LeftStick` and `RightStick` apply a
[radial dead zone](../../../../api/csharp/Conjure/Input.md#steer-without-stick-drift).
Bindings add `CursorMode`, `GamepadName(index)`, `Clipboard`, and `Input.Inject.*` (keys, buttons,
mouse moves, and gamepad events a script or a test feeds into the next frame).
`Clipboard` reads `""` when the clipboard is empty or
the system refused the read, on every platform; without a window it throws `NotSupportedException`.

## Saved data, the window, and quitting

`Save` keeps settings (`Set`, `GetBool`, `GetInt`, `GetFloat`, `GetString`, `Has`, `Delete`) and whole UTF-8 text files
(`WriteText`, `ReadText`). A getter takes the fallback for a missing value. The editor's Play saves under
`.conjure/play-data` in the project, an exported game under `Games/<project name>` in the player's configuration folder.
Changed settings are written at the frame's end, at most once a second, and at once when a scene loads or unloads and
when the game ends; `WriteText` writes its file at once and returns false when it cannot. `settings.json` is limited
to 1 MiB, a text file to 8 MiB. A file that cannot be read or written is a warning, never an exception. Calls from another
thread do nothing and return the fallback.

`GameWindow.Size`, `Title`, and `IsFullscreen` read and change the game's window, in logical units; `Screen` gives the
picture's pixels. A size set in fullscreen waits until the game leaves it. In the editor's Play the values start at the
project's, last until Stop, and never change the editor's window. `Application.Quit()` ends an exported game after the
script returns, and stops Play in the editor. `OnDestroy` still runs.
Fullscreen uses the monitor containing the window centre. For example, set `GameWindow.Size = (1280, 720)`
while fullscreen to request that window size on return, unless it already matches the current size.

`Rng` is one random stream for the game: it starts afresh with each Play, continues across a hot reload, and
`Rng.Seed(seed)` makes it repeat. `Ease` shapes a value from 0 to 1 and takes steps toward a goal.

## Rendering settings

`Rendering` holds the renderer's run-time settings, one value for every view, which a game's options menu sets above the
project's and the scene's. Today that is the [anti-aliasing](../../renderer/guides/rendering-a-frame.md#anti-aliasing):

```csharp
using Conjure;

public sealed class QualityOptions : ScriptBehaviour
{
    // The options menu's "High": 4x MSAA where the GPU has it, 2x otherwise, and FXAA.
    public void ApplyHigh()
    {
        int counts = Rendering.SupportedMsaaSampleCounts;    // bit value = sample count: 4 means 4x
        Rendering.AntiAliasing = new AntiAliasingSettings
        {
            MsaaSampleCount = (counts & 4) != 0 ? 4u : 2u,
            Post = PostAntiAliasing.Fxaa,
            FxaaSubpixel = 0.75f,
        };
    }
}
```

- `Rendering.AntiAliasing` reads the value in effect. Until a script sets it, that is the resolved anti-aliasing group
  of the last rendered frame: the project's `rendering.defaults.anti_aliasing`, or the winning `RenderSettingsData`
  that overrides the group. Setting it applies from the next frame and overrides both layers until it is set again;
  loading a scene keeps it, and nothing saves it, so a game keeps its own options and sets them at start-up. In the
  editor, stopping play ends it. While a
  script has set it, the anti-aliasing group `RenderSettings.Resolve` reports is the scene's, not the one in effect.
- `AntiAliasingSettings` has `MsaaSampleCount` (1 is off, then 2, 4 or 8), `Post` (`PostAntiAliasing.None` or `Fxaa`)
  and `FxaaSubpixel` (0 filters edges only, 1 is the softest). A sample count the GPU lacks renders with the largest
  one it has below it; the value you read back is the one you set.
- Setting a sample count other than 1, 2, 4 or 8, a `Post` outside the enum or an `FxaaSubpixel` that is not a number
  in [0, 1] throws `ArgumentOutOfRangeException` with the engine's message naming the field, and changes nothing.
- `Rendering.SupportedMsaaSampleCounts` is a mask of the counts the GPU supports, whose bit value is the count:
  `1 | 2 | 4 | 8` when all are. Bit 1 is always set.
- Without a renderer (rendering disabled) `AntiAliasing` reads `AntiAliasingSettings.Default` (1 sample, no filter,
  0.75), setting it changes nothing, and `SupportedMsaaSampleCounts` is 1.

> [!WARNING]
> `Rendering` is main-thread only, like the rest of the API. Called from elsewhere, each member asserts in Debug and
> Development builds and logs an error; `AntiAliasing` then throws `InvalidOperationException` and
> `SupportedMsaaSampleCounts` answers 1.

## Assets, scenes and prefabs

`AssetRef<T>` is a uuid plus a lazily bound slot: `Load(priority)`, `LoadBlocking()`, `Release()`, `IsValid`,
`IsLoaded`, `State`, `AssetRef<T>.Find(path)`; `T` is one of the asset tags (`PrefabAsset`, `SceneAsset`,
`AudioClipAsset`, `TextureAsset`, `MeshAsset`, `MaterialAsset`, `ModelAsset`, `EnvironmentAsset`,
`CollisionMeshAsset`). A public `AssetRef<T>` field is serialised as the uuid and bound when the
scene loads. `IsLoaded`, `State` and `Version` answer false, `Unloaded` and 0 for a null id or an asset no source knows,
and throw `NotSupportedException` when no asset manager runs. When the id names an asset of another type than `T`,
`IsLoaded` is false, while `State` and `Version` throw `ConjureNativeException` (`AssetTypeMismatch`). `IsLoaded` stays
true while an asset reloads, because the version before stays usable. The exception is a change of a native code module
that removed component values from the asset: `IsLoaded` is then false and `Instantiate` throws
`AssetNotLoadedException` until the asset was read again. `LoadBlocking` reads it at once. When a read fails, `State` is
`Failed` and `LoadBlocking` throws `AssetNotLoadedException` too. `Path` is `""` for an unknown id and throws
`NotSupportedException` in a cooked or exported game, which has no path table: use it for tooling and logs, not for
gameplay that must run in a shipped build. `Prefab` wraps `AssetRef<PrefabAsset>` and spawns the version available at the
call: `Instantiate(parent, local)`, `InstantiateMany(count, roots, parent)`, `Prefab.SourceOf(entity)`,
`IsInstanceRoot`. The static `Scene` class loads and unloads scene assets by path or reference
(`Load(path, additive)`, `Unload`, `IsLoaded`, `IsLoadPending`, `ActivePath`, `LoadedCount`, `LoadedPath(index)`, `EntityCount`,
`StructureVersion`, and `GetRoots`). The engine applies queued requests at `FRAME_BEGIN` once ready.
`ActivePath` follows the oldest loaded scene. A replacement retires the old scene records.
[`Scene.Keep`](../../scene/guides/scene-files-and-prefabs.md#keep-a-root-across-loads) lets a root
and its children survive that change. They still count towards `EntityCount`, which covers the whole world.

## Diagnostics and modules

`Diagnostics.Check(name, passed, detail)` records a verdict in the engine's check registry (C++ guide: [Export and
diagnostics](../../engine/guides/export-and-diagnostics.md)); the test harness and the feature-test scene read them
back. `Diagnostics.Stats` is the last frame's `FrameStats` (`FrameMs`, `SubmitMs`, `FixedSteps`, `JobsExecuted`,
`FrameMemoryHighWater`, `PhaseMs(EnginePhase)` or `PhaseMs(index)` with the index 0..9 of an `EnginePhase`, in execution
order `FrameBegin` to `FrameEnd`); `Diagnostics.LastError(out status)` reads the native last-error text.
`Modules.Registry` lists every discovered module as `ModuleInfo { Name, Version, State, Kind, FeatureFlags, IsLoaded }`;
it is read-only, loading is the editor's and the project's business.

`Diagnostics.Draw.Line`, `Box`, `Sphere` and `Text` draw in world space for one frame, or for `seconds`. They draw in
Debug and Development builds, the editor included, when a renderer runs, and do nothing in Distribution. Their arguments
are checked everywhere, also where nothing is drawn, and `ArgumentException` names the bad one:

- every vector and duration must be finite, and a duration or a radius at least 0;
- a box's rotation follows the rule of `Transform`: finite and longer than 1e-6, normalised when it is not of unit
  length. `default(Quaternion)` is refused; pass `Quaternion.Identity` for a box along the axes;
- every channel of a colour must be finite; values outside 0 to 1 are clamped.

## Data-oriented scopes

`ComponentQuery.Begin<T1, T2>()` locks the world and walks every chunk that holds the requested components:
`NextChunk(out ChunkView chunk)`, then `chunk.Get<T1>(0)`, `chunk.Get<T2>(1)` as `Span<T>` and `chunk.Entities`. Writes
through the spans are writes into the engine's memory, no copies. They are not checked: a `LocalTransform` written
through a span with a zero or non-finite rotation reaches the engine as it is, so start such values from
`LocalTransform.Identity`. `Get<T>(column)` throws `InvalidOperationException` when `T` is not the component requested
at that position of `Begin`, so a wrong type or index never reinterprets another component's memory. The scope ends with
`Dispose()` (a `using` block), which also flushes every structural request made meanwhile. The compiler keeps the query,
its chunks and their spans on the stack (no class field, box or capture), not inside the scope: a span taken before
`Dispose()` or a copy of the query must not be used after it. Doing so is undefined; outside Distribution the engine
overwrites the chunk views when the scope ends, which catches some of these mistakes, never all. `Begin` is available
inside `OnFixedUpdate`, `OnUpdate`, `OnLateUpdate`, the collision callbacks and the `OnCreate` / `OnDestroy` the end of
those phases runs; elsewhere (an `OnCreate` at scene start, frame end or a mode change) it throws
`InvalidOperationException` naming `NOT_IN_PHASE`.

```csharp
using (ComponentQuery query = ComponentQuery.Begin<LocalTransform, RigidBodyData>())
{
    while (query.NextChunk(out ChunkView chunk))
    {
        Span<LocalTransform> transforms = chunk.Get<LocalTransform>(0);
        for (int i = 0; i < chunk.Count; ++i)
        {
            transforms[i].Position.Y = MathF.Max(transforms[i].Position.Y, 0.0f);
        }
    }
}
```

> [!WARNING]
> Inside a scope `Entity.Create`, `Destroy`, `AddComponent`, `RemoveComponent`, `SetParent`, `Enabled` and
> `Prefab.Instantiate` are deferred to the end of the scope (the handles they return are valid at once); a
> `Duplicate()` cannot be deferred and throws `InvalidOperationException` (`STRUCTURE_LOCKED`). Deferred requests
> apply in call order and the getters keep answering the old state until then: `Enabled = false` then
> `Enabled = true` ends enabled, while `Enabled` reads its old value inside the scope. `SetParent` to the entity
> itself throws `ArgumentException` at once; a reparent the scene refuses when it is applied (a cycle, the depth
> limit) already returned and is logged as a warning.

## The game UI

The static `UI` class reaches the game UI's `GAME` context. For each UI document the editor generates a facade, a
`readonly struct` that implements `IUiContract<T>`: a `ContractHash` constant, one C# property per document property,
one `UiEvent<TArgs>` per event with its `TArgs` struct nested in the facade, `Instance` (the `UiInstance` it wraps)
and `IsValid`. `UI.Instances` gains one property per registration of the project's UI registry
([Game UI authoring and generated C#](../../../editor/editor/guides/game-ui-authoring.md) describes the generator;
the registry is in [Documents and registries](../../ui/guides/documents-and-registries.md)). The examples use
`GameplayHud`, the facade generated for the test fixture's document and committed in
`managed/Conjure.TestScripts/Generated/UI`, registered as `Hud`.

```csharp
using Conjure;

public sealed class PauseButton : ScriptBehaviour
{
    private UiSubscription _pause;

    protected override void OnStart()
    {
        GameplayHud hud = UI.Instances.Hud;      // one native lookup: keep the facade on a hot path
        UI.ShowScreen(hud);
        hud.Health = 80;                         // staged; the UI shows it from the next SYNC
        _pause = hud.PauseClicked.Subscribe(this, OnPauseClicked);
    }

    protected override void OnReload()
    {
        _pause = UI.Instances.Hud.PauseClicked.Subscribe(this, OnPauseClicked);   // a reload drops subscriptions
    }

    private void OnPauseClicked(in GameplayHud.PauseClickedArgs args)
    {
        Time.TimeScale = 0.0f;
    }
}
```

- `UI.Instances.Hud` calls `UI.Instances.Get<GameplayHud>("Hud"u8)` once per access. An unknown name
  yields an invalid facade. `IsValid` recognises a live instance with the facade's contract or a contract
  that extends it. A property access on a gone instance throws `UiInstanceNotAliveException`.
- A property setter stages the value; staged writes are published together at the start of the next `SYNC`, and a
  getter sees this frame's earlier writes at once. A property the UI writes (an `OUTPUT` member, such as
  `GameplayHud.Tint`) has only a getter; a write through `UiInstance` throws `UiReadOnlyException`. A `string` over
  64 KiB of UTF-8 throws `ArgumentException`, and `null` is stored as `""`.
- The generated member accessors pass the contract hash. A stale index gives
  `UiContractMismatchException` when the contract has changed. Generate the code again. Passing the wrong
  value kind directly to `UiInstance` gives `ConjureNativeException` (`KindMismatch`).
- Presentation uses the instance handle. `UI.ShowScreen(screen)` queues a new base and keeps the modals.
  `UI.PushModal(menu)` adds a level. `UI.Hide(document)` hides the base or closes that menu and the levels
  above it. The values survive. Game code decides when to change `Time.TimeScale`.
- `UI.PopModal()` returns false with nothing left to close. `UI.PopModal(expected)` returns false if that
  instance would no longer be on top. The check includes earlier requests in this frame. The native entry
  `ui_present` distinguishes a missing expected handle from an unconditional pop. The stack goes live at
  the next publication. See [Presenting Menus](../../ui/guides/running-game-ui.md#presenting-menus).
- `UI.CapturesPointer`, `UI.CapturesKeyboard`, and `UI.CapturesGamepad` read the frame block without a
  native call. The game UI router raises the last two flags together for navigation. They cover the whole
  game. A pad's axes, pointer moves, and key and button releases still reach `Input`. Use the flags to
  guard gameplay that reads held input. See [The Engine's Own Router](../../engine/guides/frame-layers-and-time.md#the-engines-own-router).

`UiEvent<TArgs>.Subscribe(script, handler)` returns a `UiSubscription`; the handler is a `UiHandler<TArgs>`, which
takes `in TArgs args`, valid only while it runs. `args.Info` is a `UiEventInfo`: the `Instance` that raised the event,
the `Player` (0 to 3, or 255 when no one player's UI raised it) and the `Method` (`UiChangeMethod.DIRECT` for a click,
`SCRIPT` for a change a Game script wrote). The rules:

- The handler runs for each occurrence in the next `UPDATE`, before the scripts' `OnUpdate`, whether the subscribing
  script is active or not. The C++ side of that order is in
  [Scripts, components and the runtime](../../scripting/guides/scripts-and-components.md#game-ui-events).
- `Dispose()` ends it, and an occurrence already taken this frame is skipped; disposing again, or after the instance
  or the subscribing script went, does nothing. Destroying the subscribing script or the instance ends it too.
  `IsActive` is true while the handler still runs for new occurrences.
- Three strikes: a handler that throws logs one ERROR per throw, and after the third throw in a row it is disabled
  for this subscription only, with one WARN; a run that returns resets the count.
- A hot reload drops every subscription, so a script that wants its events after a reload subscribes again in
  `OnReload`, as above.
- `Subscribe` throws `UiInstanceNotAliveException` for a gone instance, `UiContractMismatchException` for a facade
  older than its document and `InvalidOperationException` for a script that is destroyed. Main thread only, like the
  rest of the API.

### Float Changes And Control Edits

The generator supplies a Changed event for each exposed float. In `GameFlow.cs`,
`UI.Instances.Settings.VolumeChanged` passes `SettingsMenu.VolumeChangedArgs` with `Previous`, `Current`,
and `Info`. The member index is the property's. Several writes before publication can produce one change,
or none if the final value equals the original. A handler sees a script write as `SCRIPT`, even if a slider
also displays the property. A direct edit uses `DIRECT` and identifies the player.

A document's slider route is separate. `user_value_edited` runs for a successful player change. A converted
`value_changed` follows the clamped result. If two inputs to a ratio changed, different methods give
`INDIRECT`, and different players give 255. A shared method or player survives independently. A script can
store NaN while the slider shows its minimum. See [Slider Writes](../../ui/guides/store-and-values.md#slider-writes).

The public `UiEvent<TArgs>(instance, contractHash, member)` constructor also accepts a property index with
an argument type implementing `IUiEventArgs<T>`. Read the payload for that property's kind.

## Hot reload

In a normal window the editor builds changed scripts at opening and after a quiet second while editing.
During Play use Compile scripts to request a reload. For automation, [compile and reload the project
scripts](../../../editor/editor/guides/ai-protocol.md#working-with-script-assets). The editor checks its own
build and ignores an IDE's output.

The runtime loads the replacement assembly and stages its classes first. If loading fails, the old game keeps
running. Otherwise the runtime ends every timer, saves the serialised fields, destroys the old instances without
`OnDisable` or `OnDestroy`, unloads the old assembly and recreates the instances with their saved fields.

An instance whose `OnCreate` completed gets `OnReload` and skips `OnEnable`. One whose creation was queued or
whose `OnCreate` threw gets `OnCreate`. An attempted `OnStart` never repeats. A class that vanished keeps its
field JSON for a later build. Private, non-serialised fields start at their initial values and the old
[game UI subscriptions](#the-game-ui) are dropped. Plugin assemblies share the game load context, so a plugin
that keeps a reference alive can prevent unloading.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Member (short) | Purpose |
|---|---|
| `ScriptBehaviour`: `OnCreate`, `OnStart`, `OnFixedUpdate(float)`, `OnUpdate(float)`, `OnLateUpdate(float)`, `OnDestroy`, `OnCollisionEnter/Exit(in Collision)`, `OnTriggerEnter/Stay/Exit(Entity)` | the callbacks |
| `ScriptBehaviour.OnEnable` | when the script becomes active: right after `OnCreate` when the script is switched on and its entity active, and each time it becomes active again; not after `OnReload` |
| `ScriptBehaviour.OnDisable` | when the script, the entity, or an ancestor is switched off, at the end of that phase, and before `OnDestroy` when an active script is destroyed; not on a hot reload |
| `ScriptBehaviour.OnReload` | on each instance a hot reload recreated, in place of `OnCreate`, after its serialised fields were restored; `OnEnable` and `OnStart` do not run again |
| `ScriptBehaviour.OnCollisionStay(in Collision)` | every fixed step a solid contact persists after `OnCollisionEnter` (impulse 0); not for triggers, and only while some loaded script overrides it |
| `ScriptBehaviour.Enabled`, `IsActive`, `SetComponentEnabled<T>(bool)`, `IsComponentEnabled<T>()` | switches |
| `ScriptBehaviour.After(float, Action, bool)`, `Every(float, Action, bool)`, `Timer` (`IsRunning`, `Stop`) | timers |
| `Entity`: `Create`, `Find`, `FindByGuid`, `FindByTag`, `FindByLayer`, `CreateMany`, `IsAlive`, `Name`, `Destroy`, `AddScript<T>`, `GetScript<T>`, component accessors, `Parent`, `Root`, `Enabled`, `Tag`, `Layer`, `Guid`, `Duplicate` | entities |
| `Transform`: `Position`, `Rotation`, `Scale`, `Local`, `World`, `WorldMatrix`, `Forward/Right/Up`, `SetParent`, `GetChildren`, `Translate`, `Rotate`, `LookAt`, `Interpolated`; `TransformData` | transforms |
| `Rigidbody`, `ForceMode`, `CharacterController`, `Physics`, `QueryFlags`, `LayerMask`, `RaycastHit` | physics |
| `MeshRenderer`, `Camera`, `Rendering`, `RenderSettings` | what is drawn |
| `Save`, `Application`, `GameWindow`, `Screen`, `Rng`, `Ease` | saved data, the game and its window, helpers |
| `AudioSource`, `Audio` | audio |
| `Input` (+ `Input.Inject`, `ButtonAction`), `Key`, `MouseButton`, `GamepadButton`, `GamepadAxis`, `CursorMode` | input |
| `AssetRef<T>`, `AssetId`, `AssetState`, `AssetLoadPriority`, the asset tags, `Prefab`, `Scene` | assets, scenes, prefabs |
| `Diagnostics`, `FrameStats`, `EnginePhase`, `Modules.Registry`, `ModuleInfo`, `Log`, `Time` | diagnostics and services |
| `ComponentQuery`, `ChunkView`, `ComponentType<T>` | the DOD escape hatch |
| `UI` (`Instances`, `ShowScreen<T>(in T)`, `PushModal<T>(in T)`, `PopModal()`, `PopModal<T>(in T)`, `Hide<T>(in T)`, `CapturesPointer`, `CapturesKeyboard`, `CapturesGamepad`), `UiInstances` (`Get<T>(ReadOnlySpan<byte>)`), `IUiContract<T>`, `UiInstance` (`IsAlive`, `Matches`, `Get`/`Set` + `Boolean`, `Int32`, `Single`, `Color`, `String`, `Asset`) | the game UI's instances and values |
| `UiEvent<TArgs>` (`Subscribe(ScriptBehaviour, UiHandler<TArgs>)`), `UiHandler<TArgs>`, `IUiEventArgs<T>`, `UiEventInfo`, `UiChangeMethod`, `UiSubscription` (`IsActive`, `Dispose`) | the game UI's events |
| `UiReadOnlyException`, `UiInstanceNotAliveException`, `UiContractMismatchException` | the game UI's failures |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Scripting from C#: the bindings](index.md), [The native table](native-table.md)
- C++ guide: [Scripts, components and the runtime](../../scripting/guides/scripts-and-components.md), [Hosting, the native API and hot reload](../../scripting/guides/hosting-and-hot-reload.md)
- C++ guide: [Bodies, colliders and characters](../../physics/guides/bodies-and-colliders.md), [Playing sounds](../../audio/guides/playing-sounds.md), [Scene files, prefabs and snapshots](../../scene/guides/scene-files-and-prefabs.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
