# benchmarks

The 10,000-entity benchmark harness of `docs/design/08_testing.md` (D10, 2.4, 3.6, 4.7, 7.1) and the
`tests/benchmarks` directory `09_cross_area_resolutions.md` section 4 items 13(c) and 14(d) owed since wave
2: an in-house measure loop (fixed or bounded sampling, min / p50 / p95 / p99, the exact
allocation count of the worst iteration), `thresholds.json` with the `desktop` and `ci` machine classes, one
scenario file per module and one CTest entry per scenario under the label `benchmark`. Benchmarks are not
part of the default `ctest` run (the test presets exclude the label); they run with `-L benchmark` or by
hand.

## Layout

| Path | Contents |
|---|---|
| `include/conjure/bench/benchmark.h` | `machine_class`, `bench_threshold`, `bench_options`, `AUTO_JOB_THREAD_COUNT`, `bench_statistics`, `bench_result`, `bench_context` (`measure`, `measure_fastest`, `set_default_job_thread_count`, `set_items`, `add_phase`, `skip`, `fail`, `jobs`), `bench_descriptor`, `bench_registry`, `CONJURE_BENCHMARK(name)`, `percentile`, `compute_statistics`, `resolve_job_thread_count` |
| `include/conjure/bench/bench_runner.h` | `parse_command_line`, `matches_filter`, `parse_machine_class`, `scenario_thresholds`, `bench_runner` (`load_thresholds`, `run`, `run_all`, `exit_code`, `write_json`, `summarise`, `format_line`), the exit codes |
| `src/benchmark.cpp`, `src/bench_runner.cpp` | the harness library `conjure::bench_harness` (depends on `conjure::core` and `conjure::test_support`) |
| `src/bench_main.cpp` | the executable's entry point: command line, main thread, WARN console, seed, run, JSON output |
| `bench_support.{h,cpp}` | build-time paths (shader index, managed SDK, test scripts), the .NET probe, `scratch_directory`, `random_transform`, `spawn_hierarchy` |
| `bench_core.cpp`, `bench_ecs.cpp`, `bench_scene.cpp`, `bench_assets.cpp`, `bench_physics.cpp`, `bench_render_null_frame.cpp`, `bench_render_extract.cpp`, `bench_render_lists.cpp`, `bench_bindings_spawn.cpp`, `bench_scripts_update_phase.cpp`, `bench_ui_dispatch.cpp`, `bench_ui_property_set.cpp`, `bench_full_frame_10k.cpp`, `bench_editor.cpp` | the scenarios, one file per module or measurement (`bench_render_null_frame.cpp` holds five `renderer.*` rows, `bench_render_lists.cpp` the other two, `bench_render_extract.cpp` `engine.render_extract_8_views` and the six `engine.post_volumes_*` rows, and `bench_bindings_spawn.cpp` the four `bindings.entity_spawn_1k*` rows and the three `bindings.entity_create_named_10k*` rows; the two UI files, which share the HUD fixture loader of `bench_ui_support.h`, are built with the bindings; the editor file, the widget kit's frame budgets, is built with the editor only) |
| `bench_prefab.cpp` | [Prefab Apply and Follow](#prefab-apply-and-follow) at 1,000 and 10,000 copies. |
| `bench_headless_engine.cpp` | `engine.headless_engine_construct` times one checked fixture construction per sample. Both classes require the fastest sample to take at most 250 ms. |
| `thresholds.json` | `{"version": 1, "scenarios": {"<module>.<scenario>": {"desktop": {"min_ms", "p50_ms", "p95_ms", "p99_ms"}, "ci": {...}, "allocs": n}}}`; a missing `allocs` means "not checked", a time of 0 means "not checked"; a class that sets no limit (no time above 0, absent or all 0, and the entry has no `allocs`) leaves the scenario `UNTHRESHOLDED` for that class; any other member (a misspelled `p50ms` or `dekstop`) is rejected when the file loads |
| `tests/` | `conjure_benchmarks_tests` (label `unit;benchmarks`): `test_benchmark.cpp`, `test_bench_runner.cpp`, the self-tests of 08 section 11 |

The executable links `tests/support/src/tracked_global_new.cpp` like every test executable (08 D3), so
`conjure::testing::allocation_scope` counts the process's heap allocations, std containers included (on Linux not
those of threads started by code from outside the build, such as a graphics driver's; `tracked_global_new.cpp`).
Jolt's allocations arrive through the physics module's `core::memory` hooks, so the physics gates see them too.

## Running

```
python tools/build.py --preset windows-msvc-dev --build-dir build/mod_bench --target conjure_benchmarks --test -L benchmark
build/mod_bench/bin/conjure_benchmarks --list
build/mod_bench/bin/conjure_benchmarks --filter "scene.*" --threads 8
build/mod_bench/bin/conjure_benchmarks --class ci --enforce --out bench.json
```

Command line: `[--class desktop|ci] [--enforce|--no-enforce] [--filter <glob>] [--out <file>]
[--threads N|auto] [--thresholds <file>] [--iterations N] [--warmup N] [--entities N] [--seed N] [--list]
[--help]`. Defaults: 200 measured iterations after 20 warm-up iterations, 10,000 entities, `desktop`, seed
`0x5EED`, `--threads auto`, the `thresholds.json` next to the sources.

`--threads` follows the engine's `jobs_settings` (`06_engine_loop.md`, `08_testing.md` D4 `--jobs`): `auto`
(the default, `AUTO_JOB_THREAD_COUNT`) is `hardware_concurrency - 1` clamped to 1..16, the worker count the
engine starts with; `0` starts the benchmark job system, and `engine::application` in the full-frame
scenarios, with **no workers**, so every job and every PARALLEL system runs inline on the main thread, the
mode the determinism tests use; any other N is that many workers (at most 256). The report line's
`threads=` carries the resolved value, so `threads=0` means inline.

Thresholds are **enforced in Development and Distribution** (a breached or missing entry exits 1) and
**reported only in Debug** (the compile definition `CONJURE_BENCH_ENFORCE_DEFAULT`); `--enforce` and
`--no-enforce` override either. An entry that sets no limit for the selected class counts as missing: the row
is `UNTHRESHOLDED`. A scenario whose machine precondition is unmet (no .NET runtime, no managed SDK, no shader
index) is reported `SKIPPED` and the run exits 77 when every selected scenario skipped, which CTest shows as
*Not Run*. A scenario is `FAILED` with a `reason` whatever its figures say when it returned without calling
either `measure()` or `skip()` (a forgotten skip would otherwise pass every threshold over zero samples, 08
D12) or when it called `bench_context::fail(reason)` (the full-frame scenarios do when a measured
`step_frame()` returned an error, the application requested quit, or the fixture's own sample vectors grew
inside the measured loop). Such a scenario failure is not a threshold verdict: it **exits 1 in every
configuration**, Debug and `--no-enforce` included, so the `benchmark.*` CTest entries of a Debug tree still
catch a broken scenario. `benchmark.<name>` entries carry the labels `benchmark` and `<module>`, the
`[dotnet]` ones also `scripting` and `dotnet`.

After the run the runner prints `benchmark: thresholds entry '<name>' matches no registered scenario` for
every `thresholds.json` entry that names none of the registered scenarios (all of them, whatever `--filter`
selected), so a renamed scenario or a misspelled entry does not leave its limits applying to nothing unseen.
The warning does not change the exit code. A build with physics, the renderer or scripting compiled out
(`CONJURE_WITH_PHYSICS/RENDERER/SCRIPTING=OFF`) registers none of the scenarios that need the module (its own
rows and the matching `engine.full_frame_10k_*` row) and therefore names their entries.
`engine.full_frame_10k_stress_sample` is registered only where physics, the renderer and the editor core
(`conjure::editor_core`, with `conjure::test_support_engine`) are all built; the executable then links both, since
the row stages and replays the sample through `conjure/testing/stress_sample.h`. A build without the editor
therefore names its entry too.

Every scenario prints one machine-readable line, and the full-frame and physics sync scenarios one more
per reported sub-phase:

```
benchmark name=<name> phase=total status=PASSED|FAILED|UNTHRESHOLDED|SKIPPED iterations=<n> items=<n>
    threads=<n> min_ms=<f> median_ms=<f> p95_ms=<f> p99_ms=<f> max_ms=<f> allocs=<n>
    [warmup=<n>] [threshold_min_ms=<f>] [threshold_p50_ms=<f> threshold_p95_ms=<f> threshold_p99_ms=<f> threshold_allocs=<n>] [reason="..."]
benchmark name=<name> phase=<PHASE> status=... min_ms=... median_ms=... p95_ms=... p99_ms=... max_ms=...
```

`reason` (SKIPPED and FAILED rows) is double-quoted with `"` and `\` escaped by a backslash, so a Windows
path or a quoted error message keeps the line parseable. `--out` writes the same figures as JSON
(`version`, `class`, `enforce`, `iterations`, `warmup`, `results[]` with `name`, `status`, `iterations`,
`threads`, `items`, the five statistics, `allocs`, `threshold` when one applies, `reason` when one exists,
`phases[]`).

## Prefab Apply and Follow

Use `--filter "scene.prefab_*"` to run the four in-memory scenarios. Each 10k run fails
if its median exceeds 15 times its own 1k baseline. See
[Measure Prefab Changes Across Many Copies](../../docs/handbook/development/testing-and-benchmarks.md#measure-prefab-changes-across-many-copies)
for the timed work and the checks outside the timer.

## Scenarios and the measured numbers of the reference machine

Windows 11, MSVC 19.51 (VS 18), 16 hardware threads, Development configuration (`windows-msvc-dev`, build
directory `build/perf_integration_dev`), default options (200 iterations, 20 warm-up, 10,000 entities,
`desktop` class, `--threads auto` = 16 workers), the integration of the performance round of 2026-11
(`conjure_benchmarks --class desktop --enforce --out build/perf_final_dev_run.json`, one enforced run of all
20 scenarios on an otherwise idle machine with the round's final code: the module owners' allocation fixes and
the integrator's job-system change, a 50 us spin window before a thread sleeps and a test-and-test-and-set
queue lock that parks after a bounded spin, the form the review of the integration settled on, `core/jobs`
README). Figures are the `median_ms` / `p99_ms` / `allocs` the run printed; the budgets are the `desktop`
column of 08 7.1 for the 17 scenarios of the run that the design lists. The three scenarios the design table
does not list take their budgets from elsewhere: `scene.snapshot_capture_restore_10k` from 13_scene.md 3.14 (play/stop
round trip < 50 ms), `renderer.null_frame_10k` from ARCHITECTURE.md 11 (`bench_render_null_frame < 3 ms`,
allocation-free like every renderer row) and `physics.step_2k_settling` as described under deviations
(not a design budget).

| Scenario | items | median_ms | p99_ms | allocs | desktop budget (p50 / p99 / allocs) | status |
|---|---|---|---|---|---|---|
| `core.job_parallel_for_1m` | 1,000,000 | 0.052 | 0.085 | 0 | 0.500 / - / 0 | PASSED |
| `ecs.iterate_100k` | 100,000 | 0.049 | 0.062 | 0 | 0.150 / - / 0 | PASSED |
| `ecs.spawn_destroy_10k` | 2,000 | 0.243 | 0.288 | 0 | 1.000 / - / 2 | PASSED |
| `ecs.query_changed_10k` | 10,000 | 0.004 | 0.004 | 0 | 0.050 / - / 0 | PASSED |
| `scene.transform_propagation_10k` | 10,000 | 0.173 | 0.480 | 0 | 0.400 / - / 0 | PASSED |
| `scene.transform_propagation_10k_sparse` | 10,000 | 0.136 | 0.411 | 0 | 0.100 / - / 0 | FAILED |
| `scene.snapshot_capture_restore_10k` | 10,000 | 14.6 | 16.5 | 99,918 | 50.0 / - / n/a | PASSED |
| `scene.load_10k` | 10,000 | 34.4 | 36.9 | 130,016 | 250.0 / - / n/a | PASSED |
| `physics.step_10k_active` | 10,000 | 3.864 | 4.469 | 0 | 8.000 / - / 0 | PASSED |
| `physics.step_10k_sleeping` | 10,000 | 0.091 | 0.127 | 0 | 0.800 / - / 0 | PASSED |
| `physics.sync_10k` | 10,000 | 0.075 | 0.111 | 0 | 0.300 / - / 0 | PASSED |
| `physics.step_2k_settling` | 2,000 | 1.177 | 1.610 | 0 | 3.000 / - / 0 | PASSED |
| `renderer.extract_10k` | 10,000 | 0.141 | 0.190 | 0 | 1.000 / - / 0 | PASSED |
| `renderer.null_frame_10k` | 10,000 | 0.779 | 1.179 | 0 | 3.000 / - / 0 | PASSED |
| `scripting.update_10k` | 10,000 | 0.189 | 0.229 | 0 | 2.500 / - / 0 | PASSED |
| `scripting.update_10k_dod` | 10,000 | 0.005 | 0.010 | 0 | 0.600 / - / 0 | PASSED |
| `scripting.native_call_100k` | 100,000 | 1.244 | 1.913 | 0 | 10.0 / - / 0 | PASSED |
| `engine.full_frame_10k_transform_render` | 10,000 | 0.470 | 0.552 | 0 | 4.000 / 8.000 / 0 | PASSED |
| `engine.full_frame_10k_physics` | 10,000 | 3.829 | 4.511 | 0 | 12.0 / 16.0 / 0 | PASSED |
| `engine.full_frame_10k_scripts` | 10,000 | 0.119 | 0.217 | 0 | 5.000 / 10.0 / 0 | PASSED |

Sub-phases of `physics.sync_10k` in the same run: `physics.pull_transforms` median 0.073 ms (p99 0.110),
`physics.contact_events` 0.000 ms (no listeners, nothing to collect), `SERIAL_PULL` 0.255 ms (p99 0.295), the
serial fallback whose 0.43 ms the first integration run reported as the breach (09 item 15(j)); the frame cost
of the sync is the parallel one. Every allocation gate holds (19 of 20 scenarios PASSED under `--enforce`); the
one red row is the time budget of `scene.transform_propagation_10k_sparse` (p50 0.136 ms against 0.100), whose
arithmetic is under deviations. The owners' own run before the job-system change (`build/perf_engine_dev_run.json`)
had the same 19 green rows with the dispatch-bound scenarios higher: `core.job_parallel_for_1m` 0.099,
`ecs.iterate_100k` 0.113, `scene.transform_propagation_10k` 0.225, `_sparse` 0.150, `physics.sync_10k` 0.109,
`engine.full_frame_10k_transform_render` 0.571 ms. The integrator's run with the ticket lock the round first
used (`build/perf_integration_dev_run.json`) sat between the two: `core.job_parallel_for_1m` 0.042, `_sparse`
0.125, `scene.transform_propagation_10k` 0.172, `physics.sync_10k` 0.068 ms; the parking lock's compare-exchange
and backoff path costs the dispatch-bound rows about 0.01 ms against a FIFO ticket, the price of a waiter that
lost its core no longer stalling the whole pool (`core/jobs` README).

`assets.first_scan_100` is not in the table: it was added after that run (code sweep F243) and is a disk
benchmark, whose figures say more about the drive than about the code. Its measurements are under
"Deviations and open points". `physics.step_10k_sleeping_1k_triggers` is not in the table either: it was added
after that run (code sweep F408), and its Debug figures and the reasoning behind its budget are under the same
heading.

The `editor.*` rows (docs/design/04b_editor_widget_kit.md 3.16.10 item 4) are not in the table either: they
came with the widget kit's phase 5, measured on the same machine in a Development tree of their own
(`windows-msvc-dev`, `build/mod_bench`, configured over the Debug tree's dependency sources) with default options,
one enforced run of `--filter "editor.*"` on 2026-11-25 while other agents built in other trees, so the figures are
an upper bound. The budgets of the default layout and the hierarchy are 3.16.10's; the console's are harness guards
(see "Deviations and open points").

| Scenario | items | median_ms | p99_ms | allocs | desktop budget (p50 / p99 / allocs) | status |
|---|---|---|---|---|---|---|
| `editor.default_layout_frame` | 14,930 vertices | 0.179 | 0.477 | 195 | 1.000 / - / n/a, vertices <= 19,409 | PASSED |
| `editor.hierarchy_frame_10k` | 10,000 | 0.010 | 0.029 | 0 | 0.150 / - / 0 | PASSED |
| `editor.hierarchy_frame_100k` | 100,000 | 0.010 | 0.017 | 0 | 0.150 / - / 0 | PASSED |
| `editor.console_frame` | 10,000 | 0.033 | 0.036 | 0 | 0.150 / - / 0 | PASSED |
| `editor.console_scroll_ligatures` | 10,000 | 0.207 | 0.387 | 60 | 0.500 / - / n/a | PASSED |

The Debug tree (`build/debug`) of the same day reports the default layout at 1.36 ms (14,906 vertices: the status
bar's build segment says "Debug"), both hierarchy rows at 0.051 ms, the steady console at 0.091 ms and the scrolled
one at 1.42 ms; Debug only reports thresholds.

### Full-frame rows, 2026-12-09

The four `engine.full_frame_10k_*` rows were measured again on 2026-12-09, on an idle machine, in Development trees:
`windows-msvc-dev` (MSVC) on Windows and `linux-gcc-dev` (GCC) on Linux. `engine.full_frame_10k_stress_sample` is
the frame of `samples/stress_test` and was not in the table above. Every row passes its `desktop` budget; no
threshold changed. The Windows figures:

| Scenario | items | median_ms | p99_ms | allocs | desktop budget (p50 / p99 / allocs) | status |
|---|---|---|---|---|---|---|
| `engine.full_frame_10k_transform_render` | 10,000 | 0.47 | 0.69 | 0 | 4.000 / 8.000 / 0 | PASSED |
| `engine.full_frame_10k_physics` | 10,000 | 4.0 | 4.7 | 0 | 12.0 / 16.0 / 0 | PASSED |
| `engine.full_frame_10k_stress_sample` | 10,000 | 4.5 - 4.9 | 5.5 | 0 | 12.0 / 16.0 / 0 | PASSED |
| `engine.full_frame_10k_scripts` | 10,000 | 0.13 | 0.17 | 0 | 5.000 / 10.0 / 0 | PASSED |

The stress sample's median was 4.5 to 4.9 ms. The Linux run recorded the median alone:

| Scenario | items | median_ms | p99_ms | allocs | desktop budget (p50 / p99 / allocs) | status |
|---|---|---|---|---|---|---|
| `engine.full_frame_10k_transform_render` | 10,000 | 1.09 | - | - | 4.000 / 8.000 / 0 | PASSED |
| `engine.full_frame_10k_physics` | 10,000 | 5.75 | - | - | 12.0 / 16.0 / 0 | PASSED |
| `engine.full_frame_10k_stress_sample` | 10,000 | 6.76 | - | - | 12.0 / 16.0 / 0 | PASSED |
| `engine.full_frame_10k_scripts` | 10,000 | 0.24 | - | - | 5.000 / 10.0 / 0 | PASSED |

A Windows tree first configured from a shell without the MSVC environment once built Development at `/Od` and ran
these rows 4 to 30 times slower. The configure now refuses such a tree and prints the repair command
(`conjure_derive_config_flags`, `cmake/ConjureConfigs.cmake`): configure Windows trees through `tools/build.py`.

## What each scenario does

- `core.job_parallel_for_1m`: one `job_system::parallel_for` over 1,000,000 `u32` items (an increment each)
  with the default grain of the per-index helpers (`count / (workers * 4)`), the body a `std::function`
  built once: the dispatch and join cost of the job system with next to no work per range.
- `ecs.iterate_100k`: 100,000 `{position, velocity}` entities, one PARALLEL integrating system over chunks
  (the documented `context.view<...>().parallel_for_each_chunk` idiom, whose query keeps its matches in a
  `small_vector<archetype *, QUERY_INLINE_MATCHES>`) run through `scheduler::run_phase(UPDATE)`; stages run
  inline here, and a warmed-up phase allocates nothing in either mode (stage jobs complete on a stack-held
  `core::jobs::job_fence`).
- `ecs.spawn_destroy_10k`: 10,000 live entities; every iteration records 1,000 destroys and 1,000 creates
  with two components into one `command_buffer` and flushes it.
- `ecs.query_changed_10k`: 10,000 `{position, marker}` entities; every iteration writes `marker` on the
  first 5 % (contiguous in chunk order) and runs a `changed<marker>` query that reads them into `position`.
- `ecs.renderer_loop_*`, `ecs.sound_loop_*`, `ecs.physics_loop_*` (`20`, `200` and `1000_archetypes`): the same
  100,000 `{position, velocity}` entities spread evenly over that many archetypes, which differ in the tags they
  hold; every second archetype holds a `marker` as well. Each measures what a query costs per archetype in one
  shape the engine uses. The renderer's loop makes its query anew, stays without a tag and reads an optional
  column by chunk. The sound system's makes a view anew and goes row by row with an optional column. The physics
  step's keeps its query object, resets it and visits only the chunks written since the last step, one in every
  archetype.
- `scene.transform_propagation_10k` / `_sparse`: `spawn_hierarchy` (100 roots, depth 3, four children per
  node, padded to 10,000) with random transforms; every iteration moves every root (or 10 % of them) and runs
  the TRANSFORM phase (`scene.apply_hierarchy_changes` + `scene.propagate_transforms`).
- `scene.snapshot_capture_restore_10k`: `scene::capture` followed by `scene::restore` of the same 10,000.
- `scene.load_10k`: the hierarchy saved once into a `memory_file_system`; every iteration is
  `scene_manager::load_file(REPLACE)` plus `unload`.
- `assets.first_scan_100`: the first `asset_database::scan()` of a project folder on disk (a
  `native_file_system` over a scratch directory) holding 100 sources without a `.meta`: one `.meta` per source
  through `write_file_atomic`, which flushes each to the storage device before the rename (code sweep F243),
  plus the walk, the hashing and the `db.bin` snapshot. Every iteration scans a project of its own, built
  before the measured loop, because a scan is a first scan only once; the row fails when a scan did not create
  one `.meta` per source. The source count is one per 100 of `--entities` (100 by default; `--entities 100000
  --iterations 5 --warmup 1` measures a 1,000-source project). Two phases put the flush on its own, each over
  20 folders of 100 `.meta`-sized files: `META_WRITES_ATOMIC` (`write_file_atomic`: temporary, flush, rename)
  and `META_WRITES_PLAIN` (`write_file`: no temporary, no flush).
- `physics.step_10k_active`: 10,000 dynamic unit boxes resting awake (sleeping disabled) on a static slab,
  one fixed step (push, step, pull, collect) per iteration. The time of `collect_contact_events()` in the
  measured steps is reported as the phase `physics.contact_events` (never thresholded): the step before it
  makes one contact record per box, so this is the collection at work, which `physics.sync_10k` does not
  time (nothing steps between its runs).
- `physics.step_10k_sleeping`: the same grid created `START_ASLEEP` after 600 settle steps.
- `physics.step_10k_sleeping_1k_triggers`: the sleeping grid plus 1,000 static trigger volumes (a static
  `rigid_body` with one trigger `box_collider`), one over each block of 5 x 2 boxes, so every box sits in
  exactly one volume. Jolt keeps each static trigger an active kinematic sensor that sees the sleeping boxes
  (code sweep F408, 14_physics.md P21): the measured step is the cost of a level full of trigger volumes. The
  scenario skips unless every box is asleep after the 600 settle steps and the volumes reported exactly one
  `TRIGGER_ENTER` per box with no dropped contact event.
- `physics.push_1k_children_resting` and `physics.push_1k_children_moving` measure one push of 1,000
  bodies with four solid child boxes each. The first uses stationary kinematic bodies. In the second,
  dynamic bodies travel upwards at one metre per second without gravity. The step, pull, and contact
  collection run between measured pushes. Both rows require zero allocations during the push.
- `physics.sync_10k`: the engine's FIXED_END over the awake field through an `ecs::scheduler` with
  `physics::register_systems` (stages inline, chunks parallel), i.e. the PARALLEL `physics.pull_transforms`
  fanned out over the benchmark job system exactly as `engine::application` runs it (14_physics.md 3.7),
  followed by `physics.contact_events`. The scheduler's per-system timings are reported as the phases
  `physics.pull_transforms` and `physics.contact_events`; the phase `SERIAL_PULL` is the single-threaded
  `pull_transforms()` without a `system_context` (the fallback the engine never takes for this system),
  kept for comparison and never thresholded.
- `physics.step_2k_settling`: 1,000 columns of two boxes dropped onto the slab, sleeping disabled; the
  contact-heavy step (box-on-box and box-on-ground manifolds) that `physics.step_10k_active` (one box per
  column, resting) does not cover. It reports the phase `physics.contact_events` the same way.
- `renderer.extract_10k`: 10,000 cube instances written into the renderer's own `render_scene` through
  `begin_extract()` / `allocate_meshes` / `end_extract()` (the public extract API, the pair's write slot
  keeps its capacity), then `cull_instances` against the view's frustum on the benchmark job system (the
  culler `render()` runs first for every view, parallel above 2,048 instances); the camera sits in the
  grid's centre so about half the instances are behind it (the scenario skips unless 40-60 % pass).
- `renderer.null_frame_10k`: the same 10,000 instances and camera with a shadow-casting sun, one
  `renderer::render()` on the null device per iteration.
- `renderer.null_frame_10k_aa`: `renderer.null_frame_10k` with MSAA 4x and FXAA. The difference of the two is the
  CPU cost of anti-aliasing on one view: the two resolve passes, the FXAA pass and the multisampled targets. Its
  desktop threshold is `renderer.null_frame_10k`'s times 1.05 (3.15 ms at p50), with no steady-state allocation.
- `renderer.sprite_batch_10k`: 10,000 sprites over ten textures, five layers and twenty orders, every layer and order
  holding all ten textures, so the sort gathers scattered sprites into 1,000 runs; one `sprite_batcher::build` per
  iteration. `renderer.draw_list_10k`: 10,000 parts of 40 materials, 32 meshes and four submeshes, every fifth material
  blended and the next masked; one `draw_list_builder` `clear`, 10,000 `add` calls and `build` per iteration. Both build
  their list once before measurement and check 0 allocations only, no time; each fails when an item is lost, and the
  sprites also when the runs are not the 1,000 expected or not in the order of the textures' uuid keys.
- `scripting.update_10k` `[dotnet]`: 10,000 `Conjure.TestScripts.Mover` instances, one
  `script_runtime::run_phase(UPDATE)` on the real CLR; `scripting.update_10k_dod` `[dotnet]`: one
  `PositionWriter` walking 10,000 `test.scripting.position` rows through a `Span<T>` query scope.
- `scripting.native_call_100k` `[dotnet]`: one `Conjure.TestScripts.NativeCallProbe` whose `OnUpdate` makes
  100,000 `Entity.IsAlive` calls on its own entity (the design row's `Entity.IsValid`; `IsAlive` is the
  managed API's spelling of the native liveness check, one bridge call each), one `run_phase(UPDATE)`.
  Before the harness's `--warmup`, the scenario runs 512 untimed setup updates of the same work, about 51 million
  native calls, and it runs them with `--warmup 0` too. CoreCLR counts calls for tiered compilation after a delay,
  and in a cold process the phase dispatchers, which run once per update, tier up late: the runtime grows an array
  of its own on the measuring thread for about the first 190 updates. That is a bounded one-time startup cost, not
  per-call work. The measured workload, the process-wide allocation count and its limit of zero are unchanged.
- `scripting.ui_dispatch_1k_events` `[dotnet]`: the game UI's event delivery to C# (`docs/design/19_ui_system.md`
  8.5, 22.1). `UiDispatchBenchProbe` subscribes 1,000 handlers to the Health `Changed` occurrences of the HUD fixture
  registered as "Hud"; one published change is taken from the UI runtime once and handed back as 1,000 PENDING records
  over one payload blob every iteration, all delivered in one batched `dispatch_ui_events` call, each running its C#
  handler. The scenario fails unless every record is DELIVERED, and on any managed byte allocated in the measured loop
  (`GC.GetAllocatedBytesForCurrentThread`, sampled through `sample_memory`); `allocs` is the native count.
- `scripting.ui_property_set_100k` `[dotnet]`: `UiPropertySetProbe` makes 100,000 `SetInt32` calls on the HUD
  fixture's Health in one `run_phase(UPDATE)`; the scenario fails unless Health holds the last write.
- `engine.headless_engine_construct` uses the headless tests' fixture with rendering and audio disabled.
  Automatic worker count follows the test runner (hardware concurrency clamped to 2 through 8).
  The scenario always warms once and times at least three starts, regardless of `--warmup` and `--iterations`.
  If every sample exceeds the `min_ms` ceiling, it continues until a start meets it or ten have run.
  A missing or zero ceiling disables early stopping. Shutdown and fixture checks run between samples.
  The result records the actual warm-up and sample counts.
- `engine.full_frame_10k_transform_render`: `engine::application` headless with the null device, a camera
  and 10,000 mesh renderers moved by a PARALLEL system every frame; one `step_frame()` per iteration.
- `engine.full_frame_10k_physics`: the application booted from a scratch `project.json` whose `physics`
  section disables sleeping, 10,000 awake boxes on a slab; one `step_frame()`.
- `engine.full_frame_10k_scripts` `[dotnet]`: the application with the real CLR and Conjure.TestScripts,
  10,000 `Mover` entities; one `step_frame()`.
- `engine.full_frame_10k_stress_sample`: the frame of `samples/stress_test`, the visual twin of
  `engine.full_frame_10k_physics`. `testing::stage_stress_sample` copies the sample into a scratch folder and
  `testing::replay_stress_sample` replays its command file in process over the copy (`headless_editor_options`: no
  protocol server, WARN logging, a scratch user configuration folder, a 30 s asynchronous-reply timeout, the project
  trusted for that editor only; the editor is shut down before the engine starts). The saved scene then boots as the
  project's startup scene with physics on (`project.json` disables sleeping) and the renderer on the null device; once
  the cube mesh has loaded and 30 settle frames ran, with 10,001 bodies in the physics world, one `step_frame()`
  simulates the 10,000 awake dynamic boxes resting on the ground and extracts their mesh renderers, the camera and the
  directional light. The items are the dynamic bodies. Its budgets are the physics row's (desktop p50 12 / p99 16 ms,
  ci 36 / 48 ms, 0 allocations). The scene is the sample's, so the row ignores `--entities`. Every failure on the way
  (the cube's uuid, the stage, the replay, the project, the mesh load, the body count) is `FAILED`, not `SKIPPED`;
  only a missing shader index (a build without `conjure_shaders`) skips.
- `engine.post_volumes_{empty,sparse_100,overlap_100}_{1_view,2_views}`: extraction on the null device, followed by the
  settings of one or two views, with no Post Process Volume or 100 of them, boxes and spheres in turn. The items are the
  views. In `sparse_100` the volumes stand 8 m apart, so only the first reaches the views. In `overlap_100` all 100 blend
  at both. Every volume sets all eleven numbers, and the views move between samples. A row fails when a view gets the
  wrong exposure compensation or a warm sample allocates.
- `editor.default_layout_frame`: a headless editor (null platform, rhi and audio, scripting on the null host) over a
  scratch project, at the mockup's moment of the Grid Sweeper scene (tests/editor/data/commands/build_grid_sweeper.json
  as the structural mockup test builds it: Cell (19) selected, play paused, four pins, a console line of every level),
  drawn by the editor layer in an ImGui context of the 1600 x 867 client area without a renderer backend, in
  Midnight at 100 % with the bundled fonts, the Scene view, Hierarchy, Inspector, Persist and Console in front of
  their nodes. One iteration is one UI frame of the layer (its update, the ImGui frame with the workspace, Render,
  its frame end). The items are the most vertices a measured frame drew; the row fails when a measured frame drew
  none or more than 1.3 times the 19,628 the approved layout draws (`DEFAULT_LAYOUT_VERTEX_LIMIT`).
  One of the four pins tracks a script field, so the scripting module is required. The null host is sufficient.
  With `CONJURE_WITH_SCRIPTING=OFF`, the runner reports `SKIPPED` and exits with code 77 when this scenario
  runs on its own.
- `editor.scene_reach_flat_10k` and `editor.scene_reach_deep_10k` collect the Scene view's fitted Far for
  10,000 local boxes, once with all roots and once in chains from depth 0 to 31. The main row measures
  a still view. MOVE refits the same placed boxes as the eye moves. REBUILD follows a change to the first
  root. Each phase times collection alone. A still view must keep its reach, each change must move Far,
  and only a scene edit may start another placement. The steady row allows zero allocations and has no time limit.
- `editor.hierarchy_frame_10k` / `_100k`: the Hierarchy alone in its 262 x 538 column over 10,000 or 100,000 root
  entities (`entity.create_many`, the most rows a tree can have), the middle one selected and revealed; one frame of
  its update and draw. The row fails unless the tree scrolled to the selected row and every measured frame drew
  between 1 and 64 rows and rebuilt nothing (the clipper is what keeps the cost flat at any entity count: 3.16.10's
  budget is this steady frame). The 100,000 row also reports a `REBUILD` phase, never gated as no phase is: the same
  tree with one structural change a frame (the first two roots trade places), so every frame of the phase rebuilds the
  rows, a walk of every entity. The phase is timed after the row's measured loop, with as many warm-up and measured
  frames; the row fails unless every timed frame of the phase rebuilt once and drew a row.
- `editor.console_frame`: the Console alone in the bottom right dock (653 x 236) over 10,000 lines of code text with
  Fira Code's ligature sequences (`==`, `!=`, `->`, `<=`, `>=`, `&&`, `||`, `<=>`, `===`), steady (the shaped runs
  of the lines it shows are cached); `editor.console_scroll_ligatures`: the same console scrolled by one view per
  frame, so every line it shows is new to the shaped-run cache and runs the ligature pass (3.16.2 "Cost": the pass's
  worst case). Both fail unless Fira Code's ligatures are active and every measured frame drew between 1 and 32
  lines; the steady row also fails when a measured frame shaped a run, the scrolled one when one shaped none.

- `bindings.entity_create_named_10k` / `_in_scope` / `_shuffled`: a bullet-style frame through the bindings
  (code sweep F042, F349): 10,000 named `entity_create` calls (outside a scope, or inside a null-host UPDATE's
  query scope), `apply_hierarchy_changes`, 10,000 `entity_destroy` (oldest first, or in one shuffled order drawn
  from the run's seed before measuring) and the pass again, timed as the phases `create` and `destroy`. Every
  named script entity is a scene root, so the rows gate the root list's cost in any destroy order.

## Deviations and open points

Harness-side state after the integration of the performance round of 2026-11 (the fix-4 round corrected the
scenario set, the performance round closed the engine-side allocation breaches of `09_cross_area_resolutions.md`
4 item 15(j) and the integration cut the job system's dispatch cost; its section 3 "Performance round" entry
is the record).

- **Exit code of a scenario failure.** 08_testing.md 3.6 says "exit code 1 iff `--enforce` and any scenario
  failed"; that sentence predates `bench_context::fail` and the never-measured check and refers to threshold
  verdicts (a breached limit, an unthresholded row). A scenario that returned without `measure()` or `skip()`,
  or called `fail()`, exits 1 with or without `--enforce` (08 D12: silent passes are worse than failures);
  before this, a Debug tree, which only reports thresholds, let such a `benchmark.*` CTest entry pass.
- **Strict `thresholds.json`.** 08 2.4 marks `p50Milliseconds` as required; the loader does not require
  `p50_ms` (a class with only `min_ms`, `p95_ms` or `p99_ms`, or an entry with only `allocs`, is accepted). It rejects
  unknown members of an entry and of a class object, and a class that sets no limit is `UNTHRESHOLDED` rather
  than a threshold that passes every figure; a misspelled key or class used to read as "not checked" and pass.
  An `allocs` gate alone still counts as a limit for both classes.
- **Scenario set.** All 19 rows of 08_testing.md 7.1 have a scenario and a `thresholds.json` entry with the
  design's figures (17 rows until `assets.first_scan_100` joined the table, code sweep F243, and 18 until
  `physics.step_10k_sleeping_1k_triggers` did, code sweep F408).
  `core.job_parallel_for_1m`, `renderer.extract_10k` and `scripting.native_call_100k` were
  missing until the fix-4 round (the first integration run's "8 of 17" counted the three unlisted scenarios below
  in their place). Three scenarios the design table does not list exist as well: `scene.snapshot_capture_restore_10k`
  (13_scene.md 3.14 budget), `renderer.null_frame_10k` (ARCHITECTURE.md 11 budget) and
  `physics.step_2k_settling`.
- **`assets.first_scan_100` budget (1,000 ms desktop, 3,000 ms ci, allocations not checked) and what it
  measured.** The owner's decision on F243 makes `write_file_atomic` flush before the rename and asks for an
  import benchmark that measures the price; no design document gave the scan a measured budget (08_testing.md
  7.1 lists the row with this note), so the limit is a
  harness regression guard, not a design number: one device flush per source, 10 ms allowed for each (the
  order of a flush on a slow consumer drive, not a measured figure; the reference machine's drive answered in
  under 1 ms), times 100 sources. It
  catches a scan that starts flushing several times per source on a slow drive, not a small regression on a
  fast one; the phases are the figures to read. Measured on the reference machine in the **Debug** tree of the
  change (`build/lane_1`, `windows-msvc-debug`, default options, other builds running on the machine, so the
  spread between runs is wide): with the flush the scan took a median of 158 to 212 ms for 100 sources (1.6 to
  2.1 ms per source) and `META_WRITES_ATOMIC` 104 to 131 ms; the same tree with the flush taken out (the
  temporary written through the stream and renamed, the state before F243) took 104 ms for the scan and 56 ms
  for `META_WRITES_ATOMIC`; `META_WRITES_PLAIN` was 27 to 33 ms in every run. The flush therefore costs about
  0.5 to 0.8 ms per `.meta` on that drive, half again to twice the time of a first scan: roughly 2.5 to 4 s
  more for a project of 5,000 new sources there, and proportionally more on a drive with a slower flush. A rescan
  writes no `.meta` and pays nothing. No Development figures exist yet; the row has not been part of an
  enforced run.
- **`physics.step_2k_settling` budget (3.00 ms desktop, 9.00 ms ci, 0 allocations).** The scenario is the
  benchmark counterpart of the 14_physics.md `test_physics_stack.cpp` check ("2,000 settled boxes, one
  `step()` under `CONJURE_CHECK_NO_ALLOCATIONS`"), which fixes the allocation gate at 0; 14_physics.md
  defines no time budget for it (the earlier attribution of the 3.00 ms to that document was wrong). The
  time budget is a harness regression guard, not a design number: `physics.step_10k_active` allows 8.00 ms
  for 10,000 resting bodies (0.8 us per body); the settling columns pay box-on-box as well as box-on-ground
  manifolds, so twice the per-body cost over 2,000 bodies gives 3.2 ms, rounded down to 3.00. Measured:
  1.23 ms.
- **`physics.step_10k_sleeping_1k_triggers` budget (1.50 ms desktop, 4.50 ms ci, 0 allocations).** Code sweep
  F408 asks for the row and gives no figure, so the limit is a harness regression guard, not a design number,
  and no Development tree has measured it yet. The allocation gate is the one `test_physics_stack.cpp` pins for
  a step over static triggers that hold sleeping boxes. The time is an estimate from the **Debug** tree of the
  change (`build/lane_2`, `windows-msvc-debug`, default options, other builds running on the machine): two runs
  gave a median of 4.13 and 5.04 ms, against 0.32 and 0.52 ms for `physics.step_10k_sleeping` in the same runs.
  The rows whose step is contact work rather than bookkeeping ran 34.7 ms (`physics.step_10k_active`, 3.86 ms
  in Development) and 13.2 ms (`physics.step_2k_settling`, 1.18 ms) in the second run, a Debug-to-Development
  factor of 9 to 11; applied to the trigger row it gives 0.4 to 0.55 ms in Development. The budget is about
  three times that, the ci column three times the desktop one as everywhere in 7.1. Replace both with a
  measured figure at the next enforced Development run.
- **`scripting.native_call_100k` spelling.** The design row says `Entity.IsValid`; the managed API has no
  such member, its native liveness check is `Entity.IsAlive`
  (`docs/handbook/engine/bindings/guides/csharp-api.md`), which the probe calls. One bridge call per iteration, as
  the row intends.
- **`physics.sync_10k` measurement.** Until the fix-4 round the scenario timed `pull_transforms()` without a
  `system_context`, the serial fallback the engine never takes for this system, and reported the 0.43 ms
  breach of 09 item 15(j). It runs the engine's FIXED_END through a scheduler with `physics::register_systems`
  (parallel chunks): 0.11 ms and 0 allocations after the performance round (the pull fans its persistent query
  out through `system_context::parallel_for_chunks`, resolves each body once with one `TryGetBody` and finds
  rows through a dense entity-index table; the serial fallback went from 0.44 ms to 0.27 ms).
- **Allocation gates: all green.** The performance round of 2026-11 closed every allocation breach of 09 item
  15(j): `ecs.iterate_100k` 1 -> 0 and `ecs.spawn_destroy_10k` 33 -> 0 (inline query matches, the world's
  member flush plan, recycled command-buffer arenas, parked spare chunks), `renderer.extract_10k` 21 -> 0 and
  `renderer.null_frame_10k` 306 -> 0 (persistent view states, `cull_scratch`, pooled graph entries,
  binding-desc scratch, pre-created timer queries, an allocation-free null device whose marker names are
  recorded only after `reset_null_stats()`), `scripting.update_10k_dod` 3 -> 0 (a cached `ecs::query` per
  component set, reusable scope states), `physics.sync_10k` 2 -> 0, and the three engine frames:
  `engine.full_frame_10k_transform_render` 12 -> 0, `engine.full_frame_10k_physics` 42 -> 0,
  `engine.full_frame_10k_scripts` 1 -> 0 (the scheduler's stack-held stage fence, the asset hot-reload
  watcher now opt-in through `assets_settings::hotReload` and off headless, the extraction's member camera
  list, the main-thread queues drained only when non-empty). The `headless_engine` empty frame the full-frame
  rows include is 0 blocks inline and with workers in Development. The integration repeated the three
  contention-sensitive gates (`physics.physics_world - 600 empty steps allocate nothing after the first`,
  `integration.hierarchy_propagation - a 10,000-entity hierarchy adds nothing to the frame's allocations once
  warm`, `integration.prefab_spawn_destroy - 100 crates spawned and 100 destroyed per frame keep the count
  stable`) with `ctest --repeat until-fail:20` in the Debug and the Development tree without a failure.
- **Time budget still red: `scene.transform_propagation_10k_sparse`** (p50 0.136 ms against 0.100; 0.125
  with the ticket lock the round first used, 0.150 before the integration's job-system change, 0.17 before the scene owner's pass rewrite; the dense variant
  passes at 0.172 of 0.400). The threshold is unchanged. The scene owner's arithmetic: the scenario moves 10 %
  of the roots, but the 100 roots share one archetype whose chunk holds 67 of them, so the chunk-granular
  `local_transform` stamp (13_scene.md S4) dirties 67 roots and their subtrees: 6,770 of the 10,000 rows are
  recomputed, a 68 % scenario by the design's own detection (08_testing.md 7.1's "10 % dirty" is 10 % of the
  roots, which with S4 is 68 % of the rows). The rows cost about 25 ns each (0.122 ms with inline jobs), so the
  work fits the budget over four workers and more; what does not fit at 16 is the dispatch. The integration
  measured the pass against the worker count (Development, idle machine, `--threads N`): 0.122 ms inline, 0.094
  with 2 workers, 0.070 with 4, 0.092 with 8, 0.125 with 16 (ticket lock; 0.136 with the parking lock), and
  `core.job_parallel_for_1m` (`workers * 4`
  ranges of next to no work, 8 to 64) 0.015 / 0.016 / 0.032 / 0.044 ms with 2 / 4 / 8 / 16 workers (the
  ticket lock's enforced run gave 0.042 ms, the parking lock's 0.052 in the table): every job popped from
  the single shared queue is a serialisation point costing about 0.6 us (ticket lock) to 0.8 us (parking lock)
  with 16 workers contending (the lane head, the
  queued count, the block and the free list all move between cores on every pop), and the pass dispatches
  about 41 jobs per iteration (9 for the 1,072-row level, 34 for the 4,288-row level) plus two joins. Before
  the integration's job-system change the same pop cost 1.7 us (a parked `std::mutex` waiter is a kernel
  wake-up per job; `core.job_parallel_for_1m` was 0.100 ms with 16 workers), which is what the owner's note
  measured as "80-100 us of wake-up and join". What was tried and rejected: one range per thread instead of
  one per 128-row job (dense 0.199, sparse 0.097 at 4 workers: load imbalance costs more than the pops it
  saves); dropping the pass's per-chunk relaxed counters (no change). Reaching 0.100 ms with 16 workers needs
  per-worker queues with stealing, or a `parallel_for` that queues min(ranges, workers) claim blocks and hands
  out ranges with one atomic per range; both change what the core tests pin (`test_parallel_for.cpp`:
  `poolCapacity >= range_count - 1` after one dispatch, the queue-full fallback per range) and are the core
  owner's decision. Alternatively the scenario could use `--threads 4` for this row, or 7.1's "10 % dirty"
  could be read as 10 % of the rows. Under `--enforce` (Development, Distribution, the nightly
  `benchmarks-ci-class`) the run exits 1 on this row alone.
- **`renderer.null_frame_10k` visibility.** Its perspective camera sees 2,725 of the 10,000 instances (the
  pyramid narrows towards the camera), not "half" as the first README said; the scenario and its
  ARCHITECTURE.md budget are unchanged. `renderer.extract_10k` uses the orthographic view described above
  so that exactly the front half (5,100 instances, the straddling row included) passes.
- **Scenario fixtures count towards the gate.** `bench_context::measure` counts every allocation of the
  process, so the fixtures reserve what they touch before the loop (`frame_fixture::reserve` counts from the
  current size, since the mesh-load frames may exceed the settle frames) and the full-frame scenarios fail
  the row if their own vectors grew, a frame returned an error or the application requested quit, instead of
  timing frames the engine cut short.
- **Allocation gates need an idle machine.** `allocation_scope` counts every thread of the process and the
  gate is the maximum over the measured iterations, so a job-system block-pool growth under CPU contention
  (another build on the same machine) shows up as a few blocks in a frame that is allocation-free when idle
  (`engine.full_frame_10k_scripts` reported 4 under a concurrent compile and 0 in every idle run; 09 item
  14(f) records the same suspect for `physics.physics_world`). Run the enforced benchmarks alone.

- **The editor rows.** The scenarios are registered when the build has the editor (`conjure::editor_ui`; never in
  Distribution). `editor.default_layout_frame`'s vertex gate compares with the kit's own frame: 3.16.10 asked for no
  more than 1.3 times "today's" vertices, the stock ImGui UI's, and no panel draws stock widgets any more, so the
  reference is the kit's count when the gate was set (04b 3.16.12). Its allocations are not gated: a steady frame
  allocates 195 times in Development (771 in Debug), all of them the Inspector's (79) and the Persist panel's (116),
  measured by closing panels one at a time; the toolbar, the status bar, the menus, the dock chrome, the Hierarchy and
  the Console allocate nothing, as 3.16.10 asks of the first four (the hierarchy and console rows gate it). Project
  settings, behind the Inspector, allocates 169 when shown, Assets 18. The steady console's 0.15 ms is the
  hierarchy's budget, a panel over 10,000 rows; the scrolled console's 0.5 ms keeps the ligature pass's worst case
  inside half the kit's 1 ms frame budget (3.16.2 "Cost"), and its allocations (60 per frame: the shaped-run cache's
  index nodes for about a dozen misses) are not gated.

## Threading

The harness runs scenarios one after another on the main thread (designated with
`core::jobs::set_main_thread()` so the scripting runtime and the engine frame loop accept it). Each
`bench_context` owns one `core::jobs::job_system` started on first use with the resolved worker count; the
engine scenarios let `engine::application` start its own with the same count. Timing uses
`core::ticks_now()` around the body; allocation counts come from the process-wide
`core::memory::counters()` through `conjure::testing::allocation_scope`, so allocations on worker threads
are counted as well.

## Testing

```
python tools/build.py --build-dir build/mod_bench --target conjure_benchmarks_tests --test -R benchmarks
```

`tests/test_benchmark.cpp` covers the percentiles, the measure loop (warm-up untimed, one sample per
measured iteration, exact allocation maximum), `skip`, `fail`, phases, the lazily started job system (with
workers and inline with `--threads 0`), `resolve_job_thread_count` (AUTO, 0, a request), the registry and
the `CONJURE_BENCHMARK` registration; `tests/test_bench_runner.cpp` covers every command-line option and
its failure (`--threads 0|auto|N` included), the glob filter, `thresholds.json` (both classes, the shared
allocation gate, every malformed shape, unknown members of an entry or a class), `summarise` for each metric,
`run` / `run_all` with the exit codes 0 / 1 / 2 / 77, the FAILED verdicts of a scenario that neither measured
nor skipped (a null function too) and of one that called `fail`, which fail the run with enforcement off as
well, the `UNTHRESHOLDED` row of a class without any limit, the warning for thresholds entries that match no
scenario, the escaping of `reason` in the report line and the JSON report round trip.
