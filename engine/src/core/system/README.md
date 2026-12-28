# core/system

Operating-system services that the rest of the engine must not touch directly: child processes,
shared libraries, the runtime-loading gate and a small RGBA8 image type with PNG support. Design:
`docs/design/10_core.md` section 2.10; the gate follows `docs/CONVENTIONS.md` section 9. Target
`conjure::core_system`; depends on `conjure::core_foundation` publicly and on `conjure::core_jobs` (the pipe
reader threads), `conjure::core_vfs` (the gate reads a component's bytes through it) and
`conjure::thirdparty::stb` privately.

| Header | Types | Purpose |
|---|---|---|
| `conjure/core/process.h` | `process`, `process_desc`, `process_detached_desc`, `process_result` | Spawn a program with an argument array (no shell), capture stdout/stderr, wait with an optional timeout, kill the whole process tree. `run()` blocks; `start()` / `is_running()` / `read_output()` / `wait()` drive it asynchronously; `start_detached()` launches a program the engine keeps no link to (the editor's code IDE). `current_process_id()` and `computer_name()` tell who the calling process is, `is_process_running()` whether a process of that id runs. |
| `conjure/core/dynamic_library.h` | `dynamic_library` | RAII `LoadLibraryExW` / `dlopen(RTLD_NOW \| RTLD_LOCAL)`, `symbol()` / `symbol_as<Fn>()`, `contains(address)` (is this address inside the library's image), `leak()`, `decorate_name("conjure_foo")` -> platform file name. |
| `conjure/core/runtime_loading.h` | `runtime_component`, `runtime_component_listing`, `runtime_loading::` | The allowlist gate of runtime-loaded components (#222): the startup window, the export's listing (`set_listing`), the identity of a listed file (`file_identity`, FNV-1a 64 of its bytes) and `admit()`, which every loading site asks before it opens a component. Enforced by default in Distribution only. |
| `conjure/core/image.h` | `image`, `rgba8` | Row-major RGBA8 pixels, `load_png` / `load_file` / `encode_png` / `save_png` (stb_image, stb_image_write), `flip_vertical`, `compare` (mean absolute difference for golden tests). |
| `conjure/core/com_scope.h` | `com_scope` | COM on the calling thread for a scope (multithreaded; a thread that has the other mode keeps it). Empty outside Windows. The audio backend opens its device inside one, because a job worker has no COM. |

## Layout

```
process.cpp                  run(): start + wait
process_windows.cpp          CreateProcessW, anonymous pipes, job object, one reader thread per pipe
process_posix.cpp            posix_spawnp, pipes, own process group, one poll() reader thread
dynamic_library.cpp          construction, moves, decorate_name
dynamic_library_windows.cpp  LoadLibraryExW / LoadLibraryW / GetProcAddress / FreeLibrary
dynamic_library_posix.cpp    dlopen / dlsym / dlclose
com_scope_windows.cpp        CoInitializeEx / CoUninitialize
com_scope_posix.cpp          does nothing
runtime_loading.cpp          startup window, listing, identity, admit()
image.cpp                    pixel access and the PNG codec
system_internal.{h,cpp}      description validation, timeout clamping, thread-safe output buffers,
                             reader completion latch, pipe_reader (the reader thread), path -> UTF-8
win32_utils.{h,cpp}          UTF-8 to UTF-16, foundation system error text, Win32 -> error_code mapping
```

The platform files are selected in `CMakeLists.txt`; `#if CONJURE_PLATFORM_*` appears only inside
the POSIX backends (Linux vs macOS details) and in the test helper `conjure_process_child`, which
needs the operating system directly for a few of its modes.

## Behaviour worth knowing

### process

- Arguments are passed as an array. On Windows they are quoted following the MSVCRT rules so the
  child's `argv` is identical to `process_desc::arguments`. Both Windows launch APIs resolve a bare
  name beside the parent executable, then in absolute entries of its inherited `PATH`. A bare
  name without an extension gets `.exe`. An implicit search in the current project directory
  could pick up a project file in place of a build tool. To use one there, give its path
  explicitly. An explicit path names the file as given if it exists. Otherwise Windows also
  tries that path with `.exe` appended, even for a dotted name such as `tool-1.2`.
  On POSIX `posix_spawnp` searches `PATH` for a bare name. An executable containing a
  `/` is made absolute before the spawn, because the `chdir` file action runs in the child before
  `exec` and would otherwise resolve it against `workingDirectory` instead of the parent's current
  directory as the header promises. `argv[0]` stays as the caller wrote it.
- Nothing goes through a shell. `CreateProcessW` would run a `.bat` or `.cmd` target through
  `cmd.exe`, which parses the command line again with its own rules (`&`, `|`, `%`, `^`), so the
  Windows backend refuses such an executable with `INVALID_ARGUMENT` (any case, also spelt with the
  trailing dots or spaces Win32 drops); start `cmd.exe` explicitly instead, whose own parsing then
  applies to the arguments (the quoting does not protect against it, so pass only trusted text that
  way). A NUL character in the executable, an argument or an environment name or value is
  `INVALID_ARGUMENT` on every platform (the operating system would cut the string short), reported
  by index rather than text.
- `environment` entries are merged into the inherited environment (case-insensitively on Windows
  through `CompareStringOrdinal`, block sorted as the platform documents); an empty value removes
  the variable. An empty name or one containing `=` is `INVALID_ARGUMENT`. Removing every variable
  yields a valid empty block.
- `timeoutSeconds` must be finite and not negative (`INVALID_ARGUMENT` otherwise); values above
  `process::MAX_TIMEOUT_SECONDS` (1e9) are clamped so the deadline arithmetic cannot overflow.
- Standard input is the null device. Uncaptured streams inherit the parent's handles. Captured
  streams are drained while the child runs, so arbitrarily large output on both streams cannot
  deadlock. `mergeStderr` gives the child one pipe for both streams. A zero-length write by the
  child does not end the capture.
- Only the three standard handles are inherited (`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`); without
  this the pipe of one child would leak into another child started concurrently and its reader
  would never see end-of-file. POSIX pipes are close-on-exec from creation (`pipe2(O_CLOEXEC)`
  on Linux; on macOS `POSIX_SPAWN_CLOEXEC_DEFAULT` lets only the descriptors named in the file
  actions through), so a `start()` on another thread cannot inherit them either. On Linux with
  glibc 2.34 or later `posix_spawn_file_actions_addclosefrom_np(3)` (added after the `dup2`s)
  closes every other descriptor in the child too, matching macOS and the Windows handle list; with
  an older C library (glibc before 2.34, musl) only close-on-exec descriptors are kept out.
- POSIX children start with an empty signal mask and default dispositions
  (`POSIX_SPAWN_SETSIGMASK` / `POSIX_SPAWN_SETSIGDEF`), whatever the spawning thread blocks or
  the engine ignores.
- `kill()` and the timeout target the child and its reachable descendants. Windows uses a job
  object with `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` so its members also die if the engine exits.
  If the job cannot be created or assigned, only the child can be killed. POSIX starts the child
  in its own process group and uses `kill(-pid, SIGKILL)`. Both mechanisms reach remaining
  members even after the child exits. A killed child reports `process::KILLED_EXIT_CODE` (-1).
  A POSIX child killed by another signal reports `-signal`.
- `superviseTree` makes that containment a condition: `start()` fails when the job object or the process
  group cannot be made, the members that are left are stopped when the child ends by itself too, and
  the final drain ends after the same 250 ms even if a writer outside the group holds the pipe.
- `cancelLaunch` runs inside `start()`: before the launch, and on Windows again while the new process is
  suspended, because the system can hold it there for a scan. True is `CANCELLED`, and the program never
  runs.
- `wait()` returns the output not yet consumed by `read_output()` / `read_error()`, so incremental
  readers can concatenate without duplicates. `wait()` may be called once; `INVALID_STATE` after.
- `wait()` joins the readers, which normally finish when the last writer closes. If a grandchild
  keeps the pipe open past the deadline, `wait()` terminates reachable descendants, sets
  `timedOut` and keeps the child's own exit code. The readers then have up to 250 ms to drain
  buffered output before the engine stops capture. A writer outside the Windows job or POSIX
  process group can survive, and the caller receives only bytes captured before cancellation.
  Without a timeout `wait()` waits for the last writer to close the pipe.
- Destroying (or move-assigning over) a `process` that was not waited for terminates the child
  and reachable descendants, then stops its readers without a drain period.
- Error codes: `INVALID_ARGUMENT` for an inconsistent description, `NOT_FOUND` for the executable
  or working directory, `UNSUPPORTED` for a working directory longer than Windows starts a program in
  (`can_start_process_in()`), `PERMISSION_DENIED` / `BACKEND_FAILURE` from the OS with its message text.
  A non-zero exit code is a result, not an error.
- POSIX reaping: `is_running()` and `wait()` both call `waitpid`; a mutex held across the call
  serialises them (`is_running()` uses `try_lock` and reports the published state when a blocking
  waiter owns the child), so the exit status can never be lost to an `ECHILD` loser. When the host
  ignores `SIGCHLD` (or reaps the child itself), `waitpid` fails with `ECHILD` and the status is
  gone; the child then reports `KILLED_EXIT_CODE` (with a warning) instead of a made-up 0.
- `start_detached()` validates the description as `run()` does (same codes and messages) and returns
  the child's process id. Windows: no handle is inherited, the child breaks away from the job object
  when the job allows it (else it stays in the job and ends with the editor), and `CREATE_NO_WINDOW`
  replaces a console window, so a console program runs hidden; a bare name resolves as `name.exe`
  only, so a caller passes `Code.exe`, not `bin\code.cmd`. POSIX: null-device streams, other
  descriptors closed where the C library can, its own session where `POSIX_SPAWN_SETSID` exists,
  and every spawn action and attribute call checked. A finished POSIX child stays a zombie until the
  next `start_detached()` reaps it (a function-local list under a mutex, `waitpid(WNOHANG)`).

### dynamic_library

- An absolute path is loaded with `LoadLibraryExW(LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
  LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)`, so a plugin finds a dependency shipped next to it regardless
  of the engine's current directory (the current directory and `PATH` are not searched for
  dependencies in that mode). A bare name is a system library and is loaded with
  `LoadLibraryExW(LOAD_LIBRARY_SEARCH_SYSTEM32)`: never from the application directory, the current
  directory or `PATH`, so a planted file of that name cannot stand in for the system's Vulkan loader
  (#222). That holds only while nothing in the process loaded the name before: Windows returns a module
  of that name that is already loaded, and GLFW and miniaudio load their libraries by bare name
  themselves (`LoadLibraryA`, default search), which their runtime_components.json entries gate, not
  this function. Relative names with a directory part use `LoadLibraryW`'s default search. This deviates from
  the spec's literal `LoadLibraryW`; see the report.
- `NOT_FOUND` when the file does not exist (Win32 `ERROR_MOD_NOT_FOUND` / `ERROR_FILE_NOT_FOUND`
  for a path that is absent; on POSIX by checking the path, and for a bare name only when the
  loader's "no such file" / "image not found" text is about the requested name itself:
  `detail::classify_bare_name_load_failure`), `BACKEND_FAILURE` with the loader's message for
  anything else (wrong format, a symbol error, dyld's "Library not loaded", a dyld "tried:" entry
  reporting a found file with the wrong architecture or an invalid code signature even when other
  locations say "no such file", a glibc "cannot open shared object file" naming another object, or
  any other dependency missing while the file itself exists).
- `leak()` gives up the handle without unloading: the library stays mapped until the process exits. The module
  manager uses it for a `FAULTED` module's binary, whose code may still run after the manager is gone (code sweep
  A14-2).
- `symbol_as<Fn>` copies the address bit-wise into the pointer type because object-to-function
  pointer casts are only conditionally supported.
- `decorate_name` leaves a name that already ends with the platform extension unchanged and
  inserts the prefix after the last path separator (`modules/conjure_foo` ->
  `modules/libconjure_foo.so`).

### runtime_loading

- The allowlist itself is `tools/portability/runtime_components.json` (linked from `docs/CONVENTIONS.md`
  section 9); `runtime_component` names its entries in the same order and with the same names.
- `admit(component, file)` succeeds when the gate is not enforced (Debug and Development by default).
  Enforced (Distribution), it refuses with `PERMISSION_DENIED` once `close_startup_window()` has run,
  when an installed listing does not name the component, and when the component lists files and
  `file` is none of them (`std::filesystem::equivalent`, else equal absolute normal paths) or its
  `file_identity()` differs from the recorded one. A listed system component (no file, identity
  `"system"`) is admitted for no file, a bare name or a path outside the exported folder, never for a
  file inside it (weakly canonical paths compared), and is checked by its loader after loading.
- No listing installed (a run from sources) admits every component, as doc 19 D64 asks.
- The window is open from process start until the first `close_startup_window()`. The application
  opens it before startup step 1 and closes it after step 20 only when it runs as the runtime host
  (the application.cpp hook, #222); other processes, the test executables among them, keep it open,
  so a Distribution test run is not refused after its first application started.
- `file_identity()` reads the file in 64 KiB chunks through `vfs::native_file_system` and returns
  `fnv1a64:<16 hex digits>`.

### image

- RGBA8 only. `load_png` requires the PNG signature and expands grey, grey+alpha, RGB, palette and
  16-bit files to RGBA8 (alpha 255 when absent, 16-bit channels keep their high byte). Dimensions
  are limited to `MAX_DIMENSION` (2^24), stb's own limit.
- `encode_png` refuses an image whose pixel bytes plus one filter byte per row exceed
  `MAX_ENCODED_BYTES` (INT_MAX) with `UNSUPPORTED`: stb_image_write works in `int`.
- `load_file` reports `IO_FAILURE` when the file size cannot be read (the file vanished between
  the existence check and the read).
- `compare` returns the mean absolute byte difference normalised to 0..1; different dimensions
  compare as 1.

## Threading

- `process`: `read_output()`, `read_error()`, `is_running()` and `kill()` may be called from any
  thread while another thread blocks in `wait()`; the output buffers are mutex-guarded
  (`detail::process_output`), the readers signal completion through `detail::completion_latch`.
  `start()`, `wait()` and destruction belong to one thread at a time.
- The pipe readers are `jobs::dedicated_thread`s, as 10_core.md C4 requires: the area links
  `conjure::core_jobs` privately for them (C2 as amended by code sweep F233, decision C14; `jobs`
  links only `foundation`, so there is no cycle) and creates no `std::thread` of its own. Both
  backends start them through `detail::pipe_reader` (`system_internal.h`), which registers the
  reader with the completion latch, runs the backend's drain function on the new thread and arrives
  at the latch when it returns. The threads are named for debuggers and profilers:
  `process-stdout` and `process-stderr` on Windows (one blocking `ReadFile` loop per pipe),
  `process-pipes` on POSIX (one `poll()` loop for both); each name fits the 15 bytes Linux keeps.
  A stop token alone cannot interrupt a blocking read. Windows sets a stop flag and repeats
  `CancelIoEx` until the readers finish, covering a read started just after the flag was checked.
  On POSIX the reader also watches a private close-on-exec pipe. A single byte wakes `poll()`
  on cancellation, and the reader checks this pipe before consuming more output. The owner
  closes the read ends after joining the reader. If the operating system refuses to start a
  reader, the process ends as for any `dedicated_thread` (`docs/CONVENTIONS.md` section 3).
- `runtime_loading`: the window and the enforcement flag are atomics; the listing is replaced whole under
  a mutex, and `admit()` copies the entries it needs before it hashes a file outside the lock.
- `dynamic_library`: no shared state; the OS loader serialises loading. One instance is not meant
  to be used from several threads at once.
- `image`: a value type; `stb_image`'s failure reason is a process-wide string, so a decode error
  message may be inaccurate when two threads decode invalid data at the same moment.

## Testing

`tests/core/system/` builds `conjure_core_system_tests` plus three helpers: `conjure_process_child`
(echo / stderr / both / exit / sleep / args / env / envlist / cwd / flood / trickle / stdin / pid /
signals / zero-write / spawn-sleeper / fds / wait-for / report modes; `wait-for <path>` runs until a marker
file appears, which is how the timing-sensitive cases gate the child on an event instead of a short
sleep, `fds` counts inherited descriptors, and `report <file> <release> [NAME]` writes its pid,
current directory, a variable and (Windows) whether it has a console window, then waits for the release
file: the start_detached cases read it) in the bin directory, and in `bin/core_system_libraries/`
(outside every loader's default search) `conjure_test_shared_library` (exports `conjure_test_add`
and `conjure_test_constant`) and `conjure_test_dependent_library` (imports the former, exports
`conjure_test_add_twice`). The tests receive the helper paths as compile definitions.
`test_process.cpp` also tests `detail::pipe_reader` on its own (through `core/system/system_internal.h`):
the reader thread carries its name as the operating system reports it (read with
`jobs::detail::current_thread_name()`), registers with the latch before it runs, joins once, and
refuses an empty drain function and a second start. That the backends themselves use it is pinned
through `detail::started_pipe_reader_count()`, a process-wide count of the readers `pipe_reader`
has started: a child with both pipes captured raises it by two on Windows and by one on POSIX, one
captured pipe by one, an uncaptured child not at all, so a backend that drained a pipe on a thread
of its own would come up short.
`test_runtime_loading.cpp` turns the gate on with `runtime_loading::set_enforced(true)` in every case and
restores the defaults when the case ends (`set_enforced(CONJURE_DISTRIBUTION)`, an open window, no listing);
it loads `conjure_test_shared_library` as a listed file, so the identity check runs on a real library.

```
python tools/build.py --build-dir build/core_system --target conjure_core_system_tests --test -R core_system
build/core_system/bin/conjure_core_system_tests.exe -ts="core.process"
```
