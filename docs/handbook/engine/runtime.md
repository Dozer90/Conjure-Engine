---
kind: module
---

[Engine](../engine.md)

# Runtime
<!-- doc-template:module -->

|---|---|
| Type | Module |
| Namespace | `conjure::runtime` |
| Include Folder Path | `N/A` |
| Source Folder Path | `runtime/src` |

<!-- doc-content:purpose:start -->
`conjure_runtime` (`runtime/src/main.cpp`, `runtime/src/runtime_platform.h`, `runtime/CMakeLists.txt`) is the
standalone game executable: one thin `main` over `engine::application` that maps outcomes to exit codes,
makes sure the message behind an outcome reaches someone, and links `conjure::shared` and nothing else from the
engine. Every decision about configuration, startup, the frame and shutdown is the engine's (🛠 Handbook:
[Engine module](engine.md)); this chapter covers what the executable adds, its build, the Distribution stripping
check and its tests. `runtime/README.md` carries the finer notes.
<!-- doc-content:purpose:end -->

## Dependency Graph

![Runtime module dependencies](../../assets/diagrams/engine-runtime-dependencies.svg)



## Breakdown

<!-- doc-content:breakdown:start -->
### Contents

- [1. What main.cpp does](#1-what-maincpp-does)
- [2. Exit codes](#2-exit-codes)
- [3. Diagnostics without a console](#3-diagnostics-without-a-console)
- [4. Build and linkage](#4-build-and-linkage)
- [5. Distribution stripping check](#5-distribution-stripping-check)
- [6. Tests](#6-tests)
- [7. Runtime Behaviour](#7-runtime-behavior)
- [Related](#related)

### What main.cpp does

1. `runtime::utf8_arguments(argc, argv)` (the arguments as UTF-8; on Windows re-read from the wide command line
   with `GetCommandLineW` + `CommandLineToArgvW` and converted with `core::str::from_utf16`), then
   `engine::parse_command_line`. `--help` prints the runtime's usage line plus `engine::command_line_help()` on
   standard output and exits 0 before anything is loaded; when nothing reads standard output (the console-less
   Distribution build, double-clicked or started from a terminal) it also shows that text in an information box.
2. Takes `--startup-report` for the export check and rejects any remaining unrecognised arguments.
3. `--project` accepts a `.cnjr` file, a cooked `project.json`, or a project folder. In a folder with several
   `.cnjr` files, name the file explicitly. Without `--project`, the runtime looks only for `project.json`
   beside the executable. This lets a player start an exported game by double-clicking its program.
4. `application_desc::from_options` applies headless defaults, project settings, and the remaining flags
   in that order over the base configuration. It validates the result. If validation fails, the runtime
   tries the project again with only the headless choice retained to distinguish a bad setting from a bad flag.
5. Sets the Distribution log path and attaches the startup reporter if requested.
6. Constructs the application. With bindings built, it checks for a required .NET runtime on interactive
   launches and adds `bindings::scripting_bindings_subsystem`. It pushes `game_layer` onto the layer stack.
7. Calls `initialise()` and then `run()`. A failed start exits with code 1. A failed run reports its exit code.
8. After a successful run, finishes the startup report if requested. A failed check exits with code 2.

Messages the runtime prints itself go to standard error as `conjure_runtime: <message>`; everything else is the
engine's console log. Section 3 says where they go when there is no console.

### Exit codes

| Code | Name | Cause |
|---|---|---|
| 0 | `OK` | `run()` finished (`--frames` reached, window closed, `--help`) |
| 1 | `INIT_FAILURE` | Required .NET runtime missing or `application::initialise()` failed |
| 2 | `RUNTIME_FAILURE` | Project missing, unreadable, malformed, invalid, or too new. Also a failed frame or startup report. |
| 3 | `BAD_ARGUMENTS` | Invalid arguments, a flag that makes the configuration invalid, or neither `--project` nor an adjacent `project.json` |
| 4 | `DEVICE_LOST` | the graphics device was lost during a frame (no recovery in v1) |

### Diagnostics without a console

The runtime writes `conjure_runtime: <message>` to standard error. When a log file is available, the runtime
also records the error in the `runtime` category. A parsed `--log-file` overrides the defaults.
Debug and Development have no default file. In Distribution, a source project keeps `conjure_runtime.log` in its root folder.

An exported game in Distribution writes `games/<stem>-<hash>/conjure_runtime.log` under the player's state
directory. `game_file_stem` makes the game name safe for a filename. The 16 hexadecimal digits of the
FNV-1a hash of the full name separate games whose names give the same stem. Before the project loads,
the runtime uses the program name instead. If it cannot open a safe log there, it warns on standard error
and can still start the game.

| Platform | State Directory |
|---|---|
| Windows | `Conjure` under Local AppData |
| Linux | `$XDG_STATE_HOME/conjure` if the variable gives an absolute path, otherwise `$HOME/.local/state/conjure` |
| macOS | `$HOME/Library/Application Support/Conjure` |

On Windows, an ordinary error also opens a message box if there is no standard error handle. The box
includes the log path when set. `--help` uses an information box if standard output is unavailable.

A game with enabled, required, framework-dependent scripts on the .NET host needs the .NET 10 Runtime.
On an interactive launch, the runtime checks for `hostfxr` before initialising the application. If it is
missing, or startup reports `SCRIPT_RUNTIME_NOT_FOUND`, the error includes Microsoft's download address.
Windows shows it in a message box when there is no standard error or the game has a console to itself.
On a Linux desktop with no terminal on standard error, the runtime tries `zenity`, `kdialog`, then `notify-send`.
Headless runs and runs with `--frames` skip the early probe and the dependency dialog. They still give
the remedy on standard error and in any available log if startup finds the required runtime missing.

On Windows the executable also embeds `runtime/src/conjure_runtime.manifest`, whose `activeCodePage` makes UTF-8
the process code page (Windows 10 1903+): the engine turns the UTF-8 arguments into `std::filesystem::path`
through the narrow conversion, which uses that code page, so a project directory named in characters outside the
legacy code page loads instead of failing with `PROJECT_NOT_FOUND`.

### Build and linkage

`conjure_add_executable(conjure_runtime WIN32_GUI SOURCES src/main.cpp src/runtime_platform.h <backend> DEPS
conjure::shared...)`: the umbrella shared library and nothing else, so neither the editor libraries nor Dear
ImGui can reach it except through `conjure_shared`, and in Distribution the editor is off and ImGui is not
fetched. The Windows backend adds `user32` (`MessageBoxW`), `shell32` (`CommandLineToArgvW`) and the manifest.
`WIN32_GUI` hides the console window in Distribution only. The run path is the executable's own directory
(`$ORIGIN` / `@loader_path`) because `export_pipeline` step 5 places `conjure_shared` next to it. The target is
skipped when `conjure::shared` or `conjure::engine` is missing.

An MSVC Distribution build also places the Visual C++ runtime next to the executable: a `POST_BUILD`
step of `conjure_runtime` copies every `vcruntime140*.dll` and `msvcp140*.dll` of the toolchain's redistributable
folder into `bin/`, where export step 5 picks them up, so an exported game does not need the Microsoft Visual
C++ Redistributable. `conjure_msvc_find_crt_libraries()` (`runtime/cmake/ConjureMsvcRuntime.cmake`, probed on every
platform by the CTest entry `runtime.msvc_runtime_folder_rules`) asks `InstallRequiredSystemLibraries` for the
folder and accepts it only when its version (`.../Redist/MSVC/<major>.<minor>.<build>/<arch>/Microsoft.VC<n>.CRT`)
is not lower than that of the folder under `VCToolsRedistDir`, which `vcvars` and `tools/build.py` set, or than
the compiler's toolset (`14.<minor>` for `MSVC_VERSION` `19<minor>`) without one: CMake 3.31 answers a v145
compiler with the VC143 folder of a Visual Studio 2022 installed beside it, and an older library next to the
executable would be loaded in preference to the installed one. The fallback is the `VCToolsRedistDir` folder,
taken without comparing it with the toolset (Visual Studio versions the redistributable apart from the tools, so
its minor can be lower) as long as its path shows a version. When no folder passes, the configure prints a CMake
warning, nothing is copied and exports from that build warn in turn. Debug and Development copy nothing, the
Universal CRT is left to Windows, and `concrt140.dll` and `vccorlib140.dll` are not copied (nothing in the engine
imports them). The step runs when `conjure_runtime` links, so a library deleted from `bin/` by hand comes back
with the next link of the executable, not with the next build. The target property `CONJURE_MSVC_CRT_LIBRARIES`
lists the files for `tests/runtime`.

Every build, in every configuration, places `THIRD_PARTY_NOTICES.txt` next to the executable:
`conjure_ship_third_party_notices(conjure_runtime)` declares the copy as a build output the target depends on, so
the file is there after `conjure_runtime` was built and returns with the next build when it was deleted. Its
content is written at configure time by `conjure_write_third_party_notices()` from the notices registered in
`third_party/CMakeLists.txt`: Conjure's `NOTICE` and `LICENSE`, then every `RUNTIME` entry the tree uses and, in a
tree that builds the editor, the `EDITOR` entries, because that tree's `conjure_shared` holds Dear ImGui and
ImGuizmo. A Distribution tree names neither. Export step 5 copies the file with the runtime (🛠 Handbook:
[Setup and First Run](../getting-started/setup-and-first-run.md) section 11 for the tracked `THIRD_PARTY_NOTICES.md` and how to regenerate it).

### Distribution stripping check

`tools/check_distribution_symbols.py` lists the symbols of the Distribution `conjure_runtime` (symbol table and
imports) and of the `conjure_shared` library next to it (exports and symbol table) with `dumpbin /SYMBOLS
/IMPORTS /EXPORTS` or `llvm-nm` / `nm`, and fails when any names `conjure::editor`, a `conjure_editor*` binary,
the `ImGui` / `ImGuizmo` namespaces or an ImGui type. The `conjure::editor` rules match the fully spelled
namespace and the compressed forms of a parameter or return type inside a non-editor symbol: MSVC's
back-reference (`...editor_layer@editor@3@...`) and Itanium's substitution (`...NS_6editor12editor_layerE`); the
self-test fixtures carry real MSVC and clang manglings of both, and the self-test prints the number of
expectations it ran. The engine's own `imgui_layer` / `set_imgui_draw_data` are not findings. Exit codes: 0
clean, 1 findings, 2 usage or tool failure, 77 when the directory is not a Distribution build.
`tests/runtime/CMakeLists.txt` registers `runtime.check_distribution_symbols_tool` (the self-test, always) and
`runtime.distribution_symbols` (label `process`) when the build directory is a Distribution one, a multi-config
build, or `CONJURE_DISTRIBUTION_BUILD_DIR` names a built Distribution directory. The nightly `distribution-export`
job runs it after building `windows-msvc-dist` and `linux-gcc-dist`.

```
python tools/check_distribution_symbols.py --build-dir build/windows-msvc-dist
```

### Runtime Behaviour

- A folder with one `.cnjr` file opens that file even beside `project.json`. For an older, uncooked
  `project.json`, the error suggests a new name. Open it in the editor to rename it, or rename it yourself.
- `--headless` leaves scripts off unless `--scripting` is given. The export check adds this flag when the
  exported project enables scripts.
- `--startup-report` takes an absolute path to a new file and requires `--headless`, `--frames 60`, and
  `--log-file`. The JSON records progress, completed frames, scene and script states, and completion.
  Quitting early or a script exception fails the check even if `run()` returned zero.

### Related

- README: `runtime/README.md`
- C++ guide: [The runtime](runtime/guides/index.md), [Export and diagnostics](engine/guides/export-and-diagnostics.md)
- 🛠 Handbook: [Engine module](engine.md), [Building and Configuration](../development/building-and-configuration.md), [Continuous Integration](../development/continuous-integration.md), [Testing and Benchmarks](../development/testing-and-benchmarks.md)
<!-- doc-content:breakdown:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/runtime/` (`conjure_runtime_tests`, labels `unit;runtime;process`) spawns the built executable through
`core::process`; `runtime_test_support.{h,cpp}` generates a tiny project (one authored startup scene, one data
blob) into a `temp_directory` and exports it with `engine::export_pipeline`, and a scripted variant whose scene
carries one `Conjure.TestScripts.DestroyProbe` (authored through the script runtime on the null host, so it needs
the scripting module but no .NET). Every case spawns a process, so the
module carries the `process` label: the default presets skip it and CI runs
`-L "downloaded|process"` in its own step (🛠 Handbook: [Continuous Integration](../development/continuous-integration.md)).
The test files:

- `test_runtime_boot.cpp` runs both the build's player and the exported copy. It checks the no-argument
  project lookup, the player's state directory, and explicit log paths. It covers the headless startup
  report, including early exits and script faults. It also checks the command-line overrides, paths outside
  the active code page, and piped help.
- Its scripting cases check the `--scripting` hint, conflicting flags, the missing runtime remedy, and
  the separate error for a missing game assembly. The `[dotnet]` cases use the real CLR. The packaging
  cases cover the Visual C++ runtime in MSVC Distribution builds, licence notices, and runtime components.
- `test_missing_project.cpp` checks missing projects, malformed, invalid, and too-new `.cnjr` files,
  invalid settings, and the log message for a missing project.
- `test_exit_codes.cpp` checks exits 3 and 1 for bad arguments and failed startup respectively.
  It also checks that `--log-file` captures both the engine's failed step and the runtime's summary.

`tests/downloaded/test_export_roundtrip.cpp` (label `downloaded`, so `ctest -L downloaded` runs it) exports a staged
copy of `samples/feature_test` with its downloaded assets, checks that the startup scene, the sub-scene that a
script field names and the sample's `assets.always_include` lists, and the prefabs that only script fields name were
cooked, and boots the result the same way, headless for 60 frames (🛠 Handbook: [Downloaded-asset
tests](../development/testing-and-benchmarks.md#downloaded-asset-tests)). The CI export smoke exports the same sample
with the editor and boots it with `--headless --scripting --frames 120`. The runtime has no public headers, so there is
no header-mirroring test file.

```
python tools/build.py --build-dir build/mod_runtime --target conjure_runtime_tests --test -R runtime
```

<a id="7-deviations-from-the-design"></a>
<!-- doc-content:testing:end -->

<!-- doc-legacy-anchors:start -->
<a id="1-what-maincpp-does"></a>
<a id="2-exit-codes"></a>
<a id="3-diagnostics-without-a-console"></a>
<a id="4-build-and-linkage"></a>
<a id="5-distribution-stripping-check"></a>
<a id="6-tests"></a>
<a id="7-runtime-behavior"></a>
<a id="extension-points"></a>
<a id="headers"></a>
<a id="threading-model"></a>
<!-- doc-legacy-anchors:end -->
