[Engine](../../../engine.md) → [Engine](../../engine.md) → [Engine: the application and the frame](index.md)

# Export and diagnostics
<!-- doc-template:guide -->

|---|---|
| Name | Export and diagnostics |
| Module | Engine |
| `#include` | `conjure/engine/diagnostics/check_registry.h`, `conjure/engine/export.h` |
| Overview | [Engine](../../engine.md) |

<!-- doc-content:purpose:start -->
Two small services of the engine module: `export_pipeline` in `conjure/engine/export.h` turns a development
project into a standalone folder the runtime can run, and `check_registry` in
`conjure/engine/diagnostics/check_registry.h` collects the pass / fail checks a sample or a test scene reports
about itself (the C# `Diagnostics.Check` writes here).
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
Usage and complete examples are described in the reference sections below.
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Export a project from code | `export_pipeline pipeline(app.context()); pipeline.run(settings)` |
| Export while the host keeps drawing | `pipeline.begin(settings)`, then `run->advance_frame(export_wait::POLL, more)` each frame until `run->finished()` ([Exporting over several frames](#exporting-over-several-frames)) |
| Export from the editor | `conjure_editor --headless --project <dir> --trust-project --export <out>` (on Windows `conjure_editor_cli`, the console twin a shell waits for; `--trust-project` answers for a project the editor has not been told to trust, C++ guide: [Project trust](../../../editor/editor/guides/headless-and-commands.md#project-trust)) or the `project.export` command |
| Choose what goes into the folder | `export_settings`: `alwaysInclude`, `copyRuntime`, `copyShaders`, `publishManaged`, `buildNativeModule`; the project's own `assets.always_include` ([What scripts name](#what-scripts-name)) |
| Run the finished game before it replaces anything | `export_settings::checkStartup` ([The startup check](#the-startup-check)) |
| Replace an exported game | `export_settings::replaceEarlierExport`, once the person agreed ([Exporting into the same folder again](#exporting-into-the-same-folder-again)) |
| Put each export into a folder of its own | `export_settings::requireNewDirectory` ([Exporting into the same folder again](#exporting-into-the-same-folder-again)) |
| Know what was written | the returned `export_report` |
| Know why a font or a runtime component ships | `export_report::notes`, also logged as `export: ...` ([The game UI in an export](#the-game-ui-in-an-export)) |
| Report a check from engine code | `context.checks->report(name, passed, detail, frame)` |
| Assert every check passed | `checks.all_passed()`, `failed_count()`, `records()` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Exporting

`export_pipeline` reads the project from the supplied `engine_context`. For `project.export`, the editor
copies the context for the duration of the call and points it at the current editor project. The copy uses
the project's current scripting export mode and debug symbol setting while retaining the host's scripting
availability. This leaves the running application's configuration and services unchanged.

The asset database and module manager still use the settings loaded when the project opened. If the
assets directory or module settings have changed,
[`project.export`](../../../editor/editor/guides/ai-protocol.md#deleting-scenes-and-exporting)
returns `NOT_AVAILABLE` before starting the pipeline. Reopen the project to load the new assets or modules. Another
spelling of the same assets folder (a trailing separator, another letter case on a volume that ignores case, or a link
to it) needs no reopen.

`export_pipeline::run(settings, progress)` runs six steps and announces each through the optional
`progress_fn(step, fraction)`; the first step that fails ends the export. The returned report lists, in step order,
the steps that did work in `export_report::steps` and the ones that had nothing to do in
`export_report::skippedSteps`, so every step is in one of the two lists. The last column says when a step is
skipped. The editor's `project.export` answers with the `steps` list alone: its response has no `skippedSteps`.

| Step | What happens | Skipped when |
|---|---|---|
| `build_game_module` | builds the game's C++ add-ons in Distribution through CMake ([Building the C++ add-ons](#building-the-c-add-ons)) | the project has no C++ add-on to build, or `buildNativeModule` is false (a warning names each add-on whose last build was copied) |
| `cook_assets` | uses one scan to choose the startup scene and both always-include lists and to run `asset_cooker::cook_scanned`. With no known startup scene it uses `includeAll`. The sweep skips `never_packed()` types and warns about stray files with no importer or missing sources. Any other asset in the sweep that cannot cook fails the step, and so does a stray or missing file that a packed asset needs. See [What scripts name](#what-scripts-name) and [The game UI in an export](#the-game-ui-in-an-export) for extra roots. Writes `cooked/content.cpak`, `cooked/manifest.json`, and `CONTENT_NOTICES.txt` when licences require notices | never |
| `publish_managed` | publishes the bootstrap or stages the prebuilt SDK, then builds the [game assembly](#the-game-assembly) against it in Release if a scripts project was selected. The export omits assembly XML documentation and keeps symbols only when `scripting.debug_symbols` is true. | `publishManaged` is false, scripting is off, or neither `bootstrapProject` nor `prebuiltManagedDirectory` is supplied (a warning in the last case) |
| `export_modules` | checks the shipping list and writes `capture_export_layout()`'s result for `DISTRIBUTION`. Before step 1 the pipeline checks for failed loads or reloads, faults, rejected manifests, missing required modules, and dependencies on editor-only modules. It warns about unloaded optional project modules. | the context has no module manager |
| `copy_runtime` | copies `conjure_runtime` under the game's own name (`game_file_stem()`, C++ guide: [The project file](running-the-engine.md#the-project-file)) and `conjure_shared` from `distributionDirectory`, with them what an MSVC build placed there (`nethost.dll` and the Visual C++ runtime DLLs: every `vcruntime140*.dll` and `msvcp140*.dll` except the debug runtime) and the licence notices `THIRD_PARTY_NOTICES.txt`, plus `shaders/` unless `copyShaders` is false (every `index.json` and `.dxil` / `.spv` blob, subfolders included; the build's `.d` depfiles are left out; a `distributionDirectory` without `shaders/index.json` refuses the export before it writes anything), and the library of each runtime component the cooked content needs, with its notices ([Runtime components in an export](#runtime-components-in-an-export)). `cooked/program.json` records the program's file name and identity, and `export_report::runtimeFile` its file name | `copyRuntime` is false, or `distributionDirectory` is empty (a warning says so) |
| `write_project` | writes `<out>/project.json` with `"cooked": true`, `cooked_root = "cooked"` and `runtime_components` ([The project file](running-the-engine.md#the-project-file)): each module binary shipped, with its file identity, the C# runtime when managed code was published, the system's Vulkan loader when the project renders with `AUTO` or `VULKAN`, the window system, the audio backends when audio is on, and each runtime component `copy_runtime` copied; once `publish_managed` published managed code, `scripting.assembly` names the game assembly in `managed/` ([The game assembly](#the-game-assembly)); `ui.default_font` is kept only when the pack holds that family; `modules.search_paths` is `["modules"]`, and `modules.required` loses the editor-only modules, with a warning for each | never |

```cpp
#include "conjure/engine/export.h"

engine::export_pipeline pipeline(app.context());          // a running application over the project
engine::export_settings settings = {};
settings.outputDirectory = "C:/builds/rolling_course";
settings.distributionDirectory = "C:/conjure/build/windows-msvc-dist/bin";
settings.alwaysInclude = {"assets://data/levels.bin"};  // cooked in addition to the scene closure
core::result<engine::export_report> report = pipeline.run(settings, [](std::string_view step, f32 done) {
    CONJURE_LOG_INFO(LOG_GAME, "export {} ({:.0f} %)", step, done * 100.0f);
});
CONJURE_TRY(report);
CONJURE_LOG_INFO(LOG_GAME, "{} assets, {} bytes", report->assetCount, report->packBytes);
for (const std::string &skipped : report->skippedSteps) {   // the steps that had nothing to do
    CONJURE_LOG_INFO(LOG_GAME, "export skipped {}", skipped);
}
```

The exported folder runs with the program named after the game, or with `conjure_runtime --project <out>`; headless,
`--headless --frames 60` is the smoke test the integration suite runs (C++ guide:
[The runtime](../../runtime/guides/index.md)). A headless run executes no C#: add `--scripting` to smoke-test a scripted
game with its scripts running, on a machine with .NET.

> [!IMPORTANT]
> The pipeline needs a *development* project: a cooked folder has no asset database and `run()` answers
> `INVALID_STATE`. Run it outside a frame, or advance it over frames, as the editor does for `--export` ([Exporting over
> several frames](#exporting-over-several-frames)). The output must be a folder of its own: the project directory itself
> or a folder inside the assets root or a loaded module's content folder is `BAD_ARGUMENTS` (`<project>/export` is
> fine).

### Game Icons

When copying a player for Windows or Linux, `copy_runtime` stages the PNGs in `cooked/icons/`
before recording the program's identity in `cooked/program.json`. The shipped project omits the
source `icon` path. If space is tight, the export can skip the icons with a warning.

On Windows, `game_icon::embed` updates a private copy, verifies the `GLFW_ICON` group and each
image, and then replaces the staged player. It leaves a signed program alone. Sign a separate
copy after export, since a later export checks the previous program against the recorded identity.

On Linux, `game_icon::launcher_id` derives a name from the game name. The desktop entry uses
that name for `Exec`, `Icon`, and `StartupWMClass`. `INSTALL.txt` explains how to link the program
on the desktop session's `PATH` and install the icons and entry under `XDG_DATA_HOME`.

### Building the C++ Add-Ons

Step 1 builds the project's own modules that ship with a binary: the one in the project's folder
(`<project>/module.json`), and the loaded ones in its module folders (`modules.search_paths`). A plugin of the engine is
never built. How an add-on is built depends on what the project holds:

| The project has | What step 1 does |
|---|---|
| a CMake build preset in the project file, `"extensions": {"build": "<preset>"}` | one `cmake --build --preset <preset> --config Distribution` in the project's folder, for all add-ons |
| no preset, and an add-on with a `build/` folder that CMake has configured | `cmake --build <module>/build --config Distribution` for each of them |
| neither, but a `CMakeLists.txt` in the add-on's folder | the export is refused before it writes anything: `EXPORT_FAILED` names the add-on and what to set up |
| none of these | it came as a finished binary, which ships as it is; a line in the log names it |

The build has to offer the Distribution configuration, and Development too, since the editor's `module.build` builds in
the same tree: use the generator Ninja Multi-Config or Visual Studio. Ninja and Makefiles build a tree of one
configuration and ignore the one they are told, so such a build ends well without a Distribution binary, and an old one
must not ship as the new one. How step 1 notices that depends on who builds:

- **In `<module>/build`** it reads `CMakeCache.txt` before the first cmake and again after the last. Ninja Multi-Config
  and Visual Studio fail by themselves without a Distribution configuration. Xcode has to list it in
  `CMAKE_CONFIGURATION_TYPES`, and any other generator has to have it as `CMAKE_BUILD_TYPE`. The binary stays where it
  is, so one that is up to date is not linked again. It has to be there after the build. When `CMAKE_BUILD_TYPE` is
  empty or missing, the `CMakeLists.txt` may choose Distribution itself: step 1 moves that add-on's binary aside, as
  with a preset, and only a new one passes.
- **With a preset** step 1 moves each existing Distribution binary to `<module>/bin/last_<file>`. Before CMake
  starts it writes an empty `.conjure-building-<file>` beside the backup, even for a first build. These files sit
  outside the folder that ships. An add-on with sources that gets no new binary fails the step. One without
  sources can use its finished backup, with a line in the log.

On success the exporter tries to clear the marker before deleting the backup. A failure to clear it warns
but still allows backup removal. On rollback or recovery, restoring a backup removes the partial output,
clears any marker, then moves `last_<file>` back. This also applies to a marked pair on a copy-only export.
Only for an **unmarked** pair without sources does an existing binary take precedence over the backup.

A marker without a backup requires a preset rebuild. The exporter moves any suspect output to
`.conjure-unfinished-<file>` before running CMake. The preset must supply a new file. On failure the marker
stays and the spare goes back only if the output is missing. A successful retry removes the spare. For a manual
repair, install a finished binary first, then delete the named marker.

A project that was copied or moved with its `build/` folders still has caches that name the first one. Step 1 compares
`CMAKE_CACHEFILE_DIR` with the folder the cache lies in, and fails before any cmake runs when they differ.

The binaries of the other configurations lie in folders of their own, and the editor loads a copy, so step 1 neither
overwrites them nor waits for them.

Two cmakes in one tree spoil each other's files, and a binary must not change while it is copied. `lock_addon_builds()`
takes `.conjure/addon_build.lock` in the project's folder. An export of a game with C++ add-ons holds it from before it
writes anything until step 4 has copied them, also with `buildNativeModule` false, and `module.build` while its cmake
runs. The other one, also in a second editor, is refused meanwhile.

On a failed CMake build, export and `module.build` call `addon_toolchain_advice`. With no `INCLUDE`
in the environment, a C1083, LNK1104, LNK1158, LNK1181, or RC Pass 1 diagnostic suggests starting the
editor from a Developer Command Prompt or using the Visual Studio generator. Output mentioning
`.vcxproj` suppresses that hint because MSBuild sets up the environment itself.

Before building or creating the output folder, export checks each project add-on with a binary for
this platform, excluding editor-only and engine modules. Its name and folder must match a registered
module. Reopen the project to discover a new one, even when skipping the build.

With `buildNativeModule` false nothing is built: the last Distribution build ships, and the report warns about each
add-on that has sources.

### Exporting over several frames

`run()` calls `begin()` and advances with `BLOCK` until the run finishes. To keep a window responsive,
start with `begin()` and use `advance_frame()` throughout the run. Supply a function that returns
false when the frame has spent its allowance for main-thread work.

```cpp
core::result<std::unique_ptr<engine::export_run>> started = pipeline.begin(settings, progress);
CONJURE_TRY(started);
std::unique_ptr<engine::export_run> exportRun = std::move(*started);
// On the main thread each frame, with a fresh allowance:
if (!exportRun->finished()) {
    unsigned remaining = 64;
    exportRun->advance_frame(engine::export_wait::POLL, [&] { return --remaining != 0; });
}
// once finished() is true:
core::result<engine::export_report> report = exportRun->take_result();  // the report, or CANCELLED / EXPORT_FAILED
```

- **Work between frames.** `advance_frame()` polls a worker for the captured cook and for file copies
  such as the player. The worker can ask the main thread to inspect members or publish metadata.
  The allowance is checked between those operations. `advance()` does the cook and copies inline.
  With either entry point, `POLL` lets the host draw while a build tool runs. The SDK probe
  (`dotnet --version`) can still block. So can collecting output if a child holds the pipe open after the tool exits.

- **The startup check.** With `checkStartup`, `write_project` starts the finished game on a thread of its own. The calls
  with `POLL` return at once until the game has ended, and `current_step()` is `check_startup` meanwhile
  ([The startup check](#the-startup-check)).

- **Progress.** The callback reports steps. Never call into the run or destroy it from that callback.
  Read `piece()` between frames for the current action. With a non-zero `total`, show `done` out of
  `total` in bytes when `bytes` is set, or as a count otherwise.

- **Failure and timeout.** A step or a tool that fails ends the run with the words `run()` has always used, and so does
  a tool that outlives `processTimeoutSeconds`: it is killed, with `POLL` as with `BLOCK`. `take_result()` then gives
  the error; it gives the report or the error once, and `INVALID_STATE` before `finished()` and after the first call.

- **Cancelling.** To stop a windowed export, call `cancel_frame()` each frame until `finished()` is true.
  This lets the worker stop between operations. `cancel()` and destruction of an unfinished run wait
  for it. A cancelled run reports `CANCELLED` through `take_result()`.

- **Modules.** The modules that ship are the ones loaded when `begin()` is called. A host that advances over several
  frames can unload or load a module in between, which `run()` never allows. `cook_assets` asks before it cooks, and
  `export_modules` before it copies the modules: when the modules that ship are no longer the same, the step fails with
  `EXPORT_FAILED` and names them ("the project's modules changed while the export ran (no longer loaded: extras); load
  them again before you export, or the game ships without them"). A second export ships what is loaded then, so load the
  module first; when modules were only added, the message ends in "export again". A module unloaded and loaded again in
  between changes nothing.

- **What the run holds.** Copies of the project and the engine configuration taken at `begin()`, so a change to either
  after that does not reach the export, and pointers to the engine's asset database, job system and module manager: use
  it on the main thread, only where `run()` may be called, and destroy it before the engine shuts those down. Only one
  run may be active for an output directory, in this process or another. A second one is refused with `EXPORT_FAILED`:
  by `begin()`, or by its `cook_assets` when both had begun. When the first has finished by then, the second finds its
  game and answers `ALREADY_EXISTS`, unless it may replace one.

### The startup check

With `export_settings::checkStartup` the export runs the finished game before it moves into `<out>`, so a game that does
not start never replaces one that does. The field is false by default. `project.export` sets it unless its
`checkStartup` argument is false, and `--export` unless `--no-check-startup` is given. The check is a part of
`write_project`: the progress callback is told `check_startup`, but `steps` and `skippedSteps` do not name it.

The game runs from the staging folder without a window or sound, for 60 frames, with its scripts when the project
enables scripting (C++ guide: [The startup report](../../runtime/guides/index.md#the-startup-report)). Its working
folder and the variables that name the user's home, settings, and temporary folders point to a folder of its own in the
system's temporary directory, which the export removes afterwards. That protects the person's saved games, but it does not
confine the game: code that writes to any other path does so.

`export_report::startupCheck` holds the result, an `export_startup_check`. `export_run::startup_check()` gives it too,
also after `take_result()` returned an error.

| `status` | What it means |
|---|---|
| `disabled` | `checkStartup` is false |
| `passed` | the game ended cleanly after 60 frames, with the startup scene loaded when the project names one, and no script failed |
| `failed` | `cause` names the first failure, `exitCode` the code the game ended with |
| `timedOut` | another program held the executable for 30 seconds, or the game went 30 seconds without progress |
| `cancelled` | the export was cancelled while the game ran |
| `skipped` | on Windows, the staged program's path is too long to start it; a warning says so, and the export goes on |
| `noPlayer` | the export copied no runtime, so there is nothing to run |

A check that fails or times out ends the export with `EXPORT_FAILED` naming `check_startup`, and `<out>` is as it was.
Before the move the export also compares the staging folder with what it was before the game ran. A game that added,
changed, or removed a file there fails the export in the same way, even when the check passed.
The wait for a locked executable ends at launch. The game gets a fresh 30 seconds then, and
again each time the runtime reports further progress.

**Asking a person.** A host that polls can let somebody keep a game that failed. Create an `export_review`, keep it
alive, and give it to `export_settings::review`:

```cpp
const std::shared_ptr<engine::export_review> review = std::make_shared<engine::export_review>();
settings.checkStartup = true;
settings.review = review;                    // a weak pointer: the host owns the review
// after advance(export_wait::POLL):
if (review->failure.has_value() && !review->keep.has_value()) {
    draw_question(*review);                  // sets review->keep once somebody answered
}
```

The run waits until `keep` has a value. True moves the export into `<out>` with a warning that begins "Kept despite the
failed startup check."; false ends it with `CANCELLED`, and so does letting go of the review. With `export_wait::BLOCK`
nobody is asked: a failed check fails the export.

The review also remembers what `<out>` held when the export first looked at it. When anything there changes before the
move, the export stops with "The export folder '<out>' has changed. Check its contents and export again." A host that
asks before it replaces a game passes the same review to both exports, the refused one and the one with
`replaceEarlierExport`, so the second is held to what the first one saw.

### Exporting into the same folder again

The steps write into `<out>/.conjure_export/new`, and the end of `write_project` moves the finished export into `<out>`
by renaming. Until then an earlier export in `<out>` is whole and can be played, and an export that fails or is
cancelled leaves `<out>` as it was.

An export replaces an earlier one only when `export_settings::replaceEarlierExport` is set. Without it a folder that
holds an exported game is refused with `ALREADY_EXISTS` before any work, so a host asks the person first. The export
looks again when `cook_assets` begins and before the move, so a game that appeared in the folder meanwhile is not
replaced unasked either:

```cpp
settings.replaceEarlierExport = true;       // the person said yes
```

- **Which folder.** `<out>` holds an earlier export only when its `project.json` is a JSON object whose `"cooked"` is
  `true`: `write_project` writes it, and a development project never has it. A folder with a `.cnjr` file holds a
  project, whatever else is in it, and is refused with `BAD_ARGUMENTS`. So is one whose `project.json` is any other JSON
  object, which is a project from before `.cnjr` files, and one whose `project.json` is no JSON object, such as one with
  a comma too many: it may be either.
- **What goes.** What an export writes directly in `<out>`: the folders `cooked/`, `managed/`, `modules/`, and
  `shaders/`, with everything in them, `project.json`, `CONTENT_NOTICES.txt`, and the files `copy_runtime` copies (the
  game's program, `conjure_shared`, `nethost.dll`, `THIRD_PARTY_NOTICES.txt`, the redistributable Visual C++ runtime
  DLLs, and the runtime components' libraries), so a component or a font credit the new export no longer needs does not
  stay behind. A symbolic link, or a junction on Windows, is removed as a link and what it points at stays. An entry of
  the other kind is not the export's and stays: a link or a file named like one of those folders, a folder named like
  one of those files.
- **The program.** `cooked/program.json` says which program the earlier export wrote, so it goes also when the game has
  another name now. An export without that file, from before programs were named after the game, is known by the fixed
  name `conjure_runtime`. The export replaces the program only while it is the file that was recorded. A program that
  changed since, or a file of your own with the new program's name, is refused with `EXPORT_FAILED`: "Cannot verify
  '<file>' as part of the previous export. Move it aside, or choose another export folder."
- **What stays.** Everything else in `<out>`, such as a player's saved games or a readme.
- **A new folder each time.** With `requireNewDirectory` the export makes `<out>` itself, and fails with `EXPORT_FAILED`
  when anything has that name already. `project.export` sets it for `appendTimecode`, after it chose a name with the
  date and the time.

Two guards keep `<out>` whole. With both, only files that the new export has as well are replaced, and a warning in
`export_report::warnings` names the entries that stay; both stay silent when `<out>` holds none of the names above:

1. **The folder is not an earlier export**: it has no `project.json`. What the new export does not write again ships
   with it, and goes with the next export, for which the folder holds an exported game: the warning says so. A second
   warning names the files there that the export replaced.
2. **The export reads from the folder**: `<out>` is, or holds, the distribution directory, the prebuilt SDK, the
   project or the running program's own folder (the editor's, for an export into it). Replacing the folders would
   remove the runtime, the SDK or the project the export copies. The warning names that folder.

When the earlier export's runtime went (the files `copy_runtime` copies, or `shaders/`) and this export copies none
(`copyRuntime` is false or `distributionDirectory` is empty), a warning names the removed files and says that the game
in `<out>` does not start until an export copies the runtime again.

> [!WARNING]
> On Windows a game that runs from `<out>` holds its files. `begin()` and `run()` then refuse with `EXPORT_FAILED`
> naming the file, before any work. A game started while the export runs is found before the move: `run()` looks again
> for about two seconds, since a virus scanner holds a file for a moment, and then fails, and the earlier game stays. An
> `export_run` advanced with `export_wait::POLL` waits. `waiting_for()` is then a sentence to show, which names the
> file, and the export finishes with the first `advance()` after the program that uses it was closed. A folder that an
> Explorer window or a terminal shows does not stop the move; it can stay behind, empty. Linux and macOS replace the
> files of a running game, which keeps the old ones until it ends.

**Killed exports.** When the process dies during the move, `<out>` holds parts of two exports. `project::load` refuses
it with `PROJECT_INVALID`, and `repair_interrupted_export(<out>)` puts the earlier files back; every export into `<out>`
begins with it. It also removes what an export left that died before the move. A folder `.conjure_export` that no
export made is refused with `ALREADY_EXISTS` and kept. You can delete `.conjure_export/new` to free the drive; keep
`.conjure_export/previous` and `state.json`, which hold the earlier game until the repair. When something keeps the
earlier files from going back, the error names it and that folder, and the next repair goes on from there.

The editor tracks restored folders per open project, including repairs made on opening. Each folder appears
once in the export warnings. A Replace question, cancellation, or failed export leaves the list intact. A
successful export with a reply clears the reported list.

The repair removes a file from `<out>` only when it has the size and the write time that `state.json` lists for the one
the export put there, or when it is a copy of the one in `.conjure_export/previous`, byte for byte: copying that folder
back by hand and then opening the project or exporting again is fine. Any other file, such as the earlier game's that
somebody moved back, stops the repair before it changes anything, and the error names every one. When
`.conjure_export/previous` holds no files then, the error says that `.conjure_export` can be removed. A `state.json`
that cannot be read, or that names a path outside `<out>`, stops it too. No later export can use that file either: the
error says to move the files in `.conjure_export/previous` back or somewhere else, then to remove `.conjure_export`.

**A power cut** costs neither game. The new files are flushed to the storage device before the first rename, and the
earlier ones are deleted only after `state.json` says that the move is complete. The flush has the limits of
`write_file_atomic` ([Files](../../core/guides/files.md)). On Windows it waits about two seconds for a new file that
another program holds. One that cannot be flushed then ends the export like one that cannot be renamed.

A link named like a folder the export writes (`cooked/`, `managed/`, `modules/` or `shaders/`) is refused with
`EXPORT_FAILED` before any work: it can lead to another drive, where the move could not rename.

**Free space.** An export is refused before the first step, with how much is missing, when the drive of `<out>` has
less room than the files `publish_managed`, `export_modules` and `copy_runtime` copy need, and after `cook_assets` when
the pack left too little for them. Until the move the drive holds both exports: an earlier one larger than the free
space is a warning.

### The game assembly

With managed publication requested and scripting enabled in the engine or project, the pipeline checks for
old sources before creating the output directory. C# files left in the older `<project>/scripts` folder stop
the export. Move them with `project.move_scripts`. A stray C# file directly in the project root produces
a warning. If no `scriptsProject` is set, eligible sources in the assets select the root `Game.csproj`.

For that project, export rejects scripts in linked folders, sources that resolve outside the assets, and paths
the Assets panel cannot list. It creates a missing project file and builds into `<out>/managed` with separate
intermediates. For a project that already references `Conjure.Managed`, export can add a missing `Conjure.Ui`
reference. It reports the edit, or warns and tries the build anyway if it could not update the file. The
managed commands set `ContinuousIntegrationBuild=true` and `EnableSourceLink=false` and map build paths.

Both Play and export pass `-p:EnableDynamicLoading=true` when building the game's C# project. This copies
runtime package dependencies beside the game assembly even if an older project omitted the setting or set
it to false. The override leaves the file unchanged and applies only to the game build, outside the SDK publish.
A framework-dependent publish omits the apphost.

The injected targets reject outside sources (`CONJURE001`) and project references (`CONJURE002`). Export checks
the compiler's list against the asset database. A missing or unreadable list fails the export. If a source
is still unknown after a rescan, export fails if the file still exists. An omitted script or a change in
script paths, sizes or write times since cooking began draws a warning. Export again after the files settle.
An explicit `scriptsProject` other than the root game project uses its own source rules.

After managed publication, `write_project` selects the runtime assembly as follows.

| The project's `scripting.assembly` | The exported `scripting.assembly` | Warning in the report |
|---|---|---|
| names a file | `managed/<the file name it ends in>`, published or not: the project's own path lies outside the export, so this one is never worse | when `publish_managed` did not publish that file. It says that `scripting.assembly` must name the assembly the scripts project builds, and ends with what the exported game then does. With scripting on, it stops at start-up with `SCRIPT_ASSEMBLY_LOAD_FAILED` while `scripting.required` is true, its default, and starts without its scripts while it is false. With `scripting.enabled` false, it starts without its scripts; a run with `--scripting` stops with `SCRIPT_ASSEMBLY_LOAD_FAILED` while `scripting.required` is true and starts without them while it is false |
| empty, with a `scriptsProject` | `managed/<stem of scriptsProject>.dll` (`managed/Game.dll` for `Game.csproj`), only when `publish_managed` published that file | when it did not: the key stays empty and the game runs without its scripts |
| empty, without a `scriptsProject` | empty | none |

A game whose `scripting.assembly` is empty starts without scripts, while a named assembly that is missing stops a
start with scripting on while `scripting.required` is true; so for a project that names none, the exported key stays empty rather than
name a file that is not there. Without published managed code the project's value ships unchanged.

### The Visual C++ runtime on Windows

A Windows build of the runtime with MSVC imports the Visual C++ runtime DLLs (the default, `/MD`; a build
linked against the static runtime imports none). An MSVC Distribution build (`windows-msvc-dist`) copies the
toolchain's redistributable ones next to `conjure_runtime`, and `copy_runtime` ships every `vcruntime140*.dll`
and `msvcp140*.dll` it finds directly in `distributionDirectory`, the debug runtime excepted:

| File | What it is |
|---|---|
| `vcruntime140.dll`, `vcruntime140_1.dll` | the compiler's runtime support; `conjure_runtime` and `conjure_shared` import both |
| `msvcp140.dll`, `msvcp140_atomic_wait.dll` | the C++ standard library; `conjure_shared` imports both |
| `msvcp140_1.dll`, `msvcp140_2.dll`, `msvcp140_codecvt_ids.dll`, `vcruntime140_threads.dll` | further parts of the same runtime, copied for a native game module that uses them (which of them exist depends on the toolset) |

The exported game then starts on a machine without the Microsoft Visual C++ Redistributable, and each export
grows by about 1.3 MB. The Universal CRT (`ucrtbase.dll`, the `api-ms-win-crt-*` names) is part of Windows 10 and
later and is not copied. Linux and macOS exports have no such files.

> [!NOTE]
> Microsoft permits shipping these DLLs next to the application. Copies shipped this way are not serviced by
> Windows Update: a fixed runtime reaches players only with a new export from a rebuilt Distribution.

> [!WARNING]
> A `distributionDirectory` without these DLLs (the `bin` of a Debug or Development build, which copies none, or
> of a Distribution build whose configure warned that it found no redistributable folder of the compiler's
> version) still exports, with a warning in `export_report::warnings`: that game starts only where the
> redistributable is installed. The pipeline judges by its own build: the warning comes from one built with MSVC
> against the DLL runtime, and one built against the static runtime, or for Linux or macOS, says nothing. Only
> the two name patterns are shipped: a native game module that imports another redistributable library (the
> Concurrency Runtime `concrt140.dll`, an OpenMP runtime) must place it in the exported folder itself. The
> pipeline copies what it finds. In the folder of an earlier export it replaces that export's libraries
> ([Exporting into the same folder again](#exporting-into-the-same-folder-again)); from any other folder it removes
> nothing, so libraries already there stay until the folder is emptied.

> [!WARNING]
> The debug runtime is never shipped: Microsoft does not allow it to be redistributed. A file under the two
> patterns with a `d` directly after `140` or at the end of its name (`vcruntime140d.dll`, `msvcp140_1d.dll`,
> `msvcp140d_atomic_wait.dll`) stays in `distributionDirectory`, and `export_report::warnings` names every one
> that was left behind. A game exported from a Debug build therefore starts only where Visual Studio is installed.

### Licence notices

The engine files in an exported game are Conjure, under the Apache License 2.0, and the third-party software
linked into it (GLFW, Jolt, NVRHI, miniaudio and others), whose licences ask that their notices travel with the
binaries. Every build of the runtime writes them into `THIRD_PARTY_NOTICES.txt` next to `conjure_runtime`:
Conjure's notice and licence first, then one entry for each library that build links, with its licence text.
`copy_runtime` copies the file (`export_pipeline::NOTICES_FILE_NAME`) into the exported folder with the runtime,
so shipping the folder as it is covers the engine. The complete list for all platforms is
`THIRD_PARTY_NOTICES.md` in the source tree.

Two files cover what a game's content brings with it. When a runtime component ships, `copy_runtime` appends its
notices (`THIRD_PARTY_NOTICES.<id>.txt` from `distributionDirectory`, such as FreeType's) to the game's
`THIRD_PARTY_NOTICES.txt`. When the cooked content declares licences that ask for a notice, `cook_assets` writes
`CONTENT_NOTICES.txt` (`export_pipeline::CONTENT_NOTICES_FILE_NAME`) beside `cooked/`: a heading, a numbered list of
the entries' headings, then each entry in full under its headings. Notices whose text is the same after the heading line
are one entry, with a heading for each asset. Today the fonts are the content that does this:
each cooked font family's licence, copyright and licence text, as its font document declares them (C++ guide:
[Export inspectors](../../assets/guides/cooking-and-packs.md#export-inspectors)). Both files are listed in
`export_report::copiedFiles`.

> [!IMPORTANT]
> The two files cover the engine, its runtime components and the cooked fonts only. What else your game adds
> (native modules and the libraries they link, NuGet packages, art and audio) is yours to list: ship your own
> notices next to them. Keep both files when you repackage the folder into an installer or an archive.

> [!WARNING]
> A `distributionDirectory` without the file still exports, with a warning in `export_report::warnings` that the
> game carries no licence notices: point the export at the `bin` folder of a build, which holds it, or copy the
> file yourself. An export that does not copy the runtime copies no notices either. The .NET entry is the licence
> of the .NET installation on the machine that built the engine, also when another machine exports the game.

> [!WARNING]
> `EXPORT_FAILED` names the step and the cause, and `<out>` is as it was before the export: nothing of the steps that
> had finished stays, and an earlier export there is whole.

### What scripts name

Export follows script fields independently of any loads during play. The cook's `extendRoots` reads each cooked
scene and prefab, makes each asset a script field names a root, and follows the prefabs it finds in turn.

- A saved script value can name an asset by ID or by path (`assets://scenes/level2.scene.json`), including in
  a list. A text path can therefore bring a file into the pack. Scene references count for packing even though the
  engine waits for a scene load request at run time.
- Fields marked as entity references are left out.
- An id that no asset has, or whose file is gone, is an export warning: `field 'Sound' of script 'Game.Spawner' on
  'Spawn point' in 'assets://scenes/start.scene.json' holds the id <id>, which is no asset of this project`. It says
  `of a script` when the entry has no stored class name. So is a path below a mount of the asset
  database that names nothing (`holds the path '...'`); other text with a scheme, such as a web address, is not, nor is
  an unknown id in a field the class declares as text. Each document has one warning for each such id or path.
- An asset that is there but cannot cook, such as one whose import failed, fails the step, as it does when a component
  names it.

The export also checks compiled project sources for whole path literals, field defaults, and asset members of C#
components. For paths constructed at run time, list each possible target in
`assets.always_include` (`project_description::alwaysInclude`): `scheme://path` each, inside the mount, else the project
does not open. The cook takes them with `export_settings::alwaysInclude`; one that names no asset is the export warning
`always_include '<path>' is not a known asset`. The step scans the asset database before it looks the list up, so files
that came or went without a file watcher (a headless editor, hot reload off) count as they are on disk. A listed file
whose type is never packed (`EXCLUDE_FROM_PACK`) is a warning: for a font file or licence text it names the `.font.json`
to list, for a script it says that scripts are compiled into `Game.dll`, and for the UI's contracts manifest that the
entry can go.

**Module content.** Step 2 includes the folders of the modules that step 4 ships. It searches below
`modules://<name>/` (`cook_settings::rootPrefixes`) and skips other modules (`skipPrefixes`). Unless
explicitly named, files whose importer returns `never_packed()`, including scripts and UI contracts
manifests, are skipped before the cook checks their metadata. The report warns about

- each folder after the first that `module.json` lists, and a first one that does not exist;
- a file no importer reads, also one without a `.meta` in a plugin outside the project, where the scan writes none;
- a font or UI document that nothing references.

A file needed by the cook that has no usable `.meta` fails the step. A folder that is the project's assets folder,
lies in it or holds it is not indexed as `modules://<name>/` assets: the files of the assets folder follow the rules for
`assets://`, and the report says nothing about such a folder. In the editor the module can still open its files through
`modules://<name>/`.

**Missing scripts.** After the cook, the export warns about every script entry in a shipped scene or prefab whose class
no script in the assets declares: `Missing Script: Game.Swing on 'Door' in 'assets://scenes/main.scene.json'.` The
export goes on, and the object ships without that script. Open the named scene or prefab to repair it, since a repair
changes only the open scene.

The export reads the C# sources and `.conjure/scripts/classes.json` for this and runs no game code. When a script cannot
be read to its end, it gives no such warnings. If the last known file of a class has changed since the last build in the
editor, the warning waits until the export has built the project's scripts, and comes only if that build succeeds. A
class only the compiler found is not reported.

### The game UI in an export

`cook_assets` cooks the game's UI from the project's `ui` settings (C++ guide:
[The project file](running-the-engine.md#the-project-file)). In the messages below, `<project file>` is that file's
name, such as `MyGame.cnjr`:

- **The registry.** The editor's next export picks up the registry set by `ui.create` or `project.set_settings`.
  The cook includes the registry through `alwaysInclude`, along with the documents it lists and their dependencies.
  An empty registry ships by itself. With no startup scene, `includeAll` still applies, and UI documents and fonts
  still [ship only when reached](../../assets/guides/cooking-and-packs.md#cooked-only-when-reached).
- **The default font.** A text node that names no font of its own draws with the family `ui.default_font` names.
  The font-use analysis runs as the cook's `extendRoots` (C++ guide:
  [Adding roots from the closure](../../assets/guides/cooking-and-packs.md#adding-roots-from-the-closure)): it reads
  every cooked UI document's text nodes, and the default family becomes a root only when one of them has no font of
  its own. A font a node names reaches the cook as a dependency of its document. Fonts are cooked only when reached,
  so a family that nothing names or uses, the engine font included, does not ship. A document that did not import is
  skipped here and fails the cook with its own error.
- **The engine font as a fallback.** With `ui.engine_font_fallback` true, the same analysis adds the engine font as soon
  as the cook holds another font. In a game with no other font it adds nothing.
- **What ships, and why.** `export_report::notes` has a note when a text node uses the default family, and one for each
  engine font in the pack: `'<font>' (<n> bytes cooked) is in the pack because <reason>`. The reason is the first of
  these that applies:

    1. what names the font itself: `node 'Score' of '<document>' names it`, `'<asset>' names it`,
       `<project file> assets.always_include names it`, or
       `field 'Font' of script 'Game.Hud' on 'Menu' in '<scene>' names it`;
    2. the default family: `node 'Score' of '<document>' has no font and <project file> ui.default_font names it`;
    3. a fallback chain: `it is a fallback of '<font>'`, the font that text draws with;
    4. the setting: `<project file> ui.engine_font_fallback is true`.

  A node with no name is named by its id, `node <id> of '<document>'`. `write_project` keeps `ui.default_font` in the
  exported `project.json` only when the pack holds that family, and `ui.engine_font_fallback` true only when the pack
  holds the engine font beside another font.

| Refusal | `EXPORT_FAILED` names `cook_assets` and... | Written |
|---|---|---|
| `ui.registry` or `ui.default_font` names no known asset | the key and its value: `<project file> ui.registry '<path>' is not a known asset`; this is checked before the cook | nothing |
| `ui.engine_font_fallback` is true and the database has no engine font | the key and the font's path; this is checked before the cook too | nothing |
| text with no font of its own, and no `ui.default_font` | `UI_NO_FONT: text with no font in node 'Score' of '<document>', ...; set a font on the node, or name a font document in <project file> ui.default_font`, naming every such node | no pack |
| a cooked font the font type's export inspector cannot read | the font, with `the cooked font cannot be read` in its reason, as [below](#assets-the-cook-refuses) | no pack |

### Assets the cook refuses

When members of the cook fail, the error's message names them, so that a caller of `project.export` and the Export
dialog show it whole:

```text
export step 'cook_assets' failed: 1 asset cannot be cooked, so nothing was written
'assets://fonts/title.font.json' (used by 'assets://ui/hud.ui.json'): its licence is not declared: set 'licence.type' in the font document
```

- The first five failures by path are listed, then `and <n> more, which the log names`. The cook logs every one as a
  `cook:` ERROR.
- `used by` names up to five users and how many more there are: the cooked assets that depend on it,
  `<project file> assets.always_include`, `<project file> ui.registry`, `the export's own always_include` for
  `export_settings::alwaysInclude`, and script fields. For a font it adds the documents that use it
  `through <project file> ui.default_font`, those that use it `through the fallback of '<font>'`, and
  `<project file> ui.engine_font_fallback`. An asset cooked only as the startup scene or as a module's content has no
  `used by`.
- A reason of more than three lines is cut there, with `(<n> more lines in the log)`.
- A file is one failure. Its sub-assets are left out when it failed itself, and stand together under its path when it is
  gone.

The reasons are the cook's own (C++ guide: [The cooker](../../assets/guides/cooking-and-packs.md#the-cooker)).

### Runtime components in an export

A runtime component ships only when the cooked content needs it: the cook's `runtimeComponents` name it (C++ guide:
[Export inspectors](../../assets/guides/cooking-and-packs.md#export-inspectors)). Today a `DYNAMIC` font family needs
`freetype`. `copy_runtime` copies that component's library (`conjure_freetype`, with the platform's prefix and
extension) from `distributionDirectory`, appends its notices to `THIRD_PARTY_NOTICES.txt` after a blank line, and adds
a note: `<library> (<n> bytes) ships because '<font>' needs the runtime component 'freetype': <reason>`. `<font>` is the
first cooked font that needs it, and the reason is one of [the reasons above](#the-game-ui-in-an-export), where the
default family reads `it is the default font of node '...' of '...' (<project file> ui.default_font)`.
`write_project` then lists the component in `runtime_components` with its file identity, and the exported game loads
it at startup (C++ guide: [Runtime components](running-the-engine.md#runtime-components)).

| Case | Result |
|---|---|
| the library or its notices file is missing from `distributionDirectory` | `EXPORT_FAILED` naming `copy_runtime`, the component, the file, and the asset that needs it; `<out>` is as it was before the export. A component never ships without its notices |
| the content names a component this engine does not ship | `EXPORT_FAILED` naming `copy_runtime`, the component and the asset |
| the export copies no runtime (`copyRuntime` false or no `distributionDirectory`) | a warning per component: `'<asset>' needs the runtime component '<component>', which step 5 did not copy; the exported project.json does not list it, so the game runs without it` |

Each note is also logged once at INFO, as `export: <note>`, so the editor's Console and a headless log show it.

## Diagnostics checks

`check_registry::report(name, passed, detail, frame)` is thread-safe and appends a `check_record` (`name`,
`passed`, `detail`, `frame`). `records()` copies them, `all_passed()` and `failed_count()` summarise,
`record_count()` counts and `clear()` empties. The engine creates one registry per application and publishes it
as `engine_context::checks`; `Conjure.Diagnostics.Check(name, passed, detail)` from a script lands in the same
registry, so a sample scene can verify itself and a test can read the verdicts after `step_frames`.

```cpp
engine::diagnostics::check_registry &checks = *app.context().checks;
checks.report("spawner.count", world.entity_count() == 500, "500 particles expected", app.time().frameIndex);
CHECK(checks.all_passed());
for (const engine::diagnostics::check_record &record : checks.records()) {
    if (!record.passed) {
        CONJURE_LOG_WARN(LOG_GAME, "check {} failed at frame {}: {}", record.name, record.frame, record.detail);
    }
}
```

> [!TIP]
> Report a check once, when the condition is decided, not every frame: the registry keeps every record.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `explicit export_pipeline(engine_context &)` | bind to a running application |
| `result<export_report> run(const export_settings &, const progress_fn & = {})` | the six steps |
| `result<unique_ptr<export_run>> begin(const export_settings &, const progress_fn & = {})` | the checks `run()` makes before step 1, then a run that has done no step yet |
| `void export_run::advance(export_wait)` | advance inline, polling or waiting for a build tool |
| `advance_frame(wait, more)`, `piece()`, `cancel_frame()` | advance, read progress, or stop a windowed export |
| `bool export_run::finished() const`, `string_view export_run::current_step() const` | the run's place |
| `const export_startup_check &export_run::startup_check() const` | the startup check so far, also after an error |
| `string_view export_run::waiting_for() const` | with `POLL`, what a person has to close before the finished export can move into place; empty otherwise |
| `void export_run::cancel()` | end the export now with `CANCELLED`, killing a running tool |
| `result<export_report> export_run::take_result()` | the report or the error, once |
| `result<bool> repair_interrupted_export(const path &)` | puts the earlier game back after an export was killed as it moved into place; true when files came back |
| `export_pipeline::STEP_NAMES` | the step names, in order |
| `static vector<string_view> export_pipeline::steps_with_work(const project &, const module_manager *)` | the steps that have something to do for this project, for a host that lists them before it starts |
| `export_pipeline::NOTICES_FILE_NAME` | `"THIRD_PARTY_NOTICES.txt"`, the licence notices `copy_runtime` ships |
| `export_pipeline::CONTENT_NOTICES_FILE_NAME` | `"CONTENT_NOTICES.txt"`, the notices of the cooked content `cook_assets` writes |
| `struct export_settings { outputDirectory, distributionDirectory, alwaysInclude, buildNativeModule, cmakeExecutable, publishManaged, dotnetExecutable, bootstrapProject, prebuiltManagedDirectory, scriptsProject, artifactsDirectory, runtimeIdentifier, copyRuntime, copyShaders, replaceEarlierExport, requireNewDirectory, checkStartup, review, processTimeoutSeconds }` | what and where |
| `struct export_report { assetCount, packBytes, contentHash, modulesExported, nativeModuleBuilt, managedPublished, steps, skippedSteps, copiedFiles, runtimeFile, startupCheck, warnings, notes, elapsedSeconds }` | what was done, which steps had nothing to do, how the startup check went, and why an optional piece ships |
| `struct export_startup_check { status, durationMs, frames, scene, scripts, exitCode, cause }` | one startup check ([The startup check](#the-startup-check)) |
| `struct export_review { failure, keep }` | a failed check, and the person's answer |
| `void check_registry::report(string_view, bool, string_view, u64)` | one verdict |
| `vector<check_record> records() const` / `bool all_passed() const` / `u64 failed_count() const` / `usize record_count() const` / `void clear()` | reading the verdicts |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Running the engine](running-the-engine.md), [Cooking, caches and packs](../../assets/guides/cooking-and-packs.md), [Loading and managing modules](../../modules/guides/loading-and-managing.md)
- C++ guide: [The editor](../../../editor/editor/guides/index.md) (`--export`, `project.export`), [The runtime](../../runtime/guides/index.md)
- 🛠 Handbook: [Engine module](../../engine.md)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
