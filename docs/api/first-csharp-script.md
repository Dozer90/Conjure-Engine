[Create with Conjure](index.md)

# Your first C# script
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
This page is for you once you have a project open with an entity in its scene and know your way around the editor.
By the end you will have written a C# script, attached it to that entity, steered the entity with the keyboard while
the game plays, tuned its speed in the Inspector, and changed the code while the game was running.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Before you start

### Install the .NET SDK

Conjure builds your scripts with the .NET SDK and runs them on the .NET runtime that comes with it. You need the
**.NET SDK 10.0.100 or later**.

1. Download the .NET 10 SDK from Microsoft's page, <https://dotnet.microsoft.com/download/dotnet/10.0>, and install
   it.
2. Open a terminal and run `dotnet --version`. It should print `10.0.100` or a later version.
3. If the editor was open while you installed, close it and start it again.

Without the SDK, your scripts can't be compiled, and a message with `no usable .NET SDK` names the version you need and
the download page. As long as no earlier build of them is loaded, Play then runs your scene without the scripts, and
the Console says so. Without the .NET runtime, the editor starts but can't run scripts: the Console shows a
warning that says `scripts can't run`, and **Attach Script...** stays greyed. You can still open and save your scenes.
Their scripts and the values you set on them stay as they are.

### Where your scripts live

Every `.cs` file in your project's `assets` folder is a script, in whichever folder you put it. The **Assets** panel
shows it as a **Script**. Only these files are compiled into your game.

| What | Where |
|---|---|
| your scripts | anywhere under `assets/`; **Create** > **Script...** suggests `assets/scripts/` for a new one |
| the C# project the editor builds | `Game.csproj` in the project's folder, beside your project's `.cnjr` file; the editor writes it when it is missing |
| Conjure's C# libraries | `Conjure.Managed.dll` and `Conjure.Ui.dll`, in the `managed` folder beside the Conjure editor; `Game.csproj` references both |
| what a build writes | `.conjure/scripts/`, which you can leave alone: the editor makes it again |

