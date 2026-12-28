# platform

The window, its event stream and the per-frame input snapshot (`conjure::platform`, static library
`conjure::platform`, design `docs/design/11_platform.md`, contract `docs/ARCHITECTURE.md` 4.2). Everything
else in the engine - the swapchain, ImGui, scripting's `conjure_input_block`, the editor's `input.inject`, the
test harness - consumes three types: `window`, `event` and `input_state`.

## Main types (`engine/include/conjure/platform/`)

| Header | Contents |
|---|---|
| `window.h` | `window` (abstract; `pump_events() -> std::span<const event>`, `should_close` / `request_close` / `cancel_close`, sizes in logical and pixel units, title / size / position / fullscreen / cursor mode / clipboard / icon, `native_handle()`, Vulkan helpers, `as_null()`), `window_desc`, `window_flags`, `cursor_mode`, `display_server_hint`, `validate_window_desc`, `validate_window_icon`, `create_window(desc) -> result<unique_ptr<window>>`, `live_window_count` |
| `null_backend.h` | `null_backend final : window` - the virtual window: no OS calls, one "Null Monitor" 1920x1080@60, in-memory clipboard / cursor mode / gamepad names / icon images (`icons()`), test controls `push_event`, `simulate_resize / content_scale / monitor_scale / focus / minimise / close / drop_files`, `pending_event_count` |
| `event.h` | the trivially copyable event structs, `input_event` (nine input alternatives) and `event` (plus six window alternatives, same prefix order), `is_input_event`, `to_input_event`, `to_event`, `event_as<T>`, `event_name`, `to_string(event)` |
| `input.h` | `input`: `apply(event)` and `inject(input_event)` run the same state machine, `end_frame()` publishes the snapshot, `snapshot()`, `release_all()`, `skip_next_mouse_delta()`, `input_stats`; `change_cursor_mode(window, input, mode)` |
| `input_state.h` | `input_state` (512-key `key_bitset`s for down / pressed / released, modifiers, mouse position / delta / scroll, button masks, four `gamepad_state`, up to 16 text code points per frame); the shape `conjure_input_block` matches (the `key_bitset` shape the frame block copies is pinned in `input_state.cpp`) |
| `key.h`, `mouse_button.h`, `gamepad.h`, `button_action.h` | GLFW-numbered enumerations (`key::SPACE == 32` ... `key::MENU == 348`, `key::DEL`), `to_string` / `parse_*` (case-insensitive), `is_valid_*`, `key_modifier_flags` with `to_string` / `parse_key_modifier_flags` |
| `backend.h` | `backend_kind` (`NULL_BACKEND`, `GLFW`), `parse_backend_kind` (`UNKNOWN_BACKEND`), `is_backend_compiled`, `default_backend_kind` |
| `monitor.h`, `native_handle.h` | `video_mode`, `monitor_info`; `native_handle_kind` (`WINDOWS`, `COCOA`, `X11`, `WAYLAND`), `native_window_handle` |
| `platform_error.h`, `log_category.h`, `platform.h` | `platform_error` bound to the `"platform"` category; `LOG_PLATFORM`; umbrella plus `backend_version_string` |
| `file_opener.h` | `open_with_default_program`, `show_in_file_manager`, `open_folder`: a file in the program set for its kind, or in the file manager (#422), and a folder in the file manager |
| `file_picker.h` | `file_picker` (`pick`, `available`, `unavailable_reason`), `file_picker_request`: the system's open-file and pick-folder dialog, which waits for the person (#316) |
| `motion.h` | `reduced_motion()`: whether the person asked the system for less motion (Windows' "Animation effects") |
| `user_directories.h` | `user_config_directory()`: the per-user configuration folder (`%APPDATA%/Conjure`, `$XDG_CONFIG_HOME/conjure` or `~/.config/conjure`, `~/Library/Application Support/Conjure`), design P16; `user_documents_directory()`: where a person keeps their own files (Documents on Windows and macOS, the home folder on Linux) |

## Behaviour worth knowing

- **Edges and levels (P4).** `PRESS` on an up key sets `down` and `pressed`; `PRESS` on a down key, `RELEASE` on
  an up key, invalid codes and out-of-range buttons are ignored and counted in `input_stats::ignoredTransitions`;
  `REPEAT` never changes state. Press and release in one frame leave both edges set and `down` clear. A
  `focus_event{false}` (and `release_all()`) releases every key, mouse and gamepad button with a released edge and
  clears the modifiers; GLFW's own synthetic releases on focus loss then hit the no-op rule.
- **`end_frame()`** copies the accumulating state into the published snapshot (`frameIndex` incremented), then
  clears edges, `mouseDelta`, `scrollDelta` and text. Levels (`keysDown`, positions, axes, `connected`,
  `cursorInWindow`, `modifiers`) persist. `snapshot()` is a reference to the published copy.
- **Mouse delta** is skipped for the first move after construction, after a `cursor_enter_event{true}` and after
  `skip_next_mouse_delta()`. `change_cursor_mode` calls it when the window's cursor mode changed, where the OS
  repositions the cursor.
- **Cursor shape** is independent of the game's cursor mode. Both backends record the requested `cursor_shape`.
  GLFW caches each standard cursor on first use and uses the desktop default for unavailable shapes, with one WARN
  per missing shape and no ERROR. `cursor_shape::NONE` hides the pointer only in `cursor_mode::NORMAL`; a call whose
  hiding or showing of the pointer fails leaves the recorded shape unchanged.
- **Resize coalescing (P10).** Both backends deliver at most one `framebuffer_resized_event` per pump, as the last
  element of the batch, carrying the final size; `0 x 0` while minimised.
- **Event spans** are valid until the next `pump_events()`; `drop_files_event::paths` points into a window-owned
  buffer with the same lifetime. Both backends double-buffer: callbacks (glfw) or simulation controls (null) feed
  a *pending* vector that is never cleared at pump start, and the pump swaps it into the *delivered* vector it
  returns. That matters on glfw because Win32 and Cocoa raise the resize, focus and iconify callbacks
  synchronously inside `glfwSetWindowSize`, `glfwSetWindowMonitor` and `glfwShowWindow`, i.e. between two
  pumps; the next pump delivers them. The steady-state pump of both backends allocates nothing (vectors keep
  their capacity; only dropped file paths allocate).
- **One live window per process (v1).** A second `create_window` asserts and returns `INVALID_DESC`.
  `validate_window_desc` rejects a zero size when not fullscreen, a title over 255 bytes and an unknown backend.
- **GLFW backend** (`src/platform/glfw/`, built when `CONJURE_PLATFORM_GLFW`, default ON): `glfw_context` owns the
  process-wide init reference count, the error callback (every GLFW error is kept as the last error text quoted by
  `INIT_FAILED` / `WINDOW_CREATE_FAILED` / `CLIPBOARD_UNAVAILABLE` messages and logged at ERROR, or at DEBUG while a
  `glfw::expected_error_scope` names its code because the caller reports it in its own words) and the joystick /
  monitor callback dispatch; `glfw_window` holds the `GLFWwindow`, its callbacks, the gamepad poll (diff against
  the previous `glfwGetGamepadState`, triggers remapped to `[0, 1]`, no dead zone) and the monitor list (rebuilt
  only when a monitor callback fires). A monitor's work area follows `monitor_work_area.h`: the position is kept as
  the operating system reports it (`workAreaPosition`), which can be negative: on Windows and macOS the origin is
  the primary monitor's corner, on X11 and Wayland the corner of the whole desktop. Only the size
  is held at 0 or more (`workAreaSize`). `glfw_native.cpp` is the only file including `glfw3native.h`;
  `glfw_vulkan.cpp` the only one that sees Vulkan handle types (declared locally, no SDK dependency; 64-bit only,
  asserted, and an ODR caveat once the real `vulkan_core.h` is compiled into the same program - see the file
  header). Cocoa on macOS does not implement `CAPTURED`. A Wayland compositor without pointer locking cannot
  apply `DISABLED`. An unsupported mode or raw mouse motion returns `FEATURE_UNAVAILABLE` and warns once per
  mode or feature. GLFW stores a mode even when the platform refuses it, so `glfw/cursor_mode.h` reapplies
  the previous mode, including a pointer hidden by shape. A failed restoration or any other GLFW mode error
  returns `core::error_code::BACKEND_FAILURE`. On Wayland, where clients have no window position and cannot warp the
  cursor, the backend never asks GLFW: `set_position` returns `FEATURE_UNAVAILABLE`, `position()` returns the
  stored (never set) position and `set_cursor_position` warns once and does nothing, so no ERROR line is logged
  per call. `windowed_size()` keeps the last nonzero logical size through minimisation. The windowed
  size restored when leaving fullscreen is the last size the OS *confirmed* through the
  window size callback. The OS may have clamped the requested size. The position restored is the last windowed
  one, and a window created fullscreen without `window_desc::position` is centred on its monitor's work area (the
  monitor origin it reported while fullscreen would put the title bar off screen). Windowed fullscreen only (P12).
  A gamepad that found all four slots taken gets the first slot that frees: after a pump has delivered the slot's
  disconnect, the next pump rescans the joysticks before it polls, so the connect arrives one pump later, the
  disconnect's released edges are never wiped by the reset on connect and `gamepad_name()` stays empty until the
  connect is delivered.
  `glfw::expected_error_codes` names, per GLFW call, the codes that are a failure its caller reports itself: a
  cursor mode or shape the desktop lacks, and a clipboard that holds no text (`GLFW_FORMAT_UNAVAILABLE`, so
  `clipboard_text()` logs no ERROR for it; a clipboard that cannot be opened still does).
  A key event's modifier flags follow `key_modifiers.h`: the flag of a modifier key itself comes from the event
  (set by its press, cleared by its release unless the key on the other side is held), because X11 and Wayland
  report the modifiers as they were before the event, where Win32 and Cocoa report them as it leaves them.
- **Null backend** reports `framebuffer_size() == round(window_size() * nullContentScale)`, the same content scale on
  its virtual monitor (until `simulate_monitor_scale(vec2)` changes the monitor's `contentScale` alone: the window's
  `content_scale()` and framebuffer stay, no event is queued, as on a Windows or X11 monitor at 150 %, whose framebuffer
  is as large as the window), `is_focused() == true`, `is_visible()` following `window_flags::VISIBLE`,
  `native_handle().kind == NONE`, no Vulkan extensions and `VULKAN_UNSUPPORTED` from `create_vulkan_surface`. Its error
  contracts mirror glfw: `clipboard_text()` is `CLIPBOARD_UNAVAILABLE` until `set_clipboard_text` has been called (an
  empty copy counts as text, as on the OS clipboards) and `create_vulkan_surface` rejects a null `surface` or `instance`
  with `core::error_code::INVALID_ARGUMENT` before answering `VULKAN_UNSUPPORTED`. `gamepad_name(i)` is
  `"Null Gamepad <i>"` once a `gamepad_connection_event` for slot `i` has been delivered. Leaving fullscreen restores
  the last windowed position, not one set while fullscreen, as on glfw.
- **Close requests.** `should_close()` is a flag: `glfwWindowShouldClose` on glfw, `mShouldClose` on the null
  backend. `request_close()` sets it and queues no event; `cancel_close()` clears it (11_platform.md 3.4, 4.2).
  GLFW sets the flag before its close callback queues the `close_event`, so a `cancel_close()` withdraws the
  request and leaves the queued event to be delivered; the null backend's `simulate_close()` does the same (flag
  set, event queued). The engine's frame loop calls `cancel_close()` when a layer keeps the window open
  (`layer::on_close_request`, 06_engine_loop.md 2.8). `test_backend_conformance.cpp` checks the flag on both
  backends, `test_null_backend.cpp` that the queued event survives.
