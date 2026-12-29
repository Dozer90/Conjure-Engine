# Design Area F - Engine loop, threading and application

Module: `engine` (wave 4). Namespace `conjure::engine`. Target `conjure_engine`, tests `conjure_engine_tests`.
Status: **final**. Implementers follow this document; nothing architectural is left open.

This is the merge of two proposals (performance-first and robustness-first). The backbone is the robustness-first
single-orchestrator loop; the performance-first proposal contributed the worker-participating main thread, the
richer time/stats model, the frame pacer, clock injection and per-module system registration. Third-party facts
were verified against the GLFW, NVRHI, Dear ImGui and Jolt sources on 2026-11-06.

---

## 1. Overview and decisions

The engine is one `application` object that owns every module object, drives one frame per `step_frame()` call
and exposes a non-owning `engine_context` service table to layers, subsystems, plugins and bindings. The main
thread orchestrates; `core::jobs` does the bulk work; the ECS scheduler decides intra-phase ordering.

### D1. No dedicated render thread in v1; the renderer prepares in parallel jobs, main records and submits.

**Decision.** The main thread runs pump -> fixed steps -> update -> transform -> sync -> extract -> submit ->
present every frame. Parallelism comes from `core::jobs` *inside* each stage: chunk-parallel ECS systems, the
Jolt `JPH::JobSystem` adapter, async asset decode, and job-parallel culling, sorting and instance-buffer filling
inside `renderer::renderer::render_frame()`. Command recording itself is one NVRHI command list on the main
thread in v1; parallel recording is the renderer's listed v2 item (`02_renderer.md` R5 and 11; R8). No second
thread pipelines frame N+1 simulation against frame N rendering.

**Why.** GLFW event processing, window creation and callbacks are main-thread only, so a render thread adds a
second owner and a handoff protocol without removing the main thread from the frame. Dear ImGui forbids using one
context from two threads; a render thread requires staging `ImDrawData`. NVRHI gives no documented guarantee for
off-thread resource creation; recording on workers and executing on main stays inside what it documents, and
MoltenVK presentation is most reliable from the main thread. The 10,000-entity target is simulation-bound and
simulation is already job-parallel; the 1-3 ms a render thread would overlap is recovered by job-parallel
renderer preparation with none of the asset-lifetime, device-lost and shutdown-mid-frame hazards, and with one frame less input
latency for editor gizmos. For parallel AI implementers, one owner per object and one thread per subsystem is the
largest available risk reduction.

**Seam kept open (binding on the renderer, area B).** `renderer::render_scene` is an immutable snapshot produced
by EXTRACT; after `end_extract()` the renderer never touches `ecs::world` (it never does: the renderer has no
`ecs` dependency, the engine owns the EXTRACT systems, R7). Submission is one call, `render_frame() ->
core::result<void>`, which renders the read slot of the renderer-owned `render_scene_pair` (`begin_extract()`
returns the write slot, `end_extract()` swaps; R8). A future render thread is a local change in
`frame_loop.cpp` plus ImGui draw-data staging, never a contract change.

### D2. The main thread is a participating worker, never an idle one.

