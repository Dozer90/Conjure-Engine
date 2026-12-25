[Create with Conjure](index.md)

# Project settings
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Your project's settings live in its `project.json` file. The **Project settings** panel shows every one of them and
lets you change most of them without opening the file. It sits behind the Inspector in the right column; choose
**Window > Project settings** if you closed it.

<!-- screenshot: project-settings/ui-section: the Project settings panel scrolled to its UI section, open, showing the Registry, Default font and Text rows; a new project in which an AI agent made the first UI document with ui.create, so Registry and Default font are set, editing; Midnight theme, 100 % scale -->
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## How the panel works

The panel is a list of sections. The first, **Project**, is the project itself. Then come one section for each group of
settings in `project.json`, in the file's order, and one for your scene's layer names. Click a section's header to open
or close it.

- **A change is saved at once.** A text or number field saves when you finish the edit; a check box or a choice
  saves when you click it. The note at the top of the panel says so: "Saved to
  project.json at once; most settings apply when the project opens next."
- **Undo** restores your previous settings. When `project.json` used the current format and matched the
  settings in the editor before the change, Undo restores the file byte for byte, including its spacing and
  line breaks. Undo always rewrites the whole file, so it also undoes edits made to `project.json` in a text
  editor after the change.
- **Hover over a row** to read what the setting does: its unit, limits and default where they matter, and when a change
  takes effect.
- **Right-click a row** and choose **Copy name in project.json** to copy the setting's exact name, such as
  `window.width`. That is the name to look for in the file, or to give an AI agent.
- **A name too long for its place** ends in `…` after a whole word. Rest the pointer on it and the whole name shows at
  once, over the value. You can still click the field under it. To give all names of a section more room, drag the
  line between the names and the values.
- **A value the project cannot use** is not saved. The row keeps its old value and shows why underneath, in the
  error colour. That includes every value that would stop the project from opening, such as a window **Width** of 0,
  and every audio value that would leave the game without sound, such as a **Sample rate** of 100.
- **Two settings can depend on each other.** **Max frame delta seconds** cannot be shorter than one fixed step, so to
  set **Fixed Hz** below 10, raise **Max frame delta seconds** first.
- **Read-only rows** show their value as faint text, not as a field. Lists and settings with settings inside them,
  apart from **Gravity**, are read only, and so are a few rows of the Project section. A list's tooltip says how to
  change it. A value too long for its row shows whole when you hover over it.