- **Per-user folders (P16).** `user_config_directory()` is two halves: `user_directories_windows.cpp` or
  `user_directories_posix.cpp` (picked by `if(WIN32)` in `CMakeLists.txt`; macOS differs inside the POSIX file
  behind `CONJURE_PLATFORM_MACOS`) gathers the environment, and the private `detail::resolve_user_config_directory`
  (`user_directories.cpp`, `user_directories_internal.h`) applies the rule, so tests check every system's rule on
  every host without reading the environment. Windows reads `APPDATA`, then `USERPROFILE`/AppData/Roaming, through
  the wide API and ignores a value that is not well-formed UTF-16; Linux takes an absolute `XDG_CONFIG_HOME` and
  otherwise `<home>/.config` (a relative value is ignored, as the XDG specification asks); macOS takes
  `<home>/Library/Application Support` and ignores `XDG_CONFIG_HOME`. `<home>` is `HOME`, or `getpwuid_r`'s entry
  when `HOME` is unset or relative (the user database is asked only then: the lookup may reach a network name
  service). "Absolute" is judged by the target system's rules (`detail::is_absolute_for`), not the host's
  `std::filesystem::path::is_absolute()`. The answer is lexically normal and the folder is never created;
  `core::error_code::NOT_FOUND` when no value the rule needs is absolute. `user_documents_directory()` works the same
  way (`detail::resolve_user_documents_directory`): Windows asks the shell (`SHGetKnownFolderPath`), so a Documents
  folder the person moved is found, and falls back to `USERPROFILE`/Documents.