`core::jobs::job_system::wait(counter)` executes queued jobs on the calling thread until the counter reaches zero.
The scheduler and engine use only this wait. Worker count is `hardware_concurrency - 1` clamped to `[1, 16]`.
Two bounds apply to what a waiter runs (`10_core.md` 2.7). The main thread is outside the pool, so it never runs a
LOW job it does not wait for, and a frame's stage wait cannot be caught in a long LOW job such as the file
watcher's stat pass (5); it still runs the queued jobs of what it waits for, in every lane. And a wait entered with
`JOB_HELP_DEPTH_LIMIT` (16) helped jobs already on its thread's stack runs only the jobs it waits for. Work that
blocks for seconds (a `dotnet` build, the editor's .NET SDK probe) runs on a `core::jobs::dedicated_thread`, not on
a job (amended 2026-12-11, code sweep F005, F134).

### D3. Fixed-step simulation: pure accumulator, clamped substeps, render-side interpolation.

Default 60 Hz. Frame delta clamped to `maxFrameDeltaSeconds = 0.1`; steps per frame capped at
`maxFixedStepsPerFrame = 8`; leftover accumulator dropped and flagged (warning at most once per second).
Simulation state is never mutated for rendering: interpolation produces a separate `scene::render_world_transform`
in the TRANSFORM phase, in the *same* hierarchy pass that computes `scene::world_transform`, so children of
interpolated bodies render correctly at no extra traversal cost.

### D4. The phase list is fixed and lives in `ecs`; modules register their own systems into it.

The ordered phase list (2.4) is `ecs::system_phase` in `conjure/ecs/system_phase.h` (area A owns the header, this
document owns the list; R1). Each module that depends on `ecs` (scene, physics, scripting) exposes
`register_systems(ecs::scheduler &, ...)` declaring phase, `system_flags`, read/write sets and ordering labels for
its own systems, because the module author knows its component access best; for the `ecs`-free modules
(renderer, audio) the engine's subsystem adapter registers their component types and owns their systems
(`engine.render_bounds`, `engine.render_sync`, `engine.render_extract`, `engine.audio_sync`,
`engine.audio_finish_one_shots`; R7). The engine calls each registration in a fixed order from `application.cpp`
and calls `scheduler::finalise()` once (and again after a module load). Structural changes are flushed at every
phase boundary.

### D5. The ECS world is mutated only on the main thread outside parallel systems.

Scripting systems are `EXCLUSIVE`. Scene loads, hot-reload application, editor and AI-protocol commands run on
the main thread. Anything arriving from another thread (file watcher, TCP command server, async asset completion)
goes through `application::post_to_main_thread()` and is drained before FRAME_BEGIN.

### D6. Frame memory is one per-thread-block linear arena, reset at FRAME_BEGIN with no global job wait.

Every job launched by the scheduler during frame N is complete when FRAME_END's phase wait returns, so resetting
at the next FRAME_BEGIN is safe *by construction*. The engine never calls `job_system::wait_idle()` per frame: that
would stall on long-running asset decode jobs. Rule: jobs not launched by the scheduler never use frame memory
(asserted in Debug through an allocation epoch check).

### D7. Explicit static startup order with reverse unwind; shutdown idempotent.

The order is written once in `application.cpp` (3.4). Every subsystem `startup` returns `core::result<void>`; on
the first failure already-started subsystems are shut down in reverse and the error returned. No dependency solver.

### D8. Headless is configuration, not a code path.

`engine_config::headless_defaults()` selects `null` platform/rhi/audio, disables rendering and forces a
deterministic frame delta. Tests, CI, servers, `conjure_editor --headless --exec` and the editor's step button all
drive the same public `step_frame()`.

### D9. Configuration precedence: defaults < the project file < command line, validated once after merging.

`application_desc::from_command_line()` performs the whole merge so `application` receives a final, validated
`engine_config`. The project file has a versioned schema; unknown sections are preserved verbatim in `extensions`.

### D10. Pause is a simulation mode, not `timeScale == 0`.

`simulation_mode::{RUNNING, PAUSED, STEP_ONCE}` is owned by the application. `timeScale` is a gameplay feature;
`PAUSED` skips the fixed loop and every UPDATE/LATE_UPDATE system without `RUNS_WHILE_PAUSED`, while TRANSFORM,
SYNC and EXTRACT always run so the editor keeps rendering edits.

### D11. Naming of plain data fields.

Classes use `mCamelCase` members. Plain aggregate structs (`engine_time`, settings, `engine_context`) use
`camelCase` fields with no prefix, following "camelCase for variables, `m` prefix for members" in `CODE_STYLE.cpp`
and the brief. Stated here so review does not churn on it.

### D12. A headless run executes scripts only when `--scripting` asks for it (code sweep F075).

`headless_defaults()` and `--headless` leave `scripting.enabled` false, and `project::apply_to` does not copy the
project's `scripting.enabled` into a headless configuration, so `conjure_runtime --project <dir> --headless` boots a
scripted project on a machine without .NET and without the game assembly: the smoke test of an export and every
headless CI boot keep working as they did. The command line opts in with `--scripting`, which sets
`scripting.enabled = true` in `apply_command_line`. That runs after the project file, so the flag wins as D9 requires,
over the headless default and over a project whose `scripting.enabled` is false alike. `--headless --scripting` runs
the project's C# and, with `scripting.required` at its default of true, fails the start with
`SCRIPT_RUNTIME_NOT_FOUND` where no .NET runtime is found. `--scripting` together with `--no-scripting` is
`BAD_ARGUMENTS` in either order, in the runtime and in the editor, which forwards both flags to the same parser.
When scripting stays off in a headless run of a project that has scripts to run, the scripting subsystem's INFO
line says that a headless run leaves the project's scripts off unless `--scripting` is given. A project has scripts
to run when it enables scripting and names a game assembly, the one place its C# comes from: a project file
without a `scripting` section enables scripting by default, has nothing to hold back and gets the plain `disabled
by configuration` line. The hint is the same when `--no-scripting` was passed as well, because the configuration
does not record which flag was given. The editor keeps its own rule for a headless session (the null script host
unless `--dotnet`, off with `--no-scripting`, `04_editor.md`), which it applies after the merge, so `--scripting`
changes nothing there; in a windowed editor it turns scripting on for a project that disables it. A build
configured without `CONJURE_WITH_SCRIPTING` has no scripting subsystem and cannot keep the request; it does not
pass over it in silence either: `application::start_subsystems` logs one WARN (`this build has no scripting
module`) when scripting is enabled and the run is a headless one outside the editor, where only `--scripting` or a
caller's own configuration enables it, or the configuration names a game assembly (`engine/scripting_request.h`).
The run goes on without scripts, as a scripted project always has in such a build.

### D13. The two sections that feed a module's settings are named `*_config` (code sweep F626).

`engine_config::physics` is an `engine::physics_config` and `engine_config::audio` an `engine::audio_config`; the
other nine sections keep `*_settings`. The two were called `physics_settings` and `audio_settings`, the names of
`physics::physics_settings` and `audio::audio_settings`, which have other fields: a file that used both namespaces
could not name either without qualification. `audio_config::deviceName` (formerly `device`) now carries the name of
the field it is copied into. The members `engine_config::physics` / `::audio` and every project file key,
`"device"` included, are unchanged.

### D14. A Windows export carries the Visual C++ runtime DLLs next to the game (code sweep F790).

An MSVC build links the dynamic runtime (`/MD`), so `conjure_runtime` and `conjure_shared` import
`vcruntime140.dll`, `vcruntime140_1.dll`, `msvcp140.dll` and `msvcp140_atomic_wait.dll`. Rather than tell players
to install the Microsoft Visual C++ Redistributable, the game ships the libraries next to its executable, which
Microsoft permits. Two halves keep the promise of 3.6 that the exported folder runs standalone:

- **Build** (`runtime/CMakeLists.txt`): a Distribution build with MSVC copies the `vcruntime140*.dll` and
  `msvcp140*.dll` that `conjure_runtime` and `conjure_shared` import, from the toolchain's redistributable folder,
  next to `conjure_runtime` after it links, and removes any other one an earlier build left there (ticket #218):
  an export ships that set and nothing more. `runtime/cmake/ConjureMsvcRuntimeImports.cmake` reads the imports,
  recursively, with the toolchain's `dumpbin`; without `dumpbin` nothing is copied and the configure warns. The
  CTest entry `runtime.msvc_runtime_imports` checks that the bin folder holds exactly the imported set.
  `include(InstallRequiredSystemLibraries)` locates the folder. A CMake older than the compiler can answer with the
  folder of another, older Visual Studio installation (3.31 does for a v145 compiler when Visual Studio 2022 is
  installed beside it), and a library next to the executable is loaded in preference to an installed one, so the
  folder's version must not be lower than that of the folder named by the compiler's own environment
  (`VCToolsRedistDir`), or than the toolset's `14.<minor>` when that variable is unset; otherwise the environment's
  folder is taken. vcvars pairs it with the active toolset and Visual Studio versions the redistributable apart
  from the tools, so its minor may be lower than the toolset's: it is taken without that comparison, as long as
  its path shows a version. When neither passes, nothing is copied and the configure warns. Debug and
  Development copy nothing (developer builds run where Visual Studio installed the runtime, and the debug
  runtime of a Debug build must not be redistributed), and neither does a build against the static runtime. The
  copy runs when `conjure_runtime` links. The folder rule lives in `runtime/cmake/ConjureMsvcRuntime.cmake`, and the
  CTest entry `runtime.msvc_runtime_folder_rules` holds it to fake folders on every platform: an older answer and
  one without a readable version are refused, the environment's folder 14.40 is taken for toolset 14.41, the
  fallback is taken when the first answer is refused, and nothing is the answer when none passes.
- **Export** (step 5): every `vcruntime140*.dll` and `msvcp140*.dll` directly in `distributionDirectory` is
  copied, names compared without regard to ASCII case, in byte order of the names. The debug runtime carries the
  same two prefixes with a `d` directly after the `140` or at the end of the name (`vcruntime140d.dll`,
  `msvcp140_1d.dll`, `msvcp140d_atomic_wait.dll`); it must not be redistributed, so such a file stays in the
  distribution directory and one warning in `export_report::warnings` names every one left behind. A pipeline
  built with MSVC against the DLL runtime whose distribution directory holds no library to copy exports with a
  warning that the game needs the redistributable; one built against the static runtime imports no such library
  and says nothing. The pipeline knows its own build only, so a distribution directory produced by another build
  is judged by the build that exports it.

Limits, stated where the files are listed
(`docs/handbook/engine/engine/guides/export-and-diagnostics.md`): the Universal CRT is
part of Windows 10 and later and is not copied; `concrt140.dll`, `vccorlib140.dll` and the OpenMP runtime are
not copied, so a native game module that imports one ships it itself; app-local copies are not serviced by
Windows Update, so a fixed runtime reaches players only with a new export; an export into the folder of an earlier
export replaces that export's runtime files (amended 2026-12-15), but in any other folder it removes nothing, so
libraries found there stay until the folder is emptied. Each export grows by about
1.3 MB (eight files with the 14.51 toolset; the four the engine imports are 0.9 MB of it, and the other four are
there for a native game module that uses them).

### D15. Conjure is Apache-2.0, and its binaries carry their licence notices (code sweep F200).

**The engine's own licence** (the owner's decision). Conjure is licensed under the Apache License, Version 2.0.
`LICENSE` at the repository root is the licence text and `NOTICE` names the copyright holders as "the Conjure
contributors": there is no individual holder, because Conjure is meant as a learning tool that others can use and
extend. The README says the same instead of "All rights reserved".

**Third-party software** is registered once, next to its pin in `third_party/CMakeLists.txt` or a file it includes
(`third_party/jxl.cmake`), with `conjure_third_party_notice()` (`cmake/ConjureNotices.cmake`): name, pin, licence,
source, the licence files of the fetched source and a scope. `RUNTIME` is linked into `conjure_shared` or
`conjure_runtime` or placed next to them; `EDITOR` is linked into `conjure_shared` and `conjure_editor` in a tree
that builds the editor (Dear ImGui lives in `conjure_shared`, R9); `BUILD` is a build or test tool and reaches no
binary that ships. The notices sit outside the option blocks, so every tree knows the whole list. A configure fails
when a notice names another version than the `GIT_TAG` beside it, when a licence file of software the tree uses does
not exist, and when a `FetchContent_Declare` in `third_party/CMakeLists.txt` has no notice naming it as `FETCH`. The
first and the last check do not reach `jxl.cmake`: libjxl and the three libraries it builds are pinned there by URL
and SHA-256, so there is no `GIT_TAG` to compare and each `VERSION` reads the variable its URL reads, and the
declaration scan reads only the file that calls it. The probes of `tests/third_party` hold its four notices instead:
each must be used and find its licence files. From the registrations come two files:

- **`THIRD_PARTY_NOTICES.md`** (tracked, repository root): every notice with its licence text, for all platforms and
  options. `tools/third_party_notices.py` writes it from the manifest a configure leaves in
  `<build>/notices/third_party_notices.json`; no licence text is typed by hand. No single tree fetches everything
  (Direct3D 12 headers on Windows, Vulkan headers and glslang where the Vulkan backend is built), so the tool
  rewrites the sections of what the tree uses and keeps the others as they are, and refuses when a kept section
  was written for another pin, licence or note than the tree registers. The CTest entry `notices.up_to_date` runs
  the tool with `--check` in every tree, `notices.tool` is its self-test.
- **`THIRD_PARTY_NOTICES.txt`** (written by every configure into `<build>/notices/`): Conjure's `NOTICE` and
  `LICENSE`, then the entries this tree links, `RUNTIME` and, where the editor is built, `EDITOR`. A Distribution
  build therefore names no editor library, and a Debug or Development build, whose `conjure_shared` holds Dear
  ImGui and ImGuizmo, names both. `conjure_ship_third_party_notices(conjure_runtime)` copies the file next to the
  executable as a declared build output in every configuration (`runtime/CMakeLists.txt`).

**Export** (step 5): whenever the step copies the runtime it copies `THIRD_PARTY_NOTICES.txt`
(`export_pipeline::NOTICES_FILE_NAME`) from the distribution directory, byte for byte. A distribution directory
without the file (one assembled by hand, or a folder of that name) is exported with a warning in
`export_report::warnings`: the game works, and the report says that it carries no notices. A folder in the output
where the file belongs is `EXPORT_FAILED`, as for every file of the step.

Three entries are not built from a pinned licence file. **.NET** is found on the build machine, not pinned: the
tracked document names it without text, and the runtime notices take `LICENSE.txt` and `ThirdPartyNotices.txt` from
the root of the installation whose host pack is linked (on Windows that licence is Microsoft's terms for the .NET
binaries, elsewhere the MIT text); when the files are not there the configure warns and the entry names the source
only. The **Visual C++ runtime** DLLs of D14 are Microsoft's files under the Visual Studio terms: the entry says so
and prints no text. The two **tonemap fits** the shaders follow (`engine/shaders/shared/tonemap.hlsli`: Stephen
Hill's ACES fit from Baking Lab, Benjamin Wrensch's minimal AgX) are not fetched; their MIT texts are kept in
`third_party/licenses/` and the shader's comments name source and licence. Two pinned sources carry code under a
copyright line of its own: `cgltf.h` embeds jsmn (Serge A. Zaitsev), whose MIT text, copied from the comment in
`cgltf.h`, is kept as `third_party/licenses/jsmn.txt` and printed with the cgltf entry; Dear ImGui embeds the
ProggyClean font (Tristan Grimmer, MIT), which the entry's note names.

Limits. The runtime notices list what the engine build links, not what a game adds (native modules, NuGet
packages, assets): those are the game's to list. The .NET text is the one of the machine that built the engine,
also when another machine exports, or publishes a self-contained game with its own .NET installation. The file is
written with the line ends of the platform that builds it. An export that copies no runtime (`copyRuntime` false, or
no distribution directory) copies no notices and warns about none, since it places no engine binary in the folder.
A game maker who assembles the folder by hand has to copy the file too.

Held by: `tests/engine/test_export.cpp` (the copy byte for byte, the warning, the failure on a folder in the
output), `tests/runtime/test_runtime_boot.cpp` and `tests/downloaded/test_export_roundtrip.cpp` (the file next to
the built runtime names what the build links and travels with a real export), and the CTest entries `notices.*`
registered by `conjure_add_third_party_notices_tests()`: configure probes for what a tree with and without the
editor writes and for everything the module refuses (`cmake/ConjureNoticesProbe.cmake`), a probe that
builds the shipped file, deletes it and builds again, `notices.up_to_date` and `notices.tool`.

---

## 2. Data model

### 2.1 `engine_time` (`conjure/engine/engine_time.h`)

Written only by the main thread between phases; read from any thread during a phase.

```cpp
struct engine_time {
    double time = 0.0;                  // Scaled seconds since the first frame.
    double unscaledTime = 0.0;          // Real seconds since the first frame (after frame clamp).
    double fixedTime = 0.0;             // Scaled seconds advanced by fixed steps so far (fixedDeltaTime each).
    float deltaTime = 0.0f;             // Scaled, clamped frame delta.
    float unscaledDeltaTime = 0.0f;     // Clamped frame delta before time scale.
    float fixedDeltaTime = 1.0f / 60.0f;
    float timeScale = 1.0f;
    float interpolationAlpha = 0.0f;    // accumulator / fixedDeltaTime in [0, 1); valid from UPDATE onwards.
    uint64_t frameIndex = 0;
    uint64_t fixedStepIndex = 0;        // Total fixed steps since startup.
    uint32_t fixedStepsThisFrame = 0;
    bool inFixedStep = false;           // True while FIXED_UPDATE, PHYSICS_STEP or FIXED_END runs.
    bool droppedFixedTime = false;      // Spiral-of-death guard fired this frame.
    bool simulatedThisFrame = false;    // As built (U0): step 7 ran the simulation branch this frame (3.1).
};
```

Frame 0 uses `unscaledDeltaTime = fixedDeltaTime` so the first frame is deterministic and runs exactly one fixed
step. `timeScale == 0` yields no fixed steps and `deltaTime == 0`; UPDATE still runs (UI reads `unscaledDeltaTime`).

The time scale is applied once, to the frame delta: it decides how many fixed steps a frame runs, and each step
(`advance_fixed_step`) adds the unscaled `fixedDeltaTime` to `fixedTime`. So `fixedTime` keeps pace with `time` while
the mode is RUNNING, and across a run of forced frames (`application::step_fixed`, 3.1 step 7, which honours the time
scale too), to within one fixed step and less any time the step cap drops (D3). Each switch between ordinary and forced
frames drops one leftover fraction (a forced frame resets the accumulator and a running frame drops the forced carry),
so every switch can widen the gap by up to one more fixed step. A PAUSED frame advances `time` and not `fixedTime`, so
the two part by the paused time (amended 2026-12-11, code sweep F146).

### 2.2 `fixed_step_clock` (`conjure/engine/fixed_step_clock.h`)

Pure value type, no clock, fully unit-testable.

```cpp
struct fixed_step_result {
    uint32_t stepCount = 0;
    float interpolationAlpha = 0.0f;
    bool droppedTime = false;
};

class fixed_step_clock {
    private:
        double mAccumulatorSeconds = 0.0;
        float mFixedDeltaSeconds = 1.0f / 60.0f;
        uint32_t mMaxStepsPerFrame = 8;

    public:
        fixed_step_clock();
        fixed_step_clock(float fixedDeltaSeconds, uint32_t maxStepsPerFrame);
        ~fixed_step_clock();

    public:
        /// <summary>
        /// Adds a scaled frame delta and returns how many fixed steps to run this frame plus the alpha to use
        /// after them. When the step cap is hit the leftover is discarded so a slow frame cannot snowball.
        /// </summary>
        [[nodiscard]] fixed_step_result advance(float scaledDeltaSeconds);

        void reset() noexcept;
        void set_fixed_delta(float fixedDeltaSeconds);
        [[nodiscard]] float fixed_delta() const noexcept { return mFixedDeltaSeconds; }
};
```

`advance`: `acc += delta; steps = floor(acc / dt); if (steps > max) { steps = max; acc = 0; dropped = true; }
else { acc -= steps * dt; } alpha = acc / dt`.

### 2.3 Configuration (`conjure/engine/engine_config.h`)

Enums: `rhi_backend_choice : uint8_t { AUTO, D3D12, VULKAN, NULL_DEVICE }`,
`audio_backend_choice : uint8_t { AUTO, MINIAUDIO, NULL_DEVICE }`,
`offscreen_debug_view : uint8_t { NONE, AMBIENT_OCCLUSION }` (W5-GOLDEN-NIGHTLY-B). Constant:
`MAX_OFFSCREEN_EXTENT = 16384`, the largest off-screen side `validate()` accepts (the D3D12 2D texture limit at
feature level 11_0). Settings structs (all fields initialised):

| Struct | Fields (type, default) |
|---|---|
| `window_settings` | `std::string title = "Conjure"`, `uint32_t width = 1600`, `uint32_t height = 900`, `bool fullscreen = false`, `bool resizable = true`, `bool vsync = true`, `aspect_ratio aspectRatio = {}` (fills; the shape of the game's picture, 4.2, #329) |
| `time_settings` | `float fixedDeltaSeconds = 1/60`, `float maxFrameDeltaSeconds = 0.1f`, `uint32_t maxFixedStepsPerFrame = 8`, `float timeScale = 1`, `float forcedFrameDeltaSeconds = 0` (> 0 replaces the wall clock), `bool interpolatePhysics = true` |
| `pacing_settings` | `uint32_t targetHz = 0` (0 = unpaced; used only when no vsync present happened), `bool sleepWhenUnfocused = true`, `bool paceForcedDelta = false` (a run with a forced frame delta is paced too, 3.3; no flag and no project file key sets it) |
| `rendering_settings` | `bool enabled = true`, `rhi_backend_choice backend = AUTO`, `gpu_validation_level gpuValidation = OFF` (`DEBUG_LAYER` in Debug by `defaults()`; `--gpu-validation off|debug|gpu`), `std::filesystem::path shaderDirectory = {}` (where `index.json` lies; empty = `<executable>/shaders`), `bool preferSoftwareAdapter = false` (WARP on D3D12, a CPU ICD on Vulkan through `rhi::device_desc::preferSoftwareAdapter`; the backend choice and the `AUTO` order stay, the null device ignores it; `--software-adapter`, no project file key), `uint32_t offscreenWidth = 0`, `uint32_t offscreenHeight = 0` (the off-screen target of a headless runtime, not the editor, on a real backend, read back by `application::read_back_offscreen`; 0 x 0 = no target; set in code only), `offscreen_debug_view offscreenDebugView = NONE` (what that target's camera views show; `AMBIENT_OCCLUSION` is the SSAO term as grey, without shadows; needs a size; set in code only) (W5-GOLDEN-NIGHTLY-B) |
| `physics_config` | `bool enabled = true`, `math::vec3 gravity = (0, -9.81, 0)`, `uint32_t maxBodies = 65536`. Engine-side summary only (D13): `physics_subsystem` builds the full `physics::physics_settings` with `physics::physics_settings::from_json(project.physics, project.extensions["physics_layers"])`, so every field of `14_physics.md` 2.1 is authorable under `"physics"` (snake_case) without the engine naming it (R53) |
| `audio_config` | `bool enabled = true`, `audio_backend_choice backend = AUTO`, `uint32_t sampleRate = 48000`, `std::string deviceName = ""` (empty = default; the project file key is `device`), `float masterGain = 1`, `float dopplerFactor = 0`, `float speedOfSound = 343`, `std::vector<audio_group_setting> groups` (`{ std::string name; std::string parent; float gain; }`); mapped one-to-one onto `audio::audio_settings` by `audio_subsystem` (`12_audio.md` 4.4, 8; `NULL_DEVICE` -> `audio_backend_kind::NULL_BACKEND`) (R52) |
| `assets_settings` | `bool hotReload = true` (polling file watcher + `hot_reload_controller`; ignored in Distribution and by cooked projects, off in `headless_defaults()` so a headless frame stays allocation-free, 09 item 15a), `bool deferStartupImports = false` (step 17 imports only the startup scene and what it uses and lists the rest; ignored by cooked projects; no project file key and no flag: the editor sets it for a window that a person runs, `04_editor.md` 3.2; amended 2026-12-24, code sweep F732) |
| `scripting_settings` | `bool enabled = true`, `bool required = true` (false: missing runtime warns and disables), `std::filesystem::path gameAssembly` (relative to project root), `bool hotReload = true` (ignored in Distribution), `script_export_mode exportMode = FRAMEWORK_DEPENDENT` (`FRAMEWORK_DEPENDENT`, `SELF_CONTAINED`), `bool exportDebugSymbols = false` (R39) |
| `modules_settings` | `std::vector<std::filesystem::path> searchPaths = {"modules"}`, `bool enginePlugins = true` (also discover `<engine>/plugins`), `std::vector<std::string> required = {}` (manifest names that must load) (R20) |
| `jobs_settings` | `uint32_t workerCount = AUTO_WORKER_COUNT` (`0xFFFFFFFF` = `hardware_concurrency - 1` clamped to `[1, 16]`; `0` = every job runs inline on the calling thread, `08_testing.md` D4) |
| `memory_settings` | `size_t frameArenaBytes = 32 MiB`, `size_t frameThreadBlockBytes = 256 KiB` |

```cpp
struct engine_config {
    bool headless = false;
    bool editor = false;                        // Set by conjure_editor; enables imgui_layer and editor hooks.
    bool runsProjectCode = true;                // False: the editor's Safe Mode (04_editor.md D27, #486). No module but
                                                // the built-in ones, no script assembly, and no .NET loads. Set in code
                                                // only: no project file key and no engine flag names it.
    uint64_t maxFrames = 0;                     // 0 = run until quit.
    std::filesystem::path projectPath = {};     // The project's folder or file (2.10); empty = no project.
    std::filesystem::path startupSceneOverride = {};
    core::log_level logLevel = core::log_level::INFO;
    std::filesystem::path logFile = {};
    window_settings window = {};
    time_settings time = {};
    pacing_settings pacing = {};
    rendering_settings rendering = {};
    physics_config physics = {};
    audio_config audio = {};
    scripting_settings scripting = {};
    jobs_settings jobs = {};
    memory_settings memory = {};

    [[nodiscard]] static engine_config defaults();
    [[nodiscard]] static engine_config headless_defaults();
    [[nodiscard]] core::result<void> validate() const;
};
```

`headless_defaults()`: `headless = true`, `window.width = 1280`, `window.height = 720` (the `null` window size area
H assumes, R33), `rendering.enabled = false`, `rendering.backend = NULL_DEVICE`,
`audio.backend = NULL_DEVICE`, `scripting.enabled = false`, `time.forcedFrameDeltaSeconds = 1/60`,
`jobs.workerCount = 2`. Tests opt individual subsystems back in; on the command line `--scripting` does that for
scripting (D12).

`validate()` rejects (`engine_error::INVALID_CONFIG`, message names the field): `fixedDeltaSeconds <= 0`;
`maxFrameDeltaSeconds < fixedDeltaSeconds`; `maxFixedStepsPerFrame == 0`; zero window size when not headless;
`rendering.backend == NULL_DEVICE` when not headless; `headless && rendering.enabled && backend != NULL_DEVICE`
unless the run has an off-screen size or `preferSoftwareAdapter` (W5-GOLDEN-NIGHTLY-B: a real device without a window
exists only for an off-screen target or on the software adapter, which is how the editor's `--offscreen
--software-adapter` gets one); an off-screen size with one side 0 and the other not, or a side above
`MAX_OFFSCREEN_EXTENT`; a non-zero off-screen size outside a headless runtime with rendering enabled on a real backend
(not headless, the editor, rendering off or `NULL_DEVICE`); an `offscreenDebugView` other than `NONE` without an
off-screen size; `frameThreadBlockBytes > frameArenaBytes`; `forcedFrameDeltaSeconds < 0`. `validate()` bounds a side
by `MAX_OFFSCREEN_EXTENT` only: a device may report less (a Vulkan `maxImageDimension2D`), so `renderer_subsystem`
compares each side with `rhi::device_capabilities::maxTextureDimension2d` before it creates the target, and a larger
side fails startup with `RENDERER_INIT_FAILED`.

### 2.4 Phases (`conjure/ecs/system_phase.h`; helpers in `conjure/engine/engine_phase.h`)

```cpp
namespace conjure::ecs {
    enum class system_phase : uint8_t {
        FRAME_BEGIN,        // Hot reload apply, script OnCreate, pending scene loads.
        FIXED_UPDATE,       // [fixed loop] C# FixedUpdate, character controller input.
        PHYSICS_STEP,       // [fixed loop] physics.push_transforms then physics.step.
        FIXED_END,          // [fixed loop] physics.pull_transforms (prev/curr poses), contact events.
        UPDATE,             // C# Update, animation, gameplay, plugin systems.
        LATE_UPDATE,        // C# LateUpdate, camera follow.
        TRANSFORM,          // Hierarchy propagation: world_transform and render_world_transform.
        SYNC,               // Mirrors into audio (listener/sources) and renderer (camera/light params).
        EXTRACT,            // Culling + extraction into render_scene, debug draw flush.
        FRAME_END,          // Deferred destroys, OnDestroy, asset unloads, stats commit.
        COUNT
    };
}

namespace conjure::engine {
    [[nodiscard]] std::string_view to_string(ecs::system_phase phase) noexcept;
    [[nodiscard]] constexpr bool is_fixed_phase(ecs::system_phase phase) noexcept;
}
```

Every phase ends with a scheduler command-buffer flush; structural changes become visible at phase boundaries and
never mid-phase. The three fixed phases run `stepCount` times as a group; all others run exactly once.

### 2.5 `engine_context` (`conjure/engine/engine_context.h`)

Non-owning service table, forward declarations only. A null pointer means "compiled out or disabled by
configuration"; every consumer must early-out on it. Pointers are stable from `initialise()` to `shutdown()`.

```cpp
struct engine_context {
    application *app = nullptr;
    const engine_config *config = nullptr;
    const project *project = nullptr;           // nullptr when no project is loaded.
    const engine_time *time = nullptr;
    frame_memory *frameMemory = nullptr;
    core::jobs::job_system *jobs = nullptr;
    core::vfs::file_system *filesystem = nullptr;
    platform::window *window = nullptr;         // Null backend when headless, never nullptr after init.
    platform::input *input = nullptr;
    rhi::device *device = nullptr;              // nullptr when rendering.enabled == false.
    assets::asset_manager *assets = nullptr;    // Always present: cache source (dev) or pack source (cooked) (R22).
    assets::asset_database *assetDatabase = nullptr;   // nullptr in cooked (exported) projects.
    ecs::component_registry *components = nullptr;
    ecs::world *world = nullptr;
    ecs::scheduler *scheduler = nullptr;
    scene::scene_manager *scenes = nullptr;
    renderer::renderer *renderer = nullptr;     // nullptr when rendering disabled or compiled out.
    physics::physics_world *physics = nullptr;
    audio::audio_engine *audio = nullptr;
    // nullptr when disabled, or unavailable outside an editor (R27). An editor without .NET has one that runs
    // nothing and keeps the scripts of the scenes.
    scripting::script_runtime *scripting = nullptr;
    modules::module_manager *modules = nullptr;        // registry() for reads; request_* for the editor (R19).
    diagnostics::check_registry *checks = nullptr;     // Self-verifying samples (area H 2.5).
    const frame_stats *stats = nullptr;                // Read by diagnostics_frame_stats (15_bindings.md) and the editor profiler (R51).
    renderer::render_defaults *renderDefaults = nullptr;   // The live "rendering.defaults", also when rendering is off.
    renderer::debug_draw *debugDraw = nullptr;         // nullptr without a renderer and in Distribution.
    ui::ui_runtime *ui = nullptr;                      // The game's UI (19_ui_system.md 3.2).
    bool audioStartsHeld = false;   // True: engine.audio_sync starts no source (the editor, game not running).
};
```

New members go to the end, so that none of the others moves.

### 2.6 `frame_memory` (`conjure/engine/frame_memory.h`)

`class frame_memory` wraps one `core::memory::frame_allocator mAllocator` and a `uint64_t mEpoch`. Constructed
from `const memory_settings &`. API: `[[nodiscard]] void *allocate(size_t bytes, size_t alignment)` (thread-safe
bump from the calling thread's block; arena overflow falls back to the heap, counts and logs once per second with
the high-water mark); `template <typename ElementType> std::span<ElementType> allocate_span(size_t count)`;
`template <typename ElementType, typename... Args> ElementType *construct(Args &&...args)` (trivially destructible
types only); `void reset()` (main thread only, at FRAME_BEGIN; asserts no scheduler job is in flight);
`uint64_t epoch() const noexcept`; `frame_memory_stats stats() const noexcept` where `frame_memory_stats` is
`{ size_t highWaterBytes; size_t capacityBytes; uint32_t overflowCount; }`.

Requirements on `core::memory::frame_allocator`: one arena of `frameArenaBytes`; each thread grabs a
`frameThreadBlockBytes` block via one atomic bump and allocates inside its thread-local block lock-free (the block
is held in a `thread_local` slot, matched to its allocator and frame; amended 2026-12-22: this said the slot was
indexed by `core::jobs::thread_index()`, which the allocator does not use, and section 11 gave that as the reason the
worker pool cannot be resized); `reset()` returns all blocks; `overflow_count()`. Anything
frame-allocated is dead at the next FRAME_BEGIN. `render_scene` buffers are persistent renderer storage.

### 2.7 `frame_stats` (`conjure/engine/frame_stats.h`)

```cpp
struct frame_sample {
    float frameMilliseconds = 0.0f;
    std::array<float, static_cast<size_t>(ecs::system_phase::COUNT)> phaseMilliseconds = {};
    float submitMilliseconds = 0.0f;
    float pacerSleepMilliseconds = 0.0f;
    uint32_t fixedSteps = 0;
    uint32_t jobsExecuted = 0;
    size_t frameMemoryHighWater = 0;
    bool droppedFixedTime = false;
};

```

`class frame_stats` keeps a ring of `HISTORY_SIZE = 240` samples (`mSamples`, `mWriteIndex`,
`mTotalDroppedFixedSteps`) with `void commit(const frame_sample &sample)`, `const frame_sample &latest() const
noexcept`, `std::span<const frame_sample> history() const noexcept` and
`float average_frame_milliseconds(size_t frameCount) const noexcept`. The editor profiler panel reads it.

### 2.8 Layers (`conjure/engine/layer.h`, `conjure/engine/layer_stack.h`)

Layers are hooks for executables (editor workspace, ImGui bracket, debug overlay, game bootstrap). Game logic lives
in ECS systems and scripts. Events travel from the top (overlays) downwards and stop at the first layer returning
`true`; updates travel bottom-up.

```cpp
class layer {
    private:
        std::string mName = "";

    public:
        explicit layer(std::string name);
        virtual ~layer();

    public:
        [[nodiscard]] std::string_view name() const noexcept { return mName; }
        [[nodiscard]] virtual core::result<void> on_attach(engine_context &context);
        virtual void on_detach(engine_context &context);
        virtual void on_frame_begin(engine_context &context);   // After input snapshot, before FRAME_BEGIN.
        virtual void on_update(engine_context &context);        // After UPDATE, before LATE_UPDATE.
        virtual void on_imgui(engine_context &context);         // After SYNC, before EXTRACT; ImGui frame open.
        virtual void on_imgui_end(engine_context &context);     // After every layer has drawn its widgets.
        virtual void on_frame_end(engine_context &context);     // After FRAME_END.
        [[nodiscard]] virtual bool on_event(engine_context &context, const platform::event &event);
        [[nodiscard]] virtual bool on_close_request(engine_context &context);   // True keeps the window open.
};
```

`on_close_request` (added with the editor's unsaved-changes prompt, 04_editor.md 3.14) is asked top-down when the
window is asked to close, at step 3: on a `close_event` before any `on_event` sees it, and on `window::should_close()`
after the pump when no `close_event` came (`window::request_close()` from code). The default returns false and the
application quits with `exit_code::OK`. A layer that returns true keeps the window open: the frame loop calls
`window::cancel_close()`, requests no quit and delivers that `close_event` to no `on_event`; the layer quits later
through `application::request_quit` (the editor after Save or Discard) or not at all (Cancel).

`class layer_stack` owns `std::vector<std::unique_ptr<layer>> mLayers` split at `mOverlayBegin`, plus deferred
`mPendingPush` / `mPendingPop` applied while `mIterating` is false. API: `layer &push_layer(std::unique_ptr<layer>)`
(below the overlays), `layer &push_overlay(std::unique_ptr<layer>)`, `void pop(layer &)`,
`bool dispatch_event(engine_context &, const platform::event &)`, `bool dispatch_close_request(engine_context &)`
(top-down; true at the first layer that keeps the window open), `std::span<const std::unique_ptr<layer>>
layers() const noexcept`, `void apply_pending(engine_context &)` (attaches pushes, detaches pops; called by the
application at step 13). Pushes and pops during iteration are deferred to that call.

The engine provides `game_layer` (quits on window close), `imgui_layer` (editor builds only), and
`debug_overlay_layer` (draws `frame_stats` outside Distribution). The editor executable provides `editor_layer`.

`imgui_layer` feeds events to ImGui and calls `ImGui::NewFrame()` at frame begin. With a window it advertises
`ImGuiBackendFlags_HasMouseCursors`. Once every layer has run `on_imgui`, its `on_imgui_end` calls
`ImGui::Render()`, applies the requested cursor shape, and hands the draw data to the renderer when present.
Only a changed shape reaches the window. The layer leaves the cursor alone when
`ImGuiConfigFlags_NoMouseCursorChange` is set or the game has selected `HIDDEN` or `DISABLED`. It owns the shape in
`NORMAL` and in `CAPTURED`, where the pointer stays visible and would otherwise keep the last shape set. A software
cursor or `ImGuiMouseCursor_None` requests `cursor_shape::NONE` in `NORMAL` and `ARROW` in `CAPTURED`. Wait and
Progress use the arrow because GLFW has no standard shapes for them.

A host that shows the game in an ImGui window calls `set_game_mouse_area(picture)` while it draws that window, every
frame the game plays (the editor's Game panel). In the next pump a pointer in `NORMAL` mode then moves and presses in
the picture at once, before ImGui has recognised the hover, unless another ImGui window, a popup, or a drag is in the
way. A drag stays with the side it began on. When the picture goes away in the middle of a press, the game UI's
pressed button is cancelled, and the input state still gets the release.

Amended 2026-12-22. The layer owned the shape in `NORMAL` alone, so a game that captured the pointer kept the
editor's last shape, such as the hand from clicking Play, until it released it. `imgui_layer_stats::cursorUpdates`
is gone: only tests read it, and they record the window's calls instead (`recording_window.h`, `08_testing.md` 1).

Amended 2026-12-17 (U1-H; note added 2026-12-21). The two paragraphs before the 2026-12-22 note and `on_imgui_end` in
the interface above were rewritten in place. Before, they said `imgui_layer` was built with `CONJURE_WITH_RENDERER`
outside Distribution and ended the ImGui frame inside its `on_imgui`. The code has built it with the editor alone, and
ended the frame in `on_imgui_end` after every layer drew, since wave 4 (2026-11-12), so the text was corrected to it.
The cursor shape is new in U1-H (`11_platform.md` 3.3).

### 2.9 Subsystems (`conjure/engine/engine_subsystem.h`)

Adapters between the engine and each module share one interface so unwind is uniform. Public so executables can
add their own, before `initialise()`. A module cannot add one yet: `application::add_subsystem`, called through the
`application` service from a module's entry or `onActivated`, fails the module's load with a message that says so
(`modules::module_manager::refuse_loading`, `07_modules.md` 3.3) and never starts the subsystem. The application keeps
the object while the module may still use a pointer to it, in the rest of the callback and in its `onDeactivating`, and
destroys it on `module_binary_closing_event`, while the library is mapped, or on `module_load_failed_event` for a
module that closes no library; one whose module ended `FAULTED` goes as the subsystems stop. A plugin the project
requires therefore stops the start, and an optional one is left out with an `ERROR`. The engine cannot yet shut a module's subsystem down and destroy it before that module's library unloads, and
an object left to the application's own teardown would be destroyed by code that is no longer mapped; issue #351 brings
that support (amended 2026-12-23, code sweep F073).

```cpp
class engine_subsystem {
    public:
        engine_subsystem();
        virtual ~engine_subsystem();

    public:
        [[nodiscard]] virtual std::string_view name() const noexcept = 0;
        [[nodiscard]] virtual core::result<void> startup(engine_context &context) = 0;
        [[nodiscard]] virtual core::result<void> post_startup(engine_context &context);  // After all startups.
        [[nodiscard]] virtual core::result<void> register_systems(ecs::scheduler &scheduler, engine_context &context);
        virtual void begin_frame(engine_context &context);      // Main thread, before FRAME_BEGIN.
        virtual void end_frame(engine_context &context);        // Main thread, after FRAME_END.
        virtual void shutdown(engine_context &context) = 0;     // Must be safe after a failed startup.
};
```

`register_systems` (startup step 18, 3.4) returns the scheduler's error unchanged, typically through `CONJURE_TRY`
on each `add_system`; the default adds nothing and succeeds. An error stops startup: it is never logged and
skipped, so the engine never runs with part of its systems (amended 2026-12-11, code sweep F078).

From the start of the subsystems the application also listens for `modules::module_binary_closing_event`
(`07_modules.md` 4.7). When a module's shared library closes in a running session, on an unload or a full reload (a
rebuilt plugin) or in a load that
fails after its entry ran, it drops unrun the queued main-thread tasks whose code lives in that library, from its own
queue and from core's process-wide one, and keeps every other task queued in its order. It repeats until a pass finds
none, since the destructor of a dropped task may post another, and logs the count at `DEBUG`. A task is recognised by an
address: the function for a plain function pointer, else the type information of the callable's type, which the compiler
emits in the binary that holds a lambda's or a functor's code (`module_manager::binary_contains`). No drain is under way
then: the manager closes nothing inside a frame. A managed-only reload closes no library and drops nothing. Not
recognised, and left queued: a task of engine code that holds a callback of the module, as the managed build's
completion task does (engine code that takes a module's callback must not let it outlive the module), and, on Linux, a
callable type the engine defines too, such as the same `std::bind` instantiation, whose type information the loader
merges with the engine's. A plugin's task may therefore be dropped when the plugin reloads, so what it holds must be
safe to destroy unrun (amended 2026-12-23, #354). The editor no longer reloads the plugins as it binds to the engine:
its consumer joins the loaded modules (`07_modules.md` 4.5; amended 2026-12-23, code sweep F073).

### 2.10 Project (`conjure/engine/project.h`)

A project on disk is a folder with one `<name>.cnjr` file. An exported game has the same document as `project.json`
with `"cooked": true` (3.6). Settings below apply to both files unless stated otherwise.
`project_file_name(name)` proposes the file name for a new project, and a later change of the title does not rename
the file.

Modules are discovered by `module.json` manifests (`07_modules.md` 3.1): under each of `modules.searchPaths`,
under `<engine>/plugins` when `enginePlugins` is true, and at the project root (the single `game` module); the
`modules.required` names must load or startup fails (R20). `struct project_description` fields: `uint32_t
schemaVersion = 1`, `std::string name`, `std::string version = "0.1.0"`, `std::string engineVersion`,
`std::filesystem::path assetsRoot = "assets"`, `std::filesystem::path cookedRoot = "cooked"`,
`std::filesystem::path startupScene` (relative to `assetsRoot`), `modules_settings modules`, the
`window`/`time`/`physics`/`rendering`/`audio`/`assets`/`scripting` settings structs, `alwaysInclude` (3.6 step 2),
`ui_project_settings ui` (`19_ui_system.md` 6.2, 12.8), `layers` (the scene layer names, at most 32),
`core::json::document extensions` (opaque per-module sections preserved verbatim) and
`bool cooked = false` (true in an exported build: only `cookedRoot` is mounted, and `runtimeComponents` lists what it
may load). `physicsSection` and `renderingSection` keep the raw objects of the file, so keys the engine does not read
survive a save.

`class project` holds its root folder, its file name, and `mDescription`. `static locate(path)` picks the file without
opening it: the file `path` names, or in a folder its one `.cnjr` file, which wins over a `project.json` beside it.
A folder with several is `PROJECT_INVALID` and asks for a project file. `static load(path)` opens what `locate` picks.
It refuses a `project.json` that is not cooked (`PROJECT_INVALID`): the editor renames such a file when a person opens
it (`04_editor.md`). `save()` replaces the opened file atomically, and fails when it has disappeared or become a link.
`file_name()`, `file_path()`, `game_name()`, `description()` (const and mutable), `root_directory()`,
`assets_directory()`, `cooked_directory()` (absolute, resolved against the root) and
`void apply_to(engine_config &config) const` (copies the settings sections and `startupScene`) complete it, with
`startup_problems()`: what would keep a start with a window from running these settings, at most one problem for each
of configuration, physics, and audio.

The document (schema version 1, snake_case keys):

```json
{
  "schema_version": 1, "name": "FeatureTest", "version": "0.1.0", "engine_version": "0.1.0",
  "assets_root": "assets", "cooked_root": "cooked", "startup_scene": "scenes/main.scene.json", "cooked": false,
  "modules": { "search_paths": ["modules"], "engine_plugins": true, "required": ["feature_test_module"] },
  "window": { "title": "Feature Test", "width": 1600, "height": 900, "fullscreen": false, "vsync": true,
              "aspect_ratio": "fill" },
  "time": { "fixed_hz": 60, "max_frame_delta_seconds": 0.1, "max_fixed_steps_per_frame": 8 },
  "physics": { "gravity": [0.0, -9.81, 0.0], "max_bodies": 65536 },
  "rendering": { "backend": "auto" },
  "audio": { "backend": "auto", "sample_rate": 48000, "device": "", "master_gain": 1.0, "doppler_factor": 0.0,
             "speed_of_sound": 343.0, "groups": [{ "name": "Music", "parent": "", "gain": 0.8 }] },
  "assets": { "hot_reload": true, "always_include": [] },
  "ui": { "registry": "", "default_font": "" }, "layers": ["Default"],
  "scripting": { "assembly": "bin/FeatureTest.Game.dll", "hot_reload": true,
                 "export_mode": "framework-dependent", "debug_symbols": false },
  "extensions": { "physics_layers": { "names": ["default", "player"], "ignore": [["player", "player"]] } }
}
```

`extensions.physics_layers` names the physics layers and the pairs that do not collide (`14_physics.md` 2.2). Its
optional `retired` lists the slots of deleted layers. A slot keeps its place, so the numbers that bodies store stay
right. A `window` without a `title` takes the project's name, and `save()` leaves it out again.

Rules: unknown top-level keys log one `WARN` each and are preserved in `extensions` on save. Amended 2026-12-22:
`project::parse(text, rootDirectory, warnings)` takes `project_parse_warnings` (`LOG` by default). `QUIET` logs none of
its WARNs (an unknown key, a key also in `extensions`, a source project's `runtime_components`, a legacy
`rendering.anti_aliasing`) and parses the same project; the editor uses it to compare the project file with the settings
it holds, so its edits and undos do not repeat the WARNs that opening the project logged. `schema_version` greater than
supported -> `PROJECT_SCHEMA_TOO_NEW`; missing file -> `PROJECT_NOT_FOUND`; parse failure -> `PROJECT_PARSE_FAILED` with
yyjson line/column; missing `name` -> `PROJECT_INVALID`. Relative paths resolve against the project root. `fixed_hz` is
stored for readability and converted to `fixedDeltaSeconds`. The export pipeline (3.6) writes the same file with
`"cooked": true`.

### 2.11 Application descriptor and command line (`application_desc.h`, `command_line.h`)

```cpp
struct application_desc {
    engine_config config = {};
    std::optional<project> project = {};
    core::clock *clockOverride = nullptr;       // Tests inject core::manual_clock; nullptr = steady clock.
    std::vector<std::string> unrecognisedArguments = {};   // Returned to the executable (--exec, --export).
    bool showHelp = false;
    bool runtimeLoadingGate = false;            // Only conjure_runtime sets it (CONVENTIONS.md 9).
    // Observes LOADING, READY, then FRAME after each completed update (the startup check of 3.6).
    std::function<void(const engine_context &, application_progress)> progress = {};

    /// <summary>
    /// Performs the whole configuration merge: baseConfig, then the project file (if --project), then command-line
    /// overrides, then validate(). The returned desc is final; application never re-reads configuration.
    /// </summary>
    [[nodiscard]] static core::result<application_desc> from_command_line(
      std::span<const std::string_view> arguments,
      const engine_config &baseConfig
    );

    /// <summary>The same merge from options parse_command_line() already read.</summary>
    [[nodiscard]] static core::result<application_desc> from_options(
      const command_line_options &options,
      const engine_config &baseConfig,
      project_parse_warnings warnings = project_parse_warnings::LOG
    );
};

[[nodiscard]] std::string_view command_line_help() noexcept;
```

Recognised flags: `--project <folder or .cnjr file>`, `--scene <asset path>`, `--headless`, `--frames <n>`,
`--rhi d3d12|vulkan|null`, `--audio miniaudio|null|off`, `--no-physics`, `--scripting`, `--no-scripting`,
`--no-render`, `--width <n>`, `--height <n>`, `--fullscreen`, `--no-vsync`, `--fixed-hz <n>`,
`--fixed-frame-delta <seconds>`, `--target-hz <n>`, `--time-scale <f>`, `--jobs <n>`, `--software-adapter`,
`--gpu-validation off|debug|gpu`, `--log-level <level>`, `--log-file <path>`, `--help`.
`--software-adapter` sets `rendering.preferSoftwareAdapter` for one run (W5-GOLDEN-NIGHTLY-B; `apply_command_line`
only ever turns it on): the device is created on WARP (D3D12) or a CPU driver (Vulkan), and its creation fails
(`DEVICE_CREATE_FAILED`) where no candidate backend has one; the null device ignores it, and with `--headless` alone it
changes nothing because rendering is off.
`--headless` applies `headless_defaults()` *before* the project and remaining flags. `--rhi d3d12|vulkan` together with
`--headless` logs a WARN and has no effect: `--headless` turns rendering off, and the project cannot turn it back on
under `headless` (`project::apply_to`). `--scripting` sets
`scripting.enabled = true` with the remaining flags, which is how a headless run executes scripts (D12);
`--scripting` with `--no-scripting` returns `BAD_ARGUMENTS`. Bad numeric values return `BAD_ARGUMENTS`.
`--fixed-hz <n>` sets `time.fixedDeltaSeconds = 1 / n` and raises `time.maxFrameDeltaSeconds` to that step when it is
lower, so a rate below 10 starts: no flag sets the clamp, and `validate()` (2.3) refused such a run with a message
about a field the user never set (amended 2026-12-22, code sweep A13-3). A clamp that is already higher is kept.
`time.fixed_hz` in the project file does not raise it: the file has its own `time.max_frame_delta_seconds`.

### 2.12 Errors and exit codes (`engine_error.h`, `exit_code.h`)

```cpp
enum class engine_error : uint16_t {
    NONE = 0, INVALID_CONFIG, BAD_ARGUMENTS, PROJECT_NOT_FOUND, PROJECT_PARSE_FAILED, PROJECT_INVALID,
    PROJECT_SCHEMA_TOO_NEW, JOBS_START_FAILED, WINDOW_CREATE_FAILED, DEVICE_CREATE_FAILED,
    ASSET_DATABASE_FAILED, RENDERER_INIT_FAILED, PHYSICS_INIT_FAILED, SCRIPT_RUNTIME_NOT_FOUND,
    SCRIPT_ASSEMBLY_LOAD_FAILED, SCRIPT_RUNTIME_INIT_FAILED, MODULE_LOAD_FAILED, SCHEDULER_CONFLICT,
    LAYER_ATTACH_FAILED, STARTUP_SCENE_FAILED, ALREADY_INITIALISED, NOT_INITIALISED, DEVICE_LOST, EXPORT_FAILED,
    NOT_AVAILABLE
};
[[nodiscard]] core::error make_error(engine_error code, std::string message);

enum class exit_code : int { OK = 0, INIT_FAILURE = 1, RUNTIME_FAILURE = 2, BAD_ARGUMENTS = 3, DEVICE_LOST = 4 };
```

---

## 3. Algorithms and flow

### 3.1 Frame sequence (`engine/src/engine/frame_loop.cpp`, invoked by `application::step_frame()`)

```
step_frame():
  0  module requests, before the frame opens      (application::run_frame) if any are queued: hold the component
                                                  registry, module_manager.apply_pending() (load/unload/reload;
                                                  R19); a refused hold leaves them queued for the next frame
  1  time.timeScale = a pending request           request_time_scale / restore_configured_time_scale (below), if any
     time.begin_frame(clock | forced delta)       clamp to maxFrameDelta, apply timeScale, frameIndex++; clears the
                                                  per-frame fields (simulatedThisFrame included);
                                                  a step_fixed(n) frame takes n * fixedDeltaTime, never clamped
  2  frameMemory.reset()                          safe: all scheduler jobs of frame N-1 completed at step 12
  3  window.pump_events()                         GLFW, main thread only
       for each event: if layers.dispatch_event() -> consumed; else if a ui_event_router is installed (4.2),
         router.route_event(event) and ui_may_consume(event) -> consumed (the game UI's seam: releases, level
         events, gamepad connections and window events always go on); else input.apply(event)
       close requested             -> layers.dispatch_close_request(): a layer keeps the window open ->
                                      window.cancel_close(), the close_event goes to no layer; otherwise
                                      request_quit(exit_code::OK). A close_event is asked about before dispatch;
                                      should_close() without one, once after input.end_frame()
       framebuffer resized (w,h>0) -> the size is kept; the newest of the pump is applied after it (below)
       focus lost/gained           -> pacer.set_unfocused(flag)
     input.end_frame()                            publishes the immutable input snapshot for this frame
     capture = router ? router.settle_capture_flags() : NONE
                                                  every frame, after the pump (the router routes injected events
                                                  there first); a router that removed or replaced itself there
                                                  leaves NONE; application::ui_capture() reports it (4.2)
     one resize, after the pump: the newest size the pump brought (it replaces a queued retry), else a resize an
       earlier frame queued (a failed resize's retry, section 6; an OUT_OF_DATE answer, step 11)
       -> renderer.resize_swapchain(w, h)   (drops its back-buffer framebuffers, then swapchain.resize;
          swapchain.resize(w, h) directly without a renderer)
  4  mainThreadQueue.drain()                      tasks posted from workers (core::jobs::post_to_main_thread)
  5  subsystems.begin_frame(); layers.on_frame_begin()
       assets_subsystem:    asset_manager.begin_frame(frameIndex); asset_manager.update();
                            hot_reload_controller.update()  (editor/dev builds; R23)
       scripting_subsystem: writes conjure_frame_block (time + input snapshot + ui_capture) and adds the
                            frame's presses and releases to those the next fixed step gets (below)
       imgui_layer:         ImGui::NewFrame()
  6  run_phase(FRAME_BEGIN)
  7  if simulationMode != PAUSED or the frame runs a step_fixed(n) request (it overrides PAUSED):
       time.simulatedThisFrame = true
       step_fixed(n): steps = floor(n * timeScale + carry), uncapped; carry = the fraction left over, shown
                      as time.interpolationAlpha; fixedClock.reset(); time.droppedFixedTime = false
       otherwise:     carry = 0; advanced = fixedClock.advance(time.deltaTime); steps = advanced.stepCount
                      time.interpolationAlpha = advanced.interpolationAlpha
                      time.droppedFixedTime = advanced.droppedTime   (rate-limited WARN, stats counter)
       time.fixedStepsThisFrame = steps; time.inFixedStep = true
       repeat steps times:
         run_phase(FIXED_UPDATE); run_phase(PHYSICS_STEP); run_phase(FIXED_END)
         time.fixedTime += fixedDeltaTime; time.fixedStepIndex++
       time.inFixedStep = false
       run_phase(UPDATE); layers.on_update(); run_phase(LATE_UPDATE)
     else:
       run_phase_filtered(UPDATE, RUNS_WHILE_PAUSED); layers.on_update()
       run_phase_filtered(LATE_UPDATE, RUNS_WHILE_PAUSED)
     if simulationMode == STEP_ONCE or the frame ran step_fixed: simulationMode = PAUSED
  8  run_phase(TRANSFORM)                         always: scene.apply_hierarchy_changes (EXCLUSIVE repair of raw
                                                  parent edits, 13_scene.md 3.7, R46) then scene.propagate_transforms:
                                                  world_transform + render_world_transform
  9  run_phase(SYNC)                              always: audio/renderer component mirrors, engine.render_bounds
                                                  (local_bounds from the mesh assets, with or without a renderer)
 10  if renderer:
       scene = renderer.begin_extract()           clears and returns the write render_scene (R8)
     layers.on_imgui()                            editor panels and gizmos
     layers.on_imgui_end()                        ImGui::Render(), cursor update, draw data to renderer if present (R9)
     if renderer:
       run_phase(EXTRACT)                         engine.render_extract: culling + instances + lights + sprites
                                                  + debug draw into `scene` (R7)
       renderer.end_extract()                     swaps the pair; snapshot immutable from here
 11  if renderer and not window.is_minimised():
       result = renderer.render_frame()           job-parallel cull/sort/fill, one command list, execute + present
       device.run_garbage_collection()            NVRHI requires at least once per frame
       on error: handle_render_failure(result)    see section 6
       on success, renderer.stats().swapchainOutOfDate:
                                                  queue a resize to window.framebuffer_size() for the next frame's
                                                  step 3, unless it is 0 x 0, there is no window or a resize is
                                                  already queued
 12  run_phase(FRAME_END)                         deferred destroys, OnDestroy, final structural flush
 13  subsystems.end_frame() (assets_subsystem: asset_manager.end_frame()); layers.on_frame_end(); layers.apply_pending()
 14  pacer.end_frame(presentHappened)             sleeps only when there was no vsync present (3.3)
 15  stats.commit(sample)
 16  if maxFrames != 0 and frameIndex >= maxFrames: request_quit(exit_code::OK)
```

Amended 2026-12-17 (U1-H; note added 2026-12-21): step 10's `layers.on_imgui()` and `layers.on_imgui_end()` run
with or without a renderer, as `frame_loop.cpp` has since wave 4; the diagram before put them inside
`if renderer:` and ended the ImGui frame in `on_imgui`. Ending it now also updates the cursor shape.

`run_phase(p)` = `scheduler.run_phase(p, frameInfo)` (the scheduler was constructed over the world and the job
system, `01_ecs.md` 4.7, R2); the scheduler flushes command buffers at the end of every stage and therefore of
the phase; the engine only asks for the phase and times it. The main thread executes jobs while waiting for
each phase's counter (D2), except LOW jobs it does not wait for. `frameInfo` is `ecs::frame_info` filled from
`engine_time` before each phase (`deltaTime`, `fixedDeltaTime`, `interpolationAlpha`, `time`, `frameIndex`,
`fixedStepIndex`, `inFixedStep`); inside a fixed phase `deltaTime` is the fixed delta and `fixedStepIndex` the
running step's index (the steps completed before it), elsewhere the frame's delta and the frame's total after its
steps (amended 2026-12-11, code sweep F134, F459).

Step 0 runs in `application::run_frame`, outside the frame, because the module manager refuses requests inside one
(`07_modules.md` D5). The component registry is held across them, since an unload or reload takes a module's
component code out and gives it back at quiescent points only; readers that start meanwhile wait for the hold. So
module entries and consumers must not wait on a job that reads the registry (amended 2026-12-11, code sweep
A14-1, A14-3).

Step 3 resizes the swapchain once per frame, after the pump: several sizes in one pump give one resize, and layers
see the resize event in the pump, before the swapchain is resized; nothing renders in between. A resize queued in a
frame (a failed resize's retry, an OUT_OF_DATE answer) waits for the next frame's step 3, after that frame's pump,
so it never meets the state that just refused it (amended 2026-12-11, code sweep A13-1).

A step_fixed frame (step 7, R13) honours the time scale: n steps at scale s simulate n * s steps' worth of time.
The whole steps run in that frame, with no step cap (the editor asked for exactly this much simulation), and the
fraction carries to the next step_fixed frame, so a run of them advances `fixedTime` by the same scaled time as
`time` (2.1). At a scale of zero the frame runs no fixed step and the mode still ends PAUSED. A frame that runs the
accumulator (RUNNING or STEP_ONCE), `cancel_fixed_steps()` and `initialise()` drop the carry, so the accumulator
never owes it twice (amended 2026-12-11, code sweep F146).

A frame may run no fixed step, so a tap could fall between two steps. Step 5 therefore collects the presses and
releases of keys, mouse buttons, and gamepads until the next `scripting.fixed_update`: every script's `OnFixedUpdate`
of that step sees them once, later steps of the frame see none, and `OnUpdate` keeps its own frame's. Step 7 forgets
what waits in a paused frame, at a time scale of zero, and after the window lost the focus (03_scripting.md).

Step 1 applies a pending time scale before `begin_frame` reads it (as built, U0; 19_ui_system.md 4.6, D37).
`application::request_time_scale` (a game's `time_set_scale`, `15_bindings.md` 2.3) and
`restore_configured_time_scale()` (the editor's Play and Stop, `04_editor.md` 3.7) only record a scale, and the last
request before a frame starts wins, so `engine_time` changes only between frames and the running frame keeps the
scale it started with. A request leaves the configured scale (`engine_config::time.timeScale`) alone;
`set_time_scale` still writes it and `engine_time` at once. `request_time_scale` refuses a negative or non-finite
scale with core `INVALID_ARGUMENT` and changes nothing. `engine_time::simulatedThisFrame` is cleared by `begin_frame`
and set at step 7 when the simulation branch runs (RUNNING, a STEP_ONCE frame, a step_fixed frame), also at a time
scale of 0, where the branch runs with no fixed step; a game UI's clock reads it.

Step 11's OUT_OF_DATE answer exists because the swapchain asks to be resized while the window may report no new
size: when the surface changes at the same size (a display mode or output change) no resize event comes, and
every later acquire would fail. The resize is skipped at 0 x 0 (a minimised window), as resize events are (amended
2026-12-11, code sweep L-port-1).

`run()` is `while (!mQuitRequested) { const auto result = step_frame(); if (!result) { log; mExitCode =
RUNTIME_FAILURE; break; } }` then `shutdown()`; returns `static_cast<int>(mExitCode)`.

### 3.2 Physics interpolation (scene-owned TRANSFORM pass)

- `scene` defines and registers `interpolated_transform { math::transform previous; math::transform current; }`
  (world-space pose pair, TRANSIENT) and `render_world_transform { math::mat4 matrix; }`. Physics is the only
  writer and the only module that adds or removes the component: the `ADDED` observer of a DYNAMIC/KINEMATIC
  `rigid_body` or a `character_controller` enqueues `add<interpolated_transform>` through the deferred buffer,
  the first pull writes `previous = current = pose`, and body destruction on a surviving entity removes it again
  (`14_physics.md` 3.3, R47). Past its first push an entity carries it only while it has a body or a character: the
  push that finds no body for a `rigid_body` (no usable collider, an asset that is not loaded, the body limit) takes it
  away, and the body's creation adds it back seeded with the pose of that moment (amended 2026-12-23, #349).
- `physics.pull_transforms` (FIXED_END, PARALLEL), for every dynamic body entity: `previous = current;
  current = jolt pose; local_transform = parentWorldInverse * current`. Kinematic and teleported entities are
  pushed by `physics.push_transforms` (PHYSICS_STEP, ordered `before("physics.step")`).
- `scene.propagate_transforms` (TRANSFORM, PARALLEL by hierarchy depth level, `RUNS_WHILE_PAUSED`) computes in one pass
  `world_transform = parentWorld * local` and `render_world_transform = parentRender * R`, where `R` is
  `lerp/slerp(previous, current, alpha)` expressed in parent-render space when the entity carries
  `interpolated_transform` and `time.interpolatePhysics`, otherwise `local`. Roots without a pose get `render == world`.
  With interpolation off the pass leaves the component out, so every entity renders where it is: only fixed steps write
  its poses, and nothing says they still describe an entity moved while none runs. The editor turns interpolation off
  while editing, while play is paused and before the first fixed step after play starts or resumes (`04_editor.md` 3.7;
  amended 2026-12-23, #363; until then "off" drew the component's current pose). This system is the single owner of
  transform propagation (R3): dirty tracking uses the ECS `changed<local_transform>` chunk filter plus scene's own
  `transform_dirty` tag and applies to `world_transform`; `render_world_transform` is recomputed for dirty entities and
  for every entity with an
  `interpolated_transform` in its ancestry (one "interpolated subtree" bit). Parallelism is per hierarchy depth level
  (`parallel_for_chunks` over the entities of one level, then the next), so wide trees under a single root still fan
  out.
- Renderer extraction reads `render_world_transform` only. Editor gizmos read `world_transform` (simulation truth).
  Result: one fixed step of visual latency, correct children of bodies, zero mutation of simulation state.

### 3.3 Frame pacing (`engine/src/engine/frame_pacer.{h,cpp}`)

Active for a frame iff no vsync present happened this frame (headless, rendering disabled, minimised, or
`vsync == false`) and the effective target is non-zero. Effective target, without a forced frame delta:
`pacing.targetHz` when non-zero, else `1 / fixedDeltaSeconds` when headless (servers tick at simulation rate by
default), else unpaced. `sleepWhenUnfocused` on an unfocused window forces 30 Hz.

With `forcedFrameDeltaSeconds > 0` the effective target is zero, whatever `targetHz` says: a test or a batch run
that fixes its frame time wants its frames back to back. `pacing.paceForcedDelta` is the one exception, for a host
that fixes the frame time and still waits on the outside world. With it, a run with a forced delta is paced: to
`pacing.targetHz` when non-zero, else to `1 / forcedFrameDeltaSeconds` rounded to a whole rate (exact for the
headless 1/60; the fixed step is not used here: at a fixed rate of 50 and a forced delta of 1/60, pacing to 50 would
play at five sixths of real time). At that rate simulated time is at most real time: it does not run ahead (but for
the rounding: a delta of 0.011 s paces at 91 frames a second and runs 0.1 % fast), and it falls behind whenever a
frame comes late, because a frame's deadline is its own start plus one period, so a late frame is not made up, while
every frame still simulates the forced delta. A window measures its frame time and keeps up; this
run does not. For the same reason any other rate changes the speed of the game and not only its frame rate:
`--target-hz 30` beside a forced 1/60 plays at half speed, and so would the unfocused rule. Only the editor sets the
flag, for a headless session that serves the AI protocol over TCP or standard input and output (`04_editor.md` 3.11):
without it that session ran its frames back to back while it waited for a request, which used a whole core, a game
played in it ran as fast as the machine allowed, and `--target-hz` did nothing. `--exec`, `--export`, a headless
session without a transport and the in-process tests, which start no server, leave it off and run at full speed; two
cases set it themselves, on a manual clock (amended 2026-12-22, code sweep F726; amended 2026-12-23 after its
review).

Implementation: hybrid sleep
(`core::clock::sleep_until(deadline - 2 ms)` then spin), accurate to 0.1 ms, never sleeps when behind. With vsync
the present inside `render_frame` is the back-pressure. `core::steady_clock` takes the sleep through a per-OS
backend (`10_core.md` 2.6): on Windows a high-resolution waitable timer, because a plain sleep wakes on the system
timer tick, 15.6 ms for a process that does not raise it, so a 14 ms pacer wait would take two ticks and a 60 Hz
target would run near 30 Hz (amended 2026-12-11, code sweep F230).

### 3.4 Startup order (`application::initialise()`)

| # | Step | Failure error |
|---|---|---|
| 1 | `core::log` sinks (console + `logFile`), `core::platform_detect` (idempotent) | never fails |
| 2 | `config.validate()`; assert state `CREATED` | `INVALID_CONFIG` / `ALREADY_INITIALISED` |
| 3 | `core::jobs::job_system::start(job_system_desc{.workerCount = workerCount})` | `JOBS_START_FAILED` |
| 4 | `frame_memory` | `OUT_OF_MEMORY` (core) |
| 5 | `core::vfs` mounts: `project://`, `assets://`, `engine://` (engine built-in content), `cooked://`; cooked projects mount `engine://` and `cooked://` only (R24; module content mounts as `modules://<name>/` at step 15; in an exported game it is in the pack, and nothing mounts there) | `PROJECT_NOT_FOUND` |
| 6 | `platform_subsystem`: window + input (`glfw` or `null`) | `WINDOW_CREATE_FAILED` |
| 7 | `rhi_subsystem`: `rhi::device::create(device_desc)` + `rhi::swapchain::create`; `AUTO` tries the platform default then the other compiled backend once; skipped when `rendering.enabled == false` | `DEVICE_CREATE_FAILED` |
| 8 | `assets_subsystem`: `asset_manager` (`cache_asset_source` or, when `cooked`, `pack_asset_source`), `asset_database` + importer registry + polling file watcher (non-cooked only, and only when `assets.hotReload`); `scan()` waits for `post_startup` so every importer is registered first (R33) | `ASSET_DATABASE_FAILED` |
| 9 | `ecs_subsystem`: `component_registry`, `world`, `scheduler(world, jobs)` | never fails |
| 10 | `scene_subsystem`: `scene_manager(world, assets)`; scene components registered (`scene::register_components`) | never fails |
| 11 | `audio_subsystem`: `audio_engine` (`miniaudio` or `null`); device failure falls back to `null` with `WARN`; registers audio component types into the ECS and audio asset types (R7) | never fails |
| 12 | `physics_subsystem`: `physics::physics_settings::from_json(project.physics, extensions.physics_layers)` + `validate()` (R53), `physics_world(settings, jobs)` (Jolt global init is reference counted inside, `14_physics.md` P4), `attach(world)`; `physics::register_components`; `physics::register_asset_types` (`conjure.physics.collision_mesh`, R44); forwards asset `RELOADED` to `on_asset_reloaded`; outside the editor, which does it itself (`editor_context`), applies a scene's `conjure.physics.gravity` over the project's whenever the scene settings change (`13_scene.md` S13; an invalid value is a `WARN` and leaves the project's) | `PHYSICS_INIT_FAILED` |
| 13 | `renderer_subsystem`: `renderer::create(renderer_desc)`; `renderer::register_asset_types`; registers renderer component types into the ECS; subscribes to asset events for `upload_*` / `release_*` (R7/R10) | `RENDERER_INIT_FAILED` |
| 13a | `ui_subsystem` (since U1; `19_ui_system.md` 4.1, 17.3; amended 2026-12-16): owns the game's `ui::ui_runtime` (`engine_context::ui`), registers the UI asset types before step 17's scan and, in a project with `ui.registry`, installs the game UI's event router; at step 17 it installs the UI's providers and, in a runtime, loads the `ui.default_font` family and creates the registry's STARTUP instances before step 20; at step 18 it registers `engine.ui_publish` and `engine.ui_update` (SYNC, also while paused, before `engine.render_sync` and `engine.audio_sync`) and, with a renderer, `engine.ui_extract` (EXTRACT) | a `ui.registry` that names no asset, or an asset that is not a registry, fails step 17 naming the key |
| 14 | `scripting_subsystem`: constructs `script_runtime` and registers `script_component`; no `initialize` yet because the bindings fill the native table at step 16 (R27) | never fails |
| 15 | `modules_subsystem`: `module_manager` + consumers (`ecs`, `assets`, `scripting`; the editor's joins the loaded modules after the start, `07_modules.md` 4.5), services (`engine_context`, `application`, `ecs::world`, `assets::asset_database`, `scene::scene_manager`), manifest-only static modules for the built-in libraries, `discover` + `add_manifest` + `load_all` (R18/R19); a `modules.required` failure is fatal, others warn; a module that calls `application::add_subsystem` fails to load (2.9) | `MODULE_LOAD_FAILED` |
| 16 | user-added subsystems (e.g. `bindings::scripting_bindings_subsystem` added by the executables, which fills the non-core `conjure_native_api` entries) in push order | their error |
| 17 | every subsystem `post_startup` in order: `assets_subsystem` runs `scan()` + `import_stale()` (R33), or with `assets.deferStartupImports` `scan()`, `defer_stale_imports()` and `import_deferred_closure()` of the startup scene, and sets the asset manager's load hook, so that a load imports what it needs first (`05_assets.md` 3.6; the host imports the rest between its frames and runs no script before that is done; amended 2026-12-24, code sweep F732); `scripting_subsystem` calls `script_runtime::initialise` (handshake; missing runtime is an error when `scripting.required`, else `WARN` + null context pointer) then `load_game_assembly` | `SCRIPT_RUNTIME_NOT_FOUND`, `SCRIPT_ASSEMBLY_LOAD_FAILED` |
| 18 | every subsystem `register_systems(scheduler)` in order; `scheduler.finalise()` validates access sets and labels (R2). The first `register_systems` error stops startup (2.9): the error names the subsystem and carries the scheduler's, and when the scheduler refused a name that a module loaded at startup took first (ecs `NAME_CONFLICT`), it names that module, the system and its phase instead, because a module must not take an engine system's name (`01_ecs.md` D13) (amended 2026-12-11, code sweep F078) | `SCHEDULER_CONFLICT` |
| 19 | layers `on_attach` in stack order | `LAYER_ATTACH_FAILED` |
| 20 | startup scene (`startupSceneOverride` or project `startupScene`) via synchronous `scene_manager::load`; fatal in runtime builds, `WARN` when `config.editor`; either way the failure is kept in `application::startup_scene_failure()` until the next `initialise()` (`04_editor.md` D22) | `STARTUP_SCENE_FAILED` |

State becomes `RUNNING`. Steps 11-14 compile only under their `CONJURE_WITH_*` option; the context pointer stays
null otherwise.

As built (U0; 19_ui_system.md 13.3, LD17): step 7 creates the swapchain `RGBA8_UNORM` for the editor and the runtime
alike (`rhi_subsystem::swapchain_format()`, no argument), because the game UI's colours are display-referred. An
exported game's frame therefore always takes the blit branch: the scene tonemaps into the renderer's `RGBA8_SRGB`
intermediate and the blit encodes it into the back buffer (`02_renderer.md` 3.3, 3.11). For a headless runtime with an
off-screen size (2.3) step 13 creates the off-screen target in the same format, with depth, so its frame goes through
the same tonemap and blit; `read_back_offscreen` still returns sRGB-encoded bytes, because the blit encodes them.

As built (U1; `19_ui_system.md` 12.1.15, D166; amended 2026-12-16): runtime components load at the end of
`start_core()`, after the mounts of step 5 and before step 8 registers any asset type. A cooked project loads exactly
the components its `project.json` lists, from the listed file below the exported folder once the runtime-loading gate
admits it, and one that does not load stops startup with `RUNTIME_COMPONENT_FAILED`, naming the component and the file.
A run from sources loads every component beside the executable and logs one ERROR for a missing or refused one, then
goes on. The process holds a component until the last application using it stops; that application releases it after
step 4 of shutdown, once the subsystems, and with them the UI's glyph pool, have stopped.

### 3.5 Shutdown order (`application::shutdown()`)

Idempotent; called by the destructor if the owner forgot. Each step is guarded by "was started".

1. `jobs.wait_idle()` (shutdown is the one place a global wait is correct), then `device.wait_for_idle()`.
2. `scene_manager.unload_all()`: fires `on_before_unload` for each loaded scene and, while any entity is left, once
   more with `SCENE_ID_AUTHORED` (the scripting subsystem destroys the unloading entities' script instances there,
   every instance once `scene_manager::unload_leaves_nothing_alive` says nothing survives, so `OnDestroy` sees live
   entities, R29, `13_scene.md` 3.11), destroys every entity and flushes commands so component destructors
   release physics bodies, audio sources and GPU handles while their owners are alive, then `asset_manager.collect()`.
3. Layers `on_detach` in reverse; pending pushes discarded. Then the main-thread tasks nobody ran are dropped, the
   application's own queue and core's process-wide one, each task destroyed without running, and
   `asset_manager.collect()` runs again: a layer or a dropped task may have held the last handle to an asset of a
   module's type, which must be freed before that module unloads in step 4 (amended 2026-12-22, code sweep F582).
4. Subsystems `shutdown` in reverse of startup (16 .. 6): user subsystems, modules unload, scripting (unload ALC),
   `ui_subsystem` (U1), renderer, physics, audio, scene, ecs, assets (watcher stopped first), rhi (final garbage
   collection), platform. While they stop, the application listens for `modules::module_unloading_event`, which comes
   after a module's `onDeactivating` and before its binary closes, and drops the queued main-thread tasks each time: a
   task a subsystem posts as it stops, or a module as it deactivates, is destroyed while the module its code or data may
   come from is still loaded (amended 2026-12-22, code sweep F582).
5. vfs unmount, `frame_memory` destroyed, `jobs.stop()`, the queued main-thread tasks dropped once more (what the last
   subsystems and jobs posted; no thread the application started is left to post), log flush. State `STOPPED`.

A failed start drops the tasks too (amended 2026-12-22, code sweep F582). The failed step's own clean-up runs with the
same listener, because the modules step's clean-up unloads the modules that did load; `initialise()` then detaches the
layers, drops the tasks before its collect, and stops the started subsystems and the core as above. Each drop goes on
until both queues are empty, since what a dropped task holds may post again from its destructor. A posted task is
therefore not sure to run, and what it holds must be safe to destroy unrun. A session that goes on while a module's
library closes (an unload, a hot reload) drops that library's tasks alone (2.9; amended 2026-12-23, #354, and code
sweep F073: the editor no longer reloads the plugins as a project opens).

### 3.6 Export pipeline (`conjure/engine/export.h`, `engine/src/engine/export_pipeline.cpp`; R21)

One owner for `conjure_editor --export <dir>` and the editor's `project.export` command:
`export_pipeline::run(const export_settings &settings, progress_fn progress) -> core::result<export_report>`,
synchronous, main thread. The editor uses `begin()` and one `advance(POLL)` a frame instead (below; amended 2026-12-24,
code sweep F490), or `advance(BLOCK)` in a headless `--export` or `--exec` run, and sends `progress` on as protocol
events. Steps, each logged; the first that fails ends the export with `EXPORT_FAILED`, and `<dir>` is as it was before.

**`<dir>` changes at the very end only** (amended 2026-12-23: a build that fails or is aborted leaves the original
files recoverable). The steps below write into `<dir>/.conjure_export/new`, on the same drive for certain, and step 6
ends by renaming what is there into `<dir>`. `.conjure_export` (`engine/src/engine/export_folder.h`) also holds
`previous/`, where the move puts the files it replaces, `state.json`, which marks the folder as an export's and lists
the renames before the first is made, and `lock`, which keeps a second export out. The files are renamed one by one, on
Windows the earlier ones too, so a folder that a window shows stops nothing. A rename that fails undoes the ones
before it. When the process dies during the move, `repair_interrupted_export(<dir>)`, which every export into `<dir>`
begins with, undoes them from the list, and until then `project::load` refuses `<dir>` (`PROJECT_INVALID`), so neither
the runtime nor the editor starts from parts of two games. A `.conjure_export` without the export's marks is refused
and kept. What cannot be deleted once the new export is in place is a warning, and the next export deletes it.
Before the first rename the new files are flushed to the storage device, so that a power cut after the deletion of the
earlier ones costs neither game. The list has the size and the write time of each new file: the undo takes only such a
file out of `<dir>`, or a copy of one in `previous/` that a person put back. It looks at all of them first, and when any
other is in the way it changes nothing and names them all. A list that names a path outside `<dir>` is refused whole;
no later export can use it either, so the error says what the person has to do.

**What an export replaces** (amended 2026-12-23, code sweep F461). A `<dir>` whose `project.json` says
`"cooked": true` (step 6 writes it) holds an earlier export. Without `export_settings::replaceEarlierExport` it is
refused with `ALREADY_EXISTS`, so that whoever calls asks the person first; step 2 and the move look again, for a game
that appeared meanwhile. A `project.json` that is any other JSON object is a project's and is refused with
`BAD_ARGUMENTS`, like the open project's own folder, and so is one that is no JSON object, which may be either's.
`export_settings::requireNewDirectory` instead creates `<dir>` and refuses one that exists (an export into a
time-stamped folder). With `replaceEarlierExport`, what an export writes there goes whole: `cooked/`, `managed/`,
`modules/`, `shaders/`, `CONTENT_NOTICES.txt`, `project.json` and the files of step 5, a link removed as a link while
what it points at stays. Every other entry stays. A `<dir>` without such a `project.json`, or one that is or holds a
folder the export reads from (the distribution directory, the prebuilt SDK, the project, the running program's folder),
loses only the files the new export has too. The report warns when it holds any of those names, and names the files
replaced in a folder that was no earlier export; it also warns when the earlier runtime went and step 5 copied none.

**The startup check.** With `export_settings::checkStartup` (off in the struct; `project.export` and `--export` turn
it on, `--no-check-startup` off) step 6 starts the finished game before anything moves into `<dir>`:
`engine/src/engine/export_startup.cpp` runs the copied program from the staging folder for 60 headless frames without
sound, with `--scripting` when the project uses scripts, and with the user's folders and the temporary folder pointed
at a folder of its own that is deleted afterwards. The runtime writes its milestones to the file
`--startup-report` names. The check passes when the game ends with exit code 0 and has reported 60 completed updates,
its startup scene, and its scripts. A game without progress for 30 seconds is stopped, with every process it started.
The files the export wrote are recorded before the run and compared before the move, so a file or folder the game
added or changed there refuses the export. `export_report::startupCheck` has the result. A program path over 251
characters, which Windows cannot start, skips the check with a warning. A failed check is `EXPORT_FAILED` naming
`check_startup`. Only a host that polls and gave an `export_review` may decide otherwise: the run waits until
`export_review::keep` is set. True moves the game into place with a warning, if its files are still the recorded ones,
and false ends the run with `CANCELLED`.

**A game that still runs, and a full drive.** Windows refuses to replace a file that is open or running
(`core::vfs::is_file_in_use`). `begin()` looks at every file of an earlier export and refuses, naming the one in use,
before any work. The move looks again, at every file it replaces: with `POLL` it moves nothing while a file is in use,
`export_run::waiting_for()` says what to close, and the next `advance()` asks again, so a finished export is not lost;
with `BLOCK` it asks for about two seconds, longer than a virus scanner holds a file, and is `EXPORT_FAILED` then. Linux
and macOS replace such a file, and the running game keeps the old one. `begin()` also refuses a drive with less room
than the files steps 3 to 5 copy need, and step 2 asks again once the pack is written: its size is not known before. An
earlier export larger than the free space is a warning only.

A host that has to stay responsive while it exports calls `export_pipeline::begin(settings, progress) ->
core::result<std::unique_ptr<export_run>>` instead, and then `export_run::advance()` once a frame. `begin()` makes the
checks `run()` makes before step 1, with the same errors, and names the first step; each `advance()` does one step's
work and names the next step before it returns, so the host draws a step's name before the call that blocks for its
work. A step that runs a tool (cmake in step 1, each dotnet command of step 3) starts it and returns: with
`export_wait::POLL` the calls after that return at once while the tool runs, so the host keeps drawing, and with
`BLOCK` a call waits for the tool to exit. What still blocks inside one call is the engine's own work: the cook above
all, the copies of steps 4 and 5, the `dotnet --version` that step 3 asks before its first command, and the flush and
the renames that end step 6, up to about two seconds for a new file that a program holds. One wait for a tool is left: a
tool that has exited while a process it started keeps its output open is waited for until the output closes or the
tool's timeout passes (dotnet runs with MSBuild's node reuse off for that reason; a cmake generator that leaves a server
behind is not covered). `run()` is `begin()` and a loop over `advance(BLOCK)`, so both routes write the same export. The
run holds copies of the project and the engine configuration, so an edit between two calls does not reach it. Only one
run may be active for an output directory: a second one is refused. `export_run::cancel()`, or destroying the run, ends
it with `CANCELLED` (core) and kills a tool that is running. The call returns once the tool and whatever holds its
output are gone; the other processes the tool started are told to end and are not waited for, so step 3's staging
directory can still be in use, and then it stays, with a warning. `<dir>` is as it was before the export. `begin()`
records the modules that ship, and steps 2 and 4 fail with `EXPORT_FAILED` naming `cook_assets` or `export_modules`, and
the modules that came or went, when they are no longer the same: step 2 asks before it cooks, step 4 before it copies
the modules. Only a host that advances over several frames can cause that, because inside `run()` no module request is
applied (amended 2026-12-22, code sweep F490; amended 2026-12-23, #360).

**Script checks before writing (amended 2026-12-26).** When `publishManaged` is requested and either
the project or engine enables scripting, `find_game_scripts` checks for sources left in the old
`<project>/scripts/`. It refuses the export and names `project.move_scripts`. A stray source directly beside
the project file gives a warning. For the standard game project, the export also checks for unrepresentable
asset paths, scripts reached through directory links, and source links that leave the assets. If no
`scriptsProject` was supplied and the assets contain eligible sources, it selects `<project>/Game.csproj`.

1. Build the game's C++ add-ons in Distribution through `core::process`, on every export (owner, 2026-12-29:
   "if a game adds it, then yes, it will need to be built on export"; before, the editor copied the last build).
   An add-on is a module of the project that ships and declares a `binary`: `<project>/module.json`, and the
   loaded ones among `<search path>/*/module.json`. A plugin of the engine is never built.
   - the project file's `extensions.build` names a CMake preset: one build in the project's folder for all of them,
     `cmake --build --preset <preset> --config Distribution`.
   - No preset: `cmake --build <module>/build --config Distribution` for each whose `build/` folder CMake has
     configured (`CMakeCache.txt`).
   - Neither, but a `CMakeLists.txt` in the module's folder: `EXPORT_FAILED` before anything is written, naming the
     add-on and what to set up.
   - None of the three: a finished binary somebody else built. It ships as it is, and a line in the log says so.

   Without an add-on to build the step is skipped. `module.build` takes its cmake arguments from the same function
   (`engine::addon_build_arguments`). Ninja and Makefiles build a tree of one configuration and ignore `--config`: such
   a build succeeds without a Distribution binary, and the old one must not ship as the new one.
   - In `<module>/build` the `CMakeCache.txt` tells. With the generators Ninja Multi-Config and Visual Studio the build
     itself fails when it has no Distribution. The cache is not asked there: a `CMakeLists.txt` that sets
     `CMAKE_CONFIGURATION_TYPES` as a plain variable leaves CMake's own list in it. Xcode must list Distribution in
     `CMAKE_CONFIGURATION_TYPES`, and every other generator must have it as `CMAKE_BUILD_TYPE`, else the step fails
     before any cmake runs. The cache is read again after the build, which may have configured itself anew. The binary
     stays where it is, so one that is up to date is not linked again, and it has to be there afterwards.
   - An empty or missing `CMAKE_BUILD_TYPE` doesn't tell: the `CMakeLists.txt` may choose Distribution itself. That
     add-on's binary goes aside, as with a preset, so that only a new one passes.
   - A `CMAKE_CACHEFILE_DIR` that is not the folder the cache lies in fails the step before any cmake runs: the project
     was copied or moved, and the build's files name the other folder. The two are compared as folders, not as text.
   - The folder of a preset is not known. The step moves the last Distribution binary of every add-on to
     `<module>/bin/last_<file>`, which never ships. An add-on with sources that has no new one after the build fails the
     step. One without gets its own back, and a line in the log says so. All are back when the step fails or is
     cancelled, and a warning names one that could not be put back. A `last_<file>` that is already there is from an
     editor that died in this step. Every export first puts it back in its place, also one that builds nothing. For an
     add-on without sources it goes instead when a file lies in that place, as a person has put it there since.

   The editor builds Development in the same tree, so a game needs a generator with several configurations, and the
   messages say that. `module.build` holds `<project>/.conjure/addon_build.lock` (`engine::lock_addon_builds`) while its
   cmake runs, and the export of a game with add-ons from before it writes anything until step 4 has copied them, also
   when it builds none: a build in between would ship binaries that this export did not check, or half of one.
   Another one, also from a second editor, is refused meanwhile. The binaries of the other configurations lie in folders
   of their own (07), and the editor loads a copy of its own, so the step neither overwrites them nor finds them locked.
   `export_settings::buildNativeModule` false copies the last Distribution build, with a warning for each add-on with
   sources.
2. `assets::asset_cooker::cook` with roots = startup scene + `always_include` -> `<dir>/cooked/content.cpak`
   + `manifest.json` (`05_assets.md` 3.8). The assets that script fields name join them (05 3.8; amended 2026-12-23,
   #267). `always_include` is the project's `assets.always_include`, the asset paths that only code names, followed by
   `export_settings::alwaysInclude`; a path that names no asset is a warning, and so is a font file, which only its
   `.font.json` brings (`19_ui_system.md` 12.8; amended 2026-12-24, #242). The database is scanned before the lookups.
   The content of every module step 4 ships is a root too, as `modules://<name>/` (`05_assets.md` 3.8); a module that
   lists several content folders, or one that does not exist, is a warning (amended 2026-12-24, code sweep F034).
   With `publishManaged` set, step 2 records script paths, sizes and write times before the scan. It collects
   the script records after the scan. A script or UI contracts manifest in `always_include` gets a warning.
   Neither belongs in the pack.

   After the cook, `script_asset_use::warn_missing_scripts` looks at every script entry of the scenes and prefabs in
   the pack. For each entry of a missing class it warns with the class, the object and the file. The decision is the
   Inspector's (04_editor.md 3.2), made from the sources and `classes.json`. When a script cannot be read to its end
   there are no such warnings. A class that is loaded or listed in `classes.json` gets one only if `classes.json`
   names its file. If that file has changed since, the warning waits until step 3 has built the scripts of the assets
   and checked them. Without such a build it is not given.
3. With scripting enabled and `publishManaged` set, publish the bootstrap or copy the prebuilt SDK into
   `<dir>/managed`. Without either input, warn and skip publication. If a scripts project was selected, build
   it in Release against the staged or installed SDK. For the root `Game.csproj`, write it if missing and use
   the same `managed_build.targets` checks as the editor (03_scripting.md 3.10). Reject an unreadable or
   missing compiler list, a source outside the assets, or a file still present but unlisted after a rescan.
   An explicitly selected different project has its own source rules. Warn about omitted scripts and about
   changes since step 2, including a file deleted during the build. The pack and assembly may then disagree.
4. `modules::module_manager::export_layout(<dir>, build_config::DISTRIBUTION)` (`07_modules.md` 3.7), which ships
   the loaded modules. Before step 1, with nothing written, the pipeline compares the project's modules with them.
   `EXPORT_FAILED` names each module that failed to load, whose manifest was rejected
   (`module_manager::rejected_manifests()`), that did not come back from a reload, that is `FAULTED`, or that is not loaded
   and required, and a shipped one that requires an editor-only module. An unloaded one that is not required is a
   warning; one that is `SKIPPED` on this platform, editor-only, or only discovered outside the project's module
   folders is neither (amended 2026-12-23, code sweep F340).
   The exported `module.json` lists no content folder, since step 2 packed the files (amended 2026-12-24, code sweep
   F034).
5. Copy the Distribution `conjure_runtime` executable under the game's name (`game_file_stem(game_name())`, reported
   as `export_report::runtimeFile` and noted in `cooked/program.json`, so that the next export replaces it, after a
   change of the title too, and refuses a file there that is not the one it wrote), the `conjure_shared` library and
   `shaders/` (index.json + blobs) next to it; from an MSVC build also `nethost.dll`, which `conjure_shared` imports
   (the output of `conjure_scripting_nethost`, `engine/src/scripting/CMakeLists.txt`), and the Visual C++ runtime DLLs
   the Distribution build placed next to the runtime: every `vcruntime140*.dll` and `msvcp140*.dll` that is not of the
   debug runtime (with the 14.51 toolset `vcruntime140.dll`, `vcruntime140_1.dll`, `vcruntime140_threads.dll`,
   `msvcp140.dll`, `msvcp140_1.dll`, `msvcp140_2.dll`, `msvcp140_atomic_wait.dll` and `msvcp140_codecvt_ids.dll`; D14).
   With them goes `THIRD_PARTY_NOTICES.txt`, the licence notices the build wrote next to the runtime (D15). The step
   copies file by file: a copy that fails is `EXPORT_FAILED`. A distribution directory without `shaders/index.json`
   refuses the export before step 1, so nothing is written, unless the settings ask for no shaders (amended 2026-12-23,
   code sweep F028).
6. Write `<dir>/project.json` with `"cooked": true` and `cooked_root = "cooked"`. When step 3 published managed code,
   `scripting.assembly` names the game assembly in `<dir>/managed`: the file name the project's own value ends in,
   or, when the project names none, `<stem>.dll` of the scripts project once step 3 published it, and otherwise
   none; the report warns when step 3 did not publish the file the project names or the default one
   (amended 2026-12-15). `modules.search_paths` is `["modules"]`, where step 4 put every module, and
   `modules.required` loses the editor-only modules, with a warning for each (amended 2026-12-23, code sweep F340).

The exported folder runs standalone: its program, started without `--project`, runs the `project.json` beside it.
On Windows it does so without the Microsoft Visual C++ Redistributable when the distribution directory held the
runtime DLLs of step 5, and the report warns when it did not (D14). It carries the licence notices of the engine
binaries in it when the distribution directory held `THIRD_PARTY_NOTICES.txt`, as the bin folder of every build does,
and the report warns when it did not (D15). `tests/downloaded/test_export_roundtrip.cpp` (label `downloaded`, its case
tagged `[slow]`) stages `samples/feature_test` with its downloaded assets (no `Game.dll`, no sample plugin), exports it
through `export_pipeline`, checks that the startup scene, `sub_scene` (which a script field names and the sample's
`assets.always_include` lists) and the prefabs that only script fields name are in the cooked manifest, runs the
exported `conjure_runtime` headless as a process for 60 frames (exit 0), and loads the exported folder into the same
component counts as the development project. The CI `windows-msvc-dev` export smoke exports the same sample with
`conjure_editor_cli --export` (the editor's console twin, 04_editor.md D29) and boots the result with
`--headless --scripting` for 120 frames, so the exported `Game.dll` runs on the CLR; only the two exit codes gate the
step.

---

## 4. Public API

### 4.1 Header list (`engine/include/conjure/engine/`)

| Header | Main types |
|---|---|
| `application.h` | `application`, `application_state`, `simulation_mode` |
| `application_desc.h` | `application_desc`, `command_line_help()` |
| `command_line.h` | `parse_command_line()` (used by `application_desc::from_command_line`) |
| `engine_config.h` | `engine_config`, all `*_settings` structs, backend choice enums |
| `engine_context.h` | `engine_context` |
| `engine_phase.h` | `to_string(ecs::system_phase)`, `is_fixed_phase`, `FIXED_PHASES` span |
| `engine_time.h` | `engine_time` |
| `fixed_step_clock.h` | `fixed_step_clock`, `fixed_step_result` |
| `frame_memory.h` | `frame_memory`, `frame_memory_stats` |
| `frame_stats.h` | `frame_stats`, `frame_sample` |
| `engine_subsystem.h` | `engine_subsystem` |
| `layer.h` / `layer_stack.h` | `layer` / `layer_stack` |
| `game_layer.h` | `game_layer` |
| `imgui_layer.h` | `imgui_layer`, `imgui_layer_stats` (`CONJURE_BUILD_EDITOR`) |
| `debug_overlay_layer.h` | `debug_overlay_layer` (not Distribution) |
| `project.h` | `project`, `project_description`, `project_module_entry`, `project_file_name`, `game_file_stem` |
| `engine_error.h` / `exit_code.h` | `engine_error`, `make_error` / `exit_code` |
| `engine_version.h` | `ENGINE_VERSION_MAJOR/MINOR/PATCH`, `engine_version_string()` |
| `export.h` | `export_settings`, `export_startup_check`, `export_review`, `export_report`, `export_run`, `export_pipeline` (3.6; R21) |
| `project_scripts.h`, `script_source.h` | the C# files of a project, their build, and the classes they declare (`03_scripting.md` 3.10) |
| `main_camera.h` | `find_main_camera` prefers a camera marked `isMain`, then higher priority, then the first in world order. Extraction counts eligible cameras marked `isMain`, or all eligible cameras if none is marked. The game draws only the winner (`02_renderer.md`). |
| `game_screen.h`, `aspect_ratio.h` | `game_screen`, `game_picture`, `monitor_at` (the monitor under a window's centre), `monitor_ui_scale` / `aspect_ratio`, `framed_picture` (4.2) |
| `model_prefab.h` | `convert_model_to_prefab`: the objects of a model file as a prefab document (`13_scene.md` 3.13) |
| `ui_event_router.h` | `ui_event_router`, `ui_capture_flags`, `game_ui_surface`, `game_ui_surface_mode`, `make_game_ui_surface`, `ui_may_consume` (as built, U0: the game UI's seam, 3.1 step 3 and 4.2) |
| `diagnostics/check_registry.h` | `check_record`, `check_registry` (thread-safe `report`, `records`, `all_passed`, `failed_count`; the `Conjure.Diagnostics.Check` binding writes here; area H 2.5) |
| `log_category.h` | `CONJURE_DECLARE_LOG_CATEGORY(ENGINE)` |

Private (`engine/src/engine/`): `application.cpp`, `frame_loop.{h,cpp}`, `frame_pacer.{h,cpp}`,
`main_thread_queue.{h,cpp}`, `engine_services.{h,cpp}` (owns every module object), `fixed_step_clock.cpp`,
`engine_time.cpp`, `engine_config.cpp`, `command_line.cpp`, `project.cpp`, `layer.cpp`, `layer_stack.cpp`,
`game_layer.cpp`, `imgui_layer.cpp`, `debug_overlay_layer.cpp`, `frame_memory.cpp`, `frame_stats.cpp`,
`subsystems/{platform,rhi,assets,ecs,scene,audio,physics,renderer,scripting,modules}_subsystem.{h,cpp}`,
`README.md`.

### 4.2 `application` (`conjure/engine/application.h`)

```cpp
namespace conjure::engine {

    enum class application_state : uint8_t { CREATED, STARTING, RUNNING, STOPPING, STOPPED };
    enum class simulation_mode : uint8_t { RUNNING, PAUSED, STEP_ONCE };

    class application {
        private:
            // mDesc, mContext, mTime, mFixedClock, mLayers, mStats, mMainThreadQueue,
            // mSubsystems (startup order), mServices (owns every module object), mFrameLoop,
            // mOwnedClock / mClock, mState, mSimulationMode, mExitCode, mStartedSubsystemCount, mQuitRequested,
            // mPendingFixedSteps / mFixedStepsPending (a step_fixed request), mForcedStepCarry (its carried fraction),
            // mPendingTimeScale / mTimeScalePending (a time scale request), mUiRouter (not owned), mUiCapture,
            // mGameUiSurface.

        public:
            explicit application(application_desc desc);
            ~application();
            application(const application &) = delete;
            application &operator=(const application &) = delete;

        public:
            /// <summary>
            /// Starts every subsystem in the documented order. On the first failure the already-started
            /// subsystems are shut down in reverse and the error is returned; the object is then reusable.
            /// </summary>
            [[nodiscard]] core::result<void> initialise();

            /// <summary>
            /// Runs exactly one frame. Public so tests, the editor step button and the AI command server drive
            /// the same code as run(). Returns an error only for unrecoverable runtime failures.
            /// </summary>
            [[nodiscard]] core::result<void> step_frame();

            /// <summary>As step_frame(), but deltaSeconds replaces the clock / forced delta for this frame (tests, R13).</summary>
            [[nodiscard]] core::result<void> step_frame(double deltaSeconds);

            /// <summary>
            /// Editor play.step: the next frame ignores the clock, takes fixedSteps * fixedDeltaTime as its
            /// unscaled delta (never clamped) and leaves the mode PAUSED afterwards (R13). The step honours the
            /// time scale: the frame runs floor(fixedSteps * timeScale + carry) fixed steps, with no step cap, and
            /// carries the fraction of a step left over to the next forced frame (3.1 step 7). At a time scale of
            /// zero the frame advances nothing.
            /// </summary>
            void step_fixed(uint32_t fixedSteps) noexcept;

            /// <summary>
            /// Drops a step_fixed request the next frame has not consumed, and the carried fraction (editor
            /// play.stop: a forced step overrides PAUSED and would simulate the restored editing scene).
            /// </summary>
            void cancel_fixed_steps() noexcept;

            /// <summary>
            /// True from step_fixed() until the frame that runs it has taken the request (its step 1), or until
            /// cancel_fixed_steps(). The editor's play.step answers on it: under the time scale the frame may run
            /// no fixed step at all.
            /// </summary>
            [[nodiscard]] bool fixed_steps_pending() const noexcept;

            /// <summary>Frames until quit or maxFrames, then shutdown(). Returns the process exit code.</summary>
            [[nodiscard]] int run();

            void shutdown();
            void request_quit(exit_code code = exit_code::OK) noexcept;
            [[nodiscard]] bool is_quit_requested() const noexcept { return mQuitRequested; }

            /// <summary>Thread-safe. The task runs on the main thread before the next FRAME_BEGIN.</summary>
            void post_to_main_thread(std::move_only_function<void()> task);

            /// <summary>Executables add subsystems before initialise() only; a module's is refused (2.9).</summary>
            void add_subsystem(std::unique_ptr<engine_subsystem> subsystem);

            void set_time_scale(float timeScale) noexcept;    // engine_time and the configured scale at once

            /// <summary>As built (U0): the scale of the frames from the next one on, applied at 3.1 step 1;
            /// leaves the configured scale alone; INVALID_ARGUMENT for a negative or non-finite scale.</summary>
            [[nodiscard]] core::result<void> request_time_scale(float timeScale);

            /// <summary>Requests the configured scale again (the editor's Play and Stop).</summary>
            void restore_configured_time_scale() noexcept;

            void set_simulation_mode(simulation_mode mode) noexcept;
            [[nodiscard]] simulation_mode current_simulation_mode() const noexcept { return mSimulationMode; }

            // As built (U0): the game UI's seam and surface (below). Main thread only.
            void set_ui_event_router(ui_event_router *router) noexcept;          // nullptr removes it
            [[nodiscard]] ui_event_router *current_ui_event_router() const noexcept;
            [[nodiscard]] ui_capture_flags ui_capture() const noexcept;          // settled at 3.1 step 3
            void set_game_ui_surface(const game_ui_surface &surface) noexcept;
            [[nodiscard]] const game_ui_surface &current_game_ui_surface() const noexcept;    // WINDOW by default

            [[nodiscard]] engine_context &context() noexcept { return mContext; }
            [[nodiscard]] const engine_time &time() const noexcept { return mTime; }
            [[nodiscard]] const frame_stats &stats() const noexcept { return mStats; }
            [[nodiscard]] layer_stack &layers() noexcept { return mLayers; }
            [[nodiscard]] application_state state() const noexcept { return mState; }

        private:
            [[nodiscard]] core::result<void> start_subsystems();
            void stop_subsystems();
            void handle_render_failure(const core::error &error);
    };
}
```

`step_fixed`, `cancel_fixed_steps` and `fixed_steps_pending` follow the time-scale rule of 3.1 step 7 (amended
2026-12-11, code sweep F146).

The game UI's seam (as built, U0; 19_ui_system.md 4.2, 6.5, 14.8, D34). `set_ui_event_router` installs the router 3.1
step 3 offers every event the layers did not consume, before `input.apply`; it sits below every layer whatever the
push order, and the pump honours its answer only where `ui_may_consume` allows it (presses, repeats, text, scroll),
so a release, a level event (`mouse_move`, `gamepad_axis`, `cursor_enter`), a gamepad connection or a window event
always reaches the input state. The application does not own the router: its installer removes it (`nullptr`, which
also clears the flags) before destroying it, `current_ui_event_router()` lets the game UI runtime remove only its own,
and a router may remove itself inside `route_event`. `ui_capture()` reports the `ui_capture_flags` (POINTER,
KEYBOARD, GAMEPAD) the router settled at the end of step 3: NONE without a router, before the first frame and after
`shutdown()`. `set_game_ui_surface` / `current_game_ui_surface()` hold the GAME surface the game UI lays out against
and maps pointer events into, in one of three states:

- WINDOW, the default, which a runtime and a headless editor keep: the game's whole picture, the window's
  framebuffer or a headless runtime's off-screen target (2.3).
- PICTURE: the editor's Game panel sets it every frame it draws while a game runs, playing or paused
  (`04_editor.md` 3.14): the picture's rectangle in window coordinates, its target's size in pixels and the
  window-to-surface transform (`make_game_ui_surface`).
- HIDDEN (`game_ui_surface::hidden()`): the panel is hidden or closed, has no area, or no game runs. The surface is
  empty; by contract the game UI (U1's runtime) keeps its last layout and ignores pointer events.

`shutdown()` clears the router and the flags and restores WINDOW.

`current_game_screen()` is the screen of the game (`game_screen.h`): the picture's size in pixels, its top left corner
in logical window coordinates and its pixels per logical unit, with the window's UI scale and states. Scripts (the
frame block), camera picking, the game UI and debug text all take it from here, so a point means the same pixel to
each. The picture is the one a host set with `set_game_picture` (the editor's Game panel), else a headless runtime's
off-screen target, else the window's framebuffer; while the window is minimised it is 0 x 0 and
keeps its corner and scale, so the pointer does not seem to jump.

**Aspect ratio (#329).** `window.aspect_ratio` in the project file is `"fill"` (the default) or two whole numbers from 1
to 10000, `"16:9"`; anything else refuses the project with the key's name. `framed_picture(surface, ratio)`
(`aspect_ratio.h`) is the one place that computes the picture: the largest centred rectangle of that shape in whole
pixels, its shorter fit rounded to the nearest one, a spare pixel in the bar on the right or below, and the whole
surface when no more than one pixel would be left over, so a 1366 x 768 window shows 16:9 without a line at its edge.
A runtime frames its window or off-screen target in `current_game_screen()`: `framed` is set, `pixels`, `windowOrigin`
and `targetOrigin` are the picture's. In an editor the Game panel frames the picture before it hands it over
(`04_editor.md`); a headless editor, which has none, gives the edited project's ratio every frame
(`set_game_aspect_ratio`), and the null window is framed to it as a runtime's is.

- Drawing: every camera view is placed at the picture's rectangle (`render_view::viewport`; `02_renderer.md`), the
  first with `view_flags::CLEAR_TARGET`, which makes the bars opaque black. The game UI lays out from (0, 0) and its
  vertices and clips are moved to the picture's corner when they are extracted; a UI-only view clears the whole target.
- Input: a press or a scroll with the pointer over a bar stops in frame step 3, after the layers and before the
  UI's router and the input state, as one beside the window would. Moves and releases always pass, so nothing stays
  held and a drag may leave the picture. While the game holds the cursor (`DISABLED`, `CAPTURED`) every press
  passes, and a position reported in `DISABLED` mode is forgotten, so the first press after it passes too. The rule
  is held against the screen taken once per pump: a runtime's, or the picture of a host that gives the game the
  mouse over its bars (`game_picture::framed`, the Game panel while playing). A UI element takes the pointer only
  where its surface shows it, so a click let go over a bar does not count. A headless editor's picture is
  framed, but the rule does not run there: a press over its bars reaches the game, at a position outside the screen.
- With `"fill"` nothing changes: no view has a viewport or the flag, and no press or scroll is dropped.

`runtime/src/main.cpp` is: `parse_command_line` (on error return `BAD_ARGUMENTS`; on `help` print
`command_line_help()`), without `--project` take the `project.json` next to the executable,
`application_desc::from_options(options, engine_config::defaults())`, set `runtimeLoadingGate`, construct
`application`, `add_subsystem(bindings::scripting_bindings_subsystem)`, `layers().push_layer(game_layer)`,
`initialise()` (on error return `INIT_FAILURE`), `return app.run()`; `runtime/README.md` has its messages and its log
file. `conjure_editor` does the same with `config.editor = true`, pushes `imgui_layer` (not when headless), a layer that
ticks the editor's work, and, after `initialise()`, `editor_layer`, and consumes `unrecognisedArguments` for `--exec` /
`--export`.

`game_layer final : public layer` overrides `on_attach` (no-op; scene load is startup step 20) and `on_event`
(window close -> `request_quit`).

---

## 5. Threading and ownership

| Thread | Owner | Responsibilities | Talks to others via |
|---|---|---|---|
| Main | `application` | event pump, phase orchestration, all structural world changes, scripting host calls, `MAIN_THREAD`/`EXCLUSIVE` systems, ImGui, layer callbacks, `executeCommandList` + present, swapchain resize, device resource creation | direct calls; executes jobs while waiting, except LOW jobs it does not wait for (D2; amended 2026-12-11, code sweep F134) |
| Job workers (`workerCount`) | `core::jobs::job_system` | `PARALLEL` systems over chunks, Jolt step jobs (adapter implements `JPH::JobSystem`: `GetMaxConcurrency`, `CreateJob(s)`, `QueueJob(s)`, `FreeJob`, barriers via `JPH::JobSystemWithBarrier`), parallel NVRHI command-list recording, async asset IO/decode | `job_system` counters only |
| Audio refill (`audio-refill`) | One `core::jobs::dedicated_thread` per live `audio_engine` | Keeps playing streams supplied during game loop stalls. Priming and seeks stay on jobs. Null output uses no refill thread (`12_audio.md` A18). | Exclusive decoder ownership transferred with atomics, one ring per stream |
| Audio callback | miniaudio inside the `audio` backend | mixing | lock-free command queue and stream rings owned by `audio` |
| Export startup check | One `core::jobs::dedicated_thread` for the check of 3.6, while an export runs it | Starts the copied game, reads its report, and waits for its end, so the host keeps drawing | flags the export polls; the result once it has ended |
| (no thread) File watcher | `assets` | the polling stat pass runs as a LOW job, so a frame's wait on the main thread never runs it (D2; amended 2026-12-11, code sweep F134); `hot_reload_controller::update` polls its result on main (R38) | job completion |
| (no thread) AI command server | `editor` | non-blocking sockets polled on main in `protocol_server::poll`; only `--ai-stdio` owns a `core::jobs::dedicated_thread` reader (R38) | mutex-guarded line queue |

Rules enforced or documented by the engine:
- No `std::thread` / `std::jthread` outside `core::jobs` (CONVENTIONS 3, `10_core.md` C4; `tools/check_style.py`
  rule `thread-outside-jobs`).
- System thread modes: `PARALLEL` (chunk-parallel, access sets declared), `MAIN_THREAD` (main thread, may overlap
  with non-conflicting `PARALLEL` systems), `EXCLUSIVE` (alone; may mutate the world directly). Scripting systems
  are `EXCLUSIVE`; this makes direct `world` mutation and the `Span<T>` escape hatch safe for C#.
- `engine_time` and `frame_stats` are written only between phases on the main thread.
- Frame memory: any scheduler job may allocate; reset only on the main thread at FRAME_BEGIN; non-scheduler jobs
  never allocate from it (Debug epoch assert).
- GPU resource creation happens on the main thread only (asset finalisation posts to main; the renderer's upload
  queue is drained at the start of `render_frame`). Command lists are recorded on workers, executed on main.
- The `render_scene` write buffer is written only during EXTRACT; after `end_extract()` it is read-only.
- Ownership: `application` owns `engine_services` (every module object as `std::unique_ptr`), the subsystem
  adapters, the layer stack, the frame loop and the clock (when not injected). `engine_context` holds raw
  non-owning pointers only.

---

## 6. Failure handling

| Situation | Behaviour |
|---|---|
| Configuration invalid | `initialise()` returns `INVALID_CONFIG` naming the field; nothing created |
| Subsystem startup failure | reverse unwind; `initialise()` returns the error; state back to `CREATED` |
| `initialise()` twice | `ALREADY_INITIALISED` |
| `step_frame()` before `initialise()` / after `shutdown()` | `CONJURE_ASSERT` in Debug; returns `NOT_INITIALISED` |
| Window close | `request_quit(OK)`; the current frame completes |
| Window minimised | simulate normally; skip submit (step 11); pacer takes over |
| Swapchain resize failure | `WARN`; the same size is retried once, in the next frame after its pump (3.1 step 3); a second failure of the same size -> `ERROR` and `request_quit(RUNTIME_FAILURE)`. A newer framebuffer size replaces the queued retry and gets a retry of its own, so each size of a drag may fail once; a resize event of the retry's own size is that retry and counts. Every refusal counts, a resize refused with `OUT_OF_DATE` included, and so does the failure of a resize queued to answer the swapchain's `OUT_OF_DATE` (next row) (amended 2026-12-11, code sweep A13-1) |
| The swapchain answers `OUT_OF_DATE` (`render_stats::swapchainOutOfDate`, `02_renderer.md` 6) | the renderer skipped or presented the frame as `02_renderer.md` 6 says; the frame loop queues a resize to the window's framebuffer size for the next frame (3.1 step 11), skipped at 0 x 0, without a window and while a resize is already queued; its failure counts toward the quit above (amended 2026-12-11, code sweep L-port-1) |
| `render_frame` reports device lost | log `ERROR`, `renderer.on_device_lost()`, `request_quit(DEVICE_LOST)`; no recreate attempt in v1 |
| `render_frame` other error | log once per distinct message, continue; three consecutive failures -> `request_quit(RUNTIME_FAILURE)` |
| Spiral of death | leftover dropped, `droppedFixedTime` set, counter incremented, `WARN` at most once per second |
| Frame arena overflow | heap fallback, `overflowCount++`, `WARN` once per second with high-water mark; never fatal |
| Script exception in a frame | caught on the managed side, surfaced as `scripting::script_error` ECS event; loop continues |
| Missing .NET runtime | `SCRIPT_RUNTIME_NOT_FOUND` when `scripting.required` (runtime), else `WARN` and disabled. The editor warns and keeps a runtime that runs nothing (the null host, or the disabled one when .NET is there but does not start), so the script components of a scene it saves stay whole. A headless `conjure_runtime` reaches the check only with `--scripting` (D12) |
| Required module missing | fatal (`MODULE_LOAD_FAILED`); optional module: `WARN` and continue |
| Audio device failure | fall back to `null`, `WARN`, until a device opens (`12_audio.md` 3.8) |
| Startup scene missing | fatal in runtime, `WARN` + empty world in editor |
| `post_to_main_thread` during drain | task deferred to the next frame (no re-entrancy) |
| Main-thread task still queued at shutdown or in a failed start | destroyed without running, from both queues, while the modules are still loaded (3.5; amended 2026-12-22, code sweep F582) |
| Main-thread task of a module whose library closes in a running session (unload, full reload, a load that fails after its entry ran) | destroyed without running, from both queues, before the library closes; every other task stays queued in its order. Not recognised and left queued: engine code holding a callback of the module, and on Linux a callable type the engine defines too (2.9; amended 2026-12-23, #354) |

---

## 7. Headless and null behaviour

- `null` platform (`platform::null_backend`, `11_platform.md` 3.5/7): window of `window_settings` size (1280x720 under `headless_defaults()`, R33),
  `pump_events()` returns an empty span unless a test queued events (`push_event`, `simulate_resize/focus/minimise/close/drop_files`),
  `is_minimised() == false`, `should_close()` false until `request_close()` / `simulate_close()` (the engine's `request_quit` does not touch the window) (R60);
  `input` reports nothing but accepts `platform::input::inject(event)`; clipboard and cursor mode round-trip in memory.
- `rendering.enabled == false` (headless default): no `rhi` device, no `renderer`, EXTRACT has no systems, steps
  10-11 skipped, `context.renderer == nullptr` and `context.device == nullptr`.
- Tests needing extraction set `rendering.enabled = true, backend = NULL_DEVICE`: the renderer builds its render
  graph on the `null` device; `render_frame` records into null command lists and returns success, so extraction
  cost is measurable headless.
- `null` audio keeps logical source/listener state so `is_playing`, volume and 3D parameters are assertable.
- Physics and scripting are fully functional headless. Physics is on by default; scripting is off by default
  (`headless_defaults()`, `--headless`), so a headless boot needs no .NET runtime: tests set `scripting.enabled`
  and the command line passes `--scripting` (D12). Scripting tests are skipped (not failed) on
  `SCRIPT_RUNTIME_NOT_FOUND`; the official CI matrix installs .NET 8 and fails if the skip occurs there.
- Determinism: `forcedFrameDeltaSeconds > 0` or an injected `core::manual_clock` makes the whole `engine_time`
  sequence identical across runs; `workerCount` does not affect results because systems are data-parallel over
  disjoint chunks and structural changes are applied in command-buffer order.
- Servers: `--headless --scripting --audio off --fixed-frame-delta 0` (real clock, the game's scripts running;
  without `--scripting` the server simulates but executes no C#, D12); the pacer ticks at `1 / fixedDeltaSeconds`
  by default or `--target-hz`. `--frames 0` runs until `request_quit`.
- The editor's `--headless --exec commands.json` runs the same `application`; the command server layer calls
  `step_frame()` between commands.

---

## 8. Integration points

**Needs from `core` (wave 1):** `clock` interface (`now_seconds()`, `sleep_until()`), `steady_clock`,
`manual_clock::advance()`; `jobs::job_system` with `start(const job_system_desc &)` (`workerCount`, 0 = inline),
`stop()`, `wait(const job_handle &)` executing jobs on the caller, `wait_idle()`, `parallel_for`, `thread_index()`,
`worker_count()`; `memory::frame_allocator` with
per-thread blocks and `overflow_count()`; `vfs` mounts; `json::document` preserving unknown objects;
`result<T>`/`error` with category + code + message; `log_level`; reflection registry for component bootstrap.

**Needs from `ecs` (wave 2, area A):** `ecs::system_phase` exactly as in 2.4 (R1); `scheduler::add_system(system_desc)`
with phase, `system_flags` (`MAIN_THREAD`, `EXCLUSIVE`; neither bit = PARALLEL; `RUNS_WHILE_PAUSED`), read/write
component masks and `after`/`before` labels; `scheduler::finalise() -> result<void>`; `scheduler(world &,
job_system *)` with `run_phase(system_phase, const frame_info &)` and `run_phase_filtered(system_phase, const
frame_info &, system_flags)` (R2); command-buffer flush at the end of every stage; `ecs::frame_info` in
`system_phase.h`; `world` constructible without renderer/physics; `ecs::world_hash` for tests (R32).

**Needs from `platform` / `rhi`:** `window::pump_events() -> std::span<const event>`, `should_close`,
`framebuffer_size`, `is_minimised`, `is_focused`; `input::apply(event)`, `input::end_frame()`,
`input::inject(event)`, `input::snapshot()`; `null` backend. `rhi::device::create(device_desc) ->
result<unique_ptr<device>>` (`window` of kind `NONE` for `null`/headless), `rhi::swapchain::create` / `resize`,
`device::wait_idle()`, `run_garbage_collection()`, `is_lost()` (names per `02_renderer.md` 4.1; R30). As implemented
(wave 2 integration, `09_cross_area_resolutions.md` 3): `device_desc::window` and `swapchain::create` take an
`rhi::native_window`, which the `rhi_subsystem` fills by copying `window.native_handle()` field for field (kind
`WINDOWS` / `COCOA` / `X11` / `WAYLAND`; the rhi never includes platform) and `swapchain_desc` takes
`window.framebuffer_size()`; on macOS the Vulkan backend still needs a `CAMetalLayer` (COCOA is `INVALID_DESC` on
Vulkan until the handle or `platform::window::create_vulkan_surface` provides one). After `window::set_cursor_mode()`
step 3 calls `input::skip_next_mouse_delta()` so the first cursor report after the mode change is not a jump; the
`window_settings -> window_desc` mapping is the one `tests/platform/test_backend_selection.cpp` shows (headless ->
`NULL_BACKEND`, 1280x720, R33).

**Needs from `scene` (wave 3):** `local_transform`, `world_transform`, `render_world_transform`,
`interpolated_transform`, parent/children; `scene::register_systems(scheduler, scene_manager &)` registering
`scene.apply_pending_loads` (FRAME_BEGIN), `scene.apply_hierarchy_changes` (TRANSFORM, EXCLUSIVE, before
propagation; R46), `scene.propagate_transforms` (TRANSFORM; the single owner of transform propagation, R3) and
`scene.destroy_pending` (FRAME_END) - the four systems of `13_scene.md` 4.7; `scene_manager(world &, asset_manager &)` with
synchronous `load` for startup, deferred `request_load/unload`, the `on_before_unload` event with
`unload_leaves_nothing_alive` (R29) and the post-load asset_ref bind pass (R25).

**Needs from `renderer` (wave 3, area B):** `renderer::create(renderer_desc)`, the renderer-owned
`render_scene_pair` with `begin_extract() -> render_scene &` / `end_extract()`, `render_frame() -> result<void>`
(job-parallel preparation, one command list, present), `resize_swapchain`, `on_device_lost`,
`set_imgui_draw_data`, `register_asset_types`, `upload_*` / `release_*` / `find_*`, tolerance of the `null`
device (R8). The renderer does not depend on `ecs`: `renderer_subsystem` registers the renderer components, owns
`engine.render_bounds` (SYNC, `MAIN_THREAD | RUNS_WHILE_PAUSED`; added with or without a renderer: it keeps
`local_bounds` equal to the loaded mesh asset's bounds, `13_scene.md` 8; it remembers the entities whose bounds it
wrote, and sweeps that set of dead or bare entries before it queues the frame's adds, since an add lands only at the end
of the system's stage and a sweep after the queue would forget an entity whose bounds it had just queued, which then kept them after
its mesh renderer went: amended 2026-12-23, foundation sweep A14-4) and, only when a renderer exists,
`engine.render_sync` (SYNC, `MAIN_THREAD | RUNS_WHILE_PAUSED`) and `engine.render_extract` (EXTRACT,
`MAIN_THREAD | RUNS_WHILE_PAUSED`), and drives GPU uploads from asset events (R7/R10).

**Needs from `physics` (wave 3, `14_physics.md`):** `physics_settings::from_json` + `validate()` (R53),
`physics_world(settings, jobs &)` with a `JPH::JobSystem` adapter over `core::jobs`, `attach(world)`;
`physics::register_components`; `physics::register_asset_types` (R44); `physics::register_systems(scheduler, physics_world &)` registering
`physics.push_transforms` (PHYSICS_STEP, before step), `physics.step` (PHYSICS_STEP, `MAIN_THREAD`),
`physics.pull_transforms` and `physics.contact_events` (FIXED_END; the latter fills
`physics_world::contact_events()`, read by `scripting.collision_dispatch` in the next step's FIXED_UPDATE, R6).
The step reads `frame_info.fixedDeltaTime`.

Amended 2026-12-29 (#461). At dispatch the scripting subsystem also reads `physics_world::trigger_stays()`
if a loaded class overrides `OnTriggerStay`. Scripts then see the previous step's overlaps
before their fixed update, without another system.

**Needs from `audio` (wave 2, no `ecs` dependency):** `audio_engine(settings)` with logical source/listener
state on the `null` backend and `audio::register_asset_types`; the engine's `audio_subsystem` registers the audio
component types and owns `engine.audio_sync` (SYNC, `RUNS_WHILE_PAUSED`) and `engine.audio_finish_one_shots`
(FRAME_END) (R7). **Needs from `scripting` (wave 3, area C):** `script_runtime::initialise(config) -> result`,
`load_game_assembly(path) -> result`, `set_mode`, `destroy_all`, `destroy_entities`, `hot_reload_controller`,
`register_script_systems(scheduler, script_runtime &)` registering the `EXCLUSIVE` systems `scripting.frame_begin`,
`scripting.collision_dispatch` + `scripting.fixed_update` (FIXED_UPDATE), `scripting.update`,
`scripting.late_update`, `scripting.frame_end` (R27); `script_error::RUNTIME_NOT_FOUND` (mapped to
`SCRIPT_RUNTIME_NOT_FOUND`) when hostfxr is absent.

**Needs from `modules` (wave 2, area G):** `module_manager` with `module_consumer`s and a `service_table` (R19);
entry points receive `modules::module_context &` and reach `engine_context` / `application` as services
(`add_subsystem` refuses a module and fails its load, 2.9); manifest-only static modules for the built-in libraries, which
register nothing through the module system (R18); `export_layout` for 3.6.

**Needs from `bindings` (wave 4):** `bindings::scripting_bindings_subsystem : engine_subsystem` whose `startup`
installs native tables into `context.scripting` (step 16, before the game assembly loads in step 17).

**Offers to others:** `engine_context` (the only way modules reach services), `system_phase` helpers,
`engine_time`, `frame_stats` (editor profiler), `post_to_main_thread`, `simulation_mode` + `step_frame` (editor
play/pause/step), `layer` (editor UI, ImGui), `engine_subsystem` (plugins), `project` + `cookedRoot` (export,
area E), `headless_defaults()` + `maxFrames` + `forcedFrameDeltaSeconds` (every module's tests),
`application_desc::unrecognisedArguments` (editor flags `--exec`, `--export`).

**Build:** `conjure_add_module(engine SOURCES ... PUBLIC_DEPS conjure_core conjure_ecs conjure_platform
conjure_assets conjure_scene PRIVATE_DEPS conjure_rhi conjure_modules
$<$<BOOL:${CONJURE_WITH_RENDERER}>:conjure_renderer> $<$<BOOL:${CONJURE_WITH_PHYSICS}>:conjure_physics>
$<$<BOOL:${CONJURE_WITH_AUDIO}>:conjure_audio> $<$<BOOL:${CONJURE_WITH_SCRIPTING}>:conjure_scripting>)`.
`imgui_layer.cpp` is listed only when `CONJURE_BUILD_EDITOR` is on and the ImGui target exists (amended
2026-12-17: this said `CONJURE_WITH_RENDERER` and not `CONJURE_DISTRIBUTION`, which the build has not used since
wave 4; the table row above was corrected with it).

Performance budget at 10,000 entities (8 threads, mid-range desktop): phase waits 10 x ~10 us; transform pass
~0.3 ms (both matrices); physics pull/push ~0.15 ms; extraction ~0.4 ms; parallel command-list recording ~1 ms
wall; leaves >12 ms of the 16.6 ms frame for Jolt and scripts. `bench_engine_frame` guards this.

---

## 9. Implementation plan

1. `engine_error.h`, `exit_code.h`, `engine_version.h`, `log_category.h`; `engine_time`, `fixed_step_clock` with
   tests. Depends on `core` only.
2. `engine_config` (`defaults`, `headless_defaults`, `validate`) and `command_line` parsing; tests.
3. `project` load/save with `extensions` preservation and `apply_to`; tests against fixture JSON in
   `tests/engine/fixtures/`.
4. `application_desc::from_command_line` (merge + validate); precedence tests.
5. `frame_memory` facade and `frame_stats` ring; tests (the overlap test uses eight `core::jobs` workers).
6. `layer`, `layer_stack` (deferred push/pop); tests without an application.
7. `main_thread_queue` (mutex-guarded vector swap, drained once per frame); tests.
8. `engine_subsystem`; `application` skeleton with `initialise`/`shutdown` unwind over probe subsystems only (no
   module objects yet); `test_startup_order`.
9. `frame_loop` with the exact sequence of 3.1 against probe systems on a bare `ecs::world`/`scheduler`;
   `test_phase_order`, `test_engine_time`, pause-mode cases.
10. `frame_pacer`; tests with `core::manual_clock`.
11. Built-in subsystem adapters in startup order: platform, rhi, assets, ecs, scene, audio, physics, renderer,
    scripting, modules. Each adapter constructs its module object into `engine_services`, publishes the context
    pointer and forwards `register_systems` to the module's function. `test_application_headless` grows with each.
12. `game_layer`, `imgui_layer`, `debug_overlay_layer`.
13. Integration tests (`tests/integration/`) and `bench_engine_frame`.
14. `engine/src/engine/README.md`: purpose, types, threading model, how to test.

---

## 10. Tests (`tests/engine/`, target `conjure_engine_tests`)

| File | Cases |
|---|---|
| `test_fixed_step_clock.cpp` | `zero_delta_gives_zero_steps`, `exact_delta_gives_one_step_alpha_zero`, `two_half_deltas_give_one_step_on_second`, `two_and_half_steps_gives_two_steps_alpha_half`, `alpha_stays_in_unit_interval`, `step_cap_drops_remainder_and_flags`, `flag_clears_next_advance`, `set_fixed_delta_keeps_accumulator`, `reset_zeroes_accumulator`, `random_deltas_conserve_time` |
| `test_engine_time.cpp` | `first_frame_delta_equals_fixed_delta`, `frame_delta_clamped_to_max`, `scaled_and_unscaled_accumulate_under_half_time_scale`, `time_scale_zero_runs_update_without_fixed_steps`, `fixed_time_advances_per_step`, `frame_index_monotonic`, `forced_delta_sequences_identical_across_two_apps`, `in_fixed_step_true_only_inside_fixed_phases` |
| `test_engine_config.cpp` | `defaults_validate`, `headless_defaults_validate`, one case per `validate()` rule naming the field, `debug_forces_gpu_validation`, `worker_count_auto_resolution_clamped` |
| `test_command_line.cpp` | one case per flag, `precedence_cli_over_project_over_defaults`, `unknown_flags_returned_unrecognised`, `bad_numeric_returns_bad_arguments`, `headless_applies_before_others`, `help_sets_flag` |
| `test_project.cpp` | `load_valid`, `missing_file_not_found`, `malformed_reports_line_column`, `unknown_key_preserved_in_extensions_after_save`, `schema_too_new_rejected`, `missing_name_invalid`, `relative_paths_resolve_against_root`, `fixed_hz_round_trips`, `apply_to_then_cli_wins`, `cooked_flag_mounts` |
| `test_frame_memory.cpp` | `alignment_honoured_1_to_256`, `eight_jobs_allocate_without_overlap`, `reset_reclaims_everything`, `overflow_falls_back_and_counts`, `epoch_increments_per_reset`, `stats_high_water_correct` |
| `test_frame_stats.cpp` | `ring_wraps_at_240`, `latest_is_last_committed`, `average_over_n` |
| `test_layer_stack.cpp` | `push_order_and_overlay_ordering`, `dispatch_top_down_stops_at_consumer`, `overlays_receive_events_first`, `update_bottom_up`, `pop_during_dispatch_deferred_once`, `destruction_reverse_order`, `attach_failure_returns_error` |
| `test_main_thread_queue.cpp` | `tasks_from_workers_run_on_main_in_post_order`, `post_during_drain_deferred` |
| `test_startup_order.cpp` | `probe_subsystems_record_documented_order`, `third_probe_failure_unwinds_two_in_reverse`, `post_startup_after_all_startups`, `register_systems_after_post_startup`, `add_subsystem_after_initialise_asserts`, `shutdown_idempotent`, `destructor_shuts_down`, `double_initialise_returns_error` |
| `test_phase_order.cpp` | `probe_systems_record_exact_sequence_with_two_fixed_steps_at_1_over_30`, `entity_created_in_phase_visible_next_phase_not_same`, `paused_skips_update_but_runs_flagged`, `step_once_runs_one_frame_then_pauses`, `transform_and_extract_run_while_paused` |
| `test_frame_pacer.cpp` | `sleeps_to_target_with_manual_clock`, `never_negative`, `skips_when_behind`, `inactive_with_forced_delta`, `inactive_after_vsync_present`, `headless_defaults_to_fixed_rate`, `unfocused_drops_to_30hz` |
| `test_application_headless.cpp` | `initialise_and_shutdown_leak_free`, `run_with_max_frames_10_returns_ok`, `step_frame_ten_times_equals_run_ten`, `request_quit_from_layer_returns_code`, `step_before_initialise_errors`, `context_pointers_null_for_disabled_modules`, `context_pointers_stable_across_frames`, `render_enabled_null_device_runs_extract` |
| `test_render_transform.cpp` (scene + engine) | `interpolated_entity_between_previous_and_current_at_half`, `child_inherits_interpolated_parent`, `interpolate_physics_off_renders_the_entity_where_it_is`, `root_without_pose_equals_world` |
| `tests/integration/test_engine_physics_interpolation.cpp` | falling body, 300 frames at forced 1/30; rendered height monotonic and within one fixed step of simulation |
| `tests/integration/test_engine_project_boot.cpp` | the in-repo project `tests/assets/projects/minimal` boots headless, loads its startup scene, runs 60 frames, quits clean, no leaks; once through the `headless_engine` fixture and once as an application built from `--project <dir> --headless --frames 60`, whose `run()` returns `exit_code::OK`. It boots `minimal` because `samples/feature_test` needs the downloaded assets and this case runs in the default suite without network. The downloaded tests cover `feature_test`'s own boot: `tests/downloaded/test_feature_test_scene.cpp` runs it for 600 frames, and `tests/downloaded/test_export_roundtrip.cpp` boots the exported copy in `conjure_runtime` for 60 frames |
| `tests/integration/test_engine_render_failure.cpp` | instrumented null renderer: three consecutive failures quit with `RUNTIME_FAILURE`; device lost quits with `DEVICE_LOST` |
| `tests/benchmarks/bench_engine_frame.cpp` | empty-system frame overhead; 10,000 entities with transform + trivial `PARALLEL` system; 10,000 transform + rigid body headless; microseconds per frame and per phase; reference CI runner fails if mean frame > 12 ms; not in the default ctest run |

---

## 11. Out of scope / future

- Dedicated render thread: deferred until `bench_engine_frame` plus a renderer submit benchmark show the main
  thread submit path above 4 ms at the target scene. The seam in D1 (immutable `render_scene`, single
  `render_frame`, renderer-owned ping-pong) is binding so the change stays local to `frame_loop.cpp` plus ImGui
  draw-data staging.
- Device-lost recovery (device recreation and GPU resource reload). v1 quits with `DEVICE_LOST`.
- Runtime resizing of the worker pool.
- Lockstep-deterministic servers that must never drop fixed time (set `maxFixedStepsPerFrame` very high and accept
  slowdown; a documented project file choice, no engine change).
- Multiple windows / swapchains; hot reload of the project file while running.
- Interpolation of non-physics transforms (networking) can reuse `interpolated_transform` unchanged; writing it is
  the networking module's job.
