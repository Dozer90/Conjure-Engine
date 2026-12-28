[Create with Conjure](index.md)

# Start here
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
This page is for anyone new to Conjure. It tells you what Conjure is, what your computer needs and how to get it.
Then it walks you through your first project: a scene with a camera and a picture, played, stopped and saved, in
about ten minutes.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## What Conjure is

Conjure is a game engine for 2D and 3D games. You build your game in the Conjure editor: you lay out scenes, give the
things in them their parts, and press Play to try the game straight away. You write how the game behaves in C#
scripts. When the game is finished, the editor exports it, and the exported game runs on its own, without the editor.

This set of pages, Create with Conjure, is for people who make games. It speaks in the editor's terms (menus, panels,
the viewport, the toolbar) and in C#, and it never asks you to open the engine's source code. If you want to change
the engine itself, which is written in C++, read [Learn the Source](../handbook/index.md) instead.

## What you need

| You need | Details |
|---|---|
| Windows or Linux | On Windows the editor draws with Direct3D 12. On Linux it draws with Vulkan 1.3. |
| A graphics card | On Windows, one that runs Direct3D 12 at feature level 11.0 or higher. On Linux, one with a Vulkan 1.3 driver. |
| The .NET 10 SDK | Version 10.0.100 or later, from Microsoft's .NET download page. It builds your C# scripts and brings the .NET runtime that runs them. |

> [!NOTE]
> Conjure is also meant to run on macOS, drawing with Vulkan 1.3 through MoltenVK, but no Mac builds or tests it at
> the moment.

## Getting Conjure

There is no ready-made download of Conjure yet. You build it from its source code, which gives you the editor,
`conjure_editor`. [Setup and First Run](../handbook/getting-started/setup-and-first-run.md) in Learn the Source shows
you how.

## Your first project in ten minutes

You will make a project, give its first scene a camera and a picture, move the camera with the gizmo, play the scene
and save it. Have one picture file of your own ready: a PNG, JPEG, TGA, BMP or JPEG XL image.

> [!TIP]
> Wherever the editor asks for a file or a folder, press **...** to pick it, or type its full path. A path that
> your file manager copied with quotes around it works too.

### Start the editor

1. Run `conjure_editor` (`conjure_editor.exe` on Windows) from the `bin` folder of your build.
2. The editor opens on its start screen. It shows the version at the top, then **Open a project**, **New project**
   and **Recent projects**. The recent list is empty the first time.

<!-- screenshot: start-here/start-screen: the start screen on a first run, the Recent projects list empty, with New project filled in (Name "My Game", Folder a full path); Midnight theme, 100 % scale -->

### Create a project

1. Under **New project**, type a **Name**, for example `My Game`.
2. In **Folder**, type or paste the full path of a folder that already exists, such as your Documents folder. The
   project gets a folder of its own, named after it, inside that one.
3. Select **Create**.

The editor makes the project's folder and opens it. The folder holds `project.json`, the project's own settings, an
`assets` folder for your scenes, pictures, models, C# scripts and other assets.

A project that the editor has just made in a new folder is trusted at once, so nothing is asked. When you open a
project that came from somewhere else, or create one in a folder that already existed, the editor first asks **Trust
this project?**. Opening a project runs code from its folder with your rights on this computer, such as its C#
scripts, so:

- Select **Open in Safe Mode** to look around first. The project opens with its scripts and modules off. You can look at
  the scenes, change them, and save, but you can't play or export the game. A line under the toolbar says so. When you
  know that the project is safe, select **Trust and Reload** there.
- Select **Trust and Open** only when you know where the project came from. Pressing Enter does not choose it: you
  have to click it.
- Select **Cancel** to close the question without opening anything.

Normally the editor remembers that you trust that folder, so it asks only until then.

<!-- screenshot: start-here/trust-question: the Trust this project? dialog over the start screen, asking about a project folder copied from elsewhere; Midnight theme, 100 % scale -->

