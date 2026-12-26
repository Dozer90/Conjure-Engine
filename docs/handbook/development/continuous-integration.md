[Learn the Source](../index.md) → [Development](index.md)

# Continuous Integration
<!-- doc-template:chapter -->

<!-- doc-content:purpose:start -->
`.github/workflows/ci.yml` builds and tests pushes to `main` and every pull request on Windows and Linux
with the same presets developers use locally, plus one `style-and-headers` job;
`.github/workflows/nightly.yml` runs the expensive and noisy checks once a night; and
`.github/workflows/release.yml` builds the downloadable editor into a draft release. This chapter lists the runners,
both matrices, what each job proves, the sanitizer settings, how to reproduce a red leg on your machine, and how the
release workflow drafts a release.
<!-- doc-content:purpose:end -->

<!-- doc-content:body:start -->
<a id="1-workflow"></a>

## Workflow

- Triggers: `push` to `main`, `pull_request`, and `workflow_dispatch` (a manual run) with one input, `runners`:
  `self-hosted` (the default) or `github-hosted`, which runs the jobs on the runners of a pull request from a fork
  ([Runners](#runners)).
- `permissions: contents: read` at workflow level (nightly too), so the `GITHUB_TOKEN` never carries write access
  whatever the repository default is. One job has more: `changes` also has `actions: read`, to look up earlier rounds.
- `concurrency`: the group `ci-<ref>` (`github.ref`) for pushes and pull requests, and a group of its own for each
  manual run (`ci-dispatch-<run id>`), so a manual run neither waits behind the runs of pushes nor cancels one;
  `cancel-in-progress` for pull requests only (`github.event_name == 'pull_request'`). A newer push to a pull request
  cancels the running check. A push to `main` never cancels a running check, but a group holds one pending run, so a
  newer push to `main` replaces a pending one.
- A `changes` job, for pushes only: a push to `main` that changes only documentation leaves both build-and-test jobs
  out ([Documentation pushes](#documentation-pushes)).
- Two build-and-test jobs with a matrix and `fail-fast: false`, so every leg reports even when one fails:
  `build-test` runs the Windows legs and `build-test-linux` the Linux legs. One job `style-and-headers` runs on
  Windows.
- `CONJURE_TEST_ALLOWED_SKIPS: golden` at workflow level: the only label a pull request may skip wholesale; the
  case-name tags a leg may skip (`skip-tags` in the matrix) are `window`, `downloaded` and `audio_device` on
  every leg plus `gpu` on the Linux legs (section 3, "Check skips").
- `DOTNET_CLI_TELEMETRY_OPTOUT: "1"` and `DOTNET_NOLOGO: "1"` at workflow level (nightly and release too): every
  dotnet command of every step (`dotnet format`, the `actions/setup-dotnet` step, the dotnet commands the tests start)
  sends no .NET CLI usage data and prints no first-run banner. The build sets the same two variables on its own dotnet
  commands ([The .NET SDK](building-and-configuration.md#the-net-sdk)), and
  [`check_dotnet_telemetry.py`](#repository-checks) fails `style-and-headers` when a workflow that runs dotnet
  lacks them.
- No secrets or deployments; JUnit reports and `test_output` are uploaded as artefacts when a leg fails.

### Runners

The `runs-on` of every job in `ci.yml` holds the same rule, which picks a self-hosted runner or a GitHub-hosted one:

- a push to `main`, a pull request from a branch of this repository, and a manual run with `runners: self-hosted`
  run on the self-hosted runners;
- every other event, a pull request from a fork included, and a manual run with `runners: github-hosted` run on
  GitHub-hosted runners, `windows-2025` and `ubuntu-26.04`, images named by version so that no image migration
  moves them.

The rule is an allowlist: an event it does not name runs on a GitHub-hosted runner. A change to the rule is made in
every job. `nightly.yml` and `release.yml` run on the self-hosted runners only; neither runs for a pull request.

| Runner | Self-hosted labels | GitHub-hosted image | Runs | Notes |
|---|---|---|---|---|
| Windows | `self-hosted`, `Windows`, `X64` | `windows-2025` | `build-test`, `style-and-headers`, the Windows nightly jobs, and `preflight`, `package-windows` and `draft-release` of the release workflow | Steps use PowerShell or `cmd`, never `bash`. |
| Linux | `self-hosted`, `Linux`, `X64` | `ubuntu-26.04` | `changes`, `build-test-linux`, the Linux nightly jobs, and `package-linux` of the release workflow | Ubuntu 26.04; every step uses `bash`. The self-hosted runner's user has no `sudo`, so no step installs a package there: the compilers, CMake, Ninja, git-lfs and the libraries are installed on the machine. On `ubuntu-26.04` one step, Install packages, installs the libraries with `apt-get`. Builds and tests run 12 jobs wide on the self-hosted runner and 4 on GitHub's, which has 4 cores: the Job count step sets `CMAKE_BUILD_PARALLEL_LEVEL`, which the Build step reads and the test steps pass to `ctest -j`. |

The self-hosted runners run only the maintainer's jobs: a job-started hook, `tools/runner_hooks/`, ends any other
job before its first step, and before any container action, job container or service container the job names is
pulled or started. It runs also for a job cancelled before it. Its README says how to install it, which shells the
runner may find on its `PATH`, and how to check it once after installing; the CTest case `ci.runner_hook` tests it.

Each self-hosted runner runs its jobs one after another. Every job that checks out the repository starts from a clean
checkout ([What a clean checkout removes and keeps](#what-a-clean-checkout-removes-and-keeps)), so no job reuses an
earlier job's build state. Every job of `ci.yml` and `nightly.yml` has a 120-minute timeout, except
`changes` with 10 minutes, `unity-build-windows` with 90 and `renderer-off-linux` with 60; the release jobs have their own
([The release workflow](#the-release-workflow)). There is no macOS leg: it returns when a macOS runner exists.

### Documentation pushes

A push to `main` that changes only documentation leaves `build-test` and `build-test-linux` out. The `changes` job
decides it with `tools/ci_changes.py`, writes the reason into the run's summary, and the build jobs wait for its answer.
`style-and-headers` does not wait and always runs, the documentation checks and the strict site build included.

The script compares the push with the last commit of `main` whose round was green and full, which means every leg of
[the matrix](#the-matrix) and `style-and-headers` ran and succeeded. It does not compare with the commit before: after a
red, cancelled or replaced round, a documentation push would hide the untested code. A documentation round is green too,
but it built nothing, so it is never the one compared with.

The builds run whenever the answer is not certain:

- a pull request, from a fork or not, and a manual run;
- a forced push, or a push that does not follow the last full round;
- no full round among the last 30 green ones;
- a range with no changed file, such as a second round of the same commit;
- a failed lookup, and a `changes` job that fails, though the round is then red.

`DOCUMENTATION` in the script is the list of paths that count as documentation, each with its reason. A renamed file
counts with its old and its new path. A path belongs in the list only when no build job reads it, or when
`style-and-headers` runs the same check. These look like documentation and are not in the list:

| Path | Read by |
|---|---|
| `docs/generated/` | the editor, bindings and scripting tests, and the `--check` runs of `generate_native_api.py` and `csharp_api_model.py` |
| `docs/assets/brand/` | `generate_brand_icons.py --check`, which draws the editor's icon from the drawings |
| `docs/assets/licenses/`, `THIRD_PARTY_NOTICES.md` | CMake and `third_party_notices.py --check`, for the notices of the packages |
| the `editor-ai-control` command guide | `generate_agent_skills.py`, which writes parts of it from the editor's protocol and help text |
| `engine/content/README.md` | CMake, which lists the folder the engine ships |
| `samples/`, `tests/` | tests, benchmarks and the export smoke, which open or copy whole folders |

When you register a check that reads documentation with CTest, add it to `style-and-headers` too; otherwise a
documentation push does not run it. Links are the one check that needs Linux: a link whose letters differ from the
file's name only in case works on Windows. The `changes` job therefore runs `check_docs.py` itself when the builds are
left out.

To build a documentation push anyway, start a manual run ([Workflow](#workflow)).

<a id="2-the-matrix"></a>

## The matrix

| Leg | Runner | Preset | Tests | Proves |
|---|---|---|---|---|
| `windows-msvc-debug` | Windows | `windows-msvc-debug` | yes, plus the kit and UI goldens | the default developer configuration on MSVC: asserts on, `/W4 /WX`, every unit test |
| `windows-msvc-dev` | Windows | `windows-msvc-dev` | yes, plus the kit and UI goldens and the export smoke | the optimised Development configuration: nothing depends on unoptimised code order or uninitialised memory that Debug hides; `conjure_editor_cli --headless --trust-project --export` of a copy of `samples/feature_test` booted by `conjure_runtime --headless --scripting --frames 120`, which runs the sample's exported scripts on the CLR |
| `linux-gcc-debug` | Linux | `linux-gcc-debug` | yes | GCC with `-Wall -Wextra -Wpedantic ... -Werror`, libstdc++, POSIX backends (`*_posix.cpp`) |
| `linux-clang-sanitize` | Linux | `linux-clang-sanitize` with `-DCONJURE_WITH_SCRIPTING=OFF` | yes | Clang with AddressSanitizer and UndefinedBehaviorSanitizer; leak detection on; any report fails the test; scripting is off because CoreCLR is not sanitizer-clean; the Vulkan loader sees lavapipe only (section 4) |
| `style-and-headers` | Windows | `windows-msvc-debug` (header check only) | no | `check_style.py --tests-mirror-headers`, the tests of the Distribution path check (`tools/tests/test_check_distribution_paths.py`), `check_exports.py` and its self-test, the `check_distribution_symbols.py` and `ctest_check_skips.py` self-tests, `check_dotnet_telemetry.py` and `check_portability.py` with their self-tests ([Repository checks](#repository-checks)), the editor soak driver's tests (`tools/tests/test_editor_soak.py`) and the desktop idle gate's (`tools/tests/test_desktop_idle.py`), the tests of the decision to leave the builds out (`tools/tests/test_ci_changes.py`), `generate_agent_skills.py --check`, `check_docs.py` with the documentation tool suites, `regenerate_docs.py --check` and `mkdocs build --strict`, the `conjure_header_check` target, `dotnet format --verify-no-changes` on the four managed projects (blocking; the last step, run after a failed step too) |
| `changes` | Linux | none | no | whether the push needs the builds (`tools/ci_changes.py`); when it does not, `check_docs.py` on Linux |

The Windows legs and `linux-gcc-debug` require scripting (`requires-scripting: true` in the matrix). A configure
that finds no .NET host pack only warns and turns scripting and the managed build off, and the `[dotnet]` cases are
then never registered, so the skip check could not notice. The Configure step of such a leg therefore fails unless
the configuration summary reports `Scripting ... ON (managed build=ON)`.

Formatting has two gates and no advisory step. C++ layout is checked by
`tools/check_style.py` alone: no workflow runs clang-format, because `.clang-format` cannot express the two-space
continuation indent of `docs/CODE_STYLE.cpp`; the file stays in the repository as an optional local aid. C# layout
is checked by `dotnet format --verify-no-changes` on `Conjure.Managed`, `Conjure.Bootstrap`, `Conjure.TestScripts`
and `Conjure.Ui`, with the rules of the `[*.cs]` section of `.editorconfig`; a difference fails the job.
The step is the last of `style-and-headers` and runs unless the run was cancelled, so it and the header check
cannot hide each other, and all four projects report before it fails. Its formatter is the one the repository's
`global.json` selects: SDK `10.0.100` with `rollForward` `latestFeature`, so the newest installed `10.0` SDK runs,
which is the `10.0.x` release the setup step installs. The step prints `global.json` and `dotnet --version` first.

The four test legs cover MSVC in Debug and Development, GCC, and Clang with sanitizers; the Distribution
configuration is built and unit-tested nightly (section 6). The style
and documentation checks also run inside every test leg because `tests/CMakeLists.txt` registers
`style.check` and the documentation validation, command, regeneration, and freshness checks as CTest entries;
the header check runs inside every
build because
`conjure_header_check` is part of `ALL`. Every leg stays headless: the `rhi` and `renderer` `[gpu]` cases, the
`audio` `[audio_device]` cases and the `platform` `[window]` cases guard themselves with `CONJURE_TEST_REQUIRE`
and report *Not Run* where the runner lacks the software GPU adapter, a playback endpoint or a display, and the
skip check allows exactly those tags per leg. Most `[gpu]` cases need D3D12's WARP adapter; the few on a CPU Vulkan
device need a CPU driver such as Mesa's lavapipe (`SOFTWARE_VULKAN_ADAPTER`) and are compiled only where the Vulkan
backend is, so the Windows legs, built with the default D3D12-only backend, have none. `[gpu]` is allowed on the
Linux legs only: the Windows runners have the D3D12 WARP adapter, so the WARP cases run there.
`[audio_device]` is allowed everywhere, because no runner is guaranteed a playback endpoint (a runner that runs as a
service may have none). On the legs that require scripting
the `[dotnet]` cases run, because
`actions/setup-dotnet` installs the SDK and the Configure step refuses a tree without scripting
([Testing and Benchmarks](testing-and-benchmarks.md#6-preconditions-and-skipping)).

The CPU goldens, the widget kit's and the game UI's, are the image comparisons a pull request runs. Their renders
are rasterised on the CPU, so they need no GPU; the test presets leave their labels, `kit_visual` and `ui_visual`, out
by name, and the Windows legs run both in a step of their own, "Kit and UI goldens", after the downloaded-asset and
process tests. Their references were made with MSVC, so the Linux legs and the nightly runs leave them out. The
step's JUnit report joins the skip check and the uploaded reports
([Widget kit goldens](testing-and-benchmarks.md#widget-kit-goldens),
[The game UI goldens](testing-and-benchmarks.md#the-game-ui-goldens)).

### Repository checks

Two checks of the "Tool self-tests" step of `style-and-headers` read the repository, not a build. Each runs as
`python -I tools/<check>.py` and again with `--self-test` (the cases in `tools/tests/`), prints one finding per line
and exits with 1 when it reports any.

`tools/check_dotnet_telemetry.py` keeps the .NET CLI from sending usage data from a build or a runner:

- In every tracked `CMakeLists.txt` and `*.cmake`, a `COMMAND` whose program is dotnet (`${CONJURE_DOTNET_EXECUTABLE}`,
  any other `${..._DOTNET_EXECUTABLE}`, a variable set from one of those, or a literal `dotnet` or `dotnet.exe`) must
  start with `${CONJURE_DOTNET_COMMAND}` or be a `cmake -E env` that sets `DOTNET_CLI_TELEMETRY_OPTOUT=1`. Every
  definition of the prefix must carry the opt-out ([The .NET SDK](building-and-configuration.md#the-net-sdk)).
- Every workflow that runs dotnet (the `actions/setup-dotnet` step or a `dotnet` command in a step) sets
  `DOTNET_CLI_TELEMETRY_OPTOUT` to `1` in its workflow-level `env`, and no job or step sets it to anything else.
- Comments, quoted text and bracket arguments that only mention dotnet are not commands and are not reported.

`tools/check_portability.py` holds the code a Distribution build ships (`engine/src`, `engine/include` and `runtime/src`
without the editor, and the shipped C# of `Conjure.Managed`, `Conjure.Bootstrap` and `Conjure.Ui`) to the repository's
console-portability rules. Its data lives in `tools/portability/`:

| File | Holds | The check fails when |
|---|---|---|
| `runtime_components.json` | the allowlist of components a Distribution build may load at run time: each one's loading sites, identity and libraries | code calls the operating system's loader outside the `core::dynamic_library` backends; a `dynamic_library::load` is not a listed site or does not ask `runtime_loading::admit` for its component first; a library's own loading entry point (such as `glfwInit` or `ma_context_init`) is called outside its listed startup files; the shipped C# loads assemblies or native libraries outside the files the C# runtime entry lists; shipped code calls `runtime_loading::set_enforced`; a listed site no longer exists; a `runtime_component` has no entry; a dependency `third_party/` fetches is not classified as loading code or not; or the allowlist table of the contributor conventions does not name the same entries and libraries |
| `existing_violations.json` | per file, the count of lines of existing code that break the other rules: file IO outside `core/vfs`, `platform` and the platform backends (`*_windows`, `*_posix` and the like), operating-system headers outside `platform`, `core/system`, `core/vfs` and those backends, graphics-API headers outside `rhi`; and the engine modules without a memory budget | a count grows, a file that is not listed breaks a rule, or a listed count is higher than the code ("stale: lower it"), so the list only shrinks |
| `plain_path_calls.json` | the calls that hand the system a path in its usual form on purpose, each with its reason | a `std::filesystem` call or a stream in `engine/`, `runtime/src` or the editor, outside `core/vfs` and the platform backends, takes a path that did not go through `core::native_path` or `core::native_walk_root` ([native_path.h](../engine/core/native-path.md)) and is not listed, or it is `std::filesystem::weakly_canonical`, for which `core::canonical_path` stands in; the file system library goes by another name, which would hide such calls; a listed call has no reason or is gone |
| `memory_budgets.json` | one row per engine module (the editor aside), with its budget or none | an engine module has no row, or a module listed as unbudgeted now has a budget |

The allowlist has no exceptions: a new runtime-loaded component joins it, and the conventions' table, by review. After
a change removes existing violations, `python -I tools/check_portability.py --write-existing` rewrites
`existing_violations.json` from the tree; review its diff, which must only shrink. At run time the gate itself is
`conjure/core/runtime_loading.h` ([runtime_loading.h](../engine/core/runtime-loading.md)).

<a id="3-steps-of-every-job"></a>

## Steps of every job

`build-test` and `build-test-linux` run the same steps in the same order, each written for its runner's shell; a
step changed in one is changed in the other. Only `build-test` has the MSVC step, the kit and UI goldens and the
export smoke, and only `linux-clang-sanitize` has the Vulkan driver step. Every action is pinned by commit SHA; the
version beside it is the release that SHA tags.

| Step | Action | Notes |
|---|---|---|
| Checkout | `actions/checkout` (`v4.4.0`) with `lfs: true` | the repository tracks no file in Git LFS (`.gitattributes` has no `filter=lfs` rule), so the option fetches nothing: the binary fixtures and the golden references are committed directly; checkout cleans the workspace ([What a clean checkout removes and keeps](#what-a-clean-checkout-removes-and-keeps)) |
| .NET | `actions/setup-dotnet` (`v4.3.1`) with `dotnet-version: "10.0.x"`, installed into the runner's tool cache (`DOTNET_INSTALL_DIR`) | `cmake/FindNetHost.cmake`, the managed build and the `[dotnet]` cases; the self-hosted runners' users cannot write the default install directories, and their tool cache persists between jobs |
| Python | `actions/setup-python` (`v5.6.0`) with `3.12` | the `tools/*.py` checks and `download_test_assets.py`; the self-hosted Linux runner's own `python3` has no `python` command |
| MSVC | Windows only: `ilammy/msvc-dev-cmd` (`v1.13.0`) with `arch: x64` | the equivalent of `vcvars64.bat`, which `tools/build.py` does locally |
| Install packages | Linux on `ubuntu-26.04` only (`runner.environment == 'github-hosted'`): `sudo apt-get install` of Ninja, the X11, Wayland, xkbcommon, OpenGL, ALSA, PulseAudio and Vulkan development packages, and `mesa-vulkan-drivers` | GitHub's image lacks libraries the self-hosted runner has; `mesa-vulkan-drivers` is lavapipe, the software Vulkan driver |
| Job count | Linux only: writes `CMAKE_BUILD_PARALLEL_LEVEL` to the job's environment, 12 on the self-hosted runner and 4 on `ubuntu-26.04` | `cmake --build` reads it because the Build step passes no `--parallel`; the test steps pass it to `ctest -j` |
| Dependency cache | `actions/cache` (`v4.3.0`) on `build/<preset>/_deps`, key `deps-<leg>-<runner kind>-<repository>-<hash of third_party/CMakeLists.txt and third_party/*.cmake>`, where `<runner kind>` is `runner.environment` (`self-hosted` or `github-hosted`) | changing a pin or a licence notice registered in those files (`conjure_third_party_notice()`) invalidates the cache; the FetchContent sub-builds record the absolute workspace path, which holds the repository name and differs between the two kinds of runner, so neither a renamed repository nor the other kind of runner restores another path's sub-builds |
| Test asset cache and download | `actions/cache` on `tests/.downloaded` and `tests/.assets_ready`, key from `tools/test_assets.json` and `tools/test_assets.lock`; `python tools/download_test_assets.py --locked` | the `downloaded` label runs on every leg; every file is verified against the committed `tools/test_assets.lock`, and a mismatch or an asset the lock does not pin fails the step (run the script without `--locked` to pin a new asset, and commit the lock with the change) |
| Configure | `cmake --preset <preset> <configure-args>`, its output saved to `configure.log` | `<configure-args>` is `-DCONJURE_WITH_SCRIPTING=OFF` on `linux-clang-sanitize` and empty elsewhere; a leg that requires scripting fails unless the summary reports it on (section 2) |
| Build | `cmake --build --preset <preset>`, with `--parallel` on Windows and `CMAKE_BUILD_PARALLEL_LEVEL` on Linux | warnings are errors |
| Vulkan driver | `linux-clang-sanitize` only: `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json` for the later steps | the Vulkan loader loads Mesa's lavapipe alone (section 4) |
| Test | `ctest --preset <preset> --output-junit junit.xml`, with `-j "$CMAKE_BUILD_PARALLEL_LEVEL"` on Linux (12 or 4, from the Job count step) in place of the preset's 4 jobs | the preset's label filter excludes `benchmark|golden|kit_visual|ui_visual|downloaded|slow|process`; output on failure; the Linux steps set the sanitizer options (section 4) |
| Downloaded-asset and process tests | `ctest --test-dir build/<preset> -L "downloaded|process" --no-tests=error --output-junit junit_labels.xml` | the runtime and editor process tests, and the cases over the assets the download step fetched (the import scenarios and the `feature_test` replay, scene run and export round trip; the `[slow]` ones among them carry `unit;downloaded;slow` and still match); a label that matches no test fails the step instead of passing with nothing run |
| Kit and UI goldens | Windows legs only: `ctest --test-dir build/<preset> --output-on-failure -L "kit_visual|ui_visual" --no-tests=error --output-junit junit_kit_golden.xml` | the widget kit's and the game UI's CPU-rasterised goldens ([Widget kit goldens](testing-and-benchmarks.md#widget-kit-goldens), [The game UI goldens](testing-and-benchmarks.md#the-game-ui-goldens)); they need no GPU, but their references were made with MSVC, so they gate the Windows legs alone; a failure leaves `actual.png` and `diff.png` under `test_output/conjure_editor_tests/kit_golden` or `test_output/conjure_ui_visual_tests/ui_golden`, uploaded with the reports |
| Check skips | `python tools/ctest_check_skips.py --build-dir ... --junit junit.xml --junit junit_labels.xml [--junit junit_kit_golden.xml] <skip-tags>` | reads every report of the leg (the goldens' on Windows) and fails on any *Not Run* that is not an exit 77 for the precondition an allowed label or one of the leg's name tags stands for: `window`, `downloaded`, `audio_device` everywhere, plus `gpu` on Linux; a set-up failure is never allowed, and an unknown tag or label is a usage error. The tool's self-test, run by `style-and-headers`, checks that every `--allow-tag` set in `ci.yml` and `nightly.yml` is the policy of its workflow, job and runner: this pull-request policy, the nightly and Distribution policies, and the golden policy of no tag for a `nightly.yml` job whose id starts with `golden-` ([The nightly workflow](#6-the-nightly-workflow)) |
| Export smoke | `windows-msvc-dev` only: copy `samples/feature_test` to `build/export_smoke_project`, add each asset its `downloaded_assets.json` lists (from `tests/.downloaded`, below the copy's assets root, with the sample's `.meta` beside it), `conjure_editor_cli.exe --headless --trust-project --export build/export_smoke_out`, then `conjure_runtime --project build/export_smoke_out --headless --scripting --frames 120` | the sample is copied because opening a project writes `.meta` sidecars, `.conjure/` and `scripts/obj/` into it; the runner's editor has not approved that copy, so without `--trust-project` the export exits with 2 (`PROJECT_NOT_TRUSTED`); the export publishes the sample's scripts into `managed/Game.dll`, which `--scripting` runs on the CLR (a headless run leaves scripting off otherwise); the export runs through `conjure_editor_cli.exe`, the editor's console twin, because PowerShell waits for a console program and returns at once from `conjure_editor.exe`, a GUI program; the sample plugin is not staged, so `PluginProbe` records only that it is missing. The step fails on either exit code and reads no log |
| Upload test reports | `actions/upload-artifact` (`v4.6.2`) on failure: `junit.xml`, `junit_labels.xml`, `junit_kit_golden.xml` (Windows), `test_output/` | the goldens' failure images, every case's output and the JUnit reports of a red leg |

<a id="4-sanitizer-options"></a>

## Sanitizer options

The `linux-clang-sanitize` preset sets `CONJURE_ENABLE_ASAN=ON` and `CONJURE_ENABLE_UBSAN=ON`
(`cmake/ConjureSanitizers.cmake` adds `-fsanitize=address -fsanitize=undefined -fno-omit-frame-pointer` to
every Conjure target; third-party libraries are not instrumented, they are built with their own flags and
only share the sanitizer runtime through the final link, so a bug inside Jolt or yyjson is reported only
when it touches instrumented memory). The two test steps of the Linux legs set:

```
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1
```

`halt_on_error=1` makes the first report abort the process, so a sanitizer finding is a failed CTest entry
with the report in the output, never a warning that scrolls past. `detect_leaks=1` runs LeakSanitizer at
exit; because every test process is one case, the leaking case is named.

> [!NOTE]
> CI configures the sanitizer leg with `-DCONJURE_WITH_SCRIPTING=OFF` because CoreCLR is not sanitizer-clean; the
> workflow passes the flag as `configure-args` (the preset itself keeps scripting on so the same preset is usable
> with it locally). AddressSanitizer and UndefinedBehaviorSanitizer use no suppression file; the ThreadSanitizer
> run's two exception files are described [below](#threadsanitizer-exceptions).

Before its tests, the sanitizer leg points the Vulkan loader at Mesa's lavapipe driver alone
(`VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json`). This works around a leak in lavapipe
(`mesa-vulkan-drivers` `26.0.8`): a `pthread_once` initialisation reallocates 128 bytes into a driver static during
`vkEnumeratePhysicalDevices`, and the loader unloads the driver at `vkDestroyInstance`, so LeakSanitizer reports the
block at exit. With lavapipe as the only driver, the loader keeps it loaded and the block stays reachable. The
engine frees what it owns: a program with no engine code reproduces the leak
([the upstream Mesa report](https://gitlab.freedesktop.org/mesa/mesa/-/work_items/17087)). Only this leg sets the variable,
because only its LeakSanitizer sees the leak.

Other sanitizer presets: `windows-msvc-asan` (MSVC `/fsanitize=address`, not in CI) and `linux-clang-tsan`
(ThreadSanitizer over every target of the build, third-party libraries included, scripting off, restricted to the labels
`core|ecs|scene|engine|integration|audio|assets|renderer|physics|text|ui` with `benchmark|build|ui_visual` excluded),
which the nightly `linux-clang-tsan` job runs with `TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1`. A second step
of that job covers scripts that load on background threads, through the test preset `linux-clang-tsan-script-load`. To run
it locally, configure `linux-clang-tsan` again with `-DCONJURE_WITH_SCRIPTING=ON -DCONJURE_BUILD_MANAGED=OFF`, build
`conjure_scripting_tests` and run that preset; with scripting off it finds no test and fails. The test preset puts a
`suppressions=` entry for `tests/tsan_suppressions.txt` in front of the caller's `TSAN_OPTIONS`, so the nightly's
options still apply and a local run of the preset behaves like the nightly. The nightly's sanitizer jobs also pass the
compiler's `llvm-symbolizer` (see Sanitizer reports below).

### ThreadSanitizer exceptions

ThreadSanitizer has two exception files. An entry in either is allowed only for a race whose two accesses are both
inside one third-party library, with the reason, the evidence and what it costs written beside it. Nothing of the
engine's is ever listed: fix it instead. Prefer the ignorelist wherever one function can be named.

- `cmake/tsan_ignorelist.txt` names functions that a Clang build leaves uninstrumented
  ([Building and Configuration](building-and-configuration.md#6-sanitizers)). The accesses a listed function makes
  itself go unrecorded; what it calls and the locks it takes stay instrumented. Its one entry is Jolt's
  `JPH::Mutex::try_lock()`. With Jolt's asserts on, a Jolt mutex remembers the thread that holds it, and `try_lock()`
  reads that id in an assert before it takes the lock: an unsynchronised read, and a harmless one. It was the only
  report of the `physics` label. A runtime suppression would be the wrong tool here, because it matches a frame on
  either side of a race: it would also hide the engine destroying an object whose Jolt mutex is still in use, which the
  ignorelist leaves reported.
- `tests/tsan_suppressions.txt` holds runtime suppressions. Its two entries, `race:libvulkan_lvp.so` and
  `race:libLLVM.so`, cover Mesa's software Vulkan driver, lavapipe, racing with itself on threads it creates: its queue
  thread frees a per-scene fence while a rasteriser still holds its mutex, and its rasterisers share shader-compiler
  memory in LLVM. Neither object is a Vulkan one, so no call the engine makes can order those threads. The driver is a
  stripped system library, so the entries can only name the two modules, and a module entry hides every race with a
  frame of that module on either side.

So the two lavapipe entries have a cost. Under the software driver, ThreadSanitizer no longer reports these faults of
the engine's:

- the engine writing memory that a driver thread is reading, such as a mapped buffer a frame in flight uses;
- two engine threads calling into the driver at once where Vulkan leaves the synchronisation to the caller;
- a callback of the engine's that the driver runs on one of its threads racing with another engine thread;
- under the LLVM entry, a race on the bytes of the tests' own allocator (`tests/support/src/tracked_global_new.cpp`),
  which sits under every allocation LLVM makes.

The validation layer does not report the first of these, and a hardware driver has no ThreadSanitizer run. The fence
race can also be reported as "destroy of a locked mutex" or "unlock of an unlocked mutex". Those kinds are left
unsuppressed so that they are seen: a red nightly with one of them and both stacks in `libvulkan_lvp.so` is this known
race, not a new one.

<a id="5-reproducing-a-failure-locally"></a>

## Reproducing a failure locally

1. **Match the leg.** Use the leg's preset name; `tools/build.py` accepts it on any host where the preset's
   condition holds. Run from a clean tree if the leg configured from scratch (`--clean`).

   | Leg | Local command |
   |---|---|
   | `windows-msvc-debug` | `python tools/build.py --clean --test` |
   | `windows-msvc-dev` | `python tools/build.py --preset windows-msvc-dev --clean --test` |
   | `linux-gcc-debug` | `python tools/build.py --preset linux-gcc-debug --clean --test` |
   | `linux-clang-sanitize` | `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 python tools/build.py --preset linux-clang-sanitize --clean --test -- -DCONJURE_WITH_SCRIPTING=OFF` |
   | `style-and-headers` | `python tools/check_style.py --tests-mirror-headers && python tools/check_exports.py && python -I tools/check_dotnet_telemetry.py && python -I tools/check_portability.py && python tools/check_docs.py && python tools/docs.py build`, then `dotnet format --verify-no-changes managed/<project>/<project>.csproj` for `Conjure.Managed`, `Conjure.Bootstrap`, `Conjure.TestScripts` and `Conjure.Ui` |
   | nightly `distribution-export` | `python tools/build.py --preset windows-msvc-dist --clean --test` (the unit suite without asserts), then `python tools/check_distribution_symbols.py --build-dir build/windows-msvc-dist` |

   For a red `package-windows` or `package-linux` job of the release workflow, run the packaging locally as
   [Packaging and Releases](packaging-and-releases.md) describes.

   Compilers on the runners: MSVC on the Windows runners, set up by `ilammy/msvc-dev-cmd`; the GCC (`g++`) and
   Clang (`clang++`) installed on the Linux runners (Ubuntu 26.04). A warning that only one compiler emits is
   still an error; read the first `error:` / `error C` line of the failing leg and fix the code.

2. **Find the case.** The CTest summary names the entry: `<module>.<case>`. Rerun it alone:

   ```bash
   ctest --preset linux-clang-sanitize -R "core_jobs.job_system - wait" --output-on-failure
   build/linux-clang-sanitize/bin/conjure_core_jobs_tests -tc="job_system - wait*" -s
   ```

   The direct run prints doctest's full report and the log captured during the failing case. For a
   `[parallel]` case, vary the worker count (`--conjure-threads=0`, `2`, `8`) and the seed printed in the
   CI log (`seed=<n>`) with `--conjure-seed=<n>`.

3. **Style and header failures.** `style.check` output is `path:line: rule: message`; run
   `python tools/check_style.py --tests-mirror-headers` locally. A `<target>_header_check` compile error means
   a public header does not compile alone: add the include it is missing. A `dotnet format` failure names the
   file, line and column of every difference (`error WHITESPACE: Fix whitespace formatting`); the same command
   without `--verify-no-changes` rewrites the files, and the diff it leaves is the fix to review and commit.
   CI runs the formatter of the SDK that the repository's `global.json` selects (section 2); the step's log shows
   that `global.json` and the output of `dotnet --version`. A local `dotnet` run in the checkout follows the same
   file and takes the newest `10.0` SDK installed, which may format differently: reproduce a CI-only difference
   with the version the step printed, selected through a `global.json` in a copy of `managed/` and `.editorconfig`
   outside the repository.

4. **Sanitizer reports.** If a stack trace shows addresses or `<null>` in place of function names and line
   numbers, check that `llvm-symbolizer` is on `PATH` so the sanitizer runtime can find it. The Linux sanitizer
   presets already enable `-fno-omit-frame-pointer`.

    The nightly jobs use `clang++ -print-prog-name=llvm-symbolizer` to ask Clang for its matching symbolizer.
    They stop before the build if the path does not point to an executable. The test steps pass the path in
    `external_symbolizer_path`. An empty value disables symbolisation.

    A leak reported at exit in a `memory_guard`-clean test usually comes from a process-wide singleton the test
    creates and never destroys, such as a log sink or a job system.

5. **Not Run.** An entry marked *Not Run* exited with 77: a precondition was not met. On the PR legs the guarded cases
   are *Not Run* by design and allowed by their case-name tag: `[gpu]` (`SOFTWARE_GPU_ADAPTER`, or
   `SOFTWARE_VULKAN_ADAPTER` for the cases on a CPU Vulkan device) on the Linux legs, `[audio_device]` (`AUDIO_DEVICE`)
   and `[window]` (`REAL_WINDOW`) everywhere, and `[downloaded]`; `ctest_check_skips.py` fails the leg on any other *Not
   Run*, which means a test was added without its precondition probe, label or executable, a runner lost something it
   was set up to have (a `[gpu]` skip on Windows: no WARP adapter; any `[dotnet]` skip), or a `[process]` case did not
   find its executable (the label run writes `junit_labels.xml`, which the check reads too). A tag allows only its own
   precondition: a `[window]` case that skips for want of the downloaded assets fails the leg as well. Reproduce with
   `python tools/ctest_check_skips.py --build-dir build/<preset> --junit <file> [--junit <file>]` and the leg's
   `--allow-tag` list from `ci.yml` after `ctest --output-junit`.

<a id="6-the-nightly-workflow"></a>

## The nightly workflow

`.github/workflows/nightly.yml` runs at 03:17 UTC (`schedule`; GitHub may start a scheduled run hours late) and on
`workflow_dispatch`, one run at a time: in its concurrency group `nightly`, a second run waits for the first, and a
third replaces the waiting one. It runs on the self-hosted runners of `ci.yml`, with `CONJURE_TEST_ALLOWED_SKIPS` empty:
a nightly may skip nothing by label. Nothing in it gates a pull request; a red nightly is a ticket for the module owner.
`full-matrix-nightly-linux`, `distribution-export-linux` and `benchmarks-linux` are the twins of `full-matrix-nightly`,
`distribution-export` and `benchmarks-ci-class`: the same steps in the same order, written for `bash` and without the
MSVC step; the test steps of `full-matrix-nightly-linux` also set the sanitizer options.

Every skip check of the workflow allows no label, and each passes the tag policy of its job. `ctest_check_skips.py`
holds every `--allow-tag` set to that policy in its self-test, by job id and runner:

| Jobs | Tags a skip may carry |
|---|---|
| the nightly test runs (`full-matrix-nightly`, `full-matrix-nightly-linux`, `linux-clang-tsan`, `unity-build`, `renderer-off-linux`) | `window`, `audio_device`, plus `gpu` on Linux; the downloaded cases must run (`unity-build` leaves the `downloaded` label out, so it runs none) |
| a job whose id starts with `distribution-export` | the same plus `downloaded`, since these jobs fetch no downloaded assets |
| a job whose id starts with `golden-` | none: every golden case must run, so the skip check passes no `--allow-tag` at all |

| Job | Runner | What it runs |
|---|---|---|
| `full-matrix-nightly` | Windows | `windows-msvc-debug` with the `windows-msvc-debug-nightly` test preset and `windows-msvc-dev` with `ctest -LE "benchmark|kit_visual|ui_visual"`: the `slow`, `process` and `downloaded` cases included, the widget kit's and the game UI's goldens left to the pull-request legs; skips checked with `--allow-tag window --allow-tag audio_device` (the downloaded cases must run) |
| `full-matrix-nightly-linux` | Linux | `linux-gcc-debug` with the `linux-gcc-debug-nightly` test preset and `linux-clang-sanitize` (scripting off, lavapipe only, the compiler's `llvm-symbolizer` in `ASAN_OPTIONS` and `UBSAN_OPTIONS`) with `ctest -j 12 -LE "benchmark|kit_visual|ui_visual"`; skips checked as on Windows, plus `--allow-tag gpu` |
| `linux-clang-tsan` | Linux | the `linux-clang-tsan` preset (ThreadSanitizer over every target, scripting off, labels `core|ecs|scene|engine|integration|audio|assets|renderer|physics|text|ui`, `benchmark`, `build` and `ui_visual` excluded, the suppressions of `tests/tsan_suppressions.txt`) with `TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1` and the compiler's `llvm-symbolizer` as `external_symbolizer_path`; then a second step configures the tree with scripting on and the managed build off and runs the `linux-clang-tsan-script-load` preset, the script loads on background threads over the null host, with no skip allowed; it needs the .NET host pack on the machine; the job fetches the downloaded assets because its downloaded cases run; skips checked with `--allow-tag window --allow-tag audio_device --allow-tag gpu` |
| `renderer-off-linux` | Linux | a modules-only tree: the `linux-gcc-debug` preset configured into `build/renderer-off` with `-DCONJURE_WITH_RENDERER=OFF -DCONJURE_WITH_PHYSICS=OFF -DCONJURE_WITH_AUDIO=OFF -DCONJURE_BUILD_RUNTIME=OFF -DCONJURE_BUILD_EDITOR=OFF`, so it builds the modules that do not need the renderer and their tests, with no engine library, runtime, editor or bindings ([Options and consistency rules](building-and-configuration.md#3-options-and-consistency-rules)); it downloads the test assets and runs `ctest -j 12 -LE "benchmark|kit_visual|ui_visual"`, so the `slow` and `downloaded` cases run, `build.renderer_off_configure` among them; skips checked with the nightly Linux policy, `--allow-tag window --allow-tag audio_device --allow-tag gpu`. Its dependency cache has a key of its own, `deps-renderer-off-<repository>-<hash of third_party/CMakeLists.txt and third_party/*.cmake>` on `build/renderer-off/_deps`: a renderer-off tree fetches fewer sources than the full legs, so it must not restore or save theirs. On failure the reports go up as `nightly-reports-renderer-off`. It takes about 8-12 minutes a night and never runs on a pull request: `ci.yml` has no such leg |
| `distribution-export` | Windows | builds `windows-msvc-dist`, and `conjure_editor`, `conjure_editor_cli` and `conjure_runtime` in `windows-msvc-dev`; requires both `runtime.distribution_symbols` and `runtime.distribution_paths` to be registered, then runs the Distribution `process|runtime` tests with `--no-tests=error`; exports a copy of `tests/assets/projects/scripted` with the Development editor's console twin `conjure_editor_cli` (`--trust-project --export <dir> --distribution build/<dist-preset>/bin`, so the export copies the Distribution runtime, `conjure_shared`, `nethost.dll` when present, the Visual C++ runtime DLLs, `THIRD_PARTY_NOTICES.txt` and `shaders/`, publishes `Conjure.Bootstrap` and builds the project's `scripts/Game.csproj`); checks that the notices, `vcruntime140.dll` and the four assemblies in `managed/`, `Conjure.Bootstrap.dll`, `Conjure.Managed.dll`, `Conjure.Ui.dll` and `Game.dll`, arrived; runs the exported runtime headless with scripting for 300 frames, requires the log line of the project's `ExportProbe` script and runs `check_distribution_symbols.py --binary` on it; checks the exported assemblies and `.pdb` files with `check_distribution_paths.py`; then the whole unit suite in Distribution, `ctest --preset <dist-preset> --output-junit junit_dist.xml`, with its own skip check (below) |
| `distribution-export-linux` | Linux | the same with `linux-gcc-dist` and `linux-gcc-dev`; no Visual C++ runtime ships, so the export check does not look for `vcruntime140.dll` |
| `golden-d3d12-warp` | Windows | `windows-msvc-dev` with `-DCONJURE_TEST_GOLDEN_IMAGES=ON`; `ctest -L golden --no-tests=error --output-junit junit_golden.xml`, serial because WARP already spreads each frame over the cores: the ten engine scenes, `imgui_frame` and `ai_screenshot` on WARP against their `d3d12.jxl` references, `ui_draw_list` (the game UI's GPU pass against `soft_raster` in the same case, with no stored reference) and `golden_project` ([GPU golden images](testing-and-benchmarks.md#gpu-golden-images)); a Check skips step that runs whenever the golden step ran, green or red, reads `junit_golden.xml` and allows no label and no tag; on failure `junit_golden.xml` and `test_output/` (the `actual.png` and `diff.png` of each failed comparison) are uploaded as `golden-d3d12-warp` |
| `golden-vulkan-lavapipe` | Linux | the same with `linux-gcc-dev` and `ctest -j 12`, against the `vulkan.jxl` references; the golden step sets `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json`, so the Vulkan loader takes lavapipe alone; the golden cases carry no `[gpu]` tag, so a case that skips because lavapipe is missing fails the skip check; uploads as `golden-vulkan-lavapipe`; the only `continue-on-error` job, until the references are stable for two weeks |
| `unity-build-windows` | Windows | `windows-msvc-dev` configured with `-DCONJURE_UNITY_BUILD=ON -DCONJURE_PRECOMPILED_HEADERS=ON`, the two options every other job leaves OFF ([Faster local builds](building-and-configuration.md#faster-local-builds)); the configure fails unless its summary reports both options and scripting ON. It builds everything, so the engine libraries stay free of unity-build name collisions and the precompiled headers keep building, then runs `ctest -j 4 -L "^(core_[a-z]+|ecs|assets|scene|text|ui|platform|rhi|renderer|engine|editor)$" -LE "benchmark|golden|kit_visual|ui_visual|downloaded|slow|process"` (about 6,800 cases) over the unity-built libraries; skips checked with `--allow-tag window --allow-tag audio_device`. It shares the dependency cache entry of the `windows-msvc-dev` tree (same preset, path and key), since the dependency sources do not depend on the options; on failure the reports go up as `unity-build-reports` |
| `benchmarks-ci-class` | Windows | `conjure_benchmarks --class ci --enforce --out build/bench-windows.json` on `windows-msvc-dev`; the table goes to the step summary, and the JSON and text reports to an artefact, uploaded on failure too; a `status=SKIPPED` row fails the job after the summary is written; nothing is pushed anywhere (`permissions: contents: read`) |
| `benchmarks-linux` | Linux | the same on `linux-gcc-dev`, writing `build/bench-linux.json` |

The Distribution unit suite is the only run of the unit tests with asserts
and TRACE/DEBUG logging compiled out, so it is where code that leans on an assert's side effect fails. The test
executables are part of the Distribution build the job does anyway. The step comes after the export and depends
on that build alone (`steps.build-dist.outcome == 'success'`): a red suite does not hide the export round trip, and
a red export does not hide the suite. Its skip check runs whenever the suite or the process tests ran, green or red
(ctest writes its report in both cases), and reads `junit_dist.xml` and `junit_dist_process.xml`; a step that
succeeded without writing its report is an error. The check allows no label and the tags `window`, `audio_device`
and `downloaded` (the job fetches no downloaded assets, and the preset excludes the `downloaded` label), plus `gpu`
on Linux; both reports and `test_output` are uploaded as `distribution-reports-<os>` when the job fails.

The configure presets no workflow uses are for local work only: `windows-msvc-asan`, `windows-vs`,
`linux-clang-debug`, `macos-debug`, `macos-dev` and `macos-dist`.

> [!NOTE]
> Only a tree configured with `CONJURE_TEST_GOLDEN_IMAGES=ON` registers the `golden` cases, and only the two golden
> jobs configure one; elsewhere `conjure_golden_tests` is built with the tests but registers no case. The widget kit's
> goldens are labelled `kit_visual` and the game UI's `ui_visual`, not `golden`, and both run on pull requests. The
> golden steps run with `--no-tests=error`, so a configure that registered no golden case fails the job instead of
> passing with zero image comparisons. Every `ctest -L` run in both workflows carries the flag for the same reason: a
> label that matches nothing is a broken registration, not a pass.

## The release workflow

`.github/workflows/release.yml` builds the downloadable editor for Windows and Linux and leaves it in a draft GitHub
release, marked as a pre-release. It never publishes anything: only people who can push to the repository see a
draft, and a maintainer reviews the draft and publishes it by hand on the repository's Releases page, which creates
its tag. Nothing in the workflow gates a pull request.

- Triggers: `push` of a tag that matches `v*`, and `workflow_dispatch` with two inputs: `label` (required, default
  `preview.1`), the pre-release label of the version, as in `0.1.0-<label>`, and `draft` (default `true`). A manual
  run with `draft: false` is a dry run: it builds and checks the packages and makes no draft. A release tag is
  `v<version>-<label>`, such as `v0.1.0-preview.1`, where `<version>` is the project's
  (`project(Conjure VERSION ...)` in `CMakeLists.txt`); the package jobs refuse a tag of another version. A manual
  run builds the commit it runs on and names its draft `v<version>-<label>`; that tag does not exist until a
  maintainer publishes the draft.
- `permissions: contents: read` at workflow level. `draft-release` alone has `contents: write`, and it runs no code
  of the repository: it checks nothing out. No job reads a repository secret; `preflight` and `draft-release` pass
  the job's own token (`github.token`) to their steps as `GH_TOKEN`.
- `concurrency: release-${{ github.ref }}` with `cancel-in-progress: false`: a run for a tag or branch that already
  has one running waits for it, and a running release is never cancelled.
- `DOTNET_CLI_TELEMETRY_OPTOUT: "1"` and `DOTNET_NOLOGO: "1"` at workflow level, as in `ci.yml`
  ([Workflow](#1-workflow)).

| Job | Runner | Needs | Timeout | What it runs |
|---|---|---|---|---|
| `preflight` | Windows | none | 10 minutes | one step, `Decide`, which applies [the preflight rules](#the-preflight-rules) to the repository's tags and releases through the GitHub REST API and sets the job output `skip`; it checks nothing out |
| `package-windows` | Windows | `preflight` | 180 minutes | [the package steps](#the-package-jobs) with `windows-msvc-dist` and `windows-msvc-dev`; uploads `build/package-windows-msvc-dev/packages/Conjure-*` of the release folder (the `.zip`, the NSIS installer `-setup.exe`, the `-symbols.zip` and a `.sha256` beside each) as the artefact `packages-windows` |
| `package-linux` | Linux | `preflight` | 180 minutes | the same steps in `bash`, without the MSVC step and with `CMAKE_BUILD_PARALLEL_LEVEL: 12`, with `linux-gcc-dist` and `linux-gcc-dev`; uploads `build/package-linux-gcc-dev/packages/Conjure-*` of the release folder (the `.tar.gz` and its `.sha256`) as the artefact `packages-linux` |
| `draft-release` | Windows | `preflight`, `package-windows`, `package-linux` | 30 minutes | [creates the draft](#the-draft) from both artefacts, on a tag push or a manual run with `draft: true` |

Both package jobs set `MSBUILDDISABLENODEREUSE: "1"` and `UseSharedCompilation: "false"`, so no MSBuild node or C#
compiler server outlives the build and holds files of the release folder open.

`package-windows`, `package-linux` and `draft-release` run only when the `skip` output of `preflight` is not `true`,
and `draft-release` only on a tag push or a manual run with `draft: true`. The release jobs run on the self-hosted
runners ([Runners](#runners)): only a tag push or a manual run starts the workflow, and `ci.yml` runs pull requests
from forks on GitHub-hosted runners.

### The preflight rules

`preflight` decides whether anything runs, from the repository's tags and releases alone. It follows an annotated
tag to the commit it names.

1. **A manual run refuses an existing tag.** The run fails when the tag `v<version>-<label>` exists already: a manual
   run makes the draft of a new version only. It also fails on a label that holds anything but letters, digits and
   dots (`preview.1`, `rc.2`).
2. **A push of a tag whose release is published runs nothing.** Publishing a draft that a manual run made creates its
   tag, and that push starts the workflow again. `preflight` finds the published release, sets `skip` to `true` and
   passes, and every other job is skipped.
3. **Any other tag push builds only the commit its tag names.** The run fails unless the tag names the commit the
   run is for.

`preflight` checks nothing out. On a manual run it reads the project's version through the GitHub API instead: the
file `CMakeLists.txt` at the run's commit (`contents/CMakeLists.txt?ref=<commit>`, decoded from base64), from which
it takes `project(Conjure VERSION x.y.z)`.

### The package jobs

`package-windows` and `package-linux` run the same steps, each written for its runner's shell:

| Step | Action | Notes |
|---|---|---|
| Checkout | `actions/checkout` (`v4.4.0`) with `clean: true` | [What a clean checkout removes and keeps](#what-a-clean-checkout-removes-and-keeps); the jobs have no dependency cache, so their build trees fetch every pinned dependency on every run |
| Copy the checkout to the release folder | deletes the release folder, then `git worktree add --detach` of the checkout's commit into it, with `GIT_LFS_SKIP_SMUDGE=1`; the folder is `conjure-release` at the root of the system drive on Windows and `/var/tmp/conjure-release` on Linux (not `/tmp`, which may be a tmpfs held in memory, as on Ubuntu 26.04, and too small for the build trees), and the step writes it to `RELEASE_ROOT` | the release folder lies outside the runner's work folder, and the later steps build in it, so the packages and the symbols name it rather than the runner's folders ([What packages and symbols may name](packaging-and-releases.md#what-packages-and-symbols-may-name)); LFS files stay pointers, as in the checkout |
| .NET | `actions/setup-dotnet` (`v4.3.1`) with `dotnet-version: "10.0.x"`, and `DOTNET_INSTALL_DIR` set to the release folder's `build/release-dotnet` (`${{ env.RELEASE_ROOT }}\build\release-dotnet` on Windows, `${{ env.RELEASE_ROOT }}/build/release-dotnet` on Linux) | the SDK is installed anew on every run, inside the release folder rather than the tool cache every job of the runner shares: the `.pdb` files name the folder of the .NET host headers, and the symbols may name no folder of the runner |
| Python | `actions/setup-python` (`v5.6.0`) with `3.12` | runs `tools/package_editor.py` |
| Set up MSVC | `package-windows` only: `ilammy/msvc-dev-cmd` (`v1.13.0`) with `arch: x64` | the equivalent of `vcvars64.bat`, as in `ci.yml` |
| Build, package and smoke-test | `python tools/package_editor.py --tag <tag>` on a tag push, `--label <label>` on a manual run, in the release folder | the tag or the label reaches the script as an argument, through the step's `RELEASE_TAG` and `RELEASE_LABEL` variables, never as text of the script; on Windows the step runs in `shell: powershell` and exits with the script's exit code |
| Upload the packages | `actions/upload-artifact` (`v4.6.2`) with `if-no-files-found: error` and `retention-days: 1` | `packages-windows` or `packages-linux`; a job that wrote no package fails here. Anyone who can read the repository can download a run's artefacts, so the packages are kept for one day, long enough for `draft-release` |
| Delete the release folder | `if: always()`: stops the release SDK's build servers (`dotnet build-server shutdown`), deletes the release folder by its fixed path, warns when files of it are left, then runs `git worktree prune` | runs whether the job passed or failed; it names the folder itself rather than reading `RELEASE_ROOT`, which the runner's own environment may hold when the copy step never ran; on Windows `rd /s` removes a link inside the folder without following it, and a leftover folder is deleted by the next run's copy step |

`tools/package_editor.py` builds the Distribution player and the Development editor in their own trees
(`build/package-<preset>`), runs cpack, writes the symbols zip on Windows and a `.sha256` beside every package, and
smoke-tests the unpacked archive ([Packaging and Releases](packaging-and-releases.md)). A package file or a `.pdb` of
the symbols zip that names the account the runner runs as, one of its folders, or the runner's temp folder, work
folder or tool cache fails the job, since the jobs never pass `--local-symbols`
([What packages and symbols may name](packaging-and-releases.md#what-packages-and-symbols-may-name)).

### What a clean checkout removes and keeps

Every checkout of the three workflows uses `actions/checkout` with `clean: true`, the action's default, which the
package jobs also set explicitly. When a job starts in a workspace that already holds a clone of the repository, the
action prepares it before it fetches the run's commit:

- it deletes stale `index.lock` and `shallow.lock` files from `.git`, and every local branch;
- `git clean -ffdx` removes every untracked file and folder, the ignored ones such as `build/` included, and any
  nested repository;
- `git reset --hard HEAD` returns every tracked file to the commit last checked out.

The workspace's `.git` directory stays, with everything in it apart from those lock files and branches, its config
included. The action deletes the workspace's contents and clones the repository anew only when the clean or the
reset fails, or when the workspace has no `.git` directory or one that fetches from another URL.

### The draft

`draft-release` runs on a tag push and on a manual run with `draft: true`. It downloads both artefacts and creates
the draft with Windows PowerShell and the GitHub REST API alone:

| Step | Action | Notes |
|---|---|---|
| Empty the package folder | removes `release-packages` in the runner's temp folder (`runner.temp`) and makes it anew | no file of an earlier run is uploaded |
| Download the packages | `actions/download-artifact` (`v4.3.0`) with `merge-multiple: true` into that folder | `packages-windows` and `packages-linux` side by side |
| Create the draft release | `Invoke-RestMethod` against the REST API with `GH_TOKEN` | takes the release version from the installer's name, `Conjure-<version>-<label>-windows-x64-setup.exe`, and checks the tag `v<version>-<label>` again: on a tag push it must still name the run's commit, on a manual run it must still not exist, because GitHub attaches a new release to an existing tag wherever that tag points, whatever the release's `target_commitish` says; refuses a release or a draft of that tag that exists already; creates the release `Conjure <version>-<label>` with `draft` and `prerelease` set, the run's commit as `target_commitish` and notes that describe each download; uploads every file of the folder and prints the draft's address |

> [!IMPORTANT]
> A run for a tag that already has a draft fails instead of making a second one. To build a draft again, delete the
> earlier draft on the repository's Releases page first, then rerun the workflow.

### The jobs that hold the token

`preflight` and `draft-release` hold the token, and `draft-release` can write to the repository. Both run Windows
PowerShell without the profile of the account the runner runs as, so a step that holds the token runs no script of
that account. Their job `defaults` set the shell; the runner writes each step's script to a `.ps1` file and passes
its path as `{0}`:

```yaml
defaults:
  run:
    shell: powershell -NoProfile -NonInteractive -Command ". '{0}'"
```

> [!WARNING]
> A custom shell gets none of the lines the runner adds around a script of the built-in `powershell` shell: neither
> `$ErrorActionPreference = 'stop'` before it nor the exit with `$LASTEXITCODE` after it. Every script of these two
> jobs sets `$ErrorActionPreference = "Stop"` itself, so a failing command fails the step; a step added to either job
> must do the same, and must exit with the exit code of any program it runs.

## Related

- Architecture: build and configuration matrix
- `.github/workflows/ci.yml`, `.github/workflows/nightly.yml`, `.github/workflows/release.yml`, `CMakePresets.json`,
  `cmake/ConjureSanitizers.cmake`, `tools/ctest_check_skips.py`, `tools/check_distribution_symbols.py`,
  `tools/check_dotnet_telemetry.py`, `tools/check_portability.py`, `tools/portability/`, `tools/package_editor.py`
- [Setup and First Run](../getting-started/setup-and-first-run.md), [Testing and Benchmarks](testing-and-benchmarks.md),
  [Building and Configuration](building-and-configuration.md), [Packaging and Releases](packaging-and-releases.md)

<a id="contents"></a>
<!-- doc-content:body:end -->
