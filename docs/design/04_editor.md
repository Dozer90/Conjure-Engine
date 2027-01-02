# Design D - Editor and AI Control Protocol (final)

Status: **binding**. Judge's synthesis of two panel proposals (performance-first, robustness-first).
Backbone: the robustness-first threading/ownership/error model, grafted with the performance-first
data-driven command model, bulk commands and cache-driven panels. Every open question is resolved
here; implementers do not make architectural choices.

Scope: editor libraries and executable, command model and undo, AI control protocol (TCP localhost,
stdin/stdout, `--headless --exec`), command catalogue, picking, play/pause/step with snapshot restore,
play-mode persist, workspace layout, themes, screenshots, Distribution stripping, public header list.

Revised 2026-11-13 at the owner's request: play-mode **persist** (D16, 3.13), the default workspace layout
(D17, 3.14) and named, user-customisable **themes** (D18, 3.15). The visual target for all three is the
owner-approved mockup canvas "Conjure editor, finished" (Midnight default plus Autumn, Deep Ocean, Aurora,
Synthwave and High contrast); where this document and the mockup disagree, this document wins.

Revised 2026-11-17 at the owner's request: the editor's own **widget kit** (D28, 3.16). Every visible element is drawn
by the kit to the approved mockup and no stock ImGui style reaches the screen; the specification is in its own file,
[`04b_editor_widget_kit.md`](04b_editor_widget_kit.md), for length. Designer-made widgets, the owner's future goal,
are a concept for discussion and not scheduled: [`18_editor_ui_authoring.md`](18_editor_ui_authoring.md).

Revised 2026-12-09 (editor UX round 2, #249): the mockup is no longer the visual reference. The owner's ruling: "I don't
want a strict 1:1 pixel and colour match with the design, the 'golden' images should be based on the final, approved
design from the actual editor." The kit's pixel goldens and structural references are now captured from the approved
editor (3.16, 04b 3.16.10), and the shell, the Scene view, the inspector, the hierarchy and the Persist panel changed
as 3.13 and 3.14 record. Fifteen built-in themes ship (3.15).

Revised 2026-12-28 (#471). The editor opens a `.cnjr` file named after the project. An export keeps its settings in
`project.json` (06_engine_loop.md). The window offers to rename the file of an older project (3.14). A command cannot
rename it. An unattended session refuses to open the project and gives the name to use.

---

## 1. Overview and decisions

### 1.1 Shape

```
engine/include/conjure/editor/        public headers of conjure_editor_core   (no ImGui, no sockets)
engine/include/conjure/editor/ui/     public headers of conjure_editor_ui     (ImGui stays in src/)
engine/include/conjure/editor/kit/    public headers of conjure_editor_kit    (no ImGui include; D28, 3.16)
engine/src/editor/core/               commands, undo, protocol, dispatcher, play, picking, screenshot,
                                      headless runner, editor_application
engine/src/editor/kit/                the widget kit: tokens, painter, widgets, containers, dock chrome, icons
engine/src/editor/ui/                 docking workspace, panels, gizmos, property drawers
editor/main.cpp + CMakeLists.txt      the conjure_editor executable (fixed name), on Windows with its console
                                      twin conjure_editor_cli (D29)
tests/editor/                         conjure_editor_tests (doctest, null backends)
```

`engine/CMakeLists.txt` adds `src/editor` only when `CONJURE_BUILD_EDITOR` is ON (the root CMake already
forces it OFF for Distribution). Targets: `conjure_editor_core`, `conjure_editor_ui` (both via
`conjure_add_module()`), `conjure_editor` executable. `conjure_runtime` links neither.

### 1.2 Binding decisions

| # | Decision | Rationale |
|---|---|---|
| D1 | Two static libraries: `conjure_editor_core` (everything the AI protocol and headless mode need) and `conjure_editor_ui` (ImGui/ImGuizmo). `editor/main.cpp` is the only executable code. | The entire AI surface is unit-testable with `null` backends without compiling ImGui. UI is a consumer of the same commands, never a second code path. |
| D2 | **Commands are data**: `command_request { string name; json args }`. A `command_descriptor` (name, summary, JSON-Schema subset for args/result, flags, handler) lives in a `command_registry`. UI panels, protocol clients, undo/redo and `--exec` files all submit `command_request`s to one `command_dispatcher`. | One representation; the catalogue is self-describing (`editor.schema`); parity between UI and protocol is structural, not a discipline. Each command is one free function plus one schema string, ideal for parallel implementers. |
| D3 | **Undo is an inverse command.** A mutating handler returns `command_outcome { result, inverse, replay }`; `replay` is the normalised forward request (e.g. `entity.create` with the assigned guid) so redo is deterministic. The `undo_stack` stores inverse/replay pairs and re-dispatches them. | No second mutation path to test. Transactions and batches are vectors of inverses; rollback on failure is "dispatch the inverses recorded so far". The files a step needs are kept on disk, and a step too large to keep is not recorded: D30. |
| D4 | **All-or-nothing handlers.** A handler validates and resolves every argument *before* its first mutation (two-phase inside one function; schema validation already happened in the dispatcher). An atomic `editor.batch` rolls back via inverses, as does an undo or redo step that fails halfway (3.3; amended 2026-12-25, code sweep F756). | A failed protocol request never leaves a half-mutated scene. |
| D5 | Entities are addressed by **scene guid** (`core::uuid`, stable per entity, from the `scene` module) or by hierarchy path. `ecs::entity` ids never cross the protocol. | Entity ids recycle; guids survive play/stop restore, scene reload and undo. |
| D6 | **Main-thread execution at one frame point.** TCP sockets are non-blocking and polled from the main thread. The only extra thread is a blocking stdin reader (`core::jobs::dedicated_thread`). Long operations are **async commands** that park the request id and answer when a job completes (main-thread callback). | No shared editor state across threads; no lock-free queue dependency on `core`; deterministic ordering between UI actions and agent requests. |
| D7 | Protocol is **newline-delimited JSON** (`\n`, UTF-8, max 16 MiB/line). Requests carry a caller `id` (int or string, echoed; `null` when absent - a response is always sent). Events carry a monotonic `seq` and the `frame`. Error codes are stable strings. | Trivial to speak from any agent runtime; resumable logs; typed failures the agent can branch on. |
| D8 | **Bulk commands exist from day one**: `entity.create_many`, `component.set_many`, `editor.batch` (one undo entry, atomic by default). | A grid game is ~400 cell entities; one round trip, one undo entry, one archetype insertion pass. |
| D9 | **Play mode runs in the editing world** with an opaque `scene::scene_snapshot` captured on `play.start` and restored on `play.stop`. While not `EDITING` the undo stack is frozen: a scene edit executes, is not recorded and goes with the restore (one `warning` event per play session says so); `history.undo` and `history.redo` answer `WRONG_PLAY_STATE`. An edit to the project's files is not part of the snapshot and is kept for `play.stop` instead (D21). Selection is remapped by guid after restore. | Simplest consistent rule; snapshot format is the scene module's business (binary chunk copy recommended, see 8). |
| D10 | **Picking is CPU-side**: AABB broad phase over per-entity world bounds (always), triangle narrow phase when the mesh asset keeps CPU geometry (editor builds keep it), `mode:"physics"` delegates to Jolt. No GPU id buffer. | Works with the `null` RHI, unit-testable, no readback latency. |
| D11 | **Hierarchy and inspector are cache-driven**: flat `hierarchy_row` array rebuilt only when `scene::structure_version()` changes, drawn with `ImGuiListClipper`; inspector reads one JSON document per selected component per frame via `reflection_path`. | 10,000 entities cost O(visible rows) per frame. |
| D12 | **Selection is UI state** (not undoable); every change emits `selection.changed`. Editor-only state lives in sidecars: `<scene>.editor.json`, `<project>/.conjure/editor_layout.ini`, `<project>/.conjure/editor_camera.json` (the Scene camera's fly speed), `<project>/.conjure/autosave/` (3.2, #459), `<project>/.conjure/ai_port`, `<project>/.conjure/ai_token` and `ai_token_inspect` (D23, D25), `<project>/.conjure/ai_audit.log` (D26). Per-user preferences (active theme, user themes, recent projects, the column widths a person drags: amended 2026-12-23, #352; the Assets panel's view: #183; what a selection box takes: #381; a person's own layouts: #491) live in the user configuration folder (3.15), never in a project; the answers of project trust live in the per-user state folder of the machine (D27), outside every project for a reason of their own. The scene's **dirty flag** (`editor_context::scene_dirty`: the open scene differs from its file; `scene.info`'s `dirty`, the unsaved-changes dot and question of 3.14) is editor state too, and only a change to the scene sets it: a successful undoable command that is not `ON_DISK` sets it when it is recorded (at dispatch, or at completion for an asynchronous one), while an `ON_DISK` command changes the project's files and leaves it (D21); `history.undo` and `history.redo` set it only through the inverses and replays they dispatch, by the same rule, so undoing a file command leaves a saved scene clean (a step that fails part way sets it); the commands that are not undoable manage it themselves (`scene.new`, `scene.open`, `scene.close`, `scene.save` and `scene.save_as` clear it, `editor.batch` leaves it to its children); `play.stop` puts back the flag `play.start` found, since the restored scene is the scene of then, and sets it after a failed restore (the emptied scene no longer matches its file) and when pinned values are applied (D16, through their scene commands); a module command flagged `MUTATES` and `REQUIRES_SCENE` and not `ON_DISK` sets it once its handler succeeds, because the editor makes every module mutation `NO_UNDO` (amended 2026-12-11, code sweep F473). | Scene/prefab/project files never learn the editor exists. The dirty flag marks only what a save would change, so a file edit, its undo or a play session that changed nothing never asks to save a scene that matches its file. |
| D13 | **Distribution stripping is linkage**: no `CONJURE_EDITOR*` macro in `engine/` outside the editor libraries themselves (whose private `CONJURE_EDITOR_WITH_BINDINGS` is allowed); a review rule, the CI grep is not written yet. Module hooks are data: trivially copyable `editor::panel_desc` / `editor::command_desc` extension records (headers `conjure/editor/panel_desc.h`, `command_desc.h`, installable with the SDK without editor internals) that an `editor_module_consumer` (`modules::module_consumer`, exists only in the editor process) applies; the runtime simply has no consumer for those extension points (R14). CI checks the Distribution runtime binary for `conjure::editor` / `ImGui` symbols. | Impossible to ship editor code by accident; zero preprocessor coupling. |
| D14 | **Headless rendering.** `--headless` uses the null platform and audio backend with rendering off. `--offscreen` enables rendering without a swapchain. `--rhi` then selects the backend and defaults to `auto`. A real device requires `--software-adapter`. Without it, a request for a real device falls back to the null device with a warning. Without `--offscreen`, selecting `d3d12` or `vulkan` has no effect and produces a warning. | Agents can take screenshots on a software device. Headless tests can run without a GPU. |
| D16 | **Play-mode persist.** While playing or paused, a user or protocol client may pin a field, a whole component or a whole entity. On `play.stop` the snapshot is restored as before, then the pinned values (read at the moment of Stop) are re-applied as **one undoable edit**. The persist list is session state: cleared on every `play.start` and after every Stop, never saved, never carried into the next play. | Designers tune live and keep exactly what they chose; everything else still resets. One undo entry makes a bad persist one Ctrl+Z away. Clearing at Start as well as Stop means a crash mid-play cannot leave stale pins. |
| D17 | **A default docked layout is built on first run** (no saved layout for the project) with ImGui's DockBuilder, and every later arrangement is saved to `<project>/.conjure/editor_layout.ini` (D12). Window > Reset layout rebuilds the default. Amended 2026-12-27 (#491): a person can also keep layouts of their own, for every project (3.14). | An editor whose panels open as loose floating windows is unusable (code sweep of 2026-11-12, editor UI blockers). |
| D18 | **Themes are data.** A theme is a JSON document of semantic colour roles, chrome gradients, fonts and metrics. Built-in themes ship inside the editor; users duplicate, edit and save their own in a per-user folder; the active theme is a per-user setting, not a project setting. | Taste is personal and must not churn project files or version control. Data, not code, lets users and agents create themes without rebuilding the editor. |
| D15 | Discoverability: `session.hello` returns protocol/engine versions and `schemaHash`; `editor.schema` returns the whole catalogue with schemas; `reflection.components` returns every component type with fields, defaults and attributes. A test dumps `editor.schema` to `docs/generated/editor_protocol.json`. | The agent never depends on documentation that can drift. |
| D19 | **`project.export` has no `config` argument and `project.create` no `template`** (code sweep F650). Both were read and discarded; a client that still sends either gets `INVALID_ARGS`, because unknown top-level arguments are refused. An export is always a Distribution export (06_engine_loop.md 3.6), and the export dialog has no Configuration field. A validated `config` enum that selects a real export configuration is wanted later and comes back with the distribution-layout work. **The player an export copies** (amended 2026-12-15): a named `distributionDirectory` wins; without one, the editor copies the `player/` folder beside it (`engine_directory()/player`), the Distribution player that the downloadable editor's packages carry. A `player/` that lacks one of the runtime executable, `conjure_shared`, `nethost.dll` (where the MSVC build links it), `shaders/` or `THIRD_PARTY_NOTICES.txt` is refused with `PATH_NOT_FOUND` naming the first missing entry, before anything is cooked, unless `copyRuntime` is false; a dangling link where `player/` should be counts as an incomplete one. An editor built from source has no `player/`: its export without a `distributionDirectory` copies no runtime and its warning names the folder where the player was looked for. The export dialog sends no `distributionDirectory`, so the downloaded editor's dialog exports a game that starts, and it lists the export's warnings under its status. Amended 2026-12-28: the exported game's name, graphics choice, and folder may differ from the project's, and by default the finished game is started once before it replaces anything (#460, #449; 4.4). | A silently ignored input, with a dialog default of "development", told users they had chosen something. Refusing it is the only honest answer until it selects something. |
| D20 | **Deleting the open scene asks first, deleting the startup scene warns, and "not found" has one meaning per code** (code sweep F656). `asset.delete` refuses the file behind the open scene with `INVALID_ARGS` unless the client passes `closeOpenScene: true`; it then deletes the file and runs `scene.close {discard: true}`, in that order, so a delete the file system refuses leaves the scene open with its unsaved changes and its history (should the close fail after the delete, the file is put back). When the scene's file is gone already, the refusal says that the open scene is the only copy and that `scene.save` writes it back (amended 2026-12-24, #382). "The open scene" and "the startup scene" are decided by file, not by spelling (`editor_context::is_open_scene` / `names_asset`): on a volume that ignores case a scene opened as `Scenes/Main` is still the file registered as `scenes/main`. In the UI the asset browser asks first and sends exactly that request (while playing or paused, when the command would refuse it, the button is disabled and the question says to stop playing). Amended 2026-12-28 (#484): a file or folder that something uses is asked about with a choice for each used file, and its users are rewritten in the same history step (3.14, 4.4). Because closing clears the undo history, `closeOpenScene` is refused inside a batch, an active transaction (3.4), and an undo or redo step (`INVALID_ARGS`) and while playing (`WRONG_PLAY_STATE`); the delete becomes the history's first entry, and undoing it restores the file without reopening the scene. Deleting the project's startup scene succeeds and emits `warning {code: "STARTUP_SCENE_DELETED", message, path}`; the project file keeps naming it. Error codes: a file or folder that does not exist is `PATH_NOT_FOUND` in every command (`asset.import` source, `scene.open`, `project.open`, `editor.exec_file`, `script.read` / `script.delete`, `module.discover`, the `distributionDirectory` of `project.export` when the runtime is copied from it, the source file of a registered asset in `asset.set`, `asset.delete`, `asset.reimport` and `prefab.apply`); one that exists but cannot be read (a directory where a file is expected, a denied access) is `IO_ERROR`; `ASSET_NOT_FOUND` is only an asset reference (uuid or asset path) that names no asset in the database. | An open scene whose file is gone cannot be saved back the way the user expects, so losing it must be a decision; the startup scene is often replaced on purpose, so it only needs to be said. One code per meaning lets a client branch: fix the path, fix the permissions, or import the asset. |
| D21 | **File edits made while playing become one undo entry at `play.stop`** (code sweep F089). The command flag `ON_DISK` marks the undoable commands whose effect lives in the project's files and not in the scene: `asset.import`, `asset.reimport`, `asset.create_folder`, `asset.delete`, `asset.delete_folder`, `asset.move`, `asset.duplicate`, `asset.create_material`, `asset.set`, `asset.restore`, `prefab.apply`, `project.set_settings`, `project.move_scripts`, `script.create`, `script.write`, `script.delete`, `ui.create`, `ui.edit` and `ui.generate`. `play.stop` restores the scene snapshot and nothing on disk, so while the undo stack is frozen the dispatcher hands the inverse and replay of each such command to the `play_controller`, also for the children of an `editor.batch` (a batch that rolls back keeps none), and `play.stop` pushes them, in the order they ran, as one undo entry labelled `File changes during play`, the way D16 turns pinned values into one entry. `asset.move`, `asset.duplicate` and a delete with `resolutions` are refused while playing, since they rewrite the files the running game reads. Its result carries `fileChanges`, the number of commands in that entry. Undo itself stays frozen during play. The flag needs `MUTATES` and excludes `NO_UNDO` (the registry refuses anything else, and a module command loses it), and it promises that neither the inverse nor the replay refers to scene state: `prefab.apply` replays as an `asset.restore` of the bytes it wrote, and history leaves the links of one run while playing alone. `prefab.create`, `scene.save` and `scene.save_as` are editing-state commands instead (`WRONG_PLAY_STATE`): the inverse of `prefab.create` unpacks an entity the restore throws away, and a save would write the play session's scene over the edited one. Warnings, once per play session each: `UNRECORDED_PLAY_EDIT` for the first scene edit, whose message names the `ON_DISK` commands as the edits that are kept, and `PLAY_FILE_EDIT {cmd}` for the first file edit. `history.clear` while playing clears the stack only: what the session kept is not history until `play.stop`. Amended 2026-12-22 (#341): `asset.reimport` is `ON_DISK` too, since the importer switch it makes is undoable (4.4); a reimport that leaves the `.meta` as it was records nothing, so play keeps nothing for it. The entry is one step: when its undo is blocked by a metadata restore (3.3) and then skipped, all the session's file edits leave the history with it, and when a later command of the entry fails, the part already undone is taken back and the entry stays for another try (3.3; amended 2026-12-25, code sweep F756; before, the partly undone entry was dropped). When the files are too much for one step, `play.stop` pushes one step per command (D30). | The old rule recorded nothing while frozen and its warning said `play.stop` discards the edit, which was false for everything on disk: a script written or an asset deleted during play stayed, with no way to undo it. Refusing those commands would block editing scripts against the running game, a real workflow; keeping the inverses costs one vector and makes every file change one Ctrl+Z away. |
| D22 | **`--exec` checks its command file before the engine starts, and a startup scene that did not load is the first line of its output** (code sweep F659). `editor_application::initialise` checks what needs no engine, in this order: the arguments, the project file and the merged configuration (`make_engine_desc`), then the command file (`headless_runner::load_command_file` reads and parses it); only then does the engine start. A missing or malformed file is still `BAD_ARGUMENTS` and exit code 3, but no window, device or asset scan comes first, and a bad flag or a missing project is still what is reported when the file is unusable as well. A startup scene the engine cannot load remains what 06_engine_loop.md makes it for an editor, a start over an empty world, and it does not change the exit code. The engine keeps the failure (`engine::application::startup_scene_failure()`), and the runner writes `warning {code: "STARTUP_SCENE_FAILED", message}` as the first line of the NDJSON output, before any request runs. After a `project.open` restart the application emits the same event to every client of the session. A `project.open` that was answered and then did not open its project emits `warning {code: "PROJECT_OPEN_FAILED", message, project}` to every client: the trust re-check before the restart dropped it (the answer was taken back meanwhile; the open project stays), or the new project's engine did not start (the previous project starts again, or none when there was none or it is no longer trusted). `project` is the folder that did not open, and the message says why (after a failed restart, also which project runs now). When the previous project does not start again either, the editor quits with `EXIT_STARTUP_FAILURE` after the frame, and the warning reaches a client only if the server still flushes it (amended 2026-12-15). | A mistyped file name cost a whole engine start before it was reported, and a run over a broken startup scene looked like a clean run over an empty world: only the log said otherwise, and a script does not read the log. Failing the run instead would lock out the command files written to repair that scene. `project.open` is answered when it is accepted, before its restart, so a restart that failed had no answer left to say so. |
| D23 | **A TCP client presents a token, and the editor generates one by default** (code sweep F740). When a TCP transport starts and no token was given, the server takes 32 bytes from `std::random_device("/dev/urandom")` (`generate_access_token`, 64 hexadecimal digits); the device is named so that each supported standard library reads the operating system's generator: libstdc++ the device `/dev/urandom` (asked for nothing it would take the processor's RDSEED or RDRAND instruction on x86), libc++ that device, `getentropy` or `arc4random` as it was built, the Microsoft library `rand_s` (it ignores the name). The server writes them, with a newline, to `<project>/.conjure/ai_token`, before it writes `ai_port` beside it. The file goes through `core::vfs::write_private_file`: created with mode 0600 on POSIX and, on Windows, with an access control list that names the user running the editor alone and inherits nothing from the folder. A client reads the two files and sends `session.hello {token}` as its first request; anything else answers `UNAUTHORISED` once and the connection is closed, with one INFO log line that names the client id and nothing the client sent. The check is `constant_time_equals`, in one place (`protocol_server::access_of`), for the handshake and for the `session.hello` handler. The guards that keep a token out of text the editor passes on or records (`protocol_server::contains_token`, the audit log of D26) search with `constant_time_contains` / `constant_time_starts_at`, which compare the whole token at every position without stopping early, over a bounded text (`contains_token` counts a text over 1 KiB as holding a token without searching it): no client text is held against a token with an ordinary search. Which transports are gated: TCP always (a TCP transport never runs without a token); stdio and the in-process loopback only under an explicit `--ai-token <t>`, which then gates every transport as before and is also the token in the file. An empty `--ai-token` is refused (`INVALID_ARGS`). The files follow `project.open` and are removed when the server stops. Limits, all stated where they apply: accounts the operating system lets pass any permission (root, administrators) can read the file; a volume that cannot restrict a file to its owner (FAT, exFAT) gets no token file, a WARN says so, and TCP clients then need `--ai-token`; a server started without a project writes neither file, so its TCP port cannot be used until a project is open (INFO with a window, WARN headless) unless `--ai-token` was given; the files of a second editor on the same project replace the first editor's, and whichever editor stops first removes them. The token is never logged, never part of an event and never part of an error message. The token code carries more than one token: `access_level` is what a token grants, `client_state::access` records it, and `token_file_name(level)` names the file of a level; D25 adds the inspect-only token on that shape, and with it `--ai-inspect-token`, which gates every transport as `--ai-token` does. | The loopback port was open to every program of the machine and, through a browser, to every web page; `--ai-token` was the only gate, it was off by default and its value sits in the process list. A generated token in an owner-only file is on by default and needs nothing typed. stdio is the process that started the editor and the loopback is code inside it: neither can read a file before a project exists, and neither is an attacker the token could stop. |
| D24 | **A protocol client is the local user; the connection is what is guarded** (code sweep F187). A client that got through the gate of D23 may do what the user who runs the editor may do: read and write files anywhere that user can, build and load code (`script.compile`, `script.reload`, `module.build`, `module.load`), start an export. No command confines its paths to the project, and none pretends to. Three rules follow from that. (1) The argument checks stay, as checks of well-formed input: `is_safe_tool_argument` on what `module.build` and `script.compile` hand to `cmake` and `dotnet`, and the manifest's `binary` being a plain file name, stop a value from being read as an option or a path by the tool; they are not a sandbox. (2) A relative on-disk path in an argument is relative to the project root, never to the editor's working directory, which a client neither chose nor knows: `editor.exec_file {path}`, `project.export {directory, distributionDirectory}`, `module.discover {directory}`, `view.screenshot {path}` and `asset.import {source}` (a source that is no asset path) go through `support::project_relative_path` (lexical, `..` allowed; an empty text and any path while no project is open stay as given, and `module.discover` alone reads an empty `directory` as the project root, as it always did). `project.create` and `project.open` name a project root and keep taking their `path` as the operating system resolves it. The command line is not a protocol client: `--export` and `--distribution` are made absolute against the working directory before `project.export` sees them, and `--exec` reads its file directly. (3) A client whose first line is not a request (`PARSE_ERROR` or `INVALID_REQUEST` before any line of it parsed) gets that answer and is disconnected, on every transport: an HTTP request a web page sends to the port ends at its request line, and the JSON in its body is never read. The AI Session panel opens its loopback connection with `session.hello` for the same reason. Decided with it, and all three built: an inspect-only token beside the full-control one (D25), an audit log of protocol commands under `.conjure/` (D26), and a trust question before an untrusted project's scripts or native modules run (D27). D27 guards what the editor is pointed at; this decision and D23 guard who drives it. With D25 the sentence above reads "a client that presented the full-control token": the inspect-only one opens what D25 lists and nothing else. | `module.build` was hardened "so a localhost client cannot run arbitrary programs" while five other commands read, wrote or loaded any path: the stated rule was not the real one. The real one is simpler and can be kept: guard who connects (D23), then trust them as the user. |
| D25 | **Two tokens: full control and inspect only, and the command's flags decide** (code sweep F187, decided with D24). Beside the full-control token the server keeps a second one that grants `access_level::INSPECT` (`NONE < INSPECT < FULL_CONTROL`). It is generated, written and removed with the first: `<project>/.conjure/ai_token_inspect`, owner-only through `core::vfs::write_private_file`, before `ai_port`. `--ai-inspect-token <t>` replaces it; like `--ai-token` it gates every transport, the token that was not given is generated, and the same text for both is refused (`INVALID_ARGS` on the command line, in `start`, `set_token` and `set_inspect_token`), because one text cannot grant two levels. `protocol_server::access_of(presented)` is still the one comparison: both tokens are always compared, each with `constant_time_equals`. **The rule.** A new command flag, `READ_ONLY`, marks the commands that change nothing clients share (not the scene, not a file, not the selection, the camera, the play state, the console or the history) and neither start a program nor load code; what belongs to the calling client alone (its event subscriptions, its pending reply) is its own. `required_access(flags)` is the whole rule: `INSPECT` with the flag, `FULL_CONTROL` without. No command is decided by its name, so a command added later, by the editor or by a module, needs full control until it is flagged. The registry refuses `READ_ONLY` with `MUTATES`; a module command that says both keeps `MUTATES`. Section 4.4 lists the flagged built-ins. `tests/editor/test_command_catalogue.cpp` pins that set. **Where it is applied.** `command_dispatcher::dispatch_internal`, right after the name lookup and before schema validation, preconditions and the handler, for top-level requests and batch children alike: `UNAUTHORISED` with `details {required, granted}`, and the client stays connected. The granted level is `protocol_server::access_of_client(id)`: what the client's last accepted `session.hello` granted, or `FULL_CONTROL` for an id no transport knows (the UI, `--exec`, `--export`, an `editor.exec_file` task: the editor's own code). **The hello.** `session.hello` answers `access`. The last accepted hello decides: the other token raises or lowers the same connection; a wrong token is refused and changes nothing; on a transport that asks for no token a client can still present the inspect token to restrict itself, and any other text is ignored there as before. Limits, stated where they apply: inspect-only limits what a client changes, not what it learns (the scene, the C# sources in the project's assets, the asset list, the console, every event); `editor.batch` needs full control even for a batch of reads; `view.screenshot` needs full control because it writes a file at any path; the editor cannot check a module's `READ_ONLY` promise; the AI Session panel always presents the full-control token, being the user at the editor. An inspect-only client cannot read the token files: the one flagged command that returns a file's content, `script.read`, ends inside the project's assets at a C# file (links resolved). Events reach inspect-only clients too, so the two places where one client's slip would be passed on are checked with `protocol_server::contains_token`: the client name `session.hello` logs and the command name in `command.executed` (a text over 1 KiB is treated as holding a token and is not passed on); what a client sends as ordinary data (an entity name) is its own to guard. | "An authorised client is the user" (D24) leaves no way to let a program watch: a reviewer agent, a dashboard, a recording tool each needed the token that can also delete the project. A second token costs one comparison. Deciding by flag, opt-in, keeps the rule in one function and makes the safe answer the default for every command nobody thought about; deciding by `MUTATES` alone would have opened `editor.quit`, `play.start`, `script.compile` and `view.screenshot`. |
| D26 | **Protocol commands are recorded in an audit log under `.conjure/`** (code sweep F187, decided with D24). Every request of a transport client (TCP, stdio, loopback, the AI Session panel among them) that reached the dispatcher is appended to `<project>/.conjure/ai_audit.log`, one JSON object per line: `{time (UTC), clientId, transport, access, cmd, args, ok}`, plus `error` (the code) when it failed, `"async": true` and a fresh `asyncId` on acceptance of deferred work, then `"outcome": true` with that same ID on completion (3.12), and `"batch": true` for a child of `editor.batch` (children first, then the batch). Refused requests (`UNAUTHORISED` by scope, `INVALID_ARGS`, `UNKNOWN_COMMAND`) are recorded like any other. `command_dispatcher::dispatch` and `run_batch` hand the request to `protocol_server::record_command`, which adds transport and access and drops ids no transport knows; `audit_log` (`conjure/editor/protocol/audit_log.h`) formats, bounds and writes. **No token.** The value of a member named `token` is written as `"[withheld]"` at any depth of any command (so also for a hello under a mistyped command name); wherever else a text of the request (command name, key, string value) contains one of the two tokens that part is `"[token]"`, replaced before any cut; arguments whose serialised form still contains one (a number equal to an all-digit token) are withheld as a whole. The tokens are looked for with the `constant_time_` functions of D23, never with a substring search. One limit: the record's own words are not client text, so a token that is part of them (a one-letter `--ai-token`) cannot be kept out. **Bounded.** A line is at most 4 KiB (command name cut to 128 bytes, a string or key to 160, an array to 16 items, an object to 32 members with a `"...": "<n> more"` member for the rest, nesting to 6 levels, arguments over 2 KiB replaced by a note of their size); the copy stops once what it kept passes 2 KiB, so the work of a record is bounded too, whatever the width or length of the request (one line may be 16 MiB); a file at most 4 MiB; a line that would pass that makes the file `ai_audit.1.log`, replacing the one before, so the two never exceed 8 MiB; a file found larger when the log opens is removed. The log therefore covers the most recent commands, and a busy client pushes older lines out. **The file.** Created on the first record, owner-only through `write_private_file` (an ordinary file on FAT and exFAT, where an existing one is appended to as it is); an existing regular file that `is_private_file` does not accept (another account made it readable by others, or a hard link to one) is replaced by an owner-only one with a warning, its records lost; a symbolic link at the path is replaced, not written through (check and open are two steps). Flushed once per frame with the server. A write failure is one WARN and no more records until the project changes; it never fails a command. Not recorded: the editor's own requests (the UI's would be one line per dragged frame; `--exec`, `--export`; the commands inside a file run by `editor.exec_file`, whose own line names the file), a client that failed the handshake (it never reaches the dispatcher, so a stranger cannot fill the log), undo inverses, redo replays and batch rollbacks (the `history.undo` or `editor.batch` line stands for them), and anything while no project is open, the session's first `project.open` included (a `project.open` from an open project is recorded in the project it left). Two editors on one project append to the same files and each counts only its own lines, so a file can then hold up to twice its limit. When the full file cannot be moved to `ai_audit.1.log` (a folder has that name, or a program holds a file open in a way that forbids the move) it is emptied in place: the bound is kept, its records are not. It is a record for the user, not evidence: a full-control client can delete it. | With D24 an authorised client acts as the user, and an agent does in a minute what a person does in a day; afterwards "what did it run, and what was refused" had no answer but a log at INFO that names no arguments. The project folder is where the session files already live and where the question is asked. Bounding it and keeping tokens out are what make it safe to leave on by default. |
| D27 | **A project is opened only after somebody answered for it: project trust** (code sweep F187, decided with D24). Opening a project runs code from its folder with the rights of the user who runs the editor: the engine's startup loads the native modules its `module.json` files name and the build of its scripts, a window compiles scripts that changed, `script.compile` and `module.build` then run `dotnet` and `cmake` over its project files, and `play.start` runs its scripts. None of it can be taken back, so the question comes before the first of it. **One gate, at the opening.** `editor_application` starts an engine over a project only when its `project_trust` (`conjure/editor/project_trust.h`) holds an answer, and asks it in the three places a project is opened: `initialise()` for `--project`; `request_open_project()` for `project.open`, which answers the new error `PROJECT_NOT_TRUSTED` with `details {path, state, prompt}` and schedules nothing; and the restart at the frame boundary, which asks again in case the answer was revoked in between (the restart is then dropped with a WARN, before anything of the running engine is touched, and the editor stays on the project it has). An untrusted project is not opened with its code. **Safe Mode opens it without** (amended 2026-12-28, #486): `--safe-mode`, `project.open` with `safeMode: true`, or the window's *Open in Safe Mode* needs no answer and records none. The switch is one engine setting, `engine_config::runsProjectCode` (06_engine_loop.md), which no project file key and no engine flag can set: while it is false no shared library of any module loads, .NET does not start, no script assembly loads, and a cooked project's own runtime components stay closed. `editor_application::boot_engine`, where every engine of the editor starts, refuses one that would run the code of a project without an answer. The commands that would run code later (`play.start`, `project.export`, `script.compile`, `script.reload`, `module.load`, `module.reload`, `module.build`) carry `RUNS_PROJECT_CODE`, and the dispatcher answers `SAFE_MODE` for them, whoever sends them. The scene can be edited and saved: script components keep their values, and so does the data of a plugin's components. Opening a project writes files too, so two things wait for the answer: a project whose assets folder lies outside its own folder, links followed, does not open in Safe Mode, since the start makes that folder and writes `.meta` files in it (checked before the editor renames an old `project.json`, so a refusal leaves the disk alone), and the same goes for a project whose `.conjure` folder is a link or that has a link in its asset cache, since the start fills that cache and deletes leftover files in it; and the note of an interrupted move, which lies in the project and names files to rename, is followed only in a project somebody answered for. The mode lasts until the project is opened again; `project.trust` alone does not end it. A module that has only content is held back too, so its assets are missing until then. **Answers are explicit, never implied.** *The window.* A windowed session that runs neither `--exec` nor `--export` (`editor_application::can_ask_about_trust`) starts without its untrusted `--project` and shows a modal question over the start screen, a widget-kit dialog titled "Trust this project?" that asks "Do you trust the authors of this project?", with the path (the resolved folder an answer records, `project_trust::project_key`, not the spelling that was typed: a path relative to the working directory or the name of a link is shown as the folder it names) and what trusting means: *Trust and open* sends `project.trust` and then opens the project as File > Open Project does, so while editing a scene with unsaved changes is asked about after the trust question (3.14), and *Trust and open* is refused, recording nothing, while that question or Save Scene As holds another action (amended 2026-12-11, code sweep F103); *Cancel*, or Escape, closes the question and records nothing. Since 2026-12-28 (#486) *Open in Safe Mode* is the first and main button: it opens the project without its code through the same questions, and records nothing either. A bar under the toolbar then says that scripts and modules are off, and its *Trust and Reload* trusts the project and opens it again; Play, Export, Compile Scripts, and Attach Script are disabled. Only *Trust and Open* and *Trust and Reload* trust, and Enter never does: in the question it presses *Cancel*, where the keyboard starts, and no other button. Nothing acts behind the question: while it is up the workspace's global shortcuts (Ctrl+Z, Ctrl+Y, Ctrl+S, F5, Shift+F5) wait, as they do behind the workspace's other dialogs, so nothing changes the scene, saves it or starts play behind a question the user has not answered (MERGE-03 of the editor UX landing). An open or create from the start screen or the File menu that the question answers (`PROJECT_NOT_TRUSTED` while `editor_context::trust_prompt()` names the folder) is no failure: no problem line, the Open dialog closes, and *Trust and open* completes the open. A `project.open` that a protocol client sends for an untrusted project is refused like any other, and raises the same question for the person at the window. The question is context state (`editor_context::trust_prompt`), reported by `editor.state` as `trustPrompt`; it survives an engine restart and closes when anybody trusts that project or it is opened. *The command line.* `--trust-project` answers for the project of `--project`, for that run and no longer; it needs `--project` and writes nothing. Where nobody can be asked (`--headless`, `--exec`, `--export`) an untrusted `--project` ends `initialise` with `PROJECT_NOT_TRUSTED` before the engine starts, exit code 2. It is the last of the checks that need no engine (D22), so a bad flag, a missing project and an unusable `--exec` file are reported first. *The protocol.* `project.trust {path, remember?=true}` (the path must hold a project), `project.revoke_trust {path}` (the folder may be gone by then) and `project.trust_state {path?}` (`read_only`). The first two need full control and cannot run inside a batch, which could not take them back. No other command trusts, `project.open` least of all. One command records trust without having been asked to: `project.create`, for a project it wrote into a folder it made itself (one that did not exist), because everything in it then came from the editor (`result.trust`); created in a folder that was already there, even an empty one, it stays untrusted, since whoever made that folder or may write it can add a `module.json` later (the folder the editor makes gets the permissions its parent hands down). **What is remembered, and where.** A project is the resolved absolute path of its root folder (`project_trust::project_key`: links, `.` and `..` resolved by the file system, UTF-8, forward slashes). An answer for the session lives in memory. A remembered answer lives in the trust store, a JSON file `{schema_version, projects: [{path, trustedAt, origin}]}` outside every project: `trusted_projects.json` in the per-user state folder of the machine, which is `%LOCALAPPDATA%/Conjure` on Windows (the known folder that does not roam), `$XDG_STATE_HOME/conjure` or `~/.local/state/conjure` on Linux, and `~/Library/Application Support/Conjure` on macOS; `--trust-store <file>` names another file. It is not the user configuration folder of 3.15, on purpose: a list of paths of this machine must not roam to another machine, where the same path may hold other files. The folder is resolved inside the editor module (`engine/src/editor/core/user_paths_{windows,posix}.cpp`, chosen by CMake like the socket layer) until `platform` has the per-user folders 3.15 asks of it. Only `conjure_editor`'s `main` names the default file (`default_trust_store_file`); an `editor_application` given none remembers nothing, so tests and embedders never touch the user's folder by accident. The store is written through `core::vfs::write_private_file` and believed only while `core::vfs::is_private_file` holds, since an entry another account planted would open a project without the question (the check and the read are two steps on the path, not one on an open file, so a file swapped in between is believed: the store's folder must not be writable by other accounts; the default folder is not, and a folder named with `--trust-store` is the caller's choice); a store that fails that check, does not parse, has a newer schema version or exceeds 4 MiB counts as empty (one WARN per read) and is replaced by the next remembered answer. It keeps the newest 1024 answers. `origin` records who answered (`editor` for the window and the editor's own requests, the transport name for a protocol client, `created` for `project.create`), because the audit log (D26) has no project folder to write to while a session's first project is being trusted. **Limits, stated where they apply.** Trust belongs to the path, not to the files: what is later put into a trusted folder (a pull from a repository) runs without a question, and a project that was moved or copied is asked about again. Two spellings the operating system does not resolve to the same text (another letter case on a volume that ignores case and does not report the stored one) are two projects, and the second is asked about. Trusting a project trusts what its project file names, wherever that lies. Revoking does not close the project that is open; it counts from the next opening, and the restart that follows a `project.open` whose engine failed to start is one: a previous project no longer trusted is not started again, and the editor goes on without a project (a WARN says so). An answer the store cannot take (no per-user folder, a volume without owner-only files, something in the way), or one the store no longer shows right after it was written (another editor rewrote it), holds for the session, with a WARN, and a revocation the store cannot take is an error. Two editors that answer at the same moment read and write the store one after the other without a lock: one answer can be lost and is then asked for again. A client that presented the full-control token is the user (D24) and may answer; an inspect-only client may only ask. A client must be connected to answer: a windowed editor that started without its untrusted project has no project folder for the token files of D23, so over TCP nobody can answer for it until the person at the window did (or `--ai-token` named a token), which is the order this decision wants. A command file is commands: one that came with a project can answer for that project, as it can do everything else, so it is read before it is run (`--exec`, `editor.exec_file`). The commands that load code from a path the caller names (`module.discover {directory}` followed by `module.load`) are D24's business, not a project being opened, and are not gated here. `conjure_runtime` runs the project it is given: running a game is the answer. | A project folder is somebody else's program. Until now `conjure_editor --project <downloaded folder>` loaded that folder's native libraries during startup, before the first frame, and nothing asked. D23 and D24 guard who drives the editor, not what it is pointed at. One gate at the opening needs no list of commands that must be kept complete and holds for every command added later; a list of gated commands is exactly what a new command slips through. Keeping the answers outside the project is what makes them answers: a store inside the folder would let the project trust itself. |
| D28 | **The editor draws every visible element through its own widget kit, to the approved mockup; stock ImGui widgets and style never reach the screen.** A third editor library, `conjure_editor_kit` (namespace `conjure::editor::kit`, whole-archived into `conjure_shared`), draws everything visible through `ImDrawList` from theme tokens: reusable containers (panel shell, toolbar strip, property grid, tree, list, table, grid, status strip, overlay card, banner, menus, popups, modals, tooltips) and widgets, each a props struct, a pure `measure`, a `draw` and a free function. ImGui keeps behaviour only: input, ids, focus and navigation, text editing, docking with its ini layout (D17), the popup stack, scrolling and clipping. Four guards hold the line: an include rule keeps `ImGui::` out of panel code, every colour only stock widgets read is a magenta canary in tests and Debug builds, a stock-item counter catches stock items the canary cannot see, and a sweep covers every surface in all six themes. Modules use the same kit; their widgets get the kit's `widget_scope` and `painter`, never the raw ImGui context. The fonts ship as pinned downloads: Inter for the UI, and Fira Code, the default code font, whose ligatures the kit draws by replaying the font's contextual alternates; JetBrains Mono stays selectable. D1 holds: `conjure_editor_core` still builds without ImGui. Specified in 3.16 ([`04b_editor_widget_kit.md`](04b_editor_widget_kit.md)), where the docking path is left to a phase 0 spike and the mockup rulings are the owner's to overrule. Note of 2026-12-09 (editor UX round 2, #249): the reference is now the approved editor, not the mockup (the owner's ruling, quoted at the head of this document); the goldens and structural references are captured from it and cover the six original themes, and the no-stock sweep runs all 15 built-in themes (3.15, 3.16). | The owner's MVP requirements are clean, reusable widget containers and no default ImGui interface style. Recolouring ImGui (3.15 as built) cannot meet them: stock widgets pick their own sizes, paddings, states and glyphs, so the editor still reads as ImGui. An immediate kit keeps panel code and the 334 UI tests portable; measure-plus-draw widgets and a widget catalogue keep the owner's future goal open, module authors making their own widgets ([`18_editor_ui_authoring.md`](18_editor_ui_authoring.md), a concept). |
| D29 | **On Windows the editor is two executables: `conjure_editor`, a GUI program, and `conjure_editor_cli`, its console twin** (ticket #295, amends code sweep F541). Both are built from the same sources and take the same flags. `conjure_editor` is a GUI-subsystem program in every configuration (`WIN32_EXECUTABLE`, with `mainCRTStartup` as its entry point so `main()` stays): the Start menu, the shortcuts and the packages start it, and no console window opens beside it. `conjure_editor_cli` keeps the console subsystem: terminals, scripts, CI and agents run `--exec`, `--headless`, `--ai-stdio`, `--export` and `--help` through it. Building `conjure_editor` builds both and the packages ship both. Linux and macOS keep the one `conjure_editor`. The GUI editor does not attach to the console of a terminal that starts it. Started without standard streams (a shortcut), it shows a start that fails before its window opens in an error box and `--help` in an information box, as the runtime does; the twin's messages, help hint and usage line name the twin. | F541 kept the console subsystem so that the standard streams work, and a Start-menu launch then opened a console window of log lines beside the editor (found in the #101 installer test). A shell waits for a console program and returns its exit code, but PowerShell and the cmd prompt return at once from a GUI one (a cmd batch file waits, yet shows nothing it prints), so the batch flags need a console program; a GUI editor and a console twin is what several engines ship. Attaching the GUI editor to its parent's console was rejected: the shell has already returned, the log would interleave with its prompt, and that terminal's Ctrl+C would end the editor. A program that redirects the GUI editor's streams (the docs and soak tools) still reads them. |
| D30 | **The files undo needs are kept on disk, and a change too large to undo asks first** (code sweep F497, F729, F756; 2026-12-25). The history holds at most 1024 steps and 4 GiB, at most 256 MiB of that in memory; the person sets the steps (16 to 10000) and the size (64 MiB to 64 GiB) on the Undo History page in Preferences. The files of one request that pass 1 MiB together go to `<project>/.conjure/undo/`, a folder per editor session that goes when the editor closes; one an editor left behind by crashing goes when the project is opened next. A file taken out of the project is moved there, not copied. A step that brings back or removes a file moves it again, so a large delete, its undo and its redo each cost a rename (a copy only when the assets lie on another drive). An import of a new file keeps nothing until it is undone: it needs no undo space, never asks and can always be undone. **A file moved out of the project is never deleted because nothing refers to it any more.** Only an act that means it deletes one: a limit, a cleared history, a new edit that drops the redo steps, the editor closing, a drop undone in a way that cannot be redone, or the project having the contents again. Everything else moves it to `<project>/.conjure/recovered/`, with a WARN that names it. A change that even an empty history could not hold answers `UNDO_TOO_LARGE` with nothing changed. With `allowUnrecorded` on the request it runs without a record and the history starts new. The window asks its person instead, who can also raise the limit first; a delete (the flag `DELETES`) asks even when the person switched the question off. A group that does not fit as one step becomes one step per command. | Undo kept every deleted or replaced file as base64 text in memory: one large file pushed out the whole history, and a file above the budget made a step that was over the limit for ever. Copying imported files for a possible redo was rejected: it wrote each one twice, and a dropped pack of some gigabytes pushed out every older step. Dropping an oversized change's record in silence was rejected as well: a person finds out only when Undo does nothing. |

### 1.3 What was rejected and why

- Transport threads + lock-free queues (P1): a `core` dependency and a second ownership domain for no
  measurable gain; an agent issues tens of requests per second. Main-thread polling instead.
- Byte-offset inspector reads from ECS chunks (P1): couples the editor to chunk layout and cannot serve
  C# script fields. JSON through reflection is the one mechanism.
- `command_registry::freeze()` (P1): incompatible with runtime `module.load` adding commands.
- Class-per-command virtuals plus a separate handler layer (P2): two representations of every mutation;
  UI/protocol parity would become a review discipline instead of a structural fact.
- One-async-per-client `BUSY` (P2): relaxed to 8 pending async requests per client.
- Fire-and-forget requests (P1): an agent would lose error reports, so a response is always sent.

## 2. Data model

### 2.1 Commands

```cpp
namespace conjure::editor {

    enum class command_flags : std::uint16_t {       // enum class + NONE per CONVENTIONS 3 (R31)
        NONE = 0,
        MUTATES = 1 << 0,                    // Recorded in the undo stack, bumps revision.
        REQUIRES_PROJECT = 1 << 1,
        REQUIRES_SCENE = 1 << 2,
        EDITING_ONLY = 1 << 3,               // Refused while PLAYING or PAUSED.
        PLAYING_ONLY = 1 << 4,               // Refused while EDITING.
        ASYNC = 1 << 5,                      // Handler answers later through async_reply.
        UI_ONLY = 1 << 6,                    // Hidden from editor.schema (panel focus etc.).
        NOT_IN_BATCH = 1 << 7,               // Implied by ASYNC; also editor.batch, editor.begin_transaction/
                                             // end_transaction/quit, history.undo/redo, module.load/unload/reload,
                                             // play.start/stop, project.create/open, scene.new/open/close
                                             // (play.pause/resume are batchable).
        NO_UNDO = 1 << 8,                    // MUTATES without an inverse (module commands, command_desc); not recorded.
        ON_DISK = 1 << 9,                    // Undoable, and the effect lives in the project's files, not in the
                                             // scene: kept while playing, one undo entry at play.stop (D21).
        READ_ONLY = 1 << 10,                 // Open to inspect-only clients (D25); excludes MUTATES.
        SYNC_IN_BATCH = 1 << 11              // ASYNC, yet completes before it returns whenever the dispatcher asks
                                             // (a batch child, an undo or redo step, a batch rollback), so it may run
                                             // in editor.batch: needs ASYNC, excludes NOT_IN_BATCH (code sweep F736).
        DELETES = 1 << 12                    // Takes something away: too large to undo, it always asks (D30).
    };
    CONJURE_ENUM_FLAGS(command_flags);

    struct command_request {
        std::string name = "";                 // "entity.create"
        core::json::document args;             // Always an object.
        std::uint32_t clientId = 0;            // 0 = local UI.
        std::uint64_t coalesceKey = 0;         // Non-zero: merge with the previous entry of equal key.
        bool allowUnrecorded = false;          // May run without an undo record when that is too large (D30).
        std::shared_ptr<asset_edit> fileEdit;  // The files it changed (3.3), shared with the inverse; never a client's.
        std::vector<std::shared_ptr<undo_payload>> payloads;    // Hold the undo files the args name (D30).
    };

    struct command_inverse {
        std::string name = "";
        core::json::document args;
        std::shared_ptr<asset_edit> fileEdit;
        std::vector<std::shared_ptr<undo_payload>> payloads;
    };

    struct command_outcome {
        core::json::document result;
        std::optional<command_inverse> inverse;     // Mandatory when COMMAND_MUTATES.
        std::optional<command_request> replay;      // Normalised forward request; default = original.
        std::string label = "";                     // Undo label, e.g. "Rename 'Wall_3'".
        bool skipRecording = false;                 // This run changed nothing undoable.
        bool unrecorded = false;                    // Too large to undo and allowed: the history starts new (D30).
        std::string unrecordedReason = "";
        std::optional<scene_note> before;           // Selection and unsaved mark, for a change that is put back.
    };

    struct command_invocation {
        editor_context &context;
        const core::json::value &args;
        std::uint32_t clientId = 0;
        async_reply reply;                          // Valid only for COMMAND_ASYNC handlers.
        bool takingBack = false;                    // A step of undo, redo or a rollback.
        bool allowUnrecorded = false;               // The request's; false in a batch and while takingBack.
    };

    using command_handler = std::function<core::result<command_outcome>(command_invocation &invocation)>;

    struct command_descriptor {
        std::string name = "";
        std::string summary = "";
        std::string argsSchema = "{}";              // JSON Schema subset, parsed at registration.
        std::string resultSchema = "{}";
        command_flags flags = command_flags::NONE;
        std::string owner = "editor";               // Module name; used by module.unload (R15).
        command_handler handler;
    };
}
```

Schema subset (hand-written validator, no third-party): `type` (object, array, string, number,
integer, boolean, null, or array of types), `properties`, `required`, `additionalProperties`
(default `false` for top-level args), `items`, `enum`, `minimum`, `maximum`, `minItems`,
`maxItems`, `oneOf` (shallow). Anything else in a schema fails registration in Debug.

### 2.2 Undo stack

```cpp
struct undo_entry {
    std::string label = "";
    std::vector<command_inverse> undo;        // Applied in reverse order.
    std::vector<command_request> redo;        // Replays, applied forwards.
    std::uint64_t coalesceKey = 0;
    std::uint32_t clientId = 0;
    std::size_t byteSize = 0;                 // About what undo and redo take in memory (undo_stack::measure).
    std::uint64_t diskBytes = 0;              // The files it keeps in the undo folder, each once (D30).
    undo_source source = undo_source::EDITOR; // Who made it: the editor, an agent or another client.
    bool independent = false;                 // A drop: its inverses do not depend on each other (3.3).
};
```

`undo_stack` keeps `std::deque<undo_entry> mEntries`, cursor `mCursor`, `mMaxDepth = 1024`,
`mByteBudget = 256 MiB` (memory), `mSizeLimit = 4 GiB` (memory and files together, D30), `mFrozen`, and one open
`transaction` per client (a vector of pairs of client and `undo_entry`). The oldest entries are evicted first, as many
as a new one needs. An entry is measured by adding up its strings and values; nothing is serialised for it, so a drag
frame costs no allocation of its arguments' size (amended 2026-12-25, code sweep F497). Undo and redo pop the entry and
put its files back or away, which changes what it keeps on disk, so `settle_step` counts it anew: over the limit the
redo entries furthest away go first, then the oldest undo entries. A redone entry above the limit stays, since it can
hold the only copy of a file, and goes with the next eviction. Coalescing: when the top entry has the same non-zero
`coalesceKey` and the same single command name, the new `redo` replaces the old one and the old
`undo` is kept (first state wins). Two entries that changed files merge only when the same command changed the same
file and nobody changed it in between (amended 2026-12-24, #379). The UI computes `coalesceKey = hash(guid, path,
drag)`, where `kit::drag_of_frame()` numbers the drag of a field that writes in this frame; an edit that is no drag
(a typed value, a choice, a box) sends 0 and is a step of its own (amended 2026-12-26, #423). A widget outside the kit,
such as a module's drawer, numbers its own drag with `kit::report_drag`. Escape in a colour's picker puts the opening
colour back under the number of the picker's last drag, so after one drag the two are one step; after several edits it
ends the last drag's step, or is one step of its own when the last edit was no drag. The protocol exposes it as an
optional `coalesceKey` request field.

### 2.3 Protocol messages

```cpp
struct protocol_request {
    core::json::document id;              // Integer, string or null. Echoed verbatim.
    std::string command = "";
    core::json::document args;            // Object; `{}` when absent.
    std::uint64_t coalesceKey = 0;
    std::uint32_t clientId = 0;
    bool allowUnrecorded = false;         // "allowUnrecorded": true runs a change too large to undo (D30).
};

struct protocol_response {
    core::json::document id;
    bool ok = false;
    core::json::document result;          // When ok.
    protocol_error_code errorCode = protocol_error_code::NONE;
    std::string errorMessage = "";
    core::json::document errorDetails;    // Optional object (diagnostics, candidates, didYouMean).
    bool asked = false;                   // The window asks its person about it; never on the wire (D30).
};

struct protocol_event {
    std::uint64_t seq = 0;
    std::uint64_t frame = 0;
    std::string name = "";                // "log", "selection.changed", ...
    core::json::document data;
};
```

Wire form:

```
-> {"id":12,"cmd":"entity.create","args":{"name":"Player","components":{"transform":{"position":[1,0,1]}}}}
<- {"id":12,"ok":true,"result":{"guid":"a9e2c0d4-...","revision":42}}
<- {"id":13,"ok":false,"error":{"code":"ENTITY_NOT_FOUND","message":"No entity 'Maze/Wall_99'","details":{}}}
<- {"event":"selection.changed","seq":913,"frame":8812,"data":{"guids":["a9e2c0d4-..."],"primary":"a9e2c0d4-..."}}
```

`protocol_error_code : std::uint16_t` = `NONE, PARSE_ERROR, INVALID_REQUEST, MESSAGE_TOO_LARGE, UNKNOWN_COMMAND,
INVALID_ARGS, ENTITY_NOT_FOUND, COMPONENT_NOT_FOUND, TYPE_NOT_FOUND, PATH_NOT_FOUND, ASSET_NOT_FOUND,
PROJECT_NOT_OPEN, SCENE_NOT_OPEN, WRONG_PLAY_STATE, NOT_AVAILABLE, IO_ERROR, COMPILE_FAILED, BUSY,
TIMEOUT, CANCELLED, UNAUTHORISED, PROJECT_NOT_TRUSTED, STALE_STATE, READ_ONLY_MOUNT, UI_CONTRACT_NAME_TAKEN,
UNDO_TOO_LARGE, SAFE_MODE, INTERNAL`. `UNKNOWN_COMMAND` details carry `didYouMean` (closest
names by edit distance). Codes travel as strings; the enum is internal. `PATH_NOT_FOUND` is a reflection path
that does not resolve or a file or folder that does not exist, `IO_ERROR` a file or folder that exists and cannot
be read (or a failed write), `ASSET_NOT_FOUND` an asset reference that names no asset (D20). Amended 2026-12-16:
`STALE_STATE` is an asynchronous command that found the scene, the play state or its target changed while it
waited; `READ_ONLY_MOUNT` a command that would write into the engine's content (`engine://`) or, since 2026-12-24, a
module's (`modules://`), which changed nothing; `UI_CONTRACT_NAME_TAKEN` a UI contract name that another document, the
generated code, the UI library, the `Conjure` or `System` namespace or a type of the Conjure SDK takes
(`19_ui_system.md` 8.1, 20.1, D167).
Amended 2026-12-22: `NOT_AVAILABLE` also answers a valid request that the editor's services cannot carry out until the
project is reopened, such as `project.export` after a change of `assets_root` or `modules`.
Amended 2026-12-25 (D30): `UNDO_TOO_LARGE` is a change whose undo record the history cannot hold; nothing was changed.
Its details are `label`, `reason`, `neededBytes`, `limitBytes`, `limit` (`size`, the whole history's limit; `memory`,
the most one step may take in memory; `copy`, the undo folder did not take a file that is too large for memory) and
`allowable`, false in a batch, where `allowUnrecorded` does not count.
Amended 2026-12-28 (D27, #486): `SAFE_MODE` is a command that would run the project's code while the project is open in
Safe Mode; nothing was run. `project.trust` followed by `project.open` ends Safe Mode.

### 2.4 Client and server state

`client_state { std::uint32_t id; transport_kind kind; std::uint64_t subscriptions (event bitmask);
core::log_level minLogLevel = INFO; access_level access (D23, D25: NONE, INSPECT or FULL_CONTROL); bool spoke (D24); std::uint8_t pendingAsync; std::string
outbound (bytes not yet written); }` stored in a `core::slot_map`. Client 0 is the local UI (never
disconnects, no transport). Default subscriptions for a new client: every event except `log` and
`command.executed`. Outbound backlog above 8 MiB drops `log` events (counted, reported once via
`events.dropped` when the backlog drains); above 64 MiB the client is disconnected.

### 2.5 UI caches

```cpp
struct hierarchy_row {               // 16 bytes, flat pre-order, one per visible row.
    ecs::entity entity;              // index + generation.
    core::string_id nameId;
    std::uint16_t depth = 0;
    std::uint8_t flags = 0;          // HAS_CHILDREN | EXPANDED | SELECTED | PREFAB_INSTANCE | DISABLED
    std::uint8_t padding = 0;
};
```

`hierarchy_cache` owns `std::vector<hierarchy_row>`, an `expanded` bitset keyed by entity index and
the filter string; it rebuilds in one pre-order walk when `scene::structure_version()`, the
expansion set or the filter changes. Filtering first computes a name-match bitset (`parallel_for`
above 4096 entities), then keeps rows with a matching descendant. `selection_set` is a sorted
`std::vector<core::uuid>` plus a dense `bit_vector` by entity index for O(1) `contains` while drawing.

### 2.6 Console buffer

`console_buffer` is a fixed ring (65,536 entries, 16 MiB text) fed by a `core::log::sink` registered
at startup. Entries: `{seq, frame, level, category string_id, text offset/length, subject}`. The subject is the
scene id of the object the message is about (`core::log_subject`, #554), which the log macros take from a
`core::log_label` among the message's arguments; `scene::label_of` makes one. Both the console
panel and the `log` event / `console.read` command read from it on the main thread. The sink is
called from any thread, so the ring is guarded by a `std::mutex` (writes are a memcpy; the lock is
never held across allocation).

## 3. Algorithms and flow

### 3.1 Startup (`editor/main.cpp` -> `editor_application`)

```
parse_editor_options(argv)                      bad flag -> print usage, exit 3
editor_application::initialise(options):
    remember the requested --rhi for headless --offscreen (default AUTO)
    if headless and offscreen: clear parsed.rhi
    desc = engine::application_desc::from_options(parsed, base, warnings)
    set desc.config.editor = true
    if headless: null platform and audio, rendering off (warn for an unused d3d12 or vulkan)
        if offscreen: enable rendering with the remembered backend
            real backend without --software-adapter -> WARN and use NULL_DEVICE
    if options.execFile and no exportDir:                        (D22: before anything heavy starts)
        mExecRequests = headless_runner::load_command_file(options.execFile)   missing / malformed -> exit 3
    mTrust.set_store_file(options.trustStoreFile); --trust-project: mTrust.trust(project, session)      (D27)
    --safe-mode: desc.config.runsProjectCode = false, and the next check does not apply                  (D27)
    if options.project and not mTrust.is_trusted(project):       (the last check that needs no engine)
        headless, --exec or --export: fail PROJECT_NOT_TRUSTED                                 -> exit 2
        a window: desc = the merge without the project; the context's trust_prompt asks about it
    mEngine = make_unique<engine::application>(desc); mEngine->add_subsystem(bindings subsystem)
    mEngine->initialise()                                        failure -> exit 2
    mContext = editor_context (owns the services of section 5; binds non-owning refs from mEngine->context())
    register_builtin_commands(registry); modules->add_late_consumer(editor_module_consumer)   (R14; the engine
                                                                 has loaded its modules by now, so the consumer
                                                                 joins them as they are: none is unloaded or
                                                                 loaded again; amended 2026-12-23, code sweep F073)
    one ERROR per module that failed to load                    (its own was logged before the console sink existed;
                                                                 the first engine only)
    if options.project: dispatch project.open                   failure -> exit 2 (windowed: start screen, 3.14)
    (a window that a person runs: config.assets.deferStartupImports, so the start above imports the startup scene and
     what it uses, and 3.2 the rest; amended 2026-12-24, code sweep F732)
    if !headless: mEngine->push_layer(ui::create_editor_layer(*mContext))   (ui lib, injected by main)
    protocol_server::start(options)  (tcp unless --ai-port 0; stdio when --ai-stdio)
editor_application::run():
    if options.exportDir  -> dispatch project.export (overwrite only with --overwrite), pump until done, exit 0/1
    if options.execFile   -> headless_runner::run(mExecRequests), exit with its code
    else                  -> mEngine->run()  (editor_layer or headless_tick drives 3.2 each frame)
```

### 3.2 Frame integration (main thread, every frame)

```
editor_layer::on_update(frameTime)      (headless: editor_application::headless_tick, same body)
    1. protocol_server.poll()                 accept, read non-blocking sockets, drain stdin queue,
                                              split lines -> protocol_requests (PARSE_ERROR replies inline)
    2. dispatcher.resolve_completed()         async jobs that finished since last frame -> responses
    3. for request in inbound (max 256/frame): response = dispatcher.dispatch(request); queue it
                                              held instead: nearly all while the start's imports run, and an
                                              editor.quit, project.open or project.close while an export does
    3a. imports.tick(); scene_assets.look_again()   the files whose import the start put off (below)
    4. play_controller.tick(frameTime)        decides simulation mask / single steps for the engine
    5. screenshot_service.tick()              completes readbacks that became ready
    6. hierarchy_cache.refresh_if_dirty()     (ui only)
    7. events.flush(); protocol_server.flush()  write outbound bytes, non-blocking
editor_layer::on_imgui()
    workspace.draw_dockspace(); every open panel draws; panels submit command_requests via dispatcher
```

The 256/frame cap prevents a flooding client from stalling rendering; `editor.batch` counts as one. Once a request
leaves a `project.open` or `project.close` pending, the requests polled after it are held, in order, and dispatched
first in the next frame, after the restart, within the same cap; the held requests of a client that left are dropped.
`editor.exec_file` stops dispatching its file while one is pending, so nothing after it runs on the project about to
close (amended 2026-12-15).

**Imports the start puts off (amended 2026-12-24, code sweep F732).** A project with many new or changed files kept the
window closed until all of them were imported. The window opens now once the startup scene and what it uses are imported
(05 3.6), and `background_imports` (`editor_context::imports()`) imports the rest on the main thread, a batch of one
source per job thread at a time, for 8 ms a frame and one batch at least, the smallest files first. Only a window that a
person runs does so, also for a project it opens later: `--headless`, `--exec` and `--export` start with everything
imported, since a script's first command must find every asset. A file of 16 MB or more is named in the status bar two
frames before its import, because the window does not answer during it. When the database refuses a whole batch, the
list ends with an ERROR and the next start goes on with it.

- **An edit does not wait.** An asset it brings into the scene moves to the head of the list, and `scene_assets` loads
  it after its import.
- **Requests of clients wait** in `mHeldRequests` until the list is done, each client's in their order: a file that was
  never imported has no type, and an answer without it would look complete. `session.hello`, `session.ping`,
  `session.subscribe`, `project.trust`, `project.trust_state`, `editor.quit`, `project.open` and `project.close` run
  at once unless the client has an earlier request waiting, and `project.cancel_export` always does. When a client leaves, its waiting
  requests are dropped, but for a `project.export`, what it sent before that, and an `editor.quit`, `project.open`
  or `project.close` behind it.
- **A request that waited is meant for the scene and the play session it was sent to** (`protocol_request::heldSince`, a
  `scene_moment`). When another scene was opened or play changed meanwhile, a scene edit, `scene.save`, `scene.save_as`,
  `scene.close`, `play.start`, `history.undo`, `history.redo` and `history.clear`, and an `editor.batch` that holds a
  scene edit or a save, answer `STALE_STATE`, unless a request of the same client made that change. When another project
  is opened, what waited for the old one's imports answers `CANCELLED`.
- **What a person asks for waits only for what it needs** (`wait_for`): Play for every file, since a script may load any
  asset (`play_controller::start()` is `BUSY` until then), opening a scene and placing a prefab for the files they use.
  Those go first, for up to 100 ms a frame. Five files or fewer, none of 16 MB, are imported in the next frame without a
  word. Otherwise a dialog counts them, with Cancel, which drops the action and leaves the imports running; so does the
  next thing the person asks for that goes through the workspace's `guard_action`. F5 does nothing while a dialog is
  open.
- **An action that has to wait comes after the requests that were sent before it could run** and act on the scene or on
  play, for Play after all of them, or a client's edit would land in the game or in the other scene. While there are
  such requests it waits for the whole list, and 30 frames of waiting for them alone (half a second at 60 frames a
  second) show the dialog too. A scene or a prefab whose files are all imported does not wait: it happens at once, and
  scene edits still held when another scene opened answer `STALE_STATE`. If the scene got unsaved changes meanwhile,
  opening another one asks its question again. A prefab is not placed when another scene was opened or play changed, and
  a message says so, as it does when a scene does not open.
- **An export** checks its folder at once and builds the C++ add-ons. Then it waits for the list as a step of its own,
  `import`, as the pack takes every asset (amended 2026-12-29, before the add-ons until then).

**The build of the scripts (amended 2026-12-26).** `editor_application` clears the game assembly in its
engine description. The standalone runtime honours the project file's `scripting.assembly`. The editor uses
`.conjure/scripts/bin/<configuration>/Game.dll` and the accompanying `build.json` (03_scripting.md 3.10).
A source edit can leave older classes running until the next successful load.

- **Opening and reloading.** After the asset scan and before the startup scene, the tick layer attaches
  `script_build`. With a usable host and eligible scripts it loads a current Debug build. Otherwise the scene
  can open without that assembly. `script.reload` checks the current configuration's output again. The
  runtime's load check also lets a native module reload reuse the bytes already loaded.
- **Automatic builds.** By default a window without `--exec` or `--export` builds on opening if necessary.
  Headless sessions do not. `editor_options::compileScripts` overrides the default. While editing, a changed
  asset database revision prompts another look at the script list, normally at most twice a second. Scripts
  with damaged or copied metadata may need a direct hash check. After a second without further changes the
  editor rechecks the inputs, builds if needed, and loads a current result. A failed input set is tried once.
  Changes during Play can be picked up immediately after Stop. Automatic work waits for project switches,
  exports, and the trust, undo-limit, and script move questions.
- **Inputs changed during a build.** A touched input can prevent a fresh build note. On a retry, a file
  repeatedly rewritten by the build can be accepted if a script or project file kept the same text, or
  if it was a reference. After three consecutive unusable builds of a changing input the editor stops
  retrying and names the problem. A new input change allows another attempt.
- **Leaving never waits for dotnet.** Closing the editor or opening another project kills the build or the question for
  the SDK (`managed_build_runner::cancel`), answers `CANCELLED` and leaves the last note, so the next opening compiles.
- **Two editors on one project** take turns (`build.lock`): the one that finds it held looks again every second and loads
  the other's build when that is of the files as they are.
- **Play.** A window's `request_play` waits for a running build, rechecks inputs, compiles stale sources,
  and loads the result before starting. After half a second a window says that the scripts compile, and its Cancel drops
  the Play request and lets compilation finish. A compile error can open **Script Errors**. The protocol's `play.start`
  returns `BUSY` during compilation or `STALE_STATE` for stale or unloaded output. With no eligible sources, the editor
  drops its previous assembly. If compilation found no usable SDK and no classes are loaded, Play can proceed with a
  warning. The default headless null host bypasses this gate.
- **Concurrent requests.** One `script.compile` can wait behind an automatic build. A second waiter gets `BUSY`.
- **Class information.** `script_build::class_info` looks in the live registry first, then in the metadata
  read from `.conjure/scripts/classes.json`. This cache describes the last recorded classes and fields and,
  where known, their source paths and hashes. Reading it runs no game code.

**Older projects.** `editor_context::look_for_old_scripts` offers **Move Scripts** or, for a misplaced project file
alone, **Move Game.csproj**, each with the list of files. **Not Now** leaves the files for the next opening. An
unattended session warns and leaves the move to `project.move_scripts`. Accepting a move with scripts in the window
starts a compile when scripting is built.

The move preserves relative source paths from the old `scripts/` under `assets://scripts`. It carries the
generated UI manifest across as `ui.contracts.json` and moves `Game.csproj` and recognised build settings
to the project root. It can also recover the project file from `assets://scripts`. It updates template items,
keeps custom settings, and redirects `scripting.assembly` paths starting with `scripts/bin/` to
`.conjure/scripts/bin/`. Conflicting files or custom `Compile` items can refuse the plan before a write.
Identical destination bytes allow an interrupted move to resume. A later write failure triggers rollback.
Undo skips and names files edited since the move. Redo checks that the move still matches and restores
script metadata. Either direction returns `BUSY` during compilation and keeps the step available.

#### Missing Script and repair (amended 2026-12-26, #424)

`engine::script_section_status` (`conjure/engine/script_source.h`) turns what is known about a class into one state.
The Inspector and the Console ask it through `script_build::section`, which keeps the answer, the note and the tooltip
for each class until the sources, the build or the loaded classes change. The export calls it with its own facts
(06_engine_loop.md 3.6). See 04b_editor_widget_kit.md for the order of the states and the text of each note.

**When a class is missing.** The full class name counts, wherever in the assets its file lies, so a move or rename of
the file keeps the link. An entry that stores only a hash is compared with the names in the sources and in
`classes.json`. When neither has it, the tag says **unknown class**. The entry keeps its values.

A class is missing only when no script declares it and the editor can be sure of that:

- The list of scripts was read again after the last change to the assets. Until then nothing is called missing.
- Every script could be read to its end. A current build that is loaded without the class is proof as well, even if a
  file could not be read. A file also counts as unfinished when the branches of an `#if` leave different namespaces or
  enclosing types, since the classes after it then have different full names.
- No build runs. A build that failed for these files hides the loss, except when all scripts were read and none was
  added or changed since the last loaded build. Then the class was deleted, and the build may have failed because
  another script still uses it. In every other failed build the section shows the build error.

These classes are never called missing:

- One that is loaded but not in `classes.json`, or that `classes.json` lists without a file. Only the compiler found it.
- Until the current build is loaded, one whose last known file is still in the assets.
- Until the current build is loaded, any class if a script was added or changed since the last build. The new text
  could hold the class in a form only the compiler reads. Deleting a file needs no build to show the loss.

While editing, the Console warns once for each missing class of the open scene. The line names the first object and
counts the others. It comes again only after the class was declared or loaded in between.

**Locate** opens the system's file picker for `.cs` files in the folder of the last known file, or in the assets folder
when that folder is gone. Without a picker, **Locate Script** shows the project's script classes by namespace.

1. A file in the project's old `scripts/` folder brings up the move question above, and Locate ends there.
   When there is nothing to move, for example because the file is in that folder's `bin`, step 3 follows instead.
2. The editor reads the script classes of the chosen file. One is taken as it is. With several, **Locate Script**
   selects the old name if it is among them. A file without a script is refused with a message.
3. For a file outside the assets, **Copy Script** names the destination: the folder of the last known file, or
   `assets://scripts`. **Copy** imports it with `asset.import` and the original stays. If the destination exists, a
   message says so before any question. Nothing is copied either when another script declares a class of the file,
   unless both declarations are partial.
4. Every entry of the missing class in the open scene gets the chosen class and keeps its values. With the same class
   name the entries stay as they are. The files are read again first: if the missing class is back, nothing changes.
5. The scripts are compiled.

Only the class name and its hash are written, never the fields. So Undo and Redo leave the references of the fields
alone when an object was destroyed and restored in between. The copy and the changed entries are one undo step, named
`Locate` and the chosen class. When that step would not fit the undo limit, the editor takes everything back and says
so. When entries changed, the Console names both classes and the number of objects.

**Remove** takes the selected entry alone, also among entries of the same class, and the component with the last entry.
It is one undo step and asks nothing. Both buttons are disabled during Play. On a prefab instance they change the scene,
and Apply takes the change to the prefab. Other scenes and prefab files stay as they are.

#### Autosave and recovery (added 2026-12-28, #459)

`core/scene_autosave` keeps a copy of a scene with unsaved changes, never in place of its file. The first copy is made a
minute after the scene became unsaved and then at most one a minute, and one right before Play. A copy waits for an open
transaction and a drag to end. The scene is written to text on the main thread and to disk by a low-priority job,
atomically, as `<project>/.conjure/autosave/<uuid>.snapshot`. A lock file beside it says that an editor still uses it.
Saving, discarding, or closing the scene removes the copy.

A copy no running editor holds is what a crash left behind. The window opens it once nothing else asks, imports, or
compiles, and no scene has unsaved changes: the scene is back as unsaved changes, with an empty undo history, and the
person can keep it, save it under a new name, discard it, or choose Later. Later leaves the copy for the next launch.
Discard opens the saved file again, or a new scene when there is none. The file on
disk stays as it was until Save. When that file changed or went after the copy was made, the scene has no path, and Save
asks for a name. A copy that cannot be opened may be discarded or left for the next start. Only copies made on this
computer for this project file are offered, and only in a window that a person runs. A copy is text: a checksum, one
line of JSON that names the scene, the project file, the computer, and the time, and then the scene itself.

### 3.3 Dispatch

```
dispatch(request) -> optional<protocol_response>:
    spec = registry.find(request.command)                 none -> UNKNOWN_COMMAND (+didYouMean)
    schema_validator.check(spec.argsSchema, args)          fail -> INVALID_ARGS "args.name: expected string"
    preconditions(spec.flags, context)                    PROJECT_NOT_OPEN / SCENE_NOT_OPEN / WRONG_PLAY_STATE
    if ASYNC: client.pendingAsync >= 8 -> BUSY; park {clientId, id, deadline}; handler(invocation) ; return nullopt
    outcome = handler(invocation)                          error -> response(code, message, details)
    if recorded and the record does not fit an empty history (D30):
        not allowed -> take the change back through its inverse -> UNDO_TOO_LARGE
        allowed     -> no record; result["unrecorded"] = true; the history starts new, warning UNDO_HISTORY_RESET
    if MUTATES and not undo.frozen: undo.record(replay-or-request, inverse, transaction, coalesceKey)
    if MUTATES and undo.frozen:     ON_DISK -> play.keep_file_edit(cmd, replay-or-request, inverse)   (D21)
                                    otherwise play.note_unrecorded_edit()   (the restore discards the edit)
    if MUTATES and not NO_UNDO and not ON_DISK: scene_dirty = true   (D12, frozen or not; code sweep F473)
    if MUTATES: ++revision; result["revision"] = revision; emit scene.changed {revision, label}
    emit command.executed {clientId, cmd, ok}
    return response(ok, result)
```

`history.undo` / `history.redo` are commands without `COMMAND_MUTATES` that pop an entry and dispatch
its inverses (or replays) with undo recording suppressed; they bump `revision` themselves.

**A step that fails is taken back and kept (amended 2026-12-25, code sweep F756).** When a command of a step fails
after others ran, the dispatcher runs the other direction of those, newest first (`dispatch_inverses` and
`dispatch_replays` get both directions). When all of that worked, the step is where it was and can be tried again: the
unsaved mark goes back to what it was, and a `scene.changed` labelled "Undo taken back" (or "Redo taken back") tells the
panels that entities may be new ones. When a part cannot be taken back, or the failed command itself left something
behind, the step is discarded and answers `INTERNAL`, and the scene is marked changed with a `scene.changed` whose label
ends "(failed)" (6). Before, every step that failed after its first command was lost.

**How history decides whether a step can be retried.** A file command can report `details.unchanged`
when it fails without leaving a change. Examples include `asset.restore` after it restores the old
settings and `project.set_settings` when the file cannot be replaced. A failure to read a file for
comparison can also leave the step in place. For a model and its generated prefab, history checks
both files and their records.

For an `editor.batch` inside a step, history checks `details.batchUnchanged` separately from the
failed child's answer. Creating the first UI document can change the document, the registry, and
the `.cnjr` file in one step. If another program blocks a write during Undo or Redo, the editor
checks each destination and takes back changes already made. A complete rollback keeps the step
for another try. A partial write that remains or an inverse that fails costs the step and returns
`INTERNAL`. A file-only refusal that leaves everything unchanged leaves the revision alone.
A rollback that restores scene edits also restores the previous unsaved mark and announces
`scene.changed` with the label `Batch taken back`.

For a retryable failure the editor returns the command's error with `details.blockedLabel` and
`details.willSkip: true`. Release the file and try again. If the same step fails this way a second
time in the same direction without an intervening history change, the editor discards the whole
step, logs a warning, adds its label to `skipped`, and continues. A `BUSY` refusal that changes
nothing simply puts the step back without using the retry.

A skipped step counts towards `count` only with `countSkipped`. The History panel sets it so a jump
stops at the requested row. If the only step is skipped, the answer succeeds with `applied` zero.
An error after earlier steps were applied or skipped in the same call carries `applied`, `labels`,
and `skipped` in its details.

**Two kinds of step do not fail as a whole (D30).** The files of a drop do not depend on each other
(`undo_entry::independent`), so its undo goes on past one it cannot remove, names what stayed, and drops the redo steps:
a redo would meet what stayed. An undone import whose file could not be kept (no room for it, or somebody deleted it
first) has no redo either. Both answer `redoDropped`, the number of redo steps that went, and say why in `message`.

**A deletion whose undo is blocked stays a step to undo.** When something else lies where the file would come back, the
undo leaves both alone. The deletion is still in effect and its step holds the only copy, so when the redo steps are
dropped it moves below the cursor instead of going with them. The same holds for every undo that left files alone while
it still has one to bring back (`asset_edit::blockedRestore`).

**Files changed outside (amended 2026-12-24, #379).** The inverse and the replay of a command that writes asset, script
or UI document files share the identity of those files: path, size and content hashes, and for an asset its uuid,
importer and settings, never its sub-asset ids, which a cook may change. Undo, redo and a batch rollback compare it with
the disk first and leave a file somebody else changed or moved alone, with a Console warning and for both directions
from then on; the step counts as applied and older steps stay usable. Files of one command are compared together. An
undone delete whose path is taken restores nothing and can be tried again after a redo. Moves are taken from the
database's records only: searching the folders made unrelated files block a restore. A file that cannot be read fails
the step as a blocked metadata restore does, kept for one retry while nothing of the step was applied, and is skipped
alone later in the step. Since 2026-12-25 a file the editor wrote or moved itself is known by its size, write time and
file id and read only when one of them differs, so a step over a 4 GiB file does not read it. A moved file was never
hashed: one that differs counts as changed. Not compared: the metadata restore above, which writes over outside settings
and warns, and the generated files of `ui.generate`. The dispatcher therefore takes "unchanged" from any command before
the first applied one, not only from the first command of the step.

**Assets an edit brings in (amended 2026-12-24, #390).** Binding never loads (05 2.3), so a sound or a texture just
assigned stayed unloaded until the scene was opened again. `scene_assets`, owned by the context, now requests the load
of what `scene::on_assets_bound()` (13 3.10) names and holds a handle, without waiting. It lets go of what the scene
names no longer on a save, before play and in `asset.unload_unused`, and of everything when another scene is opened and
when the engine stops. During play only the editor's own edits count (`editing_work`), never a script's, also not one a
command runs (`script_runtime::runs_game_code()`), so a game fails in the editor as it does once exported. A full module
reload and an unload with `remove_instances` take the held assets of the types that leave, and they are asked for again
afterwards; `refuse_if_in_use` and `managed_only` take none. Script fields are not covered (#393).

### 3.4 Transactions and batches

- Amended 2026-12-30 (#398). `editor.begin_transaction {label}` opens a staging `undo_entry` for that client.
  Before recording another writer's step, the editor commits the preceding part. The client
  keeps its label and its next recorded edit starts a fresh part. A read or a batch that rolls back adds no
  step. A deferred edit takes its place when it completes. Each part can be undone separately, in reverse
  order. `editor.end_transaction` and disconnect commit the remaining part if it contains edits.
- A client group never makes the person wait. Local Undo, Redo, Clear, and scene changes first interrupt
  client groups. During a local drag, competing writes return `BUSY` to the client. Reads can continue.
- A remote `history.undo`, `history.redo`, `history.clear`, `scene.new`, `scene.open`, or `scene.close` returns
  `INVALID_REQUEST` while any transaction is active, including the sender's own (F509). Committing later could
  discard redo steps or put an edit in a different scene. An interrupted label alone does not block these
  commands. A group is active again when its client records another edit.
- `editor.batch {commands:[{cmd,args}], label?, atomic?=true}`: dispatches children in order with
  recording redirected into one entry. On a child failure with `atomic`, the recorded inverses are
  dispatched in reverse, the entry is discarded, and the batch fails with the child's error and
  `details.failedIndex`. Children flagged `COMMAND_NOT_IN_BATCH` are rejected up front (`INVALID_ARGS`).
  Nested `editor.batch` is rejected. While playing nothing reaches the frozen stack: the batch's `ON_DISK`
  children are kept for `play.stop` one by one (D21), its scene edits are dropped, and a rolled-back batch keeps
  nothing.
- A group whose commands fit one by one but not together (a batch, a transaction, the file edits of a play session, a
  drop) becomes one step per command, labelled `<label> (2 of 3)`, with a WARN and `warning {code: "UNDO_STEP_SPLIT"}`
  that says how many of its first commands no longer fit. When one of them does not fit even alone, because the limit
  was lowered meanwhile, the history starts new after it and `UNDO_HISTORY_RESET` follows. A child of a batch that is
  too large to undo fails the batch, also when the request says `allowUnrecorded`: send it on its own (D30).

### 3.5 Entity and property resolution

`entity_ref::resolve(json, scene) -> result<ecs::entity>`: a string that parses as a uuid is a guid
(`scene::guid_index` lookup); any other string is a hierarchy path `Root/Child/Grandchild` resolved
from scene roots by name (ambiguous -> `INVALID_ARGS` with `details.candidates` guids; missing ->
`ENTITY_NOT_FOUND`). Responses always return guids.

`reflection_path::parse("transform.position.x")` yields segments `{field, optional index}`; the first
segment is the component type name (as registered in the `ecs::component_registry`, which bridges `core::reflect`).
`resolve(registry)` walks `type_info` fields and returns `field_ref { const type_info *type; const field_info
*field; }` or `PATH_NOT_FOUND` naming the first unresolvable segment. Values move through JSON only:
`ecs::component_to_json(world, entity, id)` -> patch at path with `write_at` -> `ecs::component_from_json` (R40).
Enum fields accept the ALL_CAPS name or the integer. A script component has a custom serialiser and no
reflected field table. Supply initial values in `script.attach`'s `fields` object (4.4). Address the first
entry's stored `speed` with `script.scripts[0].fields.speed`.

The scene keeps state of its own beside some components (its hierarchy, guid index, root list and inactive tags), so
`component.set`, `component.add` and `component.remove` never write those raw. They refuse what would leave that state
stale, with `INVALID_ARGS` naming the command to use: `parent` and `children` (`entity.set_parent`), a
`component.set` of `prefab_instance` or `prefab_link` (`prefab.apply`, `prefab.revert` or `prefab.unpack`) and the
removal of `guid`. `guid`, `name`, `layer` and `disabled` go through `scene::set_guid` (`ensure_guid` for an add
without a value), `set_name`, `set_layer` and `set_enabled`. A prefab marker may still be added and removed: undoing
`prefab.unpack` restores the markers with `component.add`, and the scene keeps no index of them (amended 2026-12-15).

**What a write must hold** (amended 2026-12-23, code sweep F591 and F159). A `local_transform` rotation that
`component.set` (the whole component, its `rotation` or one coordinate), `component.add`, `component.set_many`,
`entity.create`, `entity.create_many` (components and overrides) or `entity.set_transform` would write goes through
`scene::storable_rotation`, the rule script writes use (`15_bindings.md` 3.2): a rotation whose squared length is within
`ROTATION_UNIT_TOLERANCE` of 1 keeps its exact bits, another finite one is normalised, and one with a non-finite
coordinate or a length of 1e-6 or less is refused with `INVALID_ARGS` (`rotation (x, y, z, w) is unusable`) before
anything is written or recorded, so a refusal leaves the revision and the unsaved flag as they were. A zero scale stays
legal. A whole-component edit that carries the stored rotation back unchanged, as the Inspector's does, keeps it, also
one no new edit could write; a rotation written through its own path (`<type>.rotation` or a coordinate, also in a batch
that writes the whole component as well) is checked even when it equals the stored one. Normalising can change all four
coordinates for a one-coordinate edit, so the reply to an edit of the rotation, or of the whole `local_transform`, adds
`value` (what the path holds now) and `rotation` (the stored quaternion), and `component.set_many` adds
`rotations: [{entity, rotation}]`, once per entity its items of either kind write. A batch assembles each rotation from
all of its items before it checks it, so a coordinate on the way may be zero. The inverse holds the whole previous
rotation and the redo the accepted one; an edit of the rotation alone names only `<type>.rotation` in its inverse, so
the play edit log (3.13) does not count a position or scale change. Only the dispatcher's replay (undo, redo), a batch's
rollback and the seed from the settings in effect (`access::write_source::SNAPSHOT`) write a value without these checks:
the argument schema refuses the replay members from a client.

An integer written into an enum field must fit the enum's sign and width and name a declared value; in a flags enum
(`enum_info::isFlags`) each bit must occur in a declared value, so a composite name such as `XY` declares both of its
bits. Anything else is `INVALID_ARGS` `<path>: <number> is not a valid <enum>. Expected one of <names>` (`a combination
of` for flags). The check walks nested structs, enum arrays and arrays of structs. Inside a wider value (a whole
component, a struct or an array) a number equal to the one stored passes, so an edit keeps a legacy number in a field it
leaves alone, a sparse `component.set_many` patch included, and so does the seed of a `render_settings` or
`post_process` the editor adds. A write to the enum field's own path is checked even when it equals the stored one, and
a later item of a batch cannot bring back a legacy number an earlier item replaced. Files and archives still read any
number that fits, so a scene saved with projection 99 loads, and `entity.restore` (the undo of a destroy) reads its
archive through the prefab reader, which keeps old enum numbers and writes identity over an unusable rotation with a
WARN. An undo that writes back a field of a live component restores it exactly.

Queries, replies and history keep the component serializer's spelling of non-finite floats, `"inf"`, `"-inf"` and `null`
for NaN, so the repair of an infinite position can be undone; when the pose an undo restores holds one, history restores
it with `component.set` of the transform, and the play edit log still notes only the members it changed. New
`entity.set_transform` arguments must be finite numbers. Framing an entity whose bounds are not finite leaves the camera
where it is.

### 3.6 Bulk create

`entity.create_many {count, nameFormat?="Entity_{i}", parent?, components?, overrides?:[json patch]}`:
resolve the component template once, call `scene::create_entities(count, template)` (one archetype
insertion pass), assign names and guids in a batch, then apply per-entity override patches through
`reflection_path`. Inverse: one `entity.destroy_many {entities:[guids]}`. Budget: 10,000 entities with
4 components in < 20 ms (benchmark `bench_editor`).

Amended 2026-12-22 (#97). Every copy gets its name and its initial guid, generated or taken from `guids`, before any
override is applied. An override that writes `guid` goes through the scene's index like any guid write, so a copy can
end the command with a guid other than its initial one. The reply's `guids` and the inverse `entity.destroy_many` name
each copy by its final guid, read back after its override. The replay keeps the initial guids and applies the overrides
again in order: an earlier override can briefly give a copy a guid that a later override then gives to another copy, so
a redo that started from the final guids would refuse that write as a duplicate. A guid override that another entity or
copy holds at that point, the null guid or a string that is not a uuid is `INVALID_ARGS`: every copy is destroyed and no
undo entry is made.

### 3.7 Play / pause / step

```
(editing)    the engine runs in simulation_mode::PAUSED while EDITING: TRANSFORM/SYNC/EXTRACT still run, the
             fixed loop (physics) and UPDATE systems without RUNS_WHILE_PAUSED do not; script_runtime is in
             script_mode::EDIT (no managed instances)                                            (R13)
play.start   require EDITING outside Safe Mode and no pending project.open (BUSY on a pending restart)
             check the script build with allow_play() when available
             require no pending import (BUSY while imports run, the editor's own Play waits first, 3.2, F732)
             check requireScripts if requested
             fromHere only: refresh Edit queries, choose and validate the target, and prepare the pose and reply
             tick autosave if present, capture the scene, start the game UI, and refresh project lists and gravity
             keep the snapshot, scene load records, selection, and primary (F043, D12)
             freeze Undo
             fromHere only: recheck the target and apply the pose once
             engine.restore_configured_time_scale()   (before the scripts' OnCreate, so a scale OnCreate sets wins;
             each session starts at the project's scale; 19_ui_system.md 4.6)
             remember the gain and the pause of every mix group (#386)
             script_runtime.set_mode(PLAY); engine.set_simulation_mode(RUNNING)
             state = PLAYING, initialise session clocks, clear file edits and pins, remember the dirty flag
             emit play.state
play.pause   PLAYING -> PAUSED; engine.set_simulation_mode(PAUSED); audio_engine.set_paused(true)
play.resume  PAUSED -> PLAYING; engine.set_simulation_mode(RUNNING); the mixer's pause goes back to what the game had
play.step    {fixedSteps?=1} PAUSED only; async: engine.step_fixed(n) forces the next frame: it takes n fixed
             steps of unscaled time and runs the steps the time scale makes of them, floor(n * timeScale + carry),
             carrying the fraction of a step to the next play.step of the session (none run at TimeScale 0), then
             returns to PAUSED (R13 under the scaled rule, code sweep F146); the reply completes in tick() once
             that frame has run (engine.fixed_steps_pending() is false), however many steps it ran; the sound goes
             on until then
play.stop    engine.set_simulation_mode(PAUSED); engine.cancel_fixed_steps() (a forced step not run yet would
             override PAUSED; the carried fraction ends with the session); a pending play.step's reply fails CANCELLED
             captured = persist_list.capture(scene) (3.13, before restore)
             script_runtime.set_mode(EDIT)
             engine.restore_configured_time_scale()   (after OnDestroy, which may set it again: a game's
             Time.TimeScale ends with its session)
             scene_serializer::restore(scene, mSnapshot)
             (failure -> ERROR log, empty scene, state EDITING; never a crash; captured values are dropped)
             scene_manager.restore_records(mRecords), or an empty set after a failed restore        (F043)
             scene_dirty = mDirtyBeforePlay, or true after a failed restore                         (D12)
             selection.set(existing guids of mSelection); undo.set_frozen(false)
             undo.push(mFileEdits labelled "File changes during play") when not empty (D21; also after a
             failed restore: the files do not depend on the scene)
             audio_engine.stop_all(), set_paused(false) (after OnDestroy, which may start a sound; the mix groups
             follow in tick())                                                                      (#386)
             persist_list.apply(captured) as one recorded edit (3.13), pushed after the file edits' entry, so a
             single history.undo takes back the pins first; persist_list.clear(); emit play.state
tick()       every frame, after its fixed steps and before its TRANSFORM phase:
             audioStartsHeld = not PLAYING, but in the forced frame of a play.step; after a play.stop, once no voice
             is left, the mix groups get their gains and pauses back                                (#386)
```

**Play from Here.** View Options submits `play.start` with `fromHere: true`. A wait for scripts or imports
retains the scene moment, target, view mode, and camera for that request. If they no longer match, the
editor asks for a fresh request. Ordinary Play has no pending placement to inherit.

Use the only active entity with an enabled Character Controller, or the only such entity selected.
Refuse an ambiguous choice. With no active controller, consider selected active entities with an
enabled dynamic Rigid Body. Choose the sole body with an enabled solid collider, including joined
child parts. Refuse several candidates, a selection of dynamic bodies without a solid, or a joint
connecting the chosen body to another object or the world. With neither a controller nor a selected
active dynamic body, use the Play camera.

Check a fresh Edit physics snapshot with the player's collision mask, ignoring the player itself.
Parents must have positive, uniform scale. In 3D, cast through the centre of the view. Turn a character
about its own up axis and check the slope and padded capsule. A Rigid Body keeps its authored rotation.
Check the assembled shape for clearance and support, leaving a 2 mm gap above the floor along +Y.
In 2D, preserve Z and facing. Cast along −Y from the centre at that Z, except at zero gravity, when
a clear centre suffices. A failed check refuses Play. Placement changes no velocity and imposes no
constraint on later movement.

**Set Game Camera to This View.** A Hierarchy or Scene menu targets the clicked camera. View Options uses
the only selected camera or falls back to the Play camera. Solve the pose through the parent matrix,
keeping local scale. Check the rendered axes and position before applying the edit. Copy the projection
and the matching vertical field of view or orthographic height. In 2D a camera already looking along −Z
retains its world Z. The edit is one Undo step and leaves a disabled camera disabled. The camera fallback
for Play from Here uses the same pose calculation but makes no Undo entry or automatic pin.

**The game's sound follows the play state** (amended 2026-12-24, #386; the engine's side is `12_audio.md` 8). A pause
fades the sound out over the audio engine's 5 ms and holds it, and resume goes on from there. A pause of the mixer that
the game holds itself outlasts both. Stop ends every voice, those that scripts started without an entity too.

- Scene audio sources wait for the game. The controller keeps `engine_context::audioStartsHeld` set while
  editing and while paused, so a scene being edited makes no sound although SYNC runs, and its `playOnStart` sources
  start with the session. A `PLAY` request waits; it is not lost.
- The gain and the pause of each mix group, the master's among them, go back at Stop to what they were at `play.start`,
  as the scene does. This waits until the last voice has ended: given back at once, the volume of a game that had
  itself at 0 would let the end of its sounds be heard. A new `play.start` before that puts them back first.
- While editing, each Sound tab can play a preview voice from the imported clip. Closing the tab or
  reimporting ends that preview. Starting Play ends all previews before game scripts run. Pausing
  the game keeps listening disabled. After Stop, `play_controller::can_listen()` stays false until
  the mixer has restored the saved gains and pause states.

**Interpolation follows the play state** (amended 2026-12-23, #363). An entity with a DYNAMIC or KINEMATIC `rigid_body`,
or a `character_controller`, carries `interpolated_transform`, and with interpolation on the scene draws it and what
hangs on it from that component's two poses, which only a fixed step writes (`13_scene.md` 3.4). While editing no step
runs, so a body moved with the gizmo or the Inspector stayed drawn where it stood when its body component arrived, until
Play. The switch is therefore on only while playing, once a fixed step has run since play started or resumed, and when
the project's `time.interpolatePhysics` is on. The controller sets it when the play state changes (amended 2026-12-25,
#372): `play.start` and `play.resume` hand the transform system the engine's `fixedStepIndex`
(`enable_interpolation_after`), and it blends from the first frame past that count; a pause and a stop turn it off. Set in
`tick`, which runs after a frame's `Update`, it reached a script's `Transform.Interpolated` one callback late in the
first frame with a step. So it is off while editing; while play is paused, where an entity moved
in the paused game is drawn where it is and a `play.step` shows the step that ran (pausing moves the picture by less
than one fixed step); and in the frames before the first fixed step after play starts or resumes. At a start the
component still holds what the editor left in it, and after a pause the poses of the last step before it, so an entity
moved while play was paused would jump back to where that step left it and forward again with the next. With the switch
off the scene draws every entity from its `world_transform`.

What an edit made while not `EDITING` leaves behind depends on where its effect lives (D9, D21):

- A **scene edit** (`entity.*`, `component.*`, `prefab.instantiate`, `prefab.unpack`, `script.attach`,
  `scene.set_settings`) executes but is not recorded, and the restore at `play.stop` discards it. The first one per
  play session emits `warning {code:"UNRECORDED_PLAY_EDIT"}`; the message also names the `ON_DISK` commands
  (read from the registry), whose changes are kept.
- A **file edit** (a command flagged `ON_DISK`) executes and stays on disk: the restore does not touch files. The
  dispatcher gives its inverse and replay to `play_controller::keep_file_edit`, which collects them in the order
  they ran; the first one per play session emits `warning {code:"PLAY_FILE_EDIT", cmd}`. `play.stop` pushes the
  collection as one undo entry, `File changes during play`, and answers `fileChanges` (the count, 0 when nothing
  was kept and nothing was pushed); too large for one step, it becomes one step per command (3.4). `history.undo` then
  runs the inverses newest first, `history.redo` the replays in order. The stop paths that do not go through the command
  (`module.unload`, the restart of `project.open`, shutdown) push the entry the same way, since
  `play_controller::stop()` does it.
- `prefab.create`, `scene.save` and `scene.save_as` are refused with `WRONG_PLAY_STATE`: they would tie a file to
  scene state that the restore removes. In the UI, File > Save Scene, Save Scene As and Ctrl+S do nothing while
  playing.
- `history.undo` / `history.redo` stay refused (`WRONG_PLAY_STATE`) until `play.stop`.

A script may load, unload or replace scenes while playing, so the scene manager's load records go back with the
snapshot (13_scene.md 3.14). `play.start` copies them (`scene_manager::capture_records`: the loaded scenes in load
order, with copies of their asset batches, which keep those scenes' assets resident during play, also when a scene
unloads), and `play.stop` puts them back after the snapshot (`restore_records`): a scene loaded during play is
forgotten, one unloaded or replaced comes back under its own id, and every pending load and unload is dropped (a
dropped load fires no `on_load_failed`). After a failed restore no record comes back. The restore runs no asset
collect: what only the forgotten records held goes at the next collect, and an asset no record holds, such as a prefab
`prefab.create` loaded, stays (amended 2026-12-11, code sweep F043).

Budget for the scene module: 10k entities capture + restore < 50 ms combined.

The results of `play.start`, `play.stop`, `play.pause`, `play.resume`, `play.step` and `play.state`, and the
`play.state` event, are `{state, frame, simulationFrame, simulationTime, fixedStepIndex}`; the pin commands
(`play.persist`, `play.unpersist`, `play.persisted`) answer their own shapes (3.13, "Commands", and 4.4). `frame`
is the engine frame (`engine_time.frameIndex`); the other three are the clocks of the
play session, read from the simulation clock (code sweep of 2026-11-12, F730 and F655). `play.start` records the
engine's `fixedTime` and `fixedStepIndex`; `simulationTime` and `fixedStepIndex` are the differences from them,
and `simulationFrame` counts the frames simulated since (a `play.step` counts one). The three stop while paused
(only a `play.step` moves them) and while editing, and the ended session's values stay until the next
`play.start`, so `play.stop` answers with them. The engine's `time` is not used: it keeps running while paused.
`profiler.frame_stats` reports the engine's clocks since the engine started (`project.open` restarts them) under
the names `simulationTime` (`engine_time.time`) and `fixedStepIndex`, and its summary says so.

### 3.8 Picking

`picker::pick(ray, candidates, mode)`; candidates are `pick_candidate { core::uuid guid; math::aabb
worldBounds; ecs::entity entity; }` gathered by `gather_pick_candidates(scene)` (mesh_renderer,
sprite_renderer, light, camera; the last two use a fixed 0.5 m box). Broad phase: slab test over
all candidates (SoA, `parallel_for` above 4096), sorted by entry distance. Narrow phase (`mode:
"mesh"`, default): for candidates in order, test the mesh asset's CPU triangles in object space via
`renderer::mesh_asset::cpu_geometry()` (null -> treat the AABB hit as the hit) until a hit is closer
than the next candidate's entry distance; sprites test their quad. Ties between AABB-only hits go to
the smaller volume so a child inside its parent remains selectable. `mode:"bounds"` skips the narrow
phase; `mode:"physics"` calls `physics::physics_world::raycast`. Result: `pick_result { bool hit;
core::uuid guid; math::vec3 point; math::vec3 normal; float distance; }`.

**Selecting with a box (added 2026-12-25, #381; `core/box_select`).** With the Select tool, a left press on the Scene
picture is a click or the start of a box, and the pointer says which: once it is `kit::mouse_drag_threshold()` away from
the press, the drag draws a box. A plain click with Select therefore picks on letting go; with the other tools a press
picks at once, as before.

- **The box** goes from the press to the pointer and stops at the picture's edge, so a drag may end outside the panel.
  It may begin over an entity, which it does not move. It is drawn in the accent, 15 % filled. While it is drawn, the
  selection it would make has the outlines, not the one there is. Letting go sets the selection, which is no undo step
  (D12). Escape, a lost keyboard focus, another scene and a panel that is no longer shown give the box up, and the
  selection stays as it was. An asset dragged from the Assets panel is placed and never draws a box.
- **Modifiers**, as held on letting go: none replaces the selection (a box that takes nothing clears it), Shift adds,
  and Ctrl switches each entity in or out. Shift and Ctrl on a plain click both switch the one entity.
- **What it can take** is what a click can pick (`gather_box_candidates`), also what is hidden behind something else.
  Bounds turn with their entity (`find_pick_box`); a click's stay the upright world box around them. What lies behind
  the camera or nearer than its near plane does not count, and neither does what is beyond its far limit, by the rule
  of the picture (amended 2026-12-29, 02_renderer.md R22). In perspective Far is a distance from the camera: an object
  that reaches across it is drawn whole, and then all of it counts, while an object out of range does not count at all.
  An orthographic view measures Far straight ahead and cuts there. It takes a mark at any depth, 2D
  included, since those are marks and no picture. In perspective a mark counts by the distance of its position. The box
  is judged in the Scene view's own picture, whatever `window.aspect_ratio` says.
  All styles also take the centres of shown Scene icons, at any depth in 2D.
- **The style** (`box_selection`, the user's `boxSelection`, 3.15) says when an entity counts:

| Style | Menu | Takes an entity when |
|---|---|---|
| `ENCOMPASS`, the default | Encompass | the box holds all of its bounds; none may lie behind the camera, nearer than its near plane, or past an orthographic view's Far |
| `ORIGIN` | Origin | its origin is in the box |
| `INTERSECT` | Intersect | the box touches or encloses its bounds, excluding bounds strictly surrounding the box unless refined below |

- **Precise Intersect** keeps enclosed drawables and checks crossings against sprite pixels and mesh triangles.
  Preferences > Scene View sets the flag. Selection uses the Scene view's distance and the sprite animation frame
  displayed by the renderer.
  When the bounds surround the drag, a sprite stays out if its frame still surrounds the drag after trimming
  transparent margins. A mesh stays out if its geometry covers all four corners, independent of opacity.
  A camera or light without a drawable keeps the ordinary fixed box. Only projected icons add candidates,
  and only when their objects have no box.
  [The Scene panel](../handbook/editor/editor/guides/workspace-ui.md#selecting-with-a-box) describes sampling,
  fallbacks, and parallel work.
- **The active entity** stays active if still selected. For a fresh selection, the hit with projected origin
  or icon centre nearest the press becomes active.
- **Cost.** Each query finishes within its calling frame. There is no time cap. Play refreshes the preview
  every frame. A still precise preview in Edit or Pause may wait for movement after a texture reload.
  Release always recomputes the result.

`selection.box` (4.4) selects the same way for tools and tests.

**The far limit in the Scene view (added 2026-12-29; `core/view_range`).** A drop on a surface or on the empty ground,
the selection box, the icons, the grid, and the lines of the overlays take the limit from one place, so that they agree
with the picture. In perspective it asks what the renderer asks: an object is in range when its centre is no further
away than Far plus half its diagonal, and a point, such as an icon's, when its distance is at most Far. The grid ends
at that distance. There these tools project with a matrix without a far plane, which cuts nothing. An orthographic view
keeps its flat far plane. The automatic Far lies beyond every object up to 65,504 m away, so the limit shows only after
`view.set_camera` has fixed one.

### 3.9 Gizmos (ui)

`gizmo_controller` wraps ImGuizmo: `ImGuizmo::BeginFrame()`, `SetDrawlist()`, `SetRect()` for the
viewport, `Manipulate(view, projection, operation, mode, matrix, deltaMatrix, snap)`. On the first
`IsUsing()` frame it dispatches `editor.begin_transaction {label:"Move"}` and caches the selected
entities' world matrices; each frame with a non-identity delta it dispatches `component.set_many`
on `transform` (local values through the parent's inverse world matrix, multi-selection pivoting at
the centroid) with the drag session as `coalesceKey`; on release it dispatches `editor.end_transaction`.

The rings of Rotate and of the combined tool are the editor's own (#551, `engine/src/editor/ui/rotate_rings.h`), drawn
in ImGuizmo's style. ImGuizmo finds the ring under the pointer where the pointer's ray meets the ring's plane. Seen from
its edge, a pixel beside the ring is far away on that plane, so the ring answered on its line alone and turned in
jumps. Here the nearest drawn line within 8 pixels (at 100 %) wins. Where the ring of an axis lies on the outer ring,
the outer one wins, as it is drawn over it. A ring seen from less than about 17 degrees to its edge turns with the
pointer's way along it: pixels along the ring's tangent where it was taken, over its size in pixels. Every other ring
turns with the pointer's angle on the ring's plane. Snapping counts from where the drag began. In the combined tool,
the arrows and scale handles go before the rings.

The handles of the Scale tool are the editor's own too (#553, `engine/src/editor/ui/scale_handles.h`), in the same style
and on the object's own axes: ImGuizmo has no handle that scales two axes. They have the size of the Move tool's.

- A line for each axis scales that axis, a square for each two axes scales both alike, and the centre scales all three.
  Each axis points to the side that looks longer. A line seen from its end and a square seen from its edge are hidden.
- The pointer takes the centre first, then the nearest line within 8 pixels (at 100 %), then the square it is in.
- The place where a line or a square was taken stays under the pointer, so half a line more is half as much again. A
  drag from the centre counts along the picture's diagonal, up and to the right. No scale goes below a thousandth of
  what it was.
- Snapping counts in steps from 1, where the drag began.

`scaleLock` (3.15) keeps the proportions. While it is on, one line with a square at its end takes the place of all
others but the centre and scales all three axes. The Scale row of the Inspector has its button at the end of the label.
An edit of one number there, typed, calculated, or dragged, scales the two others alike, for each selected object by its
own ratio and as one undo step. A number that was 0 has no ratio: the others stay as they are. A drag counts from where
it began, so one through 0 comes back. Alt turns the lock round for as long as it is held, also in the middle of a drag.
A drag that began on the locked line or the centre has no axis of its own and goes on scaling all three.
Over a handle of this tool, Alt + left button therefore scales; everywhere else it orbits (3.8). The combined tool, which
only code can choose, keeps ImGuizmo's scale handles and knows no lock.

As built (2026-12-09, editor UX round 2, #249): the `component.set_many` of a drag frame sets only the transform
members that frame changed, `transform.position`, `transform.rotation` or `transform.scale` each on its own. A move
sends the position alone; a rotate or scale sends each member that differs from the stored local transform by more
than the decomposition's noise (`UNCHANGED_MEMBER_TOLERANCE`, relative to the member's size; a quaternion and its
negation are the same rotation), and a frame that changed nothing sends no command. So rotating an entity about its
own origin no longer marks its position and scale as changed in play, and pinning the rotation alone leaves nothing
of the drag unpinned (3.13).

**Shapes of lights and cameras (added 2026-12-27, #477, #480; `core/object_shapes`, `ui/light_handles`).** With Icons
on, a directional light shows an arrow, a spot light its cones, and a camera its view. Of a cone or a view that is not
selected only the first metre or so shows, fading out, and a point light shows its range only while it is selected. The
primary selection's light also has handles, in the 3D view with Gizmos and Icons on: a point light for its range and
inner range, a spot light for its range and both cones. Ctrl snaps to the toolbar's Move or Rotate step, Escape puts the
value from before the drag back, and one drag is one undo step.

### 3.10 Screenshot

`view.screenshot {path, width?, height?, camera?:"editor"|"game"|guid, gameUi?=true, format?:"png"|"jxl", debugView?, waitFrames?=0}`
(async): `screenshot_service` creates (or reuses) a `renderer::render_target` of the requested size and, during
EXTRACT, appends a `render_view` targeting it with the chosen camera for `waitFrames + 1` frames; it then calls
`renderer::read_back(target)` (synchronous, waits for idle; the renderer offers no asynchronous capture, R12) on
the main thread. The service hands the `core::image` to a job that encodes it with `core::image::save_png`
(any other `format` is `INVALID_ARGS`), writes the file and completes the reply with `{path, width, height,
frame}`. `null` RHI -> `NOT_AVAILABLE` (also in headless CI; area H's tests assert that code).

As built (JPEG XL adoption): `format` is `screenshot_format` (`"png"` or `"jxl"`). Without it the path's extension
decides: `.jxl` (any case) is a lossless JPEG XL and anything else stays a PNG, so goldens and tools keep their
format; a `format` that contradicts a `.png` / `.jxl` extension, or any other value, is `INVALID_ARGS`. The job
encodes a JPEG XL with `renderer::encode_jpeg_xl` (lossless, tagged sRGB, effort 2, on the job system's workers);
`core::image` stays PNG-only and libjxl-free. A build without the renderer cannot write JPEG XL
(`screenshot_service::supports`, `NOT_AVAILABLE`). The reply adds `format`.

As built (code sweep F104): the view is not appended during EXTRACT. `renderer::submit_view(view)` queues a view
that the next `end_extract()` appends to the extracted scene, for one frame per call, and the editor submits
through `scene_view` (`engine/src/editor/core/scene_view.h`, private: the renderer is a private dependency of the
editor libraries), which owns the render target. The Scene panel (the viewport, 3.14) keeps one `scene_view` at the
panel's size in framebuffer pixels, submits `make_editor_camera_view(camera, target, postProcess)` every frame,
registers the target's colour texture with `imgui_renderer::register_texture` and draws it under its input surface; the view's
projection equals `editor_camera::projection_matrix` for the target's aspect, so the pick ray and the gizmo agree
with the picture. The target follows a splitter drag on each frame. A size change waits for the GPU. The
screenshot backend resolves `camera` with `resolve_camera_view` ("editor", "game" = the camera the engine shows
first, or an entity; `renderer::make_camera_view` is the one place a camera component becomes a view, and a scene
camera's view also carries `DRAW_DEBUG`, as `renderer_subsystem::extract` gives every camera it presents), submits it
on every frame the request waits, and the service counts a waited frame only when one was rendered into the
target: a request that arrives over the protocol is ticked in its own frame, before anything was drawn for it.
The editor presents no scene camera to the back buffer: `renderer_subsystem::presents_cameras` is false whenever
`engine_config::editor` is set, because the panels cover the window and the editor draws every camera it shows into
a render target of its own; the extraction still counts the cameras it selects. The Game panel shows the game
camera that way (3.14, as built). As built (U0, 19_ui_system.md 13.3): `scene_view::ensure` takes the target's colour
format (another format makes a new target). The Game panel's picture and `view.screenshot`'s target are
`RGBA8_UNORM`, display-referred like every swapchain, so a game's UI can draw into them after the blit; a screenshot's
read-back still holds sRGB-encoded bytes, because the blit encodes them. The Scene panel's target keeps
`RGBA8_SRGB`, because it draws no game UI. A real device without a window is allowed on the software adapter (code sweep
W5-GOLDEN-NIGHTLY-B): `--offscreen --software-adapter` renders, so `view.screenshot` has pixels headless, while
`--offscreen` alone still falls back to the null device (D14).

As built (the editor UX landing, MERGE-02): a screenshot of the "editor" camera and the Scene panel differ where the
scene draws nothing, by design. The screenshot's view (`make_editor_camera_view`) keeps the opaque grey
`SCENE_VIEW_BACKGROUND` (`{30, 31, 36}`, `engine/src/editor/core/scene_view.h`) as its `render_view::background`, so an
image from `view.screenshot` is opaque. The Scene panel's own view sets `renderer::view_flags::KEEP_COVERAGE_ALPHA`
(`render_scene.h`: the view's final image keeps the HDR frame's coverage as its alpha, 0 where nothing drew, and
composites no background), so its picture is transparent where nothing drew, and the window shows the theme's
`viewportBackdrop` and the Grid there (3.15, 04b 3.16.12): the panel fills the backdrop, paints the Grid, then draws the
picture over both.

### 3.11 Headless runner

`conjure_editor --headless --exec commands.json --project <dir> [--trust-project] [--out responses.ndjson]
[--keep-going] [--offscreen] [--timeout-seconds 120]`. Input is a JSON array of requests or NDJSON; a missing
`id` becomes the zero-based line index. A project nobody answered for on this machine is not opened (D27): the
run ends with exit code 2 before the engine starts unless `--trust-project` answers for this run, an earlier
`project.trust` is remembered, or `--safe-mode` opens it without its code; a `project.open` inside the file needs its
`project.trust` first, or `safeMode: true`, in the same way. The file is read and parsed before the engine starts
(D22): a missing or
malformed file ends the process with exit code 3 after the arguments and the project were checked and before a
window, a device or the asset scan exists. For each request: dispatch, pump `engine::application::run_frame()`
until the response exists (async), write the response as one NDJSON line to `--out` or stdout; events
are written to the same stream (they carry `event`, not `id`). Stop at the first `ok:false` unless
`--keep-going`. Exit codes: 0 all ok, 1 a command failed, 2 startup/project failure, 3 bad arguments; the 2 is
`editor::EXIT_STARTUP_FAILURE` (`conjure/editor/headless_runner.h`), which `conjure_editor`'s `main` shares. A run
never exits with 4 (`DEVICE_LOST`), even when the device is lost while a request steps frames on a real device
(`--offscreen --software-adapter`): the run exits with what its requests reported. The non-zero quit code that
wins over the request count is the editor's own (`editor.quit`'s `exitCode`, or `EXIT_STARTUP_FAILURE` from a
`project.open` whose restart failed for the new and the previous project, read
through `editor_application::is_quit_requested()` and `exit_code()`), never the engine's. Only the frame loop of
a window or of a headless server reads the engine's quit (`engine::application::is_quit_requested()`), so only
those sessions return 4 (`editor/src/main.cpp`).

When the engine could not load the project's startup scene (the file is gone, does not import or does not load),
the editor starts over an empty world as in every other mode, and the runner writes `warning {code:
"STARTUP_SCENE_FAILED", message}` as the first line of the output, before any request runs. The message is the
engine's (`engine::application::startup_scene_failure()`). The warning is counted nowhere: the exit code is the
requests' alone, so a command file that exists to repair the scene runs and exits 0. A `project.open` in the file
restarts the engine; when the new project's startup scene fails, the application emits the same event to every
client, so it appears after the `project.open` response.
`--ai-port`/`--ai-stdio` with `--headless` and no `--exec` keeps the process alive as a server.

A headless session that serves the protocol is paced: `make_engine_desc` sets `pacing.paceForcedDelta`
(`06_engine_loop.md` 3.3), so its frames come at the forced delta's rate, 60 a second, or at `--target-hz`. Plain
`--headless` serves the default port, so it is paced like a session started with `--ai-port` or `--ai-stdio`, a
bounded `--frames` run included: such a run needs `--ai-port 0` to go at full speed. Between frames the session
sleeps, so an idle server no longer uses a whole core (the clock still spins for the last 2 ms before each frame,
about an eighth of a core at 60 frames a second), and a request is answered within one frame, as in the window.
Requests are taken once a frame, 256 at most, so a client that waits for each answer before it sends the next request
gets one request per frame, 60 a second; a client with many requests sends them without waiting, or uses
`editor.batch`.

Game time in such a session is at most real time at the default rate. Every frame simulates 1/60 s and a frame that
comes late is not made up, so a game whose frames take longer than 1/60 s, or a loaded machine, plays slower than the
clock (a window measures its frame time instead and keeps up). `--target-hz` changes the speed of the game with the
frame rate for the same reason: at 30 it plays at half speed, at 120 at twice real time. A command that waits for
frames (`editor.wait_frames`, a play test) takes those frames in real time, and the asynchronous timeout
(`--timeout-seconds`, 120) counts the same real seconds: fewer than 7,200 frames fit into 120 s (a wait of exactly
7,200 has reached the timeout by the frame that would answer it), and a wait that does not fit answers `TIMEOUT`. `editor.exec_file` sent over the protocol runs at the
session's frame rate as well, and its reply times out as a whole: the commands that ran before the timeout stay, the
rest never run, so a long command file belongs to `--exec`. `--exec`, `--export` and a headless session without a
transport (`--ai-port 0` without `--ai-stdio`) are batch runs and keep running their frames back to back (amended
2026-12-22, code sweep F726: every headless session ran unpaced; amended 2026-12-23 after its review).

### 3.12 Transports

- `tcp_transport`: binds `127.0.0.1:<port>` (default 47820). If busy and the port was *not* given
  explicitly, try the next 9 ports; the chosen port is logged and written to `<project>/.conjure/ai_port`.
  Explicit busy port: UI mode logs ERROR and runs without the server; headless exits 2. `listen(8)`,
  non-blocking accept/recv/send, up to 8 clients. Socket code lives in `src/editor/core/net/socket_win32.cpp`
  / `socket_posix.cpp`, selected by CMake behind `net/socket.h` (no `#ifdef` elsewhere).
- The token (D23). A TCP client's first request must be `session.hello {token}` or it receives `UNAUTHORISED`
  and is disconnected; no event reaches it before. The token is generated when the TCP transport starts
  (`protocol/access_token.h`) and written to `<project>/.conjure/ai_token` before `ai_port`, readable by the
  user running the editor only (`core::vfs::write_private_file`, the one per-OS piece, in the file system layer
  beside the other native file calls). `--ai-token <t>` replaces the generated token and gates stdio and the
  loopback as well; without it those two present nothing. `protocol_server::requires_token(kind)` is the rule,
  `access_of(presented)` the comparison (`constant_time_equals`; `contains_token` and the audit log search
  with `constant_time_contains`), `accept_hello(clientId, presented)` what the
  `session.hello` handler asks. No project, no files: the port is then unusable until `project.open`, or from
  the start with `--ai-token`. Every client should send `session.hello` first regardless.
- The first line (D24). A client whose first line does not parse as a request is answered (`PARSE_ERROR` or
  `INVALID_REQUEST`) and disconnected, on every transport; the line is not logged. After a first request a
  malformed line is answered and the client stays.
- The second token (D25). `ai_token_inspect` is written beside `ai_token` and grants `access_level::INSPECT`;
  `--ai-inspect-token <t>` replaces it and gates every transport. `access_of` tells the two apart,
  `accept_hello` records what the last accepted hello granted, `access_of_client(id)` reports it (full control
  for the editor's own, in-process ids), and the dispatcher compares it with `required_access(flags)`.
- The audit log (D26). `protocol_server::record_command(entry)` appends the requests of transport clients to
  `<project>/.conjure/ai_audit.log` through `audit_log` (`protocol/audit_log.h`), which keeps tokens out and
  the files bounded. `flush()` runs once per frame. An asynchronous acceptance gets an `asyncId` independent
  of the client's request ID. The outcome carries the same UUID, `outcome: true`, `ok`, and any error code.
  A cancellation gives `CANCELLED`. Server stop cancels unresolved entries. A held request can still complete
  after disconnect. The outcome belongs to the accepting project even after a switch. The logger skips an old
  destination that has disappeared. At 4 MiB a new line that would exceed the limit rotates the current file to
  `ai_audit.1.log`, replacing the previous one. Either half of a pair can therefore expire independently.
- `stdio_transport`: one `core::jobs::dedicated_thread("editor-stdin")` blocks on `std::getline` and
  pushes lines into a mutex-guarded `std::deque<std::string>`; the main thread drains it in `poll()` and
  writes with `std::fwrite` + `fflush`. With `--ai-stdio`, logging goes to stderr and file, never stdout.
  The end of standard input is no broken connection: every request that arrived before it is still taken and
  answered, at 256 a frame, and only then is the client closed. `protocol_server::poll` keeps the client while one of
  its requests waits in the backlog, is held or pending in the editor, or has an answer that was not sent yet
  (`editor_context::tick` answers for the editor), and a headless `--ai-stdio` session without a TCP server quits
  with 0 after that. A command list can therefore be piped in, and a last request that takes several frames
  is answered before the exit. Piped requests do not wait for each other: the ones behind an asynchronous request
  are dispatched while it is pending, more than eight pending ones of a client answer `BUSY` and did not run, and an
  `editor.quit` ends the session without the answers still pending; it waits for a running `project.export` only. A list whose steps depend on each other belongs
  to `--exec`, which waits for each answer (3.11). The script may write its whole list before it reads anything:
  `protocol_server::start` unties `std::cin` from `std::cout`, so the reading thread never waits for a main thread
  that is blocked on a full output pipe. A line past the size limit ends a client's input in the same way, on every
  transport: the lines behind it are never read and get no answer, but the requests that arrived before it were
  sent in good order, so they are run and answered first. `MESSAGE_TOO_LARGE`, the answer to the line itself, stays
  the client's final line, and the client is disconnected behind it; a headless `--ai-stdio` session still quits
  with 0. Over TCP the final line is not certain to arrive: what the socket has not taken when the client is
  disconnected is cut. A TCP or loopback client that leaves is closed at once, as before, and its waiting requests are dropped
  (amended 2026-12-23, #356: the client was closed one poll after the end of input, so of 1,000 piped requests 256
  were answered, and the session still exited 0; a line past the limit dropped the requests ahead of it).
- `loopback_transport`: in-process pair for tests and the UI's AI Session panel.

### 3.13 Play-mode persist

Data (`conjure/editor/persist_list.h`, owned by `play_controller`, main thread only):

```cpp
enum class persist_scope : std::uint8_t {
    FIELD,          // one reflection path inside one component ("transform.position", "script.scripts[0].fields.mines")
    COMPONENT,      // one whole component
    ENTITY,         // the whole entity: every component, its name, enabled state and parent; children only when `children`
};

struct persist_entry {
    core::uuid entity;                   // scene guid (D5)
    persist_scope scope = persist_scope::FIELD;
    std::string component;               // registry name; empty for ENTITY
    std::string path;                    // reflection path inside the component; FIELD only
    bool children = false;               // ENTITY only: include the subtree
    std::uint32_t clientId = 0;          // who pinned it (0 = the UI)
    std::uint64_t pinnedAtFrame = 0;
};
```

Rules:

- Pinning is allowed only while `PLAYING` or `PAUSED` (`WRONG_PLAY_STATE` otherwise). The entity must be alive
  (`ENTITY_NOT_FOUND`); a FIELD path must resolve (`PATH_NOT_FOUND`); a COMPONENT must be present
  (`COMPONENT_NOT_FOUND`).
- An entity created during play (its guid is not in the snapshot) can only be pinned with ENTITY scope; a FIELD or
  COMPONENT pin on it is promoted to ENTITY and the reply says so (`promoted: true`). Without that the value would
  have no entity to land on after the restore.
- Entries are deduplicated: an ENTITY pin subsumes FIELD and COMPONENT pins on the same entity, a COMPONENT pin
  subsumes FIELD pins inside it. Unpinning the wider entry does not resurrect the narrower ones.
- A FIELD pin on one coordinate of a `local_transform` rotation pins the whole rotation (amended 2026-12-23, code sweep
  F591): Stop writes one `component.set` per pin, and normalising after one coordinate would change the others before
  their pins apply. The reply's `entry.path` is the stored `<type>.rotation`, a second coordinate pin answers `added:
  false` with that entry, and Stop applies and counts the rotation once. `play.unpersist` matches the stored pointer, so
  it takes the returned path (or `transform.rotation`); a coordinate path removes nothing.
- Pins are UI state, like selection (D12): not recorded by the undo stack, announced by the `persist.changed` event.
- Values are **not** captured when pinned. They are read at Stop, so a designer can pin first and keep tuning. A
  value the game keeps rewriting (a timer, a moving body) keeps whatever it held at the moment of Stop; the Persist
  panel shows the live value so this is visible before stopping.

`persist_list::capture(scene)` runs at Stop **before** the restore. For each entry, in the order ENTITY, COMPONENT,
FIELD: resolve the guid; skip with reason `ENTITY_DESTROYED` when it is gone; read the value through the same
reflection JSON the inspector uses (`component_to_json`, `reflection_path::read_at`; for ENTITY,
`scene_serializer::save_subtree(entity)` limited to the entity itself unless `children`). Output: a vector of
ready-to-dispatch `command_request`s plus the skipped list. Nothing in capture mutates the scene.

`persist_list::apply(captured)` runs after the restore and the undo unfreeze, as one atomic `editor.batch`
labelled `Persist from play (N)`, built only from existing commands: an ENTITY entry whose guid is in the
snapshot becomes `entity.destroy` followed by `entity.restore {archive, parent, index}` with the captured archive
(same guid, same parent and sibling index); one created during play becomes `entity.restore` alone (original
parent when it still exists, else the scene root); COMPONENT entries become `component.set` of the whole component, or `component.add` when the snapshot entity lacks
it; FIELD entries become `component.set {path}`. Validation happens in capture, so the batch is all-or-nothing per
D4 over the entries that survived; skipped entries are reported, never silently dropped. On a prefab instance the
applied values become ordinary prefab overrides through the scene module's normal diff. The reply to `play.stop`
and the `persist.applied` event carry `{applied, skipped:[{entity, component, path, reason}], undoLabel}`.

Change markers (the inspector's "changed in play" dot): for the selected entities only, the inspector compares the
component JSON it already reads each frame with the same component in the snapshot. `play_controller` exposes
`snapshot_component_json(guid, component)`, decoded from the snapshot on demand and cached per selected entity for
the play session (`scene::scene_snapshot` gains a by-guid component read; owed to the scene module). The hierarchy
marks only entities touched by editor commands during play and entities with pins; it never diffs the whole scene.

Budget: capture plus apply for 100 pinned fields under 2 ms; pinning costs no per-frame work.

As built (2026-11-17; how the open points of the text above were resolved):

- **Requests.** A `path` alone is a FIELD pin (a `component` given with it must name the same type, `INVALID_ARGS`
  otherwise); a path naming a whole component is COMPONENT; `children` is `INVALID_ARGS` on anything but ENTITY.
  The path is stored with the registered name first, and `persist_entry` gains `pointer`, the JSON pointer it
  resolves to, which deduplication compares (`transform.position.x` and `transform.position[0]` are one pin). A
  FIELD pin also covers the FIELD pins below its path, and a `children` ENTITY pin the pins of its subtree (at pin
  time by the live hierarchy, again at Stop by the hierarchy of the Stop: pins that ended up inside it are applied
  with it and counted as applied). A FIELD pin inside a component the entity did not have before play is promoted to
  COMPONENT, for the same reason as the ENTITY promotion. COMPONENT and FIELD pins of `guid`, `parent` and
  `disabled` (and of TRANSIENT or EDITOR_HIDDEN types) are `INVALID_ARGS`: the ENTITY pin keeps parent and state.
- **Commands.** All three are `REQUIRES_SCENE | PLAYING_ONLY`, `play.persisted` included (pins exist only while
  playing). `play.persist` answers `{entries, entry, added, promoted, subsumed}` and `play.unpersist` `{entries,
  removed}`, `entries` being the pins as `{entity, scope, component, path, children, clientId, pinnedAtFrame}`;
  `play.persisted` adds `name`, `alive`, `inSnapshot`, and `current` / `before` (null for ENTITY pins). A skipped
  pin also carries `message`. `play.unpersist` takes the entity's pin of the scope its arguments name, `all` with an
  entity every pin of it, `all` alone every pin; a guid names a pin of an entity destroyed during play.
- **(a) ENTITY without `children`** never deletes the entity's children. An entity of the snapshot is not destroyed
  and restored (that would also renumber it under the references other components hold): each component is written
  when it differs (`component.set` of the whole component, `component.add` for one added during play,
  `component.remove` for one removed), plus `entity.set_enabled` and `entity.set_parent` (when its parent of the
  Stop exists after the restore; otherwise it keeps its snapshot parent). An entity created during play comes back
  with `entity.restore` of an entity-only archive (`scene_serializer::save_entity`, 13_scene.md): under its parent
  of the Stop when that exists, at the scene root otherwise. **With `children`** every entity of the subtree at the
  Stop is handled that way (play-created ones restored entity-only, the others written), rather than one subtree
  archive, which would collide with snapshot entities moved into the subtree; snapshot descendants destroyed during
  play are destroyed, those of the root and those of every snapshot entity play moved into the subtree (the
  restore gives such an entity its snapshot children back, and placing it takes them along). An entity that left
  the subtree during play returns to its snapshot place, and goes with a descendant the pin deletes when that place
  is inside it, unless an ENTITY pin of its own has placed it as the Stop had it by then. One that keeps its snapshot
  place for want of a parent of the Stop and goes that way fails its own pin with `ENTITY_NOT_FOUND`.
- **(b) Order.** ENTITY pins apply in the pre-order of the Stop's hierarchy. The play-created entities of every
  ENTITY pin are restored first, parents before children; then the entities of every ENTITY pin are placed and
  written; then the descendants the `children` pins delete are destroyed; then the COMPONENT and FIELD values pin by
  pin. So a value may name an entity another pin brings back, and a deletion never takes an entity another pin
  placed outside it.
- **(c) Validation in capture.** Every entity reference in a captured value must name a guid of the snapshot or a
  play-created entity an ENTITY pin restores; otherwise the pin is skipped with `REFERENCE_NOT_PERSISTED` (repeated
  until nothing more drops, since dropping a pin can take an entity away from others). A FIELD pin checks only the
  references under its path. Further reasons: `COMPONENT_REMOVED` (COMPONENT or FIELD pin whose component is gone),
  `PATH_NOT_FOUND`, `ENTITY_DESTROYED`. The script component's entity fields are packed ids that the protocol does
  not turn into guids: capture finds them by moving a copy's references through the component's `remapEntities`
  hook and comparing the two JSON forms, and apply writes the value with them as `entityRefs` (`component.set` /
  `add`, 4.4), which resolve the guids each time the command runs: the apply lands on the restored entities, and a
  redo after an undo that destroyed them lands on the entities the redo restores, whose ids differ. Its `started`
  and `created` flags are stripped (`support::strip_script_runtime_state`; written back while editing, they would make
  the next play skip `OnStart`, and run `OnReload` in place of `OnCreate`). Capture gives a play-created
  entity an ENTITY pin keeps a guid when it has none; nothing else in it changes the scene.
- **Not one atomic batch.** One bad pin must not roll back the rest: apply assembles one undo entry from
  `command_dispatcher::run_step`, each pin all or nothing and reported with the failing command's error code. A
  failed pin that restores no entity takes back only its own steps (`rollback_steps` from its first step). A failed
  pin that restores entities created during play (while restoring or writing them), and an ENTITY pin whose deletion
  fails or that a deletion took an entity from (its steps are no longer the last ones), take back every step
  (`rollback_steps` from 0), and apply passes again without the pin: first every pin whose values name one of its
  entities is dropped with
  `REFERENCE_NOT_PERSISTED` (repeated, as in capture), so no applied pin keeps a reference to an entity that is gone
  and the entry holds no step a later one takes back. Each such pass fails one more pin, so there are at most as
  many passes as pins. A value already in place costs no command; `N` counts the applied pins, and no entry (and
  `undoLabel` "") follows a Stop where no command ran.
- **(d) Transactions.** The entry is pushed with `undo_stack::push`, past an open transaction of any client.
- **(e) Selection.** The selection of before play is set again after the apply, less entities the apply removed;
  the events follow in the order `persist.applied`, `persist.changed`, `play.state`, `selection.changed`.
- **(f) Stop paths.** `play_controller::stop(play_stop_mode)`: `APPLY_PINS` for `play.stop`, `editor.quit
  {saveChanges}` (which now stops play whenever it saves, so the pins reach the file) and a module detach;
  `DISCARD_PINS`, the default, for the shutdown and the `project.open` restart, whose scene is thrown away.
- **(g) Restore failure.** Every captured pin is reported with `RESTORE_FAILED`; nothing is pushed.
- **Markers.** The dispatcher hands `note_unrecorded_edit` the guids an edit names (`result.guid` / `guids`,
  `inverse.entity` / `entities` / each `sets[].entity`, and those keys in each step of an inverse `editor.batch`; batch
  children through `batch_state::touched`); `touched_in_play(guid)` answers them for the session.
  `snapshot_component_json` is cached per session (not per selected entity), and `marker_version()` moves with the pins
  and the touched set. A running script's JSON carries `started` and `created` (`"created": true` once `OnCreate`
  returned this session), which the snapshot's does not: both are runtime state (`support::is_script_runtime_state`),
  and `play.persisted` strips them from `current` and `before` (`support::strip_script_runtime_state`, which capture and
  apply use as well). The running script also lists every field of its class, where the snapshot's form holds only the
  fields set while editing (the inspector's dot compares those with the class defaults, below).
- **Markers, amended 2026-12-22 (#339).** `sets[].entity` covers `component.set_many`, and so every gizmo drag, one
  entity or a multi-selection: the Hierarchy marked none of them before. The steps of an inverse `editor.batch` are read
  one level deep (batches do not nest), which marks the members whose markers a `prefab.unpack` removed, since its
  inverse restores each with a `component.add` step. The rule for these keys: a result or inverse names only entities
  the command changed. A destroyed entity has no row, so it gets no marker.
- **Scene module.** `scene_snapshot` keeps a sorted guid index built by `capture` and answers `contains`,
  `find_entry`, `subtree_guids`, `has_component` and `component_json` (13_scene.md 3.14).
- The `bench_editor` scenario `persist_capture_apply_100` is not written: `tests/benchmarks` has no headless editor
  fixture (a scratch project and an `editor_application`), and `conjure_benchmarks` does not link the editor
  libraries yet.
- **A FIELD pin on a field the edited form lacks.** A script field left at its class default while editing is absent
  from the snapshot's script, while the running script lists every field of its class, so `component.set {path}` of
  it after the restore answered `PATH_NOT_FOUND`. Apply now writes such a field into the restored component and sets
  the component whole, with `entityRefs` for every reference in it (the restored component's by the guids they name
  now, the field's by the guids of the Stop); the undo puts the component back without the field. A path through a
  list element the restored component lacks (a second script attached during play) is still skipped with
  `PATH_NOT_FOUND`, as is a path below a member it lacks (an element of a list or vector field left at its default:
  only a missing last member is added, since anything below it would be built of objects) and a FIELD pin below a
  script entry whose class differs from the restored entry's (play replaced the script at that index).

As built (2026-11-17), the UI of 3.13 (history: on 2026-12-09 editor UX round 2, #249, replaced the toolbar's Persist
button and count, the status bar's pins, the inspector's toggles, the hierarchy's dot and ring and the Persist panel's
rows; the next list describes the UI now):

- **Pins from the UI.** The inspector and the Persist panel pin through `play_controller::pin` / `unpin` as client 0,
  not through `play.persist`: those pins are not commands, so no `command.executed` and no revision change;
  `persist.changed` is emitted as for a protocol pin. The toolbar's Persist button is a command: it sends
  `play.persist` (ENTITY scope) from client 0 once per selected entity, so each one emits `command.executed` (3.14);
  `play.persist` does not mutate, so the revision does not move either. The toolbar's count, the status bar's and
  the Persist panel's list read the same `persisted()`.
- **Inspector.** The entity toggle leads the header line (its context menu pins with `children`, unpins the ENTITY pin
  or every pin of the entity); each component header ends in the "changed in play" dot and the component toggle
  (`ImGuiTreeNodeFlags_AllowOverlap`); each field, nested member and list element starts with its toggle. The field
  toggles come from a path-aware overload of `draw_object` / `draw_json` (`property_field_hooks`, `before` and `after`
  each field with its property path and JSON pointer; the old signatures keep working). A toggle shows PINNED, COVERED
  (a wider pin keeps the value; the toggle is inert), PARTIAL (narrower pins inside) or nothing; a pinned or covered
  value draws in the theme's `persist` colour. A script entry's `class`, `hash`, `started` and `created` get no toggle,
  nor do the guid, parent and disabled components. An entity created during play says under its header that a pin keeps
  it whole (the promotion of 3.13 happens on the click).
- **Change markers (deviation).** The comparison is cached per component of the selected entity under a key of the guid,
  the scene revision, `marker_version()` and `simulation_frame()`, not only the first three: a running game changes
  values without a command. A paused session reads nothing until a command, a pin or a stop moves the key; a playing one
  compares every simulated frame, the selected entity only, collapsed headers included (read for the marker alone,
  without drawing their fields). An entity or component new in play counts as changed. The script component compares
  entry by entry, `started` and `created` skipped (`same_as_edited`), numbers by value, and a field the edited form
  leaves out, or holds a value for that does not fit it (2026-12-26, #421), against the class default from the script
  runtime's class registry, so `conjure_editor_ui` links
  `conjure::scripting` privately (as `editor_core` does).
- **Hierarchy.** `hierarchy_row_flags` gains `PINNED` and `TOUCHED` (rows stay 24 bytes); `refresh_if_dirty` takes the
  play controller and rebuilds when `marker_version()` moves, looking each pin and touched guid up once. The panel
  draws a dot (pinned) and a ring (touched) in the `persist` colour over the row's right end; disabled rows draw in
  `faint` and prefab instances in `prefab` instead of fixed colours (a selected row in `accentText` on `accentSoft`
  instead, the selection look of 3.15), and `refresh_labels` also refreshes the prefab-instance flag, which
  `prefab.create` and `prefab.unpack` change without a structural change. The inspector's component headers have the
  selection look too (`support::collapsing_header`).
- **Persist panel.** `persist_panel` (registry name `persist`, open by default, a tab behind Assets). While playing:
  one row per pin with Unpin (entity name or guid, scope, component and path, the value now cut to 48 characters,
  `destroyed in play: skipped at Stop`, `created in play: kept whole`, `added in play: kept whole`) and Unpin all.
  `persist_entry` does not record a promotion, so "kept whole" is told from the snapshot: an entity it lacks, or a
  COMPONENT pin whose component it lacks. While editing: how pins are made, and `last_persist_report()` (applied, the
  undo label, each skipped pin with reason and message) until `play.start` clears it.
- **Still owed: the gizmo-drag persist run of 10's real-window tier** (the whole tier is owed, 3.14 as built): a
  scripted input run that pins a gizmo drag during play, stops, and finds the value in the scene and one entry on the
  undo stack. Headless, `test_viewport_panel.cpp` runs it through the Scene panel's gizmo with simulated mouse input
  (the drag's transaction ends empty on the frozen stack, and Stop pushes the one persist entry), and
  `test_persist_list.cpp` covers the same stop with the drag's transaction still open. The integrator checked the
  pins and the play-mode border by hand on a real window on 2026-11-17.

As built (2026-12-09, editor UX round 2, #249), the UI of 3.13 now:

- **Pins from the UI.** The inspector and the Persist panel still pin through `play_controller::pin` / `unpin` as
  client 0 (no `command.executed`, no revision change). No toolbar control pins or lists pins: the Persist pill and
  the pinned list it opened are gone, and the status bar counts no pins. The Persist panel's table and its tab's count
  badge, the hierarchy's marks and the inspector's marks read the same `persisted()`. Every pin that adds an entry (the
  inspector's pins, Alt+click, the entity pin, a protocol `play.persist`) moves `play_controller::pins_added()`, and
  the workspace then brings the Persist panel forward (`editor_workspace::bring_forward`): opened if it was closed,
  its tab selected in its dock node, the keyboard focus left where it was. A request an existing pin covers, an unpin
  and the clearing at `play.start` do not.
- **Inspector** (`inspector_panel`, `property_drawer`). The entity block's first row holds the enabled checkbox, the
  name field, while playing or paused the entity pin (an icon-only button named by its state, no pin text; its menu
  pins with children, unpins the entity's pin or every pin of it), and always the settings button ("Inspector
  settings", the ⋮ glyph). Its menu holds Advanced, a check item that is panel state: off at every launch, never saved,
  not on the protocol. Advanced shows the read-only Guid row and the entity's metadata (its parent link, prefab
  instance and prefab link, without pins); the inspector shows the entity's guid only there. The Entity section,
  styled as a component's, sits above the components and edits Layer as a row (an enum field of the project's layer
  names, through `component.set` or `component.add`); its header pin keeps the entity's own settings (a component pin
  each for its name, layer, prefab instance and prefab link). Each component header ends in its "changed in play" dot
  and its pin.
  Each property row leads with a status column: the pin while anything in the row is pinned, else a change dot when
  play changed the value; a value a pin keeps shows the persisted mark. While the pointer is on a row that can be
  pinned and is not, the column shows its pin in the dot's place, faint, and a click on it pins the whole value (#420,
  2026-12-26). An Alt + left click on a row pins the whole
  value, or unpins it; on one component of a plain vector (a `VEC2`, `VEC3` or `VEC4` drawn with axis or channel tags,
  or a list of two to four numbers) it pins that component alone (`transform.position.y`), whose field then shows the
  mark by itself. A colour drawn as a swatch pins whole; a colour with an infinite or NaN channel is drawn as numbers
  with channel tags and pins one channel the same way. The marks come from the path-aware draws as `property_marks`;
  the field hooks of the list above are gone. Outside Advanced an asset slot shows the asset's file name at rest and
  its guid while it is edited (`kit::asset_slot_props::display`); in Advanced it shows the guid. An asset dragged from
  the Assets panel onto a slot becomes its value, as one `component.set` and one undo step of its own, where the field
  takes its type; another is refused with the reason under the dragged name (amended 2026-12-26, #417; 04b 3.16.12).
  A model on a mesh slot gives it its mesh, or a list of its meshes at the pointer (#431, there as well).
  A script's `AssetRef` fields and lists of them are such slots too, by the class's metadata.
- **Hierarchy** (`hierarchy_panel`, `hierarchy_cache`). In play every row keeps two marker columns at its right edge,
  filled or not, so they line up down the tree: the dot at the edge, the pin just left of it, the child count left of
  both. No text names a pin. The pin shows while a pin names the entity (`PINNED`). The dot (`UNPINNED_CHANGE`) shows
  while a change an editor command made to the entity in play is kept by no pin: each place the play edit log holds for
  the entity is checked against its pins (`persist_covers`) and against ENTITY pins with children on its ancestors, so
  the dot hides once every change is pinned; a change the running game made without a command marks nothing. Resting
  on the columns explains them: "Pinned: kept when play stops", "Changed in play, not pinned" (the two joined when
  both show) or "Changed in play, every change pinned". Rows rebuild when `marker_version()` or the edit log's
  `places_version()` moves. The dot and ring of the list above are gone.
- **Persist panel** (`persist_panel`, registry name `persist`, open by default, docked beside Assets). It took the job
  of the toolbar's pill. While playing or paused a tool row says what Stop does with the pins and offers Unpin all,
  and a table lists every pin in pin order: the entity, what the pin keeps in the inspector's names ("Transform >
  Position", "Whole entity"), the edit (the value when play started, an arrow, the value Stop keeps) with what Stop
  does otherwise, "Changed by" (who last changed it in play: the Inspector, a gizmo drag, the editor, an AI client or
  the game) and an unpin. The rows are selectable: a click, a double click or Enter selects the entity
  (`selection.set` from the UI client), brings the Inspector forward and reveals the pinned field there
  (`inspector_panel::reveal_pin`: the section and the groups on the way open, the grid scrolls to the row and lights
  it in the persist tone for a moment). A pin whose entity was destroyed in play goes nowhere. The rows of the primary
  selection's entity draw selected; the unpin takes its own click. While editing the panel says how pins are made and
  shows what the last Stop did until the next `play.start`.
- **"Changed by" per member.** The play edit log (`play_edit_log::note`) records an `entity.set_transform` as each
  member of the local transform it changed (`/position`, `/rotation`, `/scale`), and a gizmo drag sends only the
  members it changed (3.9). A pin on one member therefore names who changed that member, and pinning the member a
  drag changed leaves nothing of that drag unpinned.

### 3.14 Workspace layout

On the first frame of a project with no `<project>/.conjure/editor_layout.ini`, `editor_workspace::build_default
_layout()` splits the dockspace with `ImGui::DockBuilder*`:

```
+------------------------------------------------------------------------------------------+
| title bar (OS)                                                                           |
| menu bar: File  Edit  Assets  Entity  Play  Window  Help                                   |
| toolbar: Select Move Rotate Scale  space  Snap+step  ~  Play/Pause Stop Step  ~  Layout  |
+-------------+------------------------------------------------------+---------------------+
| Hierarchy   | Scene | Game   (tabs)                                | Inspector           |
| 262 px      | Scene view, its options strip on top                 | 340 px              |
+-------------+------------------------------------------------------+---------------------+
| Assets | Persist | Profiler | History        | Console | AI Session                     |
| 236 px, split 59 / 41                                                                    |
+------------------------------------------------------------------------------------------+
| status bar (fixed): AI port, clients (while a transport is open)  ~  build, GPU  fps     |
+------------------------------------------------------------------------------------------+
```

The two bars are fixed windows, not dock nodes; `~` marks a flexible space. Since phase 1 of the widget kit both are
kit strips drawn as the mockup draws them (04b 3.16.11 as built): the tools and the play controls sit on segmented
tracks, Pivot and Snap are kit buttons (Snap joined to its step field), and the status strip has no separators; its
pins segment ("N changes persist on Stop") shows while playing or paused. Since the owner's rulings of 2026-11-18 (04b
3.16.12) the toolbar has no step count, play-state text, Undo or Redo (Step advances one update; Undo and Redo are the
Edit menu's and Ctrl+Z / Ctrl+Y), and the status strip leads with the AI state ("Ready" while the AI port listens,
"Connected" with an agent) and counts the agents beside the port; while neither, it has no AI segment at all.

Since editor UX round 2 (2026-12-09, #249) the bars are as drawn above (the 2026-12-09 as-built list at the end of
this section gives the detail). Pivot became the space toggle, an icon button; the All tool (the universal gizmo) left
the toolbar; Play and Pause became one toggle; the Persist pill and its pins list are gone, since the Persist panel
lists the pins (3.13). The status strip shows no AI state, scene or pins text: its AI port segment leads, with its
dot, only while a transport is open, and the build and fps segments trail. The Hierarchy marks
unsaved changes beside the scene name.

Sizes are at 100 % UI scale and scale with it. `io.IniFilename` points at the project's layout file (today it is
null, code sweep 2026-11-12); Window > Reset layout deletes the file's dock state and rebuilds the default; every
closed panel can be reopened from the Window menu. Started without `--project`, the editor shows a start screen
(recent projects from the user configuration folder, Open, New) instead of an empty workspace.

The window is cleared to the theme's `panel` colour before the UI pass every frame (the 2026-11-12 sweep found the
back buffer never cleared, which smeared every moved panel). As built (code sweep F374):
`renderer::set_back_buffer_clear(colour)` takes the colour display-referred, as the theme file writes it, converts it
to the swapchain's encoding and clears the back buffer right after acquiring it, before any view and the ImGui pass.
Until the theme applier sets `panel` (when the UI layer attaches with its ImGui context, 3.15 as built), the engine
starts the editor's renderer with ImGui's dark window background (`renderer_subsystem::default_back_buffer_clear`);
the runtime clears nothing. The editor's swapchain is
`RGBA8_UNORM` (code sweep F400, option B), so ImGui's colours, and therefore the theme's, land exactly as authored and
blend in sRGB space as the mockups assume; the renderer encodes sRGB itself for whatever else it writes there (the
blit of a view, an sRGB texture such as the viewport's picture drawn in a panel).

As built (2026-11-17), the shell around the panels (code sweep F105, F107):

- **Layout file (deviation).** `io.IniFilename` stays null. The workspace reads `project://.conjure/editor_layout.ini`
  through the project's file system into `LoadIniSettingsFromMemory` when the UI layer attaches (no ImGui frame is
  open then; a workspace drawn without a layer loads it before its first dockspace) and writes
  `SaveIniSettingsToMemory` with `write_file_atomic` when ImGui sets `io.WantSaveIniSettings`, after building a
  default and when the layer detaches, only when the text changed, and not while the default is due but waits for a
  display (that file would hold an empty dockspace node, and every later session would skip the default). The detach
  save is skipped when the context already holds another project (a layer that outlived a restart), so one project's
  layout never lands in the next one's folder. Why not `IniFilename`: ImGui loads that file only
  at its first `NewFrame`, before the editor layer exists, writes it non-atomically with a narrow path, does not
  create `.conjure/`, and would keep a pointer into a workspace that dies before the context at every project switch.
- **Open panels.** ImGui's ini does not say whether a window is open, so the same file carries a section of the
  workspace's own (`[ConjurePanels][Open]`, `name=0|1`, an `ImGuiSettingsHandler`); a module panel named there takes
  that state when its module loads, and a module panel keeps the state it had when its module unloads or reloads
  (the file keeps its line meanwhile). Reset layout also restores which panels are open (the defaults open, the
  others hidden), so the result is the layout drawn above.
- **Module panels.** The workspace listens to `editor_module_consumer::on_panels_changed` and, after a module came,
  went or reloaded, removes every module panel's descriptor and instance and makes them again from the consumer's
  entries (in `update`, or in `draw` when the change came after it). A FULL reload detaches and attaches the module in
  one call, so matching by owner and title would keep a panel drawing through the unloaded binary (code sweep F116).
- **Default layout.** Built at the start of a draw, before the dockspace is submitted, when there is no layout file
  or the file holds no dock state for the workspace's dockspace (a fixed id, `editor_workspace::dockspace_id()`), and
  not while the display is degenerate (the 1x1 display of a window that has not reported its size): it waits. The
  pixel sizes become split ratios against the work area the menu bar, toolbar and status bar leave; ImGui then keeps
  the columns and the bottom row at their pixel size and the Scene's central node takes the rest. A column never
  takes more than 40 % of the width. The UI scale is the font size over 13 px until the scale of 3.15 exists. Every
  panel of the regions drawn above is docked by name, closed ones included (History, Profiler, AI Session), so it
  opens in its region; the Export dialog, the Theme editor and module panels are in no region and open floating. The
  first tab of a region is the visible one (Assets before Persist). Every panel window is `"<title>###<registry name>"`,
  so the layout survives a title change.
- **Toolbar and status bar (deviation).** Both are fixed strips (`ImGui::BeginViewportSideBar`), not panels:
  `toolbar_panel` is no longer an `editor_panel` (4.2 listed it with the panels) and `status_bar` and `start_screen`
  are headers of their own (4.2 had them inside `editor_workspace.h`), so each can be drawn and tested alone. The
  toolbar's Persist button pins every selected entity whole (`play.persist` from the UI client, ENTITY scope). That
  button is gone since 2026-12-09 (editor UX round 2, #249): no toolbar control pins, and the Persist panel lists the
  pins (3.13).
- **Menus.** Edit > Preferences... opens a window, whose Themes page has Edit Themes... for the Theme editor (3.15, both
  also on the start screen, since themes belong to no project); Assets holds Create (amended 2026-12-24, #383) with
  Folder... (`asset.create_folder`), Material... (`asset.create_material`), Script... (`script.create {name, location,
  template}`)
  and Audio with Music... and Sound... (`asset.import` with `options.kind`; a file that is not `.wav`, `.ogg`, `.mp3` or
  `.flac` is refused in the dialog), then Import... (`asset.import`), then, after a separator, Compile scripts
  (`script.compile`, then `script.reload`, for a person who does not want to wait for the editor to do it, 3.2). Every
  one of these dialogs asks for a name or a file, and for a folder of the assets, which a picker with New Folder chooses
  (`ui/folder_picker`): the Assets panel's open folder at first, and `scripts` for a script. Create Prefab starts in
  `prefabs`, and Save Scene As in the scene's own folder, or in `scenes` for a scene without a file (amended 2026-12-28,
  #485). Entity holds Create Empty (a root entity), Create Child for the primary selection, the ready objects by kind
  (Shape and Light, then Camera, Sprite, and Sound; `entity.create {kind}`), Duplicate and Delete for the selection,
  then Attach Script... (`script.attach {entity, className}`) for the selection, Create Prefab...
  (`prefab.create {entity, path}`) for the primary object, and Focus (`view.focus` frames the selection or the whole
  scene when nothing is selected); Help holds About (version, build configuration, GPU adapter, AI port) and the port.
  The menu dialogs check a path first and say what to do. Open project asks in the system's file window instead, as the
  start screen's Open Project... does, and a message says why a file can't be opened; its dialog with a typed path stays
  where the system has no file window (amended 2026-12-29, #469). The Location field of New project and the File field
  of Import, Music, and Sound have a "..." button too (amended 2026-12-23, #316; for Music and Sound the picker offers
  audio files first, #383). Import's Location is a folder of the assets, chosen in the folder picker: a file from
  outside the project is copied into it under its own name. Amended 2026-12-23 (#316): the
  start screen's Location field, the Assets panel's import field, the Export dialog's output folder and the
  theme editor's Import and Export rows are `kit::path_field`s, a text field with a "..." button that opens the system's
  file or folder dialog through `platform::file_picker` (`11_platform.md` 4.6): the COM `IFileOpenDialog` on Windows,
  zenity or else kdialog run as a program on Linux, so no new dependency. A pick only fills the field, as one edit; the
  field's own button still acts, as does Enter while the field is being edited (the Export dialog and the theme rows act
  on their button only), and typing still works. `editor_layer` gives the kit a picker only in a session a person runs
  (windowed; not `--exec`, `--export` or headless) and drops it in `on_detach`. While the dialog is up the editor stands
  still, so Play and protocol requests wait; `command_dispatcher::extend_deadlines` moves the pending deadlines by the
  time it was up. The window treats the session as attended. If an agent presses "...", it
  blocks the protocol until someone closes the dialog. On Wayland the desktop places the dialog, maybe behind a
  full-screen editor. macOS has no picker yet, nor has a Linux desktop without zenity or kdialog: there "..." is
  disabled and its tooltip says why. The global shortcuts for Undo, Redo, Save, Duplicate, Focus, Play, and Stop
  are ignored if a modal was open at the start of the frame or is open once the panels have drawn. This includes
  the frame that closes the modal.
- **Script and prefab items (as built, code sweep W5-EDITOR-MENUS-B and -C, `editor_workspace_script_menus.cpp`).**
  Create > Script... is in every build and needs a project. Compile scripts is drawn only in a build with the scripting
  module and needs a project with a script asset and no compile or menu request pending.
  Attach Script... is drawn only in a build with the scripting module and needs a primary selection and a scripting
  runtime that can run scripts (`editor_context::can_run_scripts()`: not without .NET); it works while playing. Create
  Prefab... needs a primary selection, the editing state, an asset database (not a cooked project), and no prefab
  request waiting. Four dialogs come with them:
  - *New Script* checks the Name with `is_valid_identifier` and offers `Behaviour` (default) and `Empty`. The class goes
    in namespace `Game` at `<name>.cs` in the chosen folder, `assets://scripts` at first.
  - *Script Errors* says how many errors there are and lists them with the warnings: codes, locations relative to the
    project root for files inside it, and messages. It shows up to ten rows before scrolling. A script diagnostic opens
    its file at a click or with Open Script (`script.open`, #422); a refusal is a message once the dialog is closed.
  - *Attach Script*: the sorted, de-duplicated union of the scripts among `script.list`'s
    `scripts[].classes[]` (`script` is true) and `loadedClasses`. With no class, Attach is disabled and a hint shows:
    "No script found. A script is a class that derives from ScriptBehaviour: Assets > Create > Script makes one. If
    its base class comes from a library, compile the scripts first." When `script.list` was refused, the refusal shows
    in the problem line instead and the hint is left out.
  - *Create Prefab*: the name is the entity's, unsafe characters made `_`, or `prefab`, and the folder `prefabs`. The
    request is never wrapped in `editor.batch`, which would finish it with a blocking load.

  Create Prefab acts on the original primary object. Attach Script checks the original selection
  and skips objects that already have the class, even if the script is disabled. Add Component
  offers Scripts for one object in Edit. Dropping a script file onto a selected object or the
  Inspector targets the selection. Dropping it on another object targets only that object.
  One attachable class attaches directly. Several bring up a chooser for the file.
  A dropped material (`ui/material_drop.h`, #548) goes on an object in the same way, through `component.set_many`:
  on the slot of the part under the pointer in the Scene view, and on every slot the model uses from a Hierarchy row.
  The other selected objects get it in the same slot, as an edit of several objects in the Inspector does.
  The answers of `script.compile` and `prefab.create` come frames
  later, through `support::tracked_command` (`ui/ui_common.h`: id `ui-<command>-<n>`, one request at a time, no
  logging of its own), taken once per frame before the dialogs draw. Compile scripts: a `COMPILE_FAILED` whose
  diagnostics hold at least one error opens Script Errors; any other failure, warnings alone, or no diagnostics
  included, is a message with the command's text; `CANCELLED` (the engine went away) shows nothing. Create Prefab:
  Create is disabled while the request waits; a refusal at dispatch, or `STALE_STATE` at completion, stays in the
  open dialog and a success closes it; Cancel while waiting only closes the dialog and the request still completes,
  after which a refusal becomes a held message and `CANCELLED` is silent. What an answer opens (a message or Script
  Errors) waits while another workspace dialog, Save Scene As, or the trust prompt (D27) is up, one at a time.
- **Unsaved changes.** Opening a project, creating one, going back to the start screen, opening a scene (from File or
  from the asset browser), New Scene, Quit, and closing the window ask Save / Don't Save / Cancel while the scene has unsaved changes. The
  question names the scene. Before a project switch or quit, the editor asks about a running export and any
  unapplied changes in Properties and Project Settings (4.4).
  A window close reaches the editor through the engine's
  `layer::on_close_request` (06_engine_loop.md 2.8): `editor_layer` keeps the window open while the prompt asks, and
  Save or Don't Save then quits. Quit stays available while playing; Save there stops play first with `play.stop`, which
  keeps the pins (D16), then saves. Save on a scene without a file goes through Save Scene As first; cancelling that,
  or the scene going away while it is up, cancels the action. Once the question is answered the workspace sends its
  request with `discard: true`, since the answer settled the scene. A protocol client is not asked: `scene.new`,
  `scene.open`, `scene.close`, `project.open`, `project.close` and `editor.quit` refuse a scene with unsaved changes
  (`INVALID_ARGS`) unless the request passes `discard: true` (or, for `editor.quit`, `saveChanges: true`), 4.4. An untrusted project
  is asked about first: File > Open Project raises the trust question (D27) before anything else, and *Trust and Open*
  then sends `project.trust` and goes through this question, so each question is asked once; while this question or
  Save Scene As holds another action (a waiting Quit), *Trust and Open* is refused: nothing is recorded, the trust
  question stays up and says "Answer the question about the open scene first, or choose Cancel." (amended
  2026-12-11, code sweep F103). *Open in Safe Mode* takes the same way without `project.trust`, and so does *Trust and
  Reload*, which sends `project.trust` once this question is answered, so *Cancel* leaves the project as it was (#486).
- **Deleting from the Assets panel (amended 2026-12-24, #382).** Del does what the menu's Delete does, for the selected
  file or folder while the list, the tiles, or the folder tree has the keyboard; with several items selected it only
  says to select one. The arrow keys move the selection in the list and the tiles, and the Scene, the Hierarchy, and an
  asset slot take the keyboard with a drop, so Del never means a file that was just placed (amended 2026-12-26, #417,
  #418). A right click takes the keyboard to its file, so Del after the menu closed means that one. When the selected
  file went, the first arrow key selects the one that took its place, so Del, an arrow, and Del pass over none.
  **References first** (amended 2026-12-28, #484). The panel sends `asset.delete` or `asset.delete_folder` as a preview
  first (4.4). A file that nothing uses goes at once, and Undo brings it back. For one that is used, the question lists
  who uses it. Offer a same-type replacement or clear optional references. A required UI widget path needs
  Replace. If the source is missing, the question lists files that will retain dead links separately. Remove
  Anyway forgets the record and clears only the references it can. A folder goes at once
  only when it holds no file. Its question takes one choice for each used file, which may also stay or move to another
  folder. The users are rewritten and the files deleted as one history step, only while editing. The question of a
  folder that nothing uses says when it cannot be undone; for everything else D30's question follows. Delete on the open
  scene asks (D20), in the same question when the scene is used elsewhere. An asset whose file is gone loses its record:
  at once when nothing uses it, else after the same choice for its users. When the open scene's own file is gone the
  question is another one: the open scene is the only copy, Save writes the file back, and undo cannot bring the scene
  back after Remove. Panel and command tell a missing file by one test, on the disk (`support::presence_of`); the panel
  reads it when it puts the question, when the asset records change, and on Remove. The question about a missing asset
  goes away when the file is back; the open scene's changes with its file. A missing asset whose path another one has
  goes alone (`asset_database::is_shadowed`).
  The project's own settings use assets too: its startup scene, Always include, and its `icon` (#492). The question
  calls that user "Project Settings", and None or another picture there changes the icon.
- **Prefab Changes.** The Inspector offers Changes..., Revert, and Apply. With multiple roots selected,
  Changes... lets the user pick one. A direct scene copy needs an override or a different root name,
  rotation, or scale to enable Apply. Position alone leaves it disabled. If the shortcut fails, the
  Inspector wraps the reason below the buttons and the Console keeps the message.
  Changes... compares the displayed copy with its inherited values in Edit. Apply All writes the root
  name and transform for a direct scene copy but keeps them in the source for an inner copy.
  Revert All keeps the copy's root name and transform. The separate position row allows Revert.
- **Start screen.** Without a project the workspace draws the menu bar, the status bar and `start_screen` and no
  dockspace. Recent projects come from the context's user settings; whether a folder still holds a project file is
  checked when the list changes, not every frame, and an entry says when it is missing or when its folder holds several
  to choose from; Remove takes an entry out of `editor_settings.json` with a read-modify-write. Open accepts the
  project's `.cnjr` file or its folder; New creates `<folder>/<name>` (`project.create`, refused for a non-portable
  name, an existing project or a folder that is not empty) with a simple or an empty starting scene (#470) and opens it.
- **Renaming an older project's file (added 2026-12-27, #471; `core/project_rename`).** A project that still has a
  `project.json` is asked about before the trust question: the window names the `.cnjr` file it will become and says
  that older editors cannot open that. The file is renamed only if folder and file are still the ones the question was
  about, and its bytes stay as they are. The answer is the person's alone: no command renames the file.
- **Start screen fallback (built 2026-11-17).** A windowed editor (not `--headless`, `--exec` or `--export`, which
  keep exit code 2 for their scripts) whose `--project` cannot be opened (its file missing or invalid, or
  settings that do not validate even without an engine flag) starts without a project instead of exiting: one ERROR,
  then the start screen, whose Open section says why (`editor_host::startup_problem`). A bad or unknown flag is still
  exit code 3. The rule is `editor_application::falls_back_to_start_screen`; `editor_options::fallBackToStartScreen`
  (no flag) overrides it for embedders and for the tests that boot the start screen headless. A `project.open` that
  fails restarts the project that was open before, so it ends on the start screen only when none was. When that
  restart fails as well, the editor quits (`request_quit(EXIT_STARTUP_FAILURE)`, exit code 2, 3.11).
- **Still owed: the real-window tier of 10.** No editor test runs on a real window (code sweep F082, F192): the
  windowed start, resize, minimise, restore and exit run, the back-buffer clear, the panels inside their dock
  rectangles, the theme reference screenshots and the gizmo-drag persist run (3.13). Today the clear and the docking
  are covered with null backends and WARP only (`test_renderer.cpp` and `test_renderer_gpu.cpp`, F374;
  `test_theme_applier.cpp`; `test_editor_workspace.cpp`, the first frame without a layout file). The integrator
  checked them by hand on a real window on 2026-11-17: the default layout, the Scene and Game pictures equal to the
  read-back of their render targets, the six built-in themes of that date (15 since 2026-12-09, 3.15), the play-mode
  border and pins.

As built (2026-11-17), the Scene and Game panels and Project Settings:

- **Names.** The Scene panel is the former Viewport (registry name and layout key `viewport`, title "Scene"), the
  Game panel is `game`, Project Settings `project_settings`. Scene and Game open by default. History, Profiler,
  AI Session, and Export start closed. Window > Project Settings opens a separate window (#492).
- **Shared picture.** Both views go through `ui/scene_picture` (private). The target follows the picture rectangle
  in framebuffer pixels unless Game supplies a fixed preview resolution. The fit follows each frame of a
  splitter drag so the picture is never stretched (amended 2026-12-17, the
  owner's U1 hand check, 19_ui_system.md D169: it used to keep its size while the left button was down, and a resize
  waits for the GPU only in the frames whose size changed). Nothing is drawn from a missing target or an
  unregistered texture. A rebuilt target gets its new colour texture registered (an unknown handle would draw the
  font atlas), and the texture is unregistered only while the target's renderer still has the ImGui renderer it was
  registered with. Amended 2026-12-22: "never stretched" holds for the Game panel, which sets the rectangle before it
  renders. The Scene panel renders in `update()`, before any panel draws (View order, below), so after each change of
  size it shows the previous frame's size over the new rectangle for one frame, by that frame's change during a
  splitter drag. Removing the lag would mean rendering it in `draw_contents`, which stops while its tab is hidden and
  can reorder the views, or keying the renderer's per-view history by target, the cost View order names.
- **View order (deviation, cost).** The renderer keeps auto-exposure history and shadow-atlas importance by view index.
  So that neither camera inherits the other's state when the user switches between the Scene and Game tabs, the
  Scene panel queues the editor camera in `update()`, before any panel draws, on every frame it is open, hidden tab
  included, and the Game panel queues the game camera while it draws: the editor camera is always the first view, the
  game camera the second (a screenshot in flight goes before both). The price is that the Scene view keeps rendering
  behind a Game tab in front, about twice the GPU work while play-testing in the default layout; closing the Scene
  panel avoids it. Keying the per-view history by render target in the renderer would let a hidden picture render
  nothing; that is renderer work, not done here. The shadow atlas then ranks local lights from the editor camera even
  when only the Game tab is visible.
- **Game view.** `resolve_camera_view(context, "game", target)`, the rule of `view.screenshot`, at the panel's aspect.
  `DRAW_DEBUG` is on, as the runtime gives it to every camera it presents (and now `view.screenshot` of a scene camera
  too): the game's own debug lines show. The editor's overlays (grid, bounds, physics shapes; F519) have no source yet
  and must not go through the shared `renderer::debug_draw`, which every view draws. Where the game draws nothing the
  panel shows black, as a game window does (game pixels are never themed); without a scene or an enabled camera it
  shows a message on the panel's own background. No gizmo, no picking.
- **Input (amended 2026-12-29).** During `PLAYING`, Game gets the keyboard when focused with no popup open.
  With a normal cursor it also registers the picture with `imgui_layer`. That layer checks the window and
  pointer position before sending a press to Game. The first click can reach the HUD even with no earlier
  hover frame. An editor window over the picture takes precedence. Crossing into the editor clears the
  game's hover without releasing held keys. If Game loses a press during Pause, the UI drops the armed
  control before a later release can click it. The bars can pass movement and releases but reject new
  presses and scrolling in ordinary pointer mode. While the game holds the cursor
  (`DISABLED`, `CAPTURED`) and the panel has the focus, the mouse is the game's wherever the cursor is said to be, so
  mouse look does not stop at the panel's edge (amended 2026-12-24, #329). In `DISABLED` the hidden cursor's moves,
  presses and scrolls then do not reach ImGui (`engine::imgui_layer`), or a shot would click whatever panel lies under
  it; Shift+F5 stops the game and gives the cursor back, Shift+F1 gives it back while the game goes on (below). In
  `CAPTURED` the cursor shows, so a click on another panel, or on Pause or Stop, still works for the editor too, and
  gives the cursor back as before.
  The game shares the editor's window, so a cursor mode it sets (`input_set_cursor_mode`: hidden, captured, disabled) holds for the
  editor too: `game_panel::update()` sets it back to `NORMAL`, the editor's, when play leaves `PLAYING` (stop,
  pause) and when the game stops getting the panel's input (another panel takes the focus, the panel is hidden),
  then skips the next mouse delta. Only at that change, not every frame, so a game that sets its mode in every
  update is not switched back and forth. The mode of a game that held the mouse is kept (below).
- **Release Mouse And F5 (amended 2026-12-25 and 2026-12-29).** Shift+F1 or Play > Release Mouse gives
  the editor back a mouse held by a running game. `application::release_game_cursor` puts the window in
  `NORMAL` and keeps the game's requested mode. Calls to `set_game_cursor_mode` then replace that request
  without changing the window. A game reading its mode gets the request.
  Until a held mouse is given back, the picture accepts no new mouse press for gameplay. Key and button
  releases still clear held input. The same keyboard rule applies here. A fresh click
  on the playing picture restores the latest requested mode. Releasing a button already down at Shift+F1
  cannot do this. The return click belongs to the editor. The next mouse delta is skipped. If the mode
  permits physical positions and the frame loop has one, the router and input state receive that position
  before the next click. Pause keeps the mode too. Even after a Step runs a script that requests another
  mode, the editor retains the mouse. When the panel simply loses focus, the picture can still receive
  hover while waiting for a return click, and that click reaches the game. Stop drops the saved mode and
  restores `NORMAL`.
  A game that merely hides a free pointer (`HIDDEN`) can regain that mode on fresh Game focus or a click.
  That click reaches the game. Shift+F1 shows a hidden pointer too, until then. Only `CAPTURED` and
  `DISABLED` count as holding the mouse for Play > Release Mouse and F5.
  F5 plays, pauses, and resumes. When Game owns the keyboard and holds the cursor, plain F5 belongs to
  the game. `editor_layer` records that decision on the press. Shift+F1 and Shift+F5 stay with the editor.
  `imgui_layer::set_key_claim` reserves those presses and repeats while releases clear held input.
- **The game's screen (#329).** Every frame the panel is open, also while editing and behind another tab, it hands the
  application the picture's rectangle in window coordinates and its size in pixels (`application::set_game_picture`,
  `06_engine_loop.md` 4.2). Scripts (`Screen`, `Input.MousePosition`), camera picking, the game UI and debug text all
  measure in it, so a point under the cursor is the same pixel to each, and the first frame of a game already has the
  size it is shown at. A resize changes the scale alone for a fixed pixel preview. A closed panel's last
  picture stays the screen; until the panel was open once, the screen is the editor's window. `Input.Inject.MouseMove`
  takes the same coordinates as `Input.MousePosition`, the protocol's `input.inject` those of the window. Before #329
  scripts got the whole editor window, and picking under the cursor missed.
- **Game previews (#330).** Free Aspect takes the panel's framebuffer size. A ratio takes the largest rectangle of
  that shape in the panel. Pixel sizes and devices keep their own resolution and scale to fit. This gives the
  simulated window for #329. The two fits share one rectangle for pointer routing, bars, and the picture.
- **Aspect ratio (#329).** The panel reads the edited project's `window.aspect_ratio` every frame and frames its
  picture with `engine::framed_picture` inside the simulated window: the target, the picture's rectangle, the
  game's screen and the GAME surface are the picture's. The bars are a second `kit::picture` under it, black, an input
  surface of their own. While playing, the mouse is the game's over them too: the panel says so with the picture it
  hands over (`game_picture::framed`), and the frame loop's one rule for both hosts passes moves and releases and
  drops presses and scrolls, unless the game holds the cursor (`06_engine_loop.md`). A press there still focuses the
  panel. The play border stays at the panel's edge. The Scene panel's frame of an orthographic game camera takes the
  ratio in place of the window's shape, and `view.screenshot`'s `game` view is placed in the requested size with
  `CLEAR_TARGET`, bars included. With `"fill"` all of this is as it was. A headless editor has no Game panel, so it
  gives the application the ratio every frame (`set_game_aspect_ratio`), and its game's screen is the framed part of
  the null window. A `game` screenshot of the game UI alone (no enabled camera) has the picture's size, no bars.
- **Game UI surface (as built, U0, LD4 as amended; 19_ui_system.md 6.5, 14.8).** While a game runs, PLAYING or
  PAUSED, every frame the panel draws it hands the application the game UI's GAME surface
  (`application::set_game_ui_surface`, `06_engine_loop.md` 4.2): PICTURE, the picture's rectangle in window
  coordinates mapped onto the pixels of the target drawn this frame (`make_game_ui_surface`), which has the
  picture's size every frame, a splitter drag included (amended 2026-12-17). Paused, the game UI still draws and protocol input still
  reaches it; a person's input reaches the game only while PLAYING (Input, above). Otherwise the surface is HIDDEN
  (`game_ui_surface::hidden()`, empty): `update()` sets it while editing and when the panel was not drawn since the
  last update (hidden or closed, so one frame later), and a panel with no area hands it over at once. A headless
  editor has no Game panel, so its surface stays WINDOW.
- **Scene panel.** The tools (operation, space, snap) moved to the toolbar, which drives `viewport_panel::gizmo()`;
  W / E / R stay with the panel while it is focused or hovered, no text field has the keyboard and no gizmo drag is
  open. A drag keeps the operation it began with (`gizmo_controller::active_operation()`; a tool chosen meanwhile
  applies from the next drag), since ImGuizmo ends a drag only in the handler of its own operation. Its overlay toolbar
  holds 2D / 3D, Focus and Grid / Bounds / Physics over the top left of the picture. A gizmo drag ends, with its undo
  transaction, in `update()` when the panel's window was not drawn in the last frame (a tab switched away, a closed
  panel); `gizmo_controller::end_drag` then ignores the gizmo until the left button is released. While the cursor is
  over a gizmo handle the panel submits no input surface there: ImGuizmo starts a drag only on a frame with no
  hovered ImGui item, so before this no gizmo drag could start from the mouse. The wheel, F and right or middle drags
  still work over a handle (ImGuizmo uses the left button only): a camera drag is the panel's from its press over the
  picture to its release, wherever the cursor goes. The overlay toolbar later became the kit's options strip above the
  picture (04b 3.16.3); since 2026-12-09 (editor UX round 2, #249) its controls are icons and Q picks Select as well
  (the 2026-12-09 list below).
- **Project Settings.** The window shows the project file in pages. A row sends the changed member through
  `project.set_settings` as a merge patch. The parser checks the result before saving. Undo restores the earlier bytes
  if the file is unchanged, and keeps changes to other settings if somebody edited it meanwhile (4.4).
  The project folder, `schema_version`, `engine_version`, `assets_root`, `cooked_root`, and `cooked` are read-only.
  A nested object such as `ui.text` has a row per member. Three numbers such as `physics.gravity` make a vector field.
  The lists below have their own controls. With the renderer, each group of `rendering.defaults` has a row per field.
  Edits apply live and "Use engine default" in a row's menu removes that key.
  A row's tooltip says what the setting does and its menu offers Copy Name in Project File (#328, 04b 3.16.12).
  The editor's graphics backend and GPU validation belong to the Graphics page in Preferences. The project's
  anti-aliasing rows read "Post" and "FXAA subpixel". FXAA subpixel is a number field. A row's label is one line
  here and in the Inspector, the Themes panel, and the Profiler. A label too long for its slot
  ends in "…" after the last character that fits, and shows whole in place while the pointer rests on it (since
  2026-12-25, #399, cut at a character since 2026-12-27; 04b 3.16.12). The MSAA choice greys the counts this machine
  cannot render (`renderer::supported_msaa_sample_counts`; Off alone while `editor_context::renderer()` is null), and
  while any is greyed the row's tooltip adds `project_settings_panel::MSAA_LIMIT_HINT`: an author on a weaker GPU sets a
  higher count in the project file by hand, which `project.set_settings` accepts. A count already in the file
  still shows as the value. The problems the lenient load found in the file's defaults show under their rows until
  fixed, and each is fixed on its own while the others stay, since `project.set_settings` never fails worse (4.4). Text
  and number fields send on commit, check boxes and choices at once. The engine applies most settings when the project
  opens next; the panel says so. A value the project would not open with, or that leaves the game without sound, is
  refused under its row (since 2026-12-25, #405; 4.4). `rendering.enabled` is about the exported game: an editor with a
  window draws whatever it says, and only `--no-render` turns that off (#406).
  **Object layers, collision layers, and sound groups (added 2026-12-27, #456; `core/project_lists`,
  `ui/panels/project_list_sections`).** The three lists have sections of their own: names, for collision layers also the
  table of which layers collide, for sound groups the parent and the volume. They are edited as one draft, with Undo,
  Revert, and Apply, since one change can touch all of a list; Apply sends `project.set_settings`, and first asks when
  the change touches the open scene or a name that scripts, scenes, or prefabs may still use. A layer keeps its number
  when its name is cleared, because files store the number. While playing the lists are read only.

As built (2026-12-09, editor UX round 2, #249), the shell and the Scene view now:

- **Saved Step.** The first Hierarchy row carries the unsaved dot (`hierarchy_panel::UNSAVED_KEY`).
  A completed Undo or Redo clears the mark at the saved step. The scene and each prefab draft
  keep separate save points. A new edit that replaces a saved redo entry cannot restore that
  save point just by reaching the same number of steps.
- **Toolbar** (`toolbar_panel`). Left to right: the tools Select, Move, Rotate and Scale (Select draws no handles; a
  click picks in every tool, and since 2026-12-25 a drag with Select draws a box, 3.8); the space toggle, one icon
  button that is never lit (`space.global` in global space, `space.local` in local space; a click switches), where Pivot
  was; Snap (the magnet, lit while on) joined to its step field, which edits the current tool's step and is disabled
  while snapping is off; a spacer; Play/Pause, Stop and Step; a spacer; and the Layout dropdown, which names the layout
  in use and whose menu holds the default, a person's own layouts, Save Current Layout..., and Reset Layout (below).
  Play/Pause is one toggle: Play while editing (F5), Pause while playing, lit in the play tone while paused, when a
  click resumes. Step pauses a running game first, then steps one fixed update. The universal gizmo
  (`gizmo_operation::UNIVERSAL`, the former All tool) is reachable from code only. There is no state text, no undo or
  redo button, and no Persist control.
- **Status bar** (`status_bar`). The AI port segment leads, with its dot, only while a transport is open: "AI port
  47820" while the TCP port listens, "AI stdio" for a stdio agent without it, then ", 1 client" or ", N clients"
  (`protocol_server::agent_count`). While files wait for the import that the start put off, their count follows:
  "Importing 1220 of 3400", and ": city.fbx (240 MB)" before a large one (added 2026-12-24, code sweep F732). The Assets
  panel gives such a file the status "Waiting to import" and dims its tile. The build segment (configuration, backend
  and GPU adapter) and the fps segment (fps and frame time over the last 60 frames, monospace) trail. There is no AI
  state ("Ready", "Connected"), no scene or unsaved text and no pins.
- **Scene view** (`viewport_panel`). The options strip is icon controls, each named in its tooltip, but the first, which
  says 2D or 3D, the view it is in (amended 2026-12-23, #350): the 2D and Orthographic toggles (`view.set_mode`;
  `view.set_camera` for the 3D camera's projection), the Shaded button with its dropdown arrow, whose menu chooses Lit
  or Ambient occlusion (`view.set_debug_view`) and which shows `view.shading.occlusion` in the accent tone while Ambient
  occlusion is on (`view.shading` otherwise), then in 3D the right-aligned fly speed just before Grid. Its
  `view.fly_speed` icon goes first as space runs out, then its number. The last controls are the Grid,
  Bounds, Physics, Icons, Gizmos, and Info toggles of the flags `view.debug_draw` sets and reports. F focuses
  (`view.focus`) and has no button. Grid, Icons, and Gizmos are on by default; Bounds, Physics, and Info (the stats card
  and the cursor chip) are off. The Shaded menu's **Match game exposure** (added 2026-12-26, #435) draws the lit 3D view
  with the exposure the game's camera has, so the scene is as bright here as in the game; when that camera's post
  processing is off, the view draws without it too. It is a user setting, on at first. The flags are editor context
  state, held in memory only and never saved. One line of the card shows with Info off as well: while Bounds or Physics
  leaves shapes out ("some bounds left out", "some colliders left out", or both), that line alone, so a missing shape is
  never silent. The game camera's frame label is the camera's name alone (its
  short guid when it has no name). It rests just above the left end of the frame's own top edge, however the view
  turns the frame, and inside the frame where there is no room above. There is no play banner: while playing or paused the play outline (the `play` role, 2
  px at 100 %) frames the picture, drawn last, over the picture, the marks, the gizmo and every overlay; popups and
  tooltips stay above it. Q, W, E and R pick Select, Move, Rotate and Scale while the panel is focused or hovered.

  **View Options** (#505) opens from the triangle outside the axis disc at bottom right. In 3D a ball turns
  about the view target. The centre dot reverses the view about world up, or screen right at either pole.
  **Smooth View Change** eases the turn over 0.3 s. A new click starts at the reached pose. Manual navigation,
  a scene change and `view.set_camera` cancel it. **Ortho on Axis Select** matches the focal height at the end.
  Only a projection changed automatically returns to perspective on manual rotation. Both switches start on.
  They and **Field of View** (the view's vertical angle) stand under the heading **Scene View**, dimmed in 2D.
  None of them touches a camera of the scene.

  F and `view.focus` set a persistent point. An axis click replaces it and changing scenes clears it.
  In 3D Alt with either left or right drag orbits that point if it is in view at the press, otherwise the point
  ahead. Releasing Alt keeps the drag. A right orbit never starts a flight or a context menu.

  **Same Size at Any Distance** starts on with a 24 px mark. Off, the world diameter is 0.5 m at 100% and the
  projected size is capped at 64 px. Below 4 px omit that mark from drawing and picking. **Icon Size** scales
  either diameter from 25% to 300%. Both settings and the two axis switches follow the person across projects.
  Icon hits use the drawn size. All box styles accept shown icon centres. A selection or preview rings the disc
  in the accent. With Icons off only the ring remains. A pick-only box never supplies a selection outline.
- **Assets** (`asset_browser_panel`; amended 2026-12-23, #183). List and Tiles in the tool strip switch how the open
  folder is shown, kept per user as `assetsView` (3.15), the list at first. Both show the same rows: selection, opening,
  menu, tooltip and filter are shared, and a switch brings the selected asset into view, or goes to the top without one.
  A tile shows its file type by a filled icon and a colour band (`look_of_asset`, `panels/asset_tile.h`) and its name
  without the ending; a file with the general icon keeps it. A folder has no band. In the tree, the list and the tiles
  its icon is filled when an asset lies in it or below it, and an outline otherwise. An asset whose file is gone does
  not count: its row stays, and its folder shows as empty (amended 2026-12-24, #382). It has no row while another asset
  has its path and its file is there; rows, tiles and the selection go by the asset's uuid, since two assets whose files
  are gone may have one path (amended 2026-12-26, #415). An asset with a problem (any status
  but `OK` and `NO_IMPORTER`) is dimmed and marked with `asset.problem`, and its tooltip begins with the status. While a
  filter is typed, a second line names the folder below the open one. The filter's field narrows from 200 px to 100 px
  before Import leaves a narrow strip. The Scene and Game tabs show no icon, as no other tab does (#350).
  **Rename, move, and duplicate** (added 2026-12-27, #458). A file or folder has Rename (F2), Cut, Duplicate, and Paste
  in its menu and on the usual keys, and a drag onto a folder moves what is selected. Everything goes through
  `asset.move` and `asset.duplicate`, only while editing. References follow by the asset's uuid. When a script names an
  old path, the panel lists the places, and the person says whether the scripts are rewritten with the move.
  **Properties** (added 2026-12-26, #425, #444; `panels/asset_properties_panel`). A tab beside the Inspector shows the
  selected asset's import settings, as `asset.importers` describes them, and a material's colours, values, and textures.
  Import settings are a draft until Apply, since applying cooks the asset again; a material's edit is `asset.set` at
  once. A material inside a model is read only and offers a copy beside the model.
  **Picking an asset** (added 2026-12-27, #487; `ui/asset_picker`). An asset slot opens a picker with a search field, as
  a list or, for a texture and the scene's sky, as pictures.
  **Collision of an imported model** (added 2026-12-26, #451). A model imported by a person for the first time gets the
  import option `collision: "exact"` in a build with physics, so its prefab has a collider; `asset.import` of a client
  does what its options say.
  **Pictures** (amended 2026-12-24, #183). A texture's tile shows the texture (`ui/asset_pictures`): a job reads one
  small level of the cooked file with `texture_asset::read_preview`, for the tiles on screen alone and two at a time,
  and the picture is uploaded under an id of its own, so the game's copy is not touched and the asset is never loaded.
  The type's icon stands in until `renderer::is_texture_ready`, and stays for an asset with a problem, one never
  imported, one whose smallest usable level is over 16 MiB, and one with no visible texel in the square shown. A read
  that fails for a reason that may pass is tried again after a second. At most 64 MiB and 512 pictures are kept: those
  shown longest ago go first, one on screen never does. A switch to the list gives them all back.
  **Dragging an asset into the scene** (amended 2026-12-25, #275; `ui/panels/asset_placement`). A row or a tile carries
  its asset's uuid, a folder nothing. Two places take it, the Scene panel's picture and the Hierarchy; the Game panel
  does not, and a slot in the Inspector takes an asset as its value (#417, above). A prefab is placed. A model places
  its prefab: the sibling stamped for it (13_scene.md 3.13), edited or not, else the only other prefab stamped for it,
  else one that `prefab.create` makes first. Several others and no sibling are refused, since the drag cannot say
  which one is meant.
  - *Scene, 3D*: the root's origin lands on the nearest mesh or sprite surface under the pointer, else on the plane
    y = 0, else in the plane through the orbit target that faces the camera. The boxes that select lights and cameras do
    not count. *2D*: x and y come from the pointer and the prefab keeps its z. With Snap on, the Move step
    applies, whichever tool is chosen: x and z are rounded in 3D and the height of the surface stays, so nothing floats
    above a floor or sinks into it, and x and y are rounded in 2D. The prefab's rotation and scale stay.
  - *Hierarchy*: on an entity's row the instance becomes its child; on the scene's row, below the rows, or when the
    filter matches nothing, a root. It keeps the prefab's own local transform.
  - *After it*: the new root is the selection. Creating the prefab, placing it and moving it are one undo entry,
    `Place '<path>'`, and a failure at any point takes all of it back, the new file included.
  - *Refusals* are a WARN in the Console: another kind of asset, a missing or failed one, no open scene, a sibling's
    name taken by a file of somebody else, a hierarchy deeper than 32 levels under the parent (the message names the
    prefab, the parent and the limit).
  - *While playing* a prefab is placed into the running game and goes at Stop. A model needs a prefab that exists,
    since `prefab.create` is an editing command (D21).
  - *While files are imported* the drop waits for the asset and its dependencies (3.2) and keeps its point or parent. It
    is dropped with a message when another scene was opened or play changed.

  **Create prefab** in a model's menu sends `prefab.create {asset}`. It is disabled while playing and for a model with a
  problem.
  **Music and sounds** (amended 2026-12-24, #383). The Type column and the tile's icon say which an audio clip is
  (`ui/clip_kinds`): the clip's import setting `kind` where a person chose, else music for a streamed clip and sound for
  any other, which a job reads from the cooked file's header. Nothing is written for a clip without a choice. Change to
  music and Change to sound in a clip's menu send `asset.import` in place with `options {kind}`, one undo step.

As built (2026-12-28), what the first games asked for:

- **A person's own layouts** (#491; `ui/own_layouts`). Save Current Layout... keeps the arrangement of the dock, the
  open panels and the floating windows under a name, in `layouts.json` in the user configuration folder, so every
  project can use it. The Layout dropdown lists them; the arrow beside one offers Update to Current, Rename..., and
  Remove. The project's layout file remembers which one is in use by its id. Removing the one in use leaves the panels
  where they are, a panel that no longer exists is skipped, and a layout that cannot be used gives the default. A
  `layouts.json` that is damaged, too large, or changed by another editor meanwhile is never written over: saving is off
  and says why.
- **Game** (#489). Show on Play, in the panel's tab row and tab menu, brings the panel to the front when play starts. It
  waits for an open popup and for a text field that has the keyboard. On at first, kept per user. On Stop (#504)
  the displaced tab returns unless someone switched tabs in that group, moved or closed either panel, or changed
  layouts. The return waits for any open popup to close. Another group with the keyboard keeps it.
  The preview dropdown to the left of Show on Play and Game Preview in the tab menu open the same choices.
  Free Aspect, Ratios, Pixel Sizes, Apple, Android, and Custom scroll together. Customise... stays visible
  below the scrolling choices.
  Customise Previews expands one device group (Apple or Android) at a time above Custom. Each model has independent
  Portrait and Landscape ticks. The full model and orientation identify each choice even when dimensions coincide.
- **Console** (#489). Levels is a list of check boxes, Info and above at first. Group duplicates, on at first, shows
  equal lines as one with a count, at the place of the latest. Both are kept per user; the category filter is not.
  A click selects a row and Ctrl+C copies its message. A double click leads to what the message is about (#554,
  `core/message_target`): its subject first, then an object its text names by number and name ("entity 2:1
  (Sphere)"), then a file or folder it names by path. An object is selected and framed in the Scene view, a file shown
  in Assets, and neither is an Undo step. The number in a text is good until the scene is built anew; after that the
  name finds the object if only one has it. A row whose object or file is gone says so at its end until the next
  click. Over an open prefab, a scene's object waits for Back.
- **AI Session** (#498; `panels/session_actions`). One row for each request with its time, what it does, to what, and
  how it ended. A row opens to the command and its reply as JSON, each with Copy, and a batch to its commands. The
  newest 500 are kept. The footer says whether the server runs, its port, and the number of agents.
- **Several objects in the Inspector** (#461). It shows the components and scripts that every selected object has, in
  the order of the last one selected, and an edit goes to all of them as one `component.set_many` and one Undo step.
  What some objects lack is hidden and counted in a line below, so everything on screen changes every object. Two
  scripts are the same when they have the same class and the same turn on their object, the first with the first;
  their places may differ. A dash marks a difference, for a vector per axis. An edit changes only the members a person
  changed. A typed text gives each object what it would give with only that object selected, so `— + 5` adds 5 to each
  own value (04b 3.16.4), and when one object refuses it, none is changed. A value that the script of one object could
  not read is refused too. Lists that differ show one dash that takes no edit; Reset and Paste still replace the whole
  list. In Edit a script's field without a value of its own goes on following the code unless it is edited, and Reset
  takes the own value away. During Play Reset writes the code's value, and values are compared every 15 frames, more
  rarely from 250 objects on (15 frames more for each 250), and after each step of a paused game. Rename, pins, Copy,
  Add Component, and the prefab actions need one object.
- **Scene settings** (#493). The Inspector shows the scene's own settings while the scene's row is selected in the
  Hierarchy: the sky's picture, brightness, and rotation (the scene's `environment` component, whose entity is made at
  the first edit when there is none) and the gravity, which may follow the project's (`scene.set_settings`).
- **Export** (#315, #449, #460). The window takes the folder, the game's name, the graphics choice, whether the export
  goes into a subfolder with the time in its name, and Check Game Startup, on at first and kept per user. While an
  export runs it shows its steps with the log of each, also for an export that a client started. When the finished game
  did not start, the person whose export it is may keep it or discard it (`engine::export_review`,
  `editor_context::set_export_review`); a client gets the error with `startupCheck` and the earlier game stays (4.4).
- **Prompts** (`conjure/editor/ui/prompt.h`). Every question of the editor is one class, `prompt`: a title, an icon,
  lines of text with asset names, fields, and up to three buttons. Enter presses the main button and Escape the one that
  changes nothing; a button that destroys something takes a click. `editor_workspace::show(prompt)` puts one up from any
  panel, one after another when several wait.

### 3.15 Themes

A theme file (`<name>.conjure-theme.json`, UTF-8, schema-validated like command arguments):

```json
{
  "schema_version": 1,
  "name": "Deep Ocean",
  "base": "dark",
  "colours": {
    "panel": "#0b1a24", "head": "#10283a", "sunken": "#071219", "tabbar": "#06141d", "menu": "#06141d",
    "line": "#163447", "line2": "#040c12", "control": "#0f2636", "controlLine": "#1e4258",
    "text": "#c4e3ef", "strong": "#e8f7fc", "muted": "#7fa9bc", "faint": "#5a7f90",
    "accent": "#2fd0e0", "accentSoft": "#0e4b5c", "accentText": "#e3fcff",
    "play": "#ff9a6b", "playSoft": "#4a2618", "playText": "#ffc2a3",
    "persist": "#a6f06a", "persistSoft": "#21401a",
    "prefab": "#5cc8ff", "script": "#b39cff", "warning": "#ffb347", "error": "#ff6b6b"
  },
  "chrome": {
    "title":   {"linear": {"angle": 90, "stops": [["#03101a", 0], ["#062638", 0.5], ["#03101a", 1]]}},
    "toolbar": {"linear": {"angle": 180, "stops": [["#0d2533", 0], ["#0a1d29", 1]]}},
    "status":  {"linear": {"angle": 90, "stops": [["#063b4f", 0], ["#0c6f86", 0.45], ["#14a3b3", 0.75], ["#0b5a6e", 1]]},
                "text": "#eafcff"},
    "viewportBackdrop": {"radial": {"centre": [0.5, 0.3], "stops": [["#10403a", 0], ["#0a2232", 0.55], ["#06131c", 1]]}},
    "grid": "#78dcff10", "gridMajor": "#78dcff21"
  },
  "fonts": {"ui": "Inter", "mono": "Fira Code", "size": 13},
  "metrics": {"rounding": 5, "density": "comfortable"}
}
```

Rules:

- **Roles, not widgets.** Colours name meanings (`accent`, `play`, `persist`, `prefab`), and the editor maps them
  onto every `ImGuiCol_*` and onto its own drawing (gizmo outlines, play-mode border, persist pins, status bar).
  A theme cannot restyle one widget; that keeps every theme complete and every new widget themed for free.
- **Gradients only on chrome**: the title area, toolbar, status bar and the viewport backdrop. Panels, fields,
  lists and text backgrounds are flat so values stay readable. Linear gradients take 2 to 4 stops, radial 2 to 3;
  they are drawn with `ImDrawList` multi-colour rectangles, one strip per stop pair.
- **The scene is never themed.** `viewportBackdrop` is used only where the scene draws nothing: an editing view of a
  scene with no environment and no camera clear colour. The 2D grid and gizmo outline colours come from the theme;
  game pixels do not.
- **Validation** on load and save, reported per rule, a failing theme is refused (built-ins must pass in CI):
  `text`, `strong` and `muted` reach 4.5:1 contrast on `panel`, `head` and `sunken`; `faint` reaches 3:1;
  `accentText` on `accentSoft`, `playText` on `playSoft`, `chrome.status.text` on every status stop reach 4.5:1;
  `accent`, `play` and `persist` differ from each other by at least 20 in CIEDE2000 **and** in lightness by at
  least 8, so meaning never rests on hue alone. Missing roles fall back to the `base` theme's value.
- **Fonts**: Inter (UI) and JetBrains Mono (numbers, logs, paths) ship with the editor under the SIL Open Font
  Licence 1.1, with the licence text added to the third-party notices (when the fonts are added: a
  `conjure_third_party_notice()` with `SCOPE EDITOR` beside their pin, or with the OFL text under
  `third_party/licenses/` if nothing is fetched; 06 D15). A theme may name any font the font cache can load; unknown
  fonts fall back with one warning. Superseded in part by 3.16.2 (D28): the code font defaults to Fira Code for its
  ligatures, JetBrains Mono stays shipped and selectable, and all three families are pinned build-time downloads.

Built-in themes, compiled into `conjure_editor_core` as embedded JSON (as built: the protocol and the headless editor
need them; see below): **Midnight** (default), **Autumn**, **Deep Ocean**, **Aurora**, **Synthwave**, **High
contrast**. A light **Daylight** theme is owed before 1.0 for bright rooms
and projectors.

As built (2026-12-09, editor UX round 2, #249): 15 built-in themes, in the order of `builtin_themes()` (`theme.h`):
Midnight (first, the default and the `"dark"` base) and the five other originals above, then nine simple dark
variations of Midnight, each with its own accent: **Emerald**, **Citrine**, **Amethyst**, **Ruby**, **Tangerine**,
**Teal**, **Rose**, **Sky** and **Graphite**. Each variation is a file in `engine/src/editor/core/themes/` with base
`"dark"`, Midnight's fonts and metrics, its panel colours tinted towards its hue, its accent colours in that hue and
flat chrome; each passes `validate_theme`. Emerald, Teal, Rose and Graphite carry a `controlLine` 3 lighter in each
channel than first authored, so the disabled edge the kit derives from it stays distinct from both `controlLine` and
`control`, as Midnight's does. The pixel goldens and the structural references cover the six originals only
(`kit_test::GOLDEN_THEMES`); every per-theme kit and panel sweep runs all 15. Daylight is still owed.

Customisation (the Theme editor, `ui/panels/theme_editor_panel`, opened from the Themes page in Preferences):
duplicate any theme, edit roles with colour pickers and gradient-stop editors while the whole editor previews
live, see validation results inline, then Save. User themes are written to `<user config>/themes/`; Import and
Export copy a single theme file so themes can be shared. Built-ins are read-only; editing one duplicates it. The
user configuration folder is `%APPDATA%/Conjure` on Windows, `$XDG_CONFIG_HOME/conjure` (default
`~/.config/conjure`) on Linux and `~/Library/Application Support/Conjure` on macOS; `platform` owes the
`user_config_directory()` that resolves it. The active theme and the recent-projects list are stored in
`<user config>/editor_settings.json`. Theme files are watched: saving one from an external text editor re-applies it.

As built (2026-11-16; additions to this design):

- `platform::user_config_directory()` (11_platform.md P16) resolves the folder; `APPDATA` unset falls back to
  `%USERPROFILE%/AppData/Roaming/Conjure`, a relative `XDG_CONFIG_HOME` is ignored as the XDG specification asks, and
  a missing `HOME` falls back to the user database. **`--user-config <dir>`** (`editor_options::userConfigDirectory`,
  read as UTF-8, made absolute against the working folder) overrides it for tests, agents and portable installs;
  every test that starts an editor passes a scratch folder (`editor_test::headless_editor`,
  `editor_test::scratch_editor_options`, the process tests' `run_editor`), so no test touches the user's real
  settings. A folder that cannot be resolved is one WARN and an empty folder: the settings and the recent projects
  then live in memory only.
- `editor_settings.json` is `{"schema_version": 1, "activeTheme": "Midnight", "recentProjects": [{"root", "name",
  "lastOpened"}]}`;
  roots are absolute, lexically normal, UTF-8 with forward slashes; the list is most recent first, deduplicated and
  capped at 10. Two roots are one project when they are spelled the same, or when they differ in ASCII letter case
  alone and the disk says they are one folder (a volume that ignores case); only that case looks at the disk, and
  only when a project is recorded, never when the file is read, so a root on a drive or share that is offline never
  stalls the editor. A link to a project folder is therefore a second entry. Missing members take their defaults and
  unknown members are kept when the file is saved. A file that is not JSON or holds a member of the wrong type or
  value is one WARN and the defaults; the next save first **copies the bytes it read to `editor_settings.json.bak`**
  (replacing an older backup), so a hand-edited file is never destroyed silently, even when two editors save over
  the same unusable file at once. A file that exists but cannot be read is not written over: the save fails.
- Several editors share the file, so every change is a read-modify-write at the moment it is made
  (`update_user_settings`), written atomically (`native_file_system::write_file_atomic`); two writes in the same
  instant can lose one change, never tear the file.
- `columnWidths` (amended 2026-12-23, #352) maps a key to a column width a person dragged, in pixels at 100 %:
  `"inspector:Transform"` for a section of a property grid (`<scope>:<width key>`), `"table:assets/Type"` for a table
  column (`<scope>/<header>`) and `"log:console/level"` for a log column. It is written when a drag is released and when
  a double click resets a column, which removes the key, never during a drag; each write is a read-modify-write of that
  key alone (`set_column_width` through `update_user_settings`), so several editors keep each other's widths. A failed
  write is one WARN per session, and the widths then last the session. A panel asks for a key once per window, the first
  frame it needs the width, so a width another editor drags shows here after a restart. An entry whose key is empty or
  longer than `MAX_COLUMN_WIDTH_KEY` (256 bytes), or whose width is not a finite number above 0 and at most
  `MAX_COLUMN_WIDTH` (4096), is dropped on its own without a message, and so is a `columnWidths` that is not an object:
  neither makes the file invalid. Headless, `--exec` and `--export` runs neither read nor write widths
  (`editor_application::keeps_column_widths`).
- `valueForms` (added 2026-12-26, #430) maps `"<component>.<field>"` to the form its value is shown in where a person
  chose one in the row's menu: `{"conjure.scene.local_transform.rotation": "quaternion"}`. Choosing the first form
  again removes the key (`set_value_form`). An entry whose key is empty or longer than `MAX_VALUE_FORM_KEY` (256 bytes)
  or whose form is no text of 1 to `MAX_VALUE_FORM` (64) bytes is dropped on its own; a form this version does not know
  shows the first one. Written, like the widths, at the choice and by the same runs.
- `assetsView` (amended 2026-12-23, #183) is the Assets panel's view, `"list"` or `"tiles"`. A member that names no view
  gives the list and does not make the file invalid. A click on List or Tiles writes that key alone; the member is in
  the file once a person has chosen the tiles. Runs that write no widths write no view.
- `scaleLock` (added 2027-01-03, #553) keeps the proportions of a scale (3.9). It is `false` at first, in the file only
  once a person has pressed the lock, and written at the press.
- `boxSelection` (added 2026-12-25, #381) is what a box drawn in the Scene view selects (3.8): `"encompass"`, the
  default, `"origin"`, or `"intersect"`. The Scene View page in Preferences offers the three and sends the choice
  through `editor.preferences.set`. A member that names no style gives Encompass and does not make the file invalid. The
  member is in the file once another style has been chosen.
- `preciseIntersect` defaults to `false`. Only Intersect uses the flag. `editor.preferences.set` can change it
  independently of the style. The file keeps it once enabled.
- `rotationForm` (`"angles"` or `"quaternion"`) and `colourForm` (`"rgba"`, `"rgba255"`, `"hsva"`, `"hex"` or
  `"integer"`; added 2026-12-27, #499) are the forms of the rows without a `valueForms` entry of their own, set in
  Preferences under Inspector through `editor.preferences.set`; the first of each is the default.
- `consoleLevels`, a mask of log levels, and `groupDuplicates`, `showOnPlay`, `checkGameStartup`, and
  `matchGameExposure`, all four on at first (added 2026-12-27), keep the choices of the Console, the Game panel, the
  Export window, and the Scene view's Shaded menu (3.14). A click writes its own key alone, by the same runs as the
  widths.
- `recompileScriptsAfterUi`, on at first (added 2026-12-31, #511), keeps the checkbox under Generate UI in Project
  Settings. The file holds it once it was turned off.
- `gamePreviews` stores `selected` (default `free`), `hidden` (initially `800x600`), and `custom`. Custom and
  built-in sizes use unique names. Hiding or deleting the selection returns to Free Aspect. Save checks the list
  against the latest file before replacing it. A failed write keeps the session rows and retries against the
  original list. On a conflict the editor adopts the saved list and keeps its local selection if still visible.
  Saving other preferences leaves an unchanged preview list intact, including any unknown entries.
- `graphicsBackend` (default `"auto"`) and `gpuValidation` (default `"off"`) are per user and take effect on the
  next editor start or project open. The Graphics page in Preferences sets them.
- The settings are loaded when `editor_application` creates the `editor_context` (before the UI layer is created,
  after the context's console sink exists) and survive every `rebind`. A windowed editor run by a person (not
  `--headless`, `--exec` or `--export`; `editor_options::recordRecentProjects`, which is no flag, overrides the rule
  for embedders and tests) records the project it starts on and every project a successful `project.open` switches
  to, by the project's absolute `root_directory()`, and adopts the file's list while keeping its own theme; a
  `project.open` that fails and falls back records nothing, and scripted runs leave the list alone. Without a folder,
  or when the file cannot be written (one WARN), only the context's list gets the project.
- The UI reaches core through `editor_ui_host` (`request_layout_reset`, `request_theme_refresh`), which the UI layer
  registers on the context while attached; `rebind` forgets it. Commands that need the UI answer `NOT_AVAILABLE`
  while none is registered, which covers headless sessions and contexts without a UI layer alike.

As built, themes in `conjure_editor_core` (2026-11-17; decisions and deviations from the text above):

- **Where the built-ins live.** In `conjure_editor_core`, not `conjure_editor_ui`: `editor.theme.list/get` and the
  headless editor need them, `editor_ui` is optional (it needs the ImGui target), and 4.1 already put
  `builtin_themes()` in core. They are the files `engine/src/editor/core/themes/<slug>.conjure-theme.json`, the one
  copy of their values; `core/themes/embed_builtin_themes.cmake` writes them as byte arrays into
  `builtin_theme_data.cpp` in the build tree at build time, so no generated or duplicated copy is checked in and
  none can go stale. Each built-in file lists every member (parsed strictly); Midnight comes first and is the
  `"dark"` base.
- **File format details.** A chrome fill is a colour string, `{"flat": colour}`, `{"linear": {"angle", "stops"}}`
  (CSS degrees, default 180) or `{"radial": {"centre": [x, y], "stops"}}` (default centre `[0.5, 0.5]`); the status
  fill's object may carry `"text"` (`{"text"}` alone changes only the text), and a colour string for it keeps the
  base's status text; `serialise_theme` always writes it as an object with its text, as every built-in file gives
  it. Only `"name"` is required; `"schema_version"` may be left out (it must be 1 when given); `"base"` is `"dark"`
  or the name of a built-in theme (any letter case). Members the format does not know are refused rather than
  ignored, so a misspelt role is reported instead of silently falling back. `parse_theme` reports every problem by
  its member path (`chrome.status.linear.stops[2]`) and returns a complete theme regardless (a member that fails
  keeps the base's value); a theme with problems is never applied. `serialise_theme` writes every member (a saved
  file never depends on its base), whole numbers as integers and fractions as their shortest f32 spelling.
- **Colours and the rules.** Colours are display-referred sRGB, `#rrggbb` or `#rrggbbaa` (alpha last as in CSS,
  read component by component, never as a packed integer). Every colour a contrast or difference rule reads
  (`panel`, `head`, `sunken`, `text`, `strong`, `muted`, `faint`, `accent`, `accentSoft`, `accentText`, `play`,
  `playSoft`, `playText`, `persist`, the status text and every status colour) must be opaque (rule `ALPHA`):
  contrast between translucent colours depends on what lies beneath them. `grid`, `gridMajor` and the roles no rule
  reads may be translucent. Contrast is WCAG 2 (sRGB knee 0.04045; no 8-bit value lies between it and WCAG's
  0.03928, so the results are identical), CIELAB uses the D65 white (0.95047, 1, 1.08883) and the exact CIE
  constants, CIEDE2000 follows Sharma, Wu and Dalal (2005) and reproduces their 34 test pairs. Further rules, not in
  the text above: gradient positions run from 0 to 1 in ascending order (equal neighbours allowed, a hard edge), a
  radial centre lies inside the area, a name is 1 to 64 bytes of UTF-8 without control characters or surrounding
  spaces, font families are not empty, the font size is 8 to 32 pixels, the rounding 0 to 12 pixels and the
  density one of `"compact"`, `"comfortable"`, `"spacious"`. Every problem carries its rule (`theme_rule`).
- **The built-in palettes** are those of the owner-approved mockup, except that the mockup palettes broke this
  section's own rules, and the document wins: each failing colour got the smallest change of CIELAB lightness alone
  (hue and chroma kept) that passes, leaving margins of at least 20.15 in CIEDE2000, 8.15 in lightness and 4.6:1 in
  status contrast. The nudged values: Midnight `persist` `#3fd0b0` -> `#4fddbc`; Autumn `play` `#f2c14e` ->
  `#fdcb57`, `persist` `#9fd36a` -> `#95c961`, status stops `#b5541c` -> `#b3531b` and `#c7782a` -> `#a65c09`; Deep
  Ocean `play` `#ff9a6b` -> `#f08d5e`, status stop `#14a3b3` -> `#047d8a`; Aurora `persist` `#43e3a1` -> `#57f3b0`,
  status stops `#0f8f6b` -> `#038563`, `#5a6cf0` -> `#5468eb`, `#9b5bf0` -> `#9152e6`, `#c24bd6` -> `#b63fcb`;
  Synthwave `persist` `#3ee8d1` -> `#1dd7c0`, status stops `#e0367a` -> `#d2256f`, `#ff8a3d` -> `#b85200`; High
  contrast `play` `#ff9d2e` -> `#fd9c2c`, `persist` `#00f0ff` -> `#0cdfed`. Two mockup effects the format cannot
  hold were reduced: Aurora's five-stop status bar loses its 0.25 stop (linear takes at most 4), and its two
  layered backdrop glows become the violet one (`#302b4a` at 0, `#15171d` at 0.5, centre `[0.85, 0.1]`). Midnight's
  accent stays `#4c8dff`, the brand blue of the editor icon. `warning` `#ffb347` and `error` `#ff6b6b` are this
  section's values in every built-in (the mockup has neither).
- **The library** (`theme_library.h`, owned by `editor_context`, surviving `rebind`) lists the built-ins and the
  files of `<user config>/themes`. A user file that cannot be read, parsed or validated, or that takes the name of
  a built-in or of an earlier file (names compare without ASCII case), is listed with its problems and never
  applied. The active theme is the requested one (`activeTheme`) when it is valid; a theme that was showing and
  whose file turned invalid (a half-typed edit) keeps its last valid version until the file is fixed (a file that no
  longer parses is known by its file name, since it is listed under its stem); otherwise
  Midnight with one WARN, given once per distinct fallback, the settings file left as it is. `revision()` counts the
  changes of the active theme; `editor_context::sync_themes()` emits `theme.changed {active}` and calls
  `editor_ui_host::request_theme_refresh()` whenever it moved, and only then.
- **The watch** is a main-thread poll, no job and no watcher thread: `editor_context::tick()` lists the folder every
  `THEME_WATCH_INTERVAL_TICKS` (30) ticks and reloads the user themes when a theme file appeared, vanished or
  changed its size or write time (`rescan_themes()` runs it on demand; the tests drive it with explicit write times
  and pumped frames).
- **Saving** writes `<slug>.conjure-theme.json` atomically (`write_file_atomic`): lower-case ASCII letters and
  digits, other runs as one `-`, at most 48 characters, `theme` when nothing is left, `-theme` appended to a Windows
  device name; a theme of the same name keeps its file (the file that gives that name: a file that cannot be read
  or parsed or gives no name is listed under its stem and never replaced), another name that gives a taken file name
  gets `-2`, `-3`, .... `resolve_theme_fonts(theme, available)` is the core half of the font rule: the UI passes
  the families it can load and gets each named family, else the shipped default, else its first family, else its
  built-in font, with one WARN naming every replacement.

As built, themes in `conjure_editor_ui` (2026-11-17; decisions and deviations from the text above):

- **The applier (deviation in shape).** 4.2's `apply_theme(const theme &)` and `draw_gradient(...)` became
  `apply_theme_style(theme, ImGuiStyle &)`, `apply_gizmo_style(roles, gizmo_highlight)`, `fill_theme_rect` and
  `draw_play_border` (free functions over forward-declared ImGui types, no ImGui include) and a `theme_applier` class,
  which `editor_layer` owns. It applies the colours, metrics and fonts when the layer attaches with an ImGui context
  (a `project.open` restart brings a new context and a new layer); before the workspace draws each frame, the colours
  and metrics again when a refresh was requested, the library's `revision()` moved, the preview changed or the context
  is another one (an `ImGuiContextHook` of type `Shutdown` tells it a context is gone); at `on_frame_end`, the fonts,
  only when the shown theme's fonts differ from the loaded ones, followed by `imgui_renderer::invalidate_font_atlas()`
  (ImGui's own `Build()` also clears the atlas's texture id; each call is counted, `font_atlas_invalidations()`, so a
  test checks it). Every application sets `renderer::set_back_buffer_clear` to the panel colour.
- **Roles onto ImGui.** As first built, `theme_style_colours()` mapped every `ImGuiCol` of 1.91.9b (58 entries, in
  ImGui's order, a `static_assert` kept it complete) onto a role, optionally mixed towards a second role in sRGB and
  faded. The widget kit's stock colour table (`STOCK_COLOURS` in `engine/src/editor/kit/stock_style.cpp`, 04b 3.16.7
  item 2) has since replaced the function and its table; it is described in docs/handbook/editor/widget-kit.md
  ("The stock style, the canary, and the stock-item counter"). The rest of this bullet records the first mapping.
  `ChildBg`, `TableRowBg`, `BorderShadow` and `TabDimmedSelectedOverline`
  stay transparent; `PlotLinesHovered` is `error`, which is how the sentences under a field that went wrong
  (`support::problem_text`) take the error role without a colour of their own. ImGui draws every label in one `Text`
  colour and picks the background from a widget's state inside the widget, so no entry puts `text` on `accentSoft`
  (only `accentText` is checked against it; High contrast's white text met its yellow there): a stock button's hovered
  and held backgrounds and a stock row's look (`ButtonHovered`, `ButtonActive`, `Header`) are mixes of `control` or
  `head` towards `accentSoft` that stop where `text` would fall below 4.5:1 (`readable_mix`), `TabHovered` is the
  kit's `ghostHovered`, and a row's hovered and held looks (`HeaderHovered`, `HeaderActive`) are the kit's state steps
  from `Header`: hovered towards the text's side, held `SELECTED_HELD_MIX` away from it (04b 3.16.7). The selection
  look, `accentSoft` under `accentText` with the widget kit's selected hover and held steps (`selection_colours_of`
  through `kit::derive_state_steps`: hovered towards `accentText`'s side, held away from it, keeping it readable, 04b
  3.16.2 and 3.16.12), is pushed by `support::selection_scope` around the widgets the editor knows to be selected:
  selected rows, collapsing headers and, until phase 1 of the widget kit, the toolbar's active tool and space
  (the toolbar now draws kit toggles in `accentSoft` and `accentText`, 04b 3.16.11). The style is derived from a fresh
  `ImGuiStyle` every time: ImGui's default sizes scaled by `fonts.size` over 13 px (the editor's UI scale, as 3.14 had
  it), the window, frame and cell paddings, item spacings and indent times the density (compact 0.75, comfortable
  ImGui's own 1.0, spacious 1.5, rounded to whole pixels) and `metrics.rounding` (times the same scale) on every
  rounding field. Superseded by the widget kit (04b 3.16.7 as built): the table is now the kit's stock colour table,
  `kit::stock_colours()`, written by `kit::apply_stock_style`; `theme_style_colours()` is gone. The global style still
  takes `fonts.size / 13` only, never the kit's UI scale (04b 3.16.2 as built).
- **Gradients (deviation).** "One multi-colour rectangle per stop pair" holds only for angles that are multiples of
  90 degrees. A linear fill follows CSS at any angle: the gradient line through the centre, as long as the area's
  extent along it; the area is cut into one convex band per stretch between stops (and before the first and after the
  last, where the end colours hold), coloured per vertex, at most six vertices a band, one `PrimReserve` for all. A
  radial fill is CSS's farthest-corner ellipse at the centre: a fan to the first stop and one ring of 32 segments per
  further stop (a ring shared where the colour runs on, a second one at a hard edge), clipped to the area.
- **The editor's own drawing.** The menu bar is the title area (`chrome.title` over the flat `menu` colour), the toolbar
  strip takes `chrome.toolbar`, the status bar `chrome.status` and its text colour (until phase 1 of the widget kit also
  that colour faded for bars between segments; the kit's status strip has none, 04b 3.16.11). The Scene panel fills
  `viewportBackdrop` itself under its picture, whose transparent parts show it (also when there is no picture: the scene
  then draws nothing anywhere); the Game panel keeps black. The play-mode border is the `play` role, 2 px at 100 % UI
  scale, just inside the Scene and Game pictures while playing or paused (since 2026-12-09 the Scene view draws it
  last, over every overlay, 3.14). The console's lines lie on `sunken`; trace and debug draw in `muted`, info in
  `text`, warnings in `warning`, errors in `error`. The viewport's corner texts take `text` (90 % opaque) and `muted`.
  `grid` and `gridMajor` had no reader until the editor UX landing (code sweep F519). Nor had `script`, `playSoft` and
  `playText` until phase 1 of the widget kit: they stayed roles (decision), and `playText` on `playSoft` was checked
  all along. Since then the toolbar's Pause toggle (since 2026-12-09 the one Play/Pause toggle, 3.14) is drawn in
  `playSoft` and `playText` while paused, and the built-in icons `entity.script` and `component.script` paint
  `var(--script)` (04b 3.16.4 and 3.16.6). Since the landing the Scene panel's Grid draws its lines in `grid` and
  `gridMajor`, between the backdrop and the picture (04b 3.16.12); a screenshot of the "editor" camera shows neither
  the backdrop nor the Grid, only its own grey (3.10).
- **The gizmo (decision).** Handles under the cursor and a rotation in progress take a highlight role: `accent` while
  editing, `play` while playing or paused, `persist` when every dragged entity has an entity pin of its own (stopping
  keeps the drag); with a field, component or ancestor pin, which keeps what it covers at Stop, the handles stay in
  `play`. Idle lines take `muted` and `faint`, labels `strong` over `line2`. The axis colours (X red, Y green, Z blue,
  and their planes) keep ImGuizmo's values: they are the convention of every 3D tool, not a theme's. ImGuizmo
  keeps one state and one style per process, so `gizmo_controller` colours it before every draw and, in another ImGui
  context than last time, ends any interaction and clears the last frame's hover first (a drag left over from a
  context that died made the next context's first `Manipulate` report a manipulation).
- **Panels see the preview.** `support::shown_theme(context)` and `theme_roles(context)` read the attached
  `editor_layer`'s applier through the context's UI host (a const `editor_context::ui_host()` was added), so the
  preview reaches every panel's own drawing, not only ImGui's style.
- **Fonts (as built: bundled by the build).** No font file is in the repository: `third_party/CMakeLists.txt` downloads
  the official release archives of Inter 4.1, Fira Code 6.2 and JetBrains Mono 2.304, pinned by version and SHA-256, and
  copies the static Regular, Medium and SemiBold `.ttf` files of each into `<bin>/fonts` with the family's licence
  beside them (`LICENSE-<Family>.txt`: the archive's own licence file, as code sweep F200 ships notices; the Fira Code
  archive has none, so Fira Code's own `LICENSE` of the 6.2 tag is a pinned download too, 04b 3.16.2). The fonts are editor-only: a Distribution
  tree builds no editor and fetches none, and an export never copies `fonts/`. Every built-in theme names Inter and Fira
  Code (`DEFAULT_UI_FONT`, `DEFAULT_MONO_FONT`), JetBrains Mono stays selectable; the loader reads a family's Regular
  file (the other weights wait for the kit's type roles, 3.16.2, and Fira Code's ligatures for the kit's own text
  drawing). The loader (private `ui/font_loader`, since phase 1 of the widget kit `kit/text/font_loader`, which also
  finds the Medium and SemiBold weights, 04b 3.16.2) looks in `<user config>/fonts`, then `<executable>/fonts`, for
  `<Family>-Regular.ttf` or `<Family>.ttf` (`.otf` too; the family compared without spaces, hyphens, underscores or
  ASCII case; `-Regular` before the bare family, `.ttf` before `.otf`). Each file is checked first, because ImGui's
  rasteriser (stb_truetype) asserts on data it cannot read and reads unchecked offsets: the table directory, with a
  record at offset 0 a missing table as stb_truetype reads it; TrueType outlines only (decision: CFF outlines, most
  `.otf` files, are refused by name, since stb_truetype walks CFF data in a buffer it sizes at 512 MiB; the bundled
  families are `.ttf` files); the tables it reads at load and the glyph locations (since phase 1 also an em of 16 to
  16384 units and, for every glyph that is not empty, the 10-byte header the rasteriser reads; outlines themselves are
  not checked, 04b 3.16.2 as built); and the character map it selects, format 4 or 12, through which the glyph of
  every character ImGui asks for (U+0020 to U+00FF; the kit adds U+2026 and U+2192) is computed as stb_truetype
  computes it (the format 4 binary search with the file's own search fields, the format 12 group search, 32-bit
  results): every read inside the map, every glyph below the glyph count, some printable ASCII mapped. A refused
  file is one WARN naming it, and the family's next file in that order is tried. The families found go to
  `resolve_theme_fonts`; the UI font, or ImGui's ProggyClean at the theme's size, is the atlas's first font, and the
  mono font is named `conjure-mono` (`support::MONO_FONT_TAG`) when it has a file of its own. A failed atlas build falls
  back to ProggyClean with one WARN. The mono font draws the console's lines, the asset browser's paths and the status
  bar's numbers. A theme refresh does not reload fonts that did not change, so a missing family warns once per load, not
  once per theme switch; the Theme editor's Reload fonts picks up a file installed meanwhile.
- **The Theme editor.** `theme_editor_panel` (registry name `theme_editor`, title Themes, closed by default, also in
  the Window menu, drawn on the start screen too). A working copy is made by Duplicate (a free name, "<name> copy",
  "<name> copy 2", cut at a character boundary to 64 bytes) or by changing a value: of a user theme under its own name,
  of a built-in as a duplicate. The preview (decision) is the copy's last version that passes `validate_theme`, so a
  half-typed value never makes the editor unreadable; the problems are listed and their fields' labels turn to
  `error`. The preview ends with Discard, when the panel closes (the copy waits) and when the layer detaches. Text
  fields commit when they lose focus, so typing a family does not reload the fonts per letter. Colour pickers offer
  alpha only for the roles no rule reads (`role_may_be_translucent`); the status stops and text never. Import reads a
  file from a full path, parses it and sends `editor.theme.save` (a user theme of that name is replaced, a built-in's
  name refused); Export writes `serialise_theme` atomically to a full path (an existing folder takes
  `theme_file_name`, anything else is the file and its folder must exist). Set active, Save and Delete are the
  commands; Delete asks first, naming the file. While the working copy has unsaved changes, Duplicate and Edit are
  refused (`INVALID_STATE`) until it is saved or discarded. Save writes the copy under the name it has: renamed, it is
  a new theme beside the one it came from, and a name another user theme has is refused (`ALREADY_EXISTS`) rather
  than replacing that file. The list selects an entry, not a name: of two files that name one theme, the later can be
  selected but offers no action, since the commands and Export act by name: its own values show read-only, Export is
  disabled, and `edit` refuses to make a working copy of it (`INVALID_STATE`). Set active says so when the preview
  of a working copy still covers the active theme.
- Still owed: the Daylight theme, the bundled fonts with their notices, the grid that reads `grid` / `gridMajor`
  (F519), readers for `script`, `playSoft` and `playText`, and the real-window tier's reference screenshots of 10
  (the whole tier is owed, 3.14 as built).

### 3.16 Widget kit

Decision D28. The MVP specification is [`04b_editor_widget_kit.md`](04b_editor_widget_kit.md), kept in its own file
for length; its sections are numbered 3.16.1 to 3.16.15, so a reference reads the same from either file. In short:

- **Shape (3.16.1).** A new library, `conjure_editor_kit`, between `conjure_editor_core` and `conjure_editor_ui`. ImGui
  keeps behaviour (input, ids, focus, text editing, docking, popups, scrolling, clipping); the kit draws everything
  visible from tokens. Widgets are props, a pure `measure`, a `draw` and a free function, so panels keep the shape
  `if (kit::button(...))` and the UI tests port panel by panel.
- **Tokens (3.16.2).** 3.15's roles plus five new optional roles (`prefabSoft`, `prefabLine`, `overlay`, `statusDim`,
  `frame`) with the mockup's values in the six original built-in themes (the nine added on 2026-12-09 author their
  own, 3.15) and derived values for user themes; derived hover, focus
  and disabled states; fixed axis colours. Twelve type roles: Inter for the UI, and Fira Code as the default for `MONO`,
  `MONO_SMALL` and `LOG`, with JetBrains Mono selectable. All three fonts are pinned build-time downloads. Metrics and
  radii are the mockup's, scaled by `fonts.size / 13 × uiScale × content_scale()`.
- **Code ligatures (3.16.2).** ImGui has no text shaping, so the kit reads the `calt` rules of the code font's `GSUB`
  table (the subset Fira Code uses), bakes the alternate glyphs into private codepoints and draws them in its own text
  pass. Every character keeps its cell, so carets and measurements do not change. Read-only text comes first (phase
  1), the active edit field later (phase 4). HarfBuzz and text in other languages are a recorded future goal
  (3.16.14).
- **Widgets, containers, icons (3.16.4 to 3.16.6).** Buttons, toggles, fields with `edit_result`, and the authoring API
  (`widget_scope`, `painter`); RAII containers from `panel_shell` to menus and modals; icons from a strict SVG subset,
  embedded like the themes.
- **Enforcement (3.16.7).** An include rule, a stock colour table with a magenta canary, a stock-item counter and sweep
  tests in every built-in theme (all six as specified; all 15 since 2026-12-09, 3.15).
- **Docking (3.16.8).** 28 px tab bars decorated by the kit; whether that needs a patch to ImGui is decided by the
  phase 0 spike against stated pass criteria.
- **Modules (3.16.9), testing (3.16.10), phases (3.16.11).** Modules share the one kit through `conjure_shared`; tests
  include a structural comparison against the mockup's geometry on every CI run and review triptychs at each owner
  checkpoint; phases 0 (spike) to 5 (proof and docs), with the integrated caption bar on a post-MVP platform track.
  Since 2026-12-09 (editor UX round 2, #249) the reference is the approved editor (D28's note): the structural
  comparison reads layout values captured from its frame record (`tests/editor/data/kit_layout/`, format version 2,
  rewritten by the structural case under `--conjure-update-golden`), and the triptych is retired (the tool, its test
  and its text mask are gone); the layout golden instead leaves an unmasked `review.png` beside each masked
  `render.png`, the editor as it really draws, for review and approval. The goldens and structural references cover
  the six original themes.
- **Rulings (3.16.12).** Where the spec departs from the mockup on purpose; the owner may overrule each.

The kit replaces parts of the "as built" notes above, phase by phase. Phase 1 has landed: 3.14's toolbar and status
bar are kit strips of 40 and 24 px (41 with the toolbar's line), 3.15's ImGui style table (`theme_style_colours`) gave
way to the kit's stock colour table (`kit::stock_colours()`), the gizmo takes the kit's fixed axis colours, and the
fonts ship bundled; where a note above says otherwise on these points, 04b's as-built notes describe the code. The
other notes describe the code until their phase lands. Editor UX round 2 (2026-12-09, #249) changed the toolbar, the
status bar, the title area, the Scene view, the inspector, the hierarchy and the Persist panel again; the 2026-12-09
notes of 3.13 and 3.14 describe them.

## 4. Public API

All headers under `engine/include/conjure/editor/`. None includes ImGui, ImGuizmo, sockets or stb.

### 4.1 Header list - `conjure_editor_core`

| Header | Main types / functions |
|---|---|
| `log_category.h` | `CONJURE_LOG_CATEGORY_DECLARE(editor)` |
| `editor_options.h` | `struct editor_options`, `parse_editor_options()` |
| `editor_error.h` | `enum class protocol_error_code`, `to_string()`, `parse_error_code()`, `make_editor_error()` |
| `editor_command.h` | `command_flags`, `command_request`, `command_inverse`, `command_outcome`, `command_invocation`, `command_handler`, `command_descriptor`, `async_reply` |
| `command_registry.h` | `class command_registry` |
| `schema_validator.h` | `validate_args(schemaJson, args) -> result<void>`, `compile_schema()` |
| `command_dispatcher.h` | `class command_dispatcher` |
| `undo_stack.h` | `enum class undo_source`, `struct undo_size`, `enum class undo_push`, `struct undo_entry`, `class undo_stack`, `class transaction_scope` (RAII begin/end) |
| `entity_ref.h` | `entity_ref::resolve()`, `entity_ref::to_json(guid)` |
| `reflection_path.h` | `struct path_segment`, `class reflection_path`, `struct field_ref`, `read_at()`, `write_at()` |
| `selection_set.h` | `class selection_set` |
| `play_controller.h` | `enum class play_state`, `class play_controller` |
| `editor_camera.h` | `class editor_camera` (orbit/fly/focus, `screen_ray`, view/projection) |
| `picker.h` | `struct pick_candidate`, `struct pick_result`, `enum class pick_mode`, `pick()`, `gather_pick_candidates()`; `struct pick_box`, `find_pick_box()` (an entity's bounds turned with it, 3.8) |
| `screenshot_service.h` | `struct screenshot_request`, `class screenshot_service` |
| `console_buffer.h` | `struct console_entry`, `class console_buffer` |
| `event_broadcaster.h` | `enum class editor_event`, `class event_broadcaster` |
| `editor_context.h` | `class editor_context` |
| `background_imports.h` | `class background_imports`, `struct import_wait_status` (3.2; added 2026-12-24, code sweep F732) |
| `scene_assets.h` | `class scene_assets` (the assets the edited scene names, held loaded) |
| `play_edit_log.h` | `enum class edit_origin`, `struct play_edit`, `class play_edit_log`, `changed_from_edited()` (what changed in play and who changed it, 3.13) |
| `kit_panel_desc.h` | `struct kit_panel_desc`, `kit_icon_desc`, `kit_drawer_desc` (a module's records for the widget kit, 04b 3.16.9) |
| `project_trust.h` | `enum class trust_state` (`UNTRUSTED`, `SESSION`, `REMEMBERED`), `struct trusted_project`, `class project_trust` (`project_key()`, `state_of()`, `trust()`, `revoke()`, `remembered()`), `default_trust_store_file()`, `enum class project_open_mode` (`TRUSTED`, `SAFE_MODE`) (D27) |
| `persist_list.h` | `enum class persist_scope`, `struct persist_entry`, `struct persist_capture`, `class persist_list` (3.13) |
| `theme.h` | `struct theme_colour`, `struct theme_colours` (+ `theme_colour_roles()`), `struct theme_fill` (flat, linear or radial; the design's `theme_gradient`, renamed because a flat fill is no gradient), `struct theme_chrome`, `theme_fonts`, `theme_metrics`, `struct theme`, `theme_problem` / `theme_rule`, `parse_theme_colour()`, `parse_theme()`, `theme_to_json()`, `serialise_theme()`, `validate_theme()`, `builtin_themes()`, `find_builtin_theme()`, `builtin_theme_files()`, `theme_file_name()`, `resolve_theme_fonts()` (3.15; no ImGui, so the protocol and tests use it) |
| `theme_library.h` | `struct theme_entry`, `class theme_library` (built-in and user themes, the active theme and its revision, the folder watch, save and remove; added 2026-11-17, owned by `editor_context`) |
| `user_settings.h` | `struct editor_user_settings` (active theme, recent projects, `uiScale` 50 to 300 percent, `codeLigatures`, both added with the widget kit, 04b 3.16.2; `undoSteps`, `undoSizeMib`, and `warnUnrecorded`, D30; `columnWidths`; `valueForms`, `rotationForm`, `colourForm`; `assetsView`; `boxSelection`, `preciseIntersect`, and the choices of the panels, 3.15), `struct recent_project`, `add_recent_project()`, `parse_user_settings()`, `serialise_user_settings()`, `load_user_settings()`, `save_user_settings()`, `update_user_settings()`, `record_recent_project()` (3.15) |
| `editor_ui_host.h` | `class editor_ui_host` (`request_layout_reset`, `request_theme_refresh`): what the UI layer does for core commands, registered with `editor_context::set_ui_host` (3.15, added 2026-11-16) |
| `protocol/protocol_message.h` | `protocol_request`, `protocol_response`, `protocol_event`, `parse_request()`, `serialise()` |
| `protocol/line_splitter.h` | `class line_splitter` |
| `protocol/protocol_transport.h` | `enum class transport_kind`, `struct inbound_line`, `class protocol_transport` |
| `protocol/loopback_transport.h` | `class loopback_transport` (tests, AI Session panel) |
| `protocol/protocol_server.h` | `struct client_state`, `class protocol_server` (as built: `client_count()` counts every connected client, loopback included; `agent_count()` the TCP and stdio clients, on a transport that asks for a token only past a valid `session.hello`, the agents the status bar shows) |
| `protocol/access_token.h` | `enum class access_level` (`NONE`, `INSPECT`, `FULL_CONTROL`), `generate_access_token()`, `constant_time_equals()`, `constant_time_starts_at()`, `constant_time_contains()`, `token_file_name()` (D23, D25) |
| `protocol/audit_log.h` | `struct audit_entry`, `class audit_log` (D26) |
| `builtin_commands.h` | `register_builtin_commands(command_registry &registry)` |
| `panel_desc.h`, `command_desc.h` | SDK-installed module extension records (R14): `panel_desc { static constexpr core::string_id EXTENSION_POINT{"editor.panel"}; const char *title; panel_create_fn create; }`, `command_desc { EXTENSION_POINT{"editor.command"}; const char *name, *summary, *argsSchema, *resultSchema; command_flags flags; command_handler_fn handler; }`; both trivially copyable, no editor internals |
| `editor_module_consumer.h` | `class editor_module_consumer : public modules::module_consumer` (turns the records into `command_descriptor`s with `owner = module name` and `panel_registry` entries on attach, removes them on detach, vetoes `can_detach` with `UNLOAD_BLOCKED` during play; R14) |
| `headless_runner.h` | `struct exec_summary`, `class headless_runner` |
| `editor_application.h` | `class editor_application`, `using layer_factory` |

Private (`engine/src/editor/core/`): `net/socket.h` + `socket_win32.cpp` / `socket_posix.cpp`,
`user_paths.{h,cpp}` + `user_paths_windows.cpp` / `user_paths_posix.cpp` (the per-user state folder, D27),
`protocol/tcp_transport.{h,cpp}`, `protocol/stdio_transport.{h,cpp}`, `commands/commands_{session,
editor,theme,history,project,scene,entity,component,asset,prefab,script,play,input,view,render,physics,selection,
console,reflection,modules,profiler,game_ui}.cpp`, `commands/asset_{move,duplicate,resolution,usage}*` (4.4's file
commands, #458, #484), `scene_autosave.{h,cpp}` (3.2), `project_rename.{h,cpp}` (3.14), `project_lists.{h,cpp}` (3.14),
`script_build.{h,cpp}` and `script_move.{h,cpp}` (3.2), `undo_payload_store.{h,cpp}` (D30), `theme_colour_math.{h,cpp}`,
`builtin_theme_data.h` (implemented by the generated `builtin_theme_data.cpp`), `themes/*.conjure-theme.json`,
`themes/embed_builtin_themes.cmake`, `README.md`.

### 4.2 Header list - `conjure_editor_ui` (`engine/include/conjure/editor/ui/`)

| Header | Main types |
|---|---|
| `editor_layer.h` | `class editor_layer : public engine::layer`; `create_editor_layer(editor_context &context)` |
| `editor_panel.h` | `class editor_panel` (title, draw, open flag), `struct panel_descriptor`, `class panel_registry` |
| `editor_workspace.h` | `class editor_workspace` (dockspace, the default layout, layout load/save, menu bar and dialogs, the unsaved-changes prompt; as built it owns the toolbar, status bar and start screen below) |
| `status_bar.h`, `start_screen.h` | `class status_bar` (the fixed bottom strip), `class start_screen` (shown without a project); as built, 3.14 |
| `prompt.h` | `class prompt`, `string_builder`, `enum class button_look`, `prompts` (the questions several places ask), `editor_workspace::show()` takes one (3.14) |
| `editor_icon.h`, `imgui_frame_scope.h` | `editor_icon_images()`, `apply_editor_icon()` (the window's icon); `class imgui_frame_scope` (an ImGui frame of its own, for tests) |
| `theme_applier.h` | as built: `apply_theme_style`, `apply_gizmo_style`, `selection_colours_of`, `fill_theme_rect`, `draw_play_border`, `editor_ui_scale`, `editor_rasterizer_density`, `editor_max_texture_size`, `class theme_applier` with `attach_kit`, `set_typography`, `font_texture_limit` and `set_font_texture_cap` / `font_texture_cap` (the font atlas fits the GPU's texture limit, 04b 3.16.2; the design's `apply_theme(const theme &)` and `draw_gradient(...)`; 3.15 as built; `theme_style_colours()` and its table moved into the widget kit as `kit::stock_colours()`, 04b 3.16.7) |
| `property_drawer.h` | `class property_drawer_registry`, `using draw_fn` (reflection field -> ImGui widget; the float widgets read and write the `"inf"` / `"-inf"` / `null` spellings of 10_core.md C15, so an infinite or NaN value is shown as `inf`, `-inf` or `nan` and survives an edit of a neighbouring component) |
| `hierarchy_cache.h` | `struct hierarchy_row`, `class hierarchy_cache` |
| `gizmo_controller.h` | `enum class gizmo_operation`, `class gizmo_controller` |
| `panels/hierarchy_panel.h`, `inspector_panel.h`, `asset_browser_panel.h`, `asset_properties_panel.h`, `viewport_panel.h`, `game_panel.h`, `project_settings_panel.h`, `console_panel.h`, `profiler_panel.h`, `history_panel.h`, `ai_session_panel.h`, `persist_panel.h`, `theme_editor_panel.h`, `export_dialog.h`, `widget_gallery_panel.h` (the widget kit's Widget gallery, closed by default, 04b 3.16.11) | one `editor_panel` subclass each |
| `panels/toolbar_panel.h` | `class toolbar_panel`: the fixed strip under the menu bar, not an `editor_panel` (as built, 3.14) |

ImGui/ImGuizmo includes appear only in `engine/src/editor/{ui,kit}/**/*.cpp` and the kit's private headers, never in a
public header; the surfaces migrated to the widget kit include none at all (the `kit-only` rule, 04b 3.16.7). The widget
kit's own headers, `conjure_editor_kit`, are listed in 04b 3.16.1.

### 4.3 Key signatures

```cpp
namespace conjure::editor {

    class command_registry {
        private:
            std::vector<command_descriptor> mDescriptors;
            core::flat_hash_map<std::string, std::uint32_t> mIndexByName;
            std::uint64_t mSchemaHash = 0;

        public:
            command_registry();
            ~command_registry();

        public:
            /// <summary>
            /// Registers a command. Fails with INVALID_ARGS when the name is taken or the schema does
            /// not parse. Main thread only.
            /// </summary>
            [[nodiscard]] core::result<void> add(command_descriptor descriptor);

            /// <summary>
            /// Removes every command whose owner matches; used by editor_module_consumer::detach (module.unload).
            /// </summary>
            std::size_t remove_owned_by(std::string_view owner);

            [[nodiscard]] const command_descriptor *find(std::string_view name) const noexcept;
            [[nodiscard]] std::span<const command_descriptor> descriptors() const noexcept;
            [[nodiscard]] core::json::document describe_all(bool includeUiOnly) const;
            [[nodiscard]] std::uint64_t schema_hash() const noexcept;
    };

    class async_reply {
        private:
            command_dispatcher *mDispatcher = nullptr;
            std::uint64_t mTicket = 0;

        public:
            async_reply();
            ~async_reply();

        public:
            /// <summary>
            /// Completes the parked request. Main thread only; a second call is a programmer error.
            /// </summary>
            void succeed(core::json::document result);
            void fail(protocol_error_code code, std::string message, core::json::document details = {});
            [[nodiscard]] bool valid() const noexcept;
    };

    class command_dispatcher {
        private:
            editor_context &mContext;
            command_registry &mRegistry;
            undo_stack &mUndo;
            core::slot_map<pending_request> mPending;
            std::uint32_t mMaxPendingPerClient = 8;
            std::chrono::seconds mAsyncTimeout{120};

        public:
            command_dispatcher(editor_context &context, command_registry &registry, undo_stack &undo);
            ~command_dispatcher();

        public:
            /// <summary>
            /// Validates and executes one request on the main thread. Returns the response, or an
            /// empty optional when the command is asynchronous and will answer through
            /// resolve_completed() later.
            /// </summary>
            [[nodiscard]] std::optional<protocol_response> dispatch(const protocol_request &request);

            /// <summary>
            /// Convenience for UI code: dispatches a command_request from client 0 and returns the
            /// outcome without protocol framing.
            /// </summary>
            [[nodiscard]] core::result<core::json::document> execute(const command_request &request);

            /// <summary>
            /// For a command that knows the size of its files: asks for room before it changes anything (D30).
            /// RECORDED, UNRECORDED when the request allows that, or UNDO_TOO_LARGE.
            /// </summary>
            [[nodiscard]] core::result<undo_keeping> reserve_undo(
              command_invocation &invocation,
              std::string_view label,
              const undo_size &size
            );

            void resolve_completed(std::vector<protocol_response> &outResponses);
            void cancel_client(std::uint32_t clientId);
            [[nodiscard]] std::size_t pending_count(std::uint32_t clientId) const noexcept;
    };

    class undo_stack {
        public:
            [[nodiscard]] core::result<void> begin_transaction(std::string_view label, std::uint32_t clientId);
            [[nodiscard]] core::result<undo_push> end_transaction(std::uint32_t clientId);
            undo_push record(command_request replay, command_inverse inverse, std::string_view label,
              std::uint32_t clientId, std::uint64_t coalesceKey);
            undo_push push(undo_entry entry);
            [[nodiscard]] std::optional<undo_entry> pop_for_undo();
            [[nodiscard]] std::optional<undo_entry> pop_for_redo();
            void set_frozen(bool frozen) noexcept;
            [[nodiscard]] bool frozen() const noexcept;
            [[nodiscard]] bool can_undo() const noexcept;
            [[nodiscard]] bool can_redo() const noexcept;
            void set_byte_budget(std::size_t bytes) noexcept;
            void set_limits(std::size_t steps, std::uint64_t sizeBytes) noexcept;   // The oldest go at once (D30).
            [[nodiscard]] bool fits(const undo_size &size) const noexcept;          // In an empty history.
            [[nodiscard]] bool keep_failed_step(bool afterUndo);                    // 3.3
            std::size_t settle_step(bool afterUndo);                                // 2.2
            std::size_t drop_redo_tail();
            [[nodiscard]] std::vector<const undo_entry *> entries() const;
            [[nodiscard]] std::size_t cursor() const noexcept;
            void clear();
            void start_new();                   // As clear(), and open transactions stay open and empty.
    };

    class protocol_transport {
        public:
            virtual ~protocol_transport();

        public:
            [[nodiscard]] virtual core::result<void> start() = 0;
            virtual void stop() = 0;
            virtual void poll(std::vector<inbound_line> &outLines, std::vector<std::uint32_t> &outClosed) = 0;
            virtual void send(std::uint32_t clientId, std::string_view line) = 0;
            virtual void disconnect(std::uint32_t clientId) = 0;
            virtual void flush() = 0;
            [[nodiscard]] virtual transport_kind kind() const noexcept = 0;
    };

    class protocol_server {
        public:
            [[nodiscard]] core::result<void> start(const editor_options &options);
            [[nodiscard]] core::result<void> add_transport(std::unique_ptr<protocol_transport> transport);
            void poll(std::vector<protocol_request> &outRequests);
            void send(const protocol_response &response);
            void broadcast(const protocol_event &event);
            void flush();
            void stop();
            [[nodiscard]] std::uint16_t bound_port() const noexcept;
            [[nodiscard]] std::size_t client_count() const noexcept;
    };

    class play_controller {
        public:
            [[nodiscard]] core::result<void> start();
            [[nodiscard]] core::result<void> stop();
            [[nodiscard]] core::result<void> pause();
            [[nodiscard]] core::result<void> resume();
            [[nodiscard]] core::result<void> step(std::uint32_t fixedSteps, async_reply reply);
            void tick(const engine::frame_time &frameTime);
            void note_unrecorded_edit();                 // a scene edit while playing: one warning per session
            void keep_file_edit(std::string_view command, command_request replay, command_inverse inverse);   // D21
            [[nodiscard]] std::size_t kept_file_edits() const noexcept;
            [[nodiscard]] play_state state() const noexcept;
            [[nodiscard]] std::uint64_t simulation_frame() const noexcept;
    };

    [[nodiscard]] pick_result pick(const math::ray &ray, std::span<const pick_candidate> candidates, pick_mode mode);
    [[nodiscard]] std::vector<pick_candidate> gather_pick_candidates(const scene::scene &scene);

    class headless_runner {
        public:
            [[nodiscard]] static core::result<std::vector<protocol_request>> load_command_file(
              const std::filesystem::path &file
            );
            [[nodiscard]] core::result<exec_summary> run(
              editor_application &application,
              const editor_options &options,
              std::span<const protocol_request> requests
            );
    };

    class editor_application {
        public:
            using layer_factory = std::function<std::unique_ptr<engine::layer>(editor_context &context)>;

        public:
            [[nodiscard]] core::result<void> initialise(const editor_options &options, layer_factory uiFactory);
            [[nodiscard]] int run();
            void headless_tick();
            void request_quit(int exitCode);
            [[nodiscard]] std::optional<core::json::document> startup_scene_warning() const;   // D22
            [[nodiscard]] editor_context &context() noexcept;
    };

    [[nodiscard]] core::result<editor_options> parse_editor_options(std::span<const std::string_view> args);
    void register_builtin_commands(command_registry &registry);
}
```

A command implementation is a free function in `engine/src/editor/core/commands/*.cpp`:

```cpp
static core::result<command_outcome> entity_rename(command_invocation &invocation) {
    scene::scene &scene = invocation.context.scene();
    const core::result<ecs::entity> entity = entity_ref::resolve(invocation.args["entity"], scene);
    if (!entity) {
        return entity.error();
    }

    // Everything is resolved; the single mutation below cannot fail.
    const std::string previousName = std::string(scene.name_of(*entity));
    const std::string newName = std::string(invocation.args["name"].as_string());
    scene.set_name(*entity, newName);

    const std::string guid = scene.guid_of(*entity).to_string();
    command_outcome outcome = {};
    outcome.label = std::format("Rename '{}'", previousName);
    outcome.result = core::json::object({{"guid", guid}});
    outcome.inverse = command_inverse{"entity.rename", core::json::object({{"entity", guid}, {"name", previousName}})};
    return outcome;
}
```

### 4.4 Command catalogue

Flags: M mutates, A async, P requires project, S requires scene, E editing only, D on disk (D21: kept while
playing, undoable after `play.stop`). The asynchronous commands are exactly those marked A (`ASYNC`), which
`tests/editor/test_builtin_commands.cpp` holds the registry to: `editor.wait_frames`, `editor.exec_file`,
`project.export`, `script.compile`, `play.step`, `view.screenshot`, `module.build`, `asset.duplicate`, `entity.bounds`
and four prefab commands, `prefab.create`, `prefab.instantiate`, `prefab.apply`, and `prefab.revert`.
Those four and `entity.bounds` also carry `SYNC_IN_BATCH`. A connected copy can complete immediately.
A deferred request checks for stale state after loading. Within an open prefab, Apply and Revert
require an explicit document number and a separate request outside a batch. The flag `read_only`
(D25: open to inspect-only clients) has no column here; it is carried by `session.*`, `editor.schema`, `editor.state`,
`editor.wait_frames`, `project.info`, `project.list_scenes`, `project.trust_state`, `scene.info`, `scene.get_hierarchy`,
`scene.query`, `entity.get`, `entity.find`, `entity.bounds`, `entity.copy`, `component.get`, `component.list`,
`component.expect`, `selection.get`, `asset.info`, `asset.list`, `asset.importers`, `prefab.changes`, `script.list`,
`script.read`, `reflection.*`,
`physics.raycast`, `physics.overlap_sphere`, `view.get_camera`, `view.mode`, `view.debug_view`, `view.pick`,
`render.resolved_settings`, `play.state`, `history.list`, `module.list`, `console.read`, `profiler.frame_stats`, and
`ui.get`. `deletes` (D30: too large to undo, it asks even when the question is off) has none either; `asset.delete`,
`asset.delete_folder`, `script.delete`, `entity.destroy`, `entity.destroy_many`, and `component.remove` carry it.
Required args in **bold**. Every mutating result includes `revision`. `entity` args accept a guid or a hierarchy path.

| Command | Flags | Args -> result |
|---|---|---|
| `session.hello` | | `{token?, clientName?}` -> `{protocolVersion:1, engineVersion, schemaHash, clientId, headless, access}` (`token` is required on TCP, and on every transport under `--ai-token` or `--ai-inspect-token`, D23; `UNAUTHORISED` otherwise; `access` is `full_control` or `inspect`, what the presented token grants, D25) |
| `session.subscribe` | | `{events:[names], minLogLevel?}` -> `{subscribed}` |
| `session.ping` | | -> `{frame, revision}` |
| `editor.schema` | | `{command?}` -> whole catalogue or one descriptor |
| `editor.state` | | -> `{project, scene, playState, revision, selection, headless, offscreen, port, clients, agents, frame, trustPrompt, safeMode, scriptHost, nonRunningScripts}` (`clients`: every connection, loopback included; `agents`: the TCP and stdio clients the status bar counts; `trustPrompt`: the path of the project the window asks about, or `null`, D27. `safeMode` is true when project code is off. `nonRunningScripts`: how many attached scripts lack a working .NET host or class) |
| `editor.batch` | M | `{commands:[{cmd,args}], label?, atomic?}` -> `{results:[response]}` |
| `editor.begin_transaction` / `editor.end_transaction` | | `{label?}` -> `{label}` / `{}` -> `{entries}` (total retained steps, including redo, 3.4) |
| `editor.wait_frames` | A | `{frames?=1}` (at least 1) -> `{frame}` |
| `editor.exec_file` | A | `{path, keepGoing?}` -> `exec_summary` (a relative `path` is relative to the project root, D24) |
| `editor.quit` | | `{exitCode?, saveChanges?, discard?}` -> `{exitCode}` (import settings not yet applied in Properties are refused unless `discard` is true, also with `saveChanges`; a scene with unsaved changes is refused, `INVALID_ARGS`, unless `saveChanges` or `discard` is true; `saveChanges` on a scene with unsaved changes and no file is refused as well, `scene.save_as` first or `discard` instead, and the editor keeps running (amended 2026-12-11, code sweep F103); `saveChanges` while playing stops the play session first: `scene.save` is editing-only, D21; when that save then fails the answer is the save's error and the editor does not quit: it stays in the editing state, the stop is not taken back) |
| `history.undo` / `history.redo` | | `{count?, countSkipped?}` -> `{applied, labels, skipped, redoDropped, message?}` (`redoDropped` and `message`: the redo steps an undo or redo had to let go, and why, 3.3; amended 2026-12-25, code sweep F756; a failure carries `details.applied`, `details.labels` and `details.skipped` for the steps applied or skipped before it; a blocked metadata restore, or a redo's `prefab.apply` refused for an incomplete prefab (#376), answers `details.blockedLabel` and `details.willSkip`, as any step that was taken back whole, is kept for one retry, then skipped; `countSkipped` lets a skipped step use up one of `count`, 3.3; amended 2026-12-22, #341) |
| `history.list` / `history.clear` | | `{limit?}` -> `{entries:[{label, clientId, commands, bytes, diskBytes}], cursor, total, canUndo, canRedo}` / `{cleared}` (`bytes` is about what an entry takes in memory, `diskBytes` what its files take in the undo folder) |
| `console.read` / `console.clear` | | `{sinceSeq?, minLevel?, category?, limit?}` -> `{entries:[{seq, frame, level, category, message}]}` |
| `project.create` | M | `{path, name, scene?:"simple"\|"empty"}` -> `{path, projectFile, trust}` (`path` is a folder, where the file is named after the project, or the `.cnjr` file itself (#471); `scene` writes `assets/scenes/main.scene.json` as the startup scene, with a ground, a sun, a sky, and a camera or empty, and without it the project has no scene (#470); D19: no `template`; `trust` is `session` or `remembered` for a project made in a folder that did not exist, `untrusted` for one made in an existing folder, empty or not, D27) |
| `project.open` | | `{path, discard?, safeMode?}` -> `project.info` with `pending: true` and `safeMode` (`path` is a `.cnjr` file or its folder (#471); `PATH_NOT_FOUND` for a missing directory or project file, `IO_ERROR` for one that cannot be read; `WRONG_PLAY_STATE` while playing; a scene with unsaved changes, or import settings not yet applied in Properties, is refused, `INVALID_ARGS`, unless `discard` is true, which drops them, checked for a trusted project only, so an untrusted one answers `PROJECT_NOT_TRUSTED` first (amended 2026-12-11, code sweep F103); the engine restarts at the end of the frame, `play.start` answers `BUSY` until then, and the restart stops any play session first; `PROJECT_NOT_TRUSTED` with `details {path, state, prompt}` for a project nobody answered for, in which case nothing is scheduled and, in a window, the person at it is asked, D27. `safeMode: true` opens without project code and needs no trust decision) |
| `project.close` | P | `{discard?}` -> `{pending: true}` (the engine restarts without a project at the next frame boundary, as for `project.open`, and the window shows the start screen; File > Show Start Screen; `WRONG_PLAY_STATE` while playing; unsaved scene changes and unapplied import settings need `discard: true`) |
| `project.trust` | | `{path, remember?=true}` -> `{path, state, trusted, remembered}` (D27: the explicit answer; `state` is `remembered` when the trust store took it, `session` otherwise; the path must hold a project, with the errors of `project.open`; not in a batch; needs no open project) |
| `project.revoke_trust` | | `{path}` -> `{path, state, trusted, revoked}` (takes the answer back for the session and in the store; the folder need not exist; `IO_ERROR` when the store names the project and cannot be rewritten; the open project stays open; not in a batch) |
| `project.trust_state` | | `{path?}` -> `{path, state, trusted}` (`untrusted`, `session` or `remembered`; without `path` the open project, `INVALID_ARGS` when none is open; reads no folder and asks nobody) |
| `project.save` / `project.info` / `project.list_scenes` | M P / P / P | (`project.info` names the project's folder in `path` and its file in `projectFile`) |
| `project.set_settings` | M P D | `{settings, replace?, text?}` -> `project.info`. Merges a JSON patch into the open `.cnjr` file or replaces the document with `replace: true`. The editor locks and rereads the file before saving. A merge keeps unrelated outside edits. A conflict returns `STALE_STATE`. An unreadable file, a busy lock, or a failed write returns `IO_ERROR`. With `replace`, `text` can supply the exact bytes for the same settings without the legacy `rendering.anti_aliasing` key. Undo uses those bytes when possible. After another edit of the same file, Undo and Redo merge the keys of their own step. A conflicting edit skips the change in both directions. See [Project settings and undo](../handbook/editor/editor/guides/ai-protocol.md#project-settings-and-undo) and the checks below. |
| `project.move_scripts` | M P D | `{}` -> `{moved:[{from,to}], scripts, notes}`. One undoable move (3.2). `PATH_NOT_FOUND` when there is nothing to move, `INVALID_ARGS` for a conflict, `BUSY` during compilation. History uses `back`, `files`, and `metas`. |
| `project.export` | A P | `{directory, name?, appendTimecode?, graphicsBackend?, checkStartup?=true, distributionDirectory?, copyRuntime?, buildNativeModule?, publishManaged?, overwrite?}` -> `{directory, runtimePath, bytes, durationMs, assetCount, startupCheck, steps, warnings}` (amended 2026-12-28: a nonblank `name` names the exported game alone, not the project, and adds a subfolder of its safe file name; with `appendTimecode` that is a fresh subfolder of the game's name and the local time, also with `overwrite`; `graphicsBackend` is the exported game's choice alone (#460). `checkStartup` runs the copied game without a window for 60 frames before any file of an earlier export is replaced: it runs the trusted project's code, a failure or 30 s without progress ends the export with the earlier game in place, and `startupCheck` in the result or in the error's details says how it went (#449). Uses the current editor project and managed publish options (amended 2026-12-17). It builds the game's C++ add-ons first unless `buildNativeModule` is false (06 3.6, amended 2026-12-29). It runs over many frames, one piece of `export_run::advance(POLL)` in each, answers when it ends and is exempt from the timeout; `progress` names each step, from the second on in the frame before its work, and `waitingFor` in it what the person has to close; a second export answers `BUSY`; while imports that the start put off are left, a client's request is held (3.2), and one from the window can build add-ons before the `import` wait (F732); it ends `CANCELLED`, with the directory as it was, on `project.cancel_export` and when the person at the window stops it (as the project switches; a quit closes the connection unanswered); a client's `editor.quit` or `project.open`, and what that client sends after it, is held until the export has ended (`editor_context::hold_request`), also when the client has left meanwhile; its acceptance and eventual outcome share an audit ID (3.12); `discard: true` in it does not count when `scene_edits()` moved while it was held (`command_invocation::mayDiscard`, `INVALID_ARGS`), nor in what follows a `project.export` in an `editor.exec_file`; the export goes on when its client leaves, with the result in the log; a file in use at the end is waited for only while somebody can close the program (a window, or a client that still listens and whose standard input has not ended, for a command file the client that sent `editor.exec_file`; not `--exec` or `--export`, `editor_context::is_unattended`, which also wait for the tools with `advance(BLOCK)` when headless), else it fails after about two seconds (amended 2026-12-24, code sweep F490: it ran inside its handler, and the window stood still until it ended). Changing `assets_root` or `modules` requires a reopen to reload those services before exporting (`NOT_AVAILABLE`, amended 2026-12-22: `INVALID_ARGS` before; the request is valid, the services cannot serve it until the reopen); another spelling of the same asset folder needs no reopen (a trailing separator, another letter case on a volume that ignores case, or a link to it; a missing folder is compared by spelling); always a Distribution export, D19: no `config`; relative directories are relative to the project root and the answer names the absolute one, D24; a `distributionDirectory` the runtime is to be copied from answers `PATH_NOT_FOUND` when it is not there and `IO_ERROR` when it is not a folder, before anything is cooked, D20; without one, the editor's own `player/` folder, refused with `PATH_NOT_FOUND` when it lacks a file, D19; a directory that holds an exported game is refused with `INVALID_ARGS` unless `overwrite` is true, amended 2026-12-23: a client asks its person first, and the earlier game stays whole until the new one is complete, 06 3.6; `<project>/.conjure/export.json` names the directory while the export runs, so that the next opening of the project puts the earlier game back when the editor was killed during the move) |
| `project.cancel_export` | P | `{}` -> `{cancelling}` (sets `editor_context::export_cancel_flag()`; the export's task ends the export at its next tick; `false` when none runs and none of the client's own was waiting; a `project.export` of the same client that still waits for the start's imports is dropped with `CANCELLED` instead; added 2026-12-24, code sweep F490, F732) |
| `scene.new` | M P E | `{name, path?, discard?}` -> `{path}` (a scene with unsaved changes is refused, `INVALID_ARGS` "the scene has unsaved changes: save it or pass discard: true", unless `discard` is true, which drops them; a scene without unsaved changes, a fresh untitled one included, needs nothing. `scene.open` and `scene.close` follow the same rule; amended 2026-12-11, code sweep F103. All three return `INVALID_REQUEST` to remote clients during an active transaction (3.4); amended 2026-12-25, code sweep F509) |
| `scene.open` / `scene.save` / `scene.save_as` / `scene.close` | P E / M S E / M S E / E | `{path, discard?}` / `{}` / `{path}` / `{discard?}` (`scene.open`: `PATH_NOT_FOUND` when no file is at the path, checked before the unsaved changes, which are refused unless `discard` is true, as for `scene.new`; `IO_ERROR` when the file cannot be loaded; the saves are editing-only since D21: the playing scene is not the one to keep) |
| `scene.info` | S | -> `{path, entityCount, structureVersion, dirty}` |
| `scene.query` | S | `{with?:[types], without?:[types], fields?:[paths], limit?, offset?}` -> `{rows:[{guid, name, fields}], total}` |
| `scene.get_hierarchy` | S | `{root?, depth?}` -> nested `{guid, name, children}` |
| `scene.set_settings` | M S | `{settings, replace?}` (a merge into the scene's own settings, such as `ambient` and `gravity`; a null takes a member out, and with `replace` the object is the whole of them) |
| `entity.create` | M S | `{name?, parent?, guid?, kind?, position?, index?, switchedOff?, components?:{type:json}}` -> `{guid}` (`kind` makes a ready object at an optional local `position`: `cube`, `sphere`, `plane`, `cylinder`, `capsule`, `directional`, `point`, `spot`, `camera`, `sprite`, or `sound`; a new camera is the main one when no active main camera exists; `switchedOff` lists the components, by name, and the scripts, by index, that start switched off (#427); `guid` is a uuid string; omitted = generated; `INVALID_ARGS` (`args.guid: <uuid> is already in use`) when taken; components are applied in member order, and a `render_settings` or `post_process` the entity does not have yet, given as null or any other non-object, is seeded as `component.add` seeds it (`seed_render_settings_value`), from the settings in effect when it is added, so one listed after a `render_settings` that overrides a group takes that group; the seeded value goes into the replay, so redo restores that value, not a new seed) |
| `entity.create_many` | M S | `{count, nameFormat?, parent?, components?, overrides?:[json], guids?:[uuid]}` -> `{guids}` (`guids` must hold `count` uuids when given; a valueless `render_settings` or `post_process` in `components` or in an override is seeded as `entity.create` seeds it, and the replay carries the seeds; every copy is named and has its initial guid (generated, or from `guids`) before any override is applied, since a guid decides a priority tie between `render_settings` components; amended 2026-12-22 (#97): an override's `guid` replaces it, the reply's `guids` and the undo name each copy by its final guid, and the replay starts from the initial guids and applies the overrides in order; see 3.6) |
| `entity.destroy` / `entity.destroy_many` | M S | `{entity}` / `{entities}` (subtrees) |
| `entity.restore` | M S | `{archive, parent?, index?}` -> `{guid, entities}`: the inverse of `entity.destroy`, reinstates a captured subtree with its guids (undo payload, also accepted from clients) |
| `entity.duplicate` | M S | `{entity, count?, offset?}` -> `{guids}` |
| `entity.rename` / `entity.set_parent` / `entity.set_enabled` | M S | `{entity, name}` / `{entity, parent, keepWorld?, index?, localTransform?}` / `{entity, enabled}` |
| `entity.set_transform` | M S | `{entity, position?, rotation?, scale?, space?:"local"\|"world"}` -> `{guid, local}` (only the fields given change, and the stored rotation and scale keep their bits when they are not given; with `space: "world"` a position goes through each ancestor's inverse point transform from the root down, skipping ancestors without a transform, and a rotation or scale through the parent's inverse world transform, the rotation checked as in 3.5; amended 2026-12-23, code sweep F591) |
| `entity.get` | S | `{entity, components?:[types]}` -> `{guid, name, parent, children, enabled, components:{type:json}}` |
| `entity.find` | S | `{name?, tag?, layer?, component?, limit?}` -> `{guids}` |
| `entity.bounds` | A S | `{entity, waitForMesh?}` -> `{min, max, fromRenderBounds}` (the entity's subtree; with `waitForMesh` it answers once every mesh it names is loaded, and fails when one cannot be or the target changed meanwhile) |
| `component.add` / `component.remove` | M S | `{entity, type, enabled?, value?, entityRefs?}` / `{entity, type}` (`enabled` is the component's own switch, as in `component.set_enabled`; `entityRefs` as for `component.set`; with it the redo replays `value` and `entityRefs`, not the stored value) |
| `component.set` | M S | `{entity, path, value, entityRefs?}` -> `{guid, path, previous, value?, rotation?}` (`value` and `rotation`, the stored value at `path` and the stored quaternion, for an edit of a `local_transform` or its rotation, 3.5; `entityRefs` `[{pointer, guid}]`: each pointer of `value`, relative to it, is replaced by the packed id of the entity carrying the guid when the command runs, the null entity for a null guid; `INVALID_ARGS` for a pointer `value` lacks or a malformed guid, `ENTITY_NOT_FOUND` for an unknown one. For a form the component's serializer owns, the script component's packed entity ids: the redo resolves the guids again (3.13). `path` = type name replaces whole component; a qualified path `<type>.<field>.<subfield>` or `<type>.<array>[i]` sets one field; `<type>` is the registered name `conjure.scene.local_transform`, one of the aliases `editor.schema` lists (`transform`, `name`, `script`, `sprite_renderer`, `camera`, ...) or a unique registered-name suffix) |
| `component.set_many` | M S | `{sets:[{entity, path, value}]}` -> `{applied, rotations}` (`rotations` `[{entity, rotation}]`: the stored quaternion of each entity whose `local_transform` or rotation the batch writes, 3.5) |
| `component.get` / `component.list` | S | `{entity, path}` -> `{value, type, path, enabled?, kind, scriptKind?, elementKind?}` / `{entity}` -> `{types, count, switchedOff}` |
| `component.set_enabled` | M S | `{entity, type, script?, enabled}` -> `{guid, type, enabled}` (the component's own switch, the check box of its header in the Inspector; `script` is the zero-based entry when `type` is the script component; added 2026-12-27, #427) |
| `component.expect` | S | `{entity, path, expected, tolerance?=0}` -> as `component.get` (reads like it and answers `INVALID_ARGS` with `details {actual, expected}` when the value differs; numbers compare at the field's precision, within `tolerance`; for command files that check what a game did) |
| `asset.import` | M P D | `{source, destination?, importer?, overwrite?, keepUnclaimed?, expectedUuid?, expectedImporter?, options?}` -> `{uuid, path, type, subAssets:[{uuid, name, type}], copied, replaced}` (for `META_INVALID` or `DUPLICATE_UUID`, this command and `asset.reimport` retry registration immediately. If the sidecar is still invalid or its UUID is taken, both refuse with `INVALID_ARGS` before any overwrite or `asset.imported` event. On success use the returned UUID. Only `asset.import` can recreate a missing sidecar. A null in `options` removes that setting; `keepUnclaimed` keeps a file no importer reads as a record with the status `NO_IMPORTER` instead of refusing it; `expectedUuid` and `expectedImporter` refuse an edit in place whose asset is another one by now; a copied glTF model also gets a prefab beside it when the name is free, 13_scene.md 3.13; `source`: an asset path, or a file on disk, a relative one under the project root, D24; synchronous in v1: `asset_database::add_file` + `import`; database mutations are main-thread only, R35. A copy onto a file that is already there is refused before anything is read or written, `INVALID_ARGS` "'<path>' already exists: pass overwrite: true to replace it (undo puts it back)", unless `overwrite` is true; the replaced file keeps its `.meta`, and so its uuid, and `replaced` is true. The copy replaces the file in one step, `write_file_atomic` of 10_core.md C11, so a copy that fails leaves it whole, `IO_ERROR` with the cause; a copy whose import fails is rolled back before the answer: a record it added is dropped, the file and its `.meta` get their old bytes back (or the copy is removed) and an asset that was registered is cooked again from them, a failure of that rollback added to the error's message (D4). Undo removes a copied file (`asset.delete`), or after a replace writes the old file and its `.meta` back (`asset.restore`; a replaced file that had no `.meta`, one the database had not registered, gets its bytes back and keeps the `.meta` and record the import made). Importing a file already inside the project records nothing when it only registers it (amended 2026-12-11, code sweep F090). On a registered file, an importer assigned or switched, or new `options`, that change the `.meta` record only its bytes before and after, undone and redone by a metadata-only `asset.restore` that cooks the source as it is then; a switch or settings change whose import fails writes the previous `.meta` back and cooks the old importer before it answers the import's error (amended 2026-12-22, #341: before, an in-place switch recorded nothing and was taken back only by importing again with the first importer). After a successful cook the command asks the asset manager to reload the asset and each sub-asset whose blob changed, so a loaded asset refreshes even when its type stays the same; an `importer` that gives the asset another type re-types its slot in place: the uuid, its handles and its pin stay, a reference of the old type reads null, and an asset that was loaded or requested loads again as the new type. Amended 2026-12-22, #83: before, an overwrite or an in-place import left a loaded asset's old payload published. The asset and each of its sub-assets that had failed to load are retried as well (`retry_failed`), also when the cook produced the same bytes, as when a missing or corrupt blob is rebuilt with the same hash; #340 left `asset_manager::reload` unchanged; since #347 it also remembers a request made during a load (05 3.3); amended 2026-12-22, #340, #347) |
| `asset.importers` | P | `{}` -> `{importers, count}` (every registered importer with its extensions, its defaults, and its settings in order, each with label, help, and limits: what the Properties panel draws, #425) |
| `asset.move` | M P D | `{moves:[{from, to}], dryRun?, expected?, updateScripts?}` (moves or renames files and folders below `assets://` with their identities and updates the paths that name them; `dryRun` answers what would change: `uses` lists each place in a script that names an old path, with file, line, and whether `updateScripts` rewrites it, `scriptPaths` counts those it can, and its `expected`, sent back, accepts the warnings; editing only, not in a batch; added with #458) |
| `asset.duplicate` | M A P D | `{assets}` -> `{copies:[{from, to}], files}` (files and folders, each copy under a free name beside the original and with ids of its own; editing only, not in a batch; added with #458) |
| `asset.list` / `asset.info` / `asset.create_folder` / `asset.reimport` | P (`asset.create_folder`, `asset.reimport`: M P D) | uuid-or-path based (`asset.list` takes `filter`, `type`, and `subAssets`; `asset.reimport`: `PATH_NOT_FOUND` when the asset's source file vanished, `IO_ERROR` when it cannot be read, checked before the importer is switched, D20; after the cook it reloads the asset and each changed sub-asset, and an `importer` switch can re-type the slot in place, as `asset.import` does; amended 2026-12-22, #83. Failed loads of the asset and its sub-assets are retried as for `asset.import`, also when the cooked bytes are unchanged; amended 2026-12-22, #340. An `importer` that changes the `.meta` is recorded and rolled back as for `asset.import`; a reimport that changes nothing records nothing, and bumps the revision with the scene left clean. A sub-asset's reimport cooks its primary and answers that cook's failure, and an importer switch on a sub-asset is refused, since the two share the primary's `.meta`; amended 2026-12-22, #341) |
| `asset.unload_unused` | P E | `{}` -> `{unloaded}`: `asset_manager::collect()` with the assets the edit scene names held for the call (05 3.5); `BUSY` during an import, not in a batch (amended 2026-12-24, code sweep F178) |
| `asset.delete` | M P D | `{asset \| assets, resolutions?, dryRun?, referenceRevision?, expected?, force?, closeOpenScene?, keepFiles?, previous?}` -> `{uuid, path, closedScene, startupScene}` (**References first** (amended 2026-12-28, #484): `dryRun` with `resolutions: []` lists in `referenceRows` who uses the files; `resolutions` holds one choice per file, `{asset, action}` with `clear`, or `replace` and in `to` the uuid of an asset of the same type; a preview with every choice answers `ready` and `expected`, and the same request with `expected` writes the users and deletes the files as one history step, only while editing. Without `resolutions` the answer lists `brokenReferences`, the users left behind. An empty folder: `{path, folder}`; `assets`: `{assets, count}`, all or none, one history step). An asset whose file is gone is forgotten; while scenes or prefabs name it that needs `force`, and the refusal carries `details {missingSource, path, count, references}`, at most 20 paths. Its undo restores the record and the `.meta`, not the file (amended 2026-12-24, #382, code sweep F734). `keepFiles` names the undo files a redo moves the sources into, and `previous` is what an import's undo puts back; only history may pass the two (D30). The file behind the open scene needs `closeOpenScene: true`; the startup scene raises `warning {code:"STARTUP_SCENE_DELETED"}` (D20) |
| `asset.delete_folder` | M P D | `{path, resolutions?, dryRun?, referenceRevision?, expected?, force?}` (one folder below `assets://` with everything in it, loose files, sidecars, and empty folders included, into the undo folder as one step; `dryRun` reports `fileCount` without sidecars, `fileCountWithMeta` with them, `links` separately, and `missingInUse` for a referenced source absent from the folder. Return `expected` to reject changes to the folder or its uses; `resolutions` as for `asset.delete`, where a file may also `keep` its place or `move` to the folder in `to`; without them a folder with used files needs `force`; a link goes without its target. The preview reports `permanent` and `reason` without reserving storage. If the live request cannot keep an Undo copy, it answers `UNDO_TOO_LARGE` unless it has `allowUnrecorded` (D30). Refused while the open scene, or a file with changes not yet applied in Properties, lies in it; not in a batch) |
| `asset.restore` | M P D | `{path, contentBase64?, metaBase64?, contentFile?, keepFile?, replaces?, deleted?, missingUuid?, missingBase64?, recordOnly?, deferImport?}` -> `{uuid, path}`: the inverse of `asset.delete`, `asset.set`, a legacy `prefab.apply`, and an `asset.import` that replaced a file, and the replay of a copying `asset.import` and of `asset.create_material`; writes the source (and its `.meta`) back from base64, or moves it back from the undo folder, and imports it. `contentFile` names the undo file in place of `contentBase64`, `keepFile` the one the replaced file is moved into, and `replaces` says that the replaced file need not be kept; only history may pass the three, `INVALID_ARGS` otherwise (D30, amended 2026-12-25). The last five are history's as well: `deleted` brings a group back, and `missingUuid` with `missingBase64` the record and the `.meta` of an asset whose file was gone. Both payloads are decoded before anything is written, and each file is replaced in one step (`write_file_atomic`, 10_core.md C11), `IO_ERROR` with the cause. When the `.meta` cannot be replaced after the source was, the source gets its previous bytes back, or is removed when it was new (D4), and the `IO_ERROR` also says when that put-back failed. Over a file that was there, the file and its `.meta` are backed up first: an import that fails puts both back and cooks the old asset again (D4), and undo writes them back. Onto nothing, undo deletes the asset, and an import that fails leaves what it wrote, with the record its import marked failed, to import again once the cause is fixed: the restore that undoes an `asset.delete` carries the asset's only copy, and a step that cannot be taken back whole leaves the history (3.3; amended 2026-12-11, code sweep F090). After the cook it reloads the asset and each changed sub-asset, so undo and redo of `asset.set`, `prefab.apply` and an overwriting `asset.import` refresh what is loaded, and a restored `.meta` that names another importer re-types the slot in place, sub-assets included (amended 2026-12-22, #83: before, a restore left the replaced payload published). Failed loads of the asset and its sub-assets are retried as for `asset.import`, also when the cooked bytes are unchanged (amended 2026-12-22, #340). `metaBase64` alone (amended 2026-12-22, #341) is the undo and redo of an importer change: it restores the `.meta` of the registered primary whose uuid it carries (`INVALID_ARGS` for a sub-asset's path or another uuid, and for neither payload), never writes the source, writes the saved importer and settings over any change made to them outside the editor, keeps the current id of every sub-asset path the `.meta` on disk lists (so references in saved scenes and prefabs resolve), brings back a path only the saved table lists when its id is unused in the current one (a mesh moved during a checkout never gets two paths), keeps the exact saved bytes when no sub-asset id differs, and cooks the current source, or, for settings with no importer, restores `NO_IMPORTER` without a cook. A missing or unreadable source fails it before anything is written. A failure that wrote nothing, or whose rollback put the settings back, sets `details.unchanged`, which lets history keep the step for a retry (3.3) |
| `asset.create_material` | M P D | `{path, baseColor? \| baseColourFactor?, metallic?, roughness?, emissive?, textures?:{albedo, normal, metallicRoughness, occlusion, emissive}, copyFrom?}` -> `{uuid, path, baseColorNames, revision}` (`baseColorNames` lists both spellings. Supply at most one. `copyFrom` copies a material out of a model into a file beside the model, which can be edited, #444) |
| `asset.set` | M P D | `{asset, path, value, materialEdit?}` -> `{uuid, path, previous}` (materials also return `baseColorNames`. On a material without a literal `baseColor` member, `baseColor` and its channels address `baseColourFactor`. `materialEdit` is the Inspector's guard for a material (#444): the asset's path and the stamps of its file and sidecar, so an edit of a file that changed meanwhile is refused; a member that is missing is added and answers `previous: null`; a member of a JSON asset, `.cmat`, `.scene.json` or `.prefab.json`; a file that does not parse as JSON is `INVALID_ARGS`. `path` is written as component paths are, dotted names and `[i]` for an array element (`textures.albedo`, `baseColourFactor[1]`), each name one member: a malformed path is `INVALID_ARGS` before the file is read, and one the asset does not hold is `PATH_NOT_FOUND`. A name holds identifier characters only, so a member whose key contains a dot, such as a scene's or a prefab's component under its registered name (`conjure.renderer.light`), cannot be reached; the raw RFC 6901 pointer form is not offered. The asset is reimported, and a value its importer refuses puts the file and its `.meta` back byte for byte and cooks the asset again (D4). Undo writes the old bytes back; amended 2026-12-11, code sweep F507. The asset and each changed sub-asset are reloaded after the cook, as for `prefab.apply`; amended 2026-12-22, #83. A failed load of either is retried instead; amended 2026-12-22, #340) |
| `prefab.create` | M A P E | `{entity, path}` or `{asset, path?}` -> `{uuid, path}`, and `guid` for an entity (editing-only since D21: the inverse of the entity form unpacks the entity, which `play.stop` would have thrown away). With `asset`, a glTF model's path or uuid, it writes the model's prefab (13_scene.md 3.13), by default beside the model, needs no open scene and leaves the scene as it was. `asset` with `entity` or `uuid`, a taken path, an asset that is no model and a model that needs a new import are `INVALID_ARGS`, a model not imported yet is `BUSY`, and an entity without an open scene is `SCENE_NOT_OPEN` (amended 2026-12-25, code sweep F142, F465) |
| `prefab.instantiate` | M A S | `{prefab, parent?, name?, transform?, count?, guids?:[uuid]}` -> `{guids, prefab}` (`guids`: the root guid of each instance, `count` uuids, none null, in use or listed twice, else `INVALID_ARGS`. A pinned root also fixes the guids of the other members of its instance, nested instances included: each member that carries a `prefab_link` gets a version-8 uuid (RFC 9562 variant) hashed from the root guid, the entry guid its `prefab_link` names and its ordinal among the members linking that guid, depth first in sibling order (`instance_member_guid`), so a command file replays into the same guids throughout, and destroying an instance and instantiating it again with the same root guid gives the same member guids. A derived guid already in use (an entity that left an earlier instance kept it) moves on along a deterministic chain, the next candidate hashed from the previous one, over `entity_count() + 1` candidates (`free_member_guid`), so the request does not fail on it; only two candidates colliding as hashes would leave the last one to `set_guid`'s `DUPLICATE_GUID`. Without `guids` every guid is fresh, and `prefab.revert` keeps the root's guid but still gives the members fresh guids. `STALE_STATE` when the parent was destroyed or a requested guid came into use while the prefab loaded) |
| `prefab.changes` | S | Read-only. `{entity}` on a connected copy root in Edit returns `guid`, `source`, `path`, `nested`, `overrides`, and `changes`. Each row includes an opaque key, display and raw values, and action eligibility. |
| `prefab.apply` | M A P S D | `{entity, change?}` writes one current row or the whole copy to its source. Refuse a read-only mount or a cycle. An inner Apply rejoins the enclosing draft and records the source in project history. |
| `prefab.revert` | M A P S | `{entity, change?}` restores one row. Omit `change` to drop the copy's overrides and keep its root placement and name. Returns `guid`, `entities`, and the number of overrides dropped in `overrides`. Reverting one row can drop none. A draft Revert uses draft history. |
| `prefab.unpack` | M S | `{entity, recursive?}` returns `guid` and `entities`. Nested copies stay connected unless `recursive` is true. |
| `script.create` | M P D | `{name, location?, template?, namespace?}` -> `{path, className, project}`. Creates `<name>.cs` in the assets folder `location` (`scripts` by default, empty for the assets' root, #485) from `Behaviour` (default) or `Empty` in namespace `Game` by default. An existing file is `INVALID_ARGS`. Both create and write supply a missing root `Game.csproj` and try to remove it again if the source write fails. |
| `script.delete` | M P D | `{path, project?}` -> `{path, projectRemoved}`. Deletes the source and its metadata. Undo restores both. `project: true` removes the project file only if it still matches the template and the source scan finds no eligible scripts. |
| `script.read` / `script.write` | P / M P D | `{path}` -> `{path, source}` or `{path, source, meta?}` -> `{path, bytes, created}` (`meta` is the text of the `.meta` that the undo of `script.delete` puts back). Script paths resolve inside the project's assets. Use `assets://enemies/Slime.cs` or a path relative to `assets://scripts`. A new file must end in `.cs` and avoid `bin` and `obj`. Results use asset paths for the source. |
| `script.list` | P | `{}` -> `{scripts:[{path, classes:[{className, line, partial, script, fields}], error?, notCompiled?}], loadedClasses, project}`. The reader follows bases across project sources and considers every conditional branch. The runtime supplies fields and can identify scripts derived from library classes. |
| `script.open` | P | Exactly one of `path`, `class`, or `hash`, plus optional `showInFolder` -> `{path}`. Open the source or show it in the file manager (11_platform.md 4.7). The source reader prefers a partial declaration naming the script base. Multiple whole declarations give `INVALID_ARGS` with the paths. No desktop opener gives `NOT_AVAILABLE`. |
| `script.compile` | P A | `{configuration?}` -> `{succeeded, diagnostics:[{file, line, column, severity, code, message}], durationMs}`. The default is Debug. The editor can create `Game.csproj` or add the UI reference outside undo. It runs the build and any SDK probe off the main thread in the same working directory so both see the same `global.json`. No usable SDK gives `NOT_AVAILABLE` with download guidance. A timeout gives `COMPILE_FAILED`. Check `succeeded` and call `script.reload` to load a current build. See 3.2 for concurrent requests and changed inputs. |
| `script.reload` / `script.gc` | P / P | `{}` -> `{assembly, reloadCount, classes}` (reloads at once, inside the command, through `script_runtime::reload_game_assembly`, or `load_game_assembly` when no assembly is loaded, and emits `script.reloaded`. It loads the output of the last `script.compile` that succeeded, or the Debug output before any; `project.open` forgets the build. `PATH_NOT_FOUND` when nothing was built yet ("run script.compile first"), `STALE_STATE` naming what changed since the build, `IO_ERROR` when what is there is not a file or the runtime cannot load it; amended 2026-12-11, code sweep L-hands-4, and 2026-12-26, #424: no `assembly` argument) / `{}` -> `{status, zombies}` (`collect_garbage`); names per R15 |
| `script.relink` | M S E | `{from, to}` -> `{changed, entities, message}`. Gives every entry of the class `from` in the open scene the class `to`. It writes the name and its hash only, so the values stay. `changed` counts entries, `entities` counts objects. `to` need not exist. Equal names, or no entry of `from`, change nothing: no undo step, and the revision and the unsaved mark stay. `INVALID_ARGS` for an empty name. Added 2026-12-26, #424. |
| `script.attach` | M S | `{entity, className, fields?, entityRefs?}` -> `{guid, className, entryIndex, scripts}` (sugar for `component.add script`; `entityRefs` `[{pointer, guid\|null}]`: each pointer, relative to `fields` as `component.set`'s, is `/<field>` or `/<field>/<index>` (a decimal index without leading zeros; JSON pointer escapes undone in the field name) and must name a value `fields` holds; it is replaced by the packed id of the entity carrying the guid when the command runs, the null entity for a null guid, and the top-level field it names joins the entry's marked entity fields, which a saved script entry carries as `"entityFields"` while no loaded class describes them or they hold a real id, so the scene writer and reader treat those numbers as entity references even while the class's metadata is not loaded (the null script host). Every element of an array field a pointer marks needs an entry of its own, so no number is taken for an entity id unasked. `INVALID_ARGS` for another pointer, a pointer `fields` does not hold, an element of a field that is not an array, an element left unnamed and a guid string that is malformed or all zeros; `ENTITY_NOT_FOUND` for a guid no entity carries; nothing is attached then. The guids are resolved on every run, so the redo, which replays the request, lands on the entities that exist then, as `component.set`'s do) |
| `play.start` | S E | `{requireScripts?, fromHere?}` → `{state, frame, simulationFrame, simulationTime, fixedStepIndex, scriptHost, nonRunningScripts, placed?}` (3.7). Both options default to false. With `requireScripts`, a non-zero count of scripts that cannot run gives `NOT_AVAILABLE` before Play. Only a successful `fromHere` start adds `placed` with `guid`, `name` (GUID if unnamed), and `kind` (`character`, `rigid_body`, or `camera`). |
| `play.stop` / `play.pause` / `play.resume` | S / S / S | Return `{state, frame, simulationFrame, simulationTime, fixedStepIndex}` (3.7). Stop adds `fileChanges` for the session's file edits, grouped into one Undo entry (D21), and `{applied, skipped:[{entity, component, path, reason, message}], undoLabel}` for the pins (3.13). Stop restores the scene load records and dirty flag with the snapshot (D12, 3.7, F043, F473). Scenes loaded during Play disappear, the original scenes return under their IDs, and pending loads and unloads are dropped. |
| `play.step` | A S | `{fixedSteps?}` -> same as `play.state` (PAUSED only: the next frame takes `fixedSteps` fixed steps of unscaled time and runs the steps the time scale makes of them: at TimeScale 0.5 four steps run two, a fraction carries to the next `play.step` of the session, and at 0 none run; it answers once that frame ran, however many steps it ran, 3.7; amended 2026-12-11, code sweep F146) |
| `play.state` | | -> `{state, frame, simulationFrame, simulationTime, fixedStepIndex}` (the play session's clocks, 3.7) |
| `play.persist` | S | `{**entity**, component?, path?, children?}` (no component and no path = ENTITY scope; component without path = COMPONENT; a path = FIELD) -> `{entries, entry, added, promoted, subsumed}`; PLAYING or PAUSED only |
| `play.unpersist` | S | `{entity?, component?, path?, all?}` -> `{entries, removed}`; PLAYING or PAUSED only |
| `play.persisted` | S | -> `{entries:[{entity, name, scope, component, path, children, clientId, pinnedAtFrame, alive, inSnapshot, before, current}]}` (`before` from the snapshot, `current` live; null for ENTITY pins); PLAYING or PAUSED only |
| `editor.theme.list` / `editor.theme.get` | | -> `{active, requested, themes:[{name, builtIn, valid, file?, problems?}]}` / `{name?}` -> `{name, builtIn, valid, file?, theme, problems}` (`theme` is the complete theme document, null for a user file that is no theme document; without `name` the active theme, never the Theme editor's preview, which no command reports; an unknown name is `INVALID_ARGS` with `details.themes`) |
| `editor.theme.set` | | `{**name**}` -> `{active, persisted}` (per-user setting, not undoable; stored with `update_user_settings`, `persisted` false when there is no user configuration folder or the file cannot be written; an unknown or invalid theme is `INVALID_ARGS`; then, as built, `NOT_AVAILABLE` while no `editor_ui_host` is registered, so headless, consistent with `editor.layout.reset`; `theme.changed` only when the active theme changes) |
| `editor.theme.save` / `editor.theme.delete` | | `{**theme**, name?}` -> `{name, file, active}` / `{**name**}` -> `{name, file, active}` (`active` is the name of the active theme afterwards, as in `editor.theme.set` and `theme.changed`; user themes only; built-ins `INVALID_ARGS` "built-in themes are read-only; save a copy under another name"; a theme with problems is `INVALID_ARGS` with `details.problems [{rule, path, message}]`, each path below the argument it came from (`args.name` for a name problem of the `name` argument, `args.theme.<member>` otherwise), so the design's `validation` member is not returned; `save` is `NOT_AVAILABLE` without a user configuration folder; deleting the chosen theme chooses Midnight) |
| `ui.create` / `ui.edit` / `ui.generate` / `ui.get` | M P D / M P D / M P D / P | game UI documents: [`19_ui_system.md`](19_ui_system.md) 20.1 |
| `editor.preferences.get` | | -> `{activeTheme, uiScale, codeLigatures, boxSelection, preciseIntersect, rotationForm, colourForm, undoSteps, undoSizeMib, warnUnrecorded, graphicsBackend, gpuValidation, matchGameExposure, gameShape, gameShapes}` (the user's preferences as this editor holds them, 3.15) |
| `editor.preferences.set` | | `{codeLigatures?, boxSelection?:"intersect"\|"origin"\|"encompass", preciseIntersect?, rotationForm?, colourForm?, undoSteps?, undoSizeMib?, warnUnrecorded?, graphicsBackend?, gpuValidation?, matchGameExposure?, gameShape?}` -> the answer of `get` plus `persisted`. Supply at least one preference or receive `INVALID_ARGS`. Works headless, with no Undo step or event. See 3.8 for box selection and D30 for the Undo limits (16 to 10000 steps and 64 to 65536 MiB). Lower limits apply immediately. `update_user_settings` saves the changes. Without a configuration folder or on write failure the choices last for the session and `persisted` is false. A write failure logs one warning. See [preferences and limits](../handbook/editor/editor/guides/ai-protocol.md#themes-preferences-and-the-layout). |
| `editor.layout.reset` | P | -> `{}` (rebuilds the default layout, 3.14; UI state, not undoable; `PROJECT_NOT_OPEN` on the start screen, which has no layout; `NOT_AVAILABLE` without a UI host, so headless) |
| `input.inject` / `input.clear` | | `{key?, button?, gamepadButton?, gamepad?, axis?, value?, position?, scroll?, text?, modifiers?, action:"press"\|"release"\|"tap", holdFrames?}` (`position` in the editor's window, not in the Game panel's picture; with an invalid argument nothing is injected) |
| `view.screenshot` | A | `{path, width?, height?, camera?, gameUi?=true, format?:"png"\|"jxl", debugView?, waitFrames?}` -> `{path, width, height, frame, format}` (`debugView` as in `view.set_debug_view`, `lit` whatever the Scene panel shows; a relative `path` is relative to the project root, and the answer names the absolute one, D24) |
| `view.set_camera` / `view.get_camera` / `view.focus` | / / S | `{position?, target?, fov?, orthographic?, orthographicHeight?, near?, far?}` / -> same, `mode`, `zoom`, and `autoFar` / `{entity? \| entities?}` (a number for `far` holds the limit there, `null` lets it follow the scene again, which `autoFar` tells; `view.focus` without an argument frames the selection, or the whole scene) |
| `view.pick` | S | `{x?, y?, aspect?}` (normalised viewport) or `{origin, direction}`, `mode?`, `maxDistance?` -> `pick_result` |
| `view.set_debug_view` / `view.debug_view` | | `{mode:"lit"\|"ambient_occlusion"}` / -> `{mode}` (the Scene panel's shading, its Shaded menu; editor state, not undoable) |
| `view.set_mode` / `view.mode` / `view.debug_draw` | | `{mode:"3d"\|"2d"}` -> `{mode, orthographic, zoom}` / -> `{mode, orthographic, zoom}` (`zoom` in percent in 2D, null in 3D) / `{physics?, bounds?, icons?, grid?, gizmos?, info?}` -> all six (the Scene view's own overlays, never in the Game view or a screenshot: `icons` marks lights, cameras, and sound sources, and draws the shapes of lights and cameras, `gizmos` is the transform gizmo and the game camera's frame, `info` the stats card and the cursor chip; Grid, Icons, and Gizmos are on by default, the others off; editor state held in memory, not undoable; `NOT_AVAILABLE` headless without `--offscreen`) |
| `render.resolved_settings` | | `{camera?}` -> `{settings, sources, sceneEntities, ambiguous, postProcessDisabled}`. With `camera` omitted or `"editor"`, the Scene panel skips post-processing in 2D, so `postProcessDisabled` is true in 2D and false in 3D. For `"game"` or a camera entity, the flag follows that camera's own `postProcess` switch. The configured values stay in `settings` in either mode. |
| `physics.raycast` / `physics.overlap_sphere` | S | `{origin, direction, maxDistance?, all?, layers?, includeTriggers?, includeStatic?, ignore?}` / `{center, radius, maxResults?, layers?, includeTriggers?, includeStatic?, ignore?}` (`all` lists hits nearest first, one per part. Edit reads the active project file for layers on every query, including cache hits. A read or parse failure fails the query. A changed table rebuilds the snapshot without changing the open project. Play and Pause query the simulation) |
| `selection.get` / `selection.set` / `selection.clear` | S | `{entities, mode?:"replace"\|"add"\|"remove"}` |
| `selection.box` | S | `{**from**, **to**, style?, precise?, mode?, aspect?, viewportHeight?}` -> `{guids, entities, count, primary, picked, style, precise, viewportHeight?, candidates}`. Uses the Scene camera and the user's box settings unless overridden. `viewportHeight` appears in precise results only. See [Selection by Box](../handbook/editor/editor/guides/ai-protocol.md#selection-by-box) for coordinates, defaults, limits, and examples. No Undo step. |
| `reflection.components` | | `{module?, fields?, includeHidden?}` -> `{components:[{name, module, fields:[{name, type, default, attributes}]}]}` (`attributes.tooltip` is the text the Inspector shows, since 2026-12-25: the editor's own help, else the field's tooltip attribute; `reflection.type` too) |
| `reflection.type` | | `{name}` -> details of a component, reflected struct, or enumeration. A component name, alias, or suffix takes precedence. |
| `reflection.asset_types` | P | `{}` -> `{types:[{name, version, flags, importers, extensions, importOptionsSchema}], importers:[{id, extensions, importOptionsSchema}]}`. Types come from the registry. Importer ids and extensions come from project records, excluding sub-assets. The first readable `.meta` per importer supplies example defaults for the schema. Without an asset database the command returns `NOT_AVAILABLE`. |
| `module.list` / `module.discover` | / | -> `{modules:[{name, version, state, lastError, providedBy}]}` / `{directory}` (relative to the project root when not absolute, D24) -> `{added, rejected:[{manifest, code, message}], warning?}` (`warning` joins the messages; amended 2026-12-23, code sweep F336) |
| `module.load` / `module.unload` / `module.reload` | M E / M / M | `{name}` / `{name, policy?:"refuse_if_in_use"\|"remove_instances"}` / `{name, scope?:"full"\|"managed_only"}`; each only enqueues `module_manager::request_*`, applied at the next frame start (async completion through the `module.state` event; the editor auto-saves the scene and stops play before a reload; R14) |
| `module.build` | P A E | `{name, target?, config?, reload?}` -> `{succeeded, diagnostics, exitCode}` (runs the project's CMake build, by default for the editor's config, through `core::process`, then `request_reload` if requested. `BUSY` while another `module.build`, also of a second editor, runs, and from the start of an export until it has copied the project's add-ons, `engine::lock_addon_builds`; `extensions.build` is read from the project file on disk, as in `project.export`; amended 2026-12-29) |
| `profiler.frame_stats` | | `{frames?}` -> `{cpuMs, gpuMs, systems:[{name, phase, ms}], phases, drawCalls, entityCount, managedAllocatedBytes, managedHeapBytes, managedCollections, managedFullCollections, renderer?, simulationTime, fixedStepIndex, ...}` (`cpuMs`, `averageCpuMs` and `history` are a frame's time less the frame pacer's sleep, which `pacerSleepMs` gives for the latest frame, as the Scene panel and the debug overlay count it: in a paced session the sleep is most of a frame (amended 2026-12-23, code sweep F726); `simulationTime` and `fixedStepIndex` are the engine's clocks since the engine started (`project.open` restarts them), not the play session's, 3.7; `renderer`, in a session with a renderer, holds the last frame's counters, among them `msaaSampleCount`, the MSAA sample count the frame's views rendered with after the device's fallback, 1 when no view rendered; `editor.schema` lists every field) |

**Script builds in a window.** The editor reads `scripting.hot_reload` live. With it on (the default),
a trusted project builds changed scripts in Edit after one quiet second. Enabling it or undoing Off
rechecks saved inputs immediately. During Play or Pause automatic work waits until Stop. With it off,
a current build can still load at open, **Compile scripts** still requests compile and reload, and
Play checks the build before starting. An automatic build reports diagnostics even if a question or
the switch now blocks loading. The editor checks the inputs again before it loads the result. Headless clients
request compilation and loading separately.

**Project Settings Checks.** `project.set_settings` parses the result before saving it. A merge
fails with `INVALID_ARGS` if it breaks a startup check the project passed on disk. The checks cover
the engine configuration and, when enabled, physics and audio. A replacement skips that check so
history can restore earlier settings. Changing Object Layers, Collision Layers, or Sound Groups
during Play returns `WRONG_PLAY_STATE`.

With live rendering defaults, a merge may keep an existing error in `rendering.defaults` only
outside the paths the patch sets. A replacement can also keep errors at paths that had problems
when the editor opened the project. A refusal gives `INVALID_ARGS` with the path and reason. A
successful save updates the live defaults for the next frame. Without the renderer the editor
saves that block unchecked. In every build, a request that would lose a supplied legacy
`rendering.anti_aliasing` to `rendering.defaults.anti_aliasing` returns `INVALID_ARGS`.

A new non-empty `startup_scene` path can name a scene the author has yet to create. The editor
saves it and emits `STARTUP_SCENE_UNKNOWN` if its asset lookup finds no record or a known type
other than a scene. Another spelling of the same resolved path produces no warning.

Events: `log`, `selection.changed`, `play.state`, `scene.changed {revision, label}`, `scene.loaded {path}`, `progress
{operation, fraction, message, waitingFor?}` (export, module builds, and `assets.import` for the imports the start put
off, 3.2), `script.compiled`, `script.reloaded`, `asset.imported`, `module.state {name, operation, ok, clientId, state?,
lastError?}`, `command.executed {clientId, cmd, ok}`, `client.connected`, `client.disconnected`, `events.dropped
{count}`, `warning {code, message}` (R15; codes `UNRECORDED_PLAY_EDIT`, `PLAY_FILE_EDIT` with `cmd` (D21),
`STARTUP_SCENE_DELETED` with `path`, `STARTUP_SCENE_UNKNOWN` with `path` (a `project.set_settings` that names a startup
scene the editor's assets do not hold, or an asset that is no scene; amended 2026-12-22 and 2026-12-23) and
`STARTUP_SCENE_FAILED`, the first line of an `--exec` output whose engine could not load the startup scene (D22),
`PROJECT_OPEN_FAILED` with `project`, a `project.open` that was answered and did not open (D22), `UNDO_HISTORY_RESET`,
the history started new because a change is too large to undo, with `cmd` when that was one command's change, and
`UNDO_STEP_SPLIT`, a group recorded as one step per command (D30, 3.4)), `persist.changed {entries}`, `persist.applied
{applied, skipped, undoLabel}`, `theme.changed {active}`. `STARTUP_SCENE_DELETED` and `STARTUP_SCENE_UNKNOWN` are also
logged at WARN with the event's message: an event reaches protocol clients only, and the Console is where someone who
deleted the scene or typed the path in the window looks (amended 2026-12-22).

Grid-game walk-through (proves completeness; the generic minesweeper-style Grid Sweeper of 17_demo_games.md 2.1): `session.hello` -> `project.create` -> `asset.import`
(cell sprite atlas PNG, UI font) -> `asset.create_material` x3 -> `scene.new` -> `editor.batch`
[`entity.create_many` cells with `overrides` positions from the grid, `entity.create` orthographic
camera] -> `prefab.create` cell/mine -> `prefab.instantiate {count}` ->
`script.create` x3 -> `script.write` -> `script.compile` (fix loop on diagnostics) -> `script.reload` ->
`script.attach` with `fields: {"speed": 5}` -> `component.add rigid_body` / `character_controller` ->
`play.start` -> `input.inject` -> `play.step` -> `entity.get` positions -> `view.screenshot` ->
`play.stop` -> `scene.save` -> `project.set_settings {startupScene}` -> `project.export`.

### 4.5 Header list - `conjure_editor_kit` (`engine/include/conjure/editor/kit/`)

Listed in 3.16.1 ([`04b_editor_widget_kit.md`](04b_editor_widget_kit.md)): `kit.h`, `kit_context.h`, `tokens.h`,
`icons.h`, `paint.h`, `widget.h`, `layout.h`, `controls.h`, `fields.h`, `colour_picker.h`, `containers.h`, `views.h`,
`popups.h`, `input.h`, `record.h`, `catalogue.h`, none including ImGui; the module records are
`conjure/editor/kit_panel_desc.h` in `conjure_editor_core` (3.16.9). The kit adds no protocol command.

## 5. Threading and ownership

- **Main thread** executes everything in `conjure::editor` except: the stdin reader thread (touches
  only its own mutex-guarded deque), the `console_buffer` sink (mutex-guarded ring, called from any
  logging thread), and jobs started by async handlers (PNG encode, import). `project.export` stays on the main thread
  and only looks at the programs it runs (amended 2026-12-24, code sweep F490). `script.compile` runs
  `dotnet` on dedicated threads instead, "dotnet-build" for the build and "dotnet-probe" for its SDK probe, because
  dotnet runs for seconds and would hold a job worker that long (amended 2026-12-11, code sweep F134).
  Async jobs capture by value (guids, paths, bytes) and never touch `editor_context`; completion is
  delivered through `core::jobs::post_to_main_thread()` and consumed in `resolve_completed()`.
- **Ownership chain**: `editor_application` -> `std::unique_ptr<engine::application>`,
  `editor_context`, `protocol_server`, `project_trust` (D27; the context holds a non-owning pointer to it, and
  it outlives every engine restart), optional `headless_runner`. `editor_context` owns
  `command_registry`, `command_dispatcher`, `undo_stack`, `selection_set`, `play_controller`,
  `event_broadcaster`, `editor_camera`, `console_buffer`, `screenshot_service`,
  `editor_module_consumer`; it holds non-owning references set once in `initialise()` to
  `engine::application&`, `engine::project&`, `scene::scene_manager&`, `assets::asset_database&`,
  `core::reflect::type_registry&`, and optional pointers `renderer::renderer*`,
  `physics::physics_world*`, `scripting::script_runtime*`, `modules::module_manager*` that are null when the
  build option is off or the backend is `null` (all taken from `engine::engine_context`, R22). Handlers check
  them and return `NOT_AVAILABLE`.
- Transports own their sockets through RAII `socket_handle`. Panels own only UI state. Commands own
  nothing between calls. No raw owning pointers anywhere.
- `editor_layer` (ui) is pushed onto the engine layer stack and holds a reference to `editor_context`;
  the single ImGui context is owned by `engine::imgui_layer` (R9), drawn by the renderer's ImGui backend
  (area B) and used by the ui library and by module panels through the one context exported from the shared
  engine library (no per-module `SetCurrentContext`, `07_modules.md` D1).

## 6. Failure handling

| Situation | Behaviour |
|---|---|
| Malformed JSON line, invalid UTF-8 among it | `PARSE_ERROR` response with `id:null`; client kept, unless it is the client's first line |
| A client's first line is not a request (not JSON, or JSON without `cmd`) | `PARSE_ERROR` / `INVALID_REQUEST`, then the client is disconnected; its later lines are not read (D24) |
| A first request that is not `session.hello` with the token, on a transport that requires it | `UNAUTHORISED` (the message names `.conjure/ai_token`, never a token), then the client is disconnected (D23) |
| A later `session.hello` with a wrong token | `UNAUTHORISED`; the client keeps the access it had |
| A later `session.hello` with the other token | accepted; the client's access becomes what that token grants (D25) |
| A command without `read_only` from a client that holds inspect access | `UNAUTHORISED` with `details {required, granted}`, before the arguments are validated; nothing runs, the client stays, the request is in the audit log (D25, D26) |
| The token file cannot be written (FAT or exFAT volume, something in the way) | WARN without the token; no `ai_token`; `ai_port` is still written; TCP clients need `--ai-token` (D23). The same, with its own WARN, for `ai_token_inspect` and `--ai-inspect-token` (D25) |
| The audit log cannot be created or written (a folder at its path, a full disk) | one WARN; no records until the project changes; every command runs as usual (D26) |
| The audit log's full file cannot be moved to `ai_audit.1.log` (a folder has the name, a program holds a file open) | the full file is emptied in place: the size bound is kept, its records are not (D26) |
| Line > 16 MiB (`protocol::MAX_MESSAGE_BYTES`) | no later line of the client is read; the requests that arrived before the line are still run and answered, then the final `MESSAGE_TOO_LARGE` response with `id:null`, then the client is disconnected (R15; amended 2026-12-23, #356: the requests ahead of the line were dropped with the client) |
| Missing `cmd` / non-object `args` | `INVALID_REQUEST` |
| Unknown command | `UNKNOWN_COMMAND` with `details.didYouMean` |
| Schema violation | `INVALID_ARGS`; message names the offending path |
| Precondition | `PROJECT_NOT_OPEN`, `SCENE_NOT_OPEN`, `WRONG_PLAY_STATE` (details: current state) |
| Handler failure | response with its code; scene unchanged (D4) |
| `editor.quit {saveChanges: true}` while playing whose `scene.save` fails | the save's error; the editor does not quit and is left in the editing state (the play session is over, its file edits are the undo entry) |
| A file or folder a command needs is missing / exists but cannot be read | `PATH_NOT_FOUND` / `IO_ERROR` (D20); `ASSET_NOT_FOUND` only for an asset reference |
| `asset.delete` of the open scene without `closeOpenScene` | `INVALID_ARGS`; nothing closed, nothing deleted (D20) |
| `asset.delete {closeOpenScene: true}` whose file cannot be removed | the delete's own error (`IO_ERROR`); the scene stays open with its unsaved changes and its undo history, because the file is deleted before the scene is closed (D20) |
| `asset.delete` or `asset.delete_folder` whose files or users changed since the preview | `STALE_STATE`, nothing deleted; preview again (4.4, #484) |
| The exported game does not start (`checkStartup`) | the export fails with `startupCheck` in its details and the earlier game stays; the person whose export it is may keep the new one instead (3.14, #449) |
| The editor ended while a scene had unsaved changes | the next window that opens the project opens the newest copy and asks whether to keep it (3.2, #459) |
| A child fails during an atomic batch | The editor attempts the recorded inverses in reverse order and discards the batch entry. The error carries `details.failedIndex` and `details.batchUnchanged`. A failed inverse or a partial change left by the child makes `batchUnchanged` false. |
| `prefab.create`, `scene.save` or `scene.save_as` while playing or paused | `WRONG_PLAY_STATE` (details: current state); nothing written (D21) |
| `prefab.create`, `prefab.apply`, `scene.save` or `scene.save_as` whose path, or whose prefab, is in the engine's read-only content or a module's | `READ_ONLY_MOUNT`; nothing written (amended 2026-12-16; `19_ui_system.md` 20.1, D167; `modules://` since 2026-12-24, code sweep F034) |
| Async never completes | `TIMEOUT` after 120 s (`--timeout-seconds`), slot freed; not for a request its handler exempted (`async_reply::exempt_from_timeout`: `project.export`, and an `editor.exec_file` while it waits for one), whose frame task answers in every case |
| Client disconnects | open transaction committed; pending async replies dropped (`CANCELLED` logged) |
| A scene edit, `play.start` or history step waited for the start's imports, and another scene was opened or play changed | `STALE_STATE`; nothing changed (3.2) |
| Another project is opened while requests wait for the start's imports | they answer `CANCELLED` (3.2) |
| 9th pending async for a client | `BUSY` |
| An undo or redo step fails | taken back and kept for one retry, then skipped, with the command's own code, `details.blockedLabel` and `details.willSkip`; when it cannot be taken back whole: `INTERNAL` and an ERROR log, entry removed, revision bumped, scene marked changed (3.3). Amended 2026-12-25 (code sweep F756; before, only a step whose first command failed with `details.unchanged` was kept, #341) |
| A change too large to undo | `UNDO_TOO_LARGE`, nothing changed; the window asks its person; with `allowUnrecorded` it runs and the history starts new. When a change that was made first cannot be taken back: `INTERNAL`, the change stands and the history starts new (D30) |
| The undo folder cannot be written | the file is kept in memory with a WARN, or the command answers `UNDO_TOO_LARGE` when it is too large for that; an undone import has no redo (D30) |
| A file that undo moved out of the project has no step any more, and no act deleted it | moved to `<project>/.conjure/recovered/`, WARN with its name (D30) |
| Snapshot restore fails | ERROR log, empty scene, state `EDITING`, never a crash; the session's file edits still become their undo entry (D21) |
| Port busy | fallback ports (3.12); explicit port busy: UI continues without server, headless exits 2 |
| Write backlog | `log` events dropped above 8 MiB (reported), disconnect above 64 MiB |
| `--exec` file missing / invalid | exit 3, before the engine starts (D22); a bad flag is reported first (exit 3), a missing or invalid project too (exit 2) |
| `--project` names a project nobody answered for | headless, `--exec` or `--export`: `PROJECT_NOT_TRUSTED`, exit 2, no engine started, after the checks of the row above; a window: the editor starts without the project and asks (D27) |
| `project.open` of a project nobody answered for | `PROJECT_NOT_TRUSTED` with `details {path, state, prompt}`; nothing scheduled, the open project untouched; in a window the question is raised (D27) |
| A command that runs the project's code, in Safe Mode | `SAFE_MODE` before its handler, for every sender, alone and in a batch; nothing runs. In the window its control is disabled (D27, #486) |
| The answer for a project is revoked between `project.open` and the frame boundary | the restart is dropped with a WARN before the running engine is touched; the client's `pending: true` stays unanswered by a `scene.loaded`, and every client gets `warning {code:"PROJECT_OPEN_FAILED"}` (D22, D27) |
| The new project's engine does not start after a `project.open` | the previous project starts again (none when there was none or it is no longer trusted) and every client gets `warning {code:"PROJECT_OPEN_FAILED"}`; when the previous one fails as well, the editor quits with exit code 2 (D22) |
| The trust store cannot be used (another account could have written it, not JSON, a newer schema, over 4 MiB) | one WARN per read; it counts as empty, so its projects are asked about again; the next remembered answer replaces it (D27) |
| The trust store cannot be written (no per-user folder, a volume without owner-only files, something in the way) | `project.trust` succeeds with `state: "session"` and one WARN; `project.revoke_trust` of a project the store names answers `IO_ERROR` (D27) |
| The startup scene does not load | the editor starts over an empty world; an `--exec` output opens with `warning {code:"STARTUP_SCENE_FAILED"}` and the exit code is unchanged (D22) |
| No `dotnet` SDK | `script.compile` -> `NOT_AVAILABLE` with an actionable message |
| Scripts can't run (no .NET runtime, or it did not start) | `script.reload` and `script.gc` -> `NOT_AVAILABLE`; `script.attach` and `script.list` work, so a scene can still be edited |
| Scripting off (`--no-scripting`, or a build without it) | `script.attach`, `script.reload` and `script.gc` -> `NOT_AVAILABLE` |

## 7. Headless and null behaviour

- `--headless` uses the null platform and audio backend. The editor skips the UI layer factory and
  leaves rendering off. Without `--offscreen`, an explicit `--rhi d3d12` or `--rhi vulkan` logs a
  warning and has no effect. `view.screenshot` and `view.debug_draw` return `NOT_AVAILABLE`.
  `profiler.frame_stats` reports `gpuMs` as null without GPU timings.
- `--offscreen` requires `--headless`. It honours `--rhi` and defaults to `auto`. Use
  `--offscreen --software-adapter` for screenshots without a window. D3D12 uses WARP and Vulkan
  requires a CPU device. Without `--software-adapter`, a request for a real device falls back to
  the null device with a warning. `view.screenshot` then returns `NOT_AVAILABLE` and names the
  missing option (D14).
- A headless session has nobody to ask, so `--project` on a project nobody answered for fails before the engine
  starts (`PROJECT_NOT_TRUSTED`, exit 2) unless `--trust-project` is given, the trust store names the project, or
  `--safe-mode` opens it without its code;
  a session started without a project opens one with `project.trust` followed by `project.open` (D27).
- `platform::input::inject(event)` works on the `null` backend exactly as on `glfw`, so `input.inject` drives
  headless play (R30).
- Unit tests build an `editor_context` over a null-backend `engine::application` and talk to the
  dispatcher directly or through `loopback_transport`.

## 8. Integration points

**Needs**

| Module | Need |
|---|---|
| `core` | `result/error` with error codes; `json::document/value` (yyjson wrapper) with object/array builders, deep copy, pointer-style patching; `reflect::type_registry` enumerating fields (name, type, default, attributes `range/tooltip/hidden`) with `to_json/from_json` per type; `log::add_sink(std::shared_ptr<log_sink>)` / `log::remove_sink`, `log_level`; `jobs::dedicated_thread(name, fn)` for blocking I/O, `jobs::post_to_main_thread`, `parallel_for`; `uuid`; `slot_map`, `flat_hash_map`, `bit_vector` (names per R30); `engine::frame_stats` for the profiler |
| `ecs` | `component_registry` bridging reflection: stable type names, `types()`, `ecs::component_to_json/component_from_json` (R40), `has_raw/add_raw/remove_raw`; query iteration for `scene.query`; `entity_archive` for snapshots and duplicate |
| `scene` | per-entity guid component + `guid_index::find(uuid)`; `structure_version()`; hierarchy with sibling index and `keepWorld` reparent; `create_entities(count, template)`; `scene_serializer::{save,load}_scene`, `save_subtree(entity) -> json`, `instantiate_subtree(json, parent, keepGuids)`, `capture(scene) -> scene_snapshot`, `restore(scene, snapshot)` (guids preserved, 10k entities < 50 ms); world AABB per entity; name/tag/layer queries; prefab create/instantiate/apply/unpack |
| `assets` | `asset_database::add_file` + `import(ids, jobs)` (synchronous, R35), `create_asset`, `move_asset`, `delete_asset`, `write_meta`, `records()`, `find`, `find_by_path`; `asset_manager::reload`, `last_error`, `load_blocking` (permitted inside a frame, R23); material and prefab asset types registered with reflection; `asset_manager::subscribe` events; thumbnails via jobs |
| `renderer` | `create_render_target` + synchronous `read_back` for screenshots (R12); `mesh_asset::cpu_geometry()` (kept in Debug/Development, R11); ImGui NVRHI backend (`imgui_renderer`, `register_texture` for the viewport image); debug draw; per-entity render bounds; viewport render target for the editor camera |
| `physics` | `raycast`, `overlap_sphere`; the fixed loop does not run while the engine is PAUSED (EDITING), so no separate "simulation disabled" flag is needed (R13) |
| `scripting` | `managed_build_runner::build(request, onComplete)`, `script_runtime::set_load_check`, `on_reloaded`, and `set_mode`. The engine embeds `Game/Game.csproj` in `engine/game_project_template.h` and the editor embeds the two `Scripts/*.cs.template` files in `editor/script_templates.h` (03_scripting.md 3.10). |
| `engine` | `application(application_desc)` + `initialise()`, `run()`, `step_frame()`, layer stack, `set_simulation_mode`, `step_fixed(n)` (a forced frame that runs the fixed steps the time scale makes of n, carrying the fraction; amended 2026-12-11, code sweep F146), `fixed_steps_pending()`, `cancel_fixed_steps()`, `engine_time`, `frame_stats` (R13); `project` load/save; `export_pipeline` (R21); `engine_config::headless_defaults()`; `engine_context` service pointers (R22) |
| `platform` | `platform::input::inject(event)` on `null` and `glfw` backends (R30); clipboard |
| `modules` | `modules::module_consumer` interface, `module_manager::add_late_consumer` (the engine has run `load_all` by then; amended 2026-12-23, code sweep F073), `request_load/unload/reload`, `registry()`, module events (R14); `editor_module_consumer` removes a module's commands/panels on detach |

**Offers**: `command_registry` (module-prefixed commands), `panel_registry` / `property_drawer_registry`
for module tooling; `headless_runner` as a CI tool; the `.claude/skills/editor-ai-control` agent skill, generated
from the `editor.schema` dump (below); `conjure_editor` CLI (`--project`, `--headless`, `--exec`, `--out`,
`--keep-going`, `--offscreen` (needs `--headless`; a real device only with the engine option `--software-adapter`,
D14), `--ai-port`, `--ai-stdio`, `--ai-token`, `--ai-inspect-token`, `--timeout-seconds`, `--export`,
`--distribution`, `--overwrite`, `--no-check-startup`, `--trust-project`, `--safe-mode` (needs `--project`; not with
`--trust-project`, `--export`, or `--dotnet`), `--trust-store`, `--no-scripting`,
`--scripting` (an engine flag `HELP_TEXT` lists: it turns scripting on for a windowed session of a project that disables
it), `--dotnet`: a headless session keeps the real .NET script host instead of the null host, for play tests that
run C#; `--user-config <dir>`, added 2026-11-16: the per-user configuration folder instead of the platform's, 3.15).

**The agent skill is generated.** `python tools/generate_agent_skills.py` writes the skill's `commands.md` and the
marked regions of its `SKILL.md` (between `BEGIN GENERATED <id>` and `END GENERATED <id>` comment lines) from
`docs/generated/editor_protocol.json`, the `editor.schema` dump of D15, and the flag lines of `HELP_TEXT` in
`editor_options.cpp`; every other line of `SKILL.md` is hand-written and left as it is. `--check` (CTest
`agents.skills_up_to_date`, label `generated`) fails on drift and holds the hand-written text to three rules: a
backticked command name of a known group names a command or an event, every command flag appears backticked, and the
flag rows of the start table are exactly the `HELP_TEXT` flags. `agents.skills_tool` (label `tools`) is the
generator's self-test. After `conjure_editor_tests --conjure-update-golden` rewrites the dump, rerun the generator
and commit both together.

**Distribution stripping**: the editor is never part of a Distribution build. Root CMake forces
`CONJURE_BUILD_EDITOR OFF` in a single-config Distribution tree; a multi-config generator (the `windows-vs`
preset) builds every configuration from one set of targets, so `cmake/ConjureConfigs.cmake` offers its
Distribution configuration only when `CONJURE_BUILD_EDITOR` is OFF (with the editor on, the tree has `Debug` and
`Development`). `engine/` and `editor/` CMake guard on the option; only `conjure_editor` links the editor
libraries; `tools/check_distribution_symbols.py` fails CI if the Distribution `conjure_runtime` references
`conjure::editor` or `ImGui`; `grep -r CONJURE_EDITOR engine/` must be empty.

## 9. Implementation plan

1. CMake: `engine/src/editor/CMakeLists.txt` with both modules, `editor/CMakeLists.txt`, `tests/editor`
   via `conjure_add_test_module(editor)`; `log_category.h`; `README.md` skeleton.
2. `editor_error.h`, `protocol/protocol_message.{h,cpp}`, `protocol/line_splitter`, golden tests.
3. `editor_command.h`, `schema_validator`, `command_registry` (+ `describe_all`, `schema_hash`).
4. `undo_stack` (transactions, coalescing, budget, frozen) with tests.
5. `editor_context` over null-backend `engine::application`; `event_broadcaster`; `console_buffer`.
6. `command_dispatcher` (sync, async, pending table, timeout, cancel) + `history.*`, `session.*`,
   `editor.*` commands (batch, transactions, wait_frames).
7. `entity_ref`, `reflection_path` (+ `read_at/write_at`), `reflection.*` commands.
8. `entity.*`, `component.*` commands with inverses; test "inverse restores serialised scene exactly".
9. `scene.*`, `project.*`, `selection.*`, `console.*` commands; `selection_set`.
10. `asset.*`, `prefab.*` commands (async import through jobs).
11. `play_controller` + `play.*`, `input.*`; snapshot guard and `warning` event.
12. `editor_camera`, `picker`, `view.pick`, `view.*camera*`, `physics.*`.
13. `screenshot_service` + `view.screenshot` (fake renderer in tests).
14. `script.*` commands against a fake `script_host`; real compile in `tests/integration`.
15. Transports: `loopback`, `stdio`, `tcp` (`net/socket_*`), `protocol_server`, token, port fallback,
    backlog policy.
16. `headless_runner`, `editor_options`, `editor_application`, `editor/main.cpp`; `--export` path.
17. `editor_module_consumer`, `panel_desc.h` / `command_desc.h`, `module.*` commands (R14).
18. UI: `editor_layer`, `editor_workspace` (dockspace, ini layout), `panel_registry`, toolbar, console,
    history, hierarchy (`hierarchy_cache` + clipper), inspector (`property_drawer_registry`), asset
    browser, viewport (`gizmo_controller`, picking), profiler, AI Session panel, export dialog.
19. `tests/benchmarks/bench_editor.cpp`; `docs/generated/editor_protocol.json` dump test;
    `.claude/skills/editor-ai-control` generated from it and `HELP_TEXT` by `tools/generate_agent_skills.py` (CTest
    `agents.skills_up_to_date`, section 8); `tools/check_distribution_symbols.py`.
20. `persist_list` + `play.persist` / `play.unpersist` / `play.persisted`; capture and apply wired into
    `play.stop`; scene module by-guid snapshot component read; Persist panel, inspector pins and markers, toolbar
    and status bar counts (3.13; the two counts were removed on 2026-12-09, when the Persist panel took their job).
21. Default layout, back-buffer clear, Window menu, start screen, layout file per project (3.14).
22. `theme` parse/validate, built-in theme JSON, `theme_applier`, bundled fonts and their licence notices,
    `platform::user_config_directory()`, `editor_user_settings`, theme commands, Theme editor panel, file watch
    (3.15).
23. Widget kit (D28, 3.16.11): phase 0 spike and its decision memo; phase 1 foundation with the bundled fonts, the
    five new roles and read-only code ligatures, migrating the status bar and toolbar; phase 2 shell (dock chrome,
    `panel_shell`, menus and dialogs); phase 3 default layout; phase 4 the remaining panels, module records and the
    include rule by default; phase 5 proof and docs. The integrated caption bar follows on the platform track.

## 10. Tests (`tests/editor/`, target `conjure_editor_tests`, all null backends)

- `test_protocol_message.cpp`: `parse_request_int_string_missing_id`, `parse_rejects_missing_cmd`,
  `parse_rejects_non_object_args`, `serialise_response_golden`, `serialise_event_golden`,
  `error_code_round_trip`.
- `test_line_splitter.cpp`: `partial_line_across_feeds`, `many_lines_one_feed`, `crlf_tolerated`,
  `overflow_flag_at_16mib`.
- `test_schema_validator.cpp`: `required_keys`, `type_mismatch_names_path`, `enum`, `ranges`,
  `nested_objects`, `array_items`, `additional_properties_rejected`, `unsupported_keyword_fails_compile`.
- `test_command_registry.cpp`: `duplicate_name_rejected`, `bad_schema_rejected`, `remove_owned_by`,
  `describe_all_hides_ui_only`, `schema_hash_stable_and_sensitive`.
- `test_undo_stack.cpp`: `record_undo_redo_order`, `new_record_clears_redo`, `transaction_groups`,
  `per_client_transaction_isolation`, `coalesce_same_key_keeps_first_undo`, `no_coalesce_across_names`,
  `byte_budget_evicts_oldest`, `depth_cap`, `frozen_does_not_record`.
- `test_command_dispatcher.cpp`: `unknown_command_did_you_mean`, `invalid_args_before_handler`,
  `requires_scene_without_scene`, `editing_only_while_playing`, `mutates_records_and_bumps_revision`,
  `async_defers_then_resolves`, `ninth_async_is_busy`, `async_timeout`, `cancel_client_drops_pending`,
  `command_executed_event_emitted`.
- `test_batch_command.cpp`: `single_undo_entry`, `atomic_rollback_on_third_child`, `non_atomic_continues`,
  `async_child_rejected`, `nested_batch_rejected`.
- `test_entity_ref.cpp`: `guid`, `path`, `ambiguous_path_lists_candidates`, `stale_guid_not_found`.
- `test_reflection_path.cpp`: `parse_valid`, `parse_rejects_empty_double_dot_bad_index_trailing_dot`,
  `resolve_nested_struct`, `resolve_array_index`, `missing_field_names_segment`, `read_write_round_trip`,
  `enum_by_name_and_int`, `to_string_round_trip`.
- `test_commands_entity.cpp`: `create_assigns_guid_undo_destroys`, `create_with_explicit_guid_redo_stable`,
  `destroy_subtree_undo_restores_children_components_sibling_index`, `rename`, `set_parent_keep_world`,
  `duplicate_undo`, `create_many_10k_with_overrides`, `inverse_restores_serialised_scene_exactly`.
- `test_commands_component.cpp`: `add_remove_set_undo`, `set_many_single_entry`, `set_whole_component`,
  `path_not_found`, `type_mismatch_invalid_args`, `duplicate_add_invalid_args`, `script_fields_path`.
- `test_commands_scene_project.cpp`: `new_save_open_round_trip`, `query_with_without_fields`,
  `hierarchy_depth_limit`, `project_create_open_info`, `set_settings_undo`.
- `test_commands_asset_prefab.cpp`: `create_material_set_undo`, `import_async_reports_sub_assets`,
  `prefab_create_instantiate_apply_unpack_undo`, `prefab.instantiate - a pinned root guid derives every member guid,
  the same on each run` (six literal version-8 guids of a nested instance, the same after destroy and instantiate,
  other guids for another root, and a derived guid in use moving only that member along its chain).
- `test_commands_script.cpp`: `create_from_template_writes_file`, `write_outside_scripts_rejected`,
  `compile_failed_payload_shape` (fake host), `attach_is_component_add`, and as built the two `script.attach`
  `entityRefs` cases (the marked fields survive a save and an open under the null host and a redo resolves the
  guid again; refused pointers, an unnamed element and a bad or unknown guid attach nothing).
- `test_play_controller.cpp`: `file_edits_during_play_one_undo_entry_at_stop` (D21),
  `start_snapshots_and_freezes`, `edits_during_play_discarded_with_warning`,
  `stop_restores_10k_entities_exactly`, `selection_remapped_by_guid`, `step_runs_exactly_n_fixed_updates`,
  `illegal_transitions_wrong_play_state`, `restore_failure_leaves_editing_state`.
- `test_persist_list.cpp`: `pin_requires_play`, `field_component_entity_scopes`, `narrow_pins_subsumed_by_wider`,
  `created_in_play_promoted_to_entity`, `value_read_at_stop_not_at_pin`, `stop_applies_one_undo_entry`,
  `undo_after_stop_restores_snapshot_values`, `destroyed_entity_skipped_and_reported`,
  `list_cleared_on_start_and_after_stop`, `persist_does_not_survive_into_next_play`,
  `prefab_instance_value_becomes_override`, `script_field_path_persists`, `entity_children_flag`,
  `pins_from_protocol_client_recorded_with_client_id`, `restore_failure_drops_captured_values` (as built, each named
  `"persist_list - <behaviour>"`, plus the cases of the gaps 3.13 resolves: an entity pin keeps the children, nested
  entity pins, references to play-created entities, script entity fields (through undo and redo), descendants
  destroyed below an entity moved into a children pin, pins that fail at apply (a value pin, an entity pin that
  restored entities, a failed restore), an open transaction, the selection, `editor.quit {saveChanges}`, a module
  unload or reload, `stop()` without a mode and the `project.open` restart, `persist.changed` on a pin, and the
  `started` flag in `play.persisted`).
- `test_theme.cpp`: `builtins_parse_and_validate`, `contrast_rule_refuses_low_contrast_text`,
  `accent_play_persist_must_differ_in_lightness`, `gradient_stop_counts`, `missing_roles_fall_back_to_base`,
  `user_theme_save_load_round_trip`, `builtin_is_read_only`, `unknown_font_falls_back_with_warning` (as built,
  each `"theme - <behaviour>"`, plus the colour spellings, parse problems by path, the writer and the other rules);
  `test_theme_library.cpp` (the folder, the fallback and its single warning, the last valid version, the watch,
  save and remove), `test_theme_colour_math.cpp` (WCAG examples, CIELAB references, the 34 CIEDE2000 pairs of
  Sharma, Wu and Dalal) and `test_commands_theme.cpp` (`editor.theme.*`, `theme.changed`, the settings file, the
  watch through `tick()`, `project.open`).
- `test_background_imports.cpp` (F732): the batches, the time in a frame, the named large file, a failing file, an
  action that waits and its Cancel, Play's `BUSY`; the held requests are in `protocol/test_protocol_server.cpp`, the
  dialog in `ui/test_editor_workspace.cpp`.
- `test_selection_set.cpp`: `set_add_remove_clear`, `duplicates_ignored`, `changed_event_once`.
- `test_picker.cpp`: `nearest_aabb_wins`, `miss`, `tie_smaller_volume`, `ray_inside_box`,
  `triangle_narrow_phase_beats_bounds`, `sprite_quad`, `physics_mode_delegates`.
- `test_box_select.cpp` covers the three styles, turned bounds, icons, depth, the active entity, modes, and
  `selection.box`. `test_box_precision.cpp` covers clipping, backgrounds, and alpha sampling.
  `ui/panels/test_viewport_panel.cpp` covers preview and release.
- `test_view_range.cpp`: how far the Scene picture shows things, in perspective and orthographic views; the tools that
  ask it with a fixed Far are in `test_box_select.cpp`, `test_scene_view.cpp`, and `ui/panels/test_viewport_panel.cpp`.
- `test_editor_camera.cpp`: `screen_ray_centre_matches_forward`, `focus_frames_bounds`.
- `test_screenshot_service.cpp`: `null_rhi_not_available`, `fake_capture_writes_png_and_replies`,
  `jxl_decodes_to_the_png_pixels`, `format_follows_extension_unless_named`, `unknown_format_refused`.
- `test_console_buffer.cpp`: `ring_wraps`, `read_since_seq`, `min_level_filter`, `thread_safe_sink`.
- `test_event_broadcaster.cpp`: `subscription_filter`, `log_min_level`, `seq_monotonic`,
  `default_subscriptions_exclude_log`.
- `test_loopback_transport.cpp`, `test_stdio_transport.cpp` (injected streams, clean shutdown),
  `test_tcp_transport.cpp`: `two_requests_one_packet`, `request_across_two_packets`,
  `oversized_line_disconnects`, `ephemeral_port_reported`, `token_required`, `backlog_disconnect`.
- `test_protocol_server.cpp`: `events_dropped_counting`, `per_frame_request_cap`, `port_fallback_file`; D23 over
  a real socket: `generated_token_written_private_beside_the_port`, `refused_without_the_token` (no hello, no
  token, an empty, a wrong and an over-long one), `let_in_with_the_token_from_the_file`,
  `generated_token_gates_tcp_alone`, `set_token_rewrites_the_file`, `token_file_that_cannot_be_written`; D24:
  `first_line_not_a_request_disconnects` (an HTTP request with a JSON body among them) on the loopback, TCP and
  stdio, `malformed_line_after_a_first_request_keeps_the_client`. `test_access_token.cpp`:
  `generated_tokens_are_64_hex_digits_and_differ`, `constant_time_equals_every_kind_of_difference`.
  `test_ai_protocol_e2e.cpp`: `tcp_client_reads_port_and_token_and_drives_the_editor` (no log line or event
  carries the token).
- D25: `test_protocol_server.cpp`: `inspect_token_in_its_own_private_file`, `tcp_client_let_in_with_inspect_access`,
  `access_of_tells_the_tokens_apart`, `one_text_cannot_be_both_tokens`, `last_accepted_hello_decides`,
  `ungated_client_can_restrict_itself`, `explicit_token_of_one_level_gates_every_transport`.
  `test_command_dispatcher.cpp`: `inspect_client_refused_before_arguments_are_looked_at`,
  `inspect_client_runs_read_only_commands`, `in_process_clients_have_full_control`.
  `test_command_catalogue.cpp`: `read_only_list_is_pinned`, `inspect_client_refused_every_other_command`, and the
  fixture runner checks that a `read_only` command leaves the snapshot and the shared state as they were.
  `test_command_registry.cpp`: `read_only_refused_with_mutates`. `test_ai_protocol_e2e.cpp`:
  `inspect_only_tcp_client_looks_and_is_refused_every_change`.
- D26: `test_audit_log.cpp`: `format_line_fields`, `token_member_withheld`, `token_kept_out_of_every_text`,
  `line_is_bounded`, `files_stay_within_twice_the_limit`, `oversized_files_removed_on_open`, `file_is_private`,
  `symbolic_link_replaced`, `folder_in_the_way_reported_once`. `test_protocol_server.cpp`:
  `transport_clients_recorded_with_transport_and_access`. `test_command_dispatcher.cpp`:
  `every_request_of_a_transport_client_reaches_the_audit_log` (refused, unknown, asynchronous and batch children
  included; the editor's own requests not).
- D27: `test_project_trust.cpp`: `project_key_one_key_per_folder`, `symbolic_link_is_its_folder`,
  `session_answer_writes_nothing`, `remembered_answer_in_owner_only_store`, `revoke_session_and_store`,
  `store_another_account_may_have_written_not_believed`, `unusable_store_counts_as_empty`,
  `store_keeps_the_newest_answers`, `answer_the_store_cannot_take_holds_for_the_session`,
  `posix_user_state_directory_rule` (run on every host). `test_editor_application.cpp`:
  `no_engine_over_an_unanswered_project` (headless, `--exec`, `--export`), `trust_project_flag_remembers_nothing`,
  `remembered_answer_opens_a_later_run_until_revoked`, `request_open_project_refuses`,
  `revoked_before_the_frame_boundary_is_not_opened`, `can_ask_about_trust`, `windowed_session_starts_without_an_unanswered_project` (`plan_startup`, no window needed). `test_commands_project_trust.cpp`:
  `open_refused_then_trust_then_open`, `trust_session_or_remembered_with_origin`, `trust_needs_a_project`,
  `revoke_leaves_the_open_project_open`, `trust_state`, `create_trusts_only_a_new_or_empty_folder`,
  `not_in_a_batch`, `inspect_client_may_ask_and_not_answer`, `window_is_asked_and_trust_settles_it`.
  `test_editor_context.cpp`: `trust_prompt_raise_close_dismiss`. `ui/test_editor_workspace.cpp`:
  `trust_and_open_sends_trust_then_open`. `test_editor_process.cpp`: `headless_run_exits_2_for_an_unanswered
  _project`, `project_trust_is_remembered_across_runs`. The start of a windowed session without its untrusted
  project needs a real window and belongs to the real-window tier below.
- Safe Mode (D27, #486): `test_safe_mode.cpp` opens a project by `--safe-mode` and by `project.open`, sends the seven
  commands that run code, alone, in a batch, and from a client, saves a scene with scripts, ends the mode again, leaves
  the note of an interrupted move alone, and refuses assets outside the project, an old project's before its file gets
  the new name; it also puts a recovery copy back, duplicates a scene and takes the copy away again, and renames an old
  project file, all without trust;
  `test_script_build.cpp` has a `dotnet` that leaves a file when it runs, and finds none; `test_builtin_commands.cpp`
  names the commands that carry `RUNS_PROJECT_CODE`; `tests/engine/test_application_headless.cpp` and
  `tests/integration/test_module_plugin.cpp` cover the modules; `ui/test_editor_workspace.cpp` the question, the bar,
  and the disabled controls.
- `test_headless_runner.cpp`: `array_and_ndjson_inputs`, `stop_on_first_error_exit_1`, `keep_going`,
  `output_file_contains_events`, `missing_project_exit_2`, `bad_args_exit_3`, `async_pumped_to_completion`,
  `load_command_file_needs_no_engine`, `startup_scene_failure_is_first_line` (D22; `test_editor_application.cpp`
  holds `unusable_exec_file_before_engine_start` and the repair run, `test_editor_process.cpp` the exit codes), and
  a `project.open` whose restart fails for both projects, which exits 2 (`EXIT_STARTUP_FAILURE`).
- `test_editor_options.cpp`, `test_hierarchy_cache.cpp` (`rebuild_only_on_version_change`,
  `filter_keeps_ancestors`, `10k_rows_flat`), `test_reflection_commands.cpp`
  (`every_component_listed_with_fields`, `every_command_has_schema`, `schema_dump_matches_generated_file`).
- `tests/integration/test_ai_builds_grid_game.cpp`: feeds `samples/games/grid_sweeper/commands/build_grid_sweeper.json`
  through `headless_runner`; asserts entity count, components, prefab instances, saved scene, and
  compiled script when `dotnet` is present (otherwise `NOT_AVAILABLE` is the asserted outcome).
- Real-window tier (name tag `[window]`, guarded by `CONJURE_TEST_REQUIRE(precondition::REAL_WINDOW)`, never null
  backends; the gap the 2026-11-12 sweep named): the windowed editor starts, draws 120 frames, resizes, minimises,
  restores and exits 0 with no debug-layer message; the back buffer is cleared; the default layout puts each panel
  inside its dock rectangle; each built-in theme renders its reference screenshot within tolerance; a scripted input
  run pins a gizmo drag during play, stops, and finds the value in the scene and one entry on the undo stack; the
  windowed editor started with `--project` on a project nobody answered for comes up without a project and with
  the trust question (D27). Status (2026-11-17): not built, the whole tier is owed (3.14 as built, code sweep F082
  / F192); the integrator checked these by hand on a real window on 2026-11-17.
- `tests/benchmarks/bench_editor.cpp`: `persist_capture_apply_100`, `create_many_10k`, `snapshot_capture_restore_10k`,
  `hierarchy_rebuild_10k`, `pick_broad_phase_10k`, `dispatch_10k_component_set`.
- Widget kit (D28): `tests/editor/kit/test_<header>.cpp` and the support in `tests/editor/kit/support/`: pure token,
  layout, icon and `GSUB` tests; headless widget, container, ligature and tab-decoration tests; the no-stock sweep in
  six themes; allocation and frame budgets; the structural mockup comparison on every CI run (3.16.10). Since
  2026-12-09 (editor UX round 2, #249): every per-theme kit and panel sweep runs all 15 built-in themes
  (`kit_test::builtin_theme_names()`); the pixel goldens (`kit_visual`) and the structural comparison cover the six
  original themes (`kit_test::GOLDEN_THEMES`), and the structural comparison reads the layout values captured from the
  approved editor (`tests/editor/data/kit_layout/`, `ui/test_default_layout.cpp`) instead of the mockup's geometry.

## 11. Out of scope / future

- Remote (non-localhost) protocol exposure and TLS; the token handshake is the only hook today.
- Multi-scene additive editing in one window; the editor edits the active scene only.
- Per-field JSON diffs for very large components (whole-component before/after is used).
- GPU id-buffer picking for skinned/instanced meshes; collaborative multi-user undo.
- Visual scripting, animation timeline, terrain/particle editors, module marketplace.
- Persist lists that survive between plays or are saved: excluded on purpose (D16); each play starts clean.
- Per-project themes, a theme marketplace, and themes that restyle individual widgets.
- Layouts that a project carries for everyone who opens it; a person's own ones exist (3.14).
- The integrated caption bar (borderless window, native hit-testing, caption buttons): post-MVP platform track of the
  widget kit (3.16.11); the OS title bar stays until then.
- Full text shaping through HarfBuzz and text in languages beyond Latin-1: a recorded future goal (3.16.14); the MVP
  replays only the code font's contextual alternates.
- Designer-made widgets, Conjure UI markup and the Widget Designer: a concept for discussion with the owner, not
  scheduled ([`18_editor_ui_authoring.md`](18_editor_ui_authoring.md)).
