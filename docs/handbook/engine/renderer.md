---
kind: module
---

[Engine](../engine.md)

# Renderer
<!-- doc-template:module -->

|---|---|
| Type | Module |
| Namespace | `conjure::renderer` |
| Include Folder Path | `engine/include/conjure/renderer` |
| Source Folder Path | `engine/src/renderer` |

<!-- doc-content:purpose:start -->
`conjure::renderer` (target `conjure_renderer`, alias `conjure::renderer`) is the module that turns a
`render_scene` into one command list per frame through a render graph over `conjure::rhi`. It owns the GPU
mirrors of its asset types, the off-screen render targets and, in editor builds, the Dear ImGui backend. This
chapter is for people changing the module or wiring it into the engine: the frame, the graph, the resource cache,
threading, implementation details and the tests.

See `engine/src/renderer/README.md` for additional implementation notes.
<!-- doc-content:purpose:end -->

## Dependency Graph

![Renderer module dependencies](../../assets/diagrams/engine-renderer-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [camera.h](renderer/camera.md) | Cameras and projection helpers. | [`camera`](renderer/camera/camera.md) |
| [components.h](renderer/components.md) | Component data for the ECS. | [`camera_component`](renderer/components/camera-component.md)<br>[`environment_component`](renderer/components/environment-component.md)<br>[`light_component`](renderer/components/light-component.md)<br>[`line_component`](renderer/components/line-component.md)<br>[`mesh_renderer_component`](renderer/components/mesh-renderer-component.md)<br>[`particle_emitter_component`](renderer/components/particle-emitter-component.md)<br>[`post_process_component`](renderer/components/post-process-component.md)<br>[`post_process_volume_component`](renderer/components/post-process-volume-component.md)<br>[`render_settings_component`](renderer/components/render-settings-component.md)<br>[`resolved_render_settings`](renderer/components/resolved-render-settings.md)<br>[`scene_settings_candidate`](renderer/components/scene-settings-candidate.md)<br>[`scene_settings_choice`](renderer/components/scene-settings-choice.md)<br>[`sprite_animation_component`](renderer/components/sprite-animation-component.md)<br>[`sprite_component`](renderer/components/sprite-component.md)<br>[`sprite_playback`](renderer/components/sprite-playback.md)<br>[`sprite_playbacks`](renderer/components/sprite-playbacks.md)<br>[`trail_component`](renderer/components/trail-component.md) |
| [debug_draw.h](renderer/debug-draw.md) | The engine-owned facade: immediate shapes and text (drawn for one frame) and timed shapes and text (kept for <code>durationSeconds</code>). | [`debug_draw`](renderer/debug-draw/debug-draw.md)<br>[`debug_draw::text_record`](renderer/debug-draw/debug-draw-text-record.md)<br>[`debug_draw::timed_entry`](renderer/debug-draw/debug-draw-timed-entry.md)<br>[`debug_draw_buffer`](renderer/debug-draw/debug-draw-buffer.md)<br>[`debug_draw_stats`](renderer/debug-draw/debug-draw-stats.md)<br>[`debug_text_view`](renderer/debug-draw/debug-text-view.md)<br>[`debug_vertex`](renderer/debug-draw/debug-vertex.md) |
| [environment_asset.h](renderer/environment-asset.md) | Image-based lighting environments. | [`cubemap_data`](renderer/environment-asset/cubemap-data.md)<br>[`environment_asset`](renderer/environment-asset/environment-asset.md)<br>[`environment_bake_options`](renderer/environment-asset/environment-bake-options.md)<br>[`environment_importer`](renderer/environment-asset/environment-importer.md)<br>[`environment_loader`](renderer/environment-asset/environment-loader.md)<br>[`equirect_image`](renderer/environment-asset/equirect-image.md) |
| [gltf_importer.h](renderer/gltf-importer.md) | glTF 2.0 import: .gltf / .glb -&gt; CPU meshes, materials, textures and a model node tree. | [`gltf_asset_importer`](renderer/gltf-importer/gltf-asset-importer.md)<br>[`gltf_import_options`](renderer/gltf-importer/gltf-import-options.md)<br>[`gltf_import_result`](renderer/gltf-importer/gltf-import-result.md)<br>[`gltf_importer`](renderer/gltf-importer/gltf-importer.md) |
| [gpu_ids.h](renderer/gpu-ids.md) | Handles to GPU mirrors of assets and to render targets. | [`detail::gpu_id`](renderer/gpu-ids/detail-gpu-id.md)<br>[`gpu_environment_tag`](renderer/gpu-ids/gpu-environment-tag.md)<br>[`gpu_material_tag`](renderer/gpu-ids/gpu-material-tag.md)<br>[`gpu_mesh_tag`](renderer/gpu-ids/gpu-mesh-tag.md)<br>[`gpu_texture_tag`](renderer/gpu-ids/gpu-texture-tag.md)<br>[`render_target_tag`](renderer/gpu-ids/render-target-tag.md)<br>[`std::hash<conjure::renderer::detail::gpu_id<Tag>>`](renderer/gpu-ids/std-hash-conjure-renderer-detail-gpu-id-tag.md) |
| [imgui_renderer.h](renderer/imgui-renderer.md) | The Dear ImGui render backend. | [`imgui_render_stats`](renderer/imgui-renderer/imgui-render-stats.md)<br>[`imgui_renderer`](renderer/imgui-renderer/imgui-renderer.md)<br>[`imgui_renderer::create_tag`](renderer/imgui-renderer/imgui-renderer-create-tag.md)<br>[`imgui_sampled_texture`](renderer/imgui-renderer/imgui-sampled-texture.md) |
| [jpeg_xl.h](renderer/jpeg-xl.md) | JPEG XL (ISO/IEC 18181) in the renderer: the signature check the image decoder routes by and an RGBA8 encoder for screenshots and tools. | [`jpeg_xl_encode_options`](renderer/jpeg-xl/jpeg-xl-encode-options.md) |
| [light.h](renderer/light.md) | Lights as the extraction contract carries them. | [`light`](renderer/light/light.md)<br>[`skylight_component`](renderer/light/skylight-component.md) |
| [limits.h](renderer/limits.md) | Fixed budgets of the renderer. |  |
| [log_category.h](renderer/log-category.md) | Log category of the renderer module: uploads, fallbacks, graph validation, device loss. |  |
| [material_asset.h](renderer/material-asset.md) | The one PBR material model: glTF metallic-roughness with glTF defaults. | [`material_asset`](renderer/material-asset/material-asset.md)<br>[`material_desc`](renderer/material-asset/material-desc.md)<br>[`material_importer`](renderer/material-asset/material-importer.md)<br>[`material_loader`](renderer/material-asset/material-loader.md) |
| [mesh_asset.h](renderer/mesh-asset.md) | The CPU mesh asset. | [`cpu_geometry_view`](renderer/mesh-asset/cpu-geometry-view.md)<br>[`mesh_asset`](renderer/mesh-asset/mesh-asset.md)<br>[`mesh_geometry`](renderer/mesh-asset/mesh-geometry.md)<br>[`mesh_loader`](renderer/mesh-asset/mesh-loader.md)<br>[`mesh_streams`](renderer/mesh-asset/mesh-streams.md)<br>[`packed_vertex_attributes`](renderer/mesh-asset/packed-vertex-attributes.md)<br>[`submesh`](renderer/mesh-asset/submesh.md) |
| [model_asset.h](renderer/model-asset.md) | The glTF node tree: what the scene module turns into a prefab. | [`model_asset`](renderer/model-asset/model-asset.md)<br>[`model_loader`](renderer/model-asset/model-loader.md)<br>[`model_node`](renderer/model-asset/model-node.md) |
| [particles.h](renderer/particles.md) | Declarations for <code>particles.h</code>. | [`particle_history`](renderer/particles/particle-history.md)<br>[`particle_history::extra`](renderer/particles/particle-history-extra.md)<br>[`particle_request`](renderer/particles/particle-request.md)<br>[`particle_simulation`](renderer/particles/particle-simulation.md)<br>[`particle_simulation::mote`](renderer/particles/particle-simulation-mote.md) |
| [render_scene.h](renderer/render-scene.md) | The extraction contract: the engine&#x27;s <code>EXTRACT</code> systems fill a <code><a href="renderer/render-scene/render-scene.html">render_scene</a></code>, the renderer renders it. | [`mesh_instance`](renderer/render-scene/mesh-instance.md)<br>[`outline_member`](renderer/render-scene/outline-member.md)<br>[`particle`](renderer/render-scene/particle.md)<br>[`particle_group`](renderer/render-scene/particle-group.md)<br>[`post_process_region`](renderer/render-scene/post-process-region.md)<br>[`post_process_shape`](renderer/render-scene/post-process-shape.md)<br>[`render_scene`](renderer/render-scene/render-scene.md)<br>[`render_scene_pair`](renderer/render-scene/render-scene-pair.md)<br>[`render_view`](renderer/render-scene/render-view.md)<br>[`ribbon`](renderer/render-scene/ribbon.md)<br>[`ribbon_point`](renderer/render-scene/ribbon-point.md)<br>[`selection_outline`](renderer/render-scene/selection-outline.md)<br>[`view_render_settings`](renderer/render-scene/view-render-settings.md) |
| [render_settings.h](renderer/render-settings.md) | What the project and scene layers resolve, one member per <code><a href="renderer/render-settings.html#symbol-render-settings-group">render_settings_group</a></code> (92 bytes). | [`anti_aliasing_settings`](renderer/render-settings/anti-aliasing-settings.md)<br>[`environment_settings`](renderer/render-settings/environment-settings.md)<br>[`post_process_settings`](renderer/render-settings/post-process-settings.md)<br>[`render_defaults`](renderer/render-settings/render-defaults.md)<br>[`render_settings`](renderer/render-settings/render-settings.md)<br>[`render_settings_problem`](renderer/render-settings/render-settings-problem.md)<br>[`render_settings_reading`](renderer/render-settings/render-settings-reading.md)<br>[`shadow_settings`](renderer/render-settings/shadow-settings.md)<br>[`ssao_settings`](renderer/render-settings/ssao-settings.md) |
| [render_target.h](renderer/render-target.md) | Off-screen targets: the editor viewport and the AI agent&#x27;s screenshots render into one and read it back synchronously through <code>renderer::read_back</code>. | [`depth_read_back`](renderer/render-target/depth-read-back.md)<br>[`render_target`](renderer/render-target/render-target.md)<br>[`render_target_desc`](renderer/render-target/render-target-desc.md) |
| [renderer.h](renderer/renderer.md) | The <code><a href="renderer/renderer/renderer.html">renderer</a></code>: a render graph over the rhi that turns a <code><a href="renderer/render-scene/render-scene.html">render_scene</a></code> into one command list per frame. | [`pass_timing`](renderer/renderer/pass-timing.md)<br>[`render_stats`](renderer/renderer/render-stats.md)<br>[`renderer`](renderer/renderer/renderer.md)<br>[`renderer::create_tag`](renderer/renderer/renderer-create-tag.md)<br>[`renderer_desc`](renderer/renderer/renderer-desc.md)<br>[`view_stats`](renderer/renderer/view-stats.md) |
| [renderer_error.h](renderer/renderer-error.md) | Errors of the renderer module. |  |
| [shader_asset.h](renderer/shader-asset.md) | Shader programs. | [`shader_asset`](renderer/shader-asset/shader-asset.md)<br>[`shader_program_desc`](renderer/shader-asset/shader-program-desc.md) |
| [sprite_batch.h](renderer/sprite-batch.md) | The 2D <code><a href="renderer/sprite-batch/sprite.html">sprite</a></code> batcher: pure CPU, public so tests build batches by hand. | [`sprite`](renderer/sprite-batch/sprite.md)<br>[`sprite_batcher`](renderer/sprite-batch/sprite-batcher.md)<br>[`sprite_run`](renderer/sprite-batch/sprite-run.md)<br>[`sprite_vertex`](renderer/sprite-batch/sprite-vertex.md) |
| [sprite_sheet.h](renderer/sprite-sheet.md) | The picture&#x27;s spriteSheet import setting. | [`sprite_clip`](renderer/sprite-sheet/sprite-clip.md)<br>[`sprite_grid`](renderer/sprite-sheet/sprite-grid.md)<br>[`sprite_sheet`](renderer/sprite-sheet/sprite-sheet.md) |
| [texture_asset.h](renderer/texture-asset.md) | The CPU texture asset. | [`texture_asset`](renderer/texture-asset/texture-asset.md)<br>[`texture_asset::cut`](renderer/texture-asset/texture-asset-cut.md)<br>[`texture_asset::picture_info`](renderer/texture-asset/texture-asset-picture-info.md)<br>[`texture_asset::sheet_name`](renderer/texture-asset/texture-asset-sheet-name.md)<br>[`texture_import_settings`](renderer/texture-asset/texture-import-settings.md)<br>[`texture_importer`](renderer/texture-asset/texture-importer.md)<br>[`texture_loader`](renderer/texture-asset/texture-loader.md)<br>[`texture_mip`](renderer/texture-asset/texture-mip.md) |
| [ui_draw_list.h](renderer/ui-draw-list.md) | The UI one context draws into one target in one frame. | [`ui_draw_command`](renderer/ui-draw-list/ui-draw-command.md)<br>[`ui_draw_list`](renderer/ui-draw-list/ui-draw-list.md)<br>[`ui_vertex`](renderer/ui-draw-list/ui-vertex.md) |

## Breakdown

<!-- doc-content:breakdown:start -->
### Shape of the module

`engine/src/renderer/CMakeLists.txt`: `conjure_add_module(renderer... PUBLIC_DEPS conjure::core conjure::rhi
conjure::assets PRIVATE_DEPS nvrhi cgltf stb jxl [imgui])`, guarded by `CONJURE_WITH_RENDERER` and the presence of
`conjure::rhi` and `conjure::assets`. Never `ecs` or `scene`: the components in `components.h` are plain
reflected structs the engine's `renderer_subsystem` registers and extracts from. `imgui/imgui_renderer.cpp` is
compiled only with `CONJURE_BUILD_EDITOR` (never in Distribution). `conjure_renderer` depends on `conjure_shaders`
so `index.json` exists before the renderer is used.

| Area | Public headers | Private sources |
|---|---|---|
| Budgets, errors, logging | `limits.h`, `renderer_error.h`, `log_category.h` | `renderer_error.cpp`, `log_category.cpp` |
| Handles | `gpu_ids.h` | `gpu_resource_cache.*` (slot maps, fallbacks, graveyard) |
| Extraction contract | `render_scene.h`, `camera.h`, `light.h`, `render_settings.h` | one `.cpp` each |
| 2D and debug | `sprite_batch.h`, `debug_draw.h` | `sprite_batcher.cpp`, `debug_draw.cpp`, `passes/sprite_pass.cpp`, `passes/debug_draw_pass.cpp` |
| Assets | `mesh_asset.h`, `texture_asset.h`, `material_asset.h`, `model_asset.h`, `environment_asset.h`, `shader_asset.h`, `gltf_importer.h`, `jpeg_xl.h` | `assets/*.cpp`, `import/*` (tangents, mips, image decoding, JPEG XL codec, IBL bake, cgltf) |
| Components | `components.h` | `components.cpp` |
| The frame | `renderer.h`, `render_target.h` | `renderer.cpp`, `renderer_impl.h`, `render_graph.*`, `transient_pool.*`, `framebuffer_cache.*`, `binding_layouts.*`, `pipeline_cache.*`, `shader_program_loader.*`, `frame_resources.*`, `timer_ring.*`, `warn_latch.h`, `gpu_types.*`, `culling.*`, `draw_list_builder.*`, `exposure_math.*`, `display_encoding.*`, `shadows/*`, `passes/*` |
| ImGui | `imgui_renderer.h` | `imgui/imgui_renderer.cpp` |
| Game UI | `ui_draw_list.h` (and `render_scene::uiLists`) | `ui_draw_list.cpp`, `passes/ui_pass.cpp` |

Shaders live in `engine/shaders/` and are compiled by `conjure_add_shaders` (the permutation list in
`engine/shaders/CMakeLists.txt`) into `<build>/bin/shaders/index.json`. The structs in `shared/gpu_types.hlsli` are
mirrored in `gpu_types.h` with static-asserted sizes; the tests re-read the HLSL defines to keep the two in step.

What the renderer loads is a second list, and there is no third: the table behind
`shader_asset::built_in_programs()` (`assets/shader_asset.cpp`). `pipeline_cache` maps every graphics
and compute variant, the two blit permutations (`blit.hlsl` with `ENCODE_SRGB=0` and `ENCODE_SRGB=1`) and the
back-buffer clear (`clear.hlsl`) to one program of that table, and `imgui_renderer` takes the `imgui` program;
both resolve it through `shader_program_loader.h` (`shader_asset::find_built_in`, then `validate` against the
shader library, then one device shader per stage). No other renderer source names a shader blob.

> [!IMPORTANT]
> A new shader permutation needs three edits: the entry in `engine/shaders/CMakeLists.txt`, its row in the table
> of `assets/shader_asset.cpp`, and the variant that maps to it in `pipeline_cache.cpp` (`key_of`).
> `test_shader_asset` fails when the CMake list and the table disagree in either direction, `test_pipeline_cache`
> when a variant does not resolve or a table row is used by nothing.

### The frame

`renderer::render(scene)` does, in order:

0. Before the acquire: the scene's settings groups (`postProcess`, `shadows`, `ssao`, `antiAliasing`) are clamped
   into their ranges on the renderer's copy, so a frame the acquire then skips has still counted `settingsClamped`
   and logged its WARNs; then the anti-aliasing in effect (the `set_anti_aliasing` override, else the scene's group)
   is settled: the MSAA sample count is lowered to the largest the device supports and the renderer has not refused,
   and the pipelines of a count not built yet are created. Nothing of the frame is recorded yet, so a refused count
   never leaves a half-recorded frame, and a scene that changes the group renders the new count from its own frame on.
1. `begin_frame`: acquire the back buffer (when a swapchain exists), wait for a free frame (see
   [Frames in flight and GPU timings](#frames-in-flight-and-gpu-timings)), advance the timer ring, collect what
   finished command lists held, open the frame command list, clear the back buffer when `set_back_buffer_clear`
   gave a colour (see [The back-buffer clear](#the-back-buffer-clear)), flush the queued asset uploads under the
   64 MB budget, collect the graveyard. An acquire that reports `DEVICE_LOST` ends `render()` with that error; any
   other refused acquire skips the frame: every view counts in `render_stats::viewsSkipped`, an `OUT_OF_DATE`
   refusal sets `render_stats::swapchainOutOfDate`, and `render()` succeeds without recording.
2. `prepare`: build sprites and debug lines once (past `MAX_SPRITES_PER_FRAME`, `sprite_batcher` keeps every
   `SCREEN` sprite it can and drops the `WORLD` sprites last in sort order first), allocate the local-light shadow
   atlas scene-wide (importance measured from view 0; casters culled with `atlasLayerMask`, the union of the layer
   masks of the views without `SKIP_SHADOWS`, so the first shadowing view that renders it does not decide what
   the others see), then per view: cull on jobs, build instanced draw lists (opaque / masked sorted by
   material and mesh, blended far to near), sort the lights (directional first), build the cascades of the first
   shadowing sun (culled with the view's own mask), fill the view constants. A game-picture UI list
   (`ui_draw_list::gamePicture`) whose target no camera view renders into gets a UI-only view in a free view slot
   (see [The game picture and the UI-only view](renderer/guides/rendering-a-frame.md#the-game-picture-and-the-ui-only-view)).
3. `render_view_graph`: one render graph per view, passes added only when they have work: `shadow_cascade_0..3`,
   `shadow_atlas`, `depth_prepass`, `light_cull`, `ssao_gtao`, `ssao_blur_h/v`, `forward_opaque`, `skybox`,
   `forward_blend`, `world_sprites`, `debug_draw`, `exposure_histogram`, `exposure_adapt`, `bloom_down_0..5`,
   `bloom_up_4..0`, `tonemap`, `screen_sprites`, `blit` (only when the target is not `RGBA8_SRGB`; into an
   `RGBA8_UNORM` target with the `ENCODE_SRGB=1` permutation, see [Display encoding](#display-encoding)) and
   `ui_pass` (only in the last view into the target of a game UI list, after its blit; see
   [The game UI's draw path](renderer/guides/rendering-a-frame.md#the-game-uis-draw-path)). The graph
   validates (a read before write asserts in Debug, logs an ERROR and skips the pass), culls backwards, computes
   lifetimes, and takes its transients from the pool (no aliasing, NVRHI automatic barriers). The texture
   key includes the optimised clear colour. The ambient-occlusion debug view
   (`view_debug_mode::AMBIENT_OCCLUSION`) clears HDR to white, so it needs a different texture from
   a view clearing to black even at the same size. A UI-only view has no
   graph of 3D passes: its target is cleared to opaque black and `ui_pass` runs alone. It counts in
   `render_stats::uiOnlyViews`, not in `viewsRendered`.
   The first outline request prepares the selection pipelines. Only views with matching visible geometry need
   the mask and edge passes. A selected Post Process Volume needs the edge pass alone: it reads the resolved opaque
   depth and five `float4`s per volume, and blends each tint inside the volume's bounds on the screen before the
   contours.
4. ImGui into the swapchain (editor builds), after every view, so the panels cover the views of the back buffer.
5. `end_frame`: close, execute (keeping the submission id), set the slot's event query, present, evict idle
   transients and binding sets, fill `render_stats`. A present that reports `DEVICE_LOST`, or a device found lost
   after it, ends `render()` with `DEVICE_LOST`; a present refused as `OUT_OF_DATE` also sets
   `render_stats::swapchainOutOfDate`, which the engine's frame loop answers with a resize to the window's
   framebuffer size in its next frame.

`world_sprites` and `debug_draw` run before exposure, bloom and the tonemapper, so world sprites and debug lines
are post-processed like the 3D scene; `screen_sprites` runs after the tonemapper. A 2D project that wants its
sprites' authored colours sets the camera's `postProcess = false` (`NO_POST_PROCESS` on its view).

Conventions: reverse-Z everywhere (near = 1, far = 0, `GreaterOrEqual`), classic NVRHI binding sets with
`registerSpaceIsDescriptorSet`, a volatile constant buffer at `b0` and 16 bytes of push constants at `b1` in
space 0 (32 for `imgui.hlsl`, whose own block mirrors `gpu::imgui_constants`: the display rectangle and a flags
word, compared with the C++ side by `test_gpu_types.cpp`), the material set in space 1, matrices uploaded verbatim
from glm and consumed with `mul(vector, matrix)`.

Every shader reads a buffer matrix row by row on both backends: `shared/common.hlsli` declares
`#pragma pack_matrix(row_major)` for the D3D12 and the Vulkan build, and the DXIL build also passes `-Zpr`. The
column-major glm memory therefore arrives transposed, which `mul(vector, matrix)` undoes. The pragma must precede the
first matrix declaration, so every shader reaches its matrices through `common.hlsli`; without it glslang, which has
no `-Zpr`, would read the transpose of what D3D12 reads. Push constants are declared with
`CONJURE_PUSH_CONSTANTS(name, slot)`, a register-bound `cbuffer` on D3D12 and a `[[vk::push_constant]]` block with
no register on Vulkan. Shared shader headers take no texture or sampler parameter, because glslang without its
optimizer would store one into a variable that Vulkan refuses; `shadows.hlsli` reads the shadow maps through four
functions `forward_pbr.hlsl` defines. The [RHI](rhi.md#shader-pipeline) chapter has the build side,
and `test_shader_asset.cpp` scans every SPIR-V blob for all three rules.

#### Frames in flight and GPU timings

`MAX_FRAMES_IN_FLIGHT` (4, `frame_resources.h`: a swapchain of up to three buffers plus the frame being recorded)
bounds every renderer, with or without a swapchain. `renderer_state` holds one event query per slot
(`frameEvents`, created by `renderer::create`, which fails with `RESOURCE_CREATION_FAILED` when the device refuses
one) and the submission id each slot's last frame got from `executeCommandLists` (`frameSubmissions`). A frame's
slot is `framesSubmitted % MAX_FRAMES_IN_FLIGHT`:

1. After the acquire, or at once without a swapchain, and before anything is recorded, the frame waits for the frame
   its slot last held, the one submitted four frames earlier, through `rhi::device::wait_for_submission` (see
   [Device over `device_backend`](rhi.md#32-device-over-device_backend) in the RHI chapter), then resets the slot's
   event query. NVRHI's wait on a query that was never set returns at once, so the first four frames do not block.
2. After `executeCommandLists` the frame stores the returned id in its slot, sets the slot's event query on the
   graphics queue and counts itself in `framesSubmitted`. The reset before the set is what Vulkan's `setEventQuery`
   requires.

The wait goes through the rhi device instead of NVRHI's `waitEventQuery` because NVRHI's Vulkan event-query wait
throws `vk::DeviceLostError` when the GPU is lost while the CPU waits for it, which is when a hang becomes a loss.
A wait that fails marks the renderer lost, and `render()` returns `DEVICE_LOST` before the timer ring, the garbage
collection or the command list is touched. Without the bound a headless renderer, which no swapchain holds back,
would run ahead of a slower GPU, past the volatile view-constant versions (`VIEW_CONSTANT_VERSIONS` keeps one per
view per frame in flight) and past the timer ring. A windowed run that is GPU-bound without vsync (mailbox or
immediate) can now block here at four frames in flight, which is the intended bound. A frame skipped at the acquire
submits nothing: it neither waits nor takes a slot.

The timer ring (`timer_ring.h`) times passes in Development and Debug builds on a device that reports timer queries;
the null device reports them and reads 0, so the path runs headless while `render_stats::gpuTimed` stays false
there. It holds `MAX_FRAMES_IN_FLIGHT` slots of up to `MAX_QUERIES_PER_FRAME` (48) queries, and its `begin_frame()`
runs right after the wait, so it advances only on submitted frames: the queries of submitted frame N are read when
submitted frame N + 4 begins, after the wait for frame N, so reading them never waits for the GPU and a query is
ready when it is read. A query found not ready all the same is reset before its slot begins it again, because NVRHI's
Vulkan backend asserts that a started query is not begun again (the null device reports such a begin as an ERROR),
and its view counts as untimed for that frame. The resolved timings fill `render_stats::passTimings`;
`passTimingsWhole` says no pass of that frame went untimed, and `timer_ring::resolve_views` gives each view the sum of
its own target's passes, so a view loses its GPU time only to a pass of its own that went untimed (past the cap, a
query the device refused, or one not ready). Queries are created for all four slots at once the first time a frame
needs more than any frame before it, so a steady pass count creates none after its first frame; the device's
timer-query budget (NVRHI's default is 256) is shared by every renderer on it, and the one query it refuses is named
in a single WARN.

#### The back-buffer clear

`renderer::set_back_buffer_clear(colour)` stores the display-referred colour and, once, its value in the
swapchain's encoding (`display_clear_value`, below), so the frame only records the clear. Right after the frame
command list opens, and only when a back buffer was acquired and a colour is set, `record_back_buffer_clear`
writes it under the marker `clear_back_buffer`, before the uploads, every view and the ImGui pass:

- Where `rhi::swapchain::back_buffer_transfer_destination()` holds (always on D3D12, on Vulkan when the surface
  offered `TRANSFER_DST` at the last create or resize), it is a `clearTextureFloat` of the back buffer.
- Otherwise it is a render pass: `pipeline_cache::clear` builds, per target format, a pipeline from `clear.hlsl`
  (the fullscreen triangle, no blending, no depth) over binding layout `clear`, whose only item is 16 bytes of push
  constants. The frame binds the back buffer's framebuffer from the framebuffer cache, pushes the colour and draws
  three vertices; `render_stats::drawCalls` counts that draw. The pixel shader returns the pushed value unchanged,
  which is exactly what a clear would store.

`renderer::create` builds the clear pipeline and its binding set for every swapchain, whatever the capability says
then, because the capability is read each frame and a Vulkan resize may change it. Either path sets
`render_stats::backBufferCleared`. The null device runs the render-pass path headless when it is created with
`device_desc::nullBackBufferTransferDestination = false`: its command list then reports any transfer into one of
its back buffers as an ERROR (and still counts it), so a test holding a `log_capture` fails if the renderer took the
wrong path.

#### Display encoding

`display_encoding.h` holds the encoding decisions as pure functions, so they are tested without a GPU. A colour
target stores linear values (the float formats), linear values the hardware encodes on write (the `*_SRGB`
formats) or display values the hardware leaves alone (`RGBA8_UNORM`: every swapchain the engine's `rhi_subsystem`
creates, the editor's and the runtime's alike, and the headless runtime's off-screen target, which stands in for the
swapchain; the format is picked so ImGui's and the game UI's display-referred colours blend in sRGB space).
`shader_encodes_srgb(format)` names the last kind (the same formats as `ui_target_is_display_referred`, so the blit,
ImGui and `ui_pass` never disagree about a target), and everything that writes linear values into such a target
encodes in the shader:

- The view's final image. The LDR image (`pass_shared::ldr_output`, written by `tonemap`, or by `fxaa` when the
  view filters) is the target itself only when the target is `RGBA8_SRGB` (`ldrIsTarget`); for every other format
  it is an `RGBA8_SRGB` transient that `blit` copies into the target. `pipeline_cache::blit` builds the blit
  into an `RGBA8_UNORM` target from `blit.hlsl` with `ENCODE_SRGB=1`, which applies `linear_to_srgb` to the
  sample, and every other blit from `ENCODE_SRGB=0`. So an `RGBA8_UNORM` back buffer or render target never holds
  linear values, and `read_back` of one returns the same bytes as an `RGBA8_SRGB` target of the same view.
  `render_view::background`, an 8-bit display colour linearised before the tonemap pass adds it, reads back as
  the same bytes from both.
- ImGui's textures. When `imgui_renderer` builds a texture's binding set it records whether the resolved texture
  samples as linear values (`texture_samples_linear`: an `*_SRGB` format, which the sampler decodes, or a float
  format). A draw sets `CONJURE_IMGUI_FLAG_ENCODE_SRGB` in its push constants when that holds and the target stores
  display values (`imgui_encodes_texture`), and `imgui.hlsl` encodes the texel before it multiplies by the vertex
  colour. The font atlas and every UNORM texture, an `RGBA8_UNORM` render target included, already hold display
  values and pass through; ImGui's vertex colours are never converted, and on an `*_SRGB` target nothing is (the
  hardware encodes). `imgui_render_stats::srgbEncodedDraws` counts the encoded draws.
- The back-buffer clear. `display_clear_value(colour, format)` keeps the display-referred colour for a target that
  stores display values and linearises it for every other format; alpha is never converted, every channel is
  clamped to [0, 1] and a NaN channel reads 0.

An `RGBA8_UNORM` render target therefore holds display values: ImGui and `read_back` show it right, but a sprite
that samples it takes them as linear and encodes them a second time, which `render_target_desc::colourFormat`
documents. `shared/colour.hlsli` carries `srgb_to_linear` and `linear_to_srgb`; `test_display_encoding.cpp`
compiles it through `hlsl_shim.h` and compares both with the CPU reference of `import/mip_generator`.

The tonemap pass makes every view's final image opaque: it adds the linear `render_view::background` by the
coverage the HDR alpha carries (0 where nothing drew, the blended coverage elsewhere, 1 under a solid surface or the
sky), after exposure, bloom and the tonemap curve, and writes alpha 1. A view with
`view_flags::KEEP_COVERAGE_ALPHA` (`CONJURE_VIEW_FLAG_KEEP_COVERAGE_ALPHA` in the view constants) writes the
saturated coverage as alpha instead and adds no background, so its image is transparent where nothing drew. The
editor's Scene panel sets it to show its picture over its themed backdrop and grid.

### Resource cache and uploads

`gpu_resource_cache` keeps one slot map per mirror type plus the fallbacks (unit cube, white texture, magenta
unlit material, grey environment), the default material and a graveyard. The default material is what the null
material id draws, that is an empty material slot: linear grey 0.18, metallic 0, roughness 1, lit by the diffuse
term alone through the renderer-internal `gpu::MATERIAL_FLAG_DIFFUSE_ONLY`, for which `forward_pbr.hlsl` skips the
specular lobe and the specular IBL. A material id whose upload has not run yet draws it too; neither is counted in
`fallbacksUsed` or logged. Its draws key their material as `DEFAULT_MATERIAL_DRAW_KEY_INDEX`
(`draw_list_builder.h`), so they never batch with a live material or with the fallback. `failed_material_id()`,
which the engine's extraction gives a slot whose material asset failed to load, is not loaded, is not in the asset
database or is not a material, draws the magenta fallback. `upload_*` copies the payload at enqueue time, reserves
the slot under a mutex and returns the id; the GPU objects are created in `flush_uploads` at the start of the
next frame, never elsewhere. Releasing a texture only marks the materials that used it; the next flush rebinds
them. An entry released during a frame is retired (its GPU handles get an extra graveyard reference) and freed at
the next `collect()`, so every reference the frame resolved stays valid until the frame is submitted; the mirrors
live in heap entries whose addresses survive table growth, and `resolve_*` lock per call.

A render target's colour texture is an external entry (`register_external_texture`; the cache never destroys it).
`resize_render_target` builds the replacement target, waits for the GPU to go idle, then points the old entry at
the new texture with `replace_external_texture` and unregisters the replacement's own id, so `colour_texture()`
keeps its id across a resize. ImGui and the sprite pass resolve the id every frame (ImGui rebuilds its binding set
when the texture changes), so a handle taken before the resize follows it.

### Assets and importers

`renderer::register_asset_types(types, importers, jobs, cookCollision)` registers five CPU loaders for
meshes, textures, materials, models, and environments. Its four importers read glTF, textures, `.cmat`
materials, and `.hdr` environments. The glTF importer receives the collision cooker. The engine's
`renderer_subsystem` handles `LOADED` and `RELOADED` events with `upload_*` calls and `UNLOADED` with
`release_*` calls. `tests/integration/test_assets_renderer_headless.cpp` takes a glTF through loading
and drawing on the null device.

A glTF model refers to mesh, material, and texture sub-assets. A point or spot light without a `range`
gets `sqrt(intensity / GLTF_LIGHT_RANGE_CUTOFF)` clamped to `[GLTF_MIN_LIGHT_RANGE, GLTF_MAX_LIGHT_RANGE]`.
The importer warns about the missing range. It also warns if `wrapT` differs from `wrapS` because a
texture stores one wrap mode. Both axes use `wrapS`.

`GLTF_IMPORTER_VERSION` 5 adds numbered mesh parts. The first eight primitives keep their slots.
Later primitives reuse a slot with the same material, preferring the last slot and then the first match.
If no slot matches, the model can use up to 32 parts with their own materials. Additional parts sit on
identity children of the original node. Beyond the limit the model uses the whole mesh with its last-slot
fallback and the importer warns once per mesh. See
[Material slots past the eighth part](renderer/guides/renderer-assets.md#material-slots-past-the-eighth-part).

`ENVIRONMENT_IMPORTER_VERSION` 4 makes cached environments bake again with the engine's Radiance reader.
The previous reader could lose every row after the first in an uncompressed file. The bake still treats
NaN and negative radiance as zero and caps brighter samples at `MAX_ENVIRONMENT_RADIANCE`. Only the
stored cubemap texels clamp to the half-float limit of 65,504.

Tangents: the packed vertex always has one, and `import_mesh` decides where it
comes from. A mesh whose primitives all have a usable `TANGENT` (one per vertex) keeps them; a primitive without
gets one from the UV derivatives (`tangent_generation::FROM_UVS`, `detail::generate_tangents`) or, with
`generateTangents = false`, from the normal alone (`FROM_NORMAL`, `detail::normal_tangents` in
`import/tangent_generator.*`). A mesh with no `TANGENT` at all is left to `mesh_asset::from_geometry`. A mesh
with it on some primitives keeps it there with the option off and is filled in by `import_mesh` through
`detail::missing_tangents`; with the option on it keeps the whole-mesh rule from before and all its
tangents come from the UVs. A mixed mesh in which a primitive lacks `NORMAL` keeps none of the file's tangents
under either value: its normals are generated inside `from_geometry`. Nothing in the vertex, the material or the
shaders knows where a tangent came from, so `normal_tangent_warning` reports, once per mesh, the lit
normal-mapped materials that a primitive with normal-only tangents draws with. The warning is tied to the
option: a primitive without `TEXCOORD_0` gets the same tangents under the default and is not reported.

> [!IMPORTANT]
> A new caller of `from_geometry` gets `FROM_UVS` unless it says otherwise. Pass `FROM_NORMAL` only where the
> caller can also tell the user that normal maps will not work on the result, as the importer does.

Every source image goes through `import/image_loader.cpp`, which routes by signature: JPEG XL to libjxl
(`import/jpeg_xl_decoder.cpp`), a Radiance `.hdr` (first line `#?RADIANCE` or `#?RGBE`) to the engine's own reader
in the same file, the rest (PNG, JPEG, TGA, BMP, GIF) to stb_image. The JPEG XL decoder converts an `SRGB`
texture's colour profile to sRGB through skcms and keeps a `LINEAR` texture's samples as stored, puts PQ and HLG
reference white (203 nits) at 1.0, reduces deeper colour and alpha to their high byte like a 16-bit PNG, applies
orientation, divides premultiplied alpha out before converting, keeps the first animation frame, and checks the
image size, the extra channels and every layer's size from the headers while holding libjxl to a memory budget
derived from the image size, the same on any number of workers; the texture and environment importers run it on
the job system. `TEXTURE_IMPORTER_VERSION` is 2 since JPEG XL. The codec's internals (allocation and threading
hooks, the colour plan, libjxl's XYB-to-ICC limitation, the resource limits, the binary cost) are in
[JPEG XL](../project-reference/third-party-dependencies/jpeg-xl.md#9-the-renderers-codec).

#### The Radiance reader

The renderer decodes Radiance `.hdr` files itself instead of through stb_image. GCC 15 at `-O2` and above
miscompiles the flat-scanline loop of stb_image's HDR loader: the loop ends after the first row, so an uncompressed
file decoded to one row followed by uninitialised memory, and two bakes of the same file differed. The reader
(`decode_radiance` in `import/image_loader.cpp`) serves both `decode_hdr_rgb` and `decode_rgba8`:

- It takes the header and scanline formats stb_image takes. The header lines up to the first empty one must
  include `FORMAT=32-bit_rle_rgbe`, and the others are skipped. The resolution line must be
  `-Y <height> +X <width>`, the only orientation stb_image reads.
- It converts the same way, mantissa times 2^(exponent - 136) and black for exponent 0. Every product is exact in
  a float, so a file stb_image read correctly decodes to the same floats on every platform.
- It decides run-length or flat per scanline, as Radiance's own reader does. stb_image reads every later scanline
  as flat once the first one is, so it mangles a file that mixes both kinds. The one difference: a later flat
  scanline that starts with the non-normalised pixel `2, 2, <128` is taken here as a run-length marker.
- It checks the size limit (`texture_asset::MAX_DIMENSION`, `INVALID_ARGUMENT`) and a data-size floor, the fewest
  bytes the scanlines of that width can take, before it allocates the pixels.
- It refuses a truncated file, a run-length scanline of another width and a run that is empty or longer than its
  scanline with `DECODE_FAILED`, where stb_image would read on or fill the rest with unread bytes.
- `decode_rgba8` reduces the floats as stb_image reduces HDR: each channel to the power 1/2.2, times 255, rounded
  half up and clamped, alpha opaque.

stb_image still decodes every other format here, and `core::image::load_png` uses it too. That function refuses
data without the PNG signature, so no engine path hands a Radiance file to stb_image.

### Picture Tiles

For the editor's [picture tabs](../editor/user-interface.md#picture-tabs),
`texture_asset::read_picture` reads the imported texture's dimensions and sheet information.
`texture_asset::read_tile` checks the requested mip level and tile indices. It reads each
tile row by row, up to 256 × 256 RGBA pixels, shortening the last row or column of tiles at
the edges. For a level below the smallest stored image, it samples at a fixed stride
from that image. The preview clamps at its edges.

When the editor magnifies a picture, it requests point sampling through the ImGui texture
registration. That choice belongs to the registration, leaving the game's sampler alone.

### Ambient occlusion

`passes/ssao_pass.cpp` adds three compute passes at half resolution. The textures are `ao_half` and `ao_blurred_h`
(`R16_FLOAT`), `ao_depth_half` (`R16_FLOAT`, linear view depth) and `ao_blurred` (`R8_UNORM`).

1. `ssao_gtao` (`ssao_gtao.hlsl`) evaluates each AO texel at the full-resolution texel `2i + 1` on each axis, with
   that texel's own depth and normal. It writes the visibility unclamped into `ao_half`, and the texel's linear
   view depth into `ao_depth_half` for the forward shader's bilateral upsample.
2. `ssao_blur_h` averages 4 consecutive texels along x and keeps the unclamped mean in `ao_blurred_h`.
3. `ssao_blur_v` does the same along y, clamps the mean, applies `pow(ao, intensity)` (intensity 0 turns the term
   off) and writes `ao_blurred`, the term the forward pass reads.

The estimator is `shared/gtao.hlsli`: 2 slices of 4 steps per side, rotated by a fixed 4x4 pattern
(`ordered_dither_4x4` of the AO texel, `shared/noise.hlsli`). The pattern is the same in every frame: without a
temporal filter nothing would average a rotation that followed the frame index, so an unchanged scene would shimmer.
The view constants still carry the frame index for a later temporal filter, but no shader reads it. The header stays
in the subset `tests/renderer/hlsl_shim.h` maps, so `test_gtao_reference.cpp` compiles the code the GPU runs and
checks it on analytic depth.

- Angles in a slice are measured from V, the direction from the surface to the camera, and are positive toward
  the slice's +direction. The horizon found along +direction bounds the positive side and the one along
  -direction the negative side. The slice axis is unit length.
- Each slice is weighted by `|V.z| / (1 - dot(V, d)^2)`, where `d` is the slice's view-space direction. That is
  how far the slice plane turns around V per radian of screen angle. Its mean over the screen angles is exactly 1,
  so an unoccluded surface averages to 1 at the centre and at the edges of the screen.
- A horizon sample is snapped to the centre of the depth texel it falls in, so the position rebuilt there is that
  texel's own point.
- A sample fades toward the slice's tangent plane on its side as its distance grows, up to the falloff radius
  `radius * (1 + thickness)`. A fading occluder therefore lowers the horizon the same way at any viewing angle. A
  step past the screen ends the search.
- The visibility is not clamped to 1, only kept non-negative. A tilted unoccluded surface exceeds 1 in some
  rotations of the pattern and falls below it in others, and only the mean over the 16 rotations is 1. Clamping
  before the blur would grey open surfaces, which is why `ao_half` and `ao_blurred_h` are `R16_FLOAT`.

The two blur passes together cover every 4x4 block of the pattern once. At the texture's borders the window
slides inward instead of repeating the border texel. Each tap is weighted by how close its linear depth is to the
depth the centre's surface has at that tap, within 10 % of the centre's depth. Device depth is affine in screen
position on any plane, so the centre's device-depth gradient along the axis predicts every tap of the same plane.
The gradient comes from the side of the centre that changes less, so a depth edge on one side does not tilt it.
The taps of a floor that recedes steeply then weigh alike.

### Local-light shadows

Where a spot or point light's shadow is read is `shared/shadow_lookup.hlsli`, which `shadows.hlsli` includes. The
receiver is first pushed toward the light along its normal by `shadow_settings::normalOffsetTexels` texels. A
point light's six faces are consecutive atlas tiles in the order +X, -X, +Y, -Y, +Z, -Z. Their matrices come from
`local_light_clip_from_world` (`shadows/local_light_projection.h`, `CUBE_FACE_FORWARD` and `CUBE_FACE_UP`): each
is a 90 degree perspective whose frustum is exactly the set of directions `point_light_face` picks it for. That
function picks the largest axis, x before y before z on a tie, so the two must change together.

| Rule | Function | What it prevents |
|---|---|---|
| The face is picked from the normal-offset point, the point the projection reads | `local_shadow_receiver` | a receiver projected outside its face's tile, a lit band beside the cube's edge |
| A PCF or PCSS tap whose uv leaves the face moves to the world point at the same depth in the face's projection and reads the face that holds that point, at its own uv and depth | `local_shadow_tap`, `shadow_tap_position` | taps clamped to the edge texel, so the two sides of an edge filtered different texels |
| A PCSS blocker read on a neighbouring face becomes the depth the centre's face holds for it | `local_shadow_blocker_depth` | a penumbra estimate from depths of two different projections |
| Every atlas uv is clamped half a texel inside its tile | `atlas_uv` | a bilinear comparison at a tile's edge reading the neighbouring tile, another face or light |

A spot's taps stay on its tile. `test_shadow_lookup_reference.cpp` compiles the header natively and checks it
against the renderer's own face matrices; a step PCSS still shows past a cube-face edge is under
[Open items](#open-items).

### Implementation details

- `draw_list_builder` packs the opaque key as `[variant:8][material:22][mesh:22][submesh:4][depth:8]` and asserts the ranges;
  the material and mesh fields leave four bits for the submesh, so a list holding a part numbered 16 or more sorts a
  second time, stably, on the part's high twelve bits, and batches compare the whole part number. The blended key is
  `[variant:8][layer:8][depth:24][entity:24]`: parts at one depth tie on the entity, then keep their input order.
  The sprite key ends in `sprite::textureKey`, a hash of the texture asset's uuid, not the GPU slot, so tied sprites
  stack the same way on every start; runs still split on the GPU texture.
- PCSS estimates its penumbra in world units; search and filter radii are clamped to 8 texels. The shadow raster
  bias is negated for reverse-Z. Shadow comparison samplers use `Less` to account for reverse-Z linearisation.
- `light::entityId` (never reflected) keeps a local light's atlas tile stable.
- The AO upsample is a 4-tap bilateral filter over the half-resolution AO and a half-resolution view depth
  (`ao_depth_half`, `t9` of the mesh view set).
- The exposure histogram meters the view's viewport rectangle only, and in it only the pixels something drew into: an
  empty one is not black scene. While none is drawn into, the last exposure holds. A view with neither a mesh nor a
  sky, such as a 2D view of world sprites, is not metered: it shows at exposure 1.
- Exposure histories (`exposure::histories` in `exposure_math.h`) assign the `MAX_VIEWS` persistent exposure buffers. A
  frame without a region keeps the buffer of the view's position. The first region turns on keys of camera and target
  (`enable_local`), which stay on while any entry is left, since switching off the last volume can itself be a change
  from manual to automatic exposure. `prepare_frame` reserves the buffers of all returning pairs before
  `exposure_for_view` hands one to a new pair, so a capture submitted first cannot evict a game view drawn later in the
  same frame. The table is a fixed array and allocates nothing.
- `gpu::exposure_state::valid` says that a keyed buffer holds a sample, so an EV100 of 0 counts as one. Without keys the
  shader still takes a zero EV100 with a zero target for an empty buffer. The multisample resolve reads the exposure of
  the frame before the meter runs, so a view that starts afresh or leaves manual exposure gets its EV100 and multiplier
  written before either pass.
- `camera::ray_from_viewport` takes the aspect ratio the caller measured; `alpha_mode::SOLID` names glTF's
  opaque mode (`OPAQUE` is a Windows macro).

### Failure model

`renderer::create` fails at start-up with `SHADER_NOT_FOUND` (naming the shader key), `PIPELINE_CREATION_FAILED`
or `RESOURCE_CREATION_FAILED` (also when the device refuses one of the event queries that bound the frames in
flight), and with `DEVICE_LOST` on a lost device. `create` builds the blit pipeline of the swapchain's format, and
its UI pipeline when that format is display-referred; `create_render_target` does the same for a new target format
(outside frames). The first frame with a mirrored mesh requests the reversed winding pipelines for its
sample count before recording draws. `ui_pass` grows its vertex and index buffers inside a frame to
hold a view's UI; a buffer the device refuses refuses that view's UI lists, which
the warnings below count and log. A program is validated whole before any of its shaders is created, so a
stage missing from `index.json` stops creation at the program that needs it; a blob file the index lists but the
directory lacks is found when that stage is loaded, with the same code. `render` fails only with
`rhi_error::DEVICE_LOST`: on a device already lost, from the acquire, from the wait for a free frame, from the
present, or when the device is found lost after the present. The renderer then stays lost (`is_lost()`) and every
later `render` fails the same way. Everything else about a scene is clamped and counted (views beyond `MAX_VIEWS`,
lights beyond `MAX_LIGHTS_PER_VIEW`, sprite and debug caps, atlas overflow). A stale gpu id draws the fallback and
WARNs once per id (for the first 1024 such ids). An empty material slot is not a failure and draws the default
material; a broken material (`failed_material_id()`, or one the device refused to build) draws the magenta
fallback, counted, with one WARN per renderer for every `failed_material_id()` draw (the engine also WARNs each
time a material asset fails to load) or the upload's ERROR for a refused build. A swapchain refused as
`OUT_OF_DATE` is not a failure either: the frame is skipped at the acquire, or recorded and executed but not
presented, and `render_stats::swapchainOutOfDate` asks the caller for a resize.

Warnings of the frame path follow one rule: a WARN is logged when its condition
starts, not again while it lasts, and is armed again once a frame has seen the condition end. The condition is
"over the budget", never the count, so an overflow whose size moves every frame logs one line. The state is a
`warn_latch` (or a `view_warn_latch`, one bit per view index) in `renderer_state`, declared in
`engine/src/renderer/warn_latch.h`: `update(holds)` answers true exactly when the caller should log.

| Warning | Latch | Looked at | Counter that stays live |
|---|---|---|---|
| views beyond `MAX_VIEWS` | `viewOverflowWarning` | every frame not skipped at the acquire | `viewsSkipped` |
| lights beyond `MAX_LIGHTS_PER_VIEW` | `lightOverflowWarning` (one for all views) | when a view is prepared | `lightsDropped` |
| sprites beyond `MAX_SPRITES_PER_FRAME` | a flag inside the public `sprite_batcher` | every `build`, so every frame not skipped at the acquire (`clear` leaves it) | `spritesDropped`, `dropped_count()` |
| unknown render target | `unknownTargetWarning`, per view index | every view within `MAX_VIEWS` of such a frame | `viewsSkipped` |
| clamped camera | `invalidCameraWarning`, per view index | every view that is drawn | none |
| acquire refused, device not lost | `acquireFailureWarning` | every frame of a renderer with a swapchain, until the device is lost | `viewsSkipped` (all views) |
| present refused, device not lost | `presentFailureWarning` | every frame that reaches the present | none |
| a game UI list into a target that is not display-referred (the WARN names `UI_TARGET_NOT_DISPLAY_REFERRED` and the first such format) | `uiTargetFormatWarning` | every frame not skipped at the acquire, after the views are prepared (`prepare_ui_lists`) | `uiListsRefused` |
| a game UI list into a target no view of the frame renders into (for a game-picture list: no UI-only view could be given either) | `uiWithoutViewWarning` | the same | `uiListsRefused` |
| game UI lists that would take one view past 2^32 UI vertices or indices | `uiOversizedListWarning` | the same | `uiListsRefused` |
| the device refused a view's UI pipeline or `ui_pass`'s buffers | `uiDeviceRefusalWarning` | every frame not skipped at the acquire, after every view's graph | `uiListsRefused` |
| refused UI commands: an index range past the list, an index past its vertices, an unknown material or an SDF edge gain that is negative, not finite or `UI_MAX_EDGE_GAIN` or more | `uiCommandWarning` | the same | `uiCommandsRefused` |

A latch learns only from a frame that looks: a frame skipped at the acquire touches no other latch, a frame
without views leaves the light and per-view latches alone, and a view index the scene does not have keeps its
state. Three warnings are not latched and are never armed again: a view of the swapchain on a headless renderer
(once per renderer, also when the scene stops and later resumes doing so), a stale gpu id (once per id, for the
first 1024 ids) and the timer ring's refused query (once per ring). Debug vertices and shadow tiles over their
budget are counted without a WARN, and a UI list with no command or no index is skipped without a count or a WARN,
because it can draw nothing. The rule is about WARNs: the render graph still logs an ERROR for each of its
first 8 skipped passes, and the transient pool an ERROR for every texture or buffer the device refuses. A new
frame-path warning takes a latch in `renderer_state`; do not compare counts. The two swapchain latches are tested
headless: `null_fault::ACQUIRE_OUT_OF_DATE` and `null_fault::PRESENT_FAILED` make the null swapchain refuse one
acquire or present without losing the device (`test_renderer_failures.cpp`).

### Open items

- Dear ImGui is pinned at 1.91.9b-docking; the `ImTextureData` texture protocol path of `imgui_renderer`
  (`IMGUI_HAS_TEXTURES`) is written but only compiles against ImGui 1.92 or later.
- `tests/benchmarks/bench_render_null_frame.cpp` (`renderer.null_frame_10k`, `engine.full_frame_10k_transform_render`)
  guards the 10k-instance frame on the null device.
- The real-device image of the `feature_test` early scene is a local check until the golden pipeline 
  exists.
- A point light's PCSS shadow still shows a small step about 9 to 12 cm past a cube-face edge. The seam case in
  `test_renderer_gpu.cpp` checks the floor from 7.5 cm before the edge to about 1 cm past it, so it does not cover
  that step.

### Related

- C++ guide: [Rendering](renderer/guides/index.md)
- 🛠 Handbook: [RHI module](rhi.md), [Assets module](assets.md), [Building and Configuration](../development/building-and-configuration.md)
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
`create`, `render`, `render_frame`, `begin_extract` / `end_extract`, `find_*`, render targets and `read_back`
belong to the render thread (the main thread in v1). `render` may block that thread in its wait for a free frame,
until the GPU has finished the frame submitted `MAX_FRAMES_IN_FLIGHT` frames earlier. `upload_*` and `release_*`
may be called from any thread. Culling and draw-list building run on `job_system::parallel_for` when a job system is
given; the render thread helps with queued jobs while it waits, so a job may call `upload_*` / `release_*` in the
middle of `render()`, which is why the cache never hands its mutex to the frame. No NVRHI object is created outside
`flush_uploads`.

<a id="6-deviations-from-the-design"></a>
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
The `renderer_subsystem` has everything it needs: `renderer::register_asset_types(types, importers,
jobs)` for the asset manager, `components.h` `register_components(type_registry)` for the ECS registration (the
`CONJURE_COMPONENT` specialisations live in the subsystem), `begin_extract` / `end_extract` / `render_frame`
around the EXTRACT phase, `set_imgui_draw_data` / `imgui()` for `imgui_layer` (which calls
`imgui()->attach_to_current_context()` once its context exists, so the backend's name and
`ImGuiBackendFlags_RendererHasVtxOffset` hold from the first frame), `set_back_buffer_clear` for whoever owns the
window's look (the engine gives the editor's renderer a dark default and the editor's theme replaces it with its
panel colour; the runtime clears nothing), and `resize_swapchain` / `on_device_lost` for the window and device
events. `model_asset -> prefab` is the engine's job over
`scene::prefab_builder` (`add_node`, `add_component_json` by registered name).
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/renderer/` holds one file per public header plus the topic files (`culling`,
`draw_list_builder`, `cascade_builder`, `shadow_atlas_allocator`, `render_graph`, `transient_pool`,
`gpu_types`, `tonemap_reference`, `gtao_reference`, `shadow_lookup_reference`, `exposure_math`, `pipeline_cache`,
`gpu_resource_cache`, `warn_latch`, `display_encoding`, `renderer_null_frame`, `renderer_failures`,
`renderer_gpu`, `ui_pass`, `ui_coverage_reference`). Everything runs on the null device; the `[gpu]` cases use
WARP and skip without `precondition::SOFTWARE_GPU_ADAPTER`, except the cases that name the software Vulkan
adapter. Those draw on the CPU Vulkan driver (lavapipe) with the validation layer on and skip without
`precondition::SOFTWARE_VULKAN_ADAPTER` (`make_software_vulkan_renderer`). They are compiled only where the Vulkan
backend is (`CONJURE_RHI_VULKAN`), so a tree without it, such as the default Windows one, does not list them.

The shader code that runs on the GPU is also tested natively where it can be. `test_tonemap_reference.cpp`,
`test_display_encoding.cpp`, `test_gtao_reference.cpp` and `test_shadow_lookup_reference.cpp` compile
`tonemap.hlsli`, `colour.hlsli`, `gtao.hlsli` and `shadow_lookup.hlsli` through `hlsl_shim.h` and check them on
every platform. On WARP, `test_renderer_gpu.cpp` checks the AO of a floor seen from eye height (white in the open,
dark at a wall's foot, even out to the screen's edges, off at intensity 0) and a point light's shadow across two
cube edges under `HARD`, `PCF` and `PCSS`. On the software Vulkan adapter it draws lit spheres in perspective and
a cube's shadows under a sun, a spot and a point light. `test_shader_asset.cpp` scans every built SPIR-V blob for
the matrix layout, push-constant bindings and stored textures. A golden case in `tests/golden/test_golden_scenes.cpp`
renders `ssao_only` after three and after four frames and requires the two pictures to be equal byte for byte, so
the AO pattern cannot start turning with the frame again.

What a material slot draws is checked at both ends. `test_gpu_resource_cache.cpp` resolves the null id and a
material whose upload is pending or held back by the byte budget to the default material, uncounted and silent, and
a stale id and `failed_material_id()` to the magenta fallback, counted; `test_renderer_null_frame.cpp` checks that
an empty slot draws in a batch of its own. `tests/engine/test_renderer_subsystem.cpp` checks what the engine's
extraction gives an empty slot, a loading, loaded and broken material, one nothing loaded, an unknown uuid and the
uuid of a mesh, and the WARN each time a material fails to load.

The display encoding is covered at three levels. `test_display_encoding.cpp` checks the pure decisions and the
shader's sRGB functions. On the null device, `test_renderer.cpp` checks the back-buffer clear (its order, the
colour recorded in the swapchain's encoding through `null_device_stats::lastTextureClearColour`, and the
render-pass path through `lastPushConstants`), `test_pipeline_cache.cpp` the blit and clear programs, and
`test_imgui_renderer.cpp` which draws set the encode flag. On WARP, `test_renderer_gpu.cpp` reads an `RGBA8_UNORM`
target back against an `RGBA8_SRGB` one, the background and `KEEP_COVERAGE_ALPHA` images, and a UNORM swapchain
that clears, blits and presents under the D3D12 debug layer; `test_imgui_renderer.cpp` reads ImGui's colours and
sRGB images back from a UNORM target. Test glTF, PNG, HDR, JPEG XL and ICC inputs
are generated in the tests (no binary assets); `test_jpeg_xl.cpp` covers the JPEG XL codec through the public
header and the private `import/jpeg_xl_codec.h`. `tests/integration/test_assets_renderer_headless.cpp` covers the
asset pipeline into the renderer.

Frames in flight and the timer ring are tested on the null device, which counts event queries set and waited on
(`null_device_stats::eventQueriesSet`, `eventQueryWaits`). `test_renderer_null_frame.cpp` checks that a headless
renderer's first `MAX_FRAMES_IN_FLIGHT` frames find their slots unused and each later frame waits for one.
`test_renderer_failures.cpp` checks that a loss in that wait (`null_fault::SUBMISSION_WAIT`) fails `render` with
`DEVICE_LOST`, that `create` fails with `RESOURCE_CREATION_FAILED` when the device refuses a frame's event query
(`null_fault::EVENT_QUERY`), that a frame skipped at the acquire leaves the timer ring where it was, and that an
`OUT_OF_DATE` acquire or present (`null_fault::ACQUIRE_OUT_OF_DATE`, `PRESENT_OUT_OF_DATE`) sets
`render_stats::swapchainOutOfDate`. The `timer_ring` cases in `test_render_graph.cpp` cover query creation for every
slot at once, the per-frame cap, the targets named by resolved timings, a frame read only once none of its command
lists can be in flight, and a query that was not ready reset before its slot uses it again (deferred with
`null_device::defer_timer_queries`).

The null command list only counts what it records, so `renderer_test_support` (`make_device`,
`make_headless_renderer`) creates the null device with `enableDebugLayer`: NVRHI's validation layer then logs
misuse (recording on a closed list, a draw without a graphics state, a binding set whose resource does not fit
its slot) as an ERROR, which fails every case holding a `log_capture`. The allocation gates use `make_raw_device` /
`make_raw_headless_renderer` instead, so they measure the renderer and not the validation layer's bookkeeping.

```
python tools/build.py --target conjure_renderer_tests --test -R renderer
```
<!-- doc-content:testing:end -->

<!-- doc-legacy-anchors:start -->
<a id="1-shape-of-the-module"></a>
<a id="10-open-items"></a>
<a id="2-the-frame"></a>
<a id="3-resource-cache-and-uploads"></a>
<a id="4-assets-and-importers"></a>
<a id="5-threading-model"></a>
<a id="6-implementation-details"></a>
<a id="7-failure-model"></a>
<a id="8-extension-points-and-engine-wiring"></a>
<a id="9-tests"></a>
<a id="renderer-module"></a>
<!-- doc-legacy-anchors:end -->