[Exporting](exporting.md#exporting-your-game) uses the settings you see now, including changes you just made or
undid. If you change **Assets root** or any setting under **Modules**, reopen the project before exporting so
the editor can load the new folder or modules. Writing the same folder another way, such as `assets/` for `assets`,
needs no reopen.

> [!WARNING]
> Close the project before editing `project.json` in a text editor. Saving a setting or the project rewrites the whole
> file and can overwrite outside edits, and so can Undo, even of a change made before your edit. If the editor could not
> read the old file, found different settings in it, or found the old `rendering.anti_aliasing` setting, Undo writes the
> editor's previous settings in its usual format. That can include default values you left out.

To change a read-only row with the project open, send `project.set_settings` from the
**AI session** panel ([The editor tour](editor-tour.md#ai-session)). It merges just the settings you supply
into the open project and checks them as the panel does.

```text
project.set_settings {"settings": {"ui": {"text": {"dynamic_pool_pages": 32}}}}
```

## Project

| Row | What it is | Editable |
|---|---|---|
| **Folder** | the project's folder on disk | no |
| **Schema version** | the version of the `project.json` layout | no |
| **Name** | the project's name | yes |
| **Version** | your game's version, `0.1.0` in a new project | yes |
| **Engine version** | the version of Conjure that first saved the file; later versions leave it as it is | no |
| **Assets root** | the folder of your assets, `assets` | no |
| **Cooked root** | the folder of an exported game's pack, `cooked` | no |
| **Startup scene** | the scene that opens with the project and starts your exported game, as a path under the assets folder, such as `scenes/main.scene.json` | yes |
| **Cooked** | **Yes** only in an exported game | no |

## Modules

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
| **Title** | the window's title | `Conjure` |
| **Width**, **Height** | the window's size in pixels | 1600 by 900 |
| **Fullscreen** | fills the screen | off |
| **Resizable** | the player can resize the window | on |
| **Vsync** | waits for the screen between frames | on |
| **Aspect ratio** | the shape of the game's picture in the window | **Fill the window** |

### Aspect ratio

With **Fill the window** the picture is as large as the window, whatever shape a player gives it. A wide window then
shows more at the sides than a narrow one.

Choose a ratio, such as **16:9**, when every player should see the same part of your game. The picture is then the
largest one of that shape that fits, in the middle of the window, with black bars beside it or above and below it.
**9:16** and **3:4** are upright, taller than they are wide. The Game panel shows the same picture with the same
bars, and changes as soon as you choose another ratio, also while the game runs. In the **Scene** view, the dashed
frame of a 2D game camera takes the ratio's shape too.

Choosing a ratio does not change **Width** and **Height**. With **4:3** in a window of 1600 x 900, the game starts with
bars at the sides; set a size of the same shape, such as 1200 x 900, to start without them.

Your scripts and your game's UI know only the picture:

- `Screen.Width` and `Screen.Height` are the size of the picture without the bars.
- `Input.MousePosition` is measured from the picture's top left corner. `Input.MouseScreenPosition` is the same
  point in pixels. Over a bar it lies outside the screen: below 0, or at or past `Screen.Width` or `Screen.Height`.
- A click or a turn of the wheel over a bar does nothing in the game. While your game hides and holds the pointer, as
  a game you look around in with the mouse does, every click counts.

For a ratio that is not in the list, set `aspect_ratio` in the `window` section of `project.json` to two whole numbers
from 1 to 10000 with a colon between them, such as `"5:4"`. The row then shows that ratio.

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
| **Enabled** | runs physics | on |
| **Gravity** | the pull on every body, in metres a second squared | 0, -9.81, 0 |
| **Max bodies** | the most bodies physics holds | 65536 |

Any other physics setting your `project.json` holds has a row here too.

A physics warning in the Console can ask you to raise one of three settings that a new project leaves out. Add the key
to the `physics` section of `project.json`, and it gets a row here too. The warning may spell the setting as the engine
does inside: `tempAllocatorBytes`, `maxBodyPairs` or `maxContactEventsPerStep`.

| Key | What it is | At first |
|---|---|---|
| `temp_allocator_bytes` | the scratch memory one fixed step of physics works in; a step that needs more takes it from the system, more slowly, and the warning says how much it used | 33554432 (32 MiB) |
| `max_body_pairs` | the pairs of bodies physics keeps close track of at once; when more pairs touch than this, the events of some come late | 65536 |
| `max_contact_events_per_step` | the most contact events one fixed step reports; past it, stay events give way first, and an enter or exit that finds no room comes a step later | 16384 |

## Rendering

| Row | What it is | At first |
|---|---|---|
| **Enabled** | draws your exported game; with it off, the exported game shows no picture. The editor always draws, whatever you choose here | on |
| **Backend** | the graphics backend of the game and the editor: **Auto**, **D3D12** or **Vulkan** | **Auto** |
| **GPU validation** | checks the drawing for mistakes and reports them in the Console: **Off**, **Debug layer** (slower) or **GPU based** (much slower); an exported game always has it off | **Off** |

Under them, the **Defaults** group holds four groups, **Post process**, **Shadows**, **Ambient occlusion** and
**Anti-aliasing**, with a row for every setting of each. They are the scene's rendering settings where a camera sets
none of its own. A row shows the value in effect, and its tooltip gives the engine's default while your file does not
set the value. Unlike the rest of the panel, these apply at once: the Scene view and the Game panel change as you
edit.

- Right-click a row your file sets and choose **Use engine default** to take the value out of the file.
- **Exposure compensation** makes the picture brighter above 0 and darker below it: 1 doubles the brightness and -1
  halves it. With automatic exposure, the lowest and highest exposure value still limit the brightness.
- **MSAA sample count** is a choice of **Off**, **2x**, **4x** and **8x**. Counts your computer cannot draw are greyed,
  and the row's tooltip says that you can still set them in `project.json` for computers that can.
- **FXAA subpixel** shows only while the post filter is FXAA, or while your file sets it.
- A value in your file that the renderer cannot use is shown under its row, or under its group, until you fix it.

## Audio

| Row | What it is | At first |
|---|---|---|
| **Enabled** | plays sound | on |
| **Backend** | **Auto**, **miniaudio** or **Null device** (plays nothing) | **Auto** |
| **Sample rate** | samples a second | 48000 Hz |
| **Device** | the sound device by name; empty for the system's default | empty |
| **Master gain** | the volume of everything | 1 |
| **Doppler factor** | how much a 3D sound rises in pitch as it approaches and falls as it moves away. Use 1 for the natural shift or 0 to turn it off | 0 |
| **Speed of sound** | how fast sound travels. With Doppler on, a lower speed makes the pitch change more noticeable | 343 m/s |
| **Groups** | the mixing groups, each with its name, parent and gain; read only | none |

Reopen the project for changes to **Doppler factor** and **Speed of sound** to take effect. Try moving a
car with a looping engine sound past a camera with a listener. Moving the listener towards the car also
raises the pitch. A jump faster than 343 metres per second counts as a teleport and adds no pitch change.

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
| **Hot reload** | imports a file again when it changes on disk, while the project is open | on |
| **Always include** | the assets that every export packs, because the export cannot find them by itself ([Exporting](exporting.md#what-goes-into-the-pack)) | none |

**Always include** is shown read only. Close the project and list the asset paths in `project.json`, or ask an AI agent
to change the setting:

```json
"assets": {
  "always_include": ["assets://scenes/bonus.scene.json"]
}
```

Each entry is a full asset path such as `assets://...` or `engine://...`. The project does not open when an entry is
written in any other way, and the message says which one is wrong. A path that names no asset does not stop it: the
export warns about that one.

## Scripting

| Row | What it is | At first |
|---|---|---|
| **Enabled** | runs your C# scripts | on |
| **Required** | with it on, a game that finds no .NET runtime does not start; with it off, it starts without its scripts | on |
| **Assembly** | the compiled scripts that a game loads when it runs straight from the project folder, without an export; a path in that folder. The editor doesn't use it: it loads its own build of the scripts in your assets. An export points it at its own copy | |
| **Hot reload** | nothing reads this setting yet: whatever it says, the editor compiles and loads the scripts you save by itself | on |
| **Export mode** | **Framework-dependent**: the exported game uses the .NET runtime installed on the player's computer. **Self-contained**: it would carry its own, which the installed editor cannot export ([Exporting](exporting.md#when-an-export-fails)) | **Framework-dependent** |
| **Debug symbols** | ships your scripts' `.pdb` files with an export | off |

## UI

The settings of your game's UI.

| Row | Key in `project.json` | What it is | Editable |
|---|---|---|---|
| **Registry** | `ui.registry` | the UI registry your game's UI starts from, such as `assets://ui/project.uiregistry.json`; empty for a game without UI ([UI registry](ui-registry.md)) | yes |
| **Default font** | `ui.default_font` | the font document a label without a font of its own uses, such as `engine://fonts/inter/inter.font.json`; empty for none ([Fonts](fonts.md#text-with-no-font)) | yes |
| **Engine font fallback** | `ui.engine_font_fallback` | with it on, the engine font, Inter, draws the characters that a label's own fonts lack; off at first ([Fonts](fonts.md#the-engine-font-as-a-fallback-for-every-font)) | yes |
| **Text** | `ui.text` | the text renderer's two budgets, `dynamic_pool_pages` and `rasterise_per_frame`, shown as one line of text ([Fonts](fonts.md#text-settings)) | no |

**Registry** must name a file ending in `.uiregistry.json` and **Default font** one ending in `.font.json`, as an asset
path such as `assets://...` or `engine://...`. The panel refuses any other value. It does not check that the file
exists: a document you deleted does not stop the project from opening. Play reports a registry that names no asset,
and an export refuses both settings when they name none ([Exporting](exporting.md#what-goes-into-the-pack)).

These three settings take effect the next time you press Play. The two text budgets take effect the next time the
project opens:

| Key | Default | Allowed |
|---|---|---|
| `ui.text.dynamic_pool_pages` | 16 | 1 to 16383 |
| `ui.text.rasterise_per_frame` | 256 | 1 or more |

When an AI agent makes your project's first UI document, it fills in **Registry** and, if it was empty, **Default
font** ([Authoring UI with an agent](authoring-ui-with-an-agent.md)).

## Layers

Your scene's layer names, one numbered row each, read only. The Inspector's **Layer** row offers them by name. A
project without layer names shows **None**.

## Extensions

The sections that modules keep in `project.json` for themselves, shown read only. A project without any shows
**None**.
<!-- doc-content:body:end -->
