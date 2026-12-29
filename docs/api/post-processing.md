[Create with Conjure](index.md)

# Post Processing
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
If a cave looks too dark, a lamp needs a glow, or the edge of a roof looks jagged, try the rendering
settings. Start with the project defaults. You can give a scene its own settings or change the picture
for just one camera.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Try One Change at a Time

Start a project with the **Simple** scene and select **Camera**. Its **Post process** component already sets
**Exposure compensation** to **1.5**. Untick **Override post process** in that component to see
what the project settings do. Leave the **Post process** switch in **Camera** on.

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

<!-- screenshot: post-processing/rendering: Project Settings on Rendering with Post Process expanded, showing Exposure compensation and Bloom intensity; Simple scene with a cube at (0, 0.5, 0) in Edit, Camera override off, project defaults, Game panel visible, Midnight theme, 100 % scale, 1920x1080 -->

## Choose Which Settings Win

An override takes over a whole group. For example, when you override **Post Process** to change bloom,
you also choose the exposure and tone mapping. Ambient occlusion has its own group, called **SSAO** in
the Inspector.

1. **Project.** The values in **Rendering** apply wherever a scene or camera leaves the group alone.
2. **Scene.** Select an object. In the Inspector, choose **Add Component > Rendering > Render settings**.
   Tick **Override post process** and edit the **Post process** group. You can also
   override shadows, ambient occlusion, and anti-aliasing here. If several active components override
   the same group, the highest **Priority** wins. Give them different priorities. If two are
   equal, the Console warns you and names the one in use.
3. **Camera.** Select the camera. If it has no **Post process** component, choose
   **Add Component > Rendering > Post process**. Tick **Override post process**, **Override SSAO**,
   or both. Each takes precedence over the scene for this camera alone. Cameras can't choose their
   own shadow or anti-aliasing settings.

The **Post process** switch on **Camera** is separate. Turning it off skips exposure, bloom, tone
mapping, ambient occlusion, and FXAA for that camera, even with overrides. MSAA still applies.

A script that sets [`Rendering.AntiAliasing`](csharp/Conjure/Rendering.md) takes precedence over
both project and scene for all views.

<!-- screenshot: post-processing/camera: the Post process switch on Camera and the separate Post process component with Override post process ticked; Simple scene, Camera selected, both sections open in the Inspector, editing, Midnight theme, 100 % scale, 1920x1080 -->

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
For a scene-wide change, use [`RenderSettingsData`](csharp/Conjure.Components/RenderSettingsData.md).

## What's Missing

There are no built-in controls here for fog, vignette, colour grading, or depth of field. You can't
assign a set of effects to an area of the scene. To change the picture when the player enters a cave,
use a [trigger](triggers.md) to tell a script when to change the camera settings.
<!-- doc-content:body:end -->
