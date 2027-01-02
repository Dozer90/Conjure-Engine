[Learn the Source](../index.md) → [Development](index.md)

# Testing and Benchmarks
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
<a id="testing"></a>

Every module ships tests, every public header has a test file, and every test is headless and
deterministic. This chapter documents the machinery that makes that cheap: the test support library under
`tests/support/include/conjure/testing/`, the shared `main`, CMake registration, test naming and content, labels,
preconditions and skipping, the header and style checks, how to write and run one test, the editor's and widget
kit's tests and goldens, the game UI's goldens, acceptance, export and parity tests, the GPU golden images, and the
benchmarks.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
<a id="1-overview"></a>

## Overview

- doctest 2.4.11, included only through `conjure/testing/doctest.h` (`DOCTEST_CONFIG_SUPER_FAST_ASSERTS`,
  `DOCTEST_CONFIG_USE_STD_HEADERS`). `tools/check_style.py` rejects a direct `<doctest/doctest.h>` include.
- One CTest entry per `TEST_CASE`, named `<module>.<case>`, run as its own process from
  `build/<preset>/bin` with `--conjure-isolated`. A crash takes down exactly one entry.
- One static support library `conjure_test_support` (`conjure::test_support`, namespace `conjure::testing`,
  depends on `conjure::core` only). `tests/support/src/test_main.cpp` and `tracked_global_new.cpp` are
  compiled into every test executable, not into the library (a `LINK_ENGINE_SHARED` one gets only `test_main.cpp` and
  counts nothing), so the heap allocations of a test process are
  counted (on Linux not those of threads started by code from outside the build, such as a graphics driver's;
  nor, in the integration program, the .NET runtime's own calls on any thread, while engine code it calls back is
  counted; `tracked_global_new.cpp` has the rules) and the shared `main` owns seed, thread count, log sink and assert
  handler.
- Tests run against a real job system (default `clamp(hardware_concurrency(), 2, 8)` workers, `0` = inline)
  and the `null` backends of `platform`, `rhi` and `audio`; nothing may need a GPU, window, audio device or
  network. The few cases that exercise real hardware guard themselves with a precondition (section 6).

<a id="2-registering-tests-with-cmake"></a>

## Registering tests with CMake

```cmake
conjure_add_test_module(<module>
    SOURCES <files...>              # test_<header>.cpp files and helper headers next to them
    [DEPS <targets...>]             # extra link targets (test groups without a library of their own)
    [LABELS <labels...>]            # appended to "unit;<module>"
    [TIMEOUT <seconds>]             # default 120
    [LINK_ENGINE_SHARED]            # link the umbrella conjure::shared instead of the static libraries (below)
    [ENGINE]                        # also link conjure::test_support_engine (the engine fixtures, section 4)
)
conjure_header_check(conjure_<module>)
```

`conjure_add_test_module()` (`cmake/ConjureTesting.cmake`) builds `conjure_<module>_tests` from the sources plus the two
shared translation units, links `conjure::<module>` when that target exists, `conjure::test_support`,
`conjure::platform_defines`, `conjure::warnings` and `conjure::sanitizers`, adds `engine/src` as a private include
directory (tests may reach private module headers), and defines per executable `CONJURE_TEST_EXECUTABLE_NAME`,
`CONJURE_TEST_REPO_ASSET_ROOT` (`tests/assets`), `CONJURE_TEST_DOWNLOADED_ASSET_ROOT` (`tests/.downloaded`),
`CONJURE_TEST_OUTPUT_ROOT` (`build/<preset>/test_output/<target>`) and `CONJURE_TEST_TEMP_ROOT`
(`build/<preset>/test_tmp/<target>`). Discovery is `doctest_discover_tests()` with `TEST_PREFIX "<module>."`,
`EXTRA_ARGS --conjure-isolated`, `WORKING_DIRECTORY bin`, properties `TIMEOUT` and `SKIP_RETURN_CODE 77`; the label list
is applied by a generated `<target>_labels.cmake` because doctest's script flattens nested lists.

`ENGINE` links `conjure::test_support_engine` (or `conjure::test_support_engine_shared` together with
`LINK_ENGINE_SHARED`), the engine-level fixtures of section 4; `tests/integration/CMakeLists.txt` and the engine,
bindings and editor suites use it. The option is a no-op with a notice when `conjure::engine` is not built.

