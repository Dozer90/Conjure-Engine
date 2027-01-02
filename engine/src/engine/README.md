# conjure_engine

The application and frame loop (`docs/design/06_engine_loop.md`, `ARCHITECTURE.md` 2.3/3/8/9): one object
that owns every module object, starts them in the documented order with reverse unwind on failure, runs the
exact frame sequence of 06 3.1 over the ECS scheduler phases and exposes the `engine_context` service table.
Headless is configuration, not a code path (D8): tests, servers, the editor's step button and the runtime all
go through `application::step_frame()`.

## Layout

| Area | Files | Design |
|---|---|---|
| Public types | `application`, `application_desc`, `command_line`, `engine_config`, `project`, `engine_context`, `engine_subsystem`, `layer`, `layer_stack`, `game_layer`, `imgui_layer` (editor), `debug_overlay_layer` (non-Distribution), `engine_time`, `fixed_step_clock`, `frame_memory`, `frame_stats`, `engine_phase`, `engine_error`, `exit_code`, `engine_version`, `export`, `diagnostics/check_registry`, `ui_event_router` (with `ui_capture_flags` and `game_ui_surface`) | 06 2, 4; 19 4.2 |
| Frame loop | `frame_loop.{h,cpp}` (steps 1-16 of 06 3.1, the failure rules of 06 6), `frame_pacer.{h,cpp}` (06 3.3), `main_thread_queue.{h,cpp}` | 06 3.1, 3.3, 6 |
| Services | `engine_services.h` (every module object as a `unique_ptr`, declared in startup order) | 06 5 |
| Subsystem adapters | `subsystems/{platform,rhi,assets,ecs,scene,audio,physics,renderer,ui,scripting,modules}_subsystem.{h,cpp}`, `subsystems/renderer_components.h`, `subsystems/audio_components.h` (the `CONJURE_COMPONENT` names of the renderer and audio components, R7), `subsystems/model_prefab_converter.{h,cpp}` | 06 2.9, 3.4; 09 section 3; 19 4.1, 17.3 |
| Module consumers | `module_consumers/{ecs,assets,scripting}_module_consumer.{h,cpp}`, `module_consumers/module_content_file_system.{h,cpp}` (`modules://<name>/`, R24), `builtin_modules.{h,cpp}` (manifest-only static modules, R18) | 07 D3/D6/4.1/9 |
| Export | `export_pipeline.cpp`, `export_commands.{h,cpp}` (the dotnet command lines of step 3), `export_folder.{h,cpp}` (the folder an export is written to, its move into the chosen one, the undo and the repair), `export_script_assets.{h,cpp}` (the assets script fields name, as the cook's `extendRoots`), `export_font_use.{h,cpp}` (the fonts the project file adds to the cook, and why each font is in it) | 06 3.6, R21, R39 |

## Startup and frame

`application::initialise()` runs the twenty steps of 06 3.4: log sinks, `validate()`, the job system, frame
memory, the vfs mounts (`project://`, `assets://`, `engine://`, `cooked://`; `modules://` joins at step 15, and the
content folder of each loaded module is also in the asset database's `modules` mount, `engine_services::moduleSources`,
which can write `.meta` files for content inside the project and create missing ones for a linked plugin),
then the adapters in the order platform, rhi, assets, ecs, scene, audio, physics, renderer, ui, scripting,
modules (step 15; a module that hands the engine a subsystem through the `application` service fails to load, since
the engine cannot yet destroy it before the module's library unloads, issue #351), the user-added subsystems (step
16), every `post_startup` (the asset scan happens here, R33), every
`register_systems` + `scheduler::finalise()`, the layers' `on_attach` and the startup scene. `register_systems`
returns a result: a subsystem that cannot add a system stops startup with `SCHEDULER_CONFLICT` naming it, and when
the scheduler refused a name a startup module took first the error also names that module and the system (found
through `scheduler::find_system` and `ecs_module_consumer::module_of_system`; code sweep F078, #215). A failure shuts
the started adapters down in reverse (detaching the layers first when step 20 failed) and the object stays
reusable (state `CREATED`). `shutdown()` is idempotent and follows 06 3.5: `jobs.wait_idle()`,
`device.wait_idle()`, `scene_manager::unload_all()`, `asset_manager::collect()`, layers, adapters in reverse,
core. The main-thread tasks nobody ran, the application's own and those in core's process-wide queue
(`core::jobs::post_to_main_thread`), are dropped on the way, at three points: once the layers are detached and
before the collect that follows them, so an asset handle a task held is released while that collect can still free
the asset; each time a module is about to unload while the subsystems stop, for what a subsystem or the module
itself posted meanwhile (the application listens for `modules::module_unloading_event`, which comes after the
module's `onDeactivating` and before its binary closes); and in `stop_core()` after `jobs.stop()`. Each drop goes on
until both queues are empty, so a task that a dropped one posts as it is destroyed goes too. What a task holds is
therefore destroyed while the module its code or data may come from is still loaded, and a task one session left
never runs in the next application of the same process, which is what the editor's `project.open` starts (code
sweep F582). A failed start drops them the same way, and so does the failed step's own clean-up: when the modules
step fails, it unloads the modules that did load.

In a running session a module's shared library also closes, on an unload or a full reload (a rebuilt plugin), and the
frames go on. A task queued by the module's code would then be run
by the next frame inside a closed library. From the start of the subsystems the application therefore listens for
`modules::module_binary_closing_event` and drops, from both queues, exactly the tasks whose code lives in the
closing library; every other task stays queued (issue #354). A task is recognised by an address: the function for
a plain function pointer, else the callable's type information, which the compiler emits beside a lambda's or a
functor's code, and `module_manager::binary_contains` says whether the library holds it. A managed-only reload
closes no library and drops nothing. Not recognised, and left queued: a task made of engine code that holds a
callback of the module (engine code that takes a module's callback must not let it outlive the module), and on
Linux a callable type that the engine defines too, such as the same `std::bind` instantiation, whose type
information the loader merges.

Runtime components (`docs/design/19_ui_system.md` 12.1.15) load at the end of `start_core()`, after the mounts and
before step 8 registers any asset type. `runtime_components.h` holds the table the engine loads itself (one row:
`freetype`, library `conjure_freetype`), which export step 5 reads too. A cooked game loads exactly the rows its
`project.json` lists, from the listed file below the exported folder, after `core::runtime_loading::admit`; one that
does not load stops startup naming the component and the file. Any other run loads every row from the executable's
directory and logs one ERROR for a missing or refused one, then goes on. FreeType installs through
`text::install_freetype_component`, which checks the library's identity. The rasteriser is process-wide, so the
component is held per process: the first application that needs it loads it, later ones count themselves in, and
the last to stop calls `text::uninstall_glyph_rasteriser()` and then unloads the library. That runs in `stop_core()`,
after the subsystems (and with them the UI's glyph pool) have stopped. A cooked application started while another
holds the component uses that one and does not load its own listed file. Only a holder's UI glyph pool takes the
rasteriser (`engine_services::holdsFreetype` sets `glyph_pool_desc::installedRasteriser`): an application that holds
none (a cooked game that lists no component, or a run whose own load failed) never calls into a library that another
application's stop unloads, and its DYNAMIC text draws nothing.

The asset database is built over the project file system with the `assets_root` directory as its `assets` mount when
that root lies inside the project; an absolute or parent-relative root is built over the dedicated native file system
`start_core()` mounts as `assets://` (so the vfs and the database agree), and the import cache (`.conjure/cache`) then
lives under that root. The database never takes the cache's files for sources, nor anything else in a folder
`.conjure` at the root of a mount (`asset_database::is_editor_path`): the scan and hot reload skip them, so the cache
inside such a root, or the undo history of a project whose assets folder is the project folder, is not scanned as assets.
For a project without hot reload the asset manager asks the database to save a reimport request when a cache read
finds a damaged payload. This includes blocking startup loads. The next start can then repair the source through
the ordinary eager or deferred import pass. A cooked game has no such hook.

Module content that resolves inside the project is writable, including through a folder link. A plugin folder
linked from the project to an outside folder can create missing sidecars for content inside that folder and
add part ids on the first successful import. Other outside content stays indexed read-only, including a linked
plugin's content that points to another outside folder. Its ids are reserved at scan time. The module's own
view stays read-only.

`--scene` / `startupSceneOverride` is relative to the assets root unless it is already scheme-qualified
(`assets://scenes/x.scene.json`), which is used as given.

Scripting in a headless run is opt-in (06 D12, code sweep F075). `headless_defaults()` has `scripting.enabled`
false, `application_desc::from_options` copies that with the other headless defaults when `--headless` is given and
`project::apply_to` does not copy the project's value under `headless`, so `conjure_runtime --headless` boots a
scripted project without .NET. `--scripting` (`command_line_options::scripting`) sets `scripting.enabled = true`
in `apply_command_line`, after the project, so it wins over both; `noScripting` is applied after it, and
`parse_command_line` refuses the two flags together. `scripting_subsystem::startup` logs one INFO line when
scripting is off; `headless_holds_scripts_back(config, project)` picks the wording that names `--scripting` for a
headless, non-editor run of a project that has scripts to run: one that enables scripting and names a game
assembly (`names_game_scripts`, `scripting_request.h`). A project file without a `scripting` section enables
scripting by default and gets the plain line. The configuration does not record which flag was given, so
`--headless --no-scripting` on a scripted project gets the hint too. A build without `CONJURE_WITH_SCRIPTING` has
no scripting subsystem, so `application::start_subsystems` speaks for it: one WARN (`this build has no scripting
module`) when `asks_for_missing_scripting_module(config)` is true, which is scripting enabled together with a
headless run outside the editor (`--scripting`) or a game assembly. `scripting_request.{h,cpp}` is compiled in
every build, so both predicates are tested everywhere; the WARN itself only where the module is absent.

`engine_config::physics` and `engine_config::audio` are `physics_config` and `audio_config` (06 D13, code sweep
F626), not `*_settings` like the other nine sections: `physics_subsystem` and `audio_subsystem` turn them into
`physics::physics_settings` and `audio::audio_settings`, and the engine sections no longer share those names.
`audio_config::speedOfSound` repeats `audio::DEFAULT_SPEED_OF_SOUND` as a literal because `engine_config.h` also
builds without the audio module; `tests/engine/test_engine_config.cpp` holds the two together.

The polling file watcher and the `assets::hot_reload_controller` watch the project's sources when
`assets_settings::hotReload` is set. With asset imports off, a trusted windowed editor with scripting enabled
still uses this watcher for C# sources alone. This keeps the script list current for Play and for enabling
automatic compilation. Distribution and cooked projects have no watcher.
`headless_defaults()` turns off asset hot reload. `application_desc::from_options`
copies that switch with the other headless defaults when `--headless` is given (so `conjure_runtime --headless`
and the editor's `--headless` / `--offscreen` modes are covered, not only configurations built from
`headless_defaults()` directly) and `project::apply_to` leaves it off under `headless`, so a headless frame never
schedules the watcher's 500 ms stat pass on a job thread. Schema 1 reserves the top-level `"assets"` section for
these settings: a project file that used the key for its own data is no longer preserved in `extensions`, and
unknown members of the section are dropped on `save()` like those of every other section.

`assets_settings::deferStartupImports` (off everywhere; a host sets it in code, the project file cannot) shortens the
start of a project with many new or changed sources (code sweep F732). `post_startup` still scans, then lists the stale
sources in the database and imports only the startup scene and what it uses, round by round, since the dependencies of a
new source are known once it is imported. The rest is the host's to import between its frames with
`asset_database::import_deferred`; the engine never does it. The asset manager's load hook imports what a load needs
before its turn, so no load from native code finds an asset missing because its import was put off. `AssetRef.Load()` in
a script refuses an asset without a type before the manager hears of it, so the host runs no script until the list is
done. Closing early saves what was done, and the next start lists the rest again.

Module load, unload and reload requests apply in `application::run_frame` before the frame opens
(`module_manager::apply_pending`, code sweep A14-1), not in the modules subsystem's `begin_frame`. The component
registry is held across them (`hold_for_redefinition`, A14-3); while it cannot be held (an off-thread reader is
open) the requests wait for the next frame. The modules subsystem's shutdown holds it across `unload_all` too.

`frame_loop::run_frame()` is 06 3.1 verbatim. The scheduler receives one `ecs::frame_info` per phase built by
`make_frame_info(engine_time)`; `inFixedStep` is true only inside FIXED_UPDATE / PHYSICS_STEP / FIXED_END.
`begin_frame` returns the same double it adds to `time` for the fixed clock. Using the float `deltaTime` here
would accumulate its rounding error over long sessions. If the frame duration rounds to a whole number of steps
(such as 1/30 s at 60 Hz), the last step can finish early. The clock carries the difference and limits the total
lead to one millisecond.
At exactly 60 Hz that gives more than five hours of consecutive steps before a step waits for the next frame.
PAUSED runs UPDATE / LATE_UPDATE through `run_phase_filtered(RUNS_WHILE_PAUSED)`; STEP_ONCE and
`step_fixed(n)` leave the mode PAUSED afterwards (R13). A `step_fixed` request runs even while PAUSED, so
`cancel_fixed_steps()` drops one the next frame has not consumed (the editor's `play.stop`), and
`fixed_steps_pending()` says whether the request still waits for its frame. A forced frame honours the time scale
(code sweep F146): its unscaled delta is n fixed steps, it runs
`floor(n * timeScale + carry)` fixed steps without the accumulator's per-frame step cap and carries the fraction of a step to the next
forced frame (`interpolationAlpha` shows it), so at a time scale of zero it advances nothing. Above a scale of one
the count stops at the larger of n and `MAX_SCALED_FIXED_STEPS` (100000, play.step's bound; exit sweep ES2): a game's
huge `Time.TimeScale` cannot turn one Step into billions of steps, and a frame cut short there drops the rest and the
carried fraction, sets `droppedFixedTime` and logs one WARN. A fixed step adds the
unscaled `fixedDeltaTime` to `fixedTime`, which therefore keeps pace with `time` at any scale while RUNNING and
across a run of forced frames; PAUSED frames still advance `time` and not `fixedTime`. `frame_info` carries
`fixedStepIndex`, the running step's index inside a fixed phase, and the scripting systems copy it and the step's
delta into the frame block before each script phase, so `Time.FixedStepIndex` and `Time.DeltaTime` describe the
running fixed step inside `OnFixedUpdate` (code sweep F459). A contact callback's `Time.PhysicsSeconds`
uses the step end copied from physics, including the sampled step for a continuing trigger. Other
calls use the completed step count from the frame block. EXTRACT runs only when a renderer exists.

The scripting subsystem collects button transitions from the published gameplay snapshot after routing and
injection. A running frame with no step keeps them for the next fixed script phase. Pause, zero time scale,
focus loss, and Play transitions clear waiting edges. An explicit Step can receive fresh input. A capped frame
delivers pending edges on its first actual step and never repeats them for dropped time.

A game's time scale (`docs/design/19_ui_system.md` 4.6, D37) goes through `application::request_time_scale`, which
`time_set_scale` and so C#'s `Time.TimeScale` call: the request waits until frame step 1 of the next frame, which
applies it before `begin_frame` reads the scale, so `engine_time` changes only between frames and the configured
scale (`engine_config::time.timeScale`) is left as it was. `set_time_scale` still writes both at once, and it drops
a request or restore no frame has applied yet, so the call made last wins (exit sweep ES3).
`restore_configured_time_scale()` requests the configured scale again; the editor's Play and Stop call it.
`engine_time::simulatedThisFrame` is cleared by `begin_frame` and set at frame step 7 when the simulation branch runs
(RUNNING, a STEP_ONCE frame, forced fixed steps), so a game UI clock can tell a stepped frame under PAUSED, which
the mode no longer shows by SYNC.

The first active Skylight by saved guid supplies the sun before the ordinary directional lights. Objects
without a guid follow in entity order. The extractor keeps the Environment picture available for when the
Skylight switches off, and skips the Skylight query while the switch count is zero. The directional
light uses the renderer's atmospheric transmission and the same 40-degree white balance as the sky.
The scene and editor previews remember their extra directional light warnings separately. Viewing a
model between two scene frames no longer repeats the scene warning.

Scripts can edit `Conjure.Components.Skylight` and rotate the object in one update. The extractor sees
the switches after the script phase has closed its queries. It limits a copy of the winning settings
and uses straight down for a non-finite or degenerate sun direction, including a direction taken from
a render pose alone. All cameras use the same result.

The renderer extracts the entity index and generation with each mesh and sprite. A selection queued by
the Scene panel can therefore distinguish an entity from one created later in the same slot.

`engine.sprite_animation` chooses each sprite's pose once in SYNC after the scripts, even without a view.
Every view extracts the same pose. Scripts read that completed result until the following SYNC.
Skipped clocks keep their place but their old sync number keeps a disabled sprite from reporting a pose.

`renderer_subsystem::register_systems` adds `engine.render_bounds` (SYNC, `MAIN_THREAD | RUNS_WHILE_PAUSED`) before
it looks at the renderer, so a headless run on the null device or with rendering disabled has it too (the bounds come
from the mesh asset, not the GPU); `engine.render_sync` and `engine.render_extract` follow only when a renderer
exists, and a build without `CONJURE_WITH_RENDERER` has none of the three. Every entity whose
`mesh_renderer_component` references a loaded mesh with valid bounds gets `scene::local_bounds` equal to them (model
space): added through the system's command buffer, rewritten in place when the reference or a hot reload changed
them. A null reference, a mesh not loaded yet (or any more), or one without valid bounds removes the component,
whoever wrote it. The system remembers the entities whose bounds it wrote (`mesh_bounds_state`, swept of dead entries
once it doubles past its size after the last sweep), so once the mesh renderer goes it removes only its own bounds;
those another writer (a script's `component_add`, an editor command) put on an entity without a mesh renderer stay.
Disabled and inactive entities are kept up to date; a steady state changes nothing, stamps no column and allocates
nothing beyond the growth of that set.
`test_renderer_subsystem.cpp` runs the cases on the null device and with rendering disabled.

`subsystems/line_system.cpp` extracts each enabled Line using its render pose. It keeps temporary script
points by entity until the component leaves or switches off. An empty override restores the saved path.
`subsystems/trail_system.cpp` samples movement at FIXED_END. EXTRACT uses the displayed pose for the
head and skips samples ahead of it. Disabling the component or object clears its history. Stopping
emission lets the existing strips fade.

`convert_model_to_prefab` in `conjure/engine/model_prefab.h` turns a model into a scene prefab with the
game's component registry. The archive borrows the registry. Each node keeps its name, including an empty
name, its local transform with signed scale, its mesh and material ids and its light.
Set `model_prefab_options::importCameras` to include cameras.
Several roots share one identity root named after the model. The builder orders children after parents
and rejects cycles. An empty model keeps a single placeholder root. See `docs/design/13_scene.md` 3.13.

`ui_subsystem` (`docs/design/19_ui_system.md` 4.1, 17.3) owns the game's `ui::ui_runtime`, published as
`engine_context::ui`. Its startup registers the UI asset types before the asset scan and, in a project with
`ui.registry` and no router a host installed first, installs the subsystem as the application's `ui_event_router`:
pointer moves are mapped from window coordinates into the surface's pixels (the `game_ui_surface` transform in
PICTURE mode, the game picture's size over the window's size in WINDOW mode). `post_startup` installs the image-metrics provider (the
renderer's loaded texture assets), the font provider (loaded font families, `ui.default_font` for the null id, the
tofu fallback while a family loads), the UI event queue as the script runtime's event source, and in a runtime creates
the registry's STARTUP instances before the startup scene, after loading the `ui.default_font` family, which it holds
resident while they exist (a family that does not load is one ERROR, and its text draws the tofu family), and with
`ui_project_settings::engineFontFallback` the engine font too, which the runtime then puts at the end of every font's
fallback chain (`ui_runtime::set_global_font_fallback`, the project file's `ui.engine_font_fallback`); the editor
creates them at Play
(`application::start_game_ui`, given the ui settings of the project it edits, which may have gained `ui.registry` or
a new `ui.default_font` since startup) and destroys them at Stop (`stop_game_ui`). `engine.ui_publish` and `engine.ui_update`
run in SYNC before `engine.render_sync` and `engine.audio_sync`, also paused; `engine.ui_extract` (EXTRACT, with a
renderer) uploads the glyph pool's dirty pages through `renderer_subsystem::upload_ui_glyph_page`, releases the textures
of the pages the pool gave back, takes the textures of
a RASTER or SDF font's pages from `ui_subsystem::font_page` (uploaded when the font loads or reloads, released when it is
replaced or unloaded, named by the payload's identity so that text never pairs one payload's places with another's pages)
and copies the GAME
paint into `render_scene::uiLists` with `gamePicture` set, onto the host's target, the headless off-screen target or
a windowed runtime's swapchain, never the editor's back buffer. Once the UI paints nothing one empty list clears the
picture, then none is extracted. The event queue maps each `ui::event_delivery` to a `conjure_ui_event_record`
(RELEASED for a gone instance's subscription, else PENDING; `call_id` 0) and only counts the statuses managed writes
back. `tests/engine/test_ui_subsystem.cpp` covers startup and its failures, routing and pointer scaling, the hidden
surface, the editor's picture and Play settings, the headless target on the software adapter, steady-frame
allocations, an unchanged `world_hash`, the event queue and the default font's startup load.

For a second display, submit a camera with `view_flags::GAME_UI` before SYNC. After the live UI update each
requested viewport gets independent geometry and glyph pages for the screens currently shown. EXTRACT uploads
their pages under no asset id, offsets clips and vertices into the viewport, and retires those textures at the
next extraction. The Game panel can stay hidden. No submitted display means no second layout or list.

A startup scene whose source no longer imports (`asset_record_status::IMPORT_FAILED`, the cache keeps the old
blob) is `STARTUP_SCENE_FAILED` for the runtime; the editor loads the cached copy. When the startup scene does not
load, the `STARTUP_SCENE_FAILED` error is kept in `application::startup_scene_failure()` until the next
`initialise()` (an editor engine starts over an empty world instead of failing; the editor's `--exec` output opens
with it as the event `warning {code: "STARTUP_SCENE_FAILED", message}`, `04_editor.md` D22). `physics_subsystem`
marks the shape cache on `scene_manager::on_before_unload` and calls `physics_world::collect_shapes()` at the next
`end_frame`, after the unload destroyed the bodies (14_physics.md). It forwards reloads and collision mesh
loads with their slot version to `physics_world::on_asset_reloaded`. This includes meshes that return after
an importer switch. A body built from the new version before event delivery keeps its contacts and sleep state.
`modules_subsystem` gives an `EDITOR` host
with a project shadow copies in `<project>/.conjure/module_cache` (07 D9); the runtime loads in place. The
folder is shared per project and numbered from 1, so on Windows only one editor per project can load a native
game module (open with the 07 D9 owner: a folder per editor instance). The scripting subsystem clears
`scripting_module_consumer`'s runtime pointer before it destroys the runtime.

How the window is presented (scene cameras to the swapchain, the back buffer cleared) follows
`engine_config::editor`; the swapchain format does not (04_editor.md 3.10 and 3.14; 02_renderer.md 3.1 and 3.11;
19_ui_system.md 13.3). Each choice is a static pure function that the tests call directly, since a swapchain needs a
real window:

- `rhi_subsystem::swapchain_format()`: `RGBA8_UNORM` for the editor and the runtime. UI colours (ImGui's and the
  game UI's) are display-referred, so on a UNORM back buffer they land as authored and blend in sRGB space, and the
  renderer encodes everything else it writes there: the scene is tonemapped into its `RGBA8_SRGB` intermediate and
  the blit's `ENCODE_SRGB=1` permutation encodes it into the back buffer (ImGui's per-draw texel flag does the same
  for its textures). A headless runtime's off-screen target (below) uses the same format. `rhi_subsystem::startup` sets
  it on the `swapchain_desc` and names the format in its INFO line. `test_rhi_subsystem.cpp` checks the value and
  that an editor started headless gets a device and no swapchain.
- `renderer_subsystem::presents_cameras(config, hasSwapchain)`: true only for a runtime with a swapchain, decided
  once at startup (`mPresentCameras`). The editor's panels cover its window, so a scene camera drawn into the back
  buffer would only show through the gaps between them; the editor draws the scene into render targets of its own
  (`renderer::submit_view`). Without a swapchain the views would have nowhere to go unless the headless runtime has
  the off-screen target below. Only the camera chosen by `find_main_camera` draws the game picture. Even without a
  destination, `render_extract_stats::views` counts all eligible main cameras, or all eligible cameras if none is
  marked main. The renderer reports the actual number of views drawn in `render_stats::viewsRendered`.
- Extraction turns every active Post Process Volume with an enabled setting into one `render_scene::regions` entry from
  its interpolated pose, lowest priority first. Equal priorities end with the lowest scene guid, then the lowest entity
  index. Observers count the volumes, so a world without one skips the query. The order of the frame before is checked in
  one pass and sorted only when it changed. A view with `matchGameExposure` samples the volumes twice: at the main camera
  for the exposure, and at its own position for the rest.
- `engine.render_extract` names the main camera in `render_view::exposureCamera`. Removing a `camera_component` calls
  `renderer::forget_camera_exposure`.
- A submitted view with `poseCamera` set takes its position and view matrix from the live camera's
  `render_world_transform` at extraction. Its lens, target, and framing stay as submitted. If the camera
  has gone, the view retains its submitted pose.
- `renderer_subsystem::default_back_buffer_clear(config)`: `EDITOR_BACK_BUFFER_CLEAR` (0.06 grey, ImGui's dark
  window background, display-referred) for the editor, `std::nullopt` for the runtime, whose main camera covers the
  window. `startup` passes it to `renderer::set_back_buffer_clear` right after creating the renderer, so no editor
  frame shows the pixels of an older one; the editor's theme applier then replaces it with its panel colour.
  `test_renderer_subsystem.cpp` checks both functions.
- `imgui_layer::on_attach` has the renderer's ImGui backend declare its name and
  `ImGuiBackendFlags_RendererHasVtxOffset` in the context it has just created
  (`renderer::imgui_renderer::attach_to_current_context`): the renderer starts before any layer attaches, so the backend
  found no context at creation.
- `imgui_layer` sends Ctrl, Shift, Alt and Super from each key or mouse button event before the event itself.
  A click after a remapped key is released on X11 or Wayland therefore uses the click's own modifiers, even when
  the layer holds the press for a hover frame (#375).
- With a platform window, `imgui_layer` advertises `ImGuiBackendFlags_HasMouseCursors`. At frame end it sends
  only changed shapes to the window. The game keeps the pointer in hidden and disabled modes. A captured pointer
  stays visible, so the layer keeps setting its shape there too. In normal mode a software cursor or an ImGui request
  for no cursor hides the native one; in captured mode the native arrow shows instead (beside ImGui's own drawn
  cursor, should a module turn `MouseDrawCursor` on: nothing in the engine does).

A headless runtime renders off-screen on a real backend (W5-GOLDEN-NIGHTLY-B). `engine_config::validate` lets a
headless run with rendering on use a real backend only with an off-screen size (`rendering.offscreenWidth` x
`offscreenHeight`) or `rendering.preferSoftwareAdapter` (`--software-adapter`, which `rhi_subsystem` passes on as
`rhi::device_desc::preferSoftwareAdapter` for every candidate backend). It allows a size only for a headless runtime
(not the editor) rendering on a real backend, with both sides non-zero and neither above `MAX_OFFSCREEN_EXTENT`
(16384), and an `offscreenDebugView` only with a size. For such a runtime `renderer_subsystem::startup` creates the
off-screen target right after the renderer: `RGBA8_UNORM` colour (the swapchain's format, so the scene goes through the
blit and game UI can draw into it) with depth, of the configured size; its read-back still holds sRGB-encoded bytes,
because the blit encodes them. It first compares each side with the device's `maxTextureDimension2d`, because a Vulkan
image above `maxImageDimension2D` is invalid usage the driver need not refuse; a larger side, or a target the renderer
refuses, fails startup with `RENDERER_INIT_FAILED` and leaves no renderer, shader library or target behind. `extract`
sends the main camera's view into the target (the whole target as its viewport, the debug view mapped by
`to_view_debug_mode`), and the debug text faces the main camera sized against the target's height instead of the
window's. Shutdown destroys the target before the renderer. `application::read_back_offscreen()` reads it back as an
RGBA8 image, waiting for the GPU: it asserts the main thread first, answers `engine_error::NOT_AVAILABLE` without a
target (not `RUNNING`, or no target was created), core `INVALID_STATE` while the target's `frames_rendered()` is 0, core
`UNSUPPORTED` in a build without the renderer, and otherwise what `renderer::read_back` returns. A frame without a
camera leaves the older picture. `engine_context` carries no pointer to the subsystem, so nothing but this call reaches
the target.

The export is resumable (code sweep F490): `export_pipeline::begin` makes every check that comes before step 1 and
returns an `export_run`, whose `advance()` does one step a call, or less while a tool of the step runs, and whose
`cancel()` (or destructor) ends it with `CANCELLED`. `export_pipeline::run` is `begin` and a loop over `advance`, so
there is one implementation of the six steps: the member functions of `export_run::state` in `export_pipeline.cpp`,
which also holds what the steps hand to each other and copies of the project and the configuration. A step returns the
error that ends the export, and `state::end_step` announces the next step as soon as one ends, so a host that draws
between two calls shows a step's name before the call that blocks for it. No step waits for cmake or a dotnet command
inside a piece (the `dotnet --version` that step 3 asks first still does): `start_tool` starts the tool as a
`tool_run`, and `state::advance` looks at it first (`poll_tool`, which returns nothing while the tool runs and the
caller asked with `export_wait::POLL`), then runs pieces (`state::phase`) until one starts a tool or a step ends. The
piece that started a tool is visited again when the tool has ended and goes by what `advance` recorded
(`nextCommand`, the first of `commands` that has not ended), so it starts nothing twice. `state::fail` destroys the tool before
step 3's staging directory goes: that kills the tool, tells what it started to end, and waits for the tool and
whatever holds its output, so a process that is still ending can keep the directory, which then stays with a warning.
`begin` records which modules ship (`shipped_module_names`), and steps 2 and 4 fail when they are no longer the same
(`state::check_modules`, which names the modules that came or went), which only a host that advances over several
frames can cause.

Step 1 builds the game's C++ add-ons on every export (06 3.6). `find_cpp_addons` lists the project's own modules that
ship with a binary, and `addon_builds` the cmake commands: one for the preset the project names, else one for each
add-on that has a configured `build/` folder. One with sources and neither refuses the export in `begin`; one without
sources came as a finished binary and ships as it is. `addon_build_arguments` gives `module.build` the same arguments,
and `lock_addon_builds` keeps the two, and a second editor, out of each other's build. A run holds that lock from `begin`
until step 4 has copied the binaries, also with `buildNativeModule` false; a game without add-ons takes none. CMake
succeeds without a Distribution binary in a tree of another configuration. `check_addon_configurations` finds that out
from the `CMakeCache.txt` of a `build/` folder, and the binary stays where it is. It also refuses a cache that was made
for another folder, as in a copied project. A cache that names no configuration doesn't tell, and the folder of a preset
is not known. There `set_last_builds_aside` moves the old binaries out of the way first, and `check_addon_builds` fails
when an add-on with sources has no new one. `state::fail` brings the old ones back. `addon_build_error` puts what CMake
says about a build that is not set up into words for a person.

`export_pipeline::run` refuses (`BAD_ARGUMENTS`) the project directory itself and any folder inside the assets
root as output, ships only `index.json` and the `.dxil` / `.spv` blobs of `shaders/` (subfolders included, `.d`
depfiles left out), and builds its dotnet command lines in `export_commands.{h,cpp}` (symbols stripped unless
`scripting.exportDebugSymbols`, no bootstrap apphost for a framework-dependent export). Step 5 copies file by file
with `std::filesystem::copy_file`: a folder where a file belongs, or a source that is a folder, is
`EXPORT_FAILED`. It also ships the Visual C++ runtime of a Windows game (06
D14, code sweep F790): `copy_msvc_runtime_libraries` copies every `vcruntime140*.dll` and `msvcp140*.dll` directly
in the distribution directory (an MSVC Distribution build places them there, `runtime/CMakeLists.txt`), names
matched on their native characters without regard to ASCII case and reported in byte order. The debug runtime is
the exception (`msvc_library_kind_of`: a `d` directly after the `140` or at the end of the name, as in
`vcruntime140d.dll` and `msvcp140_1d.dll`): it must not be redistributed, stays behind and is named in one
warning. The copy runs on every platform; a directory without a library to copy is complete everywhere except for
a pipeline built against Microsoft's standard library and its DLL runtime (the `ABI_RUNTIME_DYNAMIC_CRT` bit
of `modules::ABI_SIGNATURE_RUNTIME_FLAGS`; a static-runtime build imports none), where the report gains a
warning that the game needs the Microsoft Visual C++ Redistributable.

The steps write into `<out>/.conjure_export/new` (`export_folder`, made by step 2), and step 6 ends with the phase
`MOVE`, which renames that into `<out>`, so `<out>` is as it was until everything is done and after any failure.
`export_folder` renames file by file. On Windows, which refuses to rename a folder while anything (a virus scanner, an
Explorer window, a terminal) holds something in it, the earlier files go aside that way too; elsewhere the earlier
folders go whole. The renames are written to `state.json` first.
`do_move` that fails is undone at once by `undo_move`, which goes by what is where and so also finishes the undo of a
killed process (`repair_interrupted_export`, called by `begin`); `project::load` refuses the folder until then. "Could
not look" is never "not there" in it, and nothing in `previous/` is deleted while a file is left there after an undo.
`state.json` lists each new file with its size and write time, by which the undo knows it again (`is_own_file`), and
`read_state` refuses a path that leaves the folder (`stays_inside`). `plan_undo` looks at everything before `undo_move`
changes anything: a file that equals the one in `previous/` is a person's copy and goes, and all others that are in the
way are named in one error. `flush_new_files` runs before the first rename.
`state::fail` drops the `export_folder`, whose destructor removes it, and the folders `begin` created.

What the move replaces is `find_earlier_export`'s answer (code sweep F461): only when the folder's `project.json` says
`"cooked": true`, and only what an export writes there (`cooked/`, `managed/`, `modules/`, `shaders/` and step 5's
files, links moved as links). `check_folder_use` refuses such a folder without `export_settings::replaceEarlierExport`,
and a project's folder, or one whose `project.json` cannot be read, always, in `begin`, once step 2 holds the lock and
before the move. In a folder that is no earlier export, or that is or holds one the export reads from (the distribution
directory, the prebuilt SDK, the project, the running program's folder), only files of the same name are replaced and
the report warns. `begin` asks `find_file_in_use` about the earlier export (a running game on Windows) and the move
about every file that would go; it waits when the caller polls, and otherwise for two seconds. `check_space_for`
compares what steps 3 to 5 copy with the free space, in `begin` and after the cook. `export_report::steps` lists the
steps that did work and `skippedSteps` the rest. After managed publication, step 6 rebases a named
`scripting.assembly` to `managed/` or fills an empty setting when the expected DLL was published.

For a managed export with scripting, `find_game_scripts` refuses scripts left in the older
`<project>/scripts` and warns about loose sources beside the project file. It selects the root `Game.csproj`
for eligible sources in the assets unless the caller supplied another project. Step 3 can create that file.
For game scripts the editor and export append CS0108 and CS8981 to `WarningsNotAsErrors` through
`managed_build.targets`. An existing Enabled member and a lowercase class name such as player still warn.
The IDE gets the same setting through `Conjure.props`. Opening a project updates known generated wrappers
and preserves user additions.

The standard game build and the editor share `managed_build.targets`. It checks sources before and after
`CoreCompile` and rejects project references. Step 3 compares the resulting list with the asset database,
rescans for unknown paths and refuses a file that still exists but remains unknown. Omitted sources
and changes to the script files during export produce warnings.
`export_pipeline::runtime_component_files()` names the files step 5 takes from a distribution directory
for each runtime component. The editor uses it to check its player folder.

What scripts name (05 3.8, #267): a script's fields are no dependencies of its scene, so step 2 reads them in every
cooked scene and prefab (`script_asset_use`, asked by the cook's `extendRoots` until nothing new comes) and makes each
string that is the id or the path of a project asset a root. An id or an asset path that no asset has is a warning in
the report. Step 2 scans the database before it looks anything up, and warns about a listed file of a type that is never
packed (`unpacked_type_warning`). The content of every module step 4 ships is a root of the cook (`add_module_content`, `cook_settings::rootPrefixes`),
since a module loads its files by paths the cook cannot see; the content of any other module is not.
For calls in C# source, a local constant stays in its own block. If an unqualified class constant can
name several folders, the exporter keeps every match for a fixed file name.
Named and positional path arguments count alike, including a Scene.Load path after the request
and additive arguments. Unreadable arguments and missing files in recognised
calls name the script and line. A path in unrelated text can add an asset but raises no warning.
The computed-path warning also covers prefixes that stop partway through a known mount or its separator.

Missing scripts (#424). The source reader and `script_section_status` in `script_source.h` serve both the editor and
the export. Once the cook has its final closure, `script_asset_use` checks every script entry in the shipped scenes
and prefabs, including those with no fields. It warns with the file, object and class for each lost script. It reads
the sources once and uses the last loaded build's `classes.json` for old hashes and declarations seen only by the
compiler. An unreadable, unfinished or concurrently changed source leaves the list inconclusive. This includes
conditional branches that leave different namespaces or enclosing types. When the only doubt is a change to the
last known file, the export reports the loss after it successfully builds and checks the project's scripts.

The game's UI (`docs/design/19_ui_system.md` 12.8, 18.5): step 2 always includes the registry `ui.registry` names
(`cook_settings::alwaysInclude`, never a root, so a project with no startup scene still cooks every asset) and runs the
font-use analysis (`export_font_use`) in the same `extendRoots`. A label of a cooked UI document that names no font
uses `ui.default_font`, so that family, the engine font included, is cooked for the default only when such a label
exists (a label that names it cooks it as a dependency); with the key empty the export fails with `UI_NO_FONT`, naming
each document and node and the fix, and writes no pack. A document whose last import failed is left out of the
analysis: the cook fails it with its import error. With `ui.engine_font_fallback` on, the engine font joins the cook
whenever it holds another font, and never alone. A `ui.registry` or `ui.default_font` that names no asset fails step 2
naming the key. Step 6 writes `ui.default_font` only when the pack holds that family, and `ui.engine_font_fallback` as
true only when the engine font was cooked for it, since the game loads both from its pack at startup. `UI_NO_FONT` and
the report's notes name a node by its name (`ui::text_node::name`), or by its id when it has none. When the cook
refuses assets, the export's error names the first five by path (the parts of a file that failed or is gone count as
that file), each with what uses it (`export_font_use::users_of`: the assets and script fields that name it or a part of
it and the project file key that lists it, and for a font the documents that reach it through the default or a fallback
chain), then the reason and its fix, three lines at most, and how many more there are; the cook's log lines name them
all.

Step 2 writes `CONTENT_NOTICES.txt` (`export_pipeline::CONTENT_NOTICES_FILE_NAME`, 19 12.1.10) when the cook's export
inspectors gave notices (`cook_report::notices`: a cooked font's family, licence, copyright and licence text). It holds
a numbered list of the headings, then each notice in full; fonts whose notices have the same text share one entry. Step
5 copies the library of each runtime component the cook needs (`cook_report::runtimeComponents`, e.g. `freetype` for a
DYNAMIC family) and appends that component's `THIRD_PARTY_NOTICES.<id>.txt` to the game's `THIRD_PARTY_NOTICES.txt`
after a blank line. A missing library or fragment fails the export as `EXPORT_FAILED`, naming `copy_runtime`, the
component and the file. Step 6 lists each copied component in `runtime_components` with its file identity. An export
that copies no runtime ships and lists no component, and warns that the game lacks it. `export_report::notes` say why
an optional piece ships: the default family and the first node that uses it, each engine font in the pack, and each
component with the asset that needs it. They give the font's first use (`export_font_use::reason_for`: the node, asset,
`always_include` or script field that names it, or else the default's node, the font whose fallback chain reaches it or
`ui.engine_font_fallback`). Each note is logged once at INFO with the `export: ` prefix.

Step 5 also ships the licence notices (06 D15, code sweep F200): `THIRD_PARTY_NOTICES.txt`
(`export_pipeline::NOTICES_FILE_NAME`), which every build writes next to `conjure_runtime` with Conjure's own
notice and licence and the licence text of what that build links (`cmake/ConjureNotices.cmake`,
`runtime/CMakeLists.txt`). The file is copied byte for byte after the runtime libraries. A distribution directory
without it (or with a folder of that name) is exported with one warning in the report; an export that copies no
runtime neither copies nor warns. The file names the engine's software only: what a game adds is the game's to
list.

### Startup window

An optional `application_desc::opening` lets a host keep the main window hidden until it can show its first
picture. The platform subsystem reports the window once, on the main thread. The assets subsystem sets
`startup_activity::scanning` around the database scan only. The watcher snapshot and imports fall outside it.
A host that supplies a cover must show the window itself. Without one, window creation is unchanged.

## Allocation-free frames

`08_testing.md` 7.1 gates the three `engine.full_frame_10k_*` benchmarks (and the `headless_engine` integration
scenarios) at zero heap allocations per steady-state frame; the frame loop holds it in Development, inline and
with workers (performance round 2026-11, `09_cross_area_resolutions.md` 4 item 15a):

- `frame_loop::run_frame` drains the two main-thread queues only when they hold a task (the core drain builds a
  local task vector) and `layer_stack::apply_pending` returns before moving its pending vectors when nothing is
  queued (a moved-to `std::vector` allocates its container proxy under MSVC's debug iterators).
- `renderer_subsystem::extract` builds only the winning view. `find_main_camera` walks the camera rows in
  world order and breaks ties without allocating or sorting a candidate list.
- The asset hot-reload watcher is opt-in (above); its stat pass is the one job-thread allocator a headless frame
  used to carry.
- The scheduler, the per-run `context.view<...>()` idiom, the scene propagation, the physics pull, the renderer
  frame and the script runtime are allocation-free by their own gates (see their READMEs).

The asset manager swaps two reusable completion buffers. The empty frame allocation budget is zero
even with MSVC debug iterators, as checked in `tests/integration/test_hierarchy_propagation.cpp` and
`tests/engine/test_ui_subsystem.cpp`. The same budget covers the warmed 10,000-entity hierarchy and a
HUD whose score changes each frame.

The separate budget for spawning and destroying 100 prefab instances per frame allows 20 blocks in
Development and 258 in Debug (`prefab::instantiate_many`'s archive shape, link pass and report vectors,
`core::event::finish_emit`'s graveyard vector behind `scene::bump_structure`, the temporary `command_buffer` of
`world::drain_deferred`), none of them in this module (`test_prefab_spawn_destroy.cpp`,
`STEADY_FRAME_ALLOCATION_BUDGET = 258`). `tests/engine/test_renderer_subsystem.cpp` and `test_layer_stack.cpp`
gate the two engine-side fixes directly.

## Threading model

Everything the engine itself does happens on the main thread: the event pump, the phase orchestration, the
layer callbacks, `render_frame`, the swapchain resize. The scheduler fans PARALLEL systems out over
`core::jobs`; the main thread executes jobs while it waits for a phase (D2). `post_to_main_thread()` is the
one thread-safe entry point: tasks run at frame step 4, a task posted during the drain waits for the next
frame. The module manager refuses loads inside a frame through its `isInsideFrame` hook; `modules_subsystem` gives
the hook its application as the user pointer, so the manager asks the engine that owns it.

`frame_memory::reset()` asserts (and refuses) when the frame loop has marked a scheduler phase in flight
(`set_phase_in_flight`, D6).

`application::inject_render_failure(error, frames)` is the test hook for the failure rules of 06 6: the
renderer runs, its `render_frame` verdict is replaced for the next `frames` frames. Device loss is driven by
`rhi::device::simulate_device_loss()` (`tests/engine/test_render_failure.cpp`).

## Deviations from the design (recorded for review)

- `conjure::modules` is a public dependency (the design listed it private): `engine_context` and
  `application` carry `CONJURE_MODULE_SERVICE` so module entries can `require_service<engine_context>()`.
  The design's other services (`ecs::world`, `assets::asset_database`, `scene::scene_manager`) are not
  provided because those classes would need a `modules` dependency to carry the macro; modules reach them
  through `engine_context`.
- `std::function` replaces `std::move_only_function` (C++23) for `post_to_main_thread`.
- `rendering_settings::shaderDirectory`, `scripting_settings::managedDirectory` and
  `scripting_settings::useNullHost` were added so tests and tools can run the real renderer on the null
  device and the scripting runtime on the null host.
- `application::engine_directory()` and `application::managed_directory()` publish the executable's directory
  and the resolved managed SDK directory (absolute; `scripting.managedDirectory` when set, else
  `<executable>/managed`). The scripting subsystem and the editor's `script.compile` both take the SDK from
  `managed_directory()`, so the host and the build never disagree (code sweep F084: the editor passed the
  relative `managed` to MSBuild, which resolved it against the game's project file).
- `layer::on_imgui_end` was added so the ImGui frame can end after every layer drew (R9) without the
  frame loop knowing about ImGui.
- `layer::on_close_request` lets a layer keep the window open when it is asked to close, so the editor can ask
  about unsaved changes first (06 2.8, step 3 of 06 3.1). `frame_loop::pump_events` asks the layers top-down
  (`layer_stack::dispatch_close_request`, which skips layers queued for removal) on a `close_event`, before
  `handle_window_event`, `dispatch_event` or `input::apply` see it, and once more after `input::end_frame` when
  `window::should_close()` holds without a `close_event` in that pump (`window::request_close()` from code). A layer
  that keeps the window open makes `frame_loop::handle_close_request` call `window::cancel_close()` and request no
  quit, and the `close_event` is skipped; otherwise it calls `request_quit(exit_code::OK)` and the event goes on to
  the layers (`game_layer` counts it). Without such a layer (the runtime) a close quits with `exit_code::OK` as
  before. `test_layer_stack.cpp` and `test_application_headless.cpp` cover both paths and the close from code.
- The game UI's routing seam (`docs/design/19_ui_system.md` 4.2, D34): `frame_loop::pump_events` offers every event
  the layers did not consume to the `ui_event_router` installed with `application::set_ui_event_router`, before
  `input::apply`. The router is an interface on `application` rather than a subsystem the pump names, so the seam
  and its tests exist before the game UI runtime does; it sits below every layer whatever the push order, so ImGui
  decides first in the editor. The pump honours a consumed answer only where `ui_may_consume` allows it (presses,
  repeats, text, scroll): releases, level events (`mouse_move`, `gamepad_axis`, `cursor_enter`), gamepad
  connections and window events always reach the input state, so no key stays down and no level freezes. After the
  pump, `frame_loop::settle_ui_capture` asks the router for the frame's `ui_capture_flags` (NONE without a router),
  which `application::ui_capture()` reports. `application` also holds the `game_ui_surface`: WINDOW (the game's
  whole picture, which a runtime and a headless editor keep: the window's framebuffer, or in a headless runtime the
  off-screen target of `rendering.offscreenWidth` x `offscreenHeight`), PICTURE (the editor's Game panel sets it
  while a game runs, playing or paused) or HIDDEN (the panel is hidden or closed, has no area, or no game runs; the
  game UI keeps its last layout and ignores pointer events). `shutdown()` clears the router and the flags and
  restores WINDOW. `tests/engine/test_ui_event_router.cpp` covers the seam (the real `imgui_layer` in editor builds),
  `test_application.cpp` the surface.
- In frame step 3, `frame_loop::pump_events` routes window events first, then events sent through
  `application::queue_game_input`, even in Pause, on a forced step, or without a window. Sent events skip the layers.
  `route_game_event` checks the picture bars and the same UI consumption rules before forwarding unclaimed
  sent events to `input::inject`. `input::end_frame` publishes once, then capture flags settle. The pump keeps
  the last sent logical position separate from the window pointer, so a physical move between a tap's press
  and release cannot redirect the click. `clear_game_input` cancels the queue and disarms the UI. A router
  that removes itself during delivery receives no further callback.
- `engine_error` gained `NONE` and `EXPORT_FAILED`; `project_description` carries the raw `physicsSection`
  (R53) and the scene `layers` list.
- The renderer and audio component types are registered into the ECS whenever the libraries are compiled,
  even with rendering or audio disabled, so a headless server still loads scenes that carry them.
- `audio_subsystem` owns the retained voices of `audio_source` components. It keeps each entity's voice and
  motion sample and releases a voice when it ends, when a `PLAY` request replaces it and when the component
  or entity goes (a `REMOVED` observer). When the mixer steals a voice, sync remembers its one-shot emitter
  until the end of the next frame that runs simulation. A paused frame keeps the emitter, but a single step or
  a forced fixed step can retire it. A pending play request, a restart or removal of the source protects
  its entity from that cleanup. A component whose `handle` names a voice its entity does not own is a copy (duplicate,
  prefab, restored snapshot). It starts fresh so it cannot act on the original's voice (code sweep F144).
  A manual Play that finds a clip loading waits for the same clip and carries a subsequent fade until
  playback begins. Pause holds both until Resume. Stop, a failed read, replacing the clip, or removing
  the source cancels the wait. Editing the volume cancels only the fade.
  SYNC releases a source's voice and clears playback if the component, its object or any parent is off.
  Switching the component off directly releases its voice immediately. An interrupted one-shot
  keeps its entity. On return, Play on start begins the clip anew. Other sources wait for a fresh request.
  SYNC discards Play requests while off and leaves them out of `requestsHandled`. The object (including
  its parents) and the source component each warn once per off interval, naming the object or giving its
  index if unnamed. A new scene starts with fresh warnings. The first enabled listener
  on an enabled object with enabled ancestors supplies the pose and gain (#428).
  If listeners exist but none qualify, SYNC sets listener gain to zero before starting sources.
  This mutes every voice, including music and direct one-shots, without pausing playback. During Play
  the game warns once each time it enters this state. Pause and resume keep the same warning interval.
  While editing, including after Stop, the same scene stays silent and the warning waits for the next Play.
  An eligible listener supplies its own pose and gain. Removing all listeners restores the state saved
  before muting.
  The mixer gets the spatial sources' and listener's velocities from successive drawn positions per simulated
  second. A new voice or listener, the first frame after a pause and speeds above 343 m/s start a fresh sample
  with zero velocity. During a pause, pan and distance still follow the drawn positions while Doppler keeps the
  last velocities. The mixer applies the configured Doppler factor and speed of sound to that motion (#403).
- `ecs_module_consumer` keeps trivially copyable columns in place across a reload instead of snapshotting
  them: component ids are stable per name and a layout change is refused at `validate()`. `validate()` also
  refuses (`REGISTRATION_CONFLICT`) a system whose name its phase already holds in the scheduler or that the
  module registers twice in one phase (`01_ecs.md` D13). That check sees only the systems added before the
  module loads: the engine adds its own at startup step 18, after the startup modules (step 15), so a startup
  module can still take an engine system's name and the engine's `add_system` is then the one refused, which
  stops startup with an error naming the module and the system (`module_holding()`, #215). A
  `reads` / `writes` name the registry does not know is not refused: the lists become the system's
  `resolveAccess` hook, `attach()` logs one `WARN` per unknown name, and the scheduler adds the access when a
  component of that name is registered (`01_ecs.md` D15).
- `ecs_module_consumer` tracks the component types each module supplies. Detach hands a type's code to another
  loaded module that supplies it (`rebind_ops`) or takes it out (`detach_ops`), and attaching a module that
  supplies an unavailable type rebinds it; a refusal keeps the binary resident, and `can_detach` answers
  `UNLOAD_BLOCKED` while the registry is busy (code sweep A14-3). Before that, detach passes the non-trivial types
  the module supplies to its archive-release hook, which `modules_subsystem` points at
  `asset_manager::release_component_values`: loaded scene and prefab payloads swap their archives for copies
  without those values, so the old binary's code destroys them while it is mapped, and decode again from their
  blobs at the next asset update, after the rebuilt binary attached (before-U0 review W1 S3). At shutdown
  `modules_subsystem` passes `component_release_reason::SHUTDOWN` instead, so the values still die with their binary
  and nothing warns; a load waiting for finalise is requeued as for a module change, but no asset update or blocking
  load runs before the assets subsystem shuts the manager down, which drops the queue, so nothing decodes again.
  Archives outside the asset manager (a `scene_snapshot`, such as the editor's play snapshot, which its play-mode
  persist reads too) are not reached; the editor stops Play, restoring and dropping that snapshot, before every module
  unload or reload and before it shuts the engine down, so only a snapshot other code keeps across a detach is exposed
  (the undo history holds JSON inverses, no archive). And a load job between its registry read scope and its completion
  escapes the drain (LATER items).
- A supplied type without code (code sweep F008). A trivially copyable component points at nothing in its module's
  binary, so `ecs_module_consumer` leaves it usable when the module detaches: the registry keeps the starting values
  (the member initialisers) and the field description that binary gave it. The next attach of a record of that name
  takes the type over with `rebind_ops`, so a module rebuilt with other initialisers starts new components from the new
  values after its reload; components that exist keep theirs. When the registry is busy the take-over waits for the
  next reload, with a `WARN`. A member that was renamed, moved or retyped needs an engine restart: the process-wide
  reflection registry keeps the first description of a name, the rebuilt module's record arrives without one, and it
  is accepted neither as a take-over nor as a registration. Until the restart the component keeps its old description
  and values and is not that module's, and the `WARN` says that a reload will not change it.
- Extraction is serial on the main thread (R8 v1: job-parallel preparation lives inside the renderer).
- `frame_memory` warns about overflow once per `OVERFLOW_WARNING_INTERVAL` (60) resets rather than once per
  wall-clock second, so the rule holds under a manual clock.
- `scene::transform_state` has no "physics wrote this" flag: `physics.pull_transforms` writes `local_transform`
  directly and `scene.propagate_transforms` re-dirties those rows through the `changed<local_transform>`
  filter, so the engine needs nothing extra (09 section 4 item 14e).
- `scripting_module_consumer` only records a module's managed assemblies: `script_runtime` has no entry point
  for appending an assembly to the game load context yet.
- `imgui_layer` (and the ImGui window of `debug_overlay_layer`) compile only under `CONJURE_BUILD_EDITOR`, a
  narrowing of 06 2.8/4.1 and ARCHITECTURE 9 (`CONJURE_WITH_RENDERER` and not Distribution): Dear ImGui is
  fetched only when the editor is built (`third_party/CMakeLists.txt`, "editor only"), so a Development
  runtime build with the editor option off has no in-game overlay window. Widening the gate needs the
  ImGui target outside the editor option.
- D6's Debug allocation-epoch check (non-scheduler jobs never allocate from frame memory) is not
  implemented: `core::jobs` does not tag the jobs the scheduler launched, so `frame_memory::allocate()`
  cannot tell them apart. The reset-under-live-jobs half of D6 is asserted (`set_phase_in_flight`).
- `engine_error` gained `SCRIPT_RUNTIME_INIT_FAILED`: a runtime that is present but fails its handshake or
  version check is no longer reported as `SCRIPT_RUNTIME_NOT_FOUND`.
- Owed from 06 10: `tests/integration/test_engine_render_failure.cpp` is covered headless by
  `tests/engine/test_render_failure.cpp`. The application builds no swapchain on the null window, so its
  swapchain cases (the resize retry, the OUT_OF_DATE resize) drive `frame_loop` over services of their own with a
  null swapchain; the pacer under a real present runs only with a window. `test_engine_physics_interpolation.cpp`
  and `tests/benchmarks/bench_engine_frame.cpp` are not delivered yet.
- Swapchain resizes (code sweep A13-1, L-port-1): `frame_loop` resizes once per frame, after the event pump, to
  the newest framebuffer size the events brought; failing that, to a size an earlier frame queued. A failed resize
  queues its one retry for the next frame (06 6; a second failure of the same size quits with RUNTIME_FAILURE).
  A newer size replaces the retry and, when it differs, gets a retry of its own. A frame whose acquire or present
  the swapchain refused as OUT_OF_DATE
  (`render_stats::swapchainOutOfDate`) queues a resize to the window's framebuffer size, skipped at 0 x 0, because
  a Vulkan surface can go out of date at the same size and no resize event would come.

## How to test

```
python tools/build.py --build-dir build/mod_engine --target conjure_engine_tests --test -R engine
```

`tests/engine/` mirrors the public headers one to one and adds the topic files of 06 10 (startup order, phase
order, frame pacer, main-thread queue, the headless application, render transforms) plus one file per adapter
that has behaviour of its own (renderer, rhi, audio, scripting, module consumers, built-in modules, export). The
renderer-backed cases read the shader index `conjure_shaders` built (`CONJURE_TEST_SHADER_DIR`); scripting
cases run on the null host. The `[gpu]` off-screen cases (`test_application.cpp`, `test_renderer_subsystem.cpp`)
start from `engine_test::software_offscreen_config`, a headless runtime on D3D12's software adapter (WARP, the
backend named explicitly, GPU validation off), and require `precondition::SOFTWARE_GPU_ADAPTER`.
`tests/engine/engine_test_support.cpp` installs that precondition's probe for this executable: it tries a D3D12 WARP
device once per process and is false wherever D3D12 is not compiled, so those cases skip with 77 there (Linux,
macOS) and never run on a Vulkan CPU driver.
