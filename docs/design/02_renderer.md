# Conjure Engine - Design Area B: Renderer (`conjure_rhi`, `conjure_renderer`)

Status: FINAL. This document is binding for the implementers of `conjure_rhi` (wave 2) and
`conjure_renderer` (wave 3). Every architectural question in scope is resolved here; implementers
decide only local details (variable names, private helpers, exact constants marked "tunable").

Inputs: `docs/DESIGN_DOC.md` (customer requirements), `docs/design/00_brief.md` (fixed decisions),
`docs/CONVENTIONS.md`, `docs/CODE_STYLE.cpp`. Two panel proposals (performance-first and
robustness-first) were evaluated; the robustness-first proposal is the backbone, with the
performance-first proposal's two-stream vertex layout, per-light shadow filtering, quadtree shadow
atlas, parallel culling/sorting and `render_stats`-driven headless tests grafted on.

---

## 1. Overview and decisions

```
engine (wave 4): EXTRACT systems --write--> renderer::begin_extract() scene ; end_extract() ; renderer::render_frame()
renderer (wave 3): resolve gpu ids -> cull/sort/batch -> build + compile render_graph per view ->
                   execute into one nvrhi command list -> imgui_renderer (editor) -> present, render_stats
rhi (wave 2): device / swapchain / shader_library over nvrhi backends null | d3d12 | vulkan
```

### 1.1 Binding decisions

