# Conjure Engine - Engineering Conventions

These rules apply to every file in the repository. They are enforced in code review and must be
followed by every contributor, human or AI. `docs/CODE_STYLE.cpp` is the authoritative style
reference; this document adds the project-specific conventions on top of it.

## 1. Naming

| Thing | Style | Example |
|---|---|---|
| Namespaces | snake_case | `conjure::ecs` |
| Classes / structs / enums / type aliases | snake_case | `class world`, `struct aabb` |
| Functions / methods | snake_case | `void destroy_entity(entity id)` |
| Local variables / parameters | camelCase | `const int chunkIndex = 0;` |
| Class member variables | camelCase with `m` prefix | `int mEntityCount = 0;` |
| Plain struct (aggregate) fields | camelCase, no prefix (R31 of `docs/design/09_cross_area_resolutions.md`) | `u32 chunkIndex = 0;` |
| Static members and file-scope statics | camelCase with `s` prefix | `static int sInstanceCount;` |
| Constants / constexpr / enum values / macros | ALL_CAPS | `constexpr int MAX_COMPONENTS = 256;` |
| Template parameters | PascalCase | `template <typename ComponentType>` |
| Files | snake_case | `world.h`, `world.cpp` |
| Public headers | `engine/include/conjure/<module>/<name>.h` (core areas: `conjure/core/<name>.h`, or `conjure/core/<area>/<name>.h` for large areas) | `conjure/ecs/world.h` |
| Private headers / sources | `engine/src/<module>/<name>.{h,cpp}` | |
| Tests | `tests/<module>/test_<name>.cpp` | `tests/ecs/test_world.cpp` |
| CMake targets | `conjure_<module>`, tests `conjure_<module>_tests`; core areas `conjure_core_<area>` / `conjure_core_<area>_tests` | |
| Macros | `CONJURE_` prefix | `CONJURE_ASSERT(x)` |

Abbreviations: only widely understood ones (`id`, `uuid`, `rhi`, `ecs`, `gpu`, `json`, `glm`).
No Hungarian notation beyond the `m`/`s` prefixes.

## 2. Files and headers

- `#pragma once` in every header. No include guards.
- Include order: own module headers, other Conjure headers, third-party, then standard library.
  Use quotes for Conjure headers (`#include "conjure/core/log.h"`) and angle brackets for others.
- One class per header where practical. Small helper structs may share the header of their owner.
- Every public header must compile on its own (include what you use).
- Public headers must not include third-party headers (glm is the only exception, through
  `conjure/core/math.h`). NVRHI, Jolt, GLFW, miniaudio, ImGui, yyjson stay in `src/`.
- Use the heading comment blocks from the style guide to split large files into regions.
- Keep every source unity-clean: `CONJURE_UNITY_BUILD` compiles a library's sources in batches, so a file-local name
  (anonymous namespace, `static` or file-scope `constexpr`) must not repeat one in another source of the same
  library. Prefix it with the file's name (`CONSOLE_PANEL_STRIP_KEY`), or, where that is impractical, set
  `SKIP_UNITY_BUILD_INCLUSION` on the source beside its `conjure_add_*` call with a comment saying why (every source
  that includes `<windows.h>` has it). The nightly `unity-build-windows` job catches a collision on Windows; the
  handbook's Building and Configuration chapter, "Faster local builds", has the details.

## 3. Language rules

- C++20. No compiler extensions.
- Engine code never throws and never catches (third-party code may). Return
  `conjure::core::result<T>` or `conjure::core::error` for recoverable failures and use
  `CONJURE_ASSERT` for programmer errors.
- Resource exhaustion inside the standard library is fatal and outside `result<>`: the
  `std::bad_alloc` of a container, string or `std::function` that cannot allocate, and the
  `std::system_error` that `std::thread` / `std::jthread` throw when the operating system refuses to
  create a thread, are never caught by engine code, so they end the process (`std::terminate`). A
  `result<T>` reports recoverable failures only.
- No raw owning pointers. Use `std::unique_ptr`, `std::shared_ptr` (sparingly), engine handles,
  or value types. Raw pointers and references are non-owning views only.
- A member that owns a type still incomplete in the header (a pimpl `std::unique_ptr<impl>`, a container of
  `std::unique_ptr<chunk>`) is initialised with braces, `std::unique_ptr<impl> mImpl{};`, never `= nullptr` or
  `= {}`: GCC instantiates the deleter for a copy-initialised default member initialiser and rejects the incomplete
  type. The special members of such a class are declared in the header and defined in the `.cpp`.
