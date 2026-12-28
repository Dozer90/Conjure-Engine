[Create with Conjure](index.md)

# Particle Emitter
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Use a particle emitter for a continuous trail, a repeating spray, or a burst you trigger from a script.
Turn the object to aim the spray. Once a particle leaves the emitter, it travels through the world
independently of the object.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Make A Burst

1. Select the object where the burst should start. In the Inspector, choose **Add Component**, search for
   **Particle Emitter**, and add it.
2. Set **Rate** to 0 and **Burst count** to 24. Leave **Burst interval** at 0 for a single burst.
3. Rotate the object to aim its local up axis. Try **Spread** at 0° for a narrow jet or at 180°
   for a burst in every direction.

While you edit, the Scene view previews the emitter of the object you selected last, as long as it is
switched on. For a single burst, the preview repeats after a second with no particles left. In Play, the
burst fires once at the start, and again each time you switch the emitter off and back on.
Set **Burst interval** to 2 for another burst every two seconds of game time.

## Trigger It From A Script

For a burst controlled entirely by your script, set **Rate** and **Burst count** to 0. Attach this
[script](first-csharp-script.md) to the object with the emitter. It requests 24 particles when the script starts.

```csharp
using Conjure;

namespace Game;

public sealed class SparkBurst : ScriptBehaviour
{
    protected override void OnStart()
    {
        Particles.Emit(Entity, 24);
    }
}
```

Call `Particles.Emit` again when something happens, such as a hit. Each call accepts 1 to 4,096 particles.
The burst uses the position and rotation at the call, even if you move the object again before the next
fixed step. A jump faster than 343 metres per game second between fixed steps breaks the trail and moves
pending bursts to the new position.

Particle motion, emission, and lifetimes follow game time. At zero time scale, the effect freezes and new
calls are ignored, even if you just set the scale to zero in the same frame. Switching off the emitter,
the object, or a parent clears the effect. Calls while it is off do not queue up.

## Inspector Settings

| Setting | Default | What To Enter |
|---|---|---|
| Texture | Empty | A texture asset. Each particle uses the whole image. Leave empty for a white square. |
| Start colour | Opaque white | Tint at birth. Red, green, blue, and alpha each run from 0 to 1. |
| End colour | Transparent white | Final tint, with the same range. Alpha 0 fades the particle out. |
| Gravity | (0, −3, 0) | World acceleration in metres per second squared, −1,000 to 1,000 on each axis. |
| Rate | 20 | 0 to 10,000 particles per second, in addition to bursts. |
| Burst count | 0 | 0 to 4,096 particles per scheduled burst. Zero disables scheduled bursts. |
| Burst interval | 0 | 0 to 600 seconds between bursts. Zero fires only at the start. |
| Lifetime | 1 | 0.01 to 600 seconds before variation. |
| Lifetime variation | 0.25 | Fraction from 0 to 1. The default varies lifetime by up to 25% either way. |
| Speed | 2 | 0 to 1,000 metres per second at birth, before variation. |
| Speed variation | 0.25 | Fraction from 0 to 1. The default varies speed by up to 25% either way. |
| Spread | 30° | 0° to 180° from local up to the edge of the spray. C# `SpreadRadians` takes radians. |
| Start size | 0.15 | Side length at birth, 0 to 100 metres. |
| End size | 0 | Final side length, 0 to 100 metres. Zero shrinks to a point. |
| Seed | 1 | Whole number from 0 to 4,294,967,295. Reuse the seed to repeat the random sequence. |
| Max particles | 256 | Limit of 1 to 4,096 live particles on this emitter. |
| Additive | On | Add light where particles overlap. Turn off for ordinary alpha blending. |

Changing **Seed**, **Burst count**, or **Burst interval** restarts the spray on the next fixed step.
For an even trail, move the emitter with physics or in `OnFixedUpdate`. A single `OnUpdate` can span
several fixed steps.

## When The Effect Is Full

All emitters together can show up to **16,384 particles per frame**. Live particles keep their places.
Emitters share the remaining space for bursts first, then continuous emission. Within one emitter, script
calls come before scheduled bursts. New particles that do not fit are dropped, and a warning in the Console
names the object with the emitter and the limit it reached. Reduce **Rate** or **Lifetime** to free up space.

A short burst can begin and end between frames. In normal playback, a scheduled or scripted particle
that missed its first frame gets one chance to appear at its starting position, size, and colour.
Continuous emission gets no such extra frame. These flashes share spare places with particles in the last
moment of their lives, oldest first. If the frame is full, they disappear without a warning.

## Viewing Distance

A perspective camera measures **Far plane** from the camera in every direction. A particle can leave that
range even while the emitter is visible. Turning the camera in place cannot bring it back into range.
For a game camera, increase **Far plane** if a distant spray disappears. An orthographic camera cuts the
view at a flat plane.

The Scene view estimates how far the spray can travel from its speed, lifetime, variation, gravity, and size.
It allows up to 10,000 metres beyond the emitter for that estimate. A very long trail can still run out of
view. This automatic fit leaves your game camera's settings alone.

## What Draws In Front

Particles face the camera. Opaque surfaces can hide them. Particles draw over transparent meshes and
world sprites, even when those are closer to the camera. Ordinary particles draw from far to near,
then additive particles add their light. Screen sprites draw over both.
<!-- doc-content:body:end -->
