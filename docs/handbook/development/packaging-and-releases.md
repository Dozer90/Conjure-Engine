[Learn the Source](../index.md) → [Development](index.md)

# Packaging and Releases
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
This chapter explains how the downloadable editor is made: the install components and the two build trees they come
from, the packages CPack writes, the Windows installer's template, what `tools/package_editor.py` builds and checks,
what a package and the debug symbols may name, and how a preview release is cut. Game makers install the editor
without building the source; this chapter is for the people who build the packages.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## Overview

An editor package holds two builds. The editor comes from a Development tree, the configuration that has the editor.
The runtime that an export copies into a game comes from a Distribution tree, which never has the editor.
`cmake/ConjurePackaging.cmake` gives each tree the install rules of its own component, and CPack, run in the
Development tree, puts the Distribution tree's player into the package as `player/`.

```mermaid
flowchart LR
    dist["Distribution tree"] -->|player component| cpack["cpack in the Development tree"]
    dev["Development tree"] -->|editor component| cpack
    cpack --> packages["Windows: .zip and -setup.exe<br/>Linux: .tar.gz"]
    dev -->|symbols component, MSVC| symbols["Windows: -symbols.zip"]
```

`tools/package_editor.py` drives a whole run: it builds both trees, runs cpack, zips the symbols, reads every file for
paths it may not name, and smoke-tests the unpacked editor. The release workflow runs it on Windows and on Linux and
leaves the packages in a draft release ([Cutting a preview](#cutting-a-preview)).

## Install components

The root `CMakeLists.txt` includes `cmake/ConjurePackaging.cmake` last, once every target exists. It adds install
rules only to a single-config tree that is the top-level project. A multi-config tree (`windows-vs`) says so in a
`STATUS` line and packages nothing, so the packages come from the Ninja presets, where every executable and its
folders lie in `bin/`.

| Component | Tree | Installs | In a package |
|---|---|---|---|
| `editor` | Development: any tree with `conjure_editor` | `conjure_editor` (on Windows with its console twin `conjure_editor_cli`), `conjure_shared`, the runtime component `conjure_freetype`, `nethost.dll` (MSVC with scripting), `fonts/`, `shaders/`, the engine content as `engine/`, the starter content as `starter/`, the export-flavoured managed SDK as `managed/`, `THIRD_PARTY_NOTICES.txt`, the component's notices `THIRD_PARTY_NOTICES.freetype.txt`, `LICENSE`, `NOTICE`, and the Visual C++ runtime DLLs the binaries import | the package's top folder |
| `player` | Distribution, with `conjure_runtime` | `conjure_runtime`, `conjure_shared`, `conjure_freetype`, `nethost.dll` (MSVC with scripting), `shaders/`, `THIRD_PARTY_NOTICES.txt`, `THIRD_PARTY_NOTICES.freetype.txt`, and the Visual C++ runtime DLLs they import: what an export copies into a game | `player/`, through [`CONJURE_PACKAGE_PLAYER_BUILD_DIR`](#the-player-folder) |
| `symbols` | Development, MSVC | `conjure_editor.pdb`, `conjure_editor_cli.pdb`, `conjure_shared.pdb` and `conjure_freetype.pdb` | none: excluded from the default install; `tools/package_editor.py` zips it as a download of its own |
| `sdk` | both | the import libraries of `conjure_shared` and `conjure_freetype`, into `lib/` | none: excluded from the default install |

What the rules take, and what they leave out:

- The editor component installs `editor/starter/` as `starter/`, including the catalogue, packs, and two
  game templates. Keep the same asset ID for an item wherever it appears so a scene or material can
  refer to the same picture as a separate selection. After editing a script, run
  `python tools/make_starter.py` as described in `editor/starter/README.md` to update the fingerprints.
  `starter_problems()` checks the unpacked archives and the Windows installer sources against the
  checkout, including missing, changed, or extra files. It also rejects `player/starter/`.
- `shaders/` gets only `index.json`, `*.dxil` and `*.spv`. The build's depfiles beside them name the source paths of
  the machine that built them.
- The runtime components, today `conjure_freetype`, install into both components, each with its notices fragment
  `THIRD_PARTY_NOTICES.<component>.txt` from the tree's notices. The editor loads the component itself to draw
  `DYNAMIC` text, and an export into a game whose content needs it copies the library from `player/` and appends the
  fragment to the game's `THIRD_PARTY_NOTICES.txt` (the fragment file itself is not copied). Nothing
  links a component, so its import library goes only to `sdk`.
- `engine/` is the tree's `bin/engine`, the engine content the editor mounts as `engine://`
  ([The engine content](building-and-configuration.md#the-engine-content)). Only the editor gets it: a game never
  ships the folder, since its export cooks what its content uses into its packs.
- The Visual C++ runtime DLLs are copied from the toolchain's redistributable folder, after the binaries are
  installed, by `runtime/cmake/ConjureMsvcRuntimeImports.cmake`: only the `vcruntime140*.dll` and `msvcp140*.dll`
  files that the installed binaries, the runtime components among them, import, read with `dumpbin`. A tree that
  finds no redistributable folder or no `dumpbin` warns at configure time, and its installed binaries start only
  where the Microsoft Visual C++ Redistributable is installed. Other toolchains, and a build against the static
  runtime, copy nothing.
- `managed/` comes from the folder that the target `conjure_managed_sdk_export` names in its
  `CONJURE_MANAGED_OUTPUT_DIR` property, never from a path written in the packaging file. The installed editor runs
  its scripts from it, and `project.export` copies it into a scripted game. A tree configured with
  `CONJURE_TRIM_BUILD_PATHS` stops its configure when the editor package would have none
  ([Packaging builds](building-and-configuration.md#packaging-builds)); any other tree says so in a `STATUS` line.
- Only an MSVC build writes `.pdb` files. On Linux CPack strips the binaries (`CPACK_STRIP_FILES`), so the
  `.tar.gz` carries no debug information and there is no symbols download.

### The player folder

`CONJURE_PACKAGE_PLAYER_BUILD_DIR`, a `PATH` cache entry of the Development tree that is empty by default, names a
configured and built Distribution tree. CPack then installs two projects into the package
(`CPACK_INSTALL_CMAKE_PROJECTS`): the Development tree's `editor` component into the top folder, and the named tree's
`player` component into `player/`. A value that names no configured tree, one without a `cmake_install.cmake`, stops
the configure. With the entry empty, the configure says so in a `STATUS` line and the packages have no `player/`: an
export from such an installed editor needs a distribution directory.

The installed editor looks for `player/` beside its executable. `project.export` without a distribution directory
copies it into the game when it holds every file a player needs: the runtime, `conjure_shared`, `nethost.dll` where an
MSVC build with scripting loads it, `shaders/`, the third-party notices, and each runtime component's library and
notices (`conjure_freetype` and `THIRD_PARTY_NOTICES.freetype.txt`). A component ships only in a game whose content
needs it, so the folder must hold every one an exported game can need. A `player/` that lacks one of them is a
broken install: the export fails with `PATH_NOT_FOUND` before it cooks anything, names the first missing file and asks
for a reinstall. A named distribution directory, or `copyRuntime` set to `false`, gets past it. A build tree has no
`player/`, so an export from it writes the pack and project files only, with a warning.

The runtime components are not on that list, since most games ship none. When the cooked content needs one, such as
`conjure_freetype` for `DYNAMIC` text, the step that copies the runtime takes the component's library and its
`THIRD_PARTY_NOTICES.<component>.txt` from the same folder, appends the notices to the game's
`THIRD_PARTY_NOTICES.txt`, and fails with `EXPORT_FAILED`, naming the component and the missing file, when either is
not there.
[The AI control protocol](../editor/editor/guides/ai-protocol.md#deleting-scenes-and-exporting) documents
`project.export`, and [its command line](../editor/editor/guides/ai-protocol.md#the-command-line) `--export` and
`--distribution`.

### Package layout

Each archive holds one top folder named after the package:

| Entry | Windows | Linux |
|---|---|---|
| the editor | `conjure_editor.exe`, a GUI program: the Start menu's shortcut and the installer's last page start it | `conjure_editor` |
| the editor for terminals and scripts | `conjure_editor_cli.exe`, its console twin from the same sources | none: `conjure_editor` is both |
| the engine library | `conjure_shared.dll` | `libconjure_shared.so` |
| the runtime component | `conjure_freetype.dll` | `libconjure_freetype.so` |
| the .NET host library | `nethost.dll` | none: linked statically |
| the Visual C++ runtime | the `vcruntime140*.dll` and `msvcp140*.dll` files the binaries import | none |
| folders | `engine/`, `fonts/`, `shaders/`, `managed/`, `starter/` | the same |
| notices | `THIRD_PARTY_NOTICES.txt`, `THIRD_PARTY_NOTICES.freetype.txt`, `LICENSE`, `NOTICE` | the same |
| the player | `player/`: `conjure_runtime.exe`, `conjure_shared.dll`, `conjure_freetype.dll`, `nethost.dll`, the Visual C++ runtime DLLs, `shaders/`, `THIRD_PARTY_NOTICES.txt`, `THIRD_PARTY_NOTICES.freetype.txt` | `player/`: `conjure_runtime`, `libconjure_shared.so`, `libconjure_freetype.so`, `shaders/`, `THIRD_PARTY_NOTICES.txt`, `THIRD_PARTY_NOTICES.freetype.txt` |

`managed/` holds the SDK manifest `conjure_managed_sdk.json` and, among others, the four files a scripted game runs
on, `Conjure.Bootstrap.dll`, `Conjure.Bootstrap.runtimeconfig.json`, `Conjure.Managed.dll` and `Conjure.Ui.dll` (the
game UI's C# API), which an export of a scripted project copies into the game.

## Packages

CPack runs in the Development tree and writes into its `packages/` folder (`CPACK_OUTPUT_FILE_PREFIX`). Every file is
named `Conjure-<version>-<platform>-<architecture>`: `<version>` is the release version of
[the version label](#the-version-label), `<platform>` the lower-case system name, and `<architecture>` `x64` or
`arm64`.

| File | Written by | Contents |
|---|---|---|
| `Conjure-<version>-windows-x64.zip` | CPack's `ZIP` generator | the package |
| `Conjure-<version>-windows-x64-setup.exe` | CPack's `NSIS` generator, when `makensis` is found | the [installer](#the-windows-installer) |
| `Conjure-<version>-windows-x64-symbols.zip` | `tools/package_editor.py` | the `symbols` component, in the folder `Conjure-<version>-windows-x64-symbols/` |
| `Conjure-<version>-linux-x64.tar.gz` | CPack's `TGZ` generator, then the script | the package, its binaries stripped |
| `<file>.sha256` | CPack (`CPACK_PACKAGE_CHECKSUM`), or the script for a file it writes or rewrites | `<hex digest>  <file name>`, beside each file above |

`makensis` 3.03 or newer, CPack's requirement, is looked for on the `PATH` and where the NSIS installer registered
itself. Without it the configure says so and cpack writes the `.zip` only. CPack would give the installer the
`.zip`'s name; `ConjurePackagingGenerators.cmake`, which the configure writes into the tree as
`CPACK_PROJECT_CONFIG_FILE`, gives the NSIS generator alone the name that ends in `-setup`.

## The version label

The packages, the editor's About box and start screen, and the protocol's `engineVersion` show the release version:
the project version with a pre-release label, such as `0.1.0-preview.1`. The project version is
`project(Conjure VERSION x.y.z)` in the root `CMakeLists.txt`; the label is the cache entry `CONJURE_VERSION_LABEL`.
[Build options](building-and-configuration.md#7-build-options) lists the characters a label may hold, what it changes
in the build, and what keeps the bare version.

`tools/package_editor.py` sets the label from `--label` (`dev` by default) or from a release tag:
`--tag v0.1.0-preview.1` gives `preview.1` after checking that the tag's version is the project's. Its smoke test
requires the unpacked editor's `engineVersion` to be `<version>-<label>`: a Development tree configured without the
label would package an editor that calls itself the bare version, which the package name alone would not show. The
configure summary prints the release version on its `Release` line, with whether the tree trims its paths.

## The Windows installer

CPack's NSIS generator builds the installer from this project's own template, `cmake/packaging/NSIS.template.in`,
never from CPack's: `CPACK_MODULE_PATH` names `cmake/packaging` first, so CPack finds the template there. CPack fills
its `@...@` values (the staged folder, the names and version, the file lists of the install and uninstall sections)
and writes the script as `_CPack_Packages/<system>/NSIS/project.nsi` in the Development tree, beside the staged folder
it compiles from.

| Behaviour | Detail |
|---|---|
| Rights and platform | starts without administrator rights (`RequestExecutionLevel user`); refuses 32-bit Windows |
| Who it installs for | a page asks. **Only for me** installs into `%LOCALAPPDATA%\Programs\Conjure`, registered under `HKCU`. **For everyone** installs into `Program Files\Conjure`, registered under `HKLM`; without administrator rights the installer starts itself again elevated with `/AllUsers` (and the `/D=` folder, when one was given), so the UAC prompt appears only then, and a declined prompt leaves the choice open. Started by an administrator, the page preselects everyone |
| Folder | the folder `/D=` names; otherwise the folder the earlier install of the chosen mode recorded (value `InstallDirectory` of `Software\Conjure`); otherwise the mode's default |
| Upgrades | the earlier install of the chosen mode is removed first, by its own uninstaller, from the folder recorded in the registry; an `Uninstall.exe` that merely lies in the chosen folder never runs |
| What it writes | the files, `Uninstall.exe`, the Start menu shortcut `Conjure.lnk`, `InstallDirectory` under `Software\Conjure`, and the uninstall entry under `Software\Microsoft\Windows\CurrentVersion\Uninstall\Conjure`, in the chosen mode's hive |
| The .NET 10 SDK | looks for a 10.x SDK with `dotnet --list-sdks`; without one it offers to install `Microsoft.DotNet.SDK.10` with winget, or to open Microsoft's download page. The editor runs without the SDK until it compiles a C# script |
| Finish page | **Start Conjure** starts the editor through Explorer, with the signed-in user's rights, never the installer's |
| Uninstaller | removes the installed files, the shortcut and both registry keys; for an everyone install without administrator rights it starts itself again elevated (with `/S` when silent) and ends with error level 2 |
| Signing | none while the releases are previews, so SmartScreen asks before the first start |

| Command line | Meaning |
|---|---|
| `/S` | silent |
| `/AllUsers` | install for everyone; stops with a message without administrator rights |
| `/CurrentUser` | install for the current account only; the mode of a silent install that names none |
| `/D=<folder>` | the folder; last on the line and without quotes, since NSIS takes the rest of the line, spaces included |
| uninstaller `/S`, `/AllUsers` | silent; remove an install for everyone |

> [!NOTE]
> The template does not use NSIS's `MultiUser.nsh`: with `RequestExecutionLevel highest` it elevates an
> administrator even for an install for one account. The template starts every install with the user's rights and
> asks for administrator rights only for an install for everyone.

> [!WARNING]
> `tools/package_editor.py` compiles the installer but never runs it: installing writes to the machine's registry. No
> automated check covers the template's install, upgrade and uninstall paths, so after a change, install, reinstall
> and uninstall it by hand (`/S` and `/D=` keep a run to scratch folders). The elevated paths need a UAC prompt.

## The packaging script

`tools/package_editor.py` builds the packages of the platform it runs on: on Windows from the presets
`windows-msvc-dist` and `windows-msvc-dev`, on Linux from `linux-gcc-dist` and `linux-gcc-dev`. Elsewhere it refuses.
It needs what both presets need, the .NET SDK among it (the editor package carries the managed SDK), and on Windows
NSIS 3.03 or newer.

```bash
python tools/package_editor.py --label preview.1         # build, package and check version 0.1.0-preview.1
python tools/package_editor.py --tag v0.1.0-preview.1    # the same, with the label read from a release tag
python tools/package_editor.py --skip-build              # package the default trees an earlier run built
python tools/package_editor.py --local-symbols           # a run whose checkout lies inside the home folder
```

| Option | Default | Effect |
|---|---|---|
| `--label <label>` | `dev` | the pre-release label: letters, digits and dots |
| `--tag <tag>` | | a release tag `v<project version>-<label>`, which gives the label; not with `--label` |
| `--dist-build-dir <dir>` | `build/package-<dist preset>` | the Distribution tree |
| `--dev-build-dir <dir>` | `build/package-<dev preset>` | the Development tree |
| `--use-everyday-tree` | off | lets `--dev-build-dir` be the everyday `build/<dev preset>`, and prints the command that undoes it at the end of the run, also when a step failed |
| `--skip-build` | off | packages trees that are configured and built already; touches no cache |
| `--skip-smoke-test` | off | does not unpack and run the archive |
| `--local-symbols` | off | keeps a symbols zip that names this machine on it ([below](#local-symbols)); the release workflow never passes it |

The default trees are its own, never the `build/<preset>` trees that `tools/build.py` builds every day, since
packaging leaves its options in the Development tree's cache.
[Packaging builds](building-and-configuration.md#packaging-builds) covers the default trees, the refusal of the
everyday tree, and the command that turns it back.

A run takes these steps and stops at the first that fails, with `package_editor: <reason>` on standard error and exit
code 1:

1. **Builds both trees**, unless `--skip-build`, with `tools/build.py` and their presets. The Distribution tree builds
   `conjure_runtime` and `conjure_shaders`. The Development tree builds `conjure_editor` (on Windows also
   `conjure_editor_cli`), `conjure_shaders` and
   `conjure_managed_sdk_export`, configured with `CONJURE_VERSION_LABEL=<label>`, `CONJURE_TRIM_BUILD_PATHS=ON` and
   `CONJURE_PACKAGE_PLAYER_BUILD_DIR=<Distribution tree>`. On Windows it is built with `TEMP` and `TMP` in
   `<development tree>/link_temp` ([The symbols](#the-symbols)).
2. **Checks the Development tree**: its package name must start with `Conjure-<version>-<label>-` and its cache must
   hold `CONJURE_TRIM_BUILD_PATHS=ON`. This matters with `--skip-build`, where the script configures nothing.
3. **Runs cpack** in the Development tree after emptying `packages/`. On Windows cpack runs in the MSVC environment,
   whose `dumpbin` reads the imports of the installed binaries.
4. **Rewrites the Linux archive** so that no tar header names an owner, and writes its `.sha256` again
   ([The Linux archive](#the-linux-archive)).
5. **Writes the symbols zip** on Windows, after it has required the installer, and refuses symbols that name this
   machine ([The symbols](#the-symbols)).
6. **Reads every file of `packages/`** for this machine's traces, each as what it holds
   ([What packages and symbols may name](#what-packages-and-symbols-may-name)).
7. **Smoke-tests the archive**, unless `--skip-smoke-test`, in a scratch folder under
   `<development tree>/package_scratch`:
    - it unpacks the archive and checks the layout of [Package layout](#package-layout), the runtime component and
      its notices beside the editor and in `player/` and `engine/` beside the editor included, and that no folder
      holds a debug Visual C++ runtime;
    - it runs `tools/check_distribution_paths.py --binary` over every unpacked file, and reads every file for this
      machine's traces;
    - on Windows, `conjure_editor.exe` must be a GUI program and `conjure_editor_cli.exe` a console one, read from
      the subsystem in their PE headers: a console `conjure_editor.exe` opens a console window beside the editor;
    - the unpacked editor creates a project and answers `session.hello` with `engineVersion` `<version>-<label>`. On
      Windows this and the steps below run `conjure_editor_cli.exe`, which the script waits for as a shell does, and
      `conjure_editor.exe` answers the same `session.hello` with no console and no redirected streams;
    - it exports the project with no distribution directory, so the game gets the runtime from `player/` and the
      four files of the scripted game from `managed/`, and runs the exported game headless for five frames;
    - that game draws no DYNAMIC text, so its export must hold neither `conjure_freetype` nor the component's notices.
      A copy of the project gets one screen whose label takes the engine's DYNAMIC Inter as the default font; its
      export must hold the library, with `THIRD_PARTY_NOTICES.freetype.txt` of `player/` appended to the game's
      `THIRD_PARTY_NOTICES.txt`, and that game must run headless too;
    - with the runtime taken out of `player/`, an export must fail, name the missing file, and write neither
      `project.json` nor a runtime; an export with `--distribution` naming a complete copy of `player/` must get the
      runtime, and a `project.export` with `copyRuntime` set to `false` must export the game without one.
8. **Lists the packages** with their sizes, and the local symbols zip when there is one.

## What packages and symbols may name

A release is public, so no file in it may name the machine that built it. The script holds every file to two rules
and fails the run on any finding:

| Trace | Not allowed in | Read by |
|---|---|---|
| the checkout, both build trees, and the dependency sources either tree takes from outside itself (`FETCHCONTENT_BASE_DIR`, an absolute `FETCHCONTENT_SOURCE_DIR_<NAME>`) | any file of the unpacked package | `tools/check_distribution_paths.py --binary`, in the smoke test |
| this machine's account names and folders | every file a release uploads, every file of the unpacked package, and every `.pdb` of the symbols | the script's own scan |

The editor's binaries and shaders name no build path because the Development tree is configured with
`CONJURE_TRIM_BUILD_PATHS` ([Build options](building-and-configuration.md#7-build-options)); a Distribution build
trims its paths in every tree. The symbols are the exception to the first rule: a `.pdb` names the build tree it was
built in by nature. They are never the exception to the second.

The `.pdb` files of the managed SDK in `managed/` carry no SourceLink map. In a CI build
(`ContinuousIntegrationBuild=true`) the .NET SDK would write the URL of the checkout's remote into every `.pdb`, so a
package would name whoever owns that remote, and a package built from a fork would differ from one built from the
repository. `conjure_managed_sdk_export` therefore publishes with `EnableSourceLink=false`; the source paths stay
mapped as before. It deletes its intermediate folder before each publish, because MSBuild's incremental compile does
not see a changed property and would keep `.pdb` files built with the map. The CTest entry
`conjure_managed_sdk_export_paths.sdk_export` (label `managed`, in every tree with a .NET SDK and Python) runs
`tools/check_distribution_paths.py --binary` over the two assemblies and their `.pdb` files, with the build tree as a
`--root` and `--no-source-link`: it fails on a SourceLink map in a `.pdb` or in a portable PDB that an assembly
embeds.

### The account and its folders

The account names are read at run time from `USERNAME` and `USER`. A name of four characters or more is looked for
anywhere; a shorter one only as a whole path component, since a short plain pattern turns up in any large binary.
The folders:

| Folder | Looked for |
|---|---|
| the home folder, `<home>` | always |
| its 8.3 short spelling, such as `C:\Users\ABCDEF~1` | on Windows, when the volume keeps one that differs |
| the temp folder | only when it lies inside the home folder, as a Windows account's does. Whether it does is decided on the resolved paths, with links followed and short names spelled out, so a `TEMP` spelled with short names counts. It is looked for in its own spelling and, when that differs, in its resolved one |
| `RUNNER_TEMP`, the runner's temp folder | in a GitHub Actions job, where it is set |
| the runner's work folder, the parent of `RUNNER_WORKSPACE`, which holds every workspace of the runner, its temp folder, its tools and its actions | in a GitHub Actions job, where `RUNNER_WORKSPACE` is set |
| `RUNNER_TOOL_CACHE`, the runner's tool cache, which may lie outside the work folder | in a GitHub Actions job, where it is set |

A shared temp folder such as `/tmp`, `/var/tmp` or `C:\Windows\Temp` names no one, and a name as short as `/tmp`
turns up in large files by chance, so it is not looked for.

A folder or a name matches in UTF-8 and in UTF-16LE, with `/` or `\` between its components and ASCII letters in
either case. A folder matches as a prefix, so a sibling whose name starts with the folder's last component is a
finding too: the scan errs on the side of a finding. Each finding names the file, what it names and at how many
places, never the text found. The script writes the account names into no file and shows them as `<account>` in its
findings and errors, but the paths that it and the build tools print still name the account wherever the checkout
lies inside the home folder. Its scratch folders lie in `<development tree>/package_scratch` rather than the temp
folder, so the commands it echoes name no temp folder of the account.

### How each file is read

Every file a release uploads is read as what it holds, never as compressed bytes, in which a short folder name turns
up by chance:

| File | Read as |
|---|---|
| `.tar.gz` | its decompressed tar stream: every header, a link's target included, and every file |
| `.zip` | the name and the content of each member; the archive's comment is no file of the package |
| `-setup.exe` | never the installer itself, which is compressed: what cpack built it from, the staged folder `_CPack_Packages/<system>/NSIS/<installer name>` (without `.exe`) in full, and the scripts beside it, `project.nsi` and `NSIS.InstallOptions.ini` |
| `.sha256` | as it is |
| `-symbols.zip` | not here: its `.pdb` files were read before they were zipped ([The symbols](#the-symbols)) |

`project.nsi` names the checkout and the Development tree by nature, on lines that makensis reads while it compiles
and the installer keeps none of. The two build roots are left out of the scan on those lines only:

| Line | Names |
|---|---|
| `!define INST_DIR` | the staged folder, which `File /r` reads |
| `!define MUI_ICON`, `!define MUI_UNICON` | the installer's icon, `editor/resources/conjure_editor.ico` in the checkout |
| `OutFile` | the installer being written |

Only the roots' own paths are left out; the rest of a longer path on those lines is still scanned. Every other line
of `project.nsi`, a `WriteRegStr` line or a define such as `INST_DIRECTORY` among them, and all of
`NSIS.InstallOptions.ini` are scanned as they are, so a build root there is a finding.

### The symbols

`conjure_editor.pdb`, `conjure_editor_cli.pdb`, `conjure_shared.pdb` and `conjure_freetype.pdb` carry every absolute
path of the build: the build tree, the .NET host headers, Visual Studio and the Windows SDK, and the temporary files of
the linker. The MSVC linker writes `lnk{GUID}.tmp` files into `TEMP` and records their paths, so the script builds the
Development tree with `TEMP` and `TMP` in `<development tree>/link_temp`. The symbols zip therefore names the build tree, never the account's
temp folder. The binaries themselves name their `.pdb` by file name alone (`/PDBALTPATH:%_PDB%`, from
`CONJURE_TRIM_BUILD_PATHS`). Because `conjure_shared.pdb` names the .NET host headers' folder, the release workflow
builds in a release folder outside the runner's work folder and installs .NET inside it, so the symbols name that
folder, Visual Studio and the Windows SDK, and no folder of the runner
([The package jobs](continuous-integration.md#the-package-jobs)).

Before it zips them, the script reads every `.pdb` for the account and its folders and refuses symbols that name
them. A temp folder in a finding means that the binaries were linked outside the script, as in a tree built by hand
and packaged with `--skip-build`: delete `conjure_editor`, `conjure_editor_cli`, `conjure_shared` and
`conjure_freetype` from that tree's `bin/` and run the script without `--skip-build`, which links them again with
`TEMP` in the tree.

<a id="local-symbols"></a>

A checkout inside the home folder puts the home folder, and with it the account's name, into every `.pdb`, so a
local run on such a machine always fails that check. `--local-symbols` is for such a run:

- the findings are listed instead of failing the run;
- the zip is written as `<development tree>/local_symbols/Conjure-<version>-windows-x64-symbols-LOCAL-ONLY.zip`,
  in a folder emptied first and outside `packages/`, so no zip that names the account carries the name a release
  uploads;
- after its final listing the script repeats that the zip is for this machine only.

The flag changes nothing else: findings in the packages and in the smoke test still fail the run. The release
workflow never passes it.

> [!WARNING]
> Never publish a `-LOCAL-ONLY.zip`: it names the account that built it. A release builds its symbols without
> `--local-symbols`.

### The Linux archive

CPack's archive generator writes the account that ran it into every tar header: the uid, the gid, and the user and
group names. After cpack, the script rewrites the `.tar.gz` so that every member is owned by uid and gid 0 with no
user or group name, and keeps each member's name, type, mode, modification time, link target and content, in order.
The gzip header names no file and no time. The smoke test refuses a `.tar.gz` with a header that names an owner (a
uid or gid other than 0, or a user or group name other than none or `root`) before it unpacks it, and its findings
never quote a name.

## Cutting a preview

A preview is cut by the release workflow, `.github/workflows/release.yml`, which runs `tools/package_editor.py` on
Windows and on Linux and leaves every package in a draft. [Continuous Integration](continuous-integration.md)
describes its jobs.

1. Make sure the commit has the version to release: `project(Conjure VERSION x.y.z)` in the root `CMakeLists.txt`.
   A run of the script on your own machine takes the same steps first:
   `python tools/package_editor.py --label preview.1 --local-symbols`.
2. Start the workflow in one of two ways:
    - push a tag `v<version>-<label>`, such as `v0.1.0-preview.1`, that names the commit to release; or
    - run the **Release** workflow by hand on that commit with a label (`preview.1` by default). The tag
      `v<version>-<label>` must not exist yet; the draft gets it when it is published.
3. The package jobs build, package and check both platforms in a release folder outside the runner's work folder and
   upload the files of its `build/package-<dev preset>/packages/`, kept as artefacts of the run for one day. A
   draft-release job then creates a draft pre-release for the tag `v<version>-<label>`, titled
   `Conjure <version>-<label>`, and uploads every package and checksum. A draft of the same tag that already exists
   is refused: delete it on the Releases page and run the workflow again. A manual run with `draft: false` (the box
   **Make the draft release** cleared) builds and checks the packages and makes no draft.
4. A maintainer reads the draft, the symbols zip included, and publishes it. Publishing a draft that a manual run made
   creates its tag; the run that tag starts finds the release published and builds nothing.

> [!IMPORTANT]
> The label holds letters, digits and dots only, and the version in a tag must be the project's. The script refuses
> anything else before it builds, and a manual run of the workflow checks the label before any package job starts.

## Tests

| CTest entry | Label | What it holds |
|---|---|---|
| `build.package_tool` | `tools` | `tools/tests/test_package_editor.py`, on fake packages and trees with no build: the tag and label rules, the package name and checksums, the layout check (one case takes out the runtime component and its notices, `Conjure.Ui.dll` and `engine/`, and expects each to be named), the everyday tree's refusal and the undo line printed after a failure, the build-path findings and dependency roots, the machine folders and both scans, how each package file is read, `--local-symbols`, the tar header rewrite, the reading of the editor's responses, and that each release job's cleanup step deletes the folder its copy step made |
| `build.package_managed_rule` | `build` | `cmake/ConjurePackagingChecksProbe.cmake` in script mode: when a missing managed SDK stops the configure and when it only says so |
| `runtime.distribution_path_options` | `runtime`, `build` | `cmake/ConjureDistributionPathsProbe.cmake` in script mode: the path options of Distribution and of a trimmed tree for every compiler family, the dependency roots included |

`conjure_editor_tests` also holds a `[process]` case that copies the build's editor into a scratch folder, as an
installed editor lies, beside a `player/` without the runtime: `--export` fails and names the runtime, while
`--distribution` and `copyRuntime` set to `false` both export. The smoke test runs the same paths on the packaged
editor.

## Related

- [Building and Configuration](building-and-configuration.md): the build options, the presets and the packaging trees
- [Continuous Integration](continuous-integration.md): the release workflow
- [The AI control protocol](../editor/editor/guides/ai-protocol.md): `project.export`, `--export` and `--distribution`
- [Export and diagnostics](../engine/engine/guides/export-and-diagnostics.md): what an export copies into a game
- [engine_version.h](../engine/engine/engine-version.md): `engine_release_version_string()`

<a id="contents"></a>
<!-- doc-content:body:end -->