- No `new`/`delete` outside allocators. No `malloc` outside `core::memory`.
- Prefer `std::span`, `std::string_view`, `std::array`, `std::optional`.
- All variables initialised at declaration. One declaration per line.
- A record made from several values is built whole with designated initialisers
  (`entry added = {.descriptor = ..., .argsSchema = ...};`), not value-initialised and then assigned member by
  member: GCC 15 at `-O2` reports `-Wmaybe-uninitialized` on the second form
  (`engine/src/editor/core/command_registry.cpp`).
- An object's bytes are read while it is alive, never after `std::destroy_at`: GCC's lifetime dead-store
  elimination at `-O2` may drop the writes of an object that is destroyed before they are read
  (`default_component_bytes` in `conjure/ecs/component.h`).
- `enum class` with explicit underlying type for every enumeration, including flag sets. Flag
  enumerations end in `_flags`, have a `NONE = 0` member and get their operators from
  `CONJURE_ENUM_FLAGS(type);` (the macro call takes a semicolon). This is the project-specific
  refinement of the style guide's optional plain-enum flags: scoped enums keep flag names out of
  the global namespace where Windows macros live.
- Constructors and destructors are defined in the `.cpp` (even when empty), except `= default`,
  `= delete` and `constexpr` constructors of value types and small helper classes, which stay in
  the header. Members without a default initialiser are allowed only when the type has no
  sensible default (e.g. a `std::variant` set by every constructor) and carry a comment saying why.
- Copy control is written in the type: a type that must not be copied deletes its copy constructor and
  copy assignment itself and defaults (`noexcept`) or deletes its moves, as the example at the end of
  `docs/CODE_STYLE.cpp` shows. There is no copy-control base class and none is added (`10_core.md` C13).
- The style guide's `#region` / `#endregion` markers are not standard C++; use the comment-only
  heading blocks shown in the guide (as the engine does) and never `#pragma region`.
- `[[nodiscard]]` on functions returning results or handles.
- `const` and `constexpr` everywhere they apply. `noexcept` on move operations and trivial getters.
- No `using namespace` in headers. `using namespace conjure::<module>;` is allowed in the `.cpp`
  of a class belonging to that module (per the style guide).
- Threading: no raw `std::thread` / `std::jthread` outside `core::jobs`, and no `std::async` or raw
  OS thread call (`pthread_create`, `CreateThread`, `_beginthread`, `_beginthreadex`) in any folder,
  `core::jobs` included; code that needs a thread of its own holds a `core::jobs::dedicated_thread`
  (`tools/check_style.py` rule `thread-outside-jobs`, which reads the code outside `tests/`). Shared
  state is documented and guarded.
- Platform-specific code lives behind backend interfaces; no `#ifdef _WIN32` outside
  `core/platform_detect.h` and backend implementation files.
- Never name an enumerator or constant after a Windows macro. Known offenders: `ERROR`, `DELETE`,
  `IN`, `OUT`, `OPTIONAL`, `TRUE`, `FALSE`, `NEAR`, `FAR`, `OPAQUE`, `TRANSPARENT`, `ABSOLUTE`,
  `RELATIVE`, `DOMAIN`, `DIFFERENCE`, `IGNORE`, `INFINITE`, `TEXT`, `WIN32` (CMake defines it on every
  Windows build), `interface`, `min`, `max`. Use `ERR`, `REMOVE`, `INPUT`/`OUTPUT`,
  `NEAR_PLANE`/`FAR_PLANE`, `WINDOWS`, etc. instead. `tools/check_style.py` knows the list.

## 4. Error handling and logging

- `CONJURE_LOG_TRACE/DEBUG/INFO/WARN/ERROR(category, fmt, ...)` using `std::format` syntax.
  Each module declares its own category in `<module>/log_category.h`.
- `CONJURE_ASSERT(condition, "message")` and `CONJURE_VERIFY(condition, ...)` both check in
  Debug and Development. In Distribution `CONJURE_ASSERT` compiles out entirely while
  `CONJURE_VERIFY` still evaluates its expression (use it for calls with side effects).
  `CONJURE_UNREACHABLE()` is fatal in every configuration.
- Functions that can fail at runtime (I/O, parsing, device creation) return `result<T>`.

## 5. Documentation

- Public methods carry `/// <summary>` blocks as in the style guide. Private ones only when useful.
- Comments explain *why*. The code explains *what*.
- Each module has `engine/src/<module>/README.md`: purpose, main types, threading model, how to
  test it.

## 6. Testing

The binding design is `docs/design/08_testing.md` (sections 5.1 and 7.4 in particular); this section
is its summary.

