[Create with Conjure](index.md)

# Exporting
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
Exporting turns your project into a game that runs without the editor: a folder you can zip up and give to players.
This page covers what the export does, what the folder holds, and the messages it can give you.
[Getting Conjure](getting-conjure.md#exporting-your-game) covers the parts that depend on how you installed the editor:
the player it copies into your game, exporting again into the same folder, and how your scripts reach the game.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Exporting your game

1. Choose **File > Export...**. The **Export** window opens.
2. Check the **Folder**. It starts as the `exported` folder inside your project. A relative path is inside the project
   folder. **...** at its end opens your system's folder dialog, starting at the folder the field names when it exists.
3. Under **Platform Target**, open **Choose...** and select a target, even if there is only one.
   **Export** stays grey until you choose a target and give the game a folder.
4. Press **Export**. If the folder already holds an exported game, the editor asks before it replaces it
   ([Exporting again](getting-conjure.md#exporting-again-into-the-same-folder)).

| Field | What it does |
|---|---|
| **Name** | exports the game under this name, into a folder of that name inside **Folder**. Your project keeps its own name. When it is empty, the game has your project's name and goes into **Folder** itself |
| **Platform Target** | the system and graphics option for your game, such as **Windows (Direct3D 12)** or **Linux (Vulkan)**. The list depends on the player that comes with your editor. After a successful export, the editor remembers your choice for this project |
| **Append Current Timecode** | puts each export into a new folder inside **Folder**, named after the game, the date, and the time, such as `MyGame_20261228-143000`. No earlier game is replaced |
| **Check Game Startup** | runs the finished game before it goes into the folder ([Checking that the game starts](#checking-that-the-game-starts)). It is on at first, and the editor remembers your choice for every project |

A project with C# scripts needs the [.NET 10 SDK](getting-conjure.md#the-net-10-sdk) on your computer, because the
export builds the scripts. A project without scripts exports without it.

If the log says `NU1101` and names a reference pack such as `Microsoft.NETCore.App.Ref`, the SDK ran
but couldn't find a pack it needs on your computer. Connect to the internet and export again so .NET
can download it. If the error persists, check that a NuGet source for that pack is enabled.
Once .NET has saved the packs your project needs, you can export the project offline.

Export uses your current [Project Settings](project-settings.md), including changes you just made or undid.
For example, you can change the window width or default font and export again straight away. If you change
**Assets root** or any setting in **Modules**, reopen the project first so the editor loads the new assets
or modules.

<!-- screenshot: exporting/export-panel: the Export window before an export, showing Folder, Name, and Platform Target set to Choose..., the Append Current Timecode and Check Game Startup boxes, and the grey Export button; feature_test sample project open, editing; Midnight theme, 100 % scale -->
![The Export window before the first export: Platform Target still says Choose, so Export is grey](images/exporting/export-panel.jxl)

You can keep working and saving while Conjure exports. While it prepares your assets and copies files, a note
below the steps tells you what it's doing. When it knows the total, you'll see a count such as **Packing assets
(12 of 42)**, or how much of the current file is copied. Open a step to read its output.

To include your latest edits, save before you start. Once Conjure has scanned the assets, it can pack an
earlier version even if you save a new one. If a file changes before Conjure can import it, the export
can stop and name the file. Finish saving, then export again.

Conjure packs the assets before it builds the scripts. If you edit a script in between, the game can
have a new script and an older scene. Look for **Scripts changed while the export ran. Export again to
be sure they match.**

If you export just after you opened the project, the editor may still be [importing your
files](editor-tour.md#while-your-files-are-imported). **Prepare Assets** waits for them and counts them. A C++ add-on
can build while they finish.

To find the export log, choose **Go to Log File** when available. The editor writes `.conjure/logs/export.log`
in your project. When it can rename the last log, it keeps that one beside it as `export_previous.log`.
A failed step leaves its output open in the window. Use **Back** to change the export settings.

To stop, choose **Cancel**, then **Cancel Export**. Choose **Keep Going** to carry on.
You may see **Stopping export** while the current operation finishes. Cancelling leaves your
previously exported game in place. You'll also be asked whether to cancel if you try to close
the editor or open another project during an export.

An AI agent that works in your editor can export too. The window shows its steps and whether it finished, and
**Cancel** stops it. The agent gets the result and the warnings.

On Windows, if you started the earlier game from that folder while the export ran, the export waits, and the window
tells you which file to free. Close the game, and the export finishes by itself.

When it ends, the window says how many assets the export packed and how much space they take:

```text
Exported 42 assets, 1 MB.
```

A warning stands in the log of the step it came up in, and that log opens. If the export fails, the window explains
[what went wrong](#when-an-export-fails).

One warning is about the folder itself. Windows starts no program whose path is longer than about 250 characters, so a
game you export into a folder deep inside other folders is complete but does not start there:

```text
The game was exported, but Windows can't start it in this folder: the path of '...' has 312 characters. Move or zip the folder and start the game from a shorter path.
```

The export works in these steps. The window lists the ones that have work to do for your project. The Console and the
messages an agent gets use the names in the first column:

| Step | In the Export window | What it does |
|---|---|---|
| `build_game_module` | Build C++ Add-On | builds your game's own C++ add-ons, when it has any ([C++ add-ons](#c-add-ons)) |
| `import` | Prepare Assets | waits for files that the editor is importing |
| `cook_assets` | Prepare Assets | packs the assets your game uses into one file ([What goes into the pack](#what-goes-into-the-pack)) |
| `publish_managed` | Build Scripts | builds your C# scripts and copies them, with Conjure's own assemblies, into `managed` ([Scripts from an older editor](#scripts-from-an-older-editor)) |
| `export_modules` | Copy the Player | copies the modules your project uses ([Modules](#modules)) |
| `copy_runtime` | Copy the Player | copies the program that runs your game, its shaders, its licence notices, and the runtime components your game needs ([Runtime components](#runtime-components)) |
| `write_project` | Export Files | writes the exported game's `project.json` |
| `check_startup` | Final Checks | runs the finished game ([Checking That The Game Starts](#checking-that-the-game-starts)) |

At the end, the export moves everything into the output folder.

### Checking That The Game Starts

With **Check Game Startup** on, the export runs the finished game before it takes the place of the earlier one. The
game runs for 60 frames, without a window or sound. What it keeps with [`Save`](csharp/Conjure/Save.md) goes into a
temporary folder, so the check leaves your own saved games alone. The check passes when the startup scene loads, no
script stops with an exception, and the game gets through all 60 frames.
A script created at the very end of frame 60 can pass this check before its first update.
Play past that point to check what it does.

If an agent sends `project.export`, read `startupCheck` in the reply. A successful check has `status`
set to `passed`. The list in `steps` can end at `write_project` even when the check ran.

If the game fails the check, the step's log says why, and the window asks whether to keep the export. **Keep** puts the
game into the folder anyway, with a warning. **Discard** leaves the folder as it was, with the earlier game in it. An
export by an agent or from the command line doesn't ask: it fails, and the earlier game stays.

| The log says | What happened |
|---|---|
| `... threw on '...': ...` | a script stopped with an exception. The line names the script, its object, and the exception |
| `... Script '...' could not run.` | the script's class is missing from your compiled scripts, or it failed as it started |
| `... Game quit after ... of 60 frames.` | the game ended itself, for example with a script that quits as soon as it starts |
| `The game made no progress for 30 seconds.` | the game hangs as it starts, for example in a loop that never ends |
| `The game could not start within 30 seconds because another program, often a security scan, is using its file.` | export again when the scan is done |
| `The game added a file to its own folder during startup: ...` | a script writes beside the game. Use `Save` instead, which keeps files in the player's own folders. The export finds this after the check and stops without asking |

The check says nothing about graphics, sound, or input, or about a computer other than yours. Play the exported game
before you give it to anyone. On Windows, a folder deep inside others can be too long for the check: a warning then says
that the game's startup was not checked.

### Exporting From The Command Line

A script or a build server can export without the editor's window. On Windows, run `conjure_editor_cli.exe` from the
editor's folder:

```powershell
.\conjure_editor_cli.exe --headless --project C:\Games\MyGame --trust-project --export C:\Builds\MyGame --overwrite
```

On Linux, run `./conjure_editor` with the same options.

| Option | What it does |
|---|---|
| `--project <path>` | the project: its `.cnjr` file, or the folder that holds it |
| `--trust-project` | trusts the project for this run. Opening a project runs its scripts and plugins with your rights, so give this only for one you know |
| `--export <dir>` | the output folder. A relative path starts at the folder you run the command in, not at the project |
| `--overwrite` | replaces the exported game that the folder holds. Without it, the export refuses such a folder |
| `--no-check-startup` | leaves out the startup check |

The command ends with exit code 0 when the export worked. When it failed, it prints `export failed:` with the reason,
and the exit code is not 0.

### Scripts from an older editor

An export stops when the project still has C# files in the `scripts` folder of an older editor, because the game would
miss them:

```text
2 scripts are outside assets and would be missing from the game: scripts/Door.cs, scripts/Swing.cs. Open the project in the editor and move them, or run project.move_scripts.
```

Open the project again and choose **Move** when the editor asks ([Moving an older
project](first-csharp-script.md#moving-an-older-project)). Then export again.

A `Game.csproj` that an older editor wrote may lack the reference to `Conjure.Ui.dll` that this version's scripts need.
`publish_managed` adds it before it builds your scripts and says so in the Console. If it cannot update the file, it
builds the file as it is, and the Export window shows a warning:

```text
The Conjure.Ui reference could not be added to the scripts project: ...
```

### Scripts that are not in the game

The export builds the same scripts as the editor: every `.cs` file under `assets/`. A warning names each one that the
build leaves out, with the reason in brackets, and a `.cs` file that lies directly in the project's folder:

```text
Not in the game: assets://tools/obj/Door.cs (in a folder named bin or obj, where builds write their output).
Swing.cs is outside assets, so it isn't compiled.
```

Another warning names each entity whose script is missing, in every scene and prefab that goes into the game, with the
class it lost ([Missing Script](first-csharp-script.md#missing-script)). The game runs without that script. With **Check
Game Startup** on, the game fails the check when an active entity of the startup scene has such a script.

## What the folder holds

| File or folder | What it is |
|---|---|
| `MyGame.exe` (`MyGame` on Linux) | the program that runs your game, with your game's name. A character that a file name can't hold becomes a space |
| `conjure_shared.dll` (`libconjure_shared.so` on Linux) | the engine |
| `nethost.dll`, and the Visual C++ runtime DLLs | on Windows: what starts .NET, and what the program needs to run |
| `conjure_freetype.dll` (`libconjure_freetype.so` on Linux) | the FreeType component, only when your game has a `DYNAMIC` font ([Runtime components](#runtime-components)) |
| `cooked/content.cpak` | your game's assets in one pack |
| `cooked/icons/` | the game's window icons and, on Linux, the [launcher files](#your-games-icon) |
| `cooked/manifest.json` | the list of what the pack holds |
| `cooked/program.json` | which program the export wrote, so that the next export into the folder can replace it, also after you renamed the game |
| `managed/` | your scripts' assembly and Conjure's: `Conjure.Managed.dll`, `Conjure.Ui.dll`, and the rest |
| `modules/` | the modules your game uses |
| `shaders/` | the shaders the engine draws with |
| `project.json` | your project's settings, marked as an exported game |
| `THIRD_PARTY_NOTICES.txt` | the licences of the software inside Conjure, and of each runtime component that ships |
| `CONTENT_NOTICES.txt` | the licences of your game's content, such as its fonts, when any asks for a notice |

The game's log is not in this folder. It is `conjure_runtime.log`, in a folder of the player's own account:

| System | Folder of the log |
|---|---|
| Windows | `%LOCALAPPDATA%\Conjure\games\<game>-<code>` |
| Linux | `~/.local/state/conjure/games/<game>-<code>`, or `$XDG_STATE_HOME/conjure/games/<game>-<code>` when that is set |

`<game>` is your game's name, and `<code>`, 16 letters and digits, keeps games with similar names apart. Each start of
the game begins the log anew. When the game fails on a player's computer, ask for this file.

### Your Game's Icon

Choose the [icon in Project Settings](project-settings.md#the-icon) before you export.
If Conjure can't use the picture, the export warns you and uses Conjure's own icon.
If it can't save the icons, the export can still finish. Look for a warning and check the free space
in the export folder.

**Windows.** Conjure also sets the icon on the game's program. If the program is already signed or Windows won't
let Conjure change it, the export warns you. The file keeps its old icon, but the game window can still use your
picture. If you sign your game, copy the folder after exporting and sign only the program in the copy. Don't
sign the FreeType component, C++ add-ons, or the files in `managed`: the game refuses parts that changed after
the export. Keep the original export folder for your next export.

**Linux.** To add your game to the applications menu, follow `cooked/icons/INSTALL.txt`.
Put the game folder in its final location first. The instructions give you the name to use for
a link to the program, where to copy the pictures, and where to put the `.desktop` file.
Keep the folder together and update the link if you move it. On Wayland, the desktop entry
supplies the icon.

## Running the exported game

Open the folder and run the program with your game's name. It finds the `project.json` beside it and starts your
**Startup scene** in a window that your project's **Window** settings describe
([Project Settings](project-settings.md#window)). If you chose an aspect ratio there, the picture keeps that shape and
black bars fill the rest of the window ([Aspect ratio](project-settings.md#aspect-ratio)).

Two exported games with the same project name share [saved data](first-csharp-script.md#saving-data).
If you distribute them together, give each project its own name.

A game with C# scripts needs the .NET 10 Runtime on the player's computer unless you exported it **Self-contained**
([Getting Conjure](getting-conjure.md#your-scripts-in-the-exported-game)). Where it is missing, the game shows a message
instead of its window, with the address of Microsoft's download page:

> This game needs the .NET 10 Runtime. Install it from Microsoft, then start the game again.

The same text is in the game's log. On Linux, the message appears only where the desktop has `zenity`, `kdialog`, or
`notify-send`, so mention the runtime where you offer your game.

A new project asks for .NET even when it has no scripts yet. Two of its settings change that. With **Required** off on
the [Scripting](project-settings.md#scripting) page of Project Settings, the game starts without its scripts where .NET
is missing. With `"enabled": false` in the `scripting` section of the project file, it needs no .NET and runs no
scripts.

## What goes into the pack

The export does not pack every file in your `assets` folder. It starts from your **Startup scene** and packs that
scene and everything it uses, such as its meshes, materials, textures, sounds, and prefabs, and what those use in
turn. With no startup scene, the export considers all your assets.

The assets that your scripts' fields hold are packed as well: the prefab you picked for a spawner in the Inspector, a
list of sounds, another scene. That includes a path typed into a text field, such as `assets://scenes/level2.scene.json`
for `Scene.Load`. If you have deleted such an asset, the export still works, and a warning names the field, the entity,
and, where the export knows it, the script:

```text
Field 'Sound' of script 'Game.Spawner' on 'Spawn point' in 'assets://scenes/start.scene.json' holds the id 11111111-0000-4000-8000-00000000dead, which is no asset of this project.
```

Pick another asset for the field, or clear it, and export again.

The export also reads the C# files the project compiles. It looks for asset fields in C# components,
starting values in your scripts, and paths in the code itself. A script can bring a file into the game
even when you have never picked it in the Inspector.

### Paths in Scripts

You can use a whole path, as in [Fade Between Two Levels](recipes.md#fade-between-two-levels), or join
a constant folder to a fixed file name. For example, the export can find the chest in this call.

```csharp
const string Folder = "assets://prefabs/";
Prefab.Find(Folder + "chest.prefab.json");
```

Named arguments work too. In `Scene.Load(additive: true, path: "assets://scenes/bonus.scene.json")`,
the export follows `path` even though it comes second. If a call names a file the export cannot use,
look for the script, line number, and path in the warning. For example, a warning that includes
`Door.cs, line 6, Scene.Load cannot use 'assets://levels/gone.scene.json'` tells you where to correct
the call. If the path is right, check that the file has been imported.

When a name depends on the game, as in `"assets://scenes/" + level + ".scene.json"`, list each
possible file in [Always Export](project-settings.md#assets). Keep the start of the path together.
Even splitting the mount, as in `"assets" + "://scenes/bonus.scene.json"`, can give you a warning
that the script builds a path. Write `"assets://scenes/bonus.scene.json"` instead.

### Always Export and Other Content

If the export warns that a script builds a path, choose **Include Files...** under the warning.
For example, if the script calls `Scene.Load`, the picker shows scenes. Tick the files the script can load,
or tick a folder and untick any exceptions. Choose **Add to Always Export**.

The window tells you how many files it added to the project list. **Export again** to put them in your
game. The copy you just exported stays as it was.

If a file in **Always Export** is missing, the export warns you.

```text
always_include 'assets://scenes/bonus.scene.json' is not a known asset
```

To include a font, list its `.font.json`. A font file such as a `.ttf` is not packed by itself, and a warning says so.
Leave your scripts out of the list: the export compiles them into `Game.dll`, and a warning says so when you list one.

Every asset in the content folder of a plugin or module your game uses is packed too, even when nothing in your scenes
uses it. A warning names each file that is left out:

- **Fonts and UI documents** are packed only when something uses them, as in your own assets.
- **A file of a kind Conjure can't import**, such as a `.txt` or `.json`, is never packed. Give a file of raw data the
  extension `.bytes`.

A content folder that is your assets folder, or lies in it, follows the rules for your own assets instead. The content of
a module made only for the editor stays out.

When you open your project, Conjure creates missing `.meta` files for plugins in the project. This includes a plugin
you link into the project, such as `modules/foo`. Keep the `.meta` files with the assets in version control.
A plugin loaded from a folder outside the project must come with its own `.meta` files. If one is missing, the
export stops and the **Console** names the asset.

> [!WARNING]
> If you copy an outside plugin's asset into your project with its `.meta` file, both files have the same id.
> The plugin keeps that id. Your scenes can now show the plugin's version even if you edited the copy.
> The warning names both files. To give the copy its own id, delete only the copy's `.meta` file, for example
> `assets/wall.png.meta`. Reopen the project and select the copy again in the scenes where you want it.

Fonts and UI documents are packed only when something uses them. Your game's UI joins the pack this way:

- **The UI registry is always packed** when `ui.registry` names one ([UI registry](ui-registry.md)). This includes
  the empty registry an agent creates with [your first UI document](authoring-ui-with-an-agent.md#the-projects-first-document).
  Add the document to the registry to include it in your game. Each listed document brings its fonts and images.
- **A label that names no font** uses the font `ui.default_font` names, so that font is packed too
  ([Fonts](fonts.md#when-the-default-font-ships)).
- **The engine font** is packed beside any other font when **Engine font fallback** is on
  ([Fonts](fonts.md#the-engine-font-as-a-fallback-for-every-font)).

Before it packs anything, the export checks `ui.registry` and `ui.default_font`. It stops when either names a file your
project does not have. The message starts with the name of your project file, here `MyGame.cnjr`:

```text
MyGame.cnjr ui.registry 'assets://ui/project.uiregistry.json' is not a known asset
```

```text
MyGame.cnjr ui.default_font 'assets://fonts/title.font.json' is not a known asset
```

Fix the path in **Project Settings** ([UI](project-settings.md#ui)), or empty the setting, and export again.

The export also stops when a label of a packed UI document has no font and `ui.default_font` is empty. It writes no
pack, and names every such label:

```text
UI_NO_FONT: text with no font in node 'Score' of 'assets://ui/hud.ui.json'; set a font on the node, or name a font document in MyGame.cnjr ui.default_font
```

Give each named label a font, or set `ui.default_font`. [Fonts](fonts.md#text-with-no-font) explains both. A UI
document that failed to import stops the export with its own import error.

## Modules

The export copies the modules that are loaded in the editor. Before it writes anything, it looks for the ones that are
not. It stops when a module failed to load, when Conjure could not read its `module.json`, or when your project requires
one that is not loaded. It names each of them, with the reason. A module that was unloaded, and that your project does
not require, is left out, with a warning in the Export window. Modules made only for the editor are always left out.

After you repair a module, reopen the project: that loads it. An agent can send `module.load` instead. If Conjure could
not read the `module.json`, the agent first sends `module.discover` for the folder that holds the module's folder.

### C++ Add-Ons

A module with a compiled part is a C++ add-on. If you add one while the project is open, open the
project again before you export. Conjure names the add-on and stops if it finds one it hasn't picked up yet.

Conjure uses [CMake](https://cmake.org/download/) to build your project's add-ons for export.
A game without a C++ add-on skips this step.

How an add-on is built depends on what the project holds:

| The project has | What the export does |
|---|---|
| a CMake build preset, named in the project file as `"extensions": {"build": "<preset>"}` | builds that preset once, for all add-ons |
| no preset, and a `build` folder in the add-on's folder that CMake has configured | builds that folder |
| neither, but a `CMakeLists.txt` in the add-on's folder | stops before it writes anything, and says what to set up |
| only the finished add-on, without a `CMakeLists.txt` in its folder, such as one you downloaded | copies it as it is, and says so in the Console. A preset may still build it |

The export builds the **Distribution** configuration, and the editor builds **Development** with the same preset or
`build` folder. So it must offer both: use the generator Ninja Multi-Config or Visual Studio. Plain Ninja and Makefiles
know only one configuration, and the export stops when that is not Distribution. Each configuration has its own files,
so an export never touches those the editor uses. When a build fails, the export stops and its output shows why.

If a preset build was interrupted, Conjure puts back the last finished add-on it set aside, even when you only
ask it to copy the game files. If there is no backup, export again with a preset that builds the named add-on.
An agent must also set `buildNativeModule` to `true`. Alternatively, build the add-on yourself, put the finished
file at the path in the message, and **only then** delete the `.conjure-building-` file the message names.
Deleting that marker alone risks shipping an incomplete add-on.

On Windows, if the build can't find the Visual Studio headers or libraries, close the editor and
start it from a Developer Command Prompt. This gives Ninja the paths it needs. Alternatively, set up
the add-on with the Visual Studio generator, which finds the tools itself.

`"binary"` in the add-on's `module.json` has to name the file that the CMake build writes, because an old file under that
name would go into the game otherwise.

Only one build of a project's add-ons runs at a time. An export that you start while an agent or a second editor builds
one stops before it writes anything.

An agent can send `project.export` with `"buildNativeModule": false`. The export then copies the last Distribution
build, and a warning says so for each add-on.

## Runtime components

Some parts of Conjure ship with your game only when it needs them. These are runtime components. The only one so far
is FreeType, which draws the characters of `DYNAMIC` fonts as the game runs. A game whose pack holds such a font ships
it: `conjure_freetype.dll` on Windows, `libconjure_freetype.so` on Linux. `RASTER` and `SDF` fonts were drawn when they
were imported and do not need it ([Fonts](fonts.md#choosing-how-a-font-is-drawn)). The engine font is `DYNAMIC`, so it
counts too, also as the [fallback](fonts.md#fallback-fonts) of another font or of
[every font](fonts.md#the-engine-font-as-a-fallback-for-every-font).

When FreeType ships, its licence goes with it. The export adds FreeType's notice to `THIRD_PARTY_NOTICES.txt`, after
the notices of the rest of Conjure. A game without a `DYNAMIC` font ships neither the library nor its notice.

The game's `project.json` lists the components it shipped. The game loads exactly those, and it does not start when
one of them is missing from its folder or does not match. Keep the folder whole when you give it to players.

If you export into the folder of an earlier export, a component the new export does not need is removed with the rest
of the earlier export's files ([Getting Conjure](getting-conjure.md#exporting-again-into-the-same-folder)).

## Notices for your content

Fonts carry licences that ask for their copyright and licence text to travel with every copy. The export writes those
into `CONTENT_NOTICES.txt`: a list of what it covers, then each notice in turn. Fonts whose notices have the same text
share one, under both their names. What each font adds depends on its licence type ([Fonts](fonts.md#the-licence)). A
game whose content asks for no notice has no `CONTENT_NOTICES.txt`.

Some licences do not let a game ship the font at all, or only as pictures of its characters. The export stops at a font
of the first kind, at a `DYNAMIC` font of the second, and at one whose licence you have not declared, instead of putting
it into your game. It checks every font the pack holds, fallback fonts included.

> [!IMPORTANT]
> Ship `THIRD_PARTY_NOTICES.txt` and `CONTENT_NOTICES.txt` with your game. They are how your game meets the licences
> of the software and the fonts inside it.

## Why something shipped

Besides its warnings, the export explains why some files are in your game. These notes appear in the **Console**, where
each starts with `export:`, under the category `engine`. The logs of the steps in the Export window hold them too:

```text
export: 'engine://fonts/inter/inter.font.json' (<size> bytes cooked) is in the pack because node 'Score' of 'assets://ui/hud.ui.json' has no font and MyGame.cnjr ui.default_font names it
```

```text
export: conjure_freetype.dll (<size> bytes) ships because 'engine://fonts/inter/inter.font.json' needs the runtime component 'freetype': it is the default font of node 'Score' of 'assets://ui/hud.ui.json' (MyGame.cnjr ui.default_font)
```

A line about the pack appears for the default font, when a label without a font uses it, and for the engine font. The
reason at the end of either line is the first one that applies:

| The line ends with | Without this, the font stays out unless something else uses it |
|---|---|
| `node '...' of '...' names it`, or `'...' names it` | the font named in that label or other asset |
| `MyGame.cnjr assets.always_include names it` | its path in [Always Export](project-settings.md#assets) |
| `field '...' of script '...' on '...' in '...' names it` | the value of that script field |
| `node '...' of '...' has no font and MyGame.cnjr ui.default_font names it`, or `it is the default font of node '...' of '...' (MyGame.cnjr ui.default_font)` | the default font, for labels without a font |
| `it is a fallback of '...'` | its place in that font's `fallback` list, or in the list of one of its fallbacks |
| `MyGame.cnjr ui.engine_font_fallback is true` | **Engine font fallback** in Project Settings |

The Console also shows a line as each step starts, such as `export: cook_assets (2/6)`.

## When an export fails

The Export window opens the log of the step that failed, and the log ends with the reason. An export that can't begin,
for example because of the folder you chose, shows its reason there too. **Back** returns to the fields, so that you can
export again. Only when another export runs does the window stay on the fields and say so below them. Your folder is as
it was before.

An agent and the command line get the reason with the name of the step in front of it, such as
`export step 'cook_assets' failed:`.

When assets cannot be packed, the export writes nothing. The message says how many there are and names the first five,
by path. For each it gives what uses the asset, the reason, and what to do:

```text
1 asset cannot be cooked, so nothing was written
'assets://fonts/title.font.json' (used by 'assets://ui/hud.ui.json'): its licence is not declared: set 'licence.type' in the font document
```

"Used by" names up to five users: a scene or other asset, a script's field, or a setting in your project file. When a
file has many mistakes, the message shows its first three lines. The **Console** has a line for every asset, with all of
its mistakes.

| Message | What to do |
|---|---|
| `assets_root changed: ...` or `modules changed: ...` | reopen the project to load the new assets folder or modules, then export again |
| `Export stopped: 2 errors, 1 warning.` | your scripts or your C++ add-on can't be built. Correct the errors that the step's log lists above this line, then export again |
| `Building scripts needs the .NET 10 SDK. ...` | install the SDK, not only the Runtime ([The .NET 10 SDK](getting-conjure.md#the-net-10-sdk)) |
| `Final Checks failed after ...`, or `export step 'check_startup' failed: ...` for an agent and the command line | the finished game failed the startup check ([Checking that the game starts](#checking-that-the-game-starts)) |
| `MyGame.cnjr ui.registry '...' is not a known asset` or `MyGame.cnjr ui.default_font '...' is not a known asset` | correct or empty the setting ([What goes into the pack](#what-goes-into-the-pack)) |
| `MyGame.cnjr ui.engine_font_fallback is true, and the engine font '...' is not a known asset` | the engine font is missing from your Conjure install. Reinstall Conjure, or turn the setting off |
| `UI_NO_FONT: ...` | give the named labels a font, or set `ui.default_font` |
| `...: its licence is not declared: ...`, or another reason about `its licence` | the message names the font document and what to change; [The licence](fonts.md#the-licence) explains each reason |
| `...: its fallback '...' is not in the project: ...` | add that font document to your project, or take its path out of the font's `fallback` list ([Fallback fonts](fonts.md#fallback-fonts)) |
| `...: its file is gone: ...` | put the file back, or take it out of what the message says uses it |
| `...: its file has another id now, ...` | the file lost its `.meta`. Put the old `.meta` back, or choose the file again in what uses it |
| `...: its .meta file is missing or damaged, ...` | put the right `.meta` back, or delete it so that Conjure makes a new one. The file then has a new id, so choose it again wherever it was used |
| `...: its .meta file has the id of '...': ...` | the file was copied with its `.meta`. Delete the copy's `.meta`, and the copy gets an id of its own |
| `...: the engine cannot read this kind of file: ...` | save the file in a format Conjure imports, or take it out of what uses it |
| `...: it leads back to itself (...), so it can never load: ...` | the message lists the files of the loop in order. Take one out of the list that names it, such as a font's `fallback` ([Fallback fonts](fonts.md#fallback-fonts)) |
| `'...' is in use, so the game in '...' cannot be replaced; ...` | close the program that uses the file, most often the exported game, and export again |
| `'....cnjr' belongs to a project. ...` or `'.../project.json' belongs to a project, and the export would replace it. ...` | choose another folder |
| `Cannot verify '...' as part of the previous export. ...` | the named file has the name of one the export writes, but the earlier export did not write it, or something changed it since. Move it somewhere else, or choose another folder |
| `The export folder '...' has changed. ...` | files in the folder changed after you pressed **Export**. Look at what is there, then export again |
| `export output '...' is the project directory; choose a separate folder` | choose another folder, such as `exported` inside your project |
| `export output '...' lies inside the assets root '...'; ...` | choose a folder outside your project's assets folder |
| `export output '...' lies inside the content folder '...' of module '...'; ...` | choose a folder outside the content folder of that plugin or module |
| `'.../project.json' can't be read as a project. ...` | repair that file, or choose another folder |
| `exporting needs at least ... on the drive of '...', ...` | free more space than the message says is missing, or export to another drive. Before the export starts, the number leaves out your packed assets, which come on top |
| `Another export is running. ...` or `another export is writing into '...'` | wait until the other export has ended |
| `'...' is a link to another folder, ...` | remove the link, or choose another folder |
| `'...' is a folder, and the export has a file of that name; ...`, or the other way round | something of yours in the output folder has the name of a file or folder of the game. Move it away and export again. This message comes at the end of the export |
| `... is in the way: ...` or `... are in the way: ...` | an earlier export was interrupted, and the named files stand where the earlier game's belong. Move them somewhere else, then open the project again ([When an export does not finish](getting-conjure.md#when-an-export-does-not-finish)) |
| `module '...' is not loaded: ...` | the module did not load, for the reason that follows. Build or repair it, then reopen the project. If your game does not need it, take its folder out of your project's module folders and reopen the project ([Modules](#modules)) |
| `module '...' is not loaded, and the project requires it; ...` | reopen the project, which loads the module, then export again |
| `module '...' is faulted: ...; restart the editor; ...` | something still used the module when it was unloaded. Restart the editor, then export again |
| `module '...' requires '...', which is editor-only and stays out of the game; ...` | ask the module's author: a module your game uses cannot need one made for the editor |
| `The build of the C++ add-on '...' is not set up. ...` | configure the add-on with CMake into the folder the message names, or name a CMake build preset in the project file ([C++ add-ons](#c-add-ons)) |
| `CMake could not be started. ...` | your game has a C++ add-on, and building it takes CMake. Install it, make sure it is on the PATH, restart the editor, and export again |
| `CMake can't use the build preset '...' ...` | the project file names a preset that `CMakePresets.json` in the project's folder does not have. Correct one of the two |
| `The CMake build of the game's C++ add-on is not set up on this computer. ...` | run CMake's configure step for the preset once on this computer, then export again |
| `CMake made no Distribution build of the C++ add-on '...'. ...` | the preset or the `build` folder does not offer Distribution. Set it up with the generator Ninja Multi-Config or Visual Studio, with both the Development and the Distribution configuration, then export again ([C++ add-ons](#c-add-ons)) |
| `The CMake preset '...' made no Distribution build of the C++ add-on '...'. ...` | the preset leaves that add-on out, or it does not offer Distribution. Add the add-on to its build, and check that it offers both the Development and the Distribution configuration. To ship an add-on that came finished, remove `CMakeLists.txt` from its folder |
| `CMake's build of the C++ add-on '...' ended without '...'. ...` | the build made no file of that name. Compare `"binary"` in the add-on's `module.json` with the name and the folder in its `CMakeLists.txt` |
| `CMake's build of the C++ add-on '...' ended without a new '...'. ...` | the `build` folder was set up without a configuration, and the build made no Distribution file. Set it up with the generator Ninja Multi-Config or Visual Studio, or compare `"binary"` in the add-on's `module.json` with the name and the folder in its `CMakeLists.txt` |
| `The build folder of the C++ add-on '...' was set up for another folder. ...` | the project was copied or moved together with that `build` folder. Delete the folder, configure the add-on with CMake again, then export |
| `This C++ add-on needs the Visual Studio build tools. ...` | start the editor from a Developer Command Prompt, or set the add-on's build up with the Visual Studio generator, then export again |
| `A C++ add-on of this project is being built. ...` | an agent or a second editor builds or exports it. Export again when that is done |
| `... outside assets and would be missing from the game: ...` | move the named scripts into `assets/` ([Scripts from an older editor](#scripts-from-an-older-editor)) |
| `The project's folder is ... characters long. Windows starts no build tool in a folder longer than 258. ...` | your project has scripts or a C++ add-on, and its folder lies too deep inside other folders for Windows to build them there. Move the project to a shorter path |
| `'.../shaders/index.json' does not exist, so the exported game could not draw; ...` | the folder an agent's `project.export` named as `distributionDirectory` lacks the engine's shaders. Name the editor's `player` folder, or that of a complete Distribution build |
| `the runtime component 'freetype' needs '...' from the distribution directory '...', which does not hold it; ...` | the folder an agent's `project.export` named as `distributionDirectory` lacks the FreeType library or its notice. Copy `conjure_freetype.dll` (`libconjure_freetype.so` on Linux) and `THIRD_PARTY_NOTICES.freetype.txt` into it from the editor's `player` folder |
| `the editor's player folder '...' has no ...` | part of your Conjure install is missing, such as the FreeType library or its notice. Every export checks the whole folder before it writes anything, even for a game without text: reinstall Conjure ([Getting Conjure](getting-conjure.md#exporting-your-game)) |
| `the prebuilt SDK in '...' is framework-dependent and cannot make a self-contained export; ...` | set **Export mode** to **Framework-dependent** ([Getting Conjure](getting-conjure.md#your-scripts-in-the-exported-game)) |

An editor built from source has no `player` folder. Its export packs your game and writes its `project.json`, but
copies no program to run it, and says so in a warning. There is then no game to check either. A game with a `DYNAMIC`
font gets a warning too:

```text
'engine://fonts/inter/inter.font.json' needs the runtime component 'freetype', which step 5 did not copy; the exported project.json does not list it, so the game runs without it.
```

Without FreeType, text in a `DYNAMIC` font draws as boxes. If you build Conjure from source,
[Export and diagnostics](../handbook/engine/engine/guides/export-and-diagnostics.md) in Learn the Source explains the
export in depth.
<!-- doc-content:body:end -->
