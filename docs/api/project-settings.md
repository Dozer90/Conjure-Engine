[Create with Conjure](index.md)

# Project Settings
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Your project's settings live in its `.cnjr` file. The **Project Settings** window lets you change them without
opening the file. Choose **Window > Project Settings** to open it, and press Escape to close it.

<!-- screenshot: project-settings/ui-section: the Project Settings window on its UI page, showing Registry with the Generate UI button and its checkbox, Start screen, and Default font; a new project in which an AI agent made the first UI document with ui.create, so Registry and Default font are set, editing; Midnight theme, 100 % scale -->
![The UI page of Project Settings, with the Generate UI button beside the registry](images/project-settings/ui-section.jxl)
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## How the window works

The list at the left names the pages: **Project**, the project itself, then **Window**, **Time**, **Layers**, and
**Extensions**, and under **Modules** a page for each module. The search above the list finds a setting by its name, by
what it does, or by its name in the project file.

- **A change is saved at once.** A text or number field saves when you finish the edit; a check box or a choice
  saves when you click it. Most settings apply when the project opens next, and a row's tooltip says when.
- **Layers and sound groups wait for you.** Their changes gather under **List Changes** until you
  [press **Apply**](#applying-changes-to-the-lists).
- **Undo** puts the setting back. When nothing else changed the project file since, the file is exactly what it was,
  its spacing and line breaks included. When something did, Undo takes back only your change and keeps the rest. If that
  same setting was changed again, Undo leaves it alone and the Console says so.
- **Hover over a row** to read what the setting does: its unit, limits, and default where they matter, and when a change
  takes effect.
- **Right-click a row** and choose **Copy Name in Project File** to copy the setting's exact name, such as
  `window.width`. That is the name to look for in the file, or to give an AI agent.
- **A name too long for its place** ends in `…` after the last character that fits. Rest the pointer on it and the whole
  name shows at once, over the value. You can still click the field under it.
- **A value the project cannot use** is not saved. The row keeps its old value and shows why underneath, in the
  error colour. That includes every value that would stop the project from opening, such as a window **Width** of 0,
  and every audio value that would leave the game without sound, such as a **Sample rate** of 100.
- **Two settings can depend on each other.** **Max frame delta seconds** cannot be shorter than one fixed step, so to
  set **Fixed Hz** below 10, raise **Max frame delta seconds** first.
- **A module that is off says so.** When the project file turns physics, drawing, sound, or scripts off with
  `"enabled": false`, an **Enabled** row stands at the top of that module's page. Turn it on there, and the row goes
  away. A module that is on has no such row: only the file turns it off.
- **Read-only rows** show their value as text, not as a field. The rows under **About This Project** are read only, and
  so are a few lists. A list's tooltip says how to change it. A value too long for its row shows whole when you hover
  over it.

[Exporting](exporting.md#exporting-your-game) uses the settings you see now, including changes you just made or
undid. If you change **Assets root** or any setting under **Modules**, reopen the project before exporting so
the editor can load the new folder or modules. Writing the same folder another way, such as `assets/` for `assets`,
needs no reopen.

To change a read-only list with the project open, send `project.set_settings` from the
**AI Session** panel ([The editor tour](editor-tour.md#ai-session)). It merges just the settings you supply
into the open project and checks them as the window does. A list you send replaces the whole old list.

```text
project.set_settings {"settings": {"modules": {"search_paths": ["modules", "shared"]}}}
```

### The project file

The project file is a JSON text file. A new project's file is named after the project, such as `Grid Sweeper.cnjr`. You
can rename it while the project is closed, as long as the name still ends in `.cnjr`; changing **Name** in the window
does not rename it. Keep one project file in a folder: with two, you have to open the project by choosing a file instead
of the folder.

> [!WARNING]
> Close the project before you edit its file in a text editor. The editor reads the file when the project opens, and
> again when you save a setting, so an outside edit does not show at once. It never writes over one: it keeps the edit
> when you save another setting, and refuses to save a setting that was changed in both places.

Projects from older versions of Conjure have a `project.json` instead. When you open one, the editor asks and then
renames the file; what is in it stays the same. Older editors cannot open the project after that. An exported game still
holds a `project.json`, which belongs to the game.

## Project

| Row | What it is | Editable |
|---|---|---|
| **Name** | the project's name | yes |
| **Version** | your game's version, `0.1.0` in a new project | yes |
| **Startup scene** | the scene that opens with the project and starts your exported game, as a path under the assets folder, such as `scenes/main.scene.json`. Choose it from the list, drop a scene on the row, or type its path | yes |
| **Icon** | the picture on the start screen and in your [exported game](exporting.md#your-games-icon) | yes |
| **Folder** | the project's folder on disk | no |
| **Made with** | the version of Conjure that first saved the file; later versions leave it as it is | no |
| **Assets root** | the folder of your assets, `assets` | no |
| **Cooked root** | the folder of an exported game's pack, `cooked` | no |

### The icon

Use **Choose Picture...** to pick a picture file from your assets. Pictures inside a model
aren't offered. A square picture at least 256 pixels across works best. **Use Conjure Icon**
restores the default.

**Preview** lets you compare **Sharp**, **Rounded**, and **Circular** corners. The shape only
changes the preview. Conjure exports the square picture.

The icon follows its picture. Rename or move the file in the Assets panel, and the setting names the new place. When you
delete the picture, the question lists **Project Settings** among what uses it, and you can choose another picture or
clear the icon there.

## Layers

Use **Layers** to name object layers, name collision layers, and choose which pairs collide.

### Object Layers

Name up to 32 layers, numbered from 0, to sort your objects into groups that your scripts can find. An object's
**Layer** row in the Inspector offers the names.

- **Add** gives the first free number a name. Type over a name to change it.
- **Remove** clears the name and keeps the number, so objects on that layer stay on it.
- `Entity.FindByLayer` finds the objects of a layer by its number.

Object layers have nothing to do with collisions. In the project file they are `layers`.

### Collision Layers

Collision layers decide which bodies hit each other. There can be 32, numbered from 0. Choose one in the **Collision
Layer** row of a rigid body or a character controller. The first, `default` in a new project, always stays, but you can
rename it.

**Collides With** has a checkbox for every pair of layers. The numbers above the columns are the layers' numbers, and
the tooltip of a checkbox names its two layers. Clear a checkbox, and bodies on these two layers pass through each
other. With more layers than fit, **Previous** and **Next** turn the page.

- **Remove** takes a layer away but keeps its number, so the other layers keep theirs. Its row then says **Missing**,
  and **Restore** brings it back. Until then, bodies on it collide as those on the first layer do.
- Changes take effect at the next Play.
- In a script, `Physics.Layer("enemies")` gives the mask of a layer for a ray cast or an overlap test, and
  `Physics.LayersCollide` tells whether two layers collide.

In the project file they are `extensions.physics_layers`.

## Sound Groups

A sound group sets the volume of many sounds together, such as all music or all effects. Choose one in the **Sound
Group** row of an audio source. The groups are at the end of the **Audio** page. **Master** is the root, which every
sound ends in, and it is always there. You can add 31 groups:

| Row | What it is |
|---|---|
| **Name** | the group's name. Each name is used once, and **Master** is taken |
| **Parent** | the group it plays through, **Master** at first. Groups can be eight levels deep |
| **Volume** | from 0, silent, to 2, twice as loud |

- **Remove** hands the groups inside a group to its own parent. Sounds of the removed group play through **Master**.
- **An audio source remembers its group by name.** After you rename a group, choose it again on the sources that use it,
  or they play through **Master**.
- Changes take effect at the next Play.
- In a script, `Audio.SetGroupGain("music", 0.5f)` changes a group's volume while the game runs, and
  `Audio.GetGroupGain` reads it.

In the project file they are `audio.groups`.

### Applying changes to the lists

Changes to the three lists wait together in a **List Changes** section at the end of the page, which shows only while
there are some:

- **Apply** saves them. When a scene or a script may still use a layer or a group you removed or renamed, it first says
  what would change and asks.
- **Undo** takes back the last change, and so does Ctrl+Z while the window has the focus.
- **Revert** drops them all.

If another editor is saving the project, let it finish and press **Apply** again. If both editors
changed the same list, Conjure refuses to save your edit. Reopen the project to see the saved list,
then make your edit again.

You cannot change the lists while the game plays. When you quit or open another project while changes still wait, the
editor asks what to do with them.

## Modules

The **All Modules** page says where the project's modules come from:

| Row | What it is | Editable |
|---|---|---|
| **Search paths** | the folders searched for modules, `modules` at first | no |
| **Engine plugins** | also loads the plugins that come with Conjure | yes |
| **Required** | the modules that must load, by name | no |

## Window

The window of your game when it runs on its own, after [Exporting](exporting.md). All of these but **Aspect ratio** also
apply to the editor's own window the next time the project opens, **Fullscreen** included. **Aspect ratio** shapes the
picture in the editor's Game panel instead.

| Row | What it is | At first |
|---|---|---|
| **Title** | the window's title; clear it to use the project's name again | the project's name |
| **Width**, **Height** | the window's size, in pixels on a screen at 100 % scale | 1600 by 900 |
| **Fullscreen** | fills the screen | off |
| **Resizable** | the player can resize the window | on |
| **Vsync** | waits for the screen between frames | on |
| **Aspect ratio** | the shape of the game's picture in the window | **Fill the window** |

### Aspect ratio

With **Fill the window** the picture is as large as the window, whatever shape a player gives it. A wide window then
shows more at the sides than a narrow one.

Choose a ratio, such as **16:9**, when every player should see the same part of your game. The picture is then the
largest one of that shape that fits, in the middle of the window, with black bars beside it or above and below it.
**9:16** and **3:4** are upright, taller than they are wide. The [Game panel](editor-tour.md#game) applies the
ratio inside the screen you preview. It changes as soon as you choose another ratio, even while the game runs.
In the **Scene** view, the dashed frame of a 2D game camera takes the ratio's shape too.

Choosing a ratio does not change **Width** and **Height**. With **4:3** in a window of 1600 x 900, the game starts with
bars at the sides; set a size of the same shape, such as 1200 x 900, to start without them.

Your scripts and your game's UI know only the picture:

- `Screen.Width` and `Screen.Height` are the size of the picture without the bars.
- `Input.MousePosition` is measured from the picture's top left corner. `Input.MouseScreenPosition` is the same
  point in pixels. Over a bar it lies outside the screen: below 0, or at or past `Screen.Width` or `Screen.Height`.
- A click or a turn of the wheel over a bar does nothing in the game. While your game hides and holds the pointer, as
  a game you look around in with the mouse does, every click counts.

For a ratio that is not in the list, set `aspect_ratio` in the `window` section of the project file to two whole
numbers from 1 to 10000 with a colon between them, such as `"5:4"`. The row then shows that ratio.

A project whose `aspect_ratio` cannot be read does not open, and the error names the setting. While the project is
open, the `project.set_settings` command checks the value first and refuses a wrong one.

## Time

| Row | What it is | At first |
|---|---|---|
| **Fixed Hz** | fixed steps a second, for physics and `OnFixedUpdate` | 60 |
| **Max frame delta seconds** | the longest a frame may count as, so one slow frame does not jump the game far ahead | 0.1 |
| **Max fixed steps per frame** | the most fixed steps one frame runs | 8 |
| **Time scale** | how fast the game's time runs; scripts can change it with `Time.TimeScale` | 1 |
| **Forced frame delta seconds** | above 0, every frame counts as exactly this long, whatever the clock says | 0 |
| **Interpolate physics** | draws bodies that physics moves smoothly between fixed steps | on |

## Physics

| Row | What it is | At first |
|---|---|---|
| **Gravity** | the pull on every body, in metres a second squared | 0, -9.81, 0 |
| **Max bodies** | the most bodies physics holds | 65536 |

Any other physics setting your project file holds has a row here too.

A physics warning in the Console can ask you to raise a setting that a new project leaves out. Add its key to the
`physics` section of the project file, and it gets a row here too. The warning may spell the setting as the engine does
inside, such as `maxBodyPairs` for `max_body_pairs`. These are three of them:

| Key | What it is | At first |
|---|---|---|
| `temp_allocator_bytes` | the scratch memory one fixed step of physics works in; a step that needs more takes it from the system, more slowly, and the warning says how much it used | 33554432 (32 MiB) |
| `max_body_pairs` | the pairs of bodies physics keeps close track of at once; when more pairs touch than this, the events of some come late | 65536 |
| `max_contact_events_per_step` | the most contact events one fixed step reports; past it, stay events give way first, and an enter or exit that finds no room comes a step later | 16384 |

## Rendering

The page holds four groups, **Post Process**, **Shadows**, **Ambient Occlusion**, and **Anti-Aliasing**, with a row for
every setting of each. They are the scene's rendering settings where a camera sets none of its own. A row shows the
value in effect, and its tooltip gives the engine's default while your file does not set the value. Unlike the rest of
the window, these apply at once: the Scene view and the Game panel change as you edit.

The graphics backend and the GPU validation of the editor are your computer's own. Choose them on the **Graphics** page
of **Edit > Preferences...**.

- Right-click a row your file sets and choose **Use engine default** to take the value out of the file.
- **Exposure compensation** makes the picture brighter above 0 and darker below it: 1 doubles the brightness and -1
  halves it. With automatic exposure, the lowest and highest exposure value still limit the brightness.
- **MSAA** is a choice of **Off**, **2x**, **4x**, and **8x**. Counts your computer cannot draw are greyed,
  and the row's tooltip says that you can still set them in the project file for computers that can.
- **FXAA subpixel** shows only while the post filter is FXAA, or while your file sets it.
- A value in your file that the renderer cannot use is shown under its row, or under its group, until you fix it.

## Audio

| Row | What it is | At first |
|---|---|---|
| **Backend** | **Auto**, **miniaudio**, or **Null device** (plays nothing) | **Auto** |
| **Sample rate** | samples a second, from 8000 to 192000 | 48000 Hz |
| **Device** | the sound device by name; empty for the system's default | empty |
| **Master gain** | the volume of everything, from 0 to 2 | 1 |
| **Doppler factor** | how much a 3D sound rises in pitch as it approaches and falls as it moves away. Use 1 for the natural shift or 0 to turn it off; 10 is the most | 0 |
| **Speed of sound** | how fast sound travels. With Doppler on, a lower speed makes the pitch change more noticeable | 343 m/s |

These settings take effect when the project opens next. The groups that sounds play through are in
[Sound Groups](#sound-groups).

To hear **Doppler factor**, try moving a car with a looping engine sound past a camera with a listener. Moving the
listener towards the car also raises the pitch. A jump faster than 343 metres per second counts as a teleport and adds
no pitch change.

Streamed music keeps playing while the game loads, though starting a clip or jumping to another point
in it can still wait for the load to finish.

**If the game goes quiet**, check the listeners in your scene. The game uses the first active, enabled listener on
an enabled object whose parents are also on. A scene with listeners that are **all off** is silent, including
music. Sounds already playing fade out briefly. Turn one listener back on to hear the game again.
A scene with **no listener** keeps the previous listening position and volume, or uses the origin and
normal volume if you have never set them.

Switching off an object also stops its audio sources and those of its children. You can switch off a
single source instead. When it comes back on, **Play on start** starts the clip from the beginning.
For other sources, call `Play()` again.

While your game runs, a change of the master volume or of a group's volume glides over 5 milliseconds, so moving a
volume slider does not click. Pausing a sound fades it out over 5 milliseconds and resuming fades it back in. A
sound that has not played yet starts at full level. With **Device** empty, the sound moves along when the player's
default output changes, such as when they plug in headphones, and the game keeps running meanwhile. With no output
left, the game goes on without sound, and the sound returns within a few seconds of one appearing.

## Assets

| Row | What it is | At first |
|---|---|---|
| **Hot reload** | imports changed assets while the project is open. Reopen the project after changing this switch. Scripts have their own [Hot reload](#scripting) switch. | on |
| **Always Export** | files to pack even if the export cannot tell which ones a script will load ([Exporting](exporting.md#always-export-and-other-content)) | none |

Choose **Add Files...** beside **Always Export**. In **Include Files**, tick the files you want or tick a
folder to select all the files it offers, including those in its subfolders. Untick any exceptions, then choose
**Add to Always Export**. The list skips files already on it. One **Undo** reverses the whole addition.

The list saves the files in the folder now. If you put another file there later, add it to the list separately.

Each file has a row, **Asset 1**, **Asset 2**, and so on. You can also choose a file in the empty **Add asset**
row, drop it there, or type its path. Click the bin (**Remove From List**) to take a file off the list.
The file stays in your project. Right-click a row for **Move up**, **Move down**, and **Remove**.

Each entry is a full asset path such as `assets://...` or `engine://...`. A path that names no asset is marked as
missing, and the export warns about it. If you write the list in the project file yourself, as `assets.always_include`,
note that the project does not open when an entry is written in any other way; the message says which one is wrong.

## Scripting

| Row | What it is | At first |
|---|---|---|
| **Required** | with it on, a game that finds no .NET runtime does not start; with it off, it starts without its scripts | on |
| **Assembly** | the compiled scripts that a game loads when it runs straight from the project folder, without an export; a path in that folder. The editor doesn't use it: it loads its own build of the scripts in your assets. An export points it at its own copy | |
| **Hot reload** | compiles and loads saved scripts while you edit. Turn it off to choose when to [compile your scripts](first-csharp-script.md#compile-your-scripts). **Compile scripts** and **Play** still work. | on |
| **Export mode** | **Framework-dependent**: the exported game uses the .NET runtime installed on the player's computer. **Self-contained**: it would carry its own, which the installed editor cannot export ([Exporting](exporting.md#when-an-export-fails)) | **Framework-dependent** |
| **Debug symbols** | ships your scripts' `.pdb` files with an export | off |

## UI

The settings of your game's UI.

| Row | Key in the project file | What it is |
|---|---|---|
| **Registry** | `ui.registry` | the UI registry your game's UI starts from, such as `assets://ui/project.uiregistry.json`; empty for a game without UI ([UI registry](ui-registry.md)) |
| **Start screen** | `startScreen` in the registry | the screen your game shows before its first script runs; **None** at first ([The Start Screen](ui-registry.md#the-start-screen)) |
| **Default font** | `ui.default_font` | the font document a label without a font of its own uses, such as `engine://fonts/inter/inter.font.json`; empty for none ([Fonts](fonts.md#text-with-no-font)) |
| **Engine font fallback** | `ui.engine_font_fallback` | with it on, the engine font, Inter, draws the characters that a label's own fonts lack; off at first ([Fonts](fonts.md#the-engine-font-as-a-fallback-for-every-font)) |
| **Scale policy** | `ui.scale_policy` | how lengths adapt to the game picture |
| **Reference size** | `ui.reference_size` | width and height in order, each from 1 to 16,384, initially 1920 and 1080 |
| **Text memory** | `ui.text.dynamic_pool_pages` | under **Advanced**: the memory for letters drawn while the game runs, 4 MB at first. The file counts it in pages, four to a megabyte: 16 at first, from 1 to 16383 ([Fonts](fonts.md#text-settings)) |
| **New characters per frame** | `ui.text.rasterise_per_frame` | under **Advanced**: how many new letters one frame draws, 256 at first and at least 1 ([Fonts](fonts.md#text-settings)) |

**Generate UI**, beside **Registry**, writes the C# names your scripts use for these screens, and the checkbox under it
compiles your scripts afterwards ([Generating the code](generated-ui-code.md#generating-the-code)).

**Registry** must name a file ending in `.uiregistry.json` and **Default font** one ending in `.font.json`, as an asset
path such as `assets://...` or `engine://...`. The window refuses any other value. It does not check that the file
exists: a document you deleted does not stop the project from opening. Play reports a registry that names no asset,
and an export refuses both settings when they name none ([Exporting](exporting.md#what-goes-into-the-pack)).

**Scale policy** has three choices. **Fit Width and Height** (`match_min`), the default, fits the whole reference size
inside the picture. **Match Height** (`match_height`) uses the ratio of the picture height to the reference height.
**Screen's Scale** (`physical`) uses the screen's scale and ignores the reference size.
See [Sizes On Any Screen](ui-elements.md#sizes-on-any-screen) for examples.

The registry, font, fallback, and scale settings apply the next time you press Play. The two text budgets apply
the next time the project opens.

Making your project's first screen, with **Assets** > **Create** > **UI...** or through an AI agent, fills in **Registry** and, if it was empty, **Default
font** ([Authoring UI with an agent](authoring-ui-with-an-agent.md)).

## Extensions

The sections that modules keep in the project file for themselves, shown read only. A project without any shows
**None**.
<!-- doc-content:body:end -->
