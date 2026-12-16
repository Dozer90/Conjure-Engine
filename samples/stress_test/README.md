# samples/stress_test

The project an agent builds from one command file: 10,000 dynamic boxes, with sleeping off, on one static ground,
with a camera and a directional light. It is the visual twin of the `engine.full_frame_10k_physics` benchmark (design:
`docs/design/08_testing.md` 6.1 and 7.1): the same 10,000 awake boxes resting on a slab, each with a mesh renderer, so
the frame can be watched in the editor. It holds data only, no C++ and no scripts (`project.json` turns scripting
off), so `samples/CMakeLists.txt` does not list it.

## Files

| Path | What it is |
|---|---|
| `project.json` | assets root `assets`, startup scene `scenes/stress_test.scene.json`, `physics.allow_sleeping` false, scripting off |
| `commands/build_stress_test.json` | the command file that builds the scene, the sample's source |
| `assets/meshes/cube.gltf` | a unit cube (24 vertices, 36 indices, its buffer embedded) made by hand for this sample; the file names its generator "Conjure stress_test cube" |
| `assets/meshes/cube.gltf.meta` | the cube's committed `.meta`, also made by hand: its uuids are the ones the command file names, and every mesh renderer names the `mesh/0` sub asset's uuid. Change the cube and its `.meta` together with the command file |
| `.gitignore` | ignores `assets/scenes/`, where a replay in this folder writes the scene |

## What the command file builds

`scene.new` opens an empty scene named `stress_test` at `scenes/stress_test`, then `entity.create` adds:

- `Ground`, a static rigid body whose box collider (half extents 110 x 0.5 x 110) has its top at y = 0, and its child
  `GroundVisual`, the cube scaled to 220 x 1 x 220;
- `MainCamera`, the main camera (far plane 400 m), 90 m up and looking down at 45 degrees;
- `Sun`, a directional light.

`entity.create_many` makes the first row of 100 boxes (`Box_<i>`: a dynamic rigid body, a 1 m box collider and the
cube's mesh renderer) along x from -100 to 98 m at z = -2 m, and 100 `entity.duplicate` requests copy each of them 99
times, 2 m further along -z each time: a 100 x 100 grid. The boxes start 0.25 m above the ground and drop onto it.
`scene.save` writes the scene, and `scene.info` reports it.

## Building the scene

Run the editor headless from this folder (`conjure_editor` is in a build's `bin/` folder; on Windows run its
console twin `conjure_editor_cli`, which the shell waits for):

```
conjure_editor --headless --exec commands/build_stress_test.json --project <dir> --trust-project
```

`--exec` reads the command file relative to the working folder. `<dir>` is the project to build into: this folder
(`.`), whose `.gitignore` keeps the written scene out of Git (the editor's own `.conjure/` folder is ignored by the
repository's), or a copy of it. `--trust-project` trusts the project for this run only; without it a headless run
exits with 2. The editor writes the responses to stdout (`--out <file.ndjson>` writes them to a file) and exits with 0
when every request succeeded. A re-run replaces the scene: `scene.new` empties it and `scene.save` overwrites the file.

## Opening it in the editor

Open the built project with `conjure_editor --project <dir>` and answer the trust dialog (or add `--trust-project`).
The editor opens the startup scene. Press Play on the toolbar and open the Profiler panel (Window menu, closed by
default) to watch the frame times, the latest frame's phases and the entity count while the boxes simulate. The
sample has no overlay of its own: the profiler is the editor's Profiler panel.

## Why no scene is committed

The saved scene is about 9 MB of JSON. It would also differ on every replay: the four named entities and the first
row of boxes have pinned guids, but `entity.duplicate` gives every copy a fresh random guid, so 9,900 guids change
each time. The command file is the source; build the scene from it.

## Tests

- `integration.stress_sample` (`tests/integration/test_stress_sample.cpp`) replays the command file in process over a
  staged copy, boots the saved scene headless and checks what it holds: 10,000 dynamic boxes with the cube's mesh
  renderer at their grid positions, one static ground, one main camera and one directional light. After 120 frames
  every box must be awake and resting on the ground where it fell, straight down. It measures no time. Its name
  carries `[slow]`, so it is labelled `unit;integration;slow`: the default test presets leave it out and the nightly
  presets run it.
- `benchmark.engine.full_frame_10k_stress_sample` (`tests/benchmarks/bench_full_frame_10k.cpp`) replays the command
  file the same way and measures one frame of the sample with physics on and the renderer on the null device, against
  the budgets of `engine.full_frame_10k_physics` (`tests/benchmarks/README.md`): a `desktop` p50 of 12 ms and p99 of
  16 ms with no allocation. Measured on 2026-12-09 on an idle machine, the frame took a median of 4.5 to 4.9 ms and a
  p99 of 5.5 ms with 0 allocations in a Windows Development tree (`windows-msvc-dev`), and a median of 6.76 ms in a
  Linux GCC Development tree (`linux-gcc-dev`).
- Both stage and replay through `conjure::testing` (`tests/support/engine/include/conjure/testing/stress_sample.h`),
  which holds the sample's names and counts. Its self-test checks that the uuid the command file gives the mesh
  renderers is the one `cube.gltf.meta` records.
