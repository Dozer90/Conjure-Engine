# conjure_editor_core, conjure_editor_kit and conjure_editor_ui

The editor module (`docs/design/04_editor.md`, ARCHITECTURE 7): everything an AI agent or a person needs to edit
a project, as three static libraries, a small hooks archive and one executable. The handbook pages are
`docs/handbook/editor/editor.md` (the architecture), `applications.md`, `user-interface.md` and `widget-kit.md`
beside it; these notes are the short version for people changing the code.

| Target | Contents | Public headers |
|---|---|---|
| `conjure::editor_core` | commands, undo, the newline-delimited JSON protocol (TCP, stdio, loopback), the dispatcher, play mode and play-mode persist, picking, screenshots, the headless runner, themes, user settings and `editor_application` | `engine/include/conjure/editor/*.h`, `.../protocol/*.h` |
| `conjure::editor_kit` | the widget kit (`docs/design/04b_editor_widget_kit.md`, 04_editor.md D28): tokens, typography, icons, the painter, `widget_scope`, the layout core, the frame record, the stock style, and the controls, fields, containers, popups, views and colour editors | `engine/include/conjure/editor/kit/*.h` |
| `conjure::editor_kit_hooks` | `kit/imgui_test_hooks.cpp`: ImGui's four test-engine hooks, linked into the ImGui target's interface | - |
| `conjure::editor_ui` | the Dear ImGui docking workspace, the panels, the property drawers and the ImGuizmo gizmos | `engine/include/conjure/editor/ui/**.h` |
| `conjure_editor` | `editor/src/main.cpp`: command line, `editor_application`, the UI layer; on Windows a GUI program, with its console twin `conjure_editor_cli` built from the same sources for terminals, scripts and CI (04_editor.md D29) | - |

`editor_core` never includes ImGui or sockets in a public header; `editor_kit` and `editor_ui` keep ImGui in `src/`,
and outside `kit/` only the files listed under `kit_only_exceptions` in `tools/style_exceptions.json` may reach it
(`tools/check_style.py`, rule `kit-only`). Nothing here is built in Distribution.

## Layout

```
core/                  editor_context, background_imports, scene_assets, command_dispatcher, command_registry,
                       undo_stack, undo_payload_store (private), script_build and script_move (private),
                       scene_autosave, project_rename and project_lists (private), play_controller, persist_list,
                       play_edit_log, picker, screenshot_service, headless_runner, editor_application,
                       editor_module_consumer, user_settings, editor_ui_host, theme, theme_library,
                       theme_colour_math (private), scene_view, overlay_shapes, object_shapes, box_select and
                       view_range (private), ...
core/themes/           the built-in themes (*.conjure-theme.json) and embed_builtin_themes.cmake, which writes them
                       into builtin_theme_data.cpp in the build tree at build time (core/builtin_theme_data.h)
core/commands/         one file per command group (session, editor, theme, history, console, project, scene,
                       entity, component, asset, prefab, script, play, input, view, render, physics, selection,
                       reflection, modules, profiler, game_ui) plus command_support.{h,cpp}; asset_usage (who names an
                       asset, also the background Used By search in Properties), asset_resolution* (deleting with
                       those users rewritten), asset_move*, asset_duplicate*,
                       asset_undo_files, material_edit and model_prefab hold the larger asset commands
core/game_ui/          game_ui_codegen (private): the C# facades of the project's UI documents (below)
core/commands/commands_project  project.create writes an optional Simple or Empty startup scene in a private world
                       before the project file. Both New forms choose Simple by default when supported and call
                       project.open separately through the existing trust and unsaved changes flow.
                       Every creation adds a missing root .gitignore to the same set of files published under
                       the lock. Existing entries stay untouched. Opening a project only manages the separate
                       .conjure/.gitignore.
                       Simple has a ground, a sky, a sun with shadows, and a camera whose picture is 1.5 stops
                       brighter than automatic exposure alone makes it. These live in the scene, so older
                       projects keep their look.
core/starter_content   Optional starter IDs and game-2d or first-person in project.create read starter/catalogue.json
                       beside the editor. Material dependency discovery uses a private in-memory database. Copies
                       keep their IDs because each project owns its database. Reject occupied paths and duplicate
                       IDs, publish the project last, and take back only unchanged files on failure. There is no
                       mount into the installed packs and no special export rule.
core/example_packs     editor_context owns the list across project changes. A click starts a dedicated transfer
                       thread. The editor reads examples/catalogue.json beside the executable, accepts only the
                       listed bytes, and publishes one verified directory under the user's examples folder.
                       project.create takes the same pack lock as Uninstall and copies a fresh verified snapshot.
                       No command downloads files. Only editor_core includes the system HTTPS backend.
core/commands/starting_objects  entity.create expands a kind once, including the active main camera decision.
                       Entity and the scene row put roots on the ground. Scene keeps the snapped point in
                       2D and over empty sky. On a 3D surface or the ground, solids and sprites stand on
                       it and point and spot lights hang two metres above it. Children start at local zero.
                       A new Point light starts with one metre of Inner Range. The component default stays zero.
core/component_access  component JSON in protocol form (entity refs as guid strings, aliases, suffix lookup); refuses
                       raw changes the scene would not see (parent, children, prefab marker writes, removing the
                       guid) and routes guid, name, layer and disabled through the scene (code sweep F087).
                       entity.create_many returns each copy's guid after overrides. Undo destroys the copies
                       by those guids. Redo starts from the original guids and applies the overrides in order.
core/protocol/         protocol_message, line_splitter, protocol_server, access_token, audit_log, transports (tcp,
                       stdio, loopback)
core/net/              socket.h + socket_win32.cpp / socket_posix.cpp
core/user_paths*       the per-user state folder: user_paths.{h,cpp} + user_paths_windows.cpp /
                       user_paths_posix.cpp
core/opening*          startup display lifetime, launch filters, and handoff
ui/splash*             card, software picture, and the Windows and X11 window backends
kit/                   the widget kit: tokens, layout, record, paint, widget, input, controls, fields, containers,
                       popups, views (tree, list, table, grid, view_frame), colour_picker, gradient_stops,
                       catalogue, kit_context, stock_style, icon_svg and icons, icon_fill (private: the hole
                       mesher), edit_session, widget_look, shaded_line and wordmark (private), typography (private),
                       imgui_test_hooks and item_probe (the hooks archive), builtin_icon_data.h (implemented by the
                       generated builtin_icon_data.cpp)
kit/text/              the typography's font files (font_loader: conjure_text's check_font_data plus the
                       BAKED_CHARACTERS rule), the GSUB replay (glyph_substitution), code_ligatures, ligature_atlas,
                       shaped_run_cache, baked_characters, the characters added when a text first uses them
                       (latin_characters, added_glyphs), accents stored apart from their letter (accents); the sfnt
                       reader (opentype_font, byte_reader) and the font check now live in conjure_text (conjure/text/)
kit/icons/             the built-in icons (*.svg) and embed_builtin_icons.cmake, which embeds them at build time
ui/                    editor_layer, editor_workspace (+ editor_workspace_layout.cpp: the layout file and the
                       default layout; editor_workspace_menus.cpp: menus, shortcuts, dialogs, the unsaved-changes
                       question; editor_workspace_script_menus.cpp: Assets' Compile scripts, the New Script dialog,
                       Entity's Attach Script... and Create Prefab..., their dialogs, and the answers they wait
                       for through support::tracked_command), script_attachment (the same Attach Script checks
                       for Add Component and .cs drops on the Hierarchy, Scene and Inspector), material_drop
                       (a material dropped on an object in the Scene or the Hierarchy), editor_panel,
                       hierarchy_cache,
                       property_drawer, skylight_rows (Planet radius shown and stored in km),
                       gizmo_controller, imgui_frame_scope, start_screen, status_bar,
                       prompt (every question the editor asks), theme_applier, editor_icon (+ generated
                       editor_icon_data.cpp, see docs/handbook/brand.md); private: ui_common (helpers without
                       ImGui), ui_forms (the kit forms of dialogs), project_flow (typed project paths, where a new
                       project goes), new_project_form (name, location, template and packs: New Project
                       tab and File > New Project), project_icon (the icon of a project: its picture, or Conjure's),
                       safe_mode_bar (the line under the toolbar in Safe Mode),
                       own_layouts (layouts.json), folder_picker (name and folder of a new asset), asset_picker,
                       asset_pictures and clip_kinds (what the Assets panel shows of a file), light_handles,
                       scene_picture and scene_overlays (the Scene and Game pictures), module_compat (COMPAT for
                       legacy module panels), display_text.h, path_text.h
ui/panels/             one file per panel; toolbar_panel is the fixed strip under the menu bar, not a dock panel;
                       persist_panel lists the pins of a play session (the toolbar has no Persist pill);
                       theme_editor_panel is the Theme editor;
                       widget_gallery_panel the kit's Widget gallery
```

## Picture Tabs

Picture tabs use the asset UUID to share the Properties panel's pending import edits.
Each canvas can use the renderer's resident texture or hold up to 256 preview tiles,
including one for the full image. The worker handles file reads. The main thread admits
at most one tile upload across the tabs per frame.

## Sound Tabs

A Sound tab uses the same file identity and pending edits as Pictures. A low-priority job opens the
import by payload hash, then scans PCM or decodes a stream in blocks into at most 8,192 peaks per
channel. Closing the tab or replacing the import cancels the read and stops its voice. The job owns
the cache location and its answer, so it can finish after the project closes.
Each tab owns its seek position, loop flag, and listening gain. The editor ends these voices before
Play starts scripts and before releasing the engine. After Stop, listening waits until the last game
voices have faded and the mixer gains are back.

## Model Tabs

A Model tab holds the imported model and its dependencies through the asset manager. It composes
the node matrices in parent order in a private world. Only mesh instances, a ground plane, and
a directional light enter that world. The model's own lights, cameras, and generated prefab stay out.
The display uses the same scene picture and material bindings as Scene. The kit clips wireframe
and collision edges to the last camera that drew the picture.

The workspace gives one changed, visible tab the next available extraction through
`application::preview_world`. Tabs take turns. Beside Scene or Game they wait at least one level
frame and a thirtieth of a second between model pictures. The game keeps its input rectangle.
A held view keeps its target, including any UI already drawn on it. A visible prefab shares the
same turns after its first picture. A prefab drag, flight, or queued capture reserves the frame.
Without a renderer the import settings and measurements remain available.

## Prefab Documents

`prefab.open` returns a document number. The dispatcher routes commands carrying that number
beside `cmd` to the current writable draft through `prefab_target`. Opening a prefab cancels
pending remote mutations, scene requests, and file execution, and drops blocked requests
waiting for imports with a cancellation reply. A screenshot already being encoded can finish.

Draft Undo belongs to the open view. `prefab.save` checks the file again, records the change
in project Undo, and updates the draft's saved position in its own history. As new prefab
versions arrive, the scene and parked drafts follow their dependencies. `prefab.close` needs
explicit discard for unsaved changes. A model's own prefab stays read-only.

For connected copies, `prefab.changes` lists stable keys beside display and stored values.
`prefab.apply` and `prefab.revert` accept a single `change` key. Omit it for the whole copy.
In a writable document, name the document explicitly. Revert uses that document's history.
Apply records the child file in project history and rejoins the parent before committing the
write. Only saving the parent writes its own overrides. Choose Back before undoing an inner
Apply. With a read-only source the copy can still be reverted. Both actions recheck the
mounted file before acting on a row, and only Apply needs write access to the source.

The Inspector's Changes window operates on the displayed copy. Enter invokes Apply All
when enabled and no other control consumes the key. In a scene it includes the root's
name, position, rotation, and scale. Position alone does not enable Apply All. Inside
another prefab it keeps the inner source's own root values. Revert All keeps the copy's
name and placement. Hover the message above the buttons to see the destination path.

## How a command runs

