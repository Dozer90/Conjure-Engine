---
name: build-and-test
description: Configure, build and run the Conjure engine tests on any platform. Use before reporting any change as done, when a build fails, or when asked how to build.
---

# Build and test Conjure

## One command

```bash
python tools/build.py --test
```

Configures the default preset for the host (`windows-msvc-debug`, `linux-gcc-debug`,
`macos-debug`), builds everything and runs `ctest`. On Windows the script imports the MSVC
environment itself, so it works from PowerShell, cmd or Git Bash. Configure Windows trees only through
`tools/build.py`: a tree configured from a shell without the MSVC environment (a bare `cmake --preset`) caches
empty compiler flags and is refused at configure time; repair it with
`python tools/build.py --preset <preset> --build-dir <tree> --configure-only -- --fresh <its -D options again>`.

Useful variants:

```bash
python tools/build.py --preset windows-msvc-dev --test          # Development configuration
python tools/build.py --target conjure_core_math_tests --test -R core_math   # one test module
python tools/build.py --no-configure                             # skip the configure step
python tools/build.py --clean                                    # wipe build/<preset> first
python tools/build.py --configure-only -- -DCONJURE_WITH_PHYSICS=OFF
python tools/build.py --test -L style                            # only the style check
python tools/build.py --configure-only -- -DCONJURE_UNITY_BUILD=ON -DCONJURE_PRECOMPILED_HEADERS=ON  # faster local builds
python tools/build.py --configure-only -- -DCMAKE_LINKER_TYPE=LLD  # opt-in lld-link (CMake 3.29+)
```

The unity and precompiled-header options are OFF in every preset and pull-request job, because they hide a
missing include: build once without them before you commit. In a unity build, two file-local names with the
same spelling in one library collide; prefix the one with fewer uses with its file's name, or set
`SKIP_UNITY_BUILD_INCLUSION` on the source with a comment (every source that includes `<windows.h>` already
has it). The handbook's Building and Configuration chapter, "Faster local builds", has the rules and the
measured savings.

Every doctest `TEST_CASE` is one CTest entry named `<module>.<case>` (for example
`core_math.transform - to_matrix equals translate * rotate * scale`), so `ctest -R` filters by
module or by case name and `ctest -L <module>` by label. The default test presets (`base-test` in
`CMakePresets.json`) exclude the labels `benchmark|golden|kit_visual|ui_visual|downloaded|slow|process`; the
`*-nightly` test presets exclude only `benchmark|kit_visual|ui_visual`. Run an excluded label by name, as CI does after
the preset:
`ctest --test-dir build/<preset> -L "downloaded|process"`. An unmet precondition exits 77 and CTest reports the
entry as *Not Run*.

A test executable is registered with `conjure_add_test_module(<module> SOURCES ...)` (`cmake/ConjureTesting.cmake`),
which also takes `DEPS` (more targets to link, for test groups without a library of their own), `LABELS` (added to
`unit;<module>`), `TIMEOUT` (seconds per case, default 120), `ENGINE` (links the engine test support library) and
`LINK_ENGINE_SHARED` (links `conjure::shared` instead of the static `conjure::<module>`, so `memory_guard` and
`allocation_scope` count nothing in that executable).

Build output lands in `build/<preset>/bin` (executables, shaders, managed assemblies) and
`build/<preset>/lib`.

## Running a single test executable

```bash
build/windows-msvc-debug/bin/conjure_core_foundation_tests.exe -ts="core/result"   # one suite
build/windows-msvc-debug/bin/conjure_core_foundation_tests.exe -tc="uuid - *"      # cases by pattern
build/windows-msvc-debug/bin/conjure_core_foundation_tests.exe -s                  # show successful asserts
build/windows-msvc-debug/bin/conjure_core_jobs_tests.exe --conjure-threads=0 --conjure-seed=0x1234
```

doctest flags: `-ts` suite filter, `-tc` test case filter, `-s` success output, `-d` durations.
Conjure flags (stripped before doctest sees them; `tests/support/src/test_main.cpp`):

