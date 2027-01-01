[Editor](../../../editor.md) → [Editor Architecture](../../editor.md) → [The editor](index.md)

# The workspace UI
<!-- doc-template:guide -->

|---|---|
| Name | The workspace UI |
| Module | Editor |
| `#include` | `conjure/editor/ui/editor_icon.h`, `conjure/editor/ui/editor_layer.h`, `conjure/editor/ui/editor_panel.h`, `conjure/editor/ui/editor_workspace.h`, `conjure/editor/ui/gizmo_controller.h`, `conjure/editor/ui/hierarchy_cache.h`, `conjure/editor/ui/imgui_frame_scope.h`, `conjure/editor/ui/panels/*.h`, `conjure/editor/ui/panels/ai_session_panel.h`, `conjure/editor/ui/panels/asset_browser_panel.h`, `conjure/editor/ui/panels/asset_properties_panel.h`, `conjure/editor/ui/panels/console_panel.h`, `conjure/editor/ui/panels/export_dialog.h`, `conjure/editor/ui/panels/game_panel.h`, `conjure/editor/ui/panels/hierarchy_panel.h`, `conjure/editor/ui/panels/history_panel.h`, `conjure/editor/ui/panels/inspector_panel.h`, `conjure/editor/ui/panels/persist_panel.h`, `conjure/editor/ui/panels/preferences_panel.h`, `conjure/editor/ui/panels/profiler_panel.h`, `conjure/editor/ui/panels/project_settings_panel.h`, `conjure/editor/ui/panels/theme_editor_panel.h`, `conjure/editor/ui/panels/toolbar_panel.h`, `conjure/editor/ui/panels/viewport_panel.h`, `conjure/editor/ui/panels/widget_gallery_panel.h`, `conjure/editor/ui/prompt.h`, `conjure/editor/ui/property_drawer.h`, `conjure/editor/ui/start_screen.h`, `conjure/editor/ui/status_bar.h` |
| Overview | [User Interface](../../user-interface.md) |

