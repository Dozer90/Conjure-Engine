# conjure_test_support_engine

The engine-level half of the test support library (`docs/design/08_testing.md` D2, 2.3, 3.3, 4.4-4.6, 11):
the fixtures that unit, integration and benchmark code share once `conjure::engine` exists. Namespace
`conjure::testing`, headers under `include/conjure/testing/`, never installed or shipped. Test modules link
it with `conjure_add_test_module(<module> ... ENGINE)` (`cmake/ConjureTesting.cmake`), which picks
`conjure::test_support_engine` or, with `LINK_ENGINE_SHARED`, `conjure::test_support_engine_shared`.

The CPU rasteriser (`soft_raster.h`, `raster_draw_list.h`) is a library of its own in the same folder,
`conjure::test_support_soft_raster` (and `conjure::test_support_soft_raster_shared`), which needs `conjure::core` only
and so exists in every tree. The engine-level library links it, so an `ENGINE` module reaches it as before; a module
that links no engine test support (`conjure_renderer_tests`, which holds `ui_coverage.hlsli` to it) lists it in its
`DEPS`.

## Main types

| Header | Type | Purpose |
|---|---|---|
| `headless_engine.h` | `headless_engine`, `headless_engine_options`, `software_device_backend`, `platform_software_backend()` | An `engine::application` on the null window, null rhi device and null audio backend, stepped with an explicit delta (`step_frames`, `step_seconds`); scene loading by uuid, vfs path, absolute path or inline JSON; `world()`, `scenes()`, `active_scene()`, `rhi_stats()`, `renderer_enabled()`, `read_back_offscreen()`, `audio_stats()` (with `CONJURE_WITH_AUDIO`), `checks()`, `world_hash()`, `find_entity()`. With `softwareDevice` the renderer runs on the software adapter of `softwareBackend` (`D3D12`: WARP; `VULKAN`: the CPU driver the loader picks; default `platform_software_backend()`, D3D12 on Windows and Vulkan elsewhere) instead of the null device; `offscreenWidth` x `offscreenHeight` (and `offscreenDebugView`) give its camera views an off-screen target that `read_back_offscreen()` reads back (see below). Owns a `log_capture` and a `memory_guard` (D6). |
| `input_script.h` | `input_script` | Key, mouse, text and gamepad events scheduled on frame indices; scheduling keeps the view sorted so every reader is allocation-free and `noexcept`. `headless_engine::step_frames` pushes each frame's events into the null window before the frame runs. Frames are absolute (`frame_index() + n` after stepping); late scheduling, for a frame that already ran, fails the case at the next `step_frames`. |
| `world_builder.h` | `spawn_many`, `spawn_hierarchy`, `hierarchy_shape`, `spawn_box_body`, `spawn_script_entity`, `mark_dirty_fraction` | Bulk construction for tests and benchmarks: one-archetype spawns through a command buffer, the 10,000-entity hierarchy (padded or trimmed at its last level), physics bodies, scripted entities, deterministic `transform_dirty` tagging. |
| `protocol_client.h` | `protocol_client`, `protocol_channel`, `scripted_protocol_channel` | The newline-delimited JSON protocol of `04_editor.md` 2.3 from the client side: `send` matches the echoed id and buffers events, `send_raw` proves garbage yields an error document. The channel is the client end of a connection; the scripted channel answers from a handler (which may itself send through the channel). |
| `recording_window.h` | `recording_window` | A `platform::window` that passes every call on to the window it wraps (usually the application's null backend) and records each `set_cursor_shape` and `set_cursor_mode` argument in order (`mCursorShapes`, `mCursorModes`; `clear()` forgets them). A case hands it to the code under test, for instance as the `engine_context::window` it attaches a layer with, to see a shape sent twice or one never re-sent. It is not a null backend (`as_null()` answers nullptr): drive the wrapped window's simulation controls directly. |
| `golden_image.h` | `golden_image`, `golden_options`, `golden_result`, `golden_reference_format` | Reference comparison with channel tolerance, mismatch fraction and mean absolute error; `actual.png` / `diff.png` on failure (an alpha-only difference shows grey in the diff); `--conjure-update-golden` writes the reference when it is missing, unreadable or out of date, in the reference's format. References are `reference/<scene>/<backend>.jxl`, lossless JPEG XL tagged sRGB that the renderer module decodes and encodes (a build without it reads every `.jxl` reference as unreadable and cannot write one), or `.png` with `referenceFormat` `PNG`. `render_headless` renders a scene on the software adapter of `backendName` (`"d3d12"` or `"vulkan"`; `platform_backend_name()` gives the platform's) into a `width` x `height` off-screen target, optionally the ambient-occlusion debug view (`aoDebugView`), with `projectDirectory` mounted and `registerSystems` installed, steps `settleFrames` frames at 1/60 s and reads it back; `render_offscreen` is the same behind `CONJURE_TEST_GOLDEN_IMAGES` (see below). |
| `sample_project.h` | `sample_stage_options`, `stage_sample_project`, `downloaded_asset_project_options`, `stage_downloaded_asset_project`; the constants `SAMPLE_DOWNLOADED_ASSETS_FILE` (`downloaded_assets.json`), `SAMPLE_PLUGIN_FOLDER` (`modules/sample_plugin`), `SAMPLE_MANAGED_FOLDER` (`managed`) and `DOWNLOADED_PROJECT_ASSETS_ROOT` (`assets`); `detail::` overloads of both functions that take the downloaded root as an argument, for the self-tests | Staging a project for a test (`08_testing.md` 7.2): a copy of a sample under `samples/` with the pinned downloaded assets, the built game assembly and the built game module added, or the smallest project one downloaded asset imports in (`tests/downloaded`). The samples are never opened in place (see below). |
| `stress_sample.h` | the sample's names and counts (`STRESS_SAMPLE_COMMAND_FILE`, `STRESS_SAMPLE_SCENE_FILE`, `STRESS_SAMPLE_GENERATED_SCENES`, `STRESS_SAMPLE_MESH_META_FILE`, `STRESS_SAMPLE_MESH_SUB_ASSET`, `STRESS_SAMPLE_GRID_SIDE`, `STRESS_SAMPLE_BOX_COUNT`, `STRESS_SAMPLE_ENTITY_COUNT`, `STRESS_SAMPLE_BODY_COUNT`), `HEADLESS_EDITOR_REPLY_TIMEOUT_SECONDS`, `MISSING_DOTNET_EXECUTABLE`, `stress_sample_replay`, `headless_editor_options`, `stress_sample_mesh_id`, `stage_stress_sample`, `replay_stress_sample` | `samples/stress_test` as `integration.stress_sample` and the benchmark `engine.full_frame_10k_stress_sample` use it (`08_testing.md` 2.3): the cube mesh's uuid from its committed `.meta`, a stage that also leaves out `assets/scenes/` (the scenes a replay in place writes), and a replay of the command file through an in-process headless editor over the copy, shut down before it returns, whose summary, request count, entity count and NDJSON output it reports (a failed request is no error of the call). `headless_editor_options` is any test's in-process headless editor: headless, no protocol server, the engine at `WARN`, a scratch user configuration folder, a 30 s asynchronous-reply timeout, recent projects not recorded, the project trusted for that editor only. Built only where `conjure::editor_core` exists, and only in the static library: a `LINK_ENGINE_SHARED` module has the editor core inside `conjure_shared` and must not link a second copy. |
| `binding_exclusions.h` | `binding_exclusion`, `binding_exclusion_list`, `read_binding_exclusions`, `load_binding_exclusions` | The rules of `tests/binding_exclusions.json` (`docs/design/15_bindings.md` 10, `08_testing.md` 7.2) in one place for the two tests that apply them: the offline case of `tests/bindings/test_call_counters.cpp` and the `feature_test` scene run (`tests/downloaded/test_feature_test_scene.cpp`). The document is `{"schema": 1, "exclusions": [{"function", "reason"}]}`; each entry names a native entry (`bindings::find_function`) once, with a non-empty reason on one line. The list holds the entries that keep every rule, in document order (`id`, `function`, `reason`), and one message per broken rule (`"schema" is not 1`, `"exclusions" is not an array`, `'<name>' names no native entry`, `'<name>' is listed more than once`, `'<name>' needs a non-empty reason on one line`); an entry that breaks a rule is left out, a repeat of one left out for its reason still counts as a repeat, and `valid()` is true when no rule broke. `load_binding_exclusions` fails only for a file that cannot be read or is not JSON. The scene run fails on each problem, then fails for every native entry neither called nor listed and for every listed entry that was called (it is reachable, so its exclusion is removed). Built where `conjure::bindings` exists, in both variants (`conjure_shared` holds the bindings too). |
| `fake_ui_router.h` | `fake_ui_router` | The `engine::ui_event_router` a case installs in place of the game UI (`docs/design/19_ui_system.md` 4.2): it answers `mConsumeAll` for every routed event and settles `mFlags`, counts its calls (`mRouteCount`, `mSettleCount`) and, while `mRecord` is set, records each event's `platform::to_string` text (`mRouted`, `saw()`) and the route count at each settle (`mRoutedAtSettle`); `mRemoveFrom` / `mRemoveOnSettle` make it remove itself from that application at its next event or while settling. `clear()` forgets the calls and keeps the answers. With `mRecord` off it allocates nothing, for cases under an allocation gate or a `headless_engine` memory check. Declare it before the application so it outlives it. |
| `log_category.h` | `LOG_TESTING` | The library's log category ("testing"). |
| `raster_draw_list.h` | `raster_draw_list`, `raster_vertex`, `raster_command`, `raster_clip`, `raster_material`, `pack_raster_colour`, `sdf_target_pixels_per_bake_pixel`, `sdf_edge_gain` | The ImGui-free draw list `soft_raster`'s core draws (`docs/design/19_ui_system.md` 13.5): vertices in target pixels with a packed straight colour (red in the low byte), 32-bit indices, and commands of a clip rectangle, a texture id, a material (`SOLID`, `TEXTURE` for RGBA8, `COVERAGE` for R8 coverage, `SDF` for an R8 signed distance field) and, for `SDF`, the edge gain of 13.3 the paint step computes once in f32 (`sdf_edge_gain(spreadPx, pxPerBakePx, softness)` = `spreadPx * pxPerBakePx / (128 * softness)`). |
| `soft_raster.h` | `soft_raster`, `raster_texture`, `raster_texture_format`, `raster_stats` | A CPU rasteriser built in every tree. Its core, `draw(const raster_draw_list &)`, needs no ImGui; `draw(const ImDrawData &)`, defined in `soft_raster_imgui.cpp` where ImGui is (a tree with the editor), flattens ImGui's lists into one `raster_draw_list` in f32 exactly as before the split (`(pos - DisplayPos) * FramebufferScale` for vertices and the clip) and calls the core, so the kit's goldens keep their bytes. Integer-only after one rounding per vertex (8 sub-pixel bits), top-left fill rule, the scissor of the renderer's ImGui backend (`imgui_renderer.cpp`: the clip in target pixels clamped to the target, then the minimum truncated and the maximum rounded up; the arithmetic is copied, not shared), bilinear sampling at texel centres with clamped edges (RGBA8, or R8 for `COVERAGE` and `SDF`), straight alpha blending. `SDF` coverage follows 13.3: the bilinear distance is kept unrounded (16 fraction bits), `saturate(0.5 + (s - 128) * edgeGain)` is a linear ramp with the gain in 16 fraction bits, rounded once to the nearest 1/255 and multiplied into the vertex alpha; U0 draws the fill only. A command whose indices leave the list, or an `SDF` command whose edge gain is not finite, negative or 2^20 or more, is not drawn and is counted in `raster_stats::rejectedCommands`; a missing texture, or one of the wrong format for the material, is counted in `unknownTextures` and handled as the renderer's `ui_pass` handles a texture that does not resolve: a `TEXTURE` command samples white (its vertex colour), and a `COVERAGE` or `SDF` command (a glyph page that is not ready) is not drawn. `pixel_hash()`, `to_image()` for `golden_image`, `write_png()`. A triangle with a position 2^21 px or more from the origin, a texture coordinate of 2^21 texels or more, or a value that is not finite is not drawn and is counted in `raster_stats::outOfRangeTriangles`, so no fixed-point step can overflow; inside that range a giant triangle (an image zoomed to thousands of pixels) drops low bits of its weights until every product fits in 64 bits (within a thousandth of a texel up to 2^16 texels), and an ordinary frame interpolates exactly. A moved-from raster is an empty 0 x 0 target without textures. Self-tests pin the `pixel_hash()` of hand-built triangles (fractional positions and clip edges, a `DisplayPos` offset at scale 1.5, translucency, a 4 x 4 texture) through both entries, so drift on any compiler or platform fails. The infrastructure of the widget kit's deterministic PNG goldens and pixel-coverage tests (`docs/design/04b_editor_widget_kit.md` 3.16.10) and of the UI module's (`19_ui_system.md` 13.5); it takes ImGui's headers only and links no ImGui. |

