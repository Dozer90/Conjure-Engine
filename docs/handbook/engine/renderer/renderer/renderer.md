---
kind: class
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [renderer.h](../renderer.md)

# renderer
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/renderer.h` |
| Source File Path | `engine/src/renderer/renderer.cpp` |
| C++ guides | [Rendering](../guides/index.md), [Renderer assets](../guides/renderer-assets.md), [Rendering a frame](../guides/rendering-a-frame.md) |

## Syntax

```cpp
class CONJURE_API renderer
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> renderer(
    create_tag);</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~renderer();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mImpl</code></td><td><code class="signature">std::unique_ptr&lt;<a href="../renderer.html">impl</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `anti_aliasing` {#function-anti-aliasing}

<div class="function-declaration" id="function-anti-aliasing-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../render-settings/anti-aliasing-settings.html">anti_aliasing_settings</a> &amp;anti_aliasing() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The anti-aliasing in effect, as sanitised: the <code>set_anti_aliasing</code> override while one is set, otherwise the <code>antiAliasing</code> group of the scene the last <code><a href="#function-render-1">render</a>()</code> was given (<code>renderer_desc::antiAliasing</code> before the first <code><a href="#function-render-1">render</a>()</code>). Not lowered to what the device supports: <code>render_stats::msaaSampleCount</code> reports the count a frame used. Render thread.</p>

#### `back_buffer_clear` {#function-back-buffer-clear}

<div class="function-declaration" id="function-back-buffer-clear-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../core/math/glm-types.html#symbol-vec4">math::vec4</a>&gt; back_buffer_clear() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The colour given to <code>set_back_buffer_clear</code>, as given (display-referred), or <code>std::nullopt</code>.</p>

#### `begin_extract` {#function-begin-extract}

<div class="function-declaration" id="function-begin-extract-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../render-scene/render-scene.html">render_scene</a> &amp;begin_extract();</code></pre></div>

<p>Clears the write slot of the owned <code><a href="../render-scene/render-scene-pair.html">render_scene_pair</a></code> and returns it for <code>EXTRACT</code>.</p>

#### `clear_anti_aliasing_override` {#function-clear-anti-aliasing-override}

<div class="function-declaration" id="function-clear-anti-aliasing-override-1"><pre><code><span class="k">void</span> clear_anti_aliasing_override() <span class="k">noexcept</span>;</code></pre></div>

<p>Drops the <code>set_anti_aliasing</code> override, if any: from the next <code><a href="#function-render-1">render</a>()</code> on, every view renders the scene&#x27;s <code>antiAliasing</code> group again. Render thread.</p>

#### `create` {#function-create}

<div class="function-declaration" id="function-create-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../core/result/result.html">core::result</a>&lt;std::unique_ptr&lt;<a href="renderer.html">renderer</a>&gt;&gt; create(
    <span class="k">const</span> <a href="renderer-desc.html">renderer_desc</a> &amp;desc);</code></pre></div>

<p>The first frame with a mirrored mesh requests the reversed winding pipelines for its sample count. This factory creates the initial pipelines, binding layouts, fallback resources, and BRDF LUT, including the multisampled pipelines for the count selected from <code>desc.antiAliasing</code> on this device (a count the device lacks is lowered, never a failure). A missing shader permutation fails creation with <code>renderer_error::SHADER_NOT_FOUND</code> naming the key; a device refusal with <code>PIPELINE_CREATION_FAILED</code> (naming the variant and, for a multisampled pipeline, the sample count) or <code>RESOURCE_CREATION_FAILED</code>; a missing device or shader library with <code>INVALID_ARGUMENT</code>.</p>

#### `create_render_target` {#function-create-render-target}

<div class="function-declaration" id="function-create-render-target-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../gpu-ids.html#symbol-render-target-id">render_target_id</a>&gt; create_render_target(
    <span class="k">const</span> <a href="../render-target/render-target-desc.html">render_target_desc</a> &amp;desc);</code></pre></div>

<p>Creates an off-screen target. Fails with <code>INVALID_ARGUMENT</code> for a zero size or an unsupported colour format and <code>RESOURCE_CREATION_FAILED</code> / <code>PIPELINE_CREATION_FAILED</code> when the device refuses.</p>

#### `desc` {#function-desc}

<div class="function-declaration" id="function-desc-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="renderer-desc.html">renderer_desc</a> &amp;desc() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The description the <code><a href="renderer.html">renderer</a></code> was created from.</p>

#### `destroy_render_target` {#function-destroy-render-target}

<div class="function-declaration" id="function-destroy-render-target-1"><pre><code><span class="k">void</span> destroy_render_target(
    <a href="../gpu-ids.html#symbol-render-target-id">render_target_id</a> id);</code></pre></div>

<p>Destroys a target; unknown ids are ignored.</p>

#### `device` {#function-device}

<div class="function-declaration" id="function-device-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../rhi/device/device.html">rhi::device</a> &amp;device() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The device the <code><a href="renderer.html">renderer</a></code> was created on.</p>

#### `end_extract` {#function-end-extract}

<div class="function-declaration" id="function-end-extract-1"><pre><code><span class="k">void</span> end_extract();</code></pre></div>

<p>Appends the views queued by <code><a href="#function-submit-view-1">submit_view</a>()</code> to the scene being written, then swaps the pair; the extracted scene is immutable from here on.</p>

#### `find_environment` {#function-find-environment}

<div class="function-declaration" id="function-find-environment-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gpu-ids.html#symbol-gpu-environment-id">gpu_environment_id</a> find_environment(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `find_material` {#function-find-material}

<div class="function-declaration" id="function-find-material-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gpu-ids.html#symbol-gpu-material-id">gpu_material_id</a> find_material(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `find_mesh` {#function-find-mesh}

<div class="function-declaration" id="function-find-mesh-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gpu-ids.html#symbol-gpu-mesh-id">gpu_mesh_id</a> find_mesh(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Returns the gpu id previously uploaded for the asset, or an invalid id. Render thread.</p>

#### `find_texture` {#function-find-texture}

<div class="function-declaration" id="function-find-texture-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gpu-ids.html#symbol-gpu-texture-id">gpu_texture_id</a> find_texture(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `forget_camera_exposure` {#function-forget-camera-exposure}

<div class="function-declaration" id="function-forget-camera-exposure-1"><pre><code><span class="k">void</span> forget_camera_exposure(
    <a href="../../core/types.html#symbol-u64">u64</a> camera) <span class="k">noexcept</span>;</code></pre></div>

<p>Discards the adaptation of a removed camera on every destination. Use before reusing the same nonzero <code>render_view::exposureCamera</code> identity. Render thread only.</p>

#### `frame_count` {#function-frame-count}

<div class="function-declaration" id="function-frame-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> frame_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Number of frames rendered. Render thread only, like <code><a href="#function-render-1">render</a>()</code>, which advances it.</p>

#### `get_render_target` {#function-get-render-target}

<div class="function-declaration" id="function-get-render-target-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../render-target/render-target.html">render_target</a> *get_render_target(
    <a href="../gpu-ids.html#symbol-render-target-id">render_target_id</a> id) <span class="k">noexcept</span>;</code></pre></div>

<p>The target, or <code>nullptr</code> for an unknown id. The pointer is valid until <code>destroy_render_target</code>.</p>

#### `imgui` {#function-imgui}

<div class="function-declaration" id="function-imgui-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../imgui-renderer/imgui-renderer.html">imgui_renderer</a> *imgui() <span class="k">noexcept</span>;</code></pre></div>

<p>The ImGui backend; <code>null</code> in Distribution builds, without a swapchain or when disabled.</p>

#### `is_lost` {#function-is-lost}

<div class="function-declaration" id="function-is-lost-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_lost() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True after <code><a href="#function-on-device-lost-1">on_device_lost</a>()</code> or after the device reported loss during a frame.</p>

#### `is_texture_ready` {#function-is-texture-ready}

<div class="function-declaration" id="function-is-texture-ready-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_texture_ready(
    <a href="../gpu-ids.html#symbol-gpu-texture-id">gpu_texture_id</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True once the texture&#x27;s upload has run, so that drawing it shows it and no fallback; <code>false</code> for an id that is unknown, released or still queued. Whoever draws a texture through the ImGui <code><a href="renderer.html">renderer</a></code> asks first: there a texture that is not ready draws the font atlas. Render thread.</p>

#### `material_upload` {#function-material-upload}

<div class="function-declaration" id="function-material-upload-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gpu-ids.html#symbol-upload-state">upload_state</a> material_upload(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Readiness of the material and all its referenced textures together. Safe from any thread. An unknown asset is pending.</p>

#### `mesh_upload` {#function-mesh-upload}

<div class="function-declaration" id="function-mesh-upload-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gpu-ids.html#symbol-upload-state">upload_state</a> mesh_upload(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the asset&#x27;s latest upload can replace an object&#x27;s mesh without showing a fallback. Safe from any thread. An unknown asset is pending.</p>

#### `on_device_lost` {#function-on-device-lost}

<div class="function-declaration" id="function-on-device-lost-1"><pre><code><span class="k">void</span> on_device_lost();</code></pre></div>

<p>Device loss: stops recording and drops the GPU mirrors; every later <code><a href="#function-render-1">render</a>()</code> fails with <code>DEVICE_LOST</code> and the engine quits.</p>

#### `pending_upload_count` {#function-pending-upload-count}

<div class="function-declaration" id="function-pending-upload-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> pending_upload_count() <span class="k">const</span>;</code></pre></div>

<p>Uploads queued but not yet flushed by a <code><a href="#function-render-1">render</a>()</code>.</p>

#### `preview_material` {#function-preview-material}

<div class="function-declaration" id="function-preview-material-1"><pre><code><span class="k">void</span> preview_material(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id,
    <span class="k">const</span> <a href="../material-asset/material-desc.html">material_desc</a> &amp;values);</code></pre></div>

<p>Preview one material&#x27;s numbers and colours in every view. The next render uses the latest sample, keeping texture bindings and draw state. A <code>null</code> asset restores the latest uploaded values.</p>

#### `read_back` {#function-read-back}

<div class="function-declaration" id="function-read-back-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../../core/image/image.html">core::image</a>&gt; read_back(
    <a href="../gpu-ids.html#symbol-render-target-id">render_target_id</a> target);</code></pre></div>

<p>Synchronous readback of a render target&#x27;s colour texture as RGBA8 (waits for the GPU). Every pixel inside the viewport of a view that drew into the target is opaque (alpha 255), holding what that view drew, the sky, or the view&#x27;s background colour where neither is (<code>render_view::background</code>); pixels outside every such viewport are not written by the frame. A target only the game UI drew into (<code>render_stats::uiOnlyViews</code>) is opaque black under the UI. On the <code>null</code> device the image is zero-filled and the right size. Fails with <code>NOT_FOUND</code> for an unknown target, <code>rhi_error::DEVICE_LOST</code> on a lost device and <code>renderer_error::RESOURCE_CREATION_FAILED</code> when the staging texture cannot be created or mapped.</p>

#### `read_back_depth` {#function-read-back-depth}

<div class="function-declaration" id="function-read-back-depth-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../render-target/depth-read-back.html">depth_read_back</a>&gt; read_back_depth(
    <a href="../gpu-ids.html#symbol-render-target-id">render_target_id</a> target);</code></pre></div>

<p>Synchronous readback of a render target&#x27;s depth (waits for the GPU): the scene depth the first view of the last frame with a view into the target drew (<code><a href="../render-target/render-target.html">render_target</a>.h</code>), reverse-Z. In a perspective view a depth is near / the distance along the view direction, and 0 means that nothing was drawn. All zeros when that view&#x27;s viewport was smaller than the target. A target no view has rendered into since its creation or last resize reads as all zeros without a GPU copy, and on the <code>null</code> device every value is zero. Fails with <code>NOT_FOUND</code> for an unknown target, <code>INVALID_ARGUMENT</code> for a target created without depth, <code>rhi_error::DEVICE_LOST</code> on a lost device and <code>renderer_error::RESOURCE_CREATION_FAILED</code> when the staging texture cannot be created or mapped. Render thread.</p>

#### `register_asset_types` {#function-register-asset-types}

<div class="function-declaration" id="function-register-asset-types-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; register_asset_types(
    <a href="../../assets/asset-type-registry/asset-type-registry.html">assets::asset_type_registry</a> &amp;types,
    <a href="../../assets/asset-importer/importer-registry.html">assets::importer_registry</a> &amp;importers,
    <a href="../../core/jobs/job-system/jobs-job-system.html">core::jobs::job_system</a> *jobs = nullptr,
    <a href="../gltf-importer.html#symbol-gltf-collision-cooker">gltf_collision_cooker</a> cookCollision = nullptr);</code></pre></div>

<p>Registers this module&#x27;s asset types (mesh, texture, material, model, environment) and importers (glTF, texture, .cmat, .hdr); called by the engine&#x27;s <code>renderer_subsystem</code>. The optional job system lets the environment importer bake faces in parallel. Errors are those of the two registries.</p>

#### `release_environment` {#function-release-environment}

<div class="function-declaration" id="function-release-environment-1"><pre><code><span class="k">void</span> release_environment(
    <a href="../gpu-ids.html#symbol-gpu-environment-id">gpu_environment_id</a> id);</code></pre></div>

#### `release_material` {#function-release-material}

<div class="function-declaration" id="function-release-material-1"><pre><code><span class="k">void</span> release_material(
    <a href="../gpu-ids.html#symbol-gpu-material-id">gpu_material_id</a> id);</code></pre></div>

#### `release_mesh` {#function-release-mesh}

<div class="function-declaration" id="function-release-mesh-1"><pre><code><span class="k">void</span> release_mesh(
    <a href="../gpu-ids.html#symbol-gpu-mesh-id">gpu_mesh_id</a> id);</code></pre></div>

<p>Releases a GPU mirror. The id becomes stale at once. If the last upload flush was at frame N, the cache drops its deferred references at the first collection on or after frame N + bufferCount + 2 (N + 4 without a swapchain). Safe from any thread. Unknown or stale ids are ignored.</p>

#### `release_texture` {#function-release-texture}

<div class="function-declaration" id="function-release-texture-1"><pre><code><span class="k">void</span> release_texture(
    <a href="../gpu-ids.html#symbol-gpu-texture-id">gpu_texture_id</a> id);</code></pre></div>

#### `render` {#function-render}

<div class="function-declaration" id="function-render-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; render(
    <span class="k">const</span> <a href="../render-scene/render-scene.html">render_scene</a> &amp;scene);</code></pre></div>

<p>Renders one scene. Render thread only. Fails only with <code>rhi_error::DEVICE_LOST</code>; everything else is clamped and logged so a bad scene never aborts a frame. A problem that lasts is logged (<code>WARN</code>) by the frame in which it starts and not again until a frame has seen it end, whatever its size does in between: more views than <code>MAX_VIEWS</code>, more lights than <code>MAX_LIGHTS_PER_VIEW</code>, more sprites than <code>MAX_SPRITES_PER_FRAME</code>; per settings group, a scene group (<code>render_scene::postProcess</code>, shadows, ssao, <code>antiAliasing</code>) out of its range; per view index and group, a camera that had to be clamped, an override group out of its range (<code>render_view::settingsOverride</code>) or a render target the <code><a href="renderer.html">renderer</a></code> does not know; a swapchain that refuses the acquire (the frame is skipped) or the present. Out-of-range settings are clamped (sanitise): the scene&#x27;s groups once per frame, before the acquire (so also in a frame the acquire skips), a view&#x27;s override groups once per view. Only a frame that looks at a problem can see it end: a frame skipped by a refused acquire looks at nothing but the scene&#x27;s groups and the anti-aliasing it settles before the acquire (the MSAA fallback below), the per-view problems are looked at only while the scene has a view at that index (the camera and the override groups only when that view is drawn), and the light budget only when a view is drawn. A view with debugMode <code>AMBIENT_OCCLUSION</code> renders the <code>SSAO</code> term instead of its lit output; a view with any debugMode but <code>NONE</code> draws no shadows (as <code>SKIP_SHADOWS</code>). A view targeting the swapchain of a <code><a href="renderer.html">renderer</a></code> without one is logged once per <code><a href="renderer.html">renderer</a></code>. <code><a href="#function-stats-1">stats</a>()</code> counts what every frame clamped. Anti-aliasing (<code><a href="#function-anti-aliasing-1">anti_aliasing</a>()</code>: the <code>set_anti_aliasing</code> override while one is set, else this scene&#x27;s <code>antiAliasing</code> group) is settled before the back buffer is acquired, for every view of the frame alike, so a scene that changes the group renders the new count from its own frame on: the requested MSAA sample count is lowered to the largest the device supports and the <code><a href="renderer.html">renderer</a></code> has not refused (one <code>WARN</code> when that starts, armed again by a frame that renders the requested count), and a count whose pipelines do not exist yet is created then. Refusals are kept for the <code><a href="renderer.html">renderer</a></code>&#x27;s lifetime and never retried, and the <code><a href="renderer.html">renderer</a></code> logs each once: a count the device refuses a pipeline of falls back to the next lower count in the same frame (one ERROR); a multisampled frame target the device refuses skips the passes that need it in that frame (the render graph logs that skip with an ERROR of its own) and refuses its count and every lower count above one (one ERROR from the <code><a href="renderer.html">renderer</a></code>), so the next frame renders at one sample. <code>FXAA</code> runs on every view that post-processes (not <code>NO_POST_PROCESS</code>, not the ambient-occlusion debug view); MSAA on every view. <code>render_stats::msaaSampleCount</code> reports the count used. At most four frames are in flight, with or without a swapchain: before it records, a frame waits for the GPU to finish the frame submitted four frames earlier (a frame the acquire skipped submits nothing and does not count). A swapchain that answers <code>OUT_OF_DATE</code> sets <code>render_stats::swapchainOutOfDate</code>.</p>

#### `render_frame` {#function-render-frame}

<div class="function-declaration" id="function-render-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; render_frame();</code></pre></div>

<p>Renders the last extracted scene: <code><a href="#function-render-1">render</a>(pair.read())</code>. Render thread only.</p>

#### `resize_render_target` {#function-resize-render-target}

<div class="function-declaration" id="function-resize-render-target-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; resize_render_target(
    <a href="../gpu-ids.html#symbol-render-target-id">render_target_id</a> id,
    <a href="../../core/math/glm-types.html#symbol-uvec2">math::uvec2</a> size);</code></pre></div>

<p>Recreates the target&#x27;s textures at a new size (waiting for the GPU to go idle). The target id and its <code>colour_texture()</code> id stay the same; the id resolves to the new texture from here on. Fails with <code>NOT_FOUND</code> for an unknown id and <code>INVALID_ARGUMENT</code> for a zero size.</p>

#### `resize_swapchain` {#function-resize-swapchain}

<div class="function-declaration" id="function-resize-swapchain-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; resize_swapchain(
    <a href="../../core/math/glm-types.html#symbol-uvec2">math::uvec2</a> size);</code></pre></div>

<p>Resizes the swapchain the <code><a href="renderer.html">renderer</a></code> presents to; the engine calls it for a framebuffer resize instead of <code>swapchain::resize</code>. The <code><a href="renderer.html">renderer</a></code> holds framebuffers over the back buffers (the view targets and the ImGui pass), and a swapchain cannot recreate buffers that are still referenced, so this waits for the GPU, drops those framebuffers and the binding sets and only then resizes. Fails with <code>INVALID_ARGUMENT</code> without a swapchain and otherwise with what <code>swapchain::resize</code> reports; after a failure the caches are empty and refill on the next frame.</p>

#### `selection_unavailable` {#function-selection-unavailable}

<div class="function-declaration" id="function-selection-unavailable-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> selection_unavailable() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True after the device refuses the outline pipelines, until a later request succeeds. The Scene view can show its fallback marks while continuing to submit the selection for a retry.</p>

#### `set_anti_aliasing` {#function-set-anti-aliasing}

<div class="function-declaration" id="function-set-anti-aliasing-1"><pre><code><span class="k">void</span> set_anti_aliasing(
    <span class="k">const</span> <a href="../render-settings/anti-aliasing-settings.html">anti_aliasing_settings</a> &amp;settings) <span class="k">noexcept</span>;</code></pre></div>

<p>Overrides the anti-aliasing of every view from the next <code><a href="#function-render-1">render</a>()</code> on (one value for every view and target): the value replaces the scene&#x27;s <code>antiAliasing</code> group, whatever later scenes carry, until <code><a href="#function-clear-anti-aliasing-override-1">clear_anti_aliasing_override</a>()</code> or another call. The value is sanitised first (the <code>sanitise()</code> of <code><a href="../render-settings/anti-aliasing-settings.html">anti_aliasing_settings</a></code>: the sample count becomes the largest of 1, 2, 4 or 8 not above it (0 becomes 1), a post filter outside the enum <code>NONE</code>, and the <code>FXAA</code> sub-pixel amount is clamped to [0, 1]), with one <code>WARN</code> when a call changes it, armed again by a call whose value is already valid. A sample count the device cannot give is lowered by <code><a href="#function-render-1">render</a>()</code>, not here. Render thread.</p>

#### `set_back_buffer_clear` {#function-set-back-buffer-clear}

<div class="function-declaration" id="function-set-back-buffer-clear-1"><pre><code><span class="k">void</span> set_back_buffer_clear(
    std::optional&lt;<a href="../../core/math/glm-types.html#symbol-vec4">math::vec4</a>&gt; colour) <span class="k">noexcept</span>;</code></pre></div>

<p>Clears the swapchain&#x27;s back buffer to a colour at the start of every <code><a href="#function-render-1">render</a>()</code>, right after it is acquired and before any view or the ImGui pass, so pixels that no view and no panel covers show that colour instead of an older frame (the editor clears to its theme&#x27;s panel colour). The colour is display-referred sRGB in 0 to 1, as a theme author writes it; the <code><a href="renderer.html">renderer</a></code> converts it to the swapchain&#x27;s encoding (linear for an *<code>_SRGB</code> or float swapchain, unchanged for <code>RGBA8_UNORM</code>). Channels are clamped to [0, 1], a NaN channel reads 0. <code>std::nullopt</code> (the default) clears nothing, which suits a game whose cameras cover the whole window. Without a swapchain nothing is cleared. The clear is a transfer clear, or, where the back buffers cannot be transfer destinations (<code>rhi::swapchain::back_buffer_transfer_destination</code>, a Vulkan surface without <code>TRANSFER_DST</code>), a render pass that draws the colour over the whole back buffer (one more draw call); both store the same value. <code>render_stats::backBufferCleared</code> reports the clear. Render thread.</p>

#### `set_imgui_draw_data` {#function-set-imgui-draw-data}

<div class="function-declaration" id="function-set-imgui-draw-data-1"><pre><code><span class="k">void</span> set_imgui_draw_data(
    <a href="../renderer.html">ImDrawData</a> *drawData) <span class="k">noexcept</span>;</code></pre></div>

<p>Editor builds: draw data produced by <code><a href="../../engine/imgui-layer/imgui-layer.html">engine::imgui_layer</a></code>, drawn after the views of the next <code><a href="#function-render-1">render</a>()</code> into the swapchain. Ignored without a swapchain or outside editor builds.</p>

#### `stats` {#function-stats}

<div class="function-declaration" id="function-stats-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="render-stats.html">render_stats</a> &amp;stats() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Statistics of the last <code><a href="#function-render-1">render</a>()</code>.</p>

#### `submit_view` {#function-submit-view}

<div class="function-declaration" id="function-submit-view-1"><pre><code><span class="k">void</span> submit_view(
    <span class="k">const</span> <a href="../render-scene/render-view.html">render_view</a> &amp;view);</code></pre></div>

<p>Queues an extra view, such as a second picture through a scene camera or the editor viewport. The next <code><a href="#function-end-extract-1">end_extract</a>()</code> appends the queued views after the scene&#x27;s own and forgets them, so each call renders the view for one frame. Call it again every frame the view should be drawn, before that frame&#x27;s <code><a href="#function-end-extract-1">end_extract</a>()</code>. The views render in submission order before the ImGui pass, so a panel can show a target in the frame it was drawn into. A view normally names a render target (an invalid one means the swapchain); one whose target was destroyed is skipped and counted in <code>render_stats::viewsSkipped</code> every frame, with a <code>WARN</code> when that starts (render). Render thread.</p>

#### `submitted_view_count` {#function-submitted-view-count}

<div class="function-declaration" id="function-submitted-view-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> submitted_view_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Views queued by <code><a href="#function-submit-view-1">submit_view</a>()</code> that no <code><a href="#function-end-extract-1">end_extract</a>()</code> has taken yet.</p>

#### `submitted_views` {#function-submitted-views}

<div class="function-declaration" id="function-submitted-views-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../render-scene/render-view.html">render_view</a>&gt; submitted_views() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Pending views in submission order, for laying out overlays before extraction. Render thread only. Valid until the next <code>submit_view</code> or <code>end_extract</code>.</p>

<div class="function-declaration" id="function-submitted-views-2"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<a href="../render-scene/render-view.html">render_view</a>&gt; submitted_views() <span class="k">noexcept</span>;</code></pre></div>

<p>Pending views for the engine to finish their camera poses during extraction. Leave the target and framing used to lay out overlays intact. Same lifetime and thread as the read-only span.</p>

#### `supported_msaa_sample_counts` {#function-supported-msaa-sample-counts}

<div class="function-declaration" id="function-supported-msaa-sample-counts-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> supported_msaa_sample_counts() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The MSAA sample counts this <code><a href="renderer.html">renderer</a></code> can render with, as a mask whose bit value is the count (4 = 4x): those the device supports (<code>rhi::device_capabilities::msaaSampleCounts</code>) that no refusal has removed (render). Bit 1 is always set. Render thread: <code><a href="#function-render-1">render</a>()</code> adds the refusals.</p>

#### `upload_environment` {#function-upload-environment}

<div class="function-declaration" id="function-upload-environment-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gpu-ids.html#symbol-gpu-environment-id">gpu_environment_id</a> upload_environment(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id,
    <span class="k">const</span> <a href="../environment-asset/environment-asset.html">environment_asset</a> &amp;env);</code></pre></div>

#### `upload_glyph_page` {#function-upload-glyph-page}

<div class="function-declaration" id="function-upload-glyph-page-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gpu-ids.html#symbol-gpu-texture-id">gpu_texture_id</a> upload_glyph_page(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id,
    <a href="../../core/types.html#symbol-u32">u32</a> width,
    <a href="../../core/types.html#symbol-u32">u32</a> height,
    std::span&lt;<span class="k">const</span> std::byte&gt; pixels);</code></pre></div>

<p>Queues a page of the game UI&#x27;s glyphs: width x height bytes, rows top to bottom, as an <code>R8_UNORM</code> texture with one mip, sampled with clamped edges, bilinearly unless the command sets <code>ui_draw_command::nearest</code>; a UI command names it as its texture, and an <code>SDF_TEXT</code> or <code>COVERAGE_TEXT</code> command draws nothing until the page is ready. The page goes up whole, like <code>upload_texture</code>. A page uploaded again under the same asset id keeps the id: one of the same size is rewritten in place, a new size replaces the texture. A size of 0, past <code>texture_asset::MAX_DIMENSION</code> or not matching the bytes is refused with a <code>WARN</code> and an invalid id. Safe from any thread, like the other <code>upload_</code>* calls.</p>

#### `upload_material` {#function-upload-material}

<div class="function-declaration" id="function-upload-material-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gpu-ids.html#symbol-gpu-material-id">gpu_material_id</a> upload_material(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id,
    <span class="k">const</span> <a href="../material-asset/material-asset.html">material_asset</a> &amp;material);</code></pre></div>

#### `upload_mesh` {#function-upload-mesh}

<div class="function-declaration" id="function-upload-mesh-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gpu-ids.html#symbol-gpu-mesh-id">gpu_mesh_id</a> upload_mesh(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id,
    <span class="k">const</span> <a href="../mesh-asset/mesh-asset.html">mesh_asset</a> &amp;mesh);</code></pre></div>

<p>Queues an upload; safe from any thread. The payload bytes are copied into the upload record at enqueue time. The returned id resolves to the fallback until the upload has run at the start of a later <code><a href="#function-render-1">render</a>()</code>. Uploading again under an asset id already known replaces the GPU mirror and keeps the id.</p>

#### `upload_texture` {#function-upload-texture}

<div class="function-declaration" id="function-upload-texture-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gpu-ids.html#symbol-gpu-texture-id">gpu_texture_id</a> upload_texture(
    <span class="k">const</span> <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id,
    <span class="k">const</span> <a href="../texture-asset/texture-asset.html">texture_asset</a> &amp;texture);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