> [!NOTE]
> Once a project is open, **File > New project...** and **File > Open project...** do the same as the start screen,
> and **File > Recent projects** lists the projects you opened before.

### Look at the new project

The editor now shows its workspace: the menu bar and the toolbar at the top, the **Hierarchy** on the left, the
**Scene** and **Game** views in the middle, the **Inspector** on the right, and **Assets** and **Console** along the
bottom. [The editor tour](editor-tour.md) explains each of them.

A new project has no scene yet. The Hierarchy says **No scene open**, the Scene view says **No scene is open**, and
the **Entity** and **Play** menus are greyed out.

<!-- screenshot: start-here/no-scene: the workspace right after "My Game" opened for the first time, in the default layout, the Hierarchy saying "No scene open" and the Scene view "No scene is open"; Midnight theme, 100 % scale -->

1. Choose **File > New scene**.

The new scene is called Untitled, and it is empty: no entities, no camera and no light. The menu bar names the
project and the scene, `My Game / Untitled`. The Scene view shows an empty grid on the ground, seen from the editor's
own camera, which belongs to the editor and not to your game. The **Game** tab shows what your game's camera sees.
For now it says **No camera shows the game: give an enabled entity a camera component**.

To look around the Scene view, drag with the right mouse button to swing the view around the point it looks at, drag
with the middle button to move it sideways, and turn the mouse wheel to zoom. With the pointer over the view, press F
to frame the selected entity.

<!-- screenshot: start-here/new-scene: after File > New scene in "My Game": the title area reading "My Game / Untitled", the Hierarchy showing the empty Untitled scene, the Scene view showing only the grid, nothing selected; Midnight theme, 100 % scale -->

### Add a camera

Everything in a scene is an entity: a named thing with a position, a rotation and a scale, its **Transform**. You
give an entity a job by adding components to it. The **Entity** menu makes empty entities, and the Inspector adds
their components.

1. Choose **Entity > Create empty**. An entity called Entity appears in the Hierarchy, at the centre of the scene.
2. Click it in the Hierarchy to select it. The Inspector shows its name and its **Transform**.
3. Click the name at the top of the Inspector, type `Camera` and press Enter. You can also press F2 in the Hierarchy
   to rename the selected entity.
4. At the bottom of the Inspector, select **Add component**, type `camera` in the filter and choose **Camera**.

The Hierarchy now shows a camera icon beside Camera, and the Game tab shows the camera's view instead of its message.
The view is still empty: there is nothing in front of the camera yet.

<!-- screenshot: start-here/add-component: the entity "Camera" selected, the Inspector showing its name and Transform, and the Add component menu open with "camera" typed in its filter; Midnight theme, 100 % scale -->

### Add a picture

The editor has no ready-made shapes, such as a cube, so the quickest thing to put on screen is a sprite: a flat
picture standing in the scene.

1. Choose **Assets > Import...**. In **File**, paste the full path of your picture, leave **Into** empty and select
   **Import**. The editor copies the picture into the project's `assets` folder, and the **Assets** panel lists it as
   a Texture.
2. Choose **Entity > Create empty**, select the new entity and name it `Picture`, as you did for the camera.
3. Select **Add component** and choose **Sprite**.
4. Drag the picture's row from the Assets panel onto the **Texture** field in the Sprite section, which says **None**.
   The field gets an outline while the picture is over it, and shows the picture's name once you let go.

The picture appears in the Scene view as a square one unit across, standing at the centre of the scene. Change the
sprite's **Size** if your picture is not square.

<!-- screenshot: start-here/drag-picture: the entity "Picture" selected, picture.png dragged from its row in the Assets panel onto the Sprite section's Texture field, which is outlined, the file's name at the pointer; Midnight theme, 100 % scale -->
<!-- screenshot: start-here/sprite-texture: the entity "Picture" selected, the Inspector's Sprite section with Texture showing picture.png, the Scene view showing the picture at the centre of the grid; Midnight theme, 100 % scale -->

