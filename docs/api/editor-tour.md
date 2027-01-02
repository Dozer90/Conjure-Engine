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

The first time you open a project, the editor arranges its panels as the picture shows:

- **The menu bar** runs along the top, from **File** to **Help**.
- **The toolbar** sits under the menu bar. It holds the tools for moving things in the Scene view, Snap, the play
  controls and the **Layout** menu. See [The toolbar](#the-toolbar).
- **The left column** holds the **Hierarchy**: the scene's name, then every entity in it, as a tree. A dot after the
  scene's name means it has unsaved changes.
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

Some panels start closed. When you choose them from the **Window** menu, **History**, **Profiler**, and **AI Session**
open in the bottom row, and **Properties** opens beside the Inspector. **Themes** and **Widget gallery** open as
floating panels, and [Project Settings](#project-settings) and **Export** each open in a separate window.

With no scene open, the Scene panel says **No scene is open** and the Hierarchy says **No scene open**.
Choose **File > New scene** to make one, then [save it](#saving-a-scene).

### New Project

On the start screen choose **New Project**, or use **File > New project...** in an open project.
Enter a **Project name** and choose a **Location**. The grey end of the location is the folder your project gets there.

Under **Template**, choose how to start.

| Template | What you get |
|---|---|
| **Simple** | Ground, a sun, a sky, and a camera |
| **Empty** | A scene with no objects |
| **2D Game** | Use the arrow keys to collect three stars. |
| **First Person** | Walk with W, A, S, and D, look around with the mouse, and press Space to jump to the glowing block. |

**Starter Content** is optional. Tick a whole pack or expand **Scripts**, **Materials**, **Skies**,
**Sounds**, or **Pictures** to choose individual items. For example, tick **Stone** in **Materials**
and Conjure includes its picture too. Hover over a locked tick to see what needs it.
Choose **Empty** and leave all the packs unticked to start from scratch.

Choose **Create** to open the new project. Look for any starter items you chose in `assets/Starter`
and starter scripts in `assets/scripts/Starter`. You can edit these copies without changing the originals.
If creation fails, Conjure also tries to remove the folders it created, working back up the path. It leaves
existing folders alone and keeps any new folder that now contains other files.

The two games use [C# scripts](first-csharp-script.md#install-the-net-sdk). Once you have the .NET SDK,
press **Play**, then click inside the **Game** panel so that the game gets the keyboard. Press R during
either game to restart the open scene. If you've never saved the scene, the Console asks you to save it
first and the game keeps running.

#### Example Projects

To start with a working game, choose **Example Projects** on the start screen. Beside **Grid Sweeper**,
choose **Download**. You can switch tabs or create a project while it downloads. **Cancel** or closing
the editor stops an unfinished download.

When you see **Installed**, choose **New Project...** to select the game as your template. Give your copy
a name and location, then choose **Create**. To build it yourself instead, start with
[First Flight Project](grid-sweeper-first-flight-project.md).

To take just part of the game, choose **Empty** and expand **Grid Sweeper** under **Starter Content**.
Tick a group or individual items. A dash means some items are selected. Grey ticks show what your
choices need. For example, choosing **Cell** also includes its **Relay** picture.

To remove the installed example, right-click its entry and choose **Uninstall**. With the button focused,
the Menu key or **Shift+F10** opens the same menu. Your projects keep their copies.

If an editor update changes the example, **Download** appears again. Download the new version to use it
in a new project. Projects you made earlier still have their own files. On Linux, if **Download** asks
for libcurl, install the system libcurl library.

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
| **Export** | all files; the Export window counts them |

When only a few small files are missing, you notice nothing. Otherwise a dialog counts them, and what you asked for
follows. **Cancel** in it drops what you asked for, not the imports. An export stops with **Cancel** in the [Export
window](exporting.md#exporting-your-game).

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
  which you drag along the bar, and over the line between two columns, which you drag to resize them. While you drag
  a number the pointer is hidden, so the value can go on past the edge of the screen. When you let go, the pointer is
  back where you pressed.
- An **I-beam** shows over text you can type or select: a text field, a number field while you type in it, and a
  read-only number field, whose value you can select and copy.

The ordinary arrow stays where a click selects, opens, or points rather than acts: dropdowns that look like fields,
tabs, the header rows of sections and groups, the rows of lists, trees, tables, and menus, and the colour picker's
square and strips, where you pick a colour by pointing. It also stays on a read-only checkbox or swatch, on a pin that
a wider pin already covers, and on a disabled field.

Several panels show their contents in columns: names beside values in the Inspector, the Profiler, and Themes, and the
columns of the Assets and Persist tables and the Console. A thin line runs down between two columns wherever you can
change their widths. Drag it to resize them, and double-click it to give a column its starting width back. The line
looks the same when you point at it or drag it: the left-right arrows of the pointer are the only sign that it moves.
The widths you drag are remembered for you: they are the same in every project, and they are still there after you
restart the editor.

### Hierarchy

<!-- screenshot: editor-tour/hierarchy: the Hierarchy panel alone, scene row expanded, the SphereGrid entity expanded to show its children and Helmet selected; feature_test sample project with scenes/feature_test.scene.json open, editing; Midnight theme, 100 % scale -->
![The Hierarchy panel, with SphereGrid expanded and Helmet selected](images/editor-tour/hierarchy.jxl)

The Hierarchy lists every entity in the scene as a tree. The top row shows the scene's file name
without `.scene.json`, or the scene's name until you first save. Rest the pointer there for the path
from the project folder. A dot marks unsaved changes.
An entity with children shows how many it has, and an arrow that expands or collapses it. A
disabled entity is drawn dimmed. Small icons mark cameras, entities with a script, groups, and prefab instances. The
footer counts the scene's entities and how many are selected.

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
- **Set the sky and the gravity.** Click the scene's row, and the Inspector shows the
  [scene's own settings](#the-scenes-settings).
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
- **Fill an object slot.** Drag a row onto a slot in the Inspector that takes another entity. The Inspector keeps
  showing the entity you started from while you drag.
- **Add an entity.** Click **+** in the panel's header (**Add an entity**). Choose **Empty**, **Camera**,
  **Sprite**, or **Sound**, or open **Shape** or **Light**. **Shape** offers **Cube**, **Sphere**, **Plane**,
  **Cylinder**, and **Capsule**. **Light** offers **Directional**, **Point**, **Spot**, and
  [**Skylight**](skylight.md). A shape comes with a collider. The new entity goes under the one you
  selected last, or at the root when nothing is selected.
  If a script removed that entity during Play, the new one goes at the root even when others are still selected.
- **Delete.** Press Del while the tree or the Scene view has the keyboard to delete the selection. In the Assets panel
  Del deletes the selected file or folder instead; from anywhere else, use **Edit > Delete Selection**.
  During Play the editor skips entities that have already gone. Stop restores the scene you started with.

Right-click a row for its menu:

| Item | What it does |
|---|---|
| **Create** | **Parent** puts every selected entity under one new entity, without moving them. **Child** adds an empty entity under this one, and **Shape**, **Light**, **Camera**, **Sprite**, and **Sound** add one of those |
| **Copy** (Ctrl+C) or **Cut** (Ctrl+X) | takes the selected objects and their children together |
| **Paste** (Ctrl+V) | the row's menu makes the objects children of that row. The shortcut keeps their original parents where possible |
| **Duplicate** (Ctrl+D) | copies every selected entity, with its children, next to it |
| **Rename** (F2) | renames it in place |
| **Focus** (F) | frames this entity in the Scene view |
| **Move to root** | takes it out of its parent (shown only for a child) |
| **Delete** (Del) | deletes every selected entity |

Right-clicking a row that is not selected selects it first, so the menu acts on that row. Right-clicking the scene's
own row offers **Create empty** and the same kinds of entity, which become root entities. To switch an entity off, use
the checkbox beside its name in the [Inspector](#inspector).

<!-- screenshot: editor-tour/hierarchy-menu: the Hierarchy's row menu open over the Helmet row, pointer on Rename; feature_test sample project with scenes/feature_test.scene.json open, Helmet selected, editing; Midnight theme, 100 % scale -->
![The Hierarchy's row menu open over the Helmet row, with Rename highlighted](images/editor-tour/hierarchy-menu.jxl)

Selection is shared by the whole editor. An entity you click in the Scene view is selected in the Hierarchy too, which
expands its parents and scrolls to it.

#### Copy, Cut, and Paste Objects

While editing, select the objects in the Hierarchy or Scene view and press **Ctrl+C**. A child comes
with its parent even if you didn't select it. Selecting both still gives you just one copy of the child.
You can open a different scene or switch to another Conjure editor window before you paste.

- In the **Hierarchy**, press **Ctrl+V** to put the copies at the end of their original parents' lists.
  In another scene, or if the original parent is gone, they go at the root.
- Right-click a **Hierarchy** row and choose **Paste** to put them under that object. Use the scene's
  own row for roots. The objects keep their positions in the scene.
- To choose a spot instead, [paste in the Scene view](#paste-in-the-scene-view).

The editor selects the pasted objects. Links between them point to the new copies. A link to an object
you left behind can survive in the same open scene. In another scene, check the Console for cleared links.
A whole prefab instance keeps its connection. A part copied out of it can become an ordinary object.

**Cut** leaves the originals in place until you paste. To move them, paste in the same open scene
before making another edit. **Escape** cancels the move. Pasting in another scene or editor makes
copies and leaves the originals alone. Pasting again after a move makes copies too.
**Ctrl+Z** undoes the whole paste in the destination, or puts the moved objects back together in one step.

### Inspector

<!-- screenshot: editor-tour/inspector: the Inspector showing the Helmet entity, every section expanded, Advanced off; feature_test sample project with scenes/feature_test.scene.json open, Helmet the only selected entity, editing; Midnight theme, 100 % scale -->
![The Inspector showing the Helmet entity's sections](images/editor-tour/inspector.jxl)

The Inspector shows the selected entity and lets you change it. With several entities selected, it shows what they
share and changes all of them at once ([Editing Several Entities](#editing-several-entities)).

To give long property names more room, drag the thin line between the names and their values. Each component has
its own line, from just below its header to the bottom of the component, and dragging it resizes that component's
rows alone: right widens the names, left the values. The width belongs to the component's type, so every entity's
Transform uses the width you gave Transform, and scripts of one class share one width. Double-click the line to give
that component its starting width back.

A name too long for its place is cut at the last character that fits and ends in `…`. Rest the pointer on it to read the
whole name: it shows at once, over the value, and goes when the pointer leaves the name. You can still click the field
under it. Project Settings, Themes, and the Profiler show long names the same way.

Rest the pointer on a property a little longer and a tooltip says what it does, with its unit and limits where they
matter. A field of your own script shows the text of its `[Tooltip("...")]`, when you gave it one. A property's name is
brighter while its value is not the default one. Right-click a row for its menu:

| Item | What it does |
|---|---|
| **Reset to default** | gives the property its default value again |
| **Show As** | changes how the row shows a rotation (**Angles** or **Quaternion**) or a colour (**RGBA (0-1)**, **RGBA (0-255)**, **HSVA**, **Hex**, or **Integer**). The value itself stays as it is, and the editor remembers your choice for that property |
| **Copy value** (Shift+right click) | copies the value |
| **Copy As** | copies a colour in the form you pick; it takes the place of **Copy value** |
| **Paste value** (Shift+click), or **Paste** for a colour | puts the copied value here; greyed when it does not fit. A colour takes any of the five forms |
| **Copy field name** | copies the property's exact name, such as `position`, which an AI agent and the editor's commands use |

A colour that can glow, brighter than white, cannot be shown as **Hex** or **Integer**. To choose the forms that
properties start with, open **Edit > Preferences...** and choose **Inspector** ([Rotations and
colours](make-it-yours.md#rotations-and-colours)).

From the top:

1. **The entity block.** A checkbox that switches the entity on or off, and its name, which you can edit in place.
   Switching the entity off hides it and all its children in the game. Their scripts stop updating,
   their sounds fall silent, and they stop colliding.
   At the end of the row, **Inspector settings** offers **Advanced** and **Paste Component Values as New**.
2. **The Entity section.** The entity's **Layer**, chosen by the layer names of your project. Scripts find entities by
   it; what collides with what is the **[Collision Layer](project-settings.md#collision-layers)** of a rigid body or a
   character controller. With **Advanced** on, the section also shows the entity's **Guid** (its unique id) and, where
   the entity has them, its **Parent** link and its prefab links (**Prefab instance** and **Prefab link**). They are
   read only: the editor keeps them, and they change when you move the entity in the Hierarchy or work with its prefab.
   **Advanced** is off each time the editor starts.
3. **One section per component**, such as Transform, a mesh renderer, a camera, or a light. Click a section's header to
   collapse or expand it. The checkbox in the header, where there is one, switches the component or the script off
   without taking it away.
4. **Add Component**, at the bottom. Open a group or start typing in **Search components**. Click a component
   or press Enter to add the highlighted one. The list leaves out the guid, parent link, and prefab links.
   Components you already have disappear from the list. Scripts you already have stay visible in grey.
   **Scripts** holds your script classes. **C# Components** holds the component types your C# code declares.

**Attaching a Script**

Stop Play and select an object in a scene or a prefab you can edit.

- **Choose a class.** In the Inspector, open **Add Component > Scripts** or search for the class by name.
  Each object can have a script class only once. Hover over a grey script to see which object
  already has it. Switching the script off keeps it attached.
- **Use a file.** Drag a `.cs` file from **Assets** onto an object in the **Hierarchy** or **Scene** view.
  If the file has one script class, it attaches straight away. For several, choose one in **Attach Script**
  and click **Attach**. Press Esc to cancel.
- **Attach to several objects.** Drop the file on the **Inspector** or on any selected object.
  Only objects missing the class get it. One **Undo** removes just those new attachments.
  Drop on an unselected object to target it alone. Dropping on empty space does nothing.

If the editor finds no script class, it tells you. If a build failed, check **Script Errors**.
After changing the selection or the script during a drag, start the drag again.

<!-- screenshot: editor-tour/scripts-picker: Add Component with Scripts open and CoinSpawner grey because it is already attached, with the tooltip that says so; feature_test project, scenes/feature_test.scene.json, select CoinSpawner, editing, Midnight theme, 100 % scale -->
![Add Component with the Scripts group open, and the script this object already has in grey](images/editor-tour/scripts-picker.jxl)

**Sprite and Animated**

Choose a sprite sheet as the picture. In **Sprite**, choose **Frame** for a still pose.
To play a clip, tick **Animated**, choose **Clip**, then set **Speed** and **Loop**.
If the box is grey, choose a sheet with clips. When you edit several sprites together,
the lists offer names they share. See [Sprite Sheets And Clips](sprite-sheets.md).

Removing **Sprite** also removes its animation. One **Undo** brings both back.

**Copying a Component's Values**

Select one object, right-click a component's header, and choose **Copy Component Values**. Select the objects
you want to change, even in another scene or editor.

- To replace values, right-click the same component or script class and choose **Paste Component Values**.
  The on or off switch travels with the values. A Transform uses position, rotation, and scale relative to each parent.
- To add the component where it's missing, choose **Paste Component Values as New** from **Inspector settings**
  beside the name or from any component's header menu. It skips objects that already have that component or
  script class, even if switched off. Every object already has a Transform.

An animated Sprite brings its animation with it. Pasting a still Sprite
clears **Clip** and keeps **Speed** and **Loop**. Check the Console for fields that no longer exist and for
missing objects and assets. Reassign missing links before saving.

If every selected object already has the component or script class, **Paste Component Values
as New** is greyed out. One **Undo** reverses the whole paste.

Right-click a component's header for **Remove** (every component except Transform) and **Copy as JSON**, which copies
the component's values as text. A script's menu also has **Open Script**, which opens its file in the program your
system uses for `.cs` files, and **Open in Explorer**, which shows the file in your file manager. A double-click on the
script's name opens the file too. A section titled **Missing Script** has lost its script: **Locate** helps you get it
back, and **Remove** takes it off ([Missing Script](first-csharp-script.md#missing-script)).

<!-- screenshot: editor-tour/inspector-add-component: the Add component list open under its button, "light" typed in Filter components; feature_test sample project with scenes/feature_test.scene.json open, Helmet selected, editing; Midnight theme, 100 % scale -->
![The Add component list, filtered to light](images/editor-tour/inspector-add-component.jxl)

Each value has a field that suits it:

| Value | How you change it |
|---|---|
| a number | drag across the field to change it, or click it (without dragging), double-click it or press Enter on it to type a value or [a sum](#math-in-number-fields); Escape cancels a drag |
| a position, a scale, or another vector | one number per axis, each tagged X, Y, Z (and W) |
| a rotation | three angles in degrees, or a quaternion with **Show As**. The angles normally show up to three decimal places. Open the number for editing to see any extra digits |
| a colour | its numbers, and a swatch at the end; click the swatch for a colour picker |
| on or off | a checkbox |
| a choice | a dropdown |
| several choices at once, such as a set of layers | a checkbox for each |
| text | a text field; Enter or clicking elsewhere keeps the edit |
| an asset, such as a material or a texture | a slot; click the arrow at its end, or its icon or picture, to choose from the assets that fit, or drag one from the [Assets](#assets) panel onto it |
| another entity | a slot with the entity's icon and name; click the arrow at its end to choose from the scene's entities, or drag one from the [Hierarchy](#hierarchy) onto it |

The list of a slot has a field to search in. Textures and skies show as pictures there. The **X** at the end of a filled
slot empties it. A click on the name of an entity shows it in the Hierarchy, and a click on the name of a texture or a
sky shows it in the Assets panel. Into the slot of any other asset you can also paste the UUID that **Copy UUID** in the
Assets panel copies.

While you drag an asset over a slot that takes it, the slot gets an outline. Over a slot that does not, no outline
shows, and the reason appears below the asset's name at the pointer, such as **Clip takes a sound file**. An empty slot
shows the icon of the kind of asset it takes, dimmed. When an asset's file is gone or was replaced, the slot shows a
problem icon and the name in the warning colour: choose the asset again. A slot whose entity is gone says **Missing
Object**. A mesh slot also takes a whole model: when the model has several meshes, a list asks which one you want.

A number is kept within the limits its component allows. A whole drag of a field is one step to undo, and
so is each value you type or choose. An edit the entity cannot take changes nothing: the [Console](#console) says why,
and the field shows the value it had.
The pointer disappears while you drag a number, so you can keep dragging past either edge of the screen.
Release the button to bring it back where you pressed.

These components have rules worth knowing before you set them.

- **Sprite**: a sprite whose **Space** is Screen always draws in front of one whose space is World. Of two overlapping
  sprites in the same space, the one with the higher **Layer** draws in front, and within one layer the one with the
  higher **Order**. Sprites with the same layer and order stack the same way every time the game starts, whatever order
  their pictures load in. To choose which is in front, give them different orders.
- **Mesh renderer** has eight **Materials** slots. Changing a slot changes every surface that shares it.
  For an imported model, check the child entities for extra materials. If one mesh needs more than 32
  groups of slots, the Console names the mesh and the first material replaced by **Materials** [7].
  Split that mesh in your modelling tool and export the model again.
  To colour just this object, change **Colour**. White leaves the materials' colours unchanged.
- **Moving Platform** helps crates follow a starting or turning platform. Search for it in **Add Component**
  on the platform itself. Use a kinematic or dynamic body, or a character controller.

Select the root of a prefab copy to see its file in the **Prefab** banner.
Choose [**Changes...**](#compare-a-copy-with-its-prefab) to compare the copy with that file.
If **Apply** fails, look below the buttons for the reason.

For a [script list](first-csharp-script.md#group-fields-and-edit-lists), right-click an item number
such as `[0]` and choose **Copy value**, **Paste value**, or **Reset to default**. These commands act on
that item alone. Right-click the list name to work on the whole list. Select just one object to copy
a value. You can paste or reset an item on several objects together when their lists match.

#### Compare a Copy With Its Prefab

Stop Play, select the copy's root in the Hierarchy, and click **Changes...** in the Inspector.
The title names the copy: **Changes to**, and a list. With several copies selected, choose another one there.
Only the displayed copy supplies changes, even when you choose **Apply All**.

1. Compare **Prefab** with **This Copy**. Hover over a file name to see its path,
   over a rounded number to see its exact value,
   or over a move to see how the object changed places in the Hierarchy.
2. To keep the prefab's value, click **Revert** on that row. To make the copy's value
   the new default for every copy, click **Apply**. Other copies keep their own overrides.
3. Click **Close** or the **X** at the top right, or press Esc, to leave. Changes you made already stand.

Click a list's name to expand both values. Apply and Revert act on the whole list.
A link to an object outside the copy stays local. You can't apply that link to the prefab.

<!-- screenshot: editor-tour/prefab-changes: Changes with Prefab and This Copy values, the row buttons, and the root position below them; feature_test project, scenes/feature_test.scene.json, instantiate crate.prefab.json, move it, switch off Casts Shadows, and open Changes on its root, editing, Midnight theme, 100 % scale -->
![The Changes window, with the prefab's value beside this copy's value in every row](images/editor-tour/prefab-changes.jxl)

**Change the Whole Copy**

Check the file named at the bottom of the window. Hover over the message to see its path.
If you made a racing wheel with **Create Prefab...** from a copy of Wheel, that copy now
writes to the racing wheel file.

- **Apply All** writes the changes to that prefab. Enter chooses **Apply All** when enabled.
  For a copy placed directly in the scene, this includes its root name, position, rotation, and scale.
  For a copy inside another prefab, the inner prefab keeps its own root name and transform.
- **Revert All** drops the copy's overrides and keeps its root name, position, rotation, and scale.
  To put back just the position, use **Revert** on its row. Check **Unavailable changes** first.
  Revert All can discard changes kept for missing parts or properties.

For a single copy in the scene, the banner's **Apply** and **Revert** are shortcuts for the whole copy.
The banner counts overrides, so two changed fields on one component can count as one.
An object you added or removed counts once together with its children, and has one row in the list.
**Apply** is grey when there are no overrides and the root name, rotation, and scale match the prefab.
Moving the root alone leaves it grey.

**Change an Inner Copy**

Suppose you open Car and select a Wheel inside it. Use **Changes...** on Wheel.
**Revert** changes the copy in Car. Undo it while editing Car.
**Apply** writes Wheel immediately and leaves Car with unsaved changes. To undo the file change,
choose **Back** to return to the scene and use the project's [Undo history](#history).
Discarding your edits to Car leaves the change to Wheel in place.

**When an Action Is Unavailable**

- If the source file is read-only, you can still revert one change or all overrides on an editable
  copy. You can't write back to that file. Opening a prefab read-only lets you inspect it.
- If a code module change left a prefab incomplete, the banner hides the count and disables
  **Revert** and **Apply**. Wait for the prefab to reload. If it stays incomplete, repair or rebuild
  the module. A blocked **Redo** of Apply allows one retry before it skips the step.
- A prefab can't contain itself, even through another prefab. If applying Wheel would put Car
  inside Wheel while Car already contains Wheel, the editor refuses the change.

#### Math in Number Fields

Every number field of the editor works out what you type, with `+`, `-`, `*`, `/`, and brackets. Press Enter for the
result.

| You type | The field holds |
|---|---|
| `350+200` | 550 |
| `(3+5)*2` | 16 |
| `45/4` | 11.25 |
| `+200` | 200, whatever it held before |
| `-5` | minus 5 |
| `— + 200` | its old value plus 200 |

Only what stands in the field counts, so to add to a value, type behind it: `350` becomes `350+200`. The dash `—`
stands for the value the field had, and is there for you when you [edit several
entities](#editing-several-entities).

The result is kept within the limits of its component. A property that takes whole numbers gets the nearest one. If the
editor cannot work out the text, such as `5-4sdf` or a division by zero, the field keeps its old value.

#### Editing Several Entities

Select several entities and the Inspector says how many, such as **3 objects**. It shows the components and scripts that
all of them have. A line below counts the others, such as **2 components not on all objects**: rest the pointer on it to
read their names.

- **A dash means that the entities differ.** A property shows `—` where its values are not the same. A position shows it
  for each axis alone, and a checkbox shows it when it is on for only some of them.
- **What you change, you change on all of them.** Type a value and every selected entity gets it. The rest stays as it is
  on each: a new X leaves every Y and Z alone. One Undo takes the change back on all of them.
- **You can add to values that differ.** Click the number, press End, and type behind the dash: `— + 5` adds 5 to each
  entity's own value, and `— * 2` doubles each. If the sum cannot be worked out for one of them, none changes.

Select one entity to rename it, use **Add Component**, copy component values, or use the banner's
**Revert** and **Apply** shortcuts. For several prefab roots, [**Changes...**](#compare-a-copy-with-its-prefab)
lets you work on one copy at a time. Pins need a single selection during Play.

Scripts work the same way, wherever a script stands among the others on its entity:

- **Attach to several objects.** Drop the file on the Inspector or choose **Entity > Attach Script...**.
  If only some objects have the script, the others get it and the Console tells you how many already had it.
  One **Undo** removes just the attachments you made. If all the objects have it, nothing changes.
- **One copy per class.** Each object can have several different scripts. The Inspector groups
  matching classes even if you attached them in a different order. Calling `AddScript<Mover>()`
  on an object that already has a Mover throws `InvalidOperationException`. Use `GetScript<Mover>()`
  to reach the existing one. See [Attach the script](first-csharp-script.md#attach-the-script).
- **Fields you never set** keep following your code until you change them. **Reset to default** makes a field follow the
  code again.
- **Lists that differ** show one dash and no items. Right-click the list's name and choose **Paste value** or **Reset to
  default** to give every entity the same list. After that you can edit its items on all of them.

#### Settings of a Post Process Volume

A **Post Process Volume** [changes the picture in one area](post-processing.md#change-the-picture-in-one-area). Its
settings stand under **Exposure**, **Tone Mapping**, **Bloom**, and **Ambient Occlusion**, and each has a tick in front
of its value:

- **Tick a setting to use it.** Without the tick, the value is greyed out and changes nothing. The volume keeps the
  number, so it is there when you tick the setting again. The name of a ticked setting is bright even while its value is
  the default one.
- **The menu of a row works on both.** **Reset to default** resets the tick and the value in one step to undo. **Paste
  value** ticks the setting too. **Copy value** copies the value alone, so you can paste it into any property it fits.
- **A pin keeps both.** While the game plays, the pin of a row keeps its tick and its value when you press Stop.

With several volumes selected, a tick that is on for only some of them shows a dash. Click it to tick the setting on all
of them. You can change the value once it is ticked on every volume. **Size** shows while all of them are boxes, and
**Radius** while all are spheres.

#### Doors, Wheels, Lifts, and Drawers

Give the moving object a solid collider and a **Rigid body** with **Motion type** set to **Dynamic**.
In the Inspector choose **Add Component**, then **Joint**. Leave **Other (World)** as it is to fasten
the object to the scene. To fasten it to a moving support, drag the support from the Hierarchy into
**Other**. The support needs a solid collider too.

Start with the object in its closed or resting position. **Anchor** is the pivot in local metres before
scaling, and **Axis** gives the local direction. Try these with the object upright and its scale set to 1.

- **Door.** For a door 1 m wide with its origin in the centre, set **Kind** to **Hinge**, **Anchor** to
  `(-0.5, 0, 0)`, and **Axis** to `(0, 1, 0)`. Turn on **Limits** and set **Minimum Angle** to 0° and
  **Maximum Angle** to 90°. Push the right edge towards the door's local −Z side to swing it a
  quarter turn about its left edge. To open it the other way, set **Minimum Angle** to −90° and
  **Maximum Angle** to 0°.
- **Wheel.** Put the origin at the hub. Choose **Hinge**, leave **Anchor** at zero, and set **Axis**
  along the axle, for example `(1, 0, 0)`. Leave **Limits** off. Set **Drive** to **Speed** and
  **Angular Speed** to 180° per second for one turn every two seconds.
- **Lift.** Choose **Slider**, use **Axis** `(0, 1, 0)`, turn on **Limits**, and set **Minimum Travel**
  to 0 m and **Maximum Travel** to 3 m. Set **Drive** to **Speed** and **Speed** to 0.5 m/s.
  The lift rises three metres in about six seconds and stops.
- **Drawer.** Choose **Slider** with **Axis** `(0, 0, 1)` pointing out of the cabinet. Turn on **Limits**,
  set **Minimum Travel** to 0 m and **Maximum Travel** to 0.4 m, and leave **Drive** off.
  Pull the drawer out along the rail. It stops 40 cm from the closed position.

Turn on **Physics** in the Scene view to check the pivot and axis. If **Other (Missing)** appears,
choose a new partner or turn on **To World**. To duplicate an assembly, put both ends under one
parent and duplicate that parent. The copied joint then connects to the copied partner. If you select
the two ends side by side and duplicate them, the copied joint stays connected to the original partner.

#### The scene's settings

Click the scene's own row in the Hierarchy, and the Inspector shows what belongs to the whole scene:

- **Sky.** Choose a sky picture in the slot and set its **Brightness** and **Rotation**. The first change
  adds an **Environment** entity if needed. An active [Skylight](skylight.md) takes precedence, and
  **Sky** names the object supplying it. With neither a Skylight nor a picture, the sky is grey.
- **Physics.** **Gravity** pulls everything in this scene. Right-click it and choose **Use Project Default** to follow
  the [project's setting](project-settings.md#physics) again.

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

If any camera has **Is main** on, only those cameras compete. The highest **Priority** wins.
Give your preferred camera a higher number to avoid a tie, which goes to the first camera the game finds.

The Game panel works while you edit too, so you can check the game camera's view without playing. When no enabled
entity has a camera component, it says **No camera shows the game: give an enabled entity a camera component**.
While the game plays or is paused, a scene with no camera still shows your game's UI, over black; the notice shows
only when nothing draws at all. [UI without a camera](ui-without-a-camera.md) explains it.

To check whether your score fits on a phone, open **Free Aspect** in the **Game** header and choose **9:16 Portrait**.
You can also right-click the tab and choose **Game Preview**. Change the preview while editing, playing, or paused.
The choice stays with your editor. It leaves the project and exported game alone.

- **Free Aspect** uses the whole panel as the player's screen. Drag an edge to resize it.
- **Ratios** fit a screen of that shape between black bars. Drag an edge to try different sizes of the same shape.
- **Pixel Sizes** keep the chosen number of pixels as you resize the panel. For example, a **1920 × 1080** screen
  shown at 480 × 270 still has room for the same buttons. If your graphics card can't show a size, the editor
  tells you why.
- **Apple** and **Android** offer each model in portrait and landscape. These are the panels' sizes. Some phones
  run games at a lower resolution.

While you play, drag the edge of the Game panel. If the preview changes size, the picture and your
game's UI fit the new size in that frame, even in a menu with no camera. Scripts see the new screen
size from the next frame. During the drag, letters can look softer for a frame, and a newly visible
letter may appear a frame later.

The project's [aspect ratio](project-settings.md#aspect-ratio) applies inside that screen. For example, with a
square picture on a 1920 × 1080 screen, your game and its UI get the middle 1080 × 1080 pixels.

Choose **Customise...** to show or hide ratios, pixel sizes, and devices. It stays below the list as you scroll.

- Open **Apple** or **Android**. Beside each model, tick **Portrait**, **Landscape**, or both. Untick both to
  hide a model. Other devices with the same screen size keep their own settings.
- Under **Custom**, click **Add**, give the preview a unique name, choose **Ratio** or **Pixel Size**, and enter
  the width and height. Untick a row to hide it or click its bin to delete it.

**Save** keeps the list and **Cancel** leaves it alone. Renaming the current choice keeps it selected.
Hiding or deleting it returns the panel to **Free Aspect**. If the editor can't save your list, you can still
use it until you quit. Reopen **Customise...** and click **Save** to try again.

Play brings the **Game** tab forward while **Show on Play** is ticked, in the panel's header or in its tab's menu. The
editor remembers your choice. If Play brought **Game** forward, **Stop** returns to the tab it covered. Switch tabs
in that group, move or close either tab, or change layouts during Play, and the editor keeps your new arrangement.
You can still check **Console** or **History** in another group without losing the return. If you stop with
**Customise Previews** open, you can finish the edit before the earlier tab returns. While the menu or dialog
is open, typing goes to the editor.

Click inside the panel to give it the focus before you use the keyboard. For ordinary
mouse input, a click on the picture reaches the game. The bars beside the picture pass movement and releases along, so
you can finish a drag there. They ignore new presses and scrolling, unless the game holds the pointer.

A game can hold the mouse for looking around. Press **Shift+F1** or choose **Play > Release Mouse** to use
the editor without stopping the game. Click inside the picture to return the mouse. That click goes only to the
editor. Pause also releases a held mouse. After Resume, click in the picture to give it back.

A game that only hides the pointer lets you move it into other panels. The pointer becomes visible on losing
focus or pausing. Game can hide it again on gaining focus or on a click. That click reaches the game. See
[Making Game Menus](game-menus.md#keep-menu-input-out-of-play) for handling the mouse in a script.

While you play, `Screen.Width`, `Screen.Height`, and `Input.MousePosition` describe the game's picture.
With **Free Aspect** or a ratio, read the size again after resizing the panel. With a pixel size or device,
the picture keeps its resolution and scales to fit the panel. A script can use the same coordinates to pick
an object in either preview.

When another tab covers **Game**, the game still uses the preview size. If **Game** has stayed closed since
you started the editor, the game uses the whole editor window. Open **Game** before you play to use the preview.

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
- Double-click a file, or select it and press Enter. A scene replaces the current one. A prefab opens for
  [editing](#editing-a-prefab). [Pictures](#picture-tabs), [sounds](#sound-tabs), and [models](#model-tabs)
  open in their own tabs. A script opens in the program your system uses for `.cs` files.
  For a file's settings, right-click it and choose **Properties**.
- To attach a script, drag its `.cs` file onto an object or the [Inspector](#inspector).
- To change how an object looks, [drag a material onto it](#dropping-a-material).
- To give the tree more room, drag the line beside it; a double click on that line gives the tree its width back. To
  resize **Type** or **Status** in the list, drag the line just before its name. In a narrow panel the tree is hidden.

Right-click a file for its menu:

| Item | What it does |
|---|---|
| **Properties** | shows the file's [details](#properties), including **Used By**. Check here before replacing a texture to see which materials use it. |
| **Rename** (F2), **Cut** (Ctrl+X), **Duplicate** (Ctrl+D), **Paste** (Ctrl+V) | renames, moves, or copies the file. **Paste** appears on folders once you have cut something ([Renaming, moving, and deleting files](#renaming-moving-and-deleting-files)) |
| **Open script** | opens the script, as a double-click does (scripts only) |
| **Reimport** | imports the asset again from its source file. What uses it picks up the new version once that has loaded, and an asset that had failed to load is tried again. For a model it also renews [its prefab](#models-and-their-prefabs) |
| **Change to music** or **Change to sound** | changes what an audio file is ([Music and sounds](#music-and-sounds)) |
| **Open scene** | opens it (scenes only) |
| **Create prefab** | makes a prefab from the model, beside it (models only; [Models and their prefabs](#models-and-their-prefabs)) |
| **Instantiate** | adds an instance of the prefab to the scene (prefabs only) |
| **Open in Explorer** (**Show in folder** on Linux and macOS) | shows the file you right-clicked in your file manager. If the file is missing, this option is dimmed. You can still copy its paths and UUID. |
| **Copy Path** | copies the full path on your computer, for example to open the file in a paint program |
| **Copy Relative Path** | copies the path to use in a script, including the `assets://` prefix, as in `assets://textures/brick.png` |
| **Copy UUID** | copies the asset's identifier to paste into a matching asset slot in the Inspector |
| **Delete** (Del) | deletes the asset's file; **Undo** brings it back, unless [another file has taken its place](#files-you-changed-outside-the-editor) or the file was [too large to undo](#changes-too-large-to-undo) |

You can also open a folder in your file manager or copy its path from the tree, list, or tiles. The top folder's
relative path is `assets://`. Select several items and right-click one of them to copy one path or UUID per line.
Folders have no UUID, so **Copy UUID** is dimmed if you select even one folder.

A folder's menu also has **Rename**, **Cut**, **Duplicate**, **Paste**, and **Delete**.
The keys work while the tree, the list, or the tiles have the keyboard. A click gives it to them, and the arrow keys
then move the selection. **Edit > Delete Selection** always means the entities selected in the scene.

<!-- screenshot: editor-tour/assets-menu: the Assets panel's row menu open over a prefab row, pointer on Instantiate; feature_test sample project with scenes/feature_test.scene.json open, editing; Midnight theme, 100 % scale -->
![The Assets panel's row menu open over a prefab, with Instantiate highlighted](images/editor-tour/assets-menu.jxl)

To make folders, materials, and scripts, use **Assets > Create** ([The menus](#the-menus)). New folders and materials
start in the open folder. A new script goes into `assets/scripts`, and you can move it to any other folder under
`assets`.

#### Renaming, moving, and deleting files

You can do all of this in the Assets panel, and your scenes, prefabs, and materials keep finding their files. Renaming,
moving, and copying wait until the game has stopped. Each is one step to undo.

- **To rename a file or a folder,** press F2 and type the new name. A file keeps its ending.
- **To move files or folders,** drag them onto another folder, in the tree or beside it. Or cut them with Ctrl+X, open
  the other folder, and press Ctrl+V. Escape forgets what you cut. Hold Ctrl or Shift while you click to select several.
- **To copy them,** press Ctrl+D. The copy lies beside the original, with a number after its name, and it is an asset
  of its own. A script cannot be copied like this, and neither can a folder with a script in it: two scripts with the
  same class do not compile.
  If more than five source files need importing, you can carry on while the status bar counts them, for example
  **Importing 2 of 6**. Wait for that count to finish before you duplicate again. **Undo** can already remove
  the whole group, and **Redo** brings it back and starts the imports again. If a later import fails, check the
  Console. You still have the copies and can undo the step.
- **When a script loads a file by its path,** as `"assets://textures/grass.png"` does, the editor asks before it renames
  or moves the file. It names the scripts and the lines, and can write the new path into them for you. What it cannot
  change stands under **Change by Hand**.

An unused file normally goes straight away. **Undo** brings it back unless the change was
[too large to undo](#changes-too-large-to-undo).

If a file is still in use, check **Used by** before deleting it. Stop the game to choose **Replace with...**
or **None (Clear References)** where available.

**Check** means the editor could not confirm any of the uses it lists. Read each **Skipped** message below the list,
even when the rows show confirmed uses. The editor cannot clear or replace a link in a file it could not check.
If a message says a file *may* use the asset, its text mentions the path or ID, but the editor could not
read it properly. Choose **Don't Delete** where offered, fix the named file, and try again.

Deleting a folder takes everything in it along. An empty folder goes at once. For any other the editor lists the files
first, and you can also keep a file that is in use (**Don't Delete**) or send it to another folder (**Move to...**).
One Undo brings the folder back with all of it, unless it was [too large to undo](#changes-too-large-to-undo). Delete
one file or folder at a time.

Deleting the file of the scene you have open asks first: **Delete** closes the scene and deletes its file. Undo restores
the file, but does not reopen the scene, and changes you had not saved are lost. You cannot delete the open scene while
the game plays.

If the open scene's file is gone already, what you see in the editor is the only copy left. To keep it, press **Cancel**
and save the scene: that writes the file again. **Remove** closes the scene, and Undo cannot bring it back.

#### Editing a Prefab

Double-click a prefab in **Assets** to work on it on its own. To put a copy in the scene instead,
drag it into the scene or right-click it and choose **Instantiate**. A prefab made from a model
opens read-only. See [Models and their prefabs](#models-and-their-prefabs).

Edit the parts in the **Hierarchy**, **Scene**, and **Inspector**. Keep one root object. You can
place models, pictures, and other prefabs under it, and attach scripts to objects. Dropping a
sound file into the Hierarchy won't create an object. A prefab can't contain itself, even through
another prefab.

Press **Ctrl+S** to save. Copies follow the changes and keep their own edits. **Undo** in this
view steps through your edits, even across a save. The star beside the prefab's name disappears
when Undo or Redo returns to the saved step. Choose **Back** to return to the previous prefab or
the scene. Back in the scene, one **Undo** takes back a whole prefab save.
[Applying a change from an inner copy](#compare-a-copy-with-its-prefab) has its own project Undo step.

If you leave with **Unsaved Changes**, choose **Save**, **Don't Save**, or **Cancel** to stay.
If another program changed the file while you were editing, choose **Save As...** to give your
version a separate name in Assets, or **Keep Editing**. The other version stays on disk.

After a crash, **File Recovery** can offer the prefab. Choose **Keep** to open the recovered edits
without saving them, **Later** to decide another time, or **Discard** to throw the recovery copy
away. If the source changed in the meantime, save your edits as a separate prefab.

#### Placing prefabs and models

Drag a prefab or a model from the list or the tiles into your scene, and let go. The new entity is then selected.

- **Into the Scene view,** it lands where you drop it: on the surface under the pointer, or on the ground grid when
  there is none. Over empty sky it lands about as far away as the point the camera turns around. In 2D it keeps its own
  depth. An outline around the whole picture shows that the view takes it. With [snapping](#snapping) on, the drop
  follows the Move tool's step along the grid, whichever tool you use. In 3D the height doesn't snap to the grid.
  The editor rounds each unsnapped coordinate to the nearest 0.0001 m if it lies between −1,024 m and 1,024 m.
  It leaves larger distances and snapped coordinates alone.
- **Into the Hierarchy,** drop it on an entity to make it that entity's child, or on the scene's row or below the rows
  for a root entity. An outline or a line shows the place. It keeps the position saved in the prefab.

It is one step to undo. The Game panel takes no assets.

A texture can be placed like this too: it becomes a new entity with a **Sprite** ([Sprite Sheets And
Clips](sprite-sheets.md)). Other files, such as a sound, cannot. Nothing happens to your scene then, and the
Console says why. It also does when a file is missing or could not be imported, and when no scene is open.

#### Dropping a material

Drag a material from the list or the tiles onto an object. It is one step to undo.

- **In the Scene view,** it goes on the part of the model under the pointer. The object is outlined while you can let
  go.
- **In the Hierarchy,** it goes on every part of the object whose row you drop it on.

If you drop it on one of several selected objects, the others get it on the same part too. An object without a model
can't take a material, unless it has a **Line** or a **Trail**: then the line or the trail gets it.

While the game plays, you can place a prefab in the running game; Stop takes it away again. A model works too if it has
a prefab already, because the editor makes no new prefab during play.

#### Models and their prefabs

When you import a `.gltf` or `.glb` model, or drop one on the Assets panel, the editor puts a prefab beside it:
`tree.glb` comes with `tree.prefab.json`. The prefab holds the model's parts as entities, with their meshes, materials,
lights, and colliders that follow the exact shape of the meshes. Dragging the model into the scene places this prefab,
also when you have changed it. Which of these the prefab gets is set in the model's
[import settings](#import-settings). A model you copy in with your file manager starts without colliders, and one that
was in your project before keeps its own settings, so it may have none either.

If the Console names a missing, unsupported, or damaged picture, fix or replace the picture, then right-click
the model in **Assets** and choose **Reimport** to fill the empty slot.

Each mesh can show eight materials on one entity. If a mesh needs more, look under that entity in the
Hierarchy. For example, a `Rig` with 20 different materials keeps the first eight on `Rig`, the next eight
on `Rig part 2`, and the last four on `Rig part 3`. Select the child to change its materials in the Inspector.
Without a prefab, drag the model into the scene again and replace the old copies with the new one.

If **Properties** warns that a mesh needs more than eight material slots, using just the mesh can show
the wrong material. Right-click the model in **Assets**, choose **Create prefab**, and place the prefab
so that you get all the parts.

- **A model without a prefab,** for example one you copied into the folder with your file manager, gets one when you
  drag it into the scene. Or right-click it and choose **Create prefab**. That item is greyed while the game plays, and
  for a model that has a problem. If the prefab is there already, you get another one, with a number in its name.
- **When the model changes,** right-click it in **Assets** and choose **Reimport** to bring new, moved, and removed
  parts into the prefab and its copies, keeping your **Apply** edits on matching parts and each copy's own changes.
  If Conjure cannot tell what the model supplied before you edited the prefab, it leaves the prefab alone and tells
  you why in the **Console**.
- **To keep an edit across exports**, change a copy in your scene and choose **Apply** on its root.
  If you changed a wheel's material and the modeller moved the wheel, you get both changes.
  If you both changed its material list, your whole list wins.
- **Give parts under the same parent different names.** A renamed or reparented part can count as
  a new part. The top part can change its name. Check the Console for unmatched parts.
- **When a part disappears from the model**, it disappears from the prefab too. Objects you added
  beneath it move up to a surviving parent and keep their position relative to the prefab's root.
  If the part returns at the same unique path and is the same kind of part, it can get its applied
  changes back. The objects that moved up stay where they are.
- **When a model with one top part gets several,** or the other way round, Reimport leaves the prefab as it is, and the
  Console says so.
- **When another file has the prefab's name,** no prefab is made, and the Console says so. The model is imported all the
  same. You cannot drag it into the scene then, unless exactly one other prefab was made from it: that one is placed.
- **When you made several prefabs from one model** and none of them lies beside it under its name, drag the prefab you
  want instead of the model.

**Undo** takes back the import and its prefab together. If dragging a model made its prefab, Undo removes both the
entity and the prefab. When you have changed one of the two files outside the editor since, Undo keeps both, and the
Console says so.

#### Picture Tabs

Double-click a picture in **Assets** to open it. Open another picture to compare them in
separate tabs. Opening the same picture again brings its tab forward.

- Roll the mouse wheel over a detail to zoom towards it. Drag with the left or middle
  mouse button to pan.
- Choose **100 %** for one screen pixel per picture pixel. Choose **Fit**, or press **F**
  with the tab focused, to see the whole picture.
- Use **Show checkerboard** to see transparent areas. For a sprite sheet, turn on
  **Show frames** and point at a cell to see its name and the pixel coordinates.

Use the settings on the right to change how Conjure imports the picture. These are the same
edits you see in [Properties](#properties). Press **Apply** to reimport with the new settings.
If the import fails, check **Properties** for the reason.

#### Tiles

Press **Tiles** to see the open folder as tiles, and **List** to go back. The editor remembers your choice, for every
project. Filter, menu, double click and Enter work as in the list, and the arrow keys move from tile to tile.

<!-- screenshot: editor-tour/assets-tiles: the Assets panel in Tiles with co typed in Filter: ten tiles in one row, two materials, two models, a prefab, four scripts, and a texture with its picture, each with its folder below its name; feature_test sample project open, editing; Midnight theme, 100 % scale -->
![The Assets panel in Tiles, filtered to co: materials, models, a prefab, scripts, and a texture, each with its folder](images/editor-tour/assets-tiles.jxl)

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

- **Until you choose,** a file that is [streamed](#import-settings) counts as music, and any other as a sound. With the
  settings of a new file, one longer than 10 seconds is streamed.
- **To choose as you import,** use **Assets > Create > Audio > Music...** or **Sound...**. Give the file, a `.wav`,
  `.ogg`, `.mp3`, or `.flac`, and the folder for it, as in **Assets > Import...**. For a file that is in your project
  already, leave **Location** as it is: the file stays where it is, and only the choice changes.
- **To change it later,** right-click the file and choose **Change to music** or **Change to sound**. **Undo** takes the
  change back.

Your choice stays with the file when you import it again and when you restart the editor. In
[Properties](#properties) it is the setting **Shown as**.

An **Audio Source** with **Spatial** on needs an **Audio Listener** in the scene, usually on the main camera. While no
listener is enabled, the **Inspector** says so above the source's **Clip**, and **Add Listener to Main Camera** or
**Enable Listener on Main Camera** puts that right in one Undo step.

#### Sound Tabs

Double-click a sound or music file in **Assets** to listen to it before adding it to your game.
Stop the game and wait for the waveform to appear. A stereo file shows the left channel
(**L**) above the right (**R**). A mono file has one waveform.

- Press **Play** in the tab to listen, and **Pause** to hold your place. Turn on **Loop**
  to repeat the whole clip.
- Click or drag on the waveform or the bar beside the time to jump to a point in the clip.
- Drag the slider beside the speaker to change how loudly you hear this tab. The file and
  its volume in the game stay the same.

The [import settings](#import-settings) on the right are the same ones you see in
[Properties](#properties). Press **Apply** to reimport the sound with your changes.
Switching tabs lets the sound keep playing. Reimporting the file, closing its tab, or starting
the game stops the preview. After **Stop**, wait for the game's sounds to finish before listening again.

<!-- screenshot: editor-tour/sound-tab: ambient.ogg with the waveform, time, Loop, listening volume, and import settings visible; feature_test project, scenes/feature_test.scene.json, double-click assets/audio/ambient.ogg, editing, Midnight theme, 100 % scale -->
![A sound in its own tab: waveform, playback controls, and import settings](images/editor-tour/sound-tab.jxl)

#### Model Tabs

Double-click a glTF model in **Assets** to inspect it before placing it in your scene.
The tab shows the imported model standing still. Changes you make to a prefab created
from it stay in the prefab.

- Drag with the left mouse button to turn the view, scroll to zoom, and drag with the
  middle mouse button to pan. Click **Fit** or press **F** with the tab focused to frame the model.
- Use **Show grid**, **Show collision**, and **Show wireframe** to inspect the shape.
  If **Show collision** is grey, choose **Exact** or **Simplified** under **Collision**
  and press **Apply**. A message tells you if the preview can only draw some of the edges.
- Read the size in metres along X, Y, and Z, the triangle count, and the number of
  materials at the bottom left. The triangle count includes each copy of a mesh in the model.

The tab shares its [import settings](#import-settings) with [Properties](#properties).
**View Material** opens the material in Properties and leaves the model in its tab.

<!-- screenshot: editor-tour/model-tab: primitives.gltf with Fit, the wireframe over the model, measurements, and import settings visible; feature_test project, scenes/feature_test.scene.json, double-click assets/models/primitives.gltf and turn on Show wireframe, editing, Midnight theme, 100 % scale -->
![A model in its own tab, with its wireframe and import settings](images/editor-tour/model-tab.jxl)

#### Dropping files into the project

Drag files or whole folders from your file manager onto the Assets panel to copy them into the open folder. A folder
brings its subfolders, the empty ones too.

- **Many files at once.** The editor asks first when you drop more than 200 files or 100 MiB, and lists them. While it
  copies and imports them, a dialog counts them, and **Cancel** takes everything back.
- **One undo.** **Undo** takes back the whole drop. A file you have edited or moved outside the editor since then stays,
  and the Console names it. So does a file that another program holds, but then there is no **Redo**. A drop of any size
  can be undone. Redo needs the files to fit into the [undo history](#changes-too-large-to-undo); when they do not, the
  Console says so, and you drop them again.
- **What stays behind.** A file whose name is taken is left out; nothing is ever overwritten. Links to folders and names
  with a `#` are left out too. When something else in the drop can go in, the editor asks first and lists what will not
  be imported, and why. The Console says so as well. In a folder you drop, everything whose name starts with a dot,
  `Thumbs.db`, `desktop.ini`, and `.meta` files are skipped without a word.
- **Files Conjure cannot import** come along in a folder or among several files, because a model may need them. A single
  one is refused.

#### Moving files outside the editor

Beside every asset lies a file with the same name and `.meta` at the end. It holds the asset's UUID, by which your
scenes find it. The Assets panel looks after it when you [rename or move files
there](#renaming-moving-and-deleting-files). When you move or rename an asset in your file manager, or with a tool such
as git, take its `.meta` along. The editor follows within a moment, or at its next start, and your scenes keep the
asset.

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
- **To take a missing file off the list,** right-click it and choose **Delete**. When nothing uses it, it goes at once.
  Otherwise the editor names what does: choose another asset for all of it with **Replace...**, empty the slots with
  **Remove References**, or keep the file on the list with **Cancel**. If you may put the file back, keep it: once it is
  off the list, your scenes find the file again only when its `.meta` comes back with it. **Undo** lists it again; it
  does not bring the file back.

A UI document may need a widget, for example as a repeat template. Choose **Replace with...** and pick another widget of
the same type. If you have no replacement, cancel the deletion. A required path cannot be cleared.

If the file is already missing, the question separates the files whose references can be cleared from those that
will keep a dead link. **Remove Anyway** forgets the missing file and leaves those links broken. To keep the UI
working, choose **Replace...** when offered, or restore the missing file instead.

A document that other documents extend must stay available. To relocate it, move it with its references.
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

### Properties

Right-click a file in [Assets](#assets) and choose **Properties** to see its import settings
and messages. Double-clicking a material opens **Properties** too.
Double-click a picture, model, or audio file to open its [picture tab](#picture-tabs),
[model tab](#model-tabs), or [sound tab](#sound-tabs).

Click another file in Assets to show it in the open panel. To stay on one file, press the
lock at the top, **Keep showing this file**. Choosing **Properties** on a different file
moves the lock to that file.

From top to bottom you see:

- **The file's name and kind,** and the picture of a texture.
- **The last import failed,** in a red box, when it did. It says why. **Your scenes keep the version that worked last**
  stands there if there is one. Fix the file or a setting, then press **Reimport** or **Apply**.
- **Materials,** for a model that has some ([Materials](#materials)).
- **Import settings,** for sounds, textures, and models. The next section explains them.
- **What the import made:** for a sound its length, channels, sample rate, format, and memory, and for a texture its
  dimensions, format, mipmaps, and memory. This is what your game loads, not the file you made. With **Force mono** on,
  for example, a stereo file has one channel here.
- **File:** its folder, size, the time it was last changed, in UTC, and its UUID. Right-click a row here or among the
  facts above it and choose **Copy value** to copy it.
- **Used By** lists the scenes, prefabs, materials, and other files that use this asset. Each appears
  once. Keep working while **Searching...** is shown. The list includes unsaved changes to the open scene.
  During Play, it shows the open scene as it was when Play started, even if the game loads another level.
  During a drag you may see the previous result until the scene settles. Hover over a file name for its
  path, or click a project file to reveal it in [Assets](#assets). An unsaved scene with no file shows
  just its name.

#### Import settings

These settings decide what the import makes of your file. The file itself stays as it is.

| Sound | What it does |
|---|---|
| **Shown as** | lists the file as music or as a sound in Assets ([Music and sounds](#music-and-sounds)); it plays the same |
| **Storage** | **In memory** suits short sounds: they start at once, but take the most memory. **Streamed** suits music, which is decoded while it plays. **Automatic** streams a file that is longer than **Stream over** |
| **Stream over** | with **Storage** on **Automatic**, a sound longer than this many seconds is streamed; 10 in a new file |
| **Force mono** | mixes all channels into one, for sounds that play from a place in the scene |
| **Sample rate** | a lower rate takes less memory and loses high tones |
| **Normalize** | makes the file as loud as it can be without distortion |

| Texture | What it does |
|---|---|
| **Colour space** | **sRGB** for pictures you see, such as colour and glow. **Linear** for data, such as normal, roughness, and metal maps, which look wrong as sRGB |
| **Filter** | **Linear** smooths the texture when it is enlarged. **Point** keeps hard pixels, for pixel art |
| **Wrap** | what is drawn past the edge: the texture again (**Repeat**), its last pixels (**Clamp**), or the texture mirrored (**Mirror**) |
| **Mipmaps** | makes smaller copies for when the texture is far away. Without them it shimmers there. They take a third more memory |
| **Cut Sprite Sheet...** | divides a picture into [frames and clips](sprite-sheets.md#set-up-a-four-frame-run) |

| Model | What it does |
|---|---|
| **Collision** | the colliders in the model's prefab. **Exact** follows the meshes and keeps their openings, for things that stand still or that a script moves. **Simplified** wraps each mesh in a simple shape and fills its holes, for things that physics moves. **None** makes no colliders |
| **Scale** | makes the whole model larger or smaller |
| **Generate Tangents** | works out what normal maps need from the texture layout |
| **Import Cameras**, **Import Lights** | put the model's own cameras and lights into its prefab |

When you add a collider yourself, select the object that holds the mesh. Conjure centres a box, sphere, or
capsule on that mesh and sizes it once, before the object's rotation and scale. If the object has no mesh,
the collider starts at its default size.

- A box matches the mesh's width, height, and depth.
- A sphere takes half the longest of those three measurements as its radius.
- An upright capsule takes half the larger of the width and depth as its radius. The straight section fills
  the height left between the rounded ends.

Even a flat mesh gets a little thickness. Check the fit in the Scene view with **Physics** on, especially
at corners. A mesh or convex collider uses the matching collision mesh if there is one. Otherwise, choose
one in **Mesh**. Changing the visible mesh later leaves the collider as you set it.

A setting that does nothing for this file is greyed, and its tooltip says why. **Force mono**, **Sample rate**, and
**Normalize**, for example, do nothing for a streamed sound.

A change waits until you apply it. The row gets a dot, its tooltip says what the setting was, and a bar at the foot of
the panel counts your changes:

- **Apply** imports the file once with all of them. That is one step to undo. The window does not answer during the
  import, which can take a moment for a large file. If the import fails, the old settings stay in use, your changes keep
  waiting, and the red box says what is wrong.
- **Revert** drops the changes to this file.
- **Ctrl+Z** takes back your last waiting change while the panel has the focus. When none is left for this file, it
  undoes your last step in the editor as usual.

If **Apply** cannot save the settings, look for the named `.meta` file beside the asset. For example,
if `assets://fox.png.meta` is read-only, make it writable and press **Apply** again. Your edits are still there.

Applying a model's settings also renews [its prefab](#models-and-their-prefabs).

You can look at other files meanwhile: each keeps its changes while the project is open. Play uses the settings you
applied last. You can also press **Apply** while the game plays. The new settings stay after you stop.
If the file disappears before the import, restore it and press **Apply** again to use the waiting changes.

To go back to a setting's default, right-click the row and choose **Use default**, then press **Apply**. For
**Collision** that is **None**, although a model you import starts with **Exact**. **Copy setting name**, in the same
menu, copies the name that an AI agent and the editor's commands use.

#### Materials

Open a material, and Properties shows how its surface looks:

- **Surface:** its colour, how much it acts like metal, how rough it is, and the textures for each of these, for fine
  detail (**Normal Texture**), and for darker creases (**Occlusion Texture**).
- **Glow:** the colour and the strength of the light it gives off, and a texture for it.
- **Transparency:** **Mode** makes it **Solid**, **Cut Out** (every pixel is either there or not), or **See-Through**.
  **Both Sides** draws the back of each face too, and **Unlit** shows the colour without the scene's light.

There is nothing to apply: the scene follows while you drag a value, and the file is saved when you let go. Each change
is one step to undo. When a texture for data, such as a normal map, was imported as sRGB, a warning says so, and **Use
Linear** corrects the texture's setting for everything that uses it.

A model brings its own materials, which come from its file. Properties lists them for the model, and **View Material**
shows one. To change it, press **Make a Copy to Change**: that puts a material of your own beside the model, which you
[drag onto the object](#dropping-a-material) or onto a material slot in the Inspector.

### Console

<!-- screenshot: editor-tour/console: the Console panel showing a mix of Info and Warning lines, level Info, no category filter, Auto-scroll on; feature_test sample project with scenes/feature_test.scene.json open, the Console cleared, then one play and stop; Midnight theme, 100 % scale -->
![The Console with Info and Warning lines](images/editor-tour/console.jxl)

The **Console** lists the editor's and the game's log lines, newest at the bottom, each with its time, level and
category. Messages your scripts log appear here under the category `scripting`. Drag the line after the time, the
level or the category to resize that column; the message takes the rest.

- **Levels** has a tick for each level: **Trace**, **Debug**, **Info**, **Warning**, **Error**, and **Fatal**. The list
  shows the levels you tick; at the start, **Info** and the ones after it. The editor remembers your choice.
- **Search messages** filters the text of each line as you type. Press Ctrl+F in the Console to start typing.
  **Category** narrows the results further. For example, enter `started` in **Search messages** and
  `script` in **Category** to find messages such as `Mover started on Player` from `scripting`.
  Both fields ignore letter case and work with the levels you tick.
- **Group duplicates** puts matching messages together at the time of the latest one. Click the row to
  see the individual times. While you read an expanded group, another copy keeps your place. Grouping
  is on at the start.
- **Auto-scroll** keeps the list at its newest line while you are at the bottom.
- **Clear** empties the Console.

Click a message to select it, and press Ctrl+C to copy its text.

Double-click a message to go to what it is about. An object is selected and comes into view in the Scene view. A file
or folder is shown in **Assets**. When the object or file is gone, the row says so.

The Console's tab shows a badge with the number of warnings and errors since the last **Clear**.

In a wide Console both search fields stay open. The **×** in **Search messages** clears just the
message filter. In a narrow Console, click the magnifying glass or press Ctrl+F. Search slides open
over the other controls. It stays open while either filter has text. The shared **×** clears both.
Click outside the empty search to close it. Widen the panel if **Category** doesn't fit.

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
![The Project Settings window on its Project page](images/editor-tour/project-settings.jxl)

**Project Settings** (closed at first: **Window > Project Settings**) is a window of its own, not a tab. It shows your
project's settings, which live in its project file, on pages that you choose in the list at the left. **Project** holds
the project itself: its name, version, **Startup scene**, and icon, among others. **Window**, **Time**, **Layers**, and
**Extensions** follow, and then a page for each module, such as **Audio** and **Physics**. The search above the list
finds a setting by its name or by what it does. Escape closes the window. A name that ends in `…` shows whole while the
pointer rests on it.

Choose the **Startup scene** from the list of its slot, or drag a scene onto it. You can also type the path of a scene
you have not made yet, so you can name it first: the Console shows a warning, and until the scene is there the game does
not start and the editor opens with an empty scene. A typed path to an asset that is not a scene is kept with the same
warning, and the game does not start with it.

Change a value and it is saved to the project file at once. Only changes to the lists wait until you [apply
them](project-settings.md#applying-changes-to-the-lists). Most settings take effect in the editor the next time the
project opens. [Exporting](exporting.md#exporting-your-game) uses your current settings. **Undo** takes a change back.
Hover over a row to read what the setting does, or right-click it and choose **Copy Name in Project File**. The row of a
value the project cannot use keeps its old value and shows why underneath. [Project Settings](project-settings.md)
lists every page and row.

### Priority List

Choose **Window > Priority List** to see which camera or setting wins, or which object draws
last. You can also right-click **Priority** or **Order** in the Inspector and choose
**Show Priority List**.

Choose a **Group**. Read **Result** to see why an entry wins, blends with another, or has
no effect. The winning result appears in green.

| Group | What you can change in the list |
|---|---|
| **Cameras** | **Is Main** and **Priority** for the camera that shows the game |
| **Scene Settings** | Priorities and overrides for settings such as shadow distance |
| **Post Process** | Priorities and overrides on cameras and volumes. Choose **Bloom intensity** under **Setting** to compare [their contributions](post-processing.md#choose-which-settings-win) at the game camera. |
| **2D Drawing Order** | **Layer** and **Order** for sprites, lines, and trails. The list puts the last drawn first. |

Click a name to select the object. Double-click the name or press Enter on the row to go to
the field in the Inspector. You can also edit the numbers and switches right in the list.
When you drag a number, the row stays put until you let go.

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
Widen the panel to see **Working**, the frame time left after subtracting the wait for the next frame.
**Phases** then shows a bar for each stage. The longest bar fills the scale for that frame.

The Scene panel keeps drawing behind the Game tab, so close the Scene panel when you measure your game's frame time.

### AI Session

<!-- screenshot: editor-tour/ai-session: the AI session panel after sending "editor.state", with one row for the connection and one for the command; feature_test sample project with scenes/feature_test.scene.json open, editing; Midnight theme, 100 % scale -->
![The AI session panel after sending editor.state](images/editor-tour/ai-session.jxl)

The editor can be driven by AI agents and other tools, which send it commands. The **AI Session** panel (closed at
first: **Window > AI Session**) lets you send those commands yourself, and see the answers.

Type a command in the field at the top and press Enter or **Send**. A command name alone works, such as
`editor.state`, and so does a name followed by its arguments as JSON, such as `entity.create {"name":"Player"}`.
Each request has one row with its result. Rest the pointer on a shortened row to read it in full.
Expand a batch to find which command failed and which changes were rolled back.

Expand a command to compare **Sent** and **Received**. Each **Copy** button gives you the whole message
even when the preview cuts it short. Right-click a batch for **Copy Sent** or **Copy line** to copy
its request or reply. The footer shows the connection status and the number of agents.

Bare command names work only in this panel. For the JSON an agent sends, see
[Driving the Editor from an Agent](driving-the-editor-from-an-agent.md).

Every command an agent can send is listed in Learn the Source:
[The AI control protocol](../handbook/editor/editor/guides/ai-protocol.md).

### Export, Themes and Widget gallery

- **Export** opens from **File > Export...**. Give it a **Folder** (a relative one is inside the project folder) and
  press **Export** to build a version of your game that runs without the editor. It asks before it replaces an exported
  game. The window then lists the steps of the export, each with a log you can open. The exported game leaves out its
  scripts' debug symbols (the `.pdb` files) unless the `scripting` section of the project file sets
  `"debug_symbols": true`. Kept symbols hold no address of your project's repository, and their source paths read
  `/_/...` in place of your project's folders. [Exporting](exporting.md) explains the other fields, what the export
  packs and ships, and its messages.
- To change how the editor looks, open **Edit > Preferences...**, choose **Themes**, and select **Edit Themes...**.
  Each section has a line between the names and values that you can drag as in the Inspector. See
  [Make it yours](make-it-yours.md).
- **Widget gallery** (**Window > Widget gallery**) shows every control the editor draws, in every state, in the
  current theme. It is useful when you make or check a theme.

## The Scene view

In perspective, **Far** measures distance from the camera. Turn on the spot and a tree stays in range,
even at the edge of the picture. The Scene view normally adjusts that distance to fit the scene. It allows
up to 10,000 extra metres for the travel of a [particle effect](particle-emitter.md#viewing-distance). An
orthographic view measures depth straight ahead.

### Moving the camera

<!-- screenshot: editor-tour/view-axes: close-up of the top-right corner of the Scene view showing the view-axes disc with its X, Y and Z balls; feature_test sample project with scenes/feature_test.scene.json open, 3D view, editing; Midnight theme, 100 % scale -->
![The view-axes disc with its X, Y and Z balls](images/editor-tour/view-axes.jxl)

Use the mouse over the Scene view:

| To | Do this |
|---|---|
| look around | hold the right button and move the mouse (in 2D this pans instead) |
| fly | hold the right button and press W, A, S, and D to go forward, left, back, and right, E to go up, and Q to go down; Shift is three times as fast |
| fly slower or faster | turn the wheel while you hold the right button, or set **Fly Speed** beside **Grid** |
| orbit | hold Alt, then drag with the left or right button in 3D |
| pan | drag with the middle button |
| zoom in and out | turn the mouse wheel |
| frame the selection | press F |
| look along an axis | click a ball of the axis disc in the top-right corner |

A camera drag that starts over the picture keeps going until you let go of the button, wherever the pointer goes. While
you look around and fly, the pointer is hidden; it comes back where you pressed. Escape ends the flight too.

In the Scene view, press F or choose **Entity > Focus** to frame the selection.
With nothing selected, you see the whole scene. F waits while you type in a field, fly, or play
in the Game panel. With a [picture](#picture-tabs) or [model](#model-tabs) tab focused, F fits
that preview instead.

Try focusing a door with F, then pan until the door is to one side. Hold Alt and drag with either mouse button.
The camera turns around the door and keeps it in the same place in the picture. You can let go of Alt once you start.
A right drag that starts without Alt still lets you look around and fly.

The editor remembers the point you focused until you focus again, click an axis or change scenes. If that point
is outside the picture when you start a drag, or you haven't set one yet, you orbit around the point straight ahead.

The axis disc shows which way the world's X, Y and Z axes point. In 3D, click a ball to turn around the point
straight ahead and look along that axis. Click the centre dot to see the opposite side. Click it again to turn back.
You can click another ball partway through a turn, or move the camera yourself to take over.

#### View Options

Click the little triangle at the bottom right of the disc to open **View Options**. In 2D, the first three
settings are dimmed. You can still [line up a game camera](#set-game-camera-to-this-view) or
[play from here](#play-from-here).

- **Smooth View Change** eases each turn over about 0.3 seconds. Switch it off to turn instantly.
- **Ortho on Axis Select** takes perspective out of the view when the turn finishes. Pan, zoom, focus or fly straight
  ahead and the view stays flat. Look around or orbit and perspective returns. If you chose **Orthographic** yourself,
  it stays on when you turn.
- **Field of View** sets the vertical angle of the Scene view in degrees. Increase it to see more in perspective.

Under **Icons**, drag **Icon Size** or type a percentage from 25 to 300. With **Same Size at Any Distance**
on, an icon starts at 24 pixels at 100% editor scale. Switch it off and a 100% icon spans half a metre in
the scene. Back away in perspective and it shrinks. At 100% editor scale, it stops growing at 64 pixels
and disappears below 4 pixels. Both limits double at 200% editor scale.

All three switches start on. The editor remembers them and **Icon Size** across projects.

#### Set Game Camera to This View

Frame the shot in the Scene view. Right-click a camera in the **Hierarchy** or the **Scene** and choose
**Set Game Camera to This View**. This moves the camera you clicked, even if several are selected.

You can also choose the command in **View Options**. With exactly one camera in the selection, it moves
that camera. With none or several, it moves the camera Play would use. Hover over the command to check
which camera will move. A disabled camera stays disabled.

The camera takes the view's position, direction, and vertical field of view or orthographic height. In 2D, a camera
already looking along negative Z keeps its depth. It moves across the picture to match the centre and takes
the view's orthographic height. Undo reverses the whole change in one step.

Use this command while editing, outside Safe Mode. If it's dimmed, hover to see why. For example, a parent
with zero scale can prevent the camera from reaching the shot.

Try that shot in [Hand the Camera to a Cutscene and Back](recipes.md#hand-the-camera-to-a-cutscene-and-back).

### Selecting

Click an entity in the Scene view to select it. Hold Ctrl or Shift while you click to add an entity to the selection,
or take it out. Click empty space to clear the selection. Selected meshes and sprites have an accent-coloured outline.
Selecting a parent outlines its visible children together. A mesh or sprite can have a box while it loads.
With the **Select** tool, a click selects when you let go of the button, since holding it and moving draws a box.

The ring around a selected icon follows its size. If the icon shrinks out of sight, the ring stays at its
smallest size. Switching **Icons** off also leaves just the ring. You can see the same rings while
previewing a box selection. A ring alone gives you nothing to click or box. It disappears when its centre
leaves the picture or, in 3D, falls outside the view's near or far limit.

You can click anything that draws something (a mesh or a sprite), and cameras, lights, and sounds by their icons. To
select an entity that shows nothing, use the Hierarchy.

For a screen sprite, click the rectangle it occupies in the Scene view. A transparent corner still
counts. Where screen sprites overlap, the one drawn on top wins, ahead of objects in the world.
A tool handle or a visible Scene icon can take the click first.

Right-click an object in the Scene view, without moving the mouse, for the same menu as in the
[Hierarchy](#hierarchy). Here **Create** puts a new shape, light, camera, sprite, or sound at the point you clicked, as a
root entity. Over empty space the menu adds an entity at that point: **Create empty**, **Shape**, **Light**, **Camera**,
**Sprite**, or **Sound**.

#### Paste in the Scene View

With the Scene view focused, point at a spot and press **Ctrl+V**, or right-click and choose **Paste**.
The first object's pivot in Hierarchy order lands there. The rest move by the same distance, as roots
of the scene. With the pointer outside the picture, the shortcut uses the centre. In 2D the objects
keep their depth. **Snap** rounds the placement on the grid. To choose a parent, use
[Paste in the Hierarchy](#copy-cut-and-paste-objects) instead.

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

In **Edit > Preferences...**, choose **Scene View**. **Box selection** sets what the box takes in both 2D and 3D.
Imagine a box around each entity that turns with it. Its edges mark the entity's **bounds**.

| Choice | What the Box Selects |
|---|---|
| **Intersect** | Objects whose bounds the box touches or encloses. A backdrop surrounding the box stays out. |
| **Origin** | Objects whose origin, the point given by their position, lies inside the box. |
| **Encompass** (default) | Only objects whose bounds fit entirely inside the box. |

For a screen sprite the box uses the sprite's position and rotated rectangle in pixels from the top left of the
view. If the same entity also has a mesh, the box can select the entity by that mesh too. To miss clear corners
with a box, use [Precise Intersect](#precise-intersect).

All three choices also take a camera, light, sound source or particle emitter if the centre of its visible icon
is in the box. In 2D these icons count at any depth. An object behind another can still count. With **Icons** off,
the ring alone doesn't count. A camera, light or particle emitter can still be selected by its bounds.
A sound source on its own needs its icon.

The `selection.box` command uses the same icon size limits as a drag in the Scene view. If you run
the editor without a window, the command uses 100% editor scale.

The Inspector keeps showing the same entity if that one stays selected. For a fresh selection, start the box near
the origin of the entity you want to inspect.

#### Precise Intersect

If a drag selects a tree when the box only touches a clear corner of its sprite, open **Edit > Preferences...**.
Under **Scene View**, set **Box selection** to **Intersect** and turn on **Precise Intersect**. It starts off.
The editor remembers the switch when you choose **Origin** or **Encompass**, but only **Intersect** uses it.

The check uses the Scene view's viewing distance. For an animated sprite it tests the frame you see.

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
| **Scale** | R | lines and squares that resize the selection ([Scaling](#scaling)) |

A click selects with every tool, Select included. A drag keeps its tool until you let go, even if you press another
key meanwhile. Each drag is one step to undo.

The **space** button beside the tools switches the gizmo between the world's axes (a globe, **Global space**) and the
entity's own axes (a cube, **Local space**). With several entities selected, the gizmo sits at their centre and
follows the world's axes. A selected entity whose parent is also selected moves with its parent. Moving changes only
the position, in either space: the rotation and the scale stay exactly as they were.

The **Gizmos** toggle in the view's strip hides the gizmo, along with the game camera's frame.

#### Scaling

With the **Scale** tool, drag:

- **a line** to scale one axis.
- **a square** to scale the two axes beside it by the same amount.
- **the dot in the centre** to scale all three.

To keep an object's proportions, click the lock on the **Scale** row in the **Inspector**. While it is lit:

- The gizmo has one line with a square at its end, which scales all three axes together.
- When you type or drag one number of **Scale**, the other two follow. If you change 2, 3, 1 to start with 4, you get
  4, 6, 2. An axis that is 0 stays 0.

The lock counts for every object, and the editor remembers it. Hold **Alt** to switch it for a moment: off while it is
lit, on while it isn't.

In the 3D view, the light you selected last has dots of its own: **Range** and **Inner Range** on a point light, and
**Range**, **Outer Cone**, and **Inner Cone** on a spot light. They show while both **Icons** and **Gizmos** are on in the
view's strip. Drag a dot to change the value, which shows beside the pointer. Hold Ctrl to follow the Move step for a
range, or the Rotate step for a cone ([Snapping](#snapping)). Escape puts the old value back.
For a point light, **Attenuation** sets how it fades beyond **Inner Range**. Choose **Natural** for
light that falls off with the square of the distance, or **Smooth** to adjust **Falloff** yourself.

#### Handles of a Post Process Volume

While **Icons** is on, thin lines show the shape of every [Post Process
Volume](post-processing.md#change-the-picture-in-one-area), fainter for those you haven't selected. A dashed line around
a selected one shows where its fade ends, and a tint fills the space it covers. The dashed line and the tint go away
while the camera is inside the shape, so you see the picture as it is there.

Choose the **Select** tool and turn on **Gizmos** to change the volume you selected last:

- **Size.** Drag the dot that stands out from a side of a box. Only that side moves, and the opposite one stays where it
  is: the volume changes its **Size** and **Offset** together, and the entity keeps its place.
- **Radius.** Drag the dot that stands out from a sphere.
- **Fade.** Drag the hollow dot where the fade ends.

The value shows beside the pointer. Hold Ctrl to follow the Move step ([Snapping](#snapping)), or press Escape to put the
old values back. Each drag is one step to undo. The handles are hidden while the camera is inside the shape, and while
the volume looks very small.

### Snapping

The magnet button on the toolbar turns snapping on and off; it is lit while it is on. The number joined to it is the
step of the current tool: drag it or click it to type. Each tool keeps its own step:

| Tool | Step at start | Range |
|---|---|---|
| Move (and Select) | 0.5 units | 0.01 to 100 |
| Rotate | 15 degrees | 1 to 180 |
| Scale | 0.1 | 0.01 to 10 |

The step field is greyed while snapping is off. Snapping is off each time the editor starts.

Hold **Ctrl** while you drag a handle to switch snapping for a moment: off while the magnet is lit, on while it isn't.
You can press and let go of it in the middle of a drag. The steps count from where the drag began, and the magnet
stays as you set it.

### The view options strip

<!-- screenshot: editor-tour/view-options-left: close-up of the left end of the Scene panel's strip: the view button saying 3D, Orthographic off, the Shading button showing Lit; feature_test sample project with scenes/feature_test.scene.json open, 3D view, editing; Midnight theme, 100 % scale -->
![The left end of the Scene panel's strip: the 3D button, Orthographic and Shading](images/editor-tour/view-options-left.jxl)

<!-- screenshot: editor-tour/view-options-right: close-up of the right end of the Scene panel's strip, from Fly Speed to Info, Grid, Icons, and Gizmos lit, the others off, pointer over Bounds with its tooltip; feature_test sample project with scenes/feature_test.scene.json open, 3D view, editing; Midnight theme, 100 % scale -->
![The right end of the strip, from Fly Speed to Info, with the Bounds tooltip showing](images/editor-tour/view-options-right.jxl)

Hover over an icon in the strip across the top of the Scene panel to see its name. In 3D, look just left of
**Grid** for **Fly Speed**. As you narrow the panel, its icon disappears first, then the number.

| Control | What it does | At start |
|---|---|---|
| **3D** or **2D** | says which view you are in; press it to switch. 2D is a flat view that looks down the Z axis, where a right drag pans | 3D |
| **Orthographic** | draws the 3D view without perspective; always on in 2D | off |
| **Shading** | a menu: **Lit** draws the scene as the game lights it, **Ambient occlusion** draws only the soft shadowing in corners, in grey, to help you tune it, and **Match game exposure** gives the lit view the brightness of the game | Lit, with **Match game exposure** on |
| **Fly Speed** | how fast the camera [flies](#moving-the-camera), in metres per second. The project remembers it | 5 |
| **Grid** | the ground grid, under the scene | on |
| **Bounds** | a box around each entity | off |
| **Physics** | the shapes of the colliders, dashed for a trigger, and the joints | off |
| **Icons** | show lights, cameras, sounds, particle emitters, and Post Process Volumes. Set their size in [View Options](#view-options) | on |
| **Gizmos** | the move, rotate, and scale handles, the dots of a selected light or Post Process Volume, and an orthographic game camera's frame with its name | on |
| **Info** | a card of numbers in the top-left corner (frame, time, CPU and GPU time, draw calls, sprites, and entities) and the point under the pointer in the bottom-left corner, with the zoom in 2D | off |

The **Shading** icon takes the accent colour while it shows Ambient occlusion, so you can tell the view is not lit
normally.

With **Match game exposure** on, the lit 3D view is as bright as the game: it takes the exposure of the game's main
camera, from that camera's **Post process** component if it has one. The rest of that component, such as its bloom,
shows in the Game view only. When that camera's **Post process** switch is off, the game skips exposure and tone
mapping, and the lit view skips them too. Switch **Match game exposure** off when the game is too dark or too bright to
work in: the view then takes its brightness from a **Render settings** component in the scene, or from the project's
**Post process** settings. The editor remembers your choice.

[Post Process Volumes](post-processing.md#change-the-picture-in-one-area) show in the lit 3D view too, when the Scene
view's own camera is in them. Only the exposure comes from the volumes around the game's camera while **Match game
exposure** is on.

With **Icons** on, an entity with several of these components gets one mark. The editor checks the light,
camera, sound source and particle emitter in that order and draws the first one switched on. If all are off,
it dims the mark of the first one it finds, and its shape if it has one. A Post Process Volume gets a mark when its
entity has none of these, and always shows its shape.

<!-- screenshot: editor-tour/shading-menu: the Shading menu open under its icon, Lit checked; feature_test sample project with scenes/feature_test.scene.json open, 3D view, editing; Midnight theme, 100 % scale -->
![The Shading menu, with Lit checked](images/editor-tour/shading-menu.jxl)

The same Helmet close up, drawn **Lit** and with **Ambient occlusion**:

<!-- screenshot: editor-tour/shading-lit: close-up of the Helmet in the Scene view with Shading on Lit, nothing selected, Icons and Gizmos off; feature_test sample project with scenes/feature_test.scene.json open, 3D view, the camera moved close to the Helmet, editing; Midnight theme, 100 % scale -->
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

At the right end, **Layout** names the layout of the panels you use. Its menu has **Default**, the layouts you saved,
**Save Current Layout...**, and **Reset Layout**, which puts every panel back where it started
([Keep your own layouts](make-it-yours.md#keep-your-own-layouts)):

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

### Play from Here

To try a jump without replaying the level, aim the centre of the Scene view at a walkable floor
with a collider just before the jump. First check who will start there.

1. An active character with an enabled **Character Controller** takes priority. If there are several,
   select just one. In 3D the character turns about its own up axis to face the way you're looking.
   Looking straight down that axis keeps its heading.
2. With no such character, select one active player, such as a ball or a car. It needs an enabled,
   dynamic **Rigid Body**, an enabled solid collider on itself or a child, and no joints. A trigger
   alone won't do. The body keeps its rotation, so point the car where you want it to go first.
3. With neither a character nor a selected dynamic body, the editor lines up the game camera with the view.
   If there's no camera, enable one or choose a player.

In **2D**, the player keeps its depth and facing. With gravity, the editor looks straight down from the
centre at that depth. With zero gravity, the player needs a clear spot at the centre but no floor.

Open [View Options](#view-options) and hover over **Play from Here** to see who will move or why
the command is unavailable. Choose it to start. If the player won't fit, try a more open spot.
If a parent's scale gets in the way, give that parent the same positive scale on X, Y, and Z.

Scripts can move the player immediately, and a ball can roll away. **Stop** restores the scene,
then applies any [changes you pinned](#keeping-values-with-persist). The **Play** button and F5
still start from the edited scene.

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
Pin a script field to keep that value, or pin the script's header to keep its fields and its on/off
switch. On an entity created during Play, any pin keeps the whole entity. On a component added during
Play, any pin keeps the whole component. The menu there says **Pin component**.

Suppose an object has a steering script followed by a movement script. During Play, change
**Speed** on the movement script, pin it, then remove the steering script. The pin follows
the movement script when it moves up. If the game then changes the speed, **Changed by** shows
**game**. At Stop, the steering script returns and the movement
script keeps the pinned speed.

If you remove the pinned script itself, Stop skips its pins and explains why. Reattaching the script
doesn't transfer the pins. If you attach an extra script to an entity that already had scripts at
the start of Play, a pin on the extra script's field has no original to return to and is skipped too.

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
<!-- screenshot: editor-tour/menu-edit: the Edit menu open, pointer on Preferences...; otherwise as editor-tour/menu-file -->
![The Edit menu](images/editor-tour/menu-edit.jxl)
<!-- screenshot: editor-tour/menu-assets: the Assets menu open with its Create submenu showing; otherwise as editor-tour/menu-file -->
![The Assets menu with its Create submenu open](images/editor-tour/menu-assets.jxl)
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

The **X** at the top right of a dialog does what its **Cancel** or **Close** button does. A dialog without an **X**
needs one of its answers first.

**File > Open project...** opens your system's file window, as **Open Project...** on the start screen does. Choose the
project's `.cnjr` file there and it opens, after the editor asked about unsaved changes. When it cannot be opened, a
message says why.

Some path fields have a **...** button at their end: the folder field of a new project, the file field of **Assets >
Import...** and of **Music...** and **Sound...** under **Assets > Create > Audio** (where the dialog offers audio files
first), the import field of the [Assets](#assets) panel, the Export window's **Folder**, and the **Import**
and **Export** rows of the **Themes** panel. It opens your system's file or folder dialog, and the path you choose fills
the field. Nothing else happens until you press the button that goes with the field. Enter does the same while you are
typing in the field, except in the Export window and the Themes panel. You can still type the path instead.

Where something new goes into your project, the dialog asks for a **Location**: a folder under `assets`. Click it to
choose from your folders, with a field to search them and **New Folder** to make one.

If **Assets > Import...** would copy a file over another one, **Replace File** shows the existing asset
and the path of the new file. Choose **Cancel** to go back and pick another folder. Before **Replace** copies
anything, the editor checks both files and the existing asset's `.meta` file again. If something changed or
couldn't be checked, check the paths and try again. If the import is too large to undo, the editor repeats
the checks when you choose **Continue Without Undo**.

> [!NOTE]
> While the system's dialog is open, the editor stands still until you close it: a game in Play mode does not move, and
> the requests of an AI tool wait. The editor does not count that wait against their time limits. On Linux the dialog
> comes from zenity or kdialog: with neither installed, **...** is greyed and its tooltip says to type the path or
> install one. On macOS there is no dialog yet, so **...** is always greyed. Without a dialog, **File > Open
> project...** asks you to type the path of the project. On Wayland your desktop decides where the dialog opens, and it
> can open behind a full-screen editor.

| Menu | Items |
|---|---|
| **File** | **New project...**, **Open project...**, **Recent projects**, **Show Start Screen** (closes the project); **New scene**, **Open scene...**, **Save scene** (Ctrl+S), **Save scene as...**, **Save project** (writes the project's `.cnjr` file); **Export...**; **Quit** |
| **Edit** | **Undo** (Ctrl+Z), **Redo** (Ctrl+Y), **Create Entity**, **Delete Selection** (Del), and [**Preferences...**](make-it-yours.md) |
| **Assets** | **Create** with **Folder...**, **Material...**, **Script...** (see [Your first C# script](first-csharp-script.md)), **UI...** (a new screen, see [Add a Screen](ui-registry.md#add-a-screen)), and **Audio** with **Music...** and **Sound...** ([Music and sounds](#music-and-sounds)); **Import...** (a file and the folder to copy it into, which starts as the one open in the Assets panel); **Compile scripts** |
| **Entity** | **Create Empty** (a root entity), **Create Child** (under the selected entity), and **Shape**, **Light**, **Camera**, **Sprite**, and **Sound**, as in the [Hierarchy](#hierarchy), **Duplicate** (Ctrl+D), **Delete** (Del), **Attach Script...** for selected objects that need the class, **Create Prefab...** for the active object, and **Focus** (F) |
| **Play** | **Play** (F5), **Pause** (F5), **Resume**, **Step**, **Stop** (Shift+F5), and **Release Mouse** (Shift+F1) |
| **Window** | every panel, with a check mark beside the open ones: click one to open or close it; then **Reset layout** |
| **Help** | **About Conjure...** (the version, build, GPU, and AI port), then a line that names the port AI agents use, or says the AI protocol is off |

**Create Prefab...** saves the selected entity and its children as a prefab, suggesting the entity's name and the folder
`prefabs`, and makes the entity the prefab's first instance. It works only while editing.

**Create Child** and **Create Prefab...** act on the entity you selected last. **Attach Script...**,
**Duplicate**, and **Delete** act on the whole selection.

## Undo, saving and unsaved changes

### Undo and redo

Ctrl+Z undoes your last change and Ctrl+Y redoes it, as **Edit > Undo** and **Edit > Redo** do. They work whichever
panel has the focus, but not while a dialog is open and not while the game plays. A drag, in the Scene view or in an
Inspector field, is one step. Selecting and moving the camera are not changes, so they are not undone. While
[Properties](#properties) has the focus, Undo first takes back the import settings you have not applied yet. The same
goes for the lists in [Project Settings](#project-settings).

The [History](#history) panel shows every step and lets you jump to any of them. Opening, creating or closing a scene
clears the history.

By default, the history keeps up to 1,024 steps and up to 4 GiB including the files they need. Older
steps drop out to make room. You can [change both limits](make-it-yours.md#the-undo-history).

#### Changes too large to undo

Large files that you delete or replace wait in the project's `.conjure/undo` folder as long as the editor runs, so Undo
can bring them back. A change that would need more room than the whole history has cannot be undone. The editor does
nothing yet and asks you first. It names the change, how much room it needs, and your limit.

- **Cancel** leaves everything as it was.
- **Change Limit...** opens **Undo History** in **Preferences** when a larger limit would help. Raise **Size** to at
  least the amount shown, then make the change again.
- **Continue**, or **Delete** when you delete something, makes the change. It cannot be undone, and neither can anything
  you did before it, because the history starts again from empty.
- Tick **Don't Ask Again** to make such changes without the question from then on. Deleting something this large still
  asks. To get the question back, open **Edit > Preferences...**, choose **Undo History**, and turn on
  **Warn when Undo isn't possible**.

Importing new files never asks and can always be undone, however large they are.

Files that you delete together are one step, so their sizes count together. When the changes you made to files while
playing need too much room for one step, the History panel shows a step for each of them instead, such as
**File changes during play (2 of 3)**, and the Console says so.

The name of a group also takes up space. If just the name would put a group over the limit, History
uses the first change's shorter name to keep the group in one step. When a group has to split, a step
can appear under its own name if the numbered group name won't fit.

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
- **When you edited the project file,** undoing a change in [Project Settings](project-settings.md#how-the-window-works)
  takes back that change only, and keeps the rest of your edits.
- **Generated UI code is an exception.** Undoing or redoing **Generate UI code** writes the files of that step without
  looking at what you changed in them. When the step also added the UI reference to `Game.csproj` and you changed that
  file since, Undo leaves the whole step alone.
- **Import settings are the other exception.** Undoing a change to them, such as **Change to music**, puts the file's
  old import settings back, whatever you changed in them since.

### Saving a scene

Press Ctrl+S, or choose **File > Save scene**, to save the scene to its file.

A scene made with **New scene** has no file yet, so the first save opens **Save Scene As**. It asks for a **Name** and a
**Location**, a folder in your project, and starts with the scene's name and the folder `scenes`. The editor adds
`.scene.json` for you.

1. Choose **File > New scene**.
2. Press Ctrl+S.
3. Change the **Name** if you like, for example to `level1`.
4. Press **Save**.

<!-- screenshot: editor-tour/save-scene-as: the Save Scene As dialog with "main" typed in Name and the scenes folder in Location; a new project with a new scene made with File > New scene and one entity created, Ctrl+S pressed; Midnight theme, 100 % scale -->
![The Save Scene As dialog with main typed in Name](images/editor-tour/save-scene-as.jxl)

**File > Save scene as...** saves the scene under a new name, which becomes its file from then on.

Scenes can only be saved while editing: stop the game first.

While a scene has unsaved changes, the editor also keeps a copy of it for you, about once a minute and each time you
press Play. Your scene's own file changes only when you save. When the editor or the computer has stopped without
warning, open the project again: the scene comes back with your changes, and **File Recovery** asks what to do.

- **Keep** leaves the recovered scene open with unsaved changes.
- **Save As...** saves the changes in a new file and leaves the old one alone.
- **Discard** removes the copy and returns to the saved scene.
- **Later** returns to the saved scene and offers the copy again next time you open the project.

If the editor cannot open the copy, you can still choose **Later** or **Discard**.

A scene file can hold a rotation Conjure cannot use, all zeros or a value that is not a number, for example after it was
edited by hand or by another tool. Conjure opens the object unrotated and the Console warns, naming the scene, the
object and the rotation it had: `... has an invalid rotation (0, 0, 0, 0) and is now unrotated. Save to keep the fix.`
It names up to ten objects; one more warning counts the rest. The file stays as it was, and the scene does not count as
changed, until you save: press Ctrl+S, and the scene then opens without the warning. A prefab with such a rotation is
fixed the same way when Conjure imports its file.

### Unsaved changes

An orange dot after the scene's name in the Hierarchy marks unsaved changes. Save the scene,
move an object, and press Ctrl+Z. The dot disappears when **Undo** returns to the saved step.
If you undo past that step, **Redo** back to it clears the dot too.

The editor asks before anything throws them away: opening or creating a project, **Show Start Screen**, opening or
creating a scene (the Assets panel's double-click included), **Quit**, and closing the window. The **Unsaved Changes** dialog names
the scene and offers three answers:

- **Save** saves the scene, then carries on. A scene without a file goes through **Save Scene As** first; cancelling
  that cancels what you asked for. If the game is playing, Save stops it first.
- **Don't Save** drops the changes and carries on.
- **Cancel** does nothing.

[Import settings](#import-settings) and project lists that you changed but did not apply are asked about too, when you
leave the project, choose **Quit**, or close the window. **Apply** applies them and carries on, **Discard** drops the
changes, and **Cancel** does nothing. When an import fails, the editor stays open and Properties shows why.

<!-- screenshot: editor-tour/unsaved-changes: the Unsaved Changes dialog asking about the scene feature_test before quitting; feature_test sample project with scenes/feature_test.scene.json open, Helmet moved, then File > Quit chosen; Midnight theme, 100 % scale -->
![The Unsaved Changes dialog asking whether to save the scene before quitting](images/editor-tour/unsaved-changes.jxl)

### Where your files live

Everything you save goes into your project's folder:

| What | Where |
|---|---|
| the project's settings | the project file, named after the project: `My Game.cnjr` |
| scenes | `assets/scenes/`, as `.scene.json` files |
| prefabs | `assets/prefabs/`, as `.prefab.json` files |
| other assets: models, textures, materials, sounds | under `assets/`, in the folders you choose |
| C# scripts | anywhere under `assets/`; new ones go into `assets/scripts/` |
| the C# project your scripts are compiled with | `Game.csproj` |
| Git rules for a new project | `.gitignore` beside the `.cnjr` file (Conjure keeps yours if you have one) |
| what belongs to this computer: the editor's panel layout for this project, your compiled scripts, the files Undo keeps, the copies of [unsaved scenes](#saving-a-scene), and [files the editor kept for you](#files-the-editor-kept-for-you) | `.conjure/` |

Conjure's default Git rules ignore `.conjure/`, `.vs/`, `bin/`, and `obj/` at the project root.
If you use Git, commit `.gitignore`, your `.cnjr` file, `Game.csproj` if present, and the whole `assets/` folder,
including scripts and `.meta` files.

A new project starts with the `assets/scenes`, `assets/prefabs`, and `assets/scripts` folders, and with one scene,
`assets/scenes/main.scene.json`, which opens each time the project opens. To open another one instead, choose it as
**Startup scene** in [Project Settings](#project-settings).

A project from an older version of Conjure keeps its settings in `project.json`. When you open it, the editor asks
before it renames that file to `.cnjr` ([The project file](project-settings.md#the-project-file)).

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
| **Undock** | floats the panel in the centre of the workspace and gives it focus |
| **Show on Play** | brings the panel forward when you press Play (Game only) |
| **Reset layout** | puts every panel back as it started |

<!-- screenshot: editor-tour/floating-panel: the Console panel undocked and floating over the centre of the window; feature_test sample project with scenes/feature_test.scene.json open, Console's tab menu > Undock chosen, then the panel dragged by its title bar to the centre, editing; Midnight theme, 100 % scale -->
![The Console undocked, floating over the centre of the window](images/editor-tour/floating-panel.jxl)

To bring back a panel you closed, choose it from the **Window** menu. **Window > Reset layout**, or **Reset Layout**
in the toolbar's **Layout** menu, puts every panel back where it started.

The editor remembers how you arranged each project's panels, and opens the project that way next time. To use the same
arrangement in other projects, [save it as a layout](make-it-yours.md#keep-your-own-layouts). [Make it
yours](make-it-yours.md) covers your layouts, themes, and the other ways to set up the editor.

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
| W, A, S, D, E, Q | [fly](#moving-the-camera); Shift is faster | Scene view, while you hold the right button |
| F | frame the selection or the whole scene | Scene |
| F | fit the picture or model | focused picture or model tab |
| Enter | apply all changes from the displayed copy when **Apply All** is enabled | Changes |
| Ctrl+C, Ctrl+X, Ctrl+V | [copy, cut, and paste objects](#copy-cut-and-paste-objects) | Hierarchy or Scene, while editing outside a text field |
| Ctrl+D | duplicate the selected entities; in Assets, copy the selected files and folders | anywhere |
| F2 | rename the selected entity, file, or folder | Hierarchy, Scene, Assets |
| Del | delete the selected entities; in Assets, delete the selected file or folder | Hierarchy, Scene, Assets |
| Ctrl+X, Ctrl+V | cut files and folders, and move them to the open folder | Assets |
| Enter | frame the entity (Hierarchy); open the asset (Assets) | Hierarchy, Assets |
| arrow keys | move through the tree; Left and Right collapse and expand | Hierarchy |
| arrow keys | move the selection through the files | Assets |
| Ctrl+F | search messages | Console |
| Shift+right click, Shift+click | copy a value, paste it | Inspector |
| Alt+click | pin or unpin a value | Inspector, while playing or paused |

A dialog keeps the keys that open and close it. Press Ctrl+S, Ctrl+Z, Ctrl+Y, F5, or Shift+F5 again
after it closes to use the editor shortcut. Q, W, E, R, F, and Ctrl+D do nothing while you type in a
field. F and Ctrl+D also leave the keys to your game while you play in the Game panel.

Next: [Your first C# script](first-csharp-script.md) puts a script on an entity and makes it move.
<!-- doc-content:body:end -->