- `--conjure-seed=N` and `--conjure-threads=N` (0 to 1024 job workers);
- `--conjure-isolated`, what CTest passes: an unmet precondition exits 77 instead of returning;
- `--conjure-update-golden`: golden comparisons write the reference instead of failing on it;
- `--conjure-continue-on-assert`: an unexpected `CONJURE_ASSERT` on the test thread fails the case and the run goes
  on, so a direct run shows every failure; off the test thread the process still aborts.

An unknown or malformed `--conjure-` option ends the run with exit code 3. The variables `CONJURE_TEST_SEED`,
`CONJURE_TEST_THREADS`, `CONJURE_TEST_ISOLATED`, `CONJURE_TEST_UPDATE_GOLDEN` and `CONJURE_TEST_CONTINUE_ON_ASSERT`
are the fallback (a seed or thread count on the command line overrides its variable; either source turns a flag
on), and `CONJURE_TEST_WINDOW=1` allows the real-window cases; a flag variable counts as off when it is unset, `0`,
`false` or `FALSE`. Every run except a listing (`-ltc` and the other doctest queries) prints `seed=<n> threads=<n>`
to stderr first. Passing tests print nothing else: the console log sink is replaced by a ring buffer that is dumped
only when a case fails.

## Parallel agents

Builds in the same directory must not overlap. If another agent may be building, use a private
build directory:

```bash
python tools/build.py --build-dir build/<my-name> --target conjure_<module>_tests --test -R <module>
```

Subsequent runs add `--no-configure` to skip the (slow) configure step. Once the tree is configured, the
equivalent raw commands are `cmake --build build/<my-name> --target <target>` and
`ctest --test-dir build/<my-name> -R <module>` (on Windows in a shell where `vcvars64.bat` is imported); configure
the tree through `tools/build.py`, never with a bare `cmake --preset` from a shell without that environment.

A private tree is temporary (a full Debug tree is 11 to 13 GB): reuse its name across rounds and remove it
once no further round will use it.

```bash
python tools/prune_builds.py                          # list build trees: size, last change, action
python tools/prune_builds.py <my-name> --delete       # remove yours
python tools/prune_builds.py --older-than 3 --delete  # remove trees unchanged for three days
```

The tool removes only directories directly under `build/` that hold the `CMakeCache.txt` of an out-of-source
build configured on this host, never follows a link, and keeps the presets' binary directories (`build/<preset>`)
unless `--include-presets` is given; without `--delete` it changes nothing. On Windows it leaves a tree untouched
while a file in it is open or a program runs from it; elsewhere it cannot tell, so run `--older-than` or `--all`
only when no one else is building.

## Reading failures

- `error C2xxx` / `error:` lines are compiler errors. Fix the code; never weaken warnings.
- `ninja: build stopped` after errors is normal. Scroll up for the first error.
- `CONJURE_WITH_SCRIPTING is ON but no .NET 10+ host pack was found` is a configure warning, not an error: the tree
  configures with scripting and the managed build off (`CMakeLists.txt`, `cmake/FindNetHost.cmake`), so no
  `[dotnet]` case is registered and the summary line reads `Scripting ... OFF`. Install the .NET 10 SDK (or set
  `DOTNET_ROOT`) and configure again, or pass `-DCONJURE_WITH_SCRIPTING=OFF` to make the choice explicit and silent.
- ctest output `***Failed` names the exact case. Run the executable directly with
  `-tc="<case name>"` for doctest's detailed report (and the captured log of the failing case).
- Unexpected `CONJURE_ASSERT` failures inside tests are reported as doctest failures with the
  source location of the assert, and then the process aborts, unless the run passed
  `--conjure-continue-on-assert` (or set `CONJURE_TEST_CONTINUE_ON_ASSERT`) and the assert fired on the test
  thread. Use `conjure::testing::expect_assert` or `CONJURE_CHECK_ASSERTS(statement)` when a test expects one.
- `log_capture: unexpected ERROR logged` means the case logged an ERROR without calling
  `allow_errors()` on its `log_capture`; `memory_guard: N allocation(s) still live` is a leak.
- `style.check` failures list `path:line: rule: message`; run `python tools/check_style.py
  --tests-mirror-headers` locally. A new public header needs `tests/<module>/test_<name>.cpp`.
