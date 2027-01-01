# renderer

`conjure::renderer` (target `conjure_renderer`, namespace `conjure::renderer`) turns a `render_scene`
into one command list per frame through a render graph over `conjure::rhi`. It owns the GPU mirrors
of its asset types, the off-screen render targets and, in editor builds, the Dear ImGui backend.
Design: `docs/design/02_renderer.md`; cross-area decisions: `docs/design/09_cross_area_resolutions.md`
(R7-R12, R34, R43); the big picture: `docs/ARCHITECTURE.md` 5 and 9.

## Dependencies

Public: `conjure::core`, `conjure::rhi`, `conjure::assets`. Never `ecs` or `scene` (R7): the
components in `components.h` are plain reflected structs the engine registers.
Private: NVRHI (through `rhi::device::native_device()`), cgltf, stb (PNG, JPEG, TGA, BMP and GIF decoding;
Radiance `.hdr` files have the engine's own reader, see "Image decoding and JPEG XL"), libjxl
(`conjure::thirdparty::jxl`: JPEG XL decoding and encoding, every configuration) and Dear ImGui (only with
`CONJURE_BUILD_EDITOR`, never in Distribution).

## Layout

| Area | Public header (`engine/include/conjure/renderer/`) | Private source (`engine/src/renderer/`) |
| --- | --- | --- |
| Budgets, errors, logging | `limits.h`, `renderer_error.h`, `log_category.h` | `renderer_error.cpp`, `log_category.cpp` |
| Handles | `gpu_ids.h` | `gpu_resource_cache.*` (slot maps, fallbacks, graveyard) |
| Extraction contract | `render_scene.h`, `camera.h`, `light.h`, `render_settings.h` | `render_scene.cpp`, `camera.cpp`, `light.cpp`, `render_settings.cpp` |
| 2D and debug | `sprite_batch.h`, `sprite_sheet.h`, `debug_draw.h` | `sprite_animation.cpp`, `sprite_batcher.cpp`, `debug_draw.cpp`, `passes/sprite_pass.cpp`, `passes/debug_draw_pass.cpp` |
| Assets | `mesh_asset.h`, `texture_asset.h`, `material_asset.h`, `model_asset.h`, `environment_asset.h`, `shader_asset.h`, `gltf_importer.h`, `jpeg_xl.h` | `assets/*.cpp`, `import/*` (tangents, mips, image decoding, JPEG XL codec, IBL bake, cgltf) |
| Components | `components.h` | `components.cpp` |
| The frame | `renderer.h`, `render_target.h` | `renderer.cpp`, `renderer_impl.h`, `render_graph.*`, `transient_pool.*`, `framebuffer_cache.*`, `binding_layouts.*`, `pipeline_cache.*`, `shader_program_loader.*`, `frame_resources.*`, `timer_ring.*`, `warn_latch.h`, `gpu_types.*`, `culling.*`, `draw_list_builder.*`, `exposure_math.*`, `display_encoding.*`, `shadows/*`, `passes/*` |
| ImGui | `imgui_renderer.h` | `imgui/imgui_renderer.cpp` |
| Game UI | `ui_draw_list.h` (and `render_scene::uiLists`) | `ui_draw_list.cpp`, `passes/ui_pass.cpp` |

Shaders live in `engine/shaders/` and are compiled by `conjure_add_shaders` into
`<build>/bin/shaders/index.json`. The structs in `shared/gpu_types.hlsli` are mirrored in `gpu_types.h`
with static_asserted sizes; the tests re-read the HLSL defines to keep the two in step.

### Skylight

The optional day clock advances each active Skylight's local rotation about X in UPDATE using scaled
seconds. Noon is the highest point of the orbit, or the +Z point for a vertical axis. Only the
rotation is stored. The first light in a scene with a Skylight supplies the disc direction and the
transmitted sunlight.
`skylight.cpp` uses the program table and shader loader below on first use. Before any camera draws,
it integrates 24 steps per direction in a shared 128 by 128 linear HDR sky table. Air, haze, ozone,
planet radius and ground colour determine two cached textures, 256 by 128 for transmission and 32 by
32 for repeated scattering (64 directions, 20 steps each). Moving the sun reuses both. This is based
on Sébastien Hillaire, *A Scalable and Production Ready Sky and Atmosphere Rendering Technique* (2020).
The sun and the sky use a common white balance for default air at 40 degrees elevation.

The sky pass adds the disc and its optional halo at screen resolution. Glow travels in the view
constants, so changing it reuses every table and leaves reflections and lighting alone.
A switch between this sky and a picture starts a
fresh automatic exposure measurement in each affected view. Manual exposure still comes from that
view's settings.

The same update projects diffuse SH9 and fills all six cube faces from a 128 by 128 base at each of
six GGX roughness levels. The disc stays out of both because the directional light supplies its energy.
Only forward material draws use the live cube and a copyable view buffer. GPU copies supply the
seven packed SH vectors between the CPU-written ranges of each view. Both paths use the same
material shaders, BRDF lookup, face orientation and SH basis without a readback.

### Which shaders are loaded

There are two lists and no third (design R18, code sweep F395):

- `engine/shaders/CMakeLists.txt` says what the build compiles into the index.
- `shader_asset::built_in_programs()` (the table in `assets/shader_asset.cpp`) says what the renderer
  loads: one `shader_program_desc` per program permutation (name, the entry of each stage it has, the
  pixel and vertex define strings).

No other source names a shader blob. `pipeline_cache.cpp` maps every `graphics_variant` and
`compute_variant` to the identity of a table entry (`key_of`), the blits and the clear to three fixed ones
(`blit` with `ENCODE_SRGB=0`, `blit` with `ENCODE_SRGB=1`, `clear`) and the game UI's pipelines to `ui` (`ui.hlsl`,
see "Game UI"). The tests look them up through `pipeline_cache::program_of` (graphics and compute variants),
`blit_program()` (`ENCODE_SRGB=0`, the blit into an `*_SRGB` or float target; every blit pipeline takes its vertex
stage from it), `encoding_blit_program()` (`ENCODE_SRGB=1`, the pixel stage of the blit into an `RGBA8_UNORM` target,
see "Display encoding") and `clear_program()` (`clear.hlsl`, the back-buffer clear's render pass), and the `ui` and
`imgui` programs by name (`shader_asset::find_built_in`); `imgui/imgui_renderer.cpp` asks for the `imgui` program.
Both go through `shader_program_loader.h`: `resolve_built_in_program` is `shader_asset::find_built_in`
plus `validate` against the shader library, so a program is refused whole, before any of its device
shaders exists, when the table lacks it or the index lacks one of its stages; `create_program_shader`
then loads one stage's blob and creates the device shader. The input layouts take the vertex shader of a
variant that draws with them (`create_vertex_shader`), not a name of their own.

To add a shader permutation: list it in `engine/shaders/CMakeLists.txt`, add or extend its row in the
table, and map a variant to it in `key_of`. `test_shader_asset` fails when the two lists disagree in
either direction (the index may hold nothing but the table's stages and the rhi module's
fullscreen-triangle pair), `test_pipeline_cache` when a variant does not resolve or a table row is used
by nothing. `validate` reads the index only: a blob the index lists but the directory lacks is reported
by `create_program_shader`, also as `SHADER_NOT_FOUND`.

### Where a mesh's tangents come from

Stream 1 always holds a tangent (design R8), so "no tangents" is not a state a packed mesh can be in.
`mesh_asset::from_geometry(geometry, name, missingTangents)` packs the tangents the geometry carries;
when it carries none it builds them, as `tangent_generation` says (design R20, code sweep F391):

- `FROM_UVS` (the default): `detail::generate_tangents`, the uv0 derivatives of the triangles around a
  vertex, Gram-Schmidt against the normal, handedness from the UV winding. A geometry without uv0, and a
  vertex whose UVs give no direction, falls back to the next one.
- `FROM_NORMAL`: `detail::normal_tangents`, `any_perpendicular(normal)` with handedness +1. No UV is read.
  Lighting works, a normal map does not: the tangent does not follow the texture.

Both live in `import/tangent_generator.*`, behind `detail::missing_tangents(..., tangent_generation)`. The
glTF importer picks by `gltf_import_options::generateTangents` (`import_mesh`). A mesh whose primitives all
have a usable `TANGENT` (one per vertex) keeps them; when no primitive has one, `from_geometry` builds them
all. A mixed mesh, with `TANGENT` on some primitives only, is decided per primitive with the option off:
`import_mesh` calls `missing_tangents` itself and fills the primitives without, so the file's tangents of
the others survive. With the option on, the default, the mixed mesh keeps the rule from before F391 (which
decided the off case only): the tangent array is cleared and `from_geometry` generates all of it from the
UVs. One mixed mesh keeps none under either value: one with a primitive that lacks `NORMAL`. The normals
are then generated inside `from_geometry` (one vertex per triangle corner), the importer has no normal to
build the missing tangents from, and the file's tangents would sit on normals that are not used, so the
tangent array is cleared and `from_geometry` builds all of it. No vertex flag, material flag or shader
branch marks a normal-only tangent; with the option off the importer warns instead, once per mesh, naming
the lit materials with a normal texture that a primitive with normal-only tangents draws with
(`normal_tangent_warning`). With the option on, a primitive without `TEXCOORD_0` gets the same tangents
without that warning.

In glTF importer version 5 the original whole mesh keeps its `mesh/<index>` id and its version 4 slots.
The first eight primitives have independent slots, including repeated materials. A later primitive prefers
slot eight if its source material matches, then the first matching slot, falling back to slot eight.
A primitive without a material can match an empty slot.

When a material would be substituted, the model uses numbered parts shared by every instance of the mesh.
Part 1 stays on the node with its first eight slots and all later matching primitives. Remaining materials
take slots in first-use order, eight per part. Each extra part is an identity child of the source node.
Parts and children follow all original meshes and nodes. A re-export keeps `mesh/<index>/part/<n>` ids by
compact mesh index and one-based part number. Above 32 parts the model keeps the whole mesh and warns
once about the first substitution. Tangent diagnostics follow the materials the model actually draws.

The import option `collision` also cooks each whole mesh, never a part, into a `collision/<index>` sub-asset. The module
doesn't know physics: the engine hands `register_asset_types` a `gltf_collision_cooker` in a build with physics, and
without one an import that asks for collision fails. The generated prefab turns the option into colliders
(`docs/design/02_renderer.md` 4.2, Model collision).

Missing, unsupported, or damaged glTF pictures leave the affected material slots empty. There is one
warning per failed texture. The packed results keep the source indices in `textureSubPaths`, so a
surviving texture keeps its ID and reimporting after a repair restores the old reference. Other read
errors fail the import and leave the last good blobs in place.

The glTF importer refuses non-finite material factors, light and camera values and node transforms
(`PARSE_FAILURE` naming the field). Before it unpacks an accessor, it caps a mesh at the mesh asset's 2^28
vertices and 2^30 indices, and caps a view-less sparse POSITION at 2^20 vertices its sparse elements leave unset.
It refuses sparse index accessors (`UNSUPPORTED`) and imports a repeated scene root once. material_asset and
model_asset write a non-finite scalar as null instead of trapping; their parse_json refuses null, strings, values
past the f32 range and non-finite vectors or transforms.

The Mesh Renderer's linear RGBA colour travels from the reflected field through extraction to the last
16 bytes of each 112-byte instance. It defaults to white. The forward, depth, and shadow shaders multiply
the vertex colour by it before applying the material. Objects sharing a mesh and material still batch
together when their colours differ.

## The frame

A host that needs to show its first picture can read `render_stats::presented` after the render.
It means the swapchain accepted this frame, even with VSync off. It stays false on a skipped acquire,
a refused present, or a render without a swapchain.

`renderer::render(scene)` (render thread) does, in order:

0. Before the acquire: the scene's settings groups (`postProcess`, `shadows`, `ssao`, `antiAliasing`) are clamped
   into their ranges on the renderer's copy, so a frame the acquire then skips has still counted `settingsClamped`
   and logged its WARNs; then the anti-aliasing in effect (the `set_anti_aliasing` override, else the scene's group)
   is settled: the MSAA sample count is lowered to the largest the device supports and the renderer has not refused,
   and the pipelines of a count not built yet are created. Nothing of the frame is recorded yet, so a refused count
   never leaves a half-recorded frame, and a scene that changes the group renders the new count from its own frame on.
1. `begin_frame`: acquire the back buffer (when a swapchain exists), open the frame command list,
   clear the back buffer when `set_back_buffer_clear` gave a colour (before every view and the ImGui
   pass; marker `clear_back_buffer`, code sweep F374), flush the queued asset uploads under the 64 MB
   budget, collect the graveyard. The clear is `clearTextureFloat` where the swapchain's back buffers can be
   transfer destinations (`rhi::swapchain::back_buffer_transfer_destination`) and otherwise a render pass:
   `pipeline_cache::clear`'s fullscreen triangle (`clear.hlsl`, layout `clear`: 16 bytes of push constants)
   writes the same value, one more draw call. `renderer::create` builds that pipeline and its binding set for
   every swapchain, because the capability is read each frame and a Vulkan resize may change it. The colour
   was converted to the swapchain's encoding once, by `set_back_buffer_clear` (`display_clear_value`), so the
   frame only records it; `render_stats::backBufferCleared` reports it.
2. `prepare` builds sprites and debug lines once. For ties on space, layer and order, sprites use the low
   31 bits of the folded texture UUID hash. Equal keys keep input order and runs split on the actual GPU
   texture. The batcher keeps `SCREEN` sprites first at `MAX_SPRITES_PER_FRAME` and drops the last `WORLD`
   sprites in sort order. The renderer allocates the local-light shadow atlas across the scene. Importance
   comes from view 0 and casters use `atlasLayerMask`, the union of view masks without `SKIP_SHADOWS`.
   `ribbon_batch.cpp` expands Line and Trail paths into unlit strips per camera. The world sprite pass draws them after
   blended meshes, after sprites of the same layer and order, and before particles. Strips use separate ranges
   in the same buffers, leaving the sprite budget and the selection mask's original quad indices intact.
   For each view, the renderer culls on jobs and builds draw lists. Opaque and masked items sort by material and
   mesh. Blended items sort far to near, whatever the camera's Far is. At equal layer and depth the low 24 bits of the
   entity index break ties, so parts of one entity keep mesh order. A perspective view with world sprites beyond its Far
   appends the indices of the others to the frame's, so each run stays one draw; the sprites' vertices and indices are
   uploaded once, after the last view. The renderer sorts lights with directional lights
   first, builds cascades for the first shadowing sun in the view's mask and fills the view constants.
3. `render_view_graph`: one render graph per view, passes added only when they have work:
   `shadow_cascade_0..3`, `shadow_atlas`, `depth_prepass`, `light_cull`, `ssao_gtao`, `ssao_blur_h/v`,
   `forward_opaque`, `skybox`, `forward_blend`, `world_sprites`, `debug_draw`, `exposure_histogram`,
   `exposure_adapt`, `bloom_down_0..5`, `bloom_up_4..0`, `tonemap`, `screen_sprites`, `blit` (only
   when the target is not `RGBA8_SRGB`; the `ENCODE_SRGB=1` permutation for `RGBA8_UNORM`, see "Display
   encoding") and `ui_pass` (only in a view that was given UI lists, see "Game UI"; a UI-only view's graph,
   `render_ui_only_view`, holds it alone). The graph validates
   (read before write asserts in Debug, logs an ERROR and skips the pass), culls backwards, computes
   lifetimes and takes its transients from the pool (no aliasing, NVRHI automatic barriers). The pool key
   includes the optimized clear colour. The ambient-occlusion debug view clears HDR to white, so it uses
   different textures from a view that clears to black. The shadow passes bind 1x1 stand-ins in place
   of the shadow maps they render into (`pass_shared::shadow_view_set`), since a subresource cannot be
   the depth target and a bound shader resource at once. `world_sprites` and `debug_draw` write `hdr`
   before exposure, bloom and the tonemapper; 2D views that want authored colours set
   `NO_POST_PROCESS` (the camera's `postProcess = false`).
4. ImGui into the swapchain (editor builds).
5. `end_frame`: close, execute, present, evict idle transients and binding sets, fill `render_stats`.

A window resize goes through `renderer::resize_swapchain(size)`, never through `swapchain::resize` alone: the
framebuffer cache holds a framebuffer over every back buffer a view or the ImGui pass has drawn into, and a
swapchain cannot recreate buffers that are still referenced (D3D12 refuses, and so does the null backend, so the
order is tested headless). The call waits for the GPU, clears the framebuffer and binding-set caches, collects
what the last command list held and only then resizes (code sweep F044). A frame whose acquire or present the
swapchain refused as OUT_OF_DATE sets `render_stats::swapchainOutOfDate`; the engine's frame loop answers it with a
resize to the window's framebuffer size in its next frame (code sweep L-port-1).

`render()` bounds the frames in flight to `MAX_FRAMES_IN_FLIGHT` (4) with or without a swapchain (code sweep A6-2):
`renderer_state::frameEvents` holds one event query per slot, set after each submitted frame, and
`frameSubmissions` the id `executeCommandLists` returned for it. Before it records, a frame waits for its slot's
frame (the one submitted four frames earlier) through `rhi::device::wait_for_submission`: D3D12 and the null device
wait on the event query, Vulkan on the graphics queue's timeline semaphore, because NVRHI's Vulkan event-query wait
throws `vk::DeviceLostError` when the GPU is lost during it. A loss seen there makes `render()` return
`DEVICE_LOST`. A headless renderer has no swapchain to hold the CPU back, and without the wait a slower GPU fell
behind the volatile view-constant versions (Vulkan dropped the write) and the timer ring. A frame skipped at the
acquire submits nothing: it neither waits nor takes a slot, and the timer ring's `begin_frame` runs after the wait,
so it moves only with the submitted frames.

### Scene selection

Only a view with an outline request can add `selection_mask` and `selection_edge`. On the first request
`pipeline_cache::ensure_selection` builds three pipelines before the frame opens. With no matching visible
instances or sprite quads the graph omits the mask. The view borrows the main draw list's transforms,
material bindings and sorted sprite vertices. Contiguous selected mesh instances keep a single draw call
across group boundaries. Their group number occupies the spare component of `gpu::instance::normal2`.

One independent reverse-Z depth attachment selects the nearest mesh group per sample, from either side.
Sprites test against that depth and keep their normal paint order. The R32 mask stores the group number,
negative where all nine scene depths around the sample are nearer than the selected surface. The comparison
projects the plane to each pixel and caps the allowance for a slope. The edge shader compares absolute group
numbers after scene AA and before the blit. This leaves a seam between touching groups and dims a hidden
edge without outlining the occluder itself. The projected bounds limit rasterisation and compositing.
The mask takes four samples per pixel through 3840 × 2160 when the device can double each dimension.
Larger views take one. Both scratch targets and the mask binding use the short eviction window during resizing.

A selected Post Process Volume can request the edge pass alone. Before drawing the contours it
composites each volume within its screen bounds. The same pipeline reads resolved opaque depth at t0
and five float4s per volume at t2. The tint tracks the rise and fall of the volume's weight along the
visible ray. A camera inside sees the normal picture. The shape and its local offset share the signed
scale and rotation of the extracted pose, including when an unevenly scaled parent introduces shear.

### Steady-state frames allocate nothing

`08_testing.md` 7.1 gates `renderer.extract_10k` and `renderer.null_frame_10k` at zero allocations after
warm-up, and `tests/renderer/test_renderer_null_frame.cpp` asserts the same for frames 3..10 of a 10k
scene (sun, 63 local lights with four shadow casters, environment, every post-process pass) both with
and without a job system, and for extraction plus culling alone. Everything a frame touches is
therefore owned by the renderer and reset in place:

- `renderer_state::views` is a pool of `frame_view_state` objects (`next_view_state()` resets one,
  `prepared_views()` is this frame's prefix); the draw regions of the main view, the cascades and the
  atlas tile lists (`push_atlas_tile()` / `atlas_tiles()`) keep their capacity.
- `cull_instances` takes a `cull_scratch` (one per renderer, `renderer_state::cullScratch`): the
  job-parallel path writes each chunk's indices into its own slice of a buffer sized once for the
  instance count, no per-call chunk lists. The overload without a scratch still exists for callers off
  the hot path; it decides the path first and builds its scratch only when it runs on jobs, so a serial
  cull through it touches nothing but the output (an empty `std::vector` is a heap block under the MSVC
  Debug runtime).
- `render_graph::reset()` keeps the pass entries (their read / write / target vectors keep capacity)
  and `compile` works in member scratch; `pass_shared::binding_desc()` hands every pass the one
  `nvrhi::BindingSetDesc` (NVRHI's holds a `std::vector`) to fill before it looks the set up in the cache.
- `shadow_atlas_allocator` keeps its all-or-nothing node backup and tile histories as members.
  An unchanged request keeps its tiles unless a higher priority light cannot fit even at 256.
  In that case the allocator withdraws the least important reservations first, only if that can fit
  every face. A reduced shadow grows after two consecutive frames with enough space left over.
- `timer_ring` holds `MAX_FRAMES_IN_FLIGHT` (4) slots: the queries of frame N are read when submitted frame
  N + 4 begins, right after that frame waited for frame N, so reading them never waits for the GPU and a query
  is ready when it is read (a shorter ring would read a frame still in flight and lose its views' times). A
  query found not ready all the same is reset before its slot begins it again, since NVRHI's Vulkan backend
  asserts that a started query is not begun (code sweep A6-1). It creates a query for all four slots at once
  the first time a frame needs one more than any frame before it (never per slot on its first use, which would
  allocate in frames 1..4), so a steady pass count creates nothing after its first frame and an idle ring holds
  no query: NVRHI's default timer-query budget is 256 per device and every renderer on the device shares it (at
  most `MAX_QUERIES_PER_FRAME` x 4 = 48 x 4 = 192 per ring). One WARN names the query the device refused; the
  passes beyond it go untimed. `query_count()` exposes the total for tests. Each query records the target
  of the view whose pass it timed (`set_target`), and a pass that went untimed (past
  `MAX_QUERIES_PER_FRAME`, a query the device refused, one not ready when its frame came round) records
  its target as incomplete. `timer_ring::resolve_views` is the one call the renderer resolves the views'
  GPU times through: it runs the pure `resolve_view_gpu` over the resolved timings, `incomplete()` and
  `is_every_incomplete_named()`, so a view's time is the sum of its own target's passes and a view loses
  its GPU time only to a pass of its own that went untimed, never to another view's; only when more
  targets went untimed than the ring can name does every view count as incomplete. A view's time is
  therefore never a partial sum.
- Lights and shadow casters are ordered with `std::sort` and the scene index as the tie-break, which
  is the stable order without the temporary buffer `std::stable_sort` allocates (libstdc++ always
  allocates one). `light_importance` maps a NaN result (NaN intensity, range or position in user data)
  to 0 so the comparators keep their strict weak ordering.

The null device the gates measure through is allocation-free in steady state as well (`rhi` README,
"Null device"); the renderer gate therefore counts device-side allocations and does not exclude them.

Conventions: reverse-Z everywhere (near = 1, far = 0, `GreaterOrEqual`; a perspective view is drawn without a far
plane, so its depth is near / view depth and Far is the distance culling uses), classic NVRHI binding sets
with `registerSpaceIsDescriptorSet`, a volatile constant buffer at `b0` and 16 bytes of push constants
at `b1` in space 0 (32 for `imgui.hlsl`: `gpu::imgui_constants`, the display rectangle and a flags word, and 32
for `ui.hlsl`: `gpu::ui_constants`, which shares the `imgui` binding layout; both compared with the shaders by
`test_gpu_types.cpp`), the material set in space 1, matrices uploaded verbatim
from glm and consumed with `mul(vector, matrix)`.

Both light cullers form their tile sides from the projection's X and Y scales and the expression
for clip W. This gives parallel planes in an orthographic view and planes through the eye in a
perspective view, even with no finite far plane. GTAO uses parallel sight lines and a constant
projected radius for an orthographic camera.

### Matrix layout and the SPIR-V build

Every shader reads a matrix in a constant or structured buffer row by row, on D3D12 and Vulkan alike: HLSL row i
is the i-th four floats of the memory, so a column-major glm matrix arrives transposed and `mul(vector, matrix)`
equals glm's `matrix * vector`. `shared/common.hlsli` states it with `#pragma pack_matrix(row_major)` (under
`CONJURE_D3D12` or `CONJURE_VULKAN`; the native reference tests define neither and hold no matrix). dxc also gets
`-Zpr`, so DXIL is unchanged; glslang has no such switch and read every buffer matrix transposed before the
pragma, which threw every perspective vertex out of the clip volume on Vulkan. The pragma must come before the
first matrix declaration, which is why every shader reaches its matrices through `common.hlsli` (through
`gpu_types.hlsli` for most). A new shader that declares a matrix before that include reads it transposed on
Vulkan only.

These rules keep the SPIR-V valid with both compilers. The glslang build runs without its optimizer
(`cmake/ConjureShaders.cmake`).

- `CONJURE_PUSH_CONSTANTS(name, slot) { ... };` declares a push-constant block: a `cbuffer` in register `slot` of
  space 0 on D3D12, `[[vk::push_constant]] cbuffer` with no register on Vulkan, where a bound push-constant
  block is invalid SPIR-V.
- A shared header takes no texture or sampler parameter; glslang would store it into a local variable that
  Vulkan refuses. `shadows.hlsli` reads the shadow maps through four hooks `forward_pbr.hlsl` defines
  (`shadow_cascade_compare`, `shadow_cascade_depth`, `shadow_atlas_compare`, `shadow_atlas_depth`), and the
  glslang build alone (`CONJURE_GLSLANG`) reads the stored depths through a second declaration of each map's
  binding, whose slots `mesh_pass.hlsli` names.
- Match each view with `CONJURE_IMAGE_FORMAT_R16F`, `CONJURE_IMAGE_FORMAT_R8` or `CONJURE_IMAGE_FORMAT_RGBA16F`.
  `shared/common.hlsli` selects glslang's `spv::` attribute, DXC's `vk::` attribute or nothing for DXIL.
  GTAO writes two `r16f` images.
  `ssao_blur_h.cs_horizontal` writes unclamped visibility to `r16f`, then `ssao_blur_v.cs_vertical` writes the
  final term to `r8`. Both entries use the filter in `shared/ssao_blur.hlsli` and the same binding layout.
  Both bloom passes and the MSAA HDR resolve use `rgba16f`. No pass needs formatless storage writes.

`test_shader_asset.cpp` scans the built SPIR-V for matrix layouts, push-constant bindings, stores of opaque
resources and the format at all seven storage image bindings across the index. The Vulkan `[gpu]` cases in
`test_renderer_gpu.cpp` exercise lighting, shadows, AO, bloom and HDR resolve on the software adapter under
the validation layer.
These cases and their validation-layer helper compile only with the Vulkan backend (`#if CONJURE_RHI_VULKAN`).

### Display encoding

`display_encoding.h` (code sweep F374 and F400 option B; 02_renderer.md 3.1 and 3.11) holds the
decisions as pure functions. A colour target stores linear values (float formats), linear values the
hardware encodes on write (`*_SRGB`) or display values the hardware leaves alone (`RGBA8_UNORM`: the
editor's and the runtime's swapchain, which the engine's `rhi_subsystem::swapchain_format` picks so
display-referred UI colours, ImGui's and the game UI's, blend in sRGB space). `shader_encodes_srgb` names the
last kind:

- `pipeline_cache::blit` builds the blit into it from `blit.hlsl` `ENCODE_SRGB=1` (every other format from
  `ENCODE_SRGB=0`); the tonemapper (or `fxaa` after it) writes such a target only through the `RGBA8_SRGB` LDR
  transient and the blit (`ldrIsTarget` holds for `RGBA8_SRGB` only), so a UNORM back buffer or render target never
  holds linear values and `read_back` of an `RGBA8_UNORM` target returns the bytes an `RGBA8_SRGB` one of the same view
  does. `render_view::background` is an 8-bit display colour that the tonemap pass adds linearised, so it reads back as
  the same bytes from both (render_scene.h).
- `imgui_renderer` records per texture, when it builds the binding set, whether the resolved texture
  samples as linear values (`texture_samples_linear`: an `*_SRGB` format, which the sampler decodes, or a
  float format, which stores linear values) and sets `CONJURE_IMGUI_FLAG_ENCODE_SRGB` for its draws when the
  target stores display values (`imgui_encodes_texture`): `imgui.hlsl` encodes the texel before multiplying
  by the vertex colour. An `RGBA8_UNORM` texture (the font atlas, an `RGBA8_UNORM` render target) holds
  display values and passes through; that also means a sprite must not sample an `RGBA8_UNORM` render
  target as colour (it would be encoded twice), which `render_target_desc::colourFormat` documents. Vertex
  colours are never converted, and on an `*_SRGB` target nothing is (the hardware encodes).
  `imgui_render_stats::srgbEncodedDraws` counts the encoded draws. The resolver also gives the texture's filter, and the
  binding set takes the point or the linear sampler by it, so a `POINT` texture (pixel art) shows sharp in the editor;
  the font atlas and the render targets are linear. `imgui_render_stats::pointSampledDraws` counts the point draws.
- `display_clear_value` turns `set_back_buffer_clear`'s display-referred colour into the swapchain's
  encoding (as given for `RGBA8_UNORM`, linear otherwise; alpha never converted, channels clamped to
  [0, 1], NaN read as 0) once, when the colour is set; the frame only records the clear.

`shared/colour.hlsli` has `srgb_to_linear` / `linear_to_srgb` for those shaders;
`test_display_encoding.cpp` compiles the file through `hlsl_shim.h` and compares both with the CPU
reference in `import/mip_generator`; on WARP, `test_renderer_gpu.cpp` reads an `RGBA8_UNORM` target back
against an `RGBA8_SRGB` one and `test_imgui_renderer.cpp` reads ImGui's colours and sRGB images back from
a UNORM target. The ImGui backend declares itself in its context with `attach_to_current_context()`:
`create()` for a context current then, `engine::imgui_layer::on_attach` for the context it creates after
the renderer, and `render()` for a context that has no renderer backend yet; the destructor withdraws the
declaration from a context that outlives it.

### Game UI

The renderer's side of the game UI (docs/design/19_ui_system.md 13.2-13.4, 13.8). Extraction fills
`render_scene::uiLists` through `add_ui_list` (the lists are kept from frame to frame, `clear` empties each in place);
each `ui_draw_list` names a target (invalid: the swapchain), an optional viewport bounding its scissors, pixel-space
vertices with straight-alpha display-referred RGBA8 colours, indices and commands (clip, texture, index range,
material, SDF edge gain). A list marked `gamePicture` is the game's own UI on the picture the player sees (the GAME
context's extraction sets it): when no camera view of the frame renders into its target, `prepare_ui_only_views` gives
the target one UI-only view (`frame_view_state::uiOnly`, the view's `target` set and `view` null) in a free view slot.
`render_ui_only_view` clears the target to opaque black (`record_colour_clear`, the back-buffer clear's two paths;
`UI_ONLY_VIEW_CLEAR`, which is also every render target's optimized clear value, so D3D12's debug layer does not warn
about the clear, message 820) and runs a graph of `ui_pass` alone, with no 3D, tonemap or blit, so screen UI needs no
camera (19 13.18). A game-picture list with no command still takes the view and clears the picture; a frame without one
adds no view. The view counts in `render_stats::uiOnlyViews` and in the target's `frames_rendered`, not in
`viewsRendered` or `views`. An unknown target, the swapchain of a headless renderer or a full view-slot table gets no
view, and the lists are refused below. `prepare_ui_lists` (renderer.cpp, after the views are prepared) gives each list
to the last prepared view that renders into its target and refuses, counts (`render_stats::uiListsRefused`) and warns
once (R19) about a list whose target is not display-referred (`ui_target_is_display_referred`: `RGBA8_UNORM` or
`BGRA8_UNORM`; the WARN names `renderer_error::UI_TARGET_NOT_DISPLAY_REFERRED`), whose target no view renders into, or
that would take the view past 2^32 UI vertices or indices; a list with no command or no index is skipped. `ui_pass` then
joins only that view's graph, after the blit (it is counted in `MAX_PASSES_PER_VIEW`), once the renderer has its
pipeline and has grown its buffers (`ui_pass::reserve`); when the device refuses either, the view's lists are refused,
counted and warned about the same way. The pass writes each list's vertices and indices once into its own buffers, and
per command sets the graphics state once with the scissor `ui_command_scissor` gives (the clip clamped to the list's
bounds in floating point, minimum truncated, maximum rounded up: the rule of the ImGui backend and of the goldens' CPU
rasteriser), pushes `gpu::ui_constants` (target size, material, `UI_FLAG_ENCODE_SRGB` for an `IMAGE` whose texture
samples linear, edge gain) and draws. A command with an index range past its list, an index past the list's vertices, an
unknown material or an SDF edge gain that is negative, not finite or `UI_MAX_EDGE_GAIN` or more is refused and counted
(`uiCommandsRefused`), as `soft_raster` refuses it, so both draw the rest of the list. An `SDF_TEXT` or `COVERAGE_TEXT`
command whose page is not ready (its texture resolves to the white fallback) draws nothing until it is. Both text
materials sample their page bilinearly with clamped edges, whatever the page's entry says, the sampling `soft_raster`
reproduces: `COVERAGE_TEXT` through `pass_shared::linearClampSampler`, `SDF_TEXT` through the cache's sampler, whose
anisotropy keeps lavapipe from rounding a distance to 8 bits (#266). A `COVERAGE_TEXT` command with `nearest` set (a
pixel font at a whole-number ratio to its baked size) samples through `pass_shared::pointClampSampler` instead.
`ui.hlsl` outputs premultiplied colour for the `ONE, ONE_MINUS_SRC_ALPHA` blend of `pipeline_cache::ui` (one pipeline
per display-referred format, built with the blit at `create` and `create_render_target`); `SDF_TEXT` multiplies the
vertex alpha by `ui_sdf_coverage` of `shared/ui_coverage.hlsli` and `COVERAGE_TEXT` (DYNAMIC text) by `ui_r8_coverage`,
the page's coverage sample; `test_ui_coverage_reference.cpp` compiles the file through `hlsl_shim.h` and holds both to
`tests/support/engine`'s `soft_raster` within one step. Glyph pages are R8 textures `renderer::upload_glyph_page`
uploads whole (`gpu_resource_cache::enqueue_glyph_page`, a texture entry sampled bilinearly with clamped edges). A
page's state is tracked rather than permanent, so a page uploaded again at the same size is written into its texture
(the ImGui atlas precedent: no new texture, no rebinding); a new size replaces the texture. Glyph pages can pass
the upload budget to draw text in the same frame. Their bytes still count, and they wait for any earlier deferred
write to the same texture.

A view submitted with `view_flags::GAME_UI` before SYNC asks for another display of the game's HUD.
The engine reads `submitted_views()` to lay it out for that target. The resulting list draws over the
camera without requesting a UI-only view or changing the player's picture.
For a live camera feed, set `render_view::poseCamera` to the camera's packed entity handle before submitting
the view. The engine fills in the pose at extraction. A standalone renderer uses the supplied pose.

### The tonemap pass and the view's background

`tonemap.hlsl` decides the alpha of every view's final image (`fxaa.hlsl`, when the view filters, returns it unchanged),
opaque by default: alpha 1 on every pixel of the view's viewport, so a screenshot and `read_back` of a target the views
cover hold what the window shows. The HDR alpha (0 where nothing drew, the blended coverage elsewhere, 1 under a solid
surface or the sky) is the coverage by which `render_view::background` (linear, in the view constants'
`exposureParams2.yzw`) shows through, added after exposure, bloom and the tonemap curve, so the background is never
exposed, bloomed or tonemapped. The one exception is `view_flags::KEEP_COVERAGE_ALPHA`
(`CONJURE_VIEW_FLAG_KEEP_COVERAGE_ALPHA`, render_scene.h): the image keeps the saturated coverage as its alpha and no
background is added, so it is transparent where nothing drew. The editor's Scene panel sets it to show its picture over
a themed backdrop and grid of its own; every other view, the editor's `view.screenshot` views included, stays opaque.
The `[gpu]` case `render_view - KEEP_COVERAGE_ALPHA leaves the image transparent where nothing drew, ...` in
`test_renderer_gpu.cpp` pins it.

## Threading

`create`, `render`, `render_frame`, `begin_extract` / `end_extract`, `find_*`, render targets and
`read_back` belong to the render thread (the main thread in v1). `upload_*` and `release_*` may be
called from any thread: the payload is copied at enqueue time, the slot is reserved under a mutex and
the id resolves to the fallback until the upload flushes at the start of a later frame. Culling and
draw list building run on `job_system::parallel_for` when a job system is given; the render thread
helps with queued jobs while it waits, so a job may call `upload_*` / `release_*` in the middle of
`render()`. `gpu_resource_cache` therefore never hands its mutex to the frame: `resolve_*` lock per
call, the mirrors live in heap entries whose addresses survive table growth, and an entry released
during a frame is retired (its GPU handles get an extra graveyard reference) and freed at the next
`collect()`, so every reference the frame resolved stays valid until the frame is submitted. A release
never reads the renderer's frame counter, which `render()` increments on the render thread: the cache buries the
GPU objects at the frame of its own last `flush_uploads`, read under its mutex, so a release after frame N's flush
and one before frame N + 1's both bury at N, the last frame that can have recorded the mirror (code sweep F373).
`frame_count()` is render thread only. No
NVRHI object is created outside `flush_uploads`: releasing a texture only marks the materials that
used it, and the next flush rebinds them on the render thread. `resize_render_target` (render thread,
after `wait_idle`) keeps the target's colour id: `replace_external_texture` points the id's entry at
the new texture and the replacement target's own id is unregistered, so an ImGui handle or a sprite
holding the id follows the resize.

## Deviations from the design

- The wave 3 integration recorded these in `docs/design/09_cross_area_resolutions.md` section 3 and
  `02_renderer.md` was corrected where only a name differed (`alpha_mode::SOLID`, the `ray_from_viewport`
  aspect ratio, the draw key layout); the rest stays here as the behavioural record.
- `draw_list_builder` packs the first opaque key as `[variant:7][winding:1][material:22][mesh:22][submesh:4][depth:8]`.
  A negative world determinant reverses one-sided winding. Opaque and masked instances split by winding.
  Blended meshes keep their depth order. Two-sided meshes still batch together. The instance flag reverses
  the tangent sign and corrects two-sided face normals in the depth and colour passes.
  Before the first frame containing a mirrored mesh, the cache builds two reversed shadow pipelines and
  five depth and colour pipelines at the frame's sample count. Only the latter five depend on that count.
  When an opaque or masked part has index 16 or above, a second stable sort uses those final twelve bits
  for the high twelve of the submesh index. The first sort orders the low four and the depth bucket
  within each group. The two sorts share scratch space and support all 65,536 parts of a mesh.
- PCSS estimates its penumbra in world units: the cascades use the sun's angular radius times the
  blocker distance inside the orthographic light volume; the atlas tiles linearise the reverse-Z
  depths from `LOCAL_SHADOW_NEAR_PLANE` and the light's range and apply the design's
  `(dReceiver - dBlocker) * sourceRadius / dBlocker`. Search and filter radii are clamped to 8 texels.
- The shadow raster bias is `-2` / `-2.0` (the design's magnitudes, negated for reverse-Z: a positive
  bias would move stored occluders toward the light).
- A point light stores its inner range and Smooth exponent in the otherwise unused direction slot.
  Zero exponent means Natural. At zero inner range this uses the original punctual attenuation.
  Both modes cut off at the outer range even when the two radii coincide.
- `light::entityId` (not in the design's struct, never reflected) gives a local light a stable shadow
  atlas tile across frames; without it the tile identity is a hash of the light's attributes.
- The AO upsample is a 4-tap bilateral filter over the half-resolution AO and a half-resolution view
  depth the GTAO pass writes (`ao_depth_half`, bound at `t9` of the mesh view set).
- The GTAO output (`ao_half`) and the horizontal blur (`ao_blurred_h`) are `R16_FLOAT` and hold the unclamped
  visibility; only the vertical blur clamps the mean, applies `pow(ao, intensity)` and writes the `R8_UNORM`
  term (R10 first named `R8_UNORM` as the output). A tilted unoccluded surface exceeds 1 in some rotations of the
  pattern, so clamping before the blur's mean greyed it. The estimator itself (`shared/gtao.hlsli`: horizons on
  their own sides, a unit slice axis, each slice weighted by how far it turns around V per radian of screen angle,
  samples at depth texel centres, faded samples falling toward the slice's tangent plane) and the blur's sliding
  window and predicted-depth weights are recorded in `02_renderer.md` 3.7. The 4x4 rotation pattern is fixed: it
  is not rotated from frame to frame, since v1 has no temporal filter to average such a cycle and it only made an
  unchanged scene shimmer (#260, R23).
- A local light's shadow is read through `shared/shadow_lookup.hlsli`: a point light's face is picked from the
  normal-offset point, PCF and PCSS taps that leave a face read the neighbouring face, blocker depths from a
  neighbour are converted to the centre face, and atlas reads are inset half a texel (`02_renderer.md` 3.4). The
  face matrices live in `shadows/local_light_projection.*`, shared by `renderer.cpp` and
  `test_shadow_lookup_reference.cpp`. A point light's PCSS search and filter compare taps that fall behind
  the receiver with the depth of its plane along each tap's ray. This keeps a sloping floor from shadowing
  itself. The penumbra estimate still uses the stored blocker depths and the original face conversion.
- Radiance `.hdr` files are decoded by the engine's own reader, not stb_image (see "Image decoding and JPEG XL";
  `02_renderer.md` 3.13).
- A view smaller than its target renders into textures of its own size, from pixel (0, 0); the pass that writes the
  target places the result (`pass_shared::placed_viewport_state`). So shaders address `gView.viewportSize`, never the
  target, and such a view shows exactly what it shows alone in a target of its size (code sweep F047). Its depth is
  its own too: the target's depth then reads 0, as where nothing was drawn (`render_target.h`).
- The rectangle the exposure histogram meters (the whole view) travels in the draw push constants. Pixels nothing drew
  into (HDR alpha 0) do not count, and with none drawn into the last exposure holds.
- `effective_view_settings` blends `render_scene::regions` (Post Process Volumes) at `render_view::cameraPosition`, low
  priority first, before the view's own group overrides. Numbers follow `region_weight`. Modes, looks, and switches change
  at a weight of 0.5.
- The first region switches automatic exposure from a buffer per view position to one per camera and target
  (`exposure::histories`). There are `MAX_VIEWS` (8) buffers, and the least recently used absent pair makes room for a new
  one. A pair that leaves manual exposure starts at its compensated manual EV100. The buffer is seeded before the MSAA
  resolve, which reads the exposure ahead of the meter. `gpu::exposure_state::valid` marks a real sample, because an EV100
  of 0 is one. Destroying the target or calling `forget_camera_exposure` drops the history. Once none is left, the buffer
  per view position returns.

## Image decoding and JPEG XL

The texture importer describes its four settings in display order. For Properties it reads the cooked
`.ctex` header and the size record before each mip, skipping the name and pixels. Memory counts all levels.
Thumbnails share the header reader and stop at the level they need.

`import/image_loader.cpp` holds the only two source-image decoders (`detail::decode_rgba8`, `detail::decode_hdr_rgb`);
`texture_asset::decode`, the texture importer, glTF images and `equirect_image::decode_hdr` share them. They route by
signature: JPEG XL (`is_jpeg_xl`) to `import/jpeg_xl_decoder.cpp`, a Radiance file (`is_radiance`: a first line
`#?RADIANCE` or `#?RGBE`, stb_image's own test) to `decode_radiance` in the same file, the rest to stb_image.

The engine reads Radiance files itself because GCC 15 at `-O2` and above miscompiles stb_image's flat-scanline loop
(jump threading leaves it after the first row): an uncompressed `.hdr` decoded to one row followed by uninitialised
memory, and two bakes of the same file differed. `decode_radiance` takes the header and scanline formats stb_image
takes and converts with the same exponent rule, so a file stb_image read correctly decodes to the same floats; it
decides run-length or flat per scanline as Radiance does (stb_image keeps reading flat once the first scanline is);
it checks `texture_asset::MAX_DIMENSION` and a data-size floor (`smallest_scanline` per row) before allocating; and
it refuses truncated or corrupt scanlines with `DECODE_FAILED` instead of reading past the end. `decode_rgba8`
reduces its floats as stb_image reduces HDR (`reduce_radiance`: gamma 1/2.2, rounded half up, opaque). stb_image's
Radiance reader is disabled with `STBI_NO_HDR` in `third_party/src/stb_impl.c`. Both decoders handle Radiance
before calling stb_image and `core::image::load_png` requires a PNG signature. Keep `stbi_loadf_from_memory` for
converting ordinary images to floats. `test_environment_asset.cpp` covers flat files at every width, a file
cooked twice and after a JPEG XL decode, mixed scanlines, header variants, malformed and oversized headers,
truncated data and the 8-bit reduction.

Only the three `import/jpeg_xl_*.cpp` files include libjxl:

| File | Holds |
| --- | --- |
| `jpeg_xl_codec.h` | the private API: `decode_jpeg_xl_rgba8`, `decode_jpeg_xl_rgb_float`, `jpeg_xl_encode_desc` and `encode_jpeg_xl` (every layout, for tools and the tests' fixtures) |
| `jpeg_xl_decoder.cpp` | the decoder: the limits read from the headers (size, extra channels, every layer in a header-only pass), the memory budget, the colour plan, the 16-bit reduction callback, frame skipping, the engine's float steps (CMS conversions, unpremultiplying, the PQ and HLG scale), `is_jpeg_xl` |
| `jpeg_xl_encoder.cpp` | the encoder and the public RGBA8 `encode_jpeg_xl` |
| `jpeg_xl_hooks.*` | the `JxlMemoryManager` over `core::memory` with its per-decode `jpeg_xl_memory_budget`, and the `JxlParallelRunner` over `core::jobs` |

Rules the decoder keeps (`docs/design/02_renderer.md` 3.13): an `SRGB` texture is converted to sRGB through
skcms, a `LINEAR` one keeps the file's own encoding; PQ and HLG come out with 1.0 at 203 nits (BT.2408's reference
white), an `SRGB` texture of one clipped at 1; colour and alpha deeper than 8 bits keep their high byte (stb's
reduction of a 16-bit PNG), 8-bit colour beside them is rounded; orientation applied, premultiplied alpha divided
out in the stored encoding before any conversion (by libjxl, into integers, when no conversion follows), the first
animation frame kept with a WARN; the image size, the extra channels (at most 16) and every layer's size checked
from the headers before any frame is decoded, and libjxl's memory held to a budget derived from the image size and
16 threads whatever the worker count, on at most 16 threads (`docs/handbook/libjxl.md` 9.3). libjxl cannot render a lossy (XYB) image into an ICC profile (a
debug build stops on `stage_from_linear.cc` "Invalid target encoding"), so for a `LINEAR` texture such a file is
decoded to linear sRGB floats and converted to its ICC profile through `JxlCmsInterface` row by row.
`equirect_image::decode_hdr` and `sample` read NaN and negative samples as 0 and anything above
`MAX_ENVIRONMENT_RADIANCE` (the largest float / 2^16) as that bound, so the bake's float sums stay finite while a sun
brighter than a half holds is integrated unclipped; only `pack_cubemap` clamps to 65504.
The texture and environment importers pass the job system `register_asset_types` received; glTF images decode
on the calling thread. Texture importer 3 and glTF importer 6 rebuild the mips of sRGB pictures with
transparency. Each level weights linear colour by alpha, covers odd edges by area and stores straight
colour again. Fully clear regions keep their area average. Opaque colour and linear data keep the
original two-by-two filter byte for byte. `ENVIRONMENT_IMPORTER_VERSION` is 4: 3 since the
bake reads samples that way, 4 since the engine reads Radiance files with its own reader instead of stb.

`texture_asset::read_picture` and `read_tile` let a picture tab request a cooked texture's
metadata and visible regions separately. Each tile covers up to 256 × 256 pixels of one
level. ImGui can register the same texture with point sampling for a magnified view.

`environment_asset::read_preview` reads one +Z face of the cooked sky for a thumbnail, without the rest of the file: the
smallest mip at least as wide as asked, tone-mapped to sRGB; it refuses a face wider than 512 pixels.

## Failure model

`renderer::create` fails at start-up with `renderer_error::SHADER_NOT_FOUND` (naming the shader
key; a stage missing from the index is found before any shader of its program is created, a blob file
missing from the directory when that stage is loaded, see "Which shaders are loaded"),
`PIPELINE_CREATION_FAILED` or `RESOURCE_CREATION_FAILED`. A new target format gets its blit pipeline
outside frames. The first frame with a mirrored mesh requests the reversed winding pipelines for
its sample count before recording draws. `render` fails only with
`rhi::rhi_error::DEVICE_LOST`; every other problem of a scene is clamped and counted (views beyond
`MAX_VIEWS`, lights beyond `MAX_LIGHTS_PER_VIEW`, sprite and debug caps, atlas overflow). The frame
path logs a WARN when a problem starts and not again while it lasts, whatever its size does; a frame
that sees the problem gone arms the WARN again (`warn_latch.h`, design R19, code sweep F612). That
covers the view, light and sprite budgets, per view index a clamped camera and an unknown render
target, and a swapchain refusing the acquire or the present without device loss. `render_stats`
(`viewsSkipped`, `lightsDropped`, `spritesDropped`) has every frame's count; the handbook page
(`docs/handbook/engine/renderer.md` section 7) lists what each latch looks at and the warnings
that are logged once and never armed again.

Timed debug shapes share a budget of `MAX_DEBUG_VERTICES` for each depth mode. If either list
cannot fit a submitted shape, the drawer refuses the entire submission, increments
`debug_draw_stats::timedShapesDropped` and warns once. The next warning is possible after a tick
without refusals ends with both lists at most half full.
Empty submissions consume no entries. Expiry and clearing return the space.

One material preview can override the numeric factors of a ready mirror for all views.
The cache takes the latest sample under its existing lock. At flush it saves the uploaded
factors and writes the preview through the same dirty buffer as texture flags. Reload replaces
the saved factors, cancel restores them, and releasing the material forgets its preview.

A stale gpu id draws the fallback (unit cube, white texture, magenta unlit material, grey
environment) and WARNs once per id (for the first 1024 such ids). An empty material slot is not a
fallback (#261): extraction leaves it the null id, which draws the default material
(`gpu_resource_cache::default_material`: linear grey 0.18, metallic 0, roughness 1, lit by the
diffuse term alone through the renderer-internal `MATERIAL_FLAG_DIFFUSE_ONLY`) with no WARN and no
`fallbacksUsed` count, under a draw key of its own (`DEFAULT_MATERIAL_DRAW_KEY_INDEX`). A material
asset that is still loading, or loaded with its upload still pending (queued, or held back by the
per-frame upload byte budget), draws the default too; a slot whose asset failed to load, is not
loaded, is not in the asset database or is not a material gets `failed_material_id()` and draws the
magenta fallback, counted, with one WARN for all such ids (the engine names a material as it fails).
An upload whose GPU objects the device refuses logs an ERROR naming the kind, name and asset, counts
in `upload_report::failed` and leaves its id on the fallback (a failed replacement drops the
previous mirror too; a refused material draws magenta); the materials using a refused texture
rebind that slot to its fallback (white, flat normal or black).

## Tests

`tests/renderer/` holds one file per public header plus the topic files of the design (`culling`,
`draw_list_builder`, `cascade_builder`, `shadow_atlas_allocator`, `render_graph`, `transient_pool`,
`gpu_types`, `tonemap_reference`, `gtao_reference`, `shadow_lookup_reference`, `exposure_math`,
`pipeline_cache`, `gpu_resource_cache`, `warn_latch`, `display_encoding`, `renderer_null_frame`,
`renderer_failures`, `renderer_gpu`, `ui_pass`, `ui_coverage_reference`). Everything runs on the null
device; the `[gpu]` cases use WARP and skip without `precondition::SOFTWARE_GPU_ADAPTER`, except those that
name the software Vulkan adapter, which draw on the CPU Vulkan driver under the validation layer, skip
without `precondition::SOFTWARE_VULKAN_ADAPTER` and are compiled only where the Vulkan backend is
(`CONJURE_RHI_VULKAN`). The `*_reference` files compile the shared shader headers natively through
`hlsl_shim.h`; `test_ui_coverage_reference.cpp` also compiles `tests/support/engine/src/soft_raster.cpp` into
the binary, which links no engine test support otherwise. Test glTF, PNG, HDR, JPEG XL and ICC inputs are
generated in the tests (no binary assets): `test_jpeg_xl.cpp` writes every JPEG XL layout through the private
encoder, a 16-bit PNG and ICC v2 profiles by hand. The allocation gates (`CONJURE_CHECK_NO_ALLOCATIONS`) live
next to the code they pin: the whole frame and extraction plus culling in `test_renderer_null_frame.cpp`, a
frame with UI in `test_ui_pass.cpp`, the warm `cull_scratch` in `test_culling.cpp`, the rebuilt graph in
`test_render_graph.cpp` and the repeated atlas allocation in `test_shadow_atlas_allocator.cpp`.
Their benchmark counterparts are `renderer.extract_10k` and `renderer.null_frame_10k`
(`tests/benchmarks/bench_render_null_frame.cpp`, thresholds `allocs: 0`). Every other case gets its
null device from `renderer_test_support` with NVRHI's validation layer on (`enableDebugLayer`), so
command-list misuse logs an ERROR and fails any case holding a `log_capture`; the gates use the raw
device (`make_raw_device`, `make_raw_headless_renderer`) to measure the renderer alone.

```
python tools/build.py --target conjure_renderer_tests --test -R renderer
```