<!-- doc-content:purpose:start -->
The Dear ImGui side of the editor (`conjure::editor::ui`, library `conjure_editor_ui`), drawn with the
[widget kit](widget-kit.md): the layer that draws (`conjure/editor/ui/editor_layer.h`), the docking workspace with its
menus, dialogs and layout (`conjure/editor/ui/editor_workspace.h`), the start screen shown without a project
(`conjure/editor/ui/start_screen.h`), panels (`conjure/editor/ui/editor_panel.h` and `conjure/editor/ui/panels/*.h`),
the inspector's property drawers (`conjure/editor/ui/property_drawer.h`), the transform gizmo
(`conjure/editor/ui/gizmo_controller.h`), the hierarchy's row cache (`conjure/editor/ui/hierarchy_cache.h`) and the
frame scope the UI tests draw in (`conjure/editor/ui/imgui_frame_scope.h`). The UI is a client of the command model:
panels own only UI state and submit `command_request`s through the context's dispatcher, so every edit is validated,
undoable and announced like a protocol request. Selection, camera navigation, the gizmo operation and space, the
debug-draw toggles and the pins of play-mode persist are UI state the panels write directly; they are not commands.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
Usage and complete examples are described in the reference sections below.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Put the editor UI on an application | `create_editor_layer(context)` as the `layer_factory` of `editor_application::initialise` |
| Add a panel from a module | a `kit_panel_desc` record that draws with the kit ([The widget kit](widget-kit.md)); the workspace lists it in the Window menu |
| Add a panel from C++ (the editor itself) | derive from `editor_panel`, register a `panel_descriptor` in the `panel_registry` |
| Put the panels back where they started | Window > Reset layout, the toolbar's Layout menu, `editor_workspace::request_layout_reset()`, or `editor.layout.reset` over the protocol |
| Ask a question or tell something once | `editor_workspace::show(prompt)` ([Prompts](#prompts)) |
| Open or create a project from the UI | the start screen, or File > Open project..., New project... and Recent projects (`request_open_project`, `request_create_project`) |
| Go back to the start screen | File > Show Start Screen (`request_start_screen`), or `project.close` over the protocol |
| Draw a field kind differently | `property_drawer_registry::set(field_kind, drawer)` |
| Keep a value tuned during play | its pin in the Inspector, or Alt+click its row; the Persist panel lists the pins ([Persist in the workspace](#persist-in-the-workspace)) |
| Change the editor's look | Edit > Preferences... > Themes > Edit Themes... ([Themes](themes.md)) |
| Draw panels in a test without the engine's ImGui layer | `imgui_frame_scope` around `begin_frame()`... `end_frame()` on the null device |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## The layer and the workspace

`editor_layer` is pushed after the engine's `imgui_layer` (which owns the one `ImGuiContext`): `on_update`
refreshes the panels' caches, `on_imgui` draws the workspace inside the frame the engine opened, `on_event` lets
ImGui consume input first. `on_attach` also gives the window the editor's icon through
`conjure/editor/ui/editor_icon.h`: `editor_icon_images()` decodes the official logo, compiled in as one PNG per
size from 16 to 256 px, and `apply_editor_icon(window)` hands it to `window::set_icon` (`FEATURE_UNAVAILABLE` on
macOS and Wayland, which is logged once at INFO and never fails the attach).

The layer owns the widget kit's context and a `theme_applier`, which shows the active theme
([Themes](themes.md)); each time it applies a theme it also sets the window's back-buffer clear to the theme's panel
colour. While attached, the layer is the context's `editor_ui_host`, so `editor.layout.reset` and
`editor.theme.set` from any client reach it
([User settings and the UI host](headless-and-commands.md#user-settings-and-the-ui-host)). A `project.open` restarts
the engine, which brings a new ImGui context, a new layer and a new workspace.

`editor_workspace` is the full-window dockspace with a pass-through central node, the main menu bar, the toolbar
and the status bar, the start screen, the panel instances and the layout: `create_default_panels(context)`,
`sync_module_panels(context)`, `update`, `draw`, `open_panel(name)`, `show_panel(name)`, `close_panel(name)`,
`find_panel(name)`, `open_panel_count()` (open ones), `instance_count()`, `menu_requests()`. A loaded module's panels
follow the module: whenever a module loads, unloads or reloads, `sync_module_panels` removes every module panel's
descriptor and instance and makes them again from the loaded modules, so no panel draws through an unloaded
binary. A module panel keeps its open state for the module's next load and for the layout file.

Ctrl+Z, Ctrl+Y, Ctrl+S, Ctrl+D, F, F5, Shift+F5, and Shift+F1 are handled by `editor_workspace::draw`, so they work
whichever panels are open. F5 plays the scene, pauses a playing game, and resumes a paused one, as the toolbar's
Play/Pause does; Shift+F5 stops; Shift+F1 takes the mouse back from a game that holds it. While a game holds the mouse,
F5 is the game's. Ctrl+Z and Ctrl+Y do nothing while play freezes the undo stack. Ctrl+D (duplicate) and F (focus) also
wait while text is typed and while the Game panel gives the keyboard to the game. All of them but Shift+F1 wait while
one of the workspace's dialogs is up, Save scene as included, and while the trust question is up: nothing changes the
scene, saves it, or starts play behind a question that has not been answered.

File > Save scene and Ctrl+S call `request_save_scene(context)`: `scene.save` when the scene has a path, otherwise the
Save scene as dialog, because a scene made with New scene has none yet. File > Save scene as... opens that dialog
directly (`request_save_scene_as`); it takes a name and a folder below `assets://` and adds `.scene.json`, and its Save
button calls `save_scene_as(context, path)`, which sends `scene.save_as` and keeps the error text on failure
(`save_as_pending()`, `save_as_path()`, `save_as_error()`). While playing or paused both menu items are disabled and
both requests do nothing: `scene.save` and `scene.save_as` are editing-state commands, because the scene then holds the
play session's state, which Stop discards.

The workspace also asks whether to trust a project before it opens it. The dialog names the project's folder and says
that the project can run any code on the computer. It is up while `editor_context::trust_prompt()` names a project: when
the editor was started with `--project` on a project nobody answered for, or when a `project.open` for such a project
was refused ([Project trust](headless-and-commands.md#project-trust)). It is drawn over the start screen or the panels,
and another dialog closes for it. Only the question of an action that is held, such as Quit, and Save scene as are
answered first.

- *Open in Safe Mode*, the main button, calls `answer_trust_prompt_in_safe_mode(context)`: the project opens without
  running its code, and nothing is recorded ([Safe Mode](headless-and-commands.md#safe-mode)).
- *Trust and Open* calls `answer_trust_prompt(context, true)`: it sends `project.trust` and then `project.open`, the
  two requests a protocol client would send, and keeps the error text when the first fails
  (`trust_prompt_error()`).
- *Cancel*, or Escape, calls `answer_trust_prompt(context, false)`: the dialog closes and nothing is recorded.
- Enter presses only *Cancel*, where the keyboard starts: the question is about running the project's code, so nobody
  answers it by accident.

The dialog also closes by itself when a protocol client trusts the project meanwhile, or the project is opened.

While the project is open in Safe Mode, a bar under the toolbar says that scripts and modules are off. Its *Trust and
Reload* calls `trust_and_reload(context)`: after the question about unsaved changes, it trusts the project and opens it
again with its code. Cancelling that question leaves the project untrusted and in Safe Mode. Play, F5, Export, Compile
Scripts, and Attach Script are disabled until then, and a script in the Inspector says "Safe Mode" under its name.

A project from an earlier editor has a `project.json` instead of a `<name>.cnjr` file. The window asks before it renames
that file (`editor_context::rename_prompt()`), then asks for trust if nobody answered for the project yet, and opens it.
Only the window can rename it: `project.open` answers with what to do instead.

<a id="prompts"></a>
### Prompts

The questions and messages of the window are `ui::prompt` objects (`conjure/editor/ui/prompt.h`): a title, lines,
fields, and buttons.

- `editor_workspace::show(prompt)` asks once. Prompts come one after another, and each waits until no other popup is
  open.
- A question whose content changes while it is up is built anew every frame: open its popup with `kit::open_popup(key)`
  and call `draw(key)`.
- A prompt takes four buttons at most.
- `string_builder` makes a line. `append_asset_ref(path)` puts an asset into it by its icon and name; a click on it
  shows the file in the Assets panel.
- `button_look` says what Enter may press: the `PRIMARY` button. A `DESTRUCTIVE` one takes a click, and Escape presses
  the last `PLAIN` one or, without one, the primary button.
- `ui::prompts` has the ones several places ask, such as `delete_prompt` and `message_prompt`.

## The default layout and the menus

A project opened for the first time gets this layout, built with ImGui's DockBuilder:

```text
menu bar    File  Edit  Assets  Entity  Play  Window  Help
toolbar     Select Move Rotate Scale  space  Snap|step   Play/Pause Stop Step    Layout
+---------------+----------------------------------+-------------------------------+
| Hierarchy     | Scene | Game                     | Inspector                     |
| 262 px wide   | the central node                 | 340 px wide                   |
+---------------+----------------------------------+-------------------------------+
| Assets | Persist | Profiler | History            | Console | AI Session          |
| 236 px tall; the two halves share the width 1.45 to 1                           |
+----------------------------------------------------------------------------------+
status bar  ● AI port, clients                                      build, GPU  fps
```

- The first tab of each region is in front: Scene, Hierarchy, Inspector, Assets and Console.
- Properties (beside the Inspector), History, Profiler, and AI Session are closed by default and open in their region.
  Export, Themes, and Widget gallery belong to no region and open floating, as do module panels.
- Project Settings and Preferences are windows of their own (`kit::panel_shell::set_window`): they are never docked,
  open in the middle, and Escape closes them. Preferences is not in the Window menu: Edit > Preferences... opens it.
- The sizes (`DEFAULT_LEFT_WIDTH`, `DEFAULT_RIGHT_WIDTH`, `DEFAULT_BOTTOM_HEIGHT`, `DEFAULT_BOTTOM_LEFT_SHARE`) are for
  100 % UI scale and grow with the kit's scale. In a small window a column never takes more than 40 % of the width,
  and the bottom row never more than 60 % of the height.
- While the display is degenerate (the 1x1 of a window that has not reported its size) the layout waits
  (`default_layout_pending()`), and nothing is saved meanwhile.

Every panel window is identified by its registry name (`"{title}###{name}"` without the dock chrome), so a saved
layout survives a title change and two panels with the same title stay two windows; `dockspace_id()` is the
dockspace's ImGui id. Tabs have no close button: a right click on a tab opens its menu, with Close, Close others,
Undock, and Reset layout, and on the Game panel's tab Show on Play and Game Preview. The Window menu shows and
hides panels too.
Undock centres the panel in the work area on the next frame. It requests focus without taking it from a modal
dialog. Each dimension is capped at the smaller of its docked size and the normal floating size (480 × 560
at 100% scale), subject to the work area margins.

The layout lives in the project, in `.conjure/editor_layout.ini` (`LAYOUT_FILE`,
`"project://.conjure/editor_layout.ini"`), read and written through the project's file system, never by ImGui itself. It
holds ImGui's window and dock state and a section of the workspace's own, `[ConjurePanels][Open]`, with one `name=0|1`
line per panel, since ImGui's state does not say whether a window is open. `[ConjurePanels][Preset]` names the saved
layout in use, if any. The layer loads it when it attaches (`load_layout(context)`). It is written atomically
(`save_layout(context)`) when ImGui reports a change, when the default is built, and when the layer detaches, and only
when its text changed. A missing file, or one without the dockspace's dock state, gets the default layout; a file that
cannot be read or written is one WARN, never a failure.

Window > Reset layout, the toolbar's Layout menu, `request_layout_reset()` and `editor.layout.reset` rebuild the
default at the start of the next draw, before the dockspace is submitted: the default panels open, the others hide,
and the result is saved. Without a project there is no layout: the start screen is shown instead.

The toolbar's Layout menu also saves the current arrangement under a name and brings a saved one back. These layouts
belong to the person, not to a project: `layouts.json` in the user configuration folder holds them, so every project
offers the same list. A file the editor cannot read is left as it is, and nothing can be saved until it is fixed and a
project is opened again.

| Menu | Items |
|---|---|
| File | New project..., Open project..., Recent projects (the user's recent list, each with its project file), Show Start Screen (`project.close`), New scene, Open scene... (the scenes `project.list_scenes` finds), Save scene (Ctrl+S), Save scene as..., Save project, Export..., Quit |
| Edit | Undo (Ctrl+Z), Redo (Ctrl+Y), Create Entity, Delete Selection (Del, which means entities only while the Hierarchy or the Scene has the keyboard; in the Assets panel it deletes the selected files), Preferences... (opens the Preferences window) |
| Assets | Create, with Folder... (`asset.create_folder`), Material... (`asset.create_material`), Script... (`script.create {name, template, location}`), and Audio, with Music... and Sound... (`asset.import` with `options.kind`); Import... (`asset.import`); then Compile scripts (`script.compile`, then `script.reload`; only in a build with scripting) |
| Entity | Create Empty, Create Child (of the primary selection), the ready-made objects, such as a cube, a light, or a camera (`entity.create {kind}`), Duplicate (Ctrl+D), Delete (Del), then Attach Script... (`script.attach {entity, className}`; only in a build with scripting, also while playing) and Create Prefab... (`prefab.create {entity, path}`; only while editing), both for the primary selection, then Focus (F; `view.focus`: the selection, or the whole scene when nothing is selected) |
| Play | Play (F5: starts the scene, or resumes a paused game), Pause (F5), Resume, Step (one fixed update), Stop (Shift+F5), then Release Mouse (Shift+F1; while a game holds the mouse) |
| Window | every registered panel with a check mark, built-in and module panels, then Reset layout |
| Help | About Conjure... (the version, the build configuration, the GPU and the AI protocol's port), then a line that names the AI protocol's port or says it is off |

An item that acts sends a command from the UI client. The Window menu, Export..., and Edit > Preferences... open
panels or windows. Items that need more information open a dialog first.
A menu whose items are all disabled shows its title disabled: on the start screen that is true of Assets, Entity,
Play and Window, while File, Edit and Help stay usable.

Open project... asks for the project file in the system's file window (`project_flow::pick_project`), as the start
screen's button does, and opens it like any other request to open a project. When that fails, a message says why. Where
there is no file window (a Linux desktop without zenity or kdialog, macOS, a session that scripts drive), a dialog takes
the path instead.

The menu dialogs (New Project..., Import..., Music..., and Sound...) take a typed or pasted path and
check it before anything is sent, so a typo gets a sentence that says what to do (`dialog_problem()`). Music... and
Sound... refuse a file that is not `.wav`, `.ogg`, `.mp3` or `.flac`. The start screen, the Assets panel's import field,
the Export dialog and the Theme editor also have "..." beside their path fields (`kit::path_field`), which opens the
system's file or folder picker and fills the field with the path chosen. Open project takes the project's folder or its
`.cnjr` file, with or without the quotes a file manager adds when it copies a path.

New project uses the name for a folder under the chosen location. An existing folder must be empty.
The form shows the proposed project file. The File menu keeps the template and selected starter IDs
in the pending action through the save questions.

The dialogs that make a file (a scene, a prefab, a material, a script, an import) show the project's folders and take
the one the file goes into.
Import copies a file from outside the project into the chosen folder under its own name.
For a collision, `import_replacement` records the project path, scene generation, Play state change count,
and the file identities and content hashes of the source, destination, and destination sidecar. It also records
an absent sidecar. **Replace File** offers **Replace** or **Cancel**. Cancel returns to the form. Replace checks that
the request is still a copy in Edit mode and that the recorded state still matches before it sends
`asset.import` with `overwrite`. If the same request needs **Continue Without Undo**, `recheck_import`
checks it again before dispatch. These checks do not lock the files.

Create > Script takes a class name, a template (`Behaviour` or `Empty`), and a folder below `assets://`, `scripts` to
begin with. It creates `<name>.cs` there in the `Game` namespace. The dialog checks the spelling of the identifier.
The compiler can still reject a reserved word.

With scripting built, Compile scripts needs an open project with at least one script asset and no compile
pending. It can create a missing `Game.csproj` in the project root. The reply arrives on a later frame.

- Success logs the duration and compiler warnings. When the host can run scripts, the workspace requests
  `script.reload` unless a waiting Play has already loaded that build.
- Script Errors says how many errors the scripts have and shows up to ten rows before scrolling, the warnings among
  them. Each row gives the file, the line, and the message. Click a row, or press Open Script, to open the source in its
  default program. The command passes the file without a line number.
- A save during the build can make the result stale. An automatic build can retry while editing. During
  Play the game keeps its running code until another successful compile and reload.

For an older project, the window offers to move the scripts into the assets folder or just move a misplaced
`Game.csproj`. **Not Now** leaves the files in place. Accepting a move with scripts starts compilation when
scripting is built. The [move command](ai-protocol.md#working-with-script-assets) itself does not start a compile.

Edit > Preferences... opens a separate window. On its Undo History page, Steps takes a whole number and Size takes GB.
Committing a value sends just that setting. Size converts to MiB for `undoSizeMib`. A refused value leaves the old
limit in place and shows the range. A lower limit can drop older steps at once.

Continue Without Undo, or Permanently Delete for a deletion, is no menu's dialog:
`editor_workspace::draw_unrecorded_prompt` shows it while `editor_context::unrecorded_prompt()` holds a change of the
user's own that is [too large to undo](ai-protocol.md#a-change-too-large-to-undo). It waits for the trust question, for
the question about moving scripts, for a drop's import, and for the question of an action that is held, such as Quit.
Continue, or Delete for a deletion, sends the kept request again with `allowUnrecorded`; Enter does not press it. When a
higher limit would hold the change, Change Limit... opens the page with the size it needs. Don't Ask Again, which a
deletion does not offer, turns `warnUnrecorded` off. Cancel changes nothing.

A menu action that opens, makes or closes a scene while a protocol client has a transaction open is refused with "A
connected program is in the middle of a grouped change. Try again when it is done."

Attach Script remembers the selected objects when it opens. It lists the classes `script.list` finds
in the source or the running game. A class already on all the objects is disabled. Attach checks
the selection's original objects and the class declaration again, then sends `script.attach` only
for objects missing that class. The Console reports how many it skipped in a mixed selection.

In Edit, Add Component offers **Scripts** for a single object. A `.cs` file dropped on the Inspector
uses the selection. A drop in the Hierarchy or Scene uses the selection if it contains the target,
otherwise just that target. These shortcuts use project declarations. Dropping a file with several
script classes opens the chooser for that file. A changed selection, document, or script during
a drag invalidates the drop. A mixed selection gets one Undo step for the new attachments.

Create Prefab remembers the primary object, suggests a name from it, and starts in `prefabs`.
Create checks that the object still exists before sending `prefab.create`. The button stays
disabled while the request runs. Success closes the dialog. A refusal leaves the reason in it.
Cancel closes the dialog without cancelling a request already sent. A later refusal appears
as a message.

<a id="the-title-area-and-unsaved-changes"></a>
### Unsaved changes

The first row of the Hierarchy names the open scene. While `editor_context::scene_dirty()` is true,
`hierarchy_panel` sets the name dot (`UNSAVED_KEY`) and adds “Unsaved changes” (`UNSAVED_TIP`) to
the tooltip. Undo and Redo clear the mark on returning to the [saved step](../../commands-and-undo.md#saved-steps).

Opening a project (`request_open_project`, `request_create_project`), opening a scene (`request_open_scene`, also a
scene the Assets panel opens), New scene (`request_new_scene`), Quit (`request_quit`) and closing the window (its
close button or Alt+F4: `request_close`, which the layer answers as the engine's `layer::on_close_request`) ask first
while the scene has unsaved changes. The prompt offers Save, Don't Save, and Cancel
(`unsaved_prompt_pending()`, `resolve_unsaved_prompt(context, unsaved_choice)`), and the window stays open meanwhile.

- Save while playing or paused stops play first (`play.stop`, which keeps the pinned values), then saves.
- Save on a scene that has no file yet goes through Save scene as, and the action follows that save; cancelling
  Save scene as drops the action.
- A save that fails keeps the dialog up with the reason.
- Nothing that replaces the scene is offered while playing or paused; Quit is.
- Opening or creating a project and Quit ask two things first: about a running export, and about settings that wait to
  be applied, the import settings in Properties and the lists in Project Settings.

Opening a project that nobody answered for meets the trust question instead of failing; see
[The start screen](#the-start-screen).

> [!NOTE]
> A protocol client is not asked this question. Its `project.open`, `scene.open`, `scene.new`, `scene.close` or
> `editor.quit` that would drop unsaved changes is refused unless it says what to do with them; the UI asks first and
> then sends `discard: true` ([Unsaved changes](ai-protocol.md#unsaved-changes)).

### Autosave and recovery

While a person edits a scene with unsaved changes, the editor keeps a copy of it, so a crash or a power cut costs
little. The scene's own file is never written: only a save does that. `scene_autosave`
(`engine/src/editor/core/scene_autosave.h`, private) makes the copy:

- a minute after the first unsaved change, then at most once a minute while the scene changes, and always before Play;
- never while the game plays, a drag is under way, or a transaction is open;
- in `.conjure/autosave` in the project, written by a job in one step, so that a half-written copy never replaces a
  whole one.

After a crash, File Recovery can open the copy on the same computer with unsaved changes and an empty undo history.
Keep continues editing it. Save As... writes a new file. Discard deletes the copy. Later preserves it for the next
launch. Both Discard and Later return to the saved scene. If the copy could not open, only Discard and Later are
available. If someone changed the original file, saving a recovered scene asks for a new name.
A normal save or a deliberate discard clears the copy.

Only a window session keeps copies: a headless, `--exec`, or `--export` run writes none and recovers none.

## The toolbar and the status bar

Two fixed bars frame the dockspace. They are not panels, so they cannot be closed, undocked or lost.

- The toolbar (`toolbar_panel`, `conjure/editor/ui/panels/toolbar_panel.h`), under the menu bar, holds the gizmo's
  tools (Select, Move, Rotate, Scale), the space toggle (global or local axes), Snap and its step, the play controls
  (Play/Pause, Stop, Step), and the Layout menu.
- The status bar (`status_bar`, `conjure/editor/ui/status_bar.h`), along the bottom, shows the AI port with its
  clients while an agent can reach the editor, how many files are imported while some still wait after a start, the
  build, backend and GPU, and the frame rate.

Both are drawn with the widget kit, and only while a project is open. Every control, segment, and key is on
[The toolbar and the status bar](toolbar-and-status-bar.md).

## The start screen

Without a project the workspace shows `start_screen` (`conjure/editor/ui/start_screen.h`) under the menu bar, instead of
the two bars, the dockspace, and the panels.

- An editor started without `--project` shows it.
- A windowed editor whose `--project` could not be opened shows it instead of exiting with 2. Its Open problem then
  says why (`editor_application::startup_problem()`), until the next Open.
- A windowed editor whose `--project` nobody answered for starts on it too, with the trust question over it
  ([The startup order](headless-and-commands.md#the-startup-order)).

The start screen puts the wordmark and version above three tabs. Open Project... sits beside the tabs.

- **Recent Projects** lists the user's recent projects (`editor_context::user_settings().recentProjects`, kept in the
  user configuration folder, not in a project), most recent first, each with its icon, its file, and when it was last
  opened. A click or Enter opens one; its context menu has Open, Show in Folder, and Remove from List. A folder that no
  longer holds a project file is marked "Missing". One with several is marked "More than one project file": pick the
  file with Open Project... instead.
- **Example Projects** offers Download or Cancel. On an installed game, New Project... selects that template
  in the form and switches tabs. Uninstall is on the context menu. See
  [Example Projects](../../applications.md#example-projects) for the download and file checks.
- **New Project** shares `new_project_form` with File > New project... and opens first if the recent
  list is empty. Reset selects Simple when available, otherwise Empty, and clears optional choices.
  The two game templates also use the installed starter catalogue. `catalogue::required_by` tells the
  form which items to lock and which names to show on hover. Ticking a partly selected pack adds the
  remaining available items.
- **Open Project...** asks for the project file in the system's file window. Without one it is disabled, and its
  tooltip names File > Open project..., which takes a typed path.

- `open_project(context, folder)` and `create_project(context, parentFolder, name)` check what they were given as the
  File menu's dialogs do, then send `project.open` (and `project.create` before it), and keep the sentence for the
  screen on failure (`open_problem()`, `new_problem()`).
- `open_recent(context, index)` opens a listed project (`NOT_FOUND`, with `recent_problem()`, for a missing one);
  `remove_recent(context, root)` takes one off the list and out of `editor_settings.json` with a read-modify-write, so
  other editors' changes stay.
- The project opens at the end of the frame, when the engine restarts over it. The disk is read when the recent
  list changes or on `refresh()`, never every frame.

Edit > Preferences... and the Themes panel it opens work here too: both belong to the user, not to a project.

Opening or creating a project, from the start screen or from the File menu, can meet the trust question:
`project.open` refuses a project nobody answered for with `PROJECT_NOT_TRUSTED`, and the window raises the question.
That is not a failure. No problem line appears, the Open project dialog closes, and *Open in Safe Mode* or *Trust and
Open* completes the open. Where nobody can be asked (no window), the refusal stays as the problem line. A project
created in a folder that already existed (New Project accepts an empty one) is untrusted, so its open meets the question
as well; a project created in a new folder is trusted at once.

## Panels

`editor_panel` is one ImGui window with an open flag, drawn every frame through a `kit::panel_shell`: the panel's
`icon()` and `decorate()` publish its tab's decoration (a badge, a status dot, the unsaved dot), and
`draw_contents(context, shell)` draws the body with the kit while it is visible; `update(context)` runs every frame,
open or not. The workspace gives every panel it creates its registry name (`set_registry_name`), which identifies
its window; a panel drawn on its own (a test) keeps its title. The built-in panels, in the Window menu's order:

| Panel (header) | Title | Shows and does |
|---|---|---|
| `viewport_panel` (`conjure/editor/ui/panels/viewport_panel.h`) | Scene | the scene through the editor camera, with picking, camera navigation, the gizmo and the editor's overlays ([below](#the-scene-and-game-panels)) |
| `game_panel` (`conjure/editor/ui/panels/game_panel.h`) | Game | what the player sees, through the game camera; while playing it hands the mouse and the keyboard to the game, and playing or paused it is the game UI's surface ([below](#the-scene-and-game-panels)) |
| `hierarchy_panel` (`conjure/editor/ui/panels/hierarchy_panel.h`) | Hierarchy | the scene tree from `hierarchy_cache`; click, Ctrl+click, and Shift+click (range) selection; drag onto a row to reparent, drop before or after a row to reorder among its siblings, or drop on the scene's row or below the rows to move to the root; an asset dragged from the Assets panel is placed there ([below](#placing-an-asset)); a row menu with Create (a parent, a child, or a ready-made object), Duplicate, Rename, Focus, Move to root, and Delete; inline rename with F2 or that menu (`begin_rename`, `is_renaming`), committed by Enter or a click elsewhere and cancelled by Escape; a filter. A selection made elsewhere expands its ancestors and scrolls to its row. The first row is the scene, with a dot while it has [unsaved changes](#the-title-area-and-unsaved-changes); a click on it shows the scene's settings in the Inspector (`selection_set::select_scene()`). During play, a pin column and a change-dot column at each row's right edge |
| `inspector_panel` (`conjure/editor/ui/panels/inspector_panel.h`) | Inspector | the entity block (enabled, name, and the settings button, whose Advanced is off at every launch; a prefab root adds the [copy controls](#compare-prefab-copies)), the Entity section (Layer; in Advanced the guid, the parent link, and the prefab markers), then one `component.get` document per component of the primary selection, drawn through the property drawers; edits go back through `component.set` with one coalesce key per drag, so a drag is one undo entry and every other edit one of its own. The checkbox in a component's header switches it off and on (`component.set_enabled`). A row's menu resets, copies, and pastes its value ([Value forms](#value-forms)). Add Component groups the types by the menu group each was registered with and finds them as you type. While the scene itself is selected, the panel shows the scene's settings: its sky, and the gravity of its physics. During play, the pins and change dots, and Alt+click pins a row |
| `asset_properties_panel` (`conjure/editor/ui/panels/asset_properties_panel.h`) | Properties | the file selected in the Assets panel: its import settings, its last import's messages, and what was cooked from it, or a material's values. An edit of an import setting waits until Apply sends it in one `asset.import`; Revert drops what waits, and while the panel has the focus, Ctrl+Z takes back the last waiting edit first. A material's value is saved at once (`asset.set`). The lock keeps the shown file while another is selected. Closed by default |
| `project_settings_panel` (`conjure/editor/ui/panels/project_settings_panel.h`) | Project Settings | the open project's settings on pages, each member edited through `project.set_settings` ([below](#the-project-settings-window)). Closed by default |
| `preferences_panel` (`conjure/editor/ui/panels/preferences_panel.h`) | Preferences | what one person chose for the editor, whatever project is open, on the pages Graphics, Scene View, Inspector, Undo History, Themes, and Code Font, saved through `editor.preferences.set` and `editor.theme.set`. Edit > Preferences... opens it, on the start screen too. Closed by default |
| `asset_browser_panel` (`conjure/editor/ui/panels/asset_browser_panel.h`) | Assets | a folder tree beside a list or grid of assets. [Opening an Asset](#opening-an-asset) describes activation. Drag a file by its UUID to [place it](#placing-an-asset) or use the menu to [move or delete files](#moving-and-deleting-files) |
| `persist_panel` (`conjure/editor/ui/panels/persist_panel.h`) | Persist | the pins of the play session, each row going to its pin in the Inspector, and after a stop what it kept and skipped; a new pin brings it forward ([Persist in the workspace](#persist-in-the-workspace)) |
| `console_panel` (`conjure/editor/ui/panels/console_panel.h`) | Console | the `console_buffer` ring with a choice of levels, a category filter that finds a part of the name in any letter case, Group duplicates (one row for equal lines, with their count), auto-scroll and clear; the levels and the grouping are kept per user. Its tab counts the warnings and errors since the last clear |
| `history_panel` (`conjure/editor/ui/panels/history_panel.h`) | History | a Start row and the undo entries, oldest first, each with its label and who made it; a click steps the stack to that entry (`history.undo` or `history.redo` with a count and `countSkipped`, so a step skipped on the way counts and the jump stops at the clicked row); Clear. Closed by default |
| `profiler_panel` (`conjure/editor/ui/panels/profiler_panel.h`) | Profiler | the frame times from `engine::frame_stats` as a plot, the latest frame's phases, the world's entities and the frame memory's high water, and where scripts can run a Scripts section (the main thread's managed allocation, the heap size and the collections of the latest frame); Pause holds the plot. Closed by default |
| `ai_session_panel` (`conjure/editor/ui/panels/ai_session_panel.h`) | AI Session | a request line sent through an in-process loopback client, and one row per action, its own and those of connected agents: the time, the command's title, what it acted on, and how it ended. A row opens to the command and its reply, each with Copy; a batch opens to its commands. When the panel connects, it notes the paths of the token file, the inspect-only token file, and the audit log (never a token), then says `session.hello`, with the full-control token only when `--ai-token` or `--ai-inspect-token` set one. The footer shows the server's port and its agents, and its tooltip the connections, whether a token is set, and the files. Closed by default |
| `export_dialog` (`conjure/editor/ui/panels/export_dialog.h`) | Export | the folder (a relative one is relative to the project root, as in the command), the game's name, the graphics choice, Append Current Timecode, and Check Game Startup, the arguments of [`project.export`](ai-protocol.md#deleting-scenes-and-exporting). While an export runs, its steps take the place of the form, each with what it logged, also for an export that an AI client started. An export is always a Distribution export, so there is no configuration to pick. When the folder holds an exported game, a prompt asks before it is replaced. When the game fails its startup check, the person may keep the export all the same; no client gets that choice. Closed by default |
| `theme_editor_panel` (`conjure/editor/ui/panels/theme_editor_panel.h`) | Themes | the themes, the active one and a working copy to edit, opened from Edit > Preferences... > Themes > Edit Themes... ([Themes](themes.md)). Closed by default |
| `widget_gallery_panel` (`conjure/editor/ui/panels/widget_gallery_panel.h`) | Widget gallery | every widget of the kit in every state it derives, in the current theme, with a Theme dropdown that switches between the built-in themes and saves the choice as the active theme (`show_theme(context, name)`, `editor.theme.set`). Closed by default |

```cpp
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/ui/editor_panel.h"

#include <format>
#include <string>

namespace kit = conjure::editor::kit;

class counter_panel final : public conjure::editor::ui::editor_panel {
    public:
        counter_panel() : editor_panel("Counter") {}

    public:
        void draw_contents(conjure::editor::editor_context &context, kit::panel_shell &shell) override {
            CONJURE_UNUSED(shell);
            const std::string count = std::format("{} entities", context.world().entity_count());
            kit::label({.text = count});
            if (kit::button("create", {.label = "Create one"})) {
                conjure::editor::command_request request = {};
                request.name = "entity.create";
                request.args = conjure::core::json::object({{"name", "FromPanel"}});
                CONJURE_UNUSED(context.dispatcher().execute(request));   // undoable like any other edit
            }
        }
};
```

> [!TIP]
> A module's panel registers a `kit_panel_desc` record and draws with the kit in the shell it is handed, never with
> the ImGui context. The older `panel_desc`, whose callback receives the raw ImGui context, still loads, but it is
> drawn in a compatibility look and is deprecated ([The widget kit](widget-kit.md)).

<a id="moving-and-deleting-files"></a>
### Opening an Asset

In the project's Assets panel, double-click a row or tile, or select it and press Enter.

- A folder shows its contents. The workspace asks about unsaved changes before switching scenes.
- A prefab opens in its own workspace. Choose **Instantiate** from the file's menu to place a copy
  in the scene instead.
- With the renderer, a picture or environment opens a [picture tab](../../user-interface.md#picture-tabs),
  and a glTF model opens a Model tab. With audio, a sound or music file opens a Sound tab.
- A script opens through `script.open` with the file's path. Other files open in Properties.

The workspace brings an existing tab for the file to the front. Each preview shares pending
import settings and their local Undo with Properties. With a picture or model tab focused,
**F** fits that preview before the workspace can send `view.focus`.
A Sound tab plays the imported clip and can keep playing behind another tab. Starting Play stops
all such previews. After Stop, `play_controller::can_listen()` waits for the game mixer settings
to return before another preview can start.

A file's menu starts with Properties. The move actions include Rename (F2), Cut, and Duplicate.
A folder offers Paste after Cut. File actions depend on the type. Scripts have Open script, audio
clips can switch between music and sound, and scenes have Open scene. A glTF model without an
import problem offers Create prefab while editing. Files also have Reimport, commands to reveal
or copy their paths, Copy UUID, and Delete.

**List and Tiles.** The panel remembers the view in `assetsView` and reveals the selected row or
returns to the top on a switch. The table shows name, type, and status. Folders come first.
Filtering lists files at every depth below the open folder. In the grid, a filtered tile names
its folder on a second line. `look_of_asset` chooses the icon and band from the registered type
or, failing that, the importer ID. `asset_pictures` reads cooked thumbnails with limits of 512
pictures and 64 MiB. For audio, `clip_kinds` uses the import setting or checks whether the clip
streams to distinguish music from sound.

**Refresh and Import.** The panel caches the rows by database, revision, scene generation,
registered types, filter, and folder. A background job checks folders on disk after a revision
change or a one-second interval. A missing script source gets no row. Imports and file drops
target the open folder or its nearest existing ancestor. A multi-file drop can run over several
frames, with progress and one Undo.

### Moving and deleting files

The Assets panel renames (F2, in place), moves (a drag onto a folder, or Cut and Paste), and copies (Ctrl+D) what is
selected, files and folders alike, through [`asset.move` and `asset.duplicate`](ai-protocol.md#moving-and-duplicating).
A script or a folder containing one cannot be copied, since the copy would declare the same class again.
Each operation is one undo step. When scripts name a moved file, a prompt lists the places first and offers to
change those it can. None of this works while the game plays.

For more than five importable sources, Duplicate publishes the whole step before `background_imports` starts
on the copies. The status bar shows the completed and total counts, with the name of a large source when known.
Undo takes the copies out of the queue as well as the project. Redo queues the full set again, including files
that had finished before Undo.

Delete (Del) sends `asset.delete`, or `asset.delete_folder` for a folder:

- **A file that nothing uses** is deleted at once. Undo brings it back.
- **A file still in use** brings up a prompt naming its users. Choose a replacement of the same type or clear
  optional references. A required UI widget path cannot be empty. Use **Replace with...** or leave the widget in place.
- **A folder** with anything in it asks first, and the prompt says so when Undo cannot bring it back. A used file in it
  may also stay or move to another folder.
- **The file of the open scene** asks as well, since the scene is closed with it, which Undo does not take back. That is
  not possible during play. When the scene file is already gone, Save writes it back.
- **A missing file** can leave dead links. The prompt lists those files apart from the ones it can repair by
  clearing references. **Remove Anyway** drops the record and leaves those links in place. **Replace...**, when
  available, redirects the references instead.

A file that vanished from the disk keeps its row in the Assets panel, as Missing source, until the file is back or the
row is deleted. A script does not: its row goes with its file.

## The Scene and Game panels

The default layout puts Scene and Game as tabs in the central node. Both are open by default.

**Pictures.** Scene and Game each draw a camera into a separate render target and show it with the kit.
Scene, Free Aspect, and ratio previews size the target from the picture rectangle. Pixel and device previews
keep their own resolution as the rectangle changes.
The Scene panel queues its view in `update()` every frame it is open, also while
its tab is behind another one; the Game panel queues while it draws, so only while it is visible. The editor camera
is therefore always the first view the renderer draws (after a `view.screenshot`'s) and the game camera the second,
so the state the renderer keeps per view index never passes from one camera to the other when you switch tabs. In a
scene with a Post Process Volume the [exposure
history](../../../engine/renderer/guides/rendering-a-frame.md#exposure-history) follows the camera and its target instead.
The Scene view keeps rendering behind a Game tab in front, so close the Scene panel when you measure the game's frame
time. Without a window there is no ImGui renderer: the views are still drawn when a renderer exists, and nothing is
shown (`pictures_drawn()` stays 0).

**Scene panel** (`viewport_panel`, registry name `viewport`). Under its options strip it shows the scene through the
editor camera. The strip begins with a button that says 2D or 3D, the view it is in. The other controls are icons, each
named in its tooltip: Orthographic, Shading, then the Grid, Bounds, Physics, Icons, Gizmos, and Info toggles. In 3D,
Fly speed sits just left of Grid. Its icon disappears before the field when space runs short.
The Shading menu (its tooltip is "Shading: Lit" or "Shading: Ambient occlusion")
picks Lit or Ambient occlusion (the ambient-occlusion term alone as grey, for tuning SSAO) through
`view.set_debug_view`, and the picture is drawn in that mode; its tooltip names the mode, and its icon changes and takes
the accent colour while the mode is Ambient occlusion. Match game exposure in that menu, on by default, gives the lit 3D
view the exposure of the camera the Game panel shows, and `NO_POST_PROCESS` when that camera has it. The panel paints
the theme's viewport backdrop and the Grid first and draws the picture over them. The picture keeps the scene's coverage
as alpha (`renderer::view_flags::KEEP_COVERAGE_ALPHA`), so the backdrop and the Grid show only where the scene draws
nothing, and
the scene covers the Grid. A `view.screenshot` of the `"editor"` camera keeps an opaque grey there instead, so the
screenshot and the panel differ where nothing drew. The 2D view mode keeps authored colours (no post-processing).

The overlays stack in the options strip's order: the Grid under the scene, then over the picture the bounds, then the
colliders over the bounds, so a collider as large as its entity's bounds still shows. The game camera's frame, labelled
with the camera's name, and the selection outline go over those. Icons, on by default, marks lights, cameras,
sound sources and particle emitters and draws the shapes of lights and cameras. A click on a mark selects its
entity. The selection and box preview ring its disc, even with Icons off when the ring alone remains.
A camera's or light's pick bounds never supply the selection outline. With Gizmos on as well,
a point or spot light that is the primary selection has dots to drag in 3D, for its range and for a spot light's cone.
Icons also draws the shape of every Post Process Volume. With the Select tool, the primary one has dots for its size or
radius and its fade.
Physics also draws joints. Info, off by default,
adds the stats card (the play session's frame and time, the frame's CPU time, the view's GPU time and draw calls, and
the scene's sprites and entities) and the cursor chip (the world point under the pointer and, in 2D, the zoom). When
Bounds or Physics leave shapes out, a line of the stats card says so, and that line shows with Info off too. While
playing or paused the play outline frames the picture, drawn last over everything else; no banner is shown. The overlays
are the editor's own: no Game view, screenshot, or exported game shows them.

The panel's input: in 3D look and fly (hold the right button, then WASD, and E and Q for up and down; Shift is faster
and the wheel changes the speed) and orbit (Alt with a left or right drag), pan (middle drag, or right in 2D), zoom
(wheel), Focus (F), picking (left click, with Ctrl or Shift to add to the selection), and the gizmo, whose tools are the
toolbar's (`gizmo()`). The fly speed is kept in the project's `.conjure/editor_camera.json`. A plain right click
without navigation opens the Hierarchy's row menu for what is under it, or offers Create over empty space. F2 and Del
rename and delete the selection. Without a flight, Q, W, E and R pick the tool (Select, Move, Rotate, Scale) while the
panel is focused or under the cursor, unless a text field has the keyboard or a gizmo drag or a selection box is open. A
click picks in every tool: Select draws no handles, and a drag with it draws a box ([below](#selecting-with-a-box)).
Over a gizmo handle the left button is the gizmo's, while the wheel, F, and a right or middle drag still move the
camera; a camera drag goes on from its press over the picture until its release, wherever the cursor goes. When the
panel is hidden in the middle of a gizmo drag, `update()` ends the drag and its undo transaction. The picture, the pick
ray and the gizmo use the same camera and rectangle, so what is clicked is what is seen.

**View Options.** The triangle beside the axis disc opens the **Scene View** and **Icons** settings. A ball starts an
`editor_camera::start_axis_turn` around the current target. The centre dot turns through 180 degrees.
`advance_axis_turn` uses elapsed time from the kit. The last point set by F, `view.focus` or an axis click is
the orbit pivot for either Alt drag if it projects inside the picture at the press. The eye and direction rotate
together so a pivot away from the centre stays in place. Switching scenes forgets it.

In 2D the two axis switches and Field of View are disabled. In 3D, changing Field of View sends
`view.set_camera` immediately. The axis switches and two icon settings belong to the user. On commit,
`update_user_settings` reads the current settings and changes just that field, so another editor's
unrelated choices survive.

**Set Game Camera to This View** uses the only camera in the selection, or the Play camera if there are
none or several. In a Hierarchy or Scene context menu it always uses the camera under the right click.
**Play from Here** is in View Options only. It follows the [temporary start rules](../../applications.md#starting-play-from-the-scene-view).
Both actions work in 2D as well as 3D.

**Picking Under a Scaled Parent.** A click, a selection box, a drop onto a mesh, and Focus use the full
matrix that places the object in the picture. Multiplying each local matrix into its parent's matrix
keeps the shear of a rotated child under unequal scales. At an interpolated body, use its published
render matrix and compose the descendants from there. The gizmo still works with position, rotation,
and scale, and physics queries use collider shapes.

<a id="selecting-with-a-box"></a>
**Selecting With a Box.** With the Select tool, a press over the picture is a click or the start of a box. Once the
pointer has moved `kit::mouse_drag_threshold()` pixels it is a box, `is_drawing_box()` is true, and the selection the
box would make is outlined. So a click with Select picks when the button is let go; with the other tools it picks on the
press. Letting go sets the selection, which is not undoable. Shift, held on letting go, adds what the box takes, and
Ctrl switches each entity in or out. Escape, a lost keyboard focus, another scene or a hidden panel gives the box up.

The panel and [`selection.box`](ai-protocol.md#selection-by-box) share the rules in
`engine/src/editor/core/box_select.h`. In both 2D and 3D, another object in front of a candidate does not hide it
from the box. For ordinary selection, `find_pick_box` supplies the bounds, which turn with the entity.
`editor_user_settings::boxSelection` chooses the rule.

| `box_selection` | Ordinary Selection Rule |
|---|---|
| `ENCOMPASS` (default) | Every projected corner is in the box and passes the depth check. |
| `ORIGIN` | The projected origin lies in the box. |
| `INTERSECT` | The box meets or encloses the projected outline. A box strictly inside that outline misses. |

What lies behind the camera or nearer than its near plane does not count. In perspective Far is a distance from the
camera, and an object that reaches across it is drawn whole: then all of it counts, and an object wholly beyond Far does
not count at all. An orthographic view measures Far straight ahead and cuts there. Only 2D accepts marks at
any depth. `engine/src/editor/core/view_range.h` has the range rule for the icons, grid, overlay lines and
a dropped asset.

A screen sprite contributes a separate rectangle in target pixels. The origin test uses its
screen position. Intersect and Encompass use its transformed corners. A world mesh on the same entity
can also qualify it, but the result contains its GUID only once.

**Reusing Scene Bounds.** `scene_view_items` keeps placed boxes between collections. Moving or turning
the editor camera, or changing between perspective and orthographic projection, refits the view when the
collection inputs still match. A different scene or Play session, a structural change, a changed request
for overlays, a write to a watched chunk column, or a different mesh slot version can require fresh placement.

Reacquire mutable component access for each edit. The access stamps the column, so writing later through
an old pointer can leave the view stale. Use const access for inspection. Placement advances the world's
change version, while a camera refit alone leaves it untouched.

With automatic Far, the Scene view adds the travel of each active, enabled emitter to its own distance,
capped at 10,000 m of extra reach per emitter. It takes the largest reach, adds 1% headroom, and clamps the
result to 1,000–65,504 m. An explicit Far overrides this fit. See [Particle Emitters](../../../engine/renderer/guides/rendering-a-frame.md#particle-emitters).

Every style also accepts the centre of a visible camera, light, sound, or emitter icon in the box.
A geometry hit and an icon hit for the same entity give a single GUID.

`icon_scale_for` uses either a fixed screen size or a world diameter projected for the view height.
For world sizes, the panel and `selection.box` compare the projected diameter with four pixels times
the interface scale in their respective units. At 200% on a one-to-one framebuffer, a five-pixel sound icon drops
out and a ten-pixel one counts.

`scene_view_items::placements()` keeps the visible `marks()` first. Only those marks take clicks or
count towards ordinary and precise boxes. A smaller icon can still show a selection or preview ring
at the minimum size, even with Icons off. The panel omits the disc and glyph. Clipping the centre
removes the ring too. In 2D the centre must be inside the picture, but depth is ignored.

In the list of hits, the one nearest the press by projected origin or icon centre comes last.
`selection_after_box` keeps the old primary if it survives. Otherwise the last new entry becomes primary. If Ctrl
only removes entries including the primary, the lowest remaining GUID takes over.

**Precise Intersect.** With `preciseIntersect` enabled, Intersect uses `box_precision::select` in place of
the ordinary bounds test. Set it under **Scene View** in **Preferences**. The query uses the Scene view's range
and the current playback frame for an animated sprite. The Scene hierarchy supplies active targets and their
world matrices. A hit on either an enabled mesh or an enabled sprite counts. Screen-space sprites use pixels from the
top left.
Bounds wholly inside the drag count immediately, even for a transparent object. Bounds wholly outside miss.
For the remaining candidates, `box_precision.cpp` distinguishes the background before testing for a hit.

- **Sprite.** If its projected bounds surround the drag, trim clear margins from the current texture frame.
  A rectangle still surrounding the drag is background, even if it has holes. A disjoint or empty rectangle
  misses. The drag or command caches these extents by texture ID, publication version, and UV rectangle.
  For a crossing, test the two sprite triangles with tint and texture alpha. The threshold is `0.5 / 255`.
  The nearest mip level follows the projected size of the face before the drag clips it.
- **Mesh.** If the bounds surround the drag, exclude the mesh when triangles cover all four corners.
  Different parts may cover different corners. This test ignores material opacity. Otherwise, clip solid
  triangles against the drag, widening a subpixel span to one pixel about its centre. An edge touching counts.
  For masks use mip level zero and accept alpha at or above the cutoff. For blends choose the mip level at the
  nearest corner of the clipped face and require positive alpha. Mesh tint, base colour, vertex alpha, and
  the base colour texture contribute to the alpha test.

The CPU samples the nearest texel with the texture's wrap mode using published data. It performs no GPU readback
and ignores live material previews. Expect small differences at filtered edges. A published mesh without CPU
positions or indices falls back to its bounds. A missing texture contributes full opacity. Missing CPU geometry
or an empty mip chain warns once per asset ID. An unavailable mesh or a zero layer mask gives no mesh hit.
Builds without renderer support use ordinary Intersect throughout.

**Cost and Freshness.** With jobs available and more than one target, the query splits work at 32,768 triangles
in bound meshes or 256 sprites. The triangle threshold uses groups of four targets. Below that triangle count,
the sprite threshold uses the job system's default grouping. A single dense mesh stays serial.
Workers join before the main thread collects hits in scene order. The result is ready in the calling frame,
with no fixed time limit.

While the game runs the panel refreshes the preview every frame. A precise drag also gets a follow-up check
after a paused step to catch late movement. In Edit or while paused, a still preview can outlast a texture
reload until the pointer moves. `viewport_panel::finish_box` gathers fresh targets on release and applies
the result in that same frame.

<a id="placing-an-asset"></a>
**Placing an asset.** The Scene picture and the Hierarchy take an asset dragged from the Assets panel; the Game panel
does not. Both hand its uuid and an `asset_placement` to `place_asset` (`engine/src/editor/ui/panels/asset_placement.h`)
in the frame the button goes up:

- **The Scene panel** supplies a point. In 3D it is the nearest drawn mesh or sprite surface under the pointer, else
  the ground plane at y = 0 where it is within Far, else the plane through the camera's target that faces the camera.
  The boxes that select lights and cameras are left out, and a pointer ray that starts inside a mesh's bounds still
  finds its triangles. In 2D the instance keeps its own z. With Snap on, x and z are rounded to the Move step in 3D,
  and the height of the surface stays; in 2D x and y are.
- **The Hierarchy** supplies a parent, or none for a root, and the prefab keeps its local transform.
- **A texture** creates a selected sprite sized from the image or the first cell of its sheet and the pixels per unit.
- **A model** stands for its prefab: the sibling whose stamp names the model, edited or not, else the only other prefab
  with such a stamp, else a new one from `prefab.create`. Several others without a sibling are refused.

The steps (`prefab.create` when needed, `prefab.instantiate`, `entity.set_transform` for a Scene drop) run through
`command_dispatcher::run_step` with one `batch_state`, because each needs the answer of the one before. `commit_steps`
makes them one undo entry, `Place '<path>'`; a failure runs `rollback_steps`, which also removes a prefab made for the
drop, and logs the reason as a warning. While playing, the same path places a prefab into the running game without
recording it, and a model without a prefab is refused, since `prefab.create` is an editing command. The new root becomes
the selection.

While the project's files are imported, the drop waits for the dragged asset and then for its prefab
(`background_imports::wait_for`). It keeps only the uuid and the point or parent, and finds the files again when it
runs. When another scene was opened or play changed meanwhile, nothing is placed and a message says so; one that comes
while another action waits is refused with a message too.

**Game panel** (`game_panel`, registry name `game`). It draws the camera the engine shows first, `view.screenshot`'s
`"game"` (the camera `engine::find_main_camera` picks, as the runtime does: a main camera first, then the highest
priority), as the runtime presents it: with that camera's post-processing, its `post_process` overrides included, and
the debug lines the game draws. It has no gizmo, no picking and no editor overlays. Where the game draws nothing it
shows black, as a game window does. Game pixels never take the theme's colours.

The Game preview fits the simulated screen into the panel with `engine::framed_picture`. Free Aspect fills the
panel. A ratio uses the fitted size in framebuffer pixels. A pixel size keeps the chosen resolution. A second fit
applies the project's aspect ratio within that screen. The resulting rectangle in window coordinates and target
size in pixels can differ. Pass both to `scene_picture::set_rectangle` to keep the camera and HUD at the chosen
resolution when the panel shrinks.

Playing or paused, the panel has the play border at its edge. `status()` reports `game_view_status::NO_SCENE`,
`NO_CAMERA`, or
`CAMERA`. With no camera, a running game's UI can still draw over black. The panel shows a notice when it has neither
a camera view nor game UI to display.

While playing, the panel hands input to the game: the mouse while the cursor is over the picture or the bars beside it
(or a press that began there is held), and the keyboard while the panel has focus and no popup is open.
ImGui leaves those events to the engine from the next frame on. `routes_mouse_to_game()` and
`routes_keyboard_to_game()` report the last frame.
The game shares the editor's window, so a cursor mode it sets (hidden, captured or disabled) holds for the editor too.
The panel gives the cursor back (mode `NORMAL`) when play stops or pauses, and when the game stops getting the panel's
input (another panel takes the focus while the game holds the cursor or the cursor is off the picture, or the panel is
hidden), each time that happens and not every frame.

While the game holds the cursor (`DISABLED` or `CAPTURED`) and the panel has focus, the mouse is the game's wherever
the cursor is. A hidden, held cursor (`DISABLED`) reaches no other panel; a visible one (`CAPTURED`) still does.

Shift+F1 and Play > Release Mouse take the mouse back while the game goes on
(`engine::application::release_game_cursor`), and so does a pause: the cursor shows, and no mouse event reaches the
game, over the picture either, whatever cursor mode the game sets meanwhile. A click on the picture of the playing
game gives it back in the mode the game set last (`return_game_cursor`); the game sees neither that click nor a jump
of the mouse. Stop ends it. The same keyboard rule applies until the click. When only the
focus goes to another panel, the mode is kept and a click on the picture brings it back too, but a hover over the
picture is the game's, as it is any game's.

**The game's screen.** Every frame the panel is open, also while editing and behind another tab, it hands the
application the picture's rectangle in the window and its size in pixels (`engine::application::set_game_picture`).
Scripts read mouse positions from the picture's top left corner, as in the runtime, and camera picking and the game UI
measure in the same picture. Over a bar the game gets moves and releases, but the frame loop drops presses and scrolls
unless the game holds the cursor (`game_picture::framed`). A press in a bar still focuses the panel.

**The game UI's surface.** While a game runs, playing or paused, every frame the panel draws it gives the application
its picture as the surface the game UI lays out against and maps pointer events into
(`engine::application::set_game_ui_surface`). That is a `game_ui_surface_mode::PICTURE` surface from
`engine::make_game_ui_surface`: the picture's rectangle in window coordinates, the ones pointer events carry, and
the map from there onto the pixels of the picture's target (`game_ui_surface::to_surface`; [the game UI
surface](../../../engine/engine/guides/frame-layers-and-time.md#the-game-ui-surface)). Paused, the surface stays, so
the game UI still draws and protocol input still reaches it; a person's input reaches the game only while playing.

- The surface takes its pixel size from `scene_picture::target_size()`. During a splitter drag, the panel resizes
  the target each frame and publishes the new rectangle and pixel size together for layout and pointer mapping.
  Without a target, the panel uses `scene_picture::pixel_size()`, the rectangle in framebuffer pixels with at
  least one pixel on each axis.
- With no game running, a panel that is not drawn or a panel with no area, the surface is empty
  (`engine::game_ui_surface::hidden()`, mode `HIDDEN`): the game UI keeps its last layout and ignores the pointer.
  `update()`, which runs every frame before the panels draw, empties it while editing, so the first `update()` after
  `play.stop` empties it at once. It also empties it when the panel was not drawn since the last `update()`: a
  hidden tab and a closed panel are not drawn, so their surface goes empty one frame after the last frame that drew
  the panel. A panel with no area hands over the empty surface itself, in the frame it draws so.
- A headless editor has no Game panel, so its surface stays the default, `WINDOW`: the game's whole picture.

## The Project Settings window

Window > Project Settings opens it (`project_settings_panel`, registry name `project_settings`). A search and a list of
pages lie at its left (`settings_window`, which Preferences shares). Project is the project itself: its name, version,
startup scene, and icon, then its folder, the version it was made with, and its two roots. Window, Time, Layers, and
Extensions follow, and the Modules group has a page for each module's settings object. A search keeps the pages that
hold a match and, on the page shown, the rows that do. It opens the page with the strongest match: one whose title or
section has that name, then one with such a row, and last one where only a row's help says it. A page chosen in the
list stays until something else is searched for.

- The icon is an asset path like any other in the project file. `asset.move` and its Undo take it along, `asset.delete`
  lists the project file among the references, and the Assets panel's question calls that user "Project Settings". An
  `icon` member that is not a path of the project's assets belongs to another tool and is left alone.
- Choose Picture offers only picture files of the project's own assets, since the start screen reads the file itself.
  `project.set_settings` answers `INVALID_ARGS` for a picture inside another asset (`crate.glb#texture/0`).
- Rows read as people read them, in sentence words ("Max fixed steps per frame"). A unit symbol keeps its case:
  `time.fixed_hz` reads "Fixed Hz", never "Fixed hz".
- A label is one line. One too long for its slot ends in an ellipsis after the last character that fits, and shows whole
  in place while the pointer rests on it.
- A row's tooltip says what the setting does ([Property help](#property-help)). A list the panel only shows adds how to
  change it.
- A right click on a row or a group offers "Copy Name in Project File", which copies the member's name in the file
  ("time.max_fixed_steps_per_frame", "layers[3]" for a layer). The Folder row has no name there, so no menu.
- The graphics backend and GPU validation are each computer's own choice, so they are in Preferences.
- A module is switched off in the file alone (`enabled` in its settings object). While it is off, its page shows that
  row, which says so and can turn it on.

Each edit sends one `project.set_settings` request. It merges the changed member, validates the result, and
writes the file. [Undo](ai-protocol.md#project-settings-and-undo) puts the earlier text back, and keeps what somebody
changed in other settings meanwhile. The object layers, the collision layers and their pairs, and the sound groups work
differently: their edits wait together in a List Changes section at the end of their pages. Undo there takes back the
last one, Revert drops them all, and Apply sends them in one request, after a question when a change touches something
in use.

Text and number fields send when the edit is committed (Enter, loss of focus, or the end of a drag).
Check boxes and choices send at once. A list of three numbers such as `physics.gravity` is a vector field
whose components send on commit. An unchanged value sends nothing. A refused edit keeps the old value and
shows the error under its row; a value the project [could not open with](ai-protocol.md#project-settings-and-undo) is
refused too. The Always include list takes folders and assets dropped on it, and its rows can be put in another order or
removed. The project folder, schema and engine versions, asset and cooked roots, `cooked`, other modules' extensions and
every other list are shown read only. `apply_setting(context, section, key, value)` is what a committed field calls.

The Rendering page's defaults are the exception, in a build with the renderer: one group per settings group
(Post Process, Shadows, Ambient Occlusion, and Anti-Aliasing) with a row for every field, whether the file has its key
or not, showing the value in effect. A row's tooltip says what the setting does and, while the file has no such key,
names the engine default as the row shows it ("Off", "ACES fitted"). Each edit sends one leaf of `rendering.defaults`
(`apply_render_default`), which the renderer checks and applies from the next frame, so the picture follows the edit and
its undo. The menu of a row whose key is in the file (`DEFAULTS_ROW_MENU_KEY`) also offers "Use engine default", which
removes the key. FXAA subpixel shows only while the post filter is FXAA or the file holds its key. Problems the editor
found when it read the file's defaults show under their row, their group or the Defaults header until the file is fixed.
Each problem can be fixed on its own while the others stay, because `project.set_settings` refuses an edit only for a
problem the edit adds or leaves in what it sets ([Rendering settings](ai-protocol.md#rendering-settings)).

The MSAA sample count is a choice of Off, 2x, 4x and 8x. The counts this machine's GPU cannot render are greyed and
cannot be picked; without a renderer only Off can be. While any count is greyed, the row's tooltip explains that
this machine cannot render it, and that the project file can still set it for GPUs that can. A count the file already
holds shows as the value even when it is greyed; the renderer then uses the largest supported count below it.

## Property help

What a property does is written once, in the table of the private `editor/core/property_help_texts.h`: one text for each
built-in component field, rendering setting and project setting. The table is compiled into the editor alone, so no
exported game carries the texts. `help::field_text(type, field)` answers for a reflected field and falls back to the
field's own `tooltip` attribute, so a component of a game's module keeps the text its module gives it.
`help::setting_text(section, key)` answers for a project setting. The Inspector, the Project Settings window, and the
commands `reflection.components` and `reflection.type` all ask there.

`tests/editor/test_property_help.cpp` fails by name for a built-in field or a setting without a text, and for a text
whose field or setting is gone. When you add either, write its text: what the person sees change first, then the unit,
limits and default where they matter, then when it takes effect, without a name from the code or the file.

The exact name is in the row's context menu instead. "Copy field name" copies the field's path in its component
("cameraData.nearPlane"). While the game runs, the same menu pins or unpins the row's whole value. A row of the
Inspector's Entity section names the component as well ("layer.index", "parent.value"), because that section holds
several.

<a id="value-forms"></a>
## Value forms

A rotation and a colour can be shown in several ways: a rotation as its three angles or as a quaternion, a colour as
RGBA from 0 to 1 or 0 to 255, HSVA, hex, or one integer. The stored value is the same in all of them.

- **Edit > Preferences... > Inspector** sets the form of every row (`rotationForm` and `colourForm` of the
  [user settings](headless-and-commands.md#user-settings-and-the-ui-host)).
- **Show As** in a row's menu sets the form of that field alone, for every entity (`valueForms`, by
  `<component>.<field>`).
- **Copy As** copies a colour as text in the chosen form. Hex and the integer cannot hold a colour brighter than white,
  so they are disabled for a field that allows one.

The same menu has Reset to default, Copy value (Shift and a right click on the row), and Paste value (Shift and a
click). A colour's menu has Copy As and Paste instead of the last two. Paste is disabled while the clipboard holds
nothing that fits the field.

## Property drawers, gizmo, hierarchy cache

`property_drawer_registry` maps every `core::reflect::field_kind` to a drawer that draws its value with the kit: the
inspector reads a component as JSON, hands each field to the drawer for its kind inside the property row the
registry opens for it, and writes the new value back through `component.set` when the drawer reports a change. The
constructor installs the built-in drawers; `set(kind, drawer)` replaces one, and an empty function restores the
built-in one.

The Inspector enables the [property grid divider](widget-kit.md#property-rows) and keys each component's width by its
type, and a script's by its class. Each drawer gets the space left for values after its section applies the label
width the user gave that type.

With several entities selected, the Inspector draws the last one's values in the sections that all of them have, and a
private `inspector_selection` compares the others with it. A row whose values differ carries
`field_mark_flags::MIXED`. A line below counts what only some of them have, each script as one component, and its
tooltip names them.

- **Edits.** Each edit becomes one `component.set_many` on the members that changed, in one Undo group. It patches each
  entity's value as it is at that moment, so the members a person left alone keep their own values. If one entity refuses
  the value, nothing is written.
- **Identity.** The entities are held by guid and handle. An edit in progress ends when one of them is destroyed or
  others are selected. What happens to other entities, such as a spawn during Play, does not end it.
- **Scripts.** Objects share a script section when they all have that class, even if it occupies
  different slots. Each object can have the class once. The Inspector compares a field without a
  stored value by its class default. An edit writes only changed fields. Reset removes the stored
  value while editing and writes the default during Play.
- **What a script refuses.** No entity is changed when one of them no longer has the script, when the script could not
  read the new value, or when the game has changed the list of the edited item since the lists were compared.
- **Lists that differ.** They share no order to edit by index, so the row is one dash in a field that takes no edit.
  Reset to default and Paste value in its menu replace the whole list on each entity.
- **Cost.** A still editor compares nothing again. While the game runs, values are compared again after
  `inspector_panel::OVERRIDE_RECOUNT_FRAMES` simulated frames, twice as many with 250 entities, three times as many with
  500, and so on. They are compared at once after a command, and after each step of a paused game.
- **Component values.** Copy Component Values and Copy as JSON need a single object, as do pins,
  Add Component, and the banner's Revert and Apply shortcuts. Changes can compare selected copies
  one at a time. Paste Component Values can replace a shared component or
  script class across the selection. Paste Component Values as New skips objects that already
  have it. It cannot add a second Transform.

A **Post Process Volume** has rows of its own (`draw_volume_rows`, private to the registry), in the order and under the
headings of the table `VOLUME_ROWS` in `editor/ui/volume_rows.cpp`. A row with a tick edits two fields:

- **Value.** It is read only and greyed while the tick is off, and the component keeps it. An on/off setting is a choice of
  On and Off beside the tick.
- **Menu.** Reset to default writes both fields. Paste value writes the value and turns the tick on. Copy value and Copy
  field name take the value's field alone.
- **Several entities.** The row shares `prepare_edit` and `collect_edit` (`editor/ui/property_edit.h`) with every other
  row, so a sum counts with each entity's own number. A tick that differs shows as partly on, and a click turns it on for
  all. The value takes edits only while the tick is on for all. Size and Radius show only when they apply to every
  entity (`inspector_values::shown_by_all`), which also decides the rows of a light and a joint.
- **One step.** Both writes join the frame's one `component.set`, or one `component.set_many` for several entities.

When you add a setting to the volume, add its row to the table: a field the table leaves out has no row.

The built-in drawers: a bool is a checkbox, an integer or a float a number field (dragged, or typed), a string a text
field, a guid a field of its guid, an asset reference an asset slot showing the asset's file name at rest and its guid
while it is edited (the Inspector shows the guid in Advanced; with `property_walk::assetKind` it has the asset's icon
and takes a dragged asset of the field's type, and a mesh field a model, whose meshes it then lists), an entity
reference a field showing the entity's icon and name, with a searchable list of the scene's entities and a place to drop
a Hierarchy row, a vector a vector field with axis tags (a colour, by its name, a swatch), a rotation an angle field of
its Euler angles in degrees, a matrix four rows of four numbers, a transform its position, rotation, and scale on three
lines, an enumeration an enum field (a flags enumeration a checkbox per flag), and anything else its value in short,
read only. A nested struct, a list, and a JSON object are groups of rows.

- Numbers are held to whichever of the field's `min` and `max` attributes are set: a value typed or dragged outside
  them is clamped. Integers are edited in their own type's range.
- A float field whose attributes carry a unit is shown as an angle: a `RADIANS` field in degrees (its `min`, `max`
  and step converted with it), a `DEGREES` field as stored. Both show the degree sign after the value
  (`kit::ANGLE_UNIT`, "90°"). The value is written back in the stored unit, and only when it was changed.
- For a fresh quaternion, `rotation_angles` uses both sine and cosine to recover Y in double precision.
  At either pole (Y at ±90°), only the combined turn about X and Z is known. The Inspector puts it on X
  and starts Z at zero. Just short of the pole it retains the tilt while the components can distinguish it.
- `short_angles` tries zero to four decimal places per axis and restores full angles where needed to
  reproduce the rotation. A stored turn of −9° opens as `-9`. Editing X uses the unrounded values of Y
  and Z. The field remembers angles you type, even past 90°, while the quaternion still represents that turn.

A float that is infinite or NaN (`"inf"`, `"-inf"` and `null` in the component's JSON, see
[Reflection](../../../engine/core/guides/reflection.md)) is shown as `inf`, `-inf` or `nan`, in a number field and in
each component of a vector, a matrix or a transform. It stays as it is while you edit the fields and components next to
it, and a number typed or dragged over it replaces it. The inspector never adds one: typing `inf` or `nan` into a field
writes nothing, so set an infinity with `component.set` and the string `"inf"`. A colour with such a channel is edited
as numbers instead of a swatch until every channel is a number again, and a rotation with such a component shows `nan`
for its three angles; typing one angle repairs it, with the angles that are still not numbers taken as 0.

### Compare Prefab Copies

Open **Changes...** on a prefab root in Edit. The Inspector passes the selection to
`copy_changes_window`. The picker switches between selected roots without altering the
selection. Identical paths get numbers. Both row and whole-copy actions target the displayed
copy. Enter confirms **Apply All** when enabled. Escape closes the window.

The banner hides the override count and blocks its Revert and Apply shortcuts while the
prefab lacks component values after a module change. With a known count of zero, Revert
is disabled. A different root name, rotation, or scale still enables Apply on a single
scene copy. Moving it alone does not.

The window and [`prefab.changes`](ai-protocol.md#compare-and-change-one-copy) use the same
comparison. The window checks the displayed copy and source again before dispatch.
In a prefab draft it passes the document number and shows a reminder to go Back after Apply.

### Script sections

Double-click a script section's title or choose **Open Script** from its menu to open the source.
**Open in Explorer** reveals the file. Both actions send [`script.open`](ai-protocol.md#working-with-script-assets)
with the stored class name, falling back to its hash when the name is empty.

A script's section lists the fields of its class from the script class registry, in the order of its C# code with those
of the base classes first. While editing, a field shows the value its entry holds, or the class default when the entry
holds none or one that does not fit the field (`scripting::field_value`). An edit writes only the member it changed into
the entry, so a field nobody touched keeps following the script's code; `component.get` and the scene file hold the
entry's own fields alone. While playing, the section shows what the entry holds: a running script holds every field, and
one without an instance only its own (the note **Not running.** says so). `[HideInInspector]` fields are left out of
both. A default of an `Entity` field is read only, and so is a default that is not known because the class could not be
created. When the class is not loaded, the fields come from the notes of the last loaded build
(`script_build::class_info`). A class that is not in those either shows the entry's own values.

A note above the fields says why a script is not up to date, and its tooltip says more: **Not compiled yet**,
**Compiling scripts...**, **Not compiled: Other.cs has an error**, **Changed since it was compiled**, or **Scripts can't
run: no .NET found** while `editor_context::can_run_scripts` is false. An error in the script's own file marks the
section as a problem instead: its tooltip gives the error, and an Open Script button stands above the fields.
`script_build::section` picks the note, and `engine::script_section_status` holds the order of the states.

**Missing Script.** When no script in the assets declares the class of an entry, the section is titled **Missing
Script** with the lost class as its tag. Moving or renaming a file within the assets loses nothing, since the class name
is the link. The editor waits until it can be sure:

- After a change it reads the list of scripts again first.
- While a build runs, and after an added or changed script until its build is loaded, the class may still turn up.
- A script that cannot be read to its end may hold the class. A file whose `#if` branches leave different namespaces or
  types counts as such. A current, loaded build without the class settles it all the same.
- After a failed build the section shows the error instead. But if scripts were only deleted since the last loaded
  build, it is titled **Missing Script**: the build may have failed because another script uses the lost class, and
  **Locate** repairs that.

A class that only the compiler found, such as a generated one, is not called missing.

The section has a fold key of its own, so it opens even if the script's section was folded. **Locate** and **Remove**
sit above the stored values, which are disabled. Both buttons are disabled during Play.

- **Locate** opens a file picker for C# files, or lists the project's script classes in **Locate Script** when the
  system has no picker. The same dialog asks which class is meant when the file has several. A file outside the assets
  is copied into them after a question, or refused at once when a file of that name is already there. A file in the old
  `scripts/` folder of the project brings up the move question instead, if there is something to move. Then every object
  of the open scene with the missing class gets the chosen one, and the scripts are compiled. Only the class name and
  its hash change, never the fields. One Undo takes back the change and the copy.
- **Remove** takes out the selected script entry. Removing the last entry removes the script component.

On a prefab instance both buttons change the scene, and Apply takes the change to the prefab. Over the protocol, use
[`script.relink`](ai-protocol.md#repairing-a-missing-script). The panel only notes that Locate was pressed: the
workspace takes the request (`take_locate_request`) once the panels are drawn and opens the picker then.

A script's fields are not reflected, so the Inspector draws them with `draw_json`, by the shape of each JSON value:
a number as a number field, a string as a text field, a list of two to four numbers as a vector field. Where the class
is loaded, the Inspector also says which fields are lists and which hold integers: a list is a group with a row per
element, whatever its length, and an `int` or enum field takes no number outside the range of an `int`. A script field
spells an infinity or NaN as reflection does, `"inf"`, `"-inf"` or `null`
([Scripts, components and the runtime](../../../engine/scripting/guides/scripts-and-components.md#fields)). How such a
value draws depends on where it stands:

- In a `float` or `double` field, and in a list of them, `"inf"` and `"-inf"` show in the number field. A number typed
  there is stored as one.
- A vector with an infinite component is a group with a row per component, and the infinite one is a text field. Text
  typed there is stored as a string, and the script takes only `"inf"` and `"-inf"`. Any other text, a number included,
  does not fit the field, so the row shows the class default and the script starts with it, with a warning. The numbers
  typed into the row after that are stored as numbers.
- With several entities selected, a text that does not fit is refused with a warning, and every entity keeps its vector.
- NaN shows as `none`, read only.
- A number field never produces one of these values: set them with `component.set` and the spelling.

For tools of your own, `draw_object(type, object, readOnly, section, walk)` and `draw_json(label, value, readOnly,
section, walk)` draw a whole value into an open `kit::property_section`. The `property_walk` gives the base path and
pointer, and its `property_marks` ask the caller for each field's row marks (`property_field { field, path, pointer,
container, component }`) and report a pin press: the row's status pin, Pin value or Unpin value in its menu, or an
Alt+click on the row. An Alt+click on one component of a plain vector names that component
(`property_field::component`, 0 for x to 3 for w), so the caller can pin it alone. The inspector's pins and change
dots are drawn this way. `draw_json` also asks the walk's `member` function, when it has one, what the caller knows of
each member of the object (`json_member_info`): a `readOnly` one shows its value and takes no edit, a `list` is a group
with a row per element even where it holds two to four numbers, and `kind` is what its value or its elements are: an
integer kind, or `ASSET_REF` for asset slots that take the type `assetType` names. The inspector answers it for a
script's fields from the loaded class.

`gizmo_controller` drives ImGuizmo: the first manipulated frame opens an undo transaction and caches the selected
entities' world matrices, every frame with a delta dispatches `component.set_many` on the local transforms
(through the parents' inverse world matrices, pivoting at the centroid), the release ends the transaction. It sends
only the members the drag changed: a move sends the position, a rotate or scale what moved, so pinning that member
alone keeps the whole drag. A selected entity whose ancestor is also selected follows that ancestor instead of
receiving the delta itself.

- `set_operation`: `SELECT`, `TRANSLATE`, `ROTATE` or `SCALE`. `SELECT` draws no handles and starts no drag.
  `UNIVERSAL`, all three at once, has no toolbar button.
- `set_space` (world, local).
- `set_snap(enabled, translate, rotateDegrees, scale)`: defaults 0.5, 15 and 0.1, off. The toolbar's Snap toggle
  and step field drive it, and `snap_enabled()` and the step getters read it back.
- `is_over()`: the mouse is over a handle of the gizmo the last `draw` showed; false after a frame with nothing
  selected, so picking works again.
- `end_drag` closes the drag's undo transaction. When the left button is still down (the Scene panel was hidden in
  the middle of the drag) the gizmo stays hidden until the button is released, so that press cannot start a second
  drag.

`hierarchy_cache` is the hierarchy panel's flat row list. `refresh_if_dirty(scene, selection, play)` rebuilds the rows,
one pre-order walk, when the scene's structure, the expansion state, the filter or, given a play controller, its
`marker_version()` or its edit log's `places_version()` changed, and `invalidate()` forces the next rebuild. The
expansion state (`set_expanded(scene, entity, expanded)`, `is_expanded(scene, entity)`, `reveal`) is keyed by the
entity's guid, so it survives play and stop and never passes to an entity that reuses an index. `set_filter` is a name
filter, and `refresh_labels(scene, selection, first, last)` re-reads the names, enabled state and selection of rows
already built, O(range) and without a rebuild; the panel calls it for the visible rows. The rows are
`hierarchy_row { entity, nameId, parent, children, pins, depth, flags }`; in a play session the flags add `PINNED`,
`PINNED_WHOLE`, `PINNED_WITH_CHILDREN`, `TOUCHED` and `UNPINNED_CHANGE`. `UNPINNED_CHANGE` marks a touched entity with
a logged change that no pin keeps, its own or an ancestor's pin with children; it is the hierarchy's dot.

## Persist in the workspace

While playing or paused the panels show and make the pins of play-mode persist: the values `play.stop` keeps instead
of discarding them. The commands are on [The AI control protocol](ai-protocol.md#keeping-values-from-play) and the
C++ side on [Headless mode and the command model](headless-and-commands.md#play-mode-persist). The panels pin and
unpin through `play_controller` directly, as the UI client (0): pins are UI state, like the selection, so drawing and
pinning never change the scene revision. The Persist panel lists the pins and its tab counts them. A new pin, from
any panel or client, brings the Persist panel forward without taking the focus (`editor_workspace::bring_forward`).

- **Inspector.** The entity pin, an icon-only button beside the name, whose menu pins with the children, unpins the
  entity or unpins everything on it. A pin on each component's header, beside a "changed in play" dot; the Entity
  section's pin keeps the entity's name, layer and prefab markers. On each field's row, a leading status column: the
  pin while anything in the row is pinned, else a change dot when play changed the value. While the pointer is on a row
  that can be pinned, the column offers the pin in the dot's place, and a click on it pins the whole value. A pinned
  value shows the persisted mark. Of a script, only its fields take a pin: the script entry's class and hash and its
  `started` and `created` flags are not values, so they have no toggle. On an entity created during play any pin keeps
  the whole entity, and the entity block says so.
- **Alt+click.** An Alt+click on a row pins its whole value, or unpins it, as Pin value and Unpin value in the row's
  menu do; a wider pin greys the entry. In a component added during play, any pin keeps the whole component: the
  offered pin's tooltip says so and the entry reads Pin component. On one component of a plain vector (Position's Y;
  not a colour swatch or a UV rect) an Alt+click pins that component alone (`transform.position.y`), and only that
  component shows the persisted mark.
- **Changed in play.** The dots compare the component with the scene of before play, for the selected entity only,
  collapsed components included. A running script's `started` and `created` flags, and the class defaults its
  edited form leaves out, do not count.
- **Hierarchy.** Every row keeps two marker columns at its right edge, filled or not, so they line up down the tree:
  the dot at the edge and the pin just left of it. No text names a pin. The pin shows when a pin names the entity,
  and the dot while a change an editor command made to the entity is kept by no pin; a change the running game made
  marks nothing. Their tooltips: "Pinned: kept when play stops", "Changed in play, not pinned", or "Changed in play,
  every change pinned".
- **Persist panel** (`persist_panel`, `conjure/editor/ui/panels/persist_panel.h`, open by default beside Assets).
  While playing or paused a tool row says what Stop does with the pins and offers Unpin all, and a table lists every
  pin in pin order. A row shows the entity, what the pin keeps in the inspector's names ("Transform > Position",
  "Sprite", "Whole entity"), the edit (the value when play started, an arrow and the value now), what Stop does
  otherwise than apply it (destroyed in play: skipped; created in play, or a component added in play: kept whole),
  who changed it last (the Inspector, a gizmo drag, the editor, an AI client or the game) and Unpin. A value is shown
  in short, never as JSON: an f32 in its shortest form, `0.2`, also when an older file or a client spells it
  `0.20000000298023224` (`value_summary`). Colours and angles are computed from the stored f32, so both spellings show
  the same, and the two count as the same value: a pin whose spelling alone differs changes nothing at Stop. While
  editing the panel says how pins are made and shows what the last stop did: how many pins it applied, and a table of
  the skipped pins with their reasons, until the next play. For example, the panel says “The entity was destroyed
  during play.” A client can use the corresponding `reason` code, `ENTITY_DESTROYED`, in the `skipped` list
  returned by `play.stop`.
- **Going to a pin.** A row's click, double click or Enter selects its entity (`selection.set`). The workspace then
  brings the Inspector forward and sends it to the pin (`inspector_panel::reveal_pin`), which scrolls to what the pin
  keeps and lights it in the persist colour for a moment. A pin whose entity was destroyed in play goes nowhere. The
  selected entity's rows draw selected, and a row's Unpin takes its own click.

## Testing the UI

`imgui_frame_scope` gives code without the engine's `imgui_layer` a frame to draw in: when a context exists it
only brackets `begin_frame()` / `end_frame()` on it, otherwise it creates one with a built font atlas and docking
enabled and destroys it later. `set_mouse(position, leftDown)` feeds input, and `set_display_size(size)` sets the
display size of the frames that follow (the 1x1 display of a window that has not reported its size, then a real
one). Nothing is rendered, so every panel can be drawn against the null device in a unit test.

> [!WARNING]
> ImGui has one context per process and the engine's `imgui_layer` owns it. Never call `ImGui::CreateContext`
> or `SetCurrentContext` from a panel or a module; draw inside the frame the engine opened.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `unique_ptr<engine::layer> create_editor_layer(editor_context &)` | the UI layer for `editor_application::initialise` |
| `result<std::vector<core::image>> editor_icon_images()` / `result<void> apply_editor_icon(platform::window &)` | the editor's window icon |
| `void editor_layer::request_layout_reset()` / `request_theme_refresh()` / `bool theme_refresh_pending()` / `theme_applier &themes()` / `editor_workspace *workspace()` / `bool on_close_request(engine::engine_context &)` | the UI host, its theme and workspace; a window close asks first |
| `class editor_panel { explicit editor_panel(std::string title, bool open = true); title(); is_open(); set_open(bool); draw(editor_context &); virtual draw_contents(editor_context &, kit::panel_shell &) }` | a panel |
| `void editor_panel::set_registry_name(string_view)` / `registry_name()` / `window_name()` / `static window_name_for(string_view title, string_view registryName)` | the panel's window identity |
| `void panel_registry::add(panel_descriptor)` / `add_module_panel(const module_panel_entry &)` / `bool remove(string_view)` / `usize remove_owned_by(string_view)` / `find(string_view)` / `descriptors()` | the panel list |
| `void editor_workspace::create_default_panels(editor_context &)` / `sync_module_panels` / `update` / `draw` / `bool open_panel(string_view)` / `show_panel` / `bring_forward` / `close_panel` / `find_panel` | the workspace; `show_panel` gives a panel the focus, `bring_forward` only selects its tab |
| `result<void> editor_workspace::load_layout(editor_context &)` / `save_layout(editor_context &)` / `void set_layout_file(std::string)` / `request_layout_reset()` / `bool default_layout_pending()` / `static u32 dockspace_id()` | the layout and its file |
| `void editor_workspace::request_save_scene(editor_context &)` / `request_save_scene_as` / `bool save_scene_as(editor_context &, string_view)` / `save_as_pending()` | Save scene and Save scene as |
| `result<void> editor_workspace::request_open_project(editor_context &, string_view)` / `request_create_project(editor_context &, string_view, string_view)` / `request_open_scene` / `void request_new_scene` / `request_quit` / `bool request_close(editor_context &)` / `result<void> resolve_unsaved_prompt(editor_context &, unsaved_choice)` | switching projects and scenes, quitting |
| `bool editor_workspace::answer_trust_prompt(editor_context &, bool trust)` / `answer_trust_prompt_in_safe_mode(editor_context &)` / `trust_prompt_error()` | the answer to the project trust question: Trust and Open, Cancel, or Open in Safe Mode |
| `void editor_workspace::trust_and_reload(editor_context &)` | the Safe Mode bar's Trust and Reload |
| `void editor_workspace::show(prompt question)` | asks a question or shows a message once ([Prompts](#prompts)) |
| `result<void> start_screen::open_project(editor_context &, string_view)` / `create_project(editor_context &, string_view, string_view)` / `open_recent(editor_context &, usize)` / `remove_recent(editor_context &, const path &)` / `void refresh(editor_context &)` / `entries()` | the start screen |
| `void property_drawer_registry::set(field_kind, draw_fn)` / `const draw_fn &drawer(field_kind)` | drawers per field kind |
| `bool property_drawer_registry::draw_object(const type_info &, json::document &, bool, kit::property_section &, const property_walk &)` / `draw_json(string_view, json::document &, bool, kit::property_section &, const property_walk &)` | a whole value with its paths, pointers and marks |
| `void gizmo_controller::apply_delta(editor_context &, const math::mat4 &)` / `end_drag` / `set_operation` / `set_space` / `set_snap` / `snap_enabled()` / `is_over()` | the gizmo |
| `gizmo_controller &viewport_panel::gizmo()` / `void pick_at(editor_context &, const math::vec2 &, bool)` / `pictures_drawn()` / `views_submitted()` / `is_shown()` | the Scene panel |
| `game_view_status game_panel::status()` / `pictures_drawn()` / `views_submitted()` / `routes_mouse_to_game()` / `routes_keyboard_to_game()` | the Game panel |
| `bool project_settings_panel::apply_setting(editor_context &, string_view section, string_view key, const json::document &)` / `last_error()` | Project Settings |
| `bool project_settings_panel::apply_render_default(editor_context &, string_view group, string_view field, const json::document &value)`; `DEFAULTS_KEY`, `DEFAULTS_ROW_MENU_KEY`, `ENGINE_DEFAULT_ITEM` | one leaf of `rendering.defaults` (`group` its project key, `field` the reflected name, a null value for the engine default); the Defaults group's key, the key of a Defaults row's right-click menu, and its item for a key in the file |
| `static string persist_panel::value_summary(editor_context &, const persist_entry &, usize)` / `before_summary(...)` / `target_text(...)` / `rows_drawn()` / `skips_drawn()` / `optional<persist_entry> take_go_to_request()` | the Persist panel; the pin a row asked to go to, once |
| `void inspector_panel::reveal_pin(const persist_entry &)` / `bool changed_in_play(string_view)` / `bool advanced()` / `void set_advanced(bool)` | the inspector's pins and markers, and its Advanced setting |
| `bool hierarchy_cache::refresh_if_dirty(const scene::scene &, const selection_set &, const play_controller * = nullptr)` / `invalidate()` / `set_filter` / `set_expanded(const scene::scene &, entity, bool)` / `reveal` / `refresh_labels` / `rows()` | the hierarchy rows |
| `void hierarchy_panel::begin_rename(editor_context &, ecs::entity)` / `is_renaming()` | inline rename |
| `imgui_frame_scope::begin_frame()` / `end_frame()` / `set_mouse(const math::vec2 &, bool)` / `set_display_size(const math::vec2 &)` | a frame for tests |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Headless mode and the command model](headless-and-commands.md), [The AI control protocol](ai-protocol.md)
- C++ guide: [The toolbar and the status bar](toolbar-and-status-bar.md), [The widget kit](widget-kit.md), [Themes](themes.md), [Fonts and code ligatures](fonts.md)
- C++ guide: [Rendering a frame](../../../engine/renderer/guides/rendering-a-frame.md) (the ImGui backend), [Writing a module](../../../engine/modules/guides/writing-a-module.md)
- 🛠 Handbook: [Editor Architecture](../../editor.md)
- 🛠 Handbook: [Branding and Application Icons](../../../project-reference/branding-and-application-icons.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
