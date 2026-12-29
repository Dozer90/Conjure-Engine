[Engine](../../../engine.md) → [Engine](../../engine.md) → [Engine: the application and the frame](index.md)

# Running the engine
<!-- doc-template:guide -->

|---|---|
| Name | Running the engine |
| Module | Engine |
| `#include` | `conjure/engine/application.h`, `conjure/engine/application_desc.h`, `conjure/engine/command_line.h`, `conjure/engine/engine_config.h`, `conjure/engine/engine_context.h`, `conjure/engine/engine_error.h`, `conjure/engine/engine_version.h`, `conjure/engine/exit_code.h`, `conjure/engine/model_prefab.h`, `conjure/engine/project.h` |
| Overview | [Engine](../../engine.md) |

<!-- doc-content:purpose:start -->
How an `application` comes to life: the configuration in `conjure/engine/engine_config.h`, the command line in
`conjure/engine/command_line.h`, the project file in `conjure/engine/project.h`, the merged descriptor in
`conjure/engine/application_desc.h`, the application itself in `conjure/engine/application.h`, the service table
in `conjure/engine/engine_context.h`, and the outcomes in `conjure/engine/exit_code.h`,
`conjure/engine/engine_error.h`, and `conjure/engine/engine_version.h`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/exit_code.h"

using namespace conjure;

