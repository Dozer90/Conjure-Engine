[Create with Conjure](index.md)

# Getting Conjure
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
This page gets the Conjure editor onto your computer. It covers which file to download, installing it on Windows or
unpacking it on Linux, the .NET 10 SDK that your C# scripts need, and starting the editor for the first time. It ends
with updating, uninstalling, and exporting your game: what to do when an export says the editor is missing a file,
exporting again into the same folder, and your scripts in the exported game. You need no build tools and no source
code.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Downloading Conjure

Conjure is downloaded from the [Releases page](https://github.com/Dozer90/Conjure-Engine/releases) of its GitHub
repository. Every release is named after its version, for example **Conjure 0.1.0-preview.1**. Open the newest one and
download the file for your computer from its **Assets** list:

| Your computer | Download | What it is |
|---|---|---|
| Windows, 64-bit | `Conjure-<version>-windows-x64-setup.exe` | The installer. It installs Conjure for you only or for everyone on the computer, adds Conjure to the Start menu and offers the .NET 10 SDK. Most people want this one. |
| Windows, 64-bit | `Conjure-<version>-windows-x64.zip` | The same editor in a folder that runs from wherever you unpack it. Nothing is installed. |
| Linux, 64-bit | `Conjure-<version>-linux-x64.tar.gz` | The editor in a folder that runs from wherever you unpack it, for Ubuntu 26.04 and newer. |

You can leave the other files in the list:

- **The `.sha256` files.** Each download has one beside it, holding its checksum.
  [Checking a download](#checking-a-download) shows how to use it.
- **The `-symbols.zip` file.** It holds the Windows editor's debug symbols, which help a developer read a crash report.
  The editor does not need it.

> [!NOTE]
> A version with a label such as `preview.1` is a preview: an early build of the editor that is still changing. Its
> projects may need small changes to open in a later version.

### Checking a download

The checksum file proves that the download arrived whole and unchanged. The check takes a few seconds.

**On Windows**, open PowerShell in the folder of the download and run:

```powershell
Get-FileHash .\Conjure-0.1.0-preview.1-windows-x64-setup.exe
```

Then open the matching `.sha256` file in Notepad. Its first word must be the same as the **Hash** that PowerShell
printed. Capital and small letters count as the same.

**On Linux**, keep the `.sha256` file in the same folder as the download and run:

```bash
sha256sum -c Conjure-0.1.0-preview.1-linux-x64.tar.gz.sha256
```

It prints `OK` after the file name when the download is good.

## Installing on Windows

### With the installer

1. Run `Conjure-<version>-windows-x64-setup.exe`.

   If Windows shows **Windows protected your PC**, read [Windows SmartScreen](#windows-smartscreen) first.
2. The installer opens on its welcome page. Select **Next**.
3. On **Choose who can use Conjure**, pick one:

   | Choice | Where Conjure goes | Administrator rights |
   |---|---|---|
   | **Only for me** | Your own AppData folder, `%LOCALAPPDATA%\Programs\Conjure`. Other accounts on the computer do not see it. | Not needed. |
   | **For everyone on this computer** | `Program Files\Conjure`, for every account. | Windows asks for them when you continue. If you decline, the installer says so and stays on this page, so you can pick **Only for me** instead. |

4. Choose the folder, or keep the one the installer suggests, and select **Install**.
5. When the files are in place, the installer looks for the .NET 10 SDK. If it is missing, the installer offers to
   install it for you. [The .NET 10 SDK](#the-net-10-sdk) explains the choice.
6. On the last page, leave **Start Conjure** ticked to open the editor straight away, and select **Finish**.

The installer adds **Conjure** to the Start menu, and Conjure appears under **Settings > Apps > Installed apps**.

### From the zip

1. Unpack `Conjure-<version>-windows-x64.zip` into any folder you can write to. It holds one folder, named like the
   download.
2. Run `conjure_editor.exe` in that folder.

The folder also holds `conjure_editor_cli.exe`. It is the same editor, made to be run from a terminal or a script,
which waits for it and shows what it prints. Start the editor itself with `conjure_editor.exe`, which opens no
console window beside it.

Keep the folder whole. The editor uses the folders that sit beside it: `fonts`, `shaders`, `managed` (what your C#
scripts are built against) and `player` (the game player that every export copies). Move the folder as a whole, or
not at all.

The zip installs nothing, so it does not install the .NET 10 SDK either. Install that yourself if you are going to
write scripts ([The .NET 10 SDK](#the-net-10-sdk)).

### Windows SmartScreen

The preview downloads are not signed yet. Windows does not know who made them, so the first time you start the
installer, or `conjure_editor.exe` from the zip, SmartScreen may stop it with **Windows protected your PC**.

1. Select **More info**.
2. Check that the app is the file you downloaded from the Releases page.
3. Select **Run anyway**.

> [!IMPORTANT]
> Only run a Conjure download that came from the Releases page and whose checksum matches
> ([Checking a download](#checking-a-download)). An unsigned file from anywhere else could be anything.

## Installing on Linux

1. Unpack the download into any folder you can write to:

   ```bash
   tar -xzf Conjure-0.1.0-preview.1-linux-x64.tar.gz
   ```

2. Start the editor from the folder it made:

   ```bash
   cd Conjure-0.1.0-preview.1-linux-x64
   ./conjure_editor
   ```

As on Windows, keep the folder whole: the editor needs the `fonts`, `shaders`, `managed` and `player` folders beside
it. The editor draws with Vulkan 1.3, so your graphics driver must support it
([What you need](start-here.md#what-you-need)).

The download installs nothing, so the .NET 10 SDK comes from your distribution or from Microsoft
([The .NET 10 SDK](#the-net-10-sdk)).

## The .NET 10 SDK

Conjure builds your C# scripts with the .NET 10 SDK, which comes from Microsoft. The editor itself starts and works
without it: you can make scenes, import assets and play them. You need the SDK once your project has scripts, and so
does everyone who opens the project in the editor to run them: each computer compiles the scripts for itself. The first
build on a computer can need the internet, to fetch what the SDK does not bring along.

- **The Windows installer** looks for it after installing Conjure. When it is missing, it asks whether to install it
  now. It is about a 200 MB download, and Windows may ask for administrator rights. **Yes** installs it with `winget`,
  Windows' own package manager. If that does not work, the installer offers to open Microsoft's download page, so you
  can install it yourself. **No** leaves it for later.
- **The zip and the Linux download** do not install it. Get it from Microsoft's .NET download page, or on Linux from
  your distribution's packages.

[Your first C# script](first-csharp-script.md) shows how to install the SDK and check that the editor found it.

## Your first start

On Windows and on Linux with X11, you may see a small Conjure window while the editor starts or opens a project.
It names the project while Conjure scans its assets or compiles its scripts. The blue line moves back and forth
without estimating how long the work will take. On Wayland the editor opens without this window.

The editor opens on its start screen, with the version at the top. [Start here](start-here.md) takes you from there
to your first project. The Windows installer also connects `.cnjr` files, Conjure's project files, with the editor: a
double-click on one opens the project.

A project with many files, such as one you got from somebody else, takes a while to import the first time you open it.
You can start to work before that is done: [While your files are imported](editor-tour.md#while-your-files-are-imported)
says what waits and how to see how far it is.

Your preferences, themes and fonts are kept in your user configuration folder, and each project keeps its own panel
layout. Neither is in the folder you installed Conjure into, so both stay when you update or uninstall the editor.
[What follows you and what follows the project](make-it-yours.md#what-follows-you-and-what-follows-the-project) has
the details.

## Updating

After an update, [Example Projects](editor-tour.md#example-projects) may offer **Download** again for
a game whose files have changed. You can keep working on your own copy without downloading it again.

Before opening an existing game in a newer editor, read
[What Changes for Existing Projects](what-changes-for-existing-projects.md).

**Installed with the installer:** download the new installer and run it. Pick the same choice as before (**Only for
me** or **For everyone on this computer**). The installer removes the earlier version first, then installs the new
one. If you pick the other choice, you end up with two copies of Conjure, one of each kind.

**From the zip or the Linux download:** unpack the new version into a new folder and start it from there. When you
no longer need the old folder, delete it.

Either way, your projects stay where they are. Open them from the new editor's start screen.

## Uninstalling

**Installed with the installer:** open **Settings > Apps > Installed apps**, find **Conjure**, and select
**Uninstall**. You can also run `Uninstall.exe` in the folder Conjure was installed into. Removing an install that is
for everyone asks for administrator rights.

**From the zip or the Linux download:** delete the folder.

Uninstalling never touches your projects, which live in their own folders.

## Exporting your game

The downloaded editor carries the player that runs your exported game: its `player` folder. **File > Export...**
copies it into the game for you and names it after your game, so an export needs nothing but the output folder, and
[the .NET 10 SDK](#the-net-10-sdk) when your project has scripts. [Exporting](exporting.md) covers what an export holds
and the messages it can stop with.

If the export fails with a message that says *the editor's player folder* has no file that it names, part of your
Conjure install is missing. It may have been deleted, or a security program may have removed it. Reinstall Conjure
with the installer, or unpack the zip or the Linux download again, then export again.

### Exporting again into the same folder

You can export again into the folder of an earlier export. The editor asks first:

> There is already a game in C:\Games\MyGame\exported.
>
> The old one stays if the export fails.

**Replace** exports, and the new game takes the place of the earlier one at the very end. **Cancel** changes nothing.
To keep both games, turn on **Append Current Timecode** in the Export window: each export then gets a new folder.

- **What is replaced:** the folders `cooked`, `managed`, `modules`, and `shaders` with everything in them,
  `project.json`, `THIRD_PARTY_NOTICES.txt`, `CONTENT_NOTICES.txt`, and the files that run the game, also when the game
  had another name then. Nothing of the old version ships with the new one. Keep your own files out of those folders.
- **What stays:** everything else in the folder, such as a readme you added.
- **Disk space:** until the new game is complete, the drive needs room for both.

#### When an export does not finish

If the export fails, the folder is as it was, and you still have your earlier game.

If the editor closes or the power goes while the export runs, open the project in the editor again. When the export had
already begun to replace the earlier game, that puts the earlier game back, and the Console says so. Until then the
exported game may not start. If the folder is on a drive that is not connected, connect it before you open the project.
Exporting into the folder again repairs it too.
The next successful export while the project stays open reports the folders Conjure restored. If it asks to replace
the game and you cancel, the warning carries over to the next attempt. For an interruption while building
an add-on, follow the [add-on recovery instructions](exporting.md#c-add-ons).

While it works, the export keeps its files in a folder named `.conjure_export` inside the output folder. If you find one
there after such an accident, leave it: it can hold your earlier game. When the editor cannot put a file back because
another one is in its place, it changes nothing, and a warning in the Console names every such file. Move them somewhere
else and open the project again.

#### Exporting into a folder with other files

- **A folder with files of your own** keeps them, except a file with the same name as one of the exported game's: that
  one is replaced, and a warning in the Export window names it. Only a file with the name of the game's program is never
  replaced: the export stops and names it. If the folder holds a `cooked`, `managed`, `modules`, or `shaders` folder,
  another warning says that the files in it go out with your game. They stay for this export only. From then on the
  folder holds an exported game, and the next export replaces those folders with everything in them.
- **The folder of a Conjure project** is refused, your own project's or another one's, so an export never replaces a
  project's files. A folder inside your project's assets folder is refused too: the exported files would become assets.
- **A folder whose `project.json` cannot be read** is refused too, for example after a comma too many or a merge that is
  not finished: it could be a project's. The message names the file. Repair it, or choose another folder.
- **A folder that holds your project** somewhere inside it, as well as an earlier export: the export replaces only files
  of the same name. Files of the old game that the new one does not have stay there and go out with it. A warning in the
  Export window says so.

To start clean, export into an empty folder or into the folder of an earlier export.

> [!IMPORTANT]
> On Windows, close your exported game before you export into its folder. While the game runs, Windows does not let
> the export replace its files, so the export stops with a message that names the file in use, and the earlier game
> stays as it is. Close the program that uses the file, most often the game, and export again.

### Your scripts in the exported game

The exported game loads your scripts from its own `managed` folder, whatever **Assembly** on the **Scripting**
page of **Project Settings** names: the export points the game at the assembly it built there. When **Assembly**
is empty, the game loads the assembly your scripts project builds, such as `Game.dll`. If your scripts built no
assembly by that name, the Export window warns, and the exported game cannot load its scripts: set **Assembly** to
the name of the assembly your scripts build, such as `Game.dll`, and export again.

**Export mode** in the same section decides whether the game carries .NET with it:

- **Framework-dependent**, the default, needs the .NET 10 Runtime, or a later one, on the computer that plays the game.
  Without it, the game [says what to install](exporting.md#running-the-exported-game).
- **Self-contained** puts the .NET runtime into the game's `managed` folder, so its scripts run on computers without
  .NET installed. The downloaded editor makes framework-dependent exports only: with **Self-contained** its export
  stops and says to choose **Framework-dependent**, or to export with an editor built from Conjure's source
  ([Building Conjure from its source](#building-conjure-from-its-source)).

## Installing from the command line

The Windows installer also runs without its pages, for example in a script that sets up many computers:

| Option | What it does |
|---|---|
| `/S` | Installs silently, with no pages and no questions. Without `/AllUsers` it installs for the current account only, and it never installs the .NET 10 SDK. |
| `/CurrentUser` | Installs for the current account only. |
| `/AllUsers` | Installs for everyone on the computer. It needs administrator rights. |
| `/D=<folder>` | Installs into this folder. It must come last, and the folder is written without quotes, even with spaces in it. |

```powershell
.\Conjure-0.1.0-preview.1-windows-x64-setup.exe /S /AllUsers /D=C:\Tools\Conjure
```

`Uninstall.exe` takes `/S` too, and `/AllUsers` for an install that is for everyone.

## Building Conjure from its source

If you would rather build the editor yourself, or you want to change the engine,
[Setup and First Run](../handbook/getting-started/setup-and-first-run.md) in Learn the Source shows how.
<!-- doc-content:body:end -->
