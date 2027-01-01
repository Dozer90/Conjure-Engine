---
kind: component
---

[Editor](../editor.md)

# Applications
<!-- doc-template:component -->

|---|---|
| Type | Component |
| Implementation | `conjure_editor`, `conjure::editor_core` |
| Namespace | `conjure::editor` |
| Include Folder Path | `engine/include/conjure/editor` |
| Source Folder Path | `engine/src/editor` |

<!-- doc-content:purpose:start -->
Editor startup and the process object, the per-user settings, project state and trust, play mode with play-mode
persist and the play edit log, and headless execution.
<!-- doc-content:purpose:end -->



## Headers

| File | Description | Provides |
|---|---|---|
| [background_imports.h](editor/background-imports.md) | The imports a windowed editor puts off at its start. The engine imports the startup scene and what it uses, lists every other new or changed source in the asset database and never touches the list again; this object imports the rest between the editor&#x27;s frames, a few milliseconds a frame, on the main thread. One slow file still holds its frame up for as long as its import takes, so a large one is named on screen first. | [`background_imports`](editor/background-imports/background-imports.md)<br>[`background_imports::waiting_action`](editor/background-imports/background-imports-waiting-action.md)<br>[`import_wait_status`](editor/background-imports/import-wait-status.md) |
| [editor_application.h](editor/editor-application.md) | The editor process object: owns the <code><a href="../engine/engine/application/application.html">engine::application</a></code>, the <code><a href="editor/editor-context/editor-context.html">editor_context</a></code> and the <code><a href="editor/protocol/protocol-server/protocol-server.html">protocol_server</a></code>, drives the frame integration headless (through a core layer) or with the UI layer the executable injects, restarts the engine when <code>project.open</code> names another project and runs --export / --exec / the interactive loop. The command file of --exec is read and parsed before the engine starts, so a missing or malformed file fails at once. A windowed editor whose --project cannot be opened starts without a project, on the start screen, instead of failing (<code>falls_back_to_start_screen</code>). It also resolves the per-user configuration folder, loads the user settings into the context and keeps the recent-projects list. | [`editor_application`](editor/editor-application/editor-application.md)<br>[`startup_plan`](editor/editor-application/startup-plan.md)<br>[`startup_project`](editor/editor-application/startup-project.md) |
| [editor_context.h](editor/editor-context.md) | The editor&#x27;s service table: owns the command registry, dispatcher, undo stack, selection, play controller, events, camera, console and screenshot service, and holds non-owning references into the running <code><a href="../engine/engine/application/application.html">engine::application</a></code> (taken from <code><a href="../engine/engine/engine-context/engine-context.html">engine_context</a></code>, rebound when the editor opens another project). Handlers reach everything through it. Main thread only. | [`editor_context`](editor/editor-context/editor-context.md)<br>[`editor_context::debug_draw_flags`](editor/editor-context/editor-context-debug-draw-flags.md)<br>[`editor_context::editing_work`](editor/editor-context/editor-context-editing-work.md)<br>[`editor_context::file_stamp`](editor/editor-context/editor-context-file-stamp.md)<br>[`editor_context::held_request`](editor/editor-context/editor-context-held-request.md)<br>[`editor_context::saved_scene_file`](editor/editor-context/editor-context-saved-scene-file.md)<br>[`editor_context::sink_entry`](editor/editor-context/editor-context-sink-entry.md)<br>[`editor_context::step_file`](editor/editor-context/editor-context-step-file.md)<br>[`editor_host`](editor/editor-context/editor-host.md)<br>[`export_frame_budget`](editor/editor-context/export-frame-budget.md)<br>[`export_status`](editor/editor-context/export-status.md)<br>[`export_warning`](editor/editor-context/export-warning.md)<br>[`frame_task`](editor/editor-context/frame-task.md)<br>[`unrecorded_request`](editor/editor-context/unrecorded-request.md) |
| [editor_error.h](editor/editor-error.md) | The editor error category. The protocol&#x27;s stable error strings and the editor&#x27;s own <code><a href="../engine/core/error/error.html">core::error</a></code> codes are one enumeration: a handler returns <code>core::make_error(code, message)</code> and the dispatcher writes <code>to_string(code)</code> into the response. Errors of other modules (ecs, scene, assets, core) that reach a response are mapped through <code>classify_error()</code>. |  |
| [editor_module_consumer.h](editor/editor-module-consumer.md) | The editor&#x27;s module consumer: turns <code>editor.command</code> records into <code>command_descriptors</code> owned by the module, and keeps the module&#x27;s editor UI records for the UI (panels, kit icons and kit drawers); detach removes them all. Each UI record is copied at attach, its texts into strings of its own, so nothing reads the module&#x27;s text after its entry returned; the callbacks and their user data stay the module&#x27;s, valid until it detaches, and the UI calls them only while it draws that module&#x27;s panel or row. A module whose panels use the legacy <code>editor.panel</code> record (the raw ImGui context) is told once at each attach, in an <code>INFO</code>, that they draw in <code>COMPAT</code> and the record is deprecated. It vetoes an unload with <code>UNLOAD_BLOCKED</code> while the editor plays, because scripts and systems of the module may be live. | [`editor_module_consumer`](editor/editor-module-consumer/editor-module-consumer.md)<br>[`module_drawer_entry`](editor/editor-module-consumer/module-drawer-entry.md)<br>[`module_icon_entry`](editor/editor-module-consumer/module-icon-entry.md)<br>[`module_panel_entry`](editor/editor-module-consumer/module-panel-entry.md) |
| [editor_options.h](editor/editor-options.md) | The <code>conjure_editor</code> command line: the editor&#x27;s own flags are parsed here, everything else (--rhi, --log-level, --frames, ...) is passed on to the engine&#x27;s parser through <code>engineArguments</code>. A bad editor flag is <code>INVALID_ARGS</code>; an option the engine does not know either, or a bad engine flag value, is refused by <code>editor_application::make_engine_desc</code> with <code>BAD_ARGUMENTS</code>. <code>main()</code> exits with 3 for both. | [`editor_options`](editor/editor-options/editor-options.md) |
| [example_packs.h](editor/example-packs.md) | The editor&#x27;s per-user examples, independent of the open project. Main thread. The editor context keeps this service over project changes and cancels and joins transfers when it closes. | [`example_pack`](editor/example-packs/example-pack.md)<br>[`example_packs`](editor/example-packs/example-packs.md) |
| [headless_runner.h](editor/headless-runner.md) | <code>conjure_editor --headless --exec commands.json</code>: a JSON array of requests or NDJSON, one request per line; a missing id becomes the zero-based index. The file is read and parsed before the engine starts (<code>editor_application::initialise</code> calls <code>load_command_file</code>), so a missing or malformed file costs no engine boot. Every request is dispatched, frames are pumped until an asynchronous response exists, responses and events are written as NDJSON to the output; the run stops at the first failure unless --keep-going. When the engine could not load the project&#x27;s startup scene, the output opens with <code>warning {code: &quot;STARTUP_SCENE_FAILED&quot;, message}</code> and the run carries on over the empty world: the exit code does not change, so a command file that repairs the scene still runs. <code>editor.quit</code> ends the run after its reply, and its non-zero <code>exitCode</code> becomes the run&#x27;s exit code. Exit codes: 0 all ok, 1 a command failed, 2 startup or project failure (also a <code>project.open</code> in the file whose restart failed for both projects) or responses that could not be written, 3 bad arguments (a missing or unparseable file). | [`exec_summary`](editor/headless-runner/exec-summary.md)<br>[`headless_runner`](editor/headless-runner/headless-runner.md) |
| [log_category.h](editor/log-category.md) | The editor&#x27;s log category: every message of <code>conjure_editor_core</code>, <code>conjure_editor_ui</code> and the <code>conjure_editor</code> executable goes through <code>LOG_EDITOR</code> (&quot;editor&quot;), so the console panel and the protocol&#x27;s <code>log</code> event can filter it like any other engine category. |  |
| [persist_list.h](editor/persist-list.md) | Play-mode persist. While playing or paused a user or a protocol client pins a field, a whole component or a whole entity; <code>play.stop</code> reads the pinned values before the snapshot restore and applies them after it as one undo entry, &quot;Persist from play (N)&quot;. Pins are UI state like the selection: not undoable, cleared at <code>play.start</code> and after <code>play.stop</code>, never saved. The <code><a href="editor/play-controller/play-controller.html">play_controller</a></code> owns the list (main thread only) and announces every change with the <code>persist.changed</code> event. | [`persist_capture`](editor/persist-list/persist-capture.md)<br>[`persist_captured_entry`](editor/persist-list/persist-captured-entry.md)<br>[`persist_entry`](editor/persist-list/persist-entry.md)<br>[`persist_list`](editor/persist-list/persist-list.md)<br>[`persist_list::level_source`](editor/persist-list/persist-list-level-source.md)<br>[`persist_member`](editor/persist-list/persist-member.md)<br>[`persist_pin_result`](editor/persist-list/persist-pin-result.md)<br>[`persist_reference`](editor/persist-list/persist-reference.md)<br>[`persist_report`](editor/persist-list/persist-report.md)<br>[`persist_request`](editor/persist-list/persist-request.md)<br>[`persist_skip`](editor/persist-list/persist-skip.md)<br>[`persist_unpin_request`](editor/persist-list/persist-unpin-request.md)<br>[`persist_value`](editor/persist-list/persist-value.md) |
| [play_controller.h](editor/play-controller.md) | Play mode in the editing world. <code>EDITING</code> keeps the engine <code>PAUSED</code> and the script runtime in <code>EDIT</code> mode; <code>play.start</code> captures a scene snapshot, freezes the undo stack and runs the engine; <code>play.stop</code> ends a script&#x27;s anti-aliasing override, restores the snapshot (guids preserved), remaps the selection and thaws the undo stack. A scene edit made while playing is not recorded and goes with the restore; a file edit (an <code>ON_DISK</code> command) stays on disk, so the controller keeps its inverse and <code>play.stop</code> pushes all of them as one undo entry. <code>play.step</code> forces one frame through <code>application::step_fixed</code>, which runs the fixed steps the time scale makes of n (none at a time scale of 0), and answers once that frame ran. The game&#x27;s sound follows (#386): <code>play.pause</code> fades it out and holds it, <code>play.resume</code> lets it go on from there, <code>play.step</code> lets it go on for the forced frame, and <code>play.stop</code> ends every sound and gives the mix groups back the volume and the pause they had. While the game does not run no audio source starts (<code>engine_context::audioStartsHeld</code>): the scene&#x27;s sources start with the session. The clocks play.* report belong to the play session: <code>play.start</code> records the engine&#x27;s fixedTime and fixedStepIndex, the session&#x27;s time and fixed steps count from there (they stop while paused), and the ended session&#x27;s values stay until the next <code>play.start</code>. | [`edit_origin_scope`](editor/play-controller/edit-origin-scope.md)<br>[`play_controller`](editor/play-controller/play-controller.md)<br>[`play_controller::pending_step`](editor/play-controller/play-controller-pending-step.md) |
| [play_edit_log.h](editor/play-edit-log.md) | Who changed what during play (the Persist table&#x27;s &quot;Changed by&quot; column). While the scene plays or is paused, the dispatcher hands the play controller every scene edit a command makes, with the command&#x27;s origin: the Inspector, a gizmo drag in the Scene view, the editor&#x27;s other UI, or a protocol client. The log keeps, for each place an edit reached (a value inside a component, a whole component, or the entity as a whole), the latest edit&#x27;s origin and what that edit left: the component, every component of an entity a command changed as a whole, or that it removed the entity. A value changed without a command was changed by the running game (its scripts and systems): it no longer holds what the last edit left, or, with no edit, what the snapshot of <code>play.start</code> held; an entity gone without a command removing it last was destroyed by the game. The log names only what it can tell from those, never a guess. Main thread only; the play controller clears it at <code>play.start</code> and <code>play.stop</code>. | [`play_edit`](editor/play-edit-log/play-edit.md)<br>[`play_edit_log`](editor/play-edit-log/play-edit-log.md) |
| [project_trust.h](editor/project-trust.md) | Project trust. Opening a project runs code from its folder with the rights of the user who runs the editor: the engine loads its native modules and its game assembly while it starts, and <code>script.compile</code>, <code>module.build</code> and <code>play.start</code> run more of it afterwards. The editor therefore opens a project only once somebody answered for it, and <code><a href="editor/project-trust/project-trust.html">project_trust</a></code> is where the answers are kept: | [`project_trust`](editor/project-trust/project-trust.md)<br>[`trusted_project`](editor/project-trust/trusted-project.md) |
| [scene_assets.h](editor/scene-assets.md) | The assets the scene being edited refers to (#390). A reference in a component is weak, and binding it never loads: what a scene file names is loaded and held by the scene&#x27;s load batch, but what an edit adds afterwards nobody asks for. The scene says which assets it bound (<code>scene::on_assets_bound</code>), and this object requests the load of each and holds a handle on it. Nothing waits for a load: the asset shows once it has landed. | [`scene_assets`](editor/scene-assets/scene-assets.md)<br>[`scene_assets::held_asset`](editor/scene-assets/scene-assets-held-asset.md) |
| [user_settings.h](editor/user-settings.md) | Per-user editor preferences: the active theme, the recent projects, the UI scale, the code ligatures switch, the limits of the undo history, the question before a change that cannot be undone, the dragged column widths, the forms values are shown in, the Assets panel&#x27;s view and how a box in the Scene view selects, kept in &lt;user config&gt;/editor_settings.json, never in a project. The file is UTF-8 JSON: | [`editor_user_settings`](editor/user-settings/editor-user-settings.md)<br>[`game_previews`](editor/user-settings/game-previews.md)<br>[`game_shape`](editor/user-settings/game-shape.md)<br>[`recent_project`](editor/user-settings/recent-project.md)<br>[`user_settings_load`](editor/user-settings/user-settings-load.md) |

## Breakdown

<!-- doc-content:breakdown:start -->
### The process and its context

The entry point in `editor/src/main.cpp` constructs `editor_application` (`conjure/editor/editor_application.h`)
over `engine::application`. `editor_options` selects the application mode and command-line options, and everything it
does not know is passed on to the engine's parser. `headless_runner` executes requests without the workspace UI,
while using the same editor services and command model.

`editor_context` holds the services commands operate on. `project_trust` controls which projects may be opened;
`play_controller` owns the transitions between editing and play mode, the play session's pins and its edit log.
`editor_module_consumer` connects extension records to the editor. The executable and these services are parts of
the editor application. [Editor Architecture](editor.md) covers how a command runs, frame integration, headless mode
and the exit codes.

### Startup order

For an interactive launch on Windows or X11, the executable calls `editor_application::show_startup` after
parsing the arguments. A dedicated thread draws the startup card in software while the main thread opens
the project. Only the main thread uses GLFW. The card gets a copy of the project name and the monitor's
position and scale. It reads the scan and build flags even when the main thread cannot process events.

The editor draws the first workspace or start screen into a hidden window. After a successful presentation,
it stops and joins the card thread, then shows the window. A question about trust, moving scripts, or recovery
therefore appears in the editor. If the hidden window cannot present even after a retry, the editor
warns that it could not draw into the hidden window and shows it anyway. This leaves the card's
`failed` flag clear. A failure to display the card itself has a separate warning. Startup errors close
the card before the error dialog.

Opening another project reuses this sequence after the current editor has dealt with questions about the
switch. The card gets the new project name before the engine starts and follows the new window once
the platform places it. A failed switch that reopens the previous project keeps the same card through
both attempts and restores the previous project's name.

`editor_application::initialise(options, uiFactory)` checks everything that can be wrong without an engine before it
starts one, in this order:

1. **The arguments, the project and the configuration.** `make_startup_desc(options)` runs `make_engine_desc` over
   `--project`: an option neither the editor nor the engine knows is `BAD_ARGUMENTS`, before the project is loaded,
   and then the project's `.cnjr` file and the merged configuration are read and validated. When that fails because of
   the project alone (its file is missing or invalid, or its settings do not validate even without an engine flag) and
   `falls_back_to_start_screen(options)` holds, the description is made without a project instead: `startup_problem()`
   keeps the sentence, `options().projectPath` is cleared, and the workspace opens on the start screen. A fault of a
   flag still fails the start.
2. **The log file.** The run's log file is held from here on, so every later refusal is recorded in it; the
   fall-back's one ERROR is logged now, and `--log-file` therefore says why a windowed run has no project.
3. **The command file.** With `--exec` (and no `--export`), `headless_runner::load_command_file` reads and parses the
   file; a missing or malformed file is `BAD_ARGUMENTS` and no engine starts.
4. **The trust check.** `plan_startup(options, trust)` runs `resolve_startup_project`, which opens a project somebody
   answered for, leaves one nobody answered for out as `unanswered` where `can_ask_about_trust(options)` holds (a
   window, and neither `--exec` nor `--export`), and fails with `PROJECT_NOT_TRUSTED` everywhere else. With
   `--safe-mode` it lets the project through without an answer, and the engine runs none of its code. It then makes
   the engine description over the project it let through and no other. A project that fell back in step 1 is not
   asked about.
5. **The engine.** `boot_engine` starts the engine with the editor's core layer. The first time, it creates the
   `editor_context` and loads the user configuration (below); a later restart rebinds the context instead. Then it
   pushes the UI layer from the factory, unless the session is headless.
6. **The question and the server.** A project left out in step 4 raises the context's trust prompt, with one WARN,
   and the protocol server starts. A headless session fails when the server cannot start; a windowed one logs the
   error and runs without it.
7. **The recent projects.** `remember_open_project()` records the open project when `records_recent_projects` says so.

A session run by a person also starts the scene's autosave with each project it opens, which offers what a crash left
behind ([Autosave and recovery](editor/guides/workspace-ui.md#autosave-and-recovery)). A project that still has a
`project.json` is not opened before the file is renamed: the window asks, and every other session fails with a message
that says so.

A windowed session can therefore start without its `--project` for two different reasons, and the window shows each
one differently:

| The project | `editor_host::startup_problem()` | `editor_context::trust_prompt()` | The window shows |
|---|---|---|---|
| cannot be opened (no or an invalid project file, invalid settings) | the reason | empty | the start screen, with the reason as its Open problem |
| opens, but nobody answered for it | empty | the project's folder | the trust question, over the start screen |

`conjure_editor`'s `main` exits with 3 for `BAD_ARGUMENTS` or an `INVALID_CONFIG` that a flag caused, and with 2 for
any other failure of `initialise()`.

### Example Projects

The editor reads `examples/catalogue.json` beside the executable. Each pack has a SHA-256 digest.
The folder `<user config>/examples/<digest>` belongs to that version. An update that lists a different
digest for the same game offers Download again. Existing projects have their own copies.

Download starts a worker thread. A release tag selects a GitHub release over HTTPS. Windows uses WinHTTP.
On Linux the editor loads `libcurl.so.4` at run time. If it is missing, the row explains what to install.
With an empty tag the editor reads the archive from its own examples folder. Both routes enforce the
listed size and digest. Cancel asks the worker to stop.

The worker writes into `<digest>.partial`, checks the files, and renames the directory into place.
Installation, Uninstall, and `project.create` take the same per-pack lock. Creation verifies the files
again before copying them. If another editor holds the lock, creation fails without using a partial pack.

### User settings

`conjure/editor/user_settings.h` holds the per-user editor preferences, kept in `<user config>/editor_settings.json`
and never in a project:

| Member | Default | Rule |
|---|---|---|
| `activeTheme` | `Midnight` (`DEFAULT_THEME_NAME`) | a non-empty string |
| `recentProjects` | empty | most recent first, at most `MAX_RECENT_PROJECTS` (10), each `{root, name, lastOpened}` with an absolute, lexically normal root stored with forward slashes; `lastOpened` is in seconds since 1970 (UTC), 0 when unknown |
| `uiScale` | 100 (`DEFAULT_UI_SCALE`) | an integer percentage from `MIN_UI_SCALE` (50) to `MAX_UI_SCALE` (300) |
| `codeLigatures` | `true` | a boolean |
| `undoSteps` | 1024 (`DEFAULT_UNDO_STEPS`) | the most steps the undo history keeps: an integer from `MIN_UNDO_STEPS` (16) to `MAX_UNDO_STEPS` (10000) |
| `undoSizeMib` | 4096 (`DEFAULT_UNDO_SIZE_MIB`) | the most MiB it takes, in memory and on disk together: an integer from `MIN_UNDO_SIZE_MIB` (64) to `MAX_UNDO_SIZE_MIB` (65536) |
| `warnUnrecorded` | `true` | a boolean: whether the window asks before a [change too large to undo](editor/guides/ai-protocol.md#a-change-too-large-to-undo) |
| `columnWidths` | empty | the column widths a person dragged, in pixels at 100 %, by the key of a panel's section or column (`"inspector:Transform"`, `"table:assets/Type"`, `"log:console/level"`); an entry whose key is empty or longer than `MAX_COLUMN_WIDTH_KEY` (256 bytes), or whose width is not a finite number above 0 and at most `MAX_COLUMN_WIDTH` (4096), is dropped by itself without a message, and does not make the file `INVALID` |
| `assetsView` | `assets_view::LIST` | `"list"` or `"tiles"`, the Assets panel's view; any other value gives the list without a message and does not make the file `INVALID`. The member is written once a person has chosen the tiles, and from then on |
| `boxSelection` | `box_selection::ENCOMPASS` | `"intersect"`, `"origin"`, or `"encompass"`. An unknown style gives the default. The editor writes this member once another style has been chosen and keeps it thereafter. |
| `preciseIntersect` | `false` | A boolean. Any other value gives `false` and does not make the file `INVALID`. Refines [Intersect](editor/guides/workspace-ui.md#selecting-with-a-box) only. The editor writes the flag when enabled or already present. Changing style preserves it. |
| `rotationForm`, `colourForm` | `"angles"`, `"rgba"` | how the Inspector shows a rotation (`"angles"` or `"quaternion"`) and a colour (`"rgba"`, `"rgba255"`, `"hsva"`, `"hex"`, or `"integer"`) |
| `valueForms` | empty | the form a person chose for one field, by `<component>.<field>` ([Value forms](editor/guides/workspace-ui.md#value-forms)); an entry with an empty or too long key or form is dropped by itself |
| `consoleLevels` | `DEFAULT_CONSOLE_LEVELS` | the levels the Console shows, one bit each from Trace to Fatal; Info and above by default |
| `groupDuplicates` | `true` | a boolean: the Console shows equal lines once, with their count |
| `checkGameStartup` | `true` | a boolean: Check Game Startup in the Export window |
| `recompileScriptsAfterUi` | `true` | a boolean: Generate UI in Project Settings compiles the scripts once the new names are written. Any other value gives `true`. The editor writes this member once it was turned off and keeps it thereafter. |
| `showOnPlay` | `true` | a boolean: Play brings the Game panel forward |
| `matchGameExposure` | `true` | a boolean: the lit Scene view takes the game camera's exposure |
| `graphicsBackend` | `AUTO` | `"auto"`, `"d3d12"`, or `"vulkan"` for the editor on this machine |
| `gpuValidation` | `OFF` | `"off"`, `"debug_layer"`, or `"gpu_based"` for the editor on this machine |
| `newProjectLocation` | empty | the folder the last new project went into, absolute; empty until one was made |

The members from `rotationForm` on follow the rule of `boxSelection`: a wrong value gives the default without a message,
and a member is written once it differs from its default.

The file also holds `schema_version`, which must be `USER_SETTINGS_SCHEMA_VERSION` (1).

- **Loading never fails.** `load_user_settings(folder)` returns the settings with a `user_settings_state`: `MISSING`
  (no folder or no file: the defaults), `LOADED`, `INVALID` (not JSON, or a member of the wrong type or value: the
  defaults and one WARN), or `UNREADABLE` (the file exists but cannot be read: the defaults and one WARN).
  `parse_user_settings` ignores members it does not know and puts the recent list in canonical form without touching
  the disk.
- **Every change is a read-modify-write.** Several editors may run at once and share the file, so
  `update_user_settings(folder, change)` reads the file as it is now, applies the change and writes it atomically. It
  keeps the members this version does not know. A file that was `INVALID` is first copied, byte for byte, to
  `editor_settings.json.bak`; a file that cannot be read is not written over, and the save fails. Two editors writing
  in the same instant can still lose one change, but neither can tear the file.
- **Recent projects.** `add_recent_project` puts a project at the front and drops an entry naming the same project.
  `same_recent_root` compares canonical spellings, and asks the disk (`std::filesystem::equivalent`) only for two
  roots that differ in ASCII letter case alone, so an offline drive costs nothing. `record_recent_project` is
  `update_user_settings` with `add_recent_project`.
- **Column widths.** `set_column_width(settings, key, width)` keeps a dragged width, or forgets the key for
  `std::nullopt` (a double click put the column back) and for a key or width the table above refuses. The editor's UI
  layer gives the widget kit a width store that calls it through `update_user_settings` when a drag is released or a
  column is reset, never during a drag, so each write changes that key alone and several editors keep each other's
  widths; a failed write is one WARN per session. The widths are the same in every project. Only an editor run by a
  person keeps them (`editor_application::keeps_column_widths`): headless, `--exec` and `--export` runs neither read nor
  write them.

**The folder.** `editor_application::user_config_directory_for(options)` selects it: `--user-config` made absolute
against the working folder and lexically normal when given, otherwise `platform::user_config_directory()`
(`conjure/platform/user_directories.h`: `%APPDATA%/Conjure` on Windows, `$XDG_CONFIG_HOME/conjure` or
`~/.config/conjure` on Linux, `~/Library/Application Support/Conjure` on macOS). When neither can be resolved it is
empty after one WARN, and the settings and the recent projects are kept in memory only. The same folder holds the
user's themes (`<user config>/themes`), fonts (`<user config>/fonts`), and panel layouts (`<user config>/layouts.json`).

The per-user *state* folder is a different one: `user_state_directory()` in the private `core/user_paths.h`, with
`user_paths_windows.cpp` (the known folder `LocalAppData` with `Conjure` appended) and `user_paths_posix.cpp`
(`posix_user_state_directory`: `$XDG_STATE_HOME/conjure` or `~/.local/state/conjure` on Linux, and
`~/Library/Application Support/Conjure` on macOS) selected by CMake. It holds the project trust store, described in
[Project trust](editor.md#project-trust). Only `editor/src/main.cpp` asks for it, through `default_trust_store_file()`,
so an `editor_application` given no store never touches it.

**When it is read and written.** `boot_engine` calls `load_user_configuration()` once per `initialise`, when it
creates the context and never on a restart: after the context exists, so the load's warnings reach the console
buffer, and before the UI factory runs, so the UI layer finds the settings. The context keeps the folder and the
settings across `rebind`. `remember_open_project()` runs at the end of `initialise` and after every successful
`project.open` restart, when `records_recent_projects(options)` holds (`options.recordRecentProjects` when set,
otherwise a windowed editor that is not `--headless`, `--exec` or `--export`). It records
`project()->root_directory()`, not the argument the project was opened with, and adopts the file's recent list while
keeping the context's own theme. Without a folder, or when the file cannot be written (one WARN), only the context's
list gets the project. The theme and preference commands (`editor.theme.set`, `editor.preferences.set`) save through
the same read-modify-write.

### Starting Play from the Scene View

`play_controller::start_from_here(check)` starts one session at the point the Scene view aims at.
It shares the checks in `start_session` with ordinary Play. The optional read-only callback runs after
the script build and import checks. The command uses it to enforce `requireScripts` before placement.

1. Discard cached Edit physics queries. Choose the only active character with an enabled controller,
   or the only such character selected. If several qualify and the selection doesn't settle it, refuse Play.
   Without an active controller, consider selected active objects with an enabled dynamic Rigid Body.
   If there are none, use the Play camera. Otherwise, exactly one must have an enabled solid collider.
   Refuse it if it is either end of a joint, including a joint to the world.
2. Prepare the pose before autosave. For a Rigid Body, use
   [`body_placement`](../engine/physics/guides/physics-world-and-queries.md#placing-a-dynamic-body)
   on a fresh Edit snapshot. Keep the body's rotation and velocity. A failed floor or clearance check
   ends the request. Record the target's GUID, name, and kind before scripts can change the scene.
3. Capture the scene, start the game UI, refresh the project's lists, save the scene records and selection,
   and freeze Undo. Check the target again and apply the local transform once, before the first script
   callback. A camera also takes the projection and its field of view or orthographic height.
4. If placement fails at this point, thaw Undo, discard the backups, and stop the game UI. On success,
   scripts see the new pose in `OnCreate` and can change it. Placement adds no history entry or pin.
   Stop restores the snapshot before applying any explicitly pinned changes.

### Play-mode persist and the play edit log

While playing or paused, a user or a protocol client pins a field, a whole component or a whole entity, and
`play.stop` keeps the pinned values. `conjure/editor/persist_list.h` holds the pins; `play_controller` owns the list
and announces every change with the `persist.changed` event. Pins are UI state like the selection: not undoable,
cleared at `play.start` and after `play.stop`, never saved. `play.persist`, `play.unpersist` and `play.persisted` are
`REQUIRES_SCENE | PLAYING_ONLY` and do not carry `MUTATES`.

- **Coverage.** An `ENTITY` pin covers the `COMPONENT` and `FIELD` pins of its entity (with `children`, every pin of
  its subtree), a `COMPONENT` pin the `FIELD` pins inside it, and a `FIELD` pin the `FIELD` pins below its path. A
  pin a wider one covers changes nothing, and a wider pin replaces the narrower ones. A pin on an entity created
  during play is promoted to `ENTITY`, and a `FIELD` pin inside a component added during play to `COMPONENT`, because
  the value would otherwise have nowhere to land after the restore. `persist_covers(entry, entity, component,
  pointer)` asks the same rule of one pin and one place of its own entity (`component` "" is the entity as a whole,
  `pointer` "" all of the component): the hierarchy's unpinned-change dot checks each place the play edit log holds
  with it, and walks the tree itself for an ancestor's `children` pin.
- **Rotations.** A `FIELD` pin on one coordinate of a `local_transform` rotation is stored as the pin of the whole
  rotation (pointer `/rotation`, path `<component>.rotation`), so the reply names that path and a pin on another
  coordinate is covered. Stop writes one `component.set` per pin, and normalising after one coordinate would change the
  others. `unpin` matches the stored pointer exactly: `play.unpersist` needs the returned path (or
  `transform.rotation`), and with a coordinate's path it removes nothing.
- **Counting.** `play_controller::pins_added()` counts the `pin()` calls that added an entry, over every play
  session: the Inspector's pins, Alt + left click, entity pins and the protocol's `play.persist` alike. A request an
  existing pin covers, an unpin and the clearing at `play.start` do not move it. The workspace brings the Persist
  panel forward when it grows.
- **Stopping.** `play_controller::stop(play_stop_mode)` applies the pins with `APPLY_PINS` (`play.stop`,
  `editor.quit {saveChanges}`, a module detach) and discards them with `DISCARD_PINS` (the shutdown and the
  `project.open` restart, which throw the scene away). With `APPLY_PINS`, `persist_list::capture` reads the pinned
  values before the script runtime leaves play mode, because `OnDestroy` may change the scene; then the snapshot is
  restored, the selection remapped, undo thawed and the file edits pushed, and `persist_list::apply` writes the values
  as one undo entry, "Persist from play (N)", pushed past any open transaction.
- **Apply.** `apply` runs only existing commands (`component.set`, `add` and `remove`, `entity.restore`,
  `set_parent`, `set_enabled` and `destroy`), so redo replays it like any other entry; the script component's entity
  references travel with their guids (`entityRefs`) and land on the entities a redo restores. Each pin is all or
  nothing. A pin that fails is rolled back and reported with the command's error code; when it restored entities
  created during play, every step is taken back and the apply starts over without it, so no applied pin references an
  entity that is gone (`REFERENCE_NOT_PERSISTED`). A failed restore drops the captured values with
  `RESTORE_FAILED`. The outcome is `last_persist_report()`.

`conjure/editor/play_edit_log.h` records who changed what during play, for the Persist table's "Changed by" column.
While the scene plays or is paused, the dispatcher hands the play controller every scene edit a command makes, with
the command's origin: `INSPECTOR` and `GIZMO` while an `edit_origin_scope` the UI opens around that drawing lives,
`EDITOR` for the editor's other UI, and `CLIENT` for a protocol client. For each place an edit reached (a value inside
a component, a whole component, or the entity as a whole) the log keeps the latest edit's origin and what that edit
left, up to `play_edit_log::MAX_PLACES` (4096) places. `changed_by(entry)` answers that origin while the place still
holds what the edit left, `GAME` when it holds something else or when no command changed it and it differs from the
snapshot of `play.start`, and `NONE` when nothing changed it. The controller clears the log at `play.start` and
`play.stop`.

`entity.set_transform` is recorded member by member: each member of the local transform it changed (`/position`,
`/rotation`, `/scale`, the inverse's previous transform against the result's `local`) is a place of its own, and the
whole transform is the place only when no member changed or the result has no `local` object (a step of a batch). When
the pose the command replaced held a non-finite number, its inverse is a `component.set` of the whole transform (the
schema of `entity.set_transform` takes only finite numbers), and the log compares that inverse's `value` with `local`
the same way, so repairing an infinite position notes the position alone. A gizmo drag's `component.set_many` sets only
the members the drag changed, so a pin on one member is changed by a drag only when the drag changed that member.
`places_version()` moves when the log gains a place it did not hold, never for a later edit of a place it holds, and
once when `clear()` forgets any place; it never goes back during the log's lifetime, so the hierarchy's cache, which
rebuilds when it moves, never sees one number in two play sessions.

**Runtime state.** A running script's `started` flag (`OnStart` was attempted) and `created` flag (`OnCreate`
returned this session) are the state of the script runtime, not values play changed, and a play snapshot never
carries them. `support::is_script_runtime_state` names both, and `support::strip_script_runtime_state` removes them
from a script component's JSON: in the values `play.persisted` reports, in the values `persist_list::capture` reads,
in what the play edit log records, and in the Persist panel's summaries; `same_as_edited` and `changed_from_edited`
skip them. Written back while editing, they would make the next play session skip a script's `OnStart` and run
`OnReload` in place of `OnCreate`.

How the panels show pins is described in
[Play-mode persist in the UI](user-interface.md#play-mode-persist-in-the-ui).
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
The application, the context, the play controller with its pins and edit log, and the user settings are
main-thread only. The user settings file is read once per `initialise` and written at the moment of a change, on the
main thread; other editor processes share the file, which is why every write re-reads it. The exceptions to the main
thread (the stdio reader and the screenshot encode job) are described in
[Editor Architecture](editor.md#threading-model).
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
- **A user setting.** Add the member to `editor_user_settings` with its default and limits, read and check it in
  `parse_user_settings` (a wrong value makes the file `INVALID`), write it in `serialise_user_settings`, and save every
  change through `update_user_settings`, never a write-back of what was loaded. Preferences a client may read or set
  go through `editor.preferences.get` and `set` in `core/commands/commands_theme.cpp`.
- **A way to open a project.** It must go through `editor_application::require_trusted`; see
  [Project trust](editor.md#project-trust).
- **A command-line option.** Parse it in `parse_editor_options` (`conjure/editor/editor_options.h`); a test that starts
  an editor passes options from `scratch_editor_options`, so it never touches the user's real settings.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/editor/test_editor_application.cpp` covers the startup order: the start-screen fall-back
(`editor_options::fallBackToStartScreen`), a fall-back that still fails for the fault of a flag or refuses a project
nobody answered for where nobody can be asked, the trust decision, and the recent projects after `project.open`.
`test_user_settings.cpp` covers parsing, the read-modify-write, the backup and the recent list;
`test_persist_list.cpp` and `test_play_edit_log.cpp` cover pins, capture and apply, and the edit log's origins.

No test reads or writes the user's real settings: `editor_test::headless_editor` passes a scratch `--user-config`
folder of its own (optionally seeded with `headless_editor_options::userSettingsJson`, and recording opened projects
with `recordRecentProjects`), a case that starts an `editor_application` itself takes
`editor_test::scratch_editor_options(folder)`, and the process tests' `run_editor` appends a scratch `--user-config`.
<!-- doc-content:testing:end -->
