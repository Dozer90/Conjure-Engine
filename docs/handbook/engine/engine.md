---
kind: module
---

[Engine](../engine.md)

# Engine
<!-- doc-template:module -->

|---|---|
| Type | Module |
| Namespace | `conjure::engine` |
| Include Folder Path | `engine/include/conjure/engine` |
| Source Folder Path | `engine/src/engine` |

<!-- doc-content:purpose:start -->
`conjure::engine` (target `conjure_engine`) runs the frame loop and coordinates the subsystems.
`application` starts them in order and unwinds them on failure. This chapter covers startup, the ECS
scheduler phases, the layer stack, runtime components, project files, and the export pipeline.

See `engine/src/engine/README.md` for additional implementation notes.
<!-- doc-content:purpose:end -->

## Dependency Graph

![Engine module dependencies](../../assets/diagrams/engine-engine-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [application.h](engine/application.md) | The <code><a href="engine/application/application.html">application</a></code>: one object that owns every module object (through <code><a href="engine/application.html">engine_services</a></code>), starts them in the documented order with reverse unwind on failure, drives one frame per <code>step_frame()</code> and exposes the <code><a href="engine/engine-context/engine-context.html">engine_context</a></code> service table. | [`application`](engine/application/application.md)<br>[`application::refused_subsystem`](engine/application/application-refused-subsystem.md) |
| [application_desc.h](engine/application-desc.md) | The application descriptor: the final, validated configuration plus the loaded project and an optional clock override. | [`application_desc`](engine/application-desc/application-desc.md)<br>[`startup_activity`](engine/application-desc/startup-activity.md) |
| [aspect_ratio.h](engine/aspect-ratio.md) | A picture&#x27;s width to its height, 16:9 as {16, 9}. | [`aspect_ratio`](engine/aspect-ratio/aspect-ratio.md) |
| [check_registry.h](engine/diagnostics/check-registry.md) | Self-verifying samples: scripts report named checks through the <code>Conjure.Diagnostics.Check</code> binding and the test harness asserts <code>all_passed()</code> after the run. | [`diagnostics::check_record`](engine/diagnostics/check-registry/diagnostics-check-record.md)<br>[`diagnostics::check_registry`](engine/diagnostics/check-registry/diagnostics-check-registry.md) |
| [command_line.h](engine/command-line.md) | The command line: <code>parse_command_line()</code> turns the arguments into a set of optional overrides, <code>apply_command_line()</code> lays them over an <code><a href="engine/engine-config/engine-config.html">engine_config</a></code>, and <code>application_desc::from_command_line()</code> orders the whole merge (defaults &lt; --headless defaults &lt; <code>project.json</code> &lt; the remaining flags). | [`command_line_options`](engine/command-line/command-line-options.md) |
| [debug_overlay_layer.h](engine/debug-overlay-layer.md) | The frame statistics overlay: compiled in Debug and Development only; the header is empty in Distribution so it still compiles alone. | [`debug_overlay_layer`](engine/debug-overlay-layer/debug-overlay-layer.md) |
| [engine_config.h](engine/engine-config.md) | The engine configuration: plain section structs with camelCase fields merged from <code>defaults()</code>, <code>project.json</code> and the command line by <code>application_desc::from_command_line</code> and validated once. | [`assets_settings`](engine/engine-config/assets-settings.md)<br>[`audio_config`](engine/engine-config/audio-config.md)<br>[`audio_group_setting`](engine/engine-config/audio-group-setting.md)<br>[`engine_config`](engine/engine-config/engine-config.md)<br>[`jobs_settings`](engine/engine-config/jobs-settings.md)<br>[`memory_settings`](engine/engine-config/memory-settings.md)<br>[`modules_settings`](engine/engine-config/modules-settings.md)<br>[`pacing_settings`](engine/engine-config/pacing-settings.md)<br>[`physics_config`](engine/engine-config/physics-config.md)<br>[`rendering_settings`](engine/engine-config/rendering-settings.md)<br>[`scripting_settings`](engine/engine-config/scripting-settings.md)<br>[`time_settings`](engine/engine-config/time-settings.md)<br>[`window_settings`](engine/engine-config/window-settings.md) |
| [engine_context.h](engine/engine-context.md) | The non-owning service table: what layers, subsystems, plugins and bindings reach the engine through. | [`engine_context`](engine/engine-context/engine-context.md) |
| [engine_error.h](engine/engine-error.md) | Failure conditions reported by the engine module. |  |
| [engine_phase.h](engine/engine-phase.md) | Helpers over the frame phases. |  |
| [engine_subsystem.h](engine/engine-subsystem.md) | Subsystem adapters: the one interface the engine uses to start, register, step and stop every module object, so the startup unwind is uniform. | [`engine_subsystem`](engine/engine-subsystem/engine-subsystem.md) |
| [engine_time.h](engine/engine-time.md) | Frame time. | [`engine_time`](engine/engine-time/engine-time.md) |
| [engine_version.h](engine/engine-version.md) | The engine version, taken from the generated conjure/core/build_info.h so <code>project.json</code>&#x27;s &quot;<code>engine_version</code>&quot; and the module manifests agree with the build. |  |
| [exit_code.h](engine/exit-code.md) | Process exit codes of the executables. |  |
| [export.h](engine/export.md) | The export pipeline: the one owner of <code>conjure_editor --export &lt;dir&gt;</code> and the editor&#x27;s <code>project.export</code> command. | [`export_file_hint`](engine/export/export-file-hint.md)<br>[`export_piece`](engine/export/export-piece.md)<br>[`export_pipeline`](engine/export/export-pipeline.md)<br>[`export_report`](engine/export/export-report.md)<br>[`export_review`](engine/export/export-review.md)<br>[`export_run`](engine/export/export-run.md)<br>[`export_settings`](engine/export/export-settings.md)<br>[`export_startup_check`](engine/export/export-startup-check.md) |
| [fixed_step_clock.h](engine/fixed-step-clock.md) | The fixed-step accumulator: a pure value type without a clock. | [`fixed_step_clock`](engine/fixed-step-clock/fixed-step-clock.md)<br>[`fixed_step_result`](engine/fixed-step-clock/fixed-step-result.md) |
| [frame_memory.h](engine/frame-memory.md) | Per-frame scratch memory: one <code><a href="core/memory/frame-allocator/memory-frame-allocator.html">core::memory::frame_allocator</a></code> with per-thread blocks, reset by the main thread at <code>FRAME_BEGIN</code> with no scheduler job in flight (every job of frame N-1 completed at <code>FRAME_END</code>, so the reset is safe by construction). | [`frame_memory`](engine/frame-memory/frame-memory.md)<br>[`frame_memory_stats`](engine/frame-memory/frame-memory-stats.md) |
| [frame_stats.h](engine/frame-stats.md) | Frame statistics: one <code><a href="engine/frame-stats/frame-sample.html">frame_sample</a></code> per frame committed at step 15 into a ring of <code>HISTORY_SIZE</code> samples. | [`frame_sample`](engine/frame-stats/frame-sample.md)<br>[`frame_stats`](engine/frame-stats/frame-stats.md) |
| [game_layer.h](engine/game-layer.md) | The game bootstrap layer: pushed by <code>conjure_runtime</code>. | [`game_layer`](engine/game-layer/game-layer.md) |
| [game_screen.h](engine/game-screen.md) | The screen a game draws to, as <code>game_screen_of</code> reports it. | [`game_picture`](engine/game-screen/game-picture.md)<br>[`game_screen`](engine/game-screen/game-screen.md) |
| [imgui_layer.h](engine/imgui-layer.md) | The Dear ImGui context owner: compiled only in editor builds (<code>CONJURE_BUILD_EDITOR</code>, never in Distribution); the header is empty otherwise so it still compiles alone. | [`imgui_layer`](engine/imgui-layer/imgui-layer.md)<br>[`imgui_layer_stats`](engine/imgui-layer/imgui-layer-stats.md) |
| [layer.h](engine/layer.md) | Layers: hooks for executables (editor workspace, ImGui bracket, debug overlay, game bootstrap). | [`layer`](engine/layer/layer.md) |
| [layer_stack.h](engine/layer-stack.md) | The layer stack: owns the layers below <code>mOverlayBegin</code> and the overlays above it. | [`layer_stack`](engine/layer-stack/layer-stack.md) |
| [log_category.h](engine/log-category.md) | The engine module&#x27;s log category (&quot;engine&quot;), defined in engine/src/engine/log_category.cpp. |  |
| [main_camera.h](engine/main-camera.md) | Runtime extraction, the C# <code>camera_main</code> entry and the editor&#x27;s game camera all use this choice. |  |
| [model_prefab.h](engine/model-prefab.md) | Declarations for <code>model_prefab.h</code>. | [`model_prefab_options`](engine/model-prefab/model-prefab-options.md) |
| [project.h](engine/project.md) | A .cnjr <code><a href="engine/project/project.html">project</a></code> or cooked <code><a href="engine/project/project.html">project</a>.json</code>: version 1, <code>snake_case</code> keys. | [`project`](engine/project/project.md)<br>[`project_description`](engine/project/project-description.md)<br>[`project_module_entry`](engine/project/project-module-entry.md)<br>[`startup_problem`](engine/project/startup-problem.md)<br>[`ui_project_settings`](engine/project/ui-project-settings.md)<br>[`ui_text_field`](engine/project/ui-text-field.md)<br>[`ui_text_settings`](engine/project/ui-text-settings.md) |
| [project_scripts.h](engine/project-scripts.md) | Where a project keeps its C# scripts, the project file that compiles them and the assembly that build writes. | [`project_script`](engine/project-scripts/project-script.md)<br>[`script_build_changes`](engine/project-scripts/script-build-changes.md)<br>[`script_build_difference`](engine/project-scripts/script-build-difference.md)<br>[`script_build_input`](engine/project-scripts/script-build-input.md)<br>[`script_build_inputs`](engine/project-scripts/script-build-inputs.md)<br>[`script_build_list`](engine/project-scripts/script-build-list.md) |
| [script_source.h](engine/script-source.md) | Which classes a project&#x27;s C# sources declare and which of them are scripts, read from the text alone: the editor needs the answer before anything is compiled, and for sources that do not compile. | [`csharp::class_declaration`](engine/script-source/csharp-class-declaration.md)<br>[`csharp::source_file`](engine/script-source/csharp-source-file.md)<br>[`csharp::using_directive`](engine/script-source/csharp-using-directive.md)<br>[`script_section_facts`](engine/script-source/script-section-facts.md) |
| [ui_event_router.h](engine/ui-event-router.md) | The game UI&#x27;s side of frame step 3, on the main thread: <code>route_event</code> inside the pump, <code>settle_capture_flags</code> right after it. | [`game_ui_surface`](engine/ui-event-router/game-ui-surface.md)<br>[`ui_event_router`](engine/ui-event-router/ui-event-router.md) |

## Breakdown

<!-- doc-content:breakdown:start -->
### Shape of the module

`engine/src/engine/CMakeLists.txt` declares `conjure_add_module(engine... PUBLIC_DEPS conjure::core conjure::ecs
conjure::platform conjure::assets conjure::scene conjure::modules PRIVATE_DEPS conjure::rhi [renderer] [physics]
[audio] [scripting])`; the optional libraries compile in under their `CONJURE_WITH_*` option, `imgui_layer.cpp`
only with `CONJURE_BUILD_EDITOR`, `debug_overlay_layer.cpp` outside Distribution. `modules` is a public dependency
because `engine_context` and `application` carry `CONJURE_MODULE_SERVICE`.

| Header | Main types | C++ guide |
|---|---|---|
| `application.h`, `application_desc.h` | `application`, `application_state`, `simulation_mode`, `application_desc` | [Running the engine](engine/guides/running-the-engine.md) |
| `engine_config.h`, `command_line.h`, `project.h` | `engine_config` and the settings structs, `command_line_options`, `project`, `project_description` | same |
| `engine_context.h`, `exit_code.h`, `engine_error.h`, `engine_version.h` | `engine_context`, `exit_code`, `engine_error`, the version constants | same |
| `engine_subsystem.h`, `layer.h`, `layer_stack.h`, `game_layer.h`, `imgui_layer.h`, `debug_overlay_layer.h` | the adapter interface and the layers | [The frame, layers and time](engine/guides/frame-layers-and-time.md) |
| `engine_time.h`, `fixed_step_clock.h`, `engine_phase.h`, `frame_stats.h`, `frame_memory.h` | the clock, the fixed-step accumulator, the phase helpers, statistics, scratch memory | same |
| `export.h` | `export_pipeline`, `export_settings`, `export_report` | [Export and diagnostics](engine/guides/export-and-diagnostics.md) |
| `diagnostics/check_registry.h` | `check_registry`, `check_record` | same |
| `log_category.h` | `LOG_ENGINE` | not user-facing |

Private: `frame_loop.{h,cpp}` (frame steps 1-16), `frame_pacer.{h,cpp}`, `main_thread_queue.{h,cpp}`,
`engine_services.{h,cpp}` (every module object as a `unique_ptr`, declared in startup order so destruction is the
reverse), `export_commands.{h,cpp}` (the dotnet command lines of export step 3),
`builtin_modules.{h,cpp}`, `subsystems/*_subsystem.{h,cpp}`, `subsystems/renderer_components.h` and `audio_components.h`
(the `CONJURE_COMPONENT` names of the renderer and audio components), `subsystems/model_prefab_converter.{h,cpp}`,
`module_consumers/*`.

### Startup and shutdown

`application::initialise()` runs the startup sequence in order: log sinks and level, `validate()`, the job system
(`resolve_worker_count`: `AUTO_WORKER_COUNT` = hardware minus one clamped to [1, 16], 0 = inline), frame memory,
the vfs mounts (`project://`, `assets://`, `engine://` next to the executable, `cooked://` for an exported folder;
`modules://<name>/` joins at step 15), the engine's runtime components
([Runtime components](engine/guides/running-the-engine.md#runtime-components)), then the adapters in the order
platform, rhi, assets, ecs, scene, audio, physics, renderer, ui, scripting, modules (a module that hands the engine a subsystem through the
`application` service fails to load, issue #351), the user subsystems added before `initialise()` (step 16), every
`post_startup` (the asset scan and import happen here,; the scripting handshake and game assembly load), every
`register_systems` followed by `scheduler::finalise()`, the layers' `on_attach`, the startup scene. A startup scene
that does not load fails a runtime's `initialise()` with `STARTUP_SCENE_FAILED`; an editor engine
(`engine_config::editor`) logs a warning and starts over an empty world. Either way the error is kept in
`application::startup_scene_failure()` until the next `initialise()` (the editor's `--exec` output opens with it). The first failure shuts the started adapters down in reverse (detaching the layers first when
the scene failed) and the application returns to `CREATED`. `shutdown()` is idempotent: `jobs.wait_idle()`,
`device.wait_idle()`, `scene_manager::unload_all()`, `asset_manager::collect()`, layers, adapters in reverse, the
runtime components (the last application to stop lets them go), core.
The assets adapter is stopped before the ecs adapter because `ecs::entity_archive` dereferences its registry in its
destructor (section 12).

### The frame loop

`application::run_frame()` first applies the module load, unload and reload requests queued since the last frame
(`module_manager::apply_pending`), between frames, with the component registry held for redefinition; while the
registry cannot be held (a reader is open on another thread) the requests wait for the next frame. It then calls
`frame_loop::run_frame()`, which runs the frame sequence: the pending time scale, when one was requested
(`application::request_time_scale`), `engine_time::begin_frame` (the first frame uses the fixed
delta, every later one the clock, the forced delta or the `step_frame(delta)` override, clamped to
`maxFrameDeltaSeconds`), `frame_memory::reset`, the event pump (top-down layer dispatch, then the game UI's
`ui_event_router` for every event the layers left, then `input::apply`; `input::end_frame` after the last event),
the router's `settle_capture_flags`
([The game UI's input seam](engine/guides/frame-layers-and-time.md#the-game-uis-input-seam)), the swapchain
resize (`apply_pending_resize`, see [Swapchain resizes](#swapchain-resizes)), the main-thread queue,
`subsystems.begin_frame` and `layers.on_frame_begin`, `FRAME_BEGIN`, the fixed loop (see
[Time and the fixed step](#time-and-the-fixed-step)), `UPDATE`, `layers.on_update`, `LATE_UPDATE`, `TRANSFORM`,
`SYNC`, `layers.on_imgui` / `on_imgui_end`, `EXTRACT` (only with a renderer), `render_frame` (skipped while the window
is minimised), `FRAME_END`, `subsystems.end_frame`, `layers.on_frame_end`, `layers.apply_pending`, the pacer,
`frame_stats::commit`. Each phase receives one `ecs::frame_info` from `make_frame_info(time)`; `inFixedStep` is true
only inside the three fixed phases. `PAUSED` runs `UPDATE` and `LATE_UPDATE` through
`run_phase_filtered(RUNS_WHILE_PAUSED)`; `STEP_ONCE` and `step_fixed` leave the mode `PAUSED` afterwards.
`frame_memory::reset()` refuses while a phase is marked in flight.

#### Time and the fixed step

`engine_time::begin_frame` clamps the raw delta to `maxFrameDeltaSeconds` and scales it by `timeScale` (a NaN,
infinite or negative scale is 0) into `deltaTime` and `time`; `unscaledDeltaTime` and `unscaledTime` keep the clamped
value. While the mode is `RUNNING` or `STEP_ONCE`, `fixed_step_clock::advance(deltaTime)` turns the scaled delta into
the step count and the interpolation alpha, capped at `maxStepsPerFrame` (the spiral-of-death guard drops the rest and
sets `droppedFixedTime`). The time scale has then already decided how many steps run, so each step adds the unscaled
`fixedDeltaTime` to `fixedTime` (`advance_fixed_step`); adding the scaled delta as well would move `fixedTime` at the
square of the scale.

A forced frame (`application::step_fixed(n)`, the editor's play.step) runs even while `PAUSED` and follows the same
scale:

- Its unscaled delta is exactly `n * fixedDeltaTime`, whatever the clock says and never shortened by
  `maxFrameDeltaSeconds`, and `begin_frame` scales it like any delta. On frame 0 it replaces the one fixed step that
  frame otherwise runs.
- It runs `floor(n * timeScale + carry)` fixed steps (with a 1e-9 allowance, so a scale such as 0.1 completes a step
  after ten forced frames), without the `maxStepsPerFrame` cap, after resetting the accumulator. The fraction of a step
  left over is kept in `application::mForcedStepCarry` and shown as `interpolationAlpha`; at a time scale of 0 the
  frame runs no step.
- Above a time scale of one the count stops at the larger of `n` and `MAX_SCALED_FIXED_STEPS` (100000): the steps past
  it and the carry are dropped, the frame sets `droppedFixedTime` and logs one WARN ([A capped
  step](engine/guides/frame-layers-and-time.md#a-capped-step)). At a scale of one or less the count is exact.
- The carry is dropped by `cancel_fixed_steps()`, by `initialise()` and by any frame that is not forced: resuming
  restarts the accumulator from zero.
- `fixed_steps_pending()` is true from `step_fixed()` until the forced frame takes the request as it starts; the
  editor's play.step answers on it, because under the scale the frame may run no fixed step at all.

So `fixedTime` keeps pace with `time`, to within one fixed step, while `RUNNING` and across a run of forced frames.
`PAUSED` frames advance `time` and not `fixedTime`.

A game's time scale is a request. `application::request_time_scale(scale)` (which the `time_set_scale` binding,
and so C#'s `Time.TimeScale` setter, calls) stores the scale in `mPendingTimeScale`; frame step 1 of the next frame
writes it into `engine_time::timeScale` before `begin_frame` reads it, so `engine_time` changes only between frames
and `engine_config::time.timeScale` keeps the configured value. A negative or non-finite request fails with core
`INVALID_ARGUMENT` and changes nothing. `restore_configured_time_scale()` requests the configured scale again; the
editor's play.start calls it before the scripts' `OnCreate` and play.stop after their `OnDestroy`.
`set_time_scale(scale)` still writes `engine_time::timeScale` and the configured scale at once, and drops a request
or restore that no frame has applied yet: the call wins. `engine_time::simulatedThisFrame` is cleared by `begin_frame`
and set at frame step 7 when the simulation branch runs (`RUNNING`, a `STEP_ONCE` frame or forced fixed steps), also at
a scale of 0.

#### Swapchain resizes

The pump never resizes: `handle_window_event` records the newest non-zero size a `framebuffer_resized_event`
brought, so a pump with several sizes gives one resize. Layers see the event during the pump, before the swapchain is
resized; nothing renders in between. Right after the pump `apply_pending_resize` resizes once:

1. To the size the events brought, when they brought one. It replaces any retry an earlier frame queued; a different
   size starts a new failure count, so during a drag each size may fail once without ending the process, while an
   event of the queued size is that retry and keeps its count.
2. Otherwise to the size an earlier frame queued. A size queued in this frame waits for the next one: a retry in the
   frame that failed would meet the same state.

The resize goes through `renderer::resize_swapchain` when a renderer exists, because the renderer must drop its
framebuffers over the back buffers first, and through `swapchain::resize` otherwise. A failure logs a WARN and queues
the same size for the next frame, after that frame's pump; a second failure in a row of that size logs an ERROR and
quits with `RUNTIME_FAILURE`. A success clears the count.

The swapchain can also ask for a resize itself. After a successful `render_frame`, a renderer whose acquire or present
was refused with `rhi_error::OUT_OF_DATE` reports `render_stats::swapchainOutOfDate`, and `queue_out_of_date_resize`
queues a resize to the window's `framebuffer_size()` for the next frame: a Vulkan surface can go out of date at the
same size (a display-mode or output change), when no resize event would ever come and every later acquire would fail.
Nothing is queued without a window, at 0 x 0 (a minimised window, which the resize events leave alone too) or when a
resize is already queued. A failure of that resize counts toward the same two-failure quit, and so does a resize the
swapchain refuses as `OUT_OF_DATE` (a Vulkan surface that is 0 x 0 at that moment).

#### Close requests

A close request is decided inside the event pump (`frame_loop::pump_events`), before the rest of the frame runs:

1. For each pumped event, a `close_event` goes to `frame_loop::handle_close_request` before `handle_window_event`,
   `layer_stack::dispatch_event` and `input::apply` see it. That function asks
   [`layer_stack::dispatch_close_request`](engine/layer-stack/layer-stack.md), which calls
   [`layer::on_close_request`](engine/layer/layer.md) top-down, overlays first, skips layers already queued for
   removal, and stops at the first layer that returns `true`.
2. A layer kept the window open: the loop calls `window::cancel_close()`, requests no quit, and skips the
   `close_event` with `continue`, so no `on_event`, window handler or input state sees it.
3. No layer kept it open: the loop calls `application::request_quit(exit_code::OK)`, and the event continues
   through the normal dispatch, where a pushed `game_layer` counts it and requests the same quit.
4. After `input::end_frame`, a window that still reports `window::should_close()` without a `close_event` in this
   pump (a `window::request_close()` from code) is asked about the same way, once per pump.

The default `on_close_request` returns `false`, so a runtime without such a layer quits with `exit_code::OK`
exactly as before the hook existed. The editor's UI layer overrides it to show the unsaved-changes prompt. Because
`cancel_close()` clears `should_close()`, a withdrawn request is not asked about again in the next frame. The
`dispatch_close_request` loop marks the stack as iterating, so a push or pop requested from inside the hook is
deferred to `layer_stack::apply_pending` like any other.

### Subsystem adapters

| Adapter | Creates | Owns per frame |
|---|---|---|
| `platform_subsystem` | the window (`glfw` or `null`) and the `input` | the event pump, `skip_next_mouse_delta` after a cursor-mode change |
| `rhi_subsystem` | the device (`AUTO` tries the platform default then the other compiled backend), the swapchain (not headless; `RGBA8_UNORM` for the editor and the runtime alike: `swapchain_format()`, which takes no argument), the shader library | nothing per frame; the frame loop resizes the swapchain ([Swapchain resizes](#swapchain-resizes)) |
| `assets_subsystem` | importer registry, `asset_manager`, `asset_database` (development) or `pack_reader` (cooked), the file watcher and `hot_reload_controller` when `assets_settings::hotReload` is set (off in `headless_defaults()`: the watcher's stat pass allocates on a job thread) | `begin_frame` (manager begin + update + hot reload), `end_frame` |
| `ecs_subsystem` | `component_registry`, `world`, `scheduler` | nothing per frame; the scheduler runs the phases |
| `scene_subsystem` | `scene_manager` and the layer names from the project file | Registers the scene systems and sets transform interpolation from `time.interpolatePhysics`. `application` loads the startup scene. |
| `audio_subsystem` | `audio_engine` (`engine::audio_config` mapped field by field onto `audio::audio_settings`, `NULL_DEVICE` -> null backend) | registers the audio components and `engine.audio_sync` (SYNC) / `engine.audio_finish_one_shots` (FRAME_END); owns the component voices through an `entity -> voice_id` record and releases each when it ends, is replaced by a `PLAY` or loses its component (a `REMOVED` observer on `audio_source`), and resets a component whose handle names a voice its entity does not own |
| `physics_subsystem` | `physics_world` from `physics::physics_settings::from_json(project.physics, extensions.physics_layers)`; `engine::physics_config` supplies `enabled`, and `gravity` / `maxBodies` when the section does not name them | attaches the world, registers the physics systems and asset types, forwards `RELOADED`, and after a scene unload (`on_before_unload`) runs `collect_shapes()` at the next `end_frame` |
| `renderer_subsystem` | `renderer`, `debug_draw` | registers the renderer components; adds `engine.render_bounds` (SYNC, main thread, runs while paused) with or without a renderer, so the null device and rendering disabled have it too: it adds or rewrites `local_bounds` from the loaded mesh asset's bounds, removes them while the mesh is null, unloaded or has no valid bounds, and once the mesh renderer goes removes only the bounds it wrote itself (another writer's stay; it remembers the entities it wrote and sweeps dead or bare entries before it queues the frame's adds, which land at the end of the system's stage, so bounds it queued this frame stay its own); adds `engine.render_sync` / `engine.render_extract` only when a renderer exists; drives `upload_*` / `release_*` from asset events, converts `model_asset` to prefabs; extracts active Post Process Volumes as `render_scene::regions` in blend order ([Local Post-Processing](renderer/guides/rendering-a-frame.md#local-post-processing)); submits camera views only for a runtime with a swapchain (`presents_cameras`) and gives the editor's renderer a back-buffer clear (`default_back_buffer_clear`) |
| `ui_subsystem` | the game's `ui::ui_runtime` (`engine_context::ui`) with the `ui.text` budgets, the UI asset types; in a project with `ui.registry` it is the application's `ui_event_router` unless a host installed one first | `engine.ui_publish` and `engine.ui_update` (SYNC, also while paused, before `engine.render_sync`), and with a renderer `engine.ui_extract` (EXTRACT); in a runtime `post_startup` starts the game UI, in the editor Play and Stop do ([The game UI subsystem](engine/guides/running-the-engine.md#the-game-ui-subsystem)) |
| `scripting_subsystem` | `script_runtime` over the .NET host or the null host, `hot_reload_controller` | `initialise` + `load_game_assembly` in `post_startup` (after the bindings filled the table), the seven scripting
systems (`scripting.ui_dispatch` among them); on `on_before_unload` destroys the script instances of the unloading subtrees (`destroy_entities`), and every instance (`destroy_all`) only when `scene_manager::unload_leaves_nothing_alive` says no entity survives |
| `modules_subsystem` | `module_manager` with the three consumers, the manifest-only static modules, the project's manifests and search paths | nothing per frame: queued requests apply in `application::run_frame` before the frame ([The frame loop](#the-frame-loop)), and the shutdown's `unload_all` holds the component registry too; `allowSharedLibraries` for a windowed host or a headless host with a project; an `EDITOR` host with a project shadow-copies binaries into `<project>/.conjure/module_cache`; the folder is shared and numbered from 1, so on Windows only one editor per project can load a native game module (a second editor's copy over the locked binary is `BINARY_COPY_FAILED`) |

The renderer and audio component types are registered whenever the libraries are compiled, even with rendering
or audio disabled, so a headless server still loads scenes that carry them.

### Module consumers and services

`ecs_module_consumer` turns `ecs::component_type_desc` / `system_extension_desc` records into `register_described` and
`scheduler::add_system` calls, counts live uses and strips instances on unload (ids stay stable per name, a layout
change is refused at `validate()`). `validate()` also returns `REGISTRATION_CONFLICT` for a system whose name its
phase already holds in the scheduler (`scheduler::find_system`) or that the module registers twice in one phase
. The check sees only the systems added before the module loads: the engine adds
its own at startup step 18, after the startup modules (step 15), so a startup module can still take an engine
system's name, and the engine's later `add_system` is then the one refused with `NAME_CONFLICT` (an `ERROR` in the
log; the scene, physics and scripting registrations stop at their first refused system, so the systems after it
are missing too; startup continues). A system record's `reads` / `writes` name lists become the system's
`resolveAccess` hook, which the scheduler calls when the system is added and again whenever the registry has
gained component types, so a system may name a component of an optional
dependency: `attach()` logs one `WARN` per name that is still unknown once the module's own components are
registered (`... module 'm': system 's' names component 'c' (reads[0]), which is not registered ...`, the name
printed as `#<hash>` when the module never interned it), the module loads, and the access is added when a
component of that name is registered. A misspelt name stays a warning and the system keeps running without that
access, so treat the warning as a defect unless the name belongs to a module that is not loaded.
When a detach strips a module's component types that are not trivially copyable, `ecs_module_consumer` also calls the
archive-release hook the modules subsystem installs, which has the asset manager release the cached archives holding
values of those types (`asset_manager::release_component_values`, with the reason `MODULE_CHANGE`, or `SHUTDOWN` while
the engine stops): [Component values in cached
assets](modules/guides/loading-and-managing.md#component-values-in-cached-assets).
`assets_module_consumer` validates importer and asset-type records and mounts module content as
`modules://<name>/` (`module_content_file_system`); `scripting_module_consumer` records a module's managed
assemblies (appending them to the game load context is section 12); the scripting subsystem clears its runtime
pointer (`set_runtime(nullptr)`) before it destroys the runtime, so a later managed reload is a no-op instead of a
use-after-free. Services a module entry may require: `engine::engine_context`, `engine::application` (during step
15 only); `ecs::world`, `assets::asset_database` and `scene::scene_manager` are reached through the context.

### Configuration, project and command line

`application_desc::from_command_line` parses the arguments and calls `from_options`. This applies headless
defaults, project settings, and the remaining flags to the base `engine_config`, then calls `validate()`.

`--project` accepts a source `.cnjr` file, an exported `project.json`, or a folder. For a folder,
`project::locate` prefers a single `.cnjr` and lists the choices if several exist. `project::load`
accepts `project.json` only for cooked games. For an older source project, it suggests a `.cnjr` name.

`project::apply_to` leaves jobs, memory, pacing, and logging to the host. In headless mode it also
preserves the null backends, window size, and disabled scripting and asset hot reload. Use
`--headless --scripting` to run C# without a window. Combining `--scripting` and `--no-scripting`
gives `BAD_ARGUMENTS`. If headless mode leaves scripts off in a game that enables scripting and names
an assembly, `scripting_subsystem` logs the flag to use. In a build without the scripting module,
`application` warns when `asks_for_missing_scripting_module` detects a request for scripts.

`project` parses schema version 1 with snake_case keys, keeps unknown top-level keys in `extensions` (never over a
member `extensions` already has), writes every float as the shortest decimal that reads back as the same `f32`,
converts `fixed_hz` to a delta, stores the raw `physics` section for `physics::physics_settings::from_json` and
resolves relative paths against the root; `module_manifests()` lists the game module and every
`<search path>/*/module.json`. `--jobs <n|auto>` maps to `jobs_settings::workerCount` (0 = inline, `AUTO_WORKER_COUNT`
otherwise); unknown flags are returned in `unrecognisedArguments` for the executable. A value token starting with `--`
is a missing value, the last `--audio` wins, and `--rhi <real backend>` with `--headless` only warns (a headless run
renders on the null device).

### Export pipeline

`export_pipeline::run` performs the export synchronously. A host can spread the work over frames
with `begin()` and `export_run::advance()`. `export_report::steps` and `skippedSteps` distinguish
the steps that did work from those that had nothing to do.

1. Build the game's C++ add-ons in Distribution, if it has any to build, unless `buildNativeModule` is false.
2. Cook the assets into `cooked/content.cpak` and write the manifest.
3. Prepare `managed/` for scripted games. Use the prebuilt SDK if supplied, otherwise publish the
   bootstrap project. Build the game scripts and leave out assembly XML documentation.
4. Export the module layout with `module_manager::export_layout`.
5. Copy the requested runtime files and shaders. The player takes its name from `game_file_stem`
   applied to the game name, with `.exe` on Windows. `export_report::runtimeFile` gives the resulting
   filename. It is empty when no player was copied.
6. Write `project.json` with `cooked` set to `true`. Finish any requested startup check before moving
   the staged files into place.

`export_settings::checkStartup` defaults to `false` in C++. The editor command `project.export`
requests it by default. The check starts the staged player headless for 60 frames, with `--scripting`
if the exported game enables scripts. A pass requires a clean exit and a complete report confirming
the frames and the expected scene and script states. Inspect `export_report::startupCheck` for the
outcome, or `export_run::startup_check()` when the export failed and gave no report. With no player the
status is `noPlayer`. A staged program path too long for Windows gives `skipped` and a warning.

A failed check normally stops publication. In polling mode a host with an `export_review` can ask
whether to keep or discard the staged game. The pipeline rejects a source project folder, the assets
root and its descendants, and a loaded module's content tree as destinations. Replacing an earlier
export needs permission. See [Exporting into the same folder
again](engine/guides/export-and-diagnostics.md#exporting-into-the-same-folder-again).

`tests/runtime/test_runtime_boot.cpp` and `tests/downloaded/test_export_roundtrip.cpp` prove the round trip. The second
(label `downloaded`, tagged `[slow]`) exports the staged `samples/feature_test`, checks that both roots (the startup
scene and `sub_scene`) were cooked and boots the exported runtime headless for 60 frames; the CI Development export
smoke exports and boots `feature_test` with `--scripting`.

Step 5 also ships the Visual C++ runtime: `copy_msvc_runtime_libraries` in `export_pipeline.cpp` copies every
`vcruntime140*.dll` and `msvcp140*.dll` that lies directly in the distribution directory (regular files only, no
subfolders), matching the names on their native characters without regard to ASCII case and listing them in
`export_report::copiedFiles` in byte order. The files get there through `runtime/CMakeLists.txt`, which copies the
toolchain's redistributable ones next to `conjure_runtime` in an MSVC Distribution build (🛠 Handbook:
[Runtime](runtime.md) section 4). The debug runtime (a `d` directly after the `140` or at the end of the name) is
not copied: it must not be redistributed, so it stays behind and one warning names it. The copy runs on every
platform, so `tests/engine/test_export.cpp` covers it with fake DLLs everywhere; only the warning for a directory
without a library to copy is limited to a pipeline built against Microsoft's standard library and its DLL runtime
(`CONJURE_PLATFORM_WINDOWS && CONJURE_STDLIB_MSVC` and the `ABI_RUNTIME_DYNAMIC_CRT` bit of
`modules::ABI_SIGNATURE_RUNTIME_FLAGS`; a static-runtime build imports none).

Step 5 ships the licence notices too: `THIRD_PARTY_NOTICES.txt` (`export_pipeline::NOTICES_FILE_NAME`) is
copied from the distribution directory after the runtime libraries, byte for byte. The build writes it there
(`cmake/ConjureNotices.cmake`, 🛠 Handbook: [Runtime](runtime.md) section 4). A directory without the file, or with a
folder of that name, is exported with one warning in `export_report::warnings`; an export that copies no runtime says
nothing, because it places no engine binary in the folder. `tests/engine/test_export.cpp` holds the copy, the
warning and the failure on a folder in the output; `notices.up_to_date` and `notices.tool` are registered in
`tests/engine/CMakeLists.txt` (🛠 Handbook: [Setup and First Run](../getting-started/setup-and-first-run.md) section 11).

### Failure handling

An invalid configuration fails `initialise()` before anything is created; a subsystem failure unwinds in reverse; a
failed swapchain resize is retried once, in the next frame after its pump, and a second failure of the same size
quits with `RUNTIME_FAILURE` ([Swapchain resizes](#swapchain-resizes)); `render_frame` device loss (`DEVICE_LOST`
from the renderer, including a loss during its wait for a free frame, or a renderer already lost) logs, calls
`on_device_lost()` and quits with `DEVICE_LOST`; any other `render_frame` error is logged once per distinct message
and three consecutive failures quit with `RUNTIME_FAILURE` (`application::inject_render_failure(error, frames)`
drives it in tests, `rhi::device::simulate_device_loss()` the loss); the spiral-of-death guard drops the leftover
fixed time with one WARN per interval; frame-arena overflow falls back to the heap and counts; a missing .NET runtime
is fatal when `scripting.required`, else a WARN; a required module that does not load is `MODULE_LOAD_FAILED`.

### Open items

`engine/src/engine/README.md` records these too: the prefab churn of `test_prefab_spawn_destroy` costs 20 blocks per
frame in Development (`prefab::instantiate_many`), outside this module; off-screen rendering without a
swapchain (`validate()` refuses a real backend headless, `renderer_subsystem` drops swapchain views) is one task
shared with the renderer; `script_runtime` has no entry point for the assemblies `scripting_module_consumer`
records; `ecs::world`, `asset_database`, and
`scene_manager` are not module services because the service tag lives in `modules`; the Debug allocation-epoch
check is not implemented; and there is no empty-frame benchmark yet.

### Related

- README: `engine/src/engine/README.md`
- C++ guide: [Engine: the application and the frame](engine/guides/index.md)
- 🛠 Handbook: [Architecture](../architecture-and-design/architecture.md), [Bindings module](bindings.md), [Editor Architecture](../editor/editor.md), [Runtime](runtime.md), [Testing and Benchmarks](../development/testing-and-benchmarks.md)
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
Everything the engine does itself happens on the main thread: the pump, the phases, the layer hooks, `render_frame`, the
resize. The scheduler fans `PARALLEL` systems over `core::jobs` and the main thread executes jobs while it waits. A
steady-state frame allocates nothing in Development, inline or with workers (the `engine.full_frame_10k_*` gates), and
the empty frame allocates nothing in a Debug test executable either (`test_hierarchy_propagation`, `test_ui_subsystem`),
where MSVC's debug iterators would count any local vector: the asset manager swaps two completion buffers it keeps,
the main-thread queues are drained only when they hold a task, `layer_stack::apply_pending` returns early when nothing
is queued, the extraction keeps its camera list as a member and sorts it without `std::stable_sort`'s buffer, and the
asset watcher is opt-in (`engine/src/engine/README.md` "Allocation-free frames"). Separately, the asset manager keeps
its finalise list in order without a sort, so frames that wait on a dependency allocate nothing either.
`post_to_main_thread()` is the one thread-safe entry: tasks run at frame step 4, a task posted during the drain waits a
frame. `modules_subsystem` gives the module manager's refusal hook its application as the user pointer, so the manager
asks the engine that owns it whether a frame is running. No render thread exists in v1.
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
- `engine_subsystem`: executables add adapters with `application::add_subsystem()` before `initialise()` (the
  bindings' `scripting_bindings_subsystem` is the reference implementation). A module cannot add one yet: the
  subsystem never starts and the module fails to load (issue #351).
- `layer`: `push_layer` / `push_overlay` on the layer stack, applied at frame boundaries once running.
- Module records consumed here: `ecs::component_type_desc`, `ecs::system_extension_desc`,
  `assets::importer_extension_desc`, `assets::asset_type_extension_desc`, managed assembly paths.
- `check_registry` for self-verifying content; `engine_context` as the service table every binding and editor
  command reaches the engine through.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/engine/` (`conjure_engine_tests`, label `engine`) mirrors the public headers one to one and adds the
topic files of the engine loop (`test_startup_order`, `test_phase_order`, `test_frame_pacer`, `test_main_thread_queue`,
`test_application_headless`, `test_render_transform`, `test_render_failure`) plus one file per adapter with
behaviour of its own and the module consumers. `engine_test_support.h` provides `headless_config()` /
`inline_config()`, probe subsystems and layers that record their calls, `write_project` and the phase probes.

The application builds no swapchain on the null window, so `test_render_failure.cpp` drives `frame_loop` over
services of its own (an initialised headless application plus a null window, the null device, a null swapchain and
a renderer presenting to it) for the swapchain cases. A second renderer that drew a swapchain view holds a back
buffer, and the null swapchain refuses to resize while one is referenced, so a resize really fails: the cases cover
the retry in the next frame, the quit on a second failure, a newer size replacing the retry with a retry of its own,
an event of the retry's own size counting toward the quit, and the resize that answers an injected
`null_fault::ACQUIRE_OUT_OF_DATE`. `test_engine_time.cpp` checks that a fixed step adds the unscaled fixed delta and
that `fixedTime` keeps pace with `time` at half speed; `test_application.cpp` checks forced frames at time scales of
0, one half (the carried half step) and 2 (twice the steps, uncapped), and `fixed_steps_pending()`.
The cross-module scenarios (600 headless frames, the physics stack, determinism at 0 / 2 / 8 workers, physics
interpolation, project boot, render failure) live in `tests/integration/` over `conjure::testing::headless_engine`;
the export round trip needs the downloaded assets of `samples/feature_test`, so it lives in `tests/downloaded/`;
`tests/benchmarks/bench_full_frame_10k.cpp` holds the 10,000-entity frame scenarios.

```
python tools/build.py --build-dir build/mod_engine --target conjure_engine_tests --test -R engine
```
<!-- doc-content:testing:end -->

<!-- doc-legacy-anchors:start -->
<a id="1-shape-of-the-module"></a>
<a id="10-extension-points"></a>
<a id="11-tests"></a>
<a id="12-open-items"></a>
<a id="2-startup-and-shutdown"></a>
<a id="3-the-frame-loop"></a>
<a id="4-subsystem-adapters"></a>
<a id="5-module-consumers-and-services"></a>
<a id="6-configuration-project-and-command-line"></a>
<a id="7-export-pipeline"></a>
<a id="8-threading-model"></a>
<a id="9-failure-handling"></a>
<a id="engine-module"></a>
<!-- doc-legacy-anchors:end -->
