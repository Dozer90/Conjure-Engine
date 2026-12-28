[Create with Conjure](index.md)

# The editor tour
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
This tour is for you once you have made your first project and want to find your way around the editor. It walks
through the window one part at a time: what each panel shows and what you do with it, how to move around the Scene
view and change what you select, what Play and Stop do to your scene, and how to save your work. Afterwards you will
know where everything is and what it is for.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## The window at a glance

<!-- screenshot: editor-tour/whole-window: the whole editor window in its default layout, nothing selected; the feature_test sample project open with scenes/feature_test.scene.json loaded and no unsaved changes, editing (not playing), Window > Reset layout applied first; Midnight theme, 100 % scale, window 1920x1080 -->
![The whole editor window in its default layout](images/editor-tour/whole-window.jxl)

The first time you open a project, the editor arranges its panels like this:

```text
 Menu bar   File  Edit  Assets  Entity  Play  Window  Help   My Game / Untitled ●
 Toolbar    Select Move Rotate Scale  Global  Snap | 0.5     Play Stop Step      Layout: Default
+-------------+-------------------------------------+------------------------------+
| Hierarchy   | Scene | Game                        | Inspector                    |
|             |                                     |                              |
|             |                                     |                              |
+-------------+-------------------------------------+------------------------------+
| Assets | Persist                                  | Console                      |
+-----------------------------------------------------------------------------------+
 Status bar  ● AI port 47820                          build · D3D12 · your GPU   60 fps · 16.7 ms
```

- **The menu bar** runs along the top. After the menus it names what is open: the project, a slash, then the scene.
  A dot after the scene's name means it has unsaved changes; its tooltip says **Unsaved changes**.
