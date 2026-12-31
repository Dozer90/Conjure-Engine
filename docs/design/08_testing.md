# Design Area H - Test, Benchmark and CI Strategy

Status: final. Author: area H judge. Supersedes both panel proposals.

This document defines everything that proves Conjure works: doctest conventions, the test support
libraries, headless fixtures on the `null` backends, what every module must cover, integration
tests, optional golden-image tests, the 10,000-entity benchmark harness with pass thresholds, the
`feature_test` sample, how the AI protocol is tested, the CI matrix, and the definition of done.
Every Fixed decision in `docs/design/00_brief.md` and every rule in `docs/CONVENTIONS.md` is
respected; where this document is more specific, it wins for test code.

Nothing here is optional for implementers. Where a name used below belongs to another area
(component type names, protocol command names) the mechanism is registry-driven so that renames do
not break the design; section 9 lists every assumption made about other areas.

---

## 1. Overview and decisions

Backbone: Proposal 1 (registry-driven completeness, real job system, allocation gates, two benchmark
machine classes, replayed `feature_test`, skip discipline). Grafted from Proposal 2: per-case process
isolation, support libraries split by wave, `memory_guard` + fail-on-ERROR `log_capture` in every
fixture, recorder-style null backends, `check_registry`, per-command protocol fixtures, header checks.

