[Engine](../../../engine.md) → [Core](../../core.md)

# Processes, libraries and images
<!-- doc-template:guide -->

|---|---|
| Name | Processes, libraries and images |
| Module | Core |
| `#include` | `conjure/core/com_scope.h`, `conjure/core/dynamic_library.h`, `conjure/core/executable_path.h`, `conjure/core/file_lock.h`, `conjure/core/image.h`, `conjure/core/native_path.h`, `conjure/core/process.h`, `conjure/core/runtime_loading.h` |
| Overview | [Core](../../core.md) |

<!-- doc-content:purpose:start -->
Small operating-system services, all in `conjure::core`: run external tools, or start a program and let it
go, with `conjure/core/process.h`, load plugins and modules at runtime with `conjure/core/dynamic_library.h`, and
load, inspect and save PNG images with `conjure/core/image.h`. `conjure/core/file_lock.h` holds a file locked
against other processes, `conjure/core/com_scope.h` sets up COM on a thread for a scope (Windows), and
`executable_directory()` of `conjure/core/executable_path.h` says where the running program lives, and
`native_path()` of `conjure/core/native_path.h` gives a path the form Windows opens whatever its length. Nothing here
needs a window, a GPU or a shell.
<!-- doc-content:purpose:end -->

## Syntax

<!-- doc-content:syntax:start -->
<a id="quick-example"></a>

```cpp
#include "conjure/core/process.h"

using namespace conjure;
using namespace conjure::core;

result<bool> build_scripts(const std::filesystem::path &projectRoot) {
    process_desc desc = {};
    desc.executable = "dotnet";                           // bare name: searched in PATH
    desc.arguments = {"build", "Game.csproj", "-c", "Release"};
    desc.workingDirectory = projectRoot;
    desc.timeoutSeconds = 120.0;

    CONJURE_TRY_ASSIGN(const process_result built, process::run(desc));
    if (built.timedOut) {
        return error(error_code::TIMEOUT, "dotnet build did not finish in 120 seconds");
    }
    return built.exitCode == 0;                           // a non-zero exit code is not an error
}
```
<!-- doc-content:syntax:end -->

## At a glance

<!-- doc-content:at_a_glance:start -->
| You want to... | Use |
|---|---|
| Run a tool and collect its output | `process::run(desc)` |
| Run a tool while the editor keeps drawing | `process::start(desc)`, `is_running()`, `read_output()`, `wait()` |
| Stop a tool and everything it spawned | `process.kill()` or `process_desc::timeoutSeconds` |
| Stop a `run()` from another thread | `process::run(desc, stopToken)` |
| Be sure that nothing a tool started outlives it | `process_desc::superviseTree` |
| Start a program that runs on its own, such as a code editor | `process::start_detached(desc)` |
| Load a plugin and call into it | `dynamic_library::load(path)`, `symbol_as<Fn>(name)` |
| Name a library file portably | `dynamic_library::decorate_name("conjure_foo")` |
| Load or save a PNG | `image::load_file(path)`, `image.save_png(path)` |
| Work with pixels | `image.pixel(x, y)`, `set_pixel()`, `fill()`, `pixels()` |
| Compare a screenshot with a golden image | `image.compare(other)` |
<!-- doc-content:at_a_glance:end -->

## Variables and Properties

<!-- doc-content:variables:start -->
Types, fields, and state are described in the reference sections below.
<!-- doc-content:variables:end -->

<!-- doc-content:body:start -->
## Child processes

### Describing the launch

`process_desc` holds everything about the launch. Arguments are an array and never go through a shell,
so you do not quote anything: `{"--name", "my level"}` arrives in the child as exactly those two
`argv` entries on every platform. `environment` entries are added to the inherited environment; an
empty value removes a variable. Standard input is always the null device, and children inherit only
the three standard streams (on Linux this needs glibc 2.34 or later; an older C library still keeps
close-on-exec descriptors out).

