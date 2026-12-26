# tests/support

The helpers Conjure's tests share (`docs/design/08_testing.md` D2, 2.2, 4.1-4.3): `conjure_test_support`, built
from this folder against `conjure::core` only, and `conjure_test_support_engine` (`engine/`, see its README), which
needs `conjure::engine`. Namespace `conjure::testing`, headers under `include/conjure/testing/`, never installed or
shipped. `conjure_add_test_module(<module> ...)` (`cmake/ConjureTesting.cmake`) links the core library into every
test module (`conjure_test_support_shared` with `LINK_ENGINE_SHARED`) and the engine library with `ENGINE`. It also
compiles two files of `src/` into each test executable, never into the library: `test_main.cpp`, the shared doctest
entry point that reads the `--conjure-*` arguments, keeps the console quiet and installs the assert handler, and
`tracked_global_new.cpp`, the global `operator new` and `delete` that count every allocation for `memory_guard` and
`allocation_scope`. A `LINK_ENGINE_SHARED` executable gets `test_main.cpp` only and keeps the C runtime's allocation
functions, so those two count nothing there.

On Linux, the integration executable treats direct calls to `operator new` from `libcoreclr.so` as runtime
allocations (#378). Blocks the runtime creates on the main thread may be freed by its workers during another
case. The allocation tag pairs both operations. Calls from Conjure inside a runtime callback and unidentified
call sites still count. The support child tests this boundary with a library of its own. Benchmarks and other
test programs keep the existing thread-origin rule (#262).

The runner returns 3 if an explicit `--test-case` or `-tc` filter matches nothing. This catches a truncated
CTest name. Listing and counting still allow an empty result, as does a shard whose range starts after the
matching cases. Diagnostics go to stderr so XML reports stay readable.

## Helpers

| Header | Library | What it gives a test |
|---|---|---|
| `doctest.h` | core | The only header that includes doctest; every test file opens with it. `CONJURE_REQUIRE_OK`, `CONJURE_CHECK_OK` and `CONJURE_CHECK_ERROR(expression, code)` for a `core::result`, `CONJURE_REQUIRE_NOT_NULL`, `CONJURE_TEST_REQUIRE(precondition)` to skip a case the machine cannot run, `CONJURE_TEST_DEPRECATED_BEGIN` / `END` around a deliberate call to a deprecated function, and doctest string makers for `core::uuid` and `core::error`. |
| `test_environment.h` | core | `environment()`: the run's seed, job thread count, golden-image switches and roots (`repoAssetRoot`, `downloadedAssetRoot`, `outputRoot`, `temporaryRoot`), which `test_main.cpp` fills from the `--conjure-*` arguments, environment variables and compile definitions. `precondition` (`DOTNET_RUNTIME`, `DOWNLOADED_ASSETS`, `SOFTWARE_GPU_ADAPTER`, `LOOPBACK_TCP`, `REAL_WINDOW`, `AUDIO_DEVICE`, `SOFTWARE_VULKAN_ADAPTER`), `precondition_holds` and `set_precondition_probe`, with which a suite installs its probe. `CONJURE_TEST_REQUIRE` on an unmet precondition exits an isolated run with `SKIP_EXIT_CODE` (77), which CTest reports as Not Run, and returns from the case early in a direct run. |
| `memory_guard.h` | core | `memory_guard`: fails the case at destruction (or `check()`) when live allocations grew past its baseline, a leak; `reset_baseline()` after a warm-up that keeps allocations on purpose, `live_delta()`. The header lists the doctest macros and `SUBCASE` placements a guard may enclose. |
| `allocation_scope.h` | core | `allocation_scope` and `CONJURE_CHECK_NO_ALLOCATIONS(statement)`: the allocations made inside a scope, for code that promises to make none (`08_testing.md` D7). |
| `spin.h` | core | `spin_until_polls(ready, maxPolls)` yields while waiting for a signal and bounds the number of predicate calls without reading a clock. |
| `log_capture.h` | core | `log_capture`: every message logged, from any thread, while it lives, with the console kept quiet. It fails the case at destruction when it saw an `ERROR` or `FATAL`, unless `allow_errors()` was called. `install_global_log_ring` and `clear_global_log_ring` hold the ring `test_main.cpp` prints when a case fails. |
| `assert_capture.h` | core | `expect_assert` and `CONJURE_CHECK_ASSERTS(statement)`: code that must trip a `CONJURE_ASSERT` runs inside a scope that records the failure and lets the code early-out. Outside a scope an assert fails the case and aborts the process. Recording never allocates. |
| `approx.h` | core | `approx_equal` with `EPSILON` (1e-5) for `f32`, vectors, quaternions (q and -q compare equal), matrices, `aabb` and transforms; `CONJURE_CHECK_APPROX`; doctest string makers for the math types. |
| `temp_directory.h` | core | `temp_directory`: a unique, empty folder under `<build>/test_tmp/<executable>`, removed at destruction, where a test does all its file I/O (`path()`, `file()`, `write_text()`). `leaked_library_directory`: a unique, empty folder under `<temporary root>/leaked_libraries/` for a shared library a case leaves mapped until the process exits (`core::dynamic_library::leak()`, or a faulted module's binary). Windows cannot delete a mapped file, so there its removal may fail silently and construction clears what other processes left; cases that use it therefore do not run in parallel copies of one test program. `extended_length_path`, `long_directory` and `PAST_MAX_PATH` reach folders past Windows' MAX_PATH; `replaying_copy` copies `conjure_process_child` under another tool's name, with the arguments it replays. |
| `child_process.h` | core | For a case that starts `conjure_process_child` and waits on the marker files it creates: `lock_hold_desc`, `wait_for_marker` with `CHILD_READY_TIMEOUT_SECONDS`, `seconds_since` (on `core::clock` ticks, since tests may not read the `std::chrono` clocks) and `utf8_argument`. |
| `folder_link.h` | core | `link_folder`: a folder reached through a link, as a user or a tool might make one: a junction on Windows, which any account can make (a symbolic link there needs administrator rights or developer mode), a symbolic link elsewhere; returns why it could not be made, or an empty string. |
| `test_assets.h` | core | `repo_asset` (a fixture under `tests/assets`) and `downloaded_asset` (under `tests/.downloaded`, empty when the set is absent; guard the case with `DOWNLOADED_ASSETS`). |
| `uninspectable_file.h` | core | `uninspectable_file`: a file the operating system refuses to say anything about, for one scope, for a case that must not take "cannot tell" for "nothing there"; `failure()` says why it could not be made. |
| `truetype_builder.h` | core | A hand-built TrueType font with GDEF and GSUB tables (`make_ligature_font`, `ligature_font_options`, with opt-in outline glyphs and a `kern` table) and the builders of its tables (`build_gsub`, `build_gdef`, `build_kern`, `make_standard_calt`, `ligature_subtable`), so the text module's and the widget kit's tests need no downloaded font and can build damaged tables (`docs/design/19_ui_system.md` 21.1). |
| `headless_engine.h` | engine | `headless_engine`: an `engine::application` on the null window, null rhi device and null audio backend, stepped with an explicit delta, which can render on a software adapter instead; it owns a `log_capture` and a `memory_guard`. |
| `input_script.h` | engine | `input_script`: key, mouse, text and gamepad events scheduled on frame indices, pushed by `headless_engine::step_frames`. |
| `world_builder.h` | engine | Bulk spawns for tests and benchmarks: one-archetype entities, the 10,000-entity hierarchy, physics bodies, scripted entities, deterministic dirty tagging. |
| `protocol_client.h` | engine | `protocol_client`: the client side of the editor's newline-delimited JSON protocol over a `protocol_channel`, or a `scripted_protocol_channel` that answers from a handler. |
| `recording_window.h` | engine | `recording_window`: a `platform::window` that forwards every call to another window and records the cursor shapes and modes set through it, in order, for calls the wrapped window's state cannot show (a shape sent twice, or not re-sent). |
| `golden_image.h` | engine | `golden_image`: comparison with a reference image within tolerances, `actual.png` and `diff.png` on failure, `--conjure-update-golden`; `render_headless` and `render_offscreen` render a scene on a software adapter for it. |
| `sample_project.h` | engine | `stage_sample_project` and `stage_downloaded_asset_project`: a scratch copy of a sample under `samples/` with the downloaded assets, the built game assembly and the built game module added, since a sample is never opened in place. |
| `stress_sample.h` | engine | `samples/stress_test` staged and replayed through an in-process headless editor; `headless_editor_options` for any test's in-process headless editor. Built only where the editor core is. |
| `binding_exclusions.h` | engine | The rules of `tests/binding_exclusions.json`, read once for the two tests that apply them. |
| `log_category.h` | engine | `LOG_TESTING`, the support library's log category. |
| `raster_draw_list.h` | engine | `raster_draw_list`: an ImGui-free draw list in target pixels whose commands draw as `SOLID`, `TEXTURE`, `COVERAGE` or `SDF`, with `sdf_edge_gain` for the SDF edge (`docs/design/19_ui_system.md` 13.5). |
| `soft_raster.h` | engine | `soft_raster`: a deterministic CPU rasteriser built in every tree that draws a `raster_draw_list`, and ImGui's draw data where ImGui is; `pixel_hash()`, `to_image()` for `golden_image` and `write_png()`. The widget kit's and the UI module's pixel goldens draw through it. |

## How to test

```
python tools/build.py --build-dir <build dir> --target conjure_support_tests --test -R "^support\."
```

The self-tests live in `tests/support/tests/`, one `test_<header>.cpp` per public header plus
`test_tracked_global_new.cpp`. Cases that must watch a failure, such as an exit code of 77, a guard or capture
that fails its case, or an assert that aborts, run `conjure_support_child` (`support_child.cpp`, never registered
with CTest) and check what it reports. The engine half's self-tests are in `tests/support/tests/engine/`; its README
says how to run them.
