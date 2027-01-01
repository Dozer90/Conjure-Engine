[Create with Conjure](index.md)

# Post Processing
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
If a cave looks too dark, a lamp needs a glow, or the edge of a roof looks jagged, try the rendering
settings. Start with the project defaults. You can give a scene its own settings, change the picture in
one area, or change it for just one camera.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Try One Change at a Time

Start a project with the **Simple** scene and select **Camera**. Its **Post process** component already sets
**Exposure compensation** to **1** and **Min EV100** to **−3** for
[day and night](skylight.md#set-exposure-for-day-and-night). Untick **Override post process** in that
component to see what the project settings do. Leave the **Post process** switch in **Camera** on.

Add something to look at. Right-click the scene name in the Hierarchy, choose **Shape > Cube**, and set its
**Position** to **0, 0.5, 0** so it stands on the ground.

Open **Window > Project Settings** and choose [Rendering](project-settings.md#rendering).
Click the **Game** tab beside the Scene view and watch it as you change a value.

| Effect | What to try |
|---|---|
| Exposure | **Automatic** adjusts the brightness to the scene. Under **Post Process**, try **Exposure compensation** at **1** to double the brightness or **−1** to halve it, within the automatic exposure limits. |
| Bloom | A glow spreads around bright areas, such as a lit sign, so have something bright in view. Keep **Bloom enabled** on and compare **Bloom intensity** at **0**, **0.04** (the default), and **0.08**. |
| Tone mapping | Tone mapping fits the range of light in the scene onto a screen. For **Tonemap**, compare **ACES fitted** with **AGX**, then try **Golden** under **AGX look** for warmer colours. |
| Ambient occlusion | Corners and places where objects meet look darker, especially out of direct light. Under **Ambient Occlusion**, start with **Radius** at **1** metre and compare **Intensity** at **0** and **1**. |
| Anti-aliasing | Smooth jagged edges under **Anti-Aliasing** with **MSAA** at **2x** if available. Try **Post** at **FXAA** to soften edges in the finished picture, on its own or together with MSAA. |

<!-- screenshot: post-processing/rendering: Project Settings on Rendering with Post Process expanded, showing Exposure compensation and Bloom intensity; Simple scene with a cube at (0, 0.5, 0) in Edit, Camera override off, project defaults, the Project Settings window alone, Midnight theme, 100 % scale, 1920x1080 -->
![The Rendering page of Project Settings with Post Process open](images/post-processing/rendering.jxl)

## Choose Which Settings Win

To check the result at the game camera, open the [Priority List](editor-tour.md#priority-list).
Choose **Post Process**, then the setting you want to compare.
An override takes over a whole group. For example, when you override **Post Process** to change bloom,
you also choose the exposure and tone mapping. Ambient occlusion has its own group, called **SSAO** in
the Inspector.

1. **Project.** The values in **Rendering** apply wherever a scene or camera leaves the group alone.
2. **Scene.** Select an object. In the Inspector, choose **Add Component > Rendering > Render settings**.
   Tick **Override post process** and edit the **Post process** group. You can also
   override shadows, ambient occlusion, and anti-aliasing here. If several active components override
   the same group, the highest **Priority** wins. Give them different priorities. If two are
   equal, the Console warns you and names the one in use.
3. **Post Process Volume.** Blends the settings you tick into those of the scene while the camera is in
   one area. [Change the Picture in One Area](#change-the-picture-in-one-area) shows how.
4. **Camera.** Select the camera. If it has no **Post process** component, choose
   **Add Component > Rendering > Post process**. Tick **Override post process**, **Override SSAO**,
   or both. Set **Priority** on **Post process** to choose how these overrides compete with volumes.
   The separate **Priority** on **Camera** chooses which camera shows the game. Cameras can't
   choose their own shadow or anti-aliasing settings.

When a camera override and a volume change the same setting, the higher number wins. The camera
wins a tie. For example, an older camera override starts at **0**. A cave volume at **1** can
brighten the picture inside the cave and fade back to the camera's exposure outside. Set the
camera's **Post process** priority to **1** to keep its exposure throughout.

The **Post process** switch on **Camera** is separate. Turning it off skips exposure, bloom, tone
mapping, ambient occlusion, and FXAA for that camera, even with overrides or inside a volume. MSAA
still applies.

A script that sets [`Rendering.AntiAliasing`](csharp/Conjure/Rendering.md) takes precedence over
both project and scene for all views.

<!-- screenshot: post-processing/camera: the Post process switch on Camera and the separate Post process component with Priority visible and Override post process ticked; Simple scene, Camera selected, both sections open in the Inspector, editing, Midnight theme, 100 % scale, 1920x1080 -->
![A camera's Post process switch, and its Post process component with its priority and the override ticked](images/post-processing/camera.jxl)

## Change the Picture in One Area

A **Post Process Volume** changes the picture while the camera is inside a box or a sphere. Suppose a
cave is too dark. These steps make it four times as bright. The change fades in over the 4 metres
around the cave:

1. Right-click the scene name in the Hierarchy, choose **Create empty**, and move the new entity to the
   middle of the cave.
2. In the Inspector, choose **Add Component > Rendering > Post Process Volume**.
3. Leave **Shape** on **Box** and set **Size** to the width, height, and depth of the cave.
4. Set **Fade** to **4**.
5. Under **Exposure**, tick **Compensation** and set it to **2**.

With camera overrides off and the scene's exposure compensation at **0**, the camera gets **+1**
halfway through the fade and the full **+2** at the edge of the box. With **Automatic** exposure, the picture still stays within the
exposure limits.

Only what you tick changes. An unticked value is greyed out and has no effect, but the volume remembers
it. A new volume starts with nothing ticked and with the values the scene uses.

| Setting | What it does |
|---|---|
| **Shape** | **Box** uses **Size**, and **Sphere** uses **Radius**, both in metres before the entity's scale. A sphere follows the largest of the three scales. |
| **Offset** | Moves the volume away from its entity, along the entity's own axes. |
| **Fade** | How many metres outside the shape the change fades out over. **0** gives a hard edge. |
| **Priority** | Where volumes overlap, they blend in order from lowest to highest. A volume needs a higher number than the camera's [Post process override](#choose-which-settings-win) to change a setting the camera overrides. |

You can also [drag the size and the fade in the Scene view](editor-tour.md#handles-of-a-post-process-volume).

### Settings That Switch Instead of Fading

Numbers fade. **Mode**, **Curve**, **Look**, and both **Enabled** settings can't, so they switch halfway
through the fade, where the player may notice. For a smooth change:

- Keep **Mode** and **Curve** the same everywhere and fade **Compensation** instead.
- Leave bloom or ambient occlusion on and fade its **Intensity** to **0**.

When a volume switches a camera from **Manual** to **Automatic** exposure, the picture starts at the
manual brightness and adapts from there.

A volume can't change shadows or anti-aliasing.

<!-- screenshot: post-processing/volume: the Post Process Volume section with Shape on Box, Fade 4, and Compensation ticked at 2; Simple scene with an empty entity holding the volume selected, editing, Midnight theme, 100 % scale, 1920x1080 -->
![A Post Process Volume around the cube, with Compensation ticked in the Inspector](images/post-processing/volume.jxl)

## Brighten One Camera from a Script

Start with the **Simple** scene, the camera override off, and project exposure compensation at **0**.
Create a script named `Brighten`, replace its contents with the code below, and save it.
[Attach the script](first-csharp-script.md#attach-the-script) to the same camera.

```csharp
using Conjure;
using Conjure.Components;

namespace Game;

public sealed class Brighten : ScriptBehaviour
{
    protected override void OnStart()
    {
        var settings = Entity.GetComponent<PostProcessData>();
        settings.PostProcess = RenderSettings.Resolve(Entity).PostProcess;
        settings.OverridePostProcess = true;
        settings.PostProcess.ExposureCompensation = 1.0f;
        Entity.SetComponent(settings);
    }
}
```

Press **F5** to try it. [`RenderSettings.Resolve`](csharp/Conjure/RenderSettings.md) gives you the
values the camera would use. Copying that group into [`PostProcessData`](csharp/Conjure.Components/PostProcessData.md)
first keeps the current bloom and tone mapping when the script sets exposure compensation to **1**.
Those values include the Post Process Volumes around the camera at that moment. A volume with a higher
**Priority** than the camera's **Post process** can still change the exposure, bloom, or tone mapping.
For a scene-wide change, use [`RenderSettingsData`](csharp/Conjure.Components/RenderSettingsData.md).

## Change a Volume from a Script

Suppose the cave from [Change the Picture in One Area](#change-the-picture-in-one-area) should get darker as
its door closes. Create a script named `CaveDoor`, replace its contents with the code below, and attach it to
the entity that holds the volume:

```csharp
using Conjure;
using Conjure.Components;

namespace Game;

public sealed class CaveDoor : ScriptBehaviour
{
    [Range(0.0, 1.0)]
    public float Closed;

    protected override void OnUpdate(float deltaTime)
    {
        var volume = Entity.GetComponent<PostProcessVolumeData>();
        volume.OverrideExposureCompensation = true;
        volume.ExposureCompensation = 2.0f - 3.0f * Closed;
        Entity.SetComponent(volume);
    }
}
```

Press **F5**, move the camera into the cave, and drag **Closed** in the Inspector. The compensation goes from
**+2** with the door open to **-1** with it closed. The script that moves your door can set `Closed` instead.

Each value of [`PostProcessVolumeData`](csharp/Conjure.Components/PostProcessVolumeData.md) has a matching
`Override` value, which is the tick in the Inspector. A value without it changes nothing. To switch the whole
volume off and on, call `Entity.SetComponentEnabled<PostProcessVolumeData>(false)` and `(true)`.

## What's Missing

There are no built-in controls here for fog, vignette, colour grading, or depth of field.
<!-- doc-content:body:end -->