- **The toolbar** sits under the menu bar. It holds the tools for moving things in the Scene view, Snap, the play
  controls and the **Layout** menu. See [The toolbar](#the-toolbar).
- **The left column** holds the **Hierarchy**: every entity in the scene, as a tree.
- **The centre** holds the **Scene** and **Game** panels as two tabs. **Scene** is in front: it is where you look at
  and arrange your scene. **Game** shows what the player will see.
- **The right column** holds the **Inspector**: the settings of what you have selected.
- **The bottom row** holds **Assets** and **Persist** on the left, and the **Console** on the right.
- **The status bar** runs along the bottom. From the left it shows whether an AI agent can reach the editor and how many
  are connected. While the editor imports your project's files, a count follows ([While your files are
  imported](#while-your-files-are-imported)). From the right come the build, the graphics backend and your GPU, and the
  frame rate with the time a frame takes.

The toolbar and the status bar are fixed: you cannot close or move them. Every other part is a panel you can move,
close and reopen ([Moving panels](#moving-panels)).

Some panels start closed. **History**, **Profiler** and **AI session** open in the bottom row when you choose them
from the **Window** menu. **Export**, **Themes** and **Widget gallery** open as floating panels, and
[Project Settings](#project-settings) opens as a window of its own.

A new project has no scene yet, so most panels say so: the Scene panel shows **No scene is open** and the Hierarchy
shows **No scene open**. Choose **File > New scene** to make one, then save it ([Saving a scene](#saving-a-scene)).

### While your files are imported

Before the editor can use a file, it imports it: it makes a version of the file that the engine reads quickly. It does
this once for each file, and again when you change the file or its import settings. After an update of Conjure it may
import some files again too. When you open a project with many new or changed files, for example one you just
downloaded, the window opens as soon as the startup scene and the files it uses are ready. The editor imports the rest
while you work.

- **The status bar** counts them: **Importing 1220 of 3400**. The count goes away when all are done.
- **In the Assets panel,** a file that is not imported yet has the status **Waiting to import**. As a tile it is dimmed,
  and its tooltip says the same.
- **A large file,** of 16 MB or more, is named in the status bar just before its turn. The window does not answer while
  such a file is imported, so give it a moment.
- **A file that cannot be imported** counts as done, and the Console names it and says why. Play and the scene go on
  without it. An export stops if your game uses that file ([When an export fails](exporting.md#when-an-export-fails)).

You can edit your scene meanwhile. If you use a file that still waits, the editor imports it next, and you see or hear
it once it is ready. Some things need files first:

| What you do | What it waits for |
|---|---|
| **Play** | all files, because your scripts may load any of them |
| Open a scene | the files the scene uses |
| Place a prefab or a model | the files it uses |
| **Export** | all files; the Export panel counts them |

When only a few small files are missing, you notice nothing. Otherwise a dialog counts them, and what you asked for
follows. **Cancel** in it drops what you asked for, not the imports. An export stops with **Cancel** in the [Export
panel](exporting.md#exporting-your-game).

Sometimes things have changed by the time the files are ready, for example because an AI agent worked in the editor:

- **The open scene has new unsaved changes.** The editor asks you about them before it opens the other scene.
- **Another scene was opened, or Play began or ended.** Your prefab is not placed, and a message says so. Place it again
  if you want it in what is open now.
- **The scene cannot be opened.** A message says why.

An AI agent that is connected to the editor gets its answers when all files are imported. What it asked for before you
pressed **Play** is done first, so Play can take a little longer.

You can close the editor at any time. The next time you open the project, it imports what was left.

## The panels

Each panel's name is on its tab. Hover over a button to see its name and what it does. The pointer tells you what a
click will do:

- A **pointing hand** shows over anything you click like a button: buttons, toggles, checkboxes, pins, dropdowns
  that look like buttons, colour swatches, the bar of a colour gradient while a click there can add a stop, and the
  Scene view's axis balls.
- A **forbidden sign** shows over one of those that is disabled.
- **Left-right arrows** show over a number field, which you can drag to change, over a gradient's colour stop,
  which you drag along the bar, and over the line between two columns, which you drag to resize them. They stay
  while you drag.
- An **I-beam** shows over text you can type or select: a text field, the name in an asset slot, a number field
  while you type in it, and a read-only number field, whose value you can select and copy.

The ordinary arrow stays where a click selects, opens or points rather than acts: the picture in an asset slot,
dropdowns that look like fields, tabs, the header rows of sections and groups, the rows of lists, trees, tables and
menus, and the colour picker's square and strips, where you pick a colour by pointing. It also stays on a read-only
checkbox or swatch, on a pin that a wider pin already covers, and on a disabled field.

Several panels show their contents in columns: names beside values in the Inspector, Project Settings, the Profiler and
Themes, and the columns of the Assets and Persist tables, the Console and the AI session. A thin line runs down between
two columns wherever you can change their widths. Drag it to resize them, and double-click it to give a column its
starting width back. The line looks the same when you point at it or drag it: the left-right arrows of the pointer are
the only sign that it moves. The widths you drag are remembered for you: they are the same in every project, and they
are still there after you restart the editor.

### Hierarchy

<!-- screenshot: editor-tour/hierarchy: the Hierarchy panel alone, scene row expanded, the SphereGrid entity expanded to show its children and Helmet selected; feature_test sample project with scenes/feature_test.scene.json open, editing; Midnight theme, 100 % scale -->
![The Hierarchy panel, with SphereGrid expanded and Helmet selected](images/editor-tour/hierarchy.jxl)

The Hierarchy lists every entity in the scene as a tree. Its top row is the scene itself, by name. An entity with
children shows how many it has, and an arrow that expands or collapses it. A disabled entity is drawn dimmed. Small
icons mark cameras, entities with a script, groups and prefab instances. The footer counts the scene's entities and
how many are selected.

An entity a script creates is listed too, at the end of the root entities, once the script names it
(`Entity.Create("Bullet")`, or its `Name`), gives it a `Tag`, puts it on a `Layer` or switches it off
(`Enabled = false`): it then belongs to the scene like an entity you made in the editor. Scripts run while the game
plays, so it shows in the Hierarchy until you press Stop, which takes it away with the game's other changes
([What Play and Stop do to your scene](#what-play-and-stop-do-to-your-scene)). An unnamed entity that a script only
gives other components, such as a Transform or a sprite, stays out of the list.

What you can do here:

- **Select.** Click a row to select its entity. Ctrl+click adds a row to the selection or takes it out. Shift+click
  selects every row between the last one you clicked and this one. Clicking below the rows clears the selection.
- **Move with the keyboard.** The Up and Down arrows move the selection, and Shift with an arrow extends it. Right
  expands a row and Left collapses it.
- **Frame an entity.** Double-click a row, or press Enter, and the Scene view's camera frames that entity.
- **Rename.** Press F2, or choose **Rename** from the row's menu, and type the new name. Enter or a click elsewhere
  keeps it; Escape cancels.
- **Parent by dragging.** Drag a row onto another row to make it that entity's child. Drop it between two rows to
  place it there, among those rows' siblings. Drop it on the scene's row, or below the rows, to make it a root entity
  again. An entity cannot be dropped onto one of its own children.
- **Place a prefab or a model.** Drag it here from the Assets panel: onto an entity to make it a child, or onto the
  scene's row or below the rows ([Placing prefabs and models](#placing-prefabs-and-models)).
- **Filter.** Type in **Search entities** at the top. Only the entities whose names match, and the parents that lead
  to them, stay in the tree. Letter case does not matter.
- **Add an entity.** The **+** button in the panel's header (**Add an entity**) adds an entity named **Entity**. It
  goes under the selected entity, or at the root when nothing is selected.
- **Delete.** Press Del while the tree has the keyboard to delete the selection. In the Assets panel Del deletes the
  selected file instead; from anywhere else, use **Edit > Delete selection**.

Right-click a row for its menu:

| Item | What it does |
|---|---|
| **Create child** | adds a new entity under this one |
| **Duplicate** | copies this entity, with its children, next to it |
| **Rename** (F2) | renames it in place |
| **Disable** or **Enable** | switches the entity off or on |
| **Focus** | frames this entity in the Scene view |
| **Move to root** | takes it out of its parent (shown only for a child) |
| **Delete** (Del) | deletes every selected entity |

Right-clicking a row that is not selected selects it first, so the menu acts on that row. Right-clicking the scene's
own row offers **Create child**, which adds a new root entity.

<!-- screenshot: editor-tour/hierarchy-menu: the Hierarchy's row menu open over the Helmet row, pointer on Rename; feature_test sample project with scenes/feature_test.scene.json open, Helmet selected, editing; Midnight theme, 100 % scale -->
![The Hierarchy's row menu open over the Helmet row, with Rename highlighted](images/editor-tour/hierarchy-menu.jxl)

Selection is shared by the whole editor. An entity you click in the Scene view is selected in the Hierarchy too, which
expands its parents and scrolls to it.

### Inspector

<!-- screenshot: editor-tour/inspector: the Inspector showing the Helmet entity, every section expanded, Advanced off; feature_test sample project with scenes/feature_test.scene.json open, Helmet the only selected entity, editing; Midnight theme, 100 % scale -->
![The Inspector showing the Helmet entity's sections](images/editor-tour/inspector.jxl)

The Inspector shows the selected entity and lets you change it. With several entities selected, it shows the one you
selected last and says so at the top. It does not edit several entities at once.

To give long property names more room, drag the thin line between the names and their values. Each component has
its own line, from just below its header to the bottom of the component, and dragging it resizes that component's
rows alone: right widens the names, left the values. The width belongs to the component's type, so every entity's
Transform uses the width you gave Transform, and scripts of one class share one width. Double-click the line to give
that component its starting width back.

A name too long for its place ends in `…` after a whole word. Rest the pointer on it to read the whole name: it shows at
once, over the value, and goes when the pointer leaves the name. You can still click the field under it. Project
settings, Themes and the Profiler show long names the same way.

Rest the pointer on a property a little longer and a tooltip says what it does, with its unit and limits where they
matter. The fields of your own scripts have no such text. To copy a property's exact name, such as `position`,
right-click its row and choose **Copy field name**. An AI agent and the editor's commands use that name. A right
click on a colour opens the colour's own menu instead.

From the top:

1. **The entity block.** A checkbox that switches the entity on or off, and its name, which you can edit in place.
   Switching the entity off hides it and all its children in the game. Their scripts stop updating,
   their sounds fall silent, and they stop colliding.
   At the end of the row, the settings button (**Inspector settings**) opens a menu with one item, **Advanced**.
2. **The Entity section.** The entity's **Layer**, chosen by the layer names of your project. With **Advanced** on,
   it also shows the entity's **Guid** (its unique id) and, where the entity has them, its **Parent** link and its
   prefab links (**Prefab instance** and **Prefab link**). They are read only: the editor keeps them, and they change
   when you move the entity in the Hierarchy or work with its prefab. **Advanced** is off each time the editor
   starts.
3. **One section per component**, such as Transform, a mesh renderer, a camera or a light. Click a section's header to
   collapse or expand it.
4. **Add component**, at the bottom. It opens a list of every component the entity does not have yet, with a
   **Filter components** field that takes your typing at once. Click one to add it. The list never offers the guid,
   the parent link or the prefab links, which the editor sets itself.

Right-click a component's header for **Remove** (every component except Transform) and **Copy as JSON**, which copies
the component's values as text. A script's menu also has **Open script**, which opens its file in the program your system
uses for `.cs` files, and **Show in folder**. A double-click on the script's name opens the file too. A section titled
**Missing Script** has lost its script, and its two buttons help you get it back or take it off
([Missing Script](first-csharp-script.md#missing-script)).

<!-- screenshot: editor-tour/inspector-add-component: the Add component list open under its button, "light" typed in Filter components; feature_test sample project with scenes/feature_test.scene.json open, Helmet selected, editing; Midnight theme, 100 % scale -->
![The Add component list, filtered to light](images/editor-tour/inspector-add-component.jxl)

Each value has a field that suits it:

| Value | How you change it |
|---|---|
| a number | drag across the field to change it, or click it (without dragging), double-click it or press Enter on it to type a value; Escape cancels a drag |
| a position, scale or other vector | one number per axis, each tagged X, Y, Z (and W) |
| a rotation | three angles in degrees |
| a colour | a swatch; click it for a colour picker |
| on or off | a checkbox |
| a choice | a dropdown |
| text | a text field; Enter or clicking elsewhere keeps the edit |
| an asset, such as a material or a texture | a slot that shows the asset's icon and file name; drag the asset from the [Assets](#assets) panel onto it, or click it and paste the asset's UUID (**Copy UUID** in the Assets panel copies one) |
| another entity | a field that shows the entity's name; click it and paste that entity's guid (shown with **Advanced** on) |

While you drag an asset over a slot that takes it, the slot gets an outline. Over a slot that does not, no outline
shows, and the reason appears below the asset's name at the pointer, such as **Clip takes a sound file**. An empty slot
shows the icon of the kind of asset it takes, dimmed. When an asset's file is gone or was replaced, the slot shows a
problem icon and the name in the warning colour: choose the asset again. A model's meshes come with the model when you
drag it into the scene.

A number is kept within the limits its component allows. A whole drag of a field is one step to undo, and
so is each value you type or choose. An edit the entity cannot take changes nothing: the [Console](#console) says why,
and the field shows the value it had.

Two components follow rules worth knowing before you set them:

- **Sprite**: a sprite whose **Space** is Screen always draws in front of one whose space is World. Of two overlapping
  sprites in the same space, the one with the higher **Layer** draws in front, and within one layer the one with the
  higher **Order**. Sprites with the same layer and order stack the same way every time the game starts, whatever order
  their pictures load in. To choose which is in front, give them different orders.
- **Mesh renderer** has eight **Materials** slots. Changing a slot changes every surface that shares it.
  For an imported model, check the child entities for extra materials. If one mesh needs more than 32
  groups of slots, the Console names the mesh and the first material replaced by **Materials** [7].
  Split that mesh in your modelling tool and export the model again.

A prefab instance's root shows a **Prefab** banner with the prefab's path and, if the instance has overrides, how many.
**Revert** puts the instance back as its prefab has it, and **Apply** writes the instance's changes back into the
prefab. If your project uses a native code module, a change to it can leave a prefab without some of its values. The
banner then shows no count, and both buttons are greyed until the prefab has loaded again. That usually takes a moment.
If it does not happen, repair or rebuild the module, as the buttons' tooltip says. If **Redo** would apply such a
prefab, it changes nothing, and you can redo again once the prefab is whole. When it is still not whole at the second
try, Redo skips that step.

When **Apply** cannot write the prefab, the reason appears in the error colour below the two buttons, until you change
the scene, press **Apply** again or select something else. One reason is a prefab inside another prefab, such as a wheel
that came into the scene as part of a car. The wheel cannot be applied there. Apply the car instead, which keeps your
change in the car's prefab, or change a wheel that you placed in the scene on its own.

A prefab can't contain itself, directly or through another prefab. If you put a car, which has wheels in it, below a wheel
and press **Apply** on that wheel, nothing is written. The reason names both prefabs and the one to take out first.

The Inspector shows your scripts and their fields as well. [Your first C# script](first-csharp-script.md) covers
them.

### Scene

<!-- screenshot: editor-tour/scene-panel: the Scene panel alone showing the scene through the editor camera, the Helmet selected with the Move gizmo showing, Grid and Gizmos on, Info off; feature_test sample project with scenes/feature_test.scene.json open, editing; Midnight theme, 100 % scale -->
![The Scene panel, with the Helmet selected and the Move gizmo on it](images/editor-tour/scene-panel.jxl)

The **Scene** panel is the viewport: your scene seen through the editor's own camera, which the game never uses.
Here you look around, click entities or draw a box to select them, and move them with the gizmo. The strip across its
top sets how the view is drawn. [The Scene view](#the-scene-view) covers all of it.

### Game

<!-- screenshot: editor-tour/game-panel: the Game tab in front of the centre region showing the game camera's picture while playing (play outline visible); feature_test sample project with scenes/feature_test.scene.json open, play started with F5, Game tab clicked; Midnight theme, 100 % scale -->
![The Game panel showing the game camera's picture while playing](images/editor-tour/game-panel.jxl)

The **Game** panel shows what the player sees: the scene through the game's main camera, with that camera's own
post-processing. It shows no editor marks, no gizmo and no grid, and you cannot select anything in it. Where the game
draws nothing it shows black, as the finished game does. In the picture, the **FEATURE_TEST** label and the coloured
wire shapes are the sample game's own debug drawing, not editor marks.

The Game panel works while you edit too, so you can check the game camera's view without playing. When no enabled
entity has a camera component, it says **No camera shows the game: give an enabled entity a camera component**.
While the game plays or is paused, a scene with no camera still shows your game's UI, over black; the notice shows
only when nothing draws at all. [UI without a camera](ui-without-a-camera.md) explains it.

To check how your game looks at different sizes, drag an edge of the Game panel. The picture resizes as you
drag. While playing or paused, you can see how your game's UI fits before you release the mouse button. When your
project has an [aspect ratio](project-settings.md#aspect-ratio), the picture keeps that shape and black bars fill the
rest of the panel, as in the exported game's window. A click or a turn of the wheel over a bar does nothing in the
game, unless the game holds the pointer.

Play brings the **Game** tab forward while its **Show on Play** is ticked. Click inside it to give it the focus before
you use the keyboard. For ordinary mouse input, a click on the picture reaches the game. The bars beside the picture
pass movement and releases along, so you can finish a drag there. They ignore new presses and scrolling.

A game can hold the mouse for looking around. Press **Shift+F1** or choose **Play > Release Mouse** to use
the editor without stopping the game. Click inside the picture to return the mouse. That click goes only to the
editor. Pause also releases a held mouse. After Resume, click in the picture to give it back.

A game that only hides the pointer lets you move it into other panels. The pointer becomes visible on losing
focus or pausing. Game can hide it again on gaining focus or on a click. That click reaches the game. See
[Making Game Menus](game-menus.md#keep-menu-input-out-of-play) for handling the mouse in a script.

While you play, the Game panel's picture is your game's screen. `Screen.Width`, `Screen.Height` and
`Input.MousePosition` describe the picture, not the editor window, so a script that finds what is under the pointer
works as it does in the finished game. Resizing the Game panel is to your game what resizing the window is to the
finished one: the next frame has the new size, and a size a script read once and kept does not change. The Game tab
may be behind another tab: the screen then has the size the picture will show at. If the Game panel has stayed closed
since you started the editor, the screen is the whole editor window, so open the panel before you play.

> [!NOTE]
> This is a change. In earlier versions, `Screen` and `Input.MousePosition` described the whole editor window while
> you played. If a script of yours corrects for the Game panel's place in the window, remove that correction.

### Assets

<!-- screenshot: editor-tour/assets: the Assets panel with scenes/feature typed in Filter and the assets://scenes/feature_test.scene.json row selected; feature_test sample project open, editing; Midnight theme, 100 % scale -->
![The Assets panel filtered to scenes/feature, with the scene file's row selected](images/editor-tour/assets.jxl)

The **Assets** panel shows your project's `assets` folder. The tree on the left has all its folders. Beside it you see
what the open folder holds: its folders first, then its files. **List** shows them as a table, each file with its
**Type** and **Status**; **Tiles** shows each as a tile with a large icon, or with its picture for a texture
([Tiles](#tiles)). Hover over a file to see its whole path and its UUID. A path starts with `assets://`, which stands
for the `assets` folder: `assets://scenes/main.scene.json` is the file `assets/scenes/main.scene.json`. Conjure's own
content, such as the engine font, is not listed: you name it by its `engine://` path
([Fonts](fonts.md#the-engine-font)).

- Click a folder in the tree to open it, or double-click one beside the tree. A filled folder icon means that there is
  an asset in the folder or below it, an outlined one that there is none, or only ones whose files are missing.
- **Filter** searches the open folder and everything below it for what you type. Letter case does not matter, for
  accented letters too: `écran` finds `Écran.png`. The accent itself does: `ecran` does not find it.
- The wide field takes a file to import. Type its path, or press **...** at its end to choose the file in your
  system's file dialog. Choosing a file only fills the field: press **Import** to copy it into the open folder, or Enter
  while you are typing in the field.
- Double-click a file, or select it and press Enter, to open it. A scene opens in place of the current one, a prefab is
  added to the scene, and a script opens in the program your system uses for `.cs` files. Other files do not open.
- To give the tree more room, drag the line beside it; a double click on that line gives the tree its width back. To
  resize **Type** or **Status** in the list, drag the line just before its name. In a narrow panel the tree is hidden.

Right-click a file for its menu:

| Item | What it does |
|---|---|
| **Open script** | opens the script, as a double-click does (scripts only) |
| **Show in folder** | shows the script's file in your file manager (scripts only) |
| **Reimport** | imports the asset again from its source file. What uses it picks up the new version once that has loaded, and an asset that had failed to load is tried again; prefab copies already placed in a scene stay as they are (**Revert** on one rebuilds it from the prefab). For a model it also renews [its prefab](#models-and-their-prefabs) |
| **Change to music** or **Change to sound** | changes what an audio file is ([Music and sounds](#music-and-sounds)) |
| **Open scene** | opens it (scenes only) |
| **Create prefab** | makes a prefab from the model, beside it (models only; [Models and their prefabs](#models-and-their-prefabs)) |
| **Instantiate** | adds an instance of the prefab to the scene (prefabs only) |
| **Copy UUID** | copies the asset's UUID, to paste into an asset slot in the Inspector |
| **Delete** (Del) | deletes the asset's file; **Undo** brings it back, unless [another file has taken its place](#files-you-changed-outside-the-editor) or the file was [too large to undo](#changes-too-large-to-undo) |

Del does the same for the selected file while the list or the tiles have the keyboard, and leaves folders alone. A click
gives them the keyboard, and the arrow keys then move the selection. **Edit > Delete selection** always means the
entities selected in the scene.

Deleting the file of the scene you have open asks first, in a **Delete open scene** dialog: **Close and delete**
closes the scene and deletes its file. Undo restores the file but does not reopen the scene. You cannot delete the
open scene while the game plays.

If the open scene's file is gone already, the dialog is called **Remove open scene**. What you see in the editor is then
the only copy left. To keep it, press **Cancel** and save the scene: that writes the file again. **Remove** closes the
scene, and Undo cannot bring it back.

<!-- screenshot: editor-tour/assets-menu: the Assets panel's row menu open over a prefab row, pointer on Instantiate; feature_test sample project with scenes/feature_test.scene.json open, editing; Midnight theme, 100 % scale -->
![The Assets panel's row menu open over a prefab, with Instantiate highlighted](images/editor-tour/assets-menu.jxl)

To make folders, materials and scripts, use **Assets > Create** ([The menus](#the-menus)). New folders and materials
start in the open folder. A new script goes into `assets/scripts`, and you can move it to any other folder under
`assets`.

#### Placing prefabs and models

Drag a prefab or a model from the list or the tiles into your scene, and let go. The new entity is then selected.

- **Into the Scene view,** it lands where you drop it: on the surface under the pointer, or on the ground grid when
  there is none. Over empty sky it lands about as far away as the point the camera turns around. In 2D it keeps its own
  depth. An outline around the whole picture shows that the view takes it. While [snapping](#snapping) is on, it follows
  the Move tool's step, whichever tool you use: in 3D along the ground only, so the height stays.
- **Into the Hierarchy,** drop it on an entity to make it that entity's child, or on the scene's row or below the rows
  for a root entity. An outline or a line shows the place. It keeps the position saved in the prefab.

It is one step to undo. The Game panel takes no assets.

A texture can be placed like this too: it becomes a new entity with a **Sprite** ([Sprite Sheets And
Clips](sprite-sheets.md)). Other files, such as a sound, cannot. Nothing happens to your scene then, and the
Console says why. It also does when a file is missing or could not be imported, and when no scene is open.

While the game plays, you can place a prefab in the running game; Stop takes it away again. A model works too if it has
a prefab already, because the editor makes no new prefab during play.

#### Models and their prefabs

When you import a `.gltf` or `.glb` model, or drop one on the Assets panel, the editor puts a prefab beside it:
`tree.glb` comes with `tree.prefab.json`. The prefab holds the model's parts as entities, with their meshes, materials
and lights. Dragging the model into the scene places this prefab, also when you have changed it.

Each mesh can show eight materials on one entity. If a mesh needs more, look under that entity in the
Hierarchy. For example, a `Rig` with 20 different materials keeps the first eight on `Rig`, the next eight
on `Rig part 2`, and the last four on `Rig part 3`. Select the child to change its materials in the Inspector.
Copies already in your scenes keep their old appearance. To add the new children, right-click the model
in the Assets panel and choose **Reimport**. Once the editor updates the prefab, select the top object of each
copy and press **Revert** in the Inspector. This keeps the top object's name, position, rotation and scale
but discards other edits to that copy, including changes to its children.

- **A model without a prefab,** for example one you copied into the folder with your file manager, gets one when you
  drag it into the scene. Or right-click it and choose **Create prefab**. That item is greyed while the game plays, and
  for a model that has a problem. If the prefab is there already, nothing is made, and the Console says so.
- **When the model changes,** right-click it and choose **Reimport** to renew the prefab beside it. Then press
  **Revert** on the copies already in your scenes, which also drops the changes you made to them. If you only reshaped
  parts, the new shapes show by themselves. After you added or removed parts, always do both: until then a part can show
  the shape of another one.
- **When you have changed the prefab,** for example with **Apply**, Reimport leaves it as it is, and the Console says
  so. To try the new material layout while keeping those edits, import a copy of the model under another name
  and place its new prefab beside the old one.
- **When you rename parts of the model,** move them under another part or remove them, the editor no longer recognises
  them. Give parts next to each other different names. The editor can tell a child it created for extra materials
  from a part you named the same way. The Console counts the parts it could no longer match. Check the changes
  you made to those parts in your scenes. The model's top part may change its name.
- **When a model with one top part gets several,** or the other way round, Reimport leaves the prefab as it is, and the
  Console says so.
- **When another file has the prefab's name,** no prefab is made, and the Console says so. The model is imported all the
  same. You cannot drag it into the scene then, unless exactly one other prefab was made from it: that one is placed.
- **When you made several prefabs from one model** and none of them lies beside it under its name, drag the prefab you
  want instead of the model.

**Undo** takes back the import and its prefab together. If dragging a model made its prefab, Undo removes both the
entity and the prefab. When you have changed one of the two files outside the editor since, Undo keeps both, and the
Console says so.

#### Tiles

Press **Tiles** to see the open folder as tiles, and **List** to go back. The editor remembers your choice, for every
project. Filter, menu, double click and Enter work as in the list, and the arrow keys move from tile to tile.

Each kind of file has an icon and a band of colour along the bottom of its tile. A theme may make a colour a little
lighter so that it stands out, and a light theme of your own can make some much darker:

| Files | Band |
|---|---|
| scenes | red |
| prefabs | light blue |
| models and collision meshes | orange |
| textures, which show their picture | green |
| materials | magenta |
| environments | yellow |
| music and sounds, each with its own icon | purple |
| fonts | brown |
| UI documents and UI registries | pale pink |
| scripts | pale green |
| all other files | grey |

- **Folders** have no band. A filled folder has an asset in it or below it, an outlined one has none, or only ones whose
  files are missing.
- **Textures** show their own picture. Of a picture that is not square you see the middle. When the middle is empty, as
  in a strip of sprites that starts at the left, you see its beginning. The icon stands in until the picture is ready,
  and stays when there is nothing to see there or the file is missing. It also stays for a texture larger than 2048 x
  2048 that was imported without mipmaps.
- **Names** leave out the ending, because the tile says what the file is: `grass.png` is **grass**. Files with the grey
  band keep theirs, such as `notes.txt`. Hover over a tile to see its whole path.
- **A warning triangle** on a dimmed tile means that something is wrong with the file, for example that it is missing.
  Hover over the tile to read what.
- **While you filter,** a second line under the name says which folder below the open one the file is in. A long path
  loses its first folders.

#### Music and sounds

An audio file is either music or a sound. The **Type** column says which, and as a tile each has its own icon. The
difference is there for you, to find your way: it does not change how the file plays.

- **Until you choose,** a file longer than 10 seconds counts as music and a shorter one as a sound.
- **To choose as you import,** use **Assets > Create > Audio > Music...** or **Sound...**. Give the file, a `.wav`,
  `.ogg`, `.mp3` or `.flac`, and the folder for it, as in **Assets > Import...**. For a file that is in your project
  already, leave **Into** empty: this changes the choice.
- **To change it later,** right-click the file and choose **Change to music** or **Change to sound**. **Undo** takes the
  change back.

Your choice stays with the file when you import it again and when you restart the editor.

#### Dropping files into the project

Drag files or whole folders from your file manager onto the Assets panel to copy them into the open folder. A folder
brings its subfolders, the empty ones too.

- **Many files at once.** The editor asks first when you drop more than 200 files or 100 MiB. While it copies and
  imports them, a dialog counts them, and **Cancel** takes everything back.
- **One undo.** **Undo** takes back the whole drop. A file you have edited or moved outside the editor since then stays,
  and the Console names it. So does a file that another program holds, but then there is no **Redo**. A drop of any size
  can be undone. Redo needs the files to fit into the [undo history](#changes-too-large-to-undo); when they do not, the
  Console says so, and you drop them again.
- **What stays behind.** A file whose name is taken is left out; nothing is ever overwritten. Links to folders and names
  with a `#` are left out too. The Console says so; of several taken names it gives the first and how many there were.
  In a folder you drop, everything whose name starts with a dot, `Thumbs.db`, `desktop.ini` and `.meta` files are
  skipped without a word.
- **Files Conjure cannot import** come along in a folder or among several files, because a model may need them. A single
  one is refused.

#### Moving files outside the editor

Beside every asset lies a file with the same name and `.meta` at the end. It holds the asset's UUID, by which your
scenes find it. When you move or rename an asset in your file manager, or with a tool such as git, take its `.meta`
along. The editor follows within a moment, or at its next start, and your scenes keep the asset.

- **A copy made with its `.meta`** is not a second asset. Conjure leaves it out, and the Console says which file it
  uses. To make the copy an asset of its own, delete the copy's `.meta`.
- **When the original goes,** its copy becomes the asset. So copying first and deleting later is a move as well.
- **Some of this waits for the next start.** If the copy was already there when you started the editor, or if you delete
  the original in the editor, start the editor again to make the copy the asset.
- **Switching to another git branch and back** keeps your scenes on the right files. An asset that returns to its old
  place takes over again from a copy that stood in for it, and a warning names both files.
- **A file you delete outside the editor** stays in the list with the status **Missing source**, also after a restart.
  If the file comes back, so does the asset. Until then its folder stays in the list too, with an outlined icon when it
  holds nothing else. Once a new file has the same name and folder, only the new one is listed.
- **To take a missing file off the list**, right-click it and choose **Delete**. Check what uses it before
  removing the record. Keeping the record lets the editor recognise the file if it comes back. Undo can bring
  back a record, but cannot restore the missing file.

A UI document can require a widget path, for example for a repeat template. You cannot clear a required path with
**None (Clear References)** or, for a missing widget, with **Remove References**. Keep the asset or replace it with a
suitable one. A document that other documents extend must stay available. To relocate it, move it with its references.
An inherited picture or font changes in its base document. If that file is read-only, the editor cannot clear or
replace that reference.

In four cases Conjure cannot tell the original from a copy, and may use the wrong one:

- The asset comes back to another folder than the one it left.
- The asset was already gone when you started the editor, and the copy was new then. That looks just like a move.
- You put an old version of an asset back at its old place while a copy is in use. The old version becomes the asset
  again. Only a copy that you went on changing after a later start of the editor keeps its place, from the start after
  that.
- You renamed the folder above both while the editor was closed. The file with the shorter path becomes the asset.

Look in the Console: it names the file that was left out and the one your project uses. To keep the other one, close the
editor, move the file you don't want out of the project together with its `.meta`, and start the editor again.

### Console

<!-- screenshot: editor-tour/console: the Console panel showing a mix of Info and Warning lines, level Info, no category filter, Auto-scroll on; feature_test sample project with scenes/feature_test.scene.json open, the Console cleared, then one play and stop; Midnight theme, 100 % scale -->
![The Console with Info and Warning lines](images/editor-tour/console.jxl)

The **Console** lists the editor's and the game's log lines, newest at the bottom, each with its time, level and
category. Messages your scripts log appear here under the category `scripting`. Drag the line after the time, the
level or the category to resize that column; the message takes the rest.

- The level dropdown on the left lists the lines at that level and above: **All levels**, **Debug**, **Info** (the
  starting choice), **Warning**, **Error** or **Fatal**.
- **Filter by category** shows only the lines whose category contains what you type, in any letter case: `script` finds
  `scripting`.
- **Auto-scroll** keeps the list at its newest line while you are at the bottom.
- **Clear** empties the console. The count at the right says how many entries it holds.

The Console's tab shows a badge with the number of warnings and errors since the last **Clear**.

### Persist

<!-- screenshot: editor-tour/persist: the Persist panel while paused, listing two pins (Helmet > Transform > Position and the Sun's light colour) with their before and now values; feature_test sample project with scenes/feature_test.scene.json open, play started and paused, then the Helmet's position and the Sun's light colour changed and pinned by an AI agent; Midnight theme, 100 % scale -->
![The Persist panel listing two pinned values with their before and now values](images/editor-tour/persist.jxl)

The **Persist** panel lists the values you have chosen to keep when play stops. While you edit, it explains how pins
work and shows what the last Stop kept. [Keeping values with Persist](#keeping-values-with-persist) explains how to
use it. **Changed by** says how each value changed, such as **gizmo drag**, **inspector** or **game**; **AI client**
means an AI agent changed it, as in the picture. To resize a column, drag the line after **Entity** or **Value**, or
the line just before **Changed by**.

### Project Settings

<!-- screenshot: editor-tour/project-settings: the Project Settings window on its Project page; feature_test sample project open, editing; Midnight theme, 100 % scale -->
![The settings of a project, with the Project and Window sections open](images/editor-tour/project-settings.jxl)

**Project Settings** (closed at first: **Window > Project Settings**) is a window of its own, not a tab. It shows your
project's settings, which live in its project file, on pages that you choose in the list at the left. **Project** holds
the project itself: its name, version, **Startup scene**, and icon, among others. **Window**, **Time**, **Layers**, and
**Extensions** follow, and then a page for each module, such as **Audio** and **Physics**. The search above the list
finds a setting by its name or by what it does. Escape closes the window. A name that ends in `…` shows whole while the
pointer rests on it.

**Startup scene** takes the path of a scene you have not made yet, so you can name it first: the Console shows a
warning, and until the scene is there the game does not start and the editor opens with an empty scene. A prefab
or another asset that is not a scene is kept with the same warning, and the game does not start with it.

Change a value and it is saved to the project file at once. Most settings take effect in the editor the next time the
project opens. [Exporting](exporting.md#exporting-your-game) uses your current settings. **Undo** takes a change back.
Hover over a row to read what the setting does, or right-click it to copy its name in the project file. A value the
project cannot use keeps the old value and shows why under its row. [Project Settings](project-settings.md) lists every
page and row.

### History

<!-- screenshot: editor-tour/history: the History panel listing Start and five entries, the third one current so two are greyed as undone; feature_test sample project with scenes/feature_test.scene.json open, the Helmet moved five times with the Move gizmo, then Edit > Undo chosen twice, editing; Midnight theme, 100 % scale -->
![The History panel with five entries, the last two greyed as undone](images/editor-tour/history.jxl)

**History** (closed at first: **Window > History**) lists everything you can undo, oldest first, under a **Start**
row. Each entry names the change and who made it: **Editor** for you, or an AI agent or another client. Entries you
have undone are shown as undone until you make a new change. Hover over an entry to see how much space it takes; the
number at the bottom of the panel is the whole history. How much it may hold is [yours to
set](make-it-yours.md#the-undo-history).

Click an entry to undo or redo up to it, or click **Start** to undo everything. **Clear** forgets every entry, so
nothing can be undone or redone after it. While the game plays, the list says **Frozen while playing** and clicks do
nothing.

### Profiler

<!-- screenshot: editor-tour/profiler: the Profiler panel with Pause and its Frame section: the frame-time plot, Time and Average (Phases, World and Scripts are below it, out of view); feature_test sample project with scenes/feature_test.scene.json open, playing; Midnight theme, 100 % scale -->
![The Profiler's Frame section: the frame-time plot, Time and Average](images/editor-tour/profiler.jxl)

The **Profiler** (closed at first: **Window > Profiler**) plots how long each frame takes. Its sections show the latest
frame (**Frame**), the time each stage of the frame took (**Phases**), the number of entities and the frame's
temporary memory (**World**), and, when scripts run, the memory your scripts allocate and how often it is collected
(**Scripts**). Tick **Pause** to hold the plot still; the numbers stay live. Each section has its own line between
the names and the numbers, which you drag as in the Inspector.

The Scene panel keeps drawing behind the Game tab, so close the Scene panel when you measure your game's frame time.

### AI session

<!-- screenshot: editor-tour/ai-session: the AI session panel after sending "editor.state", showing the sent line and the response in the transcript; feature_test sample project with scenes/feature_test.scene.json open, editing; Midnight theme, 100 % scale -->
![The AI session panel after sending editor.state](images/editor-tour/ai-session.jxl)

The editor can be driven by AI agents and other tools, which send it commands. The **AI session** panel (closed at
first: **Window > AI session**) lets you send those commands yourself, and see the answers.

Type a command in the field at the top and press Enter or **Send**. A command name alone works, such as
`editor.state`, and so does a name followed by its arguments as JSON, such as `entity.create {"name":"Player"}`.
The transcript below shows what was sent and what came back, and its columns resize as the Console's do.
Right-click a line and choose **Copy line** to copy it.
The footer shows whether the editor is listening, on which port, and how many agents are connected.

Every command an agent can send is listed in Learn the Source:
[The AI control protocol](../handbook/editor/editor/guides/ai-protocol.md).

### Export, Themes and Widget gallery

- **Export** opens from **File > Export...**. Give it an **Output directory** (a relative one is inside the project
  folder) and press **Export** to build a version of your game that runs without the editor. It asks before it replaces
  an exported game. A progress bar and a status line follow the export. The exported game leaves out its scripts' debug
  symbols (the `.pdb` files) unless the `scripting` section of `project.json` sets `"debug_symbols": true`. Kept symbols
  hold no address of your project's repository, and their source paths read `/_/...` in place of your project's folders.
  [Exporting](exporting.md) explains what the export packs and ships, and its messages.
- **Themes** opens from **Edit > Preferences > Themes...** and changes how the editor looks. Each of its sections
  has its own line between the names and the values, which you drag as in the Inspector. See
  [Make it yours](make-it-yours.md).
- **Widget gallery** (**Window > Widget gallery**) shows every control the editor draws, in every state, in the
  current theme. It is useful when you make or check a theme.

## The Scene view

### Moving the camera

<!-- screenshot: editor-tour/view-axes: close-up of the top-right corner of the Scene view showing the view-axes disc with its X, Y and Z balls; feature_test sample project with scenes/feature_test.scene.json open, 3D view, editing; Midnight theme, 100 % scale -->
![The view-axes disc with its X, Y and Z balls](images/editor-tour/view-axes.jxl)

The editor camera turns around a point in front of it. Use the mouse over the Scene view:

| To | Do this |
|---|---|
| orbit around the point | drag with the right button (in 2D this pans instead) |
| pan | drag with the middle button |
| zoom in and out | turn the mouse wheel |
| frame the selection | press F, or click **Focus (F)** at the right end of the view's strip |
| look along an axis | click a ball of the axis disc in the top-right corner |

A camera drag that starts over the picture keeps going until you let go of the button, wherever the pointer goes.
F frames the selection, or the whole scene when nothing is selected; it works while the pointer is over the Scene
view and you are not typing in a field. **Entity > Focus** does the same from the menu.

The axis disc shows which way the world's X, Y and Z axes point. Clicking a ball turns the camera to look along that
axis, keeping the same point in view. The disc works in the 3D view only.

The camera has no keyboard movement: there is no flying with W, A, S and D.

### Selecting

Click an entity in the Scene view to select it. Hold Ctrl or Shift while you click to add an entity to the selection,
or take it out. Click empty space to clear the selection. Each selected entity gets an outline in the accent colour.
With the **Select** tool, a click selects when you let go of the button, since holding it and moving draws a box.

You can click anything that draws something (a mesh or a sprite), and cameras and lights by a small box around them.
To select an entity that draws nothing, use the Hierarchy.

### Selecting With a Box

To select several entities at once, choose the **Select** tool (Q), then press the left button in the Scene view and
drag. A box follows the pointer, and the entities it would select get their outline at once. Let go to select them. You
can begin on top of an entity: the box does not move it. The box stops at the edge of the view, even when the pointer
goes further.

| While you draw the box | What happens |
|---|---|
| let go with no key held | the box's entities become the selection; a box around nothing clears it |
| let go with Shift held | the box's entities are added to the selection |
| let go with Ctrl held | each entity in the box is switched: added if it was not selected, taken out if it was |
| press Escape | the box goes away and the selection stays as it was |

Choose **Edit > Preferences > Box selection** to change what the box takes in both 2D and 3D.
Imagine a box around each entity that turns with it. Its edges mark the entity's **bounds**.

| Choice | What the Box Selects |
|---|---|
| **Intersect** | Objects whose bounds the box touches or encloses. A backdrop surrounding the box stays out. |
| **Origin** | Objects whose origin, the point given by their position, lies inside the box. |
| **Encompass** (default) | Only objects whose bounds fit entirely inside the box. |

While **Icons** is on in the strip across the top of the Scene view, as it is at the start, all three choices also
take a camera, light, or sound source if the centre of its icon is in the box. In 2D these icons count at any depth.
An object behind another can still count. A camera or light that draws nothing else also has a fixed
box, even with **Icons** off. A sound source on its own needs its icon.

The Inspector keeps showing the same entity if that one stays selected. For a fresh selection, start the box near
the origin of the entity you want to inspect.

#### Precise Intersect

If dragging past a tree selects it when the box only touches a clear corner of the sprite, turn on
[Precise Intersect](make-it-yours.md#the-settings-file). It is off by default and only affects **Intersect**.
The editor remembers it when you switch to **Origin** or **Encompass**.

In 2D and 3D, the box now checks for visible sprite pixels or mesh triangles where it cuts through the bounds.
That lets you drag across a clear margin or through the gap between a chair's legs. Cutout and translucent
materials count where they show. The selection can differ slightly at fine edges. If you enclose the entire bounds,
the box still takes the object without checking for gaps. Cameras and lights keep the same fixed boxes
as in ordinary **Intersect**.

To leave a backdrop out, draw inside it. For a sprite, the editor ignores clear margins before deciding
whether its rectangle surrounds your box. For a mesh whose bounds surround the box, it leaves the mesh out
if its triangles cover all four corners of the box, even if the material has holes.

If the editor has no triangle data for a loaded mesh, it uses its bounds. If it cannot read the texture,
it treats the texture as opaque. After a texture reloads, move the pointer to refresh a still preview.
Letting go checks again and sets the selection in that frame. A complex scene can make that frame take longer.

### Move, rotate and scale

<!-- screenshot: editor-tour/gizmo-move: close-up of the Scene view with the Helmet selected and the Move gizmo showing its three arrows and planes, pointer over the Y arrow; feature_test sample project with scenes/feature_test.scene.json open, Move tool, Global space, Snap off, editing; Midnight theme, 100 % scale -->
![The Move gizmo's arrows and planes on the Helmet](images/editor-tour/gizmo-move.jxl)
<!-- screenshot: editor-tour/gizmo-rotate: the same close-up with the Rotate gizmo showing its rings; Rotate tool, Global space; otherwise as editor-tour/gizmo-move -->
![The Rotate gizmo's rings on the Helmet](images/editor-tour/gizmo-rotate.jxl)
<!-- screenshot: editor-tour/gizmo-scale: the same close-up with the Scale gizmo showing its handles; Scale tool, Local space; otherwise as editor-tour/gizmo-move -->
![The Scale gizmo's handles on the Helmet](images/editor-tour/gizmo-scale.jxl)

The gizmo is the set of handles drawn on the selection. Drag a handle to change the selected entities. Pick the tool
on the toolbar, or with a key while the pointer is over the Scene panel or it has the focus:

| Tool | Key | What it does |
|---|---|---|
| **Select** | Q | no handles: a click selects, and a drag [draws a box](#selecting-with-a-box) that selects several |
| **Move** | W | arrows and planes that move the selection (the tool at start) |
| **Rotate** | E | rings that turn the selection |
| **Scale** | R | handles that resize the selection |

A click selects with every tool, Select included. A drag keeps its tool until you let go, even if you press another
key meanwhile. Each drag is one step to undo.

The **space** button beside the tools switches the gizmo between the world's axes (a globe, **Global space**) and the
entity's own axes (a cube, **Local space**). With several entities selected, the gizmo sits at their centre and
follows the world's axes. A selected entity whose parent is also selected moves with its parent. Moving changes only
the position, in either space: the rotation and the scale stay exactly as they were.

The **Gizmos** toggle in the view's strip hides the gizmo, along with the game camera's frame.

### Snapping

The magnet button on the toolbar turns snapping on and off; it is lit while it is on. The number joined to it is the
step of the current tool: drag it or click it to type. Each tool keeps its own step:

| Tool | Step at start | Range |
|---|---|---|
| Move (and Select) | 0.5 units | 0.01 to 100 |
| Rotate | 15 degrees | 1 to 180 |
| Scale | 0.1 | 0.01 to 10 |

The step field is greyed while snapping is off. Snapping is off each time the editor starts.

### The view options strip

<!-- screenshot: editor-tour/view-options-left: close-up of the left end of the Scene panel's strip: the view button saying 3D, Orthographic off, the Shading button showing Lit; feature_test sample project with scenes/feature_test.scene.json open, 3D view, editing; Midnight theme, 100 % scale -->
![The left end of the Scene panel's strip: the 3D button, Orthographic and Shading](images/editor-tour/view-options-left.jxl)

<!-- screenshot: editor-tour/view-options-right: close-up of the right end of the Scene panel's strip, from Grid to Focus, Grid and Gizmos lit, the others off, pointer over Bounds with its tooltip; feature_test sample project with scenes/feature_test.scene.json open, 3D view, editing; Midnight theme, 100 % scale -->
![The right end of the strip, from Grid to Focus, with the Bounds tooltip showing](images/editor-tour/view-options-right.jxl)

The strip across the top of the Scene panel holds one button with text, which says **3D** or **2D**, and icons. Hover
over an icon to see its name.

| Control | What it does | At start |
|---|---|---|
| **3D** or **2D** | says which view you are in; press it to switch. 2D is a flat view that looks down the Z axis, where a right drag pans; the button is lit in 2D | 3D |
| **Orthographic** | draws the 3D view without perspective; always on in 2D | off |
| **Shading** | a menu: **Lit** draws the scene as the game lights it, **Ambient occlusion** draws only the soft shadowing in corners, in grey, to help you tune it | Lit |
| **Grid** | the ground grid, under the scene | on |
| **Bounds** | a box around each entity | off |
| **Physics** | the shapes of the colliders | off |
| **Gizmos** | the move, rotate and scale handles, and the game camera's frame with its name | on |
| **Info** | a card of numbers in the top-left corner (frame, time, CPU and GPU time, draw calls, sprites and entities) and the point under the pointer in the bottom-left corner, with the zoom in 2D | off |
| **Focus (F)** | frames the selection, or the whole scene | |

The **Shading** icon takes the accent colour while it shows Ambient occlusion, so you can tell the view is not lit
normally.

The Scene view takes its brightness from the project's **Post process** settings, or from a **Render settings** component
in the scene. It never uses a camera's own **Post process** component, so it can look darker or brighter than the Game
view.

<!-- screenshot: editor-tour/shading-menu: the Shading menu open under its icon, Lit checked; feature_test sample project with scenes/feature_test.scene.json open, 3D view, editing; Midnight theme, 100 % scale -->
![The Shading menu, with Lit checked](images/editor-tour/shading-menu.jxl)

The same Helmet close up, drawn **Lit** and with **Ambient occlusion**:

<!-- screenshot: editor-tour/shading-lit: close-up of the Helmet in the Scene view with Shading on Lit, nothing selected; feature_test sample project with scenes/feature_test.scene.json open, 3D view, the camera moved close to the Helmet, editing; Midnight theme, 100 % scale -->
![The Helmet close up in the Scene view, lit](images/editor-tour/shading-lit.jxl)

<!-- screenshot: editor-tour/shading-occlusion: the same close-up with Shading on Ambient occlusion, nearly white, grey only in the Helmet's creases; feature_test sample project with scenes/feature_test.scene.json open, 3D view, the camera moved close to the Helmet, editing; Midnight theme, 100 % scale -->
![The same close-up with Ambient occlusion: nearly white, with grey only where the Helmet shades itself](images/editor-tour/shading-occlusion.jxl)

These marks belong to the editor. The Game panel, screenshots of the game and your exported game never show them.

## The toolbar and the menus

### The toolbar

The toolbar has three groups. At its left end:

<!-- screenshot: editor-tour/toolbar-tools: close-up of the toolbar's left end while editing: Select, Move, Rotate and Scale with Move chosen, the space button on Global, Snap off and its step greyed; feature_test sample project with scenes/feature_test.scene.json open; Midnight theme, 100 % scale -->
![The toolbar's left end: the gizmo's tools, the space button and Snap](images/editor-tour/toolbar-tools.jxl)

- **Select**, **Move**, **Rotate** and **Scale**: the gizmo's tools ([Move, rotate and scale](#move-rotate-and-scale)).
- The space button: global or local axes.
- Snap and its step ([Snapping](#snapping)).

In the middle, **Play**, **Stop** and **Step** ([Play, Pause and Step](#play-pause-and-step)):

<!-- screenshot: editor-tour/toolbar-play: close-up of the play controls in the middle of the toolbar while editing: Play in the play colour, Stop and Step greyed; feature_test sample project with scenes/feature_test.scene.json open; Midnight theme, 100 % scale -->
![The play controls while editing: Play in the play colour, Stop and Step greyed](images/editor-tour/toolbar-play.jxl)

At the right end, **Layout** opens a menu with **Reset layout**, which puts every panel back where it started:

<!-- screenshot: editor-tour/toolbar-layout: close-up of the toolbar's right end: the Layout button, its menu closed; feature_test sample project with scenes/feature_test.scene.json open, default layout, editing; Midnight theme, 100 % scale -->
![The Layout button at the toolbar's right end](images/editor-tour/toolbar-layout.jxl)

Undo and Redo are not on the toolbar: they are in the **Edit** menu and on Ctrl+Z and Ctrl+Y.

### Play, Pause and Step

The play controls show what the game is doing, so no text beside them repeats it.

| Control | While editing | While playing | While paused |
|---|---|---|---|
| **Play** / **Pause** (one button) | **Play (F5)**: starts the scene, in the play colour | **Pause**: pauses the game | lit; resumes the game (F5) |
| **Stop** (Shift+F5) | greyed | ends play and returns to your edited scene | the same |
| **Step** | greyed | pauses the game, then runs one fixed update | runs one fixed update |

The same commands are in the **Play** menu. Play is greyed while no scene is open. Just after you open a project, Play
may have to wait [until your files are imported](#while-your-files-are-imported).

While the game plays or is paused, the Scene view and the Game panel are framed in the play colour.

Your game's sound follows these controls:

- **While you edit,** the scene makes no sound. An audio source with **Play on start** starts when you press Play.
- **Pause** fades the sound out and holds it. When you resume, it goes on from the same place.
- **Step** lets the sound go on for that one step.
- **Stop** ends every sound.

<!-- screenshot: editor-tour/playing: the whole editor window while paused, the Scene tab in front with its play outline, Pause lit on the toolbar; feature_test sample project with scenes/feature_test.scene.json open, F5 pressed then Pause clicked; Midnight theme, 100 % scale, window 1920x1080 -->
![The whole editor window while paused, with the play outline around the Scene view](images/editor-tour/playing.jxl)

### What Play and Stop do to your scene

Play keeps a copy of your scene as it is, then runs it: your scripts start and the game's time moves. If a script
changed since it was last compiled, Play compiles your scripts first, and it does not start while one has an error
([Your first C# script](first-csharp-script.md#press-play)).

While the game plays, you can still select entities, move them with the gizmo and change values in the Inspector.
Those changes go into the running game only:

- The undo history is frozen. Ctrl+Z and Ctrl+Y do nothing, and the History panel says **Frozen while playing**.
- **Save scene** and **Save scene as...** are greyed, and so are **New scene** and **Open scene...**.

Stop puts the copy back. Every entity, value and change made while playing, by you or by the game, returns to how it
was when you pressed Play. Your selection and the scene's unsaved state come back as they were too, and so do volumes
that your scripts changed with `Audio.MasterGain` or `Audio.SetGroupGain`. Two kinds of change survive Stop:

- **Changes to your project's files**, such as an imported asset or a new script. They stay on disk and become one
  undo step named **File changes during play**.
- **Values you pinned** with Persist. Stop applies them to the restored scene as one undo step named
  **Persist from play** with the number of values kept.

### Keeping values with Persist

<!-- screenshot: editor-tour/inspector-pins: the Inspector's Transform section while paused showing the Helmet's, with the pin on its header, a filled pin on the Position row, a change dot on the Rotation row and Scale unchanged; feature_test sample project with scenes/feature_test.scene.json open, play started, Helmet moved and rotated with the gizmo, Position pinned, then paused, the pointer away from the Inspector; Midnight theme, 100 % scale -->
![The Transform section while paused: a filled pin on Position, a change dot on Rotation and Scale unchanged](images/editor-tour/inspector-pins.jxl)

Tuning a value while the game runs is often easiest. Persist lets you keep the values you choose when play stops:
you pin them. Pins exist only while the game plays or is paused.

While playing, the Inspector shows:

- **A pin beside the entity's name.** Click it to keep the whole entity. Right-click it for **Pin with children**,
  **Unpin entity** and **Unpin everything on it**.
- **A pin on each component's header.** Click it to keep that whole component.
- **A pin on each value's row**, at its left, while the pointer is on the row. Click it to keep that value. A pinned
  row shows its pin all the time; click it again to unpin the value.
- **A change dot** on each row that the game or you changed since Play (the row's pin shows in its place). A
  section's header shows one while the section is collapsed, or when the change is to a value none of its rows shows.
  Its tooltip says that Stop puts back the value of before play, and that a pin keeps it.

You can also hold Alt and click anywhere on a row to pin or unpin its value, or right-click the row and choose **Pin
value** or **Unpin value**. Alt+click on one number of a vector, such as the Y of a position, pins that number alone.
Of a script, only its fields can be pinned. On an entity created during play, any pin keeps the whole entity, and on a
component added during play, any pin keeps the whole component; the menu there says **Pin component**.

The Hierarchy shows two marks at the right edge of each row while playing. The pin means something on the entity is
pinned, and the dot means it has a change you made that no pin keeps. Hover over them for what they mean.

The **Persist** panel lists every pin, and its tab shows how many there are. A new pin brings the panel forward. Each
row shows the entity, the value kept, its value when play started and now, and who changed it last. Click a row to
select the entity and jump to the pinned value in the Inspector, which lights up for a moment. **Unpin** on a row, or
**Unpin all**, takes pins away.

After Stop, the Persist panel says how many pinned values it applied, and lists any it had to skip with the reason.
For example, a pin on an entity destroyed during play is skipped. Pins are cleared each time you press Play.

### The menus

<!-- screenshot: editor-tour/menu-file: the File menu open, pointer on Save scene; feature_test sample project with scenes/feature_test.scene.json open with unsaved changes, editing; Midnight theme, 100 % scale -->
![The File menu](images/editor-tour/menu-file.jxl)
<!-- screenshot: editor-tour/menu-edit: the Edit menu open with its Preferences submenu showing; otherwise as editor-tour/menu-file -->
![The Edit menu with its Preferences submenu open](images/editor-tour/menu-edit.jxl)
<!-- screenshot: editor-tour/menu-assets: the Assets menu open with its Create submenu showing; otherwise as editor-tour/menu-file -->
![The Assets menu](images/editor-tour/menu-assets.jxl)
<!-- screenshot: editor-tour/menu-entity: the Entity menu open with Helmet selected; otherwise as editor-tour/menu-file -->
![The Entity menu](images/editor-tour/menu-entity.jxl)
<!-- screenshot: editor-tour/menu-play: the Play menu open while paused (Play and Resume enabled, Pause greyed); feature_test sample project with scenes/feature_test.scene.json open, F5 pressed then Pause clicked; Midnight theme, 100 % scale -->
![The Play menu while paused](images/editor-tour/menu-play.jxl)
<!-- screenshot: editor-tour/menu-window: the Window menu open, check marks beside the open panels; otherwise as editor-tour/menu-file -->
![The Window menu, with ticks beside the open panels](images/editor-tour/menu-window.jxl)
<!-- screenshot: editor-tour/menu-help: the Help menu open showing About Conjure... and the AI protocol line; otherwise as editor-tour/menu-file -->
![The Help menu](images/editor-tour/menu-help.jxl)

An item that cannot be used right now is greyed. A menu whose items are all greyed has a greyed title. Items whose
names end in "..." open a dialog first. The dialogs from these menus that need a file or folder check the path before
anything happens.

**File > Open project...** opens your system's file window, as **Open Project...** on the start screen does. Choose the
project's `.cnjr` file there and it opens, after the editor asked about unsaved changes. When it cannot be opened, a
message says why.

Some path fields have a **...** button at their end: the folder field of a new project, the file field of **Assets >
Import...** and of **Music...** and **Sound...** under **Assets > Create > Audio** (where the dialog offers audio files
first), the import field of the [Assets](#assets) panel, the Export dialog's **Output directory**, and the **Import**
and **Export** rows of the **Themes** panel. It opens your system's file or folder dialog, and the path you choose fills
the field. Nothing else happens until you press the button that goes with the field. Enter does the same while you are
typing in the field, except in the Export dialog and the Themes panel. You can still type the path instead.

> [!NOTE]
> While the system's dialog is open, the editor stands still until you close it: a game in Play mode does not move, and
> the requests of an AI tool wait. The editor does not count that wait against their time limits. On Linux the dialog
> comes from zenity or kdialog: with neither installed, **...** is greyed and its tooltip says to type the path or
> install one. On macOS there is no dialog yet, so **...** is always greyed. Without a dialog, **File > Open
> project...** asks you to type the path of the project. On Wayland your desktop decides where the dialog opens, and it
> can open behind a full-screen editor.

| Menu | Items |
|---|---|
| **File** | **New project...**, **Open project...**, **Recent projects**; **New scene**, **Open scene...**, **Save scene** (Ctrl+S), **Save scene as...**, **Save project** (writes `project.json`); **Export...**; **Quit** |
| **Edit** | **Undo** (Ctrl+Z), **Redo** (Ctrl+Y); **Create entity**, **Delete selection** (Del); **Preferences** with **Themes...**, **Code ligatures**, **Box selection**, **Undo history...** and **Warn before changes that can't be undone** (see [Make it yours](make-it-yours.md)) |
| **Assets** | **Create** with **Folder...**, **Material...**, **Script...** (see [Your first C# script](first-csharp-script.md)) and **Audio** with **Music...** and **Sound...** ([Music and sounds](#music-and-sounds)); **Import...** (a file and the folder to copy it into; with **Into** empty, the folder open in the Assets panel); **Compile scripts** |
| **Entity** | **Create empty** (a root entity), **Create child** (under the selected entity), **Duplicate**, **Delete** (Del); **Attach script...** and **Create prefab...** for the selected entity; **Focus** |
| **Play** | **Play** (F5), **Pause** (F5), **Resume**, **Step**, **Stop** (Shift+F5), and **Release Mouse** (Shift+F1) |
| **Window** | every panel, with a check mark beside the open ones: click one to open or close it; then **Reset layout** |
| **Help** | **About Conjure...** (the version, build, GPU and AI port), then a line that names the port AI agents use, or says the AI protocol is off |

**Create prefab...** saves the selected entity and its children as a prefab under `assets://`, suggesting `prefabs/`
and the entity's name, and makes the entity the prefab's first instance. It works only while editing. **Duplicate**,
**Create child**, **Attach script...** and **Create prefab...** act on the entity you selected last.

## Undo, saving and unsaved changes

### Undo and redo

Ctrl+Z undoes your last change and Ctrl+Y redoes it, as **Edit > Undo** and **Edit > Redo** do. They work whichever
panel has the focus, but not while a dialog is open and not while the game plays. A drag, in the Scene view or in an
Inspector field, is one step. Selecting and moving the camera are not changes, so they are not undone.

The [History](#history) panel shows every step and lets you jump to any of them. Opening, creating or closing a scene
clears the history.

The history keeps your last 1024 steps, and at most 4 GiB with the files they need. When it is full, each new change
drops the oldest step. You can [change both limits](make-it-yours.md#the-undo-history).

#### Changes too large to undo

Large files that you delete or replace wait in the project's `.conjure/undo` folder as long as the editor runs, so Undo
can bring them back. A change that would need more room than the whole history has cannot be undone. The editor does
nothing yet and asks **Continue without undo?** The dialog names the change and says why it is too large.

- **Cancel** leaves everything as it was. If a larger limit would help, the dialog says which **Size** to set under
  **Edit > Preferences > Undo history...**. Make the change again after that, and you can undo it.
- **Continue without undo** makes the change. It cannot be undone, and neither can anything you did before it, because
  the history starts again from empty.
- Tick **Don't show this again** to make such changes without the question from then on. Deleting something this large
  still asks. To get the question back, choose **Edit > Preferences > Warn before changes that can't be undone**.

Importing new files never asks and can always be undone, however large they are.

Files that you delete together are one step, so their sizes count together. When the changes you made to files while
playing need too much room for one step, the History panel shows a step for each of them instead, such as
**File changes during play (2 of 3)**, and the Console says so.

#### Files the editor kept for you

Undo sometimes holds the only copy of a file. If something goes wrong and Undo can no longer bring that file back, the
editor does not delete it. It moves the file into the folder `.conjure/recovered` in your project, and a warning in the
Console names it. Copy it back into your project if you need it, or delete it.

#### When a connected program is at work

An AI agent or another program can make several changes as one group. While it is in the middle of one, you cannot undo,
redo, or open, make or close a scene. Try again when it is done.

#### Files you changed outside the editor

You can edit a script in your code editor, or move an asset in your file manager, after a step that changed the same
file. Undo and Redo do not write over that work. They leave the file as it is, a warning in the Console names it, and
you can go on undoing older steps. From then on that step does not touch the file again, in either direction. If the
step replaced or deleted a large file, the editor still has the old one, and the warning says how to get it back. This
holds for assets, prefabs, scripts and UI documents.

- **When you deleted the file,** Undo does not bring it back. Undoing the step that made an asset only takes the asset
  off the list, and undoing an edit leaves the file deleted.
- **When another file lies where a deleted one was,** Undo cannot bring the deleted one back. Move the file the warning
  names, then press Ctrl+Y and Ctrl+Z.
- **When another program holds a file,** Undo can fail, and the Console says why. Close the program first. If the
  message says "Undo again to skip" and names the step, everything is as it was before, also when the step was half done
  already. Press Ctrl+Z to try the step again; when it fails a second time, Undo skips it. Without those words the step
  has left the history, and Ctrl+Z goes on to the one before it.
- **Generated UI code is an exception.** Undoing or redoing **Generate UI code** writes the files of that step without
  looking at what you changed in them, `Game.csproj` included when the step added the UI reference to it.
- **Settings are the other exception.** Undoing a change in [Project Settings](project-settings.md#how-the-window-works)
  writes the whole of `project.json` back, and undoing **Change to music** or **Change to sound** puts the file's old
  import settings back, whatever you changed in them since.

### Saving a scene

Press Ctrl+S, or choose **File > Save scene**, to save the scene to its file.

A scene made with **New scene** has no file yet, so the first save opens **Save scene as**. Its **Path** is relative
to the project's assets folder and starts as `scenes/` and the scene's name, such as `scenes/Untitled`. The editor
adds `.scene.json` for you.

1. Choose **File > New scene**.
2. Press Ctrl+S.
3. Change the **Path** if you like, for example to `scenes/main`.
4. Press **Save**.

<!-- screenshot: editor-tour/save-scene-as: the Save scene as dialog with Path "scenes/main" typed; a new project with a new scene made with File > New scene and one entity created, Ctrl+S pressed; Midnight theme, 100 % scale -->
![The Save scene as dialog with scenes/main typed in Path](images/editor-tour/save-scene-as.jxl)

**File > Save scene as...** saves the scene under a new path, which becomes its file from then on.

Scenes can only be saved while editing: stop the game first.

A scene file can hold a rotation Conjure cannot use, all zeros or a value that is not a number, for example after it was
edited by hand or by another tool. Conjure opens the object unrotated and the Console warns, naming the scene, the
object and the rotation it had: `... has an invalid rotation (0, 0, 0, 0) and is now unrotated. Save to keep the fix.`
It names up to ten objects; one more warning counts the rest. The file stays as it was, and the scene does not count as
changed, until you save: press Ctrl+S, and the scene then opens without the warning. A prefab with such a rotation is
fixed the same way when Conjure imports its file.

### Unsaved changes

The dot after the scene's name in the menu bar means the scene has changes you have not saved.

The editor asks before anything throws them away: opening or creating a project, opening or creating a scene
(the Assets panel's double-click included), **Quit**, and closing the window. The **Unsaved changes** dialog names
the scene and what you asked for, and offers three answers:

- **Save** saves the scene, then carries on. A scene without a file goes through **Save scene as** first; cancelling
  that cancels what you asked for. If the game is playing, Save stops it first.
- **Discard** drops the changes and carries on.
- **Cancel** does nothing.

<!-- screenshot: editor-tour/unsaved-changes: the Unsaved changes dialog asking about the scene 'scenes/feature_test.scene.json' before quitting; feature_test sample project with scenes/feature_test.scene.json open, Helmet moved, then File > Quit chosen; Midnight theme, 100 % scale -->
![The Unsaved changes dialog asking whether to save the scene before quitting](images/editor-tour/unsaved-changes.jxl)

### Where your files live

Everything you save goes into your project's folder:

| What | Where |
|---|---|
| the project's settings | `project.json` |
| scenes | `assets/scenes/`, as `.scene.json` files |
| prefabs | `assets/prefabs/`, as `.prefab.json` files |
| other assets: models, textures, materials, sounds | under `assets/`, in the folders you choose |
| C# scripts | anywhere under `assets/`; new ones go into `assets/scripts/` |
| the C# project your scripts are compiled with | `Game.csproj` |
| what belongs to this computer: the editor's panel layout for this project, your compiled scripts, the files Undo keeps, and [files the editor kept for you](#files-the-editor-kept-for-you) | `.conjure/` |

A new project starts with the `assets/scenes`, `assets/prefabs` and `assets/scripts` folders, and no scene. To have your
scene open each time the project opens, set **Startup scene** in [Project Settings](#project-settings) to its path
under the assets folder, such as `scenes/main.scene.json`.

## Moving panels

<!-- screenshot: editor-tour/tab-menu: the menu of the Inspector's tab open after a right click (Close, Close others, Undock, Reset layout); feature_test sample project with scenes/feature_test.scene.json open, default layout, editing; Midnight theme, 100 % scale -->
![The right-click menu of the Inspector tab](images/editor-tour/tab-menu.jxl)

Every panel can move:

- **Make a panel a tab of another.** Drag its tab by its name. The places you can drop it light up: drop it in the
  middle of another panel to join its tabs, or on an edge to split that space.
- **Float a panel.** Drag its tab away from every drop place and let go. It floats over the others, inside the
  editor window. Drag it back onto a panel to dock it again.
- **Reorder tabs.** Drag a tab along its row of tabs.
- **Resize.** Hover over the line between two regions until the pointer shows a resize arrow, then drag.

Tabs have no close button. Right-click a tab, or the header of a panel that is alone in its space, for its menu:

| Item | What it does |
|---|---|
| **Close** | hides the panel |
| **Close others** | hides the other tabs in the same place |
| **Undock** | takes the panel out and floats it |
| **Reset layout** | puts every panel back as it started |

<!-- screenshot: editor-tour/floating-panel: the Console panel undocked and floating over the centre of the window; feature_test sample project with scenes/feature_test.scene.json open, Console's tab menu > Undock chosen, then the panel dragged by its title bar to the centre, editing; Midnight theme, 100 % scale -->
![The Console undocked, floating over the centre of the window](images/editor-tour/floating-panel.jxl)

To bring back a panel you closed, choose it from the **Window** menu. **Window > Reset layout**, or **Reset layout**
in the toolbar's **Layout** menu, puts every panel back where it started.

The editor remembers how you arranged each project's panels, and opens the project that way next time.
[Make it yours](make-it-yours.md) covers your layout, themes and the other ways to set up the editor.

## Keyboard shortcuts

| Keys | What they do | Where |
|---|---|---|
| Ctrl+Z | undo | anywhere, while editing |
| Ctrl+Y | redo | anywhere, while editing |
| Ctrl+S | save the scene | anywhere, while editing |
| F5 | play, pause, or resume | a running game with focus and a held mouse gets F5 itself |
| Shift+F1 | release the game's mouse | while the game holds it |
| Shift+F5 | stop | anywhere |
| Q, W, E, R | Select, Move, Rotate, Scale | Scene panel focused or under the pointer |
| F | frame the selection | pointer over the Scene view |
| F2 | rename the selected entity | Hierarchy |
| Del | delete the selection (Hierarchy); delete the selected file (Assets) | Hierarchy, Assets |
| Enter | frame the entity (Hierarchy); open the asset (Assets) | Hierarchy, Assets |
| arrow keys | move through the tree; Left and Right collapse and expand | Hierarchy |
| arrow keys | move the selection through the files | Assets |
| Alt+click | pin or unpin a value | Inspector, while playing or paused |

Shortcuts wait while a dialog is open, and Q, W, E, R and F do nothing while you are typing in a field.

Next: [Your first C# script](first-csharp-script.md) puts a script on an entity and makes it move.
<!-- doc-content:body:end -->