- `<target>_header_check` compile errors mean a public header does not compile on its own: add the
  include it is missing.
- `error WHITESPACE: Fix whitespace formatting` in the CI step `dotnet format` is a C# layout
  difference under `managed/`. Run `dotnet format managed/<project>/<project>.csproj` (without
  `--verify-no-changes`) for the project it names, review the diff and commit it; the rules are the
  `[*.cs]` section of `.editorconfig`.

## CI

`.github/workflows/ci.yml` runs on every push to `main` and every pull request. A push, a pull request from a branch
of this repository and a manual run use the self-hosted runners below; a pull request from a fork, and a manual run
asking for GitHub-hosted runners, run the same jobs on GitHub-hosted Windows Server 2025 and Ubuntu 26.04 runners
(each job's runs-on holds that rule). A push to `main` that changes only documentation, compared with the last green
full round, runs `changes` and `style-and-headers` alone: `tools/ci_changes.py` holds the list of paths. A new check
that reads documentation goes into `style-and-headers` as well as CTest, or such a push skips it. The jobs:

- the Windows runner (`self-hosted, Windows, X64`): the legs `windows-msvc-debug` and `windows-msvc-dev` (the
  Development leg also runs the export smoke: a copy of `samples/feature_test` with the downloaded assets its
  `samples/feature_test/downloaded_assets.json` lists staged into it, exported by `conjure_editor_cli --headless
  --trust-project --export` and booted by `conjure_runtime --headless --scripting --frames 120`, so the exported
  `Game.dll` runs on the CLR; the step fails on either exit code) and the `style-and-headers` job;
- the Linux runner (`self-hosted, Linux, X64`, Ubuntu 26.04): the legs `linux-gcc-debug` and `linux-clang-sanitize`
  (Clang Debug with ASan + UBSan, sanitizer failures fatal; scripting is off through the leg's
  `-DCONJURE_WITH_SCRIPTING=OFF` configure argument, not through the preset);
- no macOS leg until a macOS runner exists.

Every build leg configures (a leg that requires scripting fails when the configure turned it off), builds, runs its
test preset, then `ctest -L "downloaded|process" --no-tests=error`, then on Windows the widget kit and game UI
goldens (`-L "kit_visual|ui_visual"`), and last `tools/ctest_check_skips.py` over every report of the leg: a skip fails
the leg unless a label or name tag allowed there stands for the precondition the case printed. `style-and-headers` runs
`check_style.py --tests-mirror-headers`, the Distribution path check tests, `check_exports.py`, the tool self-tests, the
documentation checks (`check_docs.py`, the docs tools' tests, `regenerate_docs.py --check`, `mkdocs build --strict`),
the header check (`conjure_header_check`) and `dotnet format --verify-no-changes` on `Conjure.Managed`,
`Conjure.Bootstrap`, `Conjure.TestScripts` and `Conjure.Ui`.

`.github/workflows/nightly.yml` runs daily and gates no pull request: `full-matrix-nightly` and
`full-matrix-nightly-linux` (the four build legs with the `*-nightly` test presets, or
`-LE "benchmark|kit_visual|ui_visual"` for a leg without one, so the `slow`, `process` and `downloaded` cases run),
`linux-clang-tsan`, `distribution-export` and `distribution-export-linux` (the Distribution build with its unit
suite, the symbol and path checks and the export round trip), `golden-d3d12-warp` and `golden-vulkan-lavapipe`
(only the lavapipe job is `continue-on-error`, until its references are stable, 08_testing D11; each fails on a
skipped case, `tools/ctest_check_skips.py` allowing no tag there), and `benchmarks-ci-class` and `benchmarks-linux`. See
`docs/handbook/development/continuous-integration.md`. Keep every leg green.

## Design references

- `docs/ARCHITECTURE.md` section 10 (where to find what) and section 9 (build and configuration matrix)
- `docs/design/08_testing.md` 2-4 (test support library, start-up, preconditions and skips, CMake integration,
  public API), 5.2 (required coverage per module), 7 (benchmarks, `feature_test`, CI) and 7.4 (definition of done)
- `docs/design/06_engine_loop.md` 2.11 (command line) and 2.12 (errors and exit codes)