You can move a script to another folder under `assets/`, or rename its file: your entities keep it, because they know
it by the name of its class. Moving it out of `assets/` takes it out of your game, and the entities that use it show
[Missing Script](#missing-script). The Console names a `.cs` file that lies directly in the project's folder, or in a
`scripts` folder beside `assets`:

```text
Door.cs is outside assets, so it isn't compiled.
```

A project from an older version of Conjure keeps its scripts in such a `scripts` folder. [Moving an older
project](#moving-an-older-project) says how they get into `assets`.

Leave `Game.csproj` as the editor wrote it, except to add what your scripts use:

- **A NuGet library** can be a `PackageReference`. When the editor builds your scripts for Play or export, it sets
  `EnableDynamicLoading` to `true` so the package assemblies go beside the scripts. Older projects need
  no edit for this, even if `Game.csproj` sets it to `false`.
- **A DLL** is fine too, as a `Reference`.
- **Another C# project** is refused. Put its scripts into `assets/`, or reference its DLL.
- **A `.cs` file from outside `assets/`** is refused, also when a package brings it. The message names the file and what
  adds it.

After a refused build your scripts stay as they were at the last build that worked.

### A code editor

You write scripts in a code editor of your choice. The Conjure editor creates script files, builds them and opens them
for you: double-click a script in the Assets panel, or right-click it and choose **Open script**. The file opens in the
program your system uses for `.cs` files. **Show in folder**, in the same menu, shows where the file is. Once a script
is attached to an entity, you can double-click its name in the Inspector too, or right-click it for **Open Script** and
**Open in Explorer**. When no program is set, Windows asks you to choose one; on Linux and macOS, set one in your
system.

> [!NOTE]
> Your code editor learns where Conjure's C# libraries are when the Conjure editor compiles the project for the first
> time on this computer. Until then it may mark the `Conjure` names as unknown, or say **Open the project in the Conjure
> editor once**. Do that after you copied a project from somewhere else, too. A build in your code editor writes its own
> `bin` and `obj` folders beside `Game.csproj`. Conjure doesn't use them.

## Create a script

### New script

1. Choose **Assets** > **Create** > **Script...**. The menu item needs an open project.
2. In **Name**, type a C# class name, such as `Mover`. It may hold letters, digits and underscores, and must not
   start with a digit.
3. **Location** is the folder the script goes into, `assets/scripts` at first. Click it to choose another folder under
   `assets`, or to make a new one.
4. Leave **Template** on **Behaviour**, a script that already moves its entity. **Empty** gives you a class with
   nothing in it.
5. Choose **Create**.

<!-- screenshot: first-csharp-script/new-script-dialog: the New Script dialog with Mover typed in Name, Location showing assets / scripts, and Template set to Behaviour; a new project whose open scene holds an entity named Player with a Sprite component and an entity named Camera with a Camera component, nothing selected, Assets > Create > Script... clicked and Mover typed; Midnight theme, 100 % scale -->
![The New Script dialog with Mover typed in Name](images/first-csharp-script/new-script-dialog.jxl)

The editor writes `assets/scripts/Mover.cs`. With your first script it also writes `Game.csproj`. While the name is
not a class name, or the folder already has a script of that name, **Create** stays greyed and the dialog says why.
Ctrl+Z straight after **Create** deletes the new file again.

### What the file holds

The **Behaviour** template, created with the name `Mover`, gives you this file:

```csharp
using System.Numerics;
using Conjure;

namespace Game;

/// <summary>
/// Mover: a script behaviour. Public fields and [SerializeField] fields are saved with the scene.
/// </summary>
public sealed class Mover : ScriptBehaviour
{
    [Tooltip("Units per second")]
    [Range(0.0, 20.0)]
    public float Speed = 5.0f;

    protected override void OnCreate()
    {
        Log.Info("Mover created on entity " + Entity);
    }

    protected override void OnUpdate(float deltaTime)
    {
        Vector3 step = Transform.Forward * (Speed * deltaTime);
        Transform.Translate(step);
    }
}
```

- `using Conjure;` brings in Conjure's C# API. `using System.Numerics;` brings in `Vector3` and `Quaternion`, the
  vector types Conjure uses.
- `namespace Game;` puts the class in the `Game` namespace, where **Create** > **Script...** puts every script. The
  editor names the script by its full name, `Game.Mover`.
- A script is a class that derives from `ScriptBehaviour`. It needs no attribute. It must not be abstract, and it
  needs a public constructor without parameters, which C# gives you when you write no constructor.
- `Speed` is a field you can change in the Inspector ([Fields in the Inspector](#fields-in-the-inspector)).
- `OnCreate` and `OnUpdate` are lifecycle methods: Conjure calls them while the game plays
  ([Make it move](#make-it-move)).

Keep one script class in each file, with the file named after the class. To add a script without the dialog, save a
new `.cs` file anywhere under `assets/` from your code editor, or drop one on the Assets panel.

### What the project expects

Your scripts are built as C# 14 for .NET 10, with these settings:

- **Warnings are errors.** An unused variable or a possible null stops the build, just as a typo does.
- **Nullable reference types are on.** Give every `string` field a value, such as `""`.
- **No implicit `using` lines.** Write `using System;`, `using System.Numerics;` and `using Conjure;` yourself when
  a file needs them.

## Make it move

### The lifecycle methods

Your scripts run only while the game plays. While you edit the scene, nothing in them runs, not even `OnCreate`.
When you press Play, Conjure creates an instance of each script on each entity and calls the methods you override:

| Method | When it runs |
|---|---|
| `OnCreate()` | Once, when the instance is created: as play starts, or when the entity appears during play. |
| `OnEnable()` | When the script becomes active: right after `OnCreate` if it, its entity, and the entity's parents are switched on, and each time it becomes active again. |
| `OnStart()` | Once, before the first `OnFixedUpdate` or `OnUpdate` of the instance. |
| `OnFixedUpdate(float fixedDeltaTime)` | Once per fixed step, just before physics moves: 60 steps a second by default, so none, one or several in a frame. |
| `OnUpdate(float deltaTime)` | Once per frame. |
| `OnLateUpdate(float deltaTime)` | Once per frame, after every script's `OnUpdate`. |
| `OnDisable()` | When the script, its entity, or one of the entity's parents is switched off, and before `OnDestroy`. |
| `OnDestroy()` | Once, when the entity is destroyed, the script is removed or play stops. |
| `OnReload()` | After you rebuild your scripts during play, in place of `OnCreate` ([Change it while it runs](#change-it-while-it-runs)). |

Each frame runs the fixed steps first, then `OnUpdate` on every script, then `OnLateUpdate` on every script. Write
each one as `protected override void`, with the parameters shown. Physics also calls `OnCollisionEnter`,
`OnCollisionStay`, `OnCollisionExit`, `OnTriggerEnter`, `OnTriggerStay`,
and `OnTriggerExit` when it has contacts to report. Try [making a pickup](triggers.md) or
[charging a player on a pad](csharp/Conjure/ScriptBehaviour.md#charge-while-inside-a-trigger).

### Reading time

Move by an amount per second, times the length of the frame, so your entity moves at the same speed however fast the
game runs. The `deltaTime` parameter of `OnUpdate` is the length of this frame in seconds. Anywhere in your script,
`Time.DeltaTime` gives the same value, `Time.FixedDeltaTime` the length of a fixed step and `Time.TimeScale` how
much faster or slower than real time the game runs.

You can set `Time.TimeScale` too: `0.5` for slow motion, `0` to pause the game. At `0`, `deltaTime` is `0` and no
fixed step runs, but `OnUpdate` still runs, so a pause menu keeps working. Time it with `Time.UnscaledDeltaTime`,
the real length of the frame, which keeps moving while the game is paused. A new scale applies from the next frame;
reading `Time.TimeScale` straight after setting it already gives the new value. In the editor, **Play** and
**Stop** put the project's time scale back. A negative value, or one that is not a number or infinite, throws
`ArgumentOutOfRangeException` and changes nothing.

To call a method later, use a timer: `After(0.5f, Jump);` calls your method `Jump` once, half a second from now, and
`Every(1.0f, Spawn);` calls `Spawn` once a second. Both follow the game's time, so they wait while it is paused; add
`unscaled: true` for real time. Both return a `Timer`, whose `Stop()` cancels the call. Start timers in `OnCreate` or
later. Rebuilding your scripts during play ends them, so start them again in `OnReload`.

For a repeatable dice roll, call `Rng.Seed(42)` once at the start of the game and `Rng.Range(1, 7)` for
each roll. The upper limit is excluded. All scripts share the sequence, so keep the order of the calls
the same when you replay a game.

### Moving the transform

The `Transform` of a script is the transform of its entity:

| Member | What it does |
|---|---|
| `Position`, `Rotation`, `Scale` | the entity's place, turn and size relative to its parent, or to the world when it has none |
| `Local` | the position, rotation and scale together, as one `TransformData` |
| `Forward`, `Right`, `Up` | the entity's own axes: forward is its -Z axis, right +X, up +Y |
| `Translate(Vector3 delta)` | moves the position by `delta` |
| `Rotate(Quaternion rotation)` | turns the entity by `rotation` |
| `LookAt(Vector3 target)` | turns the entity so its forward axis points at `target` |

Conjure's world has Y pointing up, X to the right and -Z forward.

To move a point at two metres per second, use
`Ease.MoveTowards(current, target, 2f * deltaTime)`. It returns the target when it gets there.
For a soft stop with `Ease.SmoothDamp`, keep the velocity in a field between updates.

> [!WARNING]
> `Transform.Position = Vector3.Zero;` does not compile (error CS1612). Copy the transform to a local variable
> first, then set the property on the copy: `Transform transform = Transform;` then
> `transform.Position = Vector3.Zero;`. Methods such as `Transform.Translate(...)` need no copy.

To set a whole pose, start from `TransformData.Identity`, which sits at the origin, unturned and at full size, and
change what you need:

```csharp
TransformData pose = TransformData.Identity;
pose.Position = new Vector3(0.0f, 1.0f, 0.0f);
Transform transform = Transform;
transform.Local = pose;
```

A `new TransformData()` has a rotation of all zeros, which is no rotation at all, and Conjure refuses it. Conjure checks
the position, rotation and size of every pose you set through `Transform`: each number must be an ordinary one, not
infinity or NaN, and a rotation must not be all zeros or so close to them that it points nowhere. A value it refuses
throws an exception and changes nothing ([Exceptions while playing](#exceptions-while-playing)). Any other rotation is
accepted, and Conjure scales it back to length 1 for you when its length is off by more than about 0.1 %.

### Steering with the keyboard

`Input` tells you which keys are down in this frame:

| Method | True when |
|---|---|
| `Input.IsKeyDown(Key.W)` | the key is down, including the frame it was pressed in |
| `Input.IsKeyPressed(Key.W)` | the key went down in this frame |
| `Input.IsKeyReleased(Key.W)` | the key came up in this frame |
| `Input.IsKeyHeld(Key.W)` | the key is down and was already down in the frame before |

`Key` names every key: `Key.A` to `Key.Z`, `Key.Num0` to `Key.Num9`, `Key.Space`, `Key.Enter`, `Key.Escape`,
`Key.LeftShift`, the arrow keys `Key.Left`, `Key.Right`, `Key.Up` and `Key.Down`, and more. For the mouse there are
`Input.MousePosition`, `Input.MouseDelta` and `Input.IsMouseButtonDown(MouseButton.Left)`. For gamepads there are
`Input.GamepadAxis(0, GamepadAxis.LeftX)` and `Input.IsGamepadButtonDown(0, ...)`.
To stop a resting stick from moving your player,
[give the stick a dead zone](csharp/Conjure/Input.md#steer-without-stick-drift).

In `OnFixedUpdate`, a quick tap can give you both a press and a release in the first step after the tap.
Check `Input.IsKeyPressed(Key.Space)` for a jump. `Input.IsKeyDown(Key.Space)` can already be false.

Replace the contents of `assets/scripts/Mover.cs` with this script. W and S move the entity forwards and backwards, and A
and D turn it left and right:

```csharp
using System;
using System.Numerics;
using Conjure;

namespace Game;

public sealed class Mover : ScriptBehaviour
{
    public float Speed = 5.0f;          // units per second
    public float TurnSpeed = 120.0f;    // degrees per second

    protected override void OnStart()
    {
        Log.Info("Mover started on " + Entity.Name);
    }

    protected override void OnUpdate(float deltaTime)
    {
        float move = Axis(Key.W, Key.S);
        float turn = Axis(Key.A, Key.D);
        float radians = turn * TurnSpeed * MathF.PI / 180.0f * deltaTime;
        Transform.Rotate(Quaternion.CreateFromAxisAngle(Vector3.UnitY, radians));
        Transform.Translate(Transform.Forward * (move * Speed * deltaTime));
    }

    private static float Axis(Key positive, Key negative)
    {
        float value = 0.0f;
        if (Input.IsKeyDown(positive))
        {
            value += 1.0f;
        }
        if (Input.IsKeyDown(negative))
        {
            value -= 1.0f;
        }
        return value;
    }
}
```

- `OnStart` writes a line to the [Console](editor-tour.md#console) with `Log.Info`. To find it, press
  Ctrl+F in the Console and type `Mover started`. The search stays open in a wide panel and slides open
  in a narrow one. Clear the search afterwards so you can see warnings from `Log.Warn` and errors
  from `Log.Error` too.
- `OnUpdate` turns the entity about the up axis, then moves it along its own forward axis, so it always drives the
  way it faces.

### Pushing a physics body

An entity with a **Rigid body** and a collider moves by itself, and a script pushes it with `AddForce`. The mode says
what your vector means:

| Mode | Your vector is |
|---|---|
| `ForceMode.Force` | a force over the next fixed step; heavier bodies speed up less |
| `ForceMode.Impulse` | a single hit; heavier bodies speed up less |
| `ForceMode.Acceleration` | an acceleration over the next fixed step, the same for every mass |
| `ForceMode.VelocityChange` | a change of speed in metres per second, the same for every mass |

```csharp
new Rigidbody(Entity).AddForce(Vector3.UnitY * 5.0f, ForceMode.VelocityChange);   // jump at 5 m/s
```

The push takes effect at the next fixed step. It works in the frame that creates the body too, so a script can throw
something the moment it spawns it, and with **Mass** at 0, where the collider supplies the mass. `AddForceAtPosition`
pushes at a point in the world: away from the body's centre, the push turns the body as well.

### Spawning a prefab

`Prefab.Find` finds a prefab by its path, and `Instantiate` puts a copy into the scene. A prefab has to be loaded first:

```csharp
private Prefab _coin;

protected override void OnCreate()
{
    LoadCoin();
}

protected override void OnReload()
{
    LoadCoin();   // you compiled your scripts during play: _coin is empty again
}

private void LoadCoin()
{
    _coin = Prefab.Find("assets://prefabs/coin.prefab.json");
    if (_coin.IsValid)
    {
        _coin.Load();
    }
    else
    {
        Log.Warn("There is no coin prefab.");
    }
}

protected override void OnUpdate(float deltaTime)
{
    if (_coin.IsLoaded && Input.IsKeyPressed(Key.Space))
    {
        _coin.Instantiate();
    }
}
```

`IsLoaded` says whether you can spawn the prefab now. If you change the prefab while the game plays, it stays true: a
spawn uses the old version until the new one is ready, then the new one. Copies already in the scene stay as they are.
It can be false for a moment after a plugin with native code was rebuilt, so check it before each spawn.

When you replace `MeshRenderer.Mesh` or call `SetMaterial` on a mesh renderer, the object can keep showing
its old mesh or material while the replacement loads. Use material slots 0 to 7. Switching off the renderer
cancels a waiting replacement.

> [!WARNING]
> A complete path like the coin's above brings its prefab into the export. If your script builds the path
> while the game runs, add each prefab it can load to [Always Export](project-settings.md#assets).

### Switching scripts and components off

Every script and most components have a switch of their own, the checkbox in their Inspector header. Your code can set
it too, and what you switch off keeps its values:

```csharp
Enabled = false;                                    // this script stops updating
SetComponentEnabled<Light>(false);                  // the light of this entity goes out
door.SetComponentEnabled<BoxColliderData>(false);   // door, another entity, no longer blocks the way
```

`Light` and `BoxColliderData` need `using Conjure.Components;`. A script that is off gets no updates, timers, or
collisions, so leave it to another script to switch it on again. To switch a whole entity with its children, set the
`Enabled` of the entity.

### Saving data

`Save` keeps what the player should find again in the next game, such as a best score or the volume:

```csharp
int best = Save.GetInt("best", 0);      // 0 while nothing is saved under "best"
if (score > best)
{
    Save.Set("best", score);
}
```

- **A setting** is a `bool`, an `int`, a `float`, or a `string` under a name of your choice. `GetBool`, `GetInt`,
  `GetFloat`, and `GetString` return your fallback for an absent or incompatible value. `GetFloat` also reads
  integers, and `GetInt` accepts a whole number like `3.0f` if it fits. `Has` checks for a key and `Delete`
  forgets it. Keep the whole settings file within 1 MiB.
- **A level the player built** can go in its own UTF-8 text file of up to 8 MiB. Give it a plain file name
  without a folder. Check the result of `Save.WriteText("map.json", text)` before telling the player the save
  worked. `Save.ReadText("map.json", "{}")` returns `"{}"` if the file is missing or unreadable.

Call `Save` on the main thread, for example in `OnUpdate`. Conjure writes changed settings together and
tries again when the game ends. It reads settings once. If two copies of the game save, the last one to
write wins. If Conjure cannot read the settings, it uses your defaults and sets the old file aside as
`settings.damaged.json` before replacing it.

#### Showing “Saved” at a Checkpoint

`Save.GetInt("best")` sees a new score as soon as you call `Save.Set`, even if the disk is full.
Before you show “Saved”, call `Save.TryFlush` on the main thread. It writes all pending settings
together and waits for the result. Use it at a checkpoint or when the player chooses **Save**.
Calling it every frame can slow the game down.

Add this method inside your script. After setting the score, call `ConfirmSave()` and use the
returned text for your save message.

```csharp
private static string ConfirmSave()
{
    return Save.TryFlush(out string reason) ? "Saved" : $"Could not save. {reason}";
}
```

If the write fails, the game keeps the changes in memory. Offer **Retry** and call `ConfirmSave()`
again. You can do this immediately, even if the score has stayed the same. The next attempt includes
any changes made since the failure. If you quit before a write succeeds, you can lose those changes.

`Save.TryFlush` confirms settings only. For a separate text file, check the result of
`Save.WriteText` when you write it.

With nothing pending, `TryFlush` usually returns `true` with an empty reason without checking the
disk again. If Conjure skipped the settings file because it could not read it, for example because
the file exceeded 1 MiB, the same call returns `false` and leaves the file alone.

#### Where the files go

Play keeps its files in `.conjure/play-data` inside the project. To try the game as a new player, stop Play
and move that folder aside. Exported games use the player's own folder and share saved data by project name.
Renaming the project starts a new set of saves.

## Fields in the Inspector

### Which fields you see

A field of your script is saved with the scene and shown in the Inspector when it is:

- **public**, or
- **private and marked `[SerializeField]`**.

A field is left out when it is `static`, `readonly` or `const`, or marked `[NonSerialized]`. Properties are left out
too. This script shows each case:

```csharp
using System;
using System.Numerics;
using Conjure;

namespace Game;

public sealed class Mover : ScriptBehaviour
{
    // Public fields: saved with the scene and shown in the Inspector.
    public float Speed = 5.0f;
    public bool CanMove = true;
    public string Title = "Hero";
    public Vector3 StartOffset = Vector3.Zero;

    [SerializeField]
    private float _turnSpeed = 120.0f;  // private, but [SerializeField]: saved and shown

    // Neither saved nor shown: a [NonSerialized] field and a plain private one.
    [NonSerialized]
    public float Travelled;
    private int _framesMoved;

    protected override void OnStart()
    {
        Transform transform = Transform;    // copy it to a local before you set a property
        transform.Position += StartOffset;
        Log.Info(Title + " turns at " + _turnSpeed + " degrees a second");
    }

    protected override void OnUpdate(float deltaTime)
    {
        if (CanMove)
        {
            Transform.Translate(Transform.Forward * (Speed * deltaTime));
            Travelled += Speed * deltaTime;
            ++_framesMoved;
        }
    }
}
```

The Inspector labels each field in plain words: `CanMove` is **Can move**, `StartOffset` **Start offset** and
`_turnSpeed` **Turn speed**.

### The types you can use

| C# type | In the Inspector |
|---|---|
| `bool` | a checkbox |
| `int`, `long` | a whole-number field |
| `float`, `double` | a number field |
| `string` | a text field |
| `Vector2`, `Vector3`, `Vector4` | one number field for each component |
| `Quaternion`, `Color` | four number fields |
| an enum | a drop-down with the names, or a checkbox for each when the enum has `[Flags]` |
| `LayerMask` | a checkbox for each collision layer, with its number and name |
| `Entity` | a slot: choose an entity in it, or drag one onto it from the Hierarchy |
| `AssetRef<T>` | a slot for an asset of that type, as in [the other components](editor-tour.md#inspector) |
| a `List<T>` or an array of these | a group with one row for each item |

An enum backed by `long` or `ulong` is not saved. A field of any other type is not saved, and the Console says so in a
line such as `Game.Mover.Pose has an unsupported field type Matrix4x4; not serialised`.

A field marked `[HideInInspector]` is saved but never listed. Hover over a field's name to read its
`[Tooltip("...")]`.

Use `[Range(min, max)]` on an `int`, `long`, `float`, or `double` to limit edits in the Inspector. It also works on
the numbers in a list. Drag the slider beside the value, or press Left or Right with the field selected.
Press Escape during a drag to put the old value back. Click the number to type, even when the Inspector is
too narrow for the slider.

A value outside the range stays as it is until you edit it. Your script can still assign one.

### Group Fields and Edit Lists

Put `[Category("Movement")]` on each field you want under **Movement**. Try these two fields together
inside a new script with `using Conjure;` and `using System.Collections.Generic;` at the top.

```csharp
[Category("Movement")]
public float Speed = 5.0f;

[Category("Movement")]
[Range(0, 10)]
[Tooltip("Seconds to wait at each stop.")]
public List<float> Delays = new() { 1.0f, 2.0f };
```

After you compile, select an entity with the script. Click **Movement** to fold or reopen the group.
The Inspector keeps your field order. A field without a category, or with an empty name in
`[Category("")]`, ends the group. Repeating **Movement** later starts another group.
If a value changes during Play, you can still see its dot on the closed heading.

**Delays** starts with two items. Hover over an item for the hint. Each delay has its own slider
from 0 to 10 seconds. Lists and arrays use the same controls.

- Click **Add** to append an item. For **Delays**, the new number starts at zero. Type a value and
  press Enter. Text starts empty, a checkbox starts off, and a reference starts with an empty slot.
- Drag the grip beside an item's number. The line shows where the item will land. Hold near the top
  or bottom to scroll, or press Escape to cancel.
- Click the bin (**Remove Item**) to delete a row. In an asset list, **×** clears the slot and keeps
  the row. Drag a matching asset from **Assets** onto a slot to replace it or onto **Add** to append it.
  **Add** lights up when it can take the asset.
- For a list of entities, drag an object from the **Hierarchy** onto **Add** or the list heading to
  append it. Dropping on a folded heading keeps it folded.
- Right-click the list name for **Copy value**, **Paste value**, and **Reset to default**.
  These act on the whole list.
- Right-click an item number such as `[0]` for **Copy value**, **Paste value**, or **Reset to default**
  on just that item. Reset uses the script's default at that position or, if there isn't one, the
  value **Add** gives you. You can also Shift+right-click a number to copy the item and Shift+click
  another number to paste it there.

With several entities selected, you edit the list on all of them, as long as their lists are the same.
Lists that differ [show a dash](editor-tour.md#editing-several-entities) instead of their items. Outside
Play, one Undo reverses one addition, removal, or move.

During Play, [pin a value](#tune-values-and-keep-them) to keep it after Stop. Pin the list's own row
to keep an addition, a removal, or a move. If you move or remove a pinned item, or shift its position
by moving or removing another item, the Inspector pins the whole list. The same happens if pasting or
resetting the list removes a pinned item. Adding an item leaves existing pins alone.

### When An Asset Loads

An asset you pick for an `AssetRef<T>` field can take time to load before `OnCreate`. A list of prefabs
can bring in the assets their scripts use too. To defer a large asset, leave the field empty, assign it
when the game needs it, and check `IsLoaded` before using it. A change during play can take several frames.
A scene reference is different. Even in a list or inside a prefab it waits for a scene load request.

The [export](exporting.md#what-goes-into-the-pack) can include a file even when it loads later. If you construct
its path at run time, add it to **Project Settings > Assets > Always Export**.

### When the Inspector shows them

Select the entity and find the script's section in the Inspector, titled with the class name, such as **Mover**, and
tagged with its namespace, **Game**. It lists the fields in the order of your code.

- **While the game plays or is paused**, the section lists every field with its value at that moment.
- **While you edit**, the section lists every field too: with this entity's own value where you set one, else with the
  value written in the code, such as `5.0f` for `Speed`.

A script without any field to list says **No fields.** When the script is not compiled yet, a note above the fields says
so. When its file has an error, the header is marked, and an **Open Script** button beneath it opens the file. Once
[your scripts compile](#compile-your-scripts), the fields are as they are in your code. A section titled **Missing
Script** has lost its script: [Missing Script](#missing-script) says how to get it back.

<!-- screenshot: first-csharp-script/inspector-script-fields: the Inspector's Mover section alone, Player selected, listing Speed, Can move, Title, Start offset and Turn speed with their values; assets/scripts/Mover.cs holding the field example of this page, compiled and attached to Player, F5 pressed, then Pause clicked; Midnight theme, 100 % scale -->
![The Inspector's Mover section listing the script's fields](images/first-csharp-script/inspector-script-fields.jxl)

### Changing a value

- **A number:** drag left or right on the field to change it, or click it to type a value and press Enter.
- **A checkbox:** click it.
- **Text:** click the field and type.

A field you change while you edit becomes this entity's own starting value. Save the scene with Ctrl+S to keep it. You
can also find the right value while the game plays, and [keep it](#tune-values-and-keep-them).

An entity's own value wins over the value in the code. If you later change `Speed = 5.0f` in the code, entities with
their own **Speed** keep it, and all others start from the new value. To make a field follow the code again,
right-click its row and choose **Reset to default**. Typing the code's value into the field does not do that: the
entity then has its own value, which happens to be the same.

## Attach and run

### Compile your scripts

With **Project Settings** > **Scripting** > **Hot reload** on (the default), the editor checks your scripts
when you open the project and compiles changes in the background. While you edit, it waits about a second
after your last save. Look in the Console for the changed files and the result.

```text
Compiling 1 script in assets/. Changed: Mover.cs.
Scripts compiled in 2.4 s: 1 class loaded.
```

- **With Hot reload off**, the editor can still load a current build when you open the project. After a change,
  choose **Assets** > **Compile scripts** to compile and load your saved code. Or press **Play** to bring the
  scripts up to date before the game starts. Hover over **Changed since it was compiled** in the
  Inspector for a reminder. Turning **Hot reload** back on checks for changes straight away.
- **During Play or Pause**, automatic compilation waits. To update the running game, choose **Assets** >
  **Compile scripts** ([Change it while it runs](#change-it-while-it-runs)). With **Hot reload** on, stopping
  the game picks up any changes you saved.
- **If compilation fails**, an automatic build lists the errors in the Console. **Compile scripts** and **Play** open
  [Script Errors](#compile-errors) instead. Fix the files and save. With **Hot reload** on, the editor tries again by
  itself. With it off, choose **Compile scripts**.

<!-- screenshot: first-csharp-script/console-compile-success: the Console panel after a build that succeeded, its lines Compiling 1 script in assets/., then the scripting line game assembly ... loaded: 1 class(es), then Scripts compiled in ... s: 1 class loaded.; assets/scripts/Mover.cs holding the steering example of this page, the Console cleared, Assets > Compile scripts clicked and the build finished; level Info, no category filter, Auto-scroll on; Midnight theme, 100 % scale -->
![The Console after a successful build, saying how long it took and that 1 class is loaded](images/first-csharp-script/console-compile-success.jxl)

### Attach the script

1. Select your entity in the Hierarchy.
2. Choose **Entity** > **Attach Script...**.
3. In **Script**, choose `Mover`. The list holds every script class of your project, with its namespace where two
   classes share a name.
4. Choose **Attach**.

<!-- screenshot: first-csharp-script/attach-script-dialog: the Attach Script dialog with Entity naming Player and Script set to Mover; assets/scripts/Mover.cs holding the steering example of this page and compiled, Player selected in the Hierarchy, Entity > Attach Script... clicked; Midnight theme, 100 % scale -->
![The Attach Script dialog with Script set to Mover](images/first-csharp-script/attach-script-dialog.jxl)

The Inspector now shows a **Mover** section on the entity. Save the scene with Ctrl+S: the script is saved with it.
To take the script off again, right-click the section's header and choose **Remove**.

- Attach scripts while you edit. A script attached while the game plays is gone again when you stop.
- An entity can hold up to eight different scripts. Each class can appear once, even if its script is switched off
  or missing. A class and one that inherits from it count as two different scripts.
- Select several objects and choose **Entity > Attach Script...** to add the script to those that need it.
  The Console tells you how many already had it. One **Undo** takes back the additions. If every selected
  object has the script, its entry is grey and the dialog explains why.
- In a game, use `GetScript<Mover>()` to change an existing Mover. Calling `AddScript<Mover>()` twice on one
  object throws `InvalidOperationException`, even if the first addition is still waiting for a query to close.
  If a prefab created in a query supplies the same script, its own copy wins when the query closes and
  the Console reports the extra request.
- You can attach a script that is not compiled yet, but it runs only once a build holds it.

If an older scene or prefab has the same script twice on one object, Conjure keeps the first and warns you.
Opening the file leaves it unchanged on disk. If you add a script to a prefab and a copy already has that
script, the copy keeps its own values as changes to the prefab.

### Press Play

1. Make sure the scene has a camera. When the **Game** panel says **No camera shows the game: give an enabled entity
   a camera component**, select an entity and add a **Camera** with **Add Component** in the Inspector.
2. Press F5, or click **Play (F5)** on the toolbar. If a script changed since the last build, the editor compiles first
   and then starts the game. When that takes longer than half a second, **Compiling Scripts** shows, and **Cancel** in
   it drops Play.
3. Click the **Game** tab, then click inside the Game panel. The game gets the keyboard only while the Game panel has
   the focus.
4. Hold W to drive forwards, S to back up, and A or D to turn. The Console shows `Mover started on Player`, with your
   entity's name.
5. Press Shift+F5, or click **Stop (Shift+F5)** on the toolbar, to stop. Your scene goes back to how it was before
   you pressed Play.

<!-- screenshot: first-csharp-script/game-running: the whole editor window while playing, the Game tab in front showing Player moved forward and turned left from its start, the Console showing the line Mover started on Player; assets/scripts/Mover.cs holding the steering example of this page, compiled and attached to Player, the scene saved, the Console cleared, F5 pressed, the Game panel clicked, W held for one second and A for a quarter of a second; Midnight theme, 100 % scale, window 1920x1080 -->
![The editor while playing, with Player moved and turned in the Game panel and Mover started on Player in the Console](images/first-csharp-script/game-running.jxl)

Play never starts with older code than your files hold. While a script has an error, the game does not start, and the
**Script Errors** dialog shows why.

[The editor tour](editor-tour.md) explains the Game panel and the play controls in more detail.

## Change it while it runs

### Edit, compile, keep playing

You can change your code without stopping the game:

1. While the game plays, change `assets/scripts/Mover.cs` in your code editor and save it. For example, set
   `TurnSpeed = 240.0f`.
2. Choose **Assets** > **Compile scripts**. While the game plays, the editor does not do this by itself.
3. When the build succeeds, every script switches to the new code. The game keeps running.

What a reload keeps and what it starts again:

- **Kept:** every entity with its components, place and turn, and every field the Inspector shows, with its current
  value.
- **Started again:** private fields and `[NonSerialized]` fields go back to the values written in the code. A field
  you added starts from its value in the code, and so does a field you renamed or whose type you changed.
- **Not run again:** `OnCreate`, `OnEnable` and `OnStart`. `OnReload` runs instead, so override it to set up again
  what `OnCreate` set up.

A changed default in the code, such as `Speed = 8.0f`, does not reach a running script: the reload keeps the value
the script had. If the build fails, the game keeps running your previous code.

This script finds an entity named `Goal` in `OnCreate`, then turns towards it and drives at it. `_target` is private,
so a reload resets it, and `OnReload` finds the entity again:

```csharp
using Conjure;

namespace Game;

public sealed class Mover : ScriptBehaviour
{
    public float Speed = 5.0f;          // saved: keeps its value through a reload
    public string TargetName = "Goal";  // saved as well

    private Entity _target;             // not saved: back to its initial value after a reload

    protected override void OnCreate()
    {
        _target = Entity.Find(TargetName);
    }

    protected override void OnReload()
    {
        // OnCreate does not run again after a reload: find the target again.
        _target = Entity.Find(TargetName);
    }

    protected override void OnUpdate(float deltaTime)
    {
        if (!_target.IsAlive)
        {
            return;
        }
        Transform.LookAt(_target.Transform.World.Position);
        Transform.Translate(Transform.Forward * (Speed * deltaTime));
    }
}
```

Your changed `.cs` files stay on disk when you stop. Only the scene goes back to how it was before Play.

### Tune values and keep them

While the game plays, change a field in the Inspector and the running script uses the new value at once. The script
does not start again, so its other fields keep their values. A dot marks the field as changed during play: when you
stop, it goes back to its value from before Play, unless you pin it.

- To keep one field, point at its row and click the pin at its left, or hold Alt and click the row.
- To keep every field and the script's on/off switch, click the pin on its section header.

The **Persist** panel lists what you pinned. A pin follows the script you edited, even
if removing a different script moves it up the list. At Stop, Conjure applies the values it can keep in one
Undo step, **Persist from play**, and lists any it skipped. Save the scene to keep the changes in
its file. See [Keeping values with Persist](editor-tour.md#keeping-values-with-persist) for an example.

## When something goes wrong

### Compile errors

If **Compile scripts** or **Play** finds errors, **Script Errors** lists them by file and line. Rest the pointer
on a row to see the code and column too. Click the row or choose **Open Script** to open the file, then go to
the line shown. Save your correction. With **Hot reload** on, the editor compiles again by itself. With it off,
choose **Compile scripts**. An automatic build reports errors in the Console.

<!-- screenshot: first-csharp-script/script-errors: the Script Errors dialog listing one error, Mover.cs:19 with ; expected; assets/scripts/Mover.cs holding the steering example of this page with the semicolon removed from the end of its line float move = Axis(Key.W, Key.S);, Assets > Compile scripts clicked and the build finished; Midnight theme, 100 % scale -->
![The Script Errors dialog listing one error, ; expected, in Mover.cs](images/first-csharp-script/script-errors.jxl)

The errors you will meet most often:

| Code | What it says | The fix |
|---|---|---|
| CS1002 | `; expected` | Add the missing semicolon at the line and column shown. |
| CS0246 | `The type or namespace name 'Vector3' could not be found` | Add `using System.Numerics;` (or `using Conjure;` for a Conjure type). |
| CS0114 | `'Mover.OnUpdate(float)' hides inherited member` | Write `protected override void OnUpdate(...)`: the `override` is missing. |
| CS0115 | `'Mover.OnUpdate()': no suitable method found to override` | Give the method the parameters of the lifecycle table, such as `float deltaTime`. |
| CS1612 | `Cannot modify the return value of 'ScriptBehaviour.Transform'` | Copy `Transform` to a local variable, then set `Position` on it. |
| CS8618 | `Non-nullable field 'Title' must contain a non-null value` | Give the field a value, such as `= ""`. |
| CS0219 | `The variable 'unused' is assigned but its value is never used` | Remove the variable or use it: warnings are errors. |

When the build cannot start at all, a message says why instead, such as a missing .NET SDK.

### Exceptions while playing

When your code throws an exception, the Console shows an error line naming the script, the method, and the object, then
the exception with the file and line it came from, for example
`Game.Mover.Update threw on 'Player': System.NullReferenceException: Object reference not set to an instance of an object.`
Double-click the line to show the script's file in **Assets**. The game keeps running.

- When the same method of the same script throws three times in a row, Conjure stops calling it and warns:
  `UPDATE of 'Game.Mover' on entity 12:1 (Player) disabled after three consecutive faults`.
- An exception in `OnCreate` or `OnReload` stops every method of that script on that entity at once.

Some exceptions mean Conjure refused a value your script gave it. The message names the value, for example
`rotation (0, 0, 0, 0) is not a rotation`.

- `ArgumentException`: a position, rotation or size Conjure cannot use, given to `Transform`, `Rigidbody.Teleport`,
  `Rigidbody.MoveKinematic`, `Prefab.Instantiate` or `Entity.Spawn`. `Entity.Spawn` checks every entity before it
  creates the first. `Physics.Raycast` throws it too for a start position that holds infinity or NaN.
- `InvalidOperationException`: such a pose in a `LocalTransform` given to `AddComponent` or `SetComponent`. On an entity
  you created inside a `ComponentQuery`, the message adds that the entity will exist when the query closes: give it a
  valid pose.

Writes through the spans of a `ComponentQuery` are not checked, so start the `LocalTransform` values you write there
from `LocalTransform.Identity`.

Fix the code and choose **Compile scripts**, or stop and press Play again: both start the script afresh.

### Missing Script

An entity knows its script by the name of the class, such as `Game.Mover`. When no script under `assets/` declares that
class any more, the script's section in the Inspector is titled **Missing Script**, with a warning icon and the name of
the lost class. That happens after you delete the file, move it out of `assets/`, or rename the class or its namespace.
A script that only has an error, or is not compiled yet, is not missing. The editor makes sure first: after a rename,
the title changes once your scripts are compiled.

<!-- screenshot: first-csharp-script/missing-script: the Inspector's Missing Script section alone, tagged Game.Mover, with the Locate and Remove buttons side by side above the greyed values Speed and Turn speed; assets/scripts/Mover.cs holding the steering example of this page, compiled and attached to Player, then the file deleted and the build after it finished, Player selected, editing; Midnight theme, 100 % scale -->
![The Missing Script section with its Locate and Remove buttons above the values it still holds](images/first-csharp-script/missing-script.jxl)

Nothing is lost: the section still shows the values you set, greyed, and they stay in your scene. The Console names each
lost class once:

```text
Missing Script: Game.Mover on 'Player' and 3 more objects. No script in assets/ declares this class. Select one of them and use Locate or Remove.
```

Two buttons stand directly beneath the title:

- **Locate** asks you for the script's file.
    - A file under `assets/` is taken as it is. When it holds several scripts, the editor lets you choose.
    - For a file from anywhere else the editor offers a copy. **Copy** puts it into the folder the lost script was in,
      or into `assets/scripts`, and leaves the original where it is. If a file of that name is there already, the
      editor says so and copies nothing.
    - For a file in the `scripts` folder of [an older project](#moving-an-older-project), the editor asks to move those
      scripts instead.
    - If the class has a new name, every entity in the open scene that lost the old one gets the new one. Their values
      stay, and those that fit the new fields are used. If an object already has both classes, the editor
      names that object and leaves the scene and files alone.
- **Remove** takes this one script off this entity, with its values.

After you delete a script, others that use its class no longer compile. Both buttons still work then.

Each is one step for **Undo**, which also takes a copied file away again. Both change the open scene only: open your
other scenes and do the same there. On an instance of a prefab, choose **Apply** afterwards to change the prefab too.
While the game plays, both buttons are greyed: stop the game first.

If you only moved the file out of `assets/` by mistake, you can also move it back yourself. The editor finds it, and the
section shows your script again.

### The usual mistakes

| What you see | Why | What to do |
|---|---|---|
| Nothing moves, and the Console warns `On 'Player', script class 'Game.Mover' is not in the loaded assembly`, with the names of your entity and class | No file under `assets/` holds the class any more, or it was renamed. | Use **Locate** in the script's section ([Missing Script](#missing-script)). |
| The script's section is titled **Missing Script** | No script under `assets/` declares its class. | Use **Locate** or **Remove** ([Missing Script](#missing-script)). |
| The script's section says **Not compiled yet** | No build holds the script so far. | Choose **Assets** > **Compile scripts**. |
| The script's header is marked, with **Open Script** beneath it | The script's own file does not compile. | Rest the pointer on the header to read the first error, fix it, and save. |
| The script's section says **Not compiled:** and that a file **has an error** | Another file does not compile, so the build failed. | Rest the pointer on the note to read the first error, fix it, and save. |
| The script's section says **Can't be used as a script** | The class does not derive from `ScriptBehaviour`, is abstract or generic, or has no public constructor without parameters. | Change the class so that it fits. |
| The script's section says **Scripts can't run: no .NET found** | The .NET runtime is not installed. | [Install the .NET SDK](#install-the-net-sdk) and start Conjure again. |
| The script's section says **Not running.** while the game plays | The script has no running copy, so only this entity's own values are listed. | Check the Console, then stop and press Play again. |
| Your change to the code makes no difference | The file is unsaved, compilation failed, **Hot reload** is off, or the game was already playing. | Save the file, then choose **Assets** > **Compile scripts**. If compilation fails, **Script Errors** lists the errors. If it succeeds, the Console says how many classes were loaded. |
| Pressing Play opens **Script Errors** | A script does not compile, and Play never starts with older code. | Fix the errors in the list, then press Play again. |
| The Console says a file `is outside assets, so it isn't compiled` | Only the scripts under `assets/` are part of your game. | Move the file into `assets/`. |
| The Console says `Not compiled:` and names a script | The brackets say why: the script lies in a folder named `bin` or `obj`, `Game.csproj` leaves it out, or, on Linux, its name ends in `.CS` instead of `.cs`. | Move or rename the file, or take that line out of `Game.csproj`. |
| The Console says that two files `both declare` a class | You copied a script, and the copy still has the old class name. | Rename the class in the copy, or delete the copy. |
| The Console says a script is behind a link, or has a name the project can't use | Scripts in a linked folder are refused, and so are names that not every system allows, such as one with a `#`. | Put the files themselves into `assets/`, or rename what the message names. |
| The Console says to `Open the scene again to load its C# components` | The scene was opened before the C# component types it uses were compiled. | Open the scene again. Its data is kept. |
| The keys do nothing | The Game panel does not have the focus. | Click inside the Game panel. |
| The Game panel says **No camera shows the game** | No enabled entity has a camera, and no game UI screen is showing (while the game runs, a screen shows over black instead: [UI without a camera](ui-without-a-camera.md)). | Add a **Camera** component to an entity. |
| A method named `Update` or `Start` never runs | Conjure calls only the lifecycle methods. | Override `OnUpdate`, `OnStart` and the others. |
| Values you set while playing are gone after Stop | Stop puts back the scene as it was before Play. | Pin the values before you stop. |
| A script you attached while playing is gone after Stop | Attaching during play changes the running game only. | Attach scripts while you edit. |
| **Compile scripts** is greyed | There is no script under `assets/` yet, or a build is running. | Make your first script with **Assets** > **Create** > **Script...**, or wait for the build. |
| **Attach Script...** is greyed | No entity is selected, or scripting could not start. | Select an entity. Check the Console for a scripting warning, and the .NET SDK. |
| The Console says a class `has no public parameterless constructor; skipped` | Conjure cannot create the class. | Remove the constructor's parameters, or add a public constructor without any. |
| An entity's name or tag shows as `#` and 16 letters and digits | The script wrote a `StringId` to the `Name` or `Tag` component, and a `StringId` keeps only a number made from the text. | Copy the entity first, then set its name or tag, which keep the text: `Entity self = Entity;` then `self.Name = "Door";`. |

## Moving an older project

Older versions of Conjure kept the scripts in a `scripts` folder beside `assets`. When you open such a project, the
editor lists the files and offers to move them.

<!-- screenshot: first-csharp-script/move-scripts: the Move Scripts dialog naming the scripts Door.cs and Swing.cs, with the buttons Move and Not Now; a project whose folder holds scripts/Door.cs, scripts/Swing.cs and scripts/Game.csproj beside assets, just opened; Midnight theme, 100 % scale -->
![The Move Scripts dialog listing the files it will move into assets](images/first-csharp-script/move-scripts.jxl)

- **Move** moves every script into `assets/scripts`, with its subfolders, and compiles them. `Game.csproj` moves to the
  project's folder, with your packages and settings. **Undo** takes the move back.
- **Not Now** changes nothing, and the editor asks again the next time you open the project. Until then those scripts
  are not part of your game.

Your scenes and prefabs stay as they are, and your entities keep their scripts and values. Look at the Console after
the move:

- **Relative paths** in `Game.csproj`, such as the one to a DLL, now start one folder higher. The Console names them, so
  that you can correct them.
- **Files that are not scripts** stay in the old folder, and the Console names them. The old `bin` and `obj` folders are
  not used any more, so you can delete them.

Sometimes the editor moves nothing, and the dialog says why. For example, a file of the same name with other content is
already in `assets/scripts`: rename or delete one of the two. Or your `Game.csproj` has `Compile` lines of its own:
remove them. Then press **Try Again**.

If you dragged the whole `scripts` folder into `assets` yourself, the editor asks only to move `Game.csproj` to the
project's folder.

If you want to know how scripts run inside the engine, [Scripting in Learn the Source](../handbook/engine/scripting.md)
explains it.

## Next

In [Characters, Moving Platforms, and Crates](characters-moving-platforms-and-crates.md), one script
lets you ride a deck, jump, and push a crate onto a pressure plate.

[Recipes for Common Tasks](recipes.md) shows how to pause the game, collect a pickup, and change levels.

The [C# reference](csharp/index.md) lists every class and method your scripts can use, such as `Rng` for random numbers,
`JointData` for joints between bodies, and `Application.Quit()` to end the game. Try another short script there:

- [Let a shot pass through its team](csharp/Conjure/Physics.md#let-a-shot-pass-through-its-team),
  [find several hits in one sweep](csharp/Conjure/Physics.md#find-several-hits-in-one-sweep), or
  [start a crate asleep](csharp/Conjure/Rigidbody.md#put-a-body-to-sleep).
- [Fade in music](csharp/Conjure/AudioSource.md#fade-in-a-sound) or
  [pause a group of sounds](csharp/Conjure/Audio.md#pause-a-sound-group).
- [Keep a music player across levels](csharp/Conjure/Scene.md#carry-an-object-between-levels).

[Make it yours](make-it-yours.md) shows how to set the editor up the way you like it.
<!-- doc-content:body:end -->