1. A transport yields a line; `protocol_server::poll` parses it (`PARSE_ERROR` and `INVALID_REQUEST` answered
   immediately) and caps requests per frame; the backlog carries over.
   `line_splitter` frames the bytes with a per-line limit and reports an oversized line as a marker at its
   position in the stream; the server marks the client `closing` on `MESSAGE_TOO_LARGE`, on a failed token
   handshake and on a first line that is not a request ("Who may connect"), and ignores the client's remaining
   lines. The last two disconnect at once. After a line past the limit the client is `draining`: the requests that
   arrived before the bad line are still run and answered, then `MESSAGE_TOO_LARGE` is sent as the client's last
   line (`client_state::lastLine`) and the transport is told (#356).
   After a client's first request a line that is not valid UTF-8 is a `PARSE_ERROR` and
   keeps the client connected, like any other malformed line.
2. `command_dispatcher::dispatch`: unknown name -> `UNKNOWN_COMMAND` with `didYouMean`; a command the client's
   token does not open -> `UNAUTHORISED` (see "Who may connect"); the compiled JSON Schema
   of the arguments -> `INVALID_ARGS` naming the path; `REQUIRES_PROJECT`, `REQUIRES_SCENE`, `EDITING_ONLY`,
   `PLAYING_ONLY` -> the matching code before the handler runs.
   A file or folder that is not there is `PATH_NOT_FOUND` in every command and one that exists but cannot be
   read is `IO_ERROR` (`support::unusable_path` for a path on disk, `support::read_failure` for a read through
   the virtual file system; engine `PROJECT_NOT_FOUND` classifies as `PATH_NOT_FOUND`). `ASSET_NOT_FOUND` is an
   asset reference that names no asset (code sweep F656, 04_editor.md D20).
   Use `core::system_error_message` for native file errors so localised Windows diagnostics reach clients in UTF-8.
3. The handler returns a `command_outcome`: result, inverse (mandatory for `MUTATES` without `NO_UNDO`;
   `skipRecording` for a run that changed nothing undoable, such as a reimport with unchanged settings),
   an optional normalised replay and a label. The dispatcher records undo, bumps the revision,
   appends `revision` to the result and emits `scene.changed` and `command.executed`. The inverses and replays
   that `history.undo` / `redo` dispatch neither bump nor emit: the history command does both once per step
   (labelled `Undo X` / `Redo X`, or `... (failed)` after a step that broke off half-way). A mutating handler
   that returns no inverse is a logged `INTERNAL` error, never an abort. Module commands (`command_desc`)
   cannot return an inverse, so their `MUTATES` is registered as `MUTATES | NO_UNDO`.
   Scenes and open prefabs track the saved history entry by identity. Undo and Redo clear the unsaved
   mark there. Replacing the redo branch, clearing history, or editing without an inverse can lose that point.
   `component.set_many` resolves all targets before writing. Undo addresses every edit by the target's
   final guid and restores values in reverse order, even across a guid swap. Local transform edits use
   `scene::storable_rotation`. A batch assembles each rotation before validating it, so intermediate coordinates
   can be zero. A scalar edit can normalise the other coordinates too. Its reply includes the stored rotation,
   and history captures the entire quaternion for undo and redo. An unrelated edit preserves a legacy rotation.
   Only internal history or rollback can restore a saved rotation that a new edit would fail to validate.
   A world-space edit converts only the supplied fields to local space. For a position, apply each ancestor's
   inverse point transform from the root down, skipping ancestors without a transform. This keeps the order of
   rotations and non-uniform scales. Queries and history encode infinities as `"inf"` and `"-inf"`, and NaN as
   null. A position repair can therefore be undone. New `entity.set_transform` inputs still require finite numbers.
   Restoring a deleted subtree takes the prefab reader's path, so an unusable rotation becomes identity with a
   warning. The editor keeps prefab owner guids beside the archive in `prefabOwners` for Undo and
   Persist only. Reparenting removes links to instances left behind. Undo restores those links.
   For a numeric enum edit, the editor checks the reflected names and accepts combinations covered by a flag
   enum's declared bits. The check includes nested fields and arrays. Files can still load older numeric
   values. The Inspector may send them back unchanged with another edit, and undo can restore them.
   An `assets` array selects distinct primary assets for one database removal. The group shares one
   history entry and one preflight of all destinations. Its restores run as an atomic batch.
   `asset.move` previews paths in scripts. A literal must fill the positional or named path argument of
   Scene.Load, Prefab.Find, or AssetRef<T>.Find, optionally qualified by Conjure or global::Conjure. A matching
   fragment gets a warning only. For Scene.Load, both request and additive can come before path.
   Both answers use the same preview token. Only opting in to
   updateScripts changes a script, and scriptPaths counts the replaceable literals.
   Replay requires the original script asset ID at the corresponding path. A new use in
   another script or a replacement with its own ID does not enter the write set.
   `asset.delete_folder` moves an entire project asset folder to one F756 slot. Preview counts ordinary
   files separately from sidecars. References to a missing source, a part or a linked asset still count
   even when no source bytes travel. A registered file link has only its asset row. Confirmation and Redo
   compare sorted names, kinds, sizes and uses. Only confirmation compares file write times.
   A missing source in use sets `missingInUse`. Links move without their targets. Preview refuses
   a detectable mount below the trusted root, above or inside the selected folder. An open scene or
   pending import settings in Properties block removal of their parent folders. The tree, List and
   Tiles send the same preview on Del or Delete. The dry command writes nothing. Before offering Undo
   and again on first execution, the editor checks that it can create and remove an empty directory
   in the actual Undo session. A later refusal never upgrades a reversible choice
   to permanent removal. An unused empty folder with Undo available goes immediately. For any other the one question
   names uses, warns about Missing Script, and takes the choices below. The panel opens the parent if
   the open folder goes. Undo waits for a free name and recreates missing parent folders, refusing
   links along the route. It restores records directly. A watcher can then reimport a model whose
   side files came back. A separate assets root or a refusal by the Undo store requires explicit
   consent for permanent deletion. That path first stages the entire tree
   beside its old name. A partial cleanup names the remaining folder for removal at the next start.

   Both deletes can rewrite the files' users (#484, `asset_resolution*`). A `dryRun` with `resolutions: []` lists the
   used files in `referenceRows`. One choice per file (`clear`, `replace`, and in a folder `keep` and `move`) makes the
   preview `ready`, and the request with its `expected` writes the users, the open scene included, and deletes the files
   as one history step. `STALE_STATE` means that files or users changed since the preview. Applying needs the editing
   state. The Assets panel always sends the preview first. It asks when something uses the file, for the open scene, and
   for a folder that holds files. `asset.duplicate` copies files and folders to free sibling names in frames of its own;
   each copy gets new ids. Above five importable sources, the command publishes one undo step and
   queues the imports. An import failure leaves the group intact. Undo can take the group back while
   imports are pending. Redo queues it again. A second Duplicate waits in `--exec` and returns `BUSY`
   to a connected client while the first group's imports are pending.

   If its source is gone, `asset.delete` can forget a record and any surviving sidecar. References in
   scenes or prefabs require `force`. A refusal reports the full count with up to 20 sorted paths.
   A file that is gone itself counts as nobody's user, here and for a folder, unless it is the open scene's.
   A current file adds script references to its cooked dependencies. Without a script runtime, the editor
   reads the script fields directly from JSON and skips marked entity links. Escaped component names count too.
   During Play the check includes the scene that Stop will restore. For large selections the database releases
   preflight handles beyond 256 sources and finishes the moves and remaining opens before removing any file.
   An incomplete rollback of a source or sidecar also counts as a change in a batch or history step.
   Undo restores the family and sidecar while leaving its source missing. Redo checks for a returned
   source, sidecar changes and changes of ownership before forgetting it again.
   `asset.delete` dispatches a second command: for the file behind the open scene, and only with
   `closeOpenScene: true`, it deletes the file and then runs `scene.close {discard: true}` (D20). The delete comes
   first because it is the step that can fail: a file the file system will not remove leaves the scene open
   with its unsaved changes and its history (and should the close fail, the file is put back through the
   delete's own inverse). Closing clears the undo history, so that path is refused inside a batch, an open
   transaction, an undo or redo step and during play; the asset browser's confirmation dialog is the UI's way
   to send the flag, and it disables its Delete while playing or paused instead of sending a request that would be
   refused. Both ask `editor_context::is_open_scene`, which compares files rather than spellings (`names_asset`: a scene
   opened as `Scenes/Main` on a volume that ignores case is the asset registered as `scenes/main`). Deleting the
   project's startup scene emits `warning {code: "STARTUP_SCENE_DELETED"}`, and a `project.set_settings` that changes
   the startup scene to a path the editor's assets do not hold, or to an asset that was imported as something else than
   a scene, is saved and emits `warning {code: "STARTUP_SCENE_UNKNOWN"}` (`warn_about_unknown_startup_scene`, code sweep
   F651). Each of the two also logs its message at WARN: an event reaches protocol clients only, and the Console is what
   shows it to someone who works in the window. Every command that replaces or closes the open scene (`scene.new`,
   `scene.open`, `scene.close`, `project.open`) passes `support::require_clean_or_discard` first: a scene with unsaved
   changes is `INVALID_ARGS` unless `discard: true` (code sweep F103). `editor.quit` takes `saveChanges` or `discard`
   instead, and refuses `saveChanges` on a scene without a file. The workspace asks Save / Don't Save / Cancel
   (`editor_workspace::guard_action`) and sends what follows the answer with `discard: true`;
   `project_flow::open_project`
   sends it too, because its callers settled the scene first.
   `asset.import` refuses a destination that exists unless `overwrite: true` (D10); the replace keeps the uuid,
   and its undo, like that of an `asset.restore` over an existing file, writes the old bytes and `.meta` back.
   Copying a glTF or GLB into the project creates a sibling prefab. Its sidecar identifies the model,
   prefab, and generated content. Apply records the difference from that export in `modelBase`
   before the file transaction reserves Undo space. Reimport checks the stamp and merges the
   new export with applied edits. It retains lost parts by unambiguous path and kind, moves
   additions to surviving ancestors, and resolves a parent loop by yielding the conflicting
   placement to the export. Undo and Redo use the recorded files without merging again.
   For a model already in the project, pass its path or uuid as `asset` to `prefab.create`. This
   writes a new prefab, optionally at a custom path, with no scene or entity required.
   Drag a model or prefab from List or Tiles to the Scene picture or a Hierarchy row. A model
   uses the prefab stamped with its identity, preferring its sibling. Without one, creation,
   placement and moving the root use one undo entry. The model menu also offers Create prefab.
   During startup imports a drop keeps its release point or parent id while the model and prefab
   become ready. Opening another scene or entering or leaving Play cancels the pending placement.
   Move snapping in 3D rounds x and z and keeps the surface height. In 2D it rounds x and y and keeps depth.
   A full restore merges live sub-asset ids for the same primary just like a metadata restore.
   File history compares the destination, byte count and content hashes before undo and redo.
   Whole-file asset changes also check the uuid, importer and settings. Recooked sub-asset ids can change.
   `asset.set` restores the source alone when the .meta still exists. A move or outside edit leaves the
   affected pair inert with a warning. History uses the database to identify moves without searching
   other folders. A refused copy cannot block restoration of its original. Before a move is registered,
   replay can restore the original pair. The next scan keeps the other pair as a copy and warns.
   Create omits the old root marker from the new file. If that marker changes while the command
   waits for import, Create still refuses the stale request.
   A blocked prefab creation still undoes its scene markers. Redo reconnects
   them if the uuid still belongs to a prefab. Create and Apply replay the recorded bytes and restore the
   corresponding links by entity guid, including earlier links on nested instances. Apply installs the new
   entry guids of added or duplicated members of the applied prefab and leaves nested links alone.
   Apply refuses an instance whose root link no longer names the root entry of its asset (#395).
   Changing the markers dirties the edit scene.
   Script history checks the resolved path, brings a script's `.meta` back with it, and only removes a
   generated Game.csproj while it holds the original template. UI creation checks the document, registry and project settings together.
   An unreadable file is retryable until some part of the step has run. After that, history warns and
   skips that member in both directions. A drag merges only continuous edits of the same file and command.
   History cleans up stale records without asking about references. A folder holding a protected file
   stays on disk. If a path blocks undo of a selection deletion, the warning names it and counts the files.
   No member is restored. Free the path, redo and undo again to recover the entire selection.
   Restores and imports running under undo or redo keep their local failure backups. They only build
   history payloads while a batch needs rollback. An invalid import setting still fails the command.
   A group refuses a damaged or duplicate sidecar that would prevent undo from registering its members.
   A refused full restore is retryable when the first write failed or a refused sidecar was rolled back.
   Asset writes use the filesystem to resolve each existing name and warn once when its spelling
   differs. On a case-sensitive volume, another spelling still denotes a distinct entry. New material
   and prefab commands also refuse a pre-existing source or orphan sidecar. Create > Material
   and `asset.create_material` default each omitted factor independently to white, non-metallic
   and 0.5 roughness. A colour alone makes paint. Imported materials retain their glTF defaults.
   Properties sends one guarded `asset.set` per material gesture. It checks the UUID, path, importer,
   source, and sidecar, validates the result with the importer’s parser, and splices just one value.
   The normal file history retains the original bytes and groups completed edits on Stop.
   The Properties panel reads a material in a job. A number or colour gesture previews its current
   factors in Scene and Game, leaving the source alone until commit. With a failed import it shows
   the last good values read-only. Its reset values are the editor creation preset.
   A material texture slot accepts a texture UUID or asset path. The three data maps offer a
   guarded linear import of a standalone sRGB texture after a progress frame. Pending settings
   on the texture block it. A texture in a model stays read-only.
   Open a model's Materials section for read-only parts. Make a Copy to Change passes the
   part UUID, parent, model path, and cooked payload hash to `asset.create_material` in `copyFrom`.
   It checks the source stamp and sidecar and creates a neighbouring file with the whole descriptor.
   No object changes. The file has its own UUID, preserved across Undo and Redo.
   Missing-source deletion also checks script fields in saved scenes, prefabs and the dirty edit scene.
   When a class is unavailable, a field holding a possible asset UUID is kept conservatively.
   With Play stopped and no import in progress, `asset.unload_unused` releases unheld payloads.
   It temporarily retains loaded references in the edit world, including fields in arrays, prefab
   instances and script sets, without changing pins or initiating new loads.
   What an edit gives to the open scene is loaded and held by `scene_assets` (#390): `scene::on_assets_bound` names
   it, whichever command brought it in. The handles go when another scene is opened, when a save, the start of play or
   `asset.unload_unused` finds no reference left, and when the engine stops. A module that is reloaded, or
   unloaded with `remove_instances`, takes the assets of its own types along that edits brought in, and they are asked
   for again once it is back; one that a loaded prefab or the scene's own file holds still refuses it. During play only the editor's own
   edits count (`editing_work`), and never what a script does inside a command (`script_runtime::runs_game_code`), so a
   game that forgets to load an asset fails in the editor as it does once exported.
   An in-place `asset.import` or `asset.reimport` that assigns or switches an importer, or an in-place
   `asset.import` that changes its settings, records only the before and after `.meta` bytes. Restoring
   an unassigned importer returns the record to `NO_IMPORTER` without a cook. Restoring keeps the exact saved
   bytes unless a later export or external edit added or changed sub-asset ids. Current ids take precedence
   by sub-path so references in saved scenes and prefabs keep resolving. A saved-only path returns only
   if its id is unused in the current sidecar. The saved importer and settings
   overwrite external edits to those fields. Registering a file or importing again with unchanged
   metadata records no undo entry. Reimporting a sub-asset cooks its primary, reports any failure of that
   source and refuses an importer switch because the two share a sidecar.
   Both import commands retry a sidecar that a scan refused as `META_INVALID` or `DUPLICATE_UUID` before
   applying settings or replacing a destination. A refusal names the file and cause and emits no
   `asset.imported` event. If the sidecar was removed, `asset.import` can create a fresh identity while
   `asset.reimport` requires the sidecar. A request by a retained uuid never follows a replacement asset.
   Undo and redo warn when they replace outside importer settings in a sidecar.
   A metadata-only `asset.restore` never writes the source. On failure it reports `unchanged` if no write
   took place or rollback restored the settings. When this is the first command of a step, undo or redo
   leaves the scene clean and reports `blockedLabel` and `willSkip`. A second consecutive failure skips
   the whole entry, including any grouped changes, and warns in the Console. Any intervening history change
   resets the retry. A step that answers `BUSY` with nothing changed only waits, so it stays however often it is
   tried. A partially executed step is discarded. Results and partial errors report the `applied`
   count, its `labels` and the `skipped` labels. Only the History panel sets `countSkipped` by default,
   so jumping to a row stops at the selected edit even when a skipped entry disappears.
   After a successful cook, `asset.import`, `asset.restore` and `asset.reimport` refresh the primary asset and
   changed sub-assets. They retry failed loads, including children whose cooked bytes are unchanged. Switching
   importers can change the type in the same slot, so references expecting the old type then read null.
   An import, restore or `asset.set` whose import fails puts the destination back as it was (F090, F507).
4. `ASYNC` handlers park an `async_reply`; `editor_context::tick` resolves completions once per frame and
   delivers them to the client's sink or transport. At most 8 pending per client (`BUSY`), with the
   `--timeout-seconds` deadline (`TIMEOUT`). A reply completed inside its own handler is matched by ticket
   and returned synchronously. `async_reply::exempt_from_timeout` takes a request out of the deadline when its work may
   take any time and its frame task answers in every case (`project.export`); `headless_runner` and `editor.exec_file`,
   which wait for requests, ask `has_request_without_timeout`. `command_dispatcher::cancel_all` answers everything pending with `CANCELLED`:
   `editor_context::rebind` (project.open) and the context's destructor call it before dropping the frame
   tasks, and a frame task destroyed early (exec_file, wait_frames, compile, module build) releases its
   sink and event client and fails its own reply with `CANCELLED`. Once a request leaves a `project.open`
   pending, `tick` holds the requests polled after it (rebind keeps them) and dispatches them first in the next
   frame, on the new project; an `editor.exec_file` task stops dispatching and is cancelled by the restart (F091).
5. `editor.batch` runs children atomically (inverses rolled back on failure) into one undo entry; the children's
   inverses are collected even while playing or while the batch is itself an undo / redo step, so the rollback
   always works, and only then is it decided whether the entry reaches the stack.
   A transaction or batch keeps the individual labels until close. If the group name or a split suffix alone
   would put a step over the Undo limit, that step keeps its first command's recorded label.
   `editor.begin_transaction` / `end_transaction` group commands per client; `history.undo`, `redo` and `clear`
   and `scene.new`, `open` and `close`, which clear the history, are refused (`INVALID_REQUEST`) while any client's
   transaction is open, the sender's own included (`support::require_no_transaction`, F509). `editor.exec_file` runs
   its file as a private client: a transaction the file leaves open is committed when the task ends, and the task
   stops once its own request was cancelled or timed out. An `editor.wait_frames` whose request is gone leaves at once.

Undo: `undo_stack` stores `{label, undo[], redo[], coalesceKey, clientId}`; `history.undo` dispatches the inverses
with recording suppressed. Coalescing merges consecutive single-command entries of equal key and client (the
inspector's drags), and inside an open transaction merges consecutive records of equal key and command (the gizmo's
drag session is one step however many frames it lasted). Inverses that restore several subtrees
(`entity.destroy_many`) are one `editor.batch` whose children run forwards in ascending sibling order, so surviving
siblings keep their places. The stack keeps at most 1024 steps, about 256 MiB of arguments, and 4 GiB together with
the files its steps keep on disk (the steps and the 4 GiB are the user's to change: `editor.preferences.set`,
`editor_context::apply_undo_limits`); the oldest steps go first. A change too large for that even alone is described
below. Play mode freezes the stack (`D9`): `play.start` captures a `scene_snapshot`, `play.stop` restores it byte for
byte and remaps the selection by guid. Both call `application::restore_configured_time_scale()` (19_ui_system.md 4.6):
`play.start` before the scripts' OnCreate, so a scale OnCreate sets wins, and `play.stop` after OnDestroy, so a game's
`Time.TimeScale` ends with its session.

**Set Game Camera to This View** commits the local position, rotation, projection, and lens through
`component.set_many` as one Undo step. `view_placement::camera_from_view` checks the result against the
renderer's camera axes before accepting it. The context menu uses the clicked camera. View Options uses
the sole selected camera or falls back to `engine::find_main_camera`.

**Play from Here** sets `fromHere` for one `play.start` request. After a script or import delay,
`ui_common.cpp` checks the scene, target, mode, and view again. `play_placement::choose` gives an active
Character Controller priority, then checks selected dynamic Rigid Bodies before falling back to the game
camera. `play_controller::start_from_here` prepares the pose before autosave and applies it once after
the snapshot and Undo freeze, before scripts start. Stop uses the usual restore and pin rules.
See [Starting Play from the Scene View](../../../docs/handbook/editor/applications.md#starting-play-from-the-scene-view).

For [object transfers](../../../docs/handbook/editor/editor/guides/ai-protocol.md#copy-and-paste-objects),
`entity.copy` reads the selected subtrees. `entity.paste` checks the Undo budget before applying scene rows.
Only the UI can move originals with Cut. It checks the clipboard contents, scene, edit revision, and
history revision before grouping the parent changes. A paste in another editor always copies.

Undo reconnects script and reflected entity fields that still hold a former ID of an object the editor
has restored. The history remembers each session ID and the object it named. Only restoring that object
from history or the Play snapshot gives it a new ID. Passing a guid to another object gives it no links.
Clearing a field leaves it empty. While the target is gone, editing another field of the same reflected
component or running Play and Stop can empty its link for good, including on C# `[EcsComponent]` structs.

Prefab Revert keeps the root guid and each child's guid when its prefab link occurs once on both sides. As in
`prefab.diff` and Apply, the object that carries a prefab link counts as that child, also a copy that was added
after the prefab's own one was deleted: links to it lead to the prefab's child then, and back to the copy after Undo.
Repeated nested links and a nested member whose link changes after creating the outer prefab stay
unmatched until #395. Incoming links to them can stay dead until Undo brings those members back.

A change too large to undo (F756): when even an empty history could not hold its record (`undo_stack::fits`), the
command answers `UNDO_TOO_LARGE`, and nothing is changed. `details` holds `label`, `reason`, `neededBytes`,
`limitBytes`, `limit` (`size`: the size limit; `memory`: the most one step may hold in memory; `copy`: the undo folder
did not take a file that is too large for memory) and `allowable`. The same request with `"allowUnrecorded": true` runs
without a record: the result says `unrecorded`, and `editor_context::start_new_history` empties the history with a WARN
and `warning {code: "UNDO_HISTORY_RESET", message, cmd}`, since no older step can be taken back correctly across the
change. Open transactions stay open and empty, and the file edits kept while playing go too. A child of a batch cannot
be allowed, and a step of undo, redo or a rollback is never checked. The asset commands know the size of their files, so
they ask before they change anything (`command_dispatcher::reserve_undo`, `refuse_undo_files`). For every other command
the dispatcher measures the record afterwards and takes the change back through its own inverse, with the selection and
the unsaved mark of before (`put_back`; `command_outcome::before`, which a command that completes later notes itself
with `command_dispatcher::note_scene`); if that fails the change stands, the answer is `INTERNAL` and the history
starts new. A group whose commands fit one by one but not together (a batch, a transaction, the file edits of a play
session, a drop) becomes one step per command, `<label> (2 of 3)`, with a WARN and `warning {code: "UNDO_STEP_SPLIT",
message}` that says how many of its first commands no longer fit (`editor_context::push_undo_step`). When one of them
does not fit even alone, because a limit was lowered meanwhile, the history starts new there; the message says so, and
`UNDO_HISTORY_RESET` follows without a `cmd`.

The window asks about such a change of its own. In a session run by a person the dispatcher hands a refused request of
client 0 that `allowUnrecorded` would let run to the context (`editor_context::raise_unrecorded_prompt`), marks the
answer `protocol_response::asked`, and nobody logs the refusal. `editor_workspace::draw_unrecorded_prompt` shows the
question, after the trust question, a drop's import, the question about scripts outside `assets/`, and the question of
an action that is held, such as a Quit. It says what the change needs and what the limit is, and
**Change Limit...** opens the undo history's limits with the size that would keep it, in the whole MiB the field takes.
**Continue**, or **Delete** for a command flagged `deletes`, sends the kept request with `allowUnrecorded` as if it had
been sent when the question came: another scene or a change of play refuses a scene edit, and unsaved changes made
meanwhile are not discarded; a message then says why nothing happened. **Cancel** leaves no trace. A second refusal
while the question is up is only logged. "Don't Ask Again" sets `warnUnrecorded` false once the person continues, and
such changes then run at once; the commands flagged `deletes` always ask, so their question has no such box.

Before Undo cleans up, expires a copy or rescues a file, it checks every directory below the project. If a link
or junction redirects the route, Undo leaves the files there and warns once per store. Recovery moves to a free
name in a checked directory. On systems without exclusive rename, a private store slot or real directory can
move by ordinary rename after a second vacancy check. Cleanup removes links inside a kept tree as links.
On POSIX each removal uses the same open parent directory as the check. Windows rechecks the directory chain
just before each removal. A concurrent switch during a name-based call is still possible.

Files undo keeps on disk (F756). `undo_payload_store` holds them in `<project>/.conjure/undo/s<process>-<random>/`, one
folder per editor session, made when the first file comes, marked by a lock file and removed with the store; the folder
of an editor that crashed goes when the project is opened next, with a line in the log. `computer.txt` says whose folder
it is: each computer cleans up its own only, since the lock of another one that shares the project may not be seen. It
names the folders of others in the log at every start, with their size, because nobody cleans up after a computer that
got a new name. A folder whose process still runs here stays too: a file server that lost its connection gives the lock
away. A file is **moved** in when a command takes it out of the project and moved back when a step brings it back, so
neither direction takes time or a second copy; it is copied only when the assets are on another drive or their mount is
no folder on disk, under a `.part` name until the copy is complete. An `undo_payload` is the place of one such file,
empty while the file is in the project. A request names it in its arguments and holds it in `command_request::payloads`
/ `command_inverse::payloads`; the arguments alone (`editor.batch`, `support::batch_args`) are not enough to carry one.
Because steps move files, `history.undo` and `redo` count each step they applied anew (`undo_stack::settle_step`): over
the limit the redo steps furthest away go first, then the oldest undo steps. A redone step above the limit stays, and
only a limit that is lowered drops it: it may hold the only copy of a file.

**A file that was moved out of the project is never deleted because its last holder goes.** Deleting is an act of its
own: a limit pushes the step out, the history is cleared or starts new, a new edit drops the redo steps, the editor
closes (all through `undo_entry::expire_files`), a drop that was undone cannot be redone (`undo_stack::drop_redo_tail`;
a drop never overwrites, so its files are copies of what was dropped), or the project has the contents again (a restore
that is done, a rollback carried out to its end, `discard_if_redundant` for a copy). In every other case the payload's
destructor moves the file to `<project>/.conjure/recovered/` under its own name, numbered if that is taken, and a WARN
names it. No sweep touches that folder. While a file moves, a note in the session's folder names it, so the next start
rescues it should the editor end right then. A file that cannot be rescued is renamed in its place to
`kept-<number>-<name>`, which takes no room on a full drive: no sweep deletes such a file, and every later one tries to
rescue it. A folder whose note cannot be read stays as it is. A file that cannot be reached (an unplugged drive) is not
"gone": the step stays. It is gone when the folder of the project answers and the file does not.

A step that fails halfway is taken back with its other direction, newest change first (`dispatch_inverses` and
`dispatch_replays` get both); when all of that works, the step stays and can be tried again. A deletion whose undo is
blocked by something in its place is still in effect: wherever the redo steps go, it moves below the cursor and stays
a step to undo. So does every undo that left files alone, or skipped one it could not read, while it still has a file to
bring back (`asset_edit::blockedRestore`). A model and the prefab generated beside it are one such step.

When an atomic batch fails, `details.batchUnchanged` is true only if the failed child left no change, every
required inverse succeeded and no lasting action went unrecorded. Reads, view changes and selection are exempt.
A file writer that fails without reporting its recovery leaves the answer false. The child's own details,
including `unchanged` when present, still describe that child. The batch excludes a handler's own rollback.
A complete rollback restores the previous unsaved mark even for prefab links. Restoring the mark or taking
back scene edits emits `scene.changed`. A file-only rollback leaves the revision alone during history. Undo and Redo can
retry a first `ui.create` after a held file becomes writable again. Each child checks its destination again in
case an earlier child triggered a change through an event listener.


`support::matches_file` knows a file the editor has written or moved by its size, write time and file id
(`core::vfs::identify_native_file`) and reads it only when they differ. The store gives the contents of a file a number
and notes, per path, which file has them (`undo_payload_store::note_placed`, `contents_at`). Every write the editor
makes to an asset renews that note, so a step still knows its file after other steps wrote it anew. **Whoever takes a
file out of the project, or sets it aside, hands its number on with it** (`source_backup::contents`,
`undo_payload::set_contents`), and whoever puts it back notes that number: by then the note of the path belongs to the
file that took the place, so a search would find the wrong one or none. A moved file was never hashed, so one that
differs counts as changed and is left alone.

`<project>/.conjure` holds what belongs to one machine: the undo files, the cache, the agents' tokens. The editor makes
the folder with a `.gitignore` of `*` when a project opens (`make_state_folder`) and leaves one that is there alone.

The asset commands keep a file there when the files of one request pass 1 MiB together
(`undo_payload_store::INLINE_LIMIT`); smaller ones stay in the arguments as base64, except an imported file (below).
`asset.restore {contentFile}` takes the source from an undo file, `{keepFile}` moves the one it replaces into another,
and `asset.delete {keepFiles}` moves the deleted sources (`undo_file_keeper`, an `assets::deleted_source_keeper`, so
the deletion's own rollback brings them back). Only history may pass them. An import writes nothing for its redo,
whatever its size: its undo moves the imported file into the undo folder. The last few small files (16 KiB each, 1 MiB
together) are also remembered in memory (`undo_payload_store::remember`), so the redo works even when the file was
deleted outside the editor before the undo; for a larger one redo ends there and `history.undo` says so. A file is
replaced in three moves: the new one is written and flushed beside the place, the old one is renamed beside it, the new
one is renamed into the place; the old one goes to the undo folder after that. A file that history brings back never
replaces one the step does not know of. `asset.set` changes its file in place, so it keeps a copy
(`undo_payload_use::COPY`). When the undo folder cannot be written, a command keeps the file in memory with a WARN, or
is refused when it is too large for that; the undo of an import goes through without a redo
(`support::lacks_redo_files`), and the redo of a deletion fails and can be tried again.

Edits while playing (`D21`, code sweep F089). The restore takes back the scene and nothing on disk, so the
dispatcher sorts what a handler returned by the command's flags while the stack is frozen:

- no `ON_DISK`: a scene edit. Not recorded; `play_controller::note_unrecorded_edit` warns once per session
  (`UNRECORDED_PLAY_EDIT`).
- `ON_DISK` (`asset.import`, `asset.reimport`, `asset.create_folder`, `asset.delete`, `asset.create_material`, `asset.set`,
  `asset.restore`, `prefab.apply`, `project.set_settings`, `project.move_scripts`, `script.create`, `script.write`,
  `script.delete`, `ui.create`, `ui.edit`, `ui.registry.edit`, `ui.generate`, `asset.delete_folder`, `asset.move`, and
  `asset.duplicate`, the last two only while editing): a file edit. `play_controller::keep_file_edit` collects the
  inverse and replay
  (warning `PLAY_FILE_EDIT` once per session), and `play_controller::stop` pushes them as one undo entry, `File changes
  during play`; `play.stop` answers the count as `fileChanges`. A batch marks its `ON_DISK` children in
  `batch_state::fileCommands` and hands them over only when it did not roll back.
- After `scene.save` or `scene.save_as` writes an asset, the editor sets an empty `startup_scene` through the
  settings writer without a history step. A settings failure leaves the scene saved, warns and retries on the next
  save. A scene outside the project's assets does not change this setting.
- `prefab.create`, `scene.save` and `scene.save_as` are `EDITING_ONLY`: they tie a file to scene state the
  restore removes.

`ON_DISK` promises that the inverse and the replay touch no scene state (they run after the restore); the registry
refuses it without `MUTATES` or with `NO_UNDO`, and `editor_module_consumer` drops it from module commands.
`prefab.apply` records both versions of the file. Undo and Redo use `asset.restore`, so Redo writes the same
GUIDs instead of capturing the instance again. A rollback during Play can still restore links in the running
scene. After `play.stop`, Undo and Redo of an Apply made during Play leave the restored scene's links alone.

For a connected prefab, Apply and the isolated source's Save share one file transaction. Both record
the exact before and after contents, including any older files converted around the source. Only Apply
can carry changes to the open scene's text. Save checks the asset id, source bytes, and model ownership
again and advances the draft's baseline only when the transaction succeeds. Each open source keeps its
own `draft_watch`. Start it before loading the document's assets. At a safe editing frame, `tick_draft`
can apply one completed batch to that document even when another has already followed the same assets.

Use a short `prefab_target` scope for commands on the visible source. It checks the asset, view token, and
revision before directing the editor's scene, selection, events, and history to that document. The same guard
covers the commands inside batches and replay. Only the project stack records the file change. The local
stack remembers the actual saved entry so a new branch at the same depth still counts as an edit.

Back and project changes resolve each dirty prefab from the inside out. A new source at Save As uses
Create's file pair transaction. Unchanged copies in the level still refer to the old source. File Recovery
keeps a separate lock and deadline for each draft, including a parked parent. It compares the original
asset, source bytes, and nested versions before allowing Save to the same file.

After a code module change, a failed reread can leave a prefab resident without some component values
(#376). The Inspector hides the override count even if it cached one at the same version. Revert and Apply
stay disabled with an explanation. A pending reread hides the count and disables both actions without
logging a repair warning. The commands also refuse placement, Revert and Apply before changing
the scene, history or files. Once a complete copy loads, the Inspector refreshes and the commands can be
retried. A Redo that starts with a refused Apply keeps the entry for a retry. A second refusal skips that
entry. Earlier commands in the same entry still count as a partial replay. A startup scene in this condition
follows the startup failure path below. Repair or rebuild the module and open the scene again without
restarting the editor.

The workspace drops active and displaced scene edits across scene and project changes, Play and Stop.
Other text, including filters and prompts, keeps its caret. Pause and Resume keep the same editing session.

The Inspector and protocol share `component.set_enabled`. Component values remain editable while off. Whole
component and script section pins keep their own switches, including an explicit on when the saved script
has no enabled key. Pins and command comparisons follow the same attachment through compaction. A field
on a Play-only attachment cannot overwrite a restored script, even one of the same class in the same slot.
Shared script fields validate every attachment before a write. Remove resolves them all before
the first callback and rolls the group back if a later attachment is lost.
Field pins keep just their value. Picking ignores off geometry but keeps the light and
camera boxes.

## Collider Queries In Edit

Use `editor_context::query_physics()` for `view.pick` in physics mode, `physics.raycast` (closest
or all hits), and `physics.overlap_sphere`. Check the result before using the borrowed pointer.
A null pointer means physics is unavailable. Finish reading before another query, edit, or frame.
Mesh and bounds picks do not request a physics world.

In Edit the first request builds a read-only world from the scene's current colliders and available
shapes. That request pays for scanning the scene, resolving child colliders, and creating bodies
in a second world. Later requests reuse it. No query advances time or consumes pending simulation
commands. Play and Pause use the simulation directly, so a new body can still be pending until a push.

- `set_scene_dirty` drops the cache even when restoring a clean state. This covers moves, Undo, and Redo.
  Code that writes component values directly must report the edit too.
- Each Edit request reads the selected project file so a saved layer change is visible even after
  an outside edit with the same size and timestamp. A different table rebuilds the snapshot, leaving
  the simulation and the open project alone. A failed read returns an error. Retry after repair.
- Each request checks the scene structure version. A collision mesh asset event clears the snapshot
  even when only the mesh changed. The next request rebuilds the whole view.
- Changing scene state, starting Play, releasing engine work, and rebinding drop the cache and its
  asset subscription. After Stop, the first Edit query reads the restored scene.

## Frame integration

`editor_application` pushes a core layer (`editor-core`) whose `on_update` calls `editor_context::tick`: poll
transports, cancel the requests of disconnected clients, resolve completions, dispatch inbound requests, tick play
/ screenshots / frame tasks (waits, `editor.exec_file`, compiles, module builds, tap releases), forward console
records as `log` events and flush. The UI layer (`editor-ui`) only draws; it is pushed after the engine's
`imgui_layer`, which owns the single ImGui context.

## Scene recovery

In a windowed editing session, `scene_autosave` copies the dirty edit scene after 60 seconds and
at most once a minute while it changes. Entering Play also captures outstanding changes first.
The editor thread serializes the scene. One job replaces a checksummed record below
`.conjure/autosave`, independent of import, Startup Scene and Undo. Save and intentional discard
wait for that writer before removing the copy.

The File Recovery prompt has four answers. Keep leaves the recovered scene open as unsaved changes.
Discard removes the copy. Later leaves the copy on disk for the next time the project opens, and
brings the saved scene back if the copy was open already. Before that it makes sure that the copy
holds the scene as it is now. If either step fails, the recovered scene stays open with its copy.
Later copies of the same scene go to files of their own, so none replaces the one that waits.
Save As... writes the recovered scene to a new file, "<name>_recovered" unless the person changes it,
with a number when that name is taken. If they have worked on a scene since the project opened, the
open scene and its Undo history stay as they are.

A session lock excludes active writers. Each abandoned copy from this computer can open as a dirty
scene. Only a matching original file keeps its path, with a second check before saving over it.
Otherwise the first save needs an unused name. The original name can be reused if the file is missing
and any remaining sidecar or registration belongs to this scene. The prompt shows local time.
Draft text, pending panel options, Undo and simulation state stay out of the copy. Headless,
command file and export runs skip recovery.

## Headless

The runner expands `${project}` in argument strings in member order. Each occurrence of a repeated
key keeps its own value. Keys themselves stay unchanged.

`--headless` runs the null platform, rhi and audio with the script runtime on the null host, so every command
works without a window or .NET (`--dotnet` keeps the real .NET host for play tests that run C#; in every mode
`editor_application::start_engine` adds `bindings::scripting_bindings_subsystem` before `initialise()`, startup
step 16, when the bindings module is built: `CONJURE_EDITOR_WITH_BINDINGS`); `view.screenshot` and
`view.debug_draw` answer `NOT_AVAILABLE` (the first on the null device, the second without `--offscreen`)
and `script.compile` / `module.build` spawn `dotnet` / `cmake` when present (`module.build` always runs the
`cmake` on the PATH; `config` and `target` must be plain names, and only MSVC / GCC / Clang / CMake diagnostic
lines count as errors or warnings; it answers `BUSY` while an export, another `module.build`, or a second editor holds
`engine::lock_addon_builds`).
`--offscreen` requires `--headless` (exit 3 otherwise) and renders without a
swapchain. The editor uses `--rhi` to select the backend, defaulting to `auto`. Add `--software-adapter` for WARP
(`d3d12`) or a CPU driver (`vulkan`). Without it the editor warns and falls back to the null device. Explicit
`--rhi null` needs no software adapter and produces no fallback warning. With `--headless` alone rendering stays
off and the engine warns if a real backend was requested. A screenshot draws the scene
through its camera into a render target (`core/scene_view.h`: `scene_view`, `make_editor_camera_view`,
`resolve_camera_view`; the viewport panel shows the editor camera the same way; the target is `RGBA8_UNORM`, the
runtime swapchain's display-referred format, so the scene reaches it through the blit and the read-back holds
sRGB-encoded bytes, docs/design/19_ui_system.md 13.3), is captured on the main thread
once a frame has been rendered into the target, and is encoded and written on a `core::jobs` job that posts the
completion back; screenshots asked for together are taken one at a time, in request order. A capture still encoding
when the engine restarts or shuts down is written, but its completion goes with that engine's main-thread queue,
and `cancel_pending()` stops `encoding_count()` counting it (code sweep F582). A screenshot is a PNG
(`core::image::save_png`) unless its path ends in `.jxl` or `format` is `"jxl"`: then a lossless JPEG XL from
`renderer::encode_jpeg_xl` at effort 2, spread over the job system's workers (`screenshot_format`,
`screenshot_service::supports`; without the renderer module JPEG XL is `NOT_AVAILABLE`). `--exec file.json`
runs a JSON array or NDJSON of requests through `headless_runner` (exit 0 / 1 / 2 / 3). The file is read and
parsed in `editor_application::initialise` (`headless_runner::load_command_file`), after the arguments and the
project were checked and before `boot_engine` starts the engine, so a missing or malformed file exits 3 without an
engine start. When the engine could not load the startup scene (`engine::application::startup_scene_failure()`),
`run_requests` writes `warning {code: "STARTUP_SCENE_FAILED", message}` as the first output line and the exit code
stays the requests' own; after a `project.open` restart `apply_pending_project_open` emits the same event to every
client (04_editor.md D22). A `project.open` that was answered and then did not open (the restart failed, or the
trust re-check dropped it) emits `warning {code: "PROJECT_OPEN_FAILED", message, project}` to every client (F091).
`--ai-stdio` reads stdin
in 64 KiB chunks through a `line_splitter` on a reader thread whose state is shared through a `shared_ptr`: the
thread is left blocked at exit (documented) and never touches the destroyed transport. Once standard input
has ended and every request that arrived before its end is answered (`protocol_server::poll` keeps the client until
its backlog is empty and `editor_context::holds_work_of` finds nothing of it held, pending or unanswered, #356; what a
client that left opened with a held request is committed at that point, `mLeftClients`),
`protocol_server::stdio_closed()` turns true and a headless `--ai-stdio` editor without a TCP server quits
with 0 (`editor_application::run`). A headless session with a transport is paced
(`make_engine_desc` sets `pacing.paceForcedDelta`, 06_engine_loop.md 3.3): 60 frames a second or `--target-hz`,
so it sleeps between requests; `--exec`, `--export` and a session without a transport run unpaced (F726).
Whenever standard output carries protocol data (`--ai-stdio`, `--exec`
without `--out`, `--export`: `editor_options::stdout_carries_protocol`), `main` replaces the console sink with
one that writes every log line to standard error, so each stdout line parses. The session files
`<project>/.conjure/ai_port`, `ai_token` and `ai_token_inspect` follow `project.open`, and so does the audit log
`ai_audit.log`: `apply_pending_project_open` moves them with `protocol_server::set_project_root`. `initialise` failures exit 3 for `BAD_ARGUMENTS` (an option neither the
editor nor the engine knows, refused by `make_engine_desc` before the project loads) or an `INVALID_CONFIG` a
flag caused, otherwise 2.

Selection: `selection_set::primary()` is the guid named last by the `set` / `add` that last changed the
selection (the lowest remaining guid once it leaves, null when empty); `play.start` names it last in its backup,
so `play.stop` restores it. `editor_context::selection_payload` is the one builder of `{guids, primary}`:
`selection.get` / `set` / `clear` and every `selection.changed` (`emit_selection_changed`) start from it, so all
of them carry `primary` as null for an empty selection, never `""`.

The editor camera can turn about the eye and fly along its view or climb along world Y. A flight step uses
unscaled seconds capped at 0.1 and normalises the combined direction. Its speed is separate from the projection.

Units: `view.set_camera` / `view.get_camera` carry `fov` in degrees; `input.inject {"text"}` is UTF-8 and
injects one text event per code point (`INVALID_ARGS` for malformed bytes).

`commands_input.cpp` validates the whole request before calling `application::queue_game_input`.
A tap queues its presses now. After the `holdFrames` countdown, `tap_release_task` queues the corresponding
releases through the same path. Both bypass editor controls. `input.clear` calls `clear_game_input`, which
changes the generation the task checks before sending. Stop invalidates outstanding taps too, and
`editor_context::rebind` discards old frame tasks on a project switch. See
[Sending input to the game](../../../docs/handbook/editor/editor/guides/ai-protocol.md#sending-input-to-the-game)
and `tests/editor/test_commands_input.cpp`.

## Who may connect

A protocol client with the full-control token has the reach of the user running the editor, so the connection
is what is guarded (04_editor.md D23, D24; the handbook page, section 4.1, has the table of the pieces). A TCP
client must open with `session.hello {token}`. Two tokens are generated when the TCP transport starts
(`protocol/access_token.h`), compared in one place (`protocol_server::access_of`, constant time; the guards that look for a token inside client text use `constant_time_contains` too) and written to
`<project>/.conjure/ai_token` and `ai_token_inspect` through `core::vfs::write_private_file`, readable by their
owner only, before `ai_port` is written beside them. `--ai-token` and `--ai-inspect-token` replace them and gate
stdio and the loopback too. A client whose first line is not a request is disconnected on every transport,
which ends an HTTP request at its request line. Never log a token, put it in an event or quote it in an error;
the tests search for both. A path argument becomes an on-disk path in `support::project_relative_path` only:
relative means relative to the project root.

Scoped tokens and the audit log (04_editor.md D25, D26; handbook section 4.2). The inspect-only token opens the
commands flagged `command_flags::READ_ONLY` and no others: `required_access(flags)` is the rule and
`command_dispatcher::dispatch_internal` applies it before the arguments are validated. Flag a new command only
if it changes nothing clients share, starts no program and loads no code, and add it to the pinned list in
`tests/editor/test_command_catalogue.cpp`. Every request of a transport client is appended to
`<project>/.conjure/ai_audit.log`. The logger withholds tokens, rotates at 4 MiB, and keeps one previous file.
Asynchronous work has an acceptance and an outcome with the same `asyncId`. The editor's own requests stay out.

## Opening the editor

Only the desktop executable opts into the startup card. Help, headless, command files, exports, standard
input protocol sessions, explicit ports (including zero), and explicit credentials skip it. The implicit
server on a normal launch does not. The card uses Midnight colours and bundled fonts independent of the
project, with no ImGui context, rendering device, or project pointers on the card thread.

The window clips the outer corners. The software picture keeps a scaled, one-pixel Midnight edge
(`#121418`) around the panel, including when the project name or activity changes.

On Windows the editor manifest sets PerMonitorV2 before either thread creates a window. The tool window
never requests activation. The first paint after a project or monitor update raises the card once, even
if the monitor stayed the same. Animation leaves the stacking order alone.

X11 uses a separate connection and a managed splash window. Before mapping it, the card requests a
position, declines keyboard input, and asks to stay out of the taskbar and pager. The window manager can
place other windows above it. A `WM_DELETE_WINDOW` request closes just the card.
Wayland controls placement and focus itself, so the editor opens directly there. See
[Startup order](../../../docs/handbook/editor/applications.md#startup-order) for the lifetime of the card.

## Which projects are opened

A project is a `.cnjr` file (#471); `engine::project::locate` finds the one of a folder. A `project.json` of an older
project is renamed by `core/project_rename` alone, after the window's own question, which comes before the trust
question. No command answers it, and `project.open` refuses such a project with the name to give the file.

Opening a project runs its native modules and scripts, so the editor opens one only after somebody answered for
it (04_editor.md D27; handbook section 5.1). `project_trust` holds the answers: for the session in memory,
remembered in the per-user trust store outside every project (`default_trust_store_file()`, or `--trust-store`).
`editor_application::require_trusted` is the one gate, asked by `initialise` (`--project`),
`request_open_project` (`project.open`) and the restart itself; it answers `PROJECT_NOT_TRUSTED`. Answers are
always explicit: the window's question (`editor_context::trust_prompt`, drawn by the workspace),
`--trust-project` for one run, or `project.trust`. A headless, `--exec` or `--export` session cannot ask and
fails with exit code 2. Do not add a command that trusts as a side effect (`project.create` does so only for a
folder it made itself), and route every new way of opening a project through `require_trusted`. The
library never names the user's store by itself: `editor/src/main.cpp` does, so tests remember nothing.

A project can also be opened in Safe Mode, which needs no answer and records none: `--safe-mode`, `project.open` with
`safeMode: true`, or the window's question. Nothing of the project runs then, and three places hold that, so no caller
has to know about it:
- `engine_config::runsProjectCode` is the one truth. The engine starts without the project's native modules, on the null
  script host, and without its script assembly. `editor_context::safe_mode()` reads it from the running engine.
- `editor_application::boot_engine` starts no engine that runs the code of a project nobody answered for.
- `command_dispatcher::check_preconditions` answers `SAFE_MODE` for every command flagged `RUNS_PROJECT_CODE`, whoever
  sends it. `script_build` takes no part (`mCanRun`), and `play_controller::start_checked` refuses too.
A new command that runs a script, a native module, or a build of the project gets that flag, and its name goes into the
list in `tests/editor/test_builtin_commands.cpp`. A command that only reads or edits the project's files does not.

Opening a project also writes files, so Safe Mode checks where. `make_engine_desc` and `request_open_project` refuse a
project whose assets folder lies outside its own folder, links followed: the start makes that folder and writes `.meta`
files in it. An old project's rename waits for the same check (`project_rename` knows its assets folder), at the request
and once more when it runs, so a refused project keeps its file. `boot_engine` repairs an interrupted move
(`undo_payload_store::repair_moves`) only in a project somebody answered for, because the note of the move lies in the
project. For any other project the note stays, and the Console says so.

In the window, the trust question offers Open in Safe Mode first (`answer_trust_prompt_in_safe_mode`). While the project
is open that way, `safe_mode_bar` lies under the toolbar; its Trust and Reload (`trust_and_reload`) trusts the project
and opens it again. Play, F5, Export, Compile Scripts, and Attach Script are disabled, so that nobody presses what would
only be refused.

## User configuration

Per-user preferences (04_editor.md D12, 3.15) live in `<user config>/editor_settings.json`, never in a project:
`core/user_settings.cpp` (`conjure/editor/user_settings.h`) parses, serialises and saves `editor_user_settings`
(`activeTheme`, `recentProjects`, `uiScale` 50 to 300 %, `codeLigatures`, `undoSteps` 16 to 10000 and `undoSizeMib` 64
to 65536 (the limits of the undo history), `warnUnrecorded` (ask before a change too large to undo), `columnWidths` the
dragged widths, `valueForms` with `rotationForm` and `colourForm` how the Inspector shows a value, `assetsView` the
Assets panel's `list` or `tiles`, `boxSelection` what a box in the Scene view selects: `intersect`, `origin` or
`encompass`, and the panels' check boxes `consoleLevels`, `groupDuplicates`, `showOnPlay`, `checkGameStartup`,
`recompileScriptsAfterUi`, `scaleLock`, and `matchGameExposure`). Loading never fails (defaults plus one WARN for a file it cannot use); every change is
`update_user_settings`, an atomic read-modify-write that keeps unknown members, copies an unusable file to
`editor_settings.json.bak` first and never writes over an unreadable one, because several editors share the file.
`editor_application::boot_engine` resolves the folder (`user_config_directory_for`: `--user-config`, else
`platform::user_config_directory()`, else memory only after one WARN) and loads it once, when it creates the context,
before the UI factory runs. `remember_open_project` records the project of a windowed session that is not `--exec` or
`--export` (`records_recent_projects`) at startup and after each successful `project.open`. Tests never touch the real
file: `headless_editor` and `scratch_editor_options` pass a scratch `--user-config`. The per-user *state* folder of
the trust store is a different one (`core/user_paths*`, "Which projects are opened"). Handbook:
`docs/handbook/editor/applications.md`, "User settings" and "Startup order" (the start-screen fall-back,
`falls_back_to_start_screen`, and where `startup_problem()` and the trust prompt apply).

## Play-mode persist

`play_controller` owns the pins (`persist_list.{h,cpp}`, 04_editor.md D16, 3.13) and the play edit log
(`play_edit_log.{h,cpp}`, the Persist table's "Changed by"). `play.persist` / `unpersist` / `persisted` are
`REQUIRES_SCENE | PLAYING_ONLY`, never `MUTATES`. `stop(APPLY_PINS)` captures before `set_script_mode(false)`
(OnDestroy may change the scene), restores, thaws undo, pushes the file edits, then `persist_list::apply` builds one
undo entry, "Persist from play (N)", from existing commands only (`command_dispatcher::run_step`, rolled back per pin
with `rollback_steps`). Pinning a coordinate of the local rotation pins the whole quaternion. The reply names the
stored path. Pins of other coordinates share that entry, so Stop applies and counts the rotation once.
A live object keeps its original level for pins even after reparenting or Keep. Reloading the same scene
can restore a pin by object id. A different level can contain a copy with the same id after Save As. That copy neither inherits
the pin nor sends its own pin back to the original object at Stop. Stop reports the displaced pin as destroyed.
An Inspector edit that promotes item pins on several objects sends one `persist.changed` with the final
list. Each new pin still counts separately.
If a captured entity reference cannot be retargeted at its recorded JSON path, that pin fails
before the component is written. The other pins can still apply.
A running script's `started` and `created` flags are runtime state
(`support::is_script_runtime_state`): `strip_script_runtime_state` removes them wherever a value leaves play (the
capture, `play.persisted`, the edit log, the Persist panel), or the next play would skip OnStart and run OnReload in
place of OnCreate. The UI pins through `play_controller` directly as client 0. Handbook: `applications.md`,
"Play-mode persist and the play edit log"; `user-interface.md`, "Play-mode persist in the UI".

## Physics interpolation in the editor

An entity with a DYNAMIC or KINEMATIC `rigid_body`, or a `character_controller`, carries `interpolated_transform`, and
with interpolation on the scene draws it, and what hangs on it, from that component's poses, which only a fixed step
writes. When the project enables `time.interpolatePhysics`, Play and Resume tell the transform system to wait for
a fixed step past the current `fixedStepIndex`. Both script updates can tell when the first step has run, even before
the editor layer ticks. Pause and Stop turn interpolation off (04_editor.md 3.7, #363, #372).
So while editing, while play is paused and in the frames before the first step after play
starts or resumes, an entity moved with the gizmo or the Inspector is drawn where it is, and a single step shows the
step that ran; an entity moved during a pause does not jump back to where the last step left it when play goes on.

For the Hierarchy's Play markers, `command_dispatcher::note_touched` reads the result guids and the
inverse's entity targets. This includes each `component.set_many` entry (gizmo drags) and the component
restores in a `prefab.unpack` inverse batch. A nonrecursive unpack leaves nested instances unmarked.
The `entity`, `entities` and `sets` keys of an inverse or inverse batch step must name only entities the command changed.

## Themes

Themes (04_editor.md D18, 3.15) are data: `core/theme.cpp` parses, validates (with the private `core/theme_colour_math`)
and serialises a `.conjure-theme.json`. The six optional roles of the kit are derived when a file lacks them
(`derive_theme_roles`). `core/theme_library.cpp` lists the built-ins and `<user config>/themes` and resolves the active
theme; `editor_context` owns it across `rebind`, watches the folder every `THEME_WATCH_INTERVAL_TICKS` ticks and, in
`sync_themes()`, emits `theme.changed` and calls `editor_ui_host::request_theme_refresh()`.
`core/commands/commands_theme.cpp` holds `editor.theme.*` and `editor.preferences.*` (UI state, never `MUTATES`). The 15
built-ins are Midnight (first, the default) and the five other original themes, then nine simple dark variations of
Midnight with their own accent (Emerald to Graphite); each is a file in `core/themes/`. The pixel goldens and structural
references cover only the six originals (`kit_test::GOLDEN_THEMES`); every per-theme kit and panel sweep runs all 15. In
the UI, `editor_layer` owns a `theme_applier` (`ui/theme_applier.cpp`): `apply_style` before the workspace draws
(through `kit_context::apply_theme`, and the back-buffer clear), `load_fonts` at `on_frame_end`. The UI scale is
`ui::editor_ui_scale_for(uiScale, monitor OS scale, rasterizer density)`, read again every frame (Windows raises no
event when a window changes monitor). Handbook: `user-interface.md`, "Themes in the UI".

## The widget kit

The prefab Hierarchy and Inspector call `panel_shell::set_subject` before drawing a document's body.
A nested prefab's `tree_row::openHint` gives the right arrow its tooltip. The arrow and Ctrl+Enter
report `events().open` separately from activation. In read-only sections,
`property_section_props::checkDisabled` locks the switch but leaves the fold available.
Attach Script uses `ui::prompt_option::detail` to explain a disabled choice in the dropdown.

An Inspector picker can filter a popup list by name or detail and keep its None row.
Each opening measures its rows once. Search stays above the scrolling results, filters on a change,
and takes the first enabled match after None on Enter.
An external drop target names the source tree and takes only its released row key.

`kit/` is the library every panel and module panel draws with (04b; 04_editor.md D28). It depends on `editor_core` for
the theme and privately on ImGui and on `conjure_ui` (its `row_layout` places slots with the game UI's `arrange_axis`),
never on `editor_context`, and is whole-archived into `conjure_shared` like every engine library. `editor_layer` owns its `kit_context`, attaches it to the theme applier and makes it current while the
workspace draws (`begin_frame` / `end_frame`: the frame record and the canary count). ImGui is built with
`IMGUI_ENABLE_TEST_ENGINE`, so the four test-engine hooks live in `conjure_editor_kit_hooks`, which the ImGui target
links as an interface dependency; every link that holds ImGui resolves them, the engine and renderer tests included, and
they forward to the probe a test installs (`kit/item_probe.h`). `kit/text/imgui_stb.h`, which only `ligature_atlas.cpp`
and `added_glyphs.cpp` include, compiles stb's rect packer and TrueType rasteriser as ImGui does and silences GCC's
`-Wold-style-cast` around that block (stb's C casts are reported at this file's macro definitions). Every role bakes
`baked_characters.h`; the other Latin letters, signs and shapes of `latin_characters.h` are added to the atlas when a
text first uses them, before it is measured (`added_glyphs`). `theme_applier::upload_glyphs` sends the changed texture to
the renderer at the end of the frame, and `ready_glyphs` keeps room for the next one between frames. Icons honour
`fill-rule` (`icon_fill_rule`, NONZERO or EVENODD, inherited as SVG inherits it): an element with one ring, or with
several rings and no hole, is drawn through ImGui's concave fill as before; rings with holes are bridged and ear-clipped
by the private `kit/icon_fill`, under one work budget per icon mesh (`ICON_FILL_WORK_BUDGET`), and crossing rings fall
back to the per-subpath union. A property row's or group's label is one line: its slot cuts it after the last character
that fits, and `detail::reveal_label` (`kit/popups.cpp`) shows it whole in place while the pointer rests on it. The
kit's tests are `tests/editor/kit/` (goldens labelled `kit_visual`, the conformance suite `kit_conformance`). Handbook:
`docs/handbook/editor/widget-kit.md` ("Typography", "Icons").

## Scripts of an old project

Scripts lie in the project's assets (`conjure/engine/project_scripts.h`). Earlier editors kept them, `Game.csproj` and
the build in `<project>/scripts`. `editor_context::look_for_old_scripts` runs when a project has opened: the window asks
(`script_move_prompt`, drawn by the workspace), and a run without a person logs one warning. `project.move_scripts` is
the only code that moves them. The first move checks the script assembly in the project file against the opened value,
so an outside edit cannot redirect the migration. `src/editor/core/script_move.{h,cpp}` plans the whole move and can
refuse it before the first write. A file that fails later takes the earlier ones back. `Game.csproj` goes last, so a
move that was cut off is offered again. Undo checks each hash and leaves an externally changed file in place.
Redo repeats the same move or refuses, since its undo knows no other files.

## Imports the start puts off

An editor that a person runs in a window (not `--headless`, `--exec` or `--export`) sets
`assets_settings::deferStartupImports` (`editor_application::make_engine_desc`, code sweep F732): the engine imports the
startup scene with what it uses, and lists the project's other new and changed files. `background_imports`
(`editor_context::imports()`) imports those on the main thread, in `editor_context::tick()` after the requests and before
`scene_assets::look_again()`: batches of one source per job thread for 8 ms a frame, one batch at least. A source of
16 MB or more is named in the status bar two frames before its import holds the window up. A `progress` event with the
operation `assets.import` tells each new percent. When the database refuses a whole batch the list ends, and the next
start goes on with it.

A never-imported source has no type, and nobody knows what it uses. So `scene_assets` only moves an asset that waits to
the head of the list, and loads it when its import has changed the records; `look_again()` asks for nothing while they
stay the same. The requests of protocol clients wait in `editor_context::mHeldRequests` until the list is done, each
client's in their order. `session.hello`, `session.ping`, `session.subscribe`, `project.trust`, `project.trust_state`,
`editor.quit` and `project.open` run at once, unless the client has an earlier request waiting; `project.cancel_export`
always does, and answers that client's own `project.export` with `CANCELLED` when it still waits. A `project.export`,
what its client sent before it, and an `editor.quit` or `project.open` behind it, happen although their client leaves.
The Assets panel marks an asset that waits "Waiting to import"; while the imports run its rows follow the records four
times a second.

A held request is meant for the project, the scene and the play session it was sent to. `protocol_request::heldSince`
keeps the last two, and the dispatcher refuses a scene edit, `scene.close`, `play.start` and a step in the undo history
with `STALE_STATE` when either changed, unless a request of the same client changed it (`follow_own_change`). A request
that is itself stale frees what follows it only when it names its scene (`scene.open`, `scene.new`; `is_own_change`). The
requests of an `editor.exec_file` carry the moment of the file's own. `rebind()` answers what waited for the old project's
imports with `CANCELLED`, and with an export also the quit behind it.

What a person asks for that needs listed files waits in `background_imports::wait_for()`: Play for all of them
(`support::start_play`; `play_controller::start` is `BUSY` until then, because a script may load any asset), opening a
scene and placing a prefab for those they use. These go first, for 100 ms a frame. With five small files or fewer they are
imported in the next frame and nothing is shown; for more, or a large one, `editor_workspace::draw_import_wait` shows the
count with Cancel, which drops the action and leaves the imports running. Whatever the person asks for next through
`guard_action` drops it too.

The action comes after the held requests, which were sent first (`editor_context::requests_go_first`): all of them for
Play, and for a scene or a prefab those that can change the scene or the play state
(`command_dispatcher::changes_scene_or_play`). While there are any it waits for the whole list. It happens in the tick
after the last of them ran, and after what they started has ended (`protocol_request::goesFirst`): an
`editor.exec_file` answers when its last command ran. After half a second of that alone the dialog shows, whatever the
number of files. What such a request changed is looked at when the action's turn comes. A scene that got unsaved changes
since the person decided is not dropped: the workspace asks for the opening anew, with its question. A prefab is not
placed when another scene is open or the play state changed. Then, and when a scene fails to open, the window says why
in a message (`refuse_action`).

`project.export` checks its folder at once, then tells the step `import` until the list is done, and its own first step
after that.

## The build of the scripts

`editor_application` attaches `script_build` before the startup scene. It checks the editor's own
`.conjure/scripts/bin/<configuration>/Game.dll` against `build.json`. The standalone runtime uses the project's
`scripting.assembly` setting. `script.reload` requires a current build. The runtime load check also permits
a native module reload to reuse the bytes already loaded.

A normal window with Scripting → Hot reload on (the default) builds on opening if needed and after a second without
another script change while editing. Turning it on, including through Undo, checks the saved scripts immediately.
Turning it off leaves a verified opening build available. An automatic build already in progress still reports
diagnostics. Only loading its output waits for the switch and any open question. The script tooltip tells the
person how to use a saved change while the switch is off. Compile scripts, the Play button and explicit protocol
commands remain available in a trusted project.
`request_play()` waits for a usable build. The protocol's `play.start` calls `allow_play()` instead and can return
`BUSY` or `STALE_STATE`. See `docs/design/04_editor.md` 3.2 and `tests/editor/test_script_build.cpp`.

The Inspector and Console use `script_build::section()`. It caches the section by class hash, using the current
declarations, the last loaded fields and paths from `classes.json` and the build diagnostics. The shared
`engine::script_section_status()` also decides when an export can warn about a missing class. Only a confirmed
absence offers Locate and Remove. An unread list defers that decision. A failed build preserves the offer when
the last build note and a complete scan prove a deletion without any new or edited source to check. A current
loaded build can settle a loss even if the reader could not finish another file.

Locate resolves the file and class in the workspace, then groups an optional
`asset.import` and the scene edit in one history entry. `script.relink` uses the same replacement plan for the
open scene. History changes only class names and hashes so restored objects keep their remapped references.
Remove edits only the selected slot. See `test_script_build.cpp`, `test_commands_script.cpp` and the
Inspector and workspace tests under `tests/editor/`.

## The workspace and the Scene and Game pictures

`editor_layer` attaches between two engine frames, so `on_attach` loads the project's layout with no ImGui frame open,
then registers itself as the context's `editor_ui_host`; `on_detach` saves the layout unless the context moved on to
another project. `editor_workspace::draw` builds the default layout with DockBuilder when the layout file has none,
submits the dockspace, the menu bar, the toolbar and the status bar (both `kit::viewport_bar`s), the panels (by index,
as a panel may open another), the shortcuts, the dialogs and the two questions the context holds, paints the dock
chrome, and writes `project://.conjure/editor_layout.ini` when ImGui asks (`io.IniFilename` stays null). A modal dialog
blocks all five global shortcuts, including on the frames when a panel opens or closes it. Without a project the start
screen replaces everything below the menu bar, the status bar included.

The start screen (`start_screen`) draws the wordmark, version, and three tabs in a `kit::screen`
column up to 558 px wide. `kit/wordmark` keeps the flame mesh and its colours until the width changes.
Only **Recent Projects** shows `mRecentProblem`. **Open Project...** is available on all three tabs,
so a failure there uses the shared `mOpenProblem`.

**Example Projects** uses WinHTTP on Windows and loads the system's `libcurl.so.4` on Linux for
online downloads. An empty release tag selects a local archive. Both paths go through the same
size, digest, and file checks. New Project... on an installed row calls `new_project_form::select_example`
before switching to **New Project**.

Recent Projects lights one row at a time, the one the pointer or the keyboard moved to last, and Enter opens that one:
`kit::detail::reach_row` gives the row under the pointer the keyboard too. Each row says when its project was opened
(`recent_project::lastOpened`, worded by `display::time_ago`). New Project and File > New Project both draw
`new_project_form`. Templates and packs share a row. A partial tick selects the rest, while dependencies
stay ticked until their owners are released. Create keeps a copy of the optional IDs across save prompts.
It starts where `project_flow::default_location` says: the folder the last new project went into
(`newProjectLocation` of the user settings), else beside the open or the most recent project, else
`platform::user_documents_directory()`. A drive that is away never holds the editor up: jobs look for those folders and
for the files of the recent projects (`project_flow::recent_files`, shared with File > Recent projects), a frame waits a
moment for them and goes on without the answer, and a row shows its project's folder until its file is known. Every
project's icon goes through `draw_project_icon` (`ui/project_icon.cpp`): the picture `recent_icons` has for a row that is
drawn, or Conjure's icon. No recent project is open, so there is no asset database to ask: a job reads the project file
and the picture it names, one project after the other, and only a picture inside the project's own folder, since
nobody answered for the projects in that list.

A question is a `prompt` (`conjure/editor/ui/prompt.h`), never a dialog drawn by hand: fill in its title, lines, fields
and buttons and hand it to `editor_workspace::show()`, which puts it up when no other popup is open. `prompts` holds the
ones that several places ask. Enter presses the PRIMARY button, never a DESTRUCTIVE one, and Escape the last PLAIN one.

A person's own layouts (`ui/own_layouts`, 04_editor.md 3.14) are the entries of `<user config>/layouts.json`: a tree of
splits and tabs by panel name, written under `layouts.lock`. The project's layout file stores the id of the one in use.
A file that is damaged or was changed by another editor turns saving off instead of being replaced.

Only the Scene panel supplies a `selection_outline` with its picture. Each outermost selected entity and
its active descendants share a group. The panel resolves their membership again on every update and reuses
the request when it is unchanged. Consecutive meshes sharing an asset need one lookup per picture. A
selected mesh or sprite awaiting a silhouette can use its box. A sprite whose alpha rounds to zero
contributes no silhouette. A click takes effect after the queued picture's marks. Dragging a selection box
uses the preview through the release frame. Selected icons and previews get an accent ring immediately
outside the disc. With Icons off the ring stays alone. No camera, light or sound gets an outline from its
pick bounds. Mesh and sprite silhouettes still draw and use the previous draw's editor and framebuffer scales.

Show on Play remembers the front tab in each group for one Play session. Stop can restore the tab that Game
covered while another panel keeps the keyboard. A change of tab in Game's group, a move or close of either
panel, or a change of layout cancels that return. An open popup delays the return so a preview draft survives
Stop. A popup also keeps the keyboard and prevents Game from reclaiming a hidden pointer on focus.
The workspace holds IDs across frames because a node can disappear.

The Scene and Game panels use `ui/scene_picture` to size a `scene_view` in framebuffer pixels. Game's preview menu
uses `editor.preferences.set` with `gameShape`. The local `gamePreviews` list keeps names, hidden rows, and custom
sizes. Apple and Android ticks edit the same draft as other presets. Each hidden device choice is stored by model
and orientation, so models with matching sizes remain independent. The kit scrolls the choices above Customise...
and keeps the action on the keyboard path. After a failed save the draft opens from the session's rows, but
the next save compares the file with the last saved list. A competing list replaces the rows and preserves a
still-visible local choice. Other settings writes leave the original preview data alone when it is unchanged.

Free Aspect takes the panel, a ratio fits within it, and a pixel size scales to fit without changing the
target resolution. The project aspect ratio frames the picture inside that screen. The renderer queues the view with
`renderer::submit_view` and its `imgui_renderer` registers the colour texture. The format is set at construction
(`picture_format`,
passed on to `scene_view::ensure`, where another format makes a new target): the Game panel's is `RGBA8_UNORM`,
display-referred like the runtime's swapchain, so a game's UI can draw after the blit; the Scene panel keeps the default
`RGBA8_SRGB`, because it draws no game UI (docs/design/19_ui_system.md 13.3). Playing or paused, every frame the Game
panel draws it hands the application the game UI's GAME surface (`engine::application::set_game_ui_surface`, 19 14.8,
6.5 and 4.5): the picture's rectangle in window coordinates, the map onto the pixels of the target drawn this frame,
and that target (`game_ui_surface::pictureTarget`), which the game
UI draws into. A game whose camera goes keeps the target: the renderer's UI-only view clears it to black under the game
UI (19 13.18), and the panel shows the picture while the game UI draws a list, the "No camera" notice only when it does
not. Paused, the game UI still draws and protocol input still reaches it; only a person's input stays with the editor.
Its `update()` empties the surface (`game_ui_surface::hidden()`) when no game runs (editing) or the panel was not drawn
since the last update (hidden or closed); a panel with no area hands over an empty surface too. A headless editor has no
Game panel, so the surface stays the window, onto which the editor draws no game UI: a `view.screenshot` of camera
"game" in a game with no camera names a target of its own as the game picture until its capture, at the size of the game
UI's surface; with a Game panel it reads the panel's target, following the target the panel hands over while it waits.
Such a request ends with `STALE_STATE` when the game stops, its game UI stops painting or the panel is hidden while it
waits, so it never holds the screenshots behind it.

With a camera, `view.screenshot` through "game" or an entity includes the visible game UI by default.
The request chooses the camera immediately. Extraction takes its pose from the same frame as the objects,
including movement inherited from parents and physics interpolation, even at `waitFrames: 0`.
Only the lit capture frame requests a `GAME_UI` display. SYNC lays out the visible screens at the camera
viewport size, inside any black bars, without moving the live Game surface. Edit never opens registered screens.
Set `gameUi` to false for the scene alone. That requires a camera even when a menu is visible.
The free editor camera always omits the game UI.
A camera removed during a wait gives `STALE_STATE` if still missing at capture. The game view needs an
enabled camera. Asking for a camera by entity still lets you inspect it while it is off.

The Scene panel queues the editor camera in `update()` every
frame it is open, so it stays the renderer's
first view; its view sets `renderer::view_flags::KEEP_COVERAGE_ALPHA`, so the theme's backdrop and the Grid show where
nothing drew, and the overlays stack in the options strip's order (Grid under the scene, bounds under the colliders);
the play outline is drawn last, over every overlay.
Physics picking returns the object contributing the hit shape. In Play, collider lines wait for the
owner's first body. On a live assembly, a loading mesh leaves the other ready solids visible on
both the owner and its joined children. The owner's outline remains when the last child leaves.
The editing preview works from the authored components without requiring a simulation.
Physics also draws joint pivots, travel and length markers. A dashed warning cross means
the connection is waiting. Edit previews the authored pose and Play uses both live ends.
Pinning either Other or To World persists them together. Also pin a new partner created
during Play, or the reference is reported as skipped when returning to Edit.

When an older layout has no window placement for a built-in panel, its first opening follows the leading open
tab of its default region, including one moved by the user. A closed neighbour can still name a saved dock column.
Without either, the window floats. A saved floating placement is always kept.

Properties (`asset_properties`, closed initially) shares the Inspector's region. The Assets list and tiles send
a selection once. An explicit Properties action brings the tab forward even when locked. Its source is a uuid
and its lock is session state. It reads the file record on the main thread and requests the settings and cooked
facts through a LOW job. A change of source, path, importer or either hash drops the old answer. Failed reads
retry after one second. The preview uses a separate GPU identity from the Assets thumbnails and releases
it on a selection change or close. The Import settings section shares its fold and label width across files.
Automatic storage describes a previous automatic choice only while the threshold still matches. The importer
describes the rows. Help is joined to them in editor core for the panel and `asset.importers`. `asset.info`
also returns source stamps, last import messages and cooked facts when a worker is available.
For described settings, `asset.import` accepts an unknown key only to remove it with null when the sidecar
already contains it. The command checks the sidecar again before merging the patch.
Changing importers already removes obsolete keys when it installs the new defaults. An in-place import
before the next scan protects an existing sidecar with the same rollback and Undo as a known asset.

Properties keeps one merge patch and local undo history per source uuid, in first-edit order. The sidecar and
the importer's defaults form the base. Matching outside changes retire waiting rows. Apply names the file for
a frame, then issues one guarded `asset.import` with the current path, expected uuid and importer. A failure
keeps the patch and its error through rollback until the next import attempt. The shell reserves the height
of the Apply and Revert bar below its scrolling child only while it has work. Hiding the tab before progress
is shown leaves the edits waiting. A project switch or quit asks once before the unsaved-scene question.
Discard is deferred until departure, so cancelling a subsequent question leaves the waiting edits intact.
Use default stages null, which takes the member out of the sidecar. A model's Collision is the exception
(`default_import_value`): there it stages Exact, the value a new model starts with, because a sidecar without the member
means none.
The question, change bar, local Undo and queued Apply skip deleted and missing files. Undo can then
restore a deleted file with its waiting changes. Both update and draw cancel a queued import if the
file is gone. Even a file restored between those steps needs a fresh click on Apply.
Window > Properties follows the selected file unless locked. Edit > Undo and Ctrl+Z take a focused file's
local edit first, remembering the focus while a menu is open. Applied changes use the usual on-disk undo
and Play/Stop path. The workspace registers a weak query with the editor context. After the trust check,
`project.open` and `editor.quit` refuse to lose waiting settings and list their source paths unless the
request includes `discard: true`. Saving a scene leaves those settings waiting.

`render.resolved_settings` with the camera omitted or `"editor"` reports the Scene panel's matched exposure.
`postProcessDisabled` covers both 2D and matching a camera with effects off. Group sources stay local to the
editor. Game and entity cameras use their own post-processing switch. Disabling effects keeps configured values.

The shell after editor UX round 2 (2026-12-09):
- Unsaved changes: the first Hierarchy row shows a dot in the play tone beside the scene name, with the tooltip
  "Unsaved changes" (`hierarchy_panel::UNSAVED_KEY`), only while the scene differs from its saved step.
- Toolbar (`toolbar_panel`): Select (no transform handles, Q), Move, Rotate, Scale (the universal gizmo stays off the
  toolbar); the local/global space toggle (18 px icons); Snap; then Play/Pause (one toggle, lit in the play tone while
  paused), Stop and Step (Step pauses first when playing), all laid out in `draw_play_controls`. No state text, no
  undo/redo buttons, no Persist pill. The Layout dropdown at the end names the layout in use. Play, Pause and Resume use
  the same hand cursor as Stop and Step. A disabled control shows the forbidden cursor.
- Status bar (`status_bar`): the AI port segment leads, with its dot, only while a TCP or stdio transport is open;
  while files wait for their import a count follows it ("Importing 1220 of 3400"); the configuration/backend/GPU and fps
  segments trail. There is no state, scene or pins text.
- Scene view (`viewport_panel`): the options strip is a text button (2D or 3D) and icon controls; Info (the
  stats card) is off by default (`debug_draw_flags::info`, memory only, `view.debug_draw {info}`); the
  camera frame label is the camera's name; no play banner.
  With Icons and Gizmos enabled in 3D, `light_handles` draws the primary light's ranges or cone angles in every tool.
  Each value has one dot, on a line the shape draws: the first line seen well enough from the side. It uses the
  Scene walk's local axes and a coalesced `component.set` transaction per drag. A dot over the transform gizmo
  takes the press. Ctrl uses the Move or Rotate step, and Escape puts the original value back.
  Post Process Volumes share this drag in Select. A box pin writes Size and local Offset together with
  one coalesced `component.set_many` so the opposite side stays put and the object never moves. Radius and
  Fade use the scalar path. `volume_overlay` caches the projected pins, solid shape and rounded fade boundary
  between changes to the view, shapes or selection. The renderer draws the depth-aware tint in the Scene view.
- Inspector (`inspector_panel`, `property_drawer`): a header row with the entity pin (play only) and the ⋮ settings
  menu, whose Advanced toggle (per session, off at every launch) shows the guid and entity metadata (the parent link and
  prefab markers read only, since component.set refuses them, and never offered by Add component); the Entity section
  sits above the components and edits Layer as a row; property rows lead with a status column; Alt+click pins a whole
  property or one vector component; outside Advanced an asset slot shows the asset's name at rest and its guid while
  edited (in Advanced, the guid). Each component has its own quiet 1 px line2 line between names and values, from
  just below its header to the bottom of its section (never in a header, stopped by a full-width note), the same
  colour under the pointer and while dragged; dragging it resizes that component's rows alone, kept by the component's
  type (a script's by its class) for the session whichever entity is selected; double-click puts it back on the
  default. Themes and Profiler resize per section the same way, the Assets and Persist tables by the
  ruled grips in their headers, and the Console and AI Session columns by the rules between them, all in line2.
  With several objects selected, the Inspector shows their count and the components and scripts all of them have.
  It compares values once per selection or scene change, at most every 15 frames of a running game, and after each
  step of a paused one.
  A dash marks a difference, including on individual axes and colour channels. A partly ticked box turns on for
  everyone when clicked. A drag stays in the field until release. Escape drops the edit. One `component.set_many`
  applies just the edited value to each object and records each old value for Undo. A number typed is read once per
  object, as if that object were selected alone (`typed_row` in `property_drawer.cpp`): the dash a differing field
  starts from is each object's own number, so `— - 5` takes 5 from all, and an object that cannot take the text
  refuses it for all. What a row knows beyond the value, the angles typed for a rotation and the hue of a grey, is
  kept for each object too (`inspector_memory`). An object turned exactly as the last selected one counts with the
  angles on screen, so equal rotations stay equal. Switches, Layer and Remove use the dispatcher's grouped steps. Copy
  and prefab actions require a single object.
  Component menus read the clipboard once. Paste replaces values of the matching type or
  script class, including its enabled state. Paste as New skips existing owners. The selection
  edit groups the eligible changes into one Undo step and reports missing links on paste.
  Sprite groups picture and animation values for copy, removal, and header pins. The Animated
  row edits the clip. User settings remember it per project, scene, object, and texture.
  A Priority or Order row can open Priority List for its component. The list edits the
  component through the dispatcher. Activating a name reveals its field in the Inspector.
  A Post Process Volume draws the rows of the table in `volume_rows.cpp`, each with a tick and a value. Both go into the
  frame's one command. Its paired rows share `prepare_edit` and `collect_edit` with the ordinary ones (`property_edit.h`).
  A partly set tick turns on for everyone, and the value takes edits once every object has the tick. `shown_by_all`
  hides Size and Radius unless they apply to all, as it does the rows of a light and a joint. A pin covers both fields,
  and `volume_rows::reveal_key` leads a pin of the tick to the row.
  A script is shared when every object has its class at the same turn, the first Mover with the first (`script_key`).
  It can stand at another index on each object, so no index is kept: `inspector_selection::script_index` looks it up
  on the object it is for, at each read and each write. A script some objects lack is hidden and counts as one in the
  line under the sections. `script_rows_of` gives each object the rows its own section would show, the code's value
  where it holds none, and `own_fields_after` the fields it holds after the edit, so a field nobody edited goes on
  following the code. A list is edited for all only while it is equal on all, which an edit of an item asks each
  object again, as the game can change one in between. A value the class no longer has is read-only for several
  objects. A command that writes no script leaves the scripts' values unread (`script_runtime::asset_revision`), so a
  drag of the gizmo does not read them in every frame. When a build loads, `script_build::class_revision` changes and
  the values are read again. A held slider keeps its edit unless its field is gone or has another type.
  Consecutive script fields with the same nonempty category share a foldout. Its first field keys the foldout.
  When closed, it shows the Play change dot of any changed field inside. Field paths stay independent of headings.
  Script enums and their list elements use the class's signed values. Flag checkboxes preserve unnamed bits.
  Each choice gets a separate Undo step. Missing enum metadata leaves the field read-only.
  Entity rows show the object's icon and name, None, or Missing Object. A click on the name reveals it in the
  Hierarchy. The chevron opens a searchable scene list. Drop a Hierarchy row on an editable link to replace
  it. Drop it on Add or the list heading to append it. A folded heading stays folded on a drop. Add shows
  an outline for compatible asset drops. Script arrays and lists submit visible rows plus the active text
  edit until its final frame. A grip remembers the list on press, including any text committed by that press.
  The next frame takes the revision after that commit and rejects even a same-length list change.
  A resize ends an unfinished item edit. On one object, a running value can change without ending the edit.
  The drag shows object names and icons or enum names. A valid release writes once through component.set.
  In Play, moving or removing an item that changes a pinned index widens the pin to the whole list.
  Reset and Paste do the same for pins beyond the new end of a list, including on a mixed selection.
  The bin changes length and the slot's cross only clears the reference. Fixed reflection arrays keep
  their length. Only the Inspector requests the missing field paths alongside the normal GUID or null
  representation of reflected components.
  Each opening builds one snapshot. Duplicate names show their parent paths, with numbers in tree order
  when those paths also match. An explicit reveal scrolls even when the object is already selected.
- Export (`export_dialog`): the form's choices are arguments of `project.export`, and the running export's steps come
  from `progress` events and the Console's lines, also for a client's export. `editor_context::set_export_review` ties
  the question about a game that did not start to the window's own export.
- AI Session (`session_actions`, `session_view`): one row per request, settled by its reply, with the JSON of both kept
  for Copy. The transcript keeps the newest 500.
- Console Auto-scroll uses the kit's following list. It keeps the newest row visible as the panel grows or
  returns from a hidden tab. Scrolling up pauses it until the reader returns to the bottom.
- Shading > Match game exposure is on by default and saved with the user's view preferences.
  The Lit 3D Scene and an editor capture resolve the same camera as Game. When it overrides post-processing
  they take its exposure mode, manual EV100, compensation, limits and adaptation speeds. Bloom and tonemapping
  still come from the project's defaults and the winning scene layer. An automatic view meters its own image.
  When the game camera skips post-processing, matching turns the effects off in the Scene too.
  The switch does not affect 2D or ambient occlusion.
- Scene right clicks share the Hierarchy row menu and the left button's pick. Releasing over empty space
  offers Create empty at the asset drop point. Hold right in 3D to look around and fly with WASD and E/Q.
  Shift triples speed. The wheel scales it by 1.2 per notch, with the speed saved on release under
  `.conjure/editor_camera.json`. Alt with left or right drag in 3D latches an orbit through release.
  F or `view.focus` sets a point that survives camera motion. The orbit uses it if visible at the press,
  otherwise the current view target. A scene change clears the point. An axis click sets it to the target.
  The disc's centre dot reverses the view. Axis turns ease over 0.3 s with Smooth View Change. Ortho on Axis
  Select matches the focal height on completion. Only automatic ortho returns on manual rotation.
  Both settings start on. View Options edits them and the two icon preferences per user, one field per
  update. Field of View goes directly to the camera. Fly speed sits just before Grid in 3D.
  The automatic 3D far follows the furthest object's distance from the camera, from 1,000 to 65,504 m. An explicit far
  plane takes priority. In perspective a far is a distance, so drops, the selection box, icons, the grid and overlay
  lines ask core/view_range what the picture still shows. `view.get_camera` reports `autoFar`. Sending a numeric far fixes it, and null restores fitting.
  The panel retains placed origins, extents, emitter reach and overlays. Structural edits, scene or
  Play transitions, writes to relevant ECS columns and mesh publications invalidate them. A camera
  move refits them without visiting the hierarchy. A still view reuses the fit. On a write, acquire
  mutable component access again so ECS change detection sees it. Explicit screenshots and
  selection commands still collect independently.
  A parent-first walk also gathers visible Bounds candidates. Loose sprites and meshes contribute
  their local poses even outside the hierarchy. Game cameras keep their own planes. Flying leaves
  the editing depth for 2D unchanged. The perspective grid scales with height as well as range.
  The kit provides the Scene light marks (sun, bulb and cone) and the Icons switch as original SVG paths.
  Icons starts on each session. Each object gets one mark for its first enabled light, camera, audio
  source or particle emitter, in that order. If all are off, the first present component supplies the mark.
  Same Size at Any Distance starts on (24 px). Off, the mark spans half a metre, capped at 64 px and
  omitted below 4 px. Both limits follow the UI scale. A selected object below the cutoff keeps
  a ring at the minimum size, with no icon to pick. Icon Size scales the fixed or world diameter from 25% to 300%.
  The mark and its matching shape share one half-strength state when the component or object is off.
  Handles have first choice, then the nearest mark, then the ordinary picker.
  Both 3D projections clip marks against the camera planes. Only 2D takes marks by XY alone.
  A Scene box and `selection.box` also take visible icon centres. The command uses the last picture's UI
  scale in framebuffer pixels (one headless). `view.pick` remains geometric.
- For a click or `view.pick` at a position in the view, Screen sprites come before world geometry. The
  front rectangle wins in sprite draw order. The hit is at distance zero, with no surface normal.
  Ordinary boxes use the same pixel projection as Precise Intersect. An object with a mesh can also
  be selected by the mesh. Explicit world rays, physics queries and drops ignore the screen picture.
  Handles still use the world transform. The silhouette follows the rendered pixels and the fallback
  wire box uses the object's world bounds. Clicks, both box modes, surface drops, selection bounds and
  F compose matrices from the root down. This keeps reflected axes and the shear of a rotated child
  under uneven scale. During Play an interpolated body supplies its drawn pose to its children.
  The triangle test inverts the matrix once for the ray and transposes that inverse for the surface normal.
  Dragging keeps look or 2D pan, even on returning to
  the press position. Dismissal leaves the selection in place. Rename opens the Hierarchy.
- Hierarchy Add selects the child it creates under the live primary selection, or a new root if there is
  no live primary. Both Delete actions skip missing members of the selection. The row menu and Ctrl+D
  duplicate topmost selected subtrees in hierarchy order and select the copies. A single copy still
  offers to continue without Undo when too large. Several must fit together. Creation anchors the next
  Shift range and, like Rename, clears a filter only when it hides a needed row. Create > Parent inserts
  at the first such row and centres on the roots. It checks every world matrix for a representable local
  transform before grouping in one history step. Ctrl+D and F wait while Game owns the keyboard. Scene F2
  and Del rename and delete the selection when no handle or box drag is active. All four wait for text
  entry and dialogs. A Scene menu opened over a handle also returns the keyboard to Scene.
  The handles stay visible under menus. A dismissing left press leaves them alone. A new right
  press over the picture can retarget the menu on release, or turn the camera as it moves.
  Play rows show a pin and a changed dot in fixed columns at the right. The dot hides once every change of
  the entity is pinned (`persist_covers`, the per-member places of `play_edit_log`).
- Persist panel (`persist_panel`): replaces the pill. A pin that adds an entry (`play_controller::pins_added`) brings
  it to the front, opening it if closed; a row click selects the entity and reveals the field; its tab keeps the
  count badge.

Handbook: `user-interface.md`, "The shell" and "The Scene and Game pictures".

## Generated UI code

`core/game_ui/game_ui_codegen` (docs/design/19_ui_system.md 8.1, 8.2) turns the contracts of a project's UI documents
into C# in the project's assets, which `Game.csproj` compiles with the game's scripts: one facade
struct per contract (`<Contract>.g.cs`, a property per exposed property, a `UiEvent` per declared event, the contract
hash every call passes), `UiInstances.g.cs` (one C# 14 extension property of `UiInstances` per registration),
`GlobalUsings.g.cs` (the `RootNamespace` of `Game.csproj`) and the manifest `ui.contracts.json`. The first generation
goes to `assets://scripts/Generated/UI`; later ones go where the manifest lies, so the folder can be moved like any
other, and two folders with a manifest refuse the generation, since every class would compile twice. `generate_game_ui`
is pure and all or nothing: a broken document, a contract name two documents share or a reserved one
(`UI_CONTRACT_NAME_TAKEN`; the namespaces `Conjure` and `System` and every public top-level non-generic type name of the
SDK are reserved, because a facade in the root namespace would hide them from the game's scripts, and a test holds that
list to `docs/generated/csharp_api.json`), a member named like one the facade declares or inherits, a registration named
like a member of `UiInstances` and a registration naming no document produce diagnostics and no file.
`collect_project_sources` reads the `assets` mount's documents and the registry the project file names.
`write_generated_files` first removes the generated files no document produces any more (so a facade renamed only in
case survives a file system that ignores case), then replaces only the files whose text changed; a change that fails
puts back the ones before it. It returns the earlier state of each file it changed, which `apply_generated_files` (as
JSON through `generated_states_to_json`) puts back in one step, so one generation is one undo entry. The facades of the
UI fixtures (`tests/ui/data/`) are committed under `managed/Conjure.TestScripts/Generated/UI/`, and
`game_ui_codegen - committed test facades match the generator` fails when they differ from what the generator
writes; rerun that case with `--conjure-update-golden` after a generator change and commit the files.

`project.export` is an `export_task` (`commands_project.cpp`): the handler calls `export_pipeline::begin`, so a refusal
is answered at once, and the task calls `export_run::advance(POLL)` once a frame. It holds the flag that
`editor_context::export_cancel_flag()` hands to `project.cancel_export`, whose life is also what makes a second export
`BUSY`. The export goes on when the client that asked for it has gone; the task then logs a failure, which nobody is
answered. The pipeline logs a success and every warning itself. While `waiting_for()` names a file in use the task
polls, unless nobody could close the program (`editor_context::is_unattended`, or a headless session whose client has
left or can send nothing more, `protocol_server::input_ended` of `editor_context::issuer_of` the client, which leads
from the private client of an `editor.exec_file` to the one that sent it): then it advances with `BLOCK`, which fails after a
moment. A headless unattended run uses `BLOCK` throughout: nothing paces its frames, and `POLL` would take a core from
the build. `export_progress` turns the pipeline's callback and `waiting_for()` into `progress` events, which
`export_dialog` also shows for an export it did not start; the last one stays in `editor_context::last_export_status()`
for a dialog that begins to look in the middle, with the way the export ended. A refused export leaves it as it is.
Each export that starts has its own `export_status::number`. The dialog asks for the status of that number
(`export_status_of`), as another export may begin before it looks again.

`export_log` (`export_log.h`) keeps `<project>/.conjure/logs/export.log`: what was logged while the export ran, and
through `export_settings::hiddenLine` also the tools' output and the warnings that the level of the log hides. The
steps in the window get the same hidden lines (`editor_context::set_export_line_sink`). The log holds `export.lock`
beside the file, so an export of the same project from another editor gets no log file and says why.

A client's `editor.quit` or `project.open` waits in `editor_context::mHeldRequests` meanwhile (`hold_request`), with
what the client sends after it; its token is checked and the audit log written as it is held, because the client may
have left when it runs. Its outcome uses the acceptance's `asyncId` even after disconnect.
When `scene_edits()` moved meanwhile, `protocol_request::changedScene` names the scene, and
`require_current_discard` refuses a `discard: true`: the person's newer changes are not the client's to drop. The window
asks instead: `editor_workspace::guard_action` asks whether to stop the export before a quit or a project switch, ahead
of the questions about waiting settings and unsaved changes. The answer cancels nothing: the export ends with the engine
(`export_task::release_engine`), so taking the action back keeps it.

Every export builds the game's C++ add-ons first; only a client can leave that out (`buildNativeModule: false`), and the
export then warns that the last build was copied. `steps_with_work` says whether there is one to build, also when its
build is not set up: the window shows the row "Build C++ Add-On" only then. The build does not wait for the imports that
the start put off. The next step does, as the pack takes every asset, and `import` is told in its place meanwhile.

In the window a step that failed shows why in its output, which stays open. A refused export has run no step: the row its
error names fails, or the first one. An export that a person stopped stays on its steps as well, and Back leads to the
form.

The export runs with the current editor project and its managed publish options. Changes to `assets_root` or
`modules` need a reopen first, as the asset database and module manager belong to the running application.
`project.set_settings` and the first `ui.create` check the settings they write against the current project file.
A patch keeps outside edits to other keys, including unknown nested members and unrounded fixed rates.
Known values compare as the project reader interprets them, including the first occurrence of a repeated key.
History accepts a setting already at the requested value. A missing or unreadable project keeps the step
for another attempt, as does a refusal before the write. A readable, conflicting edit cancels that step.
When a replacement includes exact text, it must agree with the settings on these members too.
Whitespace can differ. The editor writes the supplied text verbatim.
A conflicting edit or a stale whole-project save leaves the file alone. Undo restores the earlier bytes when
possible. After an outside edit, settings history compares the two recorded versions and restores just the
changed keys. The UI document, registry and project are still guarded together. A script deletion that asked
to remove Game.csproj restores the template only if the last deletion removed it, including after a Redo.
The generation step checks the project file it updated in both directions.

`core/commands/commands_game_ui.cpp` holds the authoring commands (19 20.1): `ui.create` (a SCREEN document; the one
made while `ui.registry` is empty also writes `assets://ui/project.uiregistry.json` and fills `ui.registry`, and
`ui.default_font` when that is empty too), `ui.get` (the tree or the text and its revision, a hash of the bytes),
`ui.edit` (ops applied all or nothing against `expectedRevision`, then checked with `ui::parse_ui_contract`,
with a loaded document refreshed on edit, undo and redo),
`ui.registry.edit` (set or remove one registration by name, with a guarded file Undo that includes any new
registry and project settings). With `register: true`, `ui.create` also adds the screen under its contract name
in the same step. Failed publication takes its own writes back outside the enclosing batch. A guard that skips
a file prevents the batch from claiming an unchanged result, even if another writer already removed its record.
`ui.generate` runs the generator above and adds a `Conjure.Ui` reference in an existing
`Game.csproj`. Its undo and redo use its own `restore` form. `script.compile` adds the same reference, outside the undo
history, to a `Game.csproj` written before Conjure.Ui existed, as export step 3 does
(`engine::add_ui_reference_to_game_project`, `conjure/engine/export.h`): `Conjure.Managed` names types that moved to
`Conjure.Ui` (`Color`, the engine's exception base class), so such a project's scripts compile only with it. A path in a
read-only mount of the asset database (the engine's content) is refused by the `ui.*` and `asset.*` commands that write,
`prefab.create`, `prefab.apply`, `scene.save` and `scene.save_as`, before their first write
(`support::require_writable`). So is one in a module's content (`modules://`), which the commands would write through
the project's file system, where its paths name other files. `asset.reimport` without `importer` still runs on an engine asset: its output goes to the
import cache, and the mount's `.meta` files are only read. These refusals answer the protocol codes `READ_ONLY_MOUNT`
and `UI_CONTRACT_NAME_TAKEN`.

## Modules

`editor_module_consumer` attaches the `editor.command`, `editor.kit_panel`, `editor.kit_icon`, `editor.kit_drawer`
and legacy `editor.panel` extension points of loaded modules (`kit_panel_desc.h`, 04b 3.16.9) and vetoes unloads
while playing. The engine loads its modules, the project's plugins among them, before the editor exists, so
`editor_context::install_module_consumer` joins the consumer to the loaded modules as they are
(`module_manager::add_late_consumer`): each is validated and attached in load order, and none is unloaded or loaded
again. A module that was loaded by then and whose editor records the consumer refuses (a command name that is taken,
the reserved name `editor`) stays loaded without those records, and an ERROR names it; the same module loaded later
fails to load, as before. A module that failed to load by then is not tried again. The Console was not listening when
the module manager said why, so the constructor of `editor_context` logs it once more
(`report_modules_failed_before`).

## Tests

`tests/editor` (`conjure_editor_tests`): one `test_<header>.cpp` per public header, the command catalogue fixtures
under `tests/editor/data/commands/`, the loopback end-to-end session, the headless runner, the Grid Sweeper
command file, the private helpers (`test_command_support.cpp`: base64, the build diagnostic parser), the UI
panels drawn inside `imgui_frame_scope` on the null rhi, and the widget kit under `tests/editor/kit/`. Every fixed bug
has a `regression - ...` case next to the behaviour it pins. `headless_editor` trusts its scratch project for the
session and names no trust store; `headless_editor::trust_project` answers for a second hand-written project, and the
process cases give the real executable a `--trust-store` in a scratch folder.

```
python tools/build.py --build-dir build/mod_editor --target conjure_editor_tests --test -R editor
```

`docs/generated/editor_protocol.json` is the `editor.schema` dump; regenerate it with `--conjure-update-golden`
when the catalogue changes, then rerun `python tools/generate_agent_skills.py`, which writes the editor-ai-control
skill's `commands.md` and the generated regions of its `SKILL.md` from the dump and `HELP_TEXT`, and commit both
together. Never edit those regions or `commands.md` by hand: CTest `agents.skills_up_to_date` runs the generator
with `--check` and fails on drift, and also when the hand-written part of `SKILL.md` names a command that does not
exist, leaves a command flag out or lists flags other than `HELP_TEXT`'s in its start table.
