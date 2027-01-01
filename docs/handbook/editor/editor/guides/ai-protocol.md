[Editor](../../../editor.md) → [Editor Architecture](../../editor.md) → [The editor](index.md)

# The AI control protocol
<!-- doc-template:guide -->

|---|---|
| Name | The AI control protocol |
| Module | Editor |
| `#include` | `conjure/editor/editor_command.h`, `conjure/editor/editor_error.h`, `conjure/editor/headless_runner.h`, `conjure/editor/protocol/access_token.h`, `conjure/editor/protocol/audit_log.h`, `conjure/editor/protocol/line_splitter.h`, `conjure/editor/protocol/loopback_transport.h`, `conjure/editor/protocol/protocol_message.h`, `conjure/editor/protocol/protocol_server.h`, `conjure/editor/protocol/protocol_transport.h` |
| Overview | [Protocol](../../protocol.md) |

<!-- doc-content:purpose:start -->
How an agent, a script or a test drives the editor: newline-delimited JSON over TCP, stdio or the in-process
loopback, and a command file for `--exec`. The wire types are `conjure/editor/protocol/protocol_message.h`, the
server `conjure/editor/protocol/protocol_server.h`, the transports `conjure/editor/protocol/protocol_transport.h`
and `conjure/editor/protocol/loopback_transport.h`, the framing `conjure/editor/protocol/line_splitter.h`, the
tokens `conjure/editor/protocol/access_token.h`, the audit log `conjure/editor/protocol/audit_log.h`, the error
codes `conjure/editor/editor_error.h`, the runner `conjure/editor/headless_runner.h`. The committed
`editor.schema` catalogue is `docs/generated/editor_protocol.json`.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
Usage and complete examples are described in the reference sections below.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Do |
|---|---|
| Start a server on the default port (47820, nine fallbacks) | `conjure_editor --project <dir>` (the UI) or `--headless --ai-port 47820` (headless, add `--trust-project` unless the project was trusted before); the bound port is written to `<project>/.conjure/ai_port` and the two tokens to `ai_token` and `ai_token_inspect` beside it; all three move to the new project's folder when `project.open` switches projects |
| Connect over TCP | read `<project>/.conjure/ai_port` and `ai_token`, connect to `127.0.0.1:<port>`, send `session.hello {"token": "<token>"}` first (see [Access tokens](access-and-audit.md#who-may-connect-and-what-a-client-may-do)) |
| Let a program look without letting it change anything | give it `ai_token_inspect` instead: it runs the commands flagged `read_only` and is refused the rest (see [Two tokens](access-and-audit.md#two-tokens-full-control-and-inspect-only)) |
| See what clients did | `<project>/.conjure/ai_audit.log`, linked acceptance and outcome for deferred commands (see [The audit log](access-and-audit.md#the-audit-log)) |
| Open a project the editor did not create | `project.trust {"path": "<dir>"}` once (the answer is remembered per user on this machine, outside the project), then `project.open`; `--trust-project` answers for one run. Until then `project.open` answers `PROJECT_NOT_TRUSTED` and a headless `--project` exits with 2: opening runs the project's scripts and native modules, and that is never implied (see [Project trust](headless-and-commands.md#project-trust)) |
| Look at or edit a project without running its code | `project.open {"path": "<dir>", "safeMode": true}`, or `--safe-mode` instead of `--trust-project`; needs no trust, and play, export, and script builds answer `SAFE_MODE` (see [Safe Mode](headless-and-commands.md#safe-mode)) |
| Talk over standard input and output | `conjure_editor --project <dir> --trust-project --headless --ai-stdio` (on Windows from a terminal, its console twin `conjure_editor_cli`; requests on stdin, responses and events on stdout, logs on stderr); without `--ai-port` the editor exits with code 0 once standard input has ended and every request sent before it is answered, so a command list can be piped in ([Piping a command list](#piping-a-command-list)) |
| Run a prepared command file and exit | `conjure_editor --project <dir> --trust-project --headless --exec commands.json [--out replies.ndjson] [--keep-going]` (on Windows `conjure_editor_cli`, which a shell waits for; without `--out` standard output carries only the NDJSON and the log goes to stderr) |
| Choose a token yourself | `--ai-token <t>` replaces the generated full-control token, `--ai-inspect-token <t>` the inspect-only one; either makes stdio and loopback clients present a token too. A command line is visible to other users of the machine, so prefer the generated tokens there |
| Discover commands, components, assets | `editor.schema`, `reflection.components`, `reflection.type`, `reflection.asset_types`, `editor.state` |
| Address an entity | by guid string or by hierarchy path `"Board/Cell_3"`, matched by name from the scene roots: a root's name alone is a one-segment path. A segment that matches several siblings answers `INVALID_ARGS` with their guids in `details.candidates`. An entity without a name shows as `#` and its index in the paths the editor answers; such a segment is for reading, so address the entity by its guid |
| Address a field | `transform.position.x`, `script.scripts[0].fields.mine`, `camera.cameraData.projection` |
| Attach a script whose fields point at other entities | `script.attach {entity, className, fields, entityRefs}`, naming each entity by guid (see [Attaching scripts](#attaching-scripts)) |
| Connect from a C++ test without sockets | `loopback_transport` added through `protocol_server::add_transport`, `loopback_client` on the other end |
| Keep an agent or CI run away from the user's own settings | `--user-config <dir>`: the folder of `editor_settings.json` (the theme, the recent projects, the UI scale, code ligatures) and of the user themes, in place of `%APPDATA%/Conjure` on Windows, `$XDG_CONFIG_HOME/conjure` (`~/.config/conjure`) on Linux or `~/Library/Application Support/Conjure` on macOS |
| Keep a value tuned while the game plays | `play.persist {entity, component?, path?}` while playing or paused; `play.stop` writes it back as one undo entry (see [Keeping values from play](#keeping-values-from-play)) |
| Replace, close or quit a scene that has unsaved changes | `discard: true` on `scene.new`, `scene.open`, `scene.close` and `project.open`; `editor.quit {saveChanges: true}` or `{discard: true}`. Without it they are refused (see [Unsaved changes](#unsaved-changes)) |
| Rename, move, duplicate, or delete files and folders | `asset.move`, `asset.duplicate` (see [Moving, renaming, and duplicating](#moving-and-duplicating)), `asset.delete`, `asset.delete_folder` (see [Deleting scenes and exporting](#deleting-scenes-and-exporting)) |
| Switch a component off, or check a value | `component.set_enabled`, `component.expect` (see [Component switches and checks](#component-switches)) |
| Change the editor's theme, code ligatures, box selection, value forms, undo limits, graphics, Game preview, or layout | `editor.theme.set {name}`, `editor.preferences.set {codeLigatures?, boxSelection?, preciseIntersect?, rotationForm?, colourForm?, undoSteps?, undoSizeMib?, warnUnrecorded?, graphicsBackend?, gpuValidation?, matchGameExposure?, gameShape?}`, `editor.layout.reset` (see [Themes, preferences and the layout](#themes-preferences-and-the-layout)) |
| Select a region of the Scene view | [`selection.box`](#selection-by-box) |
| Author the game's UI and its C# | `ui.create`, `ui.get`, `ui.edit {path, expectedRevision, ops}`, `ui.generate` (see [Game UI documents](#game-ui-documents)) |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The wire

To work on a [prefab](#addressing-an-open-prefab), put its `document` number beside `cmd`.

One request per line, one response per line, events between them, UTF-8, at most `MAX_MESSAGE_BYTES` (16 MiB) per line.
A longer line ends what is read of the client: the lines behind it are never read and get no answer, the requests sent
before it are still run and answered, and `MESSAGE_TOO_LARGE` follows as the last line the client reads, before it is
disconnected. Over TCP that line is not certain to arrive: what the socket has not taken by then is cut, so a connection
that ends without it, or in the middle of a line, can mean the same. `id` is an integer, a string or null and is echoed
verbatim; `args` is an object (`{}` when absent). Text that is not valid UTF-8 (a script saved in a legacy code page, a
path in one) reaches the client with U+FFFD in place of each bad byte, so every line still parses.

```
-> {"id":12,"cmd":"entity.create","args":{"name":"Player","components":{"transform":{"position":[1,0,1]}}}}
<- {"id":12,"ok":true,"result":{"guid":"a9e2c0d4-...","name":"Player","revision":42}}
<- {"id":13,"ok":false,"error":{"code":"ENTITY_NOT_FOUND","message":"No entity 'Maze/Wall_99'","details":{}}}
<- {"event":"selection.changed","seq":913,"frame":8812,"data":{"guids":["a9e2c0d4-..."],"primary":"a9e2c0d4-..."}}
```

- The first request of a TCP or stdio client is `session.hello {clientName?, token?}`; it answers
  `protocolVersion`, `engineVersion`, `schemaHash`, `clientId`, `headless` and `access` (`"full_control"` or
  `"inspect"`: what the client may run). A TCP client must send a token with it.
- The first line of a connection must be a request. A client that opens with anything else (text that is not
  JSON, JSON without `cmd`, an empty line) gets `PARSE_ERROR` or `INVALID_REQUEST` and is disconnected. After
  a first request a malformed line is answered and the connection stays.
- The server takes up to 8 TCP clients at once; a further client receives one `BUSY` line with id null and is
  closed.
- A new client receives every event except `log` and `command.executed`; `session.subscribe {"events":[...],
  "minLogLevel":"warn"}` changes that. Under backlog pressure log events are shed and `events.dropped` says so.
- Asynchronous commands (flag `async`: `script.compile`, `module.build`, `view.screenshot`, `play.step`,
  `editor.wait_frames`, `editor.exec_file`, `project.export`, `asset.duplicate`, `entity.bounds`, and the four prefab
  commands that wait for their asset, see [Prefabs](#prefabs)) answer when they finish, frames later; at most eight
  left pending per client (`BUSY`), each timing out after `--timeout-seconds` (`TIMEOUT`, default 120 s), except
  `project.export` ([Exporting](#deleting-scenes-and-exporting)) and `asset.duplicate`, which take as long as they
  take. `entity.bounds` and the prefab commands also carry `sync_in_batch`: inside `editor.batch`, or an undo or redo
  step, they answer at once. Every other asynchronous
  command is `not_in_batch`. A `project.open` restarts the engine and answers every pending request with
  `CANCELLED`. While a path field's system dialog is up the editor stands still, so every request waits for it; the
  dispatcher moves the pending deadlines on by the time the dialog was up (`command_dispatcher::extend_deadlines`),
  so none times out for it. A windowed editor counts as run by a person: a press on "...", by a person or by a tool
  that drives the real mouse, holds the protocol until a person closes the dialog. A headless, `--exec` or
  `--export` session has no picker.
- A headless session that serves the protocol (`--ai-stdio`, `--ai-port`, or plain `--headless`, which serves the
  default port, a bounded `--frames` run included) is paced: its frames come at 60 a second, or at `--target-hz`, and it
  sleeps between them. A request is answered within one frame, as in the window. Requests are taken once a frame, 256 at
  most, so a client that waits for each answer before it sends the next gets one request per frame: send without
  waiting, or use `editor.batch`. Every frame simulates 1/60 s and a frame that comes late is not made up, so at the
  default rate game time is at most real time, and `--target-hz` changes the speed of the game with the frame rate (120
  plays at twice real time). The frames a command waits for (`editor.wait_frames`, a play test) pass in real time, and
  `--timeout-seconds` counts the same seconds: fewer than 7,200 frames fit into the default 120 s. `editor.exec_file`
  is paced too, and its reply times out as a whole: what ran before the timeout stays and the rest never runs, so a
  long command file belongs to `--exec`. `--exec`, `--export` and a headless session without a transport
  (`--ai-port 0` without `--ai-stdio`) run their frames back to back.
- Requests pipelined behind a `project.open` run on the new project. `project.open` answers at once (`pending:
  true`) and the engine restarts at the end of the frame, so once a request leaves an open pending, the requests
  polled after it in that frame are held, in order, and dispatched first in the next frame, after the restart,
  within the same per-frame cap (256 by default). When the open does not happen, they run on the project that is
  open then, and a `PROJECT_OPEN_FAILED` warning says so ([Warnings](#warnings)). The held requests of a client
  that disconnects meanwhile are dropped, as the server drops its backlog.
- In a window, requests wait until the project's files are imported ([Requests while a project is
  imported](#requests-while-a-project-is-imported)).
- `editor.exec_file` stops dispatching while a `project.open` is pending, its own file's or another client's, so the
  rest of the file never runs on the project about to close: the restart cancels it (`CANCELLED`). An open dropped
  before its restart lets the file go on.
- `editor.state` answers `{project, scene, playState, revision, selection, headless, offscreen, port, clients,
  agents, frame, trustPrompt, safeMode, scriptHost, nonRunningScripts}`. `clients` includes every connection, even the
  AI Session panel. `agents` counts the TCP and stdio [agents](../../../project-reference/glossary.md) shown in the
  status bar. A client that must present a token (every TCP client, and a stdio client when a token was
  set) counts once its `session.hello` carried a valid one. `trustPrompt` is the folder the editor window asks
  about ([Project trust](headless-and-commands.md#project-trust)), or null. `safeMode` is true while the project is
  open in [Safe Mode](headless-and-commands.md#safe-mode). `scriptHost` and `nonRunningScripts` are
  the same fields that `play.start` returns ([Play mode](#play-mode)).
- Every mutating result carries `revision`; `scene.changed {revision, label}` follows it.
- `selection.changed {guids, primary}` follows every selection change (also a change of the primary alone, and
  `play.stop`'s restore); `primary` is null when nothing is selected, as in `selection.get`. In the same way
  `entity.set_parent` to the root answers `parent` null, as `entity.get` does for a root.

| Error code | When |
|---|---|
| `PARSE_ERROR`, `INVALID_REQUEST`, `MESSAGE_TOO_LARGE` | the line is not JSON (or not valid UTF-8), not a request, or too long; `id` is null, except that `INVALID_REQUEST` echoes an integer or string `id` the object carried. A line that is too long ends the client's input: nothing behind it is read, the requests before it are run and answered first, and `MESSAGE_TOO_LARGE` is the client's last line before it is disconnected (over TCP it can be cut). The first two keep the client connected, unless the line is the client's first: then it is disconnected at once. `INVALID_REQUEST` also answers `history.undo`, `history.redo`, `history.clear`, `scene.new`, `scene.open`, and `scene.close` while any client has an [active group](#grouped-edits), including the sender |
| `UNKNOWN_COMMAND` (`details.didYouMean`, empty for a name over 128 bytes; the message quotes at most 128 bytes of it), `INVALID_ARGS` (names `args.<path>`) | the request |
| `ENTITY_NOT_FOUND`, `COMPONENT_NOT_FOUND`, `TYPE_NOT_FOUND`, `ASSET_NOT_FOUND` | a reference did not resolve; `ASSET_NOT_FOUND` is an asset reference (uuid or asset path) that names no asset in the database |
| `PATH_NOT_FOUND` | a reflection path does not resolve, or a file or folder a command needs does not exist: the `asset.import` source, the `scene.open` file, the `project.open` folder or its project file, the `editor.exec_file` file, a script, the `module.discover` directory, the `distributionDirectory` of a `project.export` that copies the runtime, or the editor's own `player/` folder when it lacks a file and no `distributionDirectory` is given, the source file of a registered asset (`asset.set`, `asset.delete`, `asset.reimport`, `prefab.apply`, and `asset.restore` with `metaBase64` alone, the undo of an importer change) |
| `PROJECT_NOT_OPEN`, `SCENE_NOT_OPEN`, `WRONG_PLAY_STATE` (`details.state`), `PROJECT_NOT_TRUSTED` (`details {path, state, prompt}`) | a precondition; the last one is `project.open` of a project nobody answered for on this machine: send `project.trust` first (`prompt` says whether the editor window asks its user as well) |
| `NOT_AVAILABLE`, `IO_ERROR`, `COMPILE_FAILED` (`details.diagnostics`) | the environment: a null backend, a file, a build, or a request that waits for a project reopen (`project.export` after an `assets_root` or `modules` change). `IO_ERROR` is a file or folder that exists but cannot be read (a directory where a file is expected or a file where a folder is, a denied access, a scene file that does not load) or a write that failed, never a missing one (`script.reload` answers `PATH_NOT_FOUND` when no assembly was built yet, `STALE_STATE` when a script changed since the build, and `IO_ERROR` when the runtime cannot load the one that exists) |
| `BUSY`, `TIMEOUT`, `CANCELLED` | the asynchronous queue, a concurrent export, or a [script build](#working-with-script-assets). `play.start` also answers `BUSY` during a pending project restart. Cancelling an export or replacing a project while a request waits for imports can return `CANCELLED`. |
| `STALE_STATE` | an asynchronous command found that the scene, the play state or its target changed between its dispatch and its completion; it changed nothing (the [prefab commands](#prefabs), `view.screenshot`); also a `ui.edit` whose `expectedRevision` is not the document's (`details.revision`), and a request that [waited for the imports](#requests-while-a-project-is-imported) while another scene was opened or the play state changed |
| `READ_ONLY_MOUNT` | the command would write into the engine's content (`engine://`) or a module's (`modules://`); it changed nothing ([Importing and editing assets](#importing-and-editing-assets)) |
| `UI_CONTRACT_NAME_TAKEN` | a UI contract name another document of the project, the generated code or the UI library takes; the message names both files, and `ui.edit` and `ui.generate` list every problem in `details.diagnostics` ([Game UI documents](#game-ui-documents)) |
| `UNDO_TOO_LARGE` (`details {label, reason, neededBytes, limitBytes, limit, allowable}`) | the change is too large for the undo history; nothing was changed ([A change too large to undo](#a-change-too-large-to-undo)) |
| `SAFE_MODE` | the command would run the project's code, which is off in [Safe Mode](headless-and-commands.md#safe-mode); nothing ran. `project.trust`, then `project.open`, turns it on: a decision for the user |
| `UNAUTHORISED`, `INTERNAL` | the handshake (a first request without a token where one is required: answered once, then the client is disconnected; a later `session.hello` with a wrong token: answered, the client stays), a command the client's token does not open (`details {required, granted}`; the client stays), an invariant |

If a failed `editor.batch` reports `details.batchUnchanged: false`, inspect the scene and files before
retrying. The editor could not confirm a complete rollback.

### Requests while a project is imported

An editor window opens before every new or changed file of the project is imported, and imports the rest while it runs.
A file that was never imported has no type yet, and what it uses is unknown, so an answer about it would be wrong. The
requests of every client therefore wait until all of them are imported, and are then carried out, each client's in the
order they were sent. A client need not do anything but wait: no timeout runs for a request that is held. An editor
started with `--headless`, `--exec` or `--export` has every file imported before its first request.

- **Not held:** `session.hello`, `session.ping`, `session.subscribe`, `project.trust`, `project.trust_state`,
  `editor.quit` and `project.open`, unless the client has an earlier request waiting: then they keep their place behind
  it. `project.cancel_export` never waits.
- **How far it is:** a `progress` event with the `operation` `assets.import` for each new percent, with the `fraction`
  and a `message` such as `Importing 1220 / 3400`. The fraction 1 says that the list has ended, not that every file was
  imported: a file that failed counts as done, and the log has its error.
- **Another scene or play session:** a request is meant for the scene and the play state it was sent to. When either
  changed while it waited, a command that edits the scene, `scene.save`, `scene.save_as`, `scene.close`, `play.start`,
  `history.undo`, `history.redo` and `history.clear` answer `STALE_STATE` and change nothing, and so does an
  `editor.batch` that holds a scene edit or a save. A change that the client's own earlier request made does not count,
  so `scene.open` and the edits behind it work as always. The commands of an `editor.exec_file` that waited are treated
  the same.
- **Every other request runs on what is open now:** the `asset.*`, `selection.*` and `view.*` commands, `play.stop`,
  `scene.open` and `scene.new` among them. An `ok` is therefore no proof that the scene is still the one you knew: ask
  `editor.state` when it matters.
- **Unsaved changes:** `discard: true` in a request that waited does not cover changes made to the scene meanwhile; it
  answers `INVALID_ARGS`.
- **Another project:** when one is opened, the requests that waited for the old project's files answer `CANCELLED`.
- **A client that disconnects** loses its waiting requests, except a `project.export`, what it sent before that, and an
  `editor.quit` or `project.open` behind it: those are still carried out. `project.cancel_export` drops the client's own
  export that still waits; its request answers `CANCELLED`.

When the person at the window asks for something that has to wait for files as well, the waiting requests go first:
before Play all of them, before a scene opens or a prefab is placed those that can change the scene or the play state.
Play always has to wait while files are left. A scene or a prefab whose files are all imported does not: it opens or is
placed at once, and the scene edits that were still waiting when another scene opened answer `STALE_STATE`.

```
<- {"event":"progress","seq":57,"frame":412,"data":{"operation":"assets.import","fraction":0.35,"message":"Importing 1220 / 3400","clientId":0}}
```

### Piping a command list

A script can write a list of requests to a headless `--ai-stdio` editor, close the pipe and then read the answers. Every
request that arrived before the end of input is taken and answered, 256 a frame, and the editor then exits with 0 (with
`--ai-port` it keeps running for its TCP clients). The script may write its whole list before it reads anything.

The requests do not wait for each other:

- The requests behind an asynchronous one (`editor.wait_frames`, `script.compile` and the others above) run while it is
  still pending.
- While eight are pending, a further asynchronous request answers `BUSY` and did not run.
- `editor.quit` ends the session without the answers still pending. It waits for a running `project.export` only.
- A request that never completes holds the session until it answers `TIMEOUT`.

A list whose steps depend on each other belongs to `--exec`, which waits for each answer ([The headless
runner](#the-headless-runner)). The exit code is 0 also after a line past the size limit: `MESSAGE_TOO_LARGE` as the
last line is the sign of it.

## Who may connect, and what a client may do

The port is a loopback port that every program on the machine, and a web page through the browser, can reach,
so a TCP client must open with `session.hello` and one of the two tokens the editor writes next to `ai_port`:
`ai_token` opens every command, `ai_token_inspect` only the commands flagged `read_only`. Every command a
transport client sent is recorded in `<project>/.conjure/ai_audit.log`. The rules, the limits and the C++ side
(`access_token.h`, `audit_log.h`) are on their own page: [Access tokens and the audit log](access-and-audit.md).

**Paths in arguments.** A relative on-disk path is relative to the project root, never to the directory the
editor was started in: `editor.exec_file {path}`, `project.export {directory, distributionDirectory}`,
`module.discover {directory}`, `view.screenshot {path}` and `asset.import {source}`
(a source that is no asset path). `..` is allowed, and the answers of `project.export`, `script.reload` and
`view.screenshot` name the absolute path that was used. While no project is open a relative path is left to
the editor's working directory. An empty `directory` of `module.discover` is the project root. `project.create`
and `project.open` name a project and take their `path` as the operating system resolves it. On the command
line `--export`, `--distribution` and `--exec` are relative to the working directory, as in any shell.

**Files a command replaces.** `asset.import` (when it copies a file in), `asset.restore`, `script.create` and
`script.write` replace each file in one step. The new bytes go into a temporary file beside the old one, which is
flushed to disk and then renamed over it. A write that fails part way, or a replace the system refuses, leaves the
old file whole, and the answer is `IO_ERROR` naming the file and the cause. Undo uses `asset.restore` for
`asset.set`, `asset.delete`, and an `asset.import` that replaced a file. Undo of `script.delete` uses
`script.write`. A connected [prefab Apply](#compare-and-change-one-copy) uses `prefab.restore_files`.

- `asset.restore` decodes `contentBase64` and `metaBase64` before it writes anything. When the `.meta` cannot be
  replaced after the asset was, the asset gets its old bytes back, or is removed when it is new, so both files
  stay as they were. Should that fail as well, the answer says so.
- `script.create` and `script.write` also create `Game.csproj` beside the project file when missing. If writing
  the script fails, the command tries to remove the new project file.

## The catalogue

Use `editor.schema` to read the title, summary, flags, and argument and result schemas for each command.
The built-in catalogue has 149 commands in 21 groups.

`session.*`, `editor.*` (`schema`, `state`, `batch`, `begin_transaction`, `end_transaction`, `wait_frames`,
`exec_file`, `quit`, `layout.reset`, `theme.list`, `theme.get`, `theme.set`, `theme.save`, `theme.delete`,
`preferences.get`, `preferences.set`), `history.*`, `project.*` (incl. `export`, `trust`, `revoke_trust`,
`trust_state`), `scene.*`, `entity.*` (`create`, `create_many`, `destroy`, `destroy_many`, `restore`, `duplicate`,
`rename`, `set_parent`, `set_transform`, `set_enabled`, `get`, `find`, `bounds`, `copy`, `paste`),
`component.*` (`add`, `remove`, `set`, `set_many`, `set_enabled`, `get`, `list`, `expect`), `selection.*`,
`asset.*` (`list`, `info`, `importers`, `import`,
`reimport`, `create_folder`, `create_material`, `set`, `move`, `duplicate`, `delete`, `delete_folder`, `restore`,
`unload_unused`), `prefab.*` (`open`, `save`, `close`, `changes`, `create`, `instantiate`, `apply`, `revert`,
`unpack`, `restore_files`), `ui.*` (`create`, `get`, `edit`, `registry.edit`, `generate`),
`script.*` (`create`, `read`, `write`, `delete`, `list`, `open`, `compile`, `reload`, `gc`, `attach`, `relink`),
`play.*` (`start`, `stop`, `pause`, `resume`, `step`, `state`, `persist`, `unpersist`, `persisted`), `input.*`,
`render.resolved_settings`, `view.*` (`screenshot`, `set_camera`, `get_camera`, `focus`, `pick`, `mode`, `set_mode`,
`debug_draw`, `set_debug_view`, `debug_view`), `physics.*`, `reflection.*`, `module.*`, `profiler.frame_stats`,
`console.*`.

Flags: `mutates`, `no_undo`, `async`, `sync_in_batch` (an `async` command that answers at once inside a batch),
`requires_project`, `requires_scene`, `editing_only`, `playing_only`, `not_in_batch`, `on_disk` (an undoable
change to the project's files, not to the scene, so it leaves the scene's [unsaved changes](#unsaved-changes) alone; see
also the warning below), `read_only` (open to inspect-only clients, see above), `deletes` (its purpose is to take
something out of the scene or the project; [too large to undo](#a-change-too-large-to-undo), it always asks the person
at the window).

18 events: `log`, `selection.changed`, `play.state`, `scene.changed`, `scene.loaded`, `progress`,
`script.compiled`, `script.reloaded`, `asset.imported`, `module.state`, `command.executed`, `client.connected`,
`client.disconnected`, `events.dropped`, `warning`, `persist.changed`, `persist.applied`, `theme.changed`.

`view.screenshot {path, width?, height?, camera?, gameUi?, format?, debugView?, waitFrames?}` answers `{path, width, height,
frame, format}`. It writes a PNG unless the path ends in `.jxl` or `format` is `"jxl"`: then a lossless JPEG XL with the
same pixels, usually a third to a half of the PNG's size. A `format` that contradicts a `.png` or `.jxl` path is
`INVALID_ARGS` (details in
[Headless mode and the command model](headless-and-commands.md#picking-screenshots-camera-console)). `debugView`
(`"lit"` by default, or `"ambient_occlusion"`) is the picture's own shading, whatever the Scene panel shows.

You can request `view.screenshot` through `"game"` or an entity camera straight after opening a scene,
moving the camera, or moving its parent. The first capture uses the camera pose from the same frame as
the objects it sees, including interpolation during Play. A parent move also shows up while paused.
Leave `waitFrames` at zero for this. Use it when you actually want more frames to pass.

A lit picture through `"game"` or an entity camera includes the visible game UI at the requested size.
Set `gameUi` to false for the scene alone. The default `"editor"` camera and ambient occlusion omit the game UI.
A camera lost during the wait gives `STALE_STATE` if it is still missing at capture.

With no enabled camera during Play, `"game"` captures the game UI alone over black at the Game panel's picture
size, or the window's size without a panel. The reply gives the actual `width` and `height`. With `gameUi` false
or no UI on screen, the request answers `COMPONENT_NOT_FOUND`. If the game stops, its UI stops painting, or the
Game panel is hidden while this UI-only request waits, it answers `STALE_STATE`.

`view.get_camera` and `view.mode` are `read_only`, so an inspect-only client may run them. Both answer `zoom`: in
the 2D view its zoom in percent (100 at the orthographic height `view.set_mode {"mode":"2d"}` sets), null in 3D.
`view.mode` answers `{mode, orthographic, zoom}`. `view.get_camera` answers the editor camera (`position`, `target`,
`fov` in degrees, `orthographic`, `orthographicHeight`, `near`, `far`, `autoFar`) with the view's `mode` and `zoom`.
While `autoFar` is true the far plane follows the size of the scene. A number for `far` in `view.set_camera` fixes it,
and `null` lets it follow the scene again.

`view.debug_draw {physics?, bounds?, icons?, grid?, gizmos?, info?}` turns the Scene view's own overlays on and off, as
its options strip does, and answers all six flags. A flag it is not given keeps its value. `icons`, `grid`, and `gizmos`
start on, the others off. `icons` covers the marks of lights, cameras, and sound sources, and the shape of each light
and camera. `gizmos` covers the transform gizmo and the game camera's frame, and `info` the stats card and the
cursor chip. The Scene panel alone draws these overlays: no Game view, screenshot, or exported game shows them. The
flags are kept in memory only, never on disk. Headless without `--offscreen` the command is `NOT_AVAILABLE`.

### Check Colliders Before Play

With a scene open and physics enabled, add a box collider at the origin. After `session.hello`,
send one request per line. These reads work in Edit, even before the first simulation step.

```text
{"id":1,"cmd":"physics.raycast","args":{"origin":[0,0,5],"direction":[0,0,-1],"all":true}}
{"id":2,"cmd":"physics.overlap_sphere","args":{"center":[0,0,0],"radius":1}}
{"id":3,"cmd":"view.pick","args":{"mode":"physics","origin":[0,0,5],"direction":[0,0,-1]}}
```

On a table with a rigid body and a collider on a child leg, the ray names the table in `guid` and
the leg in `part.guid`. The physics pick names the leg in `guid`. The sphere lists each overlapping
owner once in `entities`, with its contributing `part`. Rays and overlaps include static bodies and
skip triggers by default. Use `includeStatic`, `includeTriggers`, `layers`, and `ignore` to filter
them. Physics picking uses the defaults. With physics unavailable these reads return `NOT_AVAILABLE`.

- A ray normally returns the closest hit. With `all` it also returns up to 64 hits in `hits`,
  nearest first. A part contributes only its closest hit. Both sides of a triangle count. A miss has `"hit": false`.
- The sphere accepts `maxResults` from 1 to 4,096 (default 256). `truncated` means the buffer
  filled. There may be exactly that many matches.

In Edit the first of these reads builds a
[snapshot](../../../engine/physics/guides/physics-world-and-queries.md#query-snapshots)
of current colliders. Move the box, undo the move, or redo it, and the next read builds a fresh
world. Unchanged reads share it. A collision mesh that finishes loading also invalidates the snapshot.
Every Edit query reads the selected project file again for the layer table, even if the size and time are
unchanged. A different table rebuilds the snapshot without changing the open project or its Undo history.
If the file cannot be read or parsed, the query fails. Repair the file and retry.
In Play and Pause the same requests see bodies already in the simulation. A query never steps it
to finish creating a pending body.

### Themes, preferences and the layout

These commands change per-user UI state, like the selection: nothing is recorded for undo and the revision
stays.

- `editor.layout.reset {}` rebuilds the workspace's default layout, replacing the project's saved one, and answers
  `{}`. It answers `PROJECT_NOT_OPEN` on the start screen, which has no layout, and `NOT_AVAILABLE` without a
  workspace (`--headless`, or no UI layer attached).
- `editor.theme.list`, `editor.theme.get`, `editor.theme.set`, `editor.theme.save` and `editor.theme.delete`
  list, read, choose, save and delete the editor's themes. Choosing a theme needs the workspace (`NOT_AVAILABLE`
  headless); the other four work everywhere. Each change of the active theme emits `theme.changed {active}`. The
  arguments, the answers and the errors are on [Themes](themes.md#theme-commands).
- `editor.preferences.get` answers `{activeTheme, uiScale, codeLigatures, boxSelection, preciseIntersect,
  rotationForm, colourForm, undoSteps, undoSizeMib, warnUnrecorded, graphicsBackend, gpuValidation,
  matchGameExposure, gameShape, gameShapes}`. `editor.preferences.set` accepts all except `activeTheme`, `uiScale`,
  and `gameShapes`. It changes the supplied preferences and saves them (`persisted` false when they are kept for
  this session only). With none it answers `INVALID_ARGS`. Both work headless too.
  - `codeLigatures` switches the code font's ligatures ([Fonts and code ligatures](fonts.md#code-ligatures)).
  - `graphicsBackend` (`"auto"`, `"d3d12"`, or `"vulkan"`) and `gpuValidation` (`"off"`, `"debug_layer"`, or
    `"gpu_based"`) apply the next time the editor starts or opens a project.
  - `gameShape` names a visible Game preview. Send `{"gameShape":"9:16"}` for portrait or `{"gameShape":"free"}`
    to fit the panel. Read `gameShapes` for available names and their `width`, `height`, and `pixels`. Zero sides
    mean Free Aspect. Otherwise the sides are pixels when `pixels` is true and a ratio when false. Unknown,
    hidden, or unsupported choices return `INVALID_ARGS`. Headless editors save the choice for the Game panel.
  - `matchGameExposure` lets the lit Scene view follow the brightness of the game camera.
  - `boxSelection` chooses `"intersect"`, `"origin"`, or the default `"encompass"`.
    `preciseIntersect` defaults to `false`. Only `"intersect"` uses it.
  - `rotationForm` (`"angles"` or `"quaternion"`) and `colourForm` (`"rgba"`, `"rgba255"`, `"hsva"`, `"hex"` or
    `"integer"`) are how the Inspector shows a rotation and a colour whose row has no form of its own. They change
    nothing in what a command reads or answers.
  - `undoSteps` (16 to 10000) and `undoSizeMib` (64 to 65536) limit the undo history. A lower limit drops the oldest
    steps at once.
  - `warnUnrecorded` is whether the editor window asks before [a change too large to
    undo](#a-change-too-large-to-undo). It changes nothing for a client.

### Selection by Box

With a scene open, `selection.box` uses the editor camera in 2D or 3D. It follows the same
[selection rules](workspace-ui.md#selecting-with-a-box) as the Select tool, including the centres of shown
Scene icons. It changes the selection without adding an Undo step.

The first request turns on precise Intersect for this user. The second follows those preferences and selects
the middle half of the view along each axis. Send each request on its own line.

```json
{"id":1,"cmd":"editor.preferences.set","args":{"boxSelection":"intersect","preciseIntersect":true}}
```

```json
{"id":2,"cmd":"selection.box","args":{"from":[0.25,0.25],"to":[0.75,0.75],"aspect":1.5,"viewportHeight":800}}
```

- `from` is the press and `to` the opposite corner. Each coordinate runs from 0 to 1, with `[0,0]` at the top left.
  `mode` defaults to `"replace"`. Use `"add"` for Shift or `"toggle"` for Ctrl.
- To override the preferences for just this request, supply `style`, `precise`, or both. For example, send
  `"style":"intersect","precise":false` to use ordinary bounds without changing the next drag.
- For coordinates taken from a Scene screenshot, give its height in pixels as `viewportHeight` and its width
  divided by that height as `aspect`. The example uses 1200 × 800. Omit these to use the last Scene dimensions,
  initially 16:9 and 720 pixels. `aspect` must be positive. An explicit `viewportHeight` must be an integer from
  1 to 16384. Precise queries also require the rounded width to be in that range. Invalid dimensions return
  `INVALID_ARGS` before the selection changes.

`picked` lists the GUIDs hit by the box. `guids`, `entities`, `count`, and `primary` describe the resulting
selection. `candidates` counts the entities considered, counting a drawable with an icon just once. The reply
reports the effective `style` and `precise`, and includes `viewportHeight` only when `precise` is true.
Without renderer support, Intersect uses bounds and reports `precise: false`.

### Project settings and undo

`project.set_settings {settings, replace?, text?}` applies a JSON merge patch to the editor's current project.
With `replace: true`, `settings` supplies the whole project. The editor validates the result, saves the open project
file (`<name>.cnjr`) atomically, and returns the updated project information.

Several editors may have one project open, and a person may edit the file by hand. The editor therefore reads the file
again for every save, `project.save` included, and holds a lock in the project's `.conjure` folder from that read to the
write:

- While another editor holds the lock, the answer is `IO_ERROR` ("Another editor is saving the project file. Try
  again.").
- A merge keeps what somebody changed in other members meanwhile, members the editor does not know included. When the
  same setting was changed, it answers `STALE_STATE` and names the setting; a `replace` and `project.save` do so for any
  outside change. Nothing is saved then.
- A file that is missing or cannot be read is `IO_ERROR`, one that is no valid project is `STALE_STATE`, and neither is
  written anew.

The object layers, the collision layers with their pairs, and the sound groups cannot change while the game plays:
`WRONG_PLAY_STATE`.

A merge is also refused, with `INVALID_ARGS`, when the project could not start with its result. The editor asks
`project::startup_problems()`, which checks the settings as a start with a window does: the engine configuration, the
physics settings while physics is enabled, and the audio settings while audio is enabled. A window size of 0, the null
graphics device and a sample rate outside 8000 to 192000 are refused this way. A problem the project already has stops
no other edit, so a broken project can be mended one setting at a time. Settings that need each other go into one
request or in the right order: `time.fixed_hz` below 10 needs a longer `time.max_frame_delta_seconds`. A `replace` is
not checked this way, so an undo and a batch rollback can always put back what was there.

Undo sends a replacement. Its inverse carries the bytes the file had before the edit in `text`, so Undo puts the file
back exactly. The editor omits `text` for a file with the legacy `rendering.anti_aliasing` key; Undo then writes the
previous settings in the standard `project::to_json()` format. When the file was changed outside since, Undo and Redo
put back only the settings of their own step ([Undo and changes made outside](#undo-and-changes-made-outside)).
The same rule applies when `ui.create` updates the registry and default font.

A client supplying `text` must send a string with `replace: true`. The text must parse as a project without
the legacy key. The editor compares the parsed time settings and the two `project::to_json()` documents.
If they differ, it returns `INVALID_ARGS` without writing. Otherwise, it writes the text verbatim and uses
the project parsed from it, preserving the original precision of `time.fixed_hz`.
See [Rendering settings](#rendering-settings) for the migration rules.

### Rendering settings

The rendering settings a view uses resolve from layers: the engine defaults, the project's `rendering.defaults`,
per group the scene's winning `render_settings` component, and a camera's `post_process` overrides. These commands
read and write those layers:

- `render.resolved_settings {camera?}` answers `{settings, sources, sceneEntities, ambiguous, postProcessDisabled}`.
  `camera` is `"editor"` (the default: what the Scene panel renders with), `"game"`, or a camera entity by guid or
  hierarchy path. `settings` holds all four groups (post process, shadows, SSAO, anti-aliasing), `sources` names
  each group's layer (`"project"`, `"scene"` or `"camera"`; shadows and anti-aliasing have no camera layer),
  `sceneEntities` the guid of the scene layer's winner per group, and `ambiguous` whether two components share a group's
  top priority. `postProcessDisabled` is true when the camera turns post-processing off, and for the editor camera
  while the Scene panel is in 2D, which skips post-processing. The anti-aliasing group is the layers' value: a script's
  override
  (`Rendering.AntiAliasing`) is not reflected, and the sample count actually used shows as `profiler.frame_stats`
  `renderer.msaaSampleCount`. It is `read_only` and works headless. Errors: `SCENE_NOT_OPEN` (a camera other than the
  editor's without a scene), `ENTITY_NOT_FOUND`, `COMPONENT_NOT_FOUND` (an entity without a camera, or `"game"` when the
  scene has no enabled camera), `INVALID_ARGS`, and `NOT_AVAILABLE` without the renderer or before the engine has
  published its rendering defaults.
- With the renderer, an edit of `rendering.defaults` through `project.set_settings` never makes the file worse. A
  merge is refused when it adds a problem at a new path, or leaves an existing problem in a member it sets. A `replace`
  (what an undo sends) is refused only for a problem the defaults the project was opened with did not have. A
  refusal is `INVALID_ARGS` naming the slash path and the reason, and nothing is saved. A problem already in the
  file stays until an edit fixes it, and its leaf keeps the engine default meanwhile, so each problem can be fixed
  on its own. Otherwise the new defaults apply live from the next frame. A `null` leaf removes the key, which means
  the engine default. A build without the renderer saves `rendering.defaults` unchecked.
- `project.set_settings` moves a legacy `rendering.anti_aliasing` (`msaa`) into `rendering.defaults.anti_aliasing`
  (`msaa_sample_count`). A request that brings the legacy key while the resulting project file also holds
  `rendering.defaults.anti_aliasing` is refused in every build: `INVALID_ARGS` names the new key to set instead.
- `component.add` of `render_settings` or `post_process` without a value seeds it with the settings in effect: all
  four groups and priority 0 for `render_settings`, the post-process and SSAO groups for `post_process`, every
  override flag false, so adding one never changes the picture. `entity.create` and `entity.create_many` seed the
  same way. They seed a `render_settings` or `post_process` that the entity does not have yet and that comes as
`null` or any other value that is not an object, in `components` or in an override. Each seed reads the settings in
effect when it is added, in member order, so one listed after a `render_settings` that overrides a group takes that
group. Redo puts back the seeded value, not a new seed. Seeding needs the engine to have published its rendering
defaults; until then both types start with their own defaults.
- `view.set_debug_view {mode}` sets the Scene panel's shading (editor state, no undo): `"lit"` or
  `"ambient_occlusion"`, the ambient-occlusion term alone as grey, white where nothing occludes and without shadows,
  for tuning SSAO. The panel's Shaded menu sends it. `view.debug_view` answers `{mode}`.

### Components the scene keeps

The scene keeps state of its own beside some components: its hierarchy, its guid index, its list of root entities and
the inactive tags below a disabled entity. `component.set`, `component.add` and `component.remove` never change those
components behind its back. What would leave that state stale is refused with `INVALID_ARGS`, and the message names
the command to use instead; the rest goes through the scene.

| Component | `component.set` | `component.add` | `component.remove` |
|---|---|---|---|
| `parent`, `children` | refused: `entity.set_parent` | refused: `entity.set_parent` | refused: `entity.set_parent` |
| `prefab_instance`, `prefab_link` | refused: `prefab.apply`, `prefab.revert` or `prefab.unpack` | allowed | allowed |
| `guid` | through the scene's guid index | the guid given, or a new one | refused: the guid identifies the entity |
| `name`, `layer` | through the scene | through the scene | as any component |
| `disabled` | (a tag: nothing to set) | switches the entity off, as `entity.set_enabled` does | switches it on again |

- A guid another entity carries, and the null uuid, are `INVALID_ARGS`; a new guid is indexed at once, so the entity
  is found under it, and undo gives the old one back.
- The disabled tag goes through the scene's own switch, so the entity's descendants become inactive, and active again
  on removal; each is one undo entry.
- A prefab marker may be added and removed: undoing `prefab.unpack` puts the markers back with `component.add`, and
  the undo of that add is a `component.remove`. The scene keeps no index of the markers that either would leave
  stale. Change an instance's link to its prefab with the prefab commands.
- `component.add` checks its `value` as part of the add, so it may give a marker its value.
- `entity.create` and `entity.create_many` write their `components` and `overrides` by the same rules: a guid there
  goes through the index, and the parent comes from their `parent` argument, never from a `parent` component.
- An `entity.create_many` override that writes `guid` replaces the copy's initial guid (generated, or given in `guids`).
  The reply's `guids` lists each copy's final guid, and undo destroys the copies by those guids. Redo starts again from
  the initial guids and applies the overrides in the order of the `overrides` array, so an override may briefly give a
  copy a guid that a later override then gives to another copy. A guid override that is in use at that point, null or
  not a uuid is `INVALID_ARGS`, and none of the copies is kept.
- `entity.get` and `component.list` still show the guid, the parent link and the markers (the children list is never
  shown).

<a id="component-switches"></a>
### Component switches and checks

`component.set_enabled {entity, type, script?, enabled}` switches one component off or on, as the checkbox in its header
in the Inspector does. For a script, `type` is the script component and `script` the zero-based place of the script in
it. The values stay as they are and can still be edited. A type that has no switch, such as the transform, answers
`INVALID_ARGS`, and a request that changes nothing records nothing.

`component.add` takes `enabled` for a component that starts switched off. `component.get` answers `enabled` for a type
with a switch, and `entity.get` and `component.list` answer `switchedOff`: the names of the components that are off and
the places of the scripts.

`component.expect {entity, path, expected, tolerance?}` reads a value as `component.get` does and answers it when it
matches. Otherwise it answers `INVALID_ARGS` with `actual` and `expected` in its `details`, so a command file with
`--exec` fails at the wrong value. Numbers are compared at the precision of their field, and `tolerance` (0 by default)
allows an absolute difference.

On a loaded script field, read `scriptKind` for its script type and `elementKind` for a list's items.
`kind` still describes the reflected value. When comparing a whole script, `component.expect` uses
each known field's precision and keeps unknown numbers at their stored precision.

For placement, request `entity.bounds` with `waitForMesh: true` to wait for the whole subtree's meshes.
A failed load fails the request. A changed target or mesh list gives `STALE_STATE`. With no mesh the usual
bounds apply, so check `fromRenderBounds` before treating a fallback box as measured geometry.

### Rotations and enum values

`component.set` (of the whole transform, its `rotation` or one coordinate), `component.add`, `component.set_many`,
`entity.create`, `entity.create_many` and `entity.set_transform` check a transform's rotation before they write
anything. A rotation whose squared length is within 0.002 of 1 is kept exactly as given, another finite one is
normalised, and one with a coordinate that is not a finite number, or a length of 1e-6 or less, is `INVALID_ARGS` naming
it, such as `rotation (0, 0, 0, 0) is unusable`. Nothing changes then: not the scene, the undo history or the unsaved
flag. A zero scale is allowed.

`entity.set_transform` changes only the fields it is given, and an omitted rotation or scale keeps its exact bits. With
`space: "world"` it turns a world position into the parent's space through each ancestor in turn, from the root down
(skipping one without a transform), and a world rotation or scale through the parent's world transform, so moving an
object in world space leaves its rotation and scale alone.

Normalising after a one-coordinate edit changes the other coordinates too, so the reply says what was stored. A
`component.set` of a rotation path or of the whole transform answers `{guid, path, previous, value, rotation}`: `path`
as the request spelt it, `value` what the path holds now and `rotation` the whole stored rotation, `[x, y, z, w]`.
`component.set_many` adds `rotations`, one `{entity, rotation}` for each entity whose transform or rotation the batch
writes, not one per item; it puts each rotation together from all of that entity's items first, so a coordinate on the
way may be zero. Undo puts back the whole previous rotation, and redo writes the stored one.

```
-> {"id":30,"cmd":"component.set","args":{"entity":"Crate","path":"transform.rotation.y","value":1}}
<- {"id":30,"ok":true,"result":{"guid":"5b1f...","path":"transform.rotation.y","previous":0,"value":0.7071068,"rotation":[0,0.7071068,0,0.7071068],"revision":42}}
```

An edit of the whole transform that carries the stored rotation back unchanged keeps it, even one that no edit could
write now (a scene saved before the check), so changing the position through the whole component still works. A rotation
written through its own path is checked every time.

A number written into an enum field must name one of its values; in a set of flags each bit must belong to a named
value. Otherwise the command is `INVALID_ARGS`, and the message names the field and the number and lists the values
(`Expected one of PERSPECTIVE, ORTHOGRAPHIC`, or `Expected a combination of ...` for flags). The ALL_CAPS names work as
before. A number already stored passes inside a wider value (a whole component, a struct or an array), so an edit of
another field keeps an old number; written to the enum field's own path it is refused. Undo puts an old number back, and
scene files and the archive `entity.restore` reads still load any number that fits.

Replies, `entity.get`, `component.get` and the undo history spell a float that is not finite the way scene files do:
`"inf"`, `"-inf"`, and `null` for NaN, so the repair of an infinite position can be undone. `entity.set_transform` takes
only finite numbers. `entity.restore` (the undo of `entity.destroy`) reads its archive as a prefab is read: an unusable
rotation becomes no rotation, with a warning in the log.

### Copy and Paste Objects

In Edit mode, send `entity.copy` with a non-empty `entities` array of entity references. The result
is one portable document in Hierarchy order, including descendants and script values. Inspect-only
clients can read it. Neither command needs the desktop clipboard.

Pass that result as `args.document` to `entity.paste` with full control, outside a batch.
Omit `parent` to reuse surviving parents in the same opening of the scene. Elsewhere the copies
land at the root. Use `parent: null` for roots or a parent's guid for children. In a prefab, roots
go under the prefab's root. An optional `position` of three numbers moves the first root pivot
and translates the group with it. With a position and no parent, the group goes at the root.

The reply lists the new root `guids` and `warnings`. Missing assets keep their references, but
a missing required prefab or insufficient Undo space stops the whole paste. Undo and Redo use
the recorded [scene changes](../../../engine/scene/guides/scene-files-and-prefabs.md#snapshots-for-paste).

### Prefabs

#### Addressing an Open Prefab

Send `prefab.open` with `args.prefab` set to the asset path or UUID. The reply gives you
`result.document`, a positive integer, and `result.prefab`, including its path, revision,
`readOnly`, `dirty`, and `humanEdits`. Send `editor.state` without a document to check which
prefab is in front.

Put the number beside `cmd` for edits, queries, local Undo, and navigation in that prefab.
For example, if the editor returned 7, send `{"id":42,"cmd":"prefab.save","document":7}`.
In `entity.paste`, the top-level number selects the destination and `args.document` holds
the copied objects. A batch takes one destination for all its commands.

- To open another prefab, include the current number with `prefab.open`. Only the front
  document accepts commands. A number belonging to a closed or covered prefab gives `STALE_STATE`.
- `prefab.save` records a changed file as one project Undo step. If `humanEdits` is true,
  the person editing must save it. An agent's save returns `BUSY`.
- `prefab.close` returns to the previous document. Unsaved edits give `BUSY` unless you pass
  `args.discard: true`, which loses them. Check the returned document before continuing.

Opening a prefab cancels outstanding agent edits and scene requests, including those waiting
for imports. On `CANCELLED`, check `editor.state` again before deciding whether to retry.

#### Placing and Updating Copies

The catalogue marks `prefab.create`, `prefab.instantiate`, `prefab.apply`, and `prefab.revert`
as `async` and `sync_in_batch`. They can reply immediately. Connected copies use the document
and its published prefab versions for Revert. Apply checks the source files and follows updates
before planning a scene edit. For a request waiting on an asset, check for `STALE_STATE` if
the scene, Play state, or target changed. Repair missing module components before retrying.

`prefab.instantiate {prefab, parent?, name?, transform?, count?, guids?}` makes `count` instances (1 to 100,000; 1 by
default) of the prefab (its uuid or asset path) under `parent`, each root with the optional `name` and `transform`.
It answers `{guids, prefab, revision}`: the root guid of each instance and the prefab's uuid. `guids` pins those
root guids: one uuid per instance, none in use and none listed twice (`INVALID_ARGS` otherwise).

A pinned root also fixes the guids of the rest of its instance, nested instances included. Each other entity gets a
guid (a version-8 uuid) derived from three things: the root guid, the prefab entry it was made from (the guid its
`prefab_link` names) and its place among the entities made from that entry. So a command file that pins its roots
gives the same guids throughout every instance, run after run, and destroying an instance and instantiating it
again with the same root guid gives the same guids. When a derived guid is already taken (an entity kept it after
leaving an earlier instance), the next guid of a fixed chain is used instead, so the request does not fail on it.
Without `guids` every guid is fresh and random.

`prefab.create` has two forms, both for the editing state only:

- `{entity, path, uuid?}` saves the entity's subtree and makes it the prefab's first instance. It needs an open scene
  (`SCENE_NOT_OPEN`).
- `{asset, path?}` makes a prefab from a glTF model, named by its asset path or uuid, and answers `{uuid, path,
  revision}`. It needs no scene and changes none, so the scene's unsaved state stays as it was. Without `path` the file
  is `<model>.prefab.json` beside the model. A path without an ending gets `.prefab.json`.
  Conversion checks the cooked mesh and material ids against the source sidecar in order, including each
  [numbered mesh part](../../../engine/renderer/guides/renderer-assets.md#material-slots-past-the-eighth-part).
  If two part ids have swapped places, reimport the model before creating the prefab.

The model form does not wait for the new prefab to load. It answers `INVALID_ARGS`, having written nothing, when `asset`
comes with `entity` or `uuid`, when the asset is not an imported glTF model, when the path or its `.meta` is taken, and
when the model on disk is newer than its last import (send `asset.reimport` first). A client's request waits for the
project's files ([Requests while a project is imported](#requests-while-a-project-is-imported)); a command run directly
from C++ on a model that is not imported yet answers `BUSY`.

```
-> {"id":61,"cmd":"prefab.create","args":{"asset":"models/tree.glb"}}
-> {"id":62,"cmd":"prefab.instantiate","args":{"prefab":"assets://models/tree.prefab.json"}}
```

#### Compare and Change One Copy

1. In Edit, send `prefab.changes` with the connected copy's **root** in `args.entity`.
   This read-only command also works with an inspect token. Use the scene without a document
   number. Inside a prefab you opened for editing, put its current `document` beside `cmd`
   on the query and on each action. A covered or closed document number gives `STALE_STATE`.
2. Check `guid`, `source`, `path`, and `nested` in the result. The comparison includes values
   inherited through the enclosing prefab. `overrides` is the banner count. Two properties of
   one component can share a count, and placement and unavailable rows add nothing to it.
3. Pick a row in `changes`. Pass its `key` unchanged as `args.change` with the same `entity`
   to `prefab.apply` or `prefab.revert`. Omit `change` for the whole copy. Send each action
   inside a prefab as a separate request outside `editor.batch`.

| Row Fields | How to Use Them |
|---|---|
| `part`, `component`, `property`, `explanation` | Identify the change and show its explanation. |
| `prefab`, `copy` | Show the same readable values as the window, including angles in degrees. |
| `prefabValue`, `copyValue` | Compare the raw values without parsing labels or rounding. |
| `prefabPath`, `copyPath`, `prefabPosition`, `copyPosition` | Show asset paths or distinguish a sibling reorder from a change of parent. |
| `list`, `placement`, `local`, `unavailable` | A list changes as a unit. Root placement has separate rules. An external link stays local. A retained change without a target has no row action. |
| `canApply`, `canRevert` | Offer only the eligible actions. A read-only source prevents Apply but permits Revert on a writable copy. |

A key identifies which difference to act on. The command looks up its current values again.
Read the list again after an edit. A missing or unavailable row gives `STALE_STATE`.
The command still checks the document and the source on disk, and the requested change
must make sense on its own.

- **Apply** writes the selected change to the source. Applying all changes to a direct scene
  copy includes its root name, position, rotation, and scale. Position alone enables neither
  the Apply button nor a row Apply. An inner Apply keeps the inner source's root name and
  transform. A link outside the copy cannot be applied as a row.
- **Revert** changes this copy. Revert All keeps the root name and transform but can discard
  unavailable overrides. A single position Revert can restore the inherited position.
  In the `prefab.revert` reply, `overrides` counts only the overrides that Revert dropped.
  It can be zero when you restore placement or when another field keeps the same component
  overridden. Query `prefab.changes` again for the current banner count.

In an open prefab, Revert belongs to the draft's history. Apply writes the inner source, rejoins
the outer draft, and marks it dirty. Its Undo belongs to the project. Return to the scene before
sending `history.undo` without a document. Discarding the outer draft leaves the inner file edit
in place. Saving the outer draft adds a separate file step.

The first Apply can convert older scenes and prefabs that hold copies. Check `converted` in
the reply. History uses `prefab.restore_files` to replay file contents. If only the main edit
fits, `leftConverted` names the files that Undo will leave converted. If import or the draft
rejoin fails, the editor attempts to roll back the writes.

#### Unpack a Copy

`prefab.unpack {entity, recursive?}` (`mutates`, `requires_scene`) removes the prefab markers of the instance that holds
the entity (any entity of it names it), so its entities become plain entities, and answers `{guid, entities, revision}`:
the root's guid and the number of entities under the root, the root included. Without `recursive`, a nested instance
stays an instance, whole: its root and members keep their markers, and `entities` still counts them. With
`recursive: true` the nested instances are unpacked too. Undo puts back exactly the markers the unpack removed, and
nothing else.

Applying a copy that would make its prefab contain itself, even indirectly, fails before
writing the file. See [Connected Copies](../../../engine/scene/guides/scene-files-and-prefabs.md#connected-copies)
for the scene operations behind these commands.

### Working with script assets

Use `assets://enemies/Slime.cs` for a file anywhere in the project's assets. A relative `Slime.cs` means
`assets://scripts/Slime.cs`. `script.create {name, template?, namespace?, location?}` writes into the same folder unless
`location` names another one below `assets://` (empty for its top). A path like `assets/enemies/Slime.cs` is refused
with the asset path to use instead. New files need a portable name, a lower-case `.cs` extension, and a folder
outside `bin` and `obj`. `script.read` returns `{path, source}`. `script.delete` takes the sidecar too, and its
inverse uses `script.write` to restore the source and the saved metadata.

`script.list` returns `scripts`, `loadedClasses`, and `project`. Read each file's `classes` array. Each entry gives
`className`, `line`, `partial`, `script`, and the `fields` known to the runtime. The source reader follows base
classes across files and reads all branches of conditional compilation. A loaded class can also qualify through
a base in a library. A file can declare several classes or none. Check `error` for a read failure and `notCompiled`
for a folder or extension the default build skips. The compiler decides which sources the project actually uses.

1. Send `script.compile` and wait for its answer. One request can queue behind an automatic build. A second
   waiter, a competing manual compile, or another editor holding the build lock gives `BUSY`.
2. On success, send `script.reload {}`. The editor chooses the output. There is no `assembly` argument.
3. On the .NET host, `play.start` returns `BUSY` during compilation and `STALE_STATE` for an outdated or
   unloaded build. Follow the error message to rebuild or reload. See
   [The service table](headless-and-commands.md#the-service-table) for the exceptions.

In an interactive session, `script.open` takes one of `path`, `class` (the full name), or `hash` (the saved
class hash). Set `showInFolder` to reveal the file. The source reader prefers the part that declares the
script base for a partial class. Competing whole declarations give `INVALID_ARGS` with the paths. Without a
desktop opener the command returns `NOT_AVAILABLE`.

For an older project, send `project.move_scripts {}` before building. It moves sources to `assets://scripts`
and the game project and accompanying build files to the project root. Read `moved` for the `from` and `to` paths,
`scripts` for the count, and `notes` for paths to check. A conflicting destination or a custom `Compile` item
can block the move. Identical target content permits a restart after interruption. Undo keeps and names files
changed since the move. Redo checks the move again. Compilation can hold up either direction with `BUSY`.

### Attaching scripts

`script.attach {entity, className, fields?, entityRefs?}` attaches a script class to an entity, with optional
starting values for its fields, and answers `{guid, className, entryIndex, scripts}`. Undo puts the entity's
scripts back as they were.

A field that holds another entity stores that entity's id, a number that differs from run to run. Name the entity
by guid instead, with `entityRefs`: an array of `{pointer, guid}`.

- `pointer` is `/<field>`, or `/<field>/<index>` for one element of an array field. It is relative to `fields` and
  must name a value `fields` already holds (any placeholder, such as `0`).
  In a field name, escape `~` as `~0` and `/` as `~1`. For example, the first item of `A/B` is `/A~1B/0`.
- `guid` is the entity's guid, or `null` for no entity.
- When a pointer names an element of an array field, every element of that array needs an entry of its own.

The command looks the guids up each time it runs, so a redo lands on the entities that exist then. The fields it names
are saved and loaded as entity references, even while the script class is not loaded: a saved script entry then lists
them under `"entityFields"`. An entry read from the running editor lists every reference to an entity there. A
pointer that names nothing in `fields`, an element of a field that is not an array, an element left out or a malformed
guid answers `INVALID_ARGS`, and a guid no entity carries answers `ENTITY_NOT_FOUND`. Nothing is attached then.

```
-> {"id":31,"cmd":"script.attach","args":{"entity":"FieldZoo","className":"Game.FieldZoo","fields":{"Link":0,"Links":[0,0]},"entityRefs":[{"pointer":"/Link","guid":"5b0f7a52-3c1e-4d7a-9f20-6a8e1c2d3b4f"},{"pointer":"/Links/0","guid":"5b0f7a52-3c1e-4d7a-9f20-6a8e1c2d3b4f"},{"pointer":"/Links/1","guid":null}]}}
```

### Repairing a missing script

`script.relink {from, to}` gives every entry of the class `from` in the open scene the class `to`. Both are full class
names. The command writes the class name and its hash and leaves the fields alone, so each entry keeps its values. The
new class uses those that fit its fields.

```json
-> {"id":32,"cmd":"script.relink","args":{"from":"Game.Swing","to":"Game.Swinger"}}
```

The reply has `changed` (entries), `entities` (objects) and `message`, a sentence with both. The command does not check
that a script declares `to`: look it up with `script.list` first. When both names are equal, or no entry has the class
`from`, the scene, its revision and the undo history stay as they are. While playing or paused it answers
`WRONG_PLAY_STATE`. On a prefab instance the change is an override until `prefab.apply`.

Use `script.attach` for a different class. An object can have a given class only once.
Both attachment and relinking to another class already on the object fail with `INVALID_ARGS`.

### Play mode

Pass `"fromHere": true` to `play.start` for a [temporary start from the Scene view](../../applications.md#starting-play-from-the-scene-view).
A successful reply adds `placed` with `guid`, `name` (the GUID if unnamed), and `kind` (`"character"`,
`"rigid_body"`, or `"camera"`). An ambiguous or unsafe placement refuses Play. Omit the argument or
pass `false` for an ordinary start without `placed`.

`play.start`, `play.stop`, `play.pause`, `play.resume`, `play.step` and `play.state` answer, and every `play.state`
event carries, `{state, frame, simulationFrame, simulationTime, fixedStepIndex}`; the persist commands answer their own
shapes ([Keeping values from play](#keeping-values-from-play)). `frame` is the engine frame; the other three are the
clocks of the play session. `play.start` sets them to 0. `simulationTime` (seconds) and `fixedStepIndex` advance with
fixed steps only, so they stand still while paused except for a `play.step`, and `simulationFrame` counts the frames
simulated. `play.stop` answers with the ended session's values, and `play.state` keeps reporting them until the next
`play.start`. `play.start` alone adds `scriptHost` (`"DOTNET"`, `"NULL_HOST"`, which runs no C#, or `"NONE"` without
scripting) and `nonRunningScripts`, how many attached scripts have no working .NET host or class, counted before the
first callback. With `requireScripts: true` it answers `NOT_AVAILABLE` instead of starting when that number is not 0, so
a play test cannot pass without its scripts. `play.stop` alone adds `fileChanges`, how many file edits the ended
session made (0 when none), and what it did with the pinned values: `applied`, `skipped`, and `undoLabel`. A script's
anti-aliasing override
(`Rendering.AntiAliasing`) ends with the session, and so does its time scale (`Time.TimeScale`): `play.start` and
`play.stop` both ask for the configured scale (the project's `time.time_scale`) from the next frame on
(`application::restore_configured_time_scale`), `play.start` before the scripts' `OnCreate`, so a scale set there wins,
and `play.stop` after their `OnDestroy`. The game UI follows the session too: `play.start` starts it right after the
scene snapshot, before any script's `OnCreate`, so the instances the project's UI registry creates at start exist when
scripts look for them, and `play.stop` stops it after the scripts' `OnDestroy`. A `ui.registry` that names no asset
answers `ASSET_NOT_FOUND`, and one that cannot be read or is not a registry `IO_ERROR`; the editor then stays editing.
The game's sound follows as well: `play.pause` fades it out and holds it, `play.resume` lets it go on from there,
`play.step` lets it go on for the forced frame, and `play.stop` ends every sound and gives the mix groups back
the volume and the pause they had at `play.start`. Scene audio sources wait while editing or paused.
Sound tabs can play previews while editing. `play.start` stops those previews.
`profiler.frame_stats` has two fields of the same names that are instead the engine's clocks (`engine_time.time` and
`fixedStepIndex`, the clocks game code reads) since the engine started: they run on across play sessions, and
`project.open` restarts them. `cpuMs`, `averageCpuMs` and `history` are a frame's time less the frame pacer's sleep,
never below 0, as the Scene panel and the debug overlay count it; `pacerSleepMs` is the latest frame's sleep. In a
session with a renderer its `renderer` object holds the last frame's counters, `msaaSampleCount` among them (the MSAA
sample count the frame's views rendered with, after any override and the device's fallback; 1 when no view rendered).
Three of them count the game UI's draw lists:

- `uiListsDrawn`: the lists the frame drew.
- `uiListsRefused`: the lists it did not draw, because their target is not display-referred (neither `RGBA8_UNORM`
  nor `BGRA8_UNORM`), no view of the frame rendered into their target, adding them would bring a view's lists to
  2^32 vertices or indices or more, or the device refused the UI pipeline or buffers.
- `uiCommandsRefused`: the commands it refused inside the lists it drew, for an index range past the list, an index
  past the list's vertices, an unknown material, or a text command's edge gain that is not finite, is negative or
  is too large.

`uiOnlyViews` counts the game pictures no camera view drew into, each cleared to black and given only the game UI
(the Game panel of a title or menu scene without a camera); `viewsRendered` does not count them.

`viewsSkipped`, `lightsDropped`, `spritesDropped`, `uiListsRefused` and `uiCommandsRefused` count what that frame
left out, every frame, while the log warns only once when it starts. `managedAllocatedBytes` (the main thread's
managed allocation in the latest frame), `managedHeapBytes`, `managedCollections` and `managedFullCollections` are
the script host's figures, 0 without a ready script host.

```
-> {"id":40,"cmd":"play.step","args":{"fixedSteps":3}}
<- {"id":40,"ok":true,"result":{"state":"paused","frame":912,"simulationFrame":121,"simulationTime":2.0,"fixedStepIndex":120}}
```

`play.step {fixedSteps?}` (1 by default, at most 100,000) runs only while paused. It forces the next frame to take
`fixedSteps` fixed steps of unscaled time, and the engine's time scale (`application::set_time_scale`, 1 by default)
decides how many fixed steps that frame runs, rounded down: at a time scale of 0.5, `fixedSteps: 4` runs two.

- The fraction of a step left over carries to the next `play.step`, so at 0.5 two `play.step {}` run none and then
  one. A frame that runs the game (after `play.resume`) and `play.stop` drop the fraction.
- At a time scale of 0 no fixed step runs, and the game stays paused.
- The answer comes once the forced frame has run, however many steps it ran. A second `play.step` while one is
  pending answers `BUSY`.
- Each fixed step adds the fixed delta itself to `simulationTime`, at any time scale: the scale already chose how
  many steps run.

> [!TIP]
> Pass `guid` / `guids` / `uuid` to `entity.create`, `entity.create_many`, `prefab.create` and
> `prefab.instantiate` in a command file: the replay then produces the same guids, and the saved scene is
> byte-identical run after run. A prefab instance needs only its root guid: the guids of its other entities follow
> from it ([Prefabs](#prefabs)).

> [!WARNING]
> Undo is frozen while playing (`history.undo` and `history.redo` answer `WRONG_PLAY_STATE`), and `play.stop`
> restores the snapshot `play.start` took. That discards every **scene** edit made during play. It does not
> touch the project's **files**: what an `on_disk` command wrote or deleted during play is still there after
> `play.stop`.

### Sending input to the game

`input.inject` queues events for the next frame. The reply counts the events accepted in `injected`.
It can't tell you which control took a press. With `action:"tap"` (the default), `releasePending:true`
means a frame task will send the releases. Use `action:"press"` and `action:"release"` in separate
requests when you need to choose the exact frames. For example, while paused, send the press, wait for
`play.step` to answer, then send the release and step again.

The engine routes window events first, then sent events in issue order, even while paused or headless.
Sent events skip the editor's layers. The game UI can take a press before gameplay sees it. Releases
and changes in pointer position or stick level still reach the input snapshot. A step publishes
unclaimed input before scripts run in that frame. The C# `Input.Inject` calls write directly to pending
gameplay input and bypass menu routing.

`position` is a pair of logical window coordinates measured from the top left. A mouse button or scroll
uses the last sent position, initially (0, 0). The editor maps it into the game's picture. With a free
pointer, a press or scroll in a black bar reaches neither the UI nor gameplay.

`input.clear` cancels a menu press without clicking, releases held keys and buttons, and discards
waiting events. Stop, a project switch, or removal of the game UI router also cancel pending input.
A delayed release from the old tap cannot lift a new press on the same control.

### Edits while playing

| Edit made while playing or paused | After `play.stop` |
|---|---|
| Scene edits: `entity.*`, `component.*`, `prefab.instantiate`, `prefab.revert`, `prefab.unpack`, `script.attach`, `scene.set_settings` | gone with the snapshot restore, and never recorded for undo, unless a pin keeps the value ([Keeping values from play](#keeping-values-from-play)) |
| File edits, the commands flagged `on_disk`: `asset.import`, `asset.reimport`, `asset.create_folder`, `asset.delete`, `asset.delete_folder`, `asset.create_material`, `asset.set`, `asset.restore`, `prefab.apply`, `project.set_settings`, `project.move_scripts`, `script.create`, `script.write`, `script.delete`, `ui.create`, `ui.edit`, `ui.generate` | still on disk; all of them together are one undo entry, `File changes during play` |
| `asset.move`, `asset.duplicate`, and a delete with `resolutions`, `on_disk` too | refused with `INVALID_ARGS`: stop Play first |
| `prefab.create`, `scene.save`, `scene.save_as` | refused with `WRONG_PLAY_STATE`: they would tie a file to scene state that the restore removes |
| `script.relink` | refused with `WRONG_PLAY_STATE`: a repair belongs in the edited scene |

`play.stop` answers `fileChanges`, the number of file edits in that entry, and pushes no entry when it is 0.
One `history.undo` afterwards takes all of them back, newest first, and `history.redo` applies them again. When they are
too large for one step, each file edit is a step of its own (`UNDO_STEP_SPLIT`, below). When
the same stop also applied pinned values (`undoLabel` not empty), their entry, `Persist from play (N)`, is pushed
after `File changes during play`, so it is the one a single `history.undo` takes back: undo twice
(`history.undo {"count":2}`) to take back the file edits as well, or read the labels with `history.list` first. A
batch run while playing keeps its file edits the same way and drops its scene edits; a batch that rolls back
keeps nothing. `editor.quit {saveChanges: true}` stops a play session before it saves; if the save then fails,
the answer is the save's error and the editor stays running in the editing state. Writing a script against the
running game and undoing it after the session is the intended use:

```
-> {"id":50,"cmd":"play.start"}
-> {"id":51,"cmd":"script.write","args":{"path":"Player.cs","source":"..."}}
-> {"id":52,"cmd":"play.stop"}
<- {"id":52,"ok":true,"result":{"state":"editing","frame":1310,"simulationFrame":240,"simulationTime":4.0,"fixedStepIndex":240,"fileChanges":1,"applied":0,"skipped":[],"undoLabel":""}}
-> {"id":53,"cmd":"history.undo"}
<- {"id":53,"ok":true,"result":{"applied":1,"labels":["File changes during play"],"skipped":[],"canUndo":false,"canRedo":true,"revision":19}}
```

### Warnings

`warning` events carry `{code, message}`. Two belong to play mode and are sent once per play session each:
`UNRECORDED_PLAY_EDIT` after the first scene edit (it will be discarded; the message names the `on_disk` commands, whose
changes are kept) and `PLAY_FILE_EDIT` (with `cmd`) after the first file edit (it will stay, and becomes undoable at
`play.stop`). `STARTUP_SCENE_DELETED` (with `path`) follows an `asset.delete` of the project's startup scene.
`STARTUP_SCENE_UNKNOWN` (with `path`, the asset path the engine resolves at startup) follows a `project.set_settings`
that changes the startup scene to an asset the editor does not know, or to one it knows that is no scene (the message
names its type; an asset whose type the editor does not know, such as one never imported, raises none). The setting
is saved all the same, because the scene may be about to be created; unless a scene is there at the next start, the
game refuses to start and the editor opens an empty scene. An undo or a redo that puts such a path back warns again;
an empty startup scene, or one that names the same asset as before however it is spelt, never warns. Both startup
scene warnings are also logged at WARN, so the Console shows them, and a client that reads `log` events sees each
twice.
`UNDO_HISTORY_RESET` says that the undo history started again from empty, because a change is too large to undo; `cmd`
is the command, or missing when it was one of a group. `UNDO_STEP_SPLIT` says that a group became one step per command.
Both are explained in [A change too large to undo](#a-change-too-large-to-undo).
`STARTUP_SCENE_FAILED` says the engine started without the project's startup scene: it is the first line of an `--exec`
output (see [the headless runner](#the-headless-runner)) and follows a `project.open` into such a project.

`PROJECT_OPEN_FAILED` (with `project`, the folder that did not open) goes to every client when a `project.open` that
was answered did not open its project. The answer went out when the request was accepted, so this event is the only
word of the failure. The message says why; what runs afterwards depends on the case:

- the answer for the project was taken back before the restart (`project.revoke_trust`, or another editor of this
  user): "project.open was dropped: ...", and the open project stays open;
- the new project's engine did not start: "project.open failed: ...", and the previous project is open again, or no
  project when there was none or it is no longer trusted;
- the previous project did not start again either: the editor quits with `EXIT_STARTUP_FAILURE` (2) after this
  frame, and the event reaches a client only if the server still flushes it.

### Keeping values from play

While playing or paused, `play.persist {entity, component?, path?, children?}` pins a value for `play.stop` to keep
instead of discarding it. No `component` and no `path` pins the whole entity (every component, its name, its enabled
state and its parent; with `children: true` its subtree as well), a `component` pins that component, and a `path`
(spelled as for `component.set`: `transform.position.x`) pins one field. The value is read at `play.stop`, not when
it is pinned, so pin first and keep tuning.

`play.stop` restores the snapshot as always, then writes the pinned values back as **one** undo entry,
`Persist from play (N)`, so one `history.undo` returns to the scene of before play. When the session also changed
files, that entry is pushed after `File changes during play` and is the first one undone.

- Pins are not undoable, belong to the play session and end with it. `play.persist`, `play.unpersist` and
  `play.persisted` answer `WRONG_PLAY_STATE` while editing.
- A pin that a wider one covers changes nothing (`added: false`). A wider pin replaces the narrower ones
  (`subsumed` counts them), and unpinning it does not bring them back. An entity pin covers the component and field
  pins of its entity (with `children`, every pin in its subtree); a component pin covers its fields.
- A pin on one coordinate of a transform's rotation keeps the whole rotation: `transform.rotation.y` answers with the
  entry path `conjure.scene.local_transform.rotation`, and a pin on another coordinate adds nothing (`added: false`).
  Remove it with `play.unpersist` and the path `play.persist` returned (or `transform.rotation`): with the coordinate's
  path, `play.unpersist` removes nothing (`removed: 0`).
- A pin on an entity created during play becomes an entity pin, and a field pin inside a component added during
  play becomes a component pin (`promoted: true`): the value needs something to land on after the restore. An
  entity created during play comes back with its guid, under its parent of the stop when that exists after the
  restore, otherwise at the scene root.
- A value that names an entity created during play is kept only when an entity pin keeps that entity as well;
  otherwise the pin is skipped with `REFERENCE_NOT_PERSISTED`.
- The values land through the ordinary commands (`component.set`, `component.add`, `component.remove`,
  `entity.restore`, `entity.set_parent`, `entity.set_enabled`, `entity.destroy`), so `history.redo` replays them.
  Each pin is all or nothing: a pin that cannot be applied is reported in `skipped` as `{entity, component, path,
  reason, message}`, and the others still apply. The reasons are `ENTITY_DESTROYED`, `COMPONENT_REMOVED`,
  `PATH_NOT_FOUND`, `REFERENCE_NOT_PERSISTED`, `RESTORE_FAILED` (the snapshot could not be restored) and the error
  code of a command that failed.
- `editor.quit {saveChanges: true}` keeps the pins: the save writes them. Shutting the editor down and the engine
  restart of a `project.open` drop them.

`play.unpersist {entity?, component?, path?, all?}` removes the entity's pin of that scope, every pin of the entity
with `all`, or every pin with `all` alone, and answers `{entries, removed}`. `play.persisted` lists the pins. Each
entry adds the entity's `name`, `alive`, `inSnapshot` (false: created during play) and `changedBy`, who last changed
what the pin keeps during play (`none`, `editor`, `inspector`, `gizmo`, `client` or `game`). A field or component
pin also carries its value now (`current`) and when play started (`before`). The pin of a whole component or script with
a switch keeps the switch as well and carries it as `enabled` and `beforeEnabled`.

A running script's `started` and `created` flags are runtime state, not values: `current` and `before` leave them
out, and so does the value `play.stop` keeps. A running script still lists every field of its class in `current`,
where `before` holds only the fields set before play. `persist.changed {entries}` follows every change of the list,
and `persist.applied {applied, skipped, undoLabel}` follows the stop that applied it.

```
-> {"id":60,"cmd":"play.persist","args":{"entity":"Player","path":"script.scripts[0].fields.speed"}}
<- {"id":60,"ok":true,"result":{"entry":{"entity":"a9e2c0d4-...","scope":"field","component":"conjure.scripting.script_component","path":"conjure.scripting.script_component.scripts[0].fields.speed","children":false,"clientId":2,"pinnedAtFrame":3120},"added":true,"promoted":false,"subsumed":0,"entries":[...]}}
-> {"id":61,"cmd":"play.stop"}
<- {"id":61,"ok":true,"result":{"state":"editing",...,"fileChanges":0,"applied":1,"skipped":[],"undoLabel":"Persist from play (1)"}}
```

### Unsaved changes

Read `scene.dirty` in `editor.state` or `dirty` in `scene.info`. In the window the
[Hierarchy](workspace-ui.md#the-title-area-and-unsaved-changes) shows the mark.
The window also keeps a [recovery copy](workspace-ui.md#autosave-and-recovery).

- A recorded scene edit marks the scene dirty. A batch does this through its children.
  File-only edits such as `asset.set` leave the mark alone. A delete that replaces references
  in the open scene changes the scene too.
- A completed `history.undo` or `history.redo` that returns to the saved step clears the mark.
  Replacing the saved step with another edit at the same depth does not clear it.
  An open prefab has its own saved step and reports its own `dirty` flag.
- `scene.new` and successful scene saves clear the scene mark.
- `scene.open`, `scene.close` and a `project.open` clear it.
- `play.start` records the flag and `play.stop` puts it back, since the restored scene is the one of before play.
  A restore that fails sets it (the emptied scene differs from its file), and so do the pinned values `play.stop`
  applies, like any scene edit.

A command that would drop the changes is refused instead. While the scene has unsaved changes, `scene.new`,
`scene.open`, `scene.close` and `project.open` answer `INVALID_ARGS` ("the scene has unsaved changes: save it or
pass discard: true") unless the request carries `discard: true`, which drops them. `project.open` asks about trust
first: a project nobody answered for answers `PROJECT_NOT_TRUSTED` before this check. `editor.quit` needs
`saveChanges: true` (save, then quit) or `discard: true`. `saveChanges` on a scene that has no file yet is refused
too and the editor keeps running: send `scene.save_as` first, or `discard: true`. A scene without changes needs
neither. The editor window asks its user instead (Save, Don't Save, or Cancel) and sends `discard: true` only once that
question was answered.

Import settings that the person at the window has changed in Properties and not applied, and lists edited in Project
Settings and not applied, are unsaved work too. While there are any, `project.open` and `editor.quit` answer
`INVALID_ARGS` naming them until the request says `discard: true`; `saveChanges` does not cover them.

```
-> {"id":70,"cmd":"scene.open","args":{"path":"scenes/level_2.scene.json"}}
<- {"id":70,"ok":false,"error":{"code":"INVALID_ARGS","message":"the scene has unsaved changes: save it or pass discard: true","details":{}}}
-> {"id":71,"cmd":"scene.open","args":{"path":"scenes/level_2.scene.json","discard":true}}
```

### Importing and editing assets

`asset.import {source, destination?, importer?, overwrite?, options?}` copies a source from outside `assets://` into
the project and imports it. A source already inside the project is imported where it is: registering a file records
nothing for undo, and on a file the project already has, a change to its `.meta` (an importer for a file that had none,
another importer, or new `options`) is one undo step ([Undoing an importer change](#undoing-an-importer-change)).
`options` replace the members they name and keep the others, and a `null` removes a member, one the importer does not
know included. For an importer that describes its settings, an unknown name or a value out of range answers
`INVALID_ARGS` naming it; `asset.importers` lists the importers with their extensions, their defaults, and what each
setting takes. `expectedUuid` and `expectedImporter` guard an import in place: it is refused when the file is another
asset by now. An audio clip's `{"kind": "music"}` or `{"kind": "sound"}`
says how the editor shows it, not how it plays. The answer describes the asset and adds `copied` and `replaced`.

- A copy onto a file that is already there is refused with `INVALID_ARGS` ("'<path>' already exists: pass
  overwrite: true to replace it (undo puts it back)") before anything is read or written.
- With `overwrite: true` the old file and its `.meta` are kept for the undo: the asset keeps its uuid, and
  `history.undo` writes the old bytes back. When the old file had no `.meta` (the database had not registered it),
  the undo puts its bytes back and keeps the `.meta` the import wrote. A copy onto nothing is undone by removing it.
- An import that fails after the copy was written puts the destination back as it was: the old file and `.meta`, or
  no file at all.
- If cooking fails after an in-place import or an `asset.reimport` changed the importer settings, the command
  restores the previous `.meta`, cooks the asset again with it, and returns the import error.

**Repairing a refused import.** For a record marked `META_INVALID` or `DUPLICATE_UUID`, `asset.import` and
`asset.reimport` read the `.meta` again. If the problem remains, they answer `INVALID_ARGS` with the asset path
and the reason. Even an overwrite leaves both files alone. There is no undo step or `asset.imported` event.

Repair the `.meta` or give a copy its own uuid, then repeat the command without waiting for a scan. Use the uuid
in the answer. If you removed the bad `.meta`, use `asset.import` to create a new one. An `asset.reimport`
requires the repaired `.meta`. If you pass the retained uuid of a missing asset, `asset.reimport` refuses a
replacement with a different uuid.

<a id="a-models-prefab"></a>
#### Merging Model Exports

Copying a `.gltf` or `.glb` model into the project with `asset.import` also creates a sibling
`<model>.prefab.json`. An import in place or `asset.reimport` can renew that file if it exists.

The prefab's `.meta` identifies the model, the prefab, and the generated content in `modelPrefab`.
After `prefab.apply`, the prefab's `modelBase` records how to reconstruct the last export, including
parts that have disappeared. The editor checks the stamp and the file's checksum before merging.
An older file without that history must still match the generated content.

- The editor compares the applied file and the new export with the previous export. Applied changes
  win on conflicting fields. A list counts as one field. A removed part can recover its identity and
  edits when the same unique path and kind return.
- The root keeps its uuid, whatever its name. Under a parent that kept its uuid, a child's name must be unique
  among siblings of its kind before and after. The editor recognises generated children by their mesh ids in
  the model's `.meta`, including ids reserved for removed parts. Only part 2 and above count as generated.
  Part 1 stays on the authored node. An unknown id also counts as authored.
- An authored `Rig part 2` and a generated `Rig part 2` can therefore keep separate uuids. If one replaces
  the other, it gets a new uuid. The Console counts unmatched old nodes, including removed ones. Check the
  overrides on placed instances.
- A model that went from one root to several, or back, is not renewed: the prefab stays as it was, with a warning.
- Placed copies follow the published prefab, keeping local overrides. The import can succeed even
  if the editor leaves a conflicting file alone. Check `prefabProblem` and the Console.

The model's change and the prefab's are one undo step, also for an `asset.reimport` that renewed only the prefab.
Undo and redo compare both files first and leave both alone when one was changed outside. A model that was only
exported again since a renewal does not count as changed. The second file is compared again just before it is written,
since the first one's events can change it.

`asset.restore` over a file that was there puts the old file and `.meta` back when the import fails, and its undo
writes that file back. Onto nothing, an import that fails leaves the written file and `.meta` with the asset marked
failed, to import again once the cause is fixed, so an undone `asset.delete` never loses the asset. A restore onto
nothing is undone by deleting the asset. In a step of the history, `contentFile`, `keepFile` and `replaces` (and
`keepFiles` of `asset.delete`) name files that undo keeps on disk; a client that sends one gets `INVALID_ARGS`.

`asset.restore` with `metaBase64` alone writes only the `.meta` of a registered asset and cooks its source as it is, as
the undo of an importer change does. It takes the primary asset's path, and the `.meta` must carry the asset's uuid
(`INVALID_ARGS` otherwise); without either payload it answers `INVALID_ARGS`. When it fails with the settings on disk
still the previous ones, its error's `details` carry `unchanged: true`.

After a successful cook, `asset.import`, `asset.reimport` and `asset.restore` ask for a reload of the asset and of each
sub-asset whose cooked data changed, also when the asset's type stays the same. The command answers first: whatever has
the asset loaded changes to the new version a few frames later (`editor.wait_frames`; `asset.info` answers `state`), and
a same-type reload that fails keeps the old version. A reload asked for while the asset is still loading an earlier
version is remembered and read once that load ends, so after several quick edits the asset ends on the last one, or
keeps the last version that loaded if that one fails to load. In Edit, connected copies follow a published
prefab and keep their own overrides. Use [Revert](#compare-and-change-one-copy) to drop an override.
Undo and Redo of an `asset.import` that replaced a file, of `asset.set`, and of an importer change
also refresh loaded assets. A load that had
failed is tried again too: after a successful cook, the
asset and each of its sub-assets that had failed to load are retried, also when the cooked data is unchanged (a missing
or damaged cooked file rebuilt as it was).

An `importer` that gives the asset another type, such as a `.glb` imported as `conjure.physics.collision_mesh_importer`
instead of a model, keeps the uuid: a component field that expects the old type reads nothing from it, a script's
`AssetRef<T>` of the old type reports a type mismatch, and anything that had the asset loaded, or asked for it, loads it
again as the new type. `history.undo` takes back a switch made by `asset.reimport` or by an import of a file already in
the project, as the next paragraphs say. A switch made by an `overwrite: true` copy is undone with the copy.

<a id="undoing-an-importer-change"></a>
**Undoing an importer change.** The undo step of an in-place `asset.import` or of an `asset.reimport` with an
`importer` holds the asset's `.meta` as it was before and after the change, and nothing of the source. `history.undo`
and `history.redo` write those settings back (`asset.restore` with `metaBase64` alone) and cook the source as it is
now, so a source exported again since keeps its new content. The importer and settings written are the saved ones:
a change made to them outside the editor between the change and its undo is overwritten, and the Console warns, naming
the `.meta`. Sub-asset ids follow the
`.meta` as it is now: every sub-asset it lists keeps its current uuid, so the scenes and prefabs that refer to one, such
as a mesh a later export added, still find it. A sub-asset that only the saved `.meta` lists comes back only when its
uuid is not taken in the current one. Undoing the first importer given to a file leaves it with no importer again, and
nothing is cooked.

A change that leaves the `.meta` as it was records nothing: an `asset.reimport` without an `importer` still bumps the
revision and sends `scene.changed`, but leaves a saved scene clean and adds no undo step, unless it renewed [a model's
prefab](#a-models-prefab). While playing, a change to the `.meta` is a file edit, kept in `File changes during play`
([Edits while playing](#edits-while-playing)). `asset.reimport` of a sub-asset cooks its primary, the source the two
share, and answers the primary's error when that cook fails; an `importer` that switches a sub-asset is refused, since
the sub-asset shares its primary's `.meta`.

An undo or redo of such a step fails when the source is missing or cannot be opened (deleted, or held by another
program), or when the source no longer imports with the settings being restored, which puts the `.meta` back. The step
then answers that error, with `Undo again to skip '<label>' if it still fails.` (or Redo) added to the message, and its
`details` carry `blockedLabel`, the step's label, and `willSkip: true`. It stays where it was: the `.meta`, the scene
and the revision are untouched. Bring the source back, or close the other program, and undo again. If it fails again,
with no change to the history in between, the step is skipped: the whole step leaves the history, a batch or a `File
changes during play` entry with all its other changes, the Console logs a warning naming it, and the undo goes on to the
step before it. The answer lists the labels of the steps skipped this way in `skipped`, also when it is `ok`: when no
step is left after a skipped one, the answer is still `ok`, with `applied` 0 if nothing was undone.

`history.undo {count?, countSkipped?}` and `history.redo` take the same arguments. `count` counts the steps undone, so
a skipped step does not use one up and the undo goes on to the next. With `countSkipped: true`, a skipped step uses up
one of `count` as well; the History panel sends it, so a click on a row stops at that row even when a step on the way
was skipped.

**A step that fails halfway** is taken back: the editor undoes what it had already done of the step, newest first. When
all of that worked, the step stays for another try in the same way, with `blockedLabel` and `willSkip`, and one
`scene.changed` labelled `Undo taken back` or `Redo taken back` follows, since entities may have been made anew.

When the first command of a step fails, these failures keep the step too:

- the redo of a `prefab.apply` whose prefab does not load, or that a module change left incomplete
  ([Prefabs](#prefabs));
- a file the step would change that cannot be read to compare it ([Undo and changes made
  outside](#undo-and-changes-made-outside));
- an `asset.restore` with content that could not write the source, or that put the source back after its `.meta` was
  refused;
- an `asset.delete` that left every file in its place, such as the undo of an import whose file another program holds;
- the undo of an `asset.delete` that could not bring back the record of a missing asset, or that failed on one of
  several assets and took the others back;
- the undo or redo of a step that wrote [a model's prefab](#a-models-prefab), when it left the files as they were;
- the undo or redo of a `script.create`, `script.write`, `script.delete`, `project.set_settings`, or `ui.generate` that
  could not read, write, or delete a file and left every file as it was;
- the undo or redo of the first `ui.create` when a blocked write leaves no change after rollback.

Any other failure of the first command, and a halfway step that cannot be taken back whole, leaves the history and
answers `INTERNAL`, and the scene is marked changed, since the step may have changed it. Either way, when the same
`history.undo` or `history.redo` had already undone, redone or skipped earlier steps, the error's `details` carry
`applied` and `labels` for the steps it applied and `skipped` for the ones it skipped.

An undo can end what can be redone. Every answer says how many redo steps went in `redoDropped`, and `message` says why:

- a drop of files onto the Assets panel is undone except for what could not be removed, such as a file another program
  holds, and the message names what stayed;
- a file an import brought could not be kept for the redo, because there was no room for it or because it was deleted
  outside the editor before the undo;
- the history needed the room for the files of the step just undone or redone.

`asset.set {asset, path, value}` sets one member of a JSON asset (`.cmat`, `.scene.json`, `.prefab.json`), imports
the asset again and answers `{uuid, path, previous}`. The path is written as component paths are: dotted names, and
`[i]` for an array element (`textures.albedo`, `baseColourFactor[1]`, `settings.gravity[1]`).

- A malformed path answers `INVALID_ARGS` before the file is read, and a member the file does not hold
  `PATH_NOT_FOUND`. An asset whose file is not JSON answers `INVALID_ARGS`.
- A name cannot hold a dot, so the components of a scene or prefab file, whose keys do (`conjure.renderer.camera`),
  are out of reach: change those with `component.set` on the open scene.
- A value the importer refuses puts the file and its `.meta` back byte for byte and cooks the asset again from them.

**Materials.** `asset.create_material` takes either `baseColor` or `baseColourFactor` (RGB or RGBA).
Both it and `asset.set` report the two spellings in `baseColorNames`. An existing member called
`baseColor` takes precedence when editing.

To copy a model material, send `asset.create_material` with only the new `.cmat` path beside the
model and `copyFrom`. Set `copyFrom.uuid` to the material part's UUID, `parent` to the model's UUID,
`model` to the model asset path, and `payload` to the part's decimal payload hash as a string.
Read `payloadHash` from the header of the part's cooked file. No command returns it.
Use the returned UUID in the mesh renderer's material slot. If the model changed, reimport it and
choose the part again.

When editing a material from a preview, send `asset.set` with the UUID as `asset` and include
`materialEdit: {path, source, sidecar}`. With this guard, a known material field missing from the file
is inserted and `previous` is null. The inner `path` names the asset and the outer `path` names the
member. Each stamp is the file's byte count, a colon, and the 16 lower-case hexadecimal digits of
its 64-bit FNV-1a hash. Read both files again after a refusal.

On a volume that ignores letter case, a path that differs only in case from a file or folder on disk means that entry.
The commands that write assets, `scene.save_as` among them, then use the spelling on disk, warn once in the Console and
answer with that spelling, so no second asset appears for one file. `asset.create_material`, `prefab.create` and
`ui.create` refuse a path where a file or its `.meta` already lies, also one the editor has not registered yet
(`INVALID_ARGS`).

`asset.unload_unused {}` frees the memory of loaded assets that nothing uses and answers `{unloaded}`, how many. It
keeps pinned assets, assets a handle holds and every loaded asset the open scene names, in script fields too, and it
loads nothing. It answers `WRONG_PLAY_STATE` while playing or paused and `BUSY` while an import still runs, and it is
refused inside `editor.batch`.

An asset that an edit brings into the open scene is loaded without a request of its own: by `component.add`,
`component.set`, a copy, a prefab instance, or an undo or redo. The command does not wait for the load. The editor holds
such an asset until the scene names it no longer; a save, the start of play and `asset.unload_unused` look for that. An
asset the project does not know yet, or whose file is missing, is loaded as soon as it is there. Assets in script fields
are not loaded this way.

The engine's own content, mounted as `engine://`, is read-only. A command that would write there answers
`READ_ONLY_MOUNT` before it writes anything: `asset.set`, `asset.delete`, `asset.delete_folder`, `asset.restore`,
`asset.create_folder`, `asset.create_material`, `asset.import`, `asset.reimport` with an `importer`, `prefab.create`,
`prefab.apply`, `scene.save`, `scene.save_as`, `ui.create`, and `ui.edit`. The message says what to do: make a copy
under `assets://` and change that. `asset.reimport` without an `importer` still runs on an engine asset, since it writes
only the import cache. Deleting a file no importer reads (`asset.delete`) can be undone like any other delete.

The content of the project's modules, `modules://<name>/`, is refused with the same code by the same commands: edit
those files in the module's own folder. Listing, reading and using them works as for any asset.

```
-> {"id":72,"cmd":"asset.set","args":{"asset":"engine://fonts/inter/inter.font.json","path":"name","value":"renamed"}}
<- {"id":72,"ok":false,"error":{"code":"READ_ONLY_MOUNT","message":"'engine://fonts/inter/inter.font.json' lies in the read-only engine:// mount (the engine's content), which no command changes; make a copy under assets:// to change it","details":{}}}
```

<a id="moving-and-duplicating"></a>
### Moving, renaming, and duplicating

`asset.move {moves: [{from, to}], dryRun?, expected?, updateScripts?}` renames and moves files and folders under
`assets://`, all of them or none. An asset keeps its uuid, so scenes, prefabs, and materials find it as before, and
what names a file by its path follows: the project file, `.gltf` files, and UI documents with their registry. A folder
takes everything in it along, and a file keeps its extension. The folder in `to` must exist. When the open scene moves,
it stays open under its new path. One undo step takes the whole move back.

A path written in a script is not a reference, so ask for a preview first:

1. Send the request with `dryRun: true`. `uses` lists every place in a script that names a moved file, as
   `{file, line, path, rewrites}`, `scriptPaths` counts those the editor can change, and `scripts` has the same as
   sentences. Only a plain literal that is the whole argument of `Scene.Load`, `Prefab.Find`, or `AssetRef<T>.Find` can
   be changed.
2. Send it again with the `expected` of that answer, and with `updateScripts: true` to have those literals changed. With
   scripts in the list and no `expected`, or when a file changed in between, the answer is `STALE_STATE` and nothing
   moves.

`asset.duplicate {assets}` copies files and folders beside themselves under the next free name, such as `Door 2` for
`Door`, and answers `copies`, each `{from, to}`, and `files`. Every copy gets a uuid of its own, but what is written in
it stays: a copied material still uses the original texture, also when the texture was copied with it. A model takes the
prefab made from it along when its stamp and any applied edits can be verified. The copied pair
tracks the new model independently. An unverified pair blocks duplication. The copy of a UI
document gets a contract name of its own. A script cannot be copied, since the copy would declare
the same class again. Undo removes the copies, unless one of them was changed or is the open scene.

Both commands answer `INVALID_ARGS` while playing or for a file with import settings waiting in Properties.
Both handlers can refuse with `BUSY` if imports are pending. A scene with unsaved changes cannot be moved.

Duplicate imports up to five source files before it replies. For more than five, success means the copies are
in place and the Undo step is available. The editor imports the files over subsequent frames. A failed import
is logged and leaves the copy in place. While copies are waiting, a second `asset.duplicate` from a connected
client gets `BUSY`. Retry after the imports finish. A command file run with `--exec` waits before that second
Duplicate. A client can send `history.undo` while the copy step is on top. Requests from the same client still
respect the order of earlier held requests.

```
-> {"id":80,"cmd":"asset.move","args":{"moves":[{"from":"assets://door.png","to":"assets://textures/door.png"}],"dryRun":true}}
<- {"id":80,"ok":true,"result":{"moves":[...],"dryRun":true,"expected":"5f1c...","scripts":[],"scriptPaths":0,"uses":[],"documents":0,"files":1,"revision":31}}
```

### Grouped edits

Send `editor.begin_transaction {"label":"Names"}` to group your edits for Undo. The reply gives the label,
which defaults to `Transaction` if omitted. Other people and clients can keep editing. Each time another
writer records a step, your edits so far become a step of their own. Your next edit starts another step
with the same label. Reads and failed atomic batches leave the group together.

For example, rename A to B, let the person disable B, then rename B to C. After `editor.end_transaction`,
History shows **Names**, **Disable 'B'**, and **Names**. Undo once to get B disabled, again to get B enabled,
and once more to get A enabled. Disconnecting also commits any remaining edits. Use an atomic
`editor.batch` if a failed command should roll back earlier commands in the same request.

The end reply's `entries` counts **all** retained steps, including other writers' steps and those available
for Redo. `history.list` shows committed steps only, newest last. An unfinished part appears when committed.
The person can already undo that part from the editor.

While any group is active, even one you just opened, clients cannot undo, redo, clear history, or replace
the scene. An interrupted group keeps its label without blocking those commands until its next recorded edit.
During a drag in the editor, reads still work. If a write returns `BUSY` because of the drag, retry after release.

### Undo and changes made outside

A file can change between a step and its undo: in a text editor, in a file manager or through git. The history does not
write over that work. A step of these commands records the files it wrote, each with its size and content hashes, and
for an asset its uuid, importer and import settings too: `asset.import` when it copies a file in,
`asset.create_material`, `asset.set`, `asset.restore`, `asset.delete`, `prefab.create`, `prefab.apply`, `ui.create`,
`ui.edit`, `script.create`, `script.write` and `script.delete`. Undo, redo and the rollback of a batch compare them
first:

| Since the step | Undo and redo |
|---|---|
| the file holds other content, or its `.meta` names another uuid, importer or settings | leave the file alone, and stay away from it in both directions from then on. When the undo would bring back a file it keeps on disk, only the redo stays away: the warning says what to do before Redo and Undo bring that file back |
| the asset moved, and the editor has registered it at its new path | the same; the warning names both paths |
| a file the step made is gone | the undo removes the record and the `.meta` that are left |
| a file the step changed is gone | leave it alone: nothing is written |
| the `.meta` of a file the step wrote is gone | leave the file alone (the undo of `asset.set` writes the saved `.meta` back) |
| something new lies where a file would come back | leave the new file alone |

Each time a warning in the Console names the file, as in `Undo left 1 file alone because 'assets://rock.cmat' changed.`
The answer is still `ok`, the step counts in `applied`, its other commands are undone, and older steps stay within
reach.

- **Several files of one command** are compared together. When one file of an `asset.delete` with `assets`, or one of
  the files `ui.create` wrote, the project file included, does not match, all of them stay as they are.
- **An undone delete that finds its path taken** restores nothing, no other member of the selection either, and keeps
  what it needs. Free the path the warning names, redo, and undo again.
- **A move the editor has not seen yet** does not stop the undo of a delete, which looks only at the asset's own path
  and at the database, never through other folders. The file comes back at its old path, and the next scan leaves the
  moved pair out as a copy, with a warning.
- **`asset.set`** changes the source alone, so an importer or settings changed outside do not stop its undo, and the
  `.meta` stays as it is now. The saved `.meta` is written only when there is none. New ids that an import gave to
  sub-assets never count as a change made outside.
- **A prefab made from a model** is compared by its content, so other line endings are not a change.
- **`prefab.create`** of an entity also has a half in the scene: undo takes the markers off the entity even when the
  file stays, and redo links it again if the prefab is still there.
- **`script.create` and `script.write`** can create the root `Game.csproj`. Their inverse requests removal
  only when they created it. Removal requires the original template text and no remaining buildable source.
- **`project.set_settings`** puts back only the settings its step changed and keeps what somebody changed in others.
  When one of its own settings was changed outside, the file stays as it is, with a warning that names the setting.
- **`asset.move` and `asset.duplicate`** check the whole step before the first file moves. The undo of a move needs
  every file where the move put it, and the project file, `.gltf` files, and UI documents it rewrote as it left them. A
  moved file with other content goes back as it is now. The undo of a duplicate needs every copy unchanged. Otherwise
  the answer is `STALE_STATE` or `INVALID_ARGS`, nothing moves, and the step stays for another try.
- **`asset.delete_folder`** keeps the whole folder in the undo folder. When its path is taken, the undo leaves it there
  with a warning: free the path, redo, and undo again.
- **A folder** that is not empty stays, with a warning.
- **A file that cannot be read,** such as one another program holds, stops the undo with `IO_ERROR`. While nothing of
  the step was applied, the step stays for another try, as [Undoing an importer change](#undoing-an-importer-change)
  describes. Later in a step, only that file is skipped, for good, with a warning; when the undo would have brought a
  file back, Redo and then Undo try it again.
- **A file that can be read but cannot be replaced or removed** can block Undo or Redo.
  For example, creating the first UI document can write the document, its registry, and the project file.
  If another program holds any of them and the editor takes back every change, the step stays in history.
  Release the file and try again. A second blocked attempt can skip the step
  ([Undoing an importer change](#undoing-an-importer-change)). If the editor cannot take back the
  whole change, it removes the step and returns `INTERNAL`.

Two commands do not compare everything. The undo of an importer change writes the saved settings over the current ones.
The undo and redo of `ui.generate` write the generated files without comparing them. When generation added the reference
to the root `Game.csproj`, they compare that file, and leave the whole generation as it is if somebody else changed it.

Changes that one `coalesceKey` joins become one step only when they come from the same command on the same file, and,
for `asset.set`, on the same `path`. A change made outside in between starts a new step.

### A change too large to undo

The undo history keeps at most 1024 steps and 4 GiB, unless the user set other limits (`editor.preferences.set`), and at
most 256 MiB of it in memory. Files that a step needs are kept on disk when those of one request pass 1 MiB together, in
the project's `.conjure/undo` folder, so a large file does not push out the steps before it. A new step drops as many of
the oldest steps as it needs room for, and nobody is asked. Importing a new file takes almost no undo space until the
import is undone.

A change that even an empty history could not hold is refused with `UNDO_TOO_LARGE`, and nothing is changed. The error's
`details` are:

| Member | Meaning |
|---|---|
| `label` | the step's name, as History would show it |
| `reason` | a sentence for a person |
| `neededBytes`, `limitBytes` | what the change needs and what it may take |
| `limit` | `size`: the limit of the whole history. `memory`: the most that one step may take in memory. `copy`: the undo folder did not take a file, and the file is too large for memory |
| `allowable` | true when `allowUnrecorded` would let the request run |

To run it all the same, send the request with `"allowUnrecorded": true`, a member beside `cmd` and `args`. The change
then has no undo step. The result says `"unrecorded": true`, and the whole history starts again from empty, because no
older step can be taken back correctly across the change; a `warning` with the code `UNDO_HISTORY_RESET` tells every
client. An open transaction stays open and is empty. A request that fits is recorded as always, whatever it says.

```
-> {"id":90,"cmd":"asset.delete","args":{"asset":"assets://models/city.glb"}}
<- {"id":90,"ok":false,"error":{"code":"UNDO_TOO_LARGE","message":"Delete 'assets://models/city.glb': too large to undo. ...","details":{"label":"Delete 'assets://models/city.glb'","reason":"It needs 5.0 GiB of undo history and the limit is 4.0 GiB.","neededBytes":5368710032,"limitBytes":4294967296,"limit":"size","allowable":true}}}
-> {"id":91,"cmd":"asset.delete","args":{"asset":"assets://models/city.glb"},"allowUnrecorded":true}
```

- **In a batch** a child that is too large fails the batch, and `allowUnrecorded` does not count there: send the command
  on its own.
- **A group that is too large together** is not refused. The commands of a batch or a transaction, the file edits of a
  play session and the files of a drop then become one step each, labelled `<label> (2 of 3)`. A `warning` with the code
  `UNDO_STEP_SPLIT` says so, and how many of the first ones no longer fit and cannot be undone.
- **Undo, redo and a rollback** are never refused for their size.
- **In the editor window** the person is asked, "Continue without undo?", for their own changes only; a client always
  gets the error. **Edit > Preferences** has the limits and the switch for the question. A command flagged `deletes`
  asks also when the question is off.
- When the command had to run before its size was known, the editor takes the change back before it answers
  `UNDO_TOO_LARGE`. Should that fail, the answer is `INTERNAL`, the change stands and the history starts new.

The undo folder belongs to the running editor and is removed when it closes; after a crash, when the project is opened
next. A file that undo had taken out of the project and can no longer bring back is not deleted: it is moved to
`.conjure/recovered` in the project, and a warning in the Console names it.

### Game UI documents

Four commands author the game's UI documents (`.ui.json`) and the C# scripts reach them through. `ui.get` is
`read_only`; the other three are `on_disk`, so they leave the scene's unsaved changes alone and survive `play.stop`.

- `ui.create {path, kind, contract?}` writes a document with an empty root panel named `Root`. `kind` is `"SCREEN"`,
  `.ui.json` is appended when missing, and the contract is named after the file in PascalCase unless `contract` names
  it. A contract name another document uses (case ignored) or one the generated code takes is
  `UI_CONTRACT_NAME_TAKEN`. The project's first document (while `ui.registry` is empty) also writes the empty registry
  `assets://ui/project.uiregistry.json`, points `ui.registry` at it and sets `ui.default_font` to the engine font when
  that is empty; the answer says what it used (`registry`, `registryCreated`, `defaultFont`). One undo takes all of it
  back.
- `ui.get {path, form?}` answers the document as a tree (`"TREE"`, the default) or as text (`"SOURCE"`), with its
  `revision` and `readOnly`, true for the engine's own documents and a module's, which it reads too.
- `ui.edit {path, expectedRevision, ops}` applies `ops` in order, all or nothing: `add_node`, `remove_node`, `set`,
  `bind`, `unbind`, `add_member`, `set_member`, `remove_member` and `set_route`. `expectedRevision` is the `revision` of
  the last `ui.get` or the `documentRevision` of the last edit; another one answers `STALE_STATE` with the current one
  in `details.revision`. A failing op answers with `details.failedIndex`, and a result that is not a valid document with
  every problem in `details.diagnostics`. `contractChanged` says when the C# needs generating again. An edit of an
  existing document asks for a reload of it, so a loaded document shows the edit a few frames after the answer, and a
  document that had failed to load is tried again; the undo and redo of `ui.edit` do the same. After several quick
  edits, the document ends on the last one that loads. A new document loads nothing.
- `ui.generate` writes the C# facades beside `ui.contracts.json`, initially in `assets://scripts/Generated/UI`.
  It reports `{written, removed, referenceAdded}`. Generation diagnostics appear in `details.diagnostics`.

The rules behind each command, and the generator, are in
[Game UI authoring and generated C#](game-ui-authoring.md).

### Creating a Project

`project.create` writes a project without opening it. Choose a folder for `path` or supply the
`.cnjr` file name. For example, these arguments create an empty scene with a material and its picture.

```json
{"path":"Stone Yard","name":"Stone Yard","template":"empty","starter":["materials.stone"]}
```

For `template`, choose `simple`, `empty`, `game-2d`, `first-person`, or the ID of an installed example
such as `grid-sweeper`. Install it first in [Example Projects](../../applications.md#example-projects).
The command never downloads a game. The older `scene` argument accepts only the four built-in choices.
If both appear, they must agree. Omit both for no scene.

Put item IDs in `starter`, including items from installed examples. The built-in IDs are in
`starter/catalogue.json` beside the executable. A game ID is not a starter item. Stop Play before
requesting a game or copying starter items. Pass the returned `projectFile` to `project.open` to open it.

### Deleting scenes and exporting

`asset.delete {asset}` answers `{uuid, path, closedScene, startupScene}` and is undone by `history.undo`, which
restores the file with the same uuid ([Undo and changes made outside](#undo-and-changes-made-outside)).

- `assets` in place of `asset` deletes several: an array of different primary assets, not empty. Either all of them go
  or, when one is refused, none. The answer is `{assets, count}` with the fields above for each, and the whole selection
  is one step in the history. A member whose `.meta` is damaged or repeats another asset's uuid is refused
  (`INVALID_ARGS`), since undo could not register it: repair that `.meta` first.
  Beyond the first 256 entries the database releases each large source's read handle after checking the file.
  It finishes moving files for Undo and opening any remaining files before the first removal.
  See [Deleting assets](../../../engine/assets/guides/database-and-import.md#deleting-assets).
- An asset whose file is gone already is forgotten: its record and a `.meta` left behind are removed. While a scene or a
  prefab still uses it, directly or through another asset such as a material, script fields and unsaved changes of the
  open scene included, that is refused with `INVALID_ARGS` and `details {missingSource, path, count, references}`: how
  many scenes and prefabs, and the paths of the first 20. One that only a material names, with no scene or prefab using
  that material, goes without a refusal. `force: true` forgets it all the same. Undo brings the record and the `.meta`
  back, so the scenes find the asset again once the file returns; it does not make the file.
  For a missing source, check `referenceRows[].deadLinks` in a `dryRun` first. These are the files with a
  reference that cannot be cleared, such as a required widget path. If `canReplace` is true, choose `replace`
  with a same-type UUID in `to`. Forcing `clear` here corresponds to **Remove Anyway** and leaves those links broken.
  Script fields count even without a .NET runtime. The editor reads them from the saved scene or prefab,
  skipping fields marked as object references. During Play or Pause it checks the scene that `play.stop`
  will restore. An unsaved edit made before Play still counts if the game has since destroyed the object.
- When another asset has the path of a missing one, only the record of the missing one goes. The file and the `.meta`
  there belong to the other asset, and neither the delete nor its undo touches them.

- The file behind the open scene is refused with `INVALID_ARGS` until the request says `closeOpenScene: true`.
  The command then deletes the file and closes the scene (unsaved changes are dropped). Closing clears the undo
  history, so the delete is its first entry, and undoing it restores the file without reopening the scene. A
  delete the file system refuses answers its error and leaves the scene open, unsaved changes and history
  included.
- When the open scene's file is gone already, the open scene is the only copy left, and the refusal's message says so.
  `scene.save` writes the file back. With `closeOpenScene: true` the scene is lost: undo restores its record alone.
- The open scene is recognised by its file, not by how its path was spelled: a scene opened as `Scenes/Main` on
  a volume that ignores case is still the asset `assets://scenes/main.scene.json`.
- `closeOpenScene` is refused inside `editor.batch`, an [active group](#grouped-edits), and an undo or redo step
  (`INVALID_ARGS`) and while playing (`WRONG_PLAY_STATE`). For an asset that is not the open scene it changes
  nothing.
- Deleting the project's startup scene succeeds; the project file keeps naming it, and the `warning` event above is
  the reminder to name another with `project.set_settings` or to restore the file.
- A file that scenes, prefabs, materials, scripts, or project settings still use is deleted all the same, and the answer
  lists those users in `brokenReferences`. To clear or replace the references with the deletion, send `resolutions`:

  1. With `dryRun: true` and `resolutions: []` nothing is deleted. `referenceRows` lists every reference to answer for,
     with its `asset` and the files that use it (`users`). Read `reason` before clearing. A required widget can
     still be replaced when `canReplace` is true. A path loaded by script can block both operations.
  2. Send the preview again with one entry per row: `{asset, action: "clear"}`, or `{asset, action: "replace", to}` with
     the uuid of another asset of the same type. `ready` is true once every row has an answer.
  3. Send the same `resolutions` with the `expected` of that preview and without `dryRun`. The files, the open scene,
     and the deletion change together and are one undo step. When a file or a choice changed since the preview, the
     answer is `STALE_STATE`.

  This form is refused with `INVALID_ARGS` while playing, in a batch, and in an [active group](#grouped-edits).

In a `dryRun` for `asset.delete` or `asset.delete_folder`, a reference row with `skipped` lists the
documents the editor could not check and the reasons. Keep `users` and `reason` for the full list and
explanation. Show `confirmedUsers` and `confirmedReason` separately from the skipped messages. An empty
`confirmedUsers` means no confirmed use. The same skipped message can occur on several rows, so show it once.
Do not offer replacement for that row. Fix the file and preview again.

`asset.delete_folder {path}` deletes a folder with everything in it, files no importer reads included, as one undo step.

- With `dryRun: true` it answers what the folder holds (`assets`, `fileCount`, `bytes`), what is still used (`used`,
  `references`, `missingScripts`), whether the startup scene lies in it, and `permanent` with its `reason` when undo
  could not bring the folder back. `expected` in the deletion makes it refuse a folder that changed since
  (`STALE_STATE`).
  `fileCount` excludes sidecars and `fileCountWithMeta` includes them. If `missingInUse` is true,
  a missing file still has users. Check the current references before repeating the preview.
- A folder with files in use needs `force: true`, or `resolutions` as above. Two more actions exist here: `keep` leaves
  a file in its place, and `move`, with a folder in `to`, moves it out first. While every answer is `keep`, `ready`
  stays false.
- A `permanent` deletion answers `UNDO_TOO_LARGE` until the request has `allowUnrecorded: true`
  ([above](#a-change-too-large-to-undo)).
- A folder with the open scene, or with a file whose import settings wait in Properties, is refused with
  `INVALID_ARGS`. A link in the folder goes without the files it points to.

```
-> {"id":7,"cmd":"asset.delete","args":{"asset":"scenes/main.scene.json"}}
<- {"id":7,"ok":false,"error":{"code":"INVALID_ARGS","message":"'assets://scenes/main.scene.json' is the open scene: pass closeOpenScene: true ...","details":{}}}
-> {"id":8,"cmd":"asset.delete","args":{"asset":"scenes/main.scene.json","closeOpenScene":true}}
<- {"id":8,"ok":true,"result":{"uuid":"5d0c...","path":"assets://scenes/main.scene.json","closedScene":true,"startupScene":false,"revision":19}}
```

`project.export {directory, name?, appendTimecode?, graphicsBackend?, checkStartup?, distributionDirectory?,
copyRuntime?, buildNativeModule?, publishManaged?, overwrite?}`
produces a Distribution export from the editor's current project. It sees changes from `project.set_settings`,
`ui.create`, and Undo immediately. If the assets directory or module settings differ from those loaded when
the project opened, the command returns `NOT_AVAILABLE` before writing any output. Reopen the project to load the new
`assets_root`, `modules.search_paths`, `modules.engine_plugins`, or `modules.required`. Another spelling of the same
assets folder (a trailing separator, another letter case on a volume that ignores case, or a link to it) needs no
reopen.

Every export first builds the game's C++ add-ons in Distribution, with the `cmake` on the PATH. When their build is not
set up, or CMake makes no Distribution build, it answers `IO_ERROR` and says what is missing ([Building the C++
add-ons](../../../engine/engine/guides/export-and-diagnostics.md#building-the-c-add-ons)). Pass
`buildNativeModule: false` to copy the last Distribution build instead; `warnings` then names each add-on that was not
built. The preset, `extensions.build`, is read from the project file on disk, so a change there needs no reopen.

Even with `buildNativeModule: false`, reopen the project after adding a native add-on that should ship.
Export checks its name and folder against the open registry before it builds or writes anything.
On a failed build, `module.build` and export use the same [toolchain advice](../../../engine/engine/guides/export-and-diagnostics.md#building-the-c-add-ons).

One build of a project's C++ add-ons runs at a time, also with a second editor on the project. `module.build` answers
`BUSY` while another one runs, and from the start of an export until it has copied the add-ons into the game, also with
`buildNativeModule: false`. `project.export` answers `IO_ERROR` before it writes anything while a `module.build` runs.

A `directory` that holds an exported game answers `INVALID_ARGS` before any work unless `overwrite` is `true`: ask
the person before you pass it. The earlier game stays whole until the new one is complete, so an export that fails
costs nothing ([Exporting into the same folder
again](../../../engine/engine/guides/export-and-diagnostics.md#exporting-into-the-same-folder-again)). On Windows a
game that still runs from the folder answers `IO_ERROR` naming the file in use.

Three arguments change the exported game alone, not the project. `name` is its name, and the game then goes into a
folder of that name below `directory`. `appendTimecode: true` puts every export into a new folder named after the game
and the local time, so none is ever replaced. `graphicsBackend` is `"auto"`, `"d3d12"`, `"vulkan"`, or `"null"`.

Before it replaces anything, the export starts the copied game without a window for 60 frames. That runs the project's
code. When the game fails, or makes no progress for 30 seconds, the export fails and the earlier game stays.
`startupCheck` in the answer, or in the error's `details`, has the `status`, the `frames` it ran, the `scene` and the
`cause` of a failure. `checkStartup: false` leaves the run out, and without a copied runtime there is none.

The export runs over many frames, one step or part of a step in each, and answers when it ends, without a time limit.
Use the `progress` events for the export steps (`operation` is `project.export`, with `message` and
`fraction`). The editor window polls the cook and file copies between frames. The finer counts in its
note are local to that window. A headless session does that work inline. In unattended headless
`--exec` and `--export` runs it also waits for the build tools.

If Windows holds a file open at publication, a `progress` event names it in `waitingFor`. Release the file
to let the export finish. Without a watching client or window, the wait ends after about two seconds
with `IO_ERROR`.

The scripts are built after the assets were packed. When a script file was saved, added or deleted in between,
`warnings` says to export again.

An export that the person at the window starts while the project's files are still imported has one more step, `import`:
it packs the assets when they are done. It builds the game's C++ add-ons before that; without any, `import` is the first
step.

One export runs at a time: another one answers `BUSY`. `project.cancel_export` stops the running one, whoever started
it, and answers `{cancelling}`, `false` when none runs and no export of the client's own was waiting for the imports.
The export's request then answers `CANCELLED`, and the folder is as it was before.

An `editor.quit` or `project.open` that a client sends while an export runs is held until the export has ended, and so
is everything the client sends after it, except `project.cancel_export`: a script may send the export and the quit at
once, and leave. The held request's acceptance and outcome share an `asyncId` in the original project's
[audit log](access-and-audit.md#the-audit-log). A later refusal carries its error code.
`discard: true` in a held request drops only the unsaved changes that were there when
it was sent: when the scene was changed while the request waited, it answers `INVALID_ARGS`. The same holds for the
requests of an `editor.exec_file` behind its `project.export`.

In the editor window, a person who quits or opens another project meanwhile is asked "An export is running. Stop it?".
When they stop it, another project's opening answers the export's request with `CANCELLED`; a quit closes the
connection without an answer.

A client that disconnects leaves its export running, and the Console and the log have the result. A headless
`--ai-stdio` session ends only after that. While the export runs,
`<project>/.conjure/export.json` names the folder: when the editor was killed as it moved the export into place, the
next opening of the project puts the earlier game back and says so in the Console.

`distributionDirectory` names the Distribution build whose runtime is copied.
When the runtime is copied from it (`copyRuntime` is not `false`), a `distributionDirectory` that does not exist
answers `PATH_NOT_FOUND` (`IO_ERROR` when it is not a folder) before anything is cooked.

Without a `distributionDirectory`, the editor looks for the player it carries: the `player/` folder beside
`conjure_editor`, which the downloadable editor's packages hold ([Packaging and
Releases](../../../development/packaging-and-releases.md)). A complete `player/` is copied like a named directory.
One that lacks the runtime executable, `conjure_shared`, `nethost.dll` (where the build links it), `shaders/` or
`THIRD_PARTY_NOTICES.txt` answers `PATH_NOT_FOUND` naming the first missing entry, before anything is cooked, so an
installed editor never exports a game that cannot start; `copyRuntime: false` exports without the runtime instead,
and a named `distributionDirectory` still wins. An editor built from source has no `player/`: its export copies no
runtime and its warning names the folder where the player was looked for.

The answer's `steps` lists the export steps that did work, in order; a step that had nothing to do, such as the
build of C++ add-ons in a project without any, is not in it, and the answer has no list of the skipped steps. Its
`warnings` carry the export's own, for example the names in a folder that no export made, which stay and ship with the
game ([Exporting into the same folder
again](../../../engine/engine/guides/export-and-diagnostics.md#exporting-into-the-same-folder-again)).

> [!NOTE]
> `project.export` refuses the old `config` argument with `INVALID_ARGS`.

## The command line

`conjure_editor [options] [engine options]`. `--help` prints the editor's options, then the engine options it passes
on, such as `--software-adapter`. An option neither the editor nor the engine knows is a bad argument (exit code 3).

On Windows a terminal, a script or an agent runs `conjure_editor_cli`, the editor's console twin beside
`conjure_editor.exe`. Both take the same options. `conjure_editor.exe` is a GUI program, so PowerShell returns from it
at once, before `--exec` or `--export` has finished, and shows nothing it prints. A program that starts the editor with
its own pipes, as `--ai-stdio` needs, may run either.

- `--project <path>`: open this project, a `.cnjr` file or the folder that holds it.
- `--headless`: no window. The platform, rhi and audio are the null ones, and scripting runs on the null host.
- `--offscreen`: needs `--headless`. Render without a window. Add the engine option `--software-adapter` for a real
  software device (WARP on D3D12, a CPU driver on Vulkan), so `view.screenshot` has pixels; without it the editor
  warns and stays on the null device, and `view.screenshot` answers `NOT_AVAILABLE`.
  With both flags, `--rhi d3d12` or `--rhi vulkan` selects the backend. Omit `--rhi` for automatic selection.
- `--exec <file.json>`: run the requests of the file (a JSON array or NDJSON), then exit
  ([The headless runner](#the-headless-runner)). Not together with `--ai-stdio`.
- `--out <file.ndjson>`: needs `--exec`. Write its responses and events to the file instead of standard output.
- `--keep-going`: carry on with `--exec` after a failed request.
- `--ai-port <n>`: the TCP port, the only one tried; `0` disables the server. Without the flag the editor tries 47820
  and, when it is busy, the next nine.
- `--ai-stdio`: the protocol over standard input and output, with the log on standard error.
- `--ai-token <t>`, `--ai-inspect-token <t>`: your own full-control or inspect-only token instead of the generated
  one. The clients of every transport must then present a token, and the two tokens must differ.
- `--timeout-seconds <s>`: asynchronous replies time out after `<s>` seconds (more than 0; 120 by default).
- `--export <dir>`: needs `--project`. Export the project to `<dir>` (always a Distribution export, as
  `project.export` makes) and exit with 0 when it worked, 1 when it failed. The answer goes to standard output.
- `--distribution <dir>`: needs `--export`. Copy the runtime into the export from `<dir>`: `conjure_runtime`,
  `conjure_shared`, `shaders/`, `THIRD_PARTY_NOTICES.txt` and, from an MSVC build, `nethost.dll` and the Visual C++
  runtime DLLs (never the debug ones). Without it, an installed editor copies the `player/` folder beside it.
- `--overwrite`: needs `--export`. Replace the exported game `<dir>` holds. Without it such a folder is refused, and
  the editor exits with 1.
- `--no-check-startup`: needs `--export`. Leave out the test run of the copied game
  ([Exporting](#deleting-scenes-and-exporting)).
- `--trust-project`: needs `--project`. Trust that project for this run only
  ([Project trust](headless-and-commands.md#project-trust)).
- `--safe-mode`: needs `--project`. Open that project without running any of its code, so without trust
  ([Safe Mode](headless-and-commands.md#safe-mode)). Not with `--trust-project`, `--export`, or `--dotnet`.
- `--trust-store <file>`: keep the remembered trust answers in `<file>` instead of the per-user store.
- `--no-scripting`: run without the scripting runtime.
- `--scripting`: turn scripting on in a windowed session of a project that disables it. It has no effect with
  `--headless` and cannot be combined with `--no-scripting`.
- `--dotnet`: with `--headless`, the real .NET script host instead of the null host, for play tests that run C#.
- `--user-config <dir>`: the folder of the per-user settings, themes and recent projects instead of the platform's.

Exit codes: 0 ok, 1 a request of `--exec` or the `--export` failed, 2 the project or the engine failed to start, 3 bad
arguments, 4 the graphics device was lost. The runner's section below says when each one happens.

## The headless runner

`headless_runner` executes `--exec`. `load_command_file(path)` reads and parses the file, and
`run(application, options, requests)` runs it: the file is a JSON array of request objects or
NDJSON (a leading UTF-8 byte order mark, as Windows PowerShell 5.1 writes, is skipped), a missing `id` becomes the
zero-based index, `${project}` in string arguments expands to the root of the project that is open when that
request runs (so it follows a `project.open` earlier in the file; every member is expanded in order, a repeated key's
own values too, and keys stay as they are), frames are pumped until each asynchronous reply exists (the dispatcher
answers `TIMEOUT` after `--timeout-seconds`; should it never answer, the runner gives up after twice that plus five
seconds and ends the run; neither applies to `project.export`), responses and events are written as NDJSON to `--out` or standard output, and the run stops
at the first failure unless `--keep-going`. `editor.quit` ends the run after its reply, and a non-zero `exitCode`
becomes the process exit code (its default 0 still reports 1 when an earlier request failed under `--keep-going`). The
warning logged for a failed request names its 1-based position and its `id`. Exit codes of `conjure_editor`: 0 every
request ok, 1 a request failed (the NDJSON names the index), 2 the project or engine failed to start
(`editor::EXIT_STARTUP_FAILURE`: project file missing or invalid, a project nobody answered for and neither
`--trust-project` nor `--safe-mode`, a device or subsystem that did not start, a busy explicit `--ai-port`, or a
`project.open` in the
file whose restart failed for the new and the previous project) or the responses could not be written (the run stops
after the request whose answer was lost); a windowed editor (no `--headless`, `--exec` or `--export`) whose `--project`
cannot be opened does not exit but starts on the start screen, which says why
([The startup order](headless-and-commands.md#the-startup-order)); 3 bad
arguments (an option neither the editor nor the engine knows, a bad flag value, a flag that makes
the configuration invalid) or a command file that is missing or does not parse, 4 the graphics device was lost (only
in a session that loops frames on a real device: a window, or a headless server started with `--offscreen` and
`--software-adapter`). `--exec` and `--export` never return 4: they exit with what their requests reported, even
when the device is lost while a request steps frames.
`exec_summary { executed, succeeded, failed, firstFailedIndex, exitCode }` summarises (`record(ok, index)` counts
one answer, the runner and `editor.exec_file` both use it);
`parse_command_file(text)` and `run_requests(application, requests, out, keepGoing)` are the in-process halves
tests use.

The command file is checked before the engine starts. `editor_application::initialise` looks at the arguments
and the project first, then reads and parses the file, and only then starts the engine, so a mistyped file name
or a syntax error costs no engine start: the process prints `--exec: cannot read '<file>'` or `--exec: cannot
parse '<file>': command file: line 3:...` on standard error and exits with 3. When a flag or the project is
wrong as well, that is what is reported (exit 3 or 2).

A startup scene that does not load does not fail the run. The editor starts over an empty world, as it does with
a window, and the output opens with one `warning` event, before the first response:

```
<- {"event":"warning","seq":1,"frame":0,"data":{"code":"STARTUP_SCENE_FAILED","message":"startup scene 'assets://scenes/main.scene.json' failed to load: ..."}}
<- {"id":0,"ok":true,"result":{...}}
```

The exit code is the requests' alone, so a command file written to repair the scene (`scene.new` with the same
path, then `scene.save`) runs and exits 0. A script that needs the scene checks whether the first line is this
event. After a `project.open` in the file the same event follows that response when the new project's startup
scene fails.

> [!NOTE]
> Whenever standard output carries protocol data (`--ai-stdio`, `--exec` without `--out`, `--export`), every log
> line goes to standard error, so each line on standard output parses as a response or an event. On Windows the
> executable reads its arguments as UTF-8 from the wide command line and runs with the UTF-8 code page, so a
> project path in any writing system (outside the legacy code page) works.

```cpp
#include "conjure/editor/editor_application.h"
#include "conjure/editor/headless_runner.h"

editor::editor_options options = {};
options.headless = true;
options.projectPath = "C:/games/grid_sweeper";
options.execFile = "C:/games/grid_sweeper/commands/build_grid_sweeper.json";
options.trustProject = true;                  // as --trust-project; PROJECT_NOT_TRUSTED otherwise, for a project nobody answered for
editor::editor_application app = {};
CONJURE_TRY(app.initialise(options, {}));     // no UI layer headless; BAD_ARGUMENTS for an unusable execFile
const int exitCode = app.run();               // the runner's exit code
app.shutdown();
```

## Server and transports from C++

`protocol_server::start(options, projectRoot)` opens the transports the options ask for; `add_transport()` plugs another
one in (tests add a `loopback_transport` and talk through its `loopback_client`: `send(line)`, `receive()`,
`receive_all()`, `disconnect()`). The editor polls the server once per frame (`poll(outRequests, maxRequests,
hostBusy)`), dispatches, `send(response)`s and `flush()`es; `take_closed(out)` reports disconnected clients so their
pending requests are cancelled. `set_project_root(root)` moves the port file, the token files and the audit log when the
editor switches projects (`port_file()`, `token_file()`, `inspect_token_file()`); `stdio_closed()` turns true once the
stdio client is closed, and a headless `--ai-stdio` editor without a TCP server then quits with 0. The end of standard
input is no broken connection: `poll` keeps that client, and one that sent a line past the size limit on any transport,
until none of its requests waits in the server's backlog and `hostBusy` answers false for it (the editor answers from
`command_dispatcher::owes_response` and the requests it holds behind a `project.open`), and only then closes it. A TCP
or loopback client that leaves, and one disconnected for another reason, is closed at once and its waiting requests are
dropped. `set_token(token)` and `set_inspect_token(token)` set a token explicitly, as `--ai-token` and
`--ai-inspect-token` do (`INVALID_ARGS` for the text the other level already has); a TCP transport never runs without
tokens, so `start()` and `add_transport()` generate them when none is set. `requires_token(kind)` says whether a
transport's clients must present one, `access_of(presented)` what a presented token grants (`access_level::NONE`,
`INSPECT` or `FULL_CONTROL`), `access_of_client(id)` what a client may do now (`FULL_CONTROL` for the editor's own,
in-process clients), and `required_access(flags)` in `conjure/editor/editor_command.h` what a command asks for.
`client_count()` counts every connected client, loopback ones included (`editor.state`'s `clients`), and `agent_count()`
the agents among them: the TCP and stdio clients that are not being disconnected and, when they must present a token,
have sent a valid `session.hello` (`editor.state`'s `agents`, the status bar's count). `record_command(entry)` is what
the dispatcher calls for the audit log, and `audit()` is the `audit_log` itself; that class and `access_token.h` are
described in full on [Access tokens and the audit log](access-and-audit.md). `protocol_message.h` has the three structs
(`protocol_request`, `protocol_response`, `protocol_event`), `parse_request` / `parse_response` / `parse_event`,
`serialise` for each, `make_ok_response`, `make_error_response`, `make_id`. `line_splitter` frames bytes into lines with
the size limit and reports an oversized line as a marker at its position.

> [!NOTE]
> `transport_kind::LOCAL` (client 0) is the UI itself, which dispatches without a transport. Clients from TCP
> and stdio get ids from 1 upwards; the loopback transport hands out its own.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `struct protocol_request { id, command, args, coalesceKey, clientId }` / `protocol_response { id, result, errorMessage, errorCode, ok }` / `protocol_event { name, seq, frame, data }` | the three messages |
| `result<protocol_request> parse_request(string_view)` / `std::string serialise(const protocol_response &)` | wire conversion |
| `result<void> protocol_server::start(const editor_options &, const path &)` / `add_transport(unique_ptr<protocol_transport>)` | starting |
| `void poll(vector<protocol_request> &, usize, const host_busy_query &)` / `send(const protocol_response &)` / `flush()` / `take_closed(vector<u32> &)` | one frame of the server |
| `void protocol_server::set_project_root(const path &)` / `bool stdio_closed()` | the port file, the token files and the audit log on a project switch, the end of a stdio session |
| `usize protocol_server::client_count()` / `usize agent_count()` | every connected client, loopback ones included (`editor.state`'s `clients`); the TCP and stdio clients past their `session.hello` where a token is required, the agents the status bar counts (`editor.state`'s `agents`) |
| `result<void> protocol_server::set_token(std::string)` / `set_inspect_token(std::string)` / `bool requires_token(transport_kind)` | an explicit token of either level, who must present one |
| `access_level access_of(string_view)` / `access_of_client(u32)` / `constexpr access_level required_access(command_flags)` | what a presented token grants, what a client may do, what a command asks for |
| `void protocol_server::record_command(audit_entry)` / `audit_log &audit()` | the audit log (the class and the token helpers: [Access tokens and the audit log](access-and-audit.md#api-summary)) |
| `loopback_client loopback_transport::connect()` | an in-process client |
| `static result<vector<protocol_request>> headless_runner::load_command_file(const path &)` / `parse_command_file(string_view)` | reading and parsing a command file, without an engine |
| `result<exec_summary> headless_runner::run(editor_application &, const editor_options &, span<const protocol_request>)` / `exec_summary run_requests(...)` | `--exec` |
| `inline constexpr int EXIT_STARTUP_FAILURE = 2` | the exit code of a startup or project failure, and of a `project.open` whose restart failed for both projects |
| `optional<json::document> editor_application::startup_scene_warning()` | the `STARTUP_SCENE_FAILED` warning data, when the startup scene did not load |
| `std::string_view to_string(protocol_error_code)` | the wire spelling of a code |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Access tokens and the audit log](access-and-audit.md), [Headless mode and the command model](headless-and-commands.md), [The workspace UI](workspace-ui.md)
- C++ guide: [Themes](themes.md), [Fonts and code ligatures](fonts.md), [The toolbar and the status bar](toolbar-and-status-bar.md)
- 🛠 Handbook: [Editor Architecture](../../editor.md), [Testing and Benchmarks](../../../development/testing-and-benchmarks.md) (the `protocol_client` fixture)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
