# golden

The GPU golden-image tests of `docs/design/08_testing.md` 6.2 (the comparison is 3.5): `conjure_golden_tests` renders
eleven engine scenes, one Dear ImGui frame, two editor screenshots, and one selected cube with its outline on a software
adapter and compares each picture with a committed reference image. It also draws two hand-built game UI lists through
the renderer's `ui_pass` and compares the picture with the one `soft_raster` draws from the same lists in the same case,
with no committed reference (`docs/design/19_ui_system.md` 13.5). The handbook chapter is `docs/handbook/development/testing-and-benchmarks.md`,
section "GPU golden images"; the comparison itself is `golden_image` (`tests/support/engine/README.md`).

The executable is built in every test build that has the renderer and `conjure::test_support_engine`, so a change that
breaks it fails the build. It is registered with CTest (label `golden`, timeout 600 s) only in a tree configured with
`CONJURE_TEST_GOLDEN_IMAGES=ON`, which only the nightly jobs `golden-d3d12-warp` and `golden-vulkan-lavapipe` do. With
the option OFF no case is registered, so no other run selects or skips one. The executable links the engine
statically, not through `LINK_ENGINE_SHARED`: no plugin is loaded, and `memory_guard` keeps counting the fixtures'
allocations.

## Layout

| Path | Contents |
|---|---|
| `CMakeLists.txt` | the executable, registered through `conjure_add_test_module(golden ...)` with the option ON and built through `conjure_add_test_executable` with it OFF; the definitions `CONJURE_TEST_SHADER_DIR`, `CONJURE_GOLDEN_PROJECT_DIR`, `CONJURE_GOLDEN_IMGUI_FRAME` and `CONJURE_GOLDEN_AI_SCREENSHOT`; and two sources compiled in from `tests/renderer` by path: `gltf_test_builder.cpp` (the mesh payloads) and, with `imgui_frame`, `renderer_imgui_frame_support.cpp` (the ImGui frame helpers of the renderer's `imgui_renderer` tests) |
| `golden_test_support.{h,cpp}` | `stage_project`, `committed_metas`, `scene_uuid`, `check_scene`, `scene_expectation`, `require_golden_run`, `golden_backend`, `shader_directory`, `unresolved_assets`, `CONJURE_GOLDEN_BACKEND`, and the executable's `SOFTWARE_GPU_ADAPTER` probe |
| `test_golden_scenes.cpp` | `golden_project` and the eleven engine scenes |
| `test_golden_editor.cpp` | `imgui_frame`, `ai_screenshot`, and `ai_screenshot_hud` |
| `test_golden_selection.cpp` | `selection outlines`: the outline of selected objects, drawn by the renderer alone from a scene the case builds, with one reference (`selection_single`) |
| `test_golden_ui.cpp` | `ui_draw_list`: the game UI's `ui_pass` against `soft_raster`, with the test font's SDF page baked in the case |
| `project/` | the golden project: `project.json` (assets root `assets`, scripting off), the ten scenes in `assets/scenes/` and the committed `.meta` file of every asset; no payload is committed |
| `reference/<name>/<backend>.jxl` | the references of the 15 pictures that have one (`ui_draw_list` has none): `d3d12.jxl` rendered on WARP and `vulkan.jxl` on Mesa's lavapipe |

## Backends

Each platform renders on one backend, the one `golden_image::platform_backend_name()` names. A case name is a string
literal, so `CONJURE_GOLDEN_BACKEND` puts the same name into it at compile time, and `require_golden_run` checks that
the two agree.

| Platform | Backend | Software adapter | References |
|---|---|---|---|
| Windows | `d3d12` | WARP | `reference/<name>/d3d12.jxl` |
| every other platform | `vulkan` | the CPU driver the Vulkan loader picks; the nightly job selects Mesa's lavapipe alone with `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json` | `reference/<name>/vulkan.jxl` |

The executable installs its own `SOFTWARE_GPU_ADAPTER` probe, which tries the software adapter of that backend once
per process and is false where the backend is not compiled. Every image case starts with
`CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER)`. The golden jobs' skip checks allow no label and no tag,
so a missing adapter fails them.

## The golden project

The committed project holds `project.json`, the ten scene files and 38 `.meta` files: 4 meshes, 22 materials, the
sprite texture, the sky and the 10 scenes. `stage_project` copies it into a `temp_directory` for each case and writes
every payload beside its `.meta` file:

| Payload | Content |
|---|---|
| `meshes/sphere.gltf` | a UV sphere of radius 0.5 m, 64 segments by 32 rings |
| `meshes/cube.gltf` | a 1 m cube (`gltf_test_builder::cube`) |
| `meshes/plane.gltf` | a 40 x 40 m plane in XZ facing +Y |
| `meshes/quad.gltf` | a 1 m quad in XY facing +Z (`gltf_test_builder::quad`) |
| `materials/*.cmat` | the 15 spheres of `pbr_spheres` (`pbr_m<row>_r<column>`: metallic 0, 0.5 and 1 down, roughness 0.1 to 1 across), four emissive materials (strength 1, 4, 16 and 64) and three plain ones (`ground`, `dark_ground`, `stone`) |
| `textures/sprite.png` | 32 x 32: a 4-pixel checker inside an opaque circle, transparent outside it |
| `environments/sky.hdr` | 128 x 64 RGBE: a sky gradient over a dark ground, with a small bright sun disc |

For the sky, `sky_hdr` uses the renderer tests' shared Radiance writer in `conjure/testing/rgbe.h`.
`append_run_length_scanline` with `rgbe_runs::LITERALS_ONLY` keeps one 128-byte literal per channel in each
row, even where the ground is a single colour.

Staging checks that every generated payload has a committed `.meta` file and every `.meta` file a payload.
No binary asset is committed (`docs/design/02_renderer.md` 10).

The `.meta` files fix every uuid. A scene file names its meshes, materials, texture and environment by uuid, and
`check_scene` loads the scene by its own uuid (`scene_uuid`). The scene manager then loads every asset the scene
references before the first frame (`asset_manager::load_blocking`, dependencies first), so a picture never depends
on how fast a job worker finishes a load.

## Cases

The CTest names are `golden.<case>`; each image case is named `golden - <name> matches its <backend> reference`.

### golden_project

`golden_project - every committed meta gets its payload and imports under its uuid` checks the staged project on the
null device, without a software adapter: all 38 `.meta` files are found, each primary asset and each `mesh/` sub-asset
is known to the asset manager under the uuid its `.meta` file fixes, with the expected asset type, and no import
failure is logged. A broken payload generator therefore shows as such, not as a picture drawn with fallback assets.

### The engine scenes

`check_scene` renders a scene through `golden_image::render_offscreen` at 640 x 360 after three frames at 1/60 s.
Every scene file holds the same camera (a 60 degree vertical field of view, near 0.1, far 200; orthographic for the
sprites) and the same render settings unless its name says otherwise: manual exposure at EV100 0, ACES, bloom, SSAO
and shadows off, no MSAA and no post anti-aliasing.

Before the image comparison it checks what the frame that was read back drew, as a `MAIN_THREAD` system at
`FRAME_END` recorded it: three frames ran, one view was drawn, the extracted meshes, lights and sprites and the
environment match the scene, no mesh renderer lacked its GPU mesh, and every mesh, material, sprite texture and
environment the scene names was uploaded (`unresolved_assets` is 0).

| Scene | The last frame holds | Limits |
|---|---|---|
| `pbr_spheres` | 15 meshes, 1 light | default |
| `ibl_only` | 15 meshes, an environment | default |
| `shadows_directional_cascades` | 7 meshes, 1 light | loose |
| `shadows_spot_point_soft` | 3 meshes, 2 lights | loose |
| `ssao_only` | 3 meshes, drawn as the ambient-occlusion debug view | loose |
| `hdr_bloom_tonemap_aces` | 5 meshes | default |
| `tonemap_reinhard` | 5 meshes | default |
| `tonemap_agx` | 5 meshes | default |
| `sprites_2d_ortho` | 9 sprites | default |
| `debug_draw` | 1 mesh, 1 light, and an `UPDATE` system that draws a line, a box, a sphere and a line of text in every frame | default |
| `framed_hud` | the 5 meshes of `hdr_bloom_tonemap_aces` in a project with `window.aspect_ratio` `"1:1"` and a HUD of plain shapes: both in the middle 360 x 360, black bars beside them | default |

The default limits are those of `golden_options`: a pixel mismatches when a channel differs by more than 3 of 255, up
to 0.5 % of the pixels may mismatch, and the mean absolute error may be at most 1.0. The loose limits allow a channel
difference of 8 and 2 % mismatching pixels.

The widget kit, game UI, and exported "Score 120" HUD share stricter limits (`UI_GOLDEN_LIMITS`).
Any RGBA channel more than 3 out of 255 away marks a pixel. At most 64 pixels may mismatch, at most
8 may touch in one cluster (diagonals count), and mean absolute error across RGB must stay at or below
0.25. The exported HUD also checks the alpha mean separately against 0.25. These limits leave the GPU
cases above, including `framed_hud`, on their listed settings.

For that exported HUD, `golden_image::compare` checks all the limits before it writes a difference or
updates `tests/engine/data/ui_export/score_120.jxl`. Even a cluster failure alone produces `actual.png`
and `diff.png` on a normal run. In update mode it replaces a failing, missing, or unreadable reference
and keeps a passing one. The kit and game UI update even a passing reference if any pixel differs.

One more case renders `ssao_only` after three and after four frames and requires the two pictures to be equal byte for
byte (#260): GTAO's 4x4 rotation pattern is fixed, so an unchanged scene draws the same ambient occlusion every
frame. Consecutive frames are compared because a rotation that turned with the frame index would differ between
them, while frames eight apart would not show it (a half turn swaps the pass's two slices).

### The editor cases

`test_golden_editor.cpp` compiles to nothing without the editor (`CONJURE_BUILD_EDITOR`, never in Distribution).

- `imgui_frame` is compiled where the editor and Dear ImGui are built (`CONJURE_GOLDEN_IMGUI_FRAME`), because the
  renderer compiles `imgui_renderer` only there. It creates a device on the golden backend's software adapter,
  without a debug layer, and draws one fixed window into a 640 x 360 `RGBA8_SRGB` texture cleared to opaque black:
  a line of text, a button, a ticked checkbox, a slider at 0.5, a progress bar at 0.3 and a plot of 32 fixed samples
  (one sine period rounded to two decimals, so the curve is the same on every platform). A warm-up frame settles the
  layout and only the second frame is drawn. It also checks the renderer's statistics (at least one draw call, some
  vertices, nothing clipped, no draw encoded to sRGB in the shader) and that no warning was logged.
- `ai_screenshot` is compiled where the editor core is built (`CONJURE_GOLDEN_AI_SCREENSHOT`). It runs an
  `editor_application` in process: headless, `--offscreen`, no TCP server, the engine arguments
  `--software-adapter --gpu-validation off`, the staged project trusted and a scratch user configuration folder. It
  checks that the editor did not fall back to the null device, then opens `scenes/pbr_spheres.scene.json` (18
  entities), pumps frames until every asset of the scene is on the GPU (a 60 s wall-time bound), pumps three more and
  asks for `view.screenshot` of the game camera at 640 x 360 as PNG. The frame the screenshot drew must hold 15
  meshes and 1 light with no asset missing, and the image must be 640 x 360.
- `ai_screenshot_hud` plays the framed HUD project and takes the game camera with and without the game UI,
  compares the capture with the Game picture of the same size, takes two sizes in one frame, and checks that
  the black bars stay black.

All compare with the default limits.

### The Selection Outline

`golden - selection outlines match their <backend> references` (`test_golden_selection.cpp`) draws with a renderer of
its own, without a project or an editor, in the Midnight theme's backdrop and accent at 100% scale. `selection_single`
is one tilted cube, selected, at 640 x 384. It is the only picture compared with a reference, with the default limits.

A missing piece of an outline is a handful of pixels, which the limits of a whole picture would let through. So the
case also measures single edges against the same picture without a selection, on a 1280 x 768 frame of seven selected
roots: two that touch (a line between them), the children of one selected parent (none between them), one partly
behind an object that isn't selected (fainter there, and none on the nearer object), a cutout material, and a sprite
(their shape, not their quad). It measures widths of 2, 2.5, and 4 pixels, checks that an unchanged frame and one
without a selection draw the same picture again, and draws contact, sprite layers, and a quad's back face in frames of
their own. No warning or error may be logged.

### The game UI's draw path

`test_golden_ui.cpp` (`docs/design/19_ui_system.md` 13.3, 13.5) needs no editor. `golden - ui_draw_list on <backend>
matches soft_raster within D11's tolerance` creates a device on the golden backend's software adapter, without a debug
layer, a renderer without a swapchain and a 384 x 224 `RGBA8_UNORM` target, the format of the runtime's swapchain. One
view of an empty scene draws the background into it (`render_view::background`, read back as one colour), then two UI
lists draw after the view's blit:

| List | Commands |
|---|---|
| shapes | an opaque and a translucent solid quad, a translucent quad under a clip with fractional edges, an opaque quad after it outside that clip, a triangle with slanted edges and corners off the pixel grid, and a 32 x 32 `RGBA8_SRGB` image drawn 1:1 (texel centres on pixel centres, so the shader's encode flag is all that separates it from `soft_raster`'s RGBA8 texels) |
| text | eight `SDF_TEXT` quads of the hand-built test font's ring and triangle (`truetype_builder`, `outlineGlyphs`) at 0.75, 1, 1.5, 2 and 4 target pixels per bake pixel, one at a fractional position; as the second list its draws start past the first list's vertices and indices |

The SDF page (64 x 32, two cells, 32 pixels to the em, a 6-pixel spread) is baked in the case: the glyph outlines are
read from the font's `glyf` table, their quadratic curves flattened, and each texel holds 128 plus its signed distance
(positive inside by the nonzero rule) in 128 steps per spread, FreeType's `sdf` encoding. The page is uploaded as zeros
first and drawn from, then uploaded again at the same size, so the measured frame reads a page rewritten in place.

The case checks that both lists drew and no command was refused, that `ui_pass` is the frame's last pass, that the
clipped quad is cut at its clip while the quad after it draws in full (a scissor per command), that the scissor keeps
each pixel the clip's fractional edges cut through and not the first one past any edge, and that every text
quad drew on both sides. It converts the lists to `raster_draw_list`s, draws them with `soft_raster` over the same
background and compares the two pictures with `golden_image::compare_images` at the default limits. Per text quad it
measures the largest channel difference where the CPU's coverage is 0 or 1, which must be at most 1 (13.5's agreement;
the default limits over the whole picture cannot see one small wrong quad), and on edge pixels, which it reports with
the largest difference over the picture (13.5's measurement). On a failure `actual.png` (the GPU picture),
`soft_raster.png` and `diff.png` land in `<build>/test_output/conjure_golden_tests/golden/ui_draw_list/<backend>/`.
Update mode does not apply: nothing is read from or written to `reference/`.

## Running

```
python tools/build.py --preset windows-msvc-dev --build-dir build/golden --target conjure_golden_tests \
    --test -L golden -- -DCONJURE_TEST_GOLDEN_IMAGES=ON
build/golden/bin/conjure_golden_tests -tc="*pbr_spheres*"
```

On Linux use `--preset linux-gcc-dev` and set `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json`, as the nightly
job does. In a tree configured without the option, a direct run of an image case skips where its software adapter is
missing and otherwise fails at `require_golden_run` with the message that golden images are disabled in this build;
`golden_project` runs.

A failing comparison writes `actual.png` and, when the sizes agree, `diff.png` (each channel's difference magnified
eight times) under `<build>/test_output/conjure_golden_tests/golden/<name>/<backend>/`. A missing or unreadable
reference fails too. The nightly golden jobs upload `test_output/` and `junit_golden.xml` when they fail;
`golden-vulkan-lavapipe` stays `continue-on-error` until its references have been stable for two weeks.

## Regenerating and checking the references

```
build/golden/bin/conjure_golden_tests --conjure-update-golden -tc="*pbr_spheres*"
```

Update mode needs a tree configured with the option and renders on the platform's backend, so the `d3d12.jxl`
references are made on Windows and the `vulkan.jxl` references on Linux with lavapipe. A reference is rewritten only
when it is missing, unreadable or fails the comparison (a size mismatch included); the case then passes with a WARN. A
reference that passes is never rewritten, so a change within the limits keeps the old image. References are lossless
JPEG XL tagged sRGB, the repository's image format, read and written by the renderer module and committed directly:
the repository tracks no file in Git LFS.

Before a reference is committed:

1. view it, since update mode accepts any picture and the limits let a small, wholly wrong region pass;
2. run the golden cases three times in a row: no comparison may find a mismatching pixel.

The 26 committed references were checked this way.