int run_game(std::span<const std::string_view> arguments) {
    core::result<engine::application_desc> parsed =
      engine::application_desc::from_command_line(arguments, engine::engine_config::defaults());
    if (!parsed.has_value()) {
        return static_cast<int>(engine::exit_code::BAD_ARGUMENTS);
    }
    if (parsed->showHelp) {
        std::puts(engine::command_line_help().data());
        return 0;
    }
    engine::application app(std::move(parsed).value());
    if (!app.initialise().has_value()) {
        return static_cast<int>(engine::exit_code::INIT_FAILURE);   // the error was logged with its step
    }
    return app.run();                                              // frames until quit or --frames
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| The desktop defaults (window, real backends) | `engine_config::defaults()` |
| Run without a window, device or audio (tests, servers) | `engine_config::headless_defaults()` |
| Run the game's C# scripts in a headless run | `--headless --scripting`, or `config.scripting.enabled = true` |
| Parse `--project`, `--headless`, `--frames`, `--jobs`... and merge everything | `application_desc::from_command_line(arguments, baseConfig)` |
| Load and query a project file | `project::load(path)`, `description()`, `assets_directory()`, `module_manifests()` |
| Start, step, run, stop | `application::initialise()`, `step_frame()`, `run()`, `shutdown()` |
| Reach the world, the scenes, the assets, the renderer | `application::context()` (an `engine_context`) |
| Stop from inside a frame | `application::request_quit(exit_code)` |
| Pause, resume, step the simulation | `set_simulation_mode(PAUSED / RUNNING / STEP_ONCE)`, `step_fixed(n)` |
| Run jobs inline for a deterministic run | `config.jobs.workerCount = 0` (`AUTO_WORKER_COUNT` picks the machine's count) |
| Render a headless run into a picture and read it | `rendering.offscreenWidth` / `offscreenHeight`, then `application::read_back_offscreen()` ([Rendering without a window](#rendering-without-a-window)) |
| Start and stop the game's UI around a game (the editor's Play and Stop) | `application::start_game_ui(settings)`, `stop_game_ui()` ([The game UI subsystem](#the-game-ui-subsystem)) |
| Reach the game's UI runtime | `context().ui` (a `ui::ui_runtime`; null without the UI subsystem) |
| Turn a loaded model into a prefab | `convert_model_to_prefab(registry, model, name, options)` ([Models as prefabs](#models-as-prefabs)) |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Configuration

`engine_config` is a plain struct of plain structs; every field has a default and `validate()` checks the
combination once (`INVALID_CONFIG` names the field). The merge order is fixed: defaults, then
`headless_defaults()` when `--headless` is given, then the project file, then the command line, then `validate()`.

| Section | Fields you set most |
|---|---|
| `window` | `title`, `width`, `height`, `fullscreen`, `resizable`, `vsync`, `aspectRatio` (the project file: `aspect_ratio`) |
| `time` | `fixedDeltaSeconds` (1/60), `maxFrameDeltaSeconds`, `maxFixedStepsPerFrame`, `timeScale`, `forcedFrameDeltaSeconds` (> 0 replaces the clock; at most `maxFrameDeltaSeconds`), `interpolatePhysics` |
| `pacing` | `targetHz` (0 = unpaced), `sleepWhenUnfocused`, `paceForcedDelta` (set in code only: a run with a forced frame delta, otherwise unpaced, is paced to `targetHz` or else to the delta's own rate, at which game time is at most real time; a frame that comes late is not made up) |
| `rendering` | `enabled`, `backend` (`AUTO`, `D3D12`, `VULKAN`, `NULL_DEVICE`), `gpuValidation`, `shaderDirectory`, `preferSoftwareAdapter` (`--software-adapter` or code; no project file key), `offscreenWidth` / `offscreenHeight` (headless runtime only, set in code; 0 x 0 = no target), `offscreenDebugView` (`NONE` or `AMBIENT_OCCLUSION`; needs an off-screen size) |
| `physics` | `enabled`, `gravity`, `maxBodies`; the rest of the physics settings come from the project's `"physics"` section |
| `audio` | `enabled`, `backend` (`AUTO`, `MINIAUDIO`, `NULL_DEVICE`), `sampleRate`, `deviceName` (the project file key `device`), `masterGain`, `dopplerFactor`, `speedOfSound`, `groups` |
| `assets` | `hotReload` enables automatic reimport in development projects. A windowed editor running project scripts still [watches script sources](../../assets/guides/database-and-import.md#hot-reload) with this off. |
| `runsProjectCode` | `false` is the editor's Safe Mode: only the built-in modules start, no script assembly loads, and .NET does not start. Code sets it, for an editor only; no project file key and no flag does |
| `scripting` | `enabled`, `required`, `gameAssembly`, `managedDirectory`, `hotReload`, `exportMode`, `exportDebugSymbols`, `useNullHost` |
| `modules` | `searchPaths`, `enginePlugins`, `required` |
| `jobs` | `workerCount`: `AUTO_WORKER_COUNT` (default) resolves to `hardware_concurrency - 1` clamped to `[1, 16]`; `0` runs every job on the calling thread |
| `memory` | `frameArenaBytes`, `frameThreadBlockBytes` |

The section types are named after their member (`window_settings`, `time_settings` and so on) with two
exceptions: `physics` is a `physics_config` and `audio` an `audio_config`. Those two feed a module's own settings
struct (`physics::physics_settings`, `audio::audio_settings`), and the different name keeps the engine section and
the module struct apart in a file that uses both namespaces.

`headless_defaults()` sets a 1280 x 720 null window, rendering off on the null device, the null audio backend,
scripting off, asset hot reload off, a forced 1/60 frame delta and two workers; `--headless` applies the same
fields over the base configuration, and a project cannot switch the devices, scripting or hot reload back on
under it (a project whose `max_frame_delta_seconds` is below 1/60 lowers the forced delta to that clamp). Tests
opt subsystems back in field by field, and the command line opts scripting back in with `--scripting`.

The forced delta leaves a headless run unpaced: its frames come back to back, which a test or a batch run wants.
`pacing.paceForcedDelta` paces it anyway, to `pacing.targetHz` when that is set, else to the rate of the forced delta
(the nearest whole rate, 60 for 1/60), never to the fixed step. Every frame still simulates the forced delta, so at
the delta's own rate game time is at most real time (a frame that comes late is not made up), and a `targetHz` of 120
plays at twice real time. No flag and no project file key sets it; the editor sets it for a headless session that
serves the AI protocol.

## Rendering without a window

With rendering on, a headless run normally uses the null device: extraction and the render graph run, but no pixels
are made. `validate()` refuses a real backend (`AUTO`, `D3D12` or `VULKAN`) in a headless run unless the run has an
off-screen size or prefers the software adapter.

`rendering.preferSoftwareAdapter` asks for the [software adapter](../../../project-reference/glossary.md): WARP on
D3D12, a CPU driver on Vulkan. The backend choice and the `AUTO` fallback order stay the same, and the null device
ignores it. When no backend has a software adapter, the start fails with `DEVICE_CREATE_FAILED`. Set it in code or with
`--software-adapter`; the project file has no key for it.

`rendering.offscreenWidth` x `offscreenHeight` gives a headless runtime a picture to draw into. The engine draws the
cameras a windowed run would show, and the game's UI over them, into a target of that size, and
`application::read_back_offscreen()` returns it as a `core::image`. The target stands in for the window's swapchain and
has its format, `RGBA8_UNORM`: the scene reaches it through the same tonemap and blit, so the image holds the
sRGB-encoded bytes the blit wrote, as the read-back of an `RGBA8_SRGB` target would. `rendering.offscreenDebugView`
picks what those cameras show: `NONE` for the lit picture, or `AMBIENT_OCCLUSION` for the ambient occlusion as grey
(white where nothing occludes), without shadows. The three off-screen fields are set in code only.

`validate()` also refuses (`INVALID_CONFIG`):

- an off-screen size with one side 0 and the other not (0 x 0 means no target);
- a side above `MAX_OFFSCREEN_EXTENT` (16384);
- an off-screen size anywhere but a headless runtime with rendering on a real backend (the editor never gets one);
- an `offscreenDebugView` other than `NONE` without an off-screen size.

A device may allow less than `MAX_OFFSCREEN_EXTENT`. At startup the engine compares each side with the device's largest
texture side, and a larger side fails the start with `RENDERER_INIT_FAILED`.

```cpp
#include "conjure/core/image.h"
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/project.h"

using namespace conjure;

core::result<core::image> take_picture(const std::filesystem::path &projectDirectory) {
    CONJURE_TRY_ASSIGN(engine::project loaded, engine::project::load(projectDirectory));
    engine::application_desc desc = {};
    desc.config = engine::engine_config::headless_defaults();
    desc.config.projectPath = loaded.root_directory();
    loaded.apply_to(desc.config);                           // its startup scene has a camera
    desc.project = std::move(loaded);
    desc.config.rendering.enabled = true;
    desc.config.rendering.backend = engine::rhi_backend_choice::AUTO;
    desc.config.rendering.preferSoftwareAdapter = true;     // optional: render on the CPU
    desc.config.rendering.offscreenWidth = 640;
    desc.config.rendering.offscreenHeight = 360;

    engine::application app(std::move(desc));
    CONJURE_TRY(app.initialise());
    CONJURE_TRY(app.step_frame());
    return app.read_back_offscreen();                       // RGBA8, 640 x 360
}
```

`read_back_offscreen()` waits for the GPU and returns what the latest frame that drew into the target left there: a
frame that drew a camera, or the game's UI with no camera. With no camera the UI draws on the picture cleared to opaque
black (the renderer's [UI-only view](../../renderer/guides/rendering-a-frame.md#the-game-picture-and-the-ui-only-view)),
and `rendering.offscreenDebugView` applies to camera views only. A frame with neither a camera nor game UI leaves the
older picture in place, and a mesh whose asset is not on the GPU yet is left out of the frame. The call fails with:

| Error | When |
|---|---|
| `engine_error::NOT_AVAILABLE` | there is no target: the application is not running, rendering is off, the run is on the null device or in the editor, or the size is 0 x 0 |
| core `INVALID_STATE` | no frame has drawn into the target yet: before the first `step_frame()`, or neither a camera nor game UI so far |
| core `UNSUPPORTED` | the engine was built without the renderer |
| any other error | what `renderer::read_back` fails with, such as a lost device |

> [!WARNING]
> `read_back_offscreen()` belongs to the main thread. A call from any other thread asserts.

## The command line

`parse_command_line()` understands `--project <path>`, `--scene <path>`, `--headless`, `--frames <n>`, `--rhi
auto|d3d12|vulkan|null`, `--audio auto|miniaudio|null|off`, `--no-physics`, `--scripting`, `--no-scripting`,
`--no-render`, `--width`, `--height`, `--fullscreen`, `--no-vsync`, `--fixed-hz`, `--fixed-frame-delta`,
`--target-hz`, `--time-scale`, `--jobs <n|auto>`, `--software-adapter`, `--gpu-validation off|debug|gpu`,
`--log-level`, `--log-file` and `--help`.
Anything else lands in `unrecognisedArguments` for the executable (the editor reads `--exec` and `--export` from
there; the runtime refuses unknown options). `command_line_help()` is the text the executables print.
`--fixed-hz` below 10 also raises `time.maxFrameDeltaSeconds` to the new fixed step, because `validate()` refuses a
clamp below the step; a clamp that already allows it is kept, and without the flag a clamp below the step is still
refused.

A flag that takes a value never takes another flag as it: `--scene --no-physics` is `BAD_ARGUMENTS` (missing value), not
a scene named `--no-physics`. When `--audio` is given several times the last one wins, so `--audio off --audio null`
runs on the null backend. `--rhi d3d12` or `--rhi vulkan` together with `--headless` logs a warning and has no effect:
`--headless` turns rendering off, so no device is created. Code that turns rendering back on gets a real backend only
as [Rendering without a window](#rendering-without-a-window) describes.

`--software-adapter` sets `rendering.preferSoftwareAdapter` for one run: the device is created on the [software
adapter](../../../project-reference/glossary.md) (WARP on D3D12, a CPU driver on Vulkan), and the start fails where
there is none. The null device ignores it, and with `--headless` alone it changes nothing, because rendering is off.

`--headless` leaves scripting off whatever the project says, so a smoke test or a CI boot of a scripted game needs
neither a .NET runtime nor the game assembly. `--scripting` turns scripting on: it is applied after the project, so it
wins over the headless default and over a project whose `scripting.enabled` is `false`. `--headless --scripting` runs
the project's C# scripts, which is what a dedicated server wants. `--scripting` together with `--no-scripting` is
`BAD_ARGUMENTS`, in either order.

> [!IMPORTANT]
> With `--scripting` the start can fail where a plain `--headless` run would not: `scripting.required` is `true` by
> default, so a machine without a .NET runtime answers `SCRIPT_RUNTIME_NOT_FOUND` and a missing game assembly
> `SCRIPT_ASSEMBLY_LOAD_FAILED`. An engine build configured without `CONJURE_WITH_SCRIPTING` has no scripting
> subsystem: the flag is accepted and the run goes on without scripts; the engine logs a warning that the build has
> no scripting module for a headless run outside the editor and for any run whose configuration names a game
> assembly.

When a headless run leaves the scripts of a project off, the engine log says so once at startup (`scripting: disabled;
a headless run leaves the project's scripts off unless --scripting is given`). The line is for a project that has
scripts to run, one that enables scripting and names a game assembly (`"scripting": { "assembly": ... }`); a project
without one, a project file without a `scripting` section included, gets `scripting: disabled by configuration`.

<a id="projectjson"></a>

## The project file

A source project is a `.cnjr` file, such as `MyGame.cnjr`, in the project's folder. An export writes the same JSON as
`project.json`, with `"cooked": true`. `project::load(path)` takes either file, or the folder that holds it:

| The path names | Result |
|---|---|
| a file | that file, whatever else the folder holds |
| a folder with one `.cnjr` file | that file. A `project.json` beside it is left alone, and a WARN says so |
| a folder with several `.cnjr` files | `PROJECT_INVALID`, naming them: load one by its file name |
| a folder with only a `project.json` | that file, when it is an exported game's |
| a source project still named `project.json` | `PROJECT_INVALID`, naming the `.cnjr` file to rename it to. The editor offers to rename it |
| a folder with neither | `PROJECT_NOT_FOUND` |

`project::locate(path)` picks the file by the same rules without opening it. `file_name()` and `file_path()` name the
file a loaded project came from; `save()` writes that one, and fails when it is gone or has become a link. A project
keeps its file name when its `name` changes. `project_file_name(name)` proposes the file name for a new project, and
`game_file_stem(name)` is the name an export gives the game's program: a character that a file name can't hold becomes a
space, and a name that Windows or the export reserves gets `Game ` in front.

The keys are snake_case, in schema version 1: `name`, `version`, `engine_version`, `assets_root`, `cooked_root`,
`startup_scene`, the `window`, `time`, `physics`, `rendering`, `audio`, `assets` (`hot_reload`, `always_include`),
`scripting`, `modules`, and `ui` (`registry`, `default_font`, `engine_font_fallback`, `text`) sections, `layers` (at
most 32 scene layer names), `cooked`, and `runtime_components` (below). Unknown top-level keys are kept in `extensions` and written back by `save()`; when `extensions` already has a member of
the same name, that member is kept and the top-level key is dropped with a warning. Schema 1 reserves `"assets"`, so a
file that used that key for its own data is parsed as the section and its unknown members are dropped on `save()` like
those of every other section. `apply_to(config)` copies the sections into a configuration without touching the headless,
frame-count, jobs and log settings, so a headless test keeps its null backends (and its disabled scripting and asset hot
reload) while reading the project's scenes and physics layers.

```cpp
core::result<engine::project> loaded = engine::project::load("C:/games/rolling_course");
CONJURE_TRY(loaded);
engine::application_desc desc = {};
desc.config = engine::engine_config::headless_defaults();
desc.config.projectPath = loaded->root_directory();
loaded->apply_to(desc.config);
desc.project = std::move(loaded).value();
```

`runtime_components` belongs to an exported project: the export writes it beside `"cooked": true`. It lists the
components the shipped game may load at run time, each with its `component` name, its `file` relative to the
exported folder (empty for a system component) and its `identity` (`"fnv1a64:"` and 16 hexadecimal digits for a
file, `"system"` for a system component). `project::parse` reads the key only when `cooked` is true, and a malformed
entry fails with `PROJECT_INVALID`. In a source project the key is ignored with a warning and `save()` does not
write it back. The runtime (`conjure_runtime`) installs the list at startup; in a Distribution build it then loads
no other code, so an exported project without the key loads no runtime component at all
([runtime_loading.h](../../core/runtime-loading.md)). The engine loads its own runtime components from the same list
([Runtime components](#runtime-components)).

`rendering.defaults` holds the project's rendering settings. Its `anti_aliasing` group sets the renderer's
[anti-aliasing](../../renderer/guides/rendering-a-frame.md#anti-aliasing):

```json
"rendering": {
    "defaults": {
        "anti_aliasing": { "msaa_sample_count": 4, "post": "fxaa", "fxaa_subpixel": 0.75 }
    }
}
```

`msaa_sample_count` is 1 (off), 2, 4 or 8; `post` is `"none"` or `"fxaa"` in any case; `fxaa_subpixel` is a number in
[0, 1]. A member left out keeps its default (no MSAA, no filter, 0.75). The renderer reads the defaults when the engine
starts: a bad value fails a game's start with `RENDERER_INIT_FAILED`, naming its key path, while the editor logs an
error and uses the default for that value, so the project still opens and can be repaired. A scene's
`render_settings` component can override the group, and a script's `Rendering.AntiAliasing` overrides both.

A project saved before the group joined the defaults holds it as `rendering.anti_aliasing`, its sample count named
`msaa`. `project::load` moves it into `rendering.defaults` (renaming `msaa`), drops it when
`rendering.defaults.anti_aliasing` is already there, and leaves both in place beside a `defaults` that is not an
object, with one WARN in each case; `save()` writes the group in its new home.

## Startup, frames and shutdown

`initialise()` runs the startup sequence in one call: the log sinks, the job system, frame memory,
the virtual file system mounts (`project://`, `assets://`, `engine://`, `cooked://`), the engine's
[runtime components](#runtime-components), then one subsystem after another (platform, rhi, assets, ecs, scene,
audio, physics, renderer, ui, scripting, modules, then the ones a module or the executable added), every
`post_startup` (the asset scan happens here), every `register_systems` followed by `scheduler::finalise()`, the
layers' `on_attach` and the startup scene. Afterwards `state()` is `RUNNING`. A
startup scene that is not a known asset, fails to load or whose source no longer imports is
`STARTUP_SCENE_FAILED` for the runtime, which never runs a stale cached copy. The editor goes on: it warns about a
scene it cannot load and opens the last cached copy of a scene that no longer imports, so the scene can be fixed.

The failure is kept. `startup_scene_failure()` returns the `STARTUP_SCENE_FAILED` error of the last
`initialise()`. It is empty when the scene loaded, when no startup scene was named and when startup failed
before the scene step. A runtime whose `initialise()` failed on the scene holds the error that call returned.
The value survives `shutdown()`, and the next `initialise()` clears it.

- `step_frame()` runs one frame; `step_frame(deltaSeconds)` forces this frame's delta (tests); the first frame
  always runs exactly `fixedDeltaSeconds`.
- `set_time_scale(scale)` takes effect from the next frame; a negative or non-finite scale (NaN, infinity) is
  stored as zero, which stops time while frames keep running. It also changes the configured scale; a game's own
  scale goes through `request_time_scale` instead
  ([Changing the time scale](frame-layers-and-time.md#changing-the-time-scale)).
- `run()` loops `step_frame()` until `is_quit_requested()` or `engine_config::maxFrames`, then calls
  `shutdown()` and returns `current_exit_code()` as an `int`.
- `request_quit(code)` stops `run()` after the current frame; the worst code wins (`OK` < `INIT_FAILURE` <
  `RUNTIME_FAILURE` < `BAD_ARGUMENTS` < `DEVICE_LOST`).
- `shutdown()` is idempotent and runs the reverse order: jobs idle, device idle, every scene unloaded, assets
  collected, layers detached, subsystems stopped, runtime components let go, core torn down.

> [!WARNING]
> `add_subsystem()` and the layer stack's `push_layer()` are for *before* `initialise()`: a subsystem added later
> asserts and is ignored, a layer pushed later attaches at the next frame boundary. A plugin cannot add a
> subsystem yet: called from its entry or `onActivated`, the call fails the plugin's load (issue #351).

### Runtime components

A runtime component is a shared library, built beside `conjure_runtime` and linking no engine code, that the engine
loads only where a game needs it. There is one today: `freetype` (`conjure_freetype`), the rasteriser `DYNAMIC` fonts
draw with and the import bakes `RASTER` and `SDF` fonts with (C++ guide:
[The FreeType rasteriser](../../text/guides/freetype-rasteriser.md)). The engine loads its components at the end of the
core startup, after the mounts and before any subsystem registers an asset type:

| Run | What loads | A component that does not load |
|---|---|---|
| a cooked (exported) game | exactly the components its `project.json` lists in `runtime_components`, each from its listed file below the exported folder, once `core::runtime_loading::admit` allows it | stops startup with `engine_error::RUNTIME_COMPONENT_FAILED`, naming the component and the file. A library of another build is refused this way, naming both identities |
| any other run (the editor, a game run from its sources) | every component the engine knows, from the executable's directory | one ERROR; the run goes on, and the work that needs the component fails on its own |

A component that loads logs one INFO line, `runtime component 'freetype' loaded from '<file>'`. Installing
`conjure_freetype` checks the library's identity (`text::install_freetype_component`), so a mismatched build is
refused with `FONT_RASTERISER_MISMATCH` in the message. An export ships a component only when its cooked content
needs one (C++ guide: [Export and diagnostics](export-and-diagnostics.md#runtime-components-in-an-export)).

> [!WARNING]
> A component is held per process, not per application, because what it installs is process-wide: there is one glyph
> rasteriser for the whole process. The first application that needs it loads it. One started while another holds it
> counts itself in and uses the loaded library, logging `runtime component 'freetype' is loaded already, from
> '<file>'`; a cooked application does so too, and does not load its own listed file. The last application to stop
> lets go of it after its subsystems, and with them the UI's glyph pool, have stopped: it uninstalls the rasteriser
> (`text::uninstall_glyph_rasteriser()`), then unloads the library. So one application's `shutdown()` never unloads
> code another still runs. Like the rest of startup and shutdown, this is main-thread only.
>
> The rasteriser is process-wide, but only a holder's glyph pool uses it. An application that does not hold the
> component, such as a cooked game whose `project.json` lists none or a run whose own load failed, draws `DYNAMIC`
> text as nothing, even while another application in the process holds it.

### The game UI subsystem

The `ui` subsystem gives the game's UI its place in the engine. It starts after the renderer and before scripting:

- **Startup** registers the UI asset types, before `post_startup`'s asset scan, creates the `ui::ui_runtime` with the
  project's text budgets (`ui.text`) and publishes it as `engine_context::ui`. In a project whose `ui.registry` names
  a registry it also installs itself as the application's `ui_event_router`, unless a host installed one first
  ([The engine's own router](frame-layers-and-time.md#the-engines-own-router)).
- **`post_startup`** installs the runtime's image provider (the sizes of the loaded textures, with a renderer) and
  font provider (the loaded font families: `ui.default_font` for text that names no family, the tofu fallback while
  a family loads). It re-measures the UI whenever a font family or texture loads, reloads or unloads, and hands the
  UI's event queue to scripting. A runtime (`engine_config::editor` false) then starts the game UI, before the
  startup scene loads and so before the first `OnCreate`, whether or not the project names a startup scene.
- **`register_systems`** adds the three systems that run it each frame
  ([The game UI each frame](frame-layers-and-time.md#the-game-ui-each-frame)).

Starting the game UI loads the registry `ui.registry` names and creates its `STARTUP` instances in the game context.
Before it creates any, it loads the `ui.default_font` family and holds it resident for as long as the game's instances
exist, so text with no font of its own draws with it from the first frame. With `ui.engine_font_fallback` true it holds
the engine font the same way, and the UI runtime puts it at the end of every font's fallback chain. It also installs the
engine's router if it is not installed yet.

| Starting the game UI | Result |
|---|---|
| no `ui.registry`, no UI subsystem, or the instances exist already | succeeds and creates nothing |
| `ui.registry` names no known asset | `NOT_FOUND`, naming the key; nothing is created. In a runtime, `initialise()` fails with it |
| the registry does not load, or the asset is not a UI registry | the load's error, or `INVALID_STATE`; nothing is created |
| a document of the registry does not load, or one of its instances cannot be created | one ERROR naming the registry entry; that instance is not created and the others are |
| `ui.default_font` names no known asset, does not load or is not a font document | one ERROR naming the key; text with no font of its own draws the tofu family |
| `ui.engine_font_fallback` is true and the engine font is no known asset or does not load | one ERROR naming the key; a character that no font of a text has draws as tofu |

The editor starts no game UI in its `initialise()`: its game's instances exist only while a game runs. Play calls
`application::start_game_ui(settings)` with the `ui` settings of the project it edits, which may have gained
`ui.registry` or a new `ui.default_font` since the editor started, before scripts start, so every `OnCreate` finds
the instances it expects; a failure fails Play. Stop calls `stop_game_ui()` after scripts stop, so `OnDestroy` can
still dispose its subscriptions; it destroys every game instance with its subscriptions and queued events, lets go
of the registry, its documents, the default family and the engine font, and is safe when nothing was started. The next
start lays the UI out again before its first picture. `game_ui_has_list()` is true when the last frame drew the game UI onto the
game picture (a list with at least one command); the editor's Game panel shows the picture for it when no camera
draws the game. The UI runtime itself is the UI module's (C++ guide:
[Running game UI](../../ui/guides/running-game-ui.md)).

## Models as prefabs

`convert_model_to_prefab(registry, model, name, options)` (`conjure/engine/model_prefab.h`, in builds with the renderer)
turns a `renderer::model_asset` into a `scene::prefab_document`. The editor writes a model's `.prefab.json` with it
(C++ guide: [Prefabs](../../scene/guides/scene-files-and-prefabs.md#prefabs)).

- **What a node becomes.** Its name and local transform, negative scale included, a `mesh_renderer` that names its mesh
  and materials by uuid, and its light. The assets themselves are not loaded for it.
- **Cameras** are left out unless `model_prefab_options::importCameras` is set. The node stays either way. The model
  itself holds cameras only when it was imported with its `importCameras` setting on.
- **The root.** A model with several roots gets one more above them, named `name` and with the identity transform. A
  single root without a name takes `name` as well. A model without nodes gives one empty root. An empty `name` means the
  model's own.
- **Order.** A child may come before its parent in the model.

> [!WARNING]
> The archive in the returned document points at `registry`. Keep the registry alive for as long as the document.

| Error | When |
|---|---|
| `ecs_error::UNKNOWN_COMPONENT` | the registry lacks the scene's components, or a renderer component the model needs |
| `scene_error::BUILDER_INVALID` | a parent, mesh or material index out of range, or parents that form a cycle |
| `scene_error::HIERARCHY_TOO_DEEP` | more than 32 levels, the added root included |

## The service table

`engine_context` is a struct of non-owning pointers, stable from `initialise()` to `shutdown()`: `app`, `config`,
`project`, `time`, `frameMemory`, `jobs`, `filesystem`, `window`, `input`, `device`, `assets`, `assetDatabase`,
`components`, `world`, `scheduler`, `scenes`, `renderer`, `physics`, `audio`, `scripting`, `modules`, `checks`,
`stats`, `renderDefaults`, `debugDraw` and `ui`. A pointer is null when the module is compiled out, disabled by
configuration or absent for this kind of project (`assetDatabase` is null in a cooked export; `renderer` and
`device` are null with rendering off). `ui`, the game's `ui::ui_runtime`, is set by the UI subsystem's startup and
cleared at its shutdown, and is main-thread only. Plugins receive the same struct as a module service
(`context.require_service<engine::engine_context>()`).

> [!WARNING]
> Every consumer early-outs on a null pointer. Dereferencing `context().physics` in a `--no-physics` run is a
> crash, not an error result.

## Outcomes

| `exit_code` | Meaning |
|---|---|
| `OK` (0) | `run()` finished: `--frames` reached, the window closed, `--help` printed |
| `INIT_FAILURE` (1) | `initialise()` failed; the log names the step |
| `RUNTIME_FAILURE` (2) | a frame failed, three render failures in a row, or a resize failed twice |
| `BAD_ARGUMENTS` (3) | `from_command_line` failed or the merged configuration did not validate |
| `DEVICE_LOST` (4) | the graphics device was lost; no recovery in v1 |

`engine_error` (category `engine`) carries the recoverable failures: `INVALID_CONFIG`, `BAD_ARGUMENTS`, the four
project errors (`PROJECT_NOT_FOUND`, `PROJECT_PARSE_FAILED`, `PROJECT_INVALID`, `PROJECT_SCHEMA_TOO_NEW`), one
`*_FAILED` per startup step (`JOBS_START_FAILED`, `WINDOW_CREATE_FAILED`, `DEVICE_CREATE_FAILED`,
`ASSET_DATABASE_FAILED`, `RENDERER_INIT_FAILED`, `PHYSICS_INIT_FAILED`, `SCRIPT_RUNTIME_NOT_FOUND`,
`SCRIPT_ASSEMBLY_LOAD_FAILED`, `SCRIPT_RUNTIME_INIT_FAILED`, `MODULE_LOAD_FAILED`, `SCHEDULER_CONFLICT`,
`LAYER_ATTACH_FAILED`, `STARTUP_SCENE_FAILED`), `ALREADY_INITIALISED`, `NOT_INITIALISED`, `DEVICE_LOST`,
`EXPORT_FAILED`, `NOT_AVAILABLE` (what a call reads does not exist in this run, such as the off-screen target of
`read_back_offscreen()`) and `RUNTIME_COMPONENT_FAILED` (a runtime component a cooked game lists did not load; the
message names the component and its file). `engine_version_string()` and the `ENGINE_VERSION_*` constants identify the
build.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `static engine_config engine_config::defaults()` / `headless_defaults()` | the two starting points |
| `result<void> engine_config::validate() const` | one check of the whole configuration |
| `u32 resolve_worker_count(const jobs_settings &)` | what `workerCount` resolves to on this machine |
| `static result<application_desc> application_desc::from_command_line(span<const string_view>, const engine_config &)` | the whole merge |
| `static result<project> project::load(const path &)` / `static result<path> project::locate(const path &)` | open a project, or only pick its file ([The project file](#the-project-file)) |
| `static result<project> project::parse(text, root)` | read a project from text |
| `result<void> project::save() const` | write the project's file (pretty printed) in one flushed step: a failed save leaves the old file whole |
| `void project::apply_to(engine_config &) const` | copy the project's settings into a configuration |
| `explicit application(application_desc)` | takes the descriptor; nothing starts yet |
| `result<void> application::initialise()` / `step_frame()` / `step_frame(f64)` / `int run()` / `void shutdown()` | the lifecycle |
| `const optional<core::error> &application::startup_scene_failure() const` | the `STARTUP_SCENE_FAILED` error of the last `initialise()`, empty when the startup scene loaded or none was named |
| `result<core::image> application::read_back_offscreen()` | the off-screen target of a headless runtime as an RGBA8 image (main thread; waits for the GPU) |
| `result<void> application::start_game_ui(const ui_project_settings &)` / `void stop_game_ui()` | create the game UI's `STARTUP` instances from a registry, with the default font held, and destroy them again (the editor's Play and Stop); main thread |
| `bool application::game_ui_has_list() const` | the last frame drew the game UI onto the game picture |
| `void request_quit(exit_code = OK)` / `bool is_quit_requested()` / `exit_code current_exit_code()` | stopping |
| `void set_simulation_mode(simulation_mode)` / `step_fixed(u32)` / `cancel_fixed_steps()` / `set_time_scale(f32)` | editor play, pause and step (`cancel_fixed_steps` drops a step the next frame has not run yet) |
| `engine_context &context()` / `const engine_time &time()` / `const frame_stats &stats()` / `layer_stack &layers()` | what the application exposes |
| `std::filesystem::path engine_directory() const` / `managed_directory() const` | the running executable's directory, where `shaders/`, `managed/` and the plugins are found; and the managed SDK directory the script host uses, always absolute (`scripting.managedDirectory` when set, else `engine_directory() / "managed"`). A tool that builds game scripts passes it to MSBuild as `ConjureManagedDir` |
| `result<scene::prefab_document> convert_model_to_prefab(const component_registry &, const model_asset &, string_view name, model_prefab_options)` | a model's hierarchy, meshes, materials and lights as a prefab ([Models as prefabs](#models-as-prefabs)) |
| `void post_to_main_thread(std::function<void()>)` | thread-safe hand-off to the main thread before the next frame |
| `std::string_view to_string(exit_code)` / `engine_error_name(engine_error)` | names for logs |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [The frame, layers and time](frame-layers-and-time.md), [Export and diagnostics](export-and-diagnostics.md)
- C++ guide: [The runtime](../../runtime/guides/index.md) (the executable built from this page), [Modules and plugins](../../modules/guides/index.md)
- 🛠 Handbook: [Engine module](../../engine.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