`conjure_add_test_executable(<name> SOURCES ... [DEPS ...] [FOLDER ...])` is the executable half without CTest
registration, used for helper programs such as `conjure_support_child`. `tests/CMakeLists.txt` adds every
`tests/<module>/` that has a `CMakeLists.txt`; `tests/core/CMakeLists.txt` adds an area directory only when
`TARGET conjure::core_<area>` exists (`conjure_add_test_module(core_<area> ...)` in `tests/core/<area>/CMakeLists.txt`).
Every module test directory guards itself the same way, so disabling a subsystem disables its tests. Every module
directory is in the tree; `tests/integration/` adds cross-module scenarios
(`conjure_integration_tests`, plus `conjure_integration_plugin_tests` with `LINK_ENGINE_SHARED` for the sample plugin
scenario), `tests/downloaded/` the scenarios over downloaded assets ([Downloaded-asset tests](#downloaded-asset-tests)),
`tests/runtime/` the process tests of the runtime, `tests/third_party/` the probes of the third-party pins
(section 10), `tests/cmake/` the configure probes of the root `CMakeLists.txt` that a throwaway project cannot stand in
for (`build.renderer_off_configure`, [section 9](#9-header-style-export-and-documentation-checks)), and
`tests/benchmarks/` the benchmark harness (section 11).

`LINK_ENGINE_SHARED` (used by `tests/modules/`) links the umbrella `conjure::shared` and
`conjure::test_support_shared` (the support library compiled against it) instead of the static libraries, so
the executable and the fixture plugins it loads share one engine copy. Such an executable keeps the C
runtime's allocation functions: `memory_guard` and `allocation_scope` count nothing in it, and the suite asserts
"no growth" through the registry instead. The option needs `conjure_finalise_engine()` to have run, which the
root `CMakeLists.txt` does before `tests/` ([Building and Configuration](building-and-configuration.md#44-the-umbrella-shared-library-and-game-modules)).

> [!WARNING]
> Case names become CMake list items and CTest names: they must be unique within the executable and must not contain
> `;` or unbalanced `[` / `]`. `check_style.py` (`test-case-name`) reads the whole name, every literal part (raw
> strings included) across line breaks, comments and the macros between them, and rejects `;` and unbalanced brackets.
> A duplicate name is not caught: CTest's entry for that name runs both cases, so grep the file before adding a case.

<a id="3-conventions"></a>

## Conventions

Follow these test conventions:

| Rule | Detail |
|---|---|
| One file per header | `tests/<module>/test_<name>.cpp` mirrors `engine/include/conjure/<module>/<name>.h` (core: `tests/core/<area>/test_<name>.cpp`); `check_style.py --tests-mirror-headers` enforces it, exceptions with reasons in `tools/style_exceptions.json` |
| File opening | `#include "conjure/testing/doctest.h"` first, then `TEST_SUITE("<module>/<name>")` |
| Case names | `TEST_CASE("<type> - <behaviour in plain English>")`, e.g. `"slot_map - erase invalidates the handle generation"`; bug fixes add `"regression - <issue id> <summary>"` |
| Variants | Use `SUBCASE` for variants of one case. Nest dependent `SUBCASE`s. Adjacent groups run separately. If the runner reports `repeated the same subcase path`, check for a `REQUIRE` that prevents entry into the next branch. Use `CAPTURE(index)` in loops. |
| Tags in the name | `[slow]` (> 1 s), `[parallel]` (asserts on multi-worker behaviour), `[scripting]` (+ `* doctest::timeout(60)`), `[window]` (needs a real window; guarded by `CONJURE_TEST_REQUIRE(precondition::REAL_WINDOW)`) |
| Assertions | `REQUIRE` only when continuing would dereference an invalid result, `CHECK` otherwise; floats through `doctest::Approx` or `CONJURE_CHECK_APPROX`; results through `CONJURE_REQUIRE_OK`, `CONJURE_CHECK_OK`, `CONJURE_CHECK_ERROR`; a nullable pointer the case goes on to use through `CONJURE_REQUIRE_NOT_NULL` |
| Cases in Distribution, checked in review | the nightly runs the unit suite in Distribution, and no pull-request leg does. Distribution compiles out `CONJURE_ASSERT` and the assert of `CONJURE_VERIFY` (`CONJURE_FATAL_ASSERT` stays), TRACE and DEBUG logging, and the bindings call counters with their per-frame failure-log bit: a count of those asserts compares with `testing::expected_asserts(n)` (`n`, and 0 in Distribution); a check of their message or of the assert handler sits under `#if CONJURE_ASSERTS_ENABLED`; a case that checks what an asserting call returns makes the call in an `expect_assert` scope, not inside `CONJURE_CHECK_ASSERTS`, whose statement Distribution compiles but never runs; a TRACE or DEBUG expectation, a call-counter check and a `failure_logged_this_frame` check sit under `#if !CONJURE_DISTRIBUTION` |
| Fixtures | locals in the case body; `TEST_CASE_FIXTURE` allowed, fixture inheritance not |
| Coverage per public type | construction/destruction, happy path, failure path (every `error_code` a `result` function can return), edge cases (empty, max, invalid or stale handle) |
| Forbidden, checked by `check_style.py` (`forbidden-in-tests`) | `std::thread` / `std::jthread` (use `core::jobs`), `sleep_for`, real clock reads (`steady_clock` / `system_clock` / `high_resolution_clock::now`, `core::stopwatch`, `core::default_clock()`: inject a clock instead), `getenv` (only `test_main` reads variables); `doctest-include` catches a direct `<doctest/doctest.h>` |
| Forbidden, checked in review | randomness not derived from `environment().seed`, file I/O outside `temp_directory`, other third-party headers, absolute paths |
| Skipping | `* doctest::skip()` needs a comment with the tracking issue; machine preconditions use `CONJURE_TEST_REQUIRE` (section 6) |

The first group is mechanical: `check_style.py` reports `forbidden-in-tests`; a test file that the
test infrastructure permits exceptions (core areas below `jobs` testing their thread-safety contract, the process tests'
wall-clock timeouts, the clock's own tests, test helpers that bound a wait for work on other threads by a real deadline
when no clock is injected) is listed under `forbidden_in_tests` in `tools/style_exceptions.json` with its reason. A case
that tests a function taking a steady-clock deadline, such as `job_system::wait_until`, may read that clock to build the
deadline. A performance budget is never a unit test's check: it is a benchmark threshold (below).
The second group has no script behind it; the review checklist (section 5 of [Contribution Workflow](../contributing/contribution-workflow.md))
is where it is caught.

<a id="4-the-support-library"></a>

## The support library

All headers are under `tests/support/include/conjure/testing/`, namespace `conjure::testing`; every one has
a self-test in `tests/support/tests/` (`conjure_support_tests`, label `support`).

| Header | Provides | Use it for |
|---|---|---|
| `conjure/testing/doctest.h` | `CONJURE_REQUIRE_OK(expr)`, `CONJURE_CHECK_OK(expr)`, `CONJURE_CHECK_ERROR(expr, errorCode)`, `CONJURE_REQUIRE_NOT_NULL(expr)`, `CONJURE_TEST_REQUIRE(precondition)`, `describe_error(result)`, `has_error(result, code)`, `require_not_null(pointer, expression, file, line)`, `doctest::StringMaker` for `core::uuid` and `core::error`, `toString(core::error_code)` | every test file; the result macros evaluate their expression exactly once and print `category.CODE: message` on failure; see [Null pointers](#null-pointers) |
| `conjure/testing/test_environment.h` | `enum class precondition : u8 { DOTNET_RUNTIME, DOWNLOADED_ASSETS, SOFTWARE_GPU_ADAPTER, LOOPBACK_TCP, REAL_WINDOW, AUDIO_DEVICE, SOFTWARE_VULKAN_ADAPTER, COUNT }`, `struct test_environment` (seed, `jobThreadCount`, `isolatedProcess`, `goldenEnabled`, `updateGoldens`, `realWindowAllowed`, `continueOnAssert`, the four paths `repoAssetRoot`, `downloadedAssetRoot`, `outputRoot`, `temporaryRoot`, `executableName`), `environment()`, `precondition_holds()`, `require_precondition()`, `set_precondition_probe()`, `to_string(precondition)`, `SKIP_EXIT_CODE = 77` | reading the seed and thread count instead of environment variables; installing a probe for a module-dependent precondition |
| `conjure/testing/approx.h` | `approx_equal(left, right, epsilon = EPSILON)` for `f32`, `vec2/3/4`, `quat` (q and -q equal), `mat3/4`, `aabb`, `transform`; `EPSILON = 1.0e-5f`; `CONJURE_CHECK_APPROX(actual, expected)`; `StringMaker` for every math type | comparing results of whole computations |
| `conjure/testing/log_capture.h` | `log_capture`: `contains(level, substring)`, `contains(substring)`, `count(level)`, `count()`, `entries()`, `messages()`, `messages(level)`, `allow_errors()`, `errors_allowed()`, `clear()`; `captured_log_entry { level, category, text }` | asserting on log output; the destructor fails the case when an `ERR` or `FATAL` was logged without `allow_errors()` |
| `conjure/testing/assert_capture.h` | `expect_assert`: `count()`, `failures()` (span of `asserted_failure`, at most `CAPACITY = 8`), `last_message()`, `reset()`; `expected_asserts(n)` (`n`, and 0 in Distribution); `CONJURE_CHECK_ASSERTS(statement)` | code that must assert; scopes nest, record asserts from helper threads, and never allocate |
| `conjure/testing/memory_guard.h` | `memory_guard`: `check()`, `reset_baseline()`, `live_delta()`, `baseline()` | leak detection: the destructor fails the case when live allocations differ from the baseline |
| `conjure/testing/allocation_scope.h` | `allocation_scope`: `allocation_count()`, `free_count()`, `allocated_bytes()`, `reset()`; `CONJURE_CHECK_NO_ALLOCATIONS(statement)` | allocation gates on hot paths (`parallel_for` dispatch, `slot_map` lookup) |
| `conjure/testing/temp_directory.h` | `temp_directory` (optional name prefix): `path()`, `file(name)`, `write_text(name, text) -> result<void>`, `write_file(path, contents)`; `leaked_library_directory`: `path()` | `temp_directory` is the only place tests may do file I/O; unique per instance under `environment().temporaryRoot`, removed on destruction. `leaked_library_directory` is its counterpart for a shared library a case leaves mapped until the process exits (`core::dynamic_library::leak()`, or the binary of a module that faulted): a fresh `p<process id>_<8 hex digits>` directory under `<temporary root>/leaked_libraries/`. Windows cannot delete a mapped file, so there the destructor's removal may fail and stays silent, and construction first removes what other processes left in `leaked_libraries/` (a library a live process maps is locked and stays); a case that uses it therefore must not run in parallel copies of one test program. Elsewhere the destructor removes the directory |
| `conjure/testing/folder_link.h` | `link_folder(target, link) -> std::string`: an empty string when the link was made, otherwise why it was not (never empty on failure, even when the tool said nothing) | a case that must follow, or must refuse, a folder reached through a link: a junction on Windows (`cmd /c mklink /J`, which any account may make, where a symbolic link needs administrator rights or developer mode), a directory symbolic link elsewhere. Both paths reach `mklink` as UTF-8, so a name outside the active code page links too. Make the link inside a `temp_directory` |
| `conjure/testing/uninspectable_file.h` | `uninspectable_file(file)`, with `failure() -> std::string`: empty when the file refuses every question, otherwise why it could not be made so | a case that must not take "cannot tell" for "nothing there". On Windows the file and its folder are there and grant nobody anything; elsewhere the folder is a link that leads back to itself. The destructor gives the rights back. Make it inside a `temp_directory` |
| `conjure/testing/test_assets.h` | `repo_asset(relativePath)`, `downloaded_asset(relativePath)` | fixtures under `tests/assets` (always present) and `tests/.downloaded` (behind `precondition::DOWNLOADED_ASSETS`) |
| `conjure/testing/truetype_builder.h` | `make_ligature_font(options)` with `ligature_font_options` (`withGsub`, `gsub`, `calt`, `withGdef`, `extraGlyphs`, `extraGlyphsInked`, `tildeGlyph`, `equalGlyphArrayDelta`, `zeroSearchFields`, `outlineGlyphs`, `kernPairs`, `extraGlyphWidth`, `overlapGlyphs`, `stressGlyphs`, `stressComposites`, `extraTables`, `cffOutlines`, `cffCidKeyed`); `ligature_glyph`, `glyph_id`, `outline_glyph`, `outline_glyph_id`, `overlap_glyph`, `overlap_glyph_id`, `stress_glyph`, `stress_glyph_id`, `LIGATURE_FONT_UNITS_PER_EM`, `LIGATURE_FONT_CELL`, `LIGATURE_FONT_CHARACTERS`, `set_glyph_box`; the table builders `coverage_format1`/`2`, `single_format1`/`2`, `single_format1_range`, `chain_format1`/`2`/`3`, `ligature_subtable`, `build_gsub`, `build_gdef`, `make_standard_calt`, `build_chained_generations_gsub`; `kern_pair`, `build_kern`, `standard_kern_pairs` | a hand-built TrueType font, written from the public OpenType specification, whose every rule a test knows, so the text module's tests and the widget kit's typography tests need no downloaded font. It has the tables ImGui's rasteriser and the kit's font loader read (`cmap`, `glyf`, `head`, `hhea`, `hmtx`, `loca`, `maxp`) plus `GDEF` and `GSUB`: box glyphs one 600-unit cell wide, a spacer, three ligature glyphs, a glyph two cells wide and a combining mark. Outline glyphs (a ring whose inner contour is a hole, and a triangle) and a `kern` table are opt-in, so the default font keeps its bytes. So are glyphs whose contours overlap or lie in each other's holes, glyphs of thousands of points or contours and small composites of one, any table a case writes itself, and CFF outlines in place of `glyf` and `loca` (an `.otf`, CID-keyed if asked). The builders compose other tables, damaged ones included |

### Null pointers

`CONJURE_REQUIRE_NOT_NULL(expr)` is for a case that goes on to use a nullable result, such as a `find()` or an
asset's `get()`. It evaluates the expression once and yields a reference to what it points at. A null pointer logs a
failure at the caller's file and line, with the expression's text, and ends the case as a failed `REQUIRE` does:

```cpp
CHECK(CONJURE_REQUIRE_NOT_NULL(map.find(first)) == "one");   // tests/core/containers/test_slot_map.cpp
```

The end of the case is a call the compiler knows never returns, so an optimising build sees the dereference on the
non-null path only. A `REQUIRE(pointer != nullptr)` before the use cannot show it that. GCC's `-Wnull-dereference`
(`cmake/ConjureWarnings.cmake`) needs this in the Linux GCC Development build, which compiles at `-O2` with warnings
as errors. The macro also ends the case from inside a `CHECK(...)`, because `DOCTEST_CONFIG_SUPER_FAST_ASSERTS`
leaves doctest's assertions without a `try`/`catch`.

> [!WARNING]
> Never use `CONJURE_REQUIRE_NOT_NULL` inside `CHECK_NOTHROW` or `CHECK_THROWS*`. They catch the exception that ends
> the case and report it as their own result.

<a id="41-the-engine-support-library"></a>

### The engine support library

`tests/support/engine/` builds `conjure_test_support_engine` (`conjure::test_support_engine`; the `_shared`
twin for `LINK_ENGINE_SHARED` executables) on top of the core library and `conjure::engine`, with the optional
renderer, physics, audio and scripting libraries when they are compiled. Where the editor core is
built, the static library (not the `_shared` twin, whose executables have the editor core inside `conjure_shared`)
also compiles `stress_sample` and links `conjure::editor_core`. Where the bindings are built, both variants compile
`binding_exclusions` (`conjure_shared` holds the bindings too). Headers are under
`tests/support/engine/include/conjure/testing/`, self-tests in `tests/support/tests/engine/`
(`conjure_support_engine_tests`), and `check_style.py --tests-mirror-headers` pairs the two like a module.

The same folder builds the CPU rasteriser, `soft_raster.h` and `raster_draw_list.h`, as a library of its own,
`conjure_test_support_soft_raster` (`conjure::test_support_soft_raster`), with a `_shared` twin
(`conjure::test_support_soft_raster_shared`) compiled against `conjure::shared` where that exists. It needs
`conjure::core` only, so the folder declares it before it checks for `conjure::engine`, and it exists in every tree.
Each engine support library links its own variant publicly, so an `ENGINE` module reaches the rasteriser without
naming it. A test module that links no engine test support lists it in its `DEPS`: `conjure_renderer_tests`, whose
`test_ui_coverage_reference.cpp` holds the renderer's SDF coverage shader to it, and `conjure_ui_visual_tests`
([Game UI tests](#game-ui-tests)). In a tree with ImGui (an editor build) the library also compiles `soft_raster`'s
ImGui entry (`soft_raster_imgui.cpp`), takes ImGui's include directories and definitions for it, never its code, and
defines `CONJURE_TESTING_SOFT_RASTER_IMGUI=1` publicly: `soft_raster.h` declares the entry only under that switch, so
a tree without ImGui refuses a call at compile time instead of at link time. `conjure_header_check` compiles both
headers alone, and their self-tests are in `conjure_support_engine_tests` with the rest.

| Header | Provides | Use it for |
|---|---|---|
| `conjure/testing/headless_engine.h` | `headless_engine_options` (`jobThreadCount`, `fixedDeltaSeconds`, `enableRenderer`, `softwareDevice`, `softwareBackend`, `offscreenWidth`, `offscreenHeight`, `offscreenDebugView`, `enablePhysics`, `enableAudio`, `enableScripting`, `useNullScriptHost`, `allowErrors`, `checkMemory`, `projectDirectory`, `gameAssembly`, `registerSystems`, `addSubsystems`), `software_device_backend` (`D3D12`, `VULKAN`), `platform_software_backend()`, `headless_engine`: `load_scene`, `load_scene_json`, `step_frames`, `step_seconds`, `application()`, `context()`, `world()`, `scenes()`, `active_scene()`, `window()`, `input()`, `rhi_stats()`, `renderer_enabled()`, `read_back_offscreen()`, `audio_stats()`, `checks()`, `logs()`, `frame_index()`, `fixed_update_count()`, `world_hash()`, `find_entity()` | a whole `engine::application` on the null window, device and audio backend with `log_capture` and `memory_guard` built in; `jobThreadCount` 0 runs the jobs inline; a one-time warm-up process absorbs the process-wide first-use allocations. With `softwareDevice` the renderer runs on the software adapter of `softwareBackend` (WARP on D3D12, a CPU driver on Vulkan; by default `platform_software_backend()`, D3D12 on Windows and Vulkan elsewhere) instead of the null device, and `rhi_stats()` stays zero. With an off-screen size as well, the camera views draw into an RGBA8 target of that size, optionally as `offscreenDebugView`, which `read_back_offscreen()` reads back (`application::read_back_offscreen`). An off-screen size on the null device fails construction: `engine_config::validate` refuses `rendering.offscreen` there |
| `conjure/testing/input_script.h` | `input_script`: `key`, `tap_key`, `text`, `mouse_move`, `mouse_button`, `mouse_scroll`, `gamepad_*`, `push`, `events_for(frame)`, `close_frames_before`, `late_event_count` | scripted input replayed into the null window frame by frame; frames are absolute (schedule at `frame_index() + n` after stepping) and an event scheduled for a frame that already ran fails the case at the next `step_frames` |
| `conjure/testing/world_builder.h` | `spawn_many`, `spawn_hierarchy(scene, hierarchy_shape)`, `hierarchy_entity_count`, `spawn_box_body`, `spawn_script_entity`, `mark_dirty_fraction` | populating a world or scene with 10,000 entities in one call |
| `conjure/testing/protocol_client.h` | `protocol_channel`, `scripted_protocol_channel`, `protocol_client`: `send(command, args)`, `send_raw`, `receive`, `events()`, `response_ok`, `error_code_of` | driving the editor protocol from a test without sockets |
| `conjure/testing/sample_project.h` | `sample_stage_options`, `stage_sample_project`, `downloaded_asset_project_options`, `stage_downloaded_asset_project`, the constants `SAMPLE_DOWNLOADED_ASSETS_FILE`, `SAMPLE_PLUGIN_FOLDER`, `SAMPLE_MANAGED_FOLDER` and `DOWNLOADED_PROJECT_ASSETS_ROOT` | copying a sample, or the smallest project one downloaded asset imports in, into a scratch folder before a test opens it ([Staging a sample project](#staging-a-sample-project)) |
| `conjure/testing/stress_sample.h` | the sample's names and counts (`STRESS_SAMPLE_COMMAND_FILE`, `STRESS_SAMPLE_SCENE_FILE`, `STRESS_SAMPLE_GENERATED_SCENES`, `STRESS_SAMPLE_MESH_META_FILE`, `STRESS_SAMPLE_MESH_SUB_ASSET`, `STRESS_SAMPLE_GRID_SIDE`, `STRESS_SAMPLE_BOX_COUNT`, `STRESS_SAMPLE_ENTITY_COUNT`, `STRESS_SAMPLE_BODY_COUNT`), `HEADLESS_EDITOR_REPLY_TIMEOUT_SECONDS` (30 s), `MISSING_DOTNET_EXECUTABLE`, `stress_sample_replay`, `headless_editor_options`, `stress_sample_mesh_id`, `stage_stress_sample`, `replay_stress_sample` | staging `samples/stress_test`, replaying its command file through an in-process headless editor over the copy and then booting the scene the replay saved, as `integration.stress_sample` and `benchmark.engine.full_frame_10k_stress_sample` do; `headless_editor_options` (headless, no protocol server, the engine at `WARN`, a scratch user configuration folder, the 30 s asynchronous-reply timeout, the project trusted for that editor only) serves any test's in-process headless editor; built only where `conjure::editor_core` exists, and only in the static library |
| `conjure/testing/golden_image.h` | `golden_options`, `golden_result`, `golden_reference_format`, `golden_image::render_headless`, `render_offscreen`, `platform_backend_name`, `compare`, `compare_images`, `make_diff`, `reference_path`, `output_directory` | the golden-image scenarios. `render_headless` renders a scene through a `headless_engine` on the software adapter of the backend `backendName` names (`"d3d12"`, WARP, or `"vulkan"`; `platform_backend_name()` is the platform's) into a `width` x `height` off-screen target, steps `settleFrames` frames at 1/60 s and reads the picture back; it refuses a bad size, any other backend name and, without `projectDirectory`, a scene path that is not absolute before it builds a fixture, and returns `INVALID_STATE` when no camera drew a view. `render_offscreen` is the same behind `CONJURE_TEST_GOLDEN_IMAGES`. References are `reference/<scene>/<backend>.jxl`, lossless JPEG XL tagged sRGB that the renderer module reads and writes (`.png` with `referenceFormat` `PNG`); update mode writes in the reference's format, and `actual.png` and `diff.png` stay PNG. The default limits let up to 0.5 % of the pixels be wholly wrong (a 33x33 block at 640x360), so review the reference images of a PR, which is the guard against a small missing object |
| `conjure/testing/raster_draw_list.h` | `raster_draw_list` (`vertices`, `indices`, `commands`), `raster_vertex` (`x`, `y`, `u`, `v`, `colour`), `raster_command` (`clip`, `texture`, `vertexOffset`, `firstIndex`, `indexCount`, `edgeGain`, `material`), `raster_clip`, `raster_material` (`SOLID`, `TEXTURE`, `COVERAGE`, `SDF`), `pack_raster_colour`, `sdf_target_pixels_per_bake_pixel`, `sdf_edge_gain` | the input of `soft_raster`'s core, with no ImGui type: triangles in target pixels, drawn three indices at a time from each command's `firstIndex`, every index counted from its `vertexOffset`, under the command's scissor, texture and material. Colours are straight-alpha RGBA8, red in the low byte (`pack_raster_colour`); texture coordinates are fractions of the texture. `SOLID` draws the vertex colour and reads no texture, `TEXTURE` multiplies it by an RGBA8 texel, `COVERAGE` multiplies its alpha by a one-byte coverage texel (`raster_texture_format::R8`), and `SDF` multiplies its alpha by the coverage of a one-byte signed distance field, `saturate(0.5 + (s - 128) * edgeGain)`, with `edgeGain` from `sdf_edge_gain` |
| `conjure/testing/soft_raster.h` | `soft_raster` (`add_texture`, `clear`, `draw`, `pixels`, `pixel`, `width`, `height`, `pixel_hash`, `to_image`, `write_png`), `raster_texture` (`format`: `raster_texture_format::RGBA8` or `raster_texture_format::R8`), `raster_stats` (`unknownTextures`, `outOfRangeTriangles` and `rejectedCommands` among its counters) | rasterising draw lists on the CPU into the same bytes on every compiler and platform (integer pipeline after one rounding to 8 sub-pixel bits, top-left fill rule, the renderer backend's scissor arithmetic), for the [widget kit goldens](#widget-kit-goldens), the painter's pixel-coverage cases, the [game UI tests](#game-ui-tests) and the GPU golden case `ui_draw_list`, which compares the game UI's GPU picture with it. The core, `draw(const raster_draw_list &)`, builds in every tree; a command whose indices leave the list, or an `SDF` command whose edge gain is not finite, is negative or is 2^20 or more, is not drawn and counts in `rejectedCommands`. A command whose texture was never added with `add_texture`, or whose texture has the wrong format for its material, counts in `unknownTextures` and is drawn as the renderer's `ui_pass` draws a texture that does not resolve: a `TEXTURE` command samples opaque white, so it draws its vertex colour, and a `COVERAGE` or `SDF` command (a glyph page that is not ready) is not drawn. Every kit golden and game UI golden checks that `unknownTextures` is 0. `draw(const ImDrawData &)` is an adapter that maps ImGui's vertices and clip rectangles through `DisplayPos` and `FramebufferScale` into target pixels and draws them through the core, skipping and counting draw callbacks; it exists only where ImGui does (above), and the header itself includes no ImGui |
| `conjure/testing/fake_ui_router.h` | `fake_ui_router`: the answers `mConsumeAll` and `mFlags`, the removal targets `mRemoveFrom` and `mRemoveOnSettle`, the switch `mRecord`, the records `mRouteCount`, `mSettleCount`, `mRouted` and `mRoutedAtSettle`; `route_event`, `settle_capture_flags`, `saw(text)`, `clear()` | an `engine::ui_event_router` a case installs with `application::set_ui_event_router` in place of the game UI, as the engine's event pump cases and the bindings' `Time` cases do. It answers `mConsumeAll` for every routed event and `mFlags` when the pump settles the capture flags, counts both calls and, while `mRecord` is set, records each event's `platform::to_string` text (`saw()` searches it) and the route count at each settle. With `mRemoveFrom` or `mRemoveOnSettle` set it removes itself from that application at its next event or while settling, which is how a case proves the pump survives a router that goes away mid-frame. `clear()` forgets the calls and keeps the answers. With `mRecord` off it allocates nothing, for a case under an allocation gate or a `headless_engine` memory check. Declare it before the application, so it outlives it; main thread only. Self-test: `tests/support/tests/engine/test_fake_ui_router.cpp` |
| `conjure/testing/binding_exclusions.h` | `binding_exclusion` (`id`, `function`, `reason`), `binding_exclusion_list` (`exclusions`, `problems`, `valid()`), `read_binding_exclusions(root)`, `load_binding_exclusions(path)` | the rules of `tests/binding_exclusions.json` in one place for the two tests that apply them, `bindings.call_counters` (offline) and the `feature_test` scene run: `schema` 1, an `exclusions` array, every `function` a native entry named once, every `reason` non-empty and on one line. Each broken rule is one message in `problems` and its entry is left out of `exclusions`; loading fails only for a file that cannot be read or is not JSON. Self-test: `tests/support/tests/engine/test_binding_exclusions.cpp`; built only where `conjure::bindings` exists |
| `conjure/testing/recording_window.h` | `recording_window(inner)`: a `platform::window` that forwards every call to `inner` and records each `set_cursor_shape` and `set_cursor_mode` argument in order (`mCursorShapes`, `mCursorModes`, `clear()`) | checking which cursor shapes and modes code asks a window for, such as the ImGui layer's |
| `conjure/testing/log_category.h` | `LOG_TESTING` | the library's own messages |

A draw list for `soft_raster`'s core is built by hand, as its self-test
(`tests/support/tests/engine/test_soft_raster.cpp`) builds them; this one draws a single red triangle on black:

```cpp
#include "conjure/testing/doctest.h"
#include "conjure/testing/raster_draw_list.h"
#include "conjure/testing/soft_raster.h"

using namespace conjure;
using namespace conjure::testing;

TEST_CASE("soft_raster - a SOLID triangle draws its vertex colour") {
    constexpr u32 RED_VERTEX = pack_raster_colour(255, 0, 0, 255);
    raster_draw_list list = {};
    list.vertices.push_back(raster_vertex{0.0f, 0.0f, 0.0f, 0.0f, RED_VERTEX});
    list.vertices.push_back(raster_vertex{16.0f, 0.0f, 0.0f, 0.0f, RED_VERTEX});
    list.vertices.push_back(raster_vertex{0.0f, 16.0f, 0.0f, 0.0f, RED_VERTEX});
    list.indices = {0, 1, 2};
    list.commands.push_back(raster_command{
      .clip = {0.0f, 0.0f, 32.0f, 32.0f},
      .texture = 0,
      .vertexOffset = 0,
      .firstIndex = 0,
      .indexCount = 3,
      .edgeGain = 0.0f,
      .material = raster_material::SOLID
    });

    soft_raster raster(32, 32);
    raster.clear({0, 0, 0, 255});
    CHECK(raster.draw(list).triangles == 1);
    CHECK(raster.pixel(2, 2) == core::rgba8{255, 0, 0, 255});
}
```

> [!WARNING]
> `memory_guard` sees doctest's own bookkeeping. Create the guard after the `SUBCASE` selection (or call
> `reset_baseline()` once the variant is chosen) and never enclose a `SUBCASE` boundary or a message macro
> on a worker thread; `test_main` pre-grows doctest's INFO stack so the `CONJURE_*` macros are safe inside a
> guard on the test thread only.

> [!CAUTION]
> Outside an `expect_assert` scope a failed `CONJURE_ASSERT` fails the current case, prints the captured
> log and aborts the process, in a direct run as much as under CTest. Code under test must early-out after
> its assert so that a scope which records and continues cannot corrupt state.

### Staging a sample project

Stage `samples/feature_test` in a scratch folder. Opening the project can write metadata and cache files.
The editor builds the root `Game.csproj` from `assets/scripts/` into `.conjure/scripts/`. The runtime can
instead use a staged `managed/Game.dll`. The helpers in `conjure/testing/sample_project.h` prepare the copy.

- `stage_sample_project(options)` copies `options.sampleDirectory` into `options.destination`, which must be missing or
  an empty folder outside the sample, and returns the staged root. It leaves out every `.conjure`, `bin` and `obj`
  folder, the top-level `commands/` folder and the paths of `excludeRelative`. With `withDownloaded` it adds each
  asset `downloaded_assets.json` lists, from `environment().downloadedAssetRoot` to `<assets root>/<destination>`,
  with its metadata. Supply `gameAssembly` to copy the DLL and any adjacent `.pdb` and `.deps.json` into
  `managed/`. Supply `pluginDirectory` to populate `modules/sample_plugin/`.
- `stage_downloaded_asset_project(options)` writes the smallest project one downloaded asset imports in: a
  `project.cnjr` with the assets root `assets` and the one file, so every record of the startup scan belongs to it.
  The [downloaded-asset tests](#downloaded-asset-tests) use it.

Both return `NOT_FOUND` naming `python tools/download_test_assets.py` when a downloaded file is missing. On any error
they return the destination to the state they found it in; a removal the file system refuses is logged as a `WARN`
and leaves files behind. `tests/support/engine/README.md` lists every error code.

`samples/stress_test` has a stage of its own, `stage_stress_sample` (`conjure/testing/stress_sample.h`): it calls
`stage_sample_project` and also leaves out `assets/scenes/`, the folder a replay of the sample's command file in place
writes, which the sample's `.gitignore` ignores.

The build order serves the sample. The root `CMakeLists.txt` runs `include(ConjureManaged)` itself, not only in
`managed/`, because the samples, a sibling of `managed/`, declare managed projects with `conjure_add_managed_project`
too. It adds `samples/` before `tests/`, because the tests look for the sample's game assembly target
(`conjure_managed_feature_test_scripts`) with `if(TARGET ...)`, and a target declared later is invisible to that check.

<a id="5-test-executable-start-up"></a>

## Test executable start-up

`tests/support/src/test_main.cpp` (`DOCTEST_CONFIG_IMPLEMENT`) does, in order: parse the `--conjure-*`
arguments (environment variables are the fallback) into `test_environment` and hand everything else to
doctest; replace the console sink by a 4,096-entry ring buffer that a doctest listener dumps to stderr when a
case fails; install `detail::testing_assert_handler`; seed `core::random` and designate the main thread
(`core::jobs::set_main_thread()`); print `seed=<n> threads=<n>` to stderr; run. An unknown `--conjure-*`
option exits with code 3.

In a full Linux console run with the managed test scripts, `conjure_bindings_tests` runs the native
cases first, then the `[dotnet]` cases in the same process. This keeps the managed runtime out of the
native memory checks. A failure in either group counts. CTest still runs each case separately.

| Argument | Variable | Default | Effect |
|---|---|---|---|
| `--conjure-seed=N` (decimal or `0x` hex) | `CONJURE_TEST_SEED` | `0x5EED` | seeds `core::random::default_engine()`; read back through `environment().seed` |
| `--conjure-threads=N` (<= 1024) | `CONJURE_TEST_THREADS` | `clamp(hardware_concurrency(), 2, 8)` | `environment().jobThreadCount`; `0` runs every job inline |
| `--conjure-isolated` | `CONJURE_TEST_ISOLATED` | off (CTest passes it) | unmet preconditions exit 77 instead of returning |
| `--conjure-update-golden` | `CONJURE_TEST_UPDATE_GOLDEN` | off | tests that keep a reference overwrite it: the [GPU golden images](#gpu-golden-images), the [widget kit goldens](#widget-kit-goldens), the editor's [structural references](#structural-references), the [game UI goldens](#the-game-ui-goldens) and the HUD export's picture ([The export test](#the-export-test)), the protocol dump `docs/generated/editor_protocol.json` and the scene round-trip fixture |
| `--conjure-continue-on-assert` | `CONJURE_TEST_CONTINUE_ON_ASSERT` | off | an unexpected assert on the test thread fails the case and continues instead of aborting |
| - | `CONJURE_TEST_WINDOW=1` | off | `precondition::REAL_WINDOW` holds; never in CI |
| - | `CONJURE_TEST_DOWNLOADED_ASSET_ROOT` | compile definition | the one variable that overrides a compiled-in path, for testing the precondition itself |

<a id="6-preconditions-and-skipping"></a>

## Preconditions and skipping

`CONJURE_TEST_REQUIRE(precondition::X);` is the first statement of a case that needs something from the
machine. When the precondition holds it is a no-op. Otherwise, under CTest (`isolatedProcess`) it prints
`skipped: precondition X not met (file:line)` and exits with `SKIP_EXIT_CODE` (77), which `SKIP_RETURN_CODE 77`
turns into *Not Run*; in a direct run it emits a doctest `MESSAGE` and returns from the case.

| Precondition | Holds when |
|---|---|
| `DOWNLOADED_ASSETS` | `tests/.downloaded/` exists and the stamp file `.assets_ready` exists in its parent directory, i.e. `tests/.assets_ready` (`precondition_holds()` in `tests/support/src/test_environment.cpp`, as implemented) |
| `REAL_WINDOW` | `CONJURE_TEST_WINDOW=1`; used by `tests/platform/test_backend_conformance.cpp` to run the GLFW backend through the same cases as the null backend |
| `SOFTWARE_GPU_ADAPTER` | the probe that the rhi, renderer, engine and editor test executables install with `set_precondition_probe()` (`tests/rhi/rhi_test_support.cpp`, `tests/renderer/renderer_test_support.cpp`, also compiled into `conjure_editor_tests` when the renderer is built, and `tests/engine/engine_test_support.cpp`) can create a D3D12 device with `preferSoftwareAdapter` (WARP; false wherever D3D12 is not compiled); guards the D3D12 and Vulkan cases of `test_device`, `test_swapchain` and `test_shader_library` ([RHI module](../engine/rhi.md#9-tests)). `conjure_support_engine_tests` installs a D3D12-only copy of the probe (`tests/support/tests/engine/test_headless_engine.cpp`), never the platform's backend: it guards the `[gpu]` cases of `test_headless_engine.cpp` and `test_golden_image.cpp`, which name D3D12 and therefore report *Not Run* where D3D12 is not compiled. `conjure_golden_tests` installs a probe on the platform's golden backend instead (`tests/golden/golden_test_support.cpp`): the software adapter of D3D12 on Windows (WARP) and of Vulkan elsewhere (the CPU driver the loader picks); it guards every image case of the [GPU golden images](#gpu-golden-images) |
| `SOFTWARE_VULKAN_ADAPTER` | the probe that the rhi, renderer and editor test executables install (`tests/rhi/rhi_test_support.cpp`, `tests/renderer/renderer_test_support.cpp`, also compiled into `conjure_editor_tests` when the renderer is built) can create a Vulkan device with `preferSoftwareAdapter`, a CPU driver such as Mesa's lavapipe (false at once wherever Vulkan is not compiled); guards the `[gpu]` cases on a CPU Vulkan device: the `test_swapchain` case that records barriers, a clear, a render pass and a read-back, and the two `test_renderer_gpu` cases that draw two lit spheres in perspective and a cube's shadows under a sun, a spot and a point light. All three are compiled only where the Vulkan backend is (`CONJURE_RHI_VULKAN`), so a Windows tree with the default D3D12-only backend has no such case to skip |
| `AUDIO_DEVICE` | the probe `tests/audio/audio_test_support.cpp` installs finds a miniaudio playback device; guards `test_miniaudio_backend` ([Audio module](../engine/audio.md#13-tests)) |
| `DOTNET_RUNTIME` | the probe the scripting, bindings and engine support libraries install finds the managed SDK this tree built (`Conjure.Managed.dll` under the `CONJURE_TEST_MANAGED_DIR` definition) and a .NET runtime (`scripting::is_runtime_available()` finds `hostfxr`); guards every `[dotnet]` and `[scripting]` case. The runtime tests install their own probe (`tests/runtime/runtime_test_support.cpp`): the managed SDK in `managed/` next to `conjure_runtime`, `Conjure.TestScripts` v1 and a .NET runtime; their `[dotnet]` case is compiled only where `CONJURE_RUNTIME_TEST_HAS_DOTNET` is 1 |
| `LOOPBACK_TCP` | the probe `tests/editor/editor_test_support.cpp` installs can open and connect a loopback socket; guards the TCP transport cases |

The default test presets exclude the labels `benchmark|golden|kit_visual|ui_visual|downloaded|slow|process`, so a fresh
clone without network is green. `tools/ctest_check_skips.py` reads the JUnit reports of a job's `ctest` runs (`--junit`,
repeatable) and fails on any *Not Run* it cannot allow. A skip is allowed only when the case exited with 77 and printed
exactly one `skipped: precondition X not met` line, and an allowed label (`CONJURE_TEST_ALLOWED_SKIPS` or
`--allow-label`) or a tag in the case's name (`--allow-tag`) stands for X: `window` for `REAL_WINDOW`, `downloaded` for
`DOWNLOADED_ASSETS`, `audio_device` for `AUDIO_DEVICE`, `gpu` for either software adapter, `dotnet` for
`DOTNET_RUNTIME`, and the label `golden` for `SOFTWARE_GPU_ADAPTER`. A set-up failure (CTest could not find the
executable or a required file, or a fixture failed), a disabled case and a skip for another precondition are never
allowed, and a value that stands for no precondition is a usage error (exit 2). The labels come from the report's
`cmake_labels`, or else from `ctest --show-only=json-v1` (pass `--config` on a multi-configuration tree). Its self-test
runs under CTest as `tools.ctest_check_skips`. CI runs the check over both reports of a leg with `--allow-tag window
--allow-tag downloaded --allow-tag audio_device`, plus `--allow-tag gpu` on Linux, where no D3D12 WARP adapter exists.
The nightly golden jobs pass no tag and allow no label, because every golden case must run; the tool's self-test holds
each workflow job's `--allow-tag` set to its policy ([Continuous
Integration](continuous-integration.md#6-the-nightly-workflow)).

### Downloaded-asset tests

`tests/downloaded/` builds `conjure_downloaded_tests` (label `downloaded`), the cases over the public assets
`tools/download_test_assets.py` fetches into `tests/.downloaded/`. `tests/CMakeLists.txt` adds the directory after
`integration/`, whose fixture plugin folder it reads from the cache.

| File | Scenario |
|---|---|
| `test_gltf_damaged_helmet.cpp` `[slow]` | Khronos' DamagedHelmet through the glTF importer and the asset database: one node, one mesh of 14,556 vertices and 46,356 indices, one material and five 2048 x 2048 textures in their colour spaces, uploaded by the renderer on the null device over several frames |
| `test_hdri_import.cpp` `[slow]` | the 1k `kloofendal_48d_partly_cloudy_puresky` HDRI through the environment importer and its bake: the sky and prefiltered cubemaps at the default sizes and mip counts, finite texels, the SH9 irradiance, and the upload on the null device in one frame |
| `test_feature_test_replay.cpp` | `samples/feature_test/commands/build_feature_test.json` replayed by an in-process headless editor (no protocol server, the null script host) over a stage of the sample with the downloaded assets and the sample plugin, which leaves out the files the replay writes: every file `commands/generated.json` lists under `compare` must equal the committed one byte for byte, the two scene `.meta` files under `pinned` must stay unchanged and the scenes keep their ids, no other scene or prefab file (or `.meta` of one) may appear in the replayed project's assets folder, the two lists may not share an entry, and the committed and the replayed scene must load into fresh `headless_engine`s with equal world hashes |
| `test_feature_test_scene.cpp` | the sample staged with the downloaded assets, its built `Game.dll` and the sample plugin, run for 600 frames in a `headless_engine` with the real CLR, the scripting bindings, the renderer on the null device, physics and the null audio backend, with scripted input (W tapped at frame 10, a mouse move of (32, 16) at frame 20, gamepad 0 connected with A tapped at frame 30); see [The feature_test scene run](#the-feature_test-scene-run) |
| `test_export_roundtrip.cpp` `[slow]` | the sample staged with the downloaded assets (no `Game.dll`, no plugin) exported through `engine::export_pipeline` with the runtime and its licence notices: the cooked `manifest.json` holds the startup scene, `sub_scene`, which a script field names and the sample's `assets.always_include` lists, and the prefabs and the material that only script fields reach; the notices travel byte for byte; the exported `conjure_runtime`, spawned with `--project <dir> --headless --frames 60`, exits 0 within 180 s and reports its 60-frame shutdown; and the development and the exported project, each loaded headless for one frame with the renderer, physics, audio and scripting off, hold as many entities with each component type on as many of them |

Each case starts with `CONJURE_TEST_REQUIRE(precondition::DOWNLOADED_ASSETS)` and carries `[downloaded]` in its name,
so a run without the stamp `tests/.assets_ready` reports it as *Not Run*. With the stamp present but a file missing,
the case fails instead: `stage_downloaded_asset_project` or `stage_sample_project` returns `NOT_FOUND` naming the file
([Staging a sample project](#staging-a-sample-project)). The two import scenarios run through `headless_engine` and
compile only where `conjure::renderer` exists. The replay compiles where the editor core, scripting and the sample
plugin are built, and the scene run where scripting, the bindings, the sample's `Game.dll` target and the sample plugin
are; a tree without the renderer, physics or audio that the sample uses builds them and fails them at run time. The
export round trip compiles where `conjure_runtime` is built and needs nothing else, since it loads the sample with
every optional subsystem off.

The three cases tagged `[slow]`, the export round trip and the two import scenarios, carry `unit;downloaded;slow`:
the directory writes a tag-label file like `tests/integration` does, so `ctest -L slow` lists them with the other slow
cases. They keep the `downloaded` label, so `ctest -L downloaded` still runs every case, and so does pull-request
CI's `-L "downloaded|process"` step; no CI run gains or loses a case through the label.

The `feature_test` sample's scenes and prefabs are the replay's output, committed as written. To change them, edit
`build_feature_test.json`, run the replay, review each replayed file it writes below
`test_output/conjure_downloaded_tests/feature_test_replay/` and copy the reviewed files over the sample; a generated
file is never edited by hand, and a `pinned` file is never copied from a replay, since a difference there means an id
changed. `generated.json` also records how the command file's ids are made.

The executable is registered with `ENGINE` and `LINK_ENGINE_SHARED`, because the replay and the scene run load the
staged `feature_test` sample's `sample_plugin`, which links `conjure_shared` as well: the process must hold one engine
copy. A `LINK_ENGINE_SHARED` executable keeps the C runtime's allocation functions, so these cases have no leak gate
and set `checkMemory = false`. Its timeout is 900 s (`TIMEOUT 900`). The export round trip reads the runtime's paths
through `tests/integration/integration_engine_support.h`, which the executable compiles as well.

The test presets leave the label out. Fetch the assets once, then run the label through the build tree:

```bash
python tools/download_test_assets.py
ctest --test-dir build/<preset> -L downloaded --no-tests=error
```

#### The feature_test scene run

`test_feature_test_scene.cpp` is the gate that the sample covers the engine. After its 600 frames it checks:

- no `ERROR` was logged;
- every registered component type that is neither `EDITOR_HIDDEN` nor `TRANSIENT` (the types the command file
  authors) is carried by an alive entity, and so is every `TRANSIENT`, non-hidden type (the types the runtime adds);
  the two lists are reported separately;
- every native entry is called at least once unless `tests/binding_exclusions.json` lists it, and no listed entry is
  called: a listed entry that is called is reachable, so its exclusion is removed. The file is read through
  `testing::binding_exclusions`, and each broken rule fails the case. Distribution keeps no call counters, so there
  the case prints a message and skips this part;
- every check the scripts reported passed, at least 120 distinct checks ran (informational records such as
  `feature_test.complete` and `PluginProbe.sample_plugin_not_loaded` do not count), `feature_test.complete` was
  reported, so the run reached frame 600, and `PluginProbe.sample_plugin_not_loaded` was not, since the plugin is
  staged.

The scripts are written for that input and those frames. `PlayerController` jumps on gamepad A at frame 30 and is
back on the ground for its checks on frame 150 (the ground and a ray down to it) and frame 170 (a walk along +X over
frames 155 to 170). `ForceApplier` writes a gravity on frame 1, reads it back and restores it on frame 2 and checks
both reads on frame 3, so the round trip spans a fixed step. `AudioParams` checks that `IsPlaying` stays true while
its voice is paused. `QueryApi` moves `QueryUser` to the `Gameplay` layer and finds it there. `FieldZoo` reads its
authored `Link` and `Links` entity fields, which name `Sun`. `EventSender` and `EventReceiver`, on the `EventBus`
entity, send and receive one event through the sample's own `EventBus<T>`. The command file also gives `ConvexProp`
and `Terrain` their collision meshes (`models/wedge_collision.gltf`, `models/terrain_collision.gltf`) and
`TexCoordTest` its material (`materials/texcoord_test.cmat`).

Its only skip is `DOWNLOADED_ASSETS`. In a tree that builds scripting and the sample's `Game.dll`, a missing .NET
runtime or `Game.dll` fails it: a skip there would pass every leg that allows `[downloaded]` skips. The case has its
own 300 s timeout. `samples/feature_test/README.md` describes the sample, its scripts and its assets.

<a id="7-writing-a-test"></a>

## Writing a test

A minimal file for a header `conjure/core/<area>/<name>.h`, following `tests/core/foundation/test_result.cpp`:

```cpp
#include "conjure/testing/doctest.h"

#include "conjure/core/result.h"

using namespace conjure;
using namespace conjure::core;

namespace {
    result<int> divide(int numerator, int denominator) {
        if (denominator == 0) {
            return make_error(error_code::INVALID_ARGUMENT, "division by zero ({} / {})", numerator, denominator);
        }
        return numerator / denominator;
    }
}

TEST_SUITE("core/result") {

    TEST_CASE("result - divide returns the quotient") {
        const result<int> value = divide(10, 2);
        CONJURE_REQUIRE_OK(value);
        CHECK(value.value() == 5);
    }

    TEST_CASE("result - divide by zero is INVALID_ARGUMENT") {
        CONJURE_CHECK_ERROR(divide(1, 0), error_code::INVALID_ARGUMENT);
    }
}
```

A case with the two fixtures every module test should own (`log_capture`, `memory_guard`), plus an
allocation gate and an expected assert:

```cpp
#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/memory_guard.h"

#include "conjure/core/containers/slot_map.h"

using namespace conjure;
using namespace conjure::core;
using namespace conjure::testing;

TEST_SUITE("core/slot_map") {

    TEST_CASE("slot_map - lookup is allocation-free and erasing end asserts") {
        log_capture logs = {};      // its destructor fails the case if an ERROR or FATAL was logged
        memory_guard guard = {};    // its destructor fails the case if an allocation leaks

        slot_map<int> map = {};
        const slot_key key = map.insert(7);
        const int *found = nullptr;
        CONJURE_CHECK_NO_ALLOCATIONS(found = map.find(key));   // lookup is O(1) and allocation-free
        CHECK(found != nullptr);

        CHECK(map.erase(key));
        CHECK_FALSE(map.erase(key));                  // a stale key is rejected, not asserted
        CONJURE_CHECK_ASSERTS(map.erase(map.cend()));  // erasing end() asserts once and leaves the map unchanged
    }
}
```

File I/O goes through `temp_directory` (section 4); its `write_text` returns `result<void>`, so
`CONJURE_REQUIRE_OK(scratch.write_text("scene.json", "{}"))` wraps it.

Register the file in `tests/<module>/CMakeLists.txt` (`SOURCES`), build, and run `tools/check_style.py
--tests-mirror-headers`: a new public header without its `test_<name>.cpp` is a style finding.

> [!TIP]
> Copy patterns from the existing suites: `tests/core/foundation/test_result.cpp` (result macros),
> `tests/core/jobs/` (`CONJURE_JOBS_WORKER_SUBCASES` runs every behavioural case with 0 and 8 workers),
> `tests/core/containers/test_slot_map.cpp` (property tests against the standard container seeded with
> `0x5EED`), `tests/support/tests/` (self-tests of every helper, including a spawned child for exit code 77).

<a id="8-running-tests"></a>

## Running tests

```bash
python tools/build.py --test                                                     # everything, default preset
python tools/build.py --target conjure_core_foundation_tests --test -R core_foundation
ctest --preset windows-msvc-debug -R "core_foundation.result - value result"     # one case through CTest
ctest --preset windows-msvc-debug -L support                                     # by label
build/windows-msvc-debug/bin/conjure_core_foundation_tests -tc="result - *"      # doctest filter, full report
build/windows-msvc-debug/bin/conjure_core_jobs_tests -ts="core/job_system" -s    # one suite, successful asserts too
build/windows-msvc-debug/bin/conjure_core_jobs_tests --conjure-threads=0 --conjure-seed=0x1234
```

A `-tc` (or `--test-case`) filter that selects no case fails the run with exit code 3 and `no test cases matched
<filter>` on stderr, so a mistyped name is never a green run; a listing, a count or an empty shard still succeeds.

Reading failures: `***Failed` in ctest output names the exact case; rerun the executable with `-tc` for
doctest's report and the ring-buffer log of that case. `log_capture: unexpected ERROR logged by [...]`
means the case needs `allow_errors()` or has a real bug; `memory_guard: N allocation(s) still live` is a
leak; an unexpected `CONJURE_ASSERT` prints its source location and aborts the process.

<a id="9-header-style-export-and-documentation-checks"></a>

## Header, style, export and documentation checks

- **Header check.** `conjure_header_check(<target>)` compiles every header listed in the target's
  `CONJURE_PUBLIC_HEADERS` in its own translation unit with the project warning set; the aggregate target
  `conjure_header_check` is part of `ALL`, so a header that does not include what it uses breaks the default
  build. `tests/core/CMakeLists.txt` calls it for every core area.
- **ABI inputs.** `modules.abi_header_list_complete` (labels `modules`, `generated`) compares every file under
  `engine/include/`, less the folders of modules the tree does not build, with the inputs of the module ABI's header
  hash (`generated/abi_identity/headers.txt`), so a public header or macro table left out of the hash fails it
  ([Modules](../engine/modules.md)). Only this test reads the directory tree; the build still lists every input, so keep
  stray files out of `engine/include/`.
- **Style check.** `python tools/check_style.py --tests-mirror-headers` (CTest `style.check`, label `style`) scans
  `engine/`, `editor/`, `runtime/`, `tests/`, `samples/` and reports `path:line: rule: message` for: `tabs`,
  `line-length` (120), `crlf`, `trailing-whitespace`, `pragma-once`, `using-namespace` (headers), `windows-macro`
  (enumerators or constants named `ERROR`, `DELETE`, `IN`, `min`,...), `enum-class` (plain enums only for
  `*_flags`), `include-order` (own module, other Conjure, third-party, standard library, blank line between
  groups, quotes for Conjure headers), `third-party-include` (public headers), `doctest-include`,
  `third-party-include-in-test`, `test-case-name`, `forbidden-in-tests`, `thread-outside-jobs` (non-test code: no
  `std::thread` / `std::jthread` outside the two `core/jobs` folders, `std::async` and the raw OS thread calls
  nowhere), `lifecycle-spelling` (initialise, finalise and their forms in identifiers), `file-name` (snake_case),
  `kit-only` (no editor source under `engine/include/conjure/editor/`, `engine/src/editor/` or `editor/` reaches
  ImGui, by an include, an include chain or an ImGui name, unless `kit_only_exceptions` in
  `tools/style_exceptions.json` lists it with its reason) and `tests-mirror-headers`. The include rules and
  `kit-only` take no directive from comments, string literals or the text of a raw string literal. Exit code 0
  clean, 1 findings, 2 usage error. `style.check` and `style.check_tool` also carry the label `kit_conformance`.
- **Export check.** `python tools/check_exports.py [module ...]` (every module by default or with `--all`; name
  modules to check only those) reports public classes with out-of-line members, namespace-scope prototypes and
  `extern` variables that lack `CONJURE_API`; output `path:line: kind:
  message`, exit code 0 clean, 1 findings, 2 usage error. CTest runs it as `exports.check_annotations`, its
  `--self-test` as `exports.check_tool` and `--count-exports` over the built `conjure_shared` as
  `exports.count_shared_library` (labels `exports;style`); see [Modules module](../engine/modules.md) 7.2.
- **Renderer-off configure.** `build.renderer_off_configure` (`tests/cmake/`, labels `build;slow`, 300 s timeout)
  runs `tests/cmake/renderer_off_configure.cmake`, which configures the repository itself four times into the tree's
  own scratch folder, with this tree's generator and compilers and `FETCHCONTENT_FULLY_DISCONNECTED` on, so it never
  downloads. With the renderer, physics and audio off, the runtime only, the editor only and both must fail with
  the error that names exactly the options that were on, before `third_party/` declares any dependency
  ([Options and consistency rules](building-and-configuration.md#3-options-and-consistency-rules)); with the runtime
  and the editor off too (the options of the nightly `renderer-off-linux` job) the configure must get past the
  check. Its four configures take about 8 s on Windows, hence `slow`: the pull-request presets leave it out and the
  nightly runs include it. Unlike the other entries, it needs the compilers' environment at test time on a Ninja
  tree, as any configure does (on Windows a Visual Studio developer shell or vcvars; `tools/build.py --test` and CI
  set it up): without it every case fails with "the nested configure failed before the renderer-off check". A
  Visual Studio tree's generator finds its compilers itself.
- **Managed layout.** `conjure_managed_layout.beside_executables` (`managed/CMakeLists.txt`, label `managed`, with the
  managed build and the tests on) runs `managed/check_managed_layout.cmake`: the folder of `conjure_scripting_tests`
  plus `managed`, where an executable looks for the managed SDK by default, must be the SDK output of the
  configuration under test and must hold `Conjure.Managed.dll`. It fails a multi-config tree that writes the SDK
  to `bin/managed` instead of `bin/<Config>/managed`, and guards the Ninja trees CI uses
  ([Additional build targets](building-and-configuration.md#10-additional-build-targets)).
- **Scoped query span.** `managed.scoped_query_span_cannot_return` (labels `managed`, `bindings`, `dotnet`) builds
  `tests/bindings/ScopedSpan.cs` against the built SDK twice, from the checkout root so the checkout's SDK choice
  applies: the control, which reads a `scoped` column inside a query, must build, and the copy that returns the column
  must fail with CS8352 at the return. It guards that explicit pattern only; a plain span can still outlive its query.
- **Documentation checks.** `python -I tools/check_docs.py` (CTest `docs.check`, label `docs`) checks local links,
  anchors, wiki boundaries, alerts, markers, every public header's code span, and scoped handbook module pages;
  `tools/tests/test_check_docs.py`
  (CTest `docs.check_tool`) is the checker's self-test over a fake docs tree it generates in a temporary
  directory. `tools/tests/test_docs.py` (CTest `docs.driver_tool`) checks commands and all four draft templates.
  `tools/tests/test_docs_site.py` runs rendering/build tests with the documentation environment.
  `tools/tests/test_regenerate_docs.py` (CTest `docs.regeneration_tool`) tests content-preserving regeneration;
  `docs.generated_up_to_date` checks that templates and source-derived documentation agree.
  The [Writing Documentation](../contributing/writing-documentation.md#4-tooling) chapter explains these checks.
- **Generated outputs.** `python -I tools/generate_brand_icons.py --check` (CTest `brand.icons_up_to_date`, label
  `generated`) fails while the editor's committed icon differs from what the logo drawings produce;
  `tools/tests/test_generate_brand_icons.py` (CTest `brand.icons_tool`) is the generator's self-test. The [Logo and
  application icon](../project-reference/branding-and-application-icons.md#5-changing-a-drawing) chapter explains both; the notices entries are in the `generated` row
  of section 10. `python -I tools/generate_agent_skills.py --check` (CTest `agents.skills_up_to_date`, label
  `generated`) fails while the command reference generated for AI agents that drive the editor, its marked regions
  and its full command list, differs from what `docs/generated/editor_protocol.json` and the editor's `--help` text
  (`HELP_TEXT` in `engine/src/editor/core/editor_options.cpp`) give. It also holds the hand-written text around those
  regions to three rules: a backticked span that looks like a command of a known command group names a real command
  or event; every per-command flag of the schema appears backticked; and the flag rows of the reference's start table
  are exactly the editor's command-line flags, `--help` left out. `tools/tests/test_generate_agent_skills.py` (CTest
  `agents.skills_tool`, label `tools`) is the generator's self-test. After `--conjure-update-golden` rewrites the
  protocol dump, rerun `python tools/generate_agent_skills.py` and commit both together.

<a id="10-labels"></a>

## Labels

| Label | Applied to | Default presets |
|---|---|---|
| `unit`, `<module>` | every entry from `conjure_add_test_module()` (`core_math`, `support`,...) | run |
| extra `LABELS` | e.g. `support` on the self-tests | run |
| `style` | `style.check`, `style.check_tool`; also the `exports.*` entries (labels `exports;style`, section 9) | run |
| `kit_conformance` | the widget kit's conformance suite: the editor cases tagged `[kit_conformance]` or `[kit_visual]`, plus `style.check` and `style.check_tool` ([Editor and widget kit tests](#editor-and-widget-kit-tests)) | run, except the `kit_visual` cases among them |
| `kit_visual` | the widget kit's goldens, the editor cases tagged `[kit_visual]` (timeout 600 s; [Widget kit goldens](#widget-kit-goldens)) | excluded by every test preset; pull-request CI runs them on its Windows legs |
| `ui_visual` | the game UI's goldens, every case of `conjure_ui_visual_tests` (`unit;ui_visual`, timeout 600 s; [The game UI goldens](#the-game-ui-goldens)) | excluded by every test preset; pull-request CI runs them on its Windows legs, in the step that runs `kit_visual` |
| `build` | `editor.kit_labels` (the kit's labels checked against their tags in the build tree), `build.abi_identity_non_ascii_path` (the ABI identity script over a non-ASCII path), `build.managed_project_references` and `build.managed_transitive_project_references` (the source-tree check follows one and two `<ProjectReference>` links respectively), the configure probes `build.missing_engine_module_fails_configure`, `build.missing_core_area_fails_configure`, `build.missing_test_module_fails_configure`, `build.missing_core_test_area_fails_configure`, `build.missing_benchmarks_fail_configure`, `build.missing_integration_fails_configure` (a listed directory without its CMakeLists.txt stops the configure) `build.development_links_without_incremental` (Development links with /INCREMENTAL:NO), `build.msvc_flag_rules` (the MSVC flag rules for cl/clang-cl defaults, hand-set flags and poisoned caches, and the repair command's preset and options) and `build.msvc_flags_without_environment_fail_configure` (a cache with empty MSVC flags stops the configure with the repair command); `build.renderer_off_configure` (labels `build;slow`, so only the nightly presets run it: a renderer-off configure that asks for the runtime or the editor stops, section 9); the forty notices probes of `cmake/ConjureNotices.cmake`: 38 configure probes (`notices.configure_*`, `notices.*_fails_configure` and `notices.*_fail_configure`) and the two build probes `notices.ship_places_and_restores_the_file` and `notices.ship_component_fragment_follows_its_registration`; `runtime.msvc_runtime_folder_rules` (labels `runtime;build`: which Visual C++ redistributable folder a Distribution build ships, probed over fake folders on every platform) | run |
| `tools` | `build.driver_tool`, `build.prune_tool`, `test_assets.downloader_tool`, `native_api.generator_tool`, `agents.skills_tool`, `runtime.check_distribution_symbols_tool` and `runtime.check_distribution_paths_tool` (both labelled `runtime;tools`): the tool self-tests; `build.driver_tool` and `build.prune_tool` are not under `build` | run |
| `third_party` | the libjxl pin probes `third_party.jxl_*` (also labelled `build`), listed in [JPEG XL](../project-reference/third-party-dependencies/jpeg-xl.md#5-checks) | run |
| `managed` | `conjure_managed_sources_match.<name>` and `conjure_managed_source_tree_clean.<name>`, registered per managed project by `cmake/ConjureManaged.cmake`; `conjure_managed_layout.beside_executables` (the SDK beside the executables, section 9), registered by `managed/CMakeLists.txt` | run |
| `docs` | `docs.check`, `docs.check_tool`, `docs.driver_tool`, `docs.regeneration_tool`, `docs.generated_up_to_date` | run |
| `generated` | `conjure_scripting_api_generated_up_to_date`, `brand.icons_up_to_date`, `brand.icons_tool`, `agents.skills_up_to_date` (section 9), `notices.up_to_date` (`python -I tools/third_party_notices.py --check --manifest <build>/notices/third_party_notices.json`: fails while `THIRD_PARTY_NOTICES.md` differs from the licence files the tree fetched), `notices.tool` (the tool's self-test); both need a Python interpreter | run |
| `integration`, `engine`, `bindings`, `editor`, `runtime`, `benchmarks` | the suites (`benchmarks` is the harness self-test, not the scenarios) | run |
| `dotnet` | cases that start the real CLR (`tests/scripting`, `tests/bindings`, the `[scripting]` integration scenarios, the scripting benchmarks) and the `[dotnet][slow]` cases of `tests/editor`, `tests/engine` and `tests/integration`, which build C# with the real dotnet | run; *Not Run* without the SDK; the `[dotnet][slow]` cases also carry `slow`, so only the nightly presets run them |
| `benchmark` | one entry per scenario of `conjure_benchmarks` (`benchmark.<module>.<scenario>`, plus the module label) | excluded; nightly `benchmarks-ci-class` |
| `golden`, `downloaded`, `slow`, `process` | GPU golden images (`conjure_golden_tests`, registered only with `CONJURE_TEST_GOLDEN_IMAGES` on, [GPU golden images](#gpu-golden-images)), downloaded fixtures (`conjure_downloaded_tests`, [Downloaded-asset tests](#downloaded-asset-tests)), > 1 s cases, tests that spawn an executable (`tests/runtime`, `test_editor_process`, and `editor.piped_command_list`, which writes a list of 4,000 requests to the built editor over real pipes before it reads an answer) | excluded; `nightly-test` excludes only `benchmark`, `kit_visual` and `ui_visual`; CI runs `downloaded|process` in a second step |

Doctest's discovery gives every case of an executable the same labels. `tests/editor`, `tests/engine`,
`tests/integration` and `tests/downloaded` therefore each write a file of label rules that CTest reads after discovery
(`conjure_<module>_tests_tag_labels.cmake`, a `TEST_INCLUDE_FILES` entry), which gives a case whose name carries
`[slow]` the label `slow` as well. A `[slow]` integration case, such as `integration.stress_sample`, carries
`unit;integration;slow`: the default presets leave it out and the nightly presets run it. A `[dotnet][slow]` case
builds C# with the real dotnet and carries `dotnet` too: in `tests/integration` it gets `unit;integration;dotnet;slow`
and a 660 s timeout, its doctest timeout of 600 s and a minute more, so a hung build fails the case by name before
CTest kills the process (`tests/engine` and `tests/editor` do the same with timeouts of their own). A `[slow]`
downloaded case carries `unit;downloaded;slow` ([Downloaded-asset tests](#downloaded-asset-tests)). The editor's file
handles more tags ([Conformance](#conformance)).

Filter with `ctest -L <label>` or `python tools/build.py --test -L <label>`; `-R` filters by entry name.

> [!NOTE]
> The cases that need hardware carry no extra label: they are ordinary `unit;<module>` entries that
> exit 77 when their precondition (section 6) does not hold, so a default run reports them as *Not Run* rather
> than skipping them silently.

## Editor and widget kit tests

`tests/editor/CMakeLists.txt` builds one executable, `conjure_editor_tests` (labels `unit;editor`, timeout 300 s).
Its folders follow the editor's include tree, so `check_style.py --tests-mirror-headers` finds each header's file in
the header's own sub-directory:

| Folder | Holds | Built when |
|---|---|---|
| `tests/editor/` | one `test_<header>.cpp` per public header of `conjure/editor/`, the topic files (command catalogue fixtures, `editor.batch`, the per-area command files, protocol robustness, the loopback session, the headless runner, the Grid Sweeper command file) and `editor_test_support.{h,cpp}` | `conjure::editor_core` exists |
| `tests/editor/protocol/` | the headers of `conjure/editor/protocol/` | always, with the folder above |
| `tests/editor/ui/`, `tests/editor/ui/panels/` | the headers of `conjure/editor/ui/` and its panels, and the UI test support (`draw_test_support`, `font_test_support`, `module_test_support`, `panel_test_support`, `picture_test_support`) | `conjure::editor_ui` exists |
| `tests/editor/kit/` | one `test_<header>.cpp` per public header of `conjure/editor/kit/`, plus `test_shaded_line.cpp` and `test_typography.cpp` for two of the kit's private headers | `conjure::editor_kit` exists |
| `tests/editor/kit/support/` | `kit_test_support.{h,cpp}`: a headless kit frame, the probe of the kit's stock-item counter, draw probes | as above |
| `tests/editor/kit/text/` | the typography's private `text/` headers: the font loader, the OpenType reader, the GSUB reader, the code ligatures over a hand-built font and over the bundled Fira Code, the ligature atlas and the shaped-run cache | as above |
| `tests/editor/kit/golden/` | the kit goldens and their Grid Sweeper fixture ([Widget kit goldens](#widget-kit-goldens)) | the kit and the UI exist |
| `tests/editor/data/` | `commands/` (command files), `protocol_corpus/`, `kit_layout/` (the [structural references](#structural-references), `layout_<theme>.json`) and `kit_golden/` (the golden references) | data, never built |

The UI and kit cases run headless over the null backends. They draw into an ImGui frame without a renderer backend
(`conjure/editor/ui/imgui_frame_scope.h`), click widgets by id (`ImGui::ActivateItemByID`, through
`panel_test_support`'s `activate` or the kit's frame record), press keys and type through `ImGuiIO`, and move the
pointer with `imgui_frame_scope::set_mouse`. The painter's coverage cases rasterise its draw lists with `soft_raster`,
so the executable links `conjure::test_support_engine` when the kit is built. The text cases read the fonts the
build installed next to the executable (`bin/fonts/`), as the editor finds them, so a file the font loader or the
code ligatures would refuse fails a test.

### Conformance

The widget kit's conformance suite carries the label `kit_conformance`, so `ctest -L kit_conformance` runs it alone.
It holds:

- the cases whose name carries `[kit_conformance]`: per widget family and per panel, no canary ink and no stock ImGui
  item, idle and while editing, every per-theme sweep running all 15 built-in themes
  (`kit_test::builtin_theme_names()`); the stock colour table; the reverse pass, in which every PRIMITIVE colour of
  that table shows somewhere the editor draws; and the structural comparison of the Grid Sweeper default layout with
  `tests/editor/data/kit_layout/layout_<theme>.json` in the six golden themes
  ([Structural references](#structural-references));
- the `[kit_visual]` goldens (below);
- `style.check` and `style.check_tool`, which hold the editor's sources to the `kit-only` include rule.

Doctest's discovery registers every case of an executable with the same labels, so `tests/editor/CMakeLists.txt`
writes a file of label rules that CTest reads after discovery (`conjure_editor_tests_tag_labels.cmake`, a
`TEST_INCLUDE_FILES` entry). It gives every case whose name carries `[kit_conformance]`, `[kit_visual]`, `[process]`,
`[slow]` or `[dotnet][slow]` its labels.

`editor.kit_labels` (label `build`, registered when the kit, the UI and the renderer are built) holds those labels to
their tags. It runs `tests/editor/check_kit_labels.cmake`, which lists what each selection finds in the build tree:
`-L golden` must find no editor case, `-L kit_visual` exactly the `[kit_visual]` cases, `-L kit_conformance`
exactly the tagged cases and the two style entries, and the filters of the `base-test` and `nightly-test` presets
must leave every `[kit_visual]` case out.

### Structural references

`tests/editor/ui/test_default_layout.cpp` compares the Grid Sweeper default layout (Cell (19) selected, play paused,
four pins) with the reviewed and approved editor by structure rather than by pixels. It draws the layout at 100 % in
the editor's 1600 x 867 client area in each of the six golden themes, the original built-ins the
[goldens](#widget-kit-goldens) draw, and matches every entry of `tests/editor/data/kit_layout/layout_<theme>.json`
(format version 2) with an item of the kit's frame record through the entry's selector. Every edge or size the entry
gives must lie within the file's tolerance, 1 px, and the colour tokens (`fill`, `line`, `text`) and type role
(`role`) it gives must match by name; text is not compared. An entry whose selector finds nothing fails. The case is
tagged `[kit_conformance]`, not `[kit_visual]`, so the default test presets run it.

The values are captured from the editor, not measured by hand. Run with `--conjure-update-golden`, the case captures
instead of comparing: from the item each entry's selector finds, it rewrites only the rectangle and token keys the
entry already has, keeps every name, selector and note, adds no key, and writes the file as 4-space JSON, logging
one warning that names it. When an entry's selector finds nothing, that theme's file is not written and the case
fails; such an entry, like a new one, is edited by hand. [Regenerating the references](#regenerating-the-references)
says which build to capture from.

## Widget kit goldens

The widget kit's goldens are CPU renders of editor frames compared with committed reference images. They need no GPU:
`soft_raster` rasterises ImGui's draw data in an integer pipeline, so the same draw data gives the same bytes on every
compiler, optimisation level and platform. They are not the [GPU golden images](#gpu-golden-images), and
their labels, `kit_visual` and `kit_conformance`, hold no `golden`, so the nightly GPU jobs' `ctest -L golden` (a
regular expression) never selects them.

`tests/editor/kit/golden/test_kit_golden.cpp` draws, headless, with the bundled fonts, in the six golden themes at
100 % and 150 % UI scale. The golden themes are the six original built-ins, `kit_test::GOLDEN_THEMES`: Midnight,
Autumn, Deep Ocean, Aurora, Synthwave, and High contrast. The nine built-in themes added after them have no goldens
and no structural references, but every per-theme [conformance](#conformance) sweep runs all 15. The goldens are:

- every section of the Widget gallery, each cropped to its content;
- the gallery's "Enum, a name disabled" field with its list open (8x greyed), the field and the list cropped together
  with an 8 px margin at 100 % (`OPEN_LIST_MARGIN`, times the scale), since a section golden never shows a popup open;
- the default layout over the Grid Sweeper fixture of the structural comparison (`grid_sweeper_layout.{h,cpp}`), at
  the editor's client area times the scale;
- everyday Latin names, stored-apart accents, signs and shapes in the twelve type roles, in Midnight only, since the
  glyphs do not depend on the colours.

`tests/editor/ui/test_editor_workspace.cpp` compares dialogs (unsaved changes, the undo limits, a drop's progress) and
the Assets panel in the same way, in Midnight only.

### References

A reference is `tests/editor/data/kit_golden/<name>/<variant>.jxl`. `<name>` is `layout`, `gallery/<section>`,
`gallery_open/choices` (the open list), `latin/roles`, `dialogs/<dialog>` or `panels/<view>`, and `<variant>` is
`<theme>_<percent>`, for example
`gallery/buttons/autumn_150.jxl` or `layout/deep_ocean_150.jxl`. The files are lossless JPEG XL tagged sRGB, the
repository's image format, committed directly in an ordinary folder: the repository tracks no file in Git LFS. The
renderer's codec (`conjure/renderer/jpeg_xl.h`) reads and writes them. The cases that compare references therefore
compile with the renderer module only; the harness and the Grid Sweeper fixture, which `ui/test_default_layout.cpp`
shares, build without it.

The kit's `kit_test::KIT_LIMITS` names the shared `UI_GOLDEN_LIMITS` in `conjure/testing/ui_golden.h`.
`compare_ui_images` counts a pixel once if any channel, including alpha, is over the tolerance.
It counts diagonal neighbours in a cluster.

| Limit | Value |
|---|---|
| A pixel mismatches when a channel differs by more than | 3 |
| Mismatched pixels allowed | 64 |
| Largest 8-connected cluster of mismatched pixels | 8 |
| Mean absolute error over the colour channels, at most | 0.25 |

A CPU rasteriser has no rasteriser noise to absorb, so these limits are far stricter than the GPU goldens' (whose
defaults let four missing 16 px icons pass). Only scattered pixels may differ: ImGui's approximate reciprocal square
root in its anti-aliased edges and libm differ between processors. A missing icon or border fails, and so does a
change of a whole fill within the channel tolerance.

What differs between runs or builds by design is masked before the comparison with a fixed two-grey hatch
(`kit_test::mask_area`), which the reference holds as well: each console line's local time; the status bar from its
first trailing segment, the build's configuration, backend and GPU, to its right end, which takes in the frame rate;
and the CPU time line of the Scene view's stats card, only when the card is drawn (Info, which shows it, is off by
default).

### Running and reading failures

```bash
ctest --test-dir build/<preset> -L kit_visual --output-on-failure
build/<preset>/bin/conjure_editor_tests -tc="*[kit_visual]*"
```

Every test preset leaves `kit_visual` out by name; pull-request CI runs it on the Windows legs in a step it shares
with the [game UI goldens](#the-game-ui-goldens) ([Continuous Integration](continuous-integration.md#3-steps-of-every-job)).
The cases have a 600 s timeout.

A failing comparison writes two PNG files under
`build/<preset>/test_output/conjure_editor_tests/kit_golden/<name>/<variant>/`: `actual.png`, the render, and
`diff.png`, the difference magnified eight times. They stay PNG so that any image viewer opens them. A missing or
unreadable reference fails and writes `actual.png` alone. Every comparison first removes the failure images an
earlier run left in its folder, and a passing comparison writes none.

### Reviewing the layout

Every run of the default layout's golden, passing or failing and in update mode too, leaves two PNG files for each
theme and scale under `build/<preset>/test_output/conjure_editor_tests/kit_golden/layout/<variant>/`, both from the
same capture:

| File | Content |
|---|---|
| `render.png` | the render with the areas above masked, as it was compared with its reference |
| `review.png` | the same render unmasked: the editor exactly as it draws, the image a person reviews |

The references are the reviewed and approved editor's own renders, so a change to how the editor looks is judged on
`review.png`, and the pull request's rewritten references show it. The comparison removes only its failure images,
so both files stay until the next run.

### Regenerating the references

```bash
build/<preset>/bin/conjure_editor_tests -tc="*[kit_visual]*" --conjure-update-golden
build/<preset>/bin/conjure_editor_tests -tc="*structural references*" --conjure-update-golden
```

The first command rewrites the goldens; the second captures the [structural references](#structural-references) from
the same build. In update mode a golden is rewritten whenever its pixels differ at all from the render, even where the
limits would pass, so an intended change shows in the pull request's images; a golden equal to the render is left
untouched, and the check passes once the write succeeds. Goldens are encoded at `kit_test::REFERENCE_EFFORT`, 7,
libjxl's default effort, on the test's job system; the bytes are the same with or without worker threads, and a
lossless file holds the same pixels at every effort. There is no other step.

> [!IMPORTANT]
> Regenerate the goldens and the structural references only from a build whose `review.png` renders were reviewed and
> approved, never to make a failing check pass. Update mode accepts any change, so review every rewritten reference
> before committing it: the images in the pull request are the only guard against an unintended one.

## Game UI tests

The game UI module's own unit tests are `conjure_ui_tests` ([UI module](../engine/ui.md#testing)). Five more groups
test the game UI the way a game uses it:

| Test | Executable | Labels | What it covers |
|---|---|---|---|
| `tests/ui/visual/test_ui_visual.cpp` | `conjure_ui_visual_tests` | `unit;ui_visual` | the CPU goldens of each element kind at three surfaces ([The game UI goldens](#the-game-ui-goldens)) |
| `tests/integration/test_ui_acceptance.cpp` | `conjure_integration_tests` | `unit;integration`; the `[dotnet][slow]` case `unit;integration;dotnet;slow` | the module's acceptance criteria on the HUD fixture ([The acceptance cases](#the-acceptance-cases)) |
| the HUD cases of `tests/engine/test_export.cpp` | `conjure_engine_tests` | `unit;engine`; the `[dotnet][slow]` case `unit;engine;dotnet;slow` | the HUD fixture exported and its picture drawn from the pack ([The export test](#the-export-test)) |
| `tests/editor/test_ui_parity.cpp` | `conjure_editor_tests` | `unit;editor` | the editor and the runtime draw the same UI ([Parity between the editor and the runtime](#parity-between-the-editor-and-the-runtime)) |
| `conjure_runtime - the exported game UI fixture boots headless and loads FreeType for its HUD` in `tests/runtime/test_runtime_boot.cpp` | `conjure_runtime_tests` | `unit;runtime;process` | the exported HUD fixture runs 60 headless frames in its own `conjure_runtime`, which loads `conjure_freetype` from the exported folder and logs no error, no UI diagnostic and no tofu |

The test presets run everything else here and leave out three things: the goldens (`ui_visual`), the runtime case
(`process`) and the `[dotnet][slow]` cases (`slow`). Pull-request CI runs the runtime case and, on its Windows legs,
the goldens in steps of their own, and the nightly runs run the `[dotnet][slow]` cases.

### The HUD fixture

`tests/assets/projects/ui_hud/` is a small game UI project shaped like an arcade game's HUD. `tests/assets/README.md`
describes every file and how to change it; in short:

- `ui_hud.cnjr` turns scripting on (`managed/Game.dll`), names the registry `assets://ui/hud.uiregistry.json` as
  `ui.registry` and the engine's Inter (`engine://fonts/inter/inter.font.json`) as `ui.default_font`.
- `assets/ui/hud.ui.json` is the screen. Its contract `ScoreHud` has the properties `Score`, `MaxScore` and `Paused`
  and the event `PauseRequested`. It draws an opaque root panel, a translucent backdrop, an icon image, the label
  `ScoreLabel` with no font of its own showing `Score {0, number}`, a bar whose end is `Score` as a `ratio` of
  `MaxScore`, a label that `select`s `Paused` or `Playing`, and a button whose click `emit`s `PauseRequested`.
- `assets/ui/hud.uiregistry.json` creates the screen twice at startup, as `Hud` and `SecondHud`.
- The startup scene holds one entity and no camera, `ScoreProbe`, with the script `Game.ScoreProbe`.
- `assets/scripts/ScoreProbe.cs` holds the hand-written `ScoreHud` facade and the script, which writes `Score = 120` and shows
  the HUD in `OnCreate`, and writes `Paused` when `PauseRequested` is raised. The root `Game.csproj` is a byte copy of
  the game template.

The document's contract hash, `0x4D3EF2EDB0EBCF21`, is written in two places: `ScoreHud.ContractHash` in
`ScoreProbe.cs` and `ACCEPTANCE_CONTRACT_HASH` in the acceptance file. A change to the contract changes the hash, so
update both together; the acceptance case 03 fails while they differ.

### The game UI goldens

`tests/ui/CMakeLists.txt` registers `conjure_ui_visual_tests` as a test module of its own, `ui_visual`, so its cases
are named `ui_visual.<case>`, carry `unit;ui_visual` and have a 600 s timeout. The executable is built only where
`conjure_test_support_soft_raster`, the renderer and `conjure_freetype` all exist: the labels draw the engine font
through the build's `conjure_freetype`, found by its absolute path, and the references are read and written with the
renderer's JPEG XL codec (`conjure/renderer/jpeg_xl.h`). The engine font is read from the engine content beside the
executable (`bin/engine`).

Each element kind, panel, image, label and button, has a screen in `tests/ui/data/ui_golden/<kind>.ui.json`. Its case
cooks the screen through the real importer and shows it in a `ui_runtime` on each of three surfaces: 1280 x 720,
1920 x 1080 and 3440 x 1440, below, at and above the 1920 x 1080 reference size, the last one wider. The case steps
frames until a frame paints nothing new, at most eight, since the glyph pool's per-frame rasterise budget spreads a
cold screen over several frames. It then draws the draw data with `soft_raster` over an opaque backdrop, with the
pool's pages as single-channel coverage textures (`raster_texture_format::R8`), and compares the picture with the
lossless JPEG XL file `tests/ui/data/ui_golden/<kind>_<width>x<height>.jxl`. Before the comparison each picture must
have drawn commands with no unknown texture, no out-of-range triangle, no refused command and no tofu from a full
pool; the label and button pictures must have drawn text, and the image pictures an image.

The game UI shares the [widget kit's limits](#references) and JPEG XL reference reader and writer.
Both measure mean absolute error across RGB alone, so an unchanged alpha channel cannot hide a slight
change across a large fill. One case checks the limits themselves at each bound and one past it, and another that
`tests/ui/data/ui_golden/` holds exactly the four screens and their twelve references.

```bash
ctest --test-dir build/<preset> -L ui_visual --output-on-failure
build/<preset>/bin/conjure_ui_visual_tests --conjure-update-golden
```

Every test preset leaves `ui_visual` out by name, and pull-request CI runs it on the Windows legs in the step that
runs the widget kit's goldens ([Continuous Integration](continuous-integration.md#3-steps-of-every-job)), since the
references were made with MSVC. Like `kit_visual`, the label holds no `golden`, so the nightly GPU jobs'
`ctest -L golden` never selects these cases. A failing comparison writes `actual.png` and, when the sizes agree,
`diff.png` under
`build/<preset>/test_output/conjure_ui_visual_tests/ui_golden/<kind>_<width>x<height>/`; a missing or unreadable
reference fails and writes `actual.png` alone. Each comparison first removes the failure images an earlier run left.

With `--conjure-update-golden` a reference is written from the render whenever it is missing, unreadable or differs
from the render in any pixel, even where the limits would pass. The same rule as the kit's goldens applies: view each
rewritten reference at full size before committing it, and never rewrite one to make a failing check pass.

### The acceptance cases

`tests/integration/test_ui_acceptance.cpp` checks the game UI's acceptance criteria on a copy of the HUD fixture,
booted in a `headless_engine` with the renderer on the null device and, where the build has scripting, the null
script host. Each case is named after the criterion it checks:

| Case | What it checks |
|---|---|
| `01` | every capability the fixture's document asks for is in the UI interpreter's capability table and no gameplay operation is, under any kind; both registered instances, built from the one document, paint the same picture; a click on the pause button queues one `PauseRequested` and changes neither the world, its entity count, the instance's values nor the picture |
| `03` | the typed handle and the dynamic handle read each other's writes before they are published, and the contract hash matches the one `ScoreProbe.cs` pins |
| `04` | the two instances keep their own values, pictures and subscriptions |
| `08` | three writes staged between two frames publish as one group in the next frame, and one reaction pass evaluates each binding they touch once |
| `19` | a click whose handler writes a property shows the new value in the draw data of the same frame, matched vertex for vertex against the second instance holding that value; the handler is the null script host's hook |
| `19 a C# handler's write ... [dotnet][slow]` | builds the fixture copy's root `Game.csproj` with dotnet in the source root against the tree's managed SDK, writes `managed/Game.dll` in the copy, and boots with scripting bindings to check the frame of the click |

The file reads the interpreter's capability table, a private header of the module, so `conjure_integration_tests`
adds `engine/src` to its include directories. Both `19` cases are compiled only where the build has scripting. The
`[dotnet][slow]` one also needs the managed SDK, so no tree registers a case that could only skip, and it starts with
`CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME)`.

### The export test

Two cases of `tests/engine/test_export.cpp` export the HUD fixture. The fixture's label has no font of its own, so the
export cooks the default family that `ui.default_font` names into the pack, and the game needs `conjure_freetype`.
Both cases export with a stand-in distribution folder that holds the build's own licence notices, so the exported
`THIRD_PARTY_NOTICES.txt` is the one a game ships. The first case then checks the exported folder:

- the pack holds the HUD document and the engine font's cooked family with its font programs, and no `.ttf` file or
  font-file asset;
- the folder has no `engine/` folder and no `.ttf` file;
- `conjure_freetype` lies in the folder, and the notices name "The FreeType Project";
- the export report's first note names the label (`node 'ScoreLabel'`), the engine font's document
  (`engine://fonts/inter/inter.font.json`) and `ui_hud.cnjr ui.default_font`.

Where the renderer is built, each case boots the exported folder in process at 960 x 540 with the renderer on the
null device. A cooked game reads its assets from its pack alone, so the label's text can come only from the pack's
font programs. The case shows the registered HUD, steps until a frame paints nothing new, draws the GAME context's
draw data with `soft_raster` and the glyph pool's pages, and compares the picture of "Score 120" with
`tests/engine/data/ui_export/score_120.jxl` through `golden_image::compare`. The cases set
`golden_options::requireUiLimits`. Alongside the harness's RGBA mean, the comparison checks the
[game UI limits](#the-game-ui-goldens), including the largest cluster and the RGB mean, and limits the
mean absolute error in alpha alone to 0.25. It makes all these checks before deciding whether to write
failure pictures or update the reference.

| Case | Where `Score` becomes 120 |
|---|---|
| `export_pipeline - the HUD fixture exports a game that draws Score 120 from its pack` | the case's copy of the document gives `Score` the default 120, so no script runs |
| `export_pipeline - the HUD fixture's script writes Score = 120 and the exported game draws it [dotnet][slow]` | the export builds the fixture's scripts with the real dotnet, and `ScoreProbe` writes `Score = 120` in `OnCreate` when the exported game boots on the real CLR from its own `managed/` folder |

A difference as small as nine mismatched pixels touching in a line fails the cluster check. A failure
writes `actual.png` under `build/<preset>/test_output/conjure_engine_tests/golden/ui_export/score_120/`
and, with a readable reference of the same size, `diff.png` too. With `--conjure-update-golden` the
harness replaces a missing, unreadable, or failing reference. It keeps a passing reference even if
some pixels differ. Inspect each replacement at full size.

```bash
build/<preset>/bin/conjure_engine_tests -tc="*HUD fixture exports*" --conjure-update-golden
```

Update mode rewrites the reference only when it is missing, unreadable or fails the comparison, as for the
[GPU golden images](#updating-the-golden-references).

### Parity between the editor and the runtime

`tests/editor/test_ui_parity.cpp` holds the parity rows of the game UI. Row 1 runs on hand-built lists on the null
device: every target a game's UI draws into (the runtime's swapchain and its off-screen stand-in, the editor's Game
panel, a `view.screenshot`) is display-referred, and UI draws after the blit. Rows 2, 3 and 5 run on copies of the HUD
fixture:

| Case | Row | What it checks |
|---|---|---|
| `ui_parity - editor and runtime configurations paint identical draw data` | 2 | one project state, painted by an application with a runtime configuration and by one with an editor configuration (the game UI started as Play starts it, on a Game panel surface of the window's size), gives byte-identical draw data |
| `ui_parity - editor cache and exported pack hold identical UI payloads` | 3 | the editor's export packs the HUD document, its registry and the default font family each with the payload hash the editor's cache holds for that asset |
| `ui_parity - three paths rasterise identical pixels: the runtime's off-screen target and the editor's game view [gpu]` | 5 | on WARP, the HUD at 1280 x 720 drawn by a headless runtime into its `RGBA8_UNORM` off-screen target and by a headless editor in Play through `view.screenshot`'s game camera reads back byte for byte the same; a headless editor draws no panels, so the screenshot's game view stands in for the Game panel's picture |

Row 5 needs `precondition::SOFTWARE_GPU_ADAPTER` and reports *Not Run* where WARP does not exist, as the
`[gpu]` screenshot case of `test_scene_view` does; the other rows run on the null device in every editor build with
the renderer.

## GPU golden images

`tests/golden/` builds `conjure_golden_tests`. It renders eleven engine scenes, one Dear ImGui frame, one editor
screenshot, and one selected cube with its outline on a software adapter and compares each picture with a committed
reference image. It also draws two hand-built game UI draw lists through the renderer and compares that picture with
the one `soft_raster` draws from the same lists in the same case, so that case has no committed reference.

The executable is built in every test build that has the renderer and the engine support library, so a change that
breaks it fails the build. `CONJURE_TEST_GOLDEN_IMAGES` (default `OFF`, `cmake/ConjureTesting.cmake`) only decides
whether its cases are registered with CTest, under the label `golden` with a 600 s timeout. With the option off no
golden case is registered, so no other run selects or skips one. Only the two nightly golden jobs turn it on
([Continuous Integration](continuous-integration.md#6-the-nightly-workflow)).

Each platform renders on one backend. `golden_image::platform_backend_name()` makes the choice, and the case names
carry it, for example `golden - pbr_spheres matches its d3d12 reference`:

| Platform | Backend | Software adapter | References |
|---|---|---|---|
| Windows | D3D12 | WARP | `tests/golden/reference/<name>/d3d12.jxl` |
| every other platform | Vulkan | the CPU driver the Vulkan loader picks: Mesa's lavapipe on the CI runner | `tests/golden/reference/<name>/vulkan.jxl` |

The executable installs its own `SOFTWARE_GPU_ADAPTER` probe on that backend
([Preconditions and skipping](#6-preconditions-and-skipping)).

### The staged project

The scenes belong to `tests/golden/project`, a small project with scripting off. Only its ten scene files and the
`.meta` file of every asset are committed. Each case copies the project into a temporary folder, and
`golden_test::stage_project` writes every asset payload beside its `.meta` file: a sphere, a cube, a 40 x 40 m plane
and a quad as glTF files, 22 materials, a 32 x 32 sprite texture, and a 128 x 64 Radiance sky. The sky uses the
shared RGBE writer in `conjure/testing/rgbe.h`, with `rgbe_runs::LITERALS_ONLY` to keep the same bytes for every
run. Staging fails the case when a generated payload has no `.meta` file or a `.meta` file has no payload.

The committed `.meta` files fix every uuid. A scene file names its meshes, materials, texture and environment by uuid,
and a case loads its scene by the scene's own uuid. The scene manager then loads every asset the scene names before
the first frame, so a picture never depends on how fast a job worker finishes a load.

### The cases

| Case | What it checks |
|---|---|
| `golden_project` | the staged project on the null device, without a software adapter: all 38 committed `.meta` files get their payloads, and each asset and mesh sub-asset imports under the uuid its `.meta` file fixes, with no import failure logged |
| `pbr_spheres`, `ibl_only`, `shadows_directional_cascades`, `shadows_spot_point_soft`, `ssao_only`, `hdr_bloom_tonemap_aces`, `tonemap_reinhard`, `tonemap_agx`, `sprites_2d_ortho`, `debug_draw` | the scene rendered by `golden_image::render_offscreen` into a 640 x 360 off-screen target after three frames at 1/60 s; `ssao_only` shows the ambient-occlusion debug view, and `debug_draw` adds a system that draws a line, a box, a sphere and a line of text every frame |
| `framed_hud` | the scene of `hdr_bloom_tonemap_aces` in a project whose `window.aspect_ratio` is `"1:1"`, with a HUD of plain shapes: both fill the middle 360 x 360 of the target, black bars beside them |
| `imgui_frame` | one fixed Dear ImGui window (text, a button, a ticked checkbox, a slider, a progress bar and a plot) drawn by the renderer's `imgui_renderer` into a 640 x 360 sRGB texture; it also checks the draw statistics and that no warning was logged |
| `ai_screenshot` | an in-process headless editor with `--offscreen` and the engine arguments `--software-adapter --gpu-validation off` opens `pbr_spheres` and answers `view.screenshot` at 640 x 360; it also checks that the editor runs on the software device, not the null fallback, that every asset of the scene reached the GPU before the shot, and the renderer's counts of the frame the shot drew |
| `selection outlines` | the outline of selected objects, drawn by a renderer the case creates: one selected cube at 640 x 384 against the reference `selection_single`, and single edges measured against the same frame without a selection, because a missing piece of a line is small enough to pass a whole-picture comparison. The measured frame holds touching objects, the children of one parent, an object partly behind another, a cutout material, and a sprite |
| `ui_draw_list` | two hand-built game UI draw lists drawn by the renderer's `ui_pass` after the blit of one view into a 384 x 224 `RGBA8_UNORM` target: solid and translucent fills, a clipped command beside an unclipped one, a slanted triangle, a 32 x 32 sRGB image drawn 1:1, and SDF text at five scales from a glyph page the case bakes from the hand-built test font's outlines, uploaded and then rewritten in place. There is no stored reference: `soft_raster` draws the same lists over the same background in the case, and the two pictures are compared at the default limits; on each text quad, where the CPU's coverage is 0 or 1, no channel may differ by more than 1 of 255. It also checks that both lists drew with no command refused, that `ui_pass` is the frame's last pass, that the clipped command is cut at its clip while the one after it draws in full, and that no warning was logged |

Before its image comparison, each scene case checks the renderer's counts of the frame that was read back, recorded by
a main-thread system at the end of every frame: three frames ran, one view was drawn, the extracted meshes, lights and
sprites and the environment match the scene, no mesh renderer lacked its GPU mesh, and every mesh, material, sprite
texture and environment the scene names was uploaded. A scene drawn with fallback assets therefore fails on its
counts, not on its picture.

`tests/golden/test_golden_editor.cpp` holds the two editor cases. `imgui_frame` is compiled only in a build with the
editor and Dear ImGui, where the renderer compiles `imgui_renderer`; `ai_screenshot` only where the editor core is
built. In Distribution, or without the editor, the file compiles to nothing. `tests/golden/test_golden_selection.cpp`
holds the selection outline and `tests/golden/test_golden_ui.cpp` holds `ui_draw_list`. Neither needs the editor.

The comparison uses the `golden_options` defaults: a pixel mismatches when a channel differs by more than 3 of 255,
up to 0.5 % of the pixels may mismatch, and the mean absolute error may be at most 1.0. The two shadow scenes and
`ssao_only` allow a channel difference of 8 and 2 % mismatching pixels.

### Running the golden images

Configure a private tree with the option, build the executable and run the label:

```bash
python tools/build.py --preset windows-msvc-dev --build-dir build/golden --target conjure_golden_tests \
    --test -L golden -- -DCONJURE_TEST_GOLDEN_IMAGES=ON
build/golden/bin/conjure_golden_tests -tc="*pbr_spheres*"
```

On Linux use `--preset linux-gcc-dev`, and set `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json` so that the
Vulkan loader takes lavapipe alone, as the nightly job does.

A tree configured without the option still builds the executable. Run directly there, an image case skips where its
software adapter is missing and otherwise fails with the message that golden images are disabled in this build;
`golden_project` runs.

A failing comparison writes `actual.png` and, when the sizes agree, `diff.png` (each channel's difference magnified
eight times) under `<build>/test_output/conjure_golden_tests/golden/<name>/<backend>/`. A missing or unreadable
reference fails as well. When `ui_draw_list`'s comparison fails, it writes `actual.png` (the GPU picture),
`soft_raster.png` and `diff.png` to the same place.

### Updating the golden references

```bash
build/golden/bin/conjure_golden_tests --conjure-update-golden -tc="*pbr_spheres*"
```

Update mode needs a tree configured with the option, and it renders on the platform's backend: regenerate the
`d3d12.jxl` references on Windows and the `vulkan.jxl` references on Linux with lavapipe. A reference is rewritten
only when it is missing, unreadable or fails the comparison, and the case then passes with a warning. A reference
that still passes is never rewritten, so a change within the limits leaves the old image in place. The references are
lossless JPEG XL tagged sRGB, the repository's image format, read and written by the renderer module and committed
directly: the repository tracks no file in Git LFS. `ui_draw_list` has no reference, so update mode reads and writes
nothing for it.

> [!IMPORTANT]
> View every new or rewritten reference before committing it, then run the golden cases three times in a row: no
> comparison may find a mismatching pixel. The committed references were checked this way. The limits let a small,
> wholly wrong region pass, so the reference images of a pull request are the guard against a small missing object.

<a id="11-benchmarks"></a>

## Benchmarks

`tests/benchmarks/` (`CONJURE_BUILD_BENCHMARKS`, ON) holds the benchmark harness: the library `conjure::bench_harness`
(`conjure/bench/benchmark.h`: `CONJURE_BENCHMARK(name)`, `bench_context::measure`, fixed warm-up and measured
iterations, `bench_context::measure_fastest`, one warm-up and a run that stops at the first sample under the scenario's
`min_ms` ceiling, min / p50 / p95 / p99 and the exact allocation count of the worst iteration;
`conjure/bench/bench_runner.h`: the command line, thresholds, JSON output and exit codes), the executable
`conjure_benchmarks` with one scenario file per module (`bench_core`, `bench_ecs`, `bench_scene`, `bench_assets`,
`bench_physics`, `bench_render_null_frame`, `bench_render_extract`, `bench_render_lists`, `bench_scripts_update_phase`,
`bench_bindings_spawn`, `bench_full_frame_10k`, `bench_headless_engine`, and `bench_editor` in a tree with the editor),
`thresholds.json` with the `desktop` and `ci` machine classes (`ci` is 3x looser), and the self-tests
`conjure_benchmarks_tests` (label `benchmarks`). Every scenario is one CTest entry `benchmark.<module>.<scenario>` under
the label `benchmark` (plus the module name; the scripting scenarios add `scripting` and `dotnet`), excluded from the
default presets. Thresholds are enforced in Development and Distribution and only reported in Debug; `--enforce` /
`--no-enforce` override. A scenario that returns without `measure()` or `skip()`, or that calls `bench_context::fail`,
is `FAILED` with a reason rather than passing over zero samples. `--threads` means what `jobs_settings.workerCount`
means: `0` is inline jobs (the determinism tests' mode), `auto` (default) is `hardware_concurrency - 1` clamped to
1..16.

`bench_full_frame_10k` also holds `engine.full_frame_10k_stress_sample`, the frame of `samples/stress_test`: the
sample's command file is replayed in process over a scratch copy, the saved scene boots with physics on and the
renderer on the null device, and one iteration is one `step_frame()` over its 10,000 awake dynamic boxes, their mesh
renderers, a camera and a directional light, with the budgets of `engine.full_frame_10k_physics`. The row is
registered only where physics, the renderer and the editor core are built; `conjure_benchmarks` then links
`conjure::editor_core` and `conjure::test_support_engine`, whose `stress_sample.h` stages and replays the sample.

`bench_render_lists` holds `renderer.sprite_batch_10k` and `renderer.draw_list_10k`, the CPU work the sprite batcher and
the draw-list builder repeat every frame, on 10,000 entries each. Their thresholds set only `allocs: 0`: each list is
built once before measurement, so a warm iteration must reuse its storage, and neither is timed against a budget. Each
fails when it loses an item.

`bench_render_extract` also holds six `engine.post_volumes_*` rows: extraction and the settings of one or two views, in a
world without a Post Process Volume, with 100 of which one reaches the views, and with 100 that all do. Each allows no
allocation and has a time limit a few times its measured cost. Each fails when a view gets the wrong exposure
compensation.

`bench_headless_engine` holds `engine.headless_engine_construct`, the start-up of the headless tests' fixture with
rendering and audio off. After one untimed warm-up it times at least three constructions, each followed by an untimed
shutdown and the fixture's checks, and goes on while none is under its `min_ms` ceiling of 250 ms, up to ten, whatever
`--warmup` and `--iterations` say; the result records the counts it ran. `min_ms` in `thresholds.json` limits the
fastest sample, since a start descheduled on a loaded machine slows some samples and a real regression slows every one.
The 5 ms design target stays in the testing design; the ceiling catches a gross regression. The time of a 10,000-script
update is likewise `scripting.update_10k`'s, and the lifecycle test of those scripts checks only that one update phase
reaches every instance.

```
python tools/build.py --preset windows-msvc-dev --build-dir build/bench --target conjure_benchmarks --test -L benchmark
build/bench/bin/conjure_benchmarks --list
build/bench/bin/conjure_benchmarks --filter "scene.*" --threads 8
build/bench/bin/conjure_benchmarks --filter "ecs.*" --threads 0
```

`tests/benchmarks/README.md` documents the layout, the command line and how to add a scenario. The nightly
`benchmarks-ci-class` job runs the executable with `--class ci --enforce` and publishes the table. Allocation-free
steady state is still asserted in unit tests as well (`CONJURE_CHECK_NO_ALLOCATIONS`, `job_system::stats().poolGrowths`).

When comparing physics timings, keep the job count and build configuration the same.

- Compare `physics.step_1k_hinges_awake` with `physics.step_1k_free_awake`, then compare the two
  `_sleeping` runs. Both use the same 1,000 boxes. The free boxes have no joints.
- Compare `physics.step_1k_platform_riders` with `physics.step_1k_plain_platform_riders`. Both move
  100 decks under 1,000 frictionless boxes. Only the first attaches Moving Platform to the decks.
- `physics.push_1k_children_resting` and `physics.push_1k_children_moving` time only
  `push_transforms` after warmup. Each body has four child colliders. The step and pull happen
  between samples.

### Measure Prefab Changes Across Many Copies

Run `conjure_benchmarks --filter "scene.prefab_*"` to compare the cost of publishing a change
with the cost of following a published prefab. The four scenarios in `bench_prefab.cpp` run
in memory. Each copy of the four-part prefab has a distinct position. Starting with the first,
every tenth copy overrides a child's name.

| Scenarios | Timed Work |
|---|---|
| `scene.prefab_apply_1k` and `scene.prefab_apply_10k` | Plan Apply from the first copy, join the new definition, and bring the scene to the resulting text. |
| `scene.prefab_follow_1k` and `scene.prefab_follow_10k` | Run `follow_scene` with an already published replacement. |

Each scenario runs one untimed warm-up and three measured iterations. Outside the timer,
it checks the entity count, the last position, and samples of inherited and overridden names,
then restores the starting scene.

Each 10,000-copy run first measures 1,000 copies of the same operation in the same process.
Look for that baseline in the `1k` phase. The scenario fails if the larger median exceeds
**15 times** the baseline median, even without `--enforce`. The absolute limits of all four
scenarios are in `thresholds.json`.

### Editor frame budgets

`bench_editor.cpp` holds the widget kit's frame budgets. It is compiled and its scenarios registered only when
the build has the editor's UI (`conjure::editor_ui`), so never in Distribution. Each scenario measures a
headless editor (null platform, RHI, and audio; scripting on the null host) over a scratch project. Except for
the two `editor.scene_reach` rows, which draw nothing, the editor's own UI code draws it in an ImGui frame
without a renderer backend, with the bundled fonts the build installs, in Midnight at 100 %.

| Scenario | What one iteration is | Desktop / ci p50 | Allocations | Fails when a measured frame |
|---|---|---|---|---|
| `editor.default_layout_frame` | one UI frame of the editor layer (its update, the ImGui frame with the workspace, `Render`, the frame end): the default layout in the 1600 x 867 client area at the Grid Sweeper fixture's paused moment | 1.00 / 3.00 ms | not gated | drew no vertices, or more than `DEFAULT_LAYOUT_VERTEX_LIMIT`: 1.3 times the 19,628 the approved layout draws (25,516) |
| `editor.hierarchy_frame_10k`, `editor.hierarchy_frame_100k` | one steady frame of the Hierarchy alone in its 262 x 538 column over 10,000 or 100,000 root entities | 0.15 / 0.45 ms | 0 | drew no row, or more rows than its view holds |
| `REBUILD`, a phase of `editor.hierarchy_frame_100k` | the same tree with one structural change a frame, so every frame rebuilds the rows; timed after the row's measured loop | none: a reported phase, never gated | not gated | did not rebuild once, or drew no row (the row fails) |
| `editor.console_frame` | one steady frame of the Console in its 653 x 236 dock over 10,000 lines of code text, whose shaped runs are cached | 0.15 / 0.45 ms | 0 | drew no line or more than the dock holds, or Fira Code's ligatures are off |
| `editor.console_scroll_ligatures` | the same console scrolled by one view a frame, so every line it shows runs the ligature pass | 0.50 / 1.50 ms | not gated | as the console above, or shaped no run |
| `editor.scene_reach_flat_10k` | collect Scene reach for 10,000 root boxes with a still camera | no time limit | 0 | changes Far or places the boxes again |
| `editor.scene_reach_deep_10k` | the same collection with the boxes in chains | no time limit | 0 | changes Far or places the boxes again |

Both Scene rows time collection alone. `MOVE` changes the eye and refits the kept boxes. `REBUILD` moves the first
root before collection. Both phases require a change in Far, and `MOVE` also checks that placement did not run.

The items of `editor.default_layout_frame` are the most vertices a measured frame drew. The checks of what a frame drew
apply to the measured frames, not the warm-up's. `tests/benchmarks/README.md` records the measured figures and the
reasons for each budget. In the latest measurement the four `engine.full_frame_10k_*` rows passed their `desktop`
budgets in Development builds on Windows and Linux.

## Related

- [Coding standards](coding-standards.md): shared coding conventions
- `tests/support/CMakeLists.txt`, `cmake/ConjureTesting.cmake`, `tools/check_style.py`, `tools/check_exports.py`,
  `tools/check_docs.py`, `tools/download_test_assets.py`
- module test suites: [ECS](../engine/ecs.md#8-tests), [Platform](../engine/platform.md#10-tests), [RHI](../engine/rhi.md#9-tests),
  [Assets](../engine/assets.md#12-tests), [Audio](../engine/audio.md#13-tests), [Modules](../engine/modules.md#9-tests-and-fixtures),
  [Engine](../engine/engine.md#11-tests), [Bindings](../engine/bindings.md#9-tests), [Editor](../editor/editor.md#10-tests),
  [Runtime](../engine/runtime.md#6-tests), [UI](../engine/ui.md#testing)
- `tests/integration/CMakeLists.txt` (the scenario list), `tests/benchmarks/README.md`,
  `tests/support/engine/README.md`, `tests/golden/README.md`, `tests/assets/README.md` (the HUD fixture)
- [Setup and First Run](../getting-started/setup-and-first-run.md), [Building and Configuration](building-and-configuration.md), [Continuous Integration](continuous-integration.md)

<a id="contents"></a>
<!-- doc-content:body:end -->
