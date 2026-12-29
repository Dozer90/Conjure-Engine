[Learn the Source](../index.md) → [Development](index.md)

# Building and Configuration
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
<a id="build-pipeline"></a>

This chapter explains the CMake build from the root `CMakeLists.txt` down: how the three configurations
are created, what the `conjure_add_*` helpers do to a target, how the umbrella shared library
`conjure_shared` and game modules are built, how shaders are compiled and indexed, how warnings and sanitizers
are applied, how third-party libraries are pinned and kept out of our warning set, where the generated headers
come from, and how the configured build steps fit together.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
<a id="1-configure-flow"></a>

## Configure flow

The root `CMakeLists.txt` (CMake 3.28+) runs in this order:

1. `include(cmake/ConjureConfigs.cmake)` **before** `project()`, so `Debug;Development;Distribution` exist
   for every target including fetched ones.
2. `project(Conjure VERSION 0.1.0 LANGUAGES C CXX)`, then `conjure_derive_config_flags()` copies the
   `RelWithDebInfo` / `Release` compiler and linker flags into the custom configurations (Development without
   MSVC's incremental linking, section 2).
3. In-source builds are rejected; `cmake/` is added to `CMAKE_MODULE_PATH`.
4. Options (section 3) and their consistency checks.
5. Global settings: C++20 without extensions, position-independent code, `CMAKE_EXPORT_COMPILE_COMMANDS`,
   `USE_FOLDERS`, outputs in `${PROJECT_BINARY_DIR}/bin` (executables and shared libraries) and `lib`
   (static libraries). MSVC additionally gets `/MP /utf-8 /Zc:__cplusplus /Zc:preprocessor /EHsc /bigobj`.
6. `include(ConjureWarnings)`, `include(ConjureModule)`, `include(ConjureSharedLibrary)`, `include(ConjureTesting)`,
   `include(ConjureSanitizers)`. `ConjureSanitizers` has to come before the first `add_subdirectory()`: a
   ThreadSanitizer build sets its flags for the whole directory tree, and the file stops the configure with a fatal
   error when a directory was added before it ([Sanitizers](#6-sanitizers)).
7. `add_subdirectory(third_party)`, then `engine`, then `conjure_finalise_engine()` (every engine library is declared by
   now), then `include(ConjureManaged)` and `managed` (when `CONJURE_BUILD_MANAGED AND CONJURE_WITH_SCRIPTING`),
   `editor`, `runtime`, `samples`, and `tests` (after `enable_testing()`), each behind its option. `samples` comes
   before `tests` because the tests look for the samples' targets with `if(TARGET ...)`, which cannot see a target
   declared later.
8. `include(ConjurePackaging)` adds the install rules and packages of the downloadable editor once every target exists
   ([Packaging and Releases](packaging-and-releases.md)), then `conjure_print_configuration_summary()` prints the
   resulting matrix.

`engine/CMakeLists.txt` walks `CONJURE_ENGINE_MODULES` in dependency order and adds every module directory, as do
`engine/src/core/CMakeLists.txt` for `CONJURE_CORE_AREAS`, `tests/CMakeLists.txt` for `CONJURE_TEST_MODULES` and
`tests/core/CMakeLists.txt` for `CONJURE_CORE_TEST_AREAS`. A listed directory without a `CMakeLists.txt` stops the
configure with a `FATAL_ERROR` naming the list and the path, as do a missing `tests/integration/` and, with
`CONJURE_BUILD_BENCHMARKS`, a missing `tests/benchmarks/`: a skip could only hide a typo or a lost file that later
shows up as unrelated link errors. A subsystem still turns off, because each module's `CMakeLists.txt` honours its
`CONJURE_WITH_*` option (the editor, `CONJURE_BUILD_EDITOR`) and returns early, and the test directory of an optional
module checks for its module's target (`tests/core` for `conjure::core_<area>`). With samples enabled, a listed
sample such as `feature_test` must have its `CMakeLists.txt`. When `CONJURE_WITH_RENDERER` is on,
`engine/CMakeLists.txt` also includes `ConjureShaders` and adds `engine/shaders/`.

<a id="2-configurations"></a>

## Configurations

`cmake/ConjureConfigs.cmake`:

- Multi-config generators get `CMAKE_CONFIGURATION_TYPES "Debug;Development"`, or `"Debug;Development;Distribution"`
  when the cache holds `CONJURE_BUILD_EDITOR=OFF`: the editor is never part of a Distribution build and a
  multi-config tree builds every configuration from one set of targets, so the configuration exists there only
  without the editor. Single-config generators default `CMAKE_BUILD_TYPE` to `Development` and restrict its
  choices to the three.
- `conjure_derive_config_flags()` sets `CMAKE_<LANG>_FLAGS_DEVELOPMENT` from `RELWITHDEBINFO` and
  `CMAKE_<LANG>_FLAGS_DISTRIBUTION` from `RELEASE` (same for `EXE/SHARED/MODULE/STATIC` linker flags), and
  maps imported targets that only know the standard configurations with
  `CMAKE_MAP_IMPORTED_CONFIG_DEVELOPMENT "RelWithDebInfo;Release;"` and `..._DISTRIBUTION "Release;RelWithDebInfo;"`.
- On MSVC, Development does not link incrementally: the derivation turns the `/INCREMENTAL` of CMake's
  `RelWithDebInfo` linker flags into `/INCREMENTAL:NO`, in a value already cached too, because the benchmarks are
  enforced in Development (`tests/benchmarks/README.md`) and incremental linking adds padding and jump thunks that
  Distribution does not have. `/debug` stays; every Development relink of `conjure_shared` and of the test and
  benchmark executables is a full link, while Debug, the default of `tools/build.py`, keeps incremental linking.
- Before it derives anything, `conjure_derive_config_flags()` refuses a tree whose cached flags are not usable with a
  compiler of the MSVC front end (`cl` and `clang-cl`): a configuration with no C or C++ flags at all, or an
  optimising one (Development, Distribution) without `/O1`, `/O2` or `/Ox`. A Ninja tree whose first configure ran
  from a shell without the MSVC environment (`cmake --preset` instead of `tools/build.py`) fails to find `cl`, yet
  caches empty compiler and linker flags that CMake never initialises again, so without the check Development
  would build at `/Od` and Debug without `/RTC1`. Flags set on purpose pass as long as each optimising
  configuration keeps an `/O` switch. The error names the tree and the repair, a fresh cache with the tree's
  options given again:

  ```bash
  python tools/build.py --preset <preset> --build-dir <tree> --configure-only -- --fresh -D<option>=<value> ...
  ```

  `--fresh` forgets every `-D` option, so the command in the error passes the tree's `CONJURE_*` entries again,
  and a tree whose generator is not its preset's (Ninja Multi-Config, say) gets `-G "<generator>"` as well.
  The CTest entries `build.msvc_flag_rules` and `build.msvc_flags_without_environment_fail_configure` hold the rule
  and the refusal.
- Before `project()` it sets `CMAKE_MSVC_DEBUG_INFORMATION_FORMAT` to `$<$<CONFIG:Debug,Development>:ProgramDatabase>`
  unless one is given (CMP0141 takes `/Zi` out of the flag defaults, and CMake's own default names only Debug and
  RelWithDebInfo), so MSVC Development objects carry debug info and Distribution produces no PDB.
- `conjure::platform_defines` (`cmake/ConjureWarnings.cmake`) adds `CONJURE_DEBUG=1`, `CONJURE_DEVELOPMENT=1`
  or `CONJURE_DISTRIBUTION=1` through `$<CONFIG:...>` generator expressions, plus `CONJURE_WITH_*` and
  `CONJURE_RHI_*` for the enabled subsystems. On Windows it also defines `NOMINMAX`, `WIN32_LEAN_AND_MEAN`,
  `UNICODE`, `_UNICODE`, `_CRT_SECURE_NO_WARNINGS`.
- A single-config `Distribution` build forces `CONJURE_BUILD_EDITOR` off; a multi-config tree with the editor on
  has no `Distribution` configuration at all (above), so the `*-dist` presets are the way to build what ships.
  `conjure_add_executable(... WIN32_GUI)` hides the console window only in Distribution
  (`WIN32_EXECUTABLE $<CONFIG:Distribution>` and `/ENTRY:mainCRTStartup` on MSVC) so developers keep stdout.
- `CONJURE_WITH_SCRIPTING` needs the .NET host pack (`cmake/FindNetHost.cmake`). When the root file does not
  find it, scripting and `CONJURE_BUILD_MANAGED` are turned off for that tree with a CMake warning instead of
  failing the configure; `-DCONJURE_WITH_SCRIPTING=OFF` makes the choice explicit.

<a id="3-options-and-consistency-rules"></a>

## Options and consistency rules

The option table is in [Build Options](building-and-configuration.md#7-build-options). The root file enforces:

| Rule | Error |
|---|---|
| `CONJURE_BUILD_EDITOR` requires `CONJURE_PLATFORM_GLFW` | the editor renders through Dear ImGui's GLFW backend |
| `CONJURE_WITH_RENDERER` requires `CONJURE_RHI_D3D12` or `CONJURE_RHI_VULKAN` | a renderer with no backend is a configure error |
| `CONJURE_WITH_RENDERER=OFF` requires `CONJURE_BUILD_RUNTIME` and `CONJURE_BUILD_EDITOR` off | without the renderer the `rhi` module is skipped, and `conjure_engine`, the runtime, the editor and the bindings go with it, so a configure that still asks for the runtime or the editor would build no executable. It stops with a `FATAL_ERROR` that names the options to turn off (`-DCONJURE_BUILD_RUNTIME=OFF`, `-DCONJURE_BUILD_EDITOR=OFF`, whichever of the two is on), before `third_party/`, so nothing is fetched. A renderer-off build is a modules-only tree: the modules that do not need the renderer and their tests, as the nightly `renderer-off-linux` job builds it ([Continuous Integration](continuous-integration.md#6-the-nightly-workflow)); CTest `build.renderer_off_configure` holds the rule ([Testing and Benchmarks](testing-and-benchmarks.md#9-header-style-export-and-documentation-checks)) |
| `CONJURE_RHI_D3D12` is `OFF` (cache `INTERNAL`) off Windows | D3D12 is Windows only |
| `CONJURE_ENABLE_TSAN` excludes `CONJURE_ENABLE_ASAN` and MSVC | `cmake/ConjureSanitizers.cmake` |
| `CONJURE_WITH_SCRIPTING` needs the .NET host pack | When `find_package(NetHost QUIET)` fails, the root CMake file warns and disables scripting and the managed build for this tree. |

<a id="4-module-helpers"></a>

## Module helpers

`cmake/ConjureModule.cmake` declares the three target kinds. Libraries link `conjure::platform_defines` publicly (so the
`CONJURE_*` macros reach consumers) and `conjure::warnings` / `conjure::sanitizers` privately; executables
(`conjure_add_executable`, and `conjure_add_test_executable` in `cmake/ConjureTesting.cmake`) link all three privately.

<a id="41-conjure_add_module"></a>

### `conjure_add_module`

```cmake
conjure_add_module(<name>
    SOURCES         <files...>          # required; private sources and headers under engine/src/<name>
    PUBLIC_HEADERS  <files...>          # absolute paths under engine/include/conjure/<name>
    PUBLIC_DEPS     <targets...>        # dependencies that leak into the public headers
    PRIVATE_DEPS    <targets...>        # dependencies used only in .cpp files (third-party goes here)
    PUBLIC_DEFINES  <defs...>
    PRIVATE_DEFINES <defs...>
)
```

Creates the static library `conjure_<name>` with alias `conjure::<name>`; public include directories `engine/include`
and `${PROJECT_BINARY_DIR}/generated/include`, private `engine/src`; the private define `CONJURE_MODULE_NAME="<name>"`;
`FOLDER "Engine"`; the target property `CONJURE_PUBLIC_HEADERS` (read by `conjure_header_check()`); registration in the
global property `CONJURE_STATIC_LIBRARIES` through `conjure_register_static_library()` (whole-archived into
`conjure_shared` by `conjure_finalise_engine()`); and a `source_group(TREE engine)` for IDEs. Unknown arguments and a
missing `SOURCES` are fatal.

<a id="42-conjure_add_core_area"></a>

### `conjure_add_core_area`

Same arguments and behaviour as `conjure_add_module`, but the target is `conjure_core_<area>` with alias
`conjure::core_<area>`, `FOLDER "Engine/core"` and `CONJURE_MODULE_NAME="core"`. Areas list the other areas they use in
`PUBLIC_DEPS` (`conjure::core_foundation` at least); nothing is implied. The real declaration of the math area:

```cmake
conjure_add_core_area(math
    PUBLIC_HEADERS
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/math.h
        ${PROJECT_SOURCE_DIR}/engine/include/conjure/core/math/aabb.h
        # ... one line per public header
    SOURCES
        aabb.cpp
        frustum.cpp
        look_rotation.cpp
        look_rotation.h
        projection.cpp
        ray.cpp
        transform.cpp
    PUBLIC_DEPS
        conjure::core_foundation
        conjure::thirdparty::glm
)
```

`engine/src/core/CMakeLists.txt` then links every area into the `INTERFACE` umbrella `conjure::core`, which
is what other modules depend on. `tests/core/CMakeLists.txt` adds one test directory and one
`conjure_header_check(conjure_core_<area>)` per area.

<a id="43-conjure_add_executable"></a>

### `conjure_add_executable`

```cmake
conjure_add_executable(<name> [WIN32_GUI] SOURCES <files...> DEPS <targets...> DEFINES <defs...> FOLDER <folder>)
```

An `add_executable` with the shared interface targets, `FOLDER` defaulting to `Executables`, and the Distribution-only
GUI subsystem described in section 2. `tests/core/system/CMakeLists.txt` uses it for the `conjure_process_child` helper.
An MSVC Distribution build copies the toolchain's `vcruntime140*.dll` and `msvcp140*.dll` next to `conjure_runtime`
after it links (`runtime/cmake/ConjureMsvcRuntime.cmake` takes a redistributable folder not older than the compiler's
toolset); export step 5 ships them.

> [!WARNING]
> `PUBLIC_DEPS` becomes part of every consumer's include path and link line. A third-party target listed
> there (other than `conjure::thirdparty::glm`) would let its headers reach public headers, which
> `tools/check_style.py` rejects (`third-party-include`: a public header includes Conjure and C++ standard
> library headers only, glm through `conjure/core/math/glm_types.h`). Keep yyjson, stb, Jolt, NVRHI, GLFW,
> miniaudio, ImGui and nethost in `PRIVATE_DEPS`.

<a id="44-the-umbrella-shared-library-and-game-modules"></a>

### The umbrella shared library and game modules

`cmake/ConjureSharedLibrary.cmake` provides `conjure_finalise_engine()`, called once by the root file right
after `add_subdirectory(engine)` (idempotent). It creates two targets:

| Target | What it is |
|---|---|
| `conjure_abi_identity` | custom target writing `${PROJECT_BINARY_DIR}/generated/include/conjure/modules/abi_identity.h`: `CONJURE_ABI_HEADER_HASH` (a hash over every public header of every engine module and the two macro tables `native_api.inl` and `bindings_error.inl`, recomputed at build time), `CONJURE_ABI_COMPILER_MAJOR` and the runtime facts `CONJURE_ABI_RUNTIME_DYNAMIC_CRT` / `_ASAN` / `_UBSAN` / `_TSAN` (a module's signature takes its compiler, CRT and sanitizer facts from the module's own compile, [Modules](../engine/modules.md#31-the-abi-handshake)); `conjure_modules` and `conjure_shared` depend on it |
| `conjure_shared` (alias `conjure::shared`) | `SHARED` library whole-archiving every library in `CONJURE_STATIC_LIBRARIES` (every engine module; `editor_core`, `editor_kit` and `editor_ui` outside Distribution), so one copy of every engine symbol and global exists in the process; consumers get `CONJURE_SHARED_IMPORTS`, the engine include directories, every engine library's interface definitions, `conjure::platform_defines` and glm |

Every static library is compiled with `CONJURE_SHARED_EXPORTS` and hidden visibility (`conjure_apply_export_settings()`
in `cmake/ConjureModule.cmake`), so `conjure_shared` exports exactly the declarations that carry `CONJURE_API`
(`conjure/core/api.h`) on every platform and nothing is generated at build time. `tools/check_exports.py` keeps the
annotations complete and reads the export count back from the built library; both run as the CTest entries
`exports.check_annotations` and `exports.count_shared_library` (limit 52,428 of the 65,535 a Windows DLL may hold),
with `exports.check_tool` as the checker's self-test. [Modules module](../engine/modules.md) 7 has the export story in
detail; `tools/check_distribution_symbols.py` (CTest `runtime.distribution_symbols`, label `process`) proves that the
Distribution `conjure_runtime` and `conjure_shared` carry no editor or ImGui symbol.

`conjure_add_game_module()` (`cmake/ConjureModule.cmake`) builds a plugin or game module:

```cmake
conjure_add_game_module(<target>
    MANIFEST    <module.json>           # required; the "name" (and optional "binary") are read from it
    SOURCES     <files...>              # required
    [NAME <module name>] [OUTPUT_ROOT <dir>] [DEPS <targets...>] [DEFINES <defs...>] [EDITOR_UI]
)
```

It creates a `SHARED` library linking `conjure::shared` privately (never the static libraries), with hidden
visibility, `CONJURE_MODULE_NAME="<name>"`, `FOLDER "GameModules"`, `$ORIGIN` / `@loader_path` rpaths, and
every output under `<OUTPUT_ROOT or manifest directory>/bin/<platform>-<arch>-<config>` (the binary triplet of
). `tests/modules/CMakeLists.txt` uses it for the fixture plugins; the handbook chapter
[Creating a module](../extensions/creating-a-module.md) 3 shows the call from a module author's side.

<a id="45-link_engine_shared"></a>

### `LINK_ENGINE_SHARED`

`conjure_add_test_module()` and `conjure_add_test_executable()` accept `LINK_ENGINE_SHARED`, which links
`conjure::shared` and `conjure::test_support_shared` instead of the static libraries so that a test host and
the plugins it loads share one engine copy. `tests/modules/` is the suite that needs it; the consequences for
`memory_guard` are in [Testing and Benchmarks](testing-and-benchmarks.md#2-registering-tests-with-cmake).

<a id="46-shaders"></a>

### Shaders

`cmake/ConjureShaders.cmake` provides `conjure_add_shaders(TARGET <name> OUTPUT_DIR <dir> SHADERS <entries...>
[INCLUDE_DIRS...] [DEPENDENCIES...])`, where each entry is `source;entry;stage;defines`. It compiles every permutation
to DXIL with `dxc` (`CONJURE_RHI_D3D12`) and to SPIR-V with glslang or `dxc -spirv` (`CONJURE_RHI_VULKAN`, chosen by
`CONJURE_SPIRV_COMPILER`), and `cmake/ConjureShaderIndex.cmake` writes `<OUTPUT_DIR>/index.json` at build time for
`rhi::shader_library`. `engine/shaders/CMakeLists.txt` declares the engine's own list as the target `conjure_shaders`
into `${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders` (`build/<preset>/bin/shaders`, next to the executables, where the
engine looks by default; `bin/<Config>/shaders` on a multi-configuration generator, each configuration with its own
flags); the list holds the RHI fullscreen-triangle pair and every renderer pass shader (the table in
`engine/src/renderer/assets/shader_asset.cpp` is the list the renderer loads: a new permutation goes into both, and
`test_shader_asset` fails when they disagree, see [Renderer module](../engine/renderer.md#1-shape-of-the-module)), and
`conjure_renderer` and the test executables that render (rhi, renderer, engine, editor, integration, benchmarks) depend
on it. Compiler lookup, depfiles and the index format are in [RHI module](../engine/rhi.md#5-shader-pipeline); the
user-facing side is C++ guide: [Shaders](../engine/rhi/guides/shaders.md).

<a id="5-warnings-as-errors"></a>

## Warnings as errors

`cmake/ConjureWarnings.cmake` defines `conjure::warnings`, applied privately to every Conjure target and
never to third-party code:

| Compiler | Flags |
|---|---|
| MSVC | `/W4 /permissive- /external:W0`, the opt-in `/w14xxx` set (`4242 4254 4263 4265 4287 4296 4311 4545 4546 4547 4549 4555 4619 4640 4826 4905 4906 4928`), `/we4289`, `/wd4201` (nameless struct/union used by the math types), `/wd4251 /wd4275` (dll-interface warnings for standard-library members of exported classes; `conjure_shared` and its consumers are built with one toolchain); `/WX` when `CONJURE_WARNINGS_AS_ERRORS` |
| GCC and Clang | `-Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor -Wold-style-cast -Wcast-align -Wunused -Woverloaded-virtual -Wconversion -Wsign-conversion -Wnull-dereference -Wdouble-promotion -Wformat=2 -Wimplicit-fallthrough`; GCC adds `-Wmisleading-indentation -Wduplicated-cond -Wduplicated-branches -Wlogical-op`; `-Werror` when `CONJURE_WARNINGS_AS_ERRORS` |

Third-party headers stay silent because every `FetchContent_Declare` carries `SYSTEM` (CMake marks their
include directories as system directories; on MSVC that is `/external:I`, silenced by `/external:W0`) and
the wrapper targets use `target_include_directories(... SYSTEM PUBLIC ...)`. Test programs alone receive
`-Wno-c2y-extensions` on Clang 21+ (`CONJURE_TEST_WARNING_OPTIONS` in `cmake/ConjureTesting.cmake`) because
doctest's `TEST_CASE` expands `__COUNTER__`; engine targets never see it.

> [!IMPORTANT]
> Do not disable a warning to make a build pass. Fix the code; if a third-party header
> is at fault, route it through a `SYSTEM` include as above. The three `/wd` entries above are intentional warning exceptions
> recorded with their reasons, not build fixes.

<a id="6-sanitizers"></a>

## Sanitizers

`cmake/ConjureSanitizers.cmake` defines `conjure::sanitizers`, linked privately by every Conjure target, which carries
AddressSanitizer and UndefinedBehaviorSanitizer. ThreadSanitizer is set for every target of the build instead:

| Option | MSVC | GCC / Clang | Preset |
|---|---|---|---|
| `CONJURE_ENABLE_ASAN` | `/fsanitize=address` | `-fsanitize=address -fno-omit-frame-pointer` (compile and link) | `windows-msvc-asan`, `linux-clang-sanitize` |
| `CONJURE_ENABLE_UBSAN` | ignored | `-fsanitize=undefined -fno-omit-frame-pointer` | `linux-clang-sanitize` |
| `CONJURE_ENABLE_TSAN` | fatal error | `-fsanitize=thread -fno-omit-frame-pointer` for every target, third-party ones included; Clang also gets `-fsanitize-ignorelist=cmake/tsan_ignorelist.txt`; exclusive with ASan | `linux-clang-tsan` (nightly) |

ThreadSanitizer decides which accesses are ordered from the synchronisation it watches, so it needs the whole program
built with it. A library built without it hides its atomics and semaphores while its `memcpy` and pthread calls are
still intercepted, and ThreadSanitizer then reports races that the library does order; it did so for Jolt's job system
and for libjxl. `CONJURE_ENABLE_TSAN` therefore sets its flags with `add_compile_options` and `add_link_options` for the
directory tree, not on `conjure::sanitizers`, and `include(ConjureSanitizers)` has to come before the first
`add_subdirectory()`. Included later, it stops the configure with a fatal error that names the directory added without
it.

Two files hold ThreadSanitizer's exceptions. `cmake/tsan_ignorelist.txt` names functions a Clang build leaves
uninstrumented; `ConjureSanitizers.cmake` passes it as `-fsanitize-ignorelist`, and Clang records it among every
object's dependencies, so a change to it rebuilds them all. GCC refuses the option, so a GCC ThreadSanitizer build has
no such list and reports what it covers. `tests/tsan_suppressions.txt` holds runtime suppressions; the
`linux-clang-tsan` test preset names it in `TSAN_OPTIONS`, in front of the caller's value. What each entry covers and
costs is in [Continuous Integration](continuous-integration.md#threadsanitizer-exceptions).

Runtime options for the CI sanitizer leg are in [Continuous Integration](continuous-integration.md#4-sanitizer-options).

<a id="7-testing-helpers"></a>

## Testing helpers

`cmake/ConjureTesting.cmake` provides `conjure_add_test_module()`, `conjure_add_test_executable()` and
`conjure_header_check()`, plus the option `CONJURE_TEST_GOLDEN_IMAGES` (OFF). The [Testing and Benchmarks](testing-and-benchmarks.md)
chapter documents them in full; the build-relevant facts are:

- A test module compiles its `SOURCES` together with `tests/support/src/test_main.cpp` and
  `tests/support/src/tracked_global_new.cpp` (the global `operator new`/`delete` replacement, test
  executables only, never engine code), links `conjure::<module>` when that target exists, and registers one
  CTest entry per `TEST_CASE` through doctest's `doctest_discover_tests()`.
- `conjure_header_check(<target>)` writes one `.cpp` per entry of `CONJURE_PUBLIC_HEADERS` containing just
  `#include "<path relative to engine/include>"`, compiles them as the object library `<target>_header_check`
  with the target's usage requirements and the project warning set, and hangs that off the aggregate target
  `conjure_header_check`, which is part of `ALL`. A header that does not compile alone therefore breaks the
  default build.
- `tests/CMakeLists.txt` registers `tools/check_style.py --tests-mirror-headers` plus its self-test as the
  CTest entries `style.check` and `style.check_tool` (labels `style` and `kit_conformance`: the checker holds the
  editor's sources to the widget kit's `kit-only` include rule), `tools/check_docs.py` plus its self-test
  as `docs.check` and `docs.check_tool` (label `docs`), and the self-tests of `tools/build.py`,
  `tools/prune_builds.py`, `tools/download_test_assets.py`, `tools/generate_native_api.py` and
  `tools/generate_agent_skills.py` as `build.driver_tool`, `build.prune_tool`, `test_assets.downloader_tool`,
  `native_api.generator_tool` and `agents.skills_tool` (label `tools`), each with a 120 s timeout, when a Python 3
  interpreter is found. The self-tests live in `tools/tests/` and never touch the network.
- Independently of Python, it registers `build.abi_identity_non_ascii_path` (label `build`, 60 s timeout):
  `cmake/ConjureSharedLibrary.cmake` in script mode over a header list that names a path with a non-ASCII
  directory, which fails if the list is read back truncated.
- Also independently of Python, it registers `build.managed_project_references` (label `build`, 60 s timeout):
  the `CHECK_CLEAN` script mode of `cmake/ConjureManaged.cmake` over a probe `App.csproj` whose `<ProjectReference>`
  names `..\Lib\Lib.csproj` with backslashes, next to a `Lib/` that holds an `obj/`; it passes only when the
  check reports `Lib/obj`, so it fails when the reference parser returns the path unresolved or resolves it
  against anything but the project's directory.
  `build.managed_transitive_project_references` starts at `Sdk/Bootstrap/Bootstrap.csproj`, which
  references `App.csproj`. It must still find `Lib/obj` two references away.
- Also independently of Python, nine configure probes (label `build`, 60 s timeout) configure afresh a throwaway
  `LANGUAGES NONE` project that includes one real list file with a probe directory as its source directory. The six
  `build.missing_*_configure` entries (engine module, core area, test module, core test area, benchmarks,
  integration) pass only on the `FATAL_ERROR` of section 1; `build.development_links_without_incremental` only when
  `conjure_derive_config_flags()` leaves `/INCREMENTAL:NO` in derived, cached and already right Development flags;
  `build.msvc_flag_rules` only when `conjure_msvc_flag_problems()` returns the expected problems for default,
  hand-set and poisoned MSVC flags and for the GNU front end, and `conjure_msvc_repair_command()` the expected
  preset, generator and options; `build.msvc_flags_without_environment_fail_configure` only on the refusal and its
  repair command.
- `tests/cmake/` registers `build.renderer_off_configure` (labels `build;slow`), which configures the repository
  itself four times with the renderer off and holds the renderer-off rule of section 3. Unlike the probes above it
  needs the compilers' environment at test time on a Ninja tree ([Testing and
  Benchmarks](testing-and-benchmarks.md#9-header-style-export-and-documentation-checks)).

<a id="8-third-party-dependencies"></a>

## Third-party dependencies

Every dependency is declared exactly once in `third_party/CMakeLists.txt` or a file it includes (`jxl.cmake`) with
`FetchContent`, pinned to an archive that its `URL_HASH SHA256` verifies, and exposed as a `conjure::thirdparty::<name>`
target. Code dependencies are also declared `SYSTEM` and (where upstream CMake is used) `EXCLUDE_FROM_ALL`. Most pins
name the archive of one commit (`https://github.com/<owner>/<repo>/archive/<commit>.tar.gz`), with the release tag,
where the commit has one, in a `# tag <name>` comment on the `FetchContent_Declare` line; `jxl.cmake`, FreeType and
the fonts name release archives. `conjure_check_third_party_pins()` (`cmake/ConjureNotices.cmake`) fails the configure,
before anything is downloaded, when a declaration names no URL with `URL_HASH SHA256=<64 hex digits>` or fetches from a
version control system. Engine code never names an upstream target, so a dependency can be swapped or vendored in one
place. `BUILD_SHARED_LIBS` is forced `OFF` for the duration and restored; `CMAKE_POLICY_VERSION_MINIMUM 3.5` keeps old
upstream `cmake_minimum_required` lines configurable under CMake 4; `FETCHCONTENT_UPDATES_DISCONNECTED ON` stops
re-fetching on every configure.

| Target | Upstream | Pin | Built when | Notes |
|---|---|---|---|---|
| `conjure::thirdparty::stb` | nothings/stb | commit `d14d46f6` | always | `src/stb_impl.c`; private to `core_system` and `renderer` (and linked by `conjure_core_system_tests` to decode fixtures) |
| `conjure::thirdparty::cgltf` | jkuhlmann/cgltf | `v1.14` | always | `src/cgltf_impl.c` |
| `conjure::thirdparty::miniaudio` | mackron/miniaudio | `0.11.26` | `CONJURE_WITH_AUDIO` | `src/miniaudio_impl.c`; links `dl pthread m` on Linux |
| `conjure::thirdparty::glm` | g-truc/glm | `1.0.1` | always | interface target with `GLM_FORCE_RADIANS`, `GLM_FORCE_DEPTH_ZERO_TO_ONE`, `GLM_ENABLE_EXPERIMENTAL`, `GLM_FORCE_SILENT_WARNINGS`, `GLM_FORCE_EXPLICIT_CTOR`; the only third-party header allowed in a public header, via `conjure/core/math/glm_types.h` |
| `conjure::thirdparty::yyjson` | ibireme/yyjson | `0.10.0` | always | private to `core_json` |
| `conjure::thirdparty::jxl` | libjxl/libjxl, with google/highway, google/brotli and google/skcms in its tree | `v0.13.0` tarball, commits `457c8917`, `db24a98a`, `96d9171c`, each by URL and SHA-256 | always (built when linked: `CONJURE_WITH_RENDERER`) | `third_party/jxl.cmake`: libjxl's static `jxl` (encoder, decoder, skcms colour management), checked at configure time; private to `renderer` (its JPEG XL codec); [JPEG XL](../project-reference/third-party-dependencies/jpeg-xl.md) |
| `conjure::thirdparty::doctest` | doctest/doctest | `v2.4.11` | `CONJURE_BUILD_TESTS OR CONJURE_BUILD_BENCHMARKS` | also includes `scripts/cmake/doctest.cmake` and caches `_DOCTEST_DISCOVER_TESTS_SCRIPT` for the `tests/` directories |
| `conjure::thirdparty::glfw` | glfw/glfw | `3.4` | `CONJURE_PLATFORM_GLFW` | static; Wayland and X11 both on Linux |
| `conjure::thirdparty::nvrhi` | NVIDIA-RTX/NVRHI | commit `bf0bbd9b` | `CONJURE_WITH_RENDERER` | D3D12 (`d3d12 dxgi dxguid`) and/or Vulkan per `CONJURE_RHI_*`; validation layer on |
| glslang (`CONJURE_GLSLANG_EXECUTABLE`) | KhronosGroup/glslang | `15.1.0` | `CONJURE_WITH_RENDERER AND CONJURE_RHI_VULKAN` | HLSL front-end for SPIR-V; the default `CONJURE_SPIRV_COMPILER` of `conjure_add_shaders()` (section 4.6, [RHI module](../engine/rhi.md#5-shader-pipeline)) |
| `conjure::thirdparty::jolt` | jrouwe/JoltPhysics | `v5.3.0` | `CONJURE_WITH_PHYSICS` | `SOURCE_SUBDIR Build`; object stream and debug renderer on, profiler off; linked by `physics` and by `conjure_physics_tests`, whose contact cases drive Jolt types directly |
| `conjure::thirdparty::imgui` | ocornut/imgui + CedricGuillemet/ImGuizmo | `v1.91.9b-docking`, commit `105e4fde` | `CONJURE_BUILD_EDITOR` | one static library from the listed `.cpp` files, GLFW backend; `PUBLIC` definitions `IMGUI_DEFINE_MATH_OPERATORS`, `IMGUI_DISABLE_OBSOLETE_FUNCTIONS`, `IMGUI_DISABLE_OBSOLETE_KEYIO` and `IMGUI_ENABLE_TEST_ENGINE` (below) |
| `conjure::thirdparty::editor_fonts` | rsms/inter, tonsky/FiraCode, JetBrains/JetBrainsMono | release archives `v4.1`, `6.2`, `v2.304`, each by URL and SHA-256 | `CONJURE_BUILD_EDITOR`; Inter's archive is fetched in every tree | data, no code: an `INTERFACE` target whose dependency `conjure_thirdparty_editor_font_files` copies the fonts and their licences into `bin/fonts` (below) |
| `conjure::thirdparty::engine_content` | rsms/inter and `engine/content/` | Inter's release archive `v4.1` | always | data, no code: an `INTERFACE` target whose dependency `conjure_thirdparty_engine_content_files` fills `bin/engine`, the folder behind `engine://`; `conjure_text` links it ([The engine content](#the-engine-content)) |
| `conjure::thirdparty::freetype` | FreeType (`download.savannah.gnu.org`) | `2.15.0` release archive, by URL and SHA-256 | always | static, from a fixed module list; FreeType's own CMake never runs; only the `conjure_freetype` component links it ([FreeType](#freetype)) |
| `conjure::thirdparty::nethost` | .NET SDK host pack | found, not fetched | `CONJURE_WITH_SCRIPTING` | `cmake/FindNetHost.cmake` picks the newest pack of the lowest eligible major (default minimum 10) and defines `NETHOST_USE_AS_STATIC` |

### ImGui and the widget kit's hooks

ImGui is compiled with `IMGUI_ENABLE_TEST_ENGINE`, which turns on ImGui's item hooks; the editor's widget kit reads
them to count the stock ImGui items a frame submits. The definition is `PUBLIC` because every user of ImGui's headers
must agree on it, and it obliges every link that holds ImGui's objects to define the four `ImGuiTestEngineHook_*`
functions. The engine and renderer tests link ImGui without the editor, so the kit cannot define them in its own
library.

`engine/src/editor/CMakeLists.txt` therefore builds the small static archive `conjure_editor_kit_hooks` (alias
`conjure::editor_kit_hooks`, from `kit/imgui_test_hooks.cpp`) and adds it to the ImGui target's interface:

```cmake
target_link_libraries(conjure_thirdparty_imgui INTERFACE conjure_editor_kit_hooks)
```

Every consumer of `conjure::thirdparty::imgui` then resolves the hooks, whether or not it links the editor. The hooks
forward to the probe a test installs and do nothing otherwise. The archive takes ImGui's include directories and
definitions, never its code, so it does not link ImGui back.

> [!WARNING]
> The `target_link_libraries` line above runs in `engine/src/editor/CMakeLists.txt`, after ImGui is declared and only
> when `conjure_thirdparty_imgui` exists. Moving it, or removing the editor directory from a tree that still builds
> ImGui, leaves the engine and renderer test executables with four unresolved `ImGuiTestEngineHook_*` symbols.

### The editor fonts

The editor bundles three font families, all under the SIL Open Font License 1.1: Inter for the interface, Fira Code
for numbers, logs, paths and code, and JetBrains Mono as a selectable code font. Each is its family's official release
archive, pinned by version and SHA-256. FetchContent refuses a download that does not match, so a new release changes
`URL` and `URL_HASH` together.

Nothing is compiled. `conjure_thirdparty_editor_font_files` copies the static Regular, Medium and SemiBold `.ttf` files
of each family, never the variable fonts or the `.ttc` collection, with `copy_if_different`. Each family's licence is
copied beside them as `LICENSE-<Family>.txt`:

| Family | Files in `bin/fonts` | Licence file |
|---|---|---|
| Inter | `Inter-Regular.ttf`, `Inter-Medium.ttf`, `Inter-SemiBold.ttf` | `LICENSE-Inter.txt`, the archive's `LICENSE.txt` |
| Fira Code | `FiraCode-Regular.ttf`, `FiraCode-Medium.ttf`, `FiraCode-SemiBold.ttf` | `LICENSE-FiraCode.txt`, the repository's `LICENSE` at tag `6.2` |
| JetBrains Mono | `JetBrainsMono-Regular.ttf`, `JetBrainsMono-Medium.ttf`, `JetBrainsMono-SemiBold.ttf` | `LICENSE-JetBrainsMono.txt`, the archive's `OFL.txt` |

The Fira Code release archive carries no licence file. Its licence is fetched as one more pinned download,
`font_fira_code_license` (`DOWNLOAD_NO_EXTRACT TRUE`, its own `URL_HASH`), and has a notice of its own. The files keep
their release names, which the editor's font loader matches by family.

The copies are declared outputs of a custom command, so a deleted `bin/fonts` is filled again on the next build. On a
multi-configuration generator they land in `bin/<Config>/fonts`, next to that configuration's executables. A file the
pinned archive does not hold stops the configure with a `FATAL_ERROR` naming it. `conjure_editor_ui` links
`conjure::thirdparty::editor_fonts` privately; the interface target's dependency orders the copy before the editor and
before every test or benchmark executable that links the editor's UI.

The editor fonts are editor-only, but Inter's release archive (33.7 MB) is fetched in every tree, because the engine
content takes the engine font from it (below). A Distribution tree has `CONJURE_BUILD_EDITOR` off, so it downloads
neither Fira Code nor JetBrains Mono and installs no `bin/fonts`, and an export copies named runtime files only, never
`fonts/` or `engine/`.

### The engine content

`bin/engine` (`bin/<Config>/engine` on a multi-configuration generator) holds the files behind the `engine://` mount:
the application opens it as a read-only file system and the asset database mounts it, so every project can name the
engine font, `engine://fonts/inter/inter.font.json`, with no import. `conjure_thirdparty_engine_content_files` fills
it from two sources:

| Source | Files in `bin/engine` |
|---|---|
| Inter's pinned archive (`font_inter`) | `fonts/inter/Inter-Regular.ttf`, `Inter-Bold.ttf`, `Inter-Italic.ttf`, `Inter-BoldItalic.ttf` and the archive's `LICENSE.txt` |
| `engine/content/` in the repository | every file except `README.md`: the font document `fonts/inter/inter.font.json` and the committed `.meta` of each installed file, since the asset database never writes a `.meta` into a read-only mount |

The copies are declared outputs of a custom command that empties `bin/engine` and copies every file again with
`copy_if_different`, so a removed folder is filled on the next build and a file dropped from the list does not stay
behind. A source that does not exist, because the pinned archive lacks it or was never downloaded, stops the configure
with a `FATAL_ERROR` naming it. `conjure_text` links `conjure::thirdparty::engine_content`, so every executable that
links the text module (the engine, the runtime, the editor and their tests) finds `engine/` beside it.

Inter's notice keeps the `EDITOR` scope. A game never ships `engine/`: the engine font reaches it only as content
cooked into its pack, which carries the licence in the game's content notices. The editor package installs `engine/`
beside the editor ([Packaging and Releases](packaging-and-releases.md#install-components)).

### FreeType

FreeType rasterises the glyphs of `DYNAMIC` text. Its only consumer is `conjure_freetype` (`engine/src/text/freetype/`),
a shared library with hidden visibility that the text module loads at run time and nothing links, so `conjure_shared`
and the engine libraries hold none of FreeType. `conjure_text` depends on it without linking it, so the component is
built wherever the text module is.

The pin is FreeType 2.15.0's release archive, `freetype-2.15.0.tar.xz` from `download.savannah.gnu.org`, by URL and
SHA-256 (2,716,928 bytes). When that server does not answer, the configure asks its official mirror,
`download-mirror.savannah.gnu.org`, for the same file. `SOURCE_SUBDIR cmake_not_used` names no folder, so FreeType's own
`CMakeLists.txt` never runs and nothing is looked for on the machine. After the fetch the configure reads `FREETYPE_MAJOR`, `FREETYPE_MINOR` and
`FREETYPE_PATCH` from `include/freetype/freetype.h` and stops with a `FATAL_ERROR` when they differ from the pin, and it
caches the version as `CONJURE_FREETYPE_VERSION` for the component's identity.

`conjure_thirdparty_freetype` (`conjure::thirdparty::freetype`) is a static library of a fixed module list: the base
files, `autofit`, `cff`, `psaux`, `pshinter`, `psnames`, `sdf`, `sfnt`, `smooth` and `truetype`. The options and the
module table come from `engine/src/text/freetype/config/` (`conjure_ftoption.h` and `conjure_ftmodule.inc`, named by
`FT_CONFIG_OPTIONS_H` and `FT_CONFIG_MODULES_H`), not from FreeType's defaults. Its C code is compiled with hidden
visibility, and on Linux the component links the archive with `--exclude-libs`, so the component exports its two entry
points and none of FreeType.

FreeType is used under the FreeType License (FTL). Its notice has the scope `RUNTIME COMPONENT freetype` and carries
`docs/FTL.TXT` with `third_party/licenses/freetype_fthash.txt` (MIT) and `freetype_harfbuzz.txt` (HarfBuzz's Old MIT),
the licences of two compiled files. A component's notices are never part of `THIRD_PARTY_NOTICES.txt`: they go into a
fragment of their own, `<build>/notices/THIRD_PARTY_NOTICES.freetype.txt`, which is copied beside the runtime notices
in `bin`, and an export appends it only for a game that ships the component
([Licence and third-party notices](../project-reference/third-party-dependencies/index.md#11-licence-and-third-party-notices)).

FreeType's sources unpack into `build/<preset>/_deps/freetype-src`, and the header check reads them there on every
configure. A tree configured offline, with `FETCHCONTENT_FULLY_DISCONNECTED` on, therefore needs that folder unpacked
already, or `FETCHCONTENT_SOURCE_DIR_FREETYPE` naming an unpacked copy of the same 2.15.0 archive, such as another
tree's `_deps/freetype-src`; the version check refuses any other release.

### Adding a dependency

Declare it here by the URL of its archive with `URL_HASH SHA256=<hash>` (the archive of the tag's commit, with
`# tag <name>` on the `FetchContent_Declare` line), `SYSTEM` and `EXCLUDE_FROM_ALL`. Turn off its tests, docs and
install, create the `conjure::thirdparty::<name>` alias and give it `FOLDER "ThirdParty"`. Add its
`conjure_third_party_notice()` beside the pin, with `VERSION` repeating the tag, or the commit where there is no tag
([Licence and third-party notices](../project-reference/third-party-dependencies/index.md#11-licence-and-third-party-notices)).
List it in `PRIVATE_DEPS` of the consuming module, and extend `THIRD_PARTY_INCLUDE_ROOTS` in `tools/check_style.py` so
the include-order rule requires angle brackets for the new headers (and `THIRD_PARTY_FLAT_HEADER_PREFIXES` for headers
included without a directory, so they are grouped as third-party rather than standard library). The public-header rule
needs no entry: it accepts only Conjure and C++ standard library headers and rejects every other include on its own.

To bump a pin, take the commit the new tag points to, put it in the URL, the tag in the comment and the notice's
`VERSION`, and record the archive's hash. The configure prints the actual hash when the recorded one no longer matches.

> [!NOTE]
> There is no `cmake/Dependencies.cmake` or `CompilerWarnings.cmake`: the declarations live in
> `third_party/CMakeLists.txt` and its included files, and the warnings in `cmake/ConjureWarnings.cmake`. CI keys its
> `_deps` cache on the hash of `third_party/CMakeLists.txt` and `third_party/*.cmake`.

<a id="9-generated-build-info"></a>

## Generated build info

`engine/src/core/CMakeLists.txt` runs `configure_file(... @ONLY)` on `engine/src/core/foundation/build_info.h.in`,
writing `${PROJECT_BINARY_DIR}/generated/include/conjure/core/build_info.h`. The directory is a public include directory
of every module and of the `conjure::core` umbrella, so the header is included as `conjure/core/build_info.h`. It
defines the macros `CONJURE_VERSION_MAJOR`, `CONJURE_VERSION_MINOR`, `CONJURE_VERSION_PATCH`, `CONJURE_VERSION_STRING`,
`CONJURE_VERSION_LABEL`, `CONJURE_RELEASE_VERSION_STRING` (both from the option `CONJURE_VERSION_LABEL`,
[Build options](#7-build-options)), `CONJURE_ENGINE_NAME` and the constants in `namespace conjure::core::build_info`:

```cpp
#include "conjure/core/build_info.h"

#include <format>
#include <string>

std::string engine_banner() {
    using namespace conjure::core;
    // VERSION_NUMBER orders versions: major * 1,000,000 + minor * 1,000 + patch.
    return std::format("{} {} ({})", build_info::ENGINE_NAME, build_info::VERSION_STRING, build_info::VERSION_NUMBER);
}
```

The version comes from `project(Conjure VERSION 0.1.0)` in the root `CMakeLists.txt`; change it there or in
the template, never in the generated file.

The second generated header is `conjure/modules/abi_identity.h`, written into the same
`generated/include` tree by the `conjure_abi_identity` target. Unlike `build_info.h` it is
produced at build time, not configure time, because its header hash must follow every public header edit.

<a id="10-planned-steps"></a>

<a id="10-additional-build-targets"></a>

## Additional build targets

| Target area | Build integration |
|---|---|
| Managed assemblies | `conjure_add_managed_project()` and `managed/CMakeLists.txt`. The root `CMakeLists.txt` includes `cmake/ConjureManaged.cmake`, so `managed/` and `samples/` can both call the function. A call from a directory that `include(ConjureManaged)` does not enclose, where `CONJURE_MANAGED_CMAKE_FILE`, `CONJURE_DOTNET_EXECUTABLE` or `CONJURE_DOTNET_COMMAND` reads empty, stops the configure with an error. The function's comment block lists its arguments; its `CLEAN_OUTPUT` option empties `OUTPUT` (`cmake -E rm -rf`) before every build of the project, for a folder the project alone writes, so a file an earlier build left there that the project no longer produces does not survive (MSBuild's own incremental clean removes only the files of the current build's artifacts path); the three test-script variants use it. The managed SDK (`conjure_managed_sdk`) lies beside the executables, in the `managed` folder where they look for it: `bin/managed` on a single-config generator, `bin/<Config>/managed` on a multi-config one such as Visual Studio's (the `windows-vs` preset). There its output folder holds `$<CONFIG>`, so the target properties that carry it (`CONJURE_MANAGED_OUTPUT_DIR`) are read only where generator expressions are evaluated, never with `if(EXISTS)` or `file()`; CTest `conjure_managed_layout.beside_executables` holds the layout. The SDK and the commands are in [The .NET SDK](#the-net-sdk). |
| Export | `engine::export_pipeline`, called by the editor's `--export` option and `project.export` command. |
| Benchmarks | `tests/benchmarks`, with one CTest entry per scenario under label `benchmark`. |
| Engine-level test fixtures | `conjure_add_test_module()` with `ENGINE`, or `ENGINE` plus `LINK_ENGINE_SHARED` for the shared-library variant. |

See [Testing and Benchmarks](testing-and-benchmarks.md) for fixture contracts, golden-image configuration, and supported test targets.

### The .NET SDK

`cmake/ConjureManaged.cmake` takes the `dotnet` program from `NetHost_DOTNET_EXECUTABLE` (`cmake/FindNetHost.cmake`)
or else from `PATH`, as `CONJURE_DOTNET_EXECUTABLE`; with `CONJURE_BUILD_MANAGED` on, a missing program stops the
configure. dotnet runs from the source root, so the repository's `global.json` chooses the SDK wherever the build tree
lies. The configure asks that SDK for its version, prints it, and fails, naming the cause, when no installed SDK is
one `global.json` accepts or the one it selects is older than `CONJURE_DOTNET_MIN_MAJOR`.

Every dotnet command the build runs starts with the prefix `CONJURE_DOTNET_COMMAND`, which the same file defines:

```cmake
set(CONJURE_DOTNET_COMMAND
    "${CMAKE_COMMAND}" -E env DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 "${CONJURE_DOTNET_EXECUTABLE}"
)
```

That covers the version check above, the `dotnet build` of every `conjure_add_managed_project()` target and the
`dotnet publish` of the managed SDK's export copy in `managed/CMakeLists.txt`. `DOTNET_CLI_TELEMETRY_OPTOUT=1` stops
the .NET CLI from sending usage data and `DOTNET_NOLOGO=1` suppresses its first-run banner, so building Conjure from
source sends nothing whatever the builder's own environment says. The editor and the exporter give the dotnet
commands they start the same two variables (`engine/src/engine/dotnet_sdk.cpp`, `export_commands.cpp` and
`engine/src/scripting/managed_build.cpp`).

For `samples/feature_test`, list each source under `assets/scripts/` explicitly in the sample's
`CMakeLists.txt`. Its root `Game.csproj` uses the template's `assets/**/*.cs` glob. The source check expands
only that wildcard with `assets/**/bin/**;assets/**/obj/**` excluded and compares it with the CMake list.
The CMake target builds `Game.dll` for staging with the sample. A window on the staged project compiles
its own assembly into `.conjure/scripts/bin/<configuration>/`. See
[Testing and Benchmarks](testing-and-benchmarks.md) for staging.

> [!IMPORTANT]
> A new dotnet command in a CMake file must start with `${CONJURE_DOTNET_COMMAND}` (or be a `cmake -E env` that sets
> `DOTNET_CLI_TELEMETRY_OPTOUT=1` itself). Both workflows set the two variables at workflow level for every step, and
> `tools/check_dotnet_telemetry.py` fails the `style-and-headers` job on a dotnet command in a CMake file or a workflow
> without the opt-out ([Repository checks](continuous-integration.md#repository-checks)).

## Related

- [Setup and First Run](../getting-started/setup-and-first-run.md), [Repository Tour](../getting-started/repository-tour.md), [Testing and Benchmarks](testing-and-benchmarks.md),
  [Modules module](../engine/modules.md) 7 (umbrella library, exports), [RHI module](../engine/rhi.md) 5 (shader pipeline),
  [Creating a module](../extensions/creating-a-module.md), [Packaging and Releases](packaging-and-releases.md)

<a id="3-presets"></a>

## Presets

Configure presets live in `CMakePresets.json`. Every single-config configure preset has a build preset of
the same name; test presets exist for every single-config preset except `macos-dist`. The multi-config
`windows-vs` preset builds through `windows-vs-debug` / `windows-vs-dev` and tests through `windows-vs-debug`
only. Binary directories are `build/<presetName>`. In-source builds are rejected by the root `CMakeLists.txt`.

| Preset | Platform | Compiler | Configuration | Extras |
|---|---|---|---|---|
| `windows-msvc-debug` | Windows | `cl` (Ninja) | Debug | default on Windows |
| `windows-msvc-dev` | Windows | `cl` | Development | |
| `windows-msvc-dist` | Windows | `cl` | Distribution | asserts and TRACE/DEBUG logging compiled out |
| `windows-msvc-asan` | Windows | `cl` | Debug | `CONJURE_ENABLE_ASAN=ON` |
| `windows-vs` | Windows | Visual Studio 18 2026 | multi-config | build presets `windows-vs-debug`, `windows-vs-dev`; test preset `windows-vs-debug` only; see [IDE notes](../getting-started/setup-and-first-run.md#8-ide-notes) |
| `linux-gcc-debug` / `-dev` / `-dist` | Linux | `gcc` / `g++` | Debug / Development / Distribution | default on Linux |
| `linux-clang-debug` | Linux | `clang` / `clang++` | Debug | |
| `linux-clang-sanitize` | Linux | `clang++` | Debug | `CONJURE_ENABLE_ASAN=ON`, `CONJURE_ENABLE_UBSAN=ON` |
| `linux-clang-tsan` | Linux | `clang++` | Debug | `CONJURE_ENABLE_TSAN=ON`, `CONJURE_WITH_SCRIPTING=OFF`; nightly |
| `macos-debug` / `-dev` / `-dist` | macOS | `clang++`, deployment target 14.0 | Debug / Development / Distribution | default on macOS; `macos-dist` has no test preset (build only) |

Test presets inherit `base-test`: output on failure, four parallel jobs, `noTestsAction: error`, and the label filter
`exclude benchmark|golden|kit_visual|ui_visual|downloaded|slow|process`. The hidden `nightly-test` preset excludes only
`benchmark|kit_visual|ui_visual` (used by `windows-msvc-debug-nightly`, `linux-gcc-debug-nightly` and
`linux-clang-tsan`, which restricts itself to the labels
`core|ecs|scene|engine|integration|audio|assets|renderer|physics|text|ui`, excludes `benchmark|build|ui_visual` and
names `tests/tsan_suppressions.txt` in `TSAN_OPTIONS`; a label filter is a regular expression, so `ui` also matches the
labels `build` and `ui_visual`, which the exclusion leaves out). `linux-clang-tsan-script-load` runs the cases of scripts
that load in the background, in the same tree with scripting turned on
([Continuous integration](continuous-integration.md)). `kit_visual` is the widget kit's goldens and
`ui_visual` the game UI's, which pull-request CI runs in a step of its own on its Windows legs
([Widget kit goldens](testing-and-benchmarks.md#widget-kit-goldens),
[The game UI goldens](testing-and-benchmarks.md#the-game-ui-goldens)). Two workflow presets, `windows-msvc-debug` and
`linux-gcc-debug`, chain configure, build and test for `cmake --workflow`.

<a id="4-configurations"></a>

## Choosing a Configuration

`cmake/ConjureConfigs.cmake` is included before `project()` so the custom configurations exist for every
target, including fetched third-party ones. Single-config generators default to `Development` when no
`CMAKE_BUILD_TYPE` is given; every preset sets one explicitly.

| Configuration | Optimisation | Asserts | `CONJURE_LOG_TRACE/DEBUG` | Editor | Macro | Flags derived from |
|---|---|---|---|---|---|---|
| `Debug` | none, full debug info | on | compiled in | yes | `CONJURE_DEBUG=1` | CMake's `Debug` |
| `Development` | optimised + debug info | on (`CONJURE_ASSERT` and `CONJURE_VERIFY`) | compiled in | yes | `CONJURE_DEVELOPMENT=1` | `RelWithDebInfo` |
| `Distribution` | full | `CONJURE_ASSERT` compiles out, `CONJURE_VERIFY` still evaluates its expression | compiled out | no | `CONJURE_DISTRIBUTION=1` | `Release` |

The macros come from `conjure::platform_defines` (`cmake/ConjureWarnings.cmake`); `conjure/core/platform_detect.h`
turns them into `CONJURE_ASSERTS_ENABLED` and `CONJURE_DEV_TOOLS_ENABLED`, and `conjure/core/assert.h` and
`conjure/core/log.h` read those. With a single-config generator a `Distribution` build sets
`CONJURE_BUILD_EDITOR` to `OFF`. The multi-config `windows-vs` preset offers `Debug` and `Development` only: the
editor is never part of a Distribution build and a multi-config tree builds every configuration from one set of
targets, so `cmake/ConjureConfigs.cmake` adds `Distribution` to such a tree only when it is configured with
`-DCONJURE_BUILD_EDITOR=OFF`. Build what ships with the single-config `*-dist` presets.

> [!IMPORTANT]
> Run the Distribution test preset before claiming a change is done when it touches assertions or
> logging: `CONJURE_CHECK_ASSERTS` compiles to a no-op there, and a test that relied on an assert or a
> TRACE message to fire will behave differently. `python tools/build.py --preset windows-msvc-dist --test`.

<a id="6-private-build-directories"></a>

## Private build directories

Builds in the same directory must not overlap. When another agent or a second shell may be building, pass
a private directory; the configure preset still supplies the generator and compiler:

```bash
python tools/build.py --build-dir build/core_math --target conjure_core_math_tests --test -R core_math
python tools/build.py --build-dir build/core_math --no-configure --target conjure_core_math_tests --test -R core_math
```

With `--build-dir`, `tools/build.py` runs `cmake --preset <preset> -B <dir>`, `cmake --build <dir>` and
`ctest --test-dir <dir> --output-on-failure` instead of the preset forms. Everything under `build/` is
ignored by git. `--clean` removes the directory first, clearing the read-only bit git leaves on fetched
pack files on Windows.

On Windows each step runs in a console of its own, without a window, and writes to the script's output. A
program started on a console that has gone away fails to start (0xc0000142, "The application was unable to start
correctly", one error dialog each), so a test run left on the console of a shell whose console host died would
show a dialog for every remaining test; on its own console it runs on to its end instead. Ctrl+C, Ctrl+Break and
closing the terminal still stop the step: the script sends Ctrl+Break to the step's console, which stops
everything running there (servers the compilers share between builds, such as `mspdbsrv.exe`, have no console
and are not reached), and says so if the step is still running 30 seconds later.

A private directory is temporary. A full Debug tree is 11 to 13 GB, so reuse its name across rounds of work
and remove it once no further round will use it; `tools/prune_builds.py` lists and removes build trees:

```bash
python tools/prune_builds.py                          # every build tree: size, last change, action
python tools/prune_builds.py core_math --delete       # remove named trees (core_math or build/core_math)
python tools/prune_builds.py --older-than 3 --delete  # remove trees unchanged for three days
python tools/prune_builds.py --all --keep core_math --delete
```

It only touches directories directly under `build/` that hold a `CMakeCache.txt` and no `CMakeLists.txt`, and
whose recorded source directory exists on this host outside the tree. The comparison is by file identity, so an
in-source scratch project stays safe however its path is spelled (a junction, a symbolic link, a `subst`
drive), and a tree configured from WSL is listed only in WSL, a tree configured on Windows only on Windows. It
never follows a link or junction, and it keeps the presets' binary directories (`build/<preset>`, including
those of `CMakeUserPresets.json` and of included preset files, with inheritance and the macros resolved as CMake
does; a macro it cannot know, such as `$vendor{}`, stands for any text in its place, so `$vendor{x}-dev`
protects every name ending in `-dev`) unless `--include-presets` is given. Without `--delete` it only reports.
A tree's last change is the newest modification of any file or directory in it, whatever the generator.

To remove a tree it first renames it to a private name next to it (`NAME.prune-<process id>`) and checks that
what it renamed is still the directory it listed, so another agent that recreates or relinks `build/NAME`
meanwhile cannot redirect the removal; whenever the removal stops, the tree is renamed back. On Windows removal
works through extended-length paths, so files past 260 characters go too, and deletes read-only files (git
leaves fetched pack files read-only) without clearing the read-only bit their other hard links share. It leaves
a tree untouched while a file in it is held open, a process works in it, or a program or library runs from it.
On Linux and macOS it makes read-only, unreadable and unsearchable directories inside the tree accessible,
refuses to start on a tree when `build/` itself is not writable, and keeps a tree that is or holds a mount
point; it cannot tell that a tree is in use there, so run `--older-than` or `--all` only when no one else is
building. `CMakeCache.txt` goes last: a tree that could not be removed completely stays listed, and running the
command again retries it.

<a id="7-build-options"></a>

## Build options

Options are declared in the root `CMakeLists.txt` (`CONJURE_ENABLE_TSAN` in `cmake/ConjureSanitizers.cmake`,
`CONJURE_TEST_GOLDEN_IMAGES` in `cmake/ConjureTesting.cmake`) and passed through `tools/build.py` after `--`:

| Option | Default | Effect |
|---|---|---|
| `CONJURE_WITH_RENDERER` / `_PHYSICS` / `_AUDIO` / `_SCRIPTING` | ON | build the subsystem and fetch NVRHI, Jolt or miniaudio as needed. Scripting uses the installed .NET host pack. Disabling a subsystem disables its tests. |
| `CONJURE_BUILD_EDITOR` / `_RUNTIME` / `_TESTS` / `_BENCHMARKS` / `_SAMPLES` / `_MANAGED` | ON | build the executables, tests, benchmarks, samples and C# assemblies (each listed sample needs its own `CMakeLists.txt`) |
| `CONJURE_RHI_D3D12` | ON on Windows, forced OFF elsewhere | D3D12 backend; the renderer needs at least one of D3D12 / Vulkan |
| `CONJURE_RHI_VULKAN` | OFF on Windows, ON elsewhere | Vulkan backend, fetches glslang |
| `CONJURE_PLATFORM_GLFW` | ON | GLFW window backend; required by `CONJURE_BUILD_EDITOR` |
| `CONJURE_WARNINGS_AS_ERRORS` | ON | `/WX` or `-Werror` on every Conjure target |
| `CONJURE_ENABLE_ASAN` / `_UBSAN` / `_TSAN` | OFF | sanitizers; TSan is exclusive with ASan and needs GCC or Clang |
| `CONJURE_PHYSICS_CROSS_PLATFORM_DETERMINISTIC` | OFF | build Jolt with `CROSS_PLATFORM_DETERMINISTIC` (bit-identical physics across platforms; slower) |
| `CONJURE_TEST_GOLDEN_IMAGES` | OFF | enables the golden-image test configuration |
| `CONJURE_PRECOMPILED_HEADERS` | OFF | precompiles, privately, the standard headers of `CONJURE_PRECOMPILED_HEADER_LIST` (in `cmake/ConjureModule.cmake`) for each engine library, and those plus `conjure/testing/doctest.h` for each test program; the header self-check never uses one ([Faster local builds](#faster-local-builds)) |
| `CONJURE_UNITY_BUILD` | OFF | compiles each engine library as batched unity translation units; the nightly `unity-build-windows` job keeps the Windows batches clean, and on Linux and macOS the configure warns while it is ON ([Faster local builds](#faster-local-builds)) |
| `CONJURE_TRIM_BUILD_PATHS` | OFF | for a tree whose binaries ship, which `tools/package_editor.py` configures ([Packaging builds](#packaging-builds)): removes the source and build directories from what the binaries and shaders of every configuration embed, as Distribution always does. `__FILE__` and `std::source_location` lose those roots (`/d1trimfile` on MSVC, `-fmacro-prefix-map` on GCC and Clang, which map macros only, so debug information keeps its absolute paths); each MSVC binary names its `.pdb` by file name alone (`/PDBALTPATH:%_PDB%`); shaders compile as in Distribution, without debug information; and the editor is not told where the engine source's `Conjure.Bootstrap` project lies. The roots are the top-level and Conjure's own source and build directories, and the dependency sources outside them: a `FETCHCONTENT_BASE_DIR` moved out of the build tree and every absolute `FETCHCONTENT_SOURCE_DIR_<NAME>`, on a Windows host one given with backslashes too. Log records, assert messages and test failures then name relative paths and stop being clickable in an IDE, and the editor tests that publish managed code from the engine source are not compiled |
| `CONJURE_VERSION_LABEL` | empty | the pre-release label of a released build: letters, digits and dots only (`preview.1`, `rc.2`); anything else stops the configure. `build_info.h` defines it as `CONJURE_VERSION_LABEL`, and `CONJURE_RELEASE_VERSION_STRING` as the version with it (`0.1.0-preview.1`, or the bare version while the label is empty). `engine_release_version_string()` (`conjure/engine/engine_version.h`) returns that string, which the editor's About box and start screen and the protocol's `engineVersion` show, and the packages are named after it (`Conjure-0.1.0-preview.1-windows-x64.zip`, [Packaging and Releases](packaging-and-releases.md#packages)). `CONJURE_VERSION_STRING`, `engine_version_string()`, the project file and the module manifests keep the bare version, by which versions are compared |

### Faster local builds

`CONJURE_UNITY_BUILD` and `CONJURE_PRECOMPILED_HEADERS` speed up a build of your own. Both are OFF by default and in
every preset, and every pull-request job builds without them, so the ordinary build still proves that each source
includes what it uses. Turn them on in a tree of your own, and build once without them before you commit:

```bash
python tools/build.py --configure-only -- -DCONJURE_UNITY_BUILD=ON -DCONJURE_PRECOMPILED_HEADERS=ON
```

A unity batch compiles several sources of one library as one translation unit, so two file-local names (an anonymous
namespace or a file-scope `constexpr`) with the same spelling collide. Rename the one with fewer uses, prefixed with
its file's name (`STRIP_KEY` in `console_panel.cpp` becomes `CONSOLE_PANEL_STRIP_KEY`). Where a rename is
impractical, set `SKIP_UNITY_BUILD_INCLUSION` on the source beside its `conjure_add_*` call, with a comment saying
why; the source then compiles alone. Every source that includes `<windows.h>` is compiled alone that way: the header
declares `::byte`, which the `using namespace conjure;` of an earlier source in the batch makes ambiguous with
`conjure::byte`, and its macros would reach every source after it. With GCC, so is every source that gives a class a
member whose type lives in its anonymous namespace, which GCC reports (`-Wsubobject-linkage`) once the source joins a
batch. The nightly `unity-build-windows` job builds the Windows batches; the Linux GCC batches built clean when the
option was finished but no job checks them, so the configure warns on Linux and macOS, and Clang and macOS unity
builds are unverified.

The precompiled headers hold standard headers only: a Conjure header would rebuild every object of the library each
time it changed, and a third-party one would reach modules that do not link it. Each engine library and each test
program builds its own, because their definitions and include directories differ.

Measured once each, as clean builds and as the rebuild after touching a widely included header
(`conjure/core/assert.h`):

| Build | Clean build | Header rebuild |
|---|---|---|
| Linux, GCC Debug, 12 jobs, both options OFF | 324 s | 285 s |
| the same with `CONJURE_UNITY_BUILD` | 264 s (-18.5%) | 228 s (-20%) |
| the same with `CONJURE_PRECOMPILED_HEADERS` | 307 s (-5%) | 261 s (-8%) |
| Windows, MSVC Development, with `CONJURE_UNITY_BUILD` | -18.7% | -14% |
| Windows, MSVC Development, with `CONJURE_PRECOMPILED_HEADERS` | +0.6% | -15.5% |

Unity builds are the large saving; precompiled headers pay off only when a header changes. A change to one `.cpp`
is bound by linking and test discovery (about 20 s) either way.

**Module scanning is off.** Conjure declares no C++20 modules, so the root `CMakeLists.txt` sets
`CMAKE_CXX_SCAN_FOR_MODULES` OFF before any target. With C++20 and Ninja, CMake would otherwise add a scan step to
every C++ source (with the scan, the Linux clean build above took 372 s instead of 324 s) and leave every scanned
source out of a unity batch. A future module target turns the scan back on for itself:
`set_target_properties(<target> PROPERTIES CXX_SCAN_FOR_MODULES ON)`.

**The LLVM linker is an opt-in.** `-DCMAKE_LINKER_TYPE=LLD` (CMake 3.29 or newer, with `lld-link` on the path) links
with `lld-link`; no preset sets it. It relinked everything 22% to 25% faster; the effect on a one-`.cpp` change was
inconclusive, and Debug and Distribution builds are not measured yet. Set `CMAKE_LINKER_TYPE`, not `CMAKE_LINKER`: a
`-DCMAKE_LINKER=` on an already configured tree is ignored.

## Packaging builds

`tools/package_editor.py` builds the downloadable editor in trees of its own, `build/package-<preset>`:
`build/package-windows-msvc-dist` and `build/package-windows-msvc-dev` on Windows, `build/package-linux-gcc-dist`
and `build/package-linux-gcc-dev` on Linux. Their first run fetches every pinned dependency, and later runs reuse
them. [Packaging and Releases](packaging-and-releases.md) documents the script, the packages and their checks.

A packaging run leaves `CONJURE_TRIM_BUILD_PATHS=ON`, the version label and `CONJURE_PACKAGE_PLAYER_BUILD_DIR` in its
Development tree's cache, and with them an editor that does not know the engine source's `Conjure.Bootstrap` project.
The script therefore refuses a `--dev-build-dir` that is the everyday `build/<dev preset>` tree. `--use-everyday-tree`
lets it through, and the script then prints the command that turns the tree back, at the end of the run and also
when a step failed. For the everyday Windows tree it is the following, printed on one line with the tree's full path:

```bash
python tools/build.py --preset windows-msvc-dev --build-dir "build/windows-msvc-dev" --configure-only -- \
    -DCONJURE_TRIM_BUILD_PATHS=OFF -DCONJURE_VERSION_LABEL= -DCONJURE_PACKAGE_PLAYER_BUILD_DIR=
```

`--skip-build` changes no cache, so the script neither refuses the everyday tree with it nor prints the command.

> [!IMPORTANT]
> A tree configured with `CONJURE_TRIM_BUILD_PATHS` is one whose editor ships, so with `CONJURE_WITH_SCRIPTING` on it
> needs the managed SDK, or its configure stops with a `FATAL_ERROR`: the installed editor could neither run nor
> export scripts without it. The configure stops when the target `conjure_managed_sdk_export` does not exist (as with
> `CONJURE_BUILD_MANAGED` off) or names no `CONJURE_MANAGED_OUTPUT_DIR`. Any other single-config tree only says so in a
> `STATUS` line, so a contributor without a .NET SDK still configures. The CTest entry `build.package_managed_rule`
> holds the rule.

<a id="contents"></a>
<!-- doc-content:body:end -->