## Threading model

Everything is main-thread only and one `headless_engine` lives at a time (the platform allows one live
window per process, so a second fixture asserts): the fixture drives `application::step_frame()` from the
calling thread, the application's job workers are joined when the fixture destroys it, and the protocol
client runs its channel synchronously. `log_capture` and the allocation counters are the only members job
threads touch.

## Decisions worth knowing

- **Memory baseline after a warm-up.** The first engine start in a process fills permanent caches
  (interned names, reflection registry, component type caches). `headless_engine` therefore starts and
  destroys one throwaway application per distinct configuration before taking its memory baseline;
  everything else must be freed when the application is destroyed. `checkMemory = false` turns the check
  off for helpers whose output outlives the fixture (a fixture used only to author a scene file); the real
  .NET host turns it off too, since the CLR never releases its heap. The first successful native file read
  of a process also pays about a thousand allocations that live until exit, so the first fixture reads one
  scratch file before its baseline.
- **Interned names are budgeted by a measured cost, never a guess.** Names interned during a run (a loaded
  scene's descriptive entity names, a system a test registers) stay in the process-wide `string_id` table
  by design. What one interning costs in live allocations differs between standard libraries and
  configurations (MSVC Debug: three for a name beyond the 15-byte small-string buffer, two inside it;
  release: two and one), so the first fixture of a process interns one short and one long sentinel name
  under a snapshot and keeps the larger cost (`headless_engine::allocations_per_interned_name()`). The
  check then tolerates `newNames * cost`; its failure text names the delta, the number of new names and the
  budget. The remaining imprecision is a short name in a release build, whose budget is one block wider
  than its cost; an exact `string_id` table allocation counter from core would close it.
- **One failure per failure.** A failed doctest assertion keeps a record alive, which the memory check
  would count as a leak. The fixture therefore disarms its `memory_guard` (fresh baseline plus an immediate
  passing check) before every `REQUIRE` it raises from the constructor, turns the memory check off when a
  frame fails or late input is reported, and reports an unallowed `ERROR` itself, once, after the memory
  check (the `log_capture`'s own destructor check is suppressed and the first offending text is kept in
  fixed storage across the check). `conjure_support_engine_child` proves each case shows exactly one failed
  assertion.
- **Trivially copyable options.** A fixture is usually built from a temporary options object that the
  caller destroys after the constructor took the baseline; a heap-owning member (even an empty
  `std::filesystem::path` allocates its iterator proxy in Debug) would read as a negative delta. The
  project directory is therefore a non-owning pointer to a path that outlives the fixture
  (`&scratch.path()`), and the struct is `static_assert`ed trivially copyable.
- **Worker count.** `jobThreadCount` defaults to `environment().jobThreadCount` and is passed to
  `jobs_settings::workerCount` as given: 0 is the engine's inline job mode (every job runs on the calling
  thread, `08_testing.md` D4), which `tests/integration/test_determinism.cpp` uses as its baseline.
