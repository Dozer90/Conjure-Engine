[Engine](../../../engine.md) → [Runtime](../../runtime.md)

# The runtime
<!-- doc-template:guide-index -->

<!-- doc-content:purpose:start -->
`conjure_runtime` is the executable that ships with a game: one `main.cpp` over the engine's `application`
(C++ guide: [Running the engine](../../engine/guides/running-the-engine.md)). It parses the engine command line, loads
the project, adds the scripting bindings, pushes the `game_layer` that quits when the window closes, starts the
application, and returns its exit code. Nothing of the editor is linked: a Distribution build has no editor and no
Dear ImGui, and `tools/check_distribution_symbols.py` proves it on the binaries.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
## At a glance

| You want to... | Run |
|---|---|
| Play an exported game | double-click the program named after the game in the exported folder, or `conjure_runtime --project <exported folder>` |
| Run a development project without the editor | `conjure_runtime --project <.cnjr file or project folder>` |
| Smoke-test a build without a window | `conjure_runtime --project <dir> --headless --frames 60` |
| Smoke-test it with its C# scripts running | `conjure_runtime --project <dir> --headless --scripting --frames 60` |
| Run a server | `conjure_runtime --project <dir> --headless --audio off --fixed-frame-delta 0 --target-hz 30`, plus `--scripting` when the game has C# scripts (it then needs a .NET runtime) |
| See every option | `conjure_runtime --help` (a shipped build without a console shows the list in a dialog) |

An export names its copy of the program after the game (`game_file_stem()` in `conjure/engine/project.h`), so
`conjure_runtime` on this page is `<game>.exe` or `<game>` in an exported folder. Its messages still start with
`conjure_runtime:`.

## Command line

