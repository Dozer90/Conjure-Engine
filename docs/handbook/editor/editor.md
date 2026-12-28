---
kind: application
---

[Editor](../editor.md)

# Editor Architecture
<!-- doc-template:application -->

|---|---|
| Type | Application |
| Executable | `conjure_editor` |
| Libraries | `conjure::editor_core`, `conjure::editor_kit`, `conjure::editor_kit_hooks`, `conjure::editor_ui` |
| Namespace | `conjure::editor` |
| Include Folder Path | `engine/include/conjure/editor` |
| Source Folder Path | `engine/src/editor` |

<!-- doc-content:purpose:start -->
The editor is three static libraries, a small hooks archive and one executable under `engine/src/editor` and
`editor/`: `conjure_editor_core` (alias `conjure::editor_core`: commands, undo, the newline-delimited JSON protocol
over TCP, stdio and the loopback, the dispatcher, play mode, picking, screenshots, the headless runner, themes, user
settings, `editor_application`), `conjure_editor_kit` (alias `conjure::editor_kit`: the [Widget Kit](widget-kit.md)
every panel and module panel draws with) and `conjure_editor_ui` (alias `conjure::editor_ui`: the Dear ImGui docking
workspace, the panels, the property drawers, the ImGuizmo gizmos), plus `conjure_editor_kit_hooks` (ImGui's four
test-engine hooks, linked into the ImGui target's interface) and `editor/src/main.cpp`. The libraries are declared
from `engine/CMakeLists.txt` (`editor` is the last entry of `CONJURE_ENGINE_MODULES`), join `conjure_shared` and are
absent from Distribution; `conjure_editor` links `conjure::shared` and nothing else from the engine. Like
`conjure_runtime`, the executable reads its arguments as UTF-8 (`editor/src/editor_platform.h`, the Windows
backend re-reads the wide command line) and on Windows embeds an `activeCodePage` UTF-8 manifest
(`editor/src/conjure_editor.manifest`), so a project path outside the legacy code page survives. On Windows it is
two executables from the same sources: `conjure_editor`, a GUI program that opens no console window and shows a
failed start in an error box, and `conjure_editor_cli`, its console twin, which terminals, scripts, CI and agents
run. Linux and macOS have the one `conjure_editor`. Its run path is its own directory, where `conjure_shared`
sits. This chapter
is for people changing the editor or adding commands and panels.

See `engine/src/editor/README.md` for additional implementation notes.
<!-- doc-content:purpose:end -->





## Breakdown

<!-- doc-content:breakdown:start -->
### Shape of the module

`engine/src/editor/CMakeLists.txt` declares, guarded by `CONJURE_BUILD_EDITOR`:

| Target | Public dependencies | Private dependencies |
|---|---|---|
| `conjure_editor_kit_hooks` | `conjure::platform_defines` | ImGui's include directories and definitions only; declared whenever the ImGui target exists, which links it as an interface dependency |
| `editor_core` | `conjure::core`, `conjure::ecs`, `conjure::platform`, `conjure::assets`, `conjure::scene`, `conjure::modules`, `conjure::engine` | the renderer and rhi, physics, scripting and bindings when built; on Windows `ws2_32`, `shell32`, `ole32` and `uuid` |
| `editor_kit` | `conjure::editor_core` | `conjure::thirdparty::imgui`, `conjure::editor_kit_hooks` |
| `editor_ui` | `conjure::editor_core`, `conjure::editor_kit` | `conjure::thirdparty::imgui`, `conjure::thirdparty::editor_fonts`, the renderer and scripting when built; declared only when the ImGui target exists |

`editor_core` never includes ImGui or a socket header in a public header, and the kit never sees `editor_context`.
Two file pairs are platform-specific, both chosen by CMake: `core/net/socket_win32.cpp` / `socket_posix.cpp` and
`core/user_paths_windows.cpp` / `user_paths_posix.cpp` (the per-user state folder of
[Project trust](#project-trust)). The built-in themes (`core/themes/*.conjure-theme.json`) and the kit's built-in
icons (`kit/icons/*.svg`) are embedded at build time into generated sources in the build tree, so the files are the
one copy of their values.

| Area | Files | C++ guide |
|---|---|---|
| process object | `editor_application`, `editor_options`, `headless_runner`, `project_trust`; private `user_paths` | [Headless mode and the command model](editor/guides/headless-and-commands.md), [The AI control protocol](editor/guides/ai-protocol.md) |
| user configuration | `user_settings` (`editor_settings.json`), `editor_ui_host` (the hook the UI registers); in the UI the private `ui/own_layouts` (`layouts.json`) | [Headless mode and the command model](editor/guides/headless-and-commands.md) |
| play-mode persist | `persist_list`, `play_edit_log` (with `play_controller`) | [The AI control protocol](editor/guides/ai-protocol.md) |
| themes | `theme`, `theme_library`, private `core/theme_colour_math` and `core/builtin_theme_data.h`, `core/themes/`, `core/commands/commands_theme.cpp`; in the UI `ui/theme_applier`, `ui/panels/theme_editor_panel` | [Themes](editor/guides/themes.md), [Fonts and code ligatures](editor/guides/fonts.md) |
| services | `editor_context`, `undo_stack`, `selection_set`, `play_controller`, `picker`, `screenshot_service`, `editor_camera`, `console_buffer`, `event_broadcaster` | [Headless mode and the command model](editor/guides/headless-and-commands.md) |
| command model | `command_dispatcher`, `command_registry`, `editor_command`, `builtin_commands`, `schema_validator`, `entity_ref`, `reflection_path`, `core/commands/*` (one file per group, and `asset_move*`, `asset_duplicate*`, and `asset_resolution*` for the commands that change several files), `core/component_access.{h,cpp}` | same |
| scene recovery | private `core/scene_autosave` | [The workspace UI](editor/guides/workspace-ui.md#autosave-and-recovery) |
| module records | `command_desc`, `panel_desc`, `kit_panel_desc` (with `kit_icon_desc` and `kit_drawer_desc`), `editor_module_consumer` | same |
| protocol | `protocol/protocol_message`, `protocol_server`, `protocol_transport`, `loopback_transport`, `line_splitter`, `access_token`, `audit_log`; private `stdio_transport`, `tcp_transport`, `net/socket` | [The AI control protocol](editor/guides/ai-protocol.md), [Access tokens and the audit log](editor/guides/access-and-audit.md) |
| widget kit | `kit/` (`conjure_editor_kit`), the hooks archive `conjure_editor_kit_hooks`; in the UI the Widget gallery `ui/panels/widget_gallery_panel` | [The widget kit](editor/guides/widget-kit.md) |
| workspace | `ui/editor_layer`, `editor_workspace` (with `editor_workspace_layout.cpp`, `editor_workspace_menus.cpp`, and `editor_workspace_script_menus.cpp`), `editor_panel`, `property_drawer`, `gizmo_controller`, `hierarchy_cache`, `imgui_frame_scope`, `ui/prompt`, `ui/start_screen`, `ui/status_bar`, `ui/panels/*`; private `ui_common`, `ui_forms`, `project_flow`, `scene_picture`, `scene_overlays`, `module_compat`, `display_text.h` | [The workspace UI](editor/guides/workspace-ui.md), [The toolbar and the status bar](editor/guides/toolbar-and-status-bar.md) |
| `editor_error.h`, `log_category.h` | `protocol_error_code` (26 codes besides `NONE`), `LOG_EDITOR` | not user-facing |

### How a command runs

1. A transport yields a line; `protocol_server::poll` parses it (`PARSE_ERROR` and `INVALID_REQUEST` answered
   at once) and caps requests per frame, carrying the backlog over. `line_splitter`
   frames the bytes with the 16 MiB limit and reports an oversized line as a marker; the server marks the client
   `closing` on `MESSAGE_TOO_LARGE`, on a failed token handshake and on a first line that is not a request
   ([The gate](#the-gate-tokens-and-the-first-line)). `MESSAGE_TOO_LARGE` is the last line such a client gets: the
   requests it sent before the oversized line are answered first, and the lines behind it are never read.
   After a client's first request a line that is not valid
   UTF-8 is a `PARSE_ERROR` that keeps the client connected; the robustness tests verify this behaviour.
2. `command_dispatcher::dispatch`: unknown name -> `UNKNOWN_COMMAND` with `didYouMean` (none for a name over 128
   bytes, whose edit distance would stall the frame; the message quotes at most 128 bytes, cut on a code point
   boundary); `required_access(flags)` above what the client was granted -> `UNAUTHORISED`
   ([Scoped tokens](#scoped-tokens-and-the-audit-log)); the compiled JSON schema
   (`schema_validator`: `type`, `properties`, `required`, `additionalProperties`, `enum`, `items`, bounds) ->
   `INVALID_ARGS` naming the path; `REQUIRES_PROJECT`, `REQUIRES_SCENE`, `EDITING_ONLY`, `PLAYING_ONLY` -> the
   matching code before the handler runs.
   Missing files answer one way everywhere: handlers build the error with
   `support::unusable_path(path, reason)` for a path on disk (`PATH_NOT_FOUND` when nothing is there, `IO_ERROR`
   when something is but cannot be read) and `support::read_failure(path, error)` for a failed read through the
   virtual file system; `classify_error` maps core `NOT_FOUND` and engine `PROJECT_NOT_FOUND` to `PATH_NOT_FOUND`.
   `ASSET_NOT_FOUND` is kept for an asset reference that names no asset. A new command that reads a file uses the
   two helpers instead of choosing a code itself; one that hands a registered asset to the importer looks at the
   source first (`asset.reimport`), because an import failure carries no code and would come out as
   `INVALID_ARGS`.
3. The handler returns a `command_outcome`: result, inverse (mandatory for `MUTATES` without `NO_UNDO`;
   `skipRecording` for a run that changed nothing undoable), an optional normalised replay and a label. The
   dispatcher records undo, bumps the revision, appends `revision` to the result and emits `scene.changed` and
   `command.executed`. A mutating handler without an inverse is a logged `INTERNAL` error, never an abort.
4. `ASYNC` handlers park an `async_reply`; `editor_context::tick` resolves completions once per frame and
   delivers them to the client's sink or transport; at most 8 pending per client (`BUSY`), the
   `--timeout-seconds` deadline on the engine clock (`TIMEOUT`); `cancel_all` answers everything pending with
   `CANCELLED` on `project.open` and at shutdown.
5. `editor.batch` runs children atomically (inverses rolled back on failure) into one undo entry;
   `editor.begin_transaction` / `end_transaction` group a client's commands.

Entities cross the protocol as guids or hierarchy paths (`entity_ref`); component fields as reflection paths
(`reflection_path`: alias, unique suffix or registered name, then fields and array indices) read and written
through `ecs::component_to_json` / `component_from_json` and `component_access` (entity refs as guid
strings, the alias table `editor.schema` publishes). `component_access::write_component` sends the `layer`
component through `scene::set_layer`, so the editor never stores an index the scene's captures refuse.

### Undo and play mode

`undo_stack` stores `{label, undo[], redo[], coalesceKey, clientId}`. It keeps at most 1024 steps, about 256 MiB of
arguments, and 4 GiB together with the files its steps keep on disk, and evicts the oldest first; the user sets the
steps and the 4 GiB (`editor.preferences.set`). `history.undo` dispatches the inverses with recording suppressed. An
inverse and its replay that change files share an `asset_edit` (`commands_asset.cpp`), the identity and the hashes of
those files, and `support::history_step` compares it with the disk before the dispatcher sends either one, so a file
changed outside the editor stays as it is ([Undo and changes made
outside](editor/guides/ai-protocol.md#undo-and-changes-made-outside)). Coalescing
merges consecutive single-command entries of equal key and client (inspector drags) and, inside an open
transaction, consecutive records of equal key and command (one gizmo drag is one step); `support::merge_file_edits`
refuses the merge for two different files. Inverses that restore
several subtrees (`entity.destroy_many`) are one `editor.batch` whose children run in ascending sibling order.

`asset.move`, `asset.duplicate`, and a deletion with `resolutions` change several files in one step. Each works out
everything first, which is also what the `dryRun` of a move or a deletion answers, and keeps a record of the files it
moved, made, or deleted and of the documents it rewrote. An undo or redo checks the record against the disk before the
first file changes ([Moving, renaming, and duplicating](editor/guides/ai-protocol.md#moving-and-duplicating)).

A step that fails halfway is taken back with its other direction and stays for another try ([Undoing an importer
change](editor/guides/ai-protocol.md#undoing-an-importer-change)). A change that even an empty history could not hold is
refused with `UNDO_TOO_LARGE`, or runs without a record when its request allows that; the window asks its user
([A change too large to undo](editor/guides/ai-protocol.md#a-change-too-large-to-undo)).

`undo_payload_store` keeps the files of a request on disk when they pass 1 MiB together, in
`<project>/.conjure/undo/s<process>-<random>/`. One folder belongs to one editor session. It is made with the first file
and removed when the editor closes; the folder of an editor that crashed goes when the project is opened next. A command
that takes a file out of the project moves it there, and the step that brings it back moves it out again. An
`undo_payload` stands for the place of one file; a request names it in its arguments and holds it in `payloads`.

A file that was moved out of the project is never deleted because its last holder goes. Only an act that means it does
so: a limit pushes the step out, the history is cleared, a new edit drops the redo steps, the editor closes, a drop was
undone and cannot be redone, or the project has the contents again. In every other case the file goes to
`<project>/.conjure/recovered/`, and a warning names it. The engine-side rules, for a new command that writes files, are
in `engine/src/editor/README.md`.

Play mode: `play.start` captures a `scene_snapshot`, freezes the stack and runs the engine; `play.stop`
restores the snapshot byte for byte (guids preserved) and remaps the selection, its primary included (the backup
names the primary last). While the stack is frozen `command_dispatcher::record_outcome` does not drop what a
handler returned: a scene edit goes to `play_controller::note_unrecorded_edit` (the restore discards it), an
`ON_DISK` command's inverse and replay go to `keep_file_edit`, and `play_controller::stop` pushes the kept ones as
one undo entry, `File changes during play`. A batch run while playing records which child
was an `ON_DISK` command (`batch_state::fileCommands`) and hands those over once it has succeeded. A new command
that writes project files gets the flag only when its inverse and replay touch no scene state after `play.stop`
(`prefab.apply` replays as an `asset.restore` and leaves the links of an Apply made while playing alone); otherwise it
is `EDITING_ONLY`, as `prefab.create`, `scene.save`, and `scene.save_as` are. `asset.move`, `asset.duplicate`, and a
deletion with `resolutions` are `ON_DISK` too, but refuse to run while the game plays.
`play.step` runs exactly `n` fixed steps
through `application::step_fixed` and answers once they ran, and a `play.stop` before then calls
`application::cancel_fixed_steps`, because a forced step runs even while PAUSED. No play session crosses an engine
restart: `play.start` answers `BUSY` while a `project.open` is pending, and `apply_pending_project_open` stops play
before it shuts the old engine down. `editor_context::selection_payload` is the one builder of `{guids, primary}`
(`primary` null for an empty selection): every `selection.changed` carries it through `emit_selection_changed`, the
selection's `on_changed` handler and `play.stop` alike, and the `selection.*` answers add `entities` and `count` to it.

### What an edit brings into the scene

Binding a component's `asset_ref` loads nothing, and the load batch of a scene covers only what its file names. For what
an edit adds, `editor_context` owns a `scene_assets` (`scene_assets.h`). It subscribes to `scene::on_assets_bound()`,
asks for the load of every asset named there and holds a handle on it. Nothing waits for the load.

- **Not there yet.** An asset the database does not know, has not imported or has without its file, and one whose type
  no loaded module defines, is only remembered. `look_again()` asks for it once `asset_database::revision()` has moved,
  and `ask_again()` after a module operation.
- **Letting go.** Removing a component lets go of nothing, so an undo finds the asset loaded. `keep_only()` drops what
  the scene names no longer, in `scene.save`, `scene.save_as`, `play.start` and `asset.unload_unused`, which then unload
  what nothing holds. Everything goes when another scene is opened or none is, and when the engine stops.
- **Deleted assets.** `asset.delete` calls `give_up()`, which drops the handle of an asset still on its way, so the load
  can be cancelled. A loaded one stays, since the scene still shows it.
- **Play.** While the game runs or is paused, only the editor's own edits count: a command and `tick()` open an
  `editing_work` scope. What a script does never counts, also inside a command (`script_runtime::runs_game_code()`),
  such as `OnCreate` in `play.start`. A game that forgets to load an asset then fails in the editor as it does once
  exported.
- **Modules.** A module cannot leave while an asset of one of its types is loaded. A full reload, and an unload with
  `remove_instances`, first take the held assets of the types that the module and the modules depending on it define
  (`let_go_of()`), and `ask_again()` requests them once the module operation is over, a failed one too. An unload with
  `refuse_if_in_use` takes nothing, so it still finds the module in use, and a `managed_only` reload touches none. An
  asset that a loaded prefab or the scene's own file holds still makes the module refuse.

Assets in script fields are not covered: neither a scene load nor an edit loads those.

### Scene dirty state

`editor_context::scene_dirty()` is true when the open scene differs from its file; the dot beside the scene's name in
the Hierarchy, the Save, Don't Save, or Cancel question and the autosave read it. Only a change to the scene sets it:

- `command_dispatcher::conclude_mutation` sets it for every successful mutation that is neither `NO_UNDO` nor
  `ON_DISK`. An `ON_DISK` command (`asset.*`, `script.write`, `project.set_settings` and the like) changes the
  project's files, not the scene, so it leaves a saved scene clean. An `ASYNC` | `MUTATES` command sets it when it
  completes, not when it is dispatched.
- `history.undo` and `history.redo` set nothing themselves on success: each inverse or replay they dispatch goes
  through the same rule, so undoing a scene edit dirties the scene and undoing a file command does not. A step
  that fails part-way is taken back, and the flag with it; when a part cannot be taken back, the step sets it. The undo
  and redo of `prefab.create` and `prefab.apply` set it when they change the links of entities. A step kept for a retry
  sets nothing, since nothing of it stayed applied ([Undoing an importer
  change](editor/guides/ai-protocol.md#undoing-an-importer-change)).
- Commands that are not undoable manage the flag themselves: `editor.batch` leaves it to its children,
  `scene.save` clears it, `scene.save_as` clears it through `editor_context::set_scene_path`, and `scene.new`,
  `scene.open` and `scene.close` clear it through `editor_context::set_scene_state`.
- Module commands are forced to `NO_UNDO`, so the dispatcher never sets the flag for them. The module consumer
  sets it after a successful handler of a command the module flags `MUTATES` and `REQUIRES_SCENE` and not
  `ON_DISK`.
- Play mode: `play_controller::start` records the flag, scene edits during play set it as usual, and
  `play_controller::stop` puts the recorded value back after restoring the snapshot, since the scene is again the
  one it was at `play.start`. A failed restore sets it instead (the emptied scene no longer matches its file), and
  pinned values applied with `APPLY_PINS` set it through the scene commands `persist_list::apply` dispatches.

`test_command_dispatcher` checks that file commands, their undo and their redo leave a saved scene clean while a
scene edit and its undo dirty it; `test_play_controller` checks that `play.stop` puts back a clean and a dirty
flag and that applied pins dirty a saved scene while discarded ones do not; `test_editor_module_consumer` covers
a module scene edit, a command without a scene, an `ON_DISK` command and a failing one.

### The protocol

`protocol_server::start(options, projectRoot)` opens TCP on `first_port()` (nine fallback ports when the port
was not explicit; the chosen port is written to `<project>/.conjure/ai_port`, and
`editor_application::apply_pending_project_open` moves the file with `set_project_root` when `project.open`
switches projects) and stdio with `--ai-stdio`; `add_transport` plugs in a `loopback_transport` for tests. When
the stdio transport reports its client closed, `stdio_closed()` turns true and a headless stdio-only editor (no
TCP server) quits with 0. Clients are polled on the main thread
(`transport_kind::TCP` and `LOOPBACK`). `tcp_transport` serves at most `MAX_CLIENTS` (8) connections: a further
client is accepted, sent one `BUSY` line with id null (best effort) and closed. A port in a Windows excluded range
(`WSAEACCES`) counts as busy for the fallback search (`net::is_port_unavailable_error`), and on POSIX every socket
is close-on-exec so `dotnet` and `cmake` children never inherit the listener. The stdio reader is the one
`core::jobs::dedicated_thread` of the process, reading 64 KiB chunks through a `line_splitter` whose state is
shared through a `shared_ptr`, left blocked at exit by design. `event_broadcaster` fans events out with per-client
subscriptions and a minimum log level; log events are shed under backlog pressure (`events.dropped`).

<a id="41-the-gate-tokens-and-first-line"></a>

### The gate: tokens and the first line

The model: a client that is let in
with the full-control token has the reach of the user running the editor, so the connection is what is guarded.

| Piece | Where | What it does |
|---|---|---|
| the tokens | `protocol_server::mToken`, `mInspectToken`, `ensure_tokens()` | grant `access_level::FULL_CONTROL` and `INSPECT`; generated (`generate_access_token`, 32 bytes of `std::random_device("/dev/urandom")` as 64 hex digits: named, the device is the kernel's on libstdc++, which would otherwise take RDSEED/RDRAND on x86; libc++ takes the name in its urandom, getentropy and arc4random builds; MSVC ignores it and calls `rand_s`) whenever one is needed and missing, that is, when a TCP transport runs or the other one was set explicitly, so a TCP transport never runs ungated; cleared again when nothing needs one |
| who presents one | `requires_token(kind)` | TCP always; stdio and loopback only when a token was set explicitly (`--ai-token`, `--ai-inspect-token`, `set_token`, `set_inspect_token`: `gates_every_transport()`) |
| the comparison | `access_of(presented)` -> `constant_time_equals` | the one place a token is checked for equality: both comparisons always run; the guards that look for a token inside client text (`contains_token`, the audit log) use `constant_time_contains` / `constant_time_starts_at` over a bounded text, never a substring search; `""` never matches, not even an empty token. The setters refuse one text for both levels |
| the handshake | `check_handshake` in `poll()` | a client with `access == NONE` gets in only through `session.hello` with one of the tokens; anything else is `UNAUTHORISED` once, then one INFO line with the client id alone (never the text, which may hold a token) and `disconnect()`; `deliver_event` drops events for such a client |
| a later hello | `accept_hello(clientId, presented)`, called by the `session.hello` handler | sets the client's access to what the token grants (raise or lower); refuses a wrong token on a gated transport without touching the access; on an ungated transport a known token still applies and any other text is ignored; an id no transport knows is an in-process client and is trusted |
| the files | `write_session_files`, `write_token_files`, `remove_session_files` | `<project>/.conjure/ai_token` and `ai_token_inspect` first (`core::vfs::write_private_file`: 0600 on POSIX, a protected owner-only ACL on Windows, written beside the target and renamed over it), then `ai_port`; all follow `set_project_root` and go at `stop()` |
| the first line | `client_state::spoke` in `poll()` | a parse failure before any line of the client parsed is answered and followed by `disconnect()`, on every transport; the line is not logged |

A token must never be logged, sent in an event, quoted in an error or written to the audit log: the
`UNAUTHORISED` message names the files, the WARN for a token file that could not be written carries the file
system's reason only, the panel prints `token set` and the files' paths, and `session.hello` checks a client
name with `protocol_server::contains_token` before logging it. `tests/editor/protocol/test_protocol_server.cpp`,
`tests/editor/test_command_dispatcher.cpp` and `tests/editor/test_ai_protocol_e2e.cpp` search the log, the
events, the replies and the audit file for both tokens; keep that check when adding a log line here. The per-OS
code is not in this module: it is the file system layer's (`engine/src/core/vfs/native_platform_<os>.cpp`).

<a id="42-scoped-tokens-and-the-audit-log"></a>

### Scoped tokens and the audit log

**Scope.** `command_flags::READ_ONLY` marks the commands an
inspect-only client may run, and `required_access(flags)` in `editor_command.h` is the whole rule: `INSPECT`
with the flag, `FULL_CONTROL` without. `command_dispatcher::dispatch_internal` applies it right after the name
lookup, so batch children pass the same check and a refused request never reaches schema validation or a
handler. The granted level is `protocol_server::access_of_client(id)`: `client_state::access` for a transport
client, `FULL_CONTROL` for an id no transport knows (the UI, `--exec`, an `editor.exec_file` task).

Reserve `READ_ONLY` for handlers that leave shared state alone and neither start a program nor load code.
For example, `script.read` resolves links and requires a C# file inside the project's assets. Inspect clients can
therefore read game source. `script.open` needs full control because it can start another program, even though it
doesn't edit the project. Add each new read-only command to the list in `tests/editor/test_command_catalogue.cpp`.
Its fixtures check the snapshot, selection, camera, play state, revision, and history.

**Audit.** `command_dispatcher::audit` hands every top-level request, and every child of a batch, to
`protocol_server::record_command`, which drops the editor's own clients, adds the transport and the access and
passes both tokens to `audit_log::record` as the secrets to keep out. `audit_log` (public header
`protocol/audit_log.h`) formats the line, bounds it (`MAX_LINE_BYTES`), opens `<project>/.conjure/ai_audit.log`
on the first record (through `write_private_file`, replacing a planted symbolic link, and a file already there
that `is_private_file` refuses, with one WARN), and starts a new file, keeping one previous one, before a line
would pass `max_file_bytes()`. `protocol_server::flush` flushes it once
per frame. Undo inverses, redo replays and batch rollbacks go through `dispatch_internal` only and are not
recorded. A failure to write is one WARN and no more records until the project changes; it never fails a
command.

Path arguments: `support::project_relative_path(context, text)` is the one place that turns a path argument into
an on-disk path (relative means relative to the project root). `editor.exec_file`, `project.export`,
`module.discover` and `view.screenshot` use it; a new command that takes an on-disk path must
too. `editor_application::run_export` makes `--export` and `--distribution` absolute against the working
directory first, because a command line is not a protocol client.

### Frame integration and headless mode

The `editor-core` layer calls `editor_context::tick` on each update. It polls the transports, dispatches
requests, advances imports, Play, screenshots, and frame tasks, forwards log events, and flushes the
server. In a window the application pushes `editor-ui` after the engine's `imgui_layer`.

`--headless` skips the UI layer. It uses the null platform and audio backend and leaves rendering off.
Headless scripting uses the null host by default. Use `--dotnet` to run C# in a headless Play session.

For screenshots, pass `--headless --offscreen --software-adapter`. The editor honours `--rhi` with
`--offscreen` and defaults to `auto`. D3D12 uses WARP and Vulkan needs a CPU device. Without
`--software-adapter`, a request for a real device falls back to the null device with a warning, and
`view.screenshot` returns `NOT_AVAILABLE`. Without `--offscreen`, selecting `d3d12` or `vulkan` in a
headless run logs a warning and has no effect. `view.debug_draw` also requires `--offscreen` when headless.

`--exec` runs a JSON array or NDJSON of requests through `headless_runner` (a leading UTF-8 byte order mark
skipped, `${project}` expanded per request to the project open at the time, `--keep-going`); an asynchronous
request is bounded by the dispatcher's `--timeout-seconds` in wall time, not by a frame count, and `editor.quit`
ends the run with its non-zero exit code. The command file is read and parsed by `editor_application::initialise`
(`headless_runner::load_command_file`) after `make_engine_desc` checked the arguments and the project and before
`boot_engine` starts the engine, so an unusable file is `BAD_ARGUMENTS` without an engine start; `run_exec` hands
the parsed requests to `headless_runner::run`. A startup scene the engine could not load is
kept by `engine::application::startup_scene_failure()`; `run_requests` writes it as the first output line,
`warning {code: "STARTUP_SCENE_FAILED", message}`, through `editor_application::startup_scene_warning()`, and
`apply_pending_project_open` emits the same event to every client after a restart. Neither changes the exit code.
`editor/src/main.cpp` maps the outcome to the exit code: 0 ok, 1 a
command (or `--export`) failed, 2 a startup or project failure (`editor::EXIT_STARTUP_FAILURE` in
`conjure/editor/headless_runner.h`, which main shares with `editor_application`: a failed `initialise()`, unless the
arguments are at fault, which includes `PROJECT_NOT_TRUSTED`, or a `project.open` whose restart failed for both
projects, after which `editor_application::apply_pending_project_open` calls `request_quit(EXIT_STARTUP_FAILURE)`; a
windowed editor whose `--project` cannot be opened starts on the start screen instead,
`falls_back_to_start_screen`), 3 bad arguments (a bad editor flag, an
option neither the editor nor the engine knows, which `make_engine_desc` refuses as `BAD_ARGUMENTS` before the
merge loads the project, a flag that makes the merged configuration `INVALID_CONFIG` while the project alone
validates, or an `--exec` file that is missing or does not parse), 4 a lost graphics device (only from the frame
loop of `run()`, in a window or a headless server, which reads the engine's own quit through
`engine::application::is_quit_requested()`; `--exec` and `--export` exit with what their requests reported, since
the runner's quit check reads only the editor's own quit); a response stream that fails mid-run (`--out` on a full
disk) also ends `--exec` with 2. When `editor_options::stdout_carries_protocol()` (`--ai-stdio`, `--exec`
without `--out`, `--export`), main replaces the console log sink with one that writes every line to standard
error, so standard output holds protocol lines only. `--export <dir>` sends `project.export {directory}`, plus
`distributionDirectory` when `--distribution <dir>` names the folder `conjure_runtime`, `conjure_shared`,
`shaders/` and `THIRD_PARTY_NOTICES.txt` come from, with `nethost.dll` and the Visual C++ runtime DLLs when it
holds them (the parser refuses `--distribution` without `--export`), and `checkStartup: false` with
`--no-check-startup`; without a distribution folder the reply warns that the runtime was not copied.
Export step 5 warns for a folder without the notices, for one without the runtime DLLs
when the runtime imports them (Windows, Microsoft's standard library) and for debug runtime DLLs, which it leaves
behind.

<a id="51-project-trust"></a>

### Project trust

Starting an engine over a project runs the project's code (`modules_subsystem` loads its module manifests, the
scripting subsystem its game assembly), so `editor_application` does that only for a project somebody answered
for. The pieces:

| Piece | Where | What it does |
|---|---|---|
| the answers | `project_trust` (`conjure/editor/project_trust.h`), owned by `editor_application`, reached by commands through `editor_context::trust()` | session answers in memory; remembered answers in the trust store, read on every question, written through `core::vfs::write_private_file`, believed only while `is_private_file` holds |
| the key | `project_trust::project_key` | `weakly_canonical(absolute(root))` as UTF-8 with forward slashes; an error (and therefore untrusted) for an empty, unresolvable or non-UTF-8 path |
| the gate | `editor_application::require_trusted`, called by `initialise`, `request_open_project` and `apply_pending_project_open` | `PROJECT_NOT_TRUSTED`; the last caller drops the restart with a WARN before the running engine is touched |
| who can be asked | `editor_application::can_ask_about_trust(options)` | a window without `--exec` and `--export`: `initialise` then boots without the project and raises the prompt; every other session fails |
| the startup decision | `editor_application::resolve_startup_project` -> `plan_startup` | static, no engine: open `--project`, leave it out as `unanswered`, or `PROJECT_NOT_TRUSTED`; `plan_startup` builds the one engine description `initialise` boots from, over the project let through and no other, so the windowed branch is tested headless |
| the prompt | `editor_context::raise_trust_prompt` / `trust_prompt` / `close_trust_prompt_for`, drawn by `editor_workspace::draw_trust_prompt` | context state that survives `rebind`; closed by `project.trust` for that project, by its opening (`bind_engine`) and by Cancel (`dismiss_trust_prompt`); the dialog's buttons are Open in Safe Mode, Trust and Open, and Cancel, Escape answers Cancel, and nothing acts behind it: the global shortcuts wait while it is up. A legacy `project.json` can also prompt for a rename through `offer_project_rename` and `rename_prompt()` |
| the commands | `commands_project.cpp`: `project.trust`, `project.revoke_trust`, `project.trust_state`, and the trust `project.create` records | the first two are `NOT_IN_BATCH` and need full control, the third is `READ_ONLY`; `load_project` gives `project.trust` the path errors of `project.open` |
| the store's place | `default_trust_store_file()` over `user_state_directory()` (`core/user_paths_*.cpp`); `posix_user_state_directory` in `core/user_paths.cpp` is the POSIX rule as a plain function, compiled and tested on every host | only `editor/src/main.cpp` calls it; a library user that names no file remembers nothing |

A new way to open a project must go through `require_trusted`, and a new command must not record trust as a
side effect: `project.create` is the one exception, and only for a folder it made itself. Nothing of an
untrusted project is read except its project file, which is data (`make_engine_desc` parses it to tell a missing
project from an untrusted one), unless somebody opens it in Safe Mode.

**Safe Mode** opens a project without its code, so it asks nobody and records nothing. It is held in three places, so
that no caller has to know about it:

| Place | What it holds back |
|---|---|
| the engine: `engine_config::runsProjectCode` false | `modules_subsystem` lets the module manager start the built-in modules only, `scripting_subsystem` stays on the null host and loads no assembly, and a cooked project's own runtime components stay closed. Only code sets the field, and `validate()` refuses it outside an editor |
| the boot: `editor_application::boot_engine` | every engine of the editor starts here, and one that runs the code of a project without an answer does not start |
| the commands: `command_flags::RUNS_PROJECT_CODE` | the dispatcher answers `SAFE_MODE` before the handler, for every sender. `play_controller` and `script_build`, which also start work without a command, ask `safe_mode()` or the same field themselves |

`editor_context::safe_mode()` reads the running engine's configuration, so there is no second copy that could differ.

### User configuration

Per-user preferences live in `<user config>/editor_settings.json`, never in a project: the active theme, the recent
projects, the UI scale, the code ligatures switch, the limits of the undo history, the question before a change too
large to undo, the dragged column widths, how rotations and colours are shown, and the choices that panels keep, such as
the Assets panel's view and the Console's levels (`conjure/editor/user_settings.h`).
`editor_application` resolves the folder (`--user-config`, else `platform::user_config_directory()`) and loads the
settings once, when it creates the context; every change is an atomic read-modify-write of the file, because several
editors may share it. The UI reaches core through `editor_ui_host`: the UI layer registers itself with
`editor_context::set_ui_host` while attached, `rebind` forgets it, and `editor.layout.reset` answers `NOT_AVAILABLE`
without a host (and `PROJECT_NOT_OPEN` without a project, since the start screen has no layout). The folder and the
settings survive `rebind`. [User settings](applications.md#user-settings) has the details, and [Startup
order](applications.md#startup-order) gives where the settings are loaded and the start-screen fall-back.

### Play-mode persist

`play_controller` owns the play session's pins (`persist_list`) and its edit log (`play_edit_log`). `play.persist`,
`play.unpersist` and `play.persisted` edit and list the pins; `play.stop` reads the pinned values before the snapshot
restore and applies them after it as one undo entry, built from existing commands only so undo and redo replay it.
The UI pins through `play_controller` directly, as UI state that never moves the scene revision.
[Play-mode persist and the play edit log](applications.md#play-mode-persist-and-the-play-edit-log) describes the
model, and [Play-mode persist in the UI](user-interface.md#play-mode-persist-in-the-ui) the inspector's pins, the
hierarchy's markers and the Persist panel.

### Themes

A theme is data: `conjure/editor/theme.h` parses a `.conjure-theme.json` with every problem reported by its member
path (a member that fails keeps the base theme's value, so the result is always complete; unknown members are
refused), serialises every member, and validates the readability rules with the private `core/theme_colour_math`
(WCAG luminance and contrast, CIELAB, CIEDE2000), which also holds `pull_back_mix`, the step-down search behind
`readable_mix`, the derived optional roles and the kit's disabled tokens. The 15 built-ins are the files
`core/themes/*.conjure-theme.json`: Midnight, Autumn, Deep Ocean, Aurora, Synthwave and High contrast, then nine
simple dark variations of Midnight, each with its own accent (Emerald, Citrine, Amethyst, Ruby, Tangerine, Teal,
Rose, Sky and Graphite). `core/themes/embed_builtin_themes.cmake` writes them into `builtin_theme_data.cpp` in the
build tree at build time, and `builtin_themes()` parses them once, thread-safely, in that order, with Midnight first
as the base the others fall back to.

`theme_library` (`conjure/editor/theme_library.h`) lists the built-ins and the user themes of `<user config>/themes`,
each with its problems (one that cannot be read, parsed or validated, or that takes a name already taken, is listed
and never applied), and resolves the active theme: the requested one when valid, its last valid version while its
file is broken, otherwise Midnight with one WARN. `revision()` moves whenever the active theme changes.
`editor_context` owns the library across `rebind`, points it at the user folder and lists the folder every
`THEME_WATCH_INTERVAL_TICKS` (30) ticks in `tick()`, reloading only when a name, size or write time changed.
`sync_themes()` requests `user_settings().activeTheme` and, when the revision moved, emits `theme.changed {active}`
and calls `editor_ui_host::request_theme_refresh()`. `core/commands/commands_theme.cpp` holds `editor.theme.list`,
`get`, `set`, `save` and `delete`, and `editor.preferences.get` and `set`: per-user UI state, never `MUTATES`.
`editor.theme.set` checks the name first and then answers `NOT_AVAILABLE` without a UI host; the others work
headless. How the UI applies a theme is described in [Themes in the UI](user-interface.md#themes-in-the-ui).

### The widget kit

Every editor surface and every module panel draws with `conjure_editor_kit`, which wraps Dear ImGui for the rest of
the editor: tokens resolved from the theme, twelve type roles baked into ImGui's font atlas with Fira Code's ligatures,
vector icons, the painter, `widget_scope`, and the controls, fields, containers, popups and data views. It depends on
`editor_core` for the theme and never on `editor_context`. `editor_layer` owns its `kit_context` and makes it current
while the workspace draws. ImGui is built with `IMGUI_ENABLE_TEST_ENGINE`, so the kit's four test-engine hooks live in
the archive `conjure_editor_kit_hooks`, which the ImGui target links as an interface dependency: every link that holds
ImGui resolves them, the engine and renderer tests included. `tools/check_style.py`'s kit-only rule keeps ImGui out of
every other editor source. [Widget Kit](widget-kit.md) describes all of it.

### The workspace

`conjure_editor_ui` draws the window: the menu bar, the toolbar, the docked panels and the status bar, or the start
screen while no project is open. `editor_layer` is the engine layer that draws it inside the frame the engine's
`imgui_layer` opened, and owns the kit context, the theme applier and the `editor_workspace`. The workspace keeps the
layout in `<project>/.conjure/editor_layout.ini` through the project's file system and builds the default layout
when the file has none. What the window asks or says goes through a `ui::prompt`
([Prompts](editor/guides/workspace-ui.md#prompts)).
The Scene and Game panels draw the editor and game cameras into render targets of their own
through the private `ui/scene_picture`, because the editor presents no scene camera to the back buffer. Panels own
only UI state and submit commands through the dispatcher as the UI client, and are destroyed by
`editor_layer::on_detach`, before the renderer goes. `editor_layer::on_attach` also sets the window icon from
`ui/editor_icon` (the logo's PNGs, generated into `ui/editor_icon_data.cpp`); the
[Branding and Application Icons](../project-reference/branding-and-application-icons.md) chapter covers the icon end
to end. [User Interface](user-interface.md) describes the shell, the panels, the pictures, persist and themes in the
UI.

### Modules

`editor_module_consumer` attaches the extension points of loaded modules: `editor.command` (`command_desc`), the kit's
`editor.kit_panel`, `editor.kit_icon` and `editor.kit_drawer` (`conjure/editor/kit_panel_desc.h`), and the legacy
`editor.panel` (`panel_desc`). Commands enter the registry with `owner = <module>` and `MUTATES | NO_UNDO` (a module
command cannot return an inverse). Each UI record is copied at attach, its texts into strings of its own; panels
enter the workspace through `sync_module_panels`, and icons the kit's registry through `editor_layer`. A module whose
panels use the legacy record is told once at each attach, in an INFO, that they draw in `COMPAT` and that the record is
deprecated. The consumer vetoes unloads while playing and strips every record on detach; after any attach or detach
the workspace makes every module panel again from the consumer's records, because a full reload detaches and attaches
in one call and the same owner and title then carry the draw function of the new binary. The engine loads its
modules before the editor exists, so `editor_context::install_module_consumer` joins the consumer to the loaded
modules as they are: each is validated and attached in load order, and none is unloaded or loaded again.

### Open items

A public `importer_registry` accessor on `asset_database` would replace the importer
inference of `reflection.asset_types`; `scene::root_index_of` and an id-independent `ecs::world_hash` would
simplify `entity.restore` and the restore comparisons.

### Related

- README: `engine/src/editor/README.md`
- C++ guide: [The editor](editor/guides/index.md), [The widget kit](editor/guides/widget-kit.md),
  [Themes](editor/guides/themes.md)
- 🛠 Handbook: [Applications](applications.md), [User Interface](user-interface.md), [Widget Kit](widget-kit.md),
  [Engine module](../engine/engine.md), [Modules module](../engine/modules.md),
  [Testing and Benchmarks](../development/testing-and-benchmarks.md)
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
Main thread only, except the stdio reader thread and the screenshot encode job: a capture is taken on the
main thread and encoded and written on a `core::jobs` job that posts the completion back (`screenshot_service`);
without a job system the encode runs inline. A JPEG XL screenshot (a `.jxl` path or `"format": "jxl"`) is encoded
inside that job by `renderer::encode_jpeg_xl`, which spreads libjxl's work over the same job system (waiting from a
job is safe) and writes the same bytes with or without workers. Sockets are non-blocking and polled on main.

The theme folder watch lists the folder on the main thread inside `tick()`, with no job and no file watcher thread.
`builtin_themes()` and the widget kit's catalogue are the process-wide constant state; the built-in themes are parsed
once, thread-safely. The UI draws inside the frame of the engine's `imgui_layer`, on the main thread, and rebuilds the
font atlas only outside that frame ([Threading Model](widget-kit.md#threading-model) of the widget kit).
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
- Commands: a `command_descriptor` in `core/commands/<group>.cpp` with a JSON schema, flags and a handler
  returning `command_outcome` (plus a fixture under `tests/editor/data/commands/<name>.json`); modules add
  `command_desc` records.
- Panels: an `editor_panel` subclass drawn with the widget kit and listed in the workspace's built-in panel table;
  modules add `kit_panel_desc` records, and the legacy `panel_desc` record, which receives the raw ImGui context,
  is deprecated ([Extension Points](widget-kit.md#extension-points) of the widget kit).
- Property drawers: `property_drawer_registry::set(kind, drawer)`; modules add `kit_drawer_desc` records.
- Built-in themes: a `core/themes/<name>.conjure-theme.json` file listing every member, added to
  `CONJURE_EDITOR_THEME_FILES` in `engine/src/editor/CMakeLists.txt` (Midnight stays first) and to the expected
  names of `test_theme.cpp`; it must pass `validate_theme`.
- Screenshot backends: `screenshot_backend` (`memory_screenshot_backend` for tests, the renderer backend over a
  `scene_view` and `read_back`): `begin` when the request is accepted, `prepare_frame` on every frame it waits,
  `frame_rendered` to tell the service a frame was drawn, `capture`, and `abandon` when the engine restarts or
  shuts down under a waiting request (the renderer may be gone, so nothing may be destroyed through it).
- Transports: a `protocol_transport` implementation added through `protocol_server::add_transport`.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/editor/` (`conjure_editor_tests`, label `editor`): one `test_<header>.cpp` per public header of the
three libraries, the command catalogue fixtures under `tests/editor/data/commands/` (`test_command_catalogue.cpp`
runs the inverse round trip of every mutating command; a fixture's `expectWithoutRenderer` replaces `expect` and
`expectAnyOf` in a build without the renderer, and `error.messageContains` requires a part of the error
message), `test_batch_command`, the per-area command files,
`test_protocol_robustness` (the corpus of broken lines), `test_ai_protocol_e2e` (a loopback session),
`test_headless_runner`, `test_ai_builds_grid_sweeper` (the Grid Sweeper command file, also the integration
scenario `tests/integration/test_ai_protocol_e2e.cpp`), the UI panels drawn inside `imgui_frame_scope` on the
null rhi, the widget kit's tests under `tests/editor/kit/` ([Testing](widget-kit.md#testing) of the widget
kit), and `test_editor_process` (label `process`, excluded from the default presets) spawning the real
`conjure_editor --headless --exec` (on Windows its console twin `conjure_editor_cli`, and the GUI editor for its
subsystem and streams). The CTest entry `editor.piped_command_list` (same label, `tests/editor/piped_command_list.py`)
pipes a command list into the built editor. A case whose name carries `[slow]` gets the label `slow` from the same side
file of `tests/editor/CMakeLists.txt`, so only the nightly presets run it. Every undoable fixture must change the
snapshot (the serialised scene and the project files) before its undo round trip counts; a fixture whose effect the
snapshot cannot see (an empty folder) says `"expectChange": false` with a `_comment` naming the case that checks it
instead. `editor_test_support.h` provides `headless_editor` (a headless `editor_application` over a scratch project with
an in-process client and a scratch `--user-config` folder of its own, `send` / `ok` / `fail`, snapshots for the inverse
round trips), `loopback_session` (a client of that editor on a loopback transport: the one to use when the token
handshake, the scope of a token or the audit log matter, because the in-process client is the editor's own and always
has full control), `read_json_lines` (the audit log as parsed records), `write_project` (a project written by hand,
which the editor does not trust by itself), the fixture file format and the `LOOPBACK_TCP` precondition probe. Project
trust in tests: `headless_editor` starts with `trustProject` set and no trust store, so nothing a case trusts is
remembered anywhere; a case that opens a second hand-written project calls `headless_editor::trust_project` first (one
made with `project.create` in a new folder is trusted already), and the process cases pass
`--trust-store <scratch file>` so the real executable never reads or writes the store of whoever runs the tests.
`docs/generated/editor_protocol.json` is the `editor.schema` dump; regenerate it with
`conjure_editor_tests --conjure-update-golden` when the catalogue changes, then rerun
`python tools/generate_agent_skills.py` in the same commit: it rewrites the command reference it generates from the dump
and the `--help` text (`HELP_TEXT` in `editor_options.cpp`). CTest `agents.skills_up_to_date` runs it with `--check` and
fails on drift, and `agents.skills_tool` is its self-test.

```
python tools/build.py --build-dir build/mod_editor --target conjure_editor_tests --test -R editor
```
<!-- doc-content:testing:end -->

<!-- doc-legacy-anchors:start -->
<a id="1-shape-of-the-module"></a>
<a id="10-tests"></a>
<a id="11-open-items"></a>
<a id="2-how-a-command-runs"></a>
<a id="3-undo-and-play-mode"></a>
<a id="4-the-protocol"></a>
<a id="5-frame-integration-and-headless-mode"></a>
<a id="6-the-workspace"></a>
<a id="7-modules"></a>
<a id="8-threading-model"></a>
<a id="9-extension-points"></a>
<a id="dependency-graph"></a>
<a id="editor"></a>
<a id="editor-module"></a>
<a id="headers"></a>
<a id="kind-module"></a>
<!-- doc-legacy-anchors:end -->
