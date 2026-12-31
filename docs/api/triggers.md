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
![The selected Gem with Is trigger ticked, and Player above it](images/triggers/gem.jxl)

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

With many contacts at once, an entry or exit can arrive late and a stay can be skipped. To time a visit,
subtract the entry time from the exit time using `Time.PhysicsSeconds`. For an example that uses
stay, see [Charge While Inside a Trigger](csharp/Conjure/ScriptBehaviour.md#charge-while-inside-a-trigger).

## Time a Race

Two cars can cross the line in the same frame but in different physics steps. In `OnTriggerEnter`,
read `Time.PhysicsSeconds` to get the end of the step when each car touched the trigger. The earlier
finish wins. Two finishes in the same step give exactly the same time, so call it a tie.

For a single race, name two cars `Red` and `Blue`. Give each a solid collider and a dynamic rigid body.
Put a thin box trigger across both lanes at each end of the track. Name the triggers `Start` and
`Finish`. Put this script on **both triggers**. The copy on **Finish** keeps all four times.

```csharp
using Conjure;

namespace Game;

public sealed class RaceGate : ScriptBehaviour
{
    private double? redStart;
    private double? blueStart;
    private double? redFinish;
    private double? blueFinish;
    private bool announced;

    protected override void OnTriggerEnter(Entity car)
    {
        var judge = Entity.Find("Finish").GetScript<RaceGate>();
        judge?.Record(car.Name, Entity.Name == "Start", Time.PhysicsSeconds);
    }

    private void Record(string car, bool start, double time)
    {
        if (car == "Red")
        {
            if (start) { redStart ??= time; }
            else { redFinish ??= time; }
        }
        if (car == "Blue")
        {
            if (start) { blueStart ??= time; }
            else { blueFinish ??= time; }
        }
        if (announced || redStart == null || blueStart == null ||
            redFinish == null || blueFinish == null)
        {
            return;
        }

        announced = true;
        Log.Info($"Red took {redFinish - redStart} seconds. Blue took {blueFinish - blueStart} seconds.");
        Log.Info(redFinish == blueFinish ? "Tie" : redFinish < blueFinish ? "Red wins" : "Blue wins");
    }
}
```

Drive both cars through **Start** and then **Finish**. The Console shows each car's time on the
track and who finished first. A car that started late might have the shorter trip and still lose.
The script keeps the first touch at each gate, so backing over the line won't change the result.

Use the same clock at both ends of a timer. `Time.Seconds` gives one reading for the whole frame.
`Time.PhysicsSeconds` counts seconds of simulation since startup. Outside a contact callback it
gives the end of the last completed physics step. You can start a timer in `OnUpdate` and stop it
in `OnTriggerExit`. In trigger and collision callbacks, including stays, the reading belongs to the
contact even if the callback arrives late. If the engine discarded a contact record or had no room
to track a new pair, the time is the first step in which it could keep the contact.

Slow motion runs fewer steps per second. Each step still adds `Time.FixedDeltaTime`. **Pause**
and a time scale of zero stop the physics clock. **Step** adds only the steps that actually run
at the current scale. Loading another scene keeps the clock going.

## Estimate a Crossing Between Steps

For an optional photo finish, choose a point on each car, such as its centre. This measures when
that point passed the line. The front of the collider can touch the trigger earlier.

For a track that runs towards increasing X, place the finish line at **X = 20**. Attach this
second script to each car. Make each car a root object with its origin at the centre, so
`Transform.Position.X` gives the centre's X position on the track.

```csharp
using Conjure;

namespace Game;

public sealed class CentreCrossing : ScriptBehaviour
{
    private double previousDistance;
    private double previousTime;
    private bool sampled;

    protected override void OnFixedUpdate(float dt)
    {
        double distance = Transform.Position.X - 20.0;
        double now = Time.PhysicsSeconds;
        if (sampled && previousDistance < 0 && distance >= 0)
        {
            double fraction = -previousDistance / (distance - previousDistance);
            double crossing = previousTime + fraction * (now - previousTime);
            Log.Info($"{Entity.Name} crossed at about {crossing} seconds.");
        }
        previousDistance = distance;
        previousTime = now;
        sampled = true;
    }
}
```

If the car was 30 cm short of the line and is now 10 cm past it, the estimate puts the crossing
three quarters of the way through the step. It assumes steady motion between samples. A bounce,
a teleport or a change of speed can make it wrong. The trigger itself gives no fraction of a step.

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
