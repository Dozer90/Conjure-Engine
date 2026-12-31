[Create with Conjure](index.md)

# Lines and Trails
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Use a **Line** for a path you choose, such as a wire, a laser, or a route on a map. Use a **Trail**
for the path a moving object leaves behind, such as a sword swing. Both appear in the game.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Draw a Bent Line

1. Select an object in view of the camera. In the Inspector, choose **Add Component** and search for **Line**.
2. A new Line runs one metre along the object's local X axis. Set **Point count** to **3** and expand **Points**.
3. Leave **[0]** at `(0, 0, 0)` and **[1]** at `(1, 0, 0)`. Set **[2]** to `(1, 1, 0)` for a right angle.
4. Tick **Closed** to join the last point to the first and make a triangle. Move or rotate the object to
   move the whole triangle.

<!-- screenshot: lines-and-trails/bent-line: the three corners of a closed Line and the expanded Points list; Simple scene in Edit, empty object at (0, 1, 0) selected with the three points above and Closed ticked, Scene visible, Midnight theme, 100 % scale -->
![A closed Line with three corners, and its Points in the Inspector](images/lines-and-trails/bent-line.jxl)

The scene saves up to 64 positions on each Line. **Point count** tells Conjure how many to use, starting
at **[0]**. Consecutive identical positions count as one corner. An open path needs at least two points.
For a loop, give it at least three corners and let **Closed** draw the last side.

## Leave a Trail

Add **Trail** to an object that moves during Play. For a sword, put it on a child at the tip of the blade.
Press **Play** and move the sword. Each point stays where the tip passed, even after the sword turns away.

- **Lifetime** starts at one second of game time. A longer lifetime leaves more of the swing visible.
  Pausing stops the points ageing. Set **Lifetime** to **0** to clear the trail.
- **Min distance** starts at 0.05 metres. Reduce it to follow tight bends more closely. Conjure records
  at most one point per fixed step and keeps the latest 256. A fast object can use all 256 before the
  oldest point expires. The fresh end follows the visible tip between samples, including on a physics body.
- Untick **Emitting** to let the old stroke fade away. Tick it again to begin a separate stroke.
  Switching off the component, its object, or a parent clears the stroke immediately.

<!-- screenshot: lines-and-trails/sword-swing: a Trail tapering behind a moving blade; sword scene paused during a swing, child at the tip selected, Trail open with Lifetime 1 and Min distance 0.05, Scene visible, Midnight theme, 100 % scale -->
![A Trail behind the tip of a swinging blade](images/lines-and-trails/sword-swing.jxl)

A long step can draw a line right across the game. If a script jumps the object to another place, call
`Entity.Trail.Clear()` in that same move to remove the old path. For a physics body, a jump that resets
its previous pose breaks the path automatically.

## Choose the Shape and Colour

**Start width** and **End width** are the full widths in metres. A new Line is 0.05 metres wide throughout.
A new Trail starts that wide and tapers to zero. **Round start** and **Round end** round the two ends
independently. Leave both off for straight cuts. A closed Line has no end caps.

On a Line, **Start colour** and **End colour** blend along the length. On a Trail the start is the moving
tip, and each point approaches the end width and colour as it ages. Lower the end colour's alpha to fade
the tail. A new Trail already fades to transparent.

Leave **Material** empty for plain colour. If you assign one, its base colour and texture tint the stroke.
Lights and shadows have no effect on it. A solid wall hides a stroke behind it. A stroke draws over
blended glass, even when the glass is closer to the camera.

For 2D, tick **Flat** to keep the width in the world XY plane. Otherwise the stroke faces each camera.
Use **Layer** and then **Order** to place it among world sprites. Higher numbers draw later.
At equal values the stroke draws over the sprite.

## Replace a Line from a Script

Attach this [script](first-csharp-script.md) to an object with an open Line. During Play it bends the
middle of the path for two seconds, then shows your saved path again.

```csharp
using System;
using System.Numerics;
using Conjure;

namespace Game;

public sealed class BendLine : ScriptBehaviour
{
    private readonly Vector3[] _points = { Vector3.Zero, Vector3.UnitX, 2f * Vector3.UnitX };
    private float _elapsed;

    protected override void OnUpdate(float deltaTime)
    {
        if (_elapsed >= 2f)
        {
            return;
        }

        _elapsed += deltaTime;
        if (_elapsed >= 2f)
        {
            Entity.Line.SetPoints(ReadOnlySpan<Vector3>.Empty);
            return;
        }

        _points[1].Y = MathF.Sin(_elapsed * MathF.PI);
        Entity.Line.SetPoints(_points);
    }
}
```

[`Line.SetPoints`](csharp/Conjure/Line.md) copies up to 1,024 local positions immediately, so you can reuse the same array. An empty
span restores the saved points. More than 1,024 positions throws `ArgumentOutOfRangeException` with the
count. A coordinate that is NaN or infinite throws `ArgumentException`. Either error leaves the path intact.

To stop adding points, take a local copy of the [Trail](csharp/Conjure/Trail.md) control with
`var trail = Entity.Trail;` and set `trail.Emitting = false;`. Set it to `true` for the next swing.
Use `trail.Clear()` when you want the old stroke gone immediately.

The scene keeps the Line's saved points and the Trail's settings. Live replacements and trail history
stay with the running object. Duplicating it or placing a prefab gives the copy its own fresh start.
Switching off the Line removes its live replacement. Stop returns you to your saved shape.
<!-- doc-content:body:end -->
