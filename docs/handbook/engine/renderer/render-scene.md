---
kind: header
---

[Engine](../../engine.md) → [Renderer](../renderer.md)

# render_scene.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/renderer/render_scene.h` |
| C++ guides | [Rendering](guides/index.md), [Rendering a frame](guides/rendering-a-frame.md) |

<p>The extraction contract: the engine&#x27;s <code>EXTRACT</code> systems fill a <code><a href="render-scene/render-scene.html">render_scene</a></code>, the renderer renders it. The renderer owns a <code><a href="render-scene/render-scene-pair.html">render_scene_pair</a></code>; <code>begin_extract</code> clears and returns the write slot, <code>end_extract</code> swaps, <code>render_frame</code> renders the read slot. The pair is not internally synchronised: the engine loop guarantees extraction of frame N and rendering of frame N-1 never touch the same slot (asserted by owner thread in Debug).</p>

## Structs

| File | Description |
|---|---|
| [`mesh_instance`](render-scene/mesh-instance.md) |  |
| [`outline_member`](render-scene/outline-member.md) | One entity in a view&#x27;s silhouette mask. Give the members of a hierarchy the same nonzero group (numbered consecutively from one) to outline its union. An entity slot reused since selection has a different generation and does not join the group. |
| [`particle`](render-scene/particle.md) | A world-space centre and full width. Each camera builds its own billboard and alpha order. |
| [`particle_group`](render-scene/particle-group.md) | Conservative world bounds covering the particles from the previous end up to this end. |
| [`post_process_region`](render-scene/post-process-region.md) | A placed volume with the enabled settings shared by all views of one extracted scene. |
| [`post_process_shape`](render-scene/post-process-shape.md) | World-space bounds of a Post Process Volume. A positive radius denotes a sphere, otherwise <code>halfSize</code> gives the box extents along the three rotated axes. |
| [`render_scene`](render-scene/render-scene.md) |  |
| [`render_view`](render-scene/render-view.md) |  |
| [`ribbon`](render-scene/ribbon.md) | A strip over a range in <code>render_scene::ribbonPoints</code>, expanded for each camera. |
| [`ribbon_point`](render-scene/ribbon-point.md) | Position in metres and progress along a path, from zero to one. |
| [`selection_outline`](render-scene/selection-outline.md) | An optional selection overlay for an individual view. Members are unique and ordered by <code>entityId</code>. Colour is straight-alpha display sRGB and width is measured in pixels of the view&#x27;s target. |
| [`view_render_settings`](render-scene/view-render-settings.md) | The post-process and <code>SSAO</code> groups one view renders with. |

## Classes

| File | Description |
|---|---|
| [`render_scene_pair`](render-scene/render-scene-pair.md) | Two scenes: one being written by extraction, one being read by the renderer. |

## Enumerations

### `view_debug_mode` {#symbol-view-debug-mode}

```cpp
enum class view_debug_mode : u8 {
    NONE = 0,
    AMBIENT_OCCLUSION                               // the SSAO term as grey, white = unoccluded
};
```

A debug visualisation that replaces a view&#x27;s output. A property of the view only (editor views, screenshots and tests), never stored in a scene or project.

### `view_flags` {#symbol-view-flags}

```cpp
enum class view_flags : u8 {
    NONE = 0,
    DRAW_DEBUG = 1 << 0,
    NO_POST_PROCESS = 1 << 1,
    SKIP_SHADOWS = 1 << 2,
    // Local-light (atlas) shadows use only casters on this view's layerMask, as its cascades do, instead of
    // the union of the masks of the shadowing views that are not isolated; this view's mask stays out of that
    // union. Each change of caster set along the view order re-renders the atlas once. SKIP_SHADOWS wins.
    ISOLATED_SHADOWS = 1 << 3,
    // The view's final image keeps the coverage the HDR frame carries as its alpha (0 where nothing drew, 1 under
    // a solid surface or the sky) and render_view::background is not composited: for a picture shown over a
    // backdrop of its own (the editor's Scene panel, whose themed backdrop and grid show where the scene drew
    // nothing). Every other view's image is opaque.
    KEEP_COVERAGE_ALPHA = 1 << 4,
    // The pixels of the target outside this view's viewport are cleared to opaque black, whatever they held,
    // before the view is drawn: the bars around a framed picture. For the first view into a target; it clears
    // what an earlier view of the frame drew. Nothing to do for a view that fills its target.
    CLEAR_TARGET = 1 << 5,
    // Submit before the game's UI update in SYNC to preview the HUD on another display-referred target.
    // The engine lays out the current game screens for this viewport without changing the player's surface.
    GAME_UI = 1 << 6,
    // Keep the Skylight for lighting and reflections, leaving the backdrop clear for the 2D Scene grid.
    HIDE_SKYLIGHT_BACKGROUND = 1 << 7
};
```

## Macros

### `CONJURE_ENUM_FLAGS` {#symbol-conjure-enum-flags}

```cpp
CONJURE_ENUM_FLAGS(view_flags)
```

## Functions

### Public

#### `camera_layer_index` {#function-camera-layer-index}