- doctest, included only through `conjure/testing/doctest.h`. Every module has a
  `conjure_<module>_tests` executable declared with
  `conjure_add_test_module(<module> SOURCES ... [DEPS ...] [LABELS ...] [TIMEOUT s])` from
  `cmake/ConjureTesting.cmake`; every `TEST_CASE` becomes one CTest entry named `<module>.<case>`
  (labels `unit;<module>;...`, `SKIP_RETURN_CODE 77`), so case names must be unique within the
  executable and must not contain `;` or unbalanced `[` / `]`.
- `tests/<module>/test_<name>.cpp` mirrors `engine/include/conjure/<module>/<name>.h` one to one
  (core areas: `tests/core/<area>/test_<name>.cpp`); a header without a test file fails
  `tools/check_style.py --tests-mirror-headers` unless listed with a reason in
  `tools/style_exceptions.json`. Each file opens with `#include "conjure/testing/doctest.h"` and
  `TEST_SUITE("<module>/<name>")`.
- `TEST_CASE("<type> - <behaviour in plain English>")`, e.g.
  `"slot_map - erase invalidates the handle generation"`. Variants are `SUBCASE`s, never copies.
  Loops use `CAPTURE(index)`. Name tags, filterable with `-tc` when running an executable directly:
  `[slow]` (> 1 s), `[parallel]` (asserts on multi-worker behaviour), `[scripting]`, `[window]`
  (needs a real window; guarded by `CONJURE_TEST_REQUIRE(precondition::REAL_WINDOW)`), `[timing]` (measures
  real sleeps on the steady clock). A `[timing]` case gets the CTest label `timing` and `RUN_SERIAL` from its
  directory's tag-label side file (`tests/core/time/CMakeLists.txt`), so no other case runs beside it and delays its
  wake-ups; no preset excludes the label, so it runs in the default set (amended 2026-12-11, code sweep F230).
  Every bug fix adds `TEST_CASE("regression - <issue id> <summary>")`.
- `REQUIRE` only when continuing would dereference an invalid result; `CHECK` otherwise. Floats use
  `doctest::Approx` or `CONJURE_CHECK_APPROX`. Results use `CONJURE_REQUIRE_OK`, `CONJURE_CHECK_OK`
  and `CONJURE_CHECK_ERROR(expression, errorCode)`. Every fixture is a local in the case body
  (`TEST_CASE_FIXTURE` allowed; fixture inheritance not).