- **Renderer on the null device.** `enableRenderer` needs the shader index `conjure_shaders` writes
  (`CONJURE_TEST_SHADER_DIR`); without the shader target the renderer stays off, `rhi_stats()` is zero,
  `renderer_enabled()` is false and construction logs a WARN on `LOG_TESTING` saying why.
- **A software device, one named backend.** `softwareDevice` sets `rendering.backend` to D3D12 or Vulkan as
  `softwareBackend` says, never AUTO, with `rendering.preferSoftwareAdapter` (WARP on D3D12, a CPU driver on
  Vulkan), so a picture never depends on which backends the build compiles. GPU validation stays off, since WARP
  runs without the Graphics Tools the debug layer needs. A software device that cannot be created fails the
  construction (`REQUIRE`). `rhi_stats()` stays zero on a software device, which keeps no null-device record.
- **The off-screen target.** In a headless runtime rendering on a real backend with `rendering.offscreenWidth` x
  `offscreenHeight` set, `renderer_subsystem` draws the camera views into an RGBA8 target of that size, and
  `read_back_offscreen()` forwards `application::read_back_offscreen()`: the picture the latest frame that drew a
  camera view left there, on the main thread. It fails with `UNSUPPORTED` in a build without the renderer,
  `NOT_AVAILABLE` without a target and `INVALID_STATE` before a frame drew a camera view. The fixture passes the
  off-screen size and debug view to the engine as given while the renderer is on, and `engine_config::validate`
  refuses `rendering.offscreen` wherever no target would be created, so an off-screen size on the null device fails
  the construction instead of being ignored (the child case "an off-screen size on the null device fails
  construction" pins this). With the renderer off both options are ignored, like `softwareDevice`.
- **Golden images render on the software adapter.** `golden_image::render_headless` builds a `headless_engine`
  of its own with `softwareDevice` and an off-screen size, so no other fixture may be alive while it runs and a
  fixture failure (an unallowed `ERROR`, a leak, a failed frame) fails the calling case. Before any fixture it
  refuses with `INVALID_ARGUMENT` a zero size or one above `engine::MAX_OFFSCREEN_EXTENT`, a backend name other
  than `"d3d12"` or `"vulkan"` (the `"null"` default included) and, without `projectDirectory`, a scene path that is
  not absolute (a scheme-qualified one included); it returns `engine::project::load`'s error for a project that
  does not load, `UNSUPPORTED` in a build without the renderer or without that backend, and the device's error
  when the software adapter cannot be created. Once a fixture is built it fails with `UNSUPPORTED` when the renderer
  did not start (no shader index), with `load_scene`'s errors, and with `INVALID_STATE` when no camera drew a view
  in the `settleFrames` frames (0 included): it never returns an image nothing was rendered into.
  `render_offscreen` adds the `CONJURE_TEST_GOLDEN_IMAGES` gate (`environment().goldenEnabled`), failing with
  `UNSUPPORTED` where golden images are disabled.
- **Samples are staged, never opened in place.** Opening a project writes `.meta` sidecars, a `.conjure/`
  folder and, through `script.compile`, `scripts/obj/` into it, so tests and editor sessions open a copy made
  by `stage_sample_project`. In order, it copies the sample's tree, then (with `withDownloaded`) each asset
  `downloaded_assets.json` lists to `<assets root>/<destination>` with the sample's meta beside it, then
  `gameAssembly` into `managed/` (with the `.pdb` and `.deps.json` beside it when they exist), then the contents
  of `pluginDirectory` into `modules/sample_plugin/`. The copy leaves out every folder named `.conjure`, `bin`
  or `obj` at any depth, the top-level `commands/` folder (the command files that build the sample's scenes)
  and each `excludeRelative` path with everything below it, compared in the sample's own spelling. The walk
  does not descend through links: a link to a folder becomes an empty folder, a link to a file is copied as
  the file it names, and sockets and pipes are left out. What it refuses:
  - `INVALID_ARGUMENT` for an empty sample folder or destination, a destination inside the sample, an exclude
    that is empty, absolute, climbs out with `..` or names the whole sample, or (with `withDownloaded`) an
    assets root that is absolute or climbs out. An assets root of `.` or `""` (the project folder itself) is
    allowed;
  - `NOT_FOUND` naming the path for a missing sample folder, `downloaded_assets.json`, downloaded file (the
    message names `python tools/download_test_assets.py`), meta file, game assembly or plugin folder, and for a
    `project.json` that is missing or left out by an exclude when the downloaded assets need its assets root;
  - `ALREADY_EXISTS` when the destination is a file or a folder that is not empty;
  - `PARSE_FAILURE` for a list that does not parse or is not an object with an integer `schema` and an array
    `assets` of objects, and for an entry path that is empty, absolute, climbs out or names a folder (`.` or a
    trailing `/`); `UNSUPPORTED` for a `schema` other than 1;
  - `IO_FAILURE` when the file system refuses a read, a copy or a folder, including an entry the copy keeps
    whose type cannot be read, such as a dangling link;
  - the error of `engine::project::load` for a `project.json` it rejects.

  On an error the destination is removed again when the call created it, and emptied when it was an empty
  folder. A removal the file system refuses (on Windows, a file another program holds open) is logged as a
  `WARN` and leaves behind what it could not remove; the call still returns the error that stopped the stage.
  `stage_downloaded_asset_project` follows the same rules for its project: it looks for the download before it
  touches the destination, so a missing file leaves the destination alone.
- **The real .NET host.** `enableScripting` without `useNullScriptHost` starts the CLR with the managed
  SDK this tree built (`CONJURE_TEST_MANAGED_DIR`, from `conjure_managed_sdk`); the `DOTNET_RUNTIME`
  precondition probe this library installs holds only when hostfxr is found *and* `Conjure.Managed.dll` is
  there, so `CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME)` skips cleanly on a machine without the SDK.
- **Inline scenes.** `load_scene_json` writes the text into the fixture's own in-memory file system and
  loads it through `scene_manager::load_file`, so the scene has a record, an id and can be unloaded.
- **Names without interning.** `find_entity` hashes its argument (`string_id::from_hash`) and
  `spawn_hierarchy` / `spawn_box_body` / `spawn_script_entity` use hashed ids, so building worlds inside
  the fixture's memory guard does not grow the process-wide name table.
- **Protocol client transport.** The client speaks through the `protocol_channel` interface. `editor_core`
  exists (wave 4, `conjure/editor/protocol/loopback_transport.h`), but the in-process and TCP factories of
  the design (`connect_in_process` over `editor::loopback_transport`, and `connect_tcp`) and the design-11
  cases "tcp ping on ephemeral port" and "closed port returns error" are still owed
  (`docs/design/09_cross_area_resolutions.md` 4 item 15(e)). A TCP factory, when it is written, has to open
  with `session.hello` carrying the token the editor writes to `<project>/.conjure/ai_token` (or the one in
  `ai_token_inspect`, for a client that may only run the `read_only` commands, D25), or the server
  answers `UNAUTHORISED` and closes the connection (`docs/design/04_editor.md` D23); the editor tests do
  that over a raw socket (`tests/editor/protocol/test_protocol_server.cpp`,
  `tests/editor/test_ai_protocol_e2e.cpp`). The `LOOPBACK_TCP` precondition probe is
  installed by the editor tests (`tests/editor/editor_test_support.cpp`), not by this library.
  `scripted_protocol_channel::send_line` collects a handler's lines in a list local to the call, so a
  handler that forwards through the same channel loses nothing.
- **Hierarchy plans never overflow.** `spawn_hierarchy` and `hierarchy_entity_count` share one plan in
  fixed storage (at most `MAX_HIERARCHY_DEPTH` levels): per-level arithmetic saturates, a depth above 0
  with zero children per node is unusable (it used to predict more entities than were spawned), and a plan
  beyond a `u32` of entities is unusable too, so the two functions always agree.
- **Public headers are checked alone.** The library registers its headers in `CONJURE_PUBLIC_HEADERS` and
  calls `conjure_header_check(... INCLUDE_ROOT include/)`, the same standalone compile every engine module
  gets.

## How to test

```
python tools/build.py --build-dir build/<dir> --target conjure_support_engine_tests --test -R support_engine
```

The self-tests live in `tests/support/tests/engine/` (one `test_<header>.cpp` per public header). The golden
update-mode cases re-run the executable with `--conjure-update-golden` on the reference cases (missing, out of
date, resized, unreadable, passing), which is why the test target receives its own path as
`CONJURE_SUPPORT_ENGINE_TESTS_PATH`; each reference case therefore has an update-mode half, and the whole
executable also passes when run in update mode. The fixture-failure cases run `conjure_support_engine_child`
(`support_engine_child.cpp`, never registered with CTest), whose cases fail on purpose from a constructor, a
destructor or `step_frames`; the parent checks the exit code, the failure text and that exactly one assertion
failed. The `[scripting]` case that starts the real .NET host skips (exit 77) when
`precondition::DOTNET_RUNTIME` does not hold; the probe case checks that the precondition holds exactly when
hostfxr and the managed SDK (`CONJURE_SUPPORT_ENGINE_TEST_MANAGED_DIR`) are present. The `[gpu]` cases of
`test_headless_engine.cpp` and `test_golden_image.cpp` render on D3D12's software adapter (WARP) behind the
`SOFTWARE_GPU_ADAPTER` probe that `test_headless_engine.cpp` installs. The probe tries D3D12 only, never the
platform's backend, since those cases name D3D12, so they report 77 where D3D12 is not compiled. Every other
case runs on the null device. `test_stress_sample.cpp` is built where the editor core is; it replays small
command files of its own and reads the committed `samples/stress_test`
(`CONJURE_SUPPORT_ENGINE_TEST_STRESS_SAMPLE_DIR`). `test_binding_exclusions.cpp` is built where the bindings are;
it reads inline documents and scratch files, so it needs neither the committed file nor a scene run. To prove the
`CONJURE_WITH_AUDIO=OFF` guards, configure a second directory with `-DCONJURE_WITH_AUDIO=OFF` and build the same
target.
