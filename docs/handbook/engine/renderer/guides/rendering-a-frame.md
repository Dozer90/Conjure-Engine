[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [Rendering](index.md)

# Rendering a frame
<!-- doc-template:guide -->

|---|---|
| Name | Rendering a frame |
| Module | Renderer |
| `#include` | `conjure/renderer/camera.h`, `conjure/renderer/components.h`, `conjure/renderer/debug_draw.h`, `conjure/renderer/gpu_ids.h`, `conjure/renderer/imgui_renderer.h`, `conjure/renderer/light.h`, `conjure/renderer/limits.h`, `conjure/renderer/particles.h`, `conjure/renderer/render_scene.h`, `conjure/renderer/render_settings.h`, `conjure/renderer/render_target.h`, `conjure/renderer/renderer.h`, `conjure/renderer/sprite_batch.h`, `conjure/renderer/ui_draw_list.h` |
| Overview | [Renderer](../../renderer.md) |

<!-- doc-content:purpose:start -->
How to create the renderer, describe what a frame contains, render into the window or into a target, read
pixels back, draw sprites, debug lines and the game UI's draw lists, and tune the look. Headers:
`conjure/renderer/renderer.h`, `conjure/renderer/render_scene.h`, `conjure/renderer/camera.h`,
`conjure/renderer/light.h`, `conjure/renderer/render_settings.h`, `conjure/renderer/render_target.h`,
`conjure/renderer/sprite_batch.h`, `conjure/renderer/debug_draw.h`, `conjure/renderer/ui_draw_list.h`,
`conjure/renderer/gpu_ids.h`, `conjure/renderer/limits.h`, `conjure/renderer/components.h` and
`conjure/renderer/imgui_renderer.h`. Everything is in `namespace conjure::renderer`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/renderer.h"

using namespace conjure;

void fill_frame(renderer::renderer &frame, renderer::gpu_mesh_id mesh, renderer::gpu_material_id material) {
    renderer::render_scene &scene = frame.begin_extract();
    renderer::render_view view = {};                      // target invalid = the swapchain
    view.cameraData.verticalFovRadians = 1.0472f;
    view.cameraPosition = math::vec3(0.0f, 2.0f, 6.0f);
    view.viewFromWorld = math::look_at(view.cameraPosition, math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f));
    scene.views.push_back(view);

    const std::span<renderer::mesh_instance> instances = scene.allocate_meshes(100);
    for (u32 index = 0; index < instances.size(); ++index) {
        instances[index].mesh = mesh;
        instances[index].materials[0] = material;
        const math::vec3 position(static_cast<f32>(index % 10) - 5.0f, 0.0f, -static_cast<f32>(index / 10));
        instances[index].worldFromLocal = glm::translate(math::mat4(1.0f), position);
        instances[index].worldBounds = math::aabb{position - math::vec3(0.5f), position + math::vec3(0.5f)};
    }
    renderer::light sun = {};
    sun.type = renderer::light_type::DIRECTIONAL;
    sun.direction = glm::normalize(math::vec3(0.3f, -1.0f, 0.2f));
    sun.castsShadows = true;
    scene.lights.push_back(sun);
    frame.end_extract();
}
```

The engine calls `render_frame()` after extraction; the pair of scenes inside the renderer means the frame being
rendered and the frame being extracted never share a buffer.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Create the renderer | `renderer::create(renderer_desc)` with a device, a shader library and (optionally) a swapchain and job system |
| Put an asset on the GPU / take it off | `upload_mesh(id, mesh)`, `upload_texture`, `upload_material`, `upload_environment`; `release_*(gpuId)` |
| Find the GPU id of an asset uploaded earlier | `find_mesh(assetId)`, `find_texture`, `find_material`, `find_environment` |
| Render what the engine extracted | `render_scene &scene = begin_extract(); ... end_extract(); render_frame();` |
| Render a scene you built yourself | `render(scene)` |
| Render off-screen | `create_render_target(desc)`, set `render_view::target`, `read_back(target)` for the pixels |
| Add a view of your own to the engine's frame | `submit_view(view)` every frame it should be drawn (an editor viewport, a screenshot) |
| Give the window a colour wherever no view draws | `set_back_buffer_clear(colour)` (sRGB, as a theme writes it); `std::nullopt` clears nothing |
| Smooth jagged edges | the anti-aliasing group of the rendering settings: MSAA at 2, 4 or 8 samples, FXAA, or both; `set_anti_aliasing(settings)` overrides it, `clear_anti_aliasing_override()` ends that ([Anti-aliasing](#anti-aliasing)) |
| Show a view's picture over a backdrop of your own | `view_flags::KEEP_COVERAGE_ALPHA`: the image stays transparent where nothing drew |
| React to window events | `resize_swapchain(size)`, also when `render_stats::swapchainOutOfDate` is set ([Frames in flight and window resizes](#frames-in-flight-and-window-resizes)); `on_device_lost()` |
| Know what happened | `stats()` (`render_stats`), `frame_count()`, `pending_upload_count()`, `is_lost()` |
| Draw sprites | push `sprite` values into `render_scene::sprites` (world or screen space) |
| Draw a spray | add a `particle_emitter_component` or supply `render_scene::particles` |
| Draw debug lines | `render_scene::debugDraw.line(...)`, `box`, `sphere`, `frustum`, `axes`, `grid`; `debug_draw` for timed shapes |
| Draw game UI over a view's picture | `render_scene::add_ui_list()` into an `RGBA8_UNORM` target or the swapchain; `upload_glyph_page` for text ([The game UI's draw path](#the-game-uis-draw-path)) |
| Show the game's UI when no camera draws the picture (a title or menu scene) | set `ui_draw_list::gamePicture`: the renderer gives the target a UI-only view ([The game picture and the UI-only view](#the-game-picture-and-the-ui-only-view)) |
| Project and unproject | `clip_from_view(camera, aspect)`, `frustum_from_clip(clipFromWorld)`, `ray_from_viewport(...)` |
| Register the renderer's components for the ECS | `register_components(typeRegistry)` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Creating the renderer

`renderer_desc` names the `rhi::device`, the `rhi::shader_library` (the index `conjure_add_shaders` built), an
optional `rhi::swapchain` (null = headless, every view must name a target), an optional `core::jobs::job_system`
(culling and draw-list building run on it), the cascade and atlas resolutions, and `enableImGui`. The atlas
resolution is clamped to [256, 16384] and rounded down to a power of two, with a WARN when that changes it (3000
becomes 2048); `desc()` still reports the value you passed.
`renderer::create` builds the initial pipelines, binding layouts, fallback resources, and BRDF lookup table.
It can return `SHADER_NOT_FOUND` (naming the shader key), `PIPELINE_CREATION_FAILED`,
`RESOURCE_CREATION_FAILED`, or `INVALID_ARGUMENT`. Some pipelines are built on first use, including those
for [mirrored meshes](#mirrored-meshes).

## Uploads and GPU ids

`upload_mesh(assetId, mesh)` and friends copy the payload bytes immediately, reserve a slot and return a
`gpu_mesh_id` (`gpu_texture_id`, `gpu_material_id`, `gpu_environment_id`) that is valid at once; until the upload
runs at the start of a later frame a mesh, texture or environment id draws the fallback, and a material id draws
the default material ([Material slots](#material-slots)). Uploading under an asset id already known replaces
the GPU mirror and keeps the id. `release_*` makes the id stale immediately. If the last upload flush was
at frame N, the cache drops its deferred references at the first collection on or after N + `bufferCount` + 2,
or N + 4 without a swapchain. Call `find_*` on the render thread. These lookups take the cache mutex.
A stale id draws the fallback and WARNs once. Uploads are budgeted (`UPLOAD_BUDGET_BYTES_PER_FRAME`, 64 MB per
frame); `render_stats::uploadsPending` says how many wait.

> [!TIP]
> Upload textures before the materials that use them: a material resolves its textures by asset id at upload
> time (`find_texture`), and a texture that arrives later is picked up at the next flush.

### Material slots

Magenta means something is broken; an empty slot is not broken. A `mesh_instance` material slot left at the null
`gpu_material_id` draws the renderer's **default material**: a lit grey (linear base colour 0.18, metallic 0,
roughness 1) shaded by the diffuse term alone, with no specular highlight or reflection. It is not an asset and
nothing names it; the slot stays empty. `failed_material_id()` (`conjure/renderer/gpu_ids.h`) is the reserved id of
a broken material, which draws the magenta fallback.

| The slot holds | It draws | Counted in `fallbacksUsed`, logged |
|---|---|---|
| the null id (an empty slot) | the default material | no |
| a material id whose upload has not run yet (queued, or held back by the upload budget) | the default material | no |
| a material id the device built | that material | no |
| `failed_material_id()` | the magenta fallback | yes; one WARN per renderer for all such draws |
| a material id the device refused to build | the magenta fallback | yes; the upload logged an ERROR |
| a stale or unknown id | the magenta fallback | yes; a WARN once per id (the first 1024 ids) |

The engine's extraction fills each slot of a `mesh_renderer_component`: the uploaded id when `find_material` has
one; the null id while the material asset is still loading, so a scene that is opening draws grey, not magenta;
and `failed_material_id()` when the asset failed to load, was never loaded, is not in the asset database (a
deleted `.cmat`, a dangling uuid) or is not a material. The engine also logs a WARN each time a material asset
fails to load. Draws of the default material batch apart from every real material and from the fallback.

## Describing a frame

| `render_scene` member | Meaning |
|---|---|
| `views` | up to `MAX_VIEWS` `render_view`s: `cameraData` (`camera`), `viewFromWorld`, `cameraPosition`, `viewport` (empty = whole target), `target` (invalid = swapchain), `flags` (`DRAW_DEBUG`, `NO_POST_PROCESS`, `SKIP_SHADOWS`, `ISOLATED_SHADOWS`, `KEEP_COVERAGE_ALPHA`, `CLEAR_TARGET`), `layerMask`, `outline` ([Outlining a selection](#outlining-a-selection)) |
| `meshes` | `mesh_instance`: `mesh`, `materials[MAX_MATERIAL_SLOTS]`, `worldFromLocal`, `worldBounds` (used for culling: fill it), `entityId` (the id debug views show, the tie between blended parts at the same depth, and what an outline looks up), `layerMask`, `castsShadows`, `receivesShadows`, `colour` (linear RGBA, multiplied into every slot); `allocate_meshes(count)` sizes the array once so jobs can fill ranges |
| `lights` | `light`: `type` (`DIRECTIONAL`, `POINT`, `SPOT`), `position`, `direction`, `colour`, `intensity` (lux or candela), `range`, `innerRange`, `attenuation`, and `falloff` ([How a point light fades](#how-a-point-light-fades)), cone angles, `sourceRadius`, `castsShadows`, `filter`, `shadowResolution` (256, 512 or 1024) |
| `sprites` | `sprite` values in `WORLD` or `SCREEN` space; sorted and batched by the renderer |
| `particles` and `particleGroups` | World-space samples and optional bounds for culling consecutive groups |
| `environment` | `environment_settings`: the environment id, intensity and rotation |
| `postProcess`, `shadows`, `ssao` | `post_process_settings` (`exposure_mode::AUTOMATIC`, the default, or `MANUAL` at `manualEv100`, 0 by default ([Light units and exposure](#light-units-and-exposure)), EV limits, bloom, `tonemap_operator::ACES_FITTED`, `REINHARD_EXTENDED`, `AGX` or `NONE`), `shadow_settings` (cascades, filtering), `ssao_settings` |
| `regions` | `post_process_region`s that change some of those settings near a place, in blend order ([Local Post-Processing](#local-post-processing)) |
| `debugDraw` | a `debug_draw_buffer` of lines for this frame |
| `uiLists`, `uiListCount` | the game UI's `ui_draw_list`s; fill them through `add_ui_list()` and read them through `ui_lists()` ([The game UI's draw path](#the-game-uis-draw-path)) |
| `frameIndex`, `deltaSeconds` | timing for exposure adaptation |

`camera` is projection only (`PERSPECTIVE` with `verticalFovRadians` or `ORTHOGRAPHIC` with
`orthographicHeight`, near and far planes); the view's `viewFromWorld` matrix places it. `clip_from_view(camera,
aspect)` builds the reverse-Z projection, `frustum_from_clip` the culling planes and `ray_from_viewport` a picking
ray from a pixel.

**Following a Scene Camera.** For a second picture through a moving camera, set
`view.poseCamera = entity.to_u64()` before calling `submit_view(view)` on the render thread.
Use the camera entity's packed index and generation. Supply a fallback pose and choose the lens,
target, and viewport when you submit the view.

During extraction the engine reads the camera's `render_world_transform` alongside the objects in
the picture. This includes parent motion and interpolation. It updates only `viewFromWorld` and
`cameraPosition`. A zero or stale handle, a missing camera or render transform, or a standalone
renderer without engine extraction leaves the submitted pose intact. Submit again each frame.

In a perspective view `farPlane` measures distance from the camera. Turning in place preserves the range
of meshes, world sprites, and particles. The renderer draws a mesh that reaches across the limit whole.
Debug lines have no distance limit. An orthographic view ends at a flat plane.

Everything beyond a budget is clamped and counted, never fatal: views past `MAX_VIEWS` are skipped
(`render_stats::viewsSkipped`), lights past `MAX_LIGHTS_PER_VIEW` dropped (`lightsDropped`), sprites past
`MAX_SPRITES_PER_FRAME` dropped (`spritesDropped`), debug vertices past `MAX_DEBUG_VERTICES` refused
(`debug_draw_buffer::dropped_count()`, never logged), and a timed debug shape that would take its list's timed vertices
past the same limit refused whole (`debug_draw_stats::timedShapesDropped`, one WARN; see [Sprites and debug
drawing](#sprites-and-debug-drawing)). A view whose `camera` `clip_from_view` would reject (near not above zero, far not
beyond near, a field of view outside (0, pi), an orthographic height not above zero, or a non-finite value) renders with
those fields clamped or reset to the defaults. A view naming a render target the renderer does not know, for example one
that was destroyed, is skipped and counted in `viewsSkipped`.

A mesh has at most `MAX_MESH_SUBMESHES` (65,536) parts, the limit `mesh_asset` enforces when it is built or loaded, and
the draw lists order every one of them. Opaque and masked parts sort by variant, material, mesh, part and depth in a
64-bit key that has room for four bits of the part number, so a list holding a part numbered 16 or more sorts once more,
stably, on the part's high bits; a frame without such a part sorts once. Instances batch together only when the whole
part number matches, never on the key alone. Blended parts sort back to front, and parts at the same depth fall back to
`mesh_instance::entityId`, then to the order they were added, so the parts of one entity keep their mesh order on every
start.

Instances with different `colour` values can still batch together. On a masked material the instance
alpha also cuts the silhouette in the depth and shadow passes, so use an alpha of 1 for a tint alone.

A material preview overrides one material's numeric factors across views. Cancelling puts back the
last uploaded factors, including changes from a reload during the preview.

> [!NOTE]
> The log tells you when a problem began, the statistics how big it is now. A WARN is written by the frame in
> which a problem starts and not again while it lasts, even when its size changes: 70 000 sprites one frame and
> 90 000 the next is one line, not two. A later frame that checks and finds the problem gone arms the WARN again.
> This holds for views, lights and sprites over their budget; per view index for a clamped camera and an unknown
> render target; and for a swapchain that refuses to acquire a back buffer (the frame is skipped, `viewsSkipped`
> is the scene's view count) or to present.
>
> Not every frame checks everything. A frame skipped at the acquire never checks its views. The light budget and a
> view's camera are checked only when a view is drawn, and the per-view state belongs to the position in
> `scene.views`, not to the view: a frame with fewer views leaves the higher positions as they were. A view
> targeting the swapchain of a renderer created without one is logged once for the life of the renderer.

### Mirrored meshes

Pass the complete `worldFromLocal` matrix, including any reflection inherited from a parent. A negative
determinant of its upper 3 × 3 reverses the front face for a one-sided mesh in depth, colour, and shadow
passes. Two reflections cancel. Leave the triangle order and tangent signs in the mesh alone.

Opaque and masked one-sided instances with opposite winding form separate batches. Blended parts keep
their depth order. Two-sided instances can still share a draw. An instance flag corrects their front and
back normals and the handedness of the tangent frame used by normal maps.

The first frame containing a reflection builds the extra pipelines it needs before recording draws.
The two shadow pipelines work at every sample count. Five depth and colour pipelines are built per count.
A refusal above one sample falls back to fewer samples. If the device refuses even the single-sample
set, the entire frame uses ordinary winding. Reflected faces may disappear or look inside out.

This fallback warns once until a frame renders successfully with mirrored winding. Creation can take
seven calls to the device, so the next attempt waits at least 60 frames and runs only when needed.

### Local lights and shadows

A view draws an instance when the two layer masks share a bit (`instance.layerMask & view.layerMask`). The sun's
shadow cascades are culled with each view's own mask. The shadows of spot and point lights live in one atlas
shared by the views of the frame. By default its casters use the union of the masks of views drawing
shadows, excluding debug views and those with `SKIP_SHADOWS`. A view with `view_flags::ISOLATED_SHADOWS` uses only the
casters on its own mask for those shadows too, as its cascades do, and its mask stays out of the union; the atlas
is drawn again once at each change of caster set along the view order. The editor's camera views are isolated.

Local lights are ranked by intensity, range, and distance from the first view's camera. A spot needs one
tile and a point light needs six together. Unchanged requests keep their tiles unless a higher-ranked
light would get no shadow even at 256 pixels per tile. The lowest-ranked reservations give way first.
A reduced shadow grows only after the larger size fits for two consecutive frames. Check
`render_stats::shadowTilesDropped` for the number of lights left without a shadow.

An orthographic view uses parallel tile sides for local lights. Its ambient occlusion radius covers the
same number of pixels at every depth. A perspective view projects that radius using the surface depth.

> [!NOTE]
> Every view sees the local-light shadows of its own casters, whatever the view order. A view may also see the
> shadows of casters on layers that only another view renders.

### Light units and exposure

A light's `intensity` is lux for a directional light and candela for a point or spot light, but every scene the
engine makes is lit at an EV 0 scale: a default `light` is a point light of intensity 10 (10 candela; 10 lux once it
is directional, as the stress-test sample's Sun is), and the golden scenes' Suns are 3.0 at an explicit manual EV100
of 0. `post_process_settings::manualEv100` defaults to 0 to match, so `exposure_mode::MANUAL` shows such a scene as
it was authored. A physically scaled scene, such as a sun of about 100000 lux, uses `exposure_mode::AUTOMATIC` (the
default mode) or a manual EV100 of about 12.

The lights are not the whole scale. An environment's `intensity` is part of it, and so is any sun disc in its HDR,
which lights the scene without a shadow through the environment's ambient (SH9 diffuse and prefiltered specular). A
bright sky therefore needs a higher EV100: the feature-test sample's sky puts more light on its ground than its Sun
does, and its camera sets a manual EV100 of 0.75. With an invalid environment id the renderer draws no
sky and uses grey ambient at intensity 1. Changing `environment_settings::intensity` then has no effect.

`exposure_mode::AUTOMATIC` agrees with `MANUAL` at EV100 0 only when the metered average luminance `L` is 0.125. A
frame with a brighter average shows darker than `MANUAL` at EV100 0 by `log2(L / 0.125)` EV, and a frame with a
darker average shows brighter by the same rule. This holds once adaptation has settled, with the same
`exposureCompensation` in both modes, and inside the `[minEv100, maxEv100]` range `AUTOMATIC` is clamped to.

`exposureCompensation` brightens above 0 and darkens below it, in both modes, as on a camera: 1 doubles the brightness
of the picture and -1 halves it. In `AUTOMATIC` the `[minEv100, maxEv100]` range still holds, so at its end a further
compensation changes nothing.

> [!WARNING]
> Exposure and light values must come from the same scale. A physically scaled scene under `MANUAL` at the default
> EV100 of 0 blows out to white, and an EV 0 scene under a manual EV100 of 12 is black.

### Local Post-Processing

A `post_process_region` changes chosen post-process and ambient occlusion settings while a view's `cameraPosition` is in
or near a box or a sphere. Suppose a cave needs +2 EV and `fadeDistance` is 4 metres. With a scene compensation of 0, a
camera 2 metres outside the shape gets +1 EV, and one inside it gets the full +2.

`region_weight(shape, point)` is 1 inside the shape and on its edge. Outside, it falls to 0 over `fadeDistance` world
metres along a smoothstep, with rounded edges and corners around a box. A distance of 0 is a hard edge.

`effective_view_settings(scenePostProcess, sceneSsao, view, regions)` gives the groups one view renders with:

1. It starts from the scene's groups and applies `render_scene::regions` from first to last. Each region blends from the
   result of the one before.
2. A setting takes part only when its `std::optional` holds a value. Numbers blend by the weight. The exposure mode, the
   tonemapper, the AgX look, and the two on/off settings switch when the weight reaches 0.5.
3. A region that sets one exposure limit never moves the other. Where the two cross, the lower limit wins.
4. A group named in `render_view::settingsOverride` replaces the result with the view's own.

`make_post_process_region(volume, world)` in `components.h` builds a region from a `post_process_volume_component` and
its pose. It clamps the enabled values to their ranges. The absolute scale of each axis sizes a box, and the largest one
a sphere. `offset` follows the scale and the rotation. It returns nothing for a volume without an enabled setting or
with a collapsed shape. `make_post_process_shape` places the shape alone, whatever the volume sets.

> [!TIP]
> For a smooth change, keep the exposure mode and the tonemapper fixed and blend `exposureCompensation`. To fade bloom or
> ambient occlusion out, leave it on and blend its intensity to 0.

### Exposure History

Automatic exposure adapts from the EV100 it had in the last frame. Until the first scene with a region is drawn, that
history belongs to the view's position in `scene.views`. From then on it belongs to the pair of camera and render target,
so views can change their order and a capture of the same camera into another target adapts on its own.

- `render_view::exposureCamera` names the camera. The engine sets the entity's packed index and generation for the main
  camera. At 0 the renderer uses `poseCamera`, and with that at 0 too, the target alone.
- Drawing one pair several times in a frame meters it once.
- A new pair starts at its metered brightness. One that changes from `MANUAL` to `AUTOMATIC` starts from the manual EV100
  less the compensation, and adapts from there.
- There are `MAX_VIEWS` histories. When all are taken, a new pair replaces the one drawn longest ago, which starts afresh
  if it returns.

Destroying a render target drops its histories. `renderer::forget_camera_exposure(camera)` drops those of a camera on
every target. The engine calls it when an entity loses its `camera_component`. Once none is left, the view's position
counts again until the next region appears.

### How a point light fades

`light::range` is where a point or spot light ends. Three more fields shape a point light on the way there:

| Field | Default | Meaning |
|---|---|---|
| `innerRange` | `0` | metres around the light with constant brightness |
| `attenuation` | `NATURAL` | `NATURAL` fades by the square of the distance and reaches zero at `range`; `SMOOTH` is a smooth transition from `innerRange` to `range` |
| `falloff` | `1` | the exponent of `SMOOTH`, clamped to 0.1 to 8 |

### Outlining a selection

`render_view::outline` draws a line around chosen entities in one view, over its final picture. It is a shared
`selection_outline {members, colour, width, volumes}`; the editor sets it for the Scene view, and a game's cameras have
none.

- `members` holds one `outline_member {entityId, group, entityGeneration}` per entity, sorted by `entityId`, each once.
  Entities with the same `group` get one line around all of them. Groups are numbered from 1 without gaps.
- `entityGeneration` must match the `mesh_instance`'s, so an entity that took over a destroyed one's slot is not
  outlined.
- `colour` is a display colour with straight alpha, and `width` is in pixels of the view's target, at most 16. An alpha
  of 0 or a width that is not above zero draws nothing.
- `volumes` holds the `post_process_shape`s to tint in `colour`. The tint grows with the change in weight along each line
  of sight up to the nearest opaque surface, and fades out as the camera enters the shape. It needs no members.

## The window: clearing and colour encoding

### Clearing the back buffer

A view without a `target` draws into the swapchain's back buffer. By default the renderer clears nothing there,
because a game's cameras cover the whole window. A window that the views do not cover calls
`set_back_buffer_clear(colour)`: the editor, whose panels cover it, or a game that letterboxes its cameras. Every
frame then clears the back buffer to that colour right after acquiring it, before any view and before the ImGui
pass, so a pixel that nothing draws shows the colour instead of an older frame.

- `back_buffer_clear()` returns the colour as you gave it; `set_back_buffer_clear(std::nullopt)` turns the clear off.
- `render_stats::backBufferCleared` is true for a frame that cleared.
- Without a swapchain there is nothing to clear, and a frame skipped at the acquire clears nothing.
- Where the back buffers cannot be transfer destinations (`rhi::swapchain::back_buffer_transfer_destination()` is
  false, as on a Vulkan surface without `TRANSFER_DST`), the renderer draws the colour over the whole back buffer
  instead. That stores the same value and counts one more draw call.

The colour is display-referred sRGB in 0 to 1, as a designer or a theme file writes it: `#1E1F24` is
`(30 / 255, 31 / 255, 36 / 255, 1)`. The renderer converts it to the swapchain's encoding once, when you set it, so
the window shows exactly that colour whatever the format: linearised for an `RGBA8_SRGB` or float swapchain,
unchanged for `RGBA8_UNORM` and `BGRA8_UNORM`. Alpha is never converted, channels outside 0 to 1 are clamped, and a
NaN channel reads 0.