| # | Decision | Rationale |
|---|---|---|
| D1 | **One CTest entry per `TEST_CASE`** via doctest's `doctest_discover_tests()` (post-build `--list-test-cases`), `TEST_PREFIX "<module>."`. Benchmarks are the only executable not discovered this way: `tests/benchmarks` adds one entry per scenario, `benchmark.<scenario>`, which runs `conjure_benchmarks --filter <scenario>`. | A crash, a leaked global or a stuck .NET host in one case cannot hide the result of 300 others; CTest names the exact failing case; `ctest -j` parallelises across processes. Null backends start in microseconds and `headless_engine` construction is budgeted at 5 ms, so per-process cost is noise. Case names must therefore be unique per executable. Amended 2026-12-16: a whole executable run in one process is not order-independent yet; two scripting hot-reload cases and the bindings physics ghost-order case fail there after earlier cases and pass in their own process, as CTest runs them (#288). |
| D2 | **Two test-only static libraries**: `conjure_test_support` (depends on `core` only; wave 1) and `conjure_test_support_engine` (depends on `engine` and, when built, `editor_core`; wave 4). Namespace `conjure::testing`, headers under `tests/support/include/conjure/testing/`. Never installed or shipped. | Wave 1-3 module tests must build and run before `engine` exists. One library with CMake conditions would still force the whole engine to build before `core` tests run. |
| D3 | **One shared doctest `main`** (`tests/support/src/test_main.cpp`, `DOCTEST_CONFIG_IMPLEMENT`) and one global `operator new`/`delete` replacement TU (`tracked_global_new.cpp`) compiled into every test and benchmark executable by `conjure_add_test_module()`. Tests never write their own `main`. | One place for seed, thread count, log sink, assert handler, skip codes and allocation counting. Replacing global `new` only in test executables gives exact allocation counts (including `std::vector` growth) with zero cost in shipped binaries. |
| D4 | **Tests run with a real job system**: `clamp(hardware_concurrency(), 2, 8)` workers by default, overridable with `CONJURE_TEST_THREADS` (`0` = all jobs inline on the calling thread). Seed from `CONJURE_TEST_SEED` (default `0x5EED`), printed at start. | Job parallelism is the main performance lever and must be tested where it runs. Inline mode exists for debugging and for the determinism baseline. A test that depends on the order of parallel side effects is a bug in the test. |
| D5 | **Deterministic engine stepping**: the fixture calls `engine::application::step_frame(deltaSeconds)` with an explicit delta; the engine loop never reads a wall clock in headless mode. One frame at `1/60` equals exactly one fixed update. | Integration assertions become exact (no interpolation ambiguity) and runs are reproducible. |
| D6 | **Every fixture owns a `memory_guard` and a `log_capture`**. At fixture destruction the test fails if live allocation count differs from the baseline or if an `ERROR` was logged without `allow_errors()`. | Leak detection that works on every platform and compiler, and "no error logged" as a universal, free assertion. |
| D7 | **Allocation-free steady state is a tested property**: `allocation_scope` counts heap allocations in a scope; hot-path unit tests and every benchmark carry an exact allocation gate. | Allocation count is the cheapest, most deterministic proxy for frame-time regressions and is stable on noisy CI where timing is not. |
| D8 | **Machine-checked completeness** replaces checklists: (a) every registered, non-internal component type appears in `feature_test`; (b) every native binding function has a non-zero call counter after `feature_test` runs 600 frames; (c) every built-in editor command has a fixture, with undo and redo checks for eligible mutations (3.7); (d) every `check_registry` check reported by `feature_test` scripts passed. All four are CI-failing tests. Amended 2026-12-17 (#239; note added 2026-12-21): (c) said "every registered editor command has an apply/undo/redo fixture file". It is narrowed to what the test checks: every built-in command has at least one fixture, and undo and redo are checked only for a successful command that `MUTATES` without `NO_UNDO`. Query commands and `NO_UNDO` commands are exempt from undo, and a fixture may set `roundTrip` to false when its request records no undo entry (3.7). | "A scene that tests every feature and the entire scripting API" is a hard customer requirement. Checklists drift in a week; registry assertions do not. |
| D9 | **`feature_test` scene is generated by replaying an AI-protocol command file** (`samples/feature_test/commands/build_feature_test.json`). The command file is the authored source; the committed `.scene.json` is regenerated from it and a test asserts the two hash-equal. Stress groups (1,000 particles, 500 sprites) are spawned at runtime by scripts from prefabs, so the command file stays small. | Proves the protocol can author every component type, and keeps sample and protocol in lock step. |
| D10 | **Benchmarks** are a separate executable `conjure_benchmarks` on an in-house harness (fixed warm-up + fixed measured iterations, or one warm-up and a bounded run that stops at the first sample under a `min_ms` ceiling; min/p50/p95/p99, exact allocation count; amended 2026-12-22, #346). Thresholds live in `tests/benchmarks/thresholds.json` with two machine classes: `desktop` (the real target; part of the definition of done, run locally) and `ci` (3x `desktop`; nightly gate on GitHub runners). Allocation gates are identical in both classes. | doctest is fixed; a second framework for ~15 scenarios is not worth a dependency. Fixed iterations are reproducible; time-budgeted loops are not. Two classes keep thresholds honest on 4-vCPU shared runners. |
| D11 | **Golden-image tests** exist, are **off by default** (`CONJURE_TEST_GOLDEN_IMAGES=OFF`), run nightly only, render 640x360 RGBA8 through software rasterisers (D3D12 WARP on Windows = the gate; Vulkan lavapipe on Ubuntu, `continue-on-error` until stable). Per-backend references, lossless JPEG XL committed directly (no git LFS), tolerance 3/255 per channel, 0.5 % mismatching pixels, mean absolute error 1.0; SSAO and soft shadows 8/255 and 2 %. These limits accept a small, wholly wrong region: up to 0.5 % of the pixels may differ by 255 in every colour channel (mean absolute error 0.956), about 1,150 pixels or a 33x33 block at 640x360, so reviewing the reference images in PRs (6.2) is the guard against a small missing object; a self-test pins that verdict. | No GPU in CI is a fixed constraint; software rasterisers are the only way to run the real shaders there, and they differ from each other, hence per-backend references. The mismatch fraction absorbs the scattered edge pixels on which the rasterisers differ widely; tightening the limits waits for a calibration against the committed references (12). |
| D12 | **Skipped means skipped**. An unmet precondition exits with code 77. CTest records the skip through `SKIP_RETURN_CODE 77`. `tools/ctest_check_skips.py` checks the report against the allowed labels and case tags for that job (7.3). The four pull-request build legs allow the label `golden` and the tags `[window]`, `[downloaded]` and `[audio_device]`. The two Linux legs also allow `[gpu]`. No job allows `[dotnet]` as a reason to skip. The nightly golden jobs allow no skips. Amended 2026-12-17 (#239; note added 2026-12-21): rewritten to name the labels and tags each job allows, as `ctest_check_skips.py` applies them (7.3), and the default test presets in place of a separate `downloaded` executable; the rule is unchanged. The `--self-test` check of the golden jobs moved to 7.3. Amended 2026-12-23 (code sweep F549): a skip is allowed only for the precondition its label or tag stands for, and never for a set-up failure (3.2). | Silent passes are worse than failures (the reason before the rewrite, still in force). A Windows `[gpu]` skip can hide a missing WARP adapter. The default test presets exclude `downloaded` so a fresh clone can run without fetching test assets. |
| D13 | **ASan/UBSan job builds with `CONJURE_WITH_SCRIPTING=OFF`**. Scripting is covered by the other PR jobs and the nightly hot-reload job. TSan is nightly, scripting off, on `core`, `ecs`, `scene`, `engine`, `audio`, `assets`, `renderer` and integration (amended 2026-12-11, code sweep F136). Amended 2026-12-10 (doc 19 binding): in U1 the TSan leg's filter gains `text` and `ui`, so the DYNAMIC font pool's jobs run under TSan (`19_ui_system.md` 12.1.8). As built (amended 2026-12-16), the leg also excludes the `ui_visual` label. Amended 2026-12-22 (#304, #336): the filter gains `physics`, ThreadSanitizer instruments every target of the build, third-party ones included (3.8), and two files hold its exceptions, `cmake/tsan_ignorelist.txt` for one Jolt function and `tests/tsan_suppressions.txt` for lavapipe's own races (7.3). Amended 2026-12-23 (#362): a second step of the leg turns scripting on without the managed build and runs only the background load cases, which use the null host (7.3). | CoreCLR's own signal handling and heap are not sanitizer-clean; chasing its false positives costs more than it finds. Documented trade-off. |
| D14 | **Editor is split** into `conjure_editor_core` (commands, undo stack, protocol codec, command server, headless session; no ImGui) + `conjure_editor_ui` (panels, viewport) + the thin `conjure_editor` executable. Protocol tests run in-process against `editor_core`; one process-level test runs the real `conjure_editor --headless --exec`. | In-process tests are fast and debuggable; the process-level test proves the real entry point. |
| D15 | **CI** runs four build-and-test legs on pull requests. Windows runs `windows-msvc-debug` and `windows-msvc-dev` (including the export smoke test). Linux runs `linux-gcc-debug` and `linux-clang-sanitize` (ASan and UBSan). `style-and-headers` checks the source and documentation. Section 7.3 lists the nightly jobs. Amended 2026-12-17 (#239; note added 2026-12-21): the `macos-debug` leg was removed until a macOS runner exists, and the nightly list moved to 7.3. The rewrite also dropped from the reason the target of under 40 minutes per pull request (amended 2026-12-22). No decision withdrew it, so it stands, but it is not met: of the last 12 green runs on `main` (2026-12-22), 11 took 43 to 52 minutes and one 136. | Pull requests exercise MSVC, GCC and Clang. Nightly runs add TSan, GPU golden images, benchmarks, Distribution exports and additional build configurations. |
| D16 | **The Distribution configuration runs the whole unit suite nightly** (code sweep F332): after its export round trip, `distribution-export` runs `ctest --preset <dist-preset> --output-junit junit_dist.xml` on the Distribution tree it has already built (the preset keeps the pull-request label filter; the `process` and `runtime` labels run in their own step before the export), then `tools/ctest_check_skips.py` with no label allowed and the tags `[window]`, `[audio_device]` and `[downloaded]` (the job fetches no downloaded assets), plus `[gpu]` on Linux. The step depends on the Distribution build alone, so the suite and the export round trip report independently, and the skip check runs whether the suite passed or failed (ctest writes the report in both cases), so a red night reports its unexpected skips in the same run. No pull-request leg builds Distribution. | Asserts and TRACE/DEBUG logging are compiled out in this configuration only, so code that leans on an assert's side effect, and a test that passes only with asserts, is caught nowhere else. The test executables are part of the build the job already does, so the cost is run time, and a red nightly gates no pull request. |
| D17 | **Formatting gates** (code sweep F784): C++ layout is enforced by `tools/check_style.py` alone. No workflow runs clang-format; `.clang-format` is an optional local aid that approximates `docs/CODE_STYLE.cpp`, and the style guide wins where the two differ. C# layout is enforced by `dotnet format --verify-no-changes` over `Conjure.Managed`, `Conjure.Bootstrap`, `Conjure.TestScripts` and, since U1 (amended 2026-12-16), `Conjure.Ui`, a blocking step of `style-and-headers`; its rules are the `[*.cs]` section of `.editorconfig` (`csharp_indent_case_contents_when_block = false`: the braces of a case body sit under the label, its statements one level in). The step is the last of the job, runs unless the run was cancelled, and lets every project report before it fails. Its formatter is the one of the SDK the job's `actions/setup-dotnet` step installed: when the checkout has no `global.json`, the step writes one naming that version (the step's `dotnet-version` output) with `rollForward` `disable`, and it prints `dotnet --version`; a `global.json` already in the checkout is left alone and selects the SDK (the repository tracks none yet; code sweep F778 decided one). | clang-format cannot express the two-space continuation indent of wrapped argument lists, so a clang-format gate would fight the style guide, and an advisory step that is always red is noise. The C# formatter and the managed sources agree, so that step can block; one run per project because the formatter only reads the files of the project it is given. Without a `global.json`, `dotnet` runs the newest SDK on the runner, and the image carries newer ones than the job installs, so the gate would be judged by a formatter nobody chose; last and run after a failed step so that it and the header check cannot hide each other. |

---

## 2. Data model

### 2.1 Repository layout owned by this area

```
cmake/ConjureTesting.cmake      conjure_add_test_module() (moved from ConjureModule.cmake),
                                conjure_add_test_executable(), conjure_header_check()
cmake/ConjureSanitizers.cmake   CONJURE_ENABLE_TSAN and its compiler and linker flags
cmake/tsan_ignorelist.txt       functions a Clang ThreadSanitizer build leaves uninstrumented (7.3)
CMakePresets.json               configure, build and test presets, including linux-clang-tsan
tests/support/include/conjure/testing/
                                core lib:   doctest.h test_environment.h approx.h log_capture.h assert_capture.h
                                            memory_guard.h allocation_scope.h temp_directory.h test_assets.h
                                            child_process.h folder_link.h truetype_builder.h
tests/support/engine/include/conjure/testing/
                                engine lib: headless_engine.h input_script.h world_builder.h protocol_client.h
                                            golden_image.h sample_project.h log_category.h soft_raster.h
                                            raster_draw_list.h fake_ui_router.h recording_window.h
                                            stress_sample.h only where editor_core is built,
                                            and in the static library only (not test_support_engine_shared);
                                            binding_exclusions.h where the bindings are (both variants)
tests/support/{src,tests}/      test_main.cpp, tracked_global_new.cpp, one .cpp per header; self-tests (sec. 11)
tests/assets/                   assets module tests and read-only fixtures (see tests/assets/README.md)
                                audio/ legacy/ prefabs/ scenes/ projects/{minimal,scripted,ui_hud}/
tests/tsan_suppressions.txt     runtime ThreadSanitizer suppressions of the linux-clang-tsan test preset (7.3)
tests/.downloaded/              downloaded fixtures, with the completion stamp at tests/.assets_ready
tests/editor/data/              commands/ protocol_corpus/ kit_golden/ kit_layout/
tests/ui/data/ui_golden/        game UI reference images
tests/<module>/test_<header>.cpp   one test file per public header (section 5)
tests/modules/fixtures/         module discovery, loading and failure cases
tests/integration/fixtures/sample_plugin/
                                shared library registering plugin_counter and its system
tests/integration/fixtures/posting_plugin/
                                shared library queueing main-thread tasks as it activates and deactivates
tests/integration/fixtures/failing_entry_plugin/
                                shared library whose entry queues main-thread tasks, then fails
managed/Conjure.TestScripts/    C# scripts for scripting, bindings and integration tests
tests/{integration,downloaded}/ conjure_integration_tests (label integration), conjure_downloaded_tests (downloaded;
                                ENGINE + LINK_ENGINE_SHARED, so no leak gate: its cases set checkMemory = false)
tests/golden/                   conjure_golden_tests (label golden; registered only with the option ON): project/
                                (golden.cnjr; assets/{scenes,meshes,materials,textures,environments}: the ten
                                scenes and every .meta committed, the other payloads generated by the test) and
                                reference/<name>/<backend>.jxl (lossless JPEG XL, committed directly, no git LFS)
tests/benchmarks/               conjure_benchmarks, include/conjure/bench/benchmark.h, thresholds.json, bench_*.cpp
tools/                          test_assets.json, test_assets.lock, download_test_assets.py,
                                check_style.py, ctest_check_skips.py
.github/workflows/              ci.yml, nightly.yml
```

`truetype_builder.h` builds TrueType fonts by hand from the public OpenType specification, so `conjure_text`'s and the
widget kit's tests need no downloaded font (`19_ui_system.md` 21.1); its outline glyphs and `kern` table are opt-in, so
the default font keeps its bytes. `soft_raster.h` is the CPU rasteriser of the widget kit's goldens (6.2) and of the
game UI's CPU goldens (`19_ui_system.md` 13.5, `04b_editor_widget_kit.md` 3.16.10). Its core,
`draw(const raster_draw_list &)` over the triangles, scissors, textures and materials (SOLID, TEXTURE, COVERAGE, SDF)
of `raster_draw_list.h`, builds in every tree and includes no ImGui. Its ImGui entry, `draw(const ImDrawData &)`
(`soft_raster_imgui.cpp`), flattens Dear ImGui's draw data into one list for the core; it is compiled and declared
only where ImGui exists (`CONJURE_TESTING_SOFT_RASTER_IMGUI`), so a tree without ImGui refuses a call to it at compile
time. (amended 2026-12-11)

### 2.2 Core support types (`conjure_test_support`)

```cpp
namespace conjure::testing {

    // Exit code understood by CTest's SKIP_RETURN_CODE (D12). Same convention as Autotools and Meson.
    constexpr int SKIP_EXIT_CODE = 77;

    enum class precondition : uint8_t {
        DOTNET_RUNTIME,                  // scripting::host::is_runtime_available()
        DOWNLOADED_ASSETS,               // tests/.assets_ready stamp present
        SOFTWARE_GPU_ADAPTER,            // rhi can create a device with preferSoftwareAdapter
        LOOPBACK_TCP,                    // a 127.0.0.1 socket can be bound
        REAL_WINDOW,                     // CONJURE_TEST_WINDOW=1 set by a developer; never in CI
        AUDIO_DEVICE,                    // the miniaudio backend lists a playback device
        SOFTWARE_VULKAN_ADAPTER,         // rhi can create a VULKAN device with preferSoftwareAdapter (a CPU
                                         // driver such as lavapipe)
        COUNT
    };

    struct test_environment {
        uint64_t seed = 0x5EED;                        // CONJURE_TEST_SEED / --conjure-seed
        uint32_t jobThreadCount = 2;                   // CONJURE_TEST_THREADS or clamp(hw, 2, 8)
        bool isolatedProcess = false;                  // --conjure-isolated (set by CTest discovery)
        bool goldenEnabled = false;                    // CONJURE_TEST_GOLDEN_IMAGES compile option
        bool updateGoldens = false;                    // --conjure-update-golden
        std::filesystem::path repoAssetRoot = {};      // <repo>/tests/assets (compile definition)
        std::filesystem::path downloadedAssetRoot = {};// <repo>/tests/.downloaded (empty if absent)
        std::filesystem::path outputRoot = {};         // <build>/test_output/<executable>
    };
}
```

Small value structs live next to their owners: `captured_log_entry { level, category, text }`,
`asserted_failure { expression, message, file, line }`, `memory_snapshot { allocationCount, freeCount,
allocatedBytes }` (cumulative; `core::memory::memory_snapshot`). Counters come from `core::memory::counters()`
(the `allocation_counters` struct of three `std::atomic<u64>`, copied by `core::memory::snapshot()`), bumped by
`tracked_global_new.cpp`, by engine allocators' block acquisition,
and by the Jolt hooks the physics module installs (`JPH::Allocate`, `JPH::Reallocate`, `JPH::Free`,
`JPH::AlignedAllocate`, `JPH::AlignedFree`). Live bytes are not tracked (sized `operator delete` is
not guaranteed); counts are what the gates need. On Linux, where symbol interposition sends every shared
library's `operator new` to the test executable's, the counts follow where each thread started (#262): a
thread started in the executable or in a library in or below its directory is counted, and so are the main
thread and a thread whose start cannot be seen; a thread started by code from outside the build (a graphics
driver's, such as lavapipe's LLVM shader compiler) is not, and a header on each block keeps its free matched
to its allocation wherever it happens. Both directions have limits: engine code that allocates on a foreign
thread (a callback a driver runs on a thread of its own) is not counted, and driver code that allocates on an
engine thread is; and a block reallocated on the other kind of thread moves a gate by one (`tracked_global_new.cpp` has
the rule and the limits). The Linux integration program adds a rule by caller (amended 2026-12-23, #378): a block that
`libcoreclr.so` itself asks `operator new` for is not counted, on any thread, because the runtime outlives the case that
starts it and its workers free such blocks during later cases. What engine code allocates in a callback from the runtime
is counted, also on a thread the runtime started. Every other program, the benchmarks included, keeps the rule by thread
alone; only the support library's own test child has the caller rule too, to test it. On Windows a DLL keeps the C
runtime's `operator new`, so a driver's allocations never reach the counters there.

### 2.3 Engine support types (`conjure_test_support_engine`)

```cpp
namespace conjure::testing {

    // The real backend softwareDevice renders on: always one named backend, never AUTO or the null device.
    enum class software_device_backend : uint8_t {
        D3D12,                                         // WARP
        VULKAN                                         // the CPU driver the loader picks (VK_DRIVER_FILES; lavapipe)
    };

    // D3D12 on Windows, VULKAN elsewhere; the default of softwareBackend.
    constexpr software_device_backend platform_software_backend() noexcept;

    struct headless_engine_options {
        uint32_t jobThreadCount = UINT32_MAX;          // UINT32_MAX = test_environment value
        double fixedDeltaSeconds = 1.0 / 60.0;
        bool enableRenderer = true;                    // renderer runs on rhi::null_device (or see softwareDevice)
        bool softwareDevice = false;                   // with the renderer: softwareBackend's software adapter
                                                       // instead of the null device, GPU validation off
        software_device_backend softwareBackend = platform_software_backend();
        uint32_t offscreenWidth = 0;                   // the camera views' off-screen target; 0 x 0 = none.
        uint32_t offscreenHeight = 0;                  // Needs softwareDevice: on the null device engine_config
                                                       // refuses it and construction fails; ignored, like
                                                       // softwareDevice, while the renderer is off
        engine::offscreen_debug_view offscreenDebugView = NONE;   // or AMBIENT_OCCLUSION; needs a size
        bool enablePhysics = true;
        bool enableAudio = true;                       // audio::null_backend
        bool enableScripting = false;                  // starts the .NET host; opt in per case
        bool allowErrors = false;                      // forwarded to log_capture
        std::filesystem::path projectDirectory = {};   // empty = in-memory project mounting tests/assets
    };
}
```

`hierarchy_shape { rootCount = 100, depth = 3, childrenPerNode = 4, totalEntityCount = 10000 }` drives
`spawn_hierarchy` (the builder pads or trims the last level). `golden_options { uint8_t
channelTolerance = 3; float maxMismatchFraction = 0.005f; float maxMeanAbsoluteError = 1.0f; uint32_t
width = 640, height = 360, settleFrames = 3; bool aoDebugView = false; std::string backendName = "null";
golden_reference_format referenceFormat = JPEG_XL; path projectDirectory = {}; register_systems_fn
registerSystems = nullptr }` and `golden_result { passed, referenceMissing, mismatchPixelCount, mismatchFraction,
meanAbsoluteError, actualPath, diffPath }` belong to `golden_image` (3.5, 4.6). `aoDebugView` renders the
ambient-occlusion debug view (`ssao_only`); `backendName` names the reference and, for rendering, must be `"d3d12"` or
`"vulkan"`; `projectDirectory` is the project `render_headless` mounts (empty = an in-memory project, and the scene
path must then be absolute); `registerSystems` installs the scene's own systems at startup step 18.
`enum class golden_reference_format : uint8_t { JPEG_XL, PNG }` picks the reference file: `<backend>.jxl` (lossless,
tagged sRGB, read and written by the renderer module) or `<backend>.png` (`core::image`).

`stress_sample.h` (only where `editor_core` is built, static library only) names `samples/stress_test` for the
integration case and the benchmark that replay it: the command file, the saved scene, the cube mesh's sidecar, the
counts (`STRESS_SAMPLE_BOX_COUNT` 10,000 on a 100 x 100 grid, `STRESS_SAMPLE_ENTITY_COUNT` 10,004,
`STRESS_SAMPLE_BODY_COUNT` 10,001), `HEADLESS_EDITOR_REPLY_TIMEOUT_SECONDS = 30.0` and `stress_sample_replay {
summary, requestCount, entityCount, output }`, which `replay_stress_sample` returns. Its functions are
`headless_editor_options` (any test's in-process headless editor: no protocol server, a scratch user folder, the
project trusted for that editor only, the 30 s timeout for an asynchronous reply), `stress_sample_mesh_id`,
`stage_stress_sample` and `replay_stress_sample`.

`binding_exclusions.h` (where the bindings are built, in both variants: `conjure_shared` holds the bindings too)
holds the rules of `tests/binding_exclusions.json` (7.2) in one place for the two tests that apply them, the offline
`bindings.call_counters` case and the scene test (6.1). `read_binding_exclusions(root)` and
`load_binding_exclusions(path)` return `binding_exclusion_list { exclusions, problems }`: the entries
(`binding_exclusion { id, function, reason }`) that keep every rule, in document order, and one message per broken
rule (a `schema` other than 1, no `exclusions` array, a name that is no native entry, a repeat, an empty or
multi-line reason); an entry that breaks a rule is left out of `exclusions`. `load_binding_exclusions` fails only for
a file that cannot be read or is not JSON.

### 2.4 Benchmark types (`conjure::bench`)

`enum class machine_class : uint8_t { DESKTOP, CI }`. `bench_threshold { double p50Milliseconds
(required), p95Milliseconds, p99Milliseconds (0 = not checked); uint64_t maxAllocationsPerIteration
(exact, same in both classes) }`. `bench_options { warmupIterations = 20, measuredIterations = 200,
entityCount = 10000, machineClass, enforceThresholds, nameFilter = "*", thresholdsFile, outputFile }`
mirrors the command line. `bench_result { name, iterations, jobThreadCount, itemsPerIteration,
min/p50/p95/p99 ms, allocationsPerIteration (max over iterations), threshold, passed }` is one report
row. `thresholds.json`: `{ "version": 1, "scenarios": { "<module>.<scenario>": { "desktop": { "p50_ms":
0.40, "p99_ms": 0.0 }, "ci": { "p50_ms": 1.20 }, "allocs": 0 } } }`.

### 2.5 Check registry (engine module, `conjure/engine/diagnostics/check_registry.h`)

`check_record { std::string name; bool passed; std::string detail; uint64_t frame; }` stored by a
mutex-protected `check_registry` with `report()`, `records()`, `all_passed()`, `failed_count()`.
Exposed to C# as `Conjure.Diagnostics.Check(string name, bool passed, string detail = "")`. This is
what makes `feature_test` self-verifying (D8d).

---

## 3. Algorithms and flow

### 3.1 Test executable start-up (`test_main.cpp`)

1. Strip `--conjure-*` arguments (`--conjure-isolated`, `--conjure-update-golden`,
   `--conjure-threads=N`, `--conjure-seed=N`) into `test_environment`; everything else goes to
   `doctest::Context::applyCommandLine`. Environment variables are the fallback for the same values.
2. Install `log_capture`'s global sink as the only sink (console sink removed) so passing tests print
   nothing; it keeps a 4,096-entry ring buffer that a `doctest::IReporter` listener
   (`REGISTER_LISTENER("conjure", 1, conjure_listener)`) dumps in `test_case_end` on failure.
3. Install the assert handler via `core::set_assert_handler()`: it records an `asserted_failure` and
   returns `core::assert_action::CONTINUE` inside an active `expect_assert` scope on the current
   thread; otherwise it fails the current case and aborts the process.
4. Seed `core::random::default_engine()` with `seed`; print `seed=<n> threads=<n>`; `context.run()`. The exit code is
   doctest's unless a precondition exit happened (3.2), or an explicit case filter (`--test-case=` or `-tc=`, with or
   without doctest's `dt-` prefix) selected no case: then the run fails with exit code 3 and `<executable>: no test
   cases matched <filter>` on stderr (amended 2026-12-23, #355). CTest would otherwise show as passed a case it never
   ran, such as one whose name it split. A listing, a count or a shard that selects nothing still succeeds.
   `tools/check_style.py` (`test-case-name`) reads a case's whole name for the same reason: every literal part, raw
   strings included, across line breaks, comments and the macros between them.

### 3.2 Preconditions and skipping (D12)

`CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);` is the first statement of any case with a
precondition. If it holds, no-op. If not: in an isolated process (`isolatedProcess`, always under
CTest) it prints a one-line reason and calls `std::exit(SKIP_EXIT_CODE)`; in a direct developer run
it emits `MESSAGE("skipped: ...")` and returns from the case. CTest marks the entry *Not Run*.
`tools/ctest_check_skips.py` reads the JUnit reports the job's `ctest` runs wrote (`--output-junit`, one per run) and
fails on every skip it cannot allow (amended 2026-12-23, code sweep F549). A skip is allowed only when the case exited
with 77 (CTest's `SKIP_RETURN_CODE=77` marker), printed exactly one `skipped: precondition X not met` line, and X is a
precondition that an allowed label or case-name tag stands for: `window` REAL_WINDOW, `downloaded` DOWNLOADED_ASSETS,
`audio_device` AUDIO_DEVICE, `gpu` SOFTWARE_GPU_ADAPTER or SOFTWARE_VULKAN_ADAPTER, `dotnet` DOTNET_RUNTIME, and the
label `golden` SOFTWARE_GPU_ADAPTER. A `[window]` case that skips for want of the downloaded assets is therefore not
allowed, and neither is a CTest set-up failure (a missing executable or required file, a failed fixture), a disabled
case or a skip with no precondition line or several, whatever its labels. The labels come from each case's
`cmake_labels` property in the report, or else from `ctest --show-only=json-v1`, run with `-C <config>` when `--config`
is given. An `--allow-tag`, `--allow-label` or `CONJURE_TEST_ALLOWED_SKIPS` value that stands for no precondition is a
usage error (exit 2) that names it. CI allows the label `golden` on PR jobs and no label nightly (D12). The tool's
self-test runs under CTest as `tools.ctest_check_skips` (label `tools`).

The core library cannot ask the rhi whether a software adapter exists, so each executable whose cases need one
installs a probe at start-up (`set_precondition_probe`); a precondition without a probe never holds.
`SOFTWARE_GPU_ADAPTER` holds when the probe's device with `preferSoftwareAdapter` can be created, and
`SOFTWARE_VULKAN_ADAPTER` when a VULKAN one can (a CPU driver such as lavapipe; false at once where Vulkan is not
compiled). The rhi and renderer test executables install both, and so does the editor's, which compiles the
renderer's test support where the renderer is built; their `SOFTWARE_GPU_ADAPTER` probe asks for D3D12's WARP. The
engine tests and `conjure_support_engine_tests` install a D3D12-only `SOFTWARE_GPU_ADAPTER` probe (section 11).
`conjure_golden_tests` installs its `SOFTWARE_GPU_ADAPTER` probe on the platform's golden backend: D3D12's WARP on
Windows, the CPU Vulkan driver elsewhere (6.2).

The `[gpu]` cases that name Vulkan start with `CONJURE_TEST_REQUIRE(precondition::SOFTWARE_VULKAN_ADAPTER)`. In
`tests/rhi`, a case registered only where the Vulkan backend is compiled records a buffer barrier, a clear, a render
pass with one draw and a copy to a staging texture on the CPU Vulkan device, then reads every texel back as the
drawn colour. In `tests/renderer`, two cases, also registered only where Vulkan is compiled (so a Windows tree with
the default D3D12-only backend has no `[gpu]` case to skip), draw on that device under the validation layer: two
lit spheres in perspective, each in its own colour where it projects, and a cube's shadow on the floor for a sun, a
spot and a point light with hard, PCF and PCSS filtering. Both renderer cases fail on any logged ERROR. When the Khronos
validation layer does not report on the machine (it is not installed, or its messages are not routed to the log),
they say so with a `MESSAGE`: the no-ERROR check then covers no validation message, and only the image checks stand.

### 3.3 Headless frame stepping (D5)

```
headless_engine::step_frames(count, delta):
    for frame in 0..count:
        mPlatform->inject(mInputScript.events_for(mFrameIndex))   // no OS calls
        mApplication->step_frame(delta)   // accumulate -> fixed updates (physics, FixedUpdate scripts)
                                          // -> variable update (systems, script batch) -> render extract
                                          // -> render graph on the null device -> audio sync
        ++mFrameIndex
```

`delta` defaults to `fixedDeltaSeconds`, so one frame is one fixed update; `step_seconds(t)` is
`step_frames(round(t / fixedDeltaSeconds))`. No render thread exists in any mode (`06_engine_loop.md` D1; R42). The destructor destroys the application, then
`log_capture` and `memory_guard` run their checks against the baseline taken after construction.

### 3.4 World hash (`ecs::world_hash`, provided by area A, used everywhere here)

Archetypes sorted by component-set hash; within an archetype, entities in chunk order; per entity
FNV-1a 64 over the entity id then each component's bytes via the reflection registry's `hash_bytes`
(trivially copyable) or canonical `serialize`, combined with the component type hash. Floats hash as
raw bits: determinism tests demand bit-identical state. An `ASSET_REF` field hashes its leading uuid
only, never the bound slot pointer (`17_demo_games.md` P1). Allocation-free, ~1 ms for 10,000 entities.

### 3.5 Golden compare

1. `golden_image::render_headless(scenePath, options)` builds a `headless_engine` with `softwareDevice` on the
   backend `backendName` names (`"d3d12"`: WARP through `IDXGIFactory4::EnumWarpAdapter`; `"vulkan"`: the CPU
   driver the loader picks, selected by `VK_DRIVER_FILES`, lavapipe in CI), an off-screen target of `width` x
   `height` and, with `aoDebugView`, the ambient-occlusion debug view. It mounts `projectDirectory`, installs
   `registerSystems`, loads the scene, steps `settleFrames` frames at 1/60 s and reads the target back as RGBA8
   through `application::read_back_offscreen`. It sets no render mode of its own: the scene's settings decide what is
   drawn (the deterministic mode once planned here, with fixed exposure, a constant SSAO noise seed and no temporal
   passes, is not built). Before any fixture it fails with `INVALID_ARGUMENT` for a zero size, a side above
   `engine::MAX_OFFSCREEN_EXTENT`, a `backendName` other than `"d3d12"` or `"vulkan"` (the `"null"` default
   included) and, without a project, a scene path that is not absolute (a scheme-qualified one included); with
   `engine::project::load`'s error for a `projectDirectory` that does not load; with `UNSUPPORTED` in a build
   without the renderer, or without the rhi backend the name maps to (the message names that backend); and with
   the device's error when the software adapter cannot be created (a probe device, gone before the fixture
   starts). After the fixture it fails with `UNSUPPORTED` when the renderer did not start (no shader index), with
   `load_scene`'s error, and with `INVALID_STATE` when no camera drew a view (a scene with no camera, or
   `settleFrames` 0): it never returns an image nothing was rendered into. `render_offscreen` is the same behind
   the golden gate: `UNSUPPORTED` while `CONJURE_TEST_GOLDEN_IMAGES` is off. `platform_backend_name()` is `"d3d12"`
   on Windows, `"vulkan"` elsewhere. Only one fixture may be alive, so no other `headless_engine` may exist while it
   renders, and a fixture failure (an unallowed ERROR, a leak) fails the calling case.
2. Load `reference/<scene>/<backend>.jxl` (lossless JPEG XL tagged sRGB, decoded and encoded by the renderer
   module), or `<backend>.png` through `core::image` with `referenceFormat = PNG`. A missing or unreadable
   reference fails (a `.jxl` without the JPEG XL signature, or any `.jxl` in a build without the renderer, is
   unreadable). With `updateGoldens`, a reference that is missing, unreadable or fails the comparison (a size
   mismatch included) is written from the actual image in the reference's format and the case passes with WARN;
   a passing comparison never rewrites. Dimension mismatch is otherwise an immediate failure; no resizing, ever.
3. One pass computes per-pixel max channel delta, mismatch count and mean absolute error. Pass iff
   `mismatchFraction <= maxMismatchFraction` and `meanAbsoluteError <= maxMeanAbsoluteError`. A
   mismatching pixel counts once however far off it is, so with the defaults up to 0.5 % of the pixels
   may be wholly wrong and still pass (D11: a 33x33 block at 640x360), and reviewing the reference
   images in PRs (6.2) is the guard. On failure write `actual.png` and `diff.png` (delta x 8, clamped)
   into `outputRoot/golden/<scene>/<backend>/`; CI uploads `test_output/` as an artefact.

### 3.6 Benchmark run

```
for each registered scenario matching --filter:
    context = bench_context(options); scenario.function(context)   // fixture built untimed inside
measure(body):
    repeat warmupIterations: body()
    repeat measuredIterations:
        snapshot = allocation_counters(); t0 = steady_clock::now(); body(); t1 = steady_clock::now()
        samples.push(ms(t1 - t0)); allocs = max(allocs, allocation_counters() - snapshot)
sort samples; p = samples[floor(q * (n - 1))] for q in {0.50, 0.95, 0.99}
threshold = thresholds[name][machineClass]; passed = every set metric <= limit and allocs <= maxAllocs
```

A scenario without a threshold entry is reported `UNTHRESHOLDED` and fails under `--enforce`; exit
code 1 iff `--enforce` and any scenario failed. p50 (and p99 where set) rather than min or mean: p50
is robust to scheduler noise without hiding sustained regressions; p99 is the "no frame loss" claim.

### 3.7 Command catalogue completeness (D8c)

The catalogue test (`tests/editor/test_command_catalogue.cpp`) collects `request.cmd` from the JSON objects
in `tests/editor/data/commands/`. Every built-in command needs at least one fixture and every fixture must
name a registered built-in command. A command can have several fixtures. JSON arrays in the same directory are command
files for replay, so the catalogue skips them.

Each fixture runs its setup and request through the dispatcher and checks the response. For a successful
command with `MUTATES` and without `NO_UNDO`, the test compares the snapshots before and after the request
with those after undo and redo. A fixture can set `roundTrip` to false when the specific request creates
no undo entry, as in `asset_import_in_place.json`. A failed request must preserve the snapshot and undo depth.

Amended 2026-12-17 (#239; note added 2026-12-21). This section was rewritten in place to match the test. Before, it
loaded one fixture per registered command (`<name>.json`), required the fixture names and the command names to be
equal sets, and undid and redid every command against `world_hash`. The test collects `request.cmd` from each
fixture instead, allows several fixtures per command, compares snapshots, and checks undo and redo only for
eligible mutations, as D8(c) now says.

Amended 2026-12-22 (#333): the fixtures run as four CTest cases, `command_catalogue - every fixture answers as
expected and every mutation round trips through undo and redo - part N of 4` (N = 1 to 4), so each part has its own
timeout. Part N takes every fourth fixture in name order, starting at the Nth, which spreads related commands across
the parts. Each fixture is still a subcase with a fresh editor and every check above, and together the parts run every
fixture once. A targeted run selects all four by their shared prefix, such as
`ctest -R "command_catalogue - every fixture"`.

### 3.8 CMake integration (`cmake/ConjureTesting.cmake`)

```cmake
conjure_add_test_module(<module> SOURCES <files> [DEPS <targets>] [ENGINE] [LINK_ENGINE_SHARED]
                        [LABELS <labels>] [TIMEOUT <s>])
# -> conjure_<module>_tests from SOURCES + test_main.cpp + tracked_global_new.cpp, linking conjure::<module>,
#    conjure::test_support (+ conjure::test_support_engine with ENGINE), conjure::platform_defines,
#    conjure::warnings, conjure::sanitizers. Defs CONJURE_TEST_REPO_ASSET_ROOT, CONJURE_TEST_OUTPUT_ROOT.
#    LINK_ENGINE_SHARED links conjure::shared (the umbrella shared library of 07_modules.md D1) instead of the
#    static conjure::<module>; used by modules, engine, editor and integration tests (R16/R17).
#    doctest_discover_tests(<target> TEST_PREFIX "<module>." EXTRA_ARGS --conjure-isolated
#        WORKING_DIRECTORY ${PROJECT_BINARY_DIR}/bin
#        PROPERTIES LABELS "unit;<module>;<labels>" TIMEOUT <s, default 120> SKIP_RETURN_CODE 77)
conjure_add_test_executable(<name> SOURCES <files> [DEPS <targets>] [FOLDER <folder>] [LINK_ENGINE_SHARED])
#                                   # the executable half of conjure_add_test_module, never registered with CTest
conjure_header_check(<target> [INCLUDE_ROOT <dir>])  # one TU per public header, compiled with the module's flags
```

`tests/benchmarks/CMakeLists.txt` adds one `add_test` per scenario, `benchmark.<scenario>`, labelled `benchmark`
and the scenario's module (plus `scripting` and `dotnet` for the scripted ones). `tests/golden/CMakeLists.txt`
builds `conjure_golden_tests` in every build that has the renderer and `conjure::test_support_engine`, so a change
that breaks it shows there. With `CONJURE_TEST_GOLDEN_IMAGES` ON it calls
`conjure_add_test_module(golden ENGINE ... LABELS golden TIMEOUT 600)`, so each case is a CTest entry labelled
`unit;golden`; with the option OFF it builds the same program through `conjure_add_test_executable`, and no job runs
or skips a golden case. It links the engine statically, not through `LINK_ENGINE_SHARED`: it loads no plugin, and
`memory_guard` keeps counting the fixtures' allocations.

Options: `CONJURE_TEST_GOLDEN_IMAGES` (OFF; it registers the golden cases, the executable is built either way),
`CONJURE_ENABLE_TSAN` (OFF, exclusive with ASan). `CMakePresets.json`: the hidden `base-test` preset gains
`"filter": { "exclude": { "label": "benchmark|golden|kit_visual|ui_visual|downloaded|slow|process" } }`; a hidden
`nightly-test` excludes only `benchmark|kit_visual|ui_visual` (`ui_visual` since U1, amended 2026-12-16). No test preset
selects `golden`: the nightly golden jobs run `ctest --test-dir build/<preset> -L golden` (7.3).
`third_party/CMakeLists.txt` includes `${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake`.

ThreadSanitizer covers the whole build (amended 2026-12-22, #304, #305). `CONJURE_ENABLE_TSAN` sets
`-fsanitize=thread -fno-omit-frame-pointer` and the link flag for the directory tree (`add_compile_options`,
`add_link_options`) and not on `conjure::sanitizers`, so every target is instrumented, third-party ones included; ASan
and UBSan stay on `conjure::sanitizers`. ThreadSanitizer decides which accesses are ordered from the synchronisation it
watches. A library built without it hides its atomics and semaphores while its `memcpy` and pthread calls are still
intercepted, and a Debug build can link its header-inline functions from instrumented objects, so it reported races that
were not there: Jolt's job dependencies and temp allocator, and libjxl's group border hand-off. `ConjureSanitizers` must
therefore be included before the first `add_subdirectory()`, or the targets of that directory would be left out;
included later, it stops the configure with a fatal error that names the directory. With Clang the file also passes
`cmake/tsan_ignorelist.txt` as `-fsanitize-ignorelist` (7.3). GCC refuses that option, so a GCC ThreadSanitizer build
has no such list and reports what it covers.

---

## 4. Public API

All signatures follow `docs/CODE_STYLE.cpp`. Key members only; one `.cpp` per header. Classes shown
with only a `public:` section, or described in prose, keep their private state in the `.h` as usual.

### 4.1 `conjure/testing/doctest.h` and `approx.h`

```cpp
#pragma once

// The only place doctest is included. Tests never include <doctest/doctest.h> directly.
#define DOCTEST_CONFIG_SUPER_FAST_ASSERTS
#define DOCTEST_CONFIG_USE_STD_HEADERS
#include "conjure/core/result.h"
#include <doctest/doctest.h>

// Result helpers. CONJURE_REQUIRE_OK stops the case; CONJURE_CHECK_OK continues;
// CONJURE_CHECK_ERROR(expression, errorCode) checks for one specific error code.
#define CONJURE_REQUIRE_OK(expression) \
    REQUIRE_MESSAGE((expression).has_value(), conjure::testing::describe_error((expression)))
#define CONJURE_CHECK_OK(expression) \
    CHECK_MESSAGE((expression).has_value(), conjure::testing::describe_error((expression)))

// Pointer helper for a case that goes on to use a nullable result (a find(), an asset's get()). It evaluates the
// expression once and yields a reference to the pointee (const kept). A null pointer fails the case at the caller's
// file and line, with the expression's text, and ends it as a failed REQUIRE does. The end is a call the compiler
// knows never returns, so GCC's -Wnull-dereference sees the dereference on the non-null path only, which a
// REQUIRE(pointer != nullptr) before the use cannot show it. It also ends the case from inside CHECK(...), because
// DOCTEST_CONFIG_SUPER_FAST_ASSERTS leaves doctest's assertions without a try/catch. Never use it inside
// CHECK_NOTHROW or CHECK_THROWS*: they catch the exception that ends the case and report it as their own result.
#define CONJURE_REQUIRE_NOT_NULL(expression) \
    conjure::testing::require_not_null((expression), #expression, __FILE__, __LINE__)

// Precondition guard; see section 3.2.
#define CONJURE_TEST_REQUIRE(preconditionValue) \
    if (!conjure::testing::require_precondition((preconditionValue), __FILE__, __LINE__)) { return; }

namespace conjure::testing {

    // True when the precondition holds; otherwise exits 77 in an isolated process or returns false.
    [[nodiscard]] bool require_precondition(precondition value, const char *file, uint32_t line);

    [[nodiscard]] const test_environment &environment() noexcept;

    constexpr float EPSILON = 1.0e-5f;

    [[nodiscard]] bool approx_equal(const math::vec3 &left, const math::vec3 &right, float epsilon = EPSILON) noexcept;
    [[nodiscard]] bool approx_equal(const math::quat &left, const math::quat &right, float epsilon = EPSILON) noexcept;
    [[nodiscard]] bool approx_equal(const math::mat4 &left, const math::mat4 &right, float epsilon = EPSILON) noexcept;
    [[nodiscard]] bool approx_equal(const math::aabb &left, const math::aabb &right, float epsilon = EPSILON) noexcept;
}

#define CONJURE_CHECK_APPROX(actual, expected) CHECK(conjure::testing::approx_equal((actual), (expected)))

// doctest::StringMaker specialisations for math::vec3, math::quat, core::uuid, core::error and
// ecs::entity so failed CHECKs print readable values. Quaternions q and -q compare equal.
```

### 4.2 `conjure/testing/log_capture.h` and `assert_capture.h`

```cpp
namespace conjure::testing {

    class log_capture {
        private:
            std::vector<captured_log_entry> mEntries = {};
            std::array<uint32_t, 5> mCountsPerLevel = {};
            mutable std::mutex mMutex = {};              // job threads log too
            std::shared_ptr<core::log_sink> mSink = nullptr;   // log::add_sink / log::remove_sink
            bool mErrorsAllowed = false;

        public:
            log_capture();
            ~log_capture();                              // CHECKs that no ERROR was logged unless allowed

        public:
            [[nodiscard]] bool contains(core::log_level level, std::string_view substring) const;
            [[nodiscard]] uint32_t count(core::log_level level) const noexcept;
            [[nodiscard]] std::vector<captured_log_entry> entries() const;
            void allow_errors() noexcept;                // suppresses the destructor check; then assert contains()
            void clear();
    };

    // Turns a fatal CONJURE_ASSERT into a recorded failure; never unwinds. Code under test must early-out.
    class expect_assert {
        public:
            expect_assert();
            ~expect_assert();                            // restores the previous handler

        public:
            [[nodiscard]] uint32_t count() const noexcept;
            [[nodiscard]] std::span<const asserted_failure> failures() const noexcept;
    };

    // n where asserts are compiled in, 0 in Distribution: a count of CONJURE_ASSERT or CONJURE_VERIFY asserts
    // compares with it (CONJURE_FATAL_ASSERT stays in Distribution).
    [[nodiscard]] constexpr uint32_t expected_asserts(uint32_t n) noexcept;
}

// In Distribution, where asserts are compiled out, the statement is compiled but never run and nothing is checked.
#define CONJURE_CHECK_ASSERTS(statement) \
    do { conjure::testing::expect_assert guard = {}; statement; CHECK(guard.count() == 1); } while (false)
```

### 4.3 `conjure/testing/memory_guard.h`, `allocation_scope.h`, `temp_directory.h`, `test_assets.h`

- `class memory_guard` (members `memory_snapshot mBaseline`, `bool mChecked`): constructor snapshots;
  `void check()` CHECKs that allocations minus frees since the baseline is zero; `void reset_baseline()
  noexcept`; the destructor calls `check()` if it has not been called.
- `class allocation_scope`: `[[nodiscard]] uint64_t allocation_count() const noexcept`,
  `[[nodiscard]] uint64_t allocated_bytes() const noexcept`, `void reset() noexcept`.
- `class temp_directory`: the constructor creates a unique, empty directory under the environment's temporary root
  (`<build>/test_tmp/<executable>`, or `<system temp>/conjure/test_tmp` when no environment is installed), named
  by 8 hex digits of a fresh uuid, or `<prefix>_<8 hex digits>` through `temp_directory(std::string_view prefix)`;
  a name another instance or test process holds is never reused, and the short name keeps deep Windows checkouts
  under `MAX_PATH` (amended 2026-12-11). The destructor removes it recursively (WARN on failure);
  `[[nodiscard]] const std::filesystem::path &path() const noexcept`,
  `[[nodiscard]] std::filesystem::path file(std::string_view name) const`,
  `[[nodiscard]] core::result<void> write_text(std::string_view name, std::string_view text) const`.
- `class leaked_library_directory` (also `temp_directory.h`): a unique, empty directory `p<pid>_<8 hex digits>` under
  `<temporary root>/leaked_libraries/` (the root `temp_directory` uses) for a shared library a case leaves mapped
  until the process exits, through `core::dynamic_library::leak()` or as a FAULTED module's binary;
  `[[nodiscard]] const std::filesystem::path &path() const noexcept`. Windows cannot delete a mapped file, so there
  the destructor's removal may fail and stays silent, and construction first removes what other processes left in
  `leaked_libraries/` (a library a live process maps is locked and stays), so at most one leftover directory per test
  program survives between runs and the cases that use it must not run in parallel copies of one test program.
  Elsewhere the destructor removes the directory. (amended 2026-12-11, code sweep A14-2)
- Free functions `[[nodiscard]] std::filesystem::path repo_asset(std::string_view relativePath)` and
  `downloaded_asset(std::string_view relativePath)` resolve under `tests/assets` and `tests/.downloaded`.

```cpp
#define CONJURE_CHECK_NO_ALLOCATIONS(statement) \
    do { conjure::testing::allocation_scope scope = {}; statement; CHECK(scope.allocation_count() == 0); } while (false)
```

### 4.4 `conjure/testing/headless_engine.h` (engine library)

```cpp
namespace conjure::testing {

    class headless_engine {
        private:
            headless_engine_options mOptions = {};
            log_capture mLogCapture = {};
            memory_guard mMemoryGuard = {};
            std::unique_ptr<engine::application> mApplication = nullptr;
            platform::null_backend *mPlatform = nullptr;        // owned by the application
            rhi::null_device *mRhiDevice = nullptr;
            audio::null_backend *mAudioBackend = nullptr;
            input_script mInputScript = {};
            uint64_t mFrameIndex = 0;

        public:
            headless_engine();
            explicit headless_engine(const headless_engine_options &options);
            ~headless_engine();

        public:
            // load_scene takes a project-relative path or a uuid; both loaders run zero frames.
            [[nodiscard]] core::result<scene::scene_handle> load_scene(std::string_view pathOrUuid);
            [[nodiscard]] core::result<scene::scene_handle> load_scene_json(std::string_view sceneJson);
            void step_frames(uint32_t frameCount);
            void step_frames(uint32_t frameCount, double deltaSeconds);
            void step_seconds(double seconds);

            [[nodiscard]] engine::application &application() noexcept;
            [[nodiscard]] ecs::world &world() noexcept;
            [[nodiscard]] scene::scene_manager &scenes() noexcept;
            [[nodiscard]] input_script &input() noexcept;
            // All zero while the renderer is off and on a software device, which keeps no null-device record.
            [[nodiscard]] const rhi::null_device_stats &rhi_stats() const noexcept;
            // engine::application::read_back_offscreen: the latest camera picture, offscreenWidth x offscreenHeight,
            // RGBA8, offscreenDebugView applied. UNSUPPORTED without the renderer, engine_error::NOT_AVAILABLE
            // without a target (renderer off, null device, 0 x 0), INVALID_STATE before a camera drew into it.
            [[nodiscard]] core::result<core::image> read_back_offscreen();
            [[nodiscard]] const audio::null_backend_stats &audio_stats() const noexcept;
            [[nodiscard]] const engine::diagnostics::check_registry &checks() const noexcept;
            [[nodiscard]] log_capture &logs() noexcept;
            [[nodiscard]] uint64_t frame_index() const noexcept;
            [[nodiscard]] uint64_t fixed_update_count() const noexcept;
            [[nodiscard]] uint64_t world_hash() const;
            [[nodiscard]] ecs::entity find_entity(std::string_view name) const;
    };
}
```

### 4.5 `conjure/testing/input_script.h` and `world_builder.h`

```cpp
namespace conjure::testing {

    class input_script {
        public:
            input_script();
            ~input_script();

        public:
            void key(uint64_t frame, platform::key key, platform::button_action action);
            void mouse_move(uint64_t frame, float x, float y);
            void mouse_button(uint64_t frame, platform::mouse_button button, platform::button_action action);
            void gamepad_button(uint64_t frame, uint32_t padIndex, platform::gamepad_button button);
            void gamepad_axis(uint64_t frame, uint32_t padIndex, platform::gamepad_axis axis, float value);
            [[nodiscard]] std::span<const platform::input_event> events_for(uint64_t frame) noexcept;
    };

    /// <summary>
    /// Spawns count entities in one archetype through the command buffer with one flush.
    /// </summary>
    template <typename... ComponentTypes>
    [[nodiscard]] std::vector<ecs::entity> spawn_many(
      ecs::world &world,
      uint32_t count,
      const ComponentTypes &...prototypes
    );
}
```

`world_builder.h` also declares `[[nodiscard]] std::vector<ecs::entity> spawn_hierarchy(scene::scene
&scene, const hierarchy_shape &shape)`, `[[nodiscard]] ecs::entity spawn_box_body(scene::scene &scene,
const math::vec3 &position, physics::motion_type motion)`, `[[nodiscard]] ecs::entity
spawn_script_entity(scene::scene &scene, std::string_view name, std::string_view scriptType)` and
`void mark_dirty_fraction(scene::scene &scene, std::span<const ecs::entity> entities, float fraction,
uint64_t seed)` (deterministic for a seed).

### 4.6 `conjure/testing/protocol_client.h` and `golden_image.h`

```cpp
namespace conjure::testing {

    class protocol_client {
        public:
            explicit protocol_client(std::unique_ptr<editor::protocol_transport> transport);
            ~protocol_client();

        public:
            [[nodiscard]] static core::result<protocol_client> connect_in_process(editor::protocol_server &server);   // loopback_transport
            // A TCP client presents the token of <project>/.conjure/ai_token, or of ai_token_inspect for a client
            // that only runs read_only commands, as args.token of a session.hello sent as its first request
            // (04 D23, D25).
            [[nodiscard]] static core::result<protocol_client> connect_tcp(uint16_t loopbackPort, std::string_view token);

            // Blocks until the response for this request arrives; streamed events are buffered.
            [[nodiscard]] core::result<core::json::document> send(
              std::string_view command,
              const core::json::document &params
            );
            [[nodiscard]] core::result<core::json::document> send_raw(std::string_view rawMessage);
            [[nodiscard]] std::span<const core::json::document> events() const noexcept;
            void clear_events();
    };
}
```

`class golden_image` has static functions only, all following 3.5: `[[nodiscard]] static core::result<core::image>
render_headless(const std::filesystem::path &scenePath, const golden_options &options)` renders on the software
adapter, `render_offscreen` (same signature) is `render_headless` behind the `CONJURE_TEST_GOLDEN_IMAGES` gate,
`[[nodiscard]] static std::string_view platform_backend_name() noexcept` is `"d3d12"` on Windows and `"vulkan"`
elsewhere (`platform_software_backend()` as a backend name), and `[[nodiscard]] static golden_result
compare(std::string_view sceneName, const core::image &actual, const golden_options &options)` measures against the
reference. `compare_images` (the pure comparison), `make_diff`, `reference_path` and `output_directory` are its parts.

### 4.7 `conjure/bench/benchmark.h`

`class bench_context` (`explicit bench_context(const bench_options &options)`): `void
set_items(uint64_t itemsPerIteration) noexcept`, `[[nodiscard]] uint32_t entity_count() const noexcept`,
`template <typename Body> void measure(Body &&body)` (warm-up untimed, then measured iterations timed
with `steady_clock` and allocation counting), `[[nodiscard]] std::span<const double>
samples_milliseconds() const noexcept`, `[[nodiscard]] uint64_t max_allocations_per_iteration() const
noexcept`. `using bench_function = void (*)(bench_context &context);`. `CONJURE_BENCHMARK(name)`
defines a static `bench_function` and registers a `bench_descriptor { std::string_view name;
bench_function function; }` with the process-wide `bench_registry` (`add`, `descriptors`).
`bench_runner` (`load_thresholds`, `run`, `run_all`, `write_json`, static `summarise(name, samples,
maxAllocations, threshold)`) implements 3.6. Command line:
`conjure_benchmarks [--class desktop|ci] [--enforce] [--filter <glob>] [--out <file>] [--threads N]`.

---

## 5. Doctest conventions and per-module coverage

### 5.1 Conventions (add to CONVENTIONS section 6)

- `tests/<module>/test_<name>.cpp` mirrors `engine/include/conjure/<module>/<name>.h` one-to-one (a
  header without a test file fails `check_style.py --tests-mirror-headers`); each file opens with
  `#include "conjure/testing/doctest.h"` and `TEST_SUITE("<module>/<name>")`.
- `TEST_CASE("<type> - <behaviour in plain English>")`, unique within the executable (D1 needs it),
  e.g. `"slot_map - erase invalidates the handle generation"`. Variants are `SUBCASE`s, never copies.
  Loops use `CAPTURE(index)`.
  Nest dependent groups. Two groups in succession run independently and a failing `REQUIRE` between them
  can prevent the next branch from running. The runner reports `repeated the same subcase path`.
- Name tags, filterable with `-tce` when running an executable directly: `[slow]` (> 1 s),
  `[parallel]` (asserts on multi-worker behaviour), `[scripting]`, `[window]` (needs a real GLFW
  window; guarded by `CONJURE_TEST_REQUIRE(precondition::REAL_WINDOW)`), `[timing]` (measures real sleeps on the
  steady clock). The tag-label side file of the case's directory (today only `tests/core/time/CMakeLists.txt`'s, as
  the side files of `tests/integration` and `tests/editor` label `[slow]`) gives a `[timing]` case the CTest label
  `timing` and `RUN_SERIAL`, so no other case runs beside it and takes the cores its wake-ups need. No preset excludes
  the label, so the case runs in the default CI set. Its one case, the F230 regression of
  `tests/core/time/test_clock.cpp` (`sleep_until` overshoots by under 1.5 ms at the median of 50 sleeps), catches the
  old Windows code, which slept through `std::this_thread::sleep_for`, only while the system timer runs at its
  default 15.6 ms tick: while another process holds the resolution raised, the old code wakes on time as well. An
  old-versus-new comparison therefore records the system timer resolution beside its figures. (amended 2026-12-11,
  code sweep F230)
- `REQUIRE` only when continuing would dereference an invalid result; `CHECK` otherwise. Floats use
  `doctest::Approx` or `CONJURE_CHECK_APPROX`. Every fixture is a local in the case body
  (`TEST_CASE_FIXTURE` allowed; fixture inheritance not).
- Forbidden in tests: `sleep_for`, real clock reads (a standard clock's `now()`, `core::stopwatch`,
  `core::default_clock()`; amended 2026-12-22, #346), `std::thread`, randomness not derived from
  `environment().seed`, file I/O outside `temp_directory`, third-party headers (test through the
  public API), absolute paths, reading environment variables (only `test_main` does). A case of code that looks at a
  variable the system or a compiler sets, such as `PATH` or `INCLUDE`, may change it for its own process: it reads the
  old value only to put it back, does both through one object, and changes it before it starts an editor or any other
  thread (amended 2026-12-29). The sanctioned exceptions to the
  wall-clock rule are the steady-clock cases of `test_clock.cpp`, which test that clock itself (amended 2026-12-11, code
  sweep F230), and a case that tests a function taking a steady-clock deadline (`job_system::wait_until`), which may
  read that clock to build the deadline, also through `testing::far_deadline()` in `tests/core/jobs/jobs_test_support.h`
  (amended 2026-12-22, code sweep F584). `tools/check_style.py` reports every such read; a file with a real need, these
  included, has an entry with its reason in `tools/style_exceptions.json`. A performance budget belongs to a benchmark
  scenario (7.1), whose thresholds the nightly `benchmarks-ci-class` job enforces, not to a unit test's check. The
  10,000-script lifecycle case and the headless engine's start-up ceiling moved there (amended 2026-12-22, #346).
- `* doctest::skip()` requires a comment with the tracking issue; `[scripting]` cases carry
  `* doctest::timeout(60)`.
- Every public type: construction/destruction, happy path, failure path (each `error_code` a
  `result` function can return), edge cases (empty, max, invalid or stale handle). Every bug fix adds
  `TEST_CASE("regression - <issue id> <summary>")`.

### 5.2 Required coverage per module (file names are mandatory; cases are the minimum)

| Module | Files in `tests/<module>/` | Must assert (beyond the universal four) |
|---|---|---|
| core | `test_result`, `test_assert`, `test_log`, `test_uuid`, `test_string_utils`, `test_hash`, `test_string_id`, `test_clock`, `test_arena`, `test_pool`, `test_frame_allocator`, `test_slot_map`, `test_stable_vector`, `test_small_vector`, `test_jobs` `[parallel]`, `test_parallel_for` `[parallel]`, `test_delegate`, `test_event_bus`, `test_vfs`, `test_json`, `test_reflection`, `test_math`, `test_memory` | uuid 1M unique + round-trip; `string_id` collision-free over the test corpus; slot_map stale handle rejected, iteration stable under erase; allocators: alignment, reset, overflow -> error, live count returns to baseline; jobs: 10,000 tiny jobs all run exactly once, nested jobs, shutdown with queued jobs, `parallel_for` with 0 and 8 workers gives identical output; json round-trips every value type, malformed input -> error never assert, canonical output sorted and stable; reflection enumerates fields with offsets; math: transform compose/decompose, frustum/aabb, ray. Allocation-free: `parallel_for` dispatch, `slot_map` lookup, `string_id` compare. |
| ecs | `test_entity`, `test_world`, `test_archetype`, `test_component_registry`, `test_query`, `test_command_buffer`, `test_scheduler` `[parallel]`, `test_world_hash` | generation increments on destroy and wraps safely; add/remove moves between archetypes preserving bytes; query over 10,000 visits each once; with/without/changed filters; structural changes during iteration deferred and applied in order; disjoint-write systems run concurrently and give the same `world_hash` as inline over 100 runs; duplicate registration -> error; `world_hash` independent of archetype creation order, one float bit flips it. Allocation-free: query iteration, `get<T>`, command buffer record within capacity. |
| platform | `test_null_backend`, `test_input_state`, `test_window_events`, `test_backend_selection`, `test_backend_conformance` | injected key is `pressed` for exactly one frame then `held`; resize delivered; unknown backend name -> error; `TEST_CASE_TEMPLATE` conformance over backend factories (null always, glfw `[window]`). |
| rhi | `test_null_device`, `test_shader_library`, `test_resource_helpers`, `test_swapchain_null`, `test_backend_selection` | null device counts buffer/texture creations, command list submissions, draws, dispatches and records pass names; shader library reports missing permutation as error. |
| assets | `test_asset_database`, `test_meta_files`, `test_asset_ref`, `test_async_loading`, `test_importer_registry`, `test_file_watcher`, `test_asset_pack` | uuid stable across re-scan; meta create/upgrade; missing file -> error state not crash; async load completes within N job pumps; null watcher with injected events; pack cook + read-back byte-identical. |
| audio | `test_null_backend`, `test_clip`, `test_decoder`, `test_source_listener`, `test_mix_groups`, `test_spatialisation` | `tests/audio/wav_builder.h` generates WAV input. `test_decoder` reads the committed `tone.ogg`, `tone.mp3` and `tone.flac` from `tests/assets/audio/`. Playback records clip and gain in stats. Check attenuation at zero and maximum distance and the combined group gain. |
| modules | `test_module_manifest`, `test_module_version`, `test_module_abi`, `test_module_registrar`, `test_module_resolver`, `test_module_manager_static`, `test_module_manager_shared`, `test_module_reload`, `test_dynamic_library` | Discover and load `module_alpha` from `tests/modules/fixtures/`. Check ABI and version mismatches and clean unload. The `sample_plugin` integration case in 6.1 exercises the component and its system. The CTest `modules.abi_header_list_complete` compares the files under `engine/include/` with the inputs of the ABI header hash, less the folders of modules the configure left out: each of `audio`, `bindings`, `engine`, `physics`, `renderer`, `rhi`, `scene` and `scripting` without its target, and `editor` without `editor_core` or else `editor/ui` without `editor_ui` (07 3.8). |
| scene | `test_hierarchy`, `test_transform_propagation`, `test_name_tag_layer`, `test_prefab`, `test_scene_serialisation`, `test_scene_manager` | reparent keeps world transform, cycles rejected; dirty propagation touches only the subtree and is allocation-free at 10,000; prefab instantiate/override/nested; save -> load -> save byte-identical, unknown component -> WARN not failure; additive load keeps existing entities. |
| renderer | `test_render_graph`, `test_render_scene`, `test_mesh_asset`, `test_material_asset`, `test_gltf_importer`, `test_camera`, `test_cascade_builder`, `test_gtao_reference`, `test_tonemap_reference`, `test_sprite_batch`, `test_debug_draw`, `test_imgui_renderer`, `test_renderer_null_frame` | Check graph cycles, pass order and culling, allocation-free extraction of 10,000 mesh renderers, monotonic cascade splits, IBL LUT dimensions, ambient occlusion, ACES/Reinhard/AgX reference values, sprite batch counts and the null frame's passes and draw count. `tests/renderer/gltf_test_builder.h` generates glTF inputs for mesh, material, node and malformed-input cases. |
| physics | `test_physics_world`, `test_rigid_body`, `test_colliders`, `test_character_controller`, `test_layers`, `test_queries`, `test_fixed_step`, `test_contact_events`, `test_component_sync` | free fall analytic after 60 steps; box rests within 1 cm; layer matrix prevents contact; raycast/shape hit distances; interpolation alpha 0.5 is the midpoint; enter/stay/exit each emitted exactly once into the `physics_world::contact_events()` span (no ECS event queue, R6/R62), ordered by body id pair; Jolt allocations visible to `allocation_scope`. |
| scripting | `test_host` `[scripting]`, `test_assembly_load`, `test_function_tables`, `test_script_component`, `test_serialised_fields`, `test_hot_reload`, `test_batched_update`, `test_managed_exceptions` | host starts/stops cleanly, missing runtime -> error; `Conjure.TestScripts` loads in a collectible ALC and unloads; every function table slot non-null; hot reload preserves a `[Serialized] int`; a throwing `OnUpdate` logs ERROR per fault, the third consecutive fault disables that callback (`allow_errors()` then assert the count), and the engine continues (`03_scripting.md` D11; R28); 10,000 scripts updated in one managed call. |
| engine | `test_application`, `test_layer_stack`, `test_engine_loop`, `test_project`, `test_export`, `test_headless_mode`, `test_component_sync`, `test_check_registry` | 600 frames at 1/60 -> 600 fixed updates; one frame at 0.1 s -> 6; time scale and pause; project file round-trip; `engine::export_pipeline` into `temp_directory` produces a folder that an `application` built from `--project <dir> --headless --frames 60` boots with exit 0 (R21). |
| bindings | `test_binding_tables`, `test_entity_bindings`, `test_transform_bindings`, `test_input_bindings`, `test_physics_bindings`, `test_audio_bindings`, `test_prefab_scene_bindings`, `test_logging_bindings`, `test_diagnostics_bindings`, `test_dod_span_bindings`, `test_call_counters` | generated C# manifest equals native table (names, arity, hashes); a span over 1,000 transforms stays valid for the whole query scope because structural requests made inside the scope are deferred to `query_end` (R5), and a span escaping the scope is a compile error; every counter increments when its thunk runs. |
| editor | `test_command_protocol`, `test_command_catalogue`, `test_undo_redo`, `test_tcp_transport`, `test_stdin_transport`, `test_event_stream`, `test_headless_runner`, `test_protocol_robustness`, `test_query_schemas`, `test_selection`, `test_inspector_model`, `test_panels_headless`, `test_editor_process` | section 6.3; panels build an ImGui frame on the null device without asserting. |
| runtime | `test_runtime_boot`, `test_missing_project` | boots an exported folder headless for 60 frames, exit 0; missing `project.json` -> exit 2. |

### 5.3 Managed code, tested through the native cases

Amended 2026-12-23 (code sweep F196, F669): 03 section 10 and 15 section 10 planned a pure-managed
`Conjure.Managed.Tests` project (xunit). It does not exist and stays out of scope for v1 (12): no managed project
restores packages, and the native cases already run the real runtime. Managed code is tested instead by `[dotnet]`
doctest cases, which load `managed/Conjure.TestScripts` into the real runtime and compare the C# results with the native
side, and by two CTest checks. The planned cases map to them as follows. A case marked partly or not covered is a known
gap.

| Planned case | Covered by | Note |
|---|---|---|
| `FieldBlobRoundTrip` | "inspector - every field kind round trips through the live instance [dotnet]" |  |
| `ClassDiscoveryFieldRules` | "dotnet_script_host - loading the test scripts registers classes and fields [dotnet]"; "dotnet_script_host - the test scripts run code that uses C# 14 [dotnet]" (compiler-generated fields) | partly: public, `[SerializeField]` private, plain private and compiler-generated fields; no case checks that `static`, `readonly`, `const` and `[NonSerialized]` fields are left out, or covers an abstract or generic class |
| `OverrideDetectionCallbackMask` | the same case; "script collisions - events reach only the overriding callbacks [dotnet]" |  |
| `InstanceTableSlotReuse` | not covered | slot reuse is tested on the native null host only |
| `PhaseListSwapRemove` | not covered | no case removes an instance from the middle of a phase list |
| `NameHashMatchesNativeVectors` | "bindings_managed - NameHash hashes UTF-8 bytes like native [dotnet]" | multi-byte UTF-8, short and 257 bytes (past the 256-byte stack buffer), against the native hash of the same text; the fixed vectors are native ("script_name_hash - is the FNV-1a 64 of the UTF-8 name") |
| `GameAlcResolvesConjureManagedToSdkAssembly` | "dotnet_script_host - Conjure.Managed is shared with the game context [dotnet]" | partly: the outcome only; no case puts a stray copy beside the game assembly |
| `GameAlcUnloadsWhenUnreferenced` | "hot reload - reloading twice collects the retired load contexts [dotnet]" |  |
| `GuardDisablesAfterThreeConsecutive` | "script exceptions - a throwing update is disabled after three faults [dotnet]" |  |
| `InputBlockBitReads` | "script lifecycle - Time and Input read the shared frame block [dotnet]" |  |
| `NativeApiLayoutHashMatchesGenerated` | "dotnet_script_host - initialises the real runtime and completes the handshake [dotnet]"; CTest `conjure_scripting_api_generated_up_to_date` |  |
| `BindingRecordSizesMatchDocumented` | "bindings_managed - the C# records and NativeFunction match the native layouts [dotnet]"; "ABI records - sizes match 15_bindings.md 2.4" | `CreateRequest`, `ChunkViewData` and `QueryScope` are checked by field offsets only |
| `Utf8MarshalRoundTripAndRetry` | "regression - code sweep OWN-TAG: Entity.Tag reads and writes the text, TagId keeps the hash [dotnet]" | a 1,025-byte tag takes the second read; a second answer shorter than the first is not tested |
| `NativeCheckMapsEveryStatus` | "bindings_managed - every status maps to its exception type [dotnet]"; "dotnet_script_host - the UI statuses map to the UI exceptions [dotnet]" | partly: several statuses, not every one |
| `LayoutHashMatchesNativeVectors` | "bindings_managed - every [NativeStruct] mirror hashes like its registered native struct [dotnet]" | against the live native `type_info`, not stored vectors; `tests/bindings/data/layout_hash_vectors.json` was never written |
| `FieldNameMappingPascalToCamel` | "dod query - an [EcsComponent] struct becomes a dynamic component [dotnet]" | `Value` and `Bonus` register as `value` and `bonus` |
| `SpanCannotEscapeQueryScope` | CTest `managed.scoped_query_span_cannot_return` | an explicitly `scoped` span only (03 3.9) |
| `AssetIdCanonicalString` | "bindings_managed - AssetId.TryParse accepts UUIDs and clears bad input [dotnet]" | both spellings and upper case; malformed input leaves the null id |
| `NativeFunctionEnumMatchesManifest` | the records case above (the count and the last member); CTest `conjure_scripting_api_generated_up_to_date` | names and order hold through the generated files |

"bindings_managed - JsonText preserves escaped tooltip text [dotnet]" covers what no plan named: a `[Tooltip]` holding a
quote, a backslash, a newline and a control character reaches the native side unchanged. The three `bindings_managed`
cases on AssetId, NameHash and JsonText drive `BindingHelperProbe` (`managed/Conjure.TestScripts/BindingProbes.cs`).
`managed.scoped_query_span_cannot_return` (labels `managed`, `bindings`, `dotnet`) builds `tests/bindings/ScopedSpan.cs`
from the game template twice, from the checkout root so the checkout's SDK choice applies, offline: the control must
build, and the copy that returns a `scoped` column must fail with CS8352. A plain span from `ChunkView.Get` can still
outlive its query, because disposing the query gives the compiler no lifetime to check.

---

## 6. Integration, golden and AI protocol tests

### 6.1 Integration (`tests/integration/`, `conjure_integration_tests`, label `integration`)

Pattern: `headless_engine` -> `load_scene` -> `step_frames(N)` -> assert state. One file per
scenario, one case per file (so one CTest entry each).

| File | Scenario and assertions |
|---|---|
| `test_headless_frames.cpp` | empty project, 600 frames: `frame_index()==600`, `fixed_update_count()==600`, 600 rhi submissions, zero ERROR. |
| `test_scene_roundtrip.cpp` | `assets/scenes/roundtrip.scene.json` load -> save -> byte-identical; programmatic scene -> save -> load -> equal `world_hash`. |
| `test_hierarchy_propagation.cpp` | depth-8 chain, move root, 1 frame: leaf world position offset exactly; 10,000-entity hierarchy frame allocation-free after frame 2. |
| `test_physics_stack.cpp` | 10 stacked boxes over a static plane, 180 frames: settled, top box y within 1 cm of analytic, sleeping bodies > 0. |
| `test_prefab_spawn_destroy.cpp` | spawn `crate.prefab.json` 100x + destroy 100x per frame for 300 frames: entity count stable, handles invalid after destroy, zero per-frame allocations after frame 10. |
| `test_scene_switch.cpp` | load A, additive B, unload A, reload A: A handles invalid, B intact, world empty after both unload, memory clean. |
| `test_module_plugin.cpp` | load `sample_plugin`, entities with `plugin_counter` update 60 frames, unload: component gone, no ERROR. `posting_plugin`, in a module root of its own, queues tasks on both main-thread queues as it activates and as it deactivates: unloading it in a running session drops its tasks alone, a full reload drops the closed library's tasks and runs the new library's, and a managed-only reload keeps and runs every task. `failing_entry_plugin`'s entry queues tasks and fails: they go before the library of the failed load closes, while the tasks of a plugin that stays loaded and of the host stay queued and run (amended 2026-12-23, #354). |
| `test_determinism.cpp` | (a) same options, two runs of 300 frames of `assets/scenes/determinism.scene.json` (physics + scripting off) -> identical per-frame hash sequences; (b) threads 0, 2, 8 -> identical sequences with physics disabled; (c) physics enabled, same thread count, two runs -> identical. The scene spawns only from EXCLUSIVE / MAIN_THREAD systems and command buffers flushed in grain order, because entity id *values* reserved inside PARALLEL grains are not stable across worker counts (`01_ecs.md` 3.5; R41). |
| `test_script_lifecycle.cpp` `[scripting]` | `LifecycleProbe` entity, 10 frames, destroy: checks `script.on_create`, `script.update_count==10`, `script.on_destroy`. "one update phase runs 10k instances": 10,000 `Mover` instances, a warm-up and one `UPDATE` phase, checking the live instances and their update count; its time is `scripting.update_10k`'s (7.1), not a gate here (amended 2026-12-22, #346). |
| `test_hot_reload.cpp` `[scripting]` | rebuild `Conjure.TestScripts` variant B into a temp dir, trigger reload: `[Serialized]` field preserved, removed type -> component disabled with WARN. |
| `test_ai_protocol_e2e.cpp` | `headless_runner::parse_command_file` reads the requests from `tests/editor/data/commands/build_grid_sweeper.json`. `run_requests` builds Grid Sweeper. Reopening the saved scene must reproduce the same serialised text, since entity generations can change on reload. |
| `test_stress_sample.cpp` `[slow]` | `samples/stress_test/commands/build_stress_test.json` replayed in process over a staged copy through `testing::replay_stress_sample` (a headless editor with a 30 s timeout for an asynchronous reply): every request succeeds and the editor's scene holds 10,004 entities. The saved scene boots as the project's startup scene (physics on with sleeping off in its `stress_test.cnjr`, the renderer on the null device) and holds, before any frame, 10,000 root DYNAMIC boxes with a 0.5 m box collider and the committed cube mesh at exactly the authored 100 x 100 grid positions (2 m cells), one STATIC ground with half extents (110, 0.5, 110), 10,001 mesh renderers, one main camera and one directional light. Once the cube mesh has loaded, 120 frames: 10,001 bodies with 10,000 active, no box sleeping, every box at y in [0.49, 0.51] and within 0.01 m of its authored x and z; zero ERROR; no timing (7.1). Built where `editor_core`, physics and the renderer are (it requires the renderer on); labelled `unit;integration;slow` through `tests/integration`'s tag-label side file (as in `tests/editor`), so only the nightly presets run it. |

`tests/downloaded/` (`conjure_downloaded_tests`, label `downloaded`, every case starts with
`CONJURE_TEST_REQUIRE(precondition::DOWNLOADED_ASSETS)` and carries `[downloaded]` in its name; `ENGINE` +
`LINK_ENGINE_SHARED`, `TIMEOUT 900`). Both import files build their project with `stage_downloaded_asset_project`
(7.2), run it through `headless_engine` with `checkMemory = false` and compile where the renderer is built. The three
`feature_test` files stage the sample with `stage_sample_project` (7.2). The replay compiles where `editor_core`,
`scripting` and the sample plugin are, and the scene run where `scripting`, the bindings, the sample's `Game.dll`
target and the sample plugin are: each is guarded only on what its source needs to compile, so a tree that has those
but not the renderer, physics or audio the sample uses builds it and fails it at run time (the replay on the
components it cannot set, the scene run on its renderer `REQUIRE`, its component type lists and the script checks).
The export round trip compiles where `conjure_runtime` is built; it loads the sample with the renderer, physics,
audio and scripting off, so it needs none of them. The directory's tag-label side file gives each case tagged
`[slow]` (the export round trip and the two import scenarios) the labels `unit;downloaded;slow`, as the side files of
`tests/integration` and `tests/editor` do; the other cases are `unit;downloaded`. Every case keeps `downloaded`, so
`ctest -L downloaded --no-tests=error` runs them all, pull-request CI's `-L "downloaded|process"` step still runs
the `[slow]` ones, and no CI run gains or loses a case through the `slow` label.

| File | Scenario |
|---|---|
| `test_feature_test_scene.cpp` `[scripting]` | `samples/feature_test` staged with the downloaded assets, its built `Game.dll` and the sample plugin, in a `headless_engine` with the real CLR, the scripting bindings (`addSubsystems`), the renderer on the null device (`REQUIRE(renderer_enabled())`), physics and the null audio backend, 600 frames with scripted input: W tapped at frame 10 (released a frame later), the cursor at (400, 300) on frame 19 and moved by (32, 16) on frame 20, gamepad 0 connected with A tapped at frame 30. Then: zero ERROR; two type lists, each reported on its own: every registered component type that is neither `component_flags::EDITOR_HIDDEN` (the INTERNAL of D8a) nor `TRANSIENT` (the types the command file authors), and every `TRANSIENT` type that is not `EDITOR_HIDDEN` (the types the runtime adds), carried by an alive entity (D8a); every native entry `binding_exclusions.json` does not list called at least once, and no listed entry called (a called one is reachable: remove its exclusion), with the file read through `testing::binding_exclusions` and each broken rule failing the case (D8b; Distribution keeps no counters, so it prints a `MESSAGE` instead); `checks().all_passed()` with failed records printed (D8d); at least 120 distinct check names, not counting the informational records (`feature_test.complete`, `feature_test.call_counts`, `FieldZoo.path_lookups_not_supported` in a cooked project, `PluginProbe.sample_plugin_not_loaded` without the plugin, `FeatureChecklist.call_count` with the detail `no call counters in this build` in Distribution); `feature_test.complete` reported (the run reached frame 600) and `PluginProbe.sample_plugin_not_loaded` not (the plugin is staged). Its only skip is `DOWNLOADED_ASSETS`: a missing .NET runtime or `Game.dll` fails it. Timeout 300 s. |
| `test_feature_test_replay.cpp` | `commands/build_feature_test.json` replayed through a headless editor (the null script host, no `Game.dll`, the sample plugin staged, a dotnet that does not exist) over a staged copy of the sample that leaves out the files `commands/generated.json` lists under `compare` and keeps the two scene `.meta` files it lists under `pinned`: every request succeeds; every `compare` file is byte-equal to the committed one (a differing one is written below `test_output/conjure_downloaded_tests/feature_test_replay/` for review); the `pinned` files stay byte-equal and the two scene ids are their pinned ids; any other scene or prefab file, or `.meta` of one, in the replayed project's `assets` folder fails the case; `compare` and `pinned` may not share an entry; the committed and the replayed `feature_test` scene, each loaded into a fresh `headless_engine` (scripting off) and stepped one frame, have equal `world_hash` (the editor's live world reuses entity slots, so only fresh loads compare; D9). |
| `test_export_roundtrip.cpp` `[slow]` | R21 on the `feature_test` sample (here, not in `tests/integration`, because the sample needs the downloaded assets, D12): a copy staged with its downloaded assets (no `Game.dll`, no sample plugin) exported to a `temp_directory` through `engine::export_pipeline` with the runtime and its licence notices, no native module, no managed code and no shaders: the cooked `manifest.json` lists the startup scene, `sub_scene` (a script field and the sample's `assets.always_include`), the prefabs and the material that only script fields reach (#267), and as many entries as the report counts; the notices equal the build's byte for byte and are named in the report with no warning about them; the exported `conjure_runtime`, run as a process with `--project <dir> --headless --frames 60` (scripting off), exits 0 within 180 s and logs its 60-frame shutdown; the development and the exported project, each loaded headless for one frame (renderer, physics, audio and scripting off), hold as many entities and each registered component type on as many of them (a type a load does not register, such as the script component with scripting off or `plugin_counter` without the plugin, counts only through the unresolved-component carriers). Built where `conjure_runtime` is. |
| `test_gltf_damaged_helmet.cpp` `[slow]` | Khronos `DamagedHelmet.glb` scanned and imported at startup through the glTF importer: one node, one mesh of one submesh (14556 vertices, 46356 indices), one material (`Material_MR`) whose five texture slots name the file's five textures, each resident at 2048 x 2048 with a full mip chain in the colour space of its use (base colour and emissive sRGB; metallic-roughness, occlusion and normal linear); the five textures exceed one frame's `UPLOAD_BUDGET_BYTES_PER_FRAME`, so the null device takes the seven uploads (mesh, material, five textures) over several frames; five textures are created and the texture writes equal their mip counts. |
| `test_hdri_import.cpp` `[slow]` | 1k `kloofendal_48d_partly_cloudy_puresky` through the environment importer, whose default settings equal the `environment_bake_options` defaults: the sky (512) and prefiltered (128) cubemaps hold `ENVIRONMENT_MIP_COUNT` mips each, every texel a finite half in [0, 65504] and the sky not black; SH9 coefficients finite with positive irradiance from above; one upload on the null device in one frame (two cube textures, one write per face and mip). No pass names are checked. |

### 6.2 Golden (`tests/golden/`, `conjure_golden_tests`, label `golden`, off by default)

The golden project is `tests/golden/project/`: a `golden.cnjr` with scripting off and `assets/`. Its ten scenes
are committed as `assets/scenes/*.scene.json` with their `.meta` files; its meshes, materials, sprite texture and sky
are committed as `.meta` files only. `stage_project` copies the project into a `temp_directory` and generates every
payload beside its `.meta` file, then checks that each `.meta` has its payload and each payload its `.meta`.

`test_golden_scenes.cpp` holds one case per engine scene: `pbr_spheres`, `ibl_only`, `shadows_directional_cascades`,
`shadows_spot_point_soft`, `ssao_only` (AO debug view), `hdr_bloom_tonemap_aces`, `tonemap_reinhard`,
`tonemap_agx`, `sprites_2d_ortho`, `debug_draw` and `framed_hud` (#329: the scene of `hdr_bloom_tonemap_aces` with
`window.aspect_ratio` `"1:1"` and a HUD of plain shapes, whose files the case writes itself). Each case starts with
`CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER)` and renders through `golden_image::render_offscreen` at
640x360 (3.5). It loads its scene by the uuid the committed `.meta` fixes, so the scene manager loads every asset
the scene names before frame 1 and the picture never depends on how fast a job finishes a load. Before the image
comparison it checks the renderer's counts of the frame it read back: one view, the scene's meshes with none
skipped, its lights, sprites and environment, every mesh, material, sprite texture and environment the scene names
on the GPU, and, for `debug_draw`, the drawing system run in every settled frame. One more case, `golden_project`,
checks the staged project itself on the null device, with no software adapter: every committed `.meta` file (38 of
them) gets its generated payload, and that payload imports under the uuids the `.meta` file fixes.

`test_golden_selection.cpp` compares a single outlined cube with `selection_single`. It checks local edges
between touching objects and around cutouts against frames rendered in the same run. A missing edge can
fit inside the whole-image tolerance.

`test_golden_editor.cpp` adds two cases on the same software adapter; a build without the editor compiles it to
nothing.

- `imgui_frame`, built with the editor and Dear ImGui: one fixed Dear ImGui frame drawn by the renderer's
  `imgui_renderer` into a 640x360 RGBA8 sRGB texture on a software device, cleared to opaque black and read back.
  The case also checks the renderer's draw statistics and that no WARN was logged.
- `ai_screenshot`, built with `editor_core`: an in-process headless `editor_application` with `--offscreen`,
  `--software-adapter` and `--gpu-validation off`, the staged project trusted and a scratch user folder. It opens
  `scenes/pbr_spheres.scene.json`, pumps frames until every asset the scene names is on the GPU and then three more,
  and compares the 640x360 PNG that `view.screenshot` writes for the game camera. A headless editor whose
  `--offscreen` falls back to the null device answers `NOT_AVAILABLE` to `view.screenshot`. The case fails, never
  skips, when the editor logged that fallback.

The engine scenes render through the engine's own off-screen target: a headless application on a real backend with
`rendering.offscreenWidth` x `offscreenHeight` set has `renderer_subsystem` draw its camera views into an RGBA8 target
of that size, read back with `application::read_back_offscreen()`, and `rendering.preferSoftwareAdapter`
(`--software-adapter`) puts the device on WARP or a CPU Vulkan driver. Defaults from `golden_options`; `ssao_only`
and `shadows_*` use `channelTolerance = 8`, `maxMismatchFraction = 0.02`.

References are `reference/<name>/<backend>.jxl` for the fourteen cases above: `d3d12.jxl` rendered on WARP and
`vulkan.jxl` on Mesa's lavapipe, lossless JPEG XL tagged sRGB, committed directly (no git LFS); `actual.png` and
`diff.png` stay PNG. A reference is regenerated only on its own backend: run the case in a tree configured with
`CONJURE_TEST_GOLDEN_IMAGES=ON` with `--conjure-update-golden` (or `CONJURE_TEST_UPDATE_GOLDEN=1`), which rewrites a
reference that is missing, unreadable or fails the comparison and never a passing one (3.5). The new images are
reviewed in the PR. That review is the guard against a small missing or wrong object, which the limits accept
(D11): up to 0.5 % wholly wrong pixels with the defaults, and about 0.52 % in the 2 % scenes, where the unchanged
mean absolute error limit of 1.0 binds first.

The editor's widget kit goldens are a separate set (`04b_editor_widget_kit.md` 3.16.10 and 3.16.12): the
`[kit_visual]` cases of `conjure_editor_tests`, drawn headless with the bundled fonts and rasterised on the CPU by
`soft_raster` (2.1), so they need no GPU and pull-request CI runs them on its Windows legs (label `kit_visual`, 7.3).
Each compares a lossless JPEG XL reference, `tests/editor/data/kit_golden/<name>/<variant>.jxl` with `<variant>`
`<theme>_<percent>`, under the kit's own limits (`kit_golden.h`), and compiles only with the renderer, whose codec
reads and writes the references. The six golden themes are the first six built-in ones (Midnight, Autumn, Deep
Ocean, Aurora, Synthwave, High contrast); the themes added after them get no goldens.

The game UI's CPU goldens (`19_ui_system.md` 21.4; since U1, amended 2026-12-16) follow the same policy under the label
`ui_visual`: the cases of `conjure_ui_visual_tests`, compared with lossless JPEG XL references under
`tests/ui/data/ui_golden/` within the kit's limits. The test presets leave the label out by name, and the Windows
pull-request legs run it beside `kit_visual`.

| Name | Variants | Content |
|---|---|---|
| `layout` | six themes at 100 and 150 % | the default layout over the Grid Sweeper fixture (`tests/editor/kit/golden/test_kit_golden.cpp`) |
| `gallery/<section>` | six themes at 100 and 150 % | each of the Widget gallery's twelve sections, cropped to its content |
| `gallery_open/choices` | six themes at 100 and 150 % | the gallery's enum field with a disabled name, its list open |
| `dialogs/unsaved_changes` | Midnight at 100 and 150 % | the workspace's unsaved-changes prompt (title "Unsaved changes"; Save, Discard, Cancel) over a scene with unsaved changes, raised by Quit and cropped to its window (`tests/editor/ui/test_editor_workspace.cpp`) |

The prompt asks "The scene '<path>' has unsaved changes. Do you wish to save before <action>?", where each trigger
supplies its own `<action>` (`editor_workspace::unsaved_prompt_action`, a switch over `pending_kind` with no default):
"quitting" for File > Quit and closing the window; "loading the new scene" for File > Open scene and a scene opened
from the Assets panel; "creating a new scene" for File > New scene; "opening another project" for File > Open
project, File > Recent projects and the trust question's Trust and open; and "creating a new project" for File > New
project. The golden renders the Quit question; one regression case per trigger in `test_editor_workspace.cpp` checks
each full sentence. (amended 2026-12-11, code sweep F103)

### 6.3 AI protocol (`tests/editor/`, in-process via `conjure_editor_core` unless stated)

**Current coverage.** The list below maps the checks to the tests and fixtures in this tree.

1. `protocol/test_protocol_message.cpp` and `test_command_dispatcher.cpp` check request and response IDs,
   unknown commands and invalid arguments (`04_editor.md` 2.3, R15).
2. `test_command_catalogue.cpp` checks every built-in command (3.7, D8c). `test_undo_stack.cpp` checks
   undo order, redo after a new edit, transactions and the history limit.
3. `protocol/test_tcp_transport.cpp` covers ephemeral ports, multiple requests per packet, split
   requests, oversized lines and disconnection. `protocol/test_stdio_transport.cpp` checks standard
   input and output with injected streams.
4. `test_event_broadcaster.cpp` checks subscriptions, event sequence numbers and delivery to one client.
5. `test_headless_runner.cpp` checks command files, including JSON arrays and NDJSON. The process cases
   cover exit codes 0 for success, 1 for a failed command, 2 for startup failure and 3 for bad arguments.
   An unreadable or malformed command file fails before engine startup (`04_editor.md` D22). A startup
   scene that fails to load produces a `STARTUP_SCENE_FAILED` warning before the command responses.
6. `test_protocol_robustness.cpp` reads at least 60 files from `tests/editor/data/protocol_corpus/`.
   They include truncated JSON, deep nesting, invalid UTF-8, null bytes and empty lines. Each input is
   tried both at connection time and after a first request. The server may answer or ignore it and must
   stay alive.
7. `test_commands_scene_project.cpp`, `test_commands_entity.cpp` and `test_reflection_commands.cpp`
   check the results of `scene.query`, `entity.get` and `reflection.components` respectively.
8. `test_editor_process.cpp` (label `process`) runs the editor headless on a temporary project with
   `--trust-project --exec tests/editor/data/commands/build_grid_sweeper.json`. It checks the exit code
   and responses, then compares the saved scene byte for byte with the in-process result. The process
   cases use a temporary trust store.
   The CTest entry `editor.piped_command_list` (labels `editor;process`, #356) pipes 4,000 requests into a headless
   `--ai-stdio` editor and reads nothing until all are written: every one is answered in order, exit code 0.
9. `--keep-going` runs every request: `test_headless_runner.cpp` ("keep going runs every request") and the
   process case of `test_editor_process.cpp` that passes `--keep-going`.
10. `view.screenshot` on the null device answers `NOT_AVAILABLE`: `test_screenshot_service.cpp` ("on the null
    device the answer is NOT_AVAILABLE") and the fixture `view_screenshot_null_device.json`.
11. Narrowing or removing a client's subscriptions stops delivery to it: `test_event_broadcaster.cpp` ("delivers
    to subscribed clients only": `set_subscriptions` narrows delivery and `unregister_client` stops it), and over
    the protocol `test_ai_protocol_e2e.cpp` ("Unsubscribing stops delivery").
12. Several clients at once: `protocol/test_tcp_transport.cpp` accepts `MAX_CLIENTS` connections together and
    answers one more with a BUSY line. Standard input has the framing cases, two requests in one read, an
    oversized line and a line split across reads, plus a CRLF ending (`protocol/test_stdio_transport.cpp`).
13. A client that disconnects during an asynchronous mutation gets no reply, and the mutation records nothing
    and leaves nothing pending (`test_command_dispatcher.cpp`, "a client that disconnected").
14. `test_command_catalogue.cpp` runs 50 seeded renames, moves and scale changes on four entities (#332).
    Each command changes the world and records one step. Undo and redo must restore the live `ecs::world_hash`
    and the editor's hash of the saved scene at every step, including the initial and final states. The test
    reports the seed on failure. CI uses the default `0x5EED` (D4).
15. `test_reflection_commands.cpp` sends `scene.query`, `entity.get` and `reflection.components` over loopback.
    It validates each response's result against that command's `result` schema in
    `docs/generated/editor_protocol.json` and checks that each schema rejects a malformed result (#332).
    The `entity.get` schema permits any object, so the test also checks the guid and components.
16. `test_editor_context.cpp` drives a standard input transport through the editor's normal polling path (#332).
    Two edits share an open transaction. Disconnect must commit them as one step that another client can undo
    and redo. The F481 `editor.exec_file` case covers a command file that leaves a transaction open.

Items 9 to 13 moved here on 2026-12-21 after the rewrite of 2026-12-17 (#239) listed those checks as missing.
The amendment of 2026-12-22 cites the end-to-end subscription test for delivery. Items 14 to 16 cover the
remaining gaps from #332.

---

## 7. Benchmarks, `feature_test`, CI and definition of done

### 7.1 Benchmark scenarios (`tests/benchmarks/bench_<module>.cpp`, Development config)

The limits come from `tests/benchmarks/thresholds.json`. A dash means there is no limit in that
column. A scenario can still fail its own checks, for example if a sleeping body wakes up.

| Scenario | Setup | Iteration | Desktop p50 | CI p50 | Allocations |
|---|---|---|---|---|---|
| `core.job_parallel_for_1m` | 1,000,000 trivial items | `parallel_for` | 0.50 ms | 1.50 ms | 0 |
| `ecs.iterate_100k` | 100,000 {position, velocity} | one integrating system | 0.15 ms | 0.45 ms | 0 |
| `ecs.spawn_destroy_10k` | 10,000 live | spawn 1,000 + destroy 1,000 via command buffer, flush | 1.00 ms | 3.00 ms | <= 2 |
| `ecs.query_changed_10k` | 10,000, 5 % modified | changed-filter query | 0.05 ms | 0.15 ms | 0 |
| `ecs.renderer_loop_20_archetypes` | 100,000 entities in 20 archetypes | build and traverse a chunk query | 0.30 ms | 0.90 ms | <= 1 |
| `ecs.renderer_loop_200_archetypes` | 100,000 entities in 200 archetypes | build and traverse a chunk query | 0.30 ms | 0.90 ms | <= 4 |
| `ecs.renderer_loop_1000_archetypes` | 100,000 entities in 1,000 archetypes | build and traverse a chunk query | 0.50 ms | 1.50 ms | <= 6 |
| `ecs.sound_loop_20_archetypes` | 100,000 entities in 20 archetypes | iterate a typed view with an optional marker | 0.40 ms | 1.20 ms | <= 1 |
| `ecs.sound_loop_200_archetypes` | 100,000 entities in 200 archetypes | iterate a typed view with an optional marker | 0.45 ms | 1.35 ms | <= 4 |
| `ecs.sound_loop_1000_archetypes` | 100,000 entities in 1,000 archetypes | iterate a typed view with an optional marker | 0.60 ms | 1.80 ms | <= 6 |
| `ecs.physics_loop_20_archetypes` | 100,000 entities in 20 archetypes | write one position per archetype and visit changed chunks | 0.03 ms | 0.09 ms | 0 |
| `ecs.physics_loop_200_archetypes` | 100,000 entities in 200 archetypes | write one position per archetype and visit changed chunks | 0.25 ms | 0.75 ms | 0 |
| `ecs.physics_loop_1000_archetypes` | 100,000 entities in 1,000 archetypes | write one position per archetype and visit changed chunks | 0.40 ms | 1.20 ms | 0 |
| `scene.transform_propagation_10k` | 10,000, depth 3, all roots dirty | transform system | 0.40 ms | 1.20 ms | 0 |
| `scene.transform_propagation_10k_sparse` | same, 10 % dirty | same | 0.10 ms | 0.30 ms | 0 |
| `scene.snapshot_capture_restore_10k` | hierarchy of 10,000 entities | capture and restore a scene snapshot | 50.0 ms | 150.0 ms | n/a |
| `scene.load_10k` | 10,000 entities saved to a scene file in memory | load and unload | 250 ms | 750 ms | n/a |
| `assets.first_scan_100` | project folder on disk (`native_file_system`) with 100 sources that have no `.meta` | first `asset_database::scan()` | 1,000 ms | 3,000 ms | n/a |
| `physics.step_1k_free_awake` | 1,000 awake boxes without gravity or joints | one fixed step | - | - | 0 |
| `physics.step_1k_hinges_awake` | same, each hinged to the world | one fixed step | - | - | 0 |
| `physics.step_1k_free_sleeping` | 1,000 sleeping boxes without gravity or joints | one fixed step | - | - | 0 |
| `physics.step_1k_hinges_sleeping` | same, each hinged to the world | one fixed step | - | - | 0 |
| `physics.push_1k_children_resting` | 1,000 stationary kinematic bodies with four child boxes each | `push_transforms` only | - | - | 0 |
| `physics.push_1k_children_moving` | 1,000 rising dynamic bodies with four child boxes each | `push_transforms` only | - | - | 0 |
| `physics.step_1k_platform_riders` | 100 decks with Moving Platform and ten frictionless riders each | reverse the decks and take one fixed step | - | - | 2 |
| `physics.step_1k_plain_platform_riders` | same decks and riders without Moving Platform | reverse the decks and take one fixed step | - | - | 2 |
| `physics.step_10k_active` | 10,000 awake dynamic boxes resting on a plane | one fixed step | 8.00 ms | 24.0 ms | 0 |
| `physics.step_10k_sleeping` | 10,000 sleeping boxes after 600 settling steps | one fixed step | 0.80 ms | 2.40 ms | 0 |
| `physics.step_10k_sleeping_1k_triggers` | same, plus 1,000 static triggers over ten sleeping boxes each | one fixed step | 1.50 ms | 4.50 ms | 0 |
| `physics.sync_10k` | 10,000 awake boxes | parallel transform pull and contact collection at `FIXED_END` | 0.30 ms | 0.90 ms | 0 |
| `physics.step_2k_settling` | 1,000 pairs of boxes stacked two high after a 0.25 m drop and 30 steps | one fixed step | 3.00 ms | 9.00 ms | 0 |
| `physics.step_10k_calm_stacks` | 10,000 boxes stacked two high on a kinematic plate that keeps them awake | one fixed step | 14.00 ms | 42.00 ms | 0 |
| `physics.step_10k_sleep_together` | 10,000 boxes falling asleep together | the sleep step and the following step that removes the contacts | 14.00 ms | 42.00 ms | <= 2 |
| `renderer.extract_10k` | 10,000 mesh instances, half behind the camera | extract and cull | 1.00 ms | 3.00 ms | 0 |
| `renderer.null_frame_10k` | same grid and a shadow-casting sun | one frame on the null device | 3.00 ms | 9.00 ms | 0 |
| `renderer.null_frame_10k_aa` | same grid with four-sample MSAA and FXAA | one frame on the null device | 3.15 ms | 9.45 ms | 0 |
| `renderer.null_frame_10k_two_views` | two views of a 10,000-instance grid on two layers | one frame with a shared local shadow atlas | 2.55 ms | 7.65 ms | 0 |
| `renderer.null_frame_10k_isolated` | same two views | one frame that renders the local shadow atlas again for the second view | 2.60 ms | 7.80 ms | 0 |
| `renderer.sprite_batch_10k` | 10,000 sprites, 10 textures over 5 layers x 20 orders | `sprite_batcher::build` | - | - | 0 |
| `renderer.draw_list_10k` | 10,000 opaque, masked and blended parts of 40 materials and 32 meshes | `draw_list_builder` `clear` + `add` each + `build` | - | - | 0 |
| `text.dynamic_rasterise_200_cold` | a synthetic font of 3,000 inked boxes, the real `conjure_freetype`, eight workers, a pool of two pages | 200 new 16 px glyphs looked up and rasterised | 0.60 ms | 1.80 ms | FreeType's, counted |
| `text.dynamic_pool_cjk_scroll` | the same font and workers, the default pool of 16 pages | a page of 800 glyphs scrolls by a line of 40: 760 cached, 40 rasterised | 0.80 ms | 2.40 ms | FreeType's, counted |
| `scripting.update_10k` `[scripting]` | 10,000 `BenchMover.cs` | batched managed update | 2.50 ms | 7.50 ms | 0 (native) |
| `scripting.update_10k_dod` `[scripting]` | same via `Span<T>` | batched update | 0.60 ms | 1.80 ms | 0 |
| `scripting.native_call_100k` `[scripting]` | 100,000 `Entity.IsValid` | one script | 10.0 ms | 30.0 ms | 0 |
| `engine.headless_engine_construct` | the headless tests' fixture, rendering and audio off, automatic worker count as in `test_main` | one checked construction, shutdown untimed; one warm-up, then three to ten starts | fastest <= 250 ms (`min_ms`) | fastest <= 250 ms | n/a |
| `engine.full_frame_10k_transform_render` | headless, 10,000 moving mesh renderers | `step_frames(1)` | 4.00 ms (p99 8) | 12.0 ms | 0 |
| `engine.full_frame_10k_physics` | headless, 10,000 active bodies | `step_frames(1)` | 12.0 ms (p99 16) | 36.0 ms (p99 48) | 0 |
| `engine.full_frame_10k_scripts` `[scripting]` | headless, 10,000 scripted movers | `step_frames(1)` | 5.00 ms (p99 10) | 15.0 ms | 0 |
| `engine.full_frame_10k_stress_sample` | `samples/stress_test`'s command file replayed through `testing::replay_stress_sample` (an in-process headless editor with a 30 s timeout for an asynchronous reply) over a scratch copy; the saved scene booted with physics on and the renderer on the null device: 10,000 awake dynamic boxes resting on the ground, their mesh renderers, a camera and a directional light. Ignores `--entities`; built only with physics, the renderer and `editor_core` (it links `conjure::test_support_engine`); every failure is FAILED, not SKIPPED, except a missing shader index | one `step_frame` | 12.0 ms (p99 16) | 36.0 ms (p99 48) | 0 |
| `engine.render_extract_8_views` | eight cameras, four overrides, and three scene settings components | run the extraction system once | 0.005 ms | 0.015 ms | 0 |
| `scripting.ui_dispatch_1k_events` | 1,000 managed handlers for one HUD change | one batched delivery | 0.30 ms | 0.90 ms | 0 |
| `scripting.ui_property_set_100k` | one HUD instance | 100,000 `UiInstance.SetInt32` calls in one update | 15.0 ms | 45.0 ms | 0 |
| `bindings.entity_spawn_1k` | 1,000 entities with three components | batch spawn and destroy | 0.26 ms | 0.78 ms | 0 |
| `bindings.entity_spawn_1k_in_scope` | same entities within a query scope | spawn, flush, and destroy | 0.80 ms | 2.40 ms | 0 |
| `bindings.entity_spawn_1k_plain_fourth` | fourth component without an asset reference | batch spawn and destroy | 0.28 ms | 0.84 ms | 0 |
| `bindings.entity_spawn_1k_asset_ref` | fourth component with an asset reference | batch spawn and destroy | 0.28 ms | 0.84 ms | 0 |
| `bindings.entity_create_named_10k` | 10,000 named roots | create and destroy oldest first | 7.50 ms | 22.5 ms | 0 |
| `bindings.entity_create_named_10k_in_scope` | same roots created in a query scope | create, flush, and destroy oldest first | 10.5 ms | 31.5 ms | 0 |
| `bindings.entity_create_named_10k_shuffled` | same roots created outside a query scope | create, then destroy in shuffled order | 10.5 ms | 31.5 ms | 0 |
| `editor.default_layout_frame` | Grid Sweeper in the headless editor | draw one workspace frame | 1.00 ms | 3.00 ms | n/a |
| `editor.hierarchy_frame_10k` | 10,000 roots | one steady Hierarchy frame | 0.15 ms | 0.45 ms | 0 |
| `editor.hierarchy_frame_100k` | 100,000 roots | one steady Hierarchy frame | 0.15 ms | 0.45 ms | 0 |
| `editor.console_frame` | 10,000 log lines | one steady Console frame | 0.15 ms | 0.45 ms | 0 |
| `editor.console_scroll_ligatures` | 10,000 log lines with ligatures | scroll by one page and draw a frame | 0.50 ms | 1.50 ms | n/a |

`renderer.sprite_batch_10k` and `renderer.draw_list_10k` (added 2026-12-23) set no time limit: they check that the
sprite batcher and the draw-list builder reuse their storage, 0 allocations in a warm iteration, and fail when a sprite,
draw item or instance is lost, when the sprites do not form one run per texture, layer and order (1,000) with the
textures in key order, or when no parts instance together. Each list is built once before measurement, so even
`--warmup 0` checks the kept storage.

The two `text` scenarios (added 2026-12-25) are built only with `conjure_freetype`. A box costs FreeType less than a CJK
outline, so they measure the pool, the jobs and the packing more than the outlines. Each fails when a measured frame did
not do the work it is named for.

Budget rationale: 60 Hz is 16.67 ms. Each customer scenario (transform, physics body, script update
on 10,000 entities) fits with headroom on `desktop`; `engine.full_frame_10k_physics` is the tightest
and its p99 gate is the "no frame loss" claim. Allocation gates are steady-state (after warm-up).
Measured on 2026-12-09 on an idle Windows desktop in a Development tree, as evidence and not as new thresholds,
p50 / p99 in ms: `engine.full_frame_10k_transform_render` 0.47 / 0.69, `engine.full_frame_10k_physics` 4.0 / 4.7,
`engine.full_frame_10k_stress_sample` 4.5-4.9 / 5.5 and `engine.full_frame_10k_scripts` 0.13 / 0.17, each with 0
allocations. A Linux GCC Development tree measured p50 1.09, 5.75, 6.76 and 0.24 ms for the same four rows. Every
figure is inside its desktop budget.
`assets.first_scan_100` (code sweep F243) is a disk benchmark: the scan writes one `.meta` per source
through `write_file_atomic`, which flushes each file to the storage device (`10_core.md` C11), so its
time follows the drive, not the processor. Its budget is a regression guard of 10 ms per source, not a
measured design figure (`tests/benchmarks/README.md`).
`samples/stress_test` is the visual twin of `engine.full_frame_10k_physics`: an agent builds its 10,000 dynamic boxes
by replaying `commands/build_stress_test.json`, and a person opens the result in the editor and watches the frame in
the editor's Profiler panel (the sample draws no overlay of its own). Ctest runs it functionally as the `[slow]`
case of `test_stress_sample.cpp` (6.1), labelled `slow`, so only the nightly presets run it; ctest still times
nothing. Its timing twin is `engine.full_frame_10k_stress_sample`, which replays the same command file through
`testing::replay_stress_sample` and measures one frame of the result.

`engine.headless_engine_construct` (amended 2026-12-22, #346) holds the fixture's start-up to a ceiling 50 times the 5
ms design target of 8.2. It uses `bench_context::measure_fastest`: one untimed warm-up, since the first start in a
process pays for more, then at least three timed starts, going on while none is under the `min_ms` ceiling, up to ten. A
start descheduled on a loaded machine slows some samples and a real regression slows every one, so the fastest is the
one held to the ceiling. `min_ms` in `thresholds.json` limits the fastest sample; a scenario that has it may leave out
the percentiles. The check used to be a unit test of `test_headless_engine.cpp`; the lifetime checks stay there.

### 7.2 The `feature_test` sample (`samples/feature_test/`)

Layout (committed in the scaffold):

- `feature_test.cnjr`: assets root `assets`, startup scene `scenes/feature_test.scene.json`, scripting on with
  `managed/Game.dll`, the audio groups `Music` and `Effects`, six layers (`LayerA` and `LayerB` ignore each other in
  `extensions.physics_layers`), `modules.search_paths` `["modules"]` and an empty `modules.required`;
- `CMakeLists.txt` lists the C# sources explicitly. With the managed SDK, `conjure_managed_feature_test_scripts`
  builds `Game.dll` from the root `Game.csproj`, a byte copy of `managed/Conjure.Templates/Game/Game.csproj`.
- `assets/scripts/` holds game sources and their sidecars. The template includes `assets/**/*.cs` except
  below `bin` and `obj`. Other asset folders hold models, collision meshes, textures, audio, materials, and
  the UI document and registry (`ui/ui_probe.ui.json` and `ui/feature_test.uiregistry.json`).
- `downloaded_assets.json` places `DamagedHelmet.glb` and `kloofendal_48d_partly_cloudy_puresky_1k.hdr`
  under `assets/downloaded/` when staged with downloads. The sidecars come from `downloaded_meta/`.

Generated by the replay (D9): `commands/build_feature_test.json` is the authored source. A headless editor replays it
over the staged sample (6.1, `test_feature_test_replay.cpp`) and writes `assets/scenes/feature_test.scene.json`,
`assets/scenes/sub_scene.scene.json` and `assets/prefabs/{crate,coin,particle,sprite_cell}.prefab.json` with their
`.meta` files, committed as written (single-line JSON, LF, no trailing newline) and never edited by hand. The two
scene `.meta` files are pinned inputs: committed, staged with the sample, kept byte-equal by the replay and never
copied from one (a difference means an id changed, an engine finding). `commands/generated.json` lists both sets
(`compare`, the ten files the replay writes; `pinned`, the two scene `.meta` files) and gives the recipe in its
`description`: edit the command file, run the replay case (`ctest -L downloaded --no-tests=error --test-dir
<build>`), review each replayed file it writes below `test_output/conjure_downloaded_tests/feature_test_replay/` and
copy the reviewed files over the sample. The description also records the id rule for extending the command file:
every entity guid is the version-5 uuid of namespace `6f1e2d3c-4b5a-5968-8776-a5b4c3d2e1f0` and the name
`feature_test/<entity name>` (the one exception, the `CoinCrate` instance made under `CoinTemplate`, uses
`feature_test/CoinTemplate/CoinCrate`); every prefab uuid is the version-5 uuid of the same namespace and
`feature_test/prefab/<file name without .prefab.json>`; the two scene ids are the version-4 ids of the pinned `.meta`
files; every other uuid is the id of a committed or downloaded asset.

The command file authors everything the scene test (6.1) needs: `FieldZoo`'s `Link` and `Links` entity fields name
`Sun` (`script.attach` takes them as `entityRefs`, a JSON pointer and a guid each); `ConvexProp`'s `convex_collider`
and `Terrain`'s `mesh_collider` name `wedge_collision.gltf` and `terrain_collision.gltf`; `TexCoordTest`'s
`mesh_renderer` uses `texcoord_test.cmat`, so `texcoord_test.jxl` is shown; and the `EventBus` entity carries
`EventSender` and `EventReceiver`. The managed API has no custom-event API, so the sample keeps its own in
`assets/scripts/EventBus.cs`: a static typed bus `EventBus<TEvent>` that delivers synchronously, in subscription order, to
the handlers subscribed when `Send` starts, subscribes a handler at most once, and starts empty after a hot reload, so
a subscriber subscribes again.

Use a scratch copy. Opening a project can write sidecars and `.conjure/`. An editor window builds scripts in
`.conjure/scripts/` and ignores the staged runtime assembly. `conjure::testing::stage_sample_project` omits
`.conjure/`, `bin/`, `obj/`, and the top-level `commands/`. Downloads, the runtime's `managed/Game.dll`, and
`modules/sample_plugin/` are separate staging options. The project lists `modules` as a search path and does
not require the plugin.

Every script reports checks through `Conjure.Diagnostics.Check` (the helper `FeatureCheck`: one check per name, at a
fixed frame of the script's own update count). The reporting scripts derive from `FeatureScript`, which keeps that
count in a serialised field, and keep every value a later update reads (progress flags, the entities they made) in
serialised fields as well, so a hot reload or a play-mode snapshot restore keeps the spawned entities and the progress
and no check is reported twice (`CoinSpawner`, `ParticleSpawner`, `Churner`, `LifecycleProbe`). Entity names are
exact; component names follow areas A/B/E/G.

| Group | Entity | Components | Script (API areas and checks) |
|---|---|---|---|
| Cameras | `MainCamera` | name, tag `MainCamera`, transform, camera (perspective 60 deg), audio_listener, post_process (ACES, bloom, fixed exposure, SSAO on) | `CameraOrbit`: Input keyboard/mouse/gamepad, Transform get/set, `Time.DeltaTime`; `CameraToggle`: finds `OrthoCamera2D` by name and enables / disables it (it sits here because a disabled entity's script never updates) |
| | `OrthoCamera2D` | transform, camera (orthographic, layer mask `UI2D`), disabled | - (toggled by `CameraToggle` on `MainCamera`) |
| Lights | `Sun`; `PointLight_Shadowed`, `PointLight_Plain`, `SpotLight_Soft`, `SpotLight_Hard`; `Sky` | directional_light (4 cascades, soft PCF); point_light / spot_light with shadow settings; sky_light (HDRI IBL asset ref) | `DayCycle` on `Sun`: native component field get/set |
| Geometry | `Helmet`; `SphereGrid` + 25 `Sphere_<m>_<r>`; `TexCoordTest`; `DeepChain_0..7` | mesh_renderer (DamagedHelmet) + material override (`helmet_override.cmat`); hierarchy + metal/rough sweep: the in-repo `Sphere` of `primitives.gltf` with the 25 committed `sphere_m<m>_r<r>.cmat` (metallic m/4, roughness r/4; not Khronos `MetalRoughSpheres`); mesh_renderer with `texcoord_test.cmat`, which shows the in-repo `texcoord_test.jxl` (not `TextureCoordinateTest.glb`); hierarchy depth 8 | `Spinner`; `ChainWiggle`: Parent/Children, local vs world, reparent |
| Physics | `Ground`; `Stack_0..9`; `BouncySphere`, `Capsule`, `ConvexProp`, `Terrain` | rigid_body static + box_collider + physics_material; dynamic box_collider + mesh_renderer; dynamic sphere / capsule / convex colliders, static mesh_collider (the convex and mesh colliders name `wedge_collision.gltf` and `terrain_collision.gltf`) | `ForceApplier` on `BouncySphere`: force, impulse, velocity; the gravity round trip spans a fixed step (a new gravity written on frame 1, read back and the original written on frame 2, both reads checked on frame 3) |
| | `KinematicPlatform`; `Player`; `Raycaster` | rigid_body kinematic + box_collider; character_controller + capsule_collider + mesh_renderer + audio_source; transform | `PlatformMover`: kinematic move; `PlayerController`: input, move, jump, ground raycast, `OnCollisionEnter` plays `beep.ogg`; it checks the ground and its ray on frame 150 and walks along +X over frames 155..170, checked on frame 170 (the scene test's gamepad A at frame 30 makes it jump, about 61 frames in the air); `RaycastProbe`: raycast, sphere cast, overlap box, layer masks |
| | `TriggerVolume`; `LayerA_Body`, `LayerB_Body`, `LayerC_Body` | box_collider (trigger); rigid_body + sphere_collider, layers with A-B filtered | `TriggerLogger`: `OnTriggerEnter/Exit`; `LayerAsserter`: collision events, layer API |
| Audio | `MusicLoop`; `OneShotEmitter` | audio_source (loop, 3D, group `Music`); audio_source (one-shot) | `AudioParams`: volume, pitch, group gain, pause/resume (`IsPlaying` stays true while paused: a paused voice still counts as playing); `OneShotTrigger`: Play/Stop/IsPlaying, timers |
| 2D | `SpriteGridRoot`; `AnimatedSprite` | transform, layer `UI2D`; sprite_renderer showing `sprites.jxl` (a sheet of 4 x 4 frames; there is no sprite_animation component) | `SpriteGridSpawner`: spawns 500 `sprite_cell` prefabs; `SpriteFlipper`: animates the sheet itself by writing the sprite's `UvRect`, and mirrors it |
| Prefabs | `CoinSpawner`; `NestedPrefabInstance` | transform; prefab_instance (crate nested in coin) | `CoinSpawner`: spawn 50 `coin`, parent, override field, duplicate, destroy after 2 s, `IsValid` |
| Stress | `ParticleRoot`; `Churner` | transform | `ParticleSpawner`: 1,000 `particle` prefabs, each given the sample's own component `ParticleMotion` + `DodSpanMover`: one `ComponentQuery` over `LocalTransform` and `ParticleMotion` moves all per frame through spans; `Churner`: 300 entities created and 300 destroyed per frame (100 each through create, create-many and spawn) |
| Module | `PluginUser` | plugin_counter (from `sample_plugin`) | `PluginProbe`: reads the module component through generic `GetComponent` |
| Scripting | `FieldZoo` | script | `FieldZoo`: every serialised field type (bool, int, float, string, Vector2/3/4, Quaternion, Color, Entity, AssetRef<T>, enum, List<T>) round-trip, `Link` and `Links` naming `Sun`; the asset entries on its two texture references (`texcoord_test.jxl`, `sprites.jxl`), where a cooked or exported run, which has no path table, records the informational `FieldZoo.path_lookups_not_supported` in place of `FieldZoo.find` and `FieldZoo.path_of` |
| | `LifecycleProbe`; `ComponentAccessor`; `QueryUser` | script; transform; transform | `LifecycleProbe`: OnCreate/OnEnable/OnStart/OnUpdate/OnFixedUpdate/OnLateUpdate/OnDisable/OnDestroy order; `ComponentApi`: Has/Get/Add/Remove native and script components; `QueryApi`: `ComponentQuery.Begin<Tag>()` to count by tag, plus the finders by name, tag, layer and guid; it retags, renames and moves `QueryUser` to the `Gameplay` layer, finds it under each and restores each (`QueryApi.set_layer` for the layer) |
| | `SceneLoader`; `Logger`; `TimeProbe` | script | `SceneLoader`: additive load/unload of `sub_scene`, async load, `IsLoaded`; `LogProbe`: Trace/Debug/Info/Warn; `TimeProbe`: DeltaTime, FixedDeltaTime, TimeScale, CurrentPhase, `FrameIndex`, `Seconds`, `UnscaledSeconds`, `FixedStepIndex`, the latest frame stats |
| | `InputProbe`; `RenderingProbe` | script; script | `InputProbe`: every `Input.Inject` entry read back through the next frame's snapshot, cursor mode, clipboard, gamepad name; `RenderingProbe`: MSAA/FXAA round trip, resolved render settings of `MainCamera`'s view and of the scene level |
| | `DebugDrawer`; `HotReloadProbe`; `ChecklistReporter` | transform; script; script | `DebugDrawProbe`: DrawLine/Box/Sphere/Text; `HotReloadProbe`: `[Serialized]` counter used by `test_hot_reload`; `FeatureChecklist`: reports the informational `feature_test.complete` and `feature_test.call_counts` (every native entry not called so far) on frame 600 |
| | `EventBus` | transform | `EventSender`: frame 5 sends one `BeaconEvent` through the sample's `EventBus<T>` and checks that it reached one handler (`EventBus.send`); `EventReceiver`: subscribes on every update until an event arrived, and on frame 6 checks that exactly one arrived, from this entity, sent on frame 5 with its text (`EventBus.receive`) |
| Misc | `DisabledEntity`; `TaggedOnly` | transform + mesh_renderer, disabled; name, tag `Pickup`, layer `Gameplay` | `MustNotRun`: reports failure if ever updated |

Binding call counters: the `bindings` module keeps a `uint32_t` per function id, incremented in the
native thunk when `!CONJURE_DISTRIBUTION`; `bindings::call_counters()` returns the span.
`tests/binding_exclusions.json` (schema in `15_bindings.md` 10, R62) lists the two native entries a clean
run of the sample does not reach. Each reason names the test covering that entry. Only a script that faults
three times in a row reaches `script_mark_faulted`, logging an ERROR per fault
(`tests/scripting/test_script_exceptions.cpp`). No managed API calls `query_begin` since native API version 4
(`ComponentQuery.Begin` opens every query through `query_begin_access` with its
write mask), covered through the native table by `tests/scripting/test_dod_query.cpp`'s "query_begin passes the
exclusion list through the native table" (amended 2026-12-11, code sweep F610). The file's rules (schema 1, every
name a native entry, none twice, and a reason that is neither empty nor more than one line) live in one place,
`testing::binding_exclusions` (2.3; its self-test is `tests/support/tests/engine/test_binding_exclusions.cpp`). One
offline `bindings.call_counters` case applies them to the committed file on every leg that builds the bindings, and
the scene test (6.1) applies them before its run, failing on each broken rule. The scene test also fails when an
excluded entry is called: the entry is reachable, so its exclusion is removed.

### 7.3 CI (`.github/workflows/ci.yml`: push to `main`, pull requests and manual runs; `fail-fast: false`, 120 min)

The pull-request and nightly workflows run on Windows and Linux. The `macos-debug` and `macos-dev`
configure, build and test presets remain available for local checks on macOS.

Amended 2026-12-17 (#239; note added 2026-12-22). The rewrite of that day shortened this section in place and
dropped three records that still hold:

- **Runners** (amended 2026-12-15). A push to `main`, a pull request from a branch of this repository and a manual
  run use the self-hosted runners; every other event, a pull request from a fork included, and a manual run with
  the input `runners: github-hosted` run the same jobs on the GitHub-hosted images `windows-2025` and
  `ubuntu-26.04`. Every job's `runs-on` holds that rule as an allowlist. The self-hosted runners run only the
  maintainer's jobs (a job-started hook, `tools/runner_hooks/`, tested by `ci.runner_hook`). The nightly jobs run
  on the self-hosted runners alone.
- **Documentation pushes** (added 2026-12-26, #434). A push to `main` that changes only documentation leaves the four
  build legs out. The `changes` job (Linux; `tools/ci_changes.py`, tested by `ci.changes`) compares it with the last
  green round in which every job ran, never with the commit before, and any doubt runs the builds. The paths are an
  allowlist with a reason each: a path a build leg reads belongs there only when `style-and-headers`, which always
  runs, makes the same check.
- **macOS.** There is no macOS leg: it was removed (commit 2189d97) until a macOS runner exists, and is restored
  from git history with `runs-on` set to that runner's labels.
- **Timeouts.** Each self-hosted runner runs its jobs one after another, each from a clean checkout, hence the
  120-minute timeouts of the build jobs in both workflows. The two nightly jobs added that day are shorter:
  `renderer-off-linux` has 60 minutes and `unity-build` 90.

| Job | Runner | Preset | Notes |
|---|---|---|---|
| `windows-msvc-debug` (`build-test`) | Windows | `windows-msvc-debug` | full unit + integration incl. `[scripting]`; the configure must report scripting on |
| `windows-msvc-dev` (`build-test`) | Windows | `windows-msvc-dev` | Development config; plus the export smoke: `conjure_editor_cli --headless --trust-project --export` (the editor's console twin, 04_editor.md D29) of a copy of `samples/feature_test` given the assets its `downloaded_assets.json` lists (each from `tests/.downloaded`, with the sample's `.meta` beside it; no sample plugin), which publishes its scripts into `managed/Game.dll`, then `conjure_runtime --headless --scripting --frames 120` on the result, which runs that `Game.dll` on the CLR; the step fails on either exit code and reads no log |
| `linux-gcc-debug` (`build-test-linux`) | Linux | `linux-gcc-debug` | The configure step must report scripting enabled. |
| `linux-clang-sanitize` (`build-test-linux`) | Linux | `linux-clang-sanitize` + `-DCONJURE_WITH_SCRIPTING=OFF` through the leg's `configure-args` (D13) | `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`, `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`; no suppression files; `VK_DRIVER_FILES` names Mesa's lavapipe alone (the workaround for a leak in that driver) |
| `style-and-headers` | Windows | - | Set up MSVC, `python tools/check_style.py --tests-mirror-headers`, the Distribution path check tests, `tools/check_exports.py` and its self-test, the tool self-tests, the documentation checks (`check_docs.py`, the documentation tools' self-tests, `regenerate_docs.py --check`, `generate_agent_skills.py --check`, `mkdocs build --strict`), `cmake --build --preset windows-msvc-debug --target conjure_header_check`, then as the last step, run after a failed step too, `dotnet format --verify-no-changes` on `Conjure.Managed`, `Conjure.Bootstrap`, `Conjure.TestScripts` and `Conjure.Ui` (since U1, amended 2026-12-16) with the SDK the repository's `global.json` selects (blocking; C++ has no formatter step, D17) |

Both build matrices check out the repository with Git LFS, set up the toolchain and cache
`build/<preset>/_deps` using a key that includes the preset and the hash of `third_party/CMakeLists.txt`
and `third_party/*.cmake`. The test asset cache contains `tests/.downloaded` and
`tests/.assets_ready`. Its key includes the hash of `tools/test_assets.json` and `tools/test_assets.lock`.
Each leg verifies the assets with `python tools/download_test_assets.py --locked`, configures the build
(checking for scripting where required), builds and runs `ctest --preset <preset> --output-junit junit.xml`,
then `ctest --test-dir build/<preset> -L "downloaded|process" --no-tests=error --output-junit junit_labels.xml` (the
preset's filter excludes those labels, so the label run goes through `--test-dir`; a label that matches nothing fails
the step), then on Windows the widget kit and game UI goldens (`-L "kit_visual|ui_visual" --no-tests=error`,
`junit_kit_golden.xml`; `ui_visual` since U1), then `python tools/ctest_check_skips.py` over every report with
`CONJURE_TEST_ALLOWED_SKIPS=golden` and the leg's `--allow-tag` list (D12: `window`, `downloaded` and `audio_device`
everywhere, `gpu` on Linux), the export smoke (Development leg), and the upload of the reports and
`build/<preset>/test_output` on failure. Both workflows run with `permissions: contents: read` (the `changes`
job also with `actions: read`); `ci.yml` cancels a superseded run for pull requests only.

`.github/workflows/nightly.yml` runs daily at 03:17 UTC and on manual dispatch.

| Job | Purpose |
|---|---|
| `full-matrix-nightly` (Windows), `full-matrix-nightly-linux` | the four build legs of `ci.yml` (no macOS): `windows-msvc-debug` and `linux-gcc-debug` with their `*-nightly` test presets, `windows-msvc-dev` and `linux-clang-sanitize` (scripting off through `configure-args`) with the same filter through `ctest --test-dir ... -LE "benchmark|kit_visual|ui_visual"` (`ui_visual` since U1); the `slow` (scripting hot reload included), `process` and `downloaded` cases run, and only `[window]` and `[audio_device]` (plus `[gpu]` on Linux) may skip |
| `linux-clang-tsan` | Linux; the `linux-clang-tsan` presets: `CONJURE_ENABLE_TSAN=ON`, scripting off, labels `core`, `ecs`, `scene`, `engine`, `audio`, `assets`, `renderer`, `integration` (with `text` and `ui` from U1, D13) and `physics` (amended 2026-12-22, #304), excluding `benchmark`, `build` and, since U1, `ui_visual`; `TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1` with the compiler's `llvm-symbolizer` as `external_symbolizer_path`, after the `suppressions=` entry for `tests/tsan_suppressions.txt` that the test preset puts in front of the caller's value; every target built with ThreadSanitizer, Jolt's lock tracking left out by `cmake/tsan_ignorelist.txt` (below; amended 2026-12-22, #304, #305, #336) |
| `renderer-off-linux` | Linux builds and tests the modules available with rendering, physics, audio, the runtime and the editor disabled. |
| `unity-build` | Windows builds `windows-msvc-dev` with `CONJURE_UNITY_BUILD` and `CONJURE_PRECOMPILED_HEADERS` enabled and runs the selected unit suites. |
| `distribution-export` (Windows), `distribution-export-linux` | `windows-msvc-dist` + `windows-msvc-dev`, `linux-gcc-dist` + `linux-gcc-dev`: `runtime.distribution_symbols` and `runtime.distribution_paths` must be registered, then `ctest -L "process|runtime" --no-tests=error` on the Distribution tree; the Development editor exports a copy of `tests/assets/projects/scripted` with `--distribution`, the export must hold the notices, the three managed assemblies (and `vcruntime140.dll` on Windows), and the exported runtime runs 300 frames headless with scripting, must log its `ExportProbe` line and carries no editor symbols; the managed assemblies are checked for build paths; then the whole unit suite in Distribution (D16): `ctest --preset <dist-preset> --output-junit junit_dist.xml` and `ctest_check_skips.py` with `--allow-tag window`, `audio_device` and `downloaded` (plus `gpu` on Linux), the reports and `test_output` uploaded on failure |
| `golden-d3d12-warp` | Windows, `windows-msvc-dev` configured with `-DCONJURE_TEST_GOLDEN_IMAGES=ON` and built; `ctest --test-dir build/windows-msvc-dev --output-on-failure -L golden --no-tests=error --output-junit junit_golden.xml`, run serially because WARP already spreads each frame over the cores (`--no-tests=error` keeps a configure that registered no golden case red instead of green with zero image comparisons); then Check skips, `ctest_check_skips.py` over `junit_golden.xml` with no `--allow-tag` (and no allowed label), run whenever the golden step passed or failed; `junit_golden.xml` and `test_output` uploaded on failure (the gate) |
| `golden-vulkan-lavapipe` | Linux runs the GPU golden cases with `linux-gcc-dev`, `CONJURE_TEST_GOLDEN_IMAGES=ON` and Mesa lavapipe. The skip check requires every case to run. This job alone sets `continue-on-error: true`. |
| `benchmarks-ci-class` (Windows), `benchmarks-linux` | `windows-msvc-dev` and `linux-gcc-dev`: `conjure_benchmarks --class ci --enforce --out build/bench-<name>.json`; the job fails on a breach or a `SKIPPED` row; results appended to the job summary and uploaded as the `bench-windows` / `bench-linux` artefact (the workflow has read permissions only, no history branch is written) |

Nightly jobs set `CONJURE_TEST_ALLOWED_SKIPS` to the empty string. Only the tags each job explicitly allows
can excuse a skip. Neither GPU golden job allows any tag. The `style-and-headers` job runs
`python tools/ctest_check_skips.py --self-test` to check the tag policy in both workflows.

Scripts under ThreadSanitizer (amended 2026-12-23, #362). After its test step, and also when that step failed, the
`linux-clang-tsan` leg configures the same tree again with `CONJURE_WITH_SCRIPTING=ON` and `CONJURE_BUILD_MANAGED=OFF`,
builds `conjure_scripting_tests` and runs the test preset `linux-clang-tsan-script-load`: the cases of
`tests/scripting/test_script_background_load.cpp`, which load prefabs on workers over the null host, so no CoreCLR
starts. The step needs the .NET host pack on the machine, stops with an error without it, and allows no skipped case.
The first step's labels and skip rules are unchanged.

ThreadSanitizer exceptions (amended 2026-12-22, #304, #336). An exception is allowed only for a race whose two accesses
are both inside one third-party library, with the reason, the evidence and what it costs beside the entry; nothing of
the engine's is ever listed, it is fixed instead. There are two files, and the narrower one is preferred.

- `cmake/tsan_ignorelist.txt` names functions that a Clang build leaves uninstrumented (`-fsanitize-ignorelist`, 3.8):
  the accesses a listed function makes itself go unrecorded, while what it calls and the locks it takes stay
  instrumented. Its one entry is Jolt's `JPH::Mutex::try_lock()`: with Jolt's asserts on, a mutex remembers the thread
  that holds it, and `try_lock()` reads that id in an assert before it takes the lock, a harmless race. It was the only
  report of the `physics` label. A runtime suppression of the same function would be the wrong tool: it matches a frame
  on either side of a race, so it would also hide the engine destroying an object whose Jolt mutex is still in use,
  which the ignorelist leaves reported.
- `tests/tsan_suppressions.txt` holds runtime suppressions, which the `linux-clang-tsan` test preset names in
  `TSAN_OPTIONS`. Its two entries, `race:libvulkan_lvp.so` and `race:libLLVM.so`, cover Mesa's software Vulkan driver
  racing with itself on threads it creates (its queue thread frees a per-scene fence while a rasteriser still holds its
  mutex, and its rasterisers share shader-compiler memory in LLVM). The driver is a stripped system library, so the
  entries can only name the two modules, and a module entry hides every race that has a frame of that module on either
  side. Under the software driver ThreadSanitizer therefore no longer reports these faults of the engine's: a write to
  memory that a driver thread is reading, such as a mapped buffer a frame in flight uses; two engine threads calling
  into the driver at once where Vulkan leaves the synchronisation to the caller; an engine callback that the driver runs
  on one of its threads racing with another engine thread; and, under the LLVM entry, a race on the tests' own allocator
  (`tests/support/src/tracked_global_new.cpp`), which sits under every allocation LLVM makes. The validation layer does
  not report the first of these, and a hardware driver has no ThreadSanitizer run. The fence race can also be reported
  as "destroy of a locked mutex" or "unlock of an unlocked mutex"; those kinds are left unsuppressed, so a red nightly
  with one of them and both stacks in `libvulkan_lvp.so` is that known race (#336), not a new one.

### 7.4 Definition of done for a module

1. Public headers compile alone (`conjure_header_check`) and contain no third-party includes;
   `engine/src/<module>/README.md` exists: purpose, main types, threading model, how to test.
2. `tests/<module>/` contains every file in 5.2 for the module; every public type has the universal
   four; every `result` error code has a test; all cases pass on the four build-and-test legs of `ci.yml`
   (the fifth PR job, `style-and-headers`, runs no test cases; there is no macOS leg).
3. If the module has backends, a `null` backend with a stats recorder exists and is what tests use;
   the real backend is tagged `[window]` / `[gpu]` and runs locally.
4. Every test leaves `memory_guard` clean and logs no unallowed ERROR.
5. Hot paths have `CONJURE_CHECK_NO_ALLOCATIONS` tests and, where listed in 7.1, a benchmark whose
   `desktop` thresholds pass with `conjure_benchmarks --class desktop --enforce --filter <module>.*`
   on the author's machine (stated in the PR).
6. New component type -> entity in `feature_test` (D8a); new binding -> script call in `feature_test`
   (D8b); new editor command -> a JSON fixture in `tests/editor/data/commands/` (D8c); new feature -> a
   `Conjure.Diagnostics.Check` (D8d). `test_feature_test_scene` and `test_feature_test_replay` pass.
7. The docs lane writes and updates the C++ guides, the other Learn the Source pages and the Create with Conjure
   pages (`AGENTS.md` section 6). The change lists DOCS OWED (each page and the change it needs) in its report and
   commit body, and makes only the docs edits that `docs.check`, `docs.generated_up_to_date` and the strict site
   build need: a new module's handbook stub and its `mkdocs.yml` navigation entry in the Engine section of Learn the
   Source, and the output of `python tools/docs.py regenerate` after a public header changed (generated text only,
   never authored prose). A new public header needs nothing in Create with Conjure (amended 2026-12-11 with
   `16_documentation.md` D1 and D5: Create holds no C++, so no header is named under `docs/api/` any more).
   `docs.check` passes.
8. If the module adds a system, `test_determinism` still passes with 0, 2 and 8 threads; if it
   participates in the frame loop, at least one `tests/integration` case exercises it.
9. Zero warnings under the project warning set, `check_style.py` clean, `dotnet format --verify-no-changes`
   clean for managed sources (D17), nightly TSan clean for anything touching the job system, no unexpected
   skips.
10. Code review completed, conventional commit subject, commit builds and passes `ctest` locally.

### 7.5 Interactive and stress checks of the editor (owner, 2026-12-15 and 2026-12-16)

The automated suites prove behaviour; they do not show how the editor feels and holds up in use. So:

1. **Each wave's check round** adds a real-mouse interactive test of what that wave changed: the changed buttons,
   panels, menus and tools used, scene objects moved and edited, play started and stopped where the change touches
   it, the rendering watched. Pictures are sampled for an agent to view, and the editor's memory and frame times are
   logged. It runs as long as the changes need, with no fixed length, and leaves the rest of the editor to step 2.
2. **At the end of a full wave** one gate of three checks runs, in order: a full code sweep of the whole tree; the
   long-session clock test, unit tests that start the engine's clock about 30 hours in, as after a long session, and
   check the code that time drives; and an 8-hour real-mouse stress test of the windowed editor, run overnight, that
   covers everything else and makes deliberate attempts to break it through the real mouse and keyboard, with the
   same pictures and logs. The stress test is judged on how things grow over the run, not on their values at its end:
   memory against the scene's entity count, handles, and frame times. For the UI system (`19_ui_system.md`) the full
   wave is U0 through its last U-wave, and the gate runs before the demo games.
3. **The driver is `tools/editor_soak.py`**, tooling outside the engine (`AGENTS.md` rule 12): it drives the editor
   through its existing protocol and the operating system's input, and adds no engine or editor code. It starts the
   editor as the screenshot tool does, on a copy of a project in a run root apart from the repository, which it
   empties at the end. The copy's scenes lose the scripts that reach outside the editor at Play (feature_test's
   InputProbe writes the clipboard), since a soak presses Play over and over. The driver acts on the points of a
   hand-measured map of the default layout (`tools/editor_soak_layout.json`). Menu items that would leave the run or
   reach outside it are never chosen, an asset row's menu, whose items open Explorer or write the clipboard, is only
   opened, no key chord copies, cuts or pastes, and a dialog that an item opens is closed with Escape, never typed
   into. A run's editor plays no sound. Its docstring lists every option.
   - A check round runs `python tools/editor_soak.py --editor <conjure_editor> --minutes N --focus AREA[,AREA]` on
     the areas the wave changed (`--areas` lists them), or `--scenario FILE` for a set of steps, which may end in
     random actions on areas of its own.
   - The end of a wave runs `python tools/editor_soak.py --editor <conjure_editor> --minutes 480 --seed S`.
   - A new or changed map, or a desktop the driver has not run on, first runs
     `--scenario tools/editor_soak_map_check.json`: it opens every menu and context menu and takes their pictures,
     clicking no item.
   - `--replay <folder>/actions.jsonl` runs a run's actions again under the same map, by a driver that writes the
     same line format.

   A scenario names what it acts on: the driver builds each entry into one action from the map's names (a target, a
   menu item through its title, a row's context item through its row), never from raw points. Its only requests are
   `editor.layout.reset`, `editor.state` and `profiler.frame_stats`; no key it presses moves the keyboard focus or a
   list's cursor (Enter, Space, the arrows, Tab, Home, End), apart from the Enter that ends a field's text; no chord
   is one Windows takes itself or one that touches the clipboard; and an entry nests at most ten repeat groups and 24
   levels of values, so a deeper one is refused before it is built. Each line of `actions.jsonl` records how its
   action was made and the format its driver ran it in. A replay builds each action again from that line and the
   current map, and refuses a line whose steps differ or whose format is not the driver's own (a line without one is
   format 1), so a run made under another map, or by a driver that ran its steps otherwise, does not replay. After
   every action, random or not, and between the entries of a repeat group, the driver moves the pointer to rest,
   presses Escape twice and resets the layout, so each action starts with nothing open and every dock, open panel and
   front tab where the map measured them. What lies inside a panel is not reset: a tree's expanded rows, a list's
   scroll, a collapsed section and the selection stay as earlier actions left them.

   Each run writes a folder of its own, `build/soak/<date>-<time>/` unless `--out` names one. `report.md` sums up the
   seed, the actions, the incidents, the memory with the live entities beside it, and the handles and frame times;
   beside it are `actions.jsonl`, `metrics.csv`, `frames.csv`, `pictures/`, `incidents/` and `logs/`. The `entities`
   column of `metrics.csv` is the `entityCount` of the `profiler.frame_stats` the driver requests after each action
   (during Play it counts what the game made too), so a rise in memory is read against the scene's growth; a row
   whose answer carried no count leaves it empty. A hang, a held button with no new frame, a
   crash, a failed capture or a dialog that stays is an incident: its evidence is kept and the editor starts again, up
   to five times. A refused layout reset is an incident that ends the run, since the map's points may then name other
   widgets than it measured. The run stops at once when anyone else uses the mouse or keyboard, and a file named
   `STOP` in its folder ends it before the next step.
4. **The runs take over the maintainer's desktop**, so each one starts only when `python -I tools/desktop_idle.py`
   exits 0, checked just before each start: both of the repository's self-hosted runners idle (`busy` false in
   GitHub's list of them) and five minutes with no mouse or keyboard input, a run's own input included. Exit 1 means
   wait and 2 that the tool cannot tell (no input clock, no answer it can read, fewer than two runners listed); it
   fails closed, so a run starts on neither. A docs picture run takes the same gate. Every run stops at once on the
   maintainer's input (item 3), and the 8-hour stress test at the end of a wave also starts only in a night window,
   so it runs overnight.
5. **A small change outside a check round does not set them off** (`AGENTS.md` section 7: checks match the change).

---

## 8. Threading, ownership, failure handling and headless behaviour

### 8.1 Threading

- doctest assertions run only on the test thread. `headless_engine` owns a job system through
  `engine::application`; all workers are joined in the destructor so no job from one case can touch
  another. `[parallel]` cases start workers through `core::jobs` and join before asserting.
- `log_capture` (mutex) and the allocation counters (atomics) are the only support types touched by
  worker threads. `expect_assert` uses a thread-local active-scope pointer; an assert on a worker
  thread outside a scope fails the case and aborts the process, as it would in the engine.
- Null backend stats are mutex-protected. CTest runs cases in parallel processes; the only shared
  files are read-only `tests/assets` and `tests/.downloaded`; everything written goes to
  `temp_directory` or `outputRoot/<executable>/<case>`. Benchmarks use the real worker count.

### 8.2 Ownership

Fixtures own; tests borrow. `headless_engine` holds the `unique_ptr<application>`; accessors return
non-owning references valid until the fixture dies. doctest re-enters the case body per `SUBCASE`
and reconstructs the fixture, so construction is budgeted at <= 5 ms with null backends: the design target, while the
benchmark `engine.headless_engine_construct` holds the fastest of three to ten starts under 250 ms (7.1; amended
2026-12-22, #346). Code ownership: `tests/support`, `cmake/ConjureTesting.cmake`, workflows, `thresholds.json`, `tools/`
-> test infrastructure; `tests/<module>` -> module owner; `tests/integration`, `tests/downloaded`,
`tests/golden` -> engine owner; `samples/feature_test` -> samples owner, with the rule that whoever
adds a component, binding or command updates it in the same PR.

### 8.3 Failure handling

- Fixture construction failure (project missing, backend creation error) is a `REQUIRE` failure
  with the `core::error` message, never a crash.
- Unmet precondition: exit 77 (3.2); CI fails on unlisted skips. Missing in-repo asset: failure.
  Missing downloaded set inside `conjure_downloaded_tests` (no `tests/.downloaded/` or no stamp
  `tests/.assets_ready`): skip 77 through `CONJURE_TEST_REQUIRE(precondition::DOWNLOADED_ASSETS)`. Pull-request CI
  allows a `[downloaded]` skip by its tag (D12); the nightly full-matrix and TSan jobs do not, so it is red there.
  With the stamp present but a file missing, the case does not skip: it fails at
  `CONJURE_REQUIRE_OK(stage_downloaded_asset_project(...))`, whose `NOT_FOUND` names the file and
  `python tools/download_test_assets.py`.
- Golden mismatch or missing reference outside update mode: failure with `actual.png` / `diff.png`.
  Benchmark over threshold under `--enforce` or missing threshold entry: table printed, exit 1.
- Unallowed ERROR log or live-allocation delta: failure at fixture destruction naming the first
  offending entry or the delta. A crash takes down exactly one CTest entry (D1).
- Timeouts: 120 s per case by default; 600 s for `conjure_integration_tests` and 300 s for
  `conjure_integration_plugin_tests`; 900 s for `conjure_downloaded_tests` (`TIMEOUT 900`, room for the
  `feature_test` scenarios, 600 Debug frames with the real CLR); 600 s for golden.

### 8.4 Headless / null behaviour required of the engine

- `platform::null_backend`: 1280x720 virtual window, consumes injected `input_event`s, no OS calls,
  edge/level key state identical to the glfw backend.
- `rhi::null_device`: resources record their descriptors and return valid handles; command lists
  record pass names, draw and dispatch counts (`null_device_stats`); readback returns zero-filled
  images; the full render graph compiles and executes so renderer tests assert on the stream.
- `audio::null_backend`: virtual clock, voice states, per-group gains, listener position
  (`null_backend_stats`); decoding runs for real. Scripting has no null path: real .NET or skip.
  Golden tests are the one exception to "no GPU": software adapter, off by default.

---

## 9. Integration points

**Needs from other areas**

- core (A/F): `core::set_assert_handler()` returning `assert_action`; `log::add_sink` / `log::remove_sink`
  with `std::shared_ptr<log_sink>`; `core::memory::counters()` (the three atomics) and `memory::snapshot()` plus
  `tracked_allocate` / `tracked_free` used by engine allocators; seedable `core::random::default_engine()`;
  `core::json::document` canonical serialisation (sorted keys, shortest round-trip floats); `core::image`
  PNG load/save over stb; `core::process` (spawn, wait, exit code); `core::jobs` where worker count `0`
  means inline.
- ecs (A): `ecs::world_hash(const world &)` as in 3.4 (`conjure/ecs/world_hash.h`); `component_registry::types()`
  with `component_flags::EDITOR_HIDDEN` (the "internal" flag, R32); stable chunk iteration order; bulk spawn
  through the command buffer.
- platform / rhi / audio (B/F): null backends as in 8.4; `rhi::device_desc::preferSoftwareAdapter`;
  `renderer::read_back(render_target_id)` to RGBA8 (R30). renderer (B): deterministic render mode (fixed
  exposure, constant SSAO noise seed, no temporal passes); offscreen `render_target` without a swapchain;
  queryable pass names (`render_stats::passNames`, `rhi::null_device_stats`); CPU reference tonemap functions
  in a public header.
- physics (B/F): Jolt allocation hooks routed to `core::memory`; contact events sorted by body id pair
  in `physics_world::contact_events()` (R6); sync iterates engine component arrays, not `GetActiveBodies()`;
  sleeping query.
- scripting / bindings (C): `scripting::is_runtime_available()` (R28); `Conjure.TestScripts` built by
  `conjure_add_managed_project()` from `ConjureManaged.cmake` when tests are on; programmatic hot
  reload trigger (`hot_reload_controller::request(true)`); per-function call counters in the native thunks
  (`bindings::call_counters()`); structural requests inside a `Span<T>` query scope are deferred to `query_end`
  (R5); `Conjure.Diagnostics.Check` binding writing to `engine::diagnostics::check_registry`.
- engine (F): synchronous `application::step_frame(double)` (R13); `engine_config` with backend selection (no
  render thread exists, R42); `diagnostics::check_registry`; export as a library call (`engine::export_pipeline`,
  R21); headless boot of an exported folder through `application` (`--project`, `--headless`, `--frames`).
- editor (D): the `editor_core` / `editor_ui` / executable split (D14); `editor::protocol_transport` with
  `tcp_transport`, `stdio_transport` (injectable streams) and `loopback_transport`;
  `command_registry::descriptors()`; `headless_runner` with exit codes 0/1/2/3 and `--keep-going`;
  `protocol_server` on port 0 reporting `bound_port()`; `protocol::MAX_MESSAGE_BYTES`; JSON schemas for
  `scene.query` / `entity.get` / `reflection.components` responses (R15).
- Assets (E) provides the download stamp `tests/.assets_ready`. Integration tests that need a writable
  minimal project copy `tests/assets/projects/minimal/` into a temporary directory.
- The modules (G) integration fixture in `tests/integration/fixtures/sample_plugin/` registers
  `plugin_counter` and its system through `conjure_module_entry`.

**Offers to other areas**

- `conjure_test_support` (wave 1) and `conjure_test_support_engine` (wave 4), `conjure_add_test_module()`
  and the other CMake functions, labels and presets.
- `headless_engine`, `world_builder`, `input_script`, `protocol_client` as the shared basis for unit,
  integration and benchmark code.
- Machine-checked completeness (D8) as the gate the customer asked for.
- CI artefacts (JUnit, golden diffs, benchmark history) and the skip discipline that keeps them honest.

---

## 10. Implementation plan

1. Move `conjure_add_test_module()` from `cmake/ConjureModule.cmake` into `cmake/ConjureTesting.cmake`
   with the signature in 3.8; include doctest's `doctest.cmake` in `third_party/CMakeLists.txt`; add
   `CONJURE_ENABLE_TSAN` and `CONJURE_TEST_GOLDEN_IMAGES`; update `CMakePresets.json` (filters,
   `linux-clang-tsan`).
2. Create `tests/CMakeLists.txt` and `conjure_test_support` (every core-library header in 2.1 plus
   `test_main.cpp` and `tracked_global_new.cpp`); depends only on `core`.
3. Write `tests/support/tests/` (section 11) and `tests/core/` skeleton files so wave 1 implementers
   have the pattern to copy; add `tools/check_style.py` and `tools/ctest_check_skips.py`.
4. Author `tests/assets/`, `tools/test_assets.json` and `tools/download_test_assets.py` (sha256, stamp).
5. Configure the four build-and-test legs and `style-and-headers` in `.github/workflows/ci.yml` (7.3).
6. Wave 2 includes `tests/modules/fixtures/`, null-backend tests and `world_hash` tests (with area A).
7. Wave 4: `conjure_test_support_engine` and its self-tests; `tests/integration/` scenarios in 6.1
   order; `tests/editor/data/commands/` fixtures and the catalogue test; `tests/benchmarks/` harness,
   `thresholds.json` and scenarios in 7.1 order.
8. Wave 5: `samples/feature_test` command file and scripts, `tests/downloaded/`, `binding_exclusions.json`.
9. Golden: `tests/golden/` scenes and `conjure_golden_tests`; generate WARP references, then lavapipe;
   `nightly.yml` with all six jobs. `docs/CONVENTIONS.md` section 6 gains a pointer to 5.1 and 7.4.

---

## 11. Tests of this area's own code (`tests/support/tests/`, `conjure_support_tests`)

Case names use the `"<type> - <behaviour>"` convention; the type prefix is elided after the first.

The engine library's self-tests (`tests/support/tests/engine/`, the ones marked "engine library" below and
`test_golden_image.cpp`) are `conjure_support_engine_tests`. They run headless on the null device except the
`[gpu]` cases, which render on D3D12's software adapter (WARP) behind the `SOFTWARE_GPU_ADAPTER` probe
`test_headless_engine.cpp` installs. The probe asks for D3D12 only, never the platform's backend, because those
cases name D3D12; where D3D12 is not compiled (Linux, macOS) they report 77, which only legs that allow the `[gpu]`
tag accept (D12). A second doctest program, `conjure_support_engine_child`, never registered with CTest, is spawned
to observe a fixture failing its case.

- `test_log_capture.cpp`: `"log_capture - counts per level"`, captures from job threads, ring buffer wraps
  at capacity, destructor fails on ERROR unless allowed, restores previous sinks.
- `test_assert_capture.cpp`: `"expect_assert - records exactly one assert"`, restores handler, nested
  scopes; `"CONJURE_CHECK_ASSERTS - compiles to nothing in distribution"`.
- `test_memory_guard.cpp`: `"memory_guard - clean scope passes"`, leaked block fails check;
  `"allocation_scope - counts std::vector growth"`, zero for arena allocations, counts job threads.
- `test_temp_directory.cpp`: unique per instance, removed on destruction, `write_text` round trip;
  `"leaked_library_directory - each one is a fresh p<pid> directory under leaked_libraries"` (empty, removed on
  destruction when nothing maps a file in it) and construction removing another process's leftover on Windows only
  (amended 2026-12-11, code sweep A14-2).
- `test_truetype_builder.cpp`: the default font, every option set the kit's tests use and the GSUB and GDEF builders
  keep the bytes they had in the kit's tests; the outline glyphs (a ring of two contours whose inner one is a hole, a
  triangle; alternating on- and off-curve flags, bounding box, `hmtx`); the `kern` table's layout (sorted pairs,
  `searchRange`, `entrySelector`, `rangeShift`) and its presence in the font, other tables unchanged (amended
  2026-12-11).
- `test_soft_raster.cpp` (engine library, with or without ImGui): the core alone, on hand-made
  `raster_draw_list`s: coverage with each shared edge drawn once, the scissor (a NaN clip draws nothing), bilinear
  RGBA8 sampling, the bytes pinned before the split from ImGui, SOLID, COVERAGE, and SDF coverage checked against a
  double-precision reference (ramp width per softness, the distance kept unrounded, the alpha multiplied after the
  coverage's one rounding); a missing or mismatched texture samples magenta and is counted; bad indices and an SDF
  edge gain that is not finite, negative or 2^20 or more reject the command; out-of-range triangles, an empty list
  and a moved-from target draw nothing. `test_raster_draw_list.cpp` checks the defaults and the helpers
  `pack_raster_colour`, `sdf_edge_gain` and `sdf_target_pixels_per_bake_pixel`. `test_soft_raster_imgui.cpp` (where
  ImGui exists) keeps the ImGui entry's cases and requires that a real ImGui frame gives the core's bytes and
  statistics for the same triangles (amended 2026-12-11).
- `test_approx.cpp`: vec3 inside and outside tolerance, quaternion sign equivalence, mat4;
  `"StringMaker - prints vec3 and uuid"`.
- `test_test_environment.cpp`: seed and threads from arguments; `"require_precondition - unmet exits 77
  in isolated mode"` (runs a tiny child executable built by the test tree), unmet returns false in
  direct mode.
- `test_headless_engine.cpp` (engine library): constructs and destroys cleanly, repeatedly (the time is
  `engine.headless_engine_construct`'s, 7.1; amended 2026-12-22, #346), 60 frames give 60 fixed
  updates, one frame at 0.1 s gives 6, `load_scene_json` error on bad json, destructor joins job
  threads, rhi stats count submissions. Off-screen: `platform_software_backend()` is D3D12 on Windows and VULKAN
  elsewhere; the default options keep the null device and no off-screen target; `read_back_offscreen` answers
  `NOT_AVAILABLE` on the null device and with the renderer off (an off-screen size is then ignored); an off-screen
  size on the null device fails construction exactly once, through `engine_config::validate` (a child case);
  `[gpu]` a D3D12 software device, lit and with the ambient-occlusion debug view, answers `INVALID_STATE` before a
  camera drew, then reads back a target of the asked size, while `rhi_stats()` stays zero.
- `test_input_script.cpp`: events delivered on exact frame, out-of-order insertion sorted, key pressed
  then held. `test_world_builder.cpp`: `spawn_many` count in one archetype, `spawn_hierarchy` total and
  depth match shape, `mark_dirty_fraction` deterministic for seed.
- `test_protocol_client.cpp`: in-process ping, tcp ping on ephemeral port, buffers events between
  sends, `send_raw` garbage returns error document, closed port returns error.
- `test_golden_image.cpp`: identical passes, one pixel off by 5 passes, 1 percent pixels off fails,
  a wholly wrong 33x33 block at 640x360 passes the defaults (the D11 blind spot) while a 34x34 one fails,
  size mismatch fails, writes actual and diff on failure, missing reference reported. References: the file
  cases name PNG explicitly and the default path ends in `d3d12.jxl`; a JPEG XL reference written in update mode
  reads back the same pixels (the update-mode halves run in a second process with `--conjure-update-golden`); a
  `.jxl` holding PNG bytes is unreadable. Rendering: `platform_backend_name()` is `"d3d12"` on Windows and
  `"vulkan"` elsewhere; `render_offscreen` is refused while golden images are off; `render_headless` rejects a zero
  or oversized extent and, without a project, a relative or scheme-qualified path before building a fixture,
  returns `engine::project::load`'s error for a missing project or a project file that is not JSON, names only
  `"d3d12"` and `"vulkan"`, answers `UNSUPPORTED` naming the rhi backend for a backend the build cannot render
  on, and refuses instead of returning an image nothing rendered into (the `"null"` name, a host without WARP, a
  scene with no camera, `settleFrames` 0, a missing scene file, a build without the renderer); `[gpu]` it draws a
  one-quad scene at size from an absolute path in an in-memory project and from a project-relative path in a
  mounted one, running the `registerSystems` system once per settled frame, and draws the ambient-occlusion debug
  view as grey on request.
- `test_stress_sample.cpp` (engine library, only where `editor_core` is built): `headless_editor_options` is
  headless, without a protocol server, trusted, quiet, with a scratch user folder; `stress_sample_mesh_id` is the
  uuid the sidecar records for `mesh/0`, equals the committed command file's, and fails for a missing or malformed
  sidecar and one without `mesh/0`; the stage leaves out the generated scenes; `replay_stress_sample` runs every
  request, counts the scene's entities and saves the scene, stops at a failed request and reports it in the
  summary rather than as an error, and fails for a command file it cannot read and an editor that does not start.
- `test_binding_exclusions.cpp` (engine library, only where the bindings are built): an empty list and valid entries
  keep the rules, in document order with their id and reason; a schema other than 1 (the entries still read) and no
  `exclusions` array each give their own message; a stale name, a repeat (the first entry kept, and a repeat of an
  entry left out for its reason still counted) and a missing, empty or multi-line reason each give their own message
  and leave the entry out; `load_binding_exclusions` reads a file, succeeds with the problems of one that breaks a
  rule, and fails for a missing file or one that is not JSON.
- `test_benchmark.cpp` (in `tests/benchmarks/tests/`): `summarise` exact p50/p95/p99 on known samples,
  allocation gate exact, `load_thresholds` missing scenario is unthresholded, `--enforce` fails on
  breach, `write_json` round trip.
- `test_check_registry.cpp` (in `tests/engine/`): report from two threads, `all_passed` and `failed_count`.

---

## 12. Out of scope / future

- Thread-count invariance of Jolt results is not asserted (Jolt guarantees determinism for identical
  inputs on the same binary and documents that callback order is thread dependent); the determinism
  test varies thread count only with physics disabled. Revisit if Jolt documents the guarantee.
- A self-hosted desktop-class runner to gate `desktop` thresholds in CI; MoltenVK golden images on
  macOS; Vulkan lavapipe stays `continue-on-error` until stable.
- Tighter golden limits, calibrated against the committed WARP and lavapipe references (6.2): a connected-region
  criterion (fail when the mismatching pixels form one region larger than, say, 256 pixels, which tells a missing
  object from edge noise) or a lower mean absolute error limit. Until then the D11 limits stand; the 33x33-block
  self-test flips once the limits reject that block (a mean absolute error limit below 0.904, or a default region
  limit below 1,089 pixels).
- A pure-managed `Conjure.Managed.Tests` project (xunit; the `[dotnet]` cases of 5.3 stand in); libFuzzer fuzzing of the
  protocol codec and scene loader; coverage reporting (llvm-cov) nightly; the sanitizer job with scripting enabled once
  a CoreCLR-under-ASan recipe is proven.
