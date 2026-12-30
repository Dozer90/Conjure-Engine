[Create with Conjure](index.md)

# Characters, Moving Platforms, and Crates
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Ride a moving deck, jump while it travels, then walk ashore and push a crate onto a pressure plate. A light
comes on when the crate reaches the plate. One script drives the deck and the character. Physics does the
carrying, the pushing, and the stopping.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Set up the crossing

Start a project with the **Simple** scene. Keep the sun and sky. In the Hierarchy, right-click the scene's
row to create each new object at the top level. Only **Coat** goes under another object.

Give the objects the names below, including the capital letters. In the Inspector, enter **Position** and
**Scale** in X, Y, Z order. Leave rotation at zero except on the camera.

| Name | What to use | Position | Scale |
|---|---|---|---|
| Ground | The ground you already have | 0, 0, −7 | 1, 1, 1 |
| Camera | The existing camera, with **Rotation** −28, 35, 0 | 5, 5.5, 5 | 1, 1, 1 |
| Deck | Cube | −3, −0.25, 0 | 4, 0.5, 4 |
| Rider | Empty entity | −3, 0, 0 | 1, 1, 1 |
| Coat | Capsule, a child of Rider | 0, 0.9, 0 locally | 1.2, 1.8, 1.2 |
| Crate | Cube | 0, 0.5, −4 | 1, 1, 1 |
| Plate | Cube | 0, 0.05, −7 | 2, 0.1, 2 |
| Lamp | Point light | 0, 1.6, −7 | 1, 1, 1 |

The deck's top and the ground meet at Y = 0. The rider's position is at its feet. Moving the capsule up
by 0.9 puts its centre halfway up the character. Give the deck, crate, and plate different colours so you
can see when they touch.

## Give each object its job

Use **Add Component** at the bottom of the Inspector. Keep the defaults except where a change is listed.

1. **Rider** needs a **Character Controller**. Leave **Ride Moving Ground** on and **When Leaving a
   Platform** at **Keep Sideways Speed**. The controller already supplies the shape for collisions.
   Select **Coat**, right-click its **Capsule Collider** header, and choose **Remove**. The child is
   just the part you see.
2. **Deck** keeps the cube's **Box Collider**. Add **Rigidbody**, set **Motion Type** to **Kinematic**,
   and add **Moving Platform**. A kinematic body lets the script choose its next position. Moving Platform
   helps loose objects ride it as its speed changes. The rider follows the ground through its own controller.
3. **Crate** keeps its **Box Collider**. Add **Rigidbody** and leave **Motion Type** at **Dynamic** and
   **Mass** at 1. Walking against the crate pushes it. After you stop pushing, the crate slides a little
   farther before it rests.
4. **Plate** keeps its **Box Collider**. Turn on **Is Trigger** so it notices an overlap while the crate
   passes over it. The ground underneath still supports the crate.
5. **Lamp** needs an **Intensity** of 40. Switch the whole entity off in the Inspector. The script turns
   it on when the crate arrives.

<!-- screenshot: characters-moving-platforms-and-crates/deck: Rider on Deck beside Ground, Crate, and Plate with Deck selected and its components visible; Pier, Main, editing, Midnight, 100 % scale, 1920x1080 -->

## Add one script to the plate