```cpp
#include "conjure/renderer/renderer.h"

#include <optional>

using namespace conjure;

// A letterboxed game: the bars outside the camera's viewport show #1E1F24, never an older frame.
void set_letterbox(renderer::renderer &frame, bool letterboxed) {
    if (!letterboxed) {
        frame.set_back_buffer_clear(std::nullopt);    // the camera covers the window again
        return;
    }
    frame.set_back_buffer_clear(math::vec4(30.0f / 255.0f, 31.0f / 255.0f, 36.0f / 255.0f, 1.0f));
}
```

> [!WARNING]
> `set_back_buffer_clear` belongs to the render thread (the main thread today), like `render()`.

### Display encoding

A colour target stores one of three things:

| Target format | Stores | Who encodes sRGB |
|---|---|---|
| `RGBA8_SRGB`, `BGRA8_SRGB` | linear values | the hardware, on write |
| `RGBA16_FLOAT`, `R11G11B10_FLOAT` | linear values | nobody: the values stay linear |
| `RGBA8_UNORM`, `BGRA8_UNORM` | display values (sRGB-encoded) | the renderer's shaders, before writing |

The game runtime and the editor both present through an `RGBA8_UNORM` swapchain, so ImGui's colours and the game
UI's land as authored and blend in sRGB space, the way ImGui, the editor's themes and UI authoring tools assume.
The renderer therefore always finishes a view's image in an `RGBA8_SRGB` intermediate, and the final blit encodes
sRGB in its shader on the way into the back buffer. A headless runtime's off-screen target
(`rendering.offscreenWidth` x `offscreenHeight`,
[Rendering without a window](../../engine/guides/running-the-engine.md#rendering-without-a-window)) stands in for
the swapchain and does the same: it is `RGBA8_UNORM`, the scene reaches it through the same intermediate and blit,
and its read-back holds the sRGB-encoded bytes the blit wrote. So does any other `RGBA8_UNORM` render target. An
`RGBA8_UNORM` image therefore never holds linear values: it holds the same display bytes that an `RGBA8_SRGB` image
of the same view reads back as.

The renderer still accepts an `RGBA8_SRGB` swapchain from a host that creates its own: the view's linear values then
go straight into the back buffer with no blit and the hardware encodes them, but no game UI can draw into it (see
[The game UI's draw path](#the-game-uis-draw-path)).

`BGRA8_UNORM` is the same kind of target in the other channel order, and only a swapchain has it. A Vulkan surface
that does not offer the requested format gets a swapchain of the same class instead, with a WARN naming both:
`RGBA8_UNORM` becomes `BGRA8_UNORM` (and `RGBA8_SRGB` becomes `BGRA8_SRGB`), as on an X11 surface that offers only
BGRA ([Devices and swapchains](../../rhi/guides/devices-and-swapchains.md#swapchains)). The renderer treats the
substitute exactly like the format you asked for: the blit and ImGui encode sRGB in their shaders, and the
back-buffer clear keeps the colour as given, as for `RGBA8_UNORM`. A render target cannot be `BGRA8_UNORM` (see
[Targets and read-back](#targets-and-read-back)).

`render_view::background` is what a view's final image shows where nothing drew: no geometry, sprite, debug line
or sky. It is a `core::rgba8` display colour, 8 bits per channel like a UI colour, and its alpha is not used. The
renderer adds it after exposure, bloom and the tonemap curve, so it is never exposed, bloomed or tonemapped, and
the encoding on the way out turns it back into the bytes you gave: a colour taken from a theme reads back
unchanged from an `RGBA8_SRGB` and from an `RGBA8_UNORM` target. A scene with an environment covers it with the
sky. Opaque black, the default, leaves the image as it would be without a background.

### Keeping the coverage: `view_flags::KEEP_COVERAGE_ALPHA`

Every view's final image is opaque: alpha 1 on every pixel of its viewport, so a screenshot or a `read_back` of
the target holds what the window shows. A view with `view_flags::KEEP_COVERAGE_ALPHA` is the exception. Its image
keeps the scene's coverage as alpha: 0 where nothing drew, 1 under a solid surface or the sky, and the blended
coverage in between. `render_view::background` is not added. Use it for a picture you show over a backdrop of your
own; the editor's Scene panel draws its themed backdrop and grid, and they show wherever the scene drew nothing.

> [!WARNING]
> A `KEEP_COVERAGE_ALPHA` image is not opaque: where nothing drew, its alpha is 0. Composite it over something,
> for example in ImGui, which blends by alpha, rather than using it as an opaque picture (a screenshot, a sprite).

## Anti-aliasing

The renderer has two kinds of [anti-aliasing](../../../project-reference/glossary.md), set once for every view it draws
(`anti_aliasing_settings`). They are independent: either, both or neither can be on, and both are off by default.

- **[MSAA](../../../project-reference/glossary.md)** (`msaaSampleCount`: 1 is off, then 2, 4 or 8) renders the HDR, depth and normal targets
  with that many samples per pixel and resolves them before exposure (the passes `msaa_depth_resolve` and
  `msaa_hdr_resolve`). It smooths the edges of geometry, on every view.
- **[FXAA](../../../project-reference/glossary.md)** (`post = post_anti_aliasing::FXAA`) filters the tonemapped image before the screen
  sprites (the pass `fxaa`). It also smooths the shading and alpha-test edges MSAA leaves, and it softens pixel art.
  `fxaaSubpixel` sets how much it softens: 0 filters edges only (the sharpest), 1 is the softest, 0.75 by default.
  Views that do not post-process skip it.

The value is the anti-aliasing group of the rendering settings: the project's `rendering.defaults.anti_aliasing`
([project file](../../engine/guides/running-the-engine.md#projectjson)), replaced by the group of a scene's
`render_settings` component that sets `overrideAntiAliasing`, resolved into `render_scene::antiAliasing` every frame. It
has no camera layer: one value renders every view, because the sample count fixes pipelines and targets, so a camera
without post-processing still renders with MSAA, never with FXAA.

The renderer is created with `renderer_desc::antiAliasing`; the engine passes the project's value, so that count's
pipelines exist from the first frame. Each `render()` then uses its scene's group. `set_anti_aliasing(settings)`
overrides the scene's group from the next frame, whatever later scenes carry, until `clear_anti_aliasing_override()`;
a script's `Rendering.AntiAliasing` sets the same override. `anti_aliasing()` returns the value in effect: the override
while one is set, otherwise the group of the scene the last `render()` was given (`renderer_desc::antiAliasing` before
the first).

```cpp
#include "conjure/renderer/renderer.h"

using namespace conjure;

// An options menu's "4x MSAA and FXAA", above the project's and the scene's. Render thread; next frame on.
u32 apply_high_quality(renderer::renderer &target) {
    renderer::anti_aliasing_settings settings = {};
    settings.msaaSampleCount = 4;
    settings.post = renderer::post_anti_aliasing::FXAA;
    settings.fxaaSubpixel = 0.5f;
    target.set_anti_aliasing(settings);
    // The count the frames will use: 4, or the largest count below it that this GPU has.
    return renderer::effective_msaa_sample_count(settings.msaaSampleCount, target.supported_msaa_sample_counts());
}
```

- `create()` and `set_anti_aliasing()` sanitise the value first, with one WARN when they change it: the sample count
  becomes the largest of 1, 2, 4 and 8 not above it (0 becomes 1), a `post` outside its enum becomes `NONE`, and
  `fxaaSubpixel` is clamped to [0, 1] (a NaN becomes 0.75). `sanitise(anti_aliasing_settings &)` does the same to a
  value of your own.
- A sample count the GPU lacks renders with the largest one it has below it. `supported_msaa_sample_counts()` is a
  mask of the counts this renderer can use, whose bit value is the count (bit 1 is always set), and
  `effective_msaa_sample_count(requested, mask)` gives the outcome. `anti_aliasing()` returns the value in effect, not
  as lowered; `render_stats::msaaSampleCount` reports the count a frame used.
- `render()` settles the anti-aliasing before it acquires the back buffer, so a scene that changes the group renders
  the new count from its own frame on.
- When the device refuses a multisampled pipeline or target during a frame, the renderer logs one ERROR, renders that
  frame or the next with a lower count, and never retries the refused one.

> [!WARNING]
> `set_anti_aliasing()`, `clear_anti_aliasing_override()`, `anti_aliasing()` and `supported_msaa_sample_counts()`
> belong to the render thread (the main thread in v1), like `render()`.

> [!NOTE]
> A multisampled set of targets is large: about 133 MB per view at 1080p and 4x. When a view's size or sample count
> changes, the renderer releases the old set within `TRANSIENT_MSAA_EVICTION_FRAMES` (3) frames instead of the usual
> 120.

Lit surfaces also get specular anti-aliasing on their roughness, always on: where the shading normal changes quickly
across a pixel (fine normal-map detail, a glossy curve far away), the highlight widens a little instead of flickering,
and a badly aliasing surface stays glossy rather than turning fully rough. Under MSAA the texture coordinates are
interpolated at the centroid, so a pixel on a triangle's edge never samples outside that triangle's part of the
texture, such as a neighbouring tile of an atlas.

## Targets and read-back

`create_render_target(render_target_desc {size, colourFormat, withDepth})` returns a `render_target_id`;
`get_render_target(id)` gives `size()`, `colour_texture()` (a `gpu_texture_id` you may draw as a sprite or in
ImGui) and `frames_rendered()`; `resize_render_target(id, size)` recreates its textures and keeps both the target
id and the `colour_texture()` id, so a sprite or an ImGui handle that shows the target keeps working after the
resize; `destroy_render_target(id)` frees it. `read_back(id)` waits for the GPU and returns a `core::image`
(RGBA8); on the null device the image is zero-filled and the right size. It fails with `NOT_FOUND` for an unknown
target, `rhi_error::DEVICE_LOST` on a lost device and `RESOURCE_CREATION_FAILED` when the staging texture cannot be
created or mapped, never with a blank image. A target that only the game UI drew into, through a UI-only view, reads
back as the UI on opaque black ([The game picture and the UI-only view](#the-game-picture-and-the-ui-only-view)).
`is_render_target_colour_format(format)` tells you which
`rhi::texture_format`s a target accepts: `RGBA8_UNORM`, `RGBA8_SRGB` (the default), `BGRA8_SRGB`, `RGBA16_FLOAT` and
`R11G11B10_FLOAT`.

> [!WARNING]
> An `RGBA8_UNORM` target holds display values (see [Display encoding](#display-encoding)). `read_back` and ImGui
> show it right, but a sprite, or anything else that samples it as colour, takes those values as linear and the
> picture comes out washed out. For a target you draw as a sprite, use `RGBA8_SRGB` or a float format.

## Particle Emitters

Use `particle_emitter_component` for an effect that follows a scene object. The engine keeps the live
particles separately. Only the settings travel with the scene or prefab. See
[Particle Emitter](../../../../api/particle-emitter.md) for the controls and burst limits.

For a custom frame, supply `particle` values in `render_scene::particles`. Each carries its world position,
side length, colour, texture, texture key, and blend choice. Keep the list within `MAX_WORLD_PARTICLES`
in `conjure/renderer/particles.h`. The renderer takes the first 16,384 entries before culling.
A `particle_group` can save per-particle checks for a whole spray outside a view. Give it a conservative
world bound including the corners of the quads and an exclusive end index. Each group starts where the
previous one ended. The renderer tests any remaining particles individually.
In perspective the renderer rejects a group or particle only for distance when its bounds lie wholly beyond Far.
The emitter itself can be out of view. The Scene view budgets up to 10,000 m of extra reach for each
active emitter when fitting its automatic Far. `particle_reach` uses the longest lifetime, highest speed,
gravity, and larger endpoint size. This cap affects the fit alone. A game camera uses its own Far.

The renderer faces the quads towards each camera and draws them in the world sprite pass, after all
world sprites. Ordinary alpha draws back to front, with input order breaking ties. Additive runs follow
and preserve the target's coverage alpha. Both test depth without writing it. A view can supply its own
`render_view::particlePreview` and `particlePreviewBounds` to replace the world list for that view alone.

## Sprites and debug drawing

A `sprite` has a texture id, a `worldFromLocal` matrix (pixel space, y down, for `SCREEN` sprites), a UV
rectangle, a colour, a `size` (world units or pixels), a `sprite_space` and a layer / order pair; the renderer
sorts world-space sprites with the 3D scene and screen-space ones on top.
`sprite_batcher` is the CPU batching the renderer uses, exposed for tools that want the vertex runs. Past
`MAX_SPRITES_PER_FRAME`, screen-space sprites (the HUD) keep their place: the world-space sprites last in sort
order, the front-most ones, are dropped first. `dropped_count()` says how many the last `build` dropped (the
renderer reports its own batcher's count as `render_stats::spritesDropped`). The WARN naming the count per space
is logged by the build in which the overflow starts and not again until a build has dropped nothing; `clear()`
resets the count but does not arm the WARN.

Within a space, sprites sort by layer, then order, then `textureKey`, all ascending, and each draws over the ones before
it, so within a layer a higher order is in front. Sprites equal in all three keep the order they came in. `textureKey`
is the low 31 bits of the texture asset's uuid hash, 0 for none, which the engine's extraction fills; two sprites tied
on layer and order therefore stack the same way on every start, whatever order their textures loaded in or which GPU
slot each took, a hot reload included. A run, the vertices one draw call covers, still ends wherever the GPU texture or
the space changes, so tied sprites with different textures draw as separate runs.

> [!TIP]
> A caller that fills `render_scene::sprites` itself gives each texture its own stable, non-zero `textureKey`. With
> equal keys, the default 0 included, sprites tied on layer and order keep their input order, and every texture change
> starts a new run and costs a draw call.

### Sprite Animation

Add `sprite_animation_component` beside `sprite_component` to choose a pose from a
[sprite sheet](renderer-assets.md#sprite-sheets). In `conjure/renderer/components.h`, `frame`
and `clip` are string IDs. An empty clip selects the still frame, which defaults to the first cell.
A named clip starts at its first frame. Looping is on by default. Set `loop` to false to hold the
last frame at the end. The `speed` multiplier defaults to 1. Speed zero pauses the clip.

The engine advances each active animation in `SYNC`, once for all views. Only simulated frames
supply elapsed time. A new clip spends its first update on its first cell. Subsequent updates
advance by elapsed seconds times speed times the clip's frame rate. Reimporting a sheet with
the same selected clip and frame range preserves the cursor. Changing its range restarts it.

Extraction changes the UV rectangle on the sprite sent to the renderer. It leaves the component's
rectangle intact, so it can still use that rectangle if the sheet or name is missing. Before the
first sync, `authored_uv` resolves the saved pose without creating a clock.

### Debug Drawing

`debug_draw_buffer` collects lines (`line`, `box`, `sphere`, `frustum`, `axes`, `grid`); each shape takes a
`debug_depth` after its colour (after `length` for `axes`; `sphere` takes its segment count after it):
`debug_depth::TESTED` (the default, hidden behind geometry) or `debug_depth::OVERLAY` (drawn on top).
`render_scene::debugDraw` is one. `debug_draw` keeps shapes alive for a duration: `line(...,
durationSeconds, depth)`, `tick(deltaSeconds)` and `append_to(buffer)` each frame. `debug_depth` is a typed
argument, so it can never be passed where the facade expects the duration. Vertices dropped at the
`MAX_DEBUG_VERTICES` cap are counted by `dropped_count()` and carried along by `append` and `append_to`.

The shapes `debug_draw` keeps for a duration have a limit of their own: at most `MAX_DEBUG_VERTICES` vertices in the
depth-tested list and as many in the overlay list. A timed call that would take either past it is refused whole, never
cut, and counted in `stats().timedShapesDropped`. The first refusal logs one WARN,
`debug_draw: dropping timed shapes that exceed MAX_DEBUG_VERTICES (1048576) per depth mode`, and the next waits until a
`tick` ends a frame that refused nothing with both lists at most half full. The vertices of an expired shape, and all of
them after `clear()`, are free again, and a shape with no vertices takes no entry.

```cpp
scene.debugDraw.box(bounds, math::vec4(1.0f, 0.0f, 0.0f, 1.0f), renderer::debug_depth::OVERLAY);
debugDraw.line(from, to, math::vec4(0.0f, 1.0f, 0.0f, 1.0f), 2.0f);   // depth-tested, kept for two seconds
```

World-space sprites and debug lines draw into the HDR target before exposure, bloom and the tonemapper, so they
are post-processed like the 3D scene: a debug colour scales with the exposure, and a bright sprite can bloom.
Screen-space sprites draw after the tonemapper and keep their authored colours.

> [!TIP]
> A 2D game whose world sprites should keep their authored colours sets `camera_component::postProcess` to
> `false` (a hand-built view sets `view_flags::NO_POST_PROCESS`). The view then skips exposure and bloom and
> tonemaps with `NONE`.

## The game UI's draw path

The renderer draws the game UI from draw lists that something else has laid out; it never lays out UI itself. A
`ui_draw_list` (`conjure/renderer/ui_draw_list.h`) holds what one UI context draws into one target in one frame.
`render_scene::add_ui_list()` returns the frame's next list, empty and aimed at the swapchain:

```cpp
#include "conjure/renderer/render_scene.h"
#include "conjure/renderer/ui_draw_list.h"

using namespace conjure;

// A translucent 64 x 32 panel at (16, 16) of 'target': an RGBA8_UNORM render target, or invalid for the swapchain.
void add_panel(renderer::render_scene &scene, renderer::render_target_id target) {
    renderer::ui_draw_list &list = scene.add_ui_list();
    list.target = target;
    const u32 colour = 0xC0302820u;             // straight alpha, display-referred, red in the low byte
    list.vertices.push_back({math::vec2(16.0f, 16.0f), math::vec2(0.0f), colour, 0});
    list.vertices.push_back({math::vec2(80.0f, 16.0f), math::vec2(0.0f), colour, 0});
    list.vertices.push_back({math::vec2(80.0f, 48.0f), math::vec2(0.0f), colour, 0});
    list.vertices.push_back({math::vec2(16.0f, 48.0f), math::vec2(0.0f), colour, 0});
    list.indices = {0, 1, 2, 0, 2, 3};
    renderer::ui_draw_command command = {};     // SOLID: the vertex colour, no texture
    command.clip = math::rect{math::vec2(16.0f, 16.0f), math::vec2(80.0f, 48.0f)};
    command.indexCount = 6;
    list.commands.push_back(command);
}
```

| `ui_draw_list` member | Meaning |
|---|---|
| `target` | the `render_target_id` to draw into; invalid is the swapchain. A headless renderer has no swapchain, so its lists name a target, such as a headless runtime's off-screen target |
| `viewport` | the pixels of the target that bound every scissor; empty is the whole target |
| `vertices` | `ui_vertex` (24 bytes): `position` in pixels of the target, `uv` as a fraction of the command's texture, `colour` as straight-alpha RGBA8, display-referred as authored with red in the low byte, and `params`, which is reserved |
| `indices` | `u32` indices into the list's own `vertices` |
| `commands` | `ui_draw_command`: a `clip` rectangle in target pixels, a `texture`, `firstIndex` and `indexCount` (whole triangles; a remainder of one or two indices is ignored), the SDF `edgeGain` and a `material` |
| `gamePicture` | `true` for the game's own UI on the picture the player sees (the engine's game UI extraction sets it); such a list's target gets a UI-only view when no camera view renders into it. `clear()` sets it back to `false` |

| `ui_material` | What the command covers is coloured with |
|---|---|
| `SOLID` | the vertex colour; no texture is read |
| `IMAGE` | the vertex colour times the command's texture, which samples white while it is not ready or the id is invalid |
| `SDF_TEXT` | the vertex colour, its alpha times the coverage of a signed distance field page; `edgeGain` is the coverage slope per byte of distance, `spreadPx * pxPerBakePx / (128 * softness)`. The command draws nothing until its page is ready |
| `COVERAGE_TEXT` | the vertex colour, its alpha times a one-channel coverage page: each texel holds how much of that pixel the glyph covers, 0 outside to 255 inside, as the rasteriser wrote it (`DYNAMIC` text from the glyph pool, `RASTER` text from its font's baked pages). The sample itself is the coverage, applied in display space; `edgeGain` is not read. The command draws nothing until its page is ready |

The two text materials sample their page bilinearly with clamped edges, whatever the page's texture entry says, so
the coverage between texels is the one the CPU rasteriser of the UI's golden images computes. The one exception is a
`COVERAGE_TEXT` command with `nearest` set, for a pixel font at a whole multiple of its baked size: it samples the
nearest texel, which keeps the font's pixels square. An `IMAGE` command
samples its texture with the texture's own filter and wrap. A text command whose page is not ready (no id, its
upload pending or failed, or released) is skipped, because the white the texture resolves to would read as the
inside of every glyph.

The scene keeps its lists from frame to frame. `render_scene::clear()`, which `begin_extract()` runs, empties each
list in place and sets `uiListCount` back to 0, so a steady frame's lists do not allocate. `ui_lists()` returns this
frame's lists, the first `uiListCount` elements of `uiLists`, in the order they were added.

### Where the UI draws

Each list draws in the pass `ui_pass`, after the `blit` of the last view of the frame that renders into the list's
target. The UI therefore lands in display space above every 3D pass and every sprite, and below ImGui, which draws
after every view. A view that no list names gets no `ui_pass`, so a frame without UI runs exactly the passes it ran
before. Two views into one target, such as a split screen, draw the list once, after the second view's blit.

`ui_pass` writes each list's vertices and indices once into its own buffers, then draws every command under its
own scissor, with no depth test and a premultiplied blend that equals a straight-alpha blend on colour. The scissor
is `ui_command_scissor(command.clip, bounds)`, where `bounds` is the list's viewport clamped to the target:

- The clip is clamped to the bounds, its minimum truncated and its maximum rounded up to whole pixels, so a
  fractional clip edge keeps the pixel it cuts through.
- A clip outside the bounds, with no area, inverted or with a NaN edge gives the empty rectangle, and the command
  draws nothing. An infinite edge only clamps to the bounds.
- The ImGui backend and the CPU rasteriser of the UI's golden images use the same rule.

### The game picture and the UI-only view

A title or menu scene may have no camera, yet its UI must reach the screen. A list with `gamePicture` set is the
game's own UI on the game picture: the swapchain of a windowed game, a headless runtime's off-screen target, or the
target a host such as the editor's Game panel shows. When no camera view of the frame renders into such a list's
target, the renderer gives that target one **UI-only view** in a free view slot:

1. The target is cleared to opaque black. The clear is the back-buffer clear's: a transfer clear, or the clear
   pipeline's fullscreen draw on a back buffer that cannot be a transfer destination.
2. `ui_pass` runs alone, with no 3D pass, tonemap or blit, and draws every list that names the target, in order.

| Case | Result |
|---|---|
| a camera view renders into the target | no UI-only view; the list draws after that view's blit, as any list does |
| a game-picture list with no command | it still takes the view, so the picture is cleared, and `ui_pass` does not run |
| no game-picture list names the target | no view and no clear: the target keeps what it held |
| two game pictures no camera renders into | one UI-only view each |
| the game picture is not display-referred | it still takes the view and is cleared; its list is refused with the format WARN |
| every view slot is taken, the target is unknown, or it is the swapchain of a renderer without one | no view: the list is refused as one no view renders into |

A UI-only view counts in `render_stats::uiOnlyViews` and in the target's `frames_rendered()`, not in
`viewsRendered` or `views`, which count camera views only. So `read_back` returns the UI on opaque black after a
UI-only frame. The engine's game UI extraction sends one empty game-picture list when its UI stops painting, which
clears the picture a last time, and no list after that (C++ guide:
[The frame, layers and time](../../engine/guides/frame-layers-and-time.md#the-game-ui-each-frame)).

### Display-referred targets and refusals

> [!IMPORTANT]
> A UI list's target must be display-referred: `RGBA8_UNORM`, or `BGRA8_UNORM`, a Vulkan swapchain's substitute
> for it (`ui_target_is_display_referred(format)`). The engine's swapchain and a headless runtime's off-screen
> target are. A `render_target_desc` is `RGBA8_SRGB` by default, so a target that carries UI sets
> `colourFormat = rhi::texture_format::RGBA8_UNORM`.

A list into any other target is refused instead of drawn. In an `RGBA8_SRGB` target the hardware would encode the
display-referred colours a second time, and the UI would come out washed out. The renderer skips the list, counts
it in `render_stats::uiListsRefused` and logs a WARN naming `renderer_error::UI_TARGET_NOT_DISPLAY_REFERRED` and the
target's format. The frame's other lists still draw.

| Refused | When | Counted in |
|---|---|---|
| a list | its target is not display-referred | `uiListsRefused` |
| a list | no view of the frame renders into its target, including the swapchain of a renderer created without one; for a `gamePicture` list, also no UI-only view could be given (a full slot table, an unknown target, a headless renderer's swapchain) | `uiListsRefused` |
| a list | it would give one view 2^32 UI vertices or indices or more | `uiListsRefused` |
| every list of a view | the device refused the view's UI pipeline or `ui_pass`'s buffers | `uiListsRefused` |
| a command | its index range runs past the list, one of its indices is past the list's vertices, its material is unknown, or it is `SDF_TEXT` with an `edgeGain` that is negative, not finite or `UI_MAX_EDGE_GAIN` (2^20) or more; the rest of the list still draws | `uiCommandsRefused` |

Each kind of refusal logs its WARN in the frame in which it starts and not again until a frame without it, like the
budget warnings under [Describing a frame](#describing-a-frame); the counters count every frame. A list with no
command or no index can draw nothing and is skipped without a count. `uiListsDrawn` counts the lists drawn, and
`drawCalls` and `trianglesDrawn` include the UI's draws. The editor's `profiler.frame_stats` reports the three UI
counters.

### Glyph pages

`upload_glyph_page(assetId, width, height, pixels)` puts a page of the UI's glyphs on the GPU: `width` x `height`
bytes, rows top to bottom, as an `R8_UNORM` texture with one mip, sampled with clamped edges, bilinearly unless the
command sets `nearest`. It returns a
`gpu_texture_id` at once, which an `SDF_TEXT` or `COVERAGE_TEXT` command names as its `texture`.

- Like `upload_texture`, the page goes up whole at the start of a later frame, and text that names it draws nothing
  until then.
- Uploading again under the same asset id keeps the id. A page of the same size is written into the same texture,
  so nothing is rebound; a new size replaces the texture. Under a null asset id every call makes a new entry.
- The page is a texture entry like any other: `find_texture(assetId)` finds it and `release_texture` drops it.
- A size of 0, a side past `texture_asset::MAX_DIMENSION` or a byte count other than `width * height` is refused
  with a WARN and an invalid id.

> [!WARNING]
> `upload_glyph_page` may be called from any thread, like the other `upload_*` calls. `add_ui_list` belongs to the
> thread that fills the scene: between `begin_extract()` and `end_extract()`, or before the scene goes to
> `render(scene)`.

## Frames in flight and window resizes

At most four frames are in flight, with or without a swapchain. Before it records, `render()` waits for the GPU to
finish the frame it submitted four frames earlier (`rhi::device::wait_for_submission`), so a headless renderer, which
no swapchain holds back, never runs further ahead of the GPU either. A frame skipped at the acquire submits nothing:
it neither waits nor counts as one of the four. A device lost during the wait makes `render()` fail with
`rhi_error::DEVICE_LOST`.

The GPU times count the same frames. `render_stats::passTimings` and each view's `view_stats::gpuMilliseconds` come
from the frame four submitted frames back; `render()` has already waited for that frame, so reading its timer queries
never waits for the GPU. They are measured in Development and Debug builds on a device with timer queries
(`render_stats::gpuTimed`).

A window resize goes through `resize_swapchain(size)`, never through `rhi::swapchain::resize` alone: the renderer
holds framebuffers over the back buffers, and a swapchain cannot recreate buffers that are still referenced. The call
waits for the GPU, drops those framebuffers and the binding sets, and only then resizes. It fails with
`INVALID_ARGUMENT` without a swapchain and otherwise with what `swapchain::resize` reports; after a failure the caches
are empty and refill on the next frame.

A swapchain that refuses the acquire or the present with `rhi_error::OUT_OF_DATE` sets
`render_stats::swapchainOutOfDate`, and `render()` still succeeds. The engine's frame loop applies at most one resize
per frame, after the event pump: the newest framebuffer size the events brought, or else a resize an earlier frame
queued. It answers the flag by queueing a resize to the window's framebuffer size for its next frame (a minimised
window, 0 x 0, is left alone), because a Vulkan surface can go out of date at the same size, and then no resize event
comes. A resize that fails is retried once in the next frame; when the retry fails too, the engine quits with
`RUNTIME_FAILURE`. A host that drives `render()` itself answers the flag with `resize_swapchain`:

```cpp
#include "conjure/renderer/renderer.h"

using namespace conjure;

// 'framebufferSize' is the window's size in pixels now: 0 x 0 while it is minimised.
core::result<void> render_to_window(
  renderer::renderer &frame,
  const renderer::render_scene &scene,
  math::uvec2 framebufferSize
) {
    CONJURE_TRY(frame.render(scene));      // fails only with rhi_error::DEVICE_LOST
    if (!frame.stats().swapchainOutOfDate || framebufferSize.x == 0 || framebufferSize.y == 0) {
        return core::result<void>::success();
    }
    // The surface changed, perhaps at the same size: no resize event will come, so resize now.
    return frame.resize_swapchain(framebufferSize);
}
```

## The null device and statistics

`render_stats` is filled on every device: `viewsRendered`, `passesExecuted` and `passNames` (in order),
`drawCalls`, `instancesDrawn`, `instancesCulled`, `trianglesDrawn`, `lightsRendered`, `shadowCascadesRendered`,
`shadowTilesAllocated`, `spritesDrawn`, `uploadsCompleted`, `fallbacksUsed`, `transientTexturesLive`,
`backBufferCleared`, `msaaSampleCount`, `swapchainOutOfDate`, `uiListsDrawn`, `uiOnlyViews` (the UI-only views
of game pictures no camera rendered into; `viewsRendered` counts camera views only) and more.
What a frame clamped is counted every frame, whether or not a WARN was logged for it: `viewsSkipped`,
`lightsDropped` (summed over the views drawn), `spritesDropped` (once per frame, both sprite spaces),
`shadowTilesDropped`, `uiListsRefused` and `uiCommandsRefused`. A frame whose back buffer could not be acquired
reports only `viewsSkipped`, the settings groups it clamped (`settingsClamped`) and `swapchainOutOfDate`.
`render_stats` also answers which passes ran:
`executed("tonemap")` and `count(name)` query the pass list, which holds every executed pass of the largest frame
(`MAX_VIEWS` views of `MAX_PASSES_PER_VIEW` passes each). On the null device the `rhi::device::null_stats()`
counters say what was recorded (draws, dispatches, buffers and textures created, command lists submitted), which
is how every renderer test asserts without a GPU.

> [!NOTE]
> `render()` fails only with `rhi_error::DEVICE_LOST`; after `on_device_lost()` every later frame fails the same
> way and the engine quits. Everything else about a bad scene is clamped and logged.

## Components

`components.h` declares the reflected structs the engine registers as ECS components and fills the scene from.
`register_components(core::reflect::type_registry &)` registers their descriptions. The engine registers all ten so
that each can be switched off on its entity (C++ guide: [Switching a component
off](../../ecs/guides/entities-and-components.md#switching-a-component-off)).

- `mesh_renderer_component` holds the `mesh` reference, `MAX_MATERIAL_SLOTS` entries in `materials`,
  `layerMask`, `castsShadows`, `receivesShadows`, and `colour`.
- `sprite_component` supplies the sprite. [`sprite_animation_component`](#sprite-animation) can
  override its UV rectangle.
- `camera_component` holds `cameraData`, `layerMask`, `priority`, `isMain`, and `postProcess`.
- `light_component` holds `lightData`, and `environment_component` the sky with its intensity and rotation.
- `particle_emitter_component` holds the settings of a [spray of particles](#particle-emitters).
- Three carry rendering settings: `render_settings_component` for the scene, `post_process_component` for one camera, and
  `post_process_volume_component` for [the views near its entity](#local-post-processing).

The game shows one camera. `engine::find_main_camera(world)` names it: among the enabled entities whose camera is on,
one with `isMain` comes before any other, then the highest `priority`, then the first in world order.

The engine copies `mesh_renderer_component::layerMask` into each `mesh_instance` and `camera_component::layerMask`
into each view, so those two masks alone decide which camera draws which mesh. The scene's `layer` component is a
grouping label for `find_by_layer`, scripts and the editor and plays no part (its 32 layers use the same bit
numbering, so a game can keep them in step). Sprites carry no mask: every view draws every sprite, and
`sprite_component::layer` is a sort key, not a visibility layer.

## ImGui (editor builds)

`imgui_renderer` draws `ImDrawData` into a framebuffer: the engine's `imgui_layer` owns the ImGui context and
hands the draw data to `renderer::set_imgui_draw_data(drawData)`, which draws it after the views of the next
frame into the swapchain. `renderer::imgui()` returns the backend (null in Distribution, without a swapchain or
when disabled); `register_texture(gpuTextureId)` returns the `ImTextureID` to show an engine texture in a panel,
and `target_format()` names the format the backend draws into (the swapchain's).

The backend declares itself in the ImGui context (`io.BackendRendererName` and
`ImGuiBackendFlags_RendererHasVtxOffset`) with `attach_to_current_context()`. The renderer starts before any layer
attaches, so `imgui_layer` calls it as soon as it has created its context; `create()` does it for a context that is
current at the time, and a frame drawn into a context without a renderer backend does it first. Calling it again is
harmless, and without a current context it does nothing.

On an `RGBA8_UNORM` swapchain (the editor's, or its `BGRA8_UNORM` substitute), ImGui's vertex colours are written
as authored. A draw that samples a texture holding linear values has the shader encode the texel to sRGB first: an
`*_SRGB` texture, such as the picture of a render target, which the sampler decodes, or a float texture (an
`RGBA16_FLOAT` or `R11G11B10_FLOAT` target, an HDR texture). The font atlas and `RGBA8_UNORM` textures, an
`RGBA8_UNORM` render target included, already hold display values and pass through.
`imgui_render_stats::srgbEncodedDraws` counts the encoded draws. On an `RGBA8_SRGB` swapchain nothing is converted,
because the hardware encodes everything on write.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `static result<unique_ptr<renderer>> renderer::create(const renderer_desc &)` | construction |
| `gpu_mesh_id upload_mesh(const asset_id &, const mesh_asset &)` (and texture, material, environment) | GPU mirrors; any thread |
| `void release_mesh(gpu_mesh_id)` (and texture, material, environment) | drop a mirror; any thread |
| `gpu_mesh_id find_mesh(const asset_id &) const` (and texture, material, environment) | id lookup |
| `result<render_target_id> create_render_target(const render_target_desc &)`, `result<void> resize_render_target(id, uvec2)`, `void destroy_render_target(id)`, `render_target *get_render_target(id)` | targets |
| `render_scene &begin_extract()`, `void end_extract()`, `result<void> render_frame()` | the engine's frame |
| `void submit_view(const render_view &)`, `u32 submitted_view_count() const` | Queue an extra view for one frame or count pending views. The next `end_extract()` appends them after the scene's own views in submission order. They render before the ImGui pass, so a panel can show its target in the same frame. |
| `submitted_views()` | Inspect pending views on the render thread. The engine uses the mutable span to finish camera poses. Both spans expire at the next `submit_view()` or `end_extract()`. |
| `result<void> render(const render_scene &)` | render one scene now |
| `void set_anti_aliasing(const anti_aliasing_settings &)`, `void clear_anti_aliasing_override()`, `const anti_aliasing_settings &anti_aliasing() const`, `u32 supported_msaa_sample_counts() const` | the run-time override of every view's anti-aliasing, and the value in effect; render thread |
| `string_view sanitise(anti_aliasing_settings &)`, `u32 effective_msaa_sample_count(u32 requested, u32 supportedMask)` | the value the renderer uses, and the sample count a device gives for a request |
| `result<void> resize_swapchain(math::uvec2 size)` | resize the swapchain the renderer presents to: it drops its framebuffers over the back buffers first, which `swapchain::resize` alone cannot do |
| `void on_device_lost()`, `bool is_lost() const` | device events |
| `void set_imgui_draw_data(ImDrawData *)`, `imgui_renderer *imgui()` | editor UI |
| `void set_back_buffer_clear(std::optional<math::vec4>)`, `std::optional<math::vec4> back_buffer_clear() const` | clear the back buffer every frame to a display-referred colour, before every view and the ImGui pass; `std::nullopt` (the default) clears nothing |
| `void imgui_renderer::attach_to_current_context()`, `rhi::texture_format imgui_renderer::target_format() const` | declare the ImGui backend in the current context; the format it draws into |
| `result<core::image> read_back(render_target_id)` | pixels of a target |
| `ui_draw_list &render_scene::add_ui_list()`, `span<const ui_draw_list> render_scene::ui_lists() const`, `void ui_draw_list::clear()` | the game UI's draw lists of a frame; kept from frame to frame and cleared in place; `ui_draw_list::gamePicture` asks for a UI-only view when no camera renders into the target |
| `gpu_texture_id upload_glyph_page(const asset_id &, u32 width, u32 height, span<const std::byte> pixels)` | an `R8_UNORM` page of the game UI's glyphs; same size rewritten in place; any thread |
| `math::urect ui_command_scissor(const math::rect &clip, const math::urect &bounds)`, `bool ui_target_is_display_referred(rhi::texture_format)` | `ui_draw_list.h`: a UI command's scissor, and whether UI may draw into a target format |
| `const render_stats &stats() const`, `u64 frame_count() const`, `u32 pending_upload_count() const` | statistics |
| `static result<void> register_asset_types(asset_type_registry &, importer_registry &, job_system * = nullptr)` | the renderer's asset types (see [Renderer assets](renderer-assets.md)) |
| `mat4 clip_from_view(const camera &, f32 aspectRatio)`, `frustum frustum_from_clip(const mat4 &)`, `ray ray_from_viewport(...)` | `camera.h` |
| `u16 clamp_shadow_resolution(u16)` | `light.h` |
| `result<void> register_components(core::reflect::type_registry &)` | `components.h` |
| `render_view make_camera_view(const camera_component &, const mat4 &worldFromCamera, render_target_id = {})` | `components.h`: the view a camera component at a world matrix renders (rigid inverse of the matrix, the camera's data, layer mask and `NO_POST_PROCESS` unless `postProcess`); what the engine's extraction and the editor's screenshots both use |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Renderer assets](renderer-assets.md), [Devices and swapchains](../../rhi/guides/devices-and-swapchains.md), [Shaders](../../rhi/guides/shaders.md)
- 🛠 Handbook: [Renderer module](../../renderer.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
