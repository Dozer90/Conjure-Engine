[Create with Conjure](index.md)

# Triggers
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
A trigger is a collider that lets things pass through. A script can tell when someone enters a doorway,
stays on a pressure plate, or leaves a room. Try making a gem that disappears when the player touches it.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Make a Pickup

Use a falling cube as the player so you can try the pickup without writing movement controls.

1. Start a project with the **Simple** scene. Keep **Ground**. In the Hierarchy, right-click the scene name
   and choose **Shape > Cube**. Name the cube `Gem` and set its **Position** to **0, 1.5, 0**.
2. In the Inspector, turn on **Is trigger** in the gem's **Box collider**. Leave the gem without a rigid body.
3. Right-click the scene name again and make another cube. Name it `Player`, set its **Position** to
   **0, 4, 0**, and keep its collider solid. Choose **Add Component > Physics > Rigid body**.
   Leave **Motion type** at **Dynamic** so gravity pulls the cube down.

<!-- screenshot: triggers/gem: Gem's Box collider in the Inspector with Is trigger ticked and both cubes visible in the Scene view; Simple scene with Ground, Gem at (0, 1.5, 0), and Player at (0, 4, 0) with a dynamic rigid body, Gem selected, editing, Midnight theme, 100 % scale, 1920x1080 -->

If this is your first script, set up your computer with
[Before You Start](first-csharp-script.md#before-you-start).

Choose **Assets > Create > Script...**, name the script `Pickup`, and choose **Create**.
Double-click `Pickup.cs` in the Assets panel, replace its contents with this script, and save it.

```csharp
using Conjure;

namespace Game;

public sealed class Pickup : ScriptBehaviour
{
    protected override void OnTriggerEnter(Entity other)
    {
        if (other.Name == "Player")
        {
            Log.Info("Gem collected");
            Entity.Destroy();
        }
    }
}
```

Choose **Assets > Compile scripts**. Select **Gem**, choose **Entity > Attach Script...**, pick
**Pickup**, and choose **Attach**. If this is your first script, see
[Attach and Run](first-csharp-script.md#attach-and-run).

Press **F5**. The player falls through the gem and lands on the ground. Look for `Gem collected` in
the Console. The gem disappears because `Entity` is the object carrying the script. `other` is the
object that touched it. Press **Shift+F5** to stop.

To hear the chime after the gem disappears, try [Let a Pickup's Sound Finish](recipes.md#let-a-pickups-sound-finish).
For a key the player aims at, see [Pick Up What's Under the Crosshair](recipes.md#pick-up-whats-under-the-crosshair).

## Choose What Reacts

Give both objects a collider and turn on **Is trigger** on at least one of them. Two static colliders
don't report an overlap. For a fixed area, give the visitor a dynamic rigid body. A player with a
**Character controller** already works and needs no collider or rigid body. For an area that a script
moves through static objects, give the trigger a **Kinematic** rigid body.

Use a box, sphere, or capsule for an area. A **Mesh collider** trigger notices only its surface, not
something fully inside it.

The script can go on either object. If both have active scripts with these methods, each receives the
other object as `other`.

| Method | When it runs |
|---|---|
| `OnTriggerEnter(Entity other)` | Once when the overlap begins. Use it to collect something. |
| `OnTriggerStay(Entity other)` | Once per fixed physics step after entry while the overlap continues. A resting body still counts inside a static trigger. |
| `OnTriggerExit(Entity other)` | When the overlap ends, even if the other object was deleted. Check `other.IsAlive` before using its components. |

Switching off the visiting object or its only collider ends the visit too. The same applies to the
trigger. Only active scripts receive the exit. If you switch the object back on while the two still
overlap, a new visit begins.

With many contacts at once, an entry or exit can arrive late and a stay can be skipped. For a timer,
track who's inside with enter and exit and count time in `OnFixedUpdate`. For an example that uses
stay, see [Charge While Inside a Trigger](csharp/Conjure/ScriptBehaviour.md#charge-while-inside-a-trigger).

## Put the Trigger on a Child

For a solid cart with a pickup area in front, put the rigid body and solid collider on the cart.
Give a child its own trigger collider and leave it without a rigid body. The area counts as static even
while the cart moves, so give anything it should notice a dynamic rigid body. Put the pickup area's script
on that child. The trigger ignores its own cart, and a visitor's script receives the child as `other`.

## If the Pickup Doesn't Work

| What you see | What to check |
|---|---|
| The player stops on the gem. | Turn on **Is trigger**. If the gem has several colliders on it, turn it on for all of them. |
| The player falls through but the gem stays. | Check the name `Player`, including the capital P, and that `Pickup` is on **Gem** and switched on. |
| No overlap is reported. | Check **Window > Project Settings > Layers > Collides With**. Tick the box for the two [collision layers](project-settings.md#collision-layers). The gem uses layer 0. Apply changes and start Play again. |
| The gem falls through the ground. | Remove the gem's dynamic rigid body. A trigger can't rest on the ground. |

To make a plate that turns on a light, see [Characters, Moving Platforms, and Crates](characters-moving-platforms-and-crates.md).
<!-- doc-content:body:end -->