- A pointer the case goes on to use (a `find()`, an asset's `get()`) goes through
  `CONJURE_REQUIRE_NOT_NULL(expression)`, which yields a reference to the object. It evaluates the expression
  once, logs a null at the caller's line and ends the case as `REQUIRE` does, so GCC's `-Wnull-dereference` sees
  the dereference on the non-null path only; a `REQUIRE(pointer != nullptr)` before the use cannot show it that.
  `DOCTEST_CONFIG_SUPER_FAST_ASSERTS` lets it work inside `CHECK(...)`, but never use it inside
  `CHECK_NOTHROW` or `CHECK_THROWS*`: they catch the exception that ends the case.
- Fixed-index writes into a byte vector use `.at()` (`badMagic.at(0) = std::byte{'X'};`), not `[]`, `front()`
  or `back()`.
- Support types (`tests/support/include/conjure/testing/`, namespace `conjure::testing`):
  `log_capture` (fails the case on an ERROR unless `allow_errors()`), `expect_assert` and
  `CONJURE_CHECK_ASSERTS(statement)` for code that must assert, `memory_guard` (live allocations
  back to the baseline), `allocation_scope` and `CONJURE_CHECK_NO_ALLOCATIONS(statement)` for
  allocation gates, `temp_directory` for file I/O, `repo_asset()` / `downloaded_asset()`,
  `environment()` for the seed and thread count, `CONJURE_TEST_REQUIRE(precondition)` as the first
  statement of a case with a machine precondition (exits 77 under CTest, returns in a direct run).
- Forbidden in tests: `sleep_for`, real clock reads (a standard clock's `now()`, `core::stopwatch`,
  `core::default_clock()`: inject a clock instead; amended 2026-12-22, #346), `std::thread` (use `core::jobs`),
  randomness not derived from `environment().seed`, file I/O outside `temp_directory`, third-party headers
  (test through the public API), absolute paths, reading environment variables (only `test_main`
  does; a case of code that looks at `PATH` or `INCLUDE` may change it for its own process and put it back,
  08_testing.md, amended 2026-12-29). `* doctest::skip()` requires a comment with the tracking issue; `[scripting]` cases carry
  `* doctest::timeout(60)`. Two kinds of case are sanctioned exceptions to the wall-clock rule. The steady-clock cases
  of `tests/core/time/test_clock.cpp` test `core::steady_clock` and `default_clock()` themselves (monotonic readings,
  `sleep_until` never returning early, the `[timing]` overshoot case), so they read and sleep on the real clock
  through those, never through `sleep_for` (amended 2026-12-11, code sweep F230). A case that tests a function taking a
  `std::chrono::steady_clock` deadline, such as `job_system::wait_until`, may read that clock to build the deadline,
  directly or through `testing::far_deadline()` in `tests/core/jobs/jobs_test_support.h`: the function has no other
  clock to hold it against (amended 2026-12-22, code sweep F584). `tools/check_style.py` reports every read it finds; a
  file with a real need, these included, has an entry with its reason in `tools/style_exceptions.json` (a test helper
  that bounds a wait for work on other threads by a real deadline when no clock is injected, a golden test that must not
  hang). A performance budget is a benchmark threshold, which the nightly run enforces, and not a unit test's check
  (amended 2026-12-22, #346).
- Tests are headless: use the `null` backends. No test may require a GPU, window, or audio device.
- Every public type gets at least: construction/destruction, happy path, failure path (each
  `error_code` a `result` function can return), edge cases (empty, max, invalid or stale handle).
- Benchmarks live in `tests/benchmarks` and are not part of the default ctest run (the test presets
  exclude the labels `benchmark|golden|kit_visual|ui_visual|downloaded|slow|process`).
- `tools/check_style.py` runs as the CTest entry `style.check` (label `style`) and in CI; every
  public header also compiles alone through `conjure_header_check` (part of the default build).
- Formatting (`docs/design/08_testing.md` D17): `tools/check_style.py` is the only C++ style gate;
  `.clang-format` is an optional local aid that approximates `docs/CODE_STYLE.cpp` and that no CI step
  runs. C# layout is a gate: `dotnet format --verify-no-changes` must pass for `Conjure.Managed`,
  `Conjure.Bootstrap`, `Conjure.TestScripts` and `Conjure.Ui` (rules in the `[*.cs]` section of
  `.editorconfig`). The CI step is the last of `style-and-headers`, reports all four projects, and runs the
  formatter the repository's `global.json` selects (SDK `10.0.100` with `rollForward` `latestFeature`: the
  newest installed `10.0` SDK, which is the one its `actions/setup-dotnet` step installs).
- Run everything with `python tools/build.py --test` (the host's default preset; on Windows it imports the MSVC
  environment itself). Configure Windows trees only through `tools/build.py`: a bare `cmake --preset` from a shell
  without that environment caches empty compiler flags, and the next configure refuses the tree.

## 7. CMake

- Modules are declared with `conjure_add_module(<name> SOURCES ... PUBLIC_DEPS ... PRIVATE_DEPS ...)`.
- Third-party dependencies are declared once in `third_party/CMakeLists.txt` or a file it includes
  (FetchContent, pinned tags/commits or archive URLs with their SHA-256, `SYSTEM`, `EXCLUDE_FROM_ALL`) and exposed
  as `conjure::thirdparty::<name>` targets. Each one registers its licence with `conjure_third_party_notice()`
  beside the pin; `THIRD_PARTY_NOTICES.md` is generated from those
  (`python tools/third_party_notices.py --build-dir <tree>`; CTest `notices.up_to_date` fails until then).
- Warnings are errors. The warning set is in `cmake/ConjureWarnings.cmake`. Third-party targets
  have warnings suppressed via `SYSTEM` includes. A warning in Conjure's own code is fixed in the code. The
  warning set's few deliberate exceptions live in `cmake/ConjureWarnings.cmake`, and a pragma (push and pop
  around the lines it covers, with a comment saying why) is only for a warning that a third-party interface
  causes: stb's macros expanding in a Conjure file, or Jolt's printf-style trace callback. The Linux GCC 15
  Development build (`linux-gcc-dev`, `-O2 -Werror`) compiles clean that way.
- No globbing for sources. List every file.

## 8. Git

- Conventional commit subjects: `core: add slot_map`, `renderer: implement cascaded shadows`.
- Every commit builds and passes tests. Code review before commit (see AGENTS.md).
- Never commit build outputs, downloaded assets, or IDE files (see `.gitignore`).

## 9. Console portability

The owner adopted these rules for all new code on 2026-12-08, so that a partner can later port Conjure to consoles
without unpicking it. Code that a Distribution build ships must follow them; the editor and the tools run only on
desktops. Existing code that breaks a rule is listed explicitly in
`tools/portability/existing_violations.json` and is not extended:
the CI check fails when a count grows and when a listed count is higher than the code (the list only shrinks). Code
loading is the one rule without such a list: it works from an allowlist.

- Runtime-loaded components come from an allowlist (owner's ruling, 2026-12-10). A Distribution build loads code at
  run time only from the components listed here, and each one is loaded only at startup, only when the export lists
  it, and only after its identity is checked; nothing loads mid-game. A new need is added to this list by review,
  never as an exception. The list is kept as data in
  `tools/portability/runtime_components.json`, which names each
  component's loading sites, identity and libraries; this table and that file name the same entries, and
  `tools/check_portability.py` (#222) holds the code, the table and the file to each other. At run time
  `conjure/core/runtime_loading.h` admits each load: the exported `project.json` lists the components
  (`runtime_components`), the startup window closes when the application has started, and in Distribution plugin
  discovery is off.

  | Component | What it loads |
  |---|---|
  | C# runtime | the .NET host (hostfxr), and through it the .NET runtime and the game's managed assemblies |
  | Game module | the native modules the export lists: the project's game module and the native modules it ships |
  | `conjure_freetype` | FreeType, shipped only with games that draw DYNAMIC text (D64) |
  | Graphics API loader | the system's Vulkan loader (`vulkan-1.dll`, `libvulkan.so.1`, `libvulkan.so`, `libvulkan.1.dylib`, `libvulkan.dylib`, `libMoltenVK.dylib`), which the Vulkan rhi backend opens when it creates its device (existing code, listed on review 2026-12-10) |
  | GLFW window-system libraries | the operating-system libraries GLFW opens when the platform layer starts it at startup, and the system's Vulkan loader for a Vulkan surface (windows have no client API, so no OpenGL library): on Windows `user32.dll`, `dinput8.dll`, `xinput1_4.dll`, `xinput1_3.dll`, `xinput9_1_0.dll`, `xinput1_2.dll`, `xinput1_1.dll`, `dwmapi.dll`, `shcore.dll`, `ntdll.dll`, `vulkan-1.dll`; on Linux `libX11.so.6`, `libX11-xcb.so.1`, `libXcursor.so.1`, `libXext.so.6`, `libXi.so.6`, `libXinerama.so.1`, `libXrandr.so.2`, `libXrender.so.1`, `libXxf86vm.so.1`, `libxkbcommon.so.0`, `libwayland-client.so.0`, `libwayland-cursor.so.0`, `libwayland-egl.so.1`, `libdecor-0.so.0`, `libvulkan.so.1`; on macOS `libvulkan.1.dylib` |
  | miniaudio audio backends | the operating-system audio libraries miniaudio opens when the audio backend creates its context at startup, backend by backend: on Windows `kernel32.dll`, `ole32.dll`, `user32.dll`, `advapi32.dll`, `avrt.dll`, `dsound.dll`, `winmm.dll`, `libjack.dll`, `libjack64.dll`; on Linux `libpulse.so`, `libpulse.so.0`, `libasound.so.2`, `libasound.so`, `libjack.so`, `libjack.so.0`; on macOS `/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation`, `/System/Library/Frameworks/CoreAudio.framework/CoreAudio`, `/System/Library/Frameworks/AudioUnit.framework/AudioUnit`, `/System/Library/Frameworks/AudioToolbox.framework/AudioToolbox` |

- All file IO goes through `core::vfs` (`conjure/core/vfs/`). Only the file systems behind it and the platform
  backends call the operating system's file functions.
- A path that code outside `core/vfs` and the platform backends still hands to `std::filesystem` or a stream, the
  editor's code included, goes through `core::native_path`, or `core::native_walk_root` for a walk
  (`conjure/core/native_path.h`): Windows refuses the usual form of a path past 260 characters. The path a person
  sees or a file keeps is the usual form. To compare two paths, or to ask whether one lies inside another, take
  `core::canonical_path` of both, not `std::filesystem::weakly_canonical`, which loses its way on Windows' long form.
  `tools/check_portability.py` holds this; a call that is right without it is listed one by one with its reason in
  `tools/portability/plain_path_calls.json`.
- Memory budgets are explicit: a subsystem states what it may allocate and tests or CI check it
  (`tools/portability/memory_budgets.json`, one row per engine module).
- Seams stay narrow: renderer code reaches the graphics API only through `rhi`, and other code reaches the operating
  system only through `platform` and `core`'s system wrappers.