> [!WARNING]
> Windows runs `.bat` and `.cmd` files through `cmd.exe`, which would parse the arguments again with its
> own rules. To keep the "no shell" promise, starting one is `INVALID_ARGUMENT`; set `executable` to
> `cmd.exe` and pass `/c` and the script yourself when you really mean to run a batch file; `cmd.exe`
> then parses every argument with its own rules (`&`, `|`, `<`, `>`, `^`, `%`), which the quoting does
> not protect against, so pass only trusted text that way. A NUL character in the executable, an
> argument or an environment entry is `INVALID_ARGUMENT` everywhere.

| Field | Default | Meaning |
|---|---|---|
| `executable` | `""` | a path, or a bare name that is searched for ([Finding the program](#finding-the-program)); a relative path is resolved against the parent's current directory, not `workingDirectory` |
| `arguments` | `{}` | `argv[1..]`, unquoted |
| `workingDirectory` | inherit | must exist (`NOT_FOUND` otherwise), and on Windows have at most 258 characters (`UNSUPPORTED` otherwise; `can_start_process_in()` asks before the work starts) |
| `environment` | `{}` | `{name, value}` pairs; `""` removes |
| `captureStdout`, `captureStderr` | `true` | `false` lets the child write to the parent's console |
| `mergeStderr` | `false` | interleave stderr into `standardOutput` (requires `captureStdout`) |
| `timeoutSeconds` | `0` (none) | wall-clock limit for the whole run; the tree is killed when it elapses |
| `superviseTree` | `false` | require a job object or process group of the child's own ([Supervised runs](#supervised-runs)) |
| `cancelLaunch` | none | asked just before the child starts; `true` refuses the launch with `CANCELLED` ([Supervised runs](#supervised-runs)) |

`run()` and `start()` fail with `INVALID_ARGUMENT` for an inconsistent description, `NOT_FOUND` for a
missing executable or working directory, and `PERMISSION_DENIED` or `BACKEND_FAILURE` when the operating
system refuses to start the child. The result carries `exitCode`, `standardOutput`, `standardError`,
`timedOut` and `elapsedSeconds`.

### Finding the program

A bare name, one without a slash or a drive, is searched for in the parent's `PATH`, not in the `environment` you give
the child. On Windows the engine does the search itself, for `start_detached()` too:

- It looks beside the parent program first, then in each absolute `PATH` entry. Empty and relative entries are skipped,
  and the current directory is never searched: a project folder could hold a program named like a build tool.
- A name without a dot gets `.exe`. A tool that is not found is `NOT_FOUND`, and the message says where the engine
  looked.
- To start a program from the current directory, name its path, for example `./tool`. An explicit path is used as given
  when that file exists; otherwise the same path with `.exe` is tried.

### Running in the background

`start()` returns immediately with a move-only `process`. Poll it from the main thread once per frame:
`read_output()` and `read_error()` append whatever arrived since the last call and never block, and
`wait()` returns the remainder once the child has exited.

```cpp
#include "conjure/core/assert.h"

result<process> start_cook(const std::filesystem::path &projectRoot) {
    process_desc desc = {};
    desc.executable = "conjure_cook";
    desc.arguments = {"--project", projectRoot.generic_string()};
    desc.timeoutSeconds = 600.0;
    return process::start(desc);
}

// Called once per frame while the cook runs; returns the result once the tool has finished.
std::optional<process_result> poll_cook(process &cooker, std::string &log) {
    cooker.read_output(log);                               // never blocks
    if (cooker.is_running()) {
        return std::nullopt;
    }
    result<process_result> finished = cooker.wait();       // the output not yet handed out
    // wait() fails only when it was already called (INVALID_STATE): a programmer error, not a runtime one.
    CONJURE_ASSERT(finished.has_value(), "poll_cook() called again after the result was handed out");
    if (!finished.has_value()) {
        return std::nullopt;
    }
    log += finished->standardOutput;
    return std::move(finished).value();
}
```

> [!IMPORTANT]
> `wait()` may be called exactly once per started process (`INVALID_STATE` afterwards). Call it even after
> `kill()`: that is how the exit code and the remaining output are collected.

> [!WARNING]
> Destroying a `process` that was never waited for **kills the child and the processes it started that are still within
> reach** (below). Keep the `process` alive for as long as the tool should run, and move it rather than letting a
> temporary die.

> [!WARNING]
> Without a timeout, `wait()` blocks until every process that inherited the output pipe has closed it. A tool that forks
> a daemon keeps you waiting. Set `timeoutSeconds` for anything you do not fully control: when it elapses the child and
> its descendants are killed, `timedOut` is set, and a child that already exited keeps its own exit code.

A descendant can be out of reach and keep the output open. On Windows that is one outside the child's job object, on
Linux and macOS one that left the process group with `setsid()`. After a timeout the engine reads for up to 250 ms more,
then stops reading, so `wait()` and `run()` return with the output captured so far and the writer may live on.
Destroying the `process` stops reading at once.

`kill()` terminates the child and its descendants within reach, including grandchildren that outlived it, and
is harmless once the child is gone. A killed child reports `process::KILLED_EXIT_CODE` (-1), and so does a
child whose exit status could not be obtained (Linux and macOS: the host ignores `SIGCHLD` or reaped the
child itself), so a lost status never reads as success. Timeouts above
`process::MAX_TIMEOUT_SECONDS` behave like that maximum; negative or non-finite values are `INVALID_ARGUMENT`.

`run(desc, stop)` also takes a `std::stop_token`. A stop requested from any thread, before the start or later, ends the
call soon and kills the child as `kill()` does.

#### Supervised runs

The engine puts every child into a job object (Windows) or a process group (Linux and macOS), so that `kill()` reaches
what the child started. Where Windows refuses the job object, an ordinary launch goes on with a warning. With
`superviseTree` the launch fails instead, the members that are left are stopped when the child ends by itself too, and
the final read of the output ends after 250 ms even when a process outside the group keeps the pipe open. Use it for a
program you do not know, such as a game that is started only to see whether it runs.

`cancelLaunch` is a function that `start()` calls before the launch, and on Windows once more while the new process is
still suspended, because a virus scanner can hold it there for a while. When it returns `true`, the launch fails with
`CANCELLED` and the program never runs.

> [!NOTE]
> Threading: `read_output()`, `read_error()`, `is_running()` and `kill()` may be called from any thread,
> including while another thread blocks in `wait()`. `start()`, `wait()` and destruction belong to one
> thread at a time. While a child with captured output runs, the engine drains its pipes on threads of its
> own, which a debugger or profiler lists as `process-stdout` and `process-stderr` on Windows and as
> `process-pipes` on Linux and macOS. They end with the child and are gone once `wait()` returns.

### Starting a program and letting it go

`process::start_detached(desc)` starts a program and returns its process id without keeping a link to it: the
child is not captured, waited for, nor killed by this process, and there is no `process` object to poll or destroy.
It is for a program the person goes on using once the engine has started it, such as the code editor a script
opens in.

`process_detached_desc` has the four launch fields of `process_desc`, with the same meanings and checks:
`executable`, `arguments`, `workingDirectory` and `environment` (an empty value removes a variable). It has no
output capture, no standard error merge and no timeout. The call fails as `run()` does, with the same codes and
messages: `INVALID_ARGUMENT` for a description `run()` refuses, `NOT_FOUND` for a missing executable or working
directory, and `PERMISSION_DENIED` or `BACKEND_FAILURE` when the operating system refuses to start the program.
Nothing is started when the description is refused. It may be called from any thread.

```cpp
#include "conjure/core/process.h"

using namespace conjure;
using namespace conjure::core;

// Opens a project folder and one of its scripts in Visual Studio Code, which then runs on its own.
result<u32> open_in_code(
  const std::string &codeExecutable,
  const std::string &projectRoot,
  const std::string &script
) {
    process_detached_desc desc = {};
    desc.executable = codeExecutable;          // the full path of Code.exe on Windows, never bin\code.cmd
    desc.arguments = {projectRoot, script};
    desc.workingDirectory = projectRoot;
    return process::start_detached(desc);      // the child's id: nothing to wait for or release
}
```

> [!IMPORTANT]
> On Windows a bare name without a dot resolves to `name.exe` only, and a `.bat` or `.cmd` file is `INVALID_ARGUMENT`,
> as for `run()`. So a launcher that `PATH` offers as a script is refused: Visual Studio Code's `code` command is
> `bin\code.cmd`. Pass the full path of `Code.exe`, in the folder above `bin`, instead.

What the child gets from this process differs by platform. On Windows:

- **No handles.** The child inherits no handle: none of this process's files, pipes or sockets, and none of its
  standard streams.
- **Out of the job.** The child is created with `CREATE_BREAKAWAY_FROM_JOB`, so it leaves the job object this
  process runs in (a CI runner, for example, may start the editor inside one) and lives on when that job
  ends. A job that does not allow breakaway refuses the flag with `ERROR_ACCESS_DENIED`; `start_detached()` then
  starts the child again without it, so the child stays in the job and ends with it.
- **No console window** (`CREATE_NO_WINDOW`). A GUI program such as `Code.exe` ignores the flag and shows its window
  as usual. A console program, a terminal editor such as nvim among them, runs hidden and writes to a console of its
  own that nobody sees.

On Linux and macOS:

- **Null-device streams.** The child's standard input, output and error are the null device. Every other
  descriptor is closed where the C library can do it (`posix_spawn_file_actions_addclosefrom_np`, glibc 2.34 and
  later; `POSIX_SPAWN_CLOEXEC_DEFAULT` on macOS); elsewhere (older glibc, musl) only the close-on-exec descriptors
  stay out, as for `start()`.
- **Its own session**, where the C library offers `POSIX_SPAWN_SETSID` (glibc 2.26 and later, macOS), so a signal
  for this process's terminal or process group (Ctrl+C in the terminal that started the editor, for example) does
  not reach it. Its signal mask is empty and every signal has its default action, as for the children of
  `start()`.
- **Reaped on the next call.** Nothing waits for a detached child, so one that exited stays a zombie until the next
  `start_detached()` call: each call first reaps every child of the earlier calls that has finished. At most one
  zombie remains per child launched.

> [!WARNING]
> Do not start a terminal program with `start_detached()` on Windows when a person should see it: it runs, but in
> no window. Start a program that opens a window of its own.

### Open File Limit

Use `core::open_file_limit()` to budget retained handles. On Linux the first call tries to raise the
soft limit to the hard limit. On POSIX each call reads the current soft limit, returning zero if the
read fails. Windows returns the largest `u64`. The value does not subtract files already open.

## Shared libraries

`dynamic_library` is an RAII handle over `LoadLibrary` / `dlopen`. `load()` takes a path or a bare file
name, which names a system library: Windows looks for it in the system directory only (never beside the
executable, in the current directory or on `PATH`), Linux and macOS through the dynamic linker's search path
(never the current directory). Load your own plugins by absolute path. It fails with `INVALID_ARGUMENT` for
an empty path, `NOT_FOUND` when the file does not exist and `BACKEND_FAILURE` (with the loader's message)
when it exists but cannot be loaded, for example because one of its own dependencies is missing.

```cpp
#include "conjure/core/dynamic_library.h"

using plugin_name_fn = const char *(*)();

result<std::string> read_plugin_name(const std::filesystem::path &pluginDirectory) {
    const std::string fileName = dynamic_library::decorate_name("conjure_my_plugin");   // .dll / .so / .dylib
    CONJURE_TRY_ASSIGN(const dynamic_library plugin, dynamic_library::load(pluginDirectory / fileName));

    const plugin_name_fn getName = plugin.symbol_as<plugin_name_fn>("conjure_plugin_name");
    if (getName == nullptr) {
        return error(error_code::NOT_FOUND, "the plugin does not export conjure_plugin_name");
    }
    return std::string(getName());   // copied before 'plugin' unloads at the end of the scope
}
```

> [!TIP]
> Always build file names with `decorate_name()`: `"conjure_foo"` becomes `conjure_foo.dll`,
> `libconjure_foo.so` or `libconjure_foo.dylib`, a directory part is kept in front of the prefix
> (`modules/conjure_foo` -> `modules/libconjure_foo.so`), and a name that already carries the platform
> extension is returned unchanged. `extension()` and `prefix()` expose the two pieces.

> [!CAUTION]
> Every pointer obtained through `symbol()` or `symbol_as<Fn>()` becomes dangling when the library is
> unloaded (`unload()`, destruction, or move-assigning another library over it). Calling it afterwards is
> undefined behaviour. Keep the `dynamic_library` alive for as long as any symbol from it is in use.

When code from a library may still run after its owner is gone, `leak()` gives up the handle without unloading:
the library stays mapped until the process exits, and the `dynamic_library` is left empty (`is_loaded()` false,
`path()` empty), so its destructor unloads nothing. It is safe to call when nothing is loaded. The module manager
uses it for a `FAULTED` module, one that a consumer still reported in use after detaching it: objects whose code
lives in that binary (an asset type's loader and payloads, for example) may outlive the manager, so the manager's
destructor leaks the binary instead of closing it and logs a warning naming it.

`symbol_as<Fn>()` requires `Fn` to be a plain pointer type (a function pointer or `T *`) and returns
`nullptr` for an unknown name.

> [!WARNING]
> On Windows a library loaded by absolute path finds its dependencies in its own directory first, so a
> plugin finds the libraries shipped next to it regardless of the current directory. On Linux and macOS
> the loader does **not** do this: link your plugin with an `$ORIGIN` run path (CMake
> `BUILD_RPATH_USE_ORIGIN` / `INSTALL_RPATH "$ORIGIN"`) or give the dependency an `@loader_path` install
> name so libraries shipped next to it are found.

Engine code that loads a component at run time asks `runtime_loading::admit()` from
`conjure/core/runtime_loading.h` before it calls `load()`, and loads nothing when the call refuses. Development
and Debug builds admit everything; a Distribution build admits only the components its export lists, during
startup and after their identity check, so a shipped game loads no code it did not ship with.

## Images

`image` is a row-major RGBA8 bitmap (4 bytes per pixel, rows top to bottom, no padding) with PNG support
through `load_png()` / `encode_png()` for memory and `load_file()` / `save_png()` for files. It is a value
type: copies are deep. Grey, grey+alpha, RGB, palette and 16-bit PNGs are expanded to RGBA8 on load (alpha
255 when absent).

```cpp
#include "conjure/core/image.h"

result<void> make_thumbnail_border(const std::filesystem::path &source, const std::filesystem::path &target) {
    CONJURE_TRY_ASSIGN(image picture, image::load_file(source));
    const rgba8 border = {255, 255, 255, 255};
    for (u32 x = 0; x < picture.width(); ++x) {
        picture.set_pixel(x, 0, border);
        picture.set_pixel(x, picture.height() - 1, border);
    }
    picture.flip_vertical();            // GPU read-backs are often bottom-up
    return picture.save_png(target);    // replaces an existing file
}

result<bool> matches_golden(const image &actual, const std::filesystem::path &goldenPath) {
    CONJURE_TRY_ASSIGN(const image expected, image::load_file(goldenPath));
    return actual.compare(expected) < 0.002;   // mean absolute difference, 0 identical .. 1
}
```

| Failure | Code |
|---|---|
| `load_png()` with empty data / not a PNG | `INVALID_ARGUMENT` / `PARSE_FAILURE` |
| `load_file()` missing / unreadable / not a PNG | `NOT_FOUND` / `IO_FAILURE` / `PARSE_FAILURE` |
| `encode_png()` or `save_png()` of an empty image | `INVALID_STATE` |
| `encode_png()` of an image whose bytes exceed `image::MAX_ENCODED_BYTES` | `UNSUPPORTED` |
| `save_png()` into a missing directory | `IO_FAILURE` |

> [!WARNING]
> `pixel()` and `set_pixel()` assert on out-of-range coordinates (and return a default `rgba8` or change
> nothing). `image(width, height)` with a zero or oversized dimension (above `image::MAX_DIMENSION`), or
> whose pixel data `width * height * 4` would exceed `image::MAX_PIXEL_BYTES` (INT_MAX, what the PNG codecs
> can handle), asserts for the oversized cases and yields the empty image. Check `is_empty()` before encoding.

> [!NOTE]
> This is the small image type core needs for icons, screenshots and golden-image tests. Textures and
> their formats belong to the renderer; do not build a texture pipeline on `image`.

`compare()` returns the mean absolute byte difference normalised to `0.0` (identical).. `1.0`; images of
different dimensions compare as `1.0`, two empty images as `0.0`. `operator==` requires equal dimensions
and identical bytes. `pixels()` exposes the raw bytes; pixel `(x, y)` starts at `(y * width + x) * 4`.
<!-- doc-content:body:end -->

## Functions

<!-- doc-content:functions:start -->
<a id="api-summary"></a>

| Signature (short) | Purpose |
|---|---|
| `static result<process_result> process::run(const process_desc &, const std::stop_token & = {})` | start and wait; a stop kills the child |
| `static result<process> process::start(const process_desc &)` | start and return immediately |
| `static result<u32> process::start_detached(const process_detached_desc &)` | start and keep no link; the child's id |
| `bool process::is_running() const` | child alive and not yet waited for |
| `result<process_result> process::wait()` | exit code and remaining output; once only |
| `void process::kill()` | kill the child and its process tree |
| `usize process::read_output(std::string &out)` / `read_error(std::string &out)` | append new output, never blocks |
| `u32 process::process_id() const` | operating-system id, 0 when not started |
| `u32 current_process_id()` / `bool is_process_running(u32)` / `std::string computer_name()` | this process's id; whether a process with that id runs now; the computer's own name, `""` when the system does not tell |
| `process::KILLED_EXIT_CODE` / `process::MAX_TIMEOUT_SECONDS` | -1 / 1e9 |
| `static result<dynamic_library> dynamic_library::load(const path &)` | load a library |
| `void dynamic_library::unload()` / `void leak()` / `bool is_loaded() const` / `const path &path() const` | lifetime and identity |
| `void *dynamic_library::symbol(const char *) const` / `Fn symbol_as<Fn>(const char *) const` | exported symbols |
| `static std::string dynamic_library::decorate_name(string_view)` / `extension()` / `prefix()` | platform file names |
| `image()` / `image(u32 width, u32 height)` | empty / zero-filled image |
| `u32 image::width() const` / `height()` / `bool is_empty()` | dimensions |
| `rgba8 image::pixel(u32 x, u32 y) const` / `void set_pixel(x, y, rgba8)` / `void fill(rgba8)` | pixel access |
| `span<std::byte> image::pixels()` | raw RGBA8 bytes |
| `static result<image> image::load_png(span<const std::byte>)` / `load_file(const path &)` | decode |
| `result<std::vector<std::byte>> image::encode_png() const` / `result<void> save_png(const path &) const` | encode |
| `void image::flip_vertical()` / `f64 compare(const image &) const` | helpers |
| `image::BYTES_PER_PIXEL` / `MAX_DIMENSION` / `MAX_ENCODED_BYTES` / `MAX_PIXEL_BYTES` | 4 / 2^24 / INT_MAX / INT_MAX |
<!-- doc-content:functions:end -->

------------------------------------------

**See also:**

<!-- doc-content:related:start -->
- C++ guide: [Errors and results](errors-and-results.md) for `result<T>`, `CONJURE_TRY_ASSIGN` and the codes above
- C++ guide: [Files and the virtual file system](files.md) for reading and writing game files
- C++ guide: [Jobs and threading](jobs.md) when a tool's output should be processed off the main thread
- 🛠 Handbook: [Core module](../../core.md) for the platform backends (job objects, process groups, pipe draining)
<!-- doc-content:related:end -->

<!-- doc-legacy-anchors:start -->
<a id="see-also"></a>
<!-- doc-legacy-anchors:end -->
