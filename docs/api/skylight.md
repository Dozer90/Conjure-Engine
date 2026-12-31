[Create with Conjure](index.md)

# Skylight
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
A **Skylight** gives a scene a sun and a sky that change together. Set the time for a long afternoon
shadow, let a day pass during Play, or use a script to bring in haze at dawn.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Light a Scene

1. Open a **Simple** scene. In the Hierarchy, select **Sun** and switch off its **Light** component in
   the Inspector. A directional light left on will keep lighting the ground even at midnight.
2. Right-click the scene's name in the Hierarchy and choose **Shape > Cube**. Set its **Position**
   to **0, 0.5, 0** so it stands on the ground.
3. Right-click the scene's name again and choose **Light > Skylight**.
4. In the Inspector, find **Time of day** under **Day**. Try **9 h**, **12 h**, and **17 h** and
   watch the shadows move. Under **Sun**, tick **Shadows** if you turned them off.

<!-- screenshot: skylight/afternoon: the Skylight settings and a cube casting a long shadow; Simple scene in Edit with Sun disabled, cube at (0, 0.5, 0), root Skylight selected at 17 h, Scene visible, Midnight theme, 100 % scale -->
![A cube casting a long shadow in late afternoon light, with the Skylight settings beside it](images/skylight/afternoon.jxl)

The Skylight takes the place of the scene's sky picture. Select the scene's name and look under **Sky**
to see which object supplies the sky. Turn off all Skylights to see the picture again.

## Shape the Sky

Start with **Air**, **Haze**, and **Ozone** at **1** under **Atmosphere**. Change one at a time.

| To change | Try |
|---|---|
| Daylight | Under **Sun**, adjust **Colour** and **Strength**. Strength is the brightness at noon in lux. |
| Sunset | Raise **Air** for a redder sunset and a deeper blue sky during the day. Raise **Horizon offset** in degrees to make the sun set earlier. |
| Light near the horizon | Raise **Haze** to spread the light around the sun. A larger **Planet radius**, in kilometres, gives the light more air to travel through near the horizon. |
| Twilight | Raise **Ozone** for a deeper blue. |
| The view below the horizon | **Ground colour** tints the lower sky and the light it casts. |
| Darkness after twilight | Under **Night**, choose **Colour** and **Strength**. Set the strength to **0** for a black night sky. |

## Run a Day Clock

Select the object with the **Skylight**. In the Inspector, find **Day** and set **Time of day** to **17 h**.
Watch the sun move in the Scene view. A value of **12 h** puts the sun at the highest point of its path.
Both **0 h** and **24 h** mean midnight.

Tick **Day clock**, set **Day length** to **1 min**, and press **Play**. A full day and night now take one
minute of game time. Pause stops the clock. Stop returns the sun to its starting position. The clock starts
off, and the usual day lasts 10 minutes. You can choose any length from 0.1 to 1,440 minutes.

The clock turns the object around its own X axis. Tilt its parent to change the sun’s path. If the axis
points straight up or down, the sun stays at the same height and faces world +Z at noon. The rotation
stores the time, so turning the object by hand changes the hour too.

To advance two suns by two hours, select both and type `— + 2` in **Time of day**. A value of **23 h**
reaches the field’s limit of **24 h**. Each active Skylight with **Day clock** ticked keeps moving,
even when another Skylight lights the scene.

In a script on the sun, add `using Conjure.Components;` at the top of the file.
Call `Skylight.SetTimeOfDay(Transform, 17f)` to jump
to five in the afternoon. The clock continues from there. Read the hour with `Skylight.GetTimeOfDay(Transform)`.

## Give the Sun a Glow

Under **Sun**, set **Glow** to **1**. A halo fades softly into the surrounding sky. Its colour comes
from sunlight after it passes through the air, so a sunset can give you a warm glow. A higher value
makes the halo brighter and lets it reach further. The maximum is **10**. At **0**, the default, it’s off.

<!-- screenshot: skylight/glow: a soft halo around the setting sun; Simple scene in Edit with Sun disabled, Skylight selected at 17 h with Glow 1 and Sun settings visible, Scene looking towards the sun, Midnight theme, 100 % scale -->
![A soft halo around the low sun](images/skylight/glow.jxl)

Use **Size** for the width of the disc in degrees. **Glow** changes the sun you see in the sky. The light on objects
and the sun in reflections stay the same. To change the daylight itself, adjust **Colour** and **Strength**.

## Set Exposure for Day and Night

Check the **Game** view at noon and again at midnight. If automatic exposure makes midnight look like
daylight, select the camera and open [**Post process**](post-processing.md). Tick **Override post process**,
choose **Automatic** exposure, and raise **Min EV100**. This limits how far the camera can brighten a dark scene.

Try **Min EV100** at **−3** and **Exposure compensation** at **1**. A new **Simple** scene starts with these
values. If you need to see more detail at night, lower **Min EV100** a little. If both views look too dark,
raise **Exposure compensation**. Existing scenes keep their settings.

## Add Haze at Dawn with a Script

Save this [script](first-csharp-script.md) as `DayNight.cs`. Attach it to a Skylight at the root of
the Hierarchy. Set **Horizon offset** to **0** and untick **Day clock** so only the script turns the sun.
Set **Minutes** to **1** for a quick preview. Press **Play**. The sun starts at dawn, reaches noon
after a quarter of the cycle, and sets halfway through. The haze is strongest at dawn.

```csharp
using System;
using System.Numerics;
using Conjure;
using Conjure.Components;

namespace Game;

public sealed class DayNight : ScriptBehaviour
{
    public float Minutes = 10f;
    private double _phase;

    protected override void OnUpdate(float deltaTime)
    {
        if (!float.IsFinite(Minutes) || Minutes <= 0f)
        {
            return;
        }

        _phase = (_phase + deltaTime / (60.0 * Minutes)) % 1.0;
        float angle = (float)_phase * MathF.Tau;
        var sun = Transform;
        sun.Rotation = Quaternion.CreateFromAxisAngle(Vector3.UnitX, angle - MathF.PI / 2f);

        Skylight sky = GetComponent<Skylight>();
        sky.Haze = 1f + 2f * MathF.Pow((1f + MathF.Cos(angle)) / 2f, 8f);
        SetComponent(sky);
    }
}
```

The script sets the rotation and changes **Haze** on a copy of the
[Skylight](csharp/Conjure.Components/Skylight.md). `SetComponent` puts the changed settings back.
Use `Skylight.Default` for the same starting values as a new component in the Inspector.

To switch between two skies, enable the one you want with
`night.SetComponentEnabled<Skylight>(true)` and disable the other with
`day.SetComponentEnabled<Skylight>(false)`, where `night` and `day` are the two active entities.
If both Skylights stay on, the one with the lowest saved object ID wins.
<!-- doc-content:body:end -->