Every other component is added the same way. **Add component** lists all of them, such as **Light**, **Rigid body**
and **Audio source**.

### Move the camera with the gizmo

The camera and the picture both stand at the centre of the scene, so the camera cannot see the picture. A camera
looks along its blue Z axis, towards minus Z, so move the camera back along that axis.

1. Select **Camera** in the Hierarchy. The Move gizmo appears on it in the Scene view: three arrows, red for X, green
   for Y and blue for Z. **Move** is the default tool, at the left of the toolbar beside **Select**, **Rotate** and
   **Scale**. With the pointer over the Scene view, the keys Q, W, E and R pick the four tools.
2. Drag the blue arrow the way it points, until the **Position** of the camera's Transform shows a Z of about 3 in the
   Inspector. You can also type 3 into that field.
3. Select the **Game** tab, next to the **Scene** tab. The picture sits in the middle of the camera's view.

If you move something by mistake, **Edit > Undo** (Ctrl+Z) puts it back.

<!-- screenshot: start-here/move-gizmo: the Scene tab in front, "Camera" selected with the Move tool, its gizmo arrows showing, the Inspector's Transform Position reading 0, 0, 3; Midnight theme, 100 % scale -->
<!-- screenshot: start-here/game-view: the Game tab in front while editing, showing the picture in the middle of the camera's view; Midnight theme, 100 % scale -->

### Play and stop

1. Select **Play** in the middle of the toolbar, or press F5. While the game runs, a coloured outline frames the Scene
   and Game views, the Play button turns into **Pause**, and **Stop** and **Step** become usable.
2. Nothing moves, because no entity has a script yet. To see what Stop does, select the **Scene** tab, select
   **Picture** and drag one of its gizmo arrows. The Hierarchy marks Picture with a dot: changed in play, not kept.
3. Select **Stop**, or press Shift+F5. The picture jumps back to where it was when you pressed Play.

What Play changes, and what Stop puts back:

- Play runs the scene as your game: its scripts, its physics, its sound and its time.
- While the game runs, everything you change in the scene is temporary. Undo, Redo and saving the scene are greyed
  out until you stop.
- Stop puts the scene back as it was when you pressed Play, with the same entities selected.
- To keep a change made in play, pin it: while playing, point at a value in the Inspector and click the pin that
  appears at its left. Each component's header and the entity's name have a pin too, which keep all of it. The
  **Persist** panel lists what is pinned. Stop keeps pinned values.
- Changes to the project's files are not undone by Stop. An asset you import while playing stays imported.

<!-- screenshot: start-here/playing: playing, the Scene tab in front, "Picture" selected and moved up along Y with the gizmo, the play outline round the view, the Hierarchy's dot beside Picture, the toolbar showing Pause, Stop and Step; Midnight theme, 100 % scale -->

### Save the scene

1. Press Ctrl+S, or choose **File > Save scene**. The new scene has no file yet, so the editor asks for one in **Save
   scene as**.
2. **Path** reads `scenes/Untitled`. Change it to `scenes/main` and select **Save**.

The editor saves the scene as `assets/scenes/main.scene.json` in your project folder, and the menu bar now names it
`main.scene.json`. A dot after the scene's name in the menu bar means it has unsaved changes. The save clears it, and
while it shows, the editor asks before you quit or open another scene.

Next time, open the project from **Recent projects** on the start screen. Then open the scene with **File > Open
scene...**, or double-click it in the Assets panel.

<!-- screenshot: start-here/save-scene-as: the Save scene as dialog with Path set to "scenes/main", the scene still Untitled behind it; Midnight theme, 100 % scale -->

## Where to go next

- [The editor tour](editor-tour.md): every panel, the toolbar and the menus, and what each one is for.
- [Your first C# script](first-csharp-script.md): give an entity a script, so that something moves when you press
  Play.
- [Make it yours](make-it-yours.md): themes, the layout and the settings you can change.
<!-- doc-content:body:end -->