Everything `engine::command_line` recognises: `--project <path>`, `--scene <path>`, `--headless`, `--frames <n>`, `--rhi
auto|d3d12|vulkan|null`, `--audio auto|miniaudio|null|off`, `--no-physics`, `--scripting`, `--no-scripting`,
`--no-render`, `--width <n>`, `--height <n>`, `--fullscreen`, `--no-vsync`, `--fixed-hz <n>`, `--fixed-frame-delta <s>`,
`--target-hz <n>`, `--time-scale <f>`, `--jobs <n|auto>`, `--gpu-validation off|debug|gpu`, `--software-adapter`,
`--log-level <level>`, `--log-file <path>`, `--help`. The merge order is defaults, then `--headless`, then the project
file, then the flags. A `--fixed-hz` below 10 raises the frame clamp (`time.max_frame_delta_seconds`) to the new fixed
step, which it may not be below. The runtime has one option of its own, `--startup-report`
([The startup report](#the-startup-report)). Any other unknown flag is `BAD_ARGUMENTS` with the usage text, and
`--exec` / `--export` belong to the editor.

`--project` takes a `.cnjr` file, an exported game's `project.json`, or the folder of either (C++ guide:
[The project file](../../engine/guides/running-the-engine.md#the-project-file)). Without it the runtime runs the
`project.json` next to the executable, which is how an exported folder starts from a double-click; only when there is
none does it exit 3. Paths may contain any Unicode characters: on Windows the arguments are read from the wide command
line and the process runs with the UTF-8 code page.

> [!IMPORTANT]
> A `--headless` run does not execute C# scripts, whatever the project says: it starts without the scripting
> subsystem, so it needs neither a .NET runtime nor the game assembly, and for a project that names a game assembly
> the log says `scripting: disabled; a headless run leaves the project's scripts off unless --scripting is given`.
> Add `--scripting` to run them. The start then fails with exit code 1 when no .NET runtime is found
> (`SCRIPT_RUNTIME_NOT_FOUND`) or the game assembly does not load, unless the project sets `"scripting": {
> "required": false }`. `--scripting` with `--no-scripting` is `BAD_ARGUMENTS`. A windowed run follows
> the project and needs neither flag.

## The startup report

`--startup-report <new file>` is how an export checks the game it just built (C++ guide:
[The startup check](../../engine/guides/export-and-diagnostics.md#the-startup-check)). It needs an absolute path to a
file that does not exist yet, `--headless`, `--frames 60`, and `--log-file`. Without them the run is `BAD_ARGUMENTS`; a
file that exists is `RUNTIME_FAILURE`. The runtime writes a JSON object there as the game starts and runs:

| Member | Value |
|---|---|
| `progress` | a count that grows with each step of the start and each frame, which tells a slow game from one that hangs |
| `frames` | how many frames have run |
| `scene` | `pending`, then `loaded`, or `none` for a project without a startup scene |
| `scripts` | `pending`, `disabled`, `ready` (no script has started yet), or `started` |
| `complete` | true only after a clean shutdown with all 60 frames, the required scene loaded, and no script failure |

A run that fails the check exits 2, and its last line on standard error names the first cause.

A script created by the last flush of frame 60 can be live but still waiting for its first start pass.
Once a start pass has run (`script_runtime_stats::dispatchedStart`), the report shows `scripts` as
`started` even if the first update destroyed the last instance.
The runtime publishes only counts and states, so it can write the report even on a volume without
access control lists. A final write that fails with `IO_FAILURE` gets up to 40 retries, 50 ms apart.

## Exit codes

| Code | Name | Cause |
|---|---|---|
| 0 | `OK` | `--frames` reached, the window closed, `--help` printed |
| 1 | `INIT_FAILURE` | `application::initialise()` failed; the log names the step (a missing startup scene, a cooked project without its pack, a required module that did not load, a scripted game without a .NET runtime) |
| 2 | `RUNTIME_FAILURE` | a frame failed, or the project file is missing, malformed, invalid, or of a newer schema, or its own settings do not validate (a zero window size, a frame delta cap below the fixed step), or the check of `--startup-report` failed |
| 3 | `BAD_ARGUMENTS` | an unknown flag, a flag without its value, a bad value, a configuration a flag made invalid, `--startup-report` without the options it needs, no `--project` and no `project.json` next to the executable |
| 4 | `DEVICE_LOST` | the graphics device was lost during a frame (no recovery in v1) |

The runtime's own messages go to standard error as `conjure_runtime: <message>`; everything else is the
engine's console log, filtered by `--log-level`. A shipped (Distribution) build has no console window, so it
writes the engine log and the runtime's messages to a file, `conjure_runtime.log`, unless `--log-file <path>` names
another one:

| What runs | Folder of `conjure_runtime.log` |
|---|---|
| an exported game | `<state folder>/games/<file stem>-<hash of the name>`. The hash, 16 hexadecimal digits, keeps two games apart whose names have the same file stem |
| a development project | the project's own folder |

The state folder is `%LOCALAPPDATA%\Conjure` on Windows, `$XDG_STATE_HOME/conjure` or `~/.local/state/conjure` on Linux,
and `~/Library/Application Support/Conjure` on macOS. A failure before the project is read uses the program's own name
instead of the game's. When an exported game cannot write its log, it starts anyway, and standard error says so.

When nothing reads standard error at all (a shipped Windows build, double-clicked or started from a terminal), the
runtime also shows its message in a dialog with the log's path. Debug and Development builds keep the console and write
a log file only with `--log-file`.

`--help` prints the option list on standard output; when nothing reads standard output (a shipped Windows build,
double-clicked or started from a terminal, which cannot write to the terminal's console) it also shows the list
in an information dialog.

> [!NOTE]
> After a game exits with a non-zero code, read its `conjure_runtime.log`: the last lines name the failed startup step
> or frame, followed by the runtime's `conjure_runtime: ...` summary.

## Missing .NET

A framework-dependent game whose `scripting.enabled` and `scripting.required` are true cannot start without .NET. The
runtime then tells the player what to install, followed by the address of Microsoft's download page, and exits 1:

> This game needs the .NET 10 Runtime. Install it from Microsoft, then start the game again.

- A start with neither `--headless` nor `--frames` looks for .NET before the window, the graphics device, and the audio
  start. A player who started the game without a terminal sees the message in a message box on Windows, and through
  `zenity`, `kdialog`, or `notify-send` on a Linux desktop.
- A run with `--headless` or `--frames` never opens a box. Standard error and the log carry the text in every case.
- A self-contained game gets the plain error: its own .NET is missing, and installing one is not the remedy.

## Development project or exported folder

A development project (a `.cnjr` file) is scanned and imported at start-up: the asset database writes `.meta` sidecars
next to the sources and the cooked cache under `<assets root>/.conjure/cache`, exactly as the editor does. An exported
folder (`"cooked": true`, the output of C++ guide: [Export and
diagnostics](../../engine/guides/export-and-diagnostics.md)) has no `assets://`: its assets come from
`cooked/content.cpak`, and the runtime writes nothing into the folder. The exported folder is self-contained when the
export copied the runtime: the game's program, `conjure_shared`, `shaders/`, and (with scripting) `managed/` sit next to
`project.json`. On Windows the Visual C++ runtime DLLs (`vcruntime140*.dll`, `msvcp140*.dll`) sit there too when
the export copied the runtime of an MSVC Distribution build, and the game then needs no Microsoft Visual C++
Redistributable on the player's machine; an export whose report warned that it found none does. The debug
runtime is never among them.

`THIRD_PARTY_NOTICES.txt` in that folder holds the licence notices of the engine files: Conjure's own (Apache License
2.0) and those of the third-party libraries the runtime was built with. A build writes it next to `conjure_runtime` and
the export copies it with the runtime. Ship it with the game, and add the notices of what your game brings on its own
(C++ guide: [Export and diagnostics](../../engine/guides/export-and-diagnostics.md#licence-notices)).

> [!TIP]
> `--headless --frames N` is the whole smoke test of an export: it boots the cooked project on the null window,
> runs `N` frames and exits 0. The engine's
> [downloaded-asset tests](../../../development/testing-and-benchmarks.md#downloaded-asset-tests) run exactly
> that on an exported sample. It does not run the game's scripts; for a scripted game
> `--headless --scripting --frames N` does, on a machine with .NET, and the CI export smoke runs the sample that way.

> [!WARNING]
> The runtime loads `conjure_shared` from its own directory (`$ORIGIN` / `@loader_path`). Copy the executable
> together with the shared library, never alone; on Windows keep `nethost.dll` and the Visual C++ runtime DLLs
> of the exported folder with it as well.

## See also

- C++ guide: [Engine: the application and the frame](../../engine/guides/index.md), [Running the engine](../../engine/guides/running-the-engine.md)
- C++ guide: [The editor](../../../editor/editor/guides/index.md) (which exports what the runtime runs)
- 🛠 Handbook: [Runtime](../../runtime.md), [Building and Configuration](../../../development/building-and-configuration.md)
<!-- doc-content:body:end -->