- **File picker (#316).** `pick()` blocks until the person closes the dialog. Windows: `IFileOpenDialog` owned by the
  window, on the main thread when it is in a single-threaded apartment, otherwise on a `dedicated_thread` with its
  own while the main thread waits for the window's events. Linux: `zenity`, else `kdialog`, through `core::process`
  on a `dedicated_thread` until its output is drained; a code other than 0 (a pick) or 1 (a cancel) is a WARN with
  the program's first line of standard error. Meanwhile `glfw_window::wait_events` keeps the window answering and
  drops presses, text and scrolls, and every pointer move but the newest. On X11 the dialog is attached to the
  window (`--attach`); on Wayland the desktop places it, maybe behind. `pick()` opens a relative start folder
  against the working folder, and a path given back that does not exist is a WARN and no pick.
- **Opening a file.** The editor resolves a script inside the project's assets before handing its absolute
  path to `file_opener.h` on the main thread. The default program receives the file without a line number.
  Show in folder selects the file on Windows and macOS and opens its containing folder on Linux.
  `open_folder` opens a folder itself and reports `NOT_FOUND` for a file. Windows uses the shell, for a folder
  through its shell identity, so that a program with the folder's name beside it never starts instead. The other
  backends start `open` or `xdg-open` detached, so success reports the launch only.
- `CONJURE_PLATFORM_GLFW=OFF` builds a null-only library: `create_window(GLFW)` returns `BACKEND_NOT_COMPILED`,
  `is_backend_compiled(GLFW)` is false and `default_backend_kind()` is `NULL_BACKEND`. The editor requires the
  option ON (checked in the root `CMakeLists.txt`).

## Threading model

Every window call (`create_window`, destruction, `pump_events`, every setter and getter that touches GLFW,
clipboard, monitors), `user_config_directory()` and `user_documents_directory()` (they read the process environment,
which `setenv` on another thread could change) and every `input` mutation (`apply`, `inject`, `end_frame`,
`release_all`) is **main thread only** and asserts `core::jobs::is_main_thread()` in Debug and Development. `input::snapshot()` may be read from
any thread between two `end_frame()` calls; the reference must not be held across one. GLFW callbacks run on the
main thread inside `glfwPollEvents`, or the `glfwWaitEventsTimeout` of a file picker or of the Windows file opener, and
only append to the window's event vector. The module creates no threads but the file picker's, while its dialog is up,
and on Windows the file opener's, while the shell takes a file.

## Dependencies

`conjure::core` (public): `result` / `error` / `CONJURE_DECLARE_ERROR_CATEGORY`, logging, assertions,
`enum_flags.h`, math (`vec2`, `ivec2`, `uvec2`, `urect`), `core::jobs::is_main_thread`, `core::str::iequals`,
`platform_detect.h`. `conjure::thirdparty::glfw` (private, GLFW 3.4, pinned in `third_party/CMakeLists.txt`) when
`CONJURE_PLATFORM_GLFW`.

## Testing

`tests/platform/` builds `conjure_platform_tests`: one file per public header plus `test_window_events.cpp` (the
engine's frame step 3 against a null window), `test_user_directories.cpp` (each system's per-user folder rule through
the private resolver, with the environment given as values), `test_backend_selection.cpp` (option gating, the
`window_settings -> window_desc` mapping) and `test_backend_conformance.cpp` (`TEST_CASE_TEMPLATE` over a null and a
glfw factory; the glfw instantiations carry `[window]` in their name, require `CONJURE_TEST_WINDOW=1` and skip with exit
77 otherwise, so CI never opens a window). The conformance suite covers the events that programmatic changes produce
(`set_size`, `set_fullscreen` round trip, `show` / `hide`), not just the state they leave behind, because the glfw
instantiation is the only place a setter-driven event can be observed; the show / hide case briefly shows the window.
Review fixes carry `regression - platform-review-<n> ...` cases. Everything else is headless and deterministic.

```
python tools/build.py --build-dir build/mod_platform --target conjure_platform_tests --test -R platform
CONJURE_TEST_WINDOW=1 build/mod_platform/bin/conjure_platform_tests -ts="platform/backend_conformance"
```