Choose **Assets > Create > Script...**, name it `Crossing`, and replace the file's contents with the
following script. Save it and [attach it](first-csharp-script.md#attach-the-script) to **Plate**.
That is where the trigger receives the overlap. See [Triggers](triggers.md) for when `OnTriggerEnter`
runs. Leave **Lift** at 0 for the crossing.

```csharp
using System;
using System.Numerics;
using Conjure;

namespace Game;

public sealed class Crossing : ScriptBehaviour
{
    public float Lift = 0;

    private Entity deck;
    private Entity rider;
    private bool moving;

    protected override void OnCreate()
    {
        deck = Entity.Find("Deck");
        rider = Entity.Find("Rider");
    }

    protected override void OnFixedUpdate(float dt)
    {
        if (Input.IsKeyDown(Key.E))
        {
            moving = true;
        }

        var target = deck.Transform.World;
        if (moving && target.Position.X < 0)
        {
            target.Position.X = MathF.Min(0, target.Position.X + dt);
            target.Position.Y += Lift * dt;
            deck.Rigidbody.MoveKinematic(target);
        }

        var controller = rider.CharacterController;
        float y = controller.Velocity.Y;
        if (controller.IsGrounded)
        {
            y = Input.IsKeyDown(Key.Space) ? 4 : 0;
        }

        float z = Input.IsKeyDown(Key.W) ? -2 : 0;
        controller.Move(new Vector3(0, y, z));
    }

    protected override void OnTriggerEnter(Entity other)
    {
        if (other.Name == "Crate")
        {
            var lamp = Entity.Find("Lamp");
            lamp.Enabled = true;
            Log.Info("Crate on plate");
        }
    }
}
```

[MoveKinematic](csharp/Conjure/Rigidbody.md#function-movekinematic) takes the deck's destination for one
fixed step. The deck travels one metre per second, so each step adds `dt` metres to X until it reaches zero.

[CharacterController.Move](csharp/Conjure/CharacterController.md#function-move) takes the character's own
velocity in metres per second. Pressing W asks for 2 metres per second towards negative Z. With no key down,
the ground still carries the rider along X. Adding the deck's speed yourself would count it twice.
In the air, the script keeps the vertical speed from the last step so gravity can bring the rider down.
For a jump that accepts an early or late tap, try [A Jump That Feels Right](recipes.md#a-jump-that-feels-right).

## Try the crossing

1. Save the scene, press F5, and click inside the Game panel.
2. Tap E and take your hands off the keys. The deck and rider move together for three seconds.
3. While the deck is moving, tap Space once. The rider lands back on the deck.
4. When the deck stops, hold W until the crate is over the plate, about three seconds. Release W.
   The light comes on and the Console says `Crate on plate`. The script checks the other object's name
   so walking onto the plate yourself cannot turn the light on.

<!-- screenshot: characters-moving-platforms-and-crates/arrival: the lit crate on the plate and the Console message; Pier, Main, playing, Game tab active after the push, no selection, Midnight, 100 % scale, 1920x1080 -->

## What happens when you jump off?

Stop Play. On **Plate**, set **Lift** to 0.5 to make the deck rise as it travels, or −0.5 to make it sink.
On **Rider**, try a different **When Leaving a Platform** setting. Play again, tap E, and jump while the deck
moves. Watch where you land relative to the centre of the deck.

The script asks for a jump at 4 metres per second. These are the upward speeds as the rider leaves the deck.

| Setting | Sideways motion in the air | Rising deck | Sinking deck |
|---|---|---:|---:|
| Keep Sideways Speed (default) | Travel with the deck | 4 | 4 |
| Keep All Speed | Travel with the deck | 4.5 | 3.5 |
| Keep All But Downward Speed | Travel with the deck | 4.5 | 4 |
| Drop Speed | The deck moves on underneath you | 4 | 4 |

The same [choice](csharp/Conjure.Components/PlatformLeave.md) applies when you step off the edge.
Set **Lift** back to 0 to line up with the ground again.

## Add a Shelf You Can Jump Up Through

Stop Play and create one more **Cube** at the top level. Name it `Shelf`, with **Position** 0, 0.5, −2 and
**Scale** 3, 0.1, 1.5. On its **Box Collider**, set **One way** to **Up (+Y)**.

Play again, ride across, and walk under the shelf with W. The rider passes through it. Tap Space there and the
rider jumps up through the shelf and lands on top.

**One way** names the side that is solid. Whatever comes from that side stops there, and everything else passes.
It works on all five colliders, for characters and for objects with a **Dynamic** Rigidbody. The side belongs to
the object, so a shelf that you turn upside down holds from below.

To climb down again, add this script to **Shelf**. It lets the rider fall through while S is down.

```csharp
using Conjure;

namespace Game;

public sealed class DropDown : ScriptBehaviour
{
    private Entity rider;

    protected override void OnCreate()
    {
        rider = Entity.Find("Rider");
    }

    protected override void OnFixedUpdate(float dt)
    {
        if (Input.IsKeyDown(Key.S))
        {
            Physics.DropThrough(rider, Entity);
        }
    }
}
```

[Physics.DropThrough](csharp/Conjure/Physics.md#function-dropthrough) opens the shelf for that one rider until the
rider is below it. A crate on the same shelf stays where it is, and so does a shelf farther down.

Some things to know when you build with these platforms:

- One way only decides whether two things touch. It never moves or holds anything.
- An object that starts up to 5 cm deep in a platform is lifted onto it.
- A platform can tilt. On one steeper than about 55 degrees, an object that falls straight down onto the upper end
  passes through.
- Several shelves can share one **Mesh Collider**. Dropping through one of them leaves the others solid.
<!-- doc-content:body:end -->