<div class="function-declaration" id="function-camera-layer-index-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/types.html#symbol-usize">usize</a> camera_layer_index(
    std::span&lt;<span class="k">const</span> <a href="render-scene/post-process-region.html">post_process_region</a>&gt; regions,
    <a href="../core/types.html#symbol-i32">i32</a> priority) <span class="k">noexcept</span>;</code></pre></div>

<p>The camera&#x27;s slot among regions in ascending priority order. All equal priorities go before it.</p>

#### `effective_view_settings` {#function-effective-view-settings}

<div class="function-declaration" id="function-effective-view-settings-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="render-scene/view-render-settings.html">view_render_settings</a> effective_view_settings(
    <span class="k">const</span> <a href="render-settings/post-process-settings.html">post_process_settings</a> &amp;scenePostProcess,
    <span class="k">const</span> <a href="render-settings/ssao-settings.html">ssao_settings</a> &amp;sceneSsao,
    <span class="k">const</span> <a href="render-scene/render-view.html">render_view</a> &amp;view,
    std::span&lt;<span class="k">const</span> <a href="render-scene/post-process-region.html">post_process_region</a>&gt; regions = {}) <span class="k">noexcept</span>;</code></pre></div>

<p>Blend the regions in ascending priority order at the view position. At <code>postProcessPriority</code>, replace each group named in <code>settingsOverride</code> by the view&#x27;s own unsanitised group, winning ties. Turning post-processing off (<code>view_flags::NO_POST_PROCESS</code>) and <code>debugMode</code> are not applied here: the result is the configured values.</p>

#### `match_exposure` {#function-match-exposure}

<div class="function-declaration" id="function-match-exposure-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> match_exposure(
    <a href="render-settings/post-process-settings.html">post_process_settings</a> &amp;destination,
    <span class="k">const</span> <a href="render-settings/post-process-settings.html">post_process_settings</a> &amp;source) <span class="k">noexcept</span>;</code></pre></div>

<p>Copies only the exposure controls, leaving the destination&#x27;s bloom and tone mapping intact.</p>

#### `region_weight` {#function-region-weight}

<div class="function-declaration" id="function-region-weight-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/types.html#symbol-f32">f32</a> region_weight(
    <span class="k">const</span> <a href="render-scene/post-process-shape.html">post_process_shape</a> &amp;region,
    <span class="k">const</span> <a href="../core/math/glm-types.html#symbol-vec3">math::vec3</a> &amp;point) <span class="k">noexcept</span>;</code></pre></div>

<p>Blend strength at a world point, including the rounded transition along box edges.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="conjure_enum_flags"></a>
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="extension-points"></a>
<a id="internals-and-algorithms"></a>
<a id="mesh_instance"></a>
<a id="mesh_instancecastsshadows"></a>
<a id="mesh_instanceentityid"></a>
<a id="mesh_instancelayermask"></a>
<a id="mesh_instancematerials"></a>
<a id="mesh_instancemesh"></a>
<a id="mesh_instancereceivesshadows"></a>
<a id="mesh_instanceworldbounds"></a>
<a id="mesh_instanceworldfromlocal"></a>
<a id="other-declarations"></a>
<a id="render_scene"></a>
<a id="render_scene_pair"></a>
<a id="render_scene_pairbegin_extract"></a>
<a id="render_scene_pairend_extract"></a>
<a id="render_scene_pairis_extracting"></a>
<a id="render_scene_pairmextracting"></a>
<a id="render_scene_pairmowner"></a>
<a id="render_scene_pairmscenes"></a>
<a id="render_scene_pairmwriteindex"></a>
<a id="render_scene_pairoperator"></a>
<a id="render_scene_pairread"></a>
<a id="render_scene_pairrender_scene_pair"></a>
<a id="render_scene_pairrender_scene_pair_1"></a>
<a id="render_scene_pairwrite"></a>
<a id="render_scene_pairwrite_index"></a>
<a id="render_sceneallocate_meshes"></a>
<a id="render_sceneclear"></a>
<a id="render_scenedebugdraw"></a>
<a id="render_scenedeltaseconds"></a>
<a id="render_sceneenvironment"></a>
<a id="render_sceneframeindex"></a>
<a id="render_scenelights"></a>
<a id="render_scenemeshes"></a>
<a id="render_scenepostprocess"></a>
<a id="render_sceneshadows"></a>
<a id="render_scenesprites"></a>
<a id="render_scenessao"></a>
<a id="render_sceneviews"></a>
<a id="render_view"></a>
<a id="render_viewcameradata"></a>
<a id="render_viewcameraposition"></a>
<a id="render_viewflags"></a>
<a id="render_viewlayermask"></a>
<a id="render_viewtarget"></a>
<a id="render_viewviewfromworld"></a>
<a id="render_viewviewport"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="variables-and-properties"></a>
<a id="view_flags"></a>
<a id="view_flagsdraw_debug"></a>
<a id="view_flagsno_post_process"></a>
<a id="view_flagsnone"></a>
<a id="view_flagsskip_shadows"></a>
<!-- doc-legacy-anchors:end -->