| # | Decision | Rationale |
|---|---|---|
| R1 | **Forward renderer with a depth + normal prepass and tiled (16x16) compute light culling.** No G-buffer. Reverse-Z `D32_FLOAT`; a perspective view has no far plane, an orthographic one a finite far plane (R22, amended 2026-12-28). Single `RGBA16_FLOAT` HDR colour target. | One shading path for opaque, alpha-masked, blended and world-space sprites; 2D and 3D share a pipeline. The prepass feeds SSAO (depth + normals) and the light culler, and removes forward overdraw. Clustered culling was rejected for v1: tiled is half the code and the pass is isolated so clustered can replace it later. |
| R2 | **Classic NVRHI binding sets, no bindless in v1.** Set 0 (`space0`) = per-pass/per-view resources + push constants, set 1 (`space1`) = per-material binding set cached on the GPU material. One push constant block per draw: 16 bytes (`gpu_draw_constants`) for every scene and post pass and for the back-buffer clear, 32 bytes (`imgui_constants`: display rectangle plus flags) for imgui.hlsl (as built 2026-11-17, code sweep F400). `registerSpaceIsDescriptorSet = true` on every layout. | Identical behaviour on D3D12, Vulkan and MoltenVK. NVRHI's programming guide states descriptor tables keep no strong references and have no barrier tracking; that is exactly the class of lifetime bug a team of parallel implementers must not debug. Draws are sorted by (pipeline, material, mesh) and instanced, so a binding-set switch happens once per material run, not per instance; a few hundred `setGraphicsState` calls per frame is far inside budget for the 10,000-entity target. Bindless remains a v2 optimisation behind `material_binding` (see 11). |
| R3 | **Render graph rebuilt every frame**: declaration order is execution order, dead passes are culled, transient textures are pooled by descriptor hash, **no memory aliasing**, **NVRHI automatic barriers stay enabled**. Static assets use permanent resource states. | Fewer than 40 passes per view; compile cost is microseconds. Aliasing and manual barriers are the two leading sources of GPU hazards; neither is needed at 1080p for this scope. Manual barriers are listed as a measured, future optimisation. |
| R4 | **Double-buffered `render_scene` (AoS vectors) is the only ECS -> renderer bridge.** The renderer never touches the ECS. The engine module writes it; disjoint-range writes from jobs are supported through `allocate_meshes()`. | Clear ownership, trivially testable (tests build a `render_scene` by hand), and a render thread (area F) becomes a flip, not a redesign. |
| R5 | **Render-thread ownership**: all NVRHI object creation, command recording and `render()` run on one thread (main thread in v1). Asset uploads are queued from any thread and flushed at the start of `render()`. Culling, sorting and instance-buffer filling are job-parallel over disjoint ranges. One command list per frame. | NVRHI permits concurrent recording of different command lists, but a single list in v1 removes ordering bugs; recording a few hundred draws is < 1 ms. Parallel recording is a v2 item. |
| R6 | **All per-frame GPU data goes through `ICommandList::writeBuffer`** into persistent buffers (instances, lights, tile lists, sprites, debug lines) and volatile constant buffers for view/pass constants. No application-level ring buffers. | NVRHI's command-list upload manager recycles staging memory on fence completion and the copy executes in queue order before the frame's draws, so frame N's write cannot race frame N-1's reads. Removes an entire category of frames-in-flight bugs. |
| R7 | **One PBR material model (glTF metallic-roughness).** Texture presence, double-sided, unlit, UV transform are **uniform-driven**. The static shader permutation axes are `ALPHA_MASK` (forward PS, prepass PS, shadow VS/PS) and `ENCODE_SRGB` on the blit PS, which encodes the linear LDR sample for an `RGBA8_UNORM` target such as every swapchain, the editor's and (since U0) the runtime's (as built 2026-11-17, code sweep F400 option B). Blend mode and front winding are pipeline state. CMake enumerates the shader permutations and `shader_asset` lists them (R18). Reversing the winding reuses the same shaders. The first frame with a reflected mesh requests the reversed pipelines (3.1). | Branches on constant-buffer values are coherent and free; permutation explosion is the classic source of untested shader paths. |
| R8 | **Vertex layout: two streams.** Stream 0 = position `RGB32_FLOAT` (12 B). Stream 1 = normal `RGBA16_SNORM` (w = tangent sign), tangent `RGBA16_SNORM`, uv0 `RG32_FLOAT`, uv1 `RG16_FLOAT`, colour `RGBA8_UNORM` (32 B). Indices `R32_UINT`. | Shadow and depth-only passes bind stream 0 only (one third of the bandwidth of an interleaved layout) while keeping full-precision positions and UV0. Meshes without colours get white, without uv1 get zero, so no permutations. |
| R9 | **Shadows**: directional = 4 stabilised cascades in a `D32_FLOAT` `Texture2DArray` (2048^2 per slice, tunable), practical split lambda 0.7, texel snapping; spot/point = one 4096^2 `D32_FLOAT` atlas with a quadtree tile allocator (1024 / 512 / 256 tiles), point lights take 6 tiles. Filter is **per light**: `HARD`, `PCF` (16-tap rotated Poisson), `PCSS`; `DEFAULT` resolves to `shadow_settings::defaultFilter` so the editor can flip all lights at once. | Two shadow SRVs for the whole scene; fixed budgets mean no in-frame allocation; per-light filter lets the sun use PCSS while cheap point lights stay hard. |
| R10 | **SSAO = GTAO-style horizon search at half resolution** (2 slices x 4 steps), a fixed 4x4 interleaved rotation pattern that is the same in every frame (amended 2026-12-15), separable depth-aware 4-tap blur, bilateral upsample in the forward shader. The GTAO pass and the horizontal blur hold the unclamped visibility in `R16_FLOAT`; the vertical blur clamps the mean, applies the intensity and writes the `R8_UNORM` term the forward pass reads (as built 2026-12-09, 3.7). No temporal filter in v1. | Matches the brief; temporal filtering needs motion vectors and history, deferred to the TAA work item. Without a temporal filter nothing averages a pattern that turns from frame to frame, so such a cycle only makes an unchanged scene shimmer; the blur averages the fixed pattern over space instead, and no effect may require TAA (R23). A tilted unoccluded surface exceeds 1 in some rotations of the pattern and falls below it in others; only the mean over the 16 rotations is 1, so clamping each rotation before the blur would grey open surfaces. |
| R11 | **HDR chain**: 256-bin log-luminance histogram auto-exposure (50th-90th percentile) with up/down adaptation speeds, or manual EV100; 6-mip bloom (13-tap downsample with Karis average on mip 0, 3x3 tent upsample); tonemap `ACES_FITTED`, `REINHARD_EXTENDED`, `AGX`, `NONE`, chosen by uniform. Tonemap curves live in `tonemap.hlsli`, written in a C++-compilable subset and unit-tested natively. **Adaptation history** (amended 2026-12-30): one persistent buffer per view index until a scene has a Post Process Volume, then the same `MAX_VIEWS` buffers keyed by camera and render target. Returning pairs are reserved before a new pair evicts the least recently used absent one, a repeated pair meters once per frame, and a destroyed target or a removed camera component retires its entries. When none is left, the buffer per view index returns. A change from manual to automatic seeds the buffer with the compensated manual EV100 before the MSAA resolve, which reads the exposure of the frame before. A validity bit in the 16-byte record's padding marks a sample, since an EV100 of 0 is one; frames without volumes keep the older zero test. | All three customer operators plus a pass-through for pixel-exact 2D games. CPU-testable curves catch regressions without a GPU. |
| R12 | **2D**: `WORLD` sprites draw into HDR after blended meshes (depth-tested, premultiplied alpha); `SCREEN` sprites draw after tonemap into the LDR target in pixel space. Orthographic cameras are `projection_type::ORTHOGRAPHIC`; every 3D pass is projection-agnostic. A view with `view_flags::NO_POST_PROCESS` skips exposure, bloom and the operator (exposure 1, sRGB encode only). | No second renderer. A Pac-Man-class game is a 3D frame whose 3D passes are culled by the graph because they have no inputs, with colours untouched. |
| R13 | **IBL baked on the CPU inside the environment importer** (equirect -> 512^2 cubemap -> SH9 irradiance -> 128^2 x 6-mip GGX prefiltered specular; job-parallel per face; deterministic) and stored in the cooked `.cenv`; the 256^2 `RG16_FLOAT` split-sum BRDF LUT is baked once on the GPU at renderer creation. (Cross-area resolution R34: importers run on worker threads without a device and must be deterministic, so a GPU bake at import is impossible under the asset pipeline's rules.) | Load is upload-only; cooked projects never re-bake; the bake is unit-testable headless and byte-identical across runs and worker counts, and across machines for a source whose decode has no CPU-dependent step (a Radiance `.hdr`, a lossless linear-sRGB JPEG XL; 3.13 item 6, which proposes how every JPEG XL sky gets there), which the content-hash cache requires. |
| R14 | **Shader build**: `conjure_add_shaders()` enumerates `source;entry;stage;defines` entries, runs `dxc` (DXIL, `-T xx_6_5`, `-HV 2018`) and `glslang` (SPIR-V, `vulkan1.2`) per permutation with NVRHI's default Vulkan binding offsets, writes `shaders/index.json`, and supports `CONJURE_SPIRV_COMPILER=glslang|dxc`. `shader_library` resolves `(name, entry, defines)` -> blob. | Honours the fixed decision. glslang's README (checked 2026-11-06) marks its HLSL front-end deprecated since April 2026 with removal at the next major version, so `Dependencies.cmake` must pin a pre-removal tag and the compiler switch keeps the long-term path open without touching shader sources. |
| R15 | **NVRHI stays in `src/`.** Public `rhi` headers forward-declare `nvrhi::IDevice` / `nvrhi::ITexture` only (no includes) and expose non-owning `native_*()` accessors used by `conjure_renderer`. | Satisfies "no third-party headers in public headers" literally without inventing a parallel type system over NVRHI. |
| R16 | **`imgui_renderer` is part of `conjure_renderer`**, compiled out under `CONJURE_DISTRIBUTION`, implements `ImGuiBackendFlags_RendererHasTextures` (ImGui >= 1.92 texture protocol). | One NVRHI consumer; the texture protocol is required by upstream for all backends. |
| R17 | **Null backend** = full `nvrhi::IDevice` implementation (`engine/src/rhi/backends/null/`) that stores descriptors and returns valid handles; command lists record only counters and debug-marker names into `null_device_stats`. The whole renderer (graph, culling, sorting, stats, readback) runs on it in CTest. Command-list misuse checks are NVRHI's validation layer's (`enableDebugLayer`), not the null list's: the renderer tests run the null device under it, except the allocation gates (10; sweep-2026-11-12 F171). | Requirement 4 of the brief (everything testable headless). Re-implementing NVRHI's validation in the null list would duplicate it for about 40 recording methods. |
| R18 | **The renderer loads its shaders through `shader_asset`'s built-in table** (sweep-2026-11-12 F395). `pipeline_cache` maps every graphics and compute variant, and the blit, to one program of `shader_asset::built_in_programs()`; `imgui_renderer` takes the `imgui` program. Each is found with `find_built_in`, checked whole with `validate` (every stage in the shader library's index, before a device shader of the program exists) and only then created stage by stage (`engine/src/renderer/shader_program_loader.h`). No other renderer source names a shader blob. Two lists remain: `engine/shaders/CMakeLists.txt` (what the build compiles) and the C++ table (what the renderer loads). | Before, the table was a third copy nothing read, so it could drift from what `pipeline_cache` loaded without a test noticing. With one C++ list a missing program or stage fails `renderer::create` with `SHADER_NOT_FOUND`, and the tests hold the two remaining lists against each other in both directions (`test_shader_asset`) and every variant against the table (`test_pipeline_cache`). The table is also where custom programs will enter (11). `validate` reads the index only: a blob the index lists but the directory lacks is still found at load, with the same error code. |
| R19 | **A render-path warning is logged when its condition starts** (sweep-2026-11-12 F612), not again while the condition lasts, and it is armed again once a frame has seen the condition end; the end itself is not logged. The condition is "over the budget", never the count: views beyond `MAX_VIEWS`, lights beyond `MAX_LIGHTS_PER_VIEW` and sprites beyond `MAX_SPRITES_PER_FRAME` warn when the overflow goes from none to some and stay silent while it grows or shrinks. A camera that had to be clamped and a render target the renderer does not know are kept per view index (one bit each). A swapchain that refuses the acquire or the present without the device being lost warns once and is armed again by the next acquire or present that succeeds. The counts stay readable every frame in `render_stats`: `viewsSkipped`, `lightsDropped` and `spritesDropped` (new with this decision; before, only the renderer's own `sprite_batcher::dropped_count()` knew). Renderer only: `warn_latch` / `view_warn_latch` in `engine/src/renderer/warn_latch.h`, and a flag of the same rule inside the public `sprite_batcher`. A latch learns only from a frame that looks at its condition; section 6 lists what each frame looks at. | Before, the overflow warnings followed the *count* ("once per change"), so a count that moves every frame, the normal case for sprites, logged every frame; the unknown-target, acquire and present warnings were logged every frame for as long as their cause lasted (a minimised window is seconds of `OUT_OF_DATE`). A log that repeats one line sixty times a second hides every other line and costs the frame. A shared rate limiter in `core` (the physics module has a private one) was considered and left for the day more modules need one. |
| R20 | **`gltf_import_options::generateTangents` decides how a primitive without a usable `TANGENT` gets its tangents** (sweep-2026-11-12 F391; the owner chose to implement the option rather than remove it). `true`, the default: from the `TEXCOORD_0` derivatives, as before. `false`: from the normal alone, a unit vector perpendicular to it with handedness +1. The choice is the third parameter of `mesh_asset::from_geometry`, `tangent_generation::FROM_UVS` (its default, what every other caller gets) or `FROM_NORMAL`; the importer passes one or the other. The packed vertex holds a tangent either way (R8): no vertex flag or material flag marks a normal-only tangent and no shader changed, so a normal map on such a mesh is applied in a direction that has nothing to do with the texture. The importer says so instead: a mesh gets **one import warning** when a lit material with a normal texture is drawn by a primitive whose tangents were built that way, naming the mesh and each such material once. Version 3 of the glTF importer introduced this choice (4.2). Limits, all stated where the option is documented: with `false` tangents are decided per primitive, as the decision words it ("primitives without TANGENT"): a primitive with a `TANGENT` (one per vertex) keeps it and the others of its mesh are built, by `mesh_asset::from_geometry` when no primitive has one and by the importer (`detail::missing_tangents`) when only some have; with `true` the whole-mesh rule stays, so a mesh keeps the file's tangents only when every primitive has them and otherwise has all of them generated from the UVs; one exception holds under either value: a mesh with `TANGENT` on some primitives only in which a primitive lacks `NORMAL` has its normals generated per face inside `from_geometry`, so none of the file's tangents is kept and with `false` the warning says so; the warning looks at the materials the file gives the mesh (a primitive after the first `MAX_MATERIAL_SLOTS` draws with the material of the last slot; an unlit material never samples its normal texture and is skipped), not at a material assigned later; and it follows the option, so with `true` a primitive without `TEXCOORD_0`, which ends up with the same normal-only tangents, is not reported. Until this decision a mesh kept the file's tangents only when every primitive had them; under the default value it still does, because F391 decided the `false` case only. | Before, the option was parsed, written to every `.meta` and documented as a setting, but tangents were generated from the UVs whatever it said, and its only effect was a warning on every import saying so. The warning was chosen over a material flag that switches normal mapping off: the flag needs a shader branch, a material field and a `.cmat` key for a case the author fixes by turning the option on or exporting tangents. The version is bumped although no project assets exist yet, because the bump invalidates the cached imports of developer build trees and test caches. |
| R27 | **Vulkan 1.3 is the floor** (as built 2026-12-09). The instance asks for 1.3 (`REQUIRED_API_VERSION` in `backends/vulkan/device_vulkan.cpp`, which also drives the loader check and the physical-device filter). Only devices of API 1.3 or later that offer `timelineSemaphore`, `dynamicRendering` and `synchronization2` are candidates, and both 1.3 features are enabled. After the device is created the backend checks that the dispatcher holds `vkCmdPipelineBarrier2`, `vkCmdBeginRendering` and `vkCmdEndRendering`, and fails `device::create` with `DEVICE_CREATION_FAILED` naming the first one that is null. `VK_KHR_swapchain` is enabled only for a device created with a window: the instance enables `VK_KHR_surface`, which the swapchain extension requires, for a window only. `swapchain::create` on a Vulkan device created headless is `SWAPCHAIN_CREATION_FAILED`. The extension choice and the entry-point check are header-only rules (`backends/vulkan/vulkan_device_rules.h`) that `tests/rhi/test_device.cpp` runs on every platform. The SPIR-V target stays `vulkan1.2` (R14, 3.12). | NVRHI records every command list with the 1.3 core commands `vkCmdPipelineBarrier2` and `vkCmdBeginRendering` / `vkCmdEndRendering`, and builds its graphics pipelines with no render pass. A driver returns 1.3 commands only to an instance that asked for 1.3. Under the 1.2 instance a spec-conforming driver (Mesa's lavapipe) returned none, and the first barrier called a null dispatcher slot. No test recorded a Vulkan command list until the golden tests ran on lavapipe. Checking at creation turns that crash into an error the engine, and a test's precondition probe, can handle. |

### 1.2 Explicit non-goals for v1
Skinning, GPU-driven culling/indirect draws, TAA, order-independent transparency, block-compressed
textures (enumerators reserved), memory aliasing, manual barriers, parallel command-list recording,
custom user materials, `KHR_texture_transform` (warned, ignored), text rendering (ImGui covers it).

### 1.3 Rulings for later rendering work (owner, 2026-12-08)

The owner decided these before the work they govern exists, so later designs start inside them. Each piece of work
has a board ticket.

| # | Ruling | Rationale |
|---|---|---|
| R21 | **Rendering is camera-relative.** Positions reach the GPU relative to the camera, so precision holds far from the world origin. New rendering code is written this way. Converting the existing paths is ticketed; its size is not estimated yet. Doubles or origin rebasing stay a wish-list item. | Cheap to decide now and very expensive to retrofit. Open worlds and space games need it. |
| R22 | **Culling is distance-based.** The far limit is a radius around the camera, not the flat far plane, so turning the camera never changes what is culled; only moving does. A perspective view is drawn with an infinite reverse-Z far plane, so pixels are not clipped by a flat plane either. An orthographic view keeps its flat far plane, and shadow cascades and the light views of spot and point lights never take the camera's radius (as built 2026-12-28, 3.2). | The owner's ruling: with a flat far plane, an object to the side can be in range, then pop out when the camera turns to face it. |
| R23 | **No effect may require TAA.** MSAA and FXAA (on main), and later SMAA, always stay selectable, and every effect renders correctly with TAA off. | Developers and players who dislike temporal blur keep a working choice. |
| R24 | **Materials control their own motion vectors.** When motion vectors and TAA arrive (roadmap Step 3), a material can switch off or scale the motion vectors of its own pixels. Screen-space effects such as bloom are unaffected, and objects moving in front of the material still write their own motion vectors. The work starts with a spike. | The owner's requirement: materials with their own motion, such as scrolling or animated surfaces, must not be smeared by temporal anti-aliasing. |
| R25 | **Custom materials keep pipeline compiles out of recorded frames.** When custom materials arrive (roadmap Step 3), they come with a policy that creates their pipelines before any frame records them, and CI fails on a pipeline created while a frame records (roadmap Step 1's stutter guard). | Compile stutter is a common complaint about engines, and designing it out from the start is cheaper than retrofitting. |
| R26 | **HDR display output depends on a paper-white mapping for UI.** The game UI module moves the runtime swapchain to `RGBA8_UNORM` (its prerequisite wave U0; as built 2026-12-15: `rhi_subsystem::swapchain_format()` is `RGBA8_UNORM` for the editor and the runtime, and so is a headless runtime's off-screen target, LD17). HDR output, a wish-list item, must add a paper-white mapping so UI brightness stays right, and must not undo the UI's colour path. | Recorded so that the UI's colour path does not rule HDR out. |

## 2. Data model

### 2.1 Limits (`conjure/renderer/limits.h`)

`constexpr std::uint32_t` in `namespace conjure::renderer`: `MAX_VIEWS = 8`, `MAX_LIGHTS_PER_VIEW = 1024`,
`MAX_LIGHTS_PER_TILE = 64`, `LIGHT_TILE_SIZE = 16`, `MAX_SHADOW_CASCADES = 4`,
`MAX_SPRITES_PER_FRAME = 65536`, `MAX_DEBUG_VERTICES = 1 << 20`, `MAX_MATERIAL_SLOTS = 8`,
`INVALID_INDEX = 0xFFFFFFFFu`, `MAX_PASSES_PER_VIEW = MAX_SHADOW_CASCADES + (2 * BLOOM_MIP_COUNT - 1) + 22`
(37: the 22 single passes include the two MSAA resolves, `fxaa`, the two selection passes and `ui_pass`, 3.3; CPU-only,
not mirrored in `gpu_types.hlsli`; it sizes `render_stats::passNames`). The other values are
`#define`d in `gpu_types.hlsli` and compared by `test_gpu_types`.

### 2.2 GPU ids (`gpu_ids.h`)
`gpu_mesh_id`, `gpu_texture_id`, `gpu_material_id`, `gpu_environment_id`, `render_target_id`: distinct
`core::slot_map` key structs with `is_valid()`. The default `core::slot_key` is `u32 index` + `u32 generation`
(`10_core.md` 2.3); an id that wants the compact 32-bit index + 16-bit generation layout is a custom key type
satisfying the `slot_key_type` concept (`slot_map<T, my_id>`), in which case the slot retires after 65535 reuses.
A stale id resolves to the fallback object (unit cube, white texture, magenta material, grey environment) and
logs `WARN` once.

**Material slots (amended 2026-12-15).** Magenta means broken; an empty slot is not broken. The null
`gpu_material_id` means "no material" and is not a fallback: it draws the renderer's **default material**, linear
base colour 0.18 (photographic middle grey, sRGB about 118), metallic 0, roughness 1, lit by the diffuse (Lambert)
term alone, with no `WARN` and no `render_stats::fallbacksUsed` count. The diffuse-only lighting is the
renderer-internal material flag `MATERIAL_FLAG_DIFFUSE_ONLY` (4, `CONJURE_MATERIAL_DIFFUSE_ONLY` in
`gpu_types.hlsli`), for which `forward_pbr.hlsl` skips the specular lobe and the specular IBL: roughness 1 alone
would still add the 0.04 `F0` specular. The default material is not an asset and not in the `.cmat` schema; the
slot stays empty in the scene data and the Inspector. Its draws have a material key of their own
(`DEFAULT_MATERIAL_DRAW_KEY_INDEX`, 2.8), so they never batch with the live material of index 0 or with fallback
draws. `failed_material_id()` (index `0xFFFFFFFF`, generation `0xFFFF`) is the reserved id of a broken material
asset; a slot map never issues that index, and the id is valid, so it is never taken for the null id.

| A material slot... | Holds | Draws |
|---|---|---|
| is empty (null asset id) | null id | default material |
| names a material asset on its way: QUEUED, LOADING, FINALISING, RELOADING, or LOADED with its upload not queued yet | null id | default material |
| names a material uploaded but not yet built (queued, or held back by the per-frame upload byte budget) | its id | default material |
| names a material asset that FAILED, that is UNLOADED (nothing loaded it, or the asset database does not know the uuid: a deleted `.cmat`, a dangling uuid in a scene), or a uuid of another asset type (a texture or mesh) | `failed_material_id()` | magenta fallback, counted |
| names a material whose build the device refused | its id | magenta fallback, counted |
| holds a stale or unknown id | that id | magenta fallback, counted, `WARN` once per id |

The engine's extraction fills the slot (`renderer_subsystem`: the uploaded id when `renderer::find_material` has
one, otherwise by the asset's type and state); the renderer's `gpu_resource_cache::resolve_material` draws it.
The engine logs one `WARN` each time a material asset fails to load (a `retry_failed` that fails again warns
again), and the cache logs one `WARN` per renderer for every `failed_material_id()` draw; a refused build logged
its `ERROR` at the upload. In v1 no material has a shader of its own: a missing or broken built-in program fails
`renderer::create` with `SHADER_NOT_FOUND` (6), so nothing draws grey by mistake. When custom material shaders
arrive (11), a material whose custom shader fails to build draws the magenta fallback too.

### 2.3 Render scene (the extraction contract, `render_scene.h`)

```cpp
struct mesh_instance {
    gpu_mesh_id mesh = {};
    std::array<gpu_material_id, MAX_MATERIAL_SLOTS> materials = {};
    math::mat4 worldFromLocal = math::mat4(1.0f);
    math::aabb worldBounds = {};                    // computed by extraction from mesh bounds
    std::uint32_t entityId = 0;                     // debug views, blended depth ties, the selection outline (3.3);
                                                    // picking is CPU-side in the editor (R11)
    std::uint32_t layerMask = 1;
    bool castsShadows = true;
    bool receivesShadows = true;
    std::uint32_t entityGeneration = 0;             // tells a new entity from the one its slot held before
    math::vec4 colour = math::vec4(1.0f);           // linear RGBA multiplier for this object alone
};

struct sprite {
    gpu_texture_id texture = {};
    math::mat4 worldFromLocal = math::mat4(1.0f);  // SCREEN: pixel-space transform, y down
    math::vec4 uvRect = math::vec4(0.0f, 0.0f, 1.0f, 1.0f);
    math::vec4 colour = math::vec4(1.0f);           // linear, premultiplied on the GPU
    math::vec2 size = math::vec2(1.0f);             // world units or pixels
    sprite_space space = sprite_space::WORLD;
    std::int16_t layer = 0;
    std::int16_t order = 0;
    std::uint32_t textureKey = 0;                   // groups sprites of one texture within a layer and order
    std::uint32_t entityId = 0;                     // with the generation: the selection outline (3.3)
    std::uint32_t entityGeneration = 0;
};

struct render_view {
    camera cameraData = {};
    math::mat4 viewFromWorld = math::mat4(1.0f);
    math::vec3 cameraPosition = math::vec3(0.0f);
    math::urect viewport = {};                      // pixels inside the target
    render_target_id target = {};                   // invalid => swapchain
    view_flags flags = view_flags::NONE;            // DRAW_DEBUG, NO_POST_PROCESS, SKIP_SHADOWS, ISOLATED_SHADOWS,
                                                    // KEEP_COVERAGE_ALPHA, CLEAR_TARGET (enum class, R31)
    std::uint32_t layerMask = 0xFFFFFFFFu;
    // As built, also: settingsOverride, debugMode, postProcess, ssao (the per-view settings) and
    core::rgba8 background = {};                    // display colour where nothing drew (see below)
    std::shared_ptr<const selection_outline> outline = {};   // the Scene panel's selection (3.3); null = none
};

struct render_scene {
    std::uint64_t frameIndex = 0;
    float deltaSeconds = 0.0f;
    std::vector<render_view> views;
    std::vector<mesh_instance> meshes;
    std::vector<light> lights;
    std::vector<sprite> sprites;
    environment_settings environment = {};          // gpu_environment_id, intensity, rotation
    post_process_settings postProcess = {};
    shadow_settings shadows = {};
    ssao_settings ssao = {};
    anti_aliasing_settings antiAliasing = {};
    debug_draw_buffer debugDraw = {};
    std::vector<ui_draw_list> uiLists;              // the game UI's lists; the first uiListCount are this frame's
    std::uint32_t uiListCount = 0;

    /// <summary>Resizes the mesh array once and returns the whole span so jobs can fill disjoint ranges.</summary>
    [[nodiscard]] std::span<mesh_instance> allocate_meshes(std::uint32_t count);
    /// <summary>Clears every array but keeps capacity so steady-state frames do not allocate.</summary>
    void clear() noexcept;
};
```

As built (`render_scene.h`): `render_view::background` is what the view's final image shows where nothing drew (no
geometry, sprite or debug line and no sky): a display colour, sRGB-encoded 8 bits per channel like a UI colour, whose
alpha is not used. The tonemap pass composites it by the HDR coverage (3.8), linearised because the pass writes
linear values that the `RGBA8_SRGB` LDR image encodes. An `RGBA8_UNORM` target stores display values (its blit
encodes sRGB in the shader, 3.3 and 3.11), so the background reads back as the same bytes from an `RGBA8_SRGB` and
from an `RGBA8_UNORM` target. `view_flags::KEEP_COVERAGE_ALPHA` (added for the editor's Scene panel, which draws a
themed backdrop and grid under its picture) keeps the coverage as the final image's alpha and composites no
background, so that image is transparent where nothing drew; every other view's image is opaque.

`render_scene_pair` holds two scenes and is **owned by the renderer** (R8): `renderer::begin_extract()` clears
the write slot and returns it as `render_scene &`, the engine's EXTRACT systems fill it, `end_extract()` swaps,
and `render_frame()` renders `read()`. `render(const render_scene &)` stays public so tests build a scene by
hand. The pair is not internally synchronised; the engine loop guarantees extraction of frame N and
rendering of frame N-1 never touch the same slot (debug-only owner-thread assert).

### 2.4 Light (`light.h`)

```cpp
enum class light_type : std::uint8_t { DIRECTIONAL, POINT, SPOT };
enum class light_attenuation : std::uint8_t { NATURAL, SMOOTH };
enum class shadow_filter : std::uint8_t { DEFAULT, HARD, PCF, PCSS };

struct light {
    light_type type = light_type::POINT;
    math::vec3 position = math::vec3(0.0f);
    math::vec3 direction = math::vec3(0.0f, -1.0f, 0.0f);
    math::vec3 colour = math::vec3(1.0f);           // linear
    float intensity = 10.0f;                        // lux (directional) or candela (point/spot), glTF units
    float range = 10.0f;
    float innerRange = 0.0f;                        // point lights: metres of constant brightness
    light_attenuation attenuation = light_attenuation::NATURAL;   // point lights only
    float falloff = 1.0f;                           // exponent for SMOOTH, clamped to [0.1, 8]
    float innerConeRadians = 0.4f;
    float outerConeRadians = 0.6f;
    float sourceRadius = 0.05f;                     // PCSS penumbra; angular radius for directional
    bool castsShadows = false;
    shadow_filter filter = shadow_filter::DEFAULT;
    std::uint16_t shadowResolution = 512;           // atlas tile request, clamped to {256, 512, 1024}
    std::uint32_t entityId = 0;                     // runtime only: keeps the light's atlas tile across frames
};
```

A point light shines at the brightness it has at `innerRange` everywhere inside it, then fades to nothing at `range`,
by `NATURAL` (the windowed inverse square) or `SMOOTH` (a smooth step raised to `falloff`). 3.5 has the formulas. The
two ranges and the cones have handles in the Scene view (`04_editor.md`).

### 2.5 GPU-side structures (`engine/shaders/shared/gpu_types.hlsli` mirrored by `src/renderer/gpu_types.h`, `static_assert` on `sizeof`)

| Struct | Size | Binding | Contents |
|---|---|---|---|
| `gpu_view_constants` | 1024 B | volatile CB `b0, space0` (`maxVersions = MAX_VIEWS * VIEW_CONSTANT_WRITES_PER_VIEW * MAX_FRAMES_IN_FLIGHT`, 8 × 1 × 4) | viewFromWorld, clipFromView, clipFromWorld, worldFromClip, cameraPosition, viewportSize, invViewportSize, nearFar, exposure, frameIndex, tileCountX/Y, lightCount, ssao params, iblIntensity, skyRotation, directional light, 4 cascade clipFromWorld + split depths, postProcess flags |
| `gpu_instance` | 112 B | structured `t0, space0` | worldFromLocal (3x4), normalFromLocal (3x3), entityId, flags (receivesShadows, mirrored), the selection group (3.3), and the object's colour, which the forward, depth, and shadow shaders multiply the vertex colour by |
| `gpu_light` | 64 B | structured `t1, space0` | position, range, direction, spotCosOuter, colour, intensity, spotCosInner, type, shadowTileIndex, filter. A point light has no direction or cone and stores innerRange and the Smooth exponent (0 = Natural) in their place |
| `gpu_shadow_tile` | 96 B | structured `t2, space0` | one `clipFromWorld` per atlas tile (6 per point light), its atlas uv rect, texel sizes, source radius, filter |
| `gpu_material_constants` | 64 B | static CB `b0, space1` | baseColourFactor, emissiveFactor + strength, metallic, roughness, normalScale, occlusionStrength, alphaCutoff, textureFlags, flags (DOUBLE_SIDED, UNLIT, and the renderer-internal DIFFUSE_ONLY of the default material, 2.2), pad |
| `gpu_draw_constants` | 16 B | push constants `b1, space0` | firstInstance, flags, two parameters of the pass |
| `imgui_constants` | 32 B | push constants `b1, space0` (imgui.hlsl only) | display rectangle (scale, translate), flags (`IMGUI_FLAG_ENCODE_SRGB`), pad |
| `gpu_sprite_vertex` | 32 B | vertex stream | position (xyz), uv, colour (RGBA8), pad |
| `gpu_debug_vertex` | 16 B | vertex stream | position, colour (RGBA8) |

`SV_InstanceID` is zero-based on D3D12 regardless of `startInstanceLocation` but includes the base
on Vulkan, so every draw uses `startInstanceLocation = 0` and reads
`instances[firstInstance + SV_InstanceID]`.

### 2.6 GPU asset mirrors (private, owned by `gpu_resource_cache`)

| Public CPU asset | Private GPU mirror | Contents |
|---|---|---|
| `mesh_asset` | `gpu_mesh` | stream 0 buffer, stream 1 buffer, index buffer (all `setPermanentBufferState`), `std::vector<submesh>`, bounds |
| `texture_asset` | `gpu_texture` | `nvrhi::TextureHandle` (permanent `ShaderResource`), format, mip count, sampler choice |
| `material_asset` | `gpu_material` | `gpu_material_constants` CB (static, 64 B), `nvrhi::BindingSetHandle` (set 1: CB + 5 textures + 1 sampler), `alpha_mode`, double-sided flag, generation |
| `environment_asset` | `gpu_environment` | sky cubemap 512^2 RGBA16F 6 mips, prefiltered cubemap 128^2 RGBA16F 6 mips, SH9 (27 floats, CB 128 B) |

The CPU generates texture mips at import and stores them in `.ctex`. The GPU only uploads them.
For an sRGB image with any transparency, weight linear RGB by the source area covered times alpha, then
divide by the sum of the weights. At zero total weight use the area average. Average alpha by area alone
and store straight colour. A footprint can span three source texels per axis, so odd dimensions keep
both edges. Opaque sRGB images and linear data keep their previous box filters. The base pixels stay
unchanged. This is texture importer version 3 and glTF importer version 6 (4.2).

Fallback textures: slot 0 white, 1 flat normal (0.5, 0.5, 1), 2 black,
3 magenta checker. A material whose texture id is invalid binds the matching fallback and clears its
`textureFlags` bit. Beside them `renderer::create` builds two materials that no asset owns: the magenta fallback
(`material_asset::fallback()`: base colour (1, 0, 1), unlit, the material loader's fallback too), which stale ids
and broken materials draw, and the default material that an empty slot draws (2.2). A device that refuses either
fails `create` with `RESOURCE_CREATION_FAILED`.

`renderer::preview_material(asset, desc)` shows other numbers and colours for one uploaded material in every view, while
the editor's material fields are being dragged. The next flush writes them into the same constant buffer; textures and
draw state stay the material's own. A null asset puts the uploaded values back.

### 2.7 Render graph (private, `src/renderer/render_graph.h`)

```cpp
using graph_resource = std::uint16_t;
constexpr graph_resource INVALID_GRAPH_RESOURCE = 0xFFFFu;

// graph_texture_desc: width, height, arraySize, mipLevels (all std::uint32_t, default 1),
// rhi::texture_format format, bool isRenderTarget, isUnorderedAccess, isCubemap, const char *debugName.

class render_pass {
    public:
        virtual ~render_pass();
    public:
        [[nodiscard]] virtual const char *name() const noexcept = 0;
        virtual void setup(pass_builder &builder) = 0;
        virtual void execute(pass_context &context) = 0;
};
```

`pass_builder` offers `create_texture(desc)`, `create_buffer(desc)`, `read(resource)`,
`write(resource)`, `colour_target(resource, slot)`, `depth_target(resource)`, `side_effect()`.
`pass_context` offers `command_list()`, `texture(resource)`, `buffer(resource)`, `framebuffer()`
(from `framebuffer_cache`, keyed by attachment texture handles), `view_constants()`.
Transient textures are created with `keepInitialState = true` and `initialState = ShaderResource`
(render targets / depth) or `UnorderedAccess` (compute outputs) so NVRHI's tracking starts from a
known state without `beginTrackingTextureState` calls.

`transient_pool`: `std::unordered_map<std::uint64_t, std::vector<pooled_texture>>` keyed by
`hash(graph_texture_desc)` without the debug name; the key includes the optimised clear colour, so a target that clears
to another colour is another texture. A texture is never handed out twice in one frame. `end_frame()` releases textures
unused for more than 120 frames, and multisampled or short-lived ones (the selection masks) after 3.

### 2.8 Draw lists (private, `draw_list_builder`)
Compute the sign of the determinant of the upper 3 × 3 of `worldFromLocal` once per submitted mesh.
A negative sign reverses the winding of a one-sided draw in the depth prepass, forward passes, cascades,
and shadow atlas. A singular matrix keeps the ordinary winding. Two reflections cancel. The instance
flag also corrects tangent handedness and which side of a two-sided surface faces the viewer.
Two-sided opaque and masked draws can batch across signs.

Opaque and masked draws sort by
`[pipelineVariant:7][winding:1][materialIndex:22][meshIndex:22][submesh:4][depthBucket:8]`, ascending.
Runs with equal pipeline, sidedness, winding, material, mesh, and submesh collapse into one `drawIndexed` with
`instanceCount > 1` and `firstInstance` in push constants. Each blended item gets its own draw.
Its key `[variant:7][zero:1][layer:8][inverseDepth:24][entity:24]` keeps depth order across both windings.
Its depth is a small float, 5 bits of exponent from 2^-10 to 2^21 metres and 19 of
mantissa, inverted so that the furthest sorts first (amended 2026-12-29: it was a fraction of the camera's Far, which a
perspective view draws beyond, R22). Shadow lists reuse the builder with a `castsShadows` filter and the cascade or tile
frustum. Sorting uses `core::radix_sort_u64`.

Amended 2026-12-23 (code sweep F051, foundation sweep L-perf-2). A mesh may have up to `MAX_MESH_SUBMESHES` (65,536)
parts, the limit `mesh_asset` enforces, and `add()` asserts a part index below it; the key holds only the low four bits
of the part index. When an opaque or masked item has a part index of 16 or more, `build()` runs a second stable
`radix_sort_u64` over the same scratch arrays, with the key's low twelve bits (those four and the depth bucket) replaced
by the high twelve bits of the part index, so the order of the first sort stays within each group; a list without such a
part keeps the one sort. Runs compare the variant, sidedness, winding, material, mesh, and whole part index. A
blended item ties on the low 24 bits of `mesh_instance::entityId` at equal layer and depth bucket, and equal keys keep
input order, so the parts of one entity keep their mesh order. They tied on the material's slot index before, which
follows upload order and slot reuse.

A live material keys on its slot index. Every id that resolves to the magenta fallback (stale, unknown, refused or
`failed_material_id()`) keys as `MAX_DRAW_KEY_INDEX`, because a released id frees its slot at once and would
otherwise merge with the live id that reuses it; the default material of an empty slot keys as
`DEFAULT_MATERIAL_DRAW_KEY_INDEX` (`MAX_DRAW_KEY_INDEX - 1`), so it never batches with live material 0 or with the
fallback (2.2; amended 2026-12-15). A mesh keys the same way in its own field: its slot index when live,
`MAX_DRAW_KEY_INDEX` when it resolves to the fallback cube.

---

## 3. Algorithms and flow

### 3.1 Frame (`renderer::render(const render_scene &scene)`)

0. Before the acquire: the scene's settings groups (`postProcess`, `shadows`, `ssao`, `antiAliasing`) are clamped
   into their ranges on the renderer's copy, so a frame the acquire then skips has still counted `settingsClamped`
   and logged its WARNs; then the anti-aliasing in effect (the `set_anti_aliasing` override, else the scene's group)
   is settled: the MSAA sample count is lowered to the largest the device supports and the renderer has not refused,
   and the pipelines of a count not built yet are created. Nothing of the frame is recorded yet, so a refused count
   never leaves a half-recorded frame, and a scene that changes the group renders the new count from its own frame on.
   The first reflected mesh requests two reversed shadow pipelines shared by all sample counts and five
   depth and colour pipelines for the chosen count. Publish a complete set together. A refusal above one
   sample takes the same path to a lower count. At one sample, clear the signs for the whole frame (2.8)
   and warn once. Retry on demand after 60 render calls to avoid up to seven driver calls per frame.
   A completed frame with a rendered view using mirrored winding rearms the warning.
1. `begin_frame`: `swapchain::acquire()` (if present; a refused acquire skips the frame, 6, and an `OUT_OF_DATE`
   refusal sets `render_stats::swapchainOutOfDate`), the frames-in-flight wait (below), reset the slot's event
   query, `timer_ring::begin_frame()`, `device.run_garbage_collection()`, open the frame command list, the
   back-buffer clear (below), `gpu_uploader.flush()` (texture/mesh/material/environment uploads and IBL bakes queued
   since the previous frame, bounded to 64 MB of payload per frame; the remainder waits).
   At most `MAX_FRAMES_IN_FLIGHT` (4, `frame_resources.h`) frames are in flight, with or without a swapchain: the
   renderer keeps one NVRHI event query per slot, set right after the slot's frame is executed (step 5), and before
   it records a frame it waits for the frame it submitted four frames earlier. A headless renderer has no swapchain
   to throttle it, and the volatile view constants and the timer ring hold four frames only. A frame skipped at the
   acquire submits nothing, so it neither waits nor takes a slot. The wait goes through
   `rhi::device::wait_for_submission` (4.1). Vulkan waits directly on the graphics queue's timeline semaphore
   for the slot's submission. D3D12 and the null device wait on the event query. A device lost before or
   during the wait makes `render()` return `DEVICE_LOST` before anything is recorded (6).
   As built, the timer ring (`timer_ring`) holds `MAX_FRAMES_IN_FLIGHT` frames and `begin_frame` resolves the
   queries of the frame four submitted frames back. It runs only for a frame that is submitted, right after that
   frame's wait, so a frame skipped at the acquire leaves the ring where it was and every command list of the frame
   it reads has left the GPU. A query that is still not ready is reset before its slot begins it again (NVRHI's
   Vulkan backend asserts that a started query is not begun) and its view loses its GPU time for that frame.
   `render_stats::passTimings` and the GPU times of `render_stats::views` are those of the frame it resolved (4.2)
   (amended 2026-12-11, code sweep A6-1, A6-2, L-port-1). As built (code sweep F374): with
   a colour from `renderer::set_back_buffer_clear` the acquired back buffer is cleared to it right after the
   command list opens, before every view and the ImGui pass (the editor clears to its theme's panel colour,
   04_editor.md 3.14); the colour is display-referred and converted to the swapchain's encoding; unset, nothing
   is cleared. The clear is `clearTextureFloat` where the back buffers can be transfer destinations
   (`rhi::swapchain::back_buffer_transfer_destination`: always on D3D12, on Vulkan when the surface offers
   `TRANSFER_DST`). Otherwise it is a render pass: `clear.hlsl`'s fullscreen triangle writes the same value from its
   16-byte push constants (`pipeline_cache::clear`, layout `clear`, built for every swapchain at
   `renderer::create`), one more draw call. The null device simulates such a surface with
   `device_desc::nullBackBufferTransferDestination = false` and reports a transfer into its back buffers as an
   error.
2. `prepare`: resolve ids through `gpu_resource_cache`, write `gpu_instance` array (job-parallel
   fill of a CPU vector, one `writeBuffer`), build `gpu_light` array per view (clamp to
   `MAX_LIGHTS_PER_VIEW`, importance = `intensity * range^2 / distance^2`), allocate shadow atlas
   tiles (3.4), compute cascades per view containing a directional shadow caster, and give each of the scene's
   game UI lists to the last prepared view that renders into its target (3.3 `ui_pass`; a list refused here is
   counted, 6). Since U1 (amended 2026-12-16) a game-picture list (`ui_draw_list::gamePicture`) whose target no
   camera view renders into gets a UI-only view of its own: a clear to opaque black, then `ui_pass`, with no 3D,
   tonemap or blit (19_ui_system.md 13.4, 13.18; `render_stats::uiOnlyViews`).
3. For each view (max `MAX_VIEWS`): frustum-cull (3.2), build draw lists, build the graph (3.3),
   `compile()`, `execute()` into the frame command list.
4. Editor builds: `imgui_renderer::render(drawData, swapchainFramebuffer)` with the `ImDrawData *` handed over
   through `renderer::set_imgui_draw_data()` by `engine::imgui_layer`, which owns the single ImGui context (R9).
5. `end_frame`: close and `executeCommandLists` (the submission id it returns is kept for the slot), set the slot's
   event query on the graphics queue, `swapchain::present()` (an `OUT_OF_DATE` refusal also sets
   `render_stats::swapchainOutOfDate`; the frame was executed either way), `transient_pool.end_frame()`, publish
   `render_stats` (amended 2026-12-11, code sweep A6-2, L-port-1).

### 3.2 Visibility
Frustum planes from `clip_from_view` and the view matrix; plane-vs-AABB with centre/extent. In a perspective view a
distance test replaces the far plane (R22, amended 2026-12-28): a box is out when its centre is further from the
camera than Far plus half the box's diagonal. That is a sphere around the box, so the answer does not depend on where
the camera looks; a long thin box is kept somewhat longer than its nearest point needs. The distance is taken from
`render_view::cameraPosition`, not from the inverted view matrix, whose rounding changes as the camera turns (amended
2026-12-29). World sprites and their selection outlines take the same test, sprite by sprite, and a run stays one draw
whichever of its sprites are out (3.9). Debug lines have no far limit in a perspective view. The matrix the GPU gets
has its far plane at infinity (`clip.z = near`, so depth is near / view depth): what the distance test keeps is drawn
whole, and depth 0 means only "nothing drawn". Code that turns depth 0 back into a point has to expect `w = 0`.
`nearFarExposure.y` is still the camera's Far. The editor's Scene view fits its automatic Far to the distance of the
furthest object in perspective. A live emitter contributes its distance plus at most 10,000 m of estimated
travel, including speed and lifetime variation, gravity, and size. `editor_camera::fit_far` adds 1% headroom
to the largest reach and clamps the result to 1,000–65,504 m. An explicit Far bypasses the fit.
`parallel_for` in chunks of
1024 instances when `meshes.size() > 2048`, otherwise serial; each job appends to its own
`small_vector`, concatenated afterwards (no atomics). Cascade culling uses 5 planes (no far plane)
so casters behind the camera still cast. Layer masks are tested first.

### 3.3 Pass list per view (declaration order = execution order; a pass whose outputs are unread and that writes no imported resource is culled)

| Pass | Type | Reads | Writes | Notes |
|---|---|---|---|---|
| `shadow_cascades` | GFX x4 | instances | `shadow_cascades` D32 array | position stream only; `ALPHA_MASK=1` draws bind stream 1 too for UV |
| `shadow_atlas` | GFX xN | instances | `shadow_atlas` D32 4096^2 | one viewport/scissor per tile |
| `depth_prepass` | GFX | instances | `depth` D32, `view_normals` RG16_SNORM (octahedral) | reverse-Z, `GreaterOrEqual` |
| `light_cull` | COMP | `depth`, lights | `tile_lists` (2 x 64 uint per tile), `tile_counts` | min/max depth per tile; list A depth-bounded (opaque), list B unbounded (blend + sprites) |
| `ssao_gtao` | COMP | `depth`, `view_normals` | `ao_half` R16F (unclamped visibility), `ao_depth_half` R16F (linear view depth) | half res |
| `ssao_blur` | COMP x2 | `ao_half` then `ao_blurred_h`, `depth` | `ao_blurred_h` R16F, then `ao_blurred` R8 | separable, depth-aware; `ssao_blur_h` keeps the unclamped mean, `ssao_blur_v` clamps it and applies `pow(ao, intensity)` |
| `forward_opaque` | GFX | shadows, lists, AO, IBL, materials | `hdr` RGBA16F (depth loaded, `Equal` test) | opaque then masked |
| `skybox` | GFX | env cubemap | `hdr` | depth `GreaterOrEqual` against far; culled without environment |
| `forward_blend` | GFX | as opaque, list B | `hdr` | back-to-front, depth test on, write off |
| `world_sprites` | GFX | world sprite and particle vertices | `hdr` | depth test without writes, sprites then alpha and additive particles |
| `debug_draw` | GFX | debug vertices | `hdr` | depth-tested lines then overlay lines |
| `exposure_histogram` | COMP | `hdr` | `histogram` 256 uint | pixels something drew into only (3.8); culled when manual exposure or `NO_POST_PROCESS`, or with neither a mesh nor a sky in the view |
| `exposure_adapt` | COMP | `histogram`, `exposure_state` (imported, persistent) | `exposure_state` | one frame of latency, accepted |
| `bloom_down[0..5]` | COMP | `hdr` / previous mip | `bloom_mip[N]` | 13-tap, Karis on mip 0, starts at half res |
| `bloom_up[4..0]` | COMP | mip N+1, mip N | mip N | 3x3 tent, additive |
| `tonemap` | GFX | `hdr`, `bloom_mip[0]`, `exposure_state` | `ldr` RGBA8_SRGB | operator by uniform; `NONE` = clamp; composites `render_view::background` by the HDR coverage and writes alpha 1 (an opaque image), or with `KEEP_COVERAGE_ALPHA` writes the coverage as alpha and composites nothing (as built, 3.8) |
| `screen_sprites` | GFX | sprite vertices | `ldr` | pixel-space ortho, y down |
| `selection_mask`, `selection_edge` | GFX | selected meshes, sprites, volume shapes, and opaque depth when available | optional R32F mask with its own depth, then the view's image | Members of one group share one silhouette. Hidden edges dim. The edge pass draws volume tints first and can run without a mask. Pipelines are built on first request. |
| `blit` | GFX | `ldr` | swapchain or `render_target` colour | culled when `ldr` is the target texture itself (an `RGBA8_SRGB` target); never for the swapchain or a headless runtime's off-screen target, both `RGBA8_UNORM` (the runtime's since U0), so a game's frame always blits (3.11, 7) |
| `ui_pass` | GFX | the view's game UI lists (vertices, indices, glyph pages and textures) | the view's target colour (display-referred: `RGBA8_UNORM` or `BGRA8_UNORM`) | as built (U0, 19_ui_system.md 13.3): only in the last view of the frame into a list's target, and only when step 2 gave it lists, so a frame without UI keeps its pass stream; one vertex and one index write per list, then per command a scissor (`ui_command_scissor`) and one draw; no depth, premultiplied blend. As built since U1 (amended 2026-12-16; 19_ui_system.md 13.1, 13.3, 13.18): the materials are SOLID, IMAGE, SDF_TEXT and COVERAGE_TEXT (DYNAMIC text: the vertex colour, its alpha times an R8 coverage page); both text materials sample with the linear sampler; an IMAGE command whose texture does not resolve draws its vertex colour and a text command whose page does not resolve draws nothing, as `soft_raster` does; a game picture no camera view renders into gets the pass in a UI-only view |

For a selected Post Process Volume, `selection_edge.hlsl` sets the view ray's default end a little
beyond the whole shape, including its fade. The extra 1% matters on a ray through the centre of a
sphere. Ending exactly on the far boundary can count only the entry and leave a paler spot in the
tint. A finite far plane limits the ray. Where opaque depth gives a surface, the ray stops just short
of it so a wall or floor on the boundary stays on the near side.

Every texture of the view's graph has the view's own size, not the target's, and the view renders from pixel (0, 0)
of them; the pass that writes the target (`blit`, or `tonemap` and `screen_sprites` into an `RGBA8_SRGB` target)
places the result at `render_view::viewport`. A view smaller than its target (split screen, a framed picture) so
shows exactly what it shows alone in a target of that size, and its light tiles, SSAO, bloom and screen sprites never
read beyond it (amended 2026-12-24, code sweep F047). Every such view renders with a depth of its own, and the
target's depth is cleared to the far plane. With FXAA it also goes through `ldr` and `blit` on an `RGBA8_SRGB` target.

`shared/light_tile.hlsli` builds the four sides of each light tile from the complete row-vector projection.
For example, the left edge requires `clip.x >= edge * clip.w`. Divide the plane's normal and offset by
the length of the normal so the signed distance and the light's radius are both in metres. This retains
lens shifts and jitter. The sides converge in perspective and stay parallel in an orthographic view.

A pure-2D scene (no meshes, no lights, no environment) allocates only `hdr`, `ldr` and the sprite
buffer; everything else is culled. With `NO_POST_PROCESS`, `hdr` is still used (sprites may exceed
1.0) but exposure is forced to 1 and the operator to `NONE`. Post-processing stays on by default for world
sprites and debug lines, which draw into `hdr` before exposure, bloom and the tonemapper; screen sprites draw after
it. A 2D project opts out per camera with `camera_component::postProcess = false`, which sets `NO_POST_PROCESS` on
its view; the Grid Sweeper build script does so (sweep F403).

### 3.4 Shadows
Cascades (`cascade_builder`): splits `lerp(uniform, logarithmic, 0.7)` over
`[near, shadows.distance]` (default 100 m). Each slice: 8 frustum corners -> bounding sphere with
radius rounded up to 1 cm; orthographic light projection sized to the sphere; translation snapped to
`2r / resolution`; depth range padded by `shadows.casterPadding` (default 50 m) toward the light so
off-screen casters stay inside. Selection in the shader by view depth with a 10% blend band. Bias =
raster `depthBias = 2`, `slopeScaledDepthBias = 2.0f` plus normal offset `1.5 texels` in the shader.
The shadow atlas uses a quadtree, 4096 × 4096 by default, with 1024, 512, and 256 pixel tiles.
Rank local shadow casters by descending `intensity * range² / max(distance², 0.01)` from the first
view's camera, breaking ties in scene order. A spot needs one tile. A point light needs all six
faces at one size or gets none.

Reserve unchanged requests at their previous coordinates. If a higher priority light would otherwise
go without a shadow, release lower priority reservations from the bottom until its minimum fits.
Try the requested size and halve down to 256. Count lights left without a shadow in
`render_stats::shadowTilesDropped`. Once all requests have had a turn, a reduced light can grow
if the larger size fits for two consecutive frames, including the space its own tiles occupy.

Shadowing views (no `SKIP_SHADOWS` or debug mode) share the union of their layer masks by default.
A view with `ISOLATED_SHADOWS` uses its own mask and stays out of that union. Draw the atlas for the
first shadowing view and redraw when the effective set of caster layers changes. Directional cascades
always use the view's own mask (F377).

Filtering (`shadows.hlsli`): `HARD` 1 comparison tap; `PCF` 16-tap
Poisson disk rotated by a per-pixel interleaved-gradient-noise angle, radius `shadows.pcfRadiusTexels`
(default 1.5); `PCSS` 16-tap blocker search -> penumbra `(dReceiver - dBlocker) * sourceRadius /
dBlocker` -> 16-tap PCF with that radius, clamped to 8 texels. The filter taps use `SampleCmpLevelZero`; the
PCSS blocker search reads the stored depths point-sampled. `shadows.hlsli` takes no texture or sampler parameter
(3.12): its includer defines four reads of the maps, `shadow_cascade_compare`, `shadow_cascade_depth`,
`shadow_atlas_compare` and `shadow_atlas_depth` (`forward_pbr.hlsl`).

Where a local light is read is `shared/shadow_lookup.hlsli`, which `shadows.hlsli` includes (as built
2026-12-09). The receiver is first pushed toward the light along its normal by `shadows.normalOffsetTexels`
texels (default 1.5; a texel spans `gpu_shadow_tile::params.w` world units per unit of distance from the light,
the same on every face of a point light). A point light's six faces are consecutive tiles in the order +X, -X,
+Y, -Y, +Z, -Z (`shadows/local_light_projection.h`, `CUBE_FACE_FORWARD` and `CUBE_FACE_UP`), each a 90 degree
perspective whose frustum is exactly the set of directions `point_light_face` picks it for: the largest axis, x
before y before z on a tie.

- The face is picked from the normal-offset point, the point the face's projection reads, so the projected
  receiver always lies inside its face's tile.
- A PCF or PCSS tap whose uv leaves the centre's face is moved to the world point at the same depth in the centre
  face's projection (`shadow_tap_position`) and read from the face that holds that point, at its own uv and
  depth. The filter continues across the cube's edges instead of reading the centre face's edge texel.
- A PCSS blocker read on a neighbouring face is converted to the reverse-Z depth the centre's face holds for it
  (`local_shadow_blocker_depth`) before the penumbra estimate.
- A spot's taps stay on its tile.
- Every atlas uv is clamped half a texel inside its tile (`atlas_uv`), so a bilinear comparison at a tile's edge
  never reads the neighbouring tile, which belongs to another face or another light.

For a point light with `PCSS`, a wide tap can reach behind the receiving surface and make a floor
shadow itself. In both the blocker search and the final filter, `point_pcss_depth` pulls the comparison
point back along the light ray to the receiver plane only when it lies behind that plane. The shading
normal defines the plane, so a normal map can tilt it. The sample coordinates stay the same.
The search and filter each use at most 16 taps.

`tests/renderer/test_shadow_lookup_reference.cpp` checks the lookup against the renderer's face matrices.
The `W5-POINT-SHADOW-SEAM` GPU case checks both the −Y/+X and −Y/−Z edges. From 32 pixels before each
edge to 64 pixels past it (7.5 cm before to 15 cm after), the largest step in the floor profile must
stay below 0.01 for `PCF`, `PCSS`, and a `HARD` shadow extending 24 cm past the edge. The original
`HARD` check stops four pixels past the edge to keep the actual shadow boundary out of the comparison.

### 3.5 BRDF (`brdf.hlsli`)
Cook-Torrance: GGX NDF, height-correlated Smith visibility, Schlick Fresnel with
`F0 = lerp(0.04, baseColour, metallic)`; Lambert diffuse scaled by `(1 - F) * (1 - metallic)`;
roughness clamped to `[0.045, 1]`. Punctual lights: `radiance = intensity / d^2` windowed by
`saturate(1 - (d / range)^4)^2`; spot cone smoothstep between cos(outer) and cos(inner); directional
`radiance = intensity` (lux). A point light with an inner range, or with `SMOOTH`, fades over
`t = saturate((d - innerRange) / (range - innerRange))` instead: `NATURAL` is
`intensity * saturate(1 - t^4)^2 / max(d, innerRange)^2`, `SMOOTH` is `intensity * (1 - smoothstep(0, 1, t))^falloff`,
and both are 0 from `range` on. Ambient: `irradianceSH9(n) * diffuseColour` and
`prefiltered.SampleLevel(r, roughness * 5) * (F0 * lut.x + lut.y)` with multiple-scattering
compensation. Material occlusion multiplies ambient only; SSAO multiplies ambient and specular
ambient. Emissive adds `emissiveFactor * emissiveStrength * emissiveTexture`. All inputs linear;
sRGB decode happens through `_SRGB` texture formats only.

### 3.6 IBL bake (`import/ibl_baker`, CPU, runs inside `environment_importer::import` on a worker; R34)
1. Equirect Radiance `.hdr` (the engine's own reader, 3.13) or JPEG XL (libjxl, any sample type converted to linear
   sRGB, PQ and HLG with 1.0 at 203 nits, 3.13), every sample read as finite and non-negative (NaN and negative as 0,
   above `MAX_ENVIRONMENT_RADIANCE`, the largest float / 2^16, as that bound, so no float sum of the bake overflows;
   finite HDR radiance below it is kept) -> 512^2 float cubemap (bilinear equirect lookup per face texel), then a
   6-level box-filtered mip chain, all integrated unclipped and stored as RGBA16F clamped to [0, 65504] last. Faces are independent, so the baker uses `job_system::parallel_for` over
   faces when a job system is available and loops inline otherwise; the output is bit-identical either way. The
   bake's own arithmetic is the same on every machine; a JPEG XL source may not be (3.13 item 6).
2. SH9 irradiance: integrate mip 4 (32^2 x 6 texels) with solid-angle weights into 27 floats.
3. GGX prefilter: 128^2 x 6 mips, importance sampling with a fixed Hammersley sequence (128 samples) and
   PDF-based source-mip selection; roughness = mip / 5. Deterministic: no clocks, no hash-map order, `float`
   math in a fixed evaluation order (the importer is a cache key, see `05_assets.md` D8).
4. `ibl_brdf_lut.hlsl`: 256^2 RG16F split-sum LUT baked once on the GPU at `renderer::create`, 1024 samples,
   device lifetime (recomputed on the null device as a no-op draw; the LUT texture still exists).
The importer writes cubemaps + SH9 into the cooked `.cenv`; loading is upload-only on every device, and the
null device produces identical draw lists and stats because nothing depends on GPU results.

### 3.7 GTAO
Half resolution. Per pixel: view position from reverse-Z depth, normal from `view_normals`, 2 slice
directions rotated by the fixed 4x4 interleaved pattern (the same in every frame, R10), 4 horizon steps per side with
world radius `ssao.radius` (default 1.0 m) projected and clamped to 128 px, thickness heuristic
`ssao.thickness` (default 0.5), cosine-weighted visibility integral, `pow(ao, ssao.intensity)`. Blur: 4-tap
depth-aware per axis. Forward shader upsamples with 4 bilinear taps weighted by depth proximity.

`shared/gtao.hlsli` projects the radius with clip W and takes the view direction towards the eye.
For perspective these are `-position.z` and `normalize(-position)`. For orthographic projection use
1 and `(0, 0, 1)`, so the same radius in metres covers the same number of pixels at every depth.

As built (2026-12-09). The estimator is `shared/gtao.hlsli`, kept in the subset `tests/renderer/hlsl_shim.h`
maps, so `tests/renderer/test_gtao_reference.cpp` compiles the code the GPU runs and checks it on analytic depth.
`ssao_gtao.hlsl` evaluates each AO texel at the full-resolution texel `2i + 1` on each axis, with that texel's own
depth and normal.

The rotation is `ordered_dither_4x4` (`shared/noise.hlsli`, a 4x4 Bayer matrix) of the AO texel alone: a fraction
of a half turn added to every slice's angle. Nothing of the frame enters it (amended 2026-12-15). The view constants
still carry the frame index, for a later temporal filter, but no shader reads it. A golden case
(`tests/golden/test_golden_scenes.cpp`) renders `ssao_only` after three and after four frames and requires the two
pictures to be equal byte for byte. It compares consecutive frames because a half-turn shift only swaps the two
slices, so frames eight apart would not show a rotation that followed the frame index.

- Angles in a slice are measured from V (surface to camera) and are positive toward the slice's +direction. The
  horizon found along +direction bounds the positive side, the one along -direction the negative side, and the
  slice axis is unit length.
- Each slice is weighted by `|V.z| / (1 - dot(V, d)^2)` for the view-space slice direction `d`: how far the slice
  plane turns around V per radian of screen angle. Its mean over the screen angles is exactly 1, so an unoccluded
  surface averages to 1 at the centre and the edges of the screen alike.
- Each horizon sample is snapped to the centre of the depth texel it falls in, so the position rebuilt there is
  that texel's own point. A sample fades toward the slice's tangent plane on its side with its distance (falloff
  radius `radius * (1 + thickness)`), so a fading occluder lowers the horizon the same way at any viewing angle. A
  step past the screen ends the search.
- The visibility is not clamped to 1, only kept non-negative: a tilted unoccluded surface exceeds 1 in some
  slices and falls below it in others. `ao_half` is `R16_FLOAT`.

The blur reads 4 consecutive texels per axis (`i - 1` to `i + 2`), so the two passes cover every 4x4 block of the
pattern once. At the texture's borders the window slides inward instead of repeating the border texel. Each tap's
linear depth is compared with the depth the centre's surface has at that tap: device depth is affine in screen
position on a plane, so the centre's device-depth gradient along the axis (taken from the side that changes less)
predicts every tap of the same plane. The tolerance is 10 % of the centre's linear depth, so the taps of a floor
receding steeply weigh alike. `ssao_blur_h` keeps the unclamped mean in `R16_FLOAT`; `ssao_blur_v` clamps it,
applies `pow(ao, ssao.intensity)` (intensity 0 turns the term off) and writes `R8_UNORM`.

### 3.8 Exposure, bloom, tonemap
Histogram over `EV100 = log2(L * 100 / 12.5)` in `[minEv100, maxEv100]` (`[-7, 16]` by default), 16x16 groups with
groupshared atomics. Until #416 the bins held log2 luminance in that range, 3 below the EV100, so the lowest EV100 a
view could get was `minEv100 + 3`; the default lower limit moved from -10 to -7 with the change, which leaves a default
project as it was. Only pixels something drew into count, those with an HDR alpha above 0, and each counts once: empty
pixels used to be metered as black, so a scene without a sky turned white as the camera moved away from it (#416). The
HDR colour is premultiplied by its coverage, so a pixel's luminance is that of `rgb / alpha`, the see-through surface's
own colour. `exposure_adapt`: mean of the 50th-90th percentile, a band at least one pixel wide - `exposureCompensation`,
clamped to `[minEv100, maxEv100]`; adaptation `lerp(prev, target, 1 - exp(-dt * speed))`, or no change when no pixel was
drawn into, with separate `adaptationSpeedUp` (3/s) and `adaptationSpeedDown` (1/s); `exposure = 1 / (1.2 * 2^EV100)`.
Manual mode writes `exposure` on the CPU, from `manualEv100 - exposureCompensation`, and culls both passes. A
compensation above 0 brightens in both modes, as on a camera: 1 doubles the brightness and -1 halves it (until #402 it
was added to the EV100, which darkened). Bloom is threshold-free (Karis average kills
fireflies), `bloomIntensity` default 0.04. `tonemap.hlsl`: `colour = hdr * exposure + bloom *
intensity`, then `tonemap_aces` (Hill fit), `tonemap_reinhard_extended(whitePoint)`,
`tonemap_agx(look)` or `NONE`, then sRGB OETF unless the target format is `_SRGB`. As built, the pass writes
linear values into an `RGBA8_SRGB` image (`ldr`, which is the target itself when the target is `RGBA8_SRGB` and a
transient otherwise, or `ldr_scene` when FXAA filters into `ldr` afterwards) and the hardware applies the OETF on
write; an `RGBA8_UNORM` target, which stores display values, gets them through the blit's `ENCODE_SRGB=1`
permutation (3.11). The final image is opaque: the HDR alpha (0 where nothing drew, the
blended coverage elsewhere, 1 under a solid surface or the sky) is the coverage by which the linearised
`render_view::background` is added after the tonemap curve (`final = tonemapped + linear(background) * (1 -
coverage)`), so the background is never exposed, bloomed or tonemapped, and alpha 1 is written. A view with
`view_flags::KEEP_COVERAGE_ALPHA` writes the saturated coverage as alpha instead and adds no background (2.3). The
three curves
are pure functions in `tonemap.hlsli` restricted to `float`, `float3`, `float3x3`, `saturate`,
`pow`, `exp2`, `log2`, `max`, `min`, `dot`, `mul`, `lerp`; `tests/renderer/hlsl_shim.h` maps those to
glm so the same file compiles natively.

**Content scale and the manual default (amended 2026-12-15).** Lights are lux (directional) and candela (point,
spot) by name, but every scene the engine makes is lit at an EV 0 scale: the default light is a point light of
intensity 10 (10 lux once directional, as stress_test's Sun is) and the golden scenes' Suns are 3.0 at an explicit
manual EV100 of 0.
`post_process_settings::manualEv100` defaults to 0 to match, so a MANUAL camera or settings override that leaves it
alone shows such a scene as authored (at the old default of 12 it drew black). A physically scaled scene, such as a
sun of about 100000 lux, uses AUTOMATIC exposure or a manual EV100 of about 12; at the default it blows out to white.

The lights are not the whole content scale. An environment's `intensity` is part of it, and so is any sun disc in its
HDR, which lights the scene without a shadow through the environment's ambient (SH9 diffuse and prefiltered
specular). With an invalid environment id the renderer draws no sky and uses grey ambient at intensity 1,
regardless of the scene's environment intensity. The feature_test sky
(`kloofendal_48d_partly_cloudy_puresky_1k.hdr` at intensity 1) puts an irradiance of about 4.7 on the ground, two
thirds of it from the HDR's sun, against its Sun light's 1.9, and its ground is 0.35 albedo. Its MainCamera therefore
sets a manual EV100 of 0.75 (#270), at which a 0.18 grey reads about sRGB 112 and the ground about 162.

AUTOMATIC and MANUAL EV 0 agree only when the metered average luminance is 0.125 (`EV100 = log2(L * 8)` is 0
there). AUTOMATIC shows a frame with a brighter average darker than MANUAL EV 0 by `log2(L / 0.125)` EV, and a frame
with a darker average brighter by the same rule (once adapted, with the same `exposureCompensation` in both modes
and inside AUTOMATIC's `[minEv100, maxEv100]` clamp). A view without a camera override, such as the editor's Scene
view, uses the scene-level settings, so it can differ from a camera whose post-process override is MANUAL.

AUTOMATIC meters a view with a mesh or a sky in it; any other view shows at exposure 1. The sky counts since #416:
before, it jumped to exposure 1 in the frame the last mesh left the view. World sprites and debug lines are metered with
the rest of the HDR image but do not switch the metering on, so in a 3D scene without a sky the ones left on screen
still jump that way. This limit stays: metering them alone would change how existing 2D games look.

### 3.9 Sprites (`sprite_batcher`, pure CPU, public for tests)
Sorts by `(space, layer, order, textureKey)`, keeping input order for equal keys, emits 4 vertices + 6 indices per
sprite into a CPU array uploaded with one `writeBuffer`, and yields
`sprite_run { space, texture, firstIndex, indexCount }`; one `drawIndexed` per run. `WORLD` vertices are world space
(quad of `size` centred on the transform); `SCREEN` vertices are pixel space, origin top-left, y down, projected with an
orthographic matrix from the viewport. Texture filter is the texture's `sampler_filter`
(`LINEAR` or `POINT` for pixel art). Capped at `MAX_SPRITES_PER_FRAME`. The build in which an overflow starts
logs a WARN that names the dropped count per space; the builds after it stay silent while they drop sprites,
whatever the count becomes, and a build that drops none arms the WARN again (R19). `dropped_count()` has every
build's count and `clear()` resets it without arming the WARN; the renderer copies the count of its own batcher
into `render_stats::spritesDropped`, once per frame and whether or not a view draws sprites. `SCREEN` sprites
(the HUD) take their slots first, `min(screen count, cap)`, and the remaining slots go to `WORLD` sprites in sort
order, so the overflow drops the front-most world sprites and UI never vanishes under a burst of world sprites
(sweep-2026-11-12 F386).

A sheet shares the texture and sort key across frames. Changing the selected cell changes the
sprite's UVs and leaves its vertex and index counts alone. See [Sprite Animation](#sprite-animation)
for the lifetime of the playback state.

`sprite::textureKey` (amended 2026-12-23, foundation sweep L-perf-2) is the low 31 bits of the texture asset's uuid hash
folded to 32 bits, which extraction fills, so sprites tied on space, layer and order stack the same way whichever GPU
slot their textures took; the key was the slot index, which follows upload order and slot reuse. Runs still split on the
GPU texture id, generation included, and on the space, so equal keys with different textures draw as separate runs. A
caller that fills `render_scene::sprites` itself gives each texture its own non-zero key to have its sprites grouped by
texture: with equal keys, the default 0 included, sprites tied on space, layer and order draw in input order, and every
texture change starts a run and costs a draw call.

A perspective view with `WORLD` sprites beyond its Far (3.2) draws runs of its own (amended 2026-12-29): the indices of
the sprites in range, in run order, are appended to the frame's index list before its one upload, which therefore
follows the preparation of the views. A view with every sprite in range draws the batcher's runs, and a frame in which
all of them do uploads the batcher's indices without a copy. The index buffer grows with the views that need a list, at
most `MAX_SPRITES_PER_FRAME` sprites for each of them.

#### Particle Simulation And Drawing

A switchable `particle_emitter_component` holds the authored settings. The engine's `particle_system`
owns one `particle_simulation` per tracked emitter and a shared `particle_history`. At `FIXED_END` on
the main thread it advances live particles before admitting births. It divides free places up to an
equal allowance per emitter, rotating the first claim on remaining places each tick. The first pass
shares space for script requests and scheduled bursts, the second for rate births. An emitter takes
requests in order before its scheduled bursts. The world limit is 16,384 live particles and the local
limit is at most 4,096. Overflows discard births. The emitter warns once until it has gone at least
one second and one configured lifetime without dropping another birth in game time.

Each admitted birth takes four draws from its emitter's random stream for inclination, azimuth, speed,
and lifetime. Rate births interpolate between fixed poses. A displacement greater than 343 metres
per second times the step duration resets the path and redirects pending calls to the current pose.
Removing or disabling the emitter, deactivating its object, or destroying the object drops its state.

With interpolation active during play, extraction samples at a lag of
`(1 - interpolationAlpha) * fixedDeltaTime`. An expired particle can still contribute at that sample
time without occupying a live slot. When a burst or script particle expires before its first eligible
sample in a running, rendered game, it can instead contribute at birth once. Rate particles and
forced steps do not get this exception. Live samples take priority. Tails and missed flashes share
remaining places in birth order up to the same frame limit, with no warning for skipped extras.

Perspective views use the radial Far limit on group bounds and on each particle's enclosing sphere. A group
crossing the limit still needs individual tests. Orthographic views use the far plane. `world_sprites`
runs after the blended meshes and draws particles after all world sprites. Alpha particles sort by view
depth, far to near, then input index. Additive particles can group by texture. Their blend adds RGB
and preserves destination alpha, so they add no surface weight for metering. Screen sprites follow
tone mapping.

### 3.10 Debug draw
`debug_draw_buffer` (in the write scene) collects `line/box/sphere/frustum/axes/grid` as
`gpu_debug_vertex` pairs into two lists (depth-tested, overlay). Timed entries (`durationSeconds >
0`) live in `debug_draw::timed_entries` owned by the engine's `debug_draw` facade, which calls
`tick(deltaSeconds)` and `append_to(render_scene&)` each frame; the facade guards its lists with a
mutex because physics and scripting may call it from jobs. The renderer uploads one vertex array
per frame and issues two `draw` calls.

Timed shapes (amended 2026-12-23, foundation sweep A7-3) share a budget of `MAX_DEBUG_VERTICES` in each list: the facade
counts the vertices its timed entries hold in the depth-tested and in the overlay list, and a call that would take
either past the limit is refused whole and counted in `debug_draw_stats::timedShapesDropped`. One `WARN` is logged when
dropping starts (R19), after the mutex is released, since a log sink may draw; a `tick` arms it again when nothing was
refused since the last one and both lists are at most half full, so a frame without a fixed step, which submits nothing,
does not repeat it. Expiry and `clear()` give the space back, and a shape with no vertices adds no entry. Timed shapes
had no limit before; only the output lists had.

### 3.11 ImGui backend
`imgui_renderer::create(rhi::device&, rhi::shader_library&)` builds the pipeline (`imgui.hlsl`,
premultiplied alpha, scissor, no depth), sets `ImGuiBackendFlags_RendererHasTextures`, and keeps a
`slot_map<imgui_texture>`; `ImTextureID` is the slot key. `render(ImDrawData *drawData,
nvrhi::IFramebuffer *target, nvrhi::ICommandList &commandList)`: for every `ImTextureData` in
`drawData->Textures` whose status is not `ImTextureStatus_OK`, handle `WantCreate` (create RGBA8
texture, upload, `SetTexID`, `SetStatus(OK)`), `WantUpdates` (upload `UpdateRect`),
`WantDestroy` (release once `UnusedFrames > 0`, `SetTexID(ImTextureID_Invalid)`,
`SetStatus(Destroyed)`); then write vertices/indices with `writeBuffer`, set projection via push
constants, and per `ImDrawCmd` set scissor + binding set and `drawIndexed`. `register_texture(
gpu_texture_id) -> ImTextureID` exposes render-target colour textures to the editor viewport. A target's
colour id is stable across `resize_render_target`: the resize waits for the GPU, points the id's cache entry at
the new texture (`gpu_resource_cache::replace_external_texture`) and retires the replacement's id, so the handle
the viewport registered once follows every panel resize (sweep-2026-11-12 F385).
A registered texture is sampled with its own filter (amended 2026-12-23, #183): the resolver answers an
`imgui_sampled_texture`, the texture and whether it is `POINT`, and the binding set takes the point or the linear
sampler by it, from the next frame on when the filter changes. A resolver that answers the texture alone samples
linearly, as render targets and the font atlas do. A texture that is not uploaded yet draws the font atlas, so whoever
registers one asks `is_texture_ready` first (amended 2026-12-24, #183). Shutdown destroys everything in
`ImGui::GetPlatformIO().Textures`. ImGuizmo needs nothing extra.

As built (code sweep F400, decision B): the editor's swapchain is `RGBA8_UNORM`, so ImGui's display-referred
vertex colours land as authored and blend in sRGB space. Since U0 (19_ui_system.md 13.3) the runtime's swapchain and a
headless runtime's off-screen target are `RGBA8_UNORM` too, so the game UI's colours land the same way. A draw whose
resolved texture samples as linear values (`display_encoding.h` `texture_samples_linear`: an `*_SRGB` texture such
as a render target's colour, decoded to linear by the sampler, or a float one such as an `RGBA16_FLOAT` target or an
HDR texture) sets a flag in the push constants (now 32 bytes) and `imgui.hlsl` encodes the texel to sRGB; the font
atlas and UNORM textures pass through, and on an sRGB target nothing is converted. An `RGBA8_UNORM` render target
therefore holds display values:
`read_back` and ImGui show it right, a sprite sampling it as linear colour would encode it twice, so a target meant
for a sprite uses `RGBA8_SRGB` or a float format (`render_target_desc::colourFormat`). Everything else the renderer writes into an `RGBA8_UNORM` target goes through the `blit`
pass's `ENCODE_SRGB=1` permutation (the tonemapper writes its `RGBA8_SRGB` LDR first), so the back buffer never
holds linear values. The backend declares itself (`BackendRendererName`, `RendererHasVtxOffset`) in a context
created after it through `attach_to_current_context()`, which `engine::imgui_layer` calls on attach.

### 3.12 Shader build (`cmake/ConjureShaders.cmake`)

```cmake
conjure_add_shaders(
  TARGET conjure_shaders
  OUTPUT_DIR ${CMAKE_BINARY_DIR}/shaders
  INCLUDE_DIRS ${CMAKE_SOURCE_DIR}/engine/shaders/shared
  SHADERS
    "forward_pbr.hlsl;vs_main;vertex;"
    "forward_pbr.hlsl;ps_main;pixel;ALPHA_MASK=0,1"
    "depth_prepass.hlsl;vs_main;vertex;"
    "depth_prepass.hlsl;ps_main;pixel;ALPHA_MASK=0,1"
    "shadow_depth.hlsl;vs_main;vertex;"
    "shadow_depth.hlsl;ps_main;pixel;ALPHA_MASK=1"
    "light_cull.hlsl;cs_main;compute;"
    ...
)
```

Each entry is `source;entry;stage;defines`, `defines` being a `|`-separated list of `NAME=v1,v2`
axes whose cartesian product is enumerated. Per permutation two custom commands run:

- DXIL (Windows, `CONJURE_RHI_D3D12`): `dxc -T <vs|ps|cs>_6_5 -E <entry> -HV 2018 -Zpr -WX
  -D CONJURE_D3D12=1 -D<defines> -I <include dirs> -Fo <out>.dxil` plus `-Zi -Qembed_debug` in
  Debug/Development and `-O3` otherwise, followed by a second invocation with `-MF <out>.d` for the
  depfile: dxc 1.8 treats `-MF` as a dependency-only mode and compiles nothing in that run (wave 2
  integration, `cmake/ConjureShaders.cmake`).
- SPIR-V (`CONJURE_RHI_VULKAN`), glslang default: `glslang -D -S <vert|frag|comp> -e <entry> -V
  --target-env vulkan1.2 --hlsl-iomap --auto-map-locations --shift-texture-binding 0
  --shift-sampler-binding 128 --shift-ubo-binding 256 --shift-uav-binding 384
  --shift-ssbo-binding 0 -DCONJURE_VULKAN=1 -DCONJURE_GLSLANG=1 -D<defines> -I<include dirs>
  --depfile <out>.d -o <out>.spv` (`-g` in Debug; no optimisation flag in any configuration, because the
  fetched glslang is built with `ENABLE_OPT OFF` and `-Os` fails with "optimizer not linked"; the driver
  optimises the SPIR-V when it builds the pipeline). With `CONJURE_SPIRV_COMPILER=dxc` the equivalent
  is `dxc -spirv -fspv-target-env=vulkan1.2 -fvk-t-shift 0 all -fvk-s-shift 128 all -fvk-b-shift 256
  all -fvk-u-shift 384 all`.

The shifts equal NVRHI's default `VulkanBindingOffsets` (t=0, s=128, b=256, u=384); read-only
`StructuredBuffer` (SSBO class in glslang) shares the texture offset 0, which is where NVRHI binds
`StructuredBuffer_SRV`. Register `spaceN` is descriptor set N (`registerSpaceIsDescriptorSet =
true` everywhere). NVRHI's Vulkan backend flips Y via a negative viewport height, so shaders never
invert Y. Mesh pipelines use counterclockwise fronts (`frontCounterClockwise = true`) except for
reflected one-sided draws (2.8), which set it to false. Shaders are written to the HLSL 2018 subset both compilers accept: no templates, no wave
intrinsics, no 16-bit types, no `enum class`. Three more rules hold for every shader (as built 2026-12-09,
all in `shared/common.hlsli` or forced by the glslang build):

- Matrices are read row by row. `common.hlsli` declares `#pragma pack_matrix(row_major)` when
  `CONJURE_D3D12` or `CONJURE_VULKAN` is defined. The pragma must come before the first matrix declaration,
  which is why every shader reaches its matrices through `common.hlsli`. dxc's `-Zpr` (on the DXIL and the
  `dxc -spirv` command lines) already did this, so DXIL is unchanged. glslang has no
  `-Zpr` and read every buffer matrix with HLSL's column-major default, the transpose of what D3D12 sees, so
  every perspective vertex left the clip volume on Vulkan. The glm matrices are uploaded verbatim (column-major
  memory), arrive transposed and transform as `mul(vector, matrix)` (2.5).
- Push constants are declared as `CONJURE_PUSH_CONSTANTS(draw_constants, b1) { ... };`. The function-like
  macro expands to `cbuffer name : register(slot, space0)` under `CONJURE_D3D12` (root constants through
  NVRHI) and to `[[vk::push_constant]] cbuffer name` with no register under `CONJURE_VULKAN`: a push-constant
  block has no descriptor binding, and `--hlsl-iomap` would give a registered block one, which SPIR-V for
  Vulkan does not allow (VUID-StandaloneSpirv-DescriptorSet-06491).
- No texture or sampler is passed to a function. Without its optimizer glslang stores such a parameter into a
  function-local variable, which Vulkan SPIR-V does not allow (VUID-StandaloneSpirv-OpTypeImage-06924) and only
  the optimizer's legalisation would remove. Shared code reaches its resources through functions the includer
  defines instead (`shadows.hlsli`, 3.4). `CONJURE_GLSLANG`, defined on glslang's command line only, covers the
  one read the sources still shape for glslang: `forward_pbr.hlsl` reads the shadow maps' stored depths through
  a second declaration of the same binding (`[[vk::binding]]` with the slots `mesh_pass.hlsli` names). dxc
  `-spirv` legalises on its own and compiles what D3D12 does.

`tests/renderer/test_shader_asset.cpp` scans every SPIR-V blob of the built index for the three: no matrix
member decorated `RowMajor` (SPIR-V names HLSL's row-by-row layout `ColMajor`), no `Binding` or `DescriptorSet`
on a push-constant variable, and no store through a pointer to an image, a sampler or a sampled image.

The function writes `index.json` entries `{ name, entry, stage, defines, dxil, spirv, sourceHash }` and makes
`conjure_shaders` a dependency of `conjure_renderer` and its tests. Missing compilers: `dxc` from the Windows
SDK or a fetched DXC release; `glslang` via FetchContent pinned to the last tag that ships the HLSL front-end.

The `SHADERS` list of `engine/shaders/CMakeLists.txt` says what is compiled. What the renderer loads is
the second and last list, `shader_asset`'s built-in table (R18): one `shader_program_desc` per program
permutation, resolved by `pipeline_cache` and `imgui_renderer` through
`engine/src/renderer/shader_program_loader.h` (`resolve_built_in_program` = `find_built_in` + `validate`,
then `create_program_shader` per stage). A permutation added to CMake and not to the table fails
`test_shader_asset` (the index holds more entries than the table's stages plus the rhi module's
fullscreen-triangle pair); one added to the table and not to CMake fails the same file's `validate` case
and, once a pipeline variant or the ImGui backend resolves it, `renderer::create` with `SHADER_NOT_FOUND`;
a table entry nothing resolves fails `test_pipeline_cache` (sweep-2026-11-12 F395).

### 3.13 Source image decoding (`import/image_loader`, `import/jpeg_xl_*`)

`detail::decode_rgba8` and `detail::decode_hdr_rgb` are the only decoders of source images; `texture_asset::decode`,
the texture importer, glTF images and `equirect_image::decode_hdr` all go through them. A file is routed by its
signature, never its name: JPEG XL (ISO/IEC 18181; `JxlSignatureCheck`, codestream `FF 0A` or the container's
signature box) goes to libjxl, a Radiance `.hdr` (a first line `#?RADIANCE` or `#?RGBE`, the test stb_image
applies) to the engine's own reader in `image_loader.cpp`, everything else to stb_image (PNG, JPEG, TGA, BMP, GIF).

The Radiance reader (as built 2026-12-09) replaces stb_image's because GCC 15 at `-O2` and above miscompiles the
flat-scanline loop of `stbi__hdr_load`: jump threading leaves the loop after the first row, so an uncompressed
file decoded to its first row followed by uninitialised memory, and two bakes of one file differed. The reader
takes the header and scanline formats stb_image takes and converts the
same way (mantissa x 2^(exponent - 136), black for exponent 0; every product is exact in a float), so a file
stb_image read correctly decodes to the same floats on every platform:

- The header lines up to the first empty one must include `FORMAT=32-bit_rle_rgbe`; the others (comments,
  `EXPOSURE`, ...) are skipped. The resolution line must be `-Y <height> +X <width>`, the only orientation
  stb_image reads.
- Each scanline is run-length or flat, decided per scanline as Radiance's own reader does. stb_image reads every
  later scanline as flat once the first one is (at widths 8 to 32767), so it mangles a file that mixes both; the
  one difference is a later flat scanline that starts with the non-normalised pixel `2, 2, <128`, which this
  reader takes as a run-length marker.
- The size limit (`texture_asset::MAX_DIMENSION`, `INVALID_ARGUMENT`) and a data-size floor (the fewest bytes the
  scanlines of that width can take, else `DECODE_FAILED`) are checked before the pixels are allocated.
- A truncated file, a run-length scanline of another width and a run that is empty or longer than its scanline
  fail with `DECODE_FAILED`, instead of being read past the end or filled with unread bytes.
- `decode_rgba8` reduces the floats as stb_image reduces HDR: each channel to the power 1/2.2, times 255,
  rounded half up and clamped, alpha opaque.

The build defines `STBI_NO_HDR` in `third_party/src/stb_impl.c`. Both renderer decode paths dispatch
Radiance to the engine reader before reaching stb_image. The floating-point conversion of other
formats through `stbi_loadf_from_memory` remains available. `core::image::load_png` checks the PNG
signature before calling stb_image.

The JPEG XL path (`conjure/renderer/jpeg_xl.h` for the public encoder and signature check):

1. Before any frame is decoded (`INVALID_ARGUMENT`; input above 2 GiB is refused first, as for stb): the basic info
   against `texture_asset::MAX_DIMENSION` and at most 16 extra channels, and every layer against `MAX_DIMENSION` in a
   header-only pass (coalescing off). While it decodes, libjxl's allocations count against a budget of 32 MiB, 8 MiB
   for each of the 16 threads it may run on (counted inline too, so the limit does not depend on the workers) and 64
   bytes per sample of the image, which bounds reference-only frames, frame state and the ICC profile; a refused
   allocation fails the decode with `INVALID_ARGUMENT` naming the limit.
2. Colour: an `SRGB` texture asks libjxl for sRGB (grey for a grey file) through skcms, libjxl's default CMS, so
   Display P3, linear and ICC-tagged files convert; a file already in sRGB is not touched, so 8-bit sRGB
   decodes bit-exact. A `LINEAR` texture is data and keeps the file's own encoding: nothing happens for a lossless
   file; a lossy (XYB) one is rendered into its original encoded profile, or, when the original is an ICC profile
   (libjxl stops on an internal check when asked to render XYB into one), decoded to linear sRGB floats and
   converted to the ICC profile through the CMS interface. The HDR path asks for linear sRGB floats. PQ and HLG
   (display light, decoded by libjxl with 1.0 at the file's intensity target) are rescaled so that 1.0 is 203 nits,
   BT.2408's reference white: the HDR path keeps values above 1, an `SRGB` texture clips at 1 and applies the sRGB
   curve, a `LINEAR` one keeps the signal.
3. Colour and alpha deeper than 8 bits (judged separately) are decoded to 16 bits and keep the high byte, which is
   stb's reduction of a 16-bit PNG, and 8-bit colour beside them is rounded; orientation is applied; premultiplied
   alpha is divided out in the encoding the file stores, before any colour conversion (libjxl's own division runs
   after its colour stages, so it divides only when no conversion follows, chosen by the header pass because libjxl
   takes the option only before it starts; otherwise the engine divides float output and converts afterwards through
   the CMS interface); a missing alpha reads 255; grey fills RGB. A file that ends before the data its headers
   announce fails as truncated, any other libjxl error as corrupt (both `DECODE_FAILED`).
4. The first displayed frame of an animation is kept; later frames are skipped at their image-out event and
   counted for one WARN.
5. libjxl allocates through `core::memory::tracked_allocate` (a `JxlMemoryManager`, 16-byte aligned like malloc)
   and runs on `core::jobs` when a job system with workers is given (a `JxlParallelRunner` that splits each range
   into one contiguous task per thread, 16 at most, and passes the task index as libjxl's thread id); otherwise
   single-threaded. The output does not depend on the worker count, nor does the memory limit (item 1): a decode on
   workers only adds a few MB for each thread with work, so only a file needing within that of its limit can decode
   inline and be refused on workers. libjxl's `jxl_threads` is not linked.
6. Determinism across machines. A decode gives the same bytes on every run and with any worker count (tested). On
   another x64 CPU it gives the same bytes when no CPU-dependent arithmetic runs: a lossless file output in the
   encoding it stores (an sRGB file as `SRGB`, any lossless file as `LINEAR`, a linear-sRGB file on the HDR path),
   whose samples libjxl's output stage scales, dithers and rounds well clear of a rounding boundary. The same bytes
   are expected, not guaranteed, when skcms alone converts the file (between primaries or through ICC profiles, with
   no PQ or HLG side and no sRGB-linear pair of the same primaries), as skcms's code paths avoid fused multiply-add
   by its source, and when libjxl divides 8-bit premultiplied colour: its write stage is correctly rounded operation
   by operation, which only a compiler that fuses its scale with its dither (GCC may) changes, and only for a sample
   on a rounding boundary. libjxl's own kernels are dispatched per CPU at run time (Highway's
   `HWY_DYNAMIC_DISPATCH`), and Highway's `MulAdd` is fused on AVX2 and a separate multiply and add on SSE4. Every
   lossy (VarDCT, XYB) decode, and every conversion with a PQ or HLG side whatever the primaries or between sRGB and
   linear with the same primaries, may therefore come out a rounding step apart on another CPU: `JxlCmsInit`
   (`jxl_cms.cc`) applies those transfer functions itself (`ExtraTF`, and HLG's OOTF) in dispatched code, whether
   libjxl's pipeline or the engine's own conversion after its division calls the CMS interface. An HDR sky from
   such a file (in sRGB, PQ or HLG, premultiplied or not) keeps R13 on one machine but its `.cenv` may differ
   between machines; nothing tests a decode under two Highway targets.

   Proposal to keep R13 for JPEG XL skies (not implemented, in order of preference):
   - Transfer functions in the engine. The HDR path asks libjxl for float output in the file's own encoding (a
     lossless file then comes out as stored, with no Highway arithmetic) and converts to linear sRGB in engine code:
     sRGB, PQ and HLG (with its OOTF) to linear in scalar functions, then a change of primaries through skcms between
     linear profiles, which takes no `ExtraTF`. Every lossless sky leaves libjxl's dispatched code at the cost of one
     more pass over the image; lossy skies still depend on Highway's inverse transforms and XYB stage.
   - Lossless sources. The environment importer logs a WARN for a lossy JPEG XL sky (`uses_original_profile` false),
     and the API page asks for lossless skies. No decoder change; with the first item it covers every sky that needs
     to match across machines.
   - Static Highway dispatch as a build option. Highway compiled with `HWY_COMPILE_ONLY_STATIC` and the baseline
     x64 target runs the same code on every x64 CPU, lossy files included, but decodes everywhere (textures, glTF
     images, the encoder) slower by about the AVX2 speed-up; an option for builds that cook for several machines,
     not the default.

   Whichever lands needs a test that decodes one file under two Highway targets (`hwy::SetSupportedTargetsForTest`
   behind a codec test hook, since tests never include Highway's headers) and compares the bytes.

libjxl is linked in every configuration: the runtime imports textures when it runs a project from its sources
(`assets_subsystem` builds the asset database whenever the project is not cooked), so a Distribution runtime
without the decoder would refuse `.jxl` sources a Development one imports.

---

## 4. Public API

All headers: `#pragma once`, Conjure + standard includes only, `/// <summary>` on public methods.

**Thumbnails** (amended 2026-12-24, #183). `texture_asset::read_preview(file, offset, side)` makes a small square
picture from a cooked `.ctex` blob in a file. It reads the smallest level whose shorter side has at least `side` texels,
and only the heads of the levels before it. It takes that level's middle square, or the first one at the left or the top
where the middle is transparent all over, and builds mips of its own. The texture's filter is kept where the picture is
smaller than `side`, so pixel art keeps its edges when it is enlarged; any other picture is filtered linearly. Only
RGBA8 textures, and levels of at most 16 MiB (`MAX_PREVIEW_READ_BYTES`), else `UNSUPPORTED`.

### 4.1 `engine/include/conjure/rhi/`

| Header | Contents |
|---|---|
| `log_category.h` | `CONJURE_LOG_CATEGORY_RHI` |
| `backend.h` | `enum class graphics_backend : std::uint8_t { NULL_DEVICE, D3D12, VULKAN }`, `struct device_capabilities` |
| `device.h` | `struct device_desc`, `class device` |
| `swapchain.h` | `struct swapchain_desc`, `class swapchain` |
| `texture_format.h` | `enum class texture_format : std::uint8_t` (UNKNOWN, R8_UNORM, RG8_UNORM, RGBA8_UNORM, RGBA8_SRGB, BGRA8_SRGB, RG16_SNORM, RGBA16_SNORM, R16_FLOAT, RG16_FLOAT, RGBA16_FLOAT, R32_FLOAT, RG32_FLOAT, RGB32_FLOAT, RGBA32_FLOAT, R32_UINT, R11G11B10_FLOAT, D32_FLOAT, BC1_SRGB, BC5_UNORM, BC7_SRGB, BGRA8_UNORM), `bytes_per_pixel()`, `is_depth()`, `is_srgb()`, `is_compressed()`. `BGRA8_UNORM` is the UNORM partner of `BGRA8_SRGB` that Vulkan surfaces offer; it is appended after `BC7_SRGB`, so every earlier value keeps its number (amended 2026-12-11, code sweep F013) |
| `shader_library.h` | `struct shader_key`, `struct shader_blob`, `enum class shader_stage : std::uint8_t { VERTEX, PIXEL, COMPUTE }`, `class shader_library` |

```cpp
namespace nvrhi {
    class IDevice;
    class IEventQuery;
    class ITexture;
}

namespace conjure::rhi {

    struct device_desc {
        graphics_backend backend = graphics_backend::NULL_DEVICE;
        bool enableDebugLayer = false;             // D3D12 debug layer / Vulkan validation layers
        bool enableGpuValidation = false;
        std::uint32_t adapterIndex = 0;
        bool preferSoftwareAdapter = false;        // WARP (D3D12) / VK_DRIVER_FILES ICD (Vulkan); golden tests, area H
        native_window window = {};                 // platform::window::native_handle() copied field for field
                                                   // (native_window.h; rhi never includes platform); NONE = headless
    };

    struct device_capabilities {
        graphics_backend backend = graphics_backend::NULL_DEVICE;
        std::string adapterName = "";
        std::uint32_t maxTextureDimension2d = 16384;
        std::uint64_t dedicatedVideoMemoryBytes = 0;
        bool computeQueue = false;
        bool timerQueries = false;
    };

    class device {
        private:
            struct impl;
            std::unique_ptr<impl> mImpl = nullptr;

        public:
            device();
            ~device();

        public:
            /// <summary>
            /// Creates the NVRHI device for the requested backend. Fails with error::UNSUPPORTED when the
            /// backend is not compiled in and error::DEVICE_CREATION_FAILED when the API refuses.
            /// </summary>
            [[nodiscard]] static core::result<std::unique_ptr<device>> create(const device_desc &desc);

            [[nodiscard]] graphics_backend backend() const noexcept;
            [[nodiscard]] const device_capabilities &capabilities() const noexcept;

            /// <summary>True once the API reported device removal; the owner must recreate everything.</summary>
            [[nodiscard]] bool is_lost() const noexcept;

            /// <summary>Non-owning NVRHI device for in-engine modules. Never exposed to game code.</summary>
            [[nodiscard]] nvrhi::IDevice *native_device() const noexcept;

            void run_garbage_collection();      // does nothing once is_lost()
            void wait_idle();

            /// <summary>
            /// Blocks until the graphics-queue submission 'submissionId' (executeCommandLists' return value; 0 is
            /// none) has finished on the GPU. D3D12 and the null device wait on 'query', an event query set right
            /// after that submission. Vulkan waits on the queue's timeline semaphore. A loss before or during
            /// the wait marks the device lost and returns rhi_error::DEVICE_LOST. This bounds the renderer's
            /// frames in flight (3.1 step 1).
            /// </summary>
            [[nodiscard]] core::result<void> wait_for_submission(std::uint64_t submissionId, nvrhi::IEventQuery &query);
    };

    struct swapchain_desc {
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t bufferCount = 3;
        texture_format format = texture_format::RGBA8_SRGB;
        bool vsync = true;
    };

    class swapchain {
        private:
            struct impl;
            std::unique_ptr<impl> mImpl = nullptr;

        public:
            swapchain();
            ~swapchain();

        public:
            [[nodiscard]] static core::result<std::unique_ptr<swapchain>> create(
              device &device,
              const native_window &window,        // the engine copies window.native_handle() into it (wave 4)
              const swapchain_desc &desc
            );

            /// <summary>Acquires the next back buffer. Fails with error::DEVICE_LOST or error::OUT_OF_DATE.</summary>
            [[nodiscard]] core::result<std::uint32_t> acquire();
            [[nodiscard]] core::result<void> present();
            [[nodiscard]] core::result<void> resize(std::uint32_t width, std::uint32_t height);
            [[nodiscard]] nvrhi::ITexture *back_buffer(std::uint32_t index) const noexcept;
            [[nodiscard]] std::uint32_t buffer_count() const noexcept;
            [[nodiscard]] std::uint32_t current_index() const noexcept;

            /// <summary>
            /// True when the back buffers accept transfers (clearTextureFloat, copies): always on D3D12, on Vulkan
            /// when the surface offered TRANSFER_DST (as built, code sweep F374 review).
            /// </summary>
            [[nodiscard]] bool back_buffer_transfer_destination() const noexcept;
    };

    struct shader_key {
        std::string_view name = "";        // "forward_pbr"
        std::string_view entry = "";       // "ps_main"
        std::string_view defines = "";     // "ALPHA_MASK=1" (axis order as declared in CMake, '|' separated)
    };

    class shader_library {
        private:
            struct impl;
            std::unique_ptr<impl> mImpl = nullptr;

        public:
            shader_library();
            ~shader_library();

        public:
            /// <summary>Opens shaders/index.json and selects the blob set for the device's backend.</summary>
            [[nodiscard]] static core::result<std::unique_ptr<shader_library>> open(
              device &device,
              const std::filesystem::path &shaderDirectory
            );

            /// <summary>Returns the compiled blob, loading it lazily. Fails with error::NOT_FOUND; never null.</summary>
            [[nodiscard]] core::result<shader_blob> get(const shader_key &key);

            /// <summary>Re-reads index.json and drops cached blobs (development hot reload).</summary>
            [[nodiscard]] core::result<void> reload();
    };
}
```

`device::wait_for_submission` bounds the renderer's frames in flight (3.1 step 1). The Vulkan backend reads
the raw semaphore wait result so it can report a loss that occurs while waiting. Once the device is lost,
`run_garbage_collection` does nothing. If the final `waitForIdle` fails, the device or Vulkan swapchain
marks the device lost and skips collection during teardown (code sweep A5-1, A6-2).

The device can disappear between the initial poll and a queue operation. Conjure builds NVRHI with
`third_party/src/nvrhi/vulkan_queue.cpp` (#255). On `VK_ERROR_DEVICE_LOST` a timeline read, semaphore wait
or sparse bind reports removal through the callback. A failed poll or wait returns false. The queue keeps
its last confirmed completion, so collection cannot retire work on the strength of a failed read. A failed
poll before a wait ends the operation immediately. A timeout alone leaves the device usable.

`shader_blob { std::span<const std::byte> bytes; shader_stage stage; }` is valid until `reload()`.
Backend selection: `D3D12` on Windows by default, `VULKAN` elsewhere; the engine falls back to the
next compiled backend and finally `NULL_DEVICE` in headless mode.

### 4.2 `engine/include/conjure/renderer/`

| Header | Contents |
|---|---|
| `log_category.h` | `CONJURE_LOG_CATEGORY_RENDERER` |
| `limits.h` | constants from 2.1 |
| `gpu_ids.h` | `gpu_mesh_id`, `gpu_texture_id`, `gpu_material_id`, `gpu_environment_id`, `render_target_id`, `failed_material_id()` (2.2) |
| `camera.h` | `enum class projection_type : std::uint8_t { PERSPECTIVE, ORTHOGRAPHIC }`, `struct camera`, projection helpers |
| `light.h` | `light_type`, `light_attenuation`, `shadow_filter`, `struct light` |
| `render_settings.h` | `enum class tonemap_operator : std::uint8_t { ACES_FITTED, REINHARD_EXTENDED, AGX, NONE }`, `enum class exposure_mode : std::uint8_t { AUTOMATIC, MANUAL }`, `struct post_process_settings`, `struct shadow_settings`, `struct ssao_settings`, `struct anti_aliasing_settings`, `struct environment_settings` |
| `render_scene.h` | `mesh_instance`, `view_flags`, `view_debug_mode`, `outline_member`, `selection_outline`, `render_view`, `render_scene`, `class render_scene_pair` |
| `render_target.h` | `struct render_target_desc { math::uvec2 size; rhi::texture_format colourFormat = RGBA8_SRGB; bool withDepth = true; }`, `class render_target` |
| `renderer.h` | `struct renderer_desc`, `struct render_stats`, `class renderer` |
| `mesh_asset.h` | `enum class tangent_generation : std::uint8_t { FROM_UVS, FROM_NORMAL }` (R20), `struct mesh_streams`, `struct submesh`, `class mesh_asset` (`cpu_geometry()` keeps positions + indices in Debug/Development for the editor's CPU picking, R11) |
| `texture_asset.h` | `enum class texture_colour_space : std::uint8_t { SRGB, LINEAR }`, `enum class sampler_filter : std::uint8_t { LINEAR, POINT }`, `struct texture_mip`, `class texture_asset` |
| `material_asset.h` | `enum class alpha_mode : std::uint8_t { SOLID, MASK, BLEND }` (`SOLID` is glTF's `OPAQUE`, a Windows macro name, CONVENTIONS 3), `struct material_desc`, `class material_asset` |
| `environment_asset.h` | `using sh9 = std::array<math::vec3, 9>;`, `class environment_asset`, `MAX_ENVIRONMENT_RADIANCE` |
| `shader_asset.h` | `struct shader_program_desc { std::string name, vertexEntry, pixelEntry, computeEntry, pixelDefines, vertexDefines; }`, `class shader_asset` (v1: built-in programs only: `built_in_programs()` is the list the renderer loads (R18), `find_built_in(name, pixelDefines, vertexDefines)`, `validate(rhi::shader_library&)`) |
| `model_asset.h` | `struct model_node`, `class model_asset` (glTF node tree that `scene` turns into a prefab) |
| `gltf_importer.h` | `enum class model_collision : u8 { NONE, EXACT, SIMPLIFIED }`, `gltf_collision_cooker`, `struct gltf_import_options`, `struct gltf_import_result`, `class gltf_importer`, `class gltf_asset_importer` |
| `components.h` | `mesh_renderer_component`, `sprite_component`, `camera_component`, `light_component`, `environment_component`, `render_settings_component`, `post_process_component`, `sprite_animation_component`, `sprite_playback`, `sprite_playbacks`, `particle_emitter_component`, and `register_components()` |
| `sprite_sheet.h` | `sprite_grid`, `sprite_clip`, and `sprite_sheet` |
| `particles.h` | `particle_request`, `particle_history`, `particle_simulation`, `particle_reach()`, and `MAX_WORLD_PARTICLES` |
| `debug_draw.h` | `struct debug_vertex`, `class debug_draw_buffer`, `class debug_draw` (facade with timed entries) |
| `sprite_batch.h` | `sprite_space`, `struct sprite`, `struct sprite_vertex`, `struct sprite_run`, `class sprite_batcher` |
| `ui_draw_list.h` | as built (U0, 19_ui_system.md 13.1-13.3): `enum class ui_material`, `struct ui_vertex`, `struct ui_draw_command`, `struct ui_draw_list`, `UI_MAX_EDGE_GAIN`, `ui_target_is_display_referred`, `ui_command_scissor` (`render_scene::add_ui_list` / `ui_lists` fill and read the scene's lists); since U1 `ui_material::COVERAGE_TEXT` and `ui_draw_list::gamePicture` (19_ui_system.md 13.1, 13.4) |
| `imgui_renderer.h` | `class imgui_renderer` (`#if !CONJURE_DISTRIBUTION`; forward-declares `ImDrawData`) |

```cpp
namespace conjure::renderer {

    struct camera {
        projection_type projection = projection_type::PERSPECTIVE;
        float verticalFovRadians = 1.0471976f;    // 60 degrees
        float orthographicHeight = 10.0f;         // world units visible vertically
        float nearPlane = 0.1f;
        float farPlane = 1000.0f;                 // perspective: a distance from the camera (R22)
    };

    /// <summary>Reverse-Z projection: near maps to depth 1, far to depth 0, for both projection types.</summary>
    [[nodiscard]] math::mat4 clip_from_view(const camera &camera, float aspectRatio) noexcept;
    [[nodiscard]] math::frustum frustum_from_clip(const math::mat4 &clipFromWorld) noexcept;
    [[nodiscard]] math::ray ray_from_viewport(
      const camera &camera,
      const math::mat4 &worldFromView,
      math::vec2 viewportUv,
      f32 aspectRatio                      // viewport width over height (a non-square viewport cannot be unprojected without it)
    ) noexcept;

    struct renderer_desc {
        rhi::device *device = nullptr;            // non-owning, must outlive the renderer
        rhi::swapchain *swapchain = nullptr;      // null = headless (views must target render targets)
        rhi::shader_library *shaders = nullptr;   // non-owning
        core::jobs::job_system *jobs = nullptr;   // null = serial culling/sorting (R30)
        std::uint32_t cascadeResolution = 2048;
        std::uint32_t atlasResolution = 4096;
        bool enableImGui = true;                  // ignored in Distribution
    };

    // render_stats: std::uint32_t viewsRendered, viewsSkipped, passesExecuted, passesCulled, drawCalls,
    // instancesDrawn, instancesCulled, trianglesDrawn, lightsRendered, lightsDropped, shadowTilesAllocated,
    // shadowTilesDropped, spritesDrawn, spritesDropped (R19), uploadsCompleted, fallbacksUsed,
    // transientTexturesLive, transientTexturesCreated;
    // as built (U0, 19_ui_system.md 13.3): uiListsDrawn (lists ui_pass drew), uiListsRefused (6: a target that is
    // not display-referred, no view into the target, 2^32 UI vertices or indices or more in one view, a UI pipeline
    // or buffer the device refused), uiCommandsRefused (6); drawCalls counts every draw of the frame, the game UI's
    // and ImGui's included, and trianglesDrawn includes the game UI's triangles (not ImGui's);
    // as built (U1, 19_ui_system.md 13.18): uiOnlyViews (game pictures no camera view rendered into, each given
    // one UI-only view; not counted in viewsRendered or views);
    // std::uint64_t uploadBytes;
    // core::small_vector<const char *, MAX_VIEWS * MAX_PASSES_PER_VIEW> passNames (executed, in order);
    // core::small_vector<pass_timing, 48> passTimings (name + GPU milliseconds, Development builds).
    // As built: passTimings are read four submitted frames back, after render() has waited for that frame to leave
    // the GPU (the timer ring holds MAX_FRAMES_IN_FLIGHT = 4 frames; a frame skipped at the acquire does not count;
    // 3.1 step 1), so they and the GPU times of views (core::small_vector<view_stats, MAX_VIEWS>: each rendered
    // view's target, draw calls and the GPU time of the passes timed into that target) describe that frame; a view
    // loses its GPU time only to a pass of its own that went untimed. bool backBufferCleared reports the
    // set_back_buffer_clear clear (3.1 step 1). bool swapchainOutOfDate: the swapchain refused this frame's acquire
    // or present with rhi_error::OUT_OF_DATE ("resize and try again"); the engine's frame loop answers it with a
    // resize to the window's framebuffer size in its next frame, after the event pump (06_engine_loop.md 6), and a
    // host that drives render() itself calls resize_swapchain. Nothing else would resize: no window event comes when
    // the surface changes at the same size (amended 2026-12-11, code sweep A6-1, L-port-1).

    class renderer {
        private:
            struct impl;
            std::unique_ptr<impl> mImpl = nullptr;

        public:
            renderer();
            ~renderer();

        public:
            /// <summary>
            /// Creates the initial pipelines, binding layouts, fallback resources, and BRDF LUT. A missing
            /// shader permutation fails creation with error::SHADER_NOT_FOUND naming the key. A reflected
            /// mesh requests the reversed winding pipelines on first use.
            /// </summary>
            [[nodiscard]] static core::result<std::unique_ptr<renderer>> create(const renderer_desc &desc);

            /// <summary>
            /// Queues an upload; safe from any thread. The payload bytes are copied into the upload record at
            /// enqueue time, so the caller has no lifetime obligation (R10). Called by the engine's
            /// renderer_subsystem from asset_manager LOADED / RELOADED events; release_* from UNLOADED.
            /// </summary>
            [[nodiscard]] gpu_mesh_id upload_mesh(assets::asset_id id, const mesh_asset &mesh);
            [[nodiscard]] gpu_texture_id upload_texture(assets::asset_id id, const texture_asset &texture);
            [[nodiscard]] gpu_material_id upload_material(assets::asset_id id, const material_asset &material);
            [[nodiscard]] gpu_environment_id upload_environment(assets::asset_id id, const environment_asset &env);

            /// <summary>As built (U0, 19_ui_system.md 13.2): a page of the game UI's glyphs, width x height bytes,
            /// uploaded whole as an R8_UNORM texture with one mip (bilinear, clamped edges); an SDF_TEXT command
            /// draws nothing until it is ready. Uploaded again under the same asset id it keeps the id: the same
            /// size is rewritten in place, a new size replaces the texture. A size of 0, past
            /// texture_asset::MAX_DIMENSION or not matching the bytes is refused with a WARN and an invalid id.
            /// Any thread.</summary>
            [[nodiscard]] gpu_texture_id upload_glyph_page(
              const assets::asset_id &id, u32 width, u32 height, std::span<const std::byte> pixels);
            void release_mesh(gpu_mesh_id id);
            void release_texture(gpu_texture_id id);
            void release_material(gpu_material_id id);
            void release_environment(gpu_environment_id id);

            /// <summary>Returns the gpu id previously uploaded for the asset, or an invalid id.</summary>
            [[nodiscard]] gpu_mesh_id find_mesh(assets::asset_id id) const noexcept;
            [[nodiscard]] gpu_texture_id find_texture(assets::asset_id id) const noexcept;
            /// <summary>True once the texture's upload has run (amended 2026-12-24, #183).</summary>
            [[nodiscard]] bool is_texture_ready(gpu_texture_id id) const noexcept;
            [[nodiscard]] gpu_material_id find_material(assets::asset_id id) const noexcept;
            [[nodiscard]] gpu_environment_id find_environment(assets::asset_id id) const noexcept;

            [[nodiscard]] core::result<render_target_id> create_render_target(const render_target_desc &desc);
            [[nodiscard]] core::result<void> resize_render_target(render_target_id id, math::uvec2 size);
            void destroy_render_target(render_target_id id);
            [[nodiscard]] render_target *get_render_target(render_target_id id) noexcept;

            /// <summary>Clears the write slot of the owned render_scene_pair and returns it for EXTRACT (R8).</summary>
            [[nodiscard]] render_scene &begin_extract();

            /// <summary>Appends the views queued by submit_view(), then swaps the pair; the extracted scene is
            /// immutable from here on.</summary>
            void end_extract();

            /// <summary>Queues a view no scene camera stands for (the editor's viewport camera, a screenshot):
            /// the next end_extract() appends it to the extracted scene, for one frame per call. Views render
            /// in order and before the ImGui pass, so a panel shows a target the frame it was drawn (code
            /// sweep F104).</summary>
            void submit_view(const render_view &view);

            /// <summary>Renders the last extracted scene: render(pair.read()). Main/render thread only.</summary>
            [[nodiscard]] core::result<void> render_frame();

            /// <summary>Renders one scene. Render thread only. Fails only with rhi_error::DEVICE_LOST. At most
            /// MAX_FRAMES_IN_FLIGHT (4) frames are in flight, with or without a swapchain: before it records, a
            /// frame waits for the frame submitted four frames earlier (3.1 step 1). A swapchain that answers
            /// OUT_OF_DATE sets render_stats::swapchainOutOfDate.</summary>
            [[nodiscard]] core::result<void> render(const render_scene &scene);

            /// <summary>Resizes the swapchain: waits for the GPU, drops the framebuffers over the back buffers,
            /// then swapchain::resize. The engine calls it for a framebuffer resize and to answer
            /// render_stats::swapchainOutOfDate (code sweep F044: a swapchain cannot recreate buffers that are
            /// still referenced).</summary>
            [[nodiscard]] core::result<void> resize_swapchain(math::uvec2 size);

            /// <summary>Device loss: stops recording and drops GPU mirrors; the engine then quits (R8).</summary>
            void on_device_lost();

            /// <summary>Editor builds: draw data produced by engine::imgui_layer, consumed in step 4 of 3.1 (R9).</summary>
            void set_imgui_draw_data(ImDrawData *drawData) noexcept;

            /// <summary>Registers this module's asset types and importers; called by the engine's renderer_subsystem.
            /// 'cookCollision' gives the glTF importer its Collision choice (model collision, below).</summary>
            [[nodiscard]] static core::result<void> register_asset_types(
              assets::asset_type_registry &types, assets::importer_registry &importers,
              core::jobs::job_system *jobs = nullptr, gltf_collision_cooker cookCollision = nullptr);

            /// <summary>Synchronous readback (waits for idle). Used for screenshots and the AI agent.</summary>
            [[nodiscard]] core::result<core::image> read_back(render_target_id target);

            [[nodiscard]] const render_stats &stats() const noexcept;
            [[nodiscard]] imgui_renderer *imgui() noexcept;     // null in Distribution or when disabled
    };

    class gltf_importer {
        public:
            gltf_importer();
            ~gltf_importer();

        public:
            /// <summary>
            /// Imports .gltf/.glb into CPU assets. Missing, damaged, or unsupported images leave slots empty
            /// and warn. Other input errors, including missing geometry buffers, still fail the import.
            /// </summary>
            [[nodiscard]] core::result<gltf_import_result> import(
              const std::filesystem::path &sourcePath,
              const gltf_import_options &options
            ) const;
    };
}
```

`material_desc` carries the glTF factors with glTF defaults (`baseColourFactor` 1, `emissiveFactor` 0,
`emissiveStrength` 1, `metallicFactor` 1, `roughnessFactor` 1, `normalScale` 1, `occlusionStrength` 1,
`alphaCutoff` 0.5, `alphaMode` OPAQUE, `doubleSided` false, `unlit` false) and five
`assets::asset_ref<texture_asset>` slots (base colour, metallic-roughness, normal, occlusion,
emissive). `gltf_import_options { bool generateTangents = true; float scale = 1.0f; bool importCameras
= false; bool importLights = true; model_collision collision = NONE; }` (`generateTangents`: R20; `collision`: below).
`gltf_import_result` holds the meshes, materials, decoded textures, node tree, sub-asset paths, and
warnings. Each missing, unsupported, or damaged picture produces one warning per glTF texture and
leaves its material slots at `INVALID_INDEX`. `materialTextures` indexes the packed `textures` vector.
The parallel `textureSubPaths` keeps each original `texture/<index>` key even if an earlier texture
failed. Reimport after repair reuses the reserved id, so existing references resolve again.
An I/O failure such as a locked file still fails the import and keeps the last good model. The watcher
logs each warning with the source path, suppressing repeats already reported for the same inputs.

glTF mapping: node -> `model_node` (TRS or matrix decomposed); primitive -> one `submesh`
(triangles, strips and fans triangulated, points/lines rejected with `error::UNSUPPORTED`);
attributes POSITION, NORMAL, TANGENT, TEXCOORD_0, TEXCOORD_1, COLOR_0 (missing normals computed
flat per face, the tangents of a primitive without TANGENT via UV derivatives + Gram-Schmidt, or from the
normal alone when `generateTangents` is `false`, with a warning for a mesh on which a normal map is drawn
with such tangents (R20), missing colours white); indices
widened to `R32_UINT`; `pbrMetallicRoughness` -> `material_desc` 1:1 (metallic in B, roughness in G
as glTF defines, no swizzle, occlusion in R); `normalTexture.scale`, `occlusionTexture.strength`,
`emissiveFactor`, `KHR_materials_emissive_strength`, `alphaMode/alphaCutoff/doubleSided`,
`KHR_materials_unlit` -> `unlit`, `KHR_lights_punctual` -> `model_node::light` (a point or spot light without
`range`, infinite in glTF, gets `sqrt(intensity / GLTF_LIGHT_RANGE_CUTOFF)`, where `intensity / d^2` falls to
0.01 lux, about 32 m for 10 cd, clamped to `[GLTF_MIN_LIGHT_RANGE, GLTF_MAX_LIGHT_RANGE]` = [0.1, 100] m because
the range is also the shadow far plane, the importance weight and the light-culling extent; a warning names it;
fixed at import, so a later intensity change does not move it; directional lights ignore range; sweep-2026-11-12
F392); base colour and emissive textures import as `SRGB`, all others `LINEAR`; samplers map to
`LINEAR`/`POINT` + wrap mode on the texture asset (`wrapS`; a sampler whose `wrapT` differs warns, since
`.ctex` holds one wrap mode); skins, animations, `KHR_texture_transform` warn and skip. Any change to the
importer's output bumps `GLTF_IMPORTER_VERSION`. Version 2 introduced the derived light range. Since version 3,
`generateTangents = false` builds tangents from the normal alone and lets a primitive keep its TANGENT when
others of its mesh have none (R20). Version 4 added material slot matching and version 5 added numbered parts.
Version 6 changes picture handling and the mip filter (2.6).

**Whole meshes and material slots.** The importer keeps the version 4 whole mesh at `mesh/<i>` for saved
references. Primitive `p` below `MAX_MATERIAL_SLOTS` takes slot `p`, even for a repeated material, so each slot
can carry its own override. A later primitive first tries the last slot, then the first matching slot.
Two absent materials match. With no match the whole mesh uses slot 7.

**Model parts.** Version 5 splits a mesh when the whole mesh would substitute a material. Part 1 stays on the
authored node with the first eight slots and all later matches. The other primitives share slots by source
material in first-use order, eight slots per part. A missing material can have its own slot. Each extra part
gets an identity child named after the node with ` part 2`, ` part 3`, and so on. Lights and cameras stay on
the authored node. All occurrences share one set of part meshes. Each triangle appears in one part. The
mesh-wide choices for missing attributes and tangents apply before splitting, and each part gets its own bounds.

Append the meshes after all whole meshes, in compact mesh index and then part number order. Append children
after all authored nodes. The key `mesh/<i>/part/<n>` starts at part 1. A re-export keeps each id by that key,
including a retired part's reservation. Reordering source meshes can change which mesh occupies an index.
The editor checks the same ordered paths when creating a prefab (13_scene.md 3.13).

The limit is 32 parts per mesh, including part 1. If the mesh needs more, emit only the whole mesh and warn
once about the first substitution, naming both materials and the slot (`Materials [7]`). The tangent warning
(R20) follows the material the model actually draws.

**Model collision.** The `collision` option (`none`, `exact`, `simplified`) also cooks each whole mesh, never a part,
into a `conjure.physics.collision_mesh` asset at `collision/<i>`. The renderer doesn't know physics: the engine passes
a `gltf_collision_cooker` to `register_asset_types` in builds with physics, and without one the choice is greyed out
and an import that asks for it fails. The cooker welds the vertices that seams split and drops triangles with no area.
A mesh with no usable triangle left gets no shape and a warning; with `exact`, a mesh that lost some gets a warning with
the count. `exact` and `simplified` cook the same data. The generated prefab decides: a Mesh Collider for `exact`, a
Convex Collider for `simplified`, on every node with a mesh (`13_scene.md` 3.13 has the exceptions). An id once issued keeps its data when the choice goes back
to `none`, so placed copies keep their shape.

`components.h` holds plain structs registered with `core::reflect` through
`register_components()`; the renderer does not depend on `ecs`. The engine's `renderer_subsystem` registers them
as ECS components (the `CONJURE_COMPONENT` name specialisations live in `engine/src/engine/subsystems/renderer_components.h`) and owns the
`engine.render_bounds` (SYNC; with or without a renderer, it keeps `scene::local_bounds` equal to the loaded mesh
asset's bounds), `engine.render_sync` (SYNC) and `engine.render_extract` (EXTRACT) systems (R7).
`mesh_renderer_component` (`asset_ref<mesh_asset> mesh`, `std::array<asset_ref<material_asset>, MAX_MATERIAL_SLOTS>
materials`, `layerMask = 1`, `castsShadows = true`, `receivesShadows = true`, `colour = 1`); `sprite_component`
(`asset_ref<texture_asset> texture`, `uvRect`, `colour`, `size`, `space`, `layer`, `order`, same
defaults as `sprite`); `camera_component` (`camera cameraData`, `layerMask = 0xFFFFFFFFu`,
`priority = 0`, `isMain = true`, `postProcess = true`); `light_component` (`light lightData`);
`environment_component` (`asset_ref<environment_asset> environment`, `intensity = 1.0f`,
`rotationRadians = 0.0f`). The engine's extraction system maps these 1:1 onto the `render_scene`
structs (2.3), resolving asset refs to gpu ids through `renderer::find_*`. It takes the first active environment it
finds and renders one camera, the one `engine::find_main_camera` names. `render_settings_component` replaces groups of
the project's rendering settings for the scene, and `post_process_component` for the view of the camera it sits on.

Every one of these seven components can be switched off on its entity (`ecs::component_flags::SWITCHABLE`, `01_ecs.md`), and
then adds nothing to the picture: `find_main_camera` moves on to the next camera, and a camera whose `post_process` is
off has the scene's settings. A mesh renderer that is off keeps its `scene::local_bounds` up to date.

#### Sprite Animation

`sprite_animation_component` stores 24 bytes of authored data per object. The frame and clip
are string IDs. Speed is a multiplier from 0 to 16, and looping is a switch.
The renderer subsystem keeps a separate `sprite_playback` per animated entity in `sprite_playbacks`.
The key includes the entity generation, so reusing a slot cannot revive the old clock. An on/off
switch transfers the clock between the component and its off tag. Removing the component or
unloading the scene drops the entry.

`engine.sprite_animation` runs in `SYNC` on the main thread, even while paused or without a rendering
device. It resolves names with zero elapsed time on frames without simulation. A changed selection
or explicit restart starts a clip at its first frame. The last play request before sync decides the
clip. A reload of that clip preserves playback if its first and last frame numbers still match.
Warnings group failures by texture, selected name, frame or clip, and cause. Extraction reads the
clock or resolves the authored pose directly if the object arrived after sync. A missing name
falls back to `sprite_component::uvRect`.

### 4.3 Files

```
engine/include/conjure/rhi/{log_category,backend,device,swapchain,texture_format,shader_library}.h
engine/src/rhi/{device,swapchain,shader_library,message_callback,texture_format}.cpp  README.md
engine/src/rhi/backends/{d3d12,vulkan}/{device,swapchain}_<backend>.{h,cpp}
engine/src/rhi/backends/null/{null_device,null_resources,null_command_list,null_swapchain}.{h,cpp}
engine/include/conjure/renderer/<4.2 table>
engine/src/renderer/{renderer,render_graph,pass_builder,transient_pool,framebuffer_cache,pipeline_cache,
  shader_program_loader,binding_layouts,gpu_types,gpu_uploader,gpu_resource_cache,draw_list_builder,culling,
  render_target,timer_ring,render_scene,camera,debug_draw,sprite_batcher}.{h,cpp}  warn_latch.h  README.md
engine/src/renderer/passes/<one .h/.cpp per pass row in 3.3>   shadows/{cascade_builder,shadow_atlas_allocator}
engine/src/renderer/{imgui/imgui_renderer,import/{gltf_importer,tangent_generator,image_loader,mip_generator,
  ibl_baker},assets/<one .cpp per asset header>}
engine/shaders/shared/{common,gpu_types,brdf,shadows,tonemap,colour,noise,octahedral}.hlsli
engine/shaders/<one .hlsl per pass in 3.3 + imgui + ibl_brdf_lut>
engine/shaders/CMakeLists.txt   cmake/ConjureShaders.cmake
tests/rhi/*.cpp  tests/renderer/*.cpp  tests/renderer/hlsl_shim.h
tests/renderer/fixtures/{quad.gltf,box_textured.glb,alpha_mask.gltf,strips.gltf,small.hdr,checker.png}
```

CMake: `conjure_add_module(rhi SOURCES ... PUBLIC_DEPS conjure_core conjure_platform PRIVATE_DEPS
conjure::thirdparty::nvrhi [nvrhi_d3d12] [nvrhi_vk])`; `conjure_add_module(renderer SOURCES ...
PUBLIC_DEPS conjure_core conjure_rhi conjure_assets PRIVATE_DEPS conjure::thirdparty::nvrhi
conjure::thirdparty::cgltf conjure::thirdparty::stb conjure::thirdparty::jxl conjure::thirdparty::imgui)`;
`add_dependencies(conjure_renderer conjure_shaders)`.

---

## 5. Threading and ownership

- **Render thread** (main thread in v1; area F may move it): `rhi::device` creation, `swapchain`,
  `renderer::create/render/destroy`, `imgui_renderer`, every NVRHI object creation, all command
  recording. `render()` asserts the owner thread in Debug.
- **Any thread**: `renderer::upload_*` / `release_*` push `{assetId, owned payload bytes, generation}` onto
  a mutex-guarded queue and return a pre-allocated id immediately (the slot is created under the
  same mutex). Payload bytes are copied at enqueue time, so no caller lifetime rule exists (R10);
  `render_stats::uploadsCompleted` is informational. A mutex guards the `debug_draw` facade.
  Call `find_*` on the render thread. These lookups take the cache mutex to read the id map.
  Extraction runs on the main thread or on jobs synchronised by the engine before `render()`.
- **Jobs inside `render()`**: culling, sort-key generation, `gpu_instance` fill, sprite batching
  write into pre-sized arrays over disjoint ranges via `core::jobs::parallel_for`; the render thread
  joins before recording. Nothing touches NVRHI from a job.
- **Ownership**: the engine `application` owns `rhi::device`, `rhi::swapchain`, `rhi::shader_library` and
  the `renderer` (which owns its `render_scene_pair`, R8), destroyed in reverse order (the renderer asserts its device is
  still alive in its destructor and calls `wait_idle()` first). `renderer::impl` owns every
  `nvrhi::*Handle` (intrusive `RefCountPtr`), the pools and caches. CPU assets are owned by the
  assets module and GPU mirrors by `gpu_resource_cache`. **Clarified 2026-12-29.** A release stamps
  the last upload flush frame N. Collection keeps the deferred references through N + `bufferCount + 1`
  and drops them at the first collection on or after N + `bufferCount + 2`. Without a swapchain
  the delay is three and the earliest collection that drops them is N + 4.
  Users receive `asset_ref<T>` and gpu ids, never raw GPU handles.

---

## 6. Failure handling

| Situation | Behaviour |
|---|---|
| Backend not compiled in / API refuses | `device::create` -> `error::UNSUPPORTED` / `error::DEVICE_CREATION_FAILED` with the backend message; engine tries the next backend, then `NULL_DEVICE` in headless mode. On Vulkan the API also refuses when no device offers Vulkan 1.3 with `dynamicRendering` and `synchronization2`, or the driver withholds a recording entry point (R27). |
| Device removed (`DXGI_ERROR_DEVICE_REMOVED` or `VK_ERROR_DEVICE_LOST`) during acquire, present, resize, submission, a queue operation or a wait. The backend can also detect removal by polling `GetDeviceRemovedReason` on D3D12 or the graphics queue's timeline semaphore on Vulkan. | `device::is_lost()` becomes true. `swapchain::present` and `renderer::render` return `rhi_error::DEVICE_LOST`, including a loss during the frames-in-flight wait (3.1 step 1). The engine logs the loss, calls `renderer::on_device_lost()` to stop recording and drop GPU mirrors, and quits with `exit_code::DEVICE_LOST`. Further collection stops, including at teardown after a failed `waitForIdle` (4.1). Device recreation and re-upload are deferred to v2 (R8, `06_engine_loop.md` 6, code sweep A5-1, A5-2, A6-2). |
| Missing shader / permutation / pipeline creation failure | `renderer::create` fails with `error::SHADER_NOT_FOUND` or `error::PIPELINE_CREATION_FAILED` naming the key. A program is looked up in `shader_asset`'s table and validated whole before one of its shaders is created (R18), so the key named is the first stage of that program the library's index lacks. Nothing is lazily created at frame time. |
| glTF parse error, missing buffer, bad accessor, non-triangle topology | `gltf_importer::import` -> `error_code::PARSE_FAILURE` / `error_code::NOT_FOUND` / `error_code::UNSUPPORTED`; unknown extensions are `warnings`, never failures, and so is a mesh imported with `generateTangents = false` whose lit material has a normal texture (R20). |
| Texture decode failure, zero-sized image, > `maxTextureDimension2d` | `texture_asset::load_from_file` -> `error::DECODE_FAILED` / `error::INVALID_ARGUMENT`. |
| Stale or invalid gpu id in `render_scene` | Fallback object + `WARN` once per id for the first 1024 such ids of a renderer, never armed again; `render_stats::fallbacksUsed` counts every frame. |
| An empty material slot (the null `gpu_material_id`), or one whose material is still loading or waiting for its upload (2.2) | Not a failure: the default grey material draws it, with no `WARN` and no `fallbacksUsed` count (amended 2026-12-15). |
| A material slot whose asset failed to load, is not loaded, is unknown to the asset database or is not a material (`failed_material_id()`), or whose material the device refused to build (2.2) | The magenta fallback material, counted in `fallbacksUsed` every frame. The engine logs one `WARN` each time a material asset fails to load; the cache logs one `WARN` per renderer for all `failed_material_id()` draws; a refused build logs an `ERROR` at its upload (amended 2026-12-15). |
| More than `MAX_VIEWS`, `MAX_LIGHTS_PER_VIEW`, `MAX_SPRITES_PER_FRAME` | Clamped by order / importance / sort order. `WARN` when the overflow starts, silent while it lasts whatever the count does, armed again by a frame within the budget (R19); no assert. Every frame counts: `render_stats::viewsSkipped`, `lightsDropped` (summed over the prepared views), `spritesDropped`. The light budget is looked at when a view is prepared, so a frame that prepares none neither starts nor ends that overflow. |
| More than `MAX_DEBUG_VERTICES` in a frame's debug list (`debug_draw_buffer`) | The vertices are refused and counted in `debug_draw_buffer::dropped_count()`; nothing is logged and nothing asserts. |
| A timed shape (`debug_draw`, a duration above 0) that would take the timed vertices of its depth-tested or overlay list past `MAX_DEBUG_VERTICES` (3.10) | The whole call is refused and counted in `debug_draw_stats::timedShapesDropped`; one `WARN` when dropping starts (R19), and none again until a frame without refusals ends with both lists at most half full; nothing asserts (amended 2026-12-23). |
| A view names a render target the renderer does not know (destroyed, or never created by it) | The view is skipped and counted in `viewsSkipped` every frame. `WARN` per view index when it starts; a frame in which the view at that index names a known target or the swapchain arms it again (R19). The state belongs to the index: another unknown id at the same index is the same problem, and a frame whose scene has no view at the index leaves it as it was. Views beyond `MAX_VIEWS` are never looked at. |
| A view targets the swapchain of a headless renderer | Skipped and counted in `viewsSkipped` every frame; `WARN` once per renderer, not armed again when the scene stops and later resumes doing so (not part of R19). |
| A view's camera is one `clip_from_view` would reject | Rendered with the camera clamped; `WARN` per view index until a view drawn at that index has a valid camera again (sweep-2026-11-12 F052; the per-index latch of R19). A view skipped for its target is not drawn, so it leaves the camera warning of its index as it was. |
| `swapchain::acquire` refuses without device loss (`OUT_OF_DATE`, `PRESENT_FAILED`) | The frame is skipped: nothing is recorded or submitted (it takes no frames-in-flight slot and leaves the timer ring where it was), `viewsSkipped` is the scene's view count and `render()` succeeds. `OUT_OF_DATE` also sets `render_stats::swapchainOutOfDate`, which the engine answers with a resize in its next frame (`06_engine_loop.md` 6). `WARN` naming the frame and the error when it starts; the next acquire that succeeds arms it again (R19). A skipped frame looks at no other condition, so every other warning stays as it was. (Amended 2026-12-11, code sweep A6-1, L-port-1.) |
| `swapchain::present` refuses without device loss | The frame was recorded and executed; `render()` succeeds. `OUT_OF_DATE` sets `render_stats::swapchainOutOfDate`, as at the acquire. `WARN` when it starts; the next present that succeeds arms it again (R19). A frame skipped at the acquire does not present and leaves this warning as it was. (Amended 2026-12-11, code sweep L-port-1.) |
| A game UI list (`render_scene::add_ui_list`) whose target is not display-referred (`ui_target_is_display_referred`: not `RGBA8_UNORM` or `BGRA8_UNORM`), that no view of the frame renders into, or that would take one view past 2^32 UI vertices or indices; a UI pipeline or UI buffer the device refuses (as built, U0, 19_ui_system.md 13.3, 13.8) | The list is not drawn and counts in `render_stats::uiListsRefused` every frame; one `WARN` per condition when it starts, armed again by a frame without it (R19); the format warning names `renderer_error::UI_TARGET_NOT_DISPLAY_REFERRED`, which is never returned. A command with an index range past its list, an index past the list's vertices, an unknown material or an SDF edge gain that is negative, not finite or `UI_MAX_EDGE_GAIN` or more is refused on its own and counted in `uiCommandsRefused` (the same latch rule), so the rest of the list draws; an `SDF_TEXT` or `COVERAGE_TEXT` command whose glyph page is not ready draws nothing. Since U1 (amended 2026-12-16, 19_ui_system.md 13.18) a game-picture list whose target no camera view renders into is not refused: it gets a UI-only view; one whose target is not display-referred still gets that view, cleared, and is refused with the format warning. |
| Shadow atlas exhausted | Least important lights render unshadowed; `shadowTilesDropped` counts them. |
| Upload budget exceeded in a frame | Remaining uploads wait for the next frame; the asset keeps its fallback until then, except a material, which draws the default material meanwhile (2.2). |
| Graph validation (read before write, write to an unknown resource, missing depth target for a depth-tested pass) | `CONJURE_ASSERT` in Debug; in Development/Distribution the pass is skipped and `ERROR` logged once. |
| Readback on the null device | Zero-filled `core::image` of the right size; never an error. |
| NVRHI validation / runtime messages | `message_callback` routes `Info/Warning/Error` to `CONJURE_LOG_*(RHI, ...)`. Each `Error` matching `Device Removed!` exactly (`NVRHI_DEVICE_REMOVED_MESSAGE`) marks the device lost. Only the first such report per device writes a log line, even if a poll marked it lost earlier. A quoted substring does not count. Any `Fatal` message still marks the device lost and logs its own error (code sweep A5-2, #255). |

No frame-time path returns an error other than `render()` on device loss; everything else is
clamped and logged, so a bad scene never aborts a frame.

---

## 7. Headless and null behaviour

- `renderer_desc::swapchain == nullptr`: no swapchain; every `render_view` must target a
  `render_target` (views targeting the swapchain are skipped with a `WARN`). With a real backend this
  is the editor's `--headless --exec` screenshot path (`read_back`), and a headless runtime with an off-screen size
  (`06_engine_loop.md` 2.3), whose cameras draw into its off-screen target. As built (U0, LD17): that target is
  `RGBA8_UNORM` with depth, the swapchain's format, so the frame goes through the same tonemap and blit as on a
  window and the game UI can draw into it; its read-back still holds sRGB-encoded bytes, because the blit encodes
  them.
- `graphics_backend::NULL_DEVICE`: `null_device` implements every `nvrhi::IDevice` method, storing
  descriptors and returning valid handles; `queryFeatureSupport` returns true for `ComputeQueue`,
  `CopyQueue`, `ConstantBufferRanges`, `DeferredCommandLists`, `VirtualResources` and
  `WaveLaneCountMinMax` (`Feature::TimerQueries` does not exist in the pinned NVRHI; timer queries
  are created and read as objects, `getTimerQueryTime` returns 0); `executeCommandLists` returns
  incrementing fence values; `mapStagingTexture` returns zero-filled memory. `null_swapchain` has `bufferCount`
  stub textures and `acquire` cycles indices; created on a device whose `device_desc::nullBackBufferTransferDestination`
  is false, it simulates a Vulkan surface without `TRANSFER_DST`: `back_buffer_transfer_destination()` is false and
  the null command list reports a clear, copy, resolve or texture write into its back buffers as an error.
  `null_device::stats()` exposes `rhi::null_device_stats` (resource creations by type, command-list submissions,
  draws, dispatches, debug-marker pass names, the last float clear colour and push constant bytes) for area H's
  recorder-style assertions.
- On the null device the entire CPU path (extraction contract, uploads, id resolution, culling,
  cascades, atlas allocation, sorting, batching, graph compile/cull, pipeline creation from real
  compiled blobs, exposure math, glTF import, CPU IBL bake) runs identically and `render_stats` is
  fully populated; tests assert on it.
- `conjure_renderer_tests` depends on `conjure_shaders` so `index.json` and the blobs exist; the
  null device validates blob presence (non-empty) but does not parse DXIL/SPIR-V.

---

## 8. Integration points

**Needs** (cross-area; see assumptions list at the end)

- `core`: `result<T>`/`error` (every `error::X` in this document denotes `rhi_error::X` or `renderer_error::X`,
  each module's own `enum class` behind its `make_error`, R30), `log`, `CONJURE_ASSERT/VERIFY`,
  `math` (`vec2/3/4`, `uvec2`, `mat3/4`, `transform`, `aabb`, `frustum`, `ray`, `urect`),
  `slot_map`, `small_vector`, `radix_sort_u64`, `jobs::job_system::parallel_for`, `memory::frame_allocator`,
  `json`, `vfs`, `image` (RGBA8 CPU image used by `read_back`), `reflect` for component registration.
- `platform`: `window::native_handle()` (opaque per-OS struct: HWND, X11/Wayland, NSWindow),
  `window::required_vulkan_instance_extensions()` and `window::create_vulkan_surface(void *instance,
  void **outSurface)` wrapping `glfwGetRequiredInstanceExtensions` / `glfwCreateWindowSurface` with
  opaque pointers (no Vulkan headers in `platform`), `framebuffer_resized` event.
- `assets`: `asset_id` (uuid), `asset_ref<T>`, `asset_type_registry`, `importer_registry`
  (`renderer::register_asset_types` registers `gltf_importer` for `.gltf/.glb`, `texture_importer` for
  `.png/.jpg/.jpeg/.tga/.bmp/.jxl`, `material_importer` for `.cmat`, `environment_importer` for `.hdr` -> `.cenv`; the engine's
  `renderer_subsystem` calls it), cooked pack reader/writer (renderer defines payloads `.cmesh`, `.ctex`,
  `.cmat` json, `.cenv`, `.cmodel`), `asset_manager` events: the renderer's loaders are CPU-only (`load_cpu`
  decodes, `finalise` is trivial) and the engine's `renderer_subsystem` calls `upload_*` on LOADED/RELOADED
  (same `asset_id`; the renderer swaps the GPU mirror and bumps the generation) and `release_*` on UNLOADED (R10).
- `scene` (wave 3): `render_world_transform` per entity for extraction (`06_engine_loop.md` 3.2); prefab
  instantiation from `model_asset`.
- `engine` (wave 4): owns device/swapchain/shader_library/renderer; registers the renderer component types into
  the ECS (R7); owns `engine.render_bounds` (SYNC, `MAIN_THREAD | RUNS_WHILE_PAUSED`, added with or without a
  renderer: adds or rewrites `scene::local_bounds` from the loaded mesh asset's bounds, removes it while the mesh
  reference is null, not loaded or without valid bounds, and once the mesh renderer goes removes only the bounds it
  wrote) and, only when a renderer exists, `engine.render_sync` (SYNC) and `engine.render_extract` (EXTRACT,
  `MAIN_THREAD`: queries `(render_world_transform, mesh_renderer_component)` etc., an instance's world bounds from
  its `local_bounds`, else the mesh asset's, else a unit box, `camera_component` -> `render_view` with aspect from
  the target, `light_component` -> `light`,
  `environment_component` -> `environment_settings`, debug draw `append_to`); runs
  `begin_extract -> EXTRACT -> end_extract -> render_frame -> stats`, resize, and the device-loss shutdown (R8).
- `editor`: viewport `render_target` + synchronous `read_back` for `view.screenshot` (R12),
  `imgui_renderer::register_texture` for the viewport image, `mesh_asset::cpu_geometry()` for CPU picking (R11),
  gizmo rays via `ray_from_viewport`, profiler panel reading `render_stats`. The ImGui context is owned by
  `engine::imgui_layer`, not by this module (R9).

**Offers**: `render_scene` contract; `renderer::upload_*/find_*` for every GPU asset type;
`render_target` + `read_back` for the editor viewport and the AI agent's screenshots;
`imgui_renderer`; `debug_draw` for physics/navigation/editor; `sprite_batcher` and components for
`bindings` (C#); `render_stats` for the profiler; importers for area E; `conjure_add_shaders()`
reusable by game modules for their own compute shaders.

---

## 9. Implementation plan (ordered; each step lands with its tests and compiles warning-free)

1. **rhi/texture_format + backend + log_category**: enums, `bytes_per_pixel`, NVRHI format mapping table in `src/rhi/texture_format.cpp`.
2. **rhi/null backend**: `null_device`, `null_resources`, `null_command_list`, `null_swapchain`; pin the NVRHI commit in `Dependencies.cmake`.
3. **rhi/device + message_callback + swapchain** on the null backend; then `d3d12` and `vulkan` backends (device creation, DXGI/VkSwapchainKHR, back-buffer wrapping via `createHandleForNativeTexture`, resize, device-lost detection).
4. **cmake/ConjureShaders.cmake** + `engine/shaders/CMakeLists.txt` with one trivial shader; `rhi/shader_library` reading `index.json`.
5. **renderer public data types**: `limits`, `gpu_ids`, `camera`, `light`, `render_settings`, `render_scene` + `render_scene_pair`, `debug_draw`, `sprite_batcher` (all CPU, fully unit-tested before any GPU code).
6. **Assets (CPU side)**: `mesh_asset` (streams, packing, bounds, `.cmesh`), `texture_asset` (stb and libjxl decode, CPU mips, `.ctex`), `material_asset` (json), `environment_asset` (`.cenv`), `model_asset`, `shader_asset`; `gltf_importer` + `tangent_generator`.
7. **Renderer core**: `gpu_types` (static_asserts against `gpu_types.hlsli`), `binding_layouts`, `pipeline_cache`, `framebuffer_cache`, `transient_pool`, `render_graph` + `pass_builder`, `gpu_uploader`, `gpu_resource_cache` with fallbacks, `renderer::create` with no passes; `test_renderer_null_frame` renders an empty scene.
8. **Geometry path**: `culling`, `draw_list_builder`, `depth_prepass`, `forward_pass` with constant ambient, `skybox_pass`, `blit_pass`, `render_target`, `tonemap_pass` with `NONE`; first image on a real device (`samples/feature_test` early).
9. **Lighting**: `light_cull_pass`, punctual lights in `forward_pbr.hlsl`, `brdf.hlsli`.
10. **Shadows**: `cascade_builder`, `shadow_atlas_allocator`, `shadow_passes`, `shadows.hlsli` (HARD/PCF/PCSS).
11. **IBL**: CPU `ibl_baker` inside the environment importer (cubemap, SH9, GGX prefilter on jobs; R34), GPU BRDF LUT at init, ambient terms in the forward shader.
12. **SSAO**: `ssao_pass` (GTAO + blur) and bilateral upsample in the forward shader.
13. **HDR chain**: `exposure_pass`, `bloom_pass`, full `tonemap_pass` + `tonemap.hlsli` CPU reference test.
14. **2D + debug**: `sprite_pass` (world/screen), `debug_draw_pass`, `NO_POST_PROCESS` path.
15. **Editor support**: `imgui_renderer` with the 1.92 texture protocol and `set_imgui_draw_data`, `mesh_asset::cpu_geometry()`, timer queries into `render_stats`.
16. **Hardening**: device-loss recovery test on the null device (`device::simulate_device_loss()`, which sends NVRHI's own `Device Removed!` `Error` report, the path a real removal takes; amended 2026-12-11, code sweep A5-2), upload budget, benchmarks, `README.md` for both modules.

---

## 10. Tests (doctest, all on `NULL_DEVICE`; `tests/rhi/`, `tests/renderer/`)

rhi: `test_texture_format` (bytes per pixel and `is_depth/is_srgb` for every enumerator, NVRHI mapping round trip),
`test_null_device` (create/destroy, capabilities, 100 execute/garbage-collect cycles, every resource type creatable, `is_lost` false),
`test_device_lost` (NVRHI's `Device Removed!` `Error` sets `is_lost` and an `Error` that only quotes it does not; an injected `Fatal` message sets it too; `simulate_device_loss` sends that `Error`; garbage collection and a teardown whose last wait fails do not reach NVRHI on a lost device; `wait_for_submission` waits on the event query, fails with `DEVICE_LOST` on a loss during the wait and does not wait on a lost device; amended 2026-12-11, code sweep A5-1, A5-2, A6-2), `test_null_swapchain` (acquire cycles indices, present ok, resize to 0 rejected, back buffers non-null),
`test_shader_library` (index parse, hit, unknown name/entry/defines -> `NOT_FOUND`, corrupt index -> `PARSE_FAILURE`, reload drops cache),
`test_device` (also the Vulkan device rules of R27 on every platform: a headless device enables no `VK_KHR_swapchain`
and a windowed one requires it, and the entry-point check names the first recording entry point the driver withheld),
`test_swapchain` (where the Vulkan backend is compiled, a `[gpu]` case under `precondition::SOFTWARE_VULKAN_ADAPTER`
records barriers, a clear, a render pass and a read-back on a CPU Vulkan device; R27).

renderer: `test_camera` (reverse-Z near -> 1 and far -> 0 for perspective and ortho, aspect handling, frustum planes contain known points, viewport ray hits the expected world point),
`test_render_scene_pair` (swap semantics, `allocate_meshes` from 8 jobs covers every slot exactly once, `clear` keeps capacity),
`test_culling` (inside/outside/straddling boxes, 5-plane cascade mode, empty input, 10,000 random boxes equal a scalar reference, layer mask),
`test_draw_list_builder` (sort key ordering, instancing merge count, blended back-to-front at any depth, mixed opaque/masked/blend partition, 10k items batch count bound),
`test_cascade_builder` (splits monotonic and cover `distance`, lambda 0/1 equal uniform/log, snapping: half-texel camera translation gives identical light-space origin, all slice corners inside each cascade),
`test_shadow_atlas_allocator` (sizes honoured, point light takes 6 tiles, exhaustion halves then drops, stability across frames, empty input),
`test_render_graph` (declaration order kept, dead pass culled, imported-target pass never culled, read-before-write asserts, lifetimes `[first,last]` correct, framebuffer cache hits, 2D-only scene allocates only `hdr`/`ldr`),
`test_transient_pool` (same desc reused across frames, different debug names share, no reuse within a frame, eviction after 120 frames, `transientTexturesCreated` zero on frame 2),
`test_gpu_types` (`sizeof`/offsets equal the HLSL constants),
`test_mesh_asset` (bounds, normal/tangent packing round trip within 1e-3, tangent generation on a quad yields +X, `tangent_generation::FROM_NORMAL` gives a unit tangent perpendicular to the supplied or generated normal with handedness +1 and leaves supplied tangents alone (R20), `.cmesh` round trip, out-of-range index rejected),
`test_texture_asset` (mip count, sRGB vs linear format, 1x1 edge, box filter of a checker is mid-grey in linear space, decode failure -> error, `.ctex` round trip),
`test_jpeg_xl` (encoder round trips lossless and lossy, every pixel layout and sample type, a 16-bit file equal to the same 16-bit PNG, Display P3, linear and ICC files converted, all eight orientations, the first animation frame, premultiplied alpha divided out before conversion (grey included) and by libjxl, into integers or float scanlines, when nothing converts afterwards, 16-bit alpha next to 8-bit colour, which is rounded when converted, PQ and HLG in reference-white units (decoded, lossy, premultiplied, baked, as sRGB textures), NaN and infinite float samples made finite, truncated and corrupt files told apart, oversize images and layers, too many extra channels and an over-budget frame refused, the same refusal or decode near the memory limit on 0, 1, 2 and 8 workers, header-declared ICC and box sizes allocating nothing, the same bytes on 0, 1 and 8 workers, signature routing),
`test_material_asset` (defaults equal glTF defaults, json round trip, texture flags from missing refs),
`test_environment_asset` (CPU bake of a constant environment returns the radiance in SH band 0 and a constant prefiltered chain, two bakes are byte-identical, inline and 8-worker bakes are byte-identical, `.cenv` round trip, a 1e5 sun integrated unclipped, NaN, infinite and overflowing radiance baked finite;
Radiance files through the engine's reader (3.13): flat files at every width, the same file cooked twice and after a
JPEG XL decode, run-length and flat scanlines mixed, `#?RGBE` and skipped header lines, malformed and oversized
headers, truncated and corrupt scanlines, the 8-bit reduction),
`test_gltf_importer` (fixtures: node tree, material factors, missing normals/tangents generated, `generateTangents = false` builds tangents from the normal and warns once per mesh with a lit normal-mapped material, also through the asset importer's settings, with `generateTangents = false` a primitive keeps the file's TANGENT when others of its mesh have none (the default generates them all from the UVs) unless the mesh's normals are generated (R20), strips triangulated, unsupported extension warns, missing buffer -> error, points -> `UNSUPPORTED`, 16-bit indices widened),
`test_sprite_batcher` (sort by space/layer/order/texture, run count, pixel-space transform, cap at `MAX_SPRITES_PER_FRAME` dropping world sprites before screen sprites, the overflow WARN logged when the overflow starts and re-armed by a build within the cap or an empty one but not by `clear()`; R19),
`test_warn_latch` (due when the condition starts, silent while it lasts, due again after it ended; one latch per view index, an index left alone keeps its state, an index of `MAX_VIEWS` or more asserts and changes nothing; R19),
`test_debug_draw` (box emits 24 vertices, sphere/frustum counts, timed entries expire, concurrent append from 8 jobs),
`test_tonemap_reference` (ACES/Reinhard/AgX monotonic, 0 -> 0, large input <= 1, Reinhard reaches 1 at the white point, `NONE` is identity below 1),
`test_gtao_reference` (`shared/gtao.hlsli` compiled natively through `hlsl_shim.h` on analytic depth; R10, 3.7: a
slice's visibility is the cosine integral between its own two horizons, horizons below the tangent plane count as the
plane, the slice axis is unit length away from the screen centre, the slice weight is 1 on the view axis and averages
to 1 over the screen angles, the search reads depth at texel centres and ends where it leaves the screen, a fading
occluder lifts the horizon from the tangent plane, an open floor seen at a grazing angle averages to full visibility
at the centre and the edges, the estimate is not clamped before the blur, a floor darkens toward its crease with a
wall),
`test_shadow_lookup_reference` (`shared/shadow_lookup.hlsli` compiled natively against the renderer's own face
matrices from `shadows/local_light_projection.h`; 3.4: every direction projects inside the face picked for it, a point
light's receiver reads the face that holds its normal-offset point, a filter tap past a face's edge or a cube corner
reads the face that holds the tap's point, a spot's tap keeps its tile, a blocker read in another face is converted to
the receiver's face, an atlas tap at a tile's edge stays half a texel inside it),
`test_exposure_math` (EV100 <-> luminance, `exposure` formula, adaptation converges with up/down speeds),
`test_pipeline_cache` (every graphics and compute variant resolves to a built-in program of `shader_asset` and its pipeline carries that program's stages, no built-in program is unused, a program with a missing stage is refused before any of its shaders is created, the loader's failure paths, binding-set key equality; R18),
`test_shader_asset` (the table's programs, lookup by name and permutation, every program validates against the compiled index and the index holds nothing else but the rhi fullscreen-triangle pair, `validate` names the missing key,
every built SPIR-V blob reads its matrices row by row, binds no push-constant block and stores no texture or sampler,
3.12),
`test_gpu_resource_cache` (upload from a worker thread resolves after one frame, stale generation -> fallback and one WARN, deferred references from frame N released at the first collection on or after N + `bufferCount` + 2 (N + 4 without a swapchain); 2.2: the null material id -> the default material with no WARN and no count, a material whose upload is pending or deferred by the byte budget -> the default until it is built, a stale material id and `failed_material_id()` -> the magenta fallback, counted, the latter with one WARN for all),
`test_renderer_null_frame` (10,000 instances, 64 lights, 4 shadowed: expected `passNames` in order, draw/instance counts, zero views is a no-op, `NO_POST_PROCESS` culls exposure/bloom, headless view targeting the swapchain is skipped, an empty material slot draws in a batch of its own apart from live material 0 and from the fallback, 2.8),
`test_renderer_failures` (missing shader -> `SHADER_NOT_FOUND` naming the key, `MAX_LIGHTS_PER_VIEW` clamp, device lost -> `DEVICE_LOST` and no further recording; R19: view and light overflows warn when they start and not when their count changes, an unknown render target warns once per view index, `spritesDropped` counts every frame),
`test_render_target` (create/resize/destroy, the colour id kept across a resize, `read_back` size and zero fill),
`test_imgui_renderer` (two command lists -> two draws, `WantCreate/WantUpdates/WantDestroy` handled, scissor clamp, texture registration).

The renderer tests' null device runs under NVRHI's validation layer (`renderer_test_support`: `make_device`,
`make_headless_renderer` set `enableDebugLayer`), so command-list misuse logs an ERROR and fails every case
holding a `log_capture`. The allocation gates (`null_frame` frames 3 to 10 and extraction, the rebuilt render
graph, the timer ring) use the raw null device (`make_raw_device`, `make_raw_headless_renderer`) so they measure
the renderer, not the validation layer's own bookkeeping (sweep-2026-11-12 F171).

The `[gpu]` cases of `test_renderer_gpu` pin the as-built GTAO and local-light lookup on WARP (3.4, 3.7): the AO
view of a floor seen from eye height is white in the open, dark at a wall's foot and even out to the screen's
edges, intensity 0 turns the term off, and a point light's shadow on the floor is continuous across two cube edges
under `HARD`, `PCF` and `PCSS`. Two cases under `precondition::SOFTWARE_VULKAN_ADAPTER` draw lit spheres in
perspective and a cube's shadows under a sun, a spot and a point light on the CPU Vulkan device with the validation
layer on (3.12, R27). They are registered only where the Vulkan backend is compiled (`#if CONJURE_RHI_VULKAN`), as
the rhi recording case is, so a tree without Vulkan, such as the default Windows one, neither runs nor skips them.

benchmarks (`tests/benchmarks`): `bench_culling_10k`, `bench_draw_list_10k` (< 2 ms cull + sort + batch),
`bench_render_graph_compile`, `bench_render_null_frame` (full `render()` CPU time for the 10k scene, target < 3 ms).

---

## 11. Out of scope / future

- Bindless material textures behind `material_binding` (removes per-material binding-set switches) once MoltenVK descriptor indexing is verified in CI.
- Clustered light culling replacing the tiled pass; manual barriers derived from graph declarations with NVRHI tracking as a validation mode; parallel command-list recording per pass group; transient memory aliasing.
- TAA with motion vectors (`previousWorldFromLocal` slot is reserved in `gpu_instance` padding), temporal GTAO/PCSS filtering.
- Skinning, GPU-driven culling, indirect draws, BC texture compression at cook time, `KHR_texture_transform`, custom user materials/shaders via `shader_asset` (a material whose custom shader fails to build draws the magenta fallback, 2.2), text rendering, order-independent transparency, infinite far plane.
- GPU id-buffer picking (`id_pass`, `request_pick`): the editor picks on the CPU in v1 (`04_editor.md` D10, R11); the `entityId` slot in `gpu_instance` is kept so the pass can return for skinned/instanced meshes.
- Device-loss recovery (recreate device, swapchain, renderer and re-upload resident assets); v1 quits with `exit_code::DEVICE_LOST` (R8).
- GPU IBL bake (compute equirect/irradiance/prefilter shaders) as an optional fast path for the editor; the CPU importer bake is the cached source of truth (R34).
- Replacing glslang with dxc for SPIR-V (`CONJURE_SPIRV_COMPILER=dxc`) when the pinned glslang tag becomes unmaintainable.
